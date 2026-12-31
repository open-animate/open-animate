#include "gpu/scene_renderer.hh"

#include <algorithm>
#include <set>
#include <atomic>
#include <bit>
#include <limits>
#include <cmath>
#include <cstdlib>
#include <mutex>
#include <cstring>
#include <functional>
#include <memory>
#include <unordered_map>
#include <unordered_set>
#include <deque>
#include <chrono>
#include <thread>
#include <future>
#include <string>

#include "anim/animation.hh"
#include "anim/gradient_shown.hh"
#include "anim/deform.hh"
#include "anim/line_align.hh"
#include "anim/draw_order.hh"
#include "anim/dynamics.hh"
#include "anim/joint_patch.hh"
#include "anim/layer_pick.hh"
#include "assets/brushes.hh"
#include "core/log.hh"
#include "data/bones.hh"
#include "data/document.hh"
#include "data/media_layer.hh"
#include "core/parallel.hh"
#include "core/profile.hh"
#include "gpu/brush_dynamics.hh"
#include "gpu/brush_dabs.hh"
#include "gpu/line_art.hh"
#include "gpu/traced_line.hh"
#include "gpu/tessellate.hh"
#include "media/media.hh"

namespace oanim {

/* How wide a band of zooms a colour drawing made in the viewport serves (draw_drawing), in doublings. */
static constexpr float ZOOM_BAND_OCTAVES = 4.0f;


/* Render statistics: what the render in progress has spent so far (making drawings runs on many threads at once). */
static std::atomic<bool> g_stats_on{false};
enum Stat { STAT_MAKE, STAT_MAKE_MASK, STAT_OUTLINE, STAT_EARCUT, STAT_FAN, STAT_STROKE, STAT_EVALUATE, STAT_COUNT };
static std::atomic<long long> g_stat_ns[STAT_COUNT];
static std::atomic<int> g_stat_made{0};
/* Gradient pictures made (each a layer's, at once or off the main thread): a test's count. */
static std::atomic<int> g_gradient_images_made{0};
static std::atomic<int> g_brushed_made_alone{0};
static std::mutex g_stats_mutex;
/* glaze_ordered_set and glaze_ordered_found's. */
static std::atomic<bool> g_glaze_ordered{true}, g_glaze_ordered_found{false};
static std::vector<RenderStats> g_stats;

/* Adds the time it is in scope to `stat`, when statistics are on (and `when`). */
struct StatTimer {
  Stat stat;
  bool on;
  std::chrono::steady_clock::time_point start;
  explicit StatTimer(Stat s, bool when = true)
      : stat(s),
        on(when && g_stats_on.load(std::memory_order_relaxed)),
        start(on ? std::chrono::steady_clock::now() : std::chrono::steady_clock::time_point())
  {
  }
  ~StatTimer()
  {
    if (on) {
      g_stat_ns[stat] += std::chrono::duration_cast<std::chrono::nanoseconds>(std::chrono::steady_clock::now() - start)
                             .count();
    }
  }
};

void render_stats_set(bool on)
{
  g_stats_on = on;
}

bool render_stats_on()
{
  return g_stats_on;
}

std::vector<RenderStats> render_stats_take()
{
  const std::lock_guard<std::mutex> lock(g_stats_mutex);
  return std::exchange(g_stats, {});
}

/* Every renderer there is (images_held_all). Never destroyed: renderers held in statics go after it at exit. */
static std::set<const SceneRenderer *> &renderers_all()
{
  static std::set<const SceneRenderer *> *all = new std::set<const SceneRenderer *>;
  return *all;
}

SceneRenderer::SceneRenderer()
{
  renderers_all().insert(this);
}

SceneRenderer::~SceneRenderer()
{
  renderers_all().erase(this);
  /* The device frees what it holds on the GPU. */
  delete live_kept_.image;
  delete live_kept_.work;
  for (LayerRun &run : runs_) {
    delete run.image;
  }
  for (Target *target : targets_) {
    delete target;
  }
  for (Target *target : sized_targets_) {
    delete target;
  }
  for (Target *target : placed_targets_) {
    delete target;
  }
}

bool SceneRenderer::init()
{
  if (initialized_ || failed_) {
    return initialized_;
  }
  device_ = gpu::make_gl_device();
  if (!device_->init()) {
    failed_ = true;
    return false;
  }
  initialized_ = true;
  return true;
}

/* The stencil bits as the GPU holds them: the masks' bits (below) the other way round, so that their levels (bits 0 to
 * 3) are its top four bits and the scratch they are worked out in (4 to 7) its bottom four, which a fill's winding is
 * counted in while colour is drawn (counting carries upwards, so it needs the bottom bits). Masks only test and set
 * bits, so which is which changes nothing for them. */
static unsigned stencil_bits(unsigned bits)
{
  unsigned out = 0;
  for (int i = 0; i < 8; i++) {
    out |= ((bits >> i) & 1u) << (7 - i);
  }
  return out;
}

/* Depth masks (GPU Geometry): the depth a mask level's samples hold, and the depth just short of it that a draw
 * tests against, so that it passes at that level or deeper whatever the rounding. Cleared, everything is level 0. */
static constexpr unsigned DEPTH_LEVELS_MAX = 1000;
/* Stencil levels a layer's masks may take (bits 0 to 3; the rest are below, with MASK_SPARE). */
static constexpr int MASK_LEVELS_MAX = 4;
static float level_depth(unsigned level)
{
  return float(level) / 1024.0f;
}
static float short_of_level(unsigned level)
{
  return (float(level) - 0.5f) / 1024.0f;
}

/* Colour drawn where every bit of `required` is set in the stencil, which is left as it is, and inside the first
 * `depth_levels` of the depth's mask levels. */
static gpu::DrawState color_state(unsigned required, unsigned depth_levels = 0)
{
  gpu::DrawState state;
  if (required != 0) {
    state.stencil.compare = gpu::Compare::Equal;
    state.stencil.ref = stencil_bits(required);
    state.stencil.read_mask = stencil_bits(required);
  }
  if (depth_levels != 0) {
    state.depth = short_of_level(depth_levels);
    state.depth_test = gpu::Compare::LessEqual;
  }
  return state;
}

/* The stencil bits stencil-then-cover fills count winding in: the masks' scratch (MASK_SPARE to MASK_NESTED_SCRATCH),
 * free while colour is drawn, the masks being worked out by then. The last is the count's lowest bit (odd or even). */
static constexpr unsigned WINDING_BITS = 0xF0u;
static constexpr unsigned WINDING_ODD = 1u << 7;

/* No colour; the stencil's `write` bits set to `ref`'s where the test passes (and by `fail` where not). */
static gpu::DrawState stencil_state(gpu::Compare compare, unsigned ref, unsigned read_mask, unsigned write,
                                    gpu::StencilOp fail = gpu::StencilOp::Keep)
{
  gpu::DrawState state;
  state.program = gpu::Program::Stencil;
  state.write_color = false;
  state.stencil = {true,
                   compare,
                   stencil_bits(ref),
                   stencil_bits(read_mask),
                   fail,
                   gpu::StencilOp::Replace,
                   stencil_bits(write)};
  return state;
}

SceneRenderer::Target *SceneRenderer::acquire_target(bool float_color, bool single)
{
  flush_batch();
  /* (With one sample a pixel anyway, every target is single.) */
  single = single && target_samples_ > 1;
  for (Target *target : targets_) {
    if (!target->in_use && target->float_color == float_color && target->single == single) {
      target->in_use = true;
      return target;
    }
  }
  OANIM_PROFILE("make_target");
  Target *target = new Target;
  gpu::TargetDesc desc;
  desc.width = width_;
  desc.height = height_;
  desc.samples = single ? 1 : target_samples_;
  desc.direct = single;
  desc.float_color = float_color;
  desc.loose = true;
  target->target = device_->make_target(desc);
  target->in_use = true;
  target->float_color = float_color;
  target->single = single;
  targets_.push_back(target);
  return target;
}

SceneRenderer::Target *SceneRenderer::acquire_output()
{
  flush_batch();
  for (Target *target : targets_) {
    if (!target->in_use && target->exact != roomy_ && !target->float_color && !target->single) {
      target->in_use = true;
      return target;
    }
  }
  OANIM_PROFILE("make_target");
  Target *target = new Target;
  gpu::TargetDesc desc;
  desc.width = width_;
  desc.height = height_;
  desc.samples = target_samples_;
  /* (set_roomy: as big or bigger, a scratch image's kind.) */
  desc.loose = roomy_;
  target->target = device_->make_target(desc);
  target->in_use = true;
  target->exact = !roomy_;
  targets_.push_back(target);
  return target;
}

void SceneRenderer::image_stored(int &r_width, int &r_height) const
{
  r_width = width_;
  r_height = height_;
  if (const Target *t = last_output_ ? last_output_ : output_) {
    device_->target_stored(t->target, r_width, r_height);
  }
}

void SceneRenderer::targets_give_back()
{
  /* How many of each kind it drew in (each taken again by the render once let go of: as many as it held at once). */
  std::vector<TargetKind> kinds;
  for (const Target *target : targets_) {
    const TargetKind kind{target->single ? 1 : target_samples_, target->float_color, target->exact, 1};
    const auto same = std::find_if(kinds.begin(), kinds.end(), [&](const TargetKind &k) {
      return k.samples == kind.samples && k.float_color == kind.float_color && k.exact == kind.exact;
    });
    if (same != kinds.end()) {
      same->count++;
    }
    else {
      kinds.push_back(kind);
    }
  }
  for (const TargetKind &kind : kinds) {
    const auto was = std::find_if(target_kinds_.begin(), target_kinds_.end(), [&](const TargetKind &k) {
      return k.samples == kind.samples && k.float_color == kind.float_color && k.exact == kind.exact;
    });
    if (was != target_kinds_.end()) {
      was->count = std::max(was->count, kind.count);
    }
    else {
      target_kinds_.push_back(kind);
    }
  }
  for (std::vector<Target *> *list : {&targets_, &sized_targets_, &placed_targets_}) {
    std::erase_if(*list, [&](Target *target) {
      if (target == output_ || target == last_output_) {
        /* The picture kept, its depth slot not: each render clears what it draws in. */
        device_->target_depth_give(target->target);
        return false;
      }
      if (bound_ == target) {
        bound_ = nullptr;
      }
      device_->free_target(target->target);
      delete target;
      return true;
    });
  }
}

/* Zoomed-out lines' images loose (off: exact sizes, as before them, to measure), and how many taken and made new so
 * far (acquire_sized_target). */
static bool g_sized_loose = true;
static int g_sized_taken = 0;
static int g_sized_made = 0;

SceneRenderer::Target *SceneRenderer::acquire_sized_target(int width, int height, bool float_color)
{
  flush_batch();
  g_sized_taken++;
  for (Target *target : sized_targets_) {
    if (!target->in_use && target->float_color == float_color && target->width >= width && target->height >= height) {
      target->in_use = true;
      return target;
    }
  }
  /* Rounded up, so a line a little bigger than the last finds its image. */
  const auto up = [](int v) { return (std::max(v, 1) + 255) / 256 * 256; };
  OANIM_PROFILE("make_target");
  Target *target = new Target;
  gpu::TargetDesc desc;
  desc.width = up(width);
  desc.height = up(height);
  desc.samples = 1;
  desc.direct = true;
  desc.float_color = float_color;
  /* Loose, as a box-sized image is: any spare of its kind as big each way (not much bigger) serves it, and a new one
   * grows over the spares it outgrew. Made exact, a spare was taken again only at its very size, and a line cut to the
   * view asks for another at each zoom or pan step: zoomed in on a test rig's face nearly every render made new ones
   * (541 in 120 wheel ticks), and 322 to 378 spares (1 to 1.3 GB) piled up, the card paging them. */
  desc.loose = g_sized_loose;
  const int64_t made = gpu::targets_made().made;
  target->target = device_->make_target(desc);
  g_sized_made += int(gpu::targets_made().made - made);
  /* All it holds is drawn in (a spare taken may be bigger): the line's pixels are placed by its size. */
  int stored_w = desc.width, stored_h = desc.height;
  device_->target_stored(target->target, stored_w, stored_h);
  device_->target_resize(target->target, stored_w, stored_h);
  target->in_use = true;
  target->float_color = float_color;
  target->single = true;
  target->width = stored_w;
  target->height = stored_h;
  sized_targets_.push_back(target);
  return target;
}

/* Images of part of the canvas on (off for the tests' pictures as before them), and how many taken; of those, how many
 * for a line's stamps or a painted line's picture (draw_dabs, draw_dabs_step), counted apart from layers'. */
static bool g_placed_on = true;
static int g_placed_taken = 0;
static int g_placed_lines = 0;

SceneRenderer::Target *SceneRenderer::acquire_placed_target(const PixelRect &region, bool float_color, bool single,
                                                            bool slots)
{
  const int w = std::max(region.x1 - region.x0, 1), h = std::max(region.y1 - region.y0, 1);
  if (!slots && (!g_placed_on || region.whole || double(w) * double(h) > 0.5 * double(width_) * double(height_))) {
    return acquire_target(float_color, single);
  }
  flush_batch();
  g_placed_taken++;
  single = single && target_samples_ > 1;
  Target *target = nullptr;
  for (Target *t : placed_targets_) {
    int sw = 0, sh = 0;
    if (!t->in_use && t->float_color == float_color && t->single == single) {
      device_->target_stored(t->target, sw, sh);
      if (sw >= w && sh >= h) {
        target = t;
        break;
      }
    }
  }
  if (target) {
    device_->target_resize(target->target, w, h);
  }
  else {
    OANIM_PROFILE("make_target");
    target = new Target;
    gpu::TargetDesc desc;
    /* Rounded up, so the same layer's region a pixel bigger in the next render (another view's, a pan) finds this one
     * among the spares rather than making another. */
    const auto up = [](int v) { return (std::max(v, 1) + 63) / 64 * 64; };
    desc.width = up(w);
    desc.height = up(h);
    desc.samples = single ? 1 : target_samples_;
    desc.direct = single;
    desc.float_color = float_color;
    desc.loose = true;
    target->target = device_->make_target(desc);
    device_->target_resize(target->target, w, h);
    target->float_color = float_color;
    target->single = single;
    target->placed = true;
    placed_targets_.push_back(target);
  }
  device_->target_place(target->target, region.x0, region.y0, width_, height_);
  target->region = region;
  target->in_use = true;
  return target;
}

void SceneRenderer::within(const PixelRect &region, const std::function<void()> &draw)
{
  flush_batch();
  const PixelRect was = scissor_asked_;
  scissor(rect_met(was, region));
  draw();
  flush_batch();
  scissor(was);
}

bool SceneRenderer::prepare_targets(int width, int height, const SceneRenderer *like)
{
  if ((width == width_ && height == height_) || !init()) {
    return true;
  }
  const std::vector<TargetKind> &kinds = target_kinds_.empty() && like ? like->target_kinds_ : target_kinds_;
  /* (Roomy, its own picture, kept between renders, serves the new size while it fits: one fewer of its kind.) */
  int own = 0;
  if (roomy_ && last_output_ && last_output_->target) {
    int w = 0, h = 0;
    device_->target_stored(last_output_->target, w, h);
    own = w >= width && h >= height && double(w) * h <= 4.5 * double(width) * height ? 1 : 0;
  }
  /* Taken as the render would take them (its picture first: render), so one spare isn't counted twice (the picture's,
   * of its exact size, fits a scratch image too), until one is made; then all let go of again. */
  std::vector<gpu::Target> taken;
  bool ready = true;
  for (const bool exact : {true, false}) {
    for (const TargetKind &kind : kinds) {
      if (kind.exact != exact) {
        continue;
      }
      gpu::TargetDesc desc;
      desc.width = width;
      desc.height = height;
      desc.samples = kind.samples;
      desc.direct = kind.samples == 1 && target_samples_ > 1;
      desc.float_color = kind.float_color;
      desc.loose = !kind.exact;
      const bool output_kind = kind.samples == target_samples_ && !kind.float_color && !kind.exact;
      for (int i = output_kind ? own : 0; i < kind.count && ready; i++) {
        const int64_t made = gpu::targets_made().made;
        OANIM_PROFILE("make_target");
        taken.push_back(device_->make_target(desc));
        ready = gpu::targets_made().made == made;
      }
    }
  }
  for (gpu::Target &target : taken) {
    device_->free_target(target);
  }
  return ready;
}

SceneRenderer::ImagesHeld SceneRenderer::images_held() const
{
  ImagesHeld held;
  for (const Target *t : placed_targets_) {
    int w = 0, h = 0;
    device_->target_stored(t->target, w, h);
    held.placed++;
    held.placed_pixels += int64_t(w) * h;
  }
  for (const Target *t : sized_targets_) {
    held.sized++;
    held.sized_pixels += int64_t(t->width) * t->height;
  }
  return held;
}

SceneRenderer::ImagesHeld SceneRenderer::images_held_all()
{
  ImagesHeld all;
  for (const SceneRenderer *r : renderers_all()) {
    const ImagesHeld h = r->images_held();
    all.placed += h.placed;
    all.sized += h.sized;
    all.placed_pixels += h.placed_pixels;
    all.sized_pixels += h.sized_pixels;
  }
  return all;
}

void SceneRenderer::release_target(Target *target)
{
  target->in_use = false;
  /* Its depth and stencil (a depth slot, gpu::depth_slots_set) free for the next image taken. */
  device_->target_depth_give(target->target);
}

void SceneRenderer::free_targets()
{
  for (std::vector<Target *> *list : {&targets_, &sized_targets_, &placed_targets_}) {
    for (Target *target : *list) {
      device_->free_target(target->target);
      delete target;
    }
    list->clear();
  }
  output_ = nullptr;
  last_output_ = nullptr;
}

void SceneRenderer::bind_target(const Target *target)
{
  flush_batch();
  device_->bind_target(target->target);
  bound_ = target;
  /* A partial render's limit holds on this image, or doesn't, by what it is. */
  if (!limit_.whole) {
    scissor(scissor_asked_);
  }
}

void SceneRenderer::resolve(const Target *target)
{
  flush_batch();
  device_->resolve(target->target);
}

/* The pixels of `target` (x0, y0, x1, y1) the corners land in, placed by `to_clip`, a pixel more all round. */
static void corners_box(int r_box[4], const BrushVertex *corners, size_t count, const Transform2D &to_clip, float w,
                        float h)
{
  float2 lo(1e30f, 1e30f), hi(-1e30f, -1e30f);
  for (size_t i = 0; i < count; i++) {
    const float2 p = to_clip.apply(float2(corners[i].x, corners[i].y));
    lo = float2(std::min(lo.x, p.x), std::min(lo.y, p.y));
    hi = float2(std::max(hi.x, p.x), std::max(hi.y, p.y));
  }
  r_box[0] = int(std::floor((lo.x + 1.0f) * 0.5f * w)) - 1;
  r_box[1] = int(std::floor((lo.y + 1.0f) * 0.5f * h)) - 1;
  r_box[2] = int(std::ceil((hi.x + 1.0f) * 0.5f * w)) + 1;
  r_box[3] = int(std::ceil((hi.y + 1.0f) * 0.5f * h)) + 1;
}

SceneRenderer::Target *SceneRenderer::line_copy(const Target *line)
{
  return line->width > 0  ? acquire_sized_target(line->width, line->height, line->float_color)
         : line->placed   ? acquire_placed_target(line->region, line->float_color, line->single)
                          : acquire_target(line->float_color, line->single);
}

void SceneRenderer::copy_line(const Target *from, const Target *to, const int box[4])
{
  flush_batch();
  device_->copy_part(from->target, to->target, box[0], box[1], box[2], box[3], box[0], box[1]);
}

void SceneRenderer::stamps_box(const Target *target, const BrushVertex *list, size_t count, const Transform2D &to_clip,
                               int r_box[4]) const
{
  /* A stamp's corners tl, tr, br, (tl, br,) bl: four of its six. */
  float2 lo(1e30f, 1e30f), hi(-1e30f, -1e30f);
  for (size_t k = 0; k + 6 <= count; k += 6) {
    for (const size_t c : {k, k + 1, k + 2, k + 5}) {
      const float2 p(list[c].x, list[c].y);
      lo = float2(std::min(lo.x, p.x), std::min(lo.y, p.y));
      hi = float2(std::max(hi.x, p.x), std::max(hi.y, p.y));
    }
  }
  /* Its document box through to_clip (a turn or a shear moves the corners: all four of the box's). */
  const BrushVertex corners[4] = {{lo.x, lo.y}, {hi.x, lo.y}, {lo.x, hi.y}, {hi.x, hi.y}};
  corners_box(r_box, corners, 4, to_clip, float(target->width > 0 ? target->width : width_),
              float(target->height > 0 ? target->height : height_));
}

void SceneRenderer::clear(const Color &color)
{
  flush_batch();
  const float premultiplied[4] = {color.r * color.a, color.g * color.a, color.b * color.a, color.a};
  device_->clear(premultiplied);
  bound_->fan_dirty = false;
  bound_->depth_levels.clear();
}

void SceneRenderer::clear_within(const PixelRect &rect, const Color &color)
{
  flush_batch();
  scissor(rect);
  clear(color);
  scissor(PixelRect());
}

static uint64_t hash_mix(uint64_t h, uint64_t v);
static uint64_t hash_color(uint64_t h, const Color &c);
static uint64_t hash_transform(uint64_t h, const Transform2D &t);

unsigned int SceneRenderer::render(const Document &doc, int width, int height, const Transform2D &document_to_pixels,
                                   int quality, int samples, const Color *background)
{
  const auto started = std::chrono::steady_clock::now();
  const bool stats = g_stats_on;
  traced_lines_redraw_begin();
  traced_paper_frame_set(float(doc.width) / float(std::max(doc.height, 1)),
                         2.0f / float(std::max(doc.height, 1)));
  if (stats) {
    for (auto &ns : g_stat_ns) {
      ns = 0;
    }
    g_stat_made = 0;
  }
  /* Every layer a rig moves asks for its pose: worked out once for the whole render. */
  const ArmaturePoseCacheScope pose_cache;
  /* Every layer drawn looks up its parents, masks and bones: by an index, not a search of the tree. */
  const LayerIndexScope layer_index(doc);
  const LayerTransformScope layer_transforms(doc);
  quality_ = std::clamp(quality, 1, 64);
  if (!init() || width <= 0 || height <= 0) {
    return 0;
  }
  /* Stamps let go (a Custom falloff edited on) take their textures with them. */
  {
    std::vector<uint64_t> dropped;
    brush_tip_images_dropped(dropped_cursor_, dropped);
    for (const uint64_t id : dropped) {
      if (auto it = brush_textures_.find(id); it != brush_textures_.end()) {
        device_->free_texture(it->second);
        brush_textures_.erase(it);
      }
    }
  }
  /* The viewport's margin: the image is drawn that much bigger all round, the part asked for in its middle. A render
   * asked for within the last one's margin (a pan) draws in the last one's place, so the layer runs' images, made in
   * it, hold. */
  asked_width_ = width;
  asked_height_ = height;
  Transform2D to_pixels = document_to_pixels;
  if (overscan_ && background == nullptr) {
    const int margin = std::max(width, height) / 8;
    const bool kept = margin == margin_ && width + 2 * margin == width_ && height + 2 * margin == height_ &&
                      pan_to(width, height, document_to_pixels);
    if (!kept) {
      margin_ = margin;
      to_pixels = Transform2D::translate({float(margin), float(margin)}) * document_to_pixels;
      uv_[0] = float(margin) / float(width + 2 * margin);
      uv_[1] = float(margin) / float(height + 2 * margin);
      uv_[2] = float(margin + width) / float(width + 2 * margin);
      uv_[3] = float(margin + height) / float(height + 2 * margin);
    }
    else {
      to_pixels = document_to_pixels_;
    }
    width += 2 * margin_;
    height += 2 * margin_;
  }
  else {
    margin_ = 0;
    uv_[0] = uv_[1] = 0.0f;
    uv_[2] = uv_[3] = 1.0f;
  }
  /* 1, 2, 4, 8 or 16 samples, no more than the GPU offers. */
  int use = 1;
  while (use * 2 <= std::min({samples, device_->caps().max_samples, 16})) {
    use *= 2;
  }
  samples_ = use;
  /* Offscreen images all match the image size and sample count; rebuild them when they change. */
  if (width != width_ || height != height_ || use != target_samples_) {
    /* Roomy (set_roomy), a smaller canvas keeps the runs' images and depth-stencil while it fits in them: their
     * pictures go (drawn at the old size), the images wait for make_run_image. */
    if (roomy_ && use == target_samples_ && run_depth_stencil_ && width <= run_stored_width_ &&
        height <= run_stored_height_ &&
        double(run_stored_width_) * run_stored_height_ <= 4.5 * double(width) * double(height))
    {
      runs_let_go();
    }
    else {
      free_runs();
    }
    free_targets();
    width_ = width;
    height_ = height;
    target_samples_ = use;
  }
  for (std::vector<Target *> *list : {&targets_, &sized_targets_, &placed_targets_}) {
    for (Target *target : *list) {
      target->in_use = false;
    }
  }
  document_to_pixels_ = to_pixels;
  final_render_ = background != nullptr;
  gpu_geometry_ = doc.shading.gpu_geometry;
  required_stencil_ = 0;
  depth_required_ = 0;
  line_free_stencil_ = 0;
  edge_free_stencil_ = 0;
  fill_free_stencil_ = 0;
  mask_clauses_.clear();
  step_masks_.clear();
  masks_outer_.clear();
  coverage_test_ = 0;
  mask_pass_ = {};

  device_->set_timing(stats);
  device_->begin();
  paint_ = color_state(0);

  /* Only the view changed since the last render (the caller's stamp of everything else the same, and the settings):
   * every drawing's evaluation and its key's view-independent part are kept from it. Otherwise worked out anew. */
  const auto mix = [](uint64_t h, uint64_t v) { return (h ^ (v + 0x9e3779b97f4a7c15ull + (h << 6) + (h >> 2))); };
  const uint64_t memo_stamp =
      content_stamp_ == 0 ? 0
                          : mix(mix(content_stamp_, uint64_t(quality_) | uint64_t(samples_) << 8 |
                                                        uint64_t(gpu_geometry_) << 16 | uint64_t(final_render_) << 17),
                                mix(mask_preview_layer_, brushes_generation())) | 1;
  content_stamp_ = 0;
  if (memo_stamp == 0 || memo_stamp != memo_stamp_) {
    evaluated_.clear();
    key_memo_.clear();
  }
  memo_stamp_ = memo_stamp;
  drawn_.clear();
  drew_nothing_.clear();
  regions_[0].clear();
  regions_[1].clear();
  deferred_.clear();
  /* (A clean step's below: as it was.) */
  std::unordered_map<uint64_t, uint64_t> drawn_before;
  drawn_before.swap(drawn_signature_);
  signature_memo_.clear();
  signature_open_.clear();
  signature_low_ = SIZE_MAX;
  complete_ = true;
  render_serial_++;
  render_start_ = std::chrono::steady_clock::now();
  /* Stamps made in the background since the last render (stamps_ask) taken in; those still being made for a zoom
   * left behind let go of. */
  stamps_waiting_.clear();
  waiting_only_ = true;
  uploaded_ = 0;
  if (zooming_) {
    ahead_->moved++;
  }
  {
    const std::lock_guard<std::mutex> lock(ahead_->mutex);
    if (!ahead_->made.empty()) {
      const std::lock_guard<std::mutex> hold(line_dabs_mutex_);
      for (auto &[key, dabs] : ahead_->made) {
        dabs->used = render_serial_;
        line_dabs_.emplace(key, std::move(dabs));
      }
      ahead_->made.clear();
    }
  }
  /* A viewport render may draw only what changed over the last one's image (only the
   * stale tiles, and a vector layer only over a line's box): its image, view and settings the same,
   * everything in it drawn as it is, and nothing drawn outside the layers' steps (media in front). */
  limit_ = PixelRect();
  partial_ = false;
  std::fill(std::begin(partial_box_), std::end(partial_box_), 0);
  whole_reason_ = "";
  changed_list_.clear();
  /* The page only where a layer mixes with it: its colour changes nothing else here. */
  const std::vector<const Layer *> flat = document_layers_flat(doc);
  const bool page_seen = over_page_ && background == nullptr && !doc.render_transparent &&
                         std::any_of(flat.begin(), flat.end(), [](const Layer *l) { return l->blend_mode > 0; });
  page_ = page_seen ? Color{doc.background.r, doc.background.g, doc.background.b, 1.0f} : Color{0.0f, 0.0f, 0.0f, 0.0f};
  /* The shading mode too: Solid and Rendered lay the same stamps and shapes differently (set_solid, set_glaze_plain),
   * so a partial render after a switch would find nothing changed and redraw nothing. */
  const uint64_t settings =
      mix(mix(uint64_t(quality_) | uint64_t(samples_) << 8 | uint64_t(gpu_geometry_) << 16 |
                            uint64_t(show_guides_) << 17 | uint64_t(solid_) << 19 |
                            uint64_t(solid_ && solid_line_art_) << 20 | uint64_t(glaze_plain_) << 21 |
                            uint64_t(paint_light_) << 22,
                        brushes_generation()),
               mix(mix(mask_preview_layer_, ghosts_.look), page_.a > 0.0f ? hash_color(1, page_) : 0));
  const bool may_partial =
      interactive_ && !final_render_ && mask_preview_layer_ == 0 && last_output_ && last_complete_ &&
      settings == last_settings_ && std::memcmp(&document_to_pixels_, &last_to_pixels_, sizeof(Transform2D)) == 0 &&
      std::none_of(flat.begin(), flat.end(), [](const Layer *l) { return l->is_media() && l->media.in_front; });
  if (interactive_ && !final_render_) {
    whole_reason_ = mask_preview_layer_ != 0                                   ? "a mask previewed" :
                    !last_output_                                              ? "no image before" :
                    !last_complete_                                            ? "the image before wasn't whole" :
                    settings != last_settings_                                 ? "settings or brushes changed" :
                    std::memcmp(&document_to_pixels_, &last_to_pixels_, sizeof(Transform2D)) != 0 ? "the view moved" :
                    !may_partial                                               ? "media in front" :
                                                                                 "";
  }
  if (may_partial) {
    last_output_->in_use = true;
    output_ = last_output_;
  }
  else {
    output_ = acquire_output();
  }
  bind_target(output_);
  const bool in_runs = interactive_ && !final_render_ && device_->caps().sample_shading && samples_ > 1 &&
                      mask_preview_layer_ == 0 && layer_runs_ && device_->has_sample_texture(output_->target);
  std::vector<DrawStep> steps;
  std::vector<char> clean;
  skip_prepare_.clear();
  if (in_runs) {
    steps = steps_of(doc, doc.layers);
    clean = clean_steps(doc, steps, runs_view());
    if (ghosts_.look != last_ghosts_) {
      std::fill(clean.begin(), clean.end(), char(0));
    }
    for (size_t i = 0; i < steps.size(); i++) {
      if (clean[i]) {
        skip_prepare_.insert(steps[i].layer->id);
        /* Not drawn again, so as drawn last time: a layer masking another (masks_signature) signs the same whether it
         * was clean or drawn, rather than as its drawing as it is now, which would make the masked step look changed
         * every other render. */
        if (const auto it = drawn_before.find(steps[i].layer->id); it != drawn_before.end()) {
          drawn_signature_.insert(*it);
        }
      }
    }
  }
  /* Playback's frame cache (set_frame_cache): the image's key, everything it is drawn from, worked out once the
   * drawings are found (their signatures are their tessellations' keys) and before any is made. */
  cached_ = false;
  frame_key_ = 0;
  const bool keyed =
      interactive_ && !final_render_ && background == nullptr && mask_preview_layer_ == 0 && frame_cache_;
  if (keyed && !in_runs) {
    steps = steps_of(doc, doc.layers);
  }
  ghosts_under_ = nullptr;
  if (ghosts_.texture != 0) {
    if (!in_runs && !keyed) {
      steps = steps_of(doc, doc.layers);
    }
    const std::function<bool(const Layer &)> holds = [&](const Layer &layer) {
      return std::find(ghosts_.layers.begin(), ghosts_.layers.end(), layer.id) != ghosts_.layers.end() ||
             std::any_of(layer.children.begin(), layer.children.end(), holds);
    };
    const auto at = std::find_if(steps.begin(), steps.end(), [&](const DrawStep &s) { return holds(*s.layer); });
    ghosts_under_ = at != steps.end() ? at->layer : nullptr;
    ghosts_step_ = at != steps.end() ? draw_step_id(*at) : 0;
  }
  const auto frame_key = [&] {
    uint64_t k = hash_mix(hash_mix(settings, uint64_t(uint32_t(width_)) | uint64_t(uint32_t(height_)) << 32),
                          uint64_t(uint32_t(doc.width)) | uint64_t(uint32_t(doc.height)) << 32);
    k = hash_transform(k, document_to_pixels_);
    for (const DrawStep &step : steps) {
      k = hash_mix(k, step_signature(doc, step));
    }
    for (const Layer *l : flat) {
      if (l->is_media() && l->media.in_front && layer_shown_through_parents(doc, *l)) {
        k = hash_mix(k, layer_signature(doc, *l));
      }
    }
    return k | 1;
  };
  const auto prepare_start = std::chrono::steady_clock::now();
  prepare_drawings(doc, keyed ? std::function<bool()>([&] {
    frame_key_ = frame_key();
    cached_ = frame_cache_(frame_key_);
    return cached_;
  })
                              : std::function<bool()>());
  const double prepare_ms =
      std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - prepare_start).count();
  const auto push_stats = [&] {
    RenderStats r;
    r.width = width_;
    r.height = height_;
    r.final_render = final_render_;
    r.cpu_ms = std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - started).count();
    r.prepare_ms = prepare_ms;
    const auto ms = [](Stat s) { return double(g_stat_ns[s].load()) / 1e6; };
    r.evaluate_ms = ms(STAT_EVALUATE);
    r.make_ms = ms(STAT_MAKE);
    r.mask_make_ms = ms(STAT_MAKE_MASK);
    r.outline_ms = ms(STAT_OUTLINE);
    r.earcut_ms = ms(STAT_EARCUT);
    r.fan_ms = ms(STAT_FAN);
    r.stroke_ms = ms(STAT_STROKE);
    r.drawings_made = g_stat_made;
    r.partial = partial_;
    std::copy(std::begin(partial_box_), std::end(partial_box_), r.partial_box);
    r.whole_reason = whole_reason_;
    r.changed = changed_list_;
    r.cached = cached_;
    r.frame = doc.frame_current;
    r.key = frame_key_;
    r.kinds = device_->timings();
    for (const gpu::Timing &t : r.kinds) {
      r.gpu_ms += t.gpu_ms;
    }
    const std::lock_guard<std::mutex> lock(g_stats_mutex);
    if (g_stats.size() >= 10000) {
      g_stats.erase(g_stats.begin());
    }
    g_stats.push_back(std::move(r));
  };
  if (cached_) {
    /* Nothing drawn: the last image drawn, its signatures and its runs stay as they were, for the next render to draw
     * over (partial renders diff against them). Every layer counts as changed next time (clean_steps would take a
     * layer's signature from the last drawn render as this frame's). */
    seen_revisions_.clear();
    output_ = last_output_;
    whole_reason_ = "";
    targets_give_back();
    device_->end();
    if (stats) {
      push_stats();
    }
    return 0;
  }
  /* What's left to make one at a time (brushed lines, masks' shapes) has its own time: only making counts, so each
   * render makes some however long drawing the rest takes. */
  made_ms_ = 0.0;
  bounds_begun_.clear();
  /* Each step's signature, to see which changed (not when the view has just moved: draw_layers_in_runs). */
  std::vector<uint64_t> signatures;
  rests_now_.clear();
  if (in_runs && runs_view() == last_view_) {
    signatures.resize(steps.size());
    rests_now_.resize(steps.size());
    const bool rests_known = last_rests_.size() == steps.size();
    for (size_t i = 0; i < steps.size(); i++) {
      signatures[i] = clean[i] ? last_signatures_[i] : step_signature(doc, steps[i]);
      rests_now_[i] = clean[i] && rests_known ? last_rests_[i] : step_rest_signature(doc, steps[i]);
    }
  }
  PixelRect changed;
  if (may_partial && signatures.empty()) {
    whole_reason_ = in_runs ? "the view just moved" : "no layer runs";
  }
  if (may_partial && !signatures.empty() && changed_region(doc, steps, signatures, &changed)) {
    partial_ = true;
    limit_ = changed;
    partial_box_[0] = changed.x0;
    partial_box_[1] = changed.y0;
    partial_box_[2] = changed.x1;
    partial_box_[3] = changed.y1;
  }
  bind_target(output_);
  scissor(PixelRect());
  clear(background && !clear_background_ ? Color{background->r, background->g, background->b, 1.0f} : Color{0, 0, 0, 0});
  if (partial_ && (changed.x0 >= changed.x1 || changed.y0 >= changed.y1)) {
    /* Nothing changed: the image as it is. */
  }
  else if (in_runs) {
    draw_layers_in_runs(doc, steps, clean, std::move(signatures), partial_);
  }
  else {
    free_runs();
    last_layers_.clear();
    draw_layers(doc, doc.layers, Transform2D(), output_, 1.0f);
  }
  if (!ghosts_under_ && !(partial_ && (changed.x0 >= changed.x1 || changed.y0 >= changed.y1))) {
    draw_ghosts(output_);
  }
  last_ghosts_ = ghosts_.look;
  /* Media layers In Front: over everything, unmasked. */
  required_stencil_ = 0;
  depth_required_ = 0;
  for (const Layer *l : document_layers_flat(doc)) {
    if (l->is_media() && l->media.in_front && layer_shown_through_parents(doc, *l)) {
      use_color_stencil();
      draw_media(doc, *l, layer_world_transform(doc, l->id),
                 layer_opacity_through_parents(doc, *l));
    }
  }
  if (const Layer *previewed = background ? nullptr : layer_find(doc, mask_preview_layer_)) {
    draw_mask_preview(doc, *previewed);
  }
  /* (A partial render's part alone: the rest of the image is the last one's.) */
  bind_target(output_);
  scissor(PixelRect());
  resolve(output_);
  limit_ = PixelRect();
  scissor(PixelRect());
  const bool viewport = interactive_ && !final_render_ && background == nullptr;
  last_output_ = viewport ? output_ : nullptr;
  last_complete_ = complete_;
  last_to_pixels_ = document_to_pixels_;
  last_settings_ = settings;
  targets_give_back();
  device_->end();
  if (stats) {
    push_stats();
  }
  /* Drawings no render has used for a while (another zoom, a drawing since changed) go, with their
   * buffers. */
  std::erase_if(chunks_, [this](auto &item) {
    if (item.second.used + 120 >= render_serial_) {
      return false;
    }
    device_->free_mesh(item.second.mesh);
    return true;
  });
  std::erase_if(shapes_kept_, [this](auto &item) { return item.second.used + 120 < render_serial_; });
  /* Tiles drawn since replaced (painted over, undone) go soon: a stroke makes new ones every frame. */
  std::erase_if(raster_textures_, [this](auto &item) {
    if (item.second.used + 4 >= render_serial_) {
      return false;
    }
    device_->free_texture(item.second.texture);
    return true;
  });
  /* A line being drawn is another every frame: the ones before it aren't seen again, and 120 of a long one's stamps held
   * hundreds of megabytes. */
  const uint64_t drawings_kept = stream_stamps_ ? 1 : 120;
  std::erase_if(tessellated_, [this, drawings_kept](auto &item) {
    if (item.second.used + drawings_kept >= render_serial_) {
      return false;
    }
    for (PaintStep &step : item.second.steps) {
      free_step(step);
    }
    return true;
  });
  /* The brushes or papers changed (a paper the iPad was sent after its layers): what this render didn't use was made
   * with the old ones and is let go now, not after a while (renders are seldom at rest, and a big drawing's stamps
   * held twice ran an iPad out of memory). */
  const bool brushes_changed = pruned_generation_ != brushes_generation();
  pruned_generation_ = brushes_generation();
  if (brushes_changed) {
    std::erase_if(tessellated_, [this](auto &item) {
      if (item.second.used == render_serial_) {
        return false;
      }
      for (PaintStep &step : item.second.steps) {
        free_step(step);
      }
      return true;
    });
  }
  {
    /* Lines no drawing kept holds any more, unused a while. */
    const std::lock_guard<std::mutex> lock(line_dabs_mutex_);
    std::erase_if(line_dabs_, [this, brushes_changed](auto &item) {
      if (item.second.use_count() > 1 ||
          (item.second->used + 120 >= render_serial_ && !(brushes_changed && item.second->used != render_serial_)))
      {
        return false;
      }
      for (gpu::Mesh &mesh : item.second->meshes) {
        device_->free_mesh(mesh);
      }
      return true;
    });
  }
  return device_->native_texture(output_->target);
}

bool SceneRenderer::read_pixels(std::vector<uint8_t> &r_rgba, int *r_width, int *r_height)
{
  flush_batch();
  if (!output_) {
    return false;
  }
  const size_t row = size_t(width_) * 4;
  std::vector<uint8_t> bottom_up;
  device_->read_pixels(output_->target, bottom_up);
  r_rgba.resize(bottom_up.size());
  for (int y = 0; y < height_; y++) {
    std::copy_n(bottom_up.data() + size_t(height_ - 1 - y) * row, row, r_rgba.data() + size_t(y) * row);
  }
  *r_width = width_;
  *r_height = height_;
  return true;
}

bool SceneRenderer::read_pixels_straight(std::vector<uint8_t> &r_rgba, int *r_width, int *r_height)
{
  if (!read_pixels(r_rgba, r_width, r_height)) {
    return false;
  }
  for (size_t i = 0; i + 3 < r_rgba.size(); i += 4) {
    const int a = r_rgba[i + 3];
    for (size_t k = i; a != 0 && a != 255 && k < i + 3; k++) {
      r_rgba[k] = uint8_t(std::min(255, (r_rgba[k] * 255 + a / 2) / a));
    }
  }
  return true;
}

bool SceneRenderer::read_pixels_begin(int shrink)
{
  flush_batch();
  if (!output_) {
    return false;
  }
  device_->read_pixels_begin(output_->target, shrink);
  return true;
}

bool SceneRenderer::read_pixels_take(std::vector<uint8_t> &r_rgba, int *r_width, int *r_height)
{
  return device_->read_pixels_take(r_rgba, r_width, r_height);
}

unsigned SceneRenderer::paint_required(Paint paint) const
{
  return required_stencil_ & ~(paint == Paint::Fill  ? fill_free_stencil_ :
                               paint == Paint::Edges ? edge_free_stencil_ :
                                                       line_free_stencil_);
}

void SceneRenderer::use_color_stencil(Paint paint)
{
  paint_ = color_state(paint_required(paint), depth_required_);
  paint_as_ = paint;
}

void SceneRenderer::stencil_fill(unsigned bit, bool set)
{
  if (dry_masks_) {
    return;
  }
  flush_batch();
  gpu::Draw draw;
  draw.state = stencil_state(gpu::Compare::Always, set ? bit : 0u, bit, bit, gpu::StencilOp::Replace);
  draw.count = 3;
  device_->draw(draw);
  if (bit & WINDING_BITS) {
    bound_->fan_dirty = set || (bound_->fan_dirty && (bit & WINDING_BITS) != WINDING_BITS);
  }
}

std::set<uint64_t> local_view_layers(const Document &doc, const std::vector<uint64_t> &ids)
{
  std::set<uint64_t> local_view_;
  for (const uint64_t id : ids) {
    const Layer *layer = layer_find(doc, id);
    if (!layer) {
      continue;
    }
    const auto inside = [&](auto &&self, const Layer &l) -> void {
      local_view_.insert(l.id);
      for (const Layer &child : l.children) {
        self(self, child);
      }
    };
    inside(inside, *layer);
    for (const Layer *p = layer_parent(const_cast<Document &>(doc), id); p; p = layer_parent(const_cast<Document &>(doc), p->id)) {
      local_view_.insert(p->id);
    }
  }
  return local_view_;
}

void SceneRenderer::set_stream_stamps(bool on)
{
  stream_stamps_ = on;
  if (on && !traced_memo_) {
    traced_memo_ = traced_line_memo_new();
    paint_memo_ = traced_paint_memo_new();
  }
  else if (!on) {
    traced_memo_.reset();
    paint_memo_.reset();
    live_kept_free();
    live_dabs_.clear();
  }
}

std::shared_ptr<SceneRenderer::SharedDabs> SceneRenderer::live_dabs_take()
{
  const std::lock_guard<std::mutex> lock(line_dabs_mutex_);
  for (std::shared_ptr<SharedDabs> &spare : live_dabs_) {
    if (spare.use_count() == 1) {
      return spare;
    }
  }
  live_dabs_.push_back(std::make_shared<SharedDabs>());
  return live_dabs_.back();
}

void SceneRenderer::live_kept_free()
{
  for (Target *image : {live_kept_.image, live_kept_.work}) {
    if (image) {
      flush_batch();
      if (bound_ == image) {
        bound_ = nullptr;
      }
      device_->free_target(image->target);
      delete image;
    }
  }
  live_kept_ = LiveKept();
}

const std::set<uint64_t> *SceneRenderer::layers_drawn() const
{
  return final_render_ || local_view_.empty() ? nullptr : &local_view_;
}

void SceneRenderer::set_local_view(const Document &doc, const std::vector<uint64_t> &ids)
{
  local_view_ = local_view_layers(doc, ids);
}

void SceneRenderer::set_force_shown(const Document &doc, uint64_t id)
{
  force_shown_.clear();
  Document &d = const_cast<Document &>(doc);
  const Layer *layer = id ? layer_find(d, id) : nullptr;
  if (!layer) {
    return;
  }
  for (const Layer *p = layer_parent(d, id); p; p = layer_parent(d, p->id)) {
    force_shown_.insert(p->id);
  }
  /* Inside it, switches show their own picks. */
  const auto add = [&](auto &&self, const Layer &l) -> void {
    force_shown_.insert(l.id);
    for (const Layer &c : l.children) {
      if (!l.is_switch() || c.id == l.switch_shown) {
        self(self, c);
      }
    }
  };
  add(add, *layer);
}

bool SceneRenderer::shown(const Layer &layer) const
{
  /* An Alpha Mask's masking layer is drawn shown or hidden (a mask shape is often kept hidden), as a switch shows. */
  if (alpha_source_pass_) {
    if (alpha_left_out_ && std::find(alpha_left_out_->begin(), alpha_left_out_->end(), layer.id) != alpha_left_out_->end()) {
      return false;
    }
    return final_render_ ? !layer.switched_out : !layer.edit_out;
  }
  if (!force_shown_.empty() && force_shown_.contains(layer.id)) {
    return layer.visible && !layer.patch_shape;
  }
  if (!final_render_ && !local_view_.empty() && !local_view_.contains(layer.id)) {
    return false;
  }
  /* A layer not rendered is a guide: in the viewport only while it shows guides (its overlays). */
  /* The viewport shows a hidden switch child being edited; a render the switches' picks. */
  const bool visible = !layer.patch_shape && (final_render_ ? layer.shown_in_render() : layer.shown());
  return visible && (layer.render_visible || (!final_render_ && show_guides_));
}

bool SceneRenderer::layer_shown_through_parents(const Document &doc, const Layer &layer) const
{
  for (const Layer *l = &layer; l; l = layer_parent(const_cast<Document &>(doc), l->id)) {
    if (!shown(*l) || l->opacity <= 0.0f) {
      return false;
    }
  }
  return true;
}

float SceneRenderer::layer_opacity_through_parents(const Document &doc, const Layer &layer) const
{
  float opacity = 1.0f;
  for (const Layer *l = &layer; l; l = layer_parent(const_cast<Document &>(doc), l->id)) {
    opacity *= l->opacity;
  }
  return opacity;
}

/* The piece being drawn (DrawStep::pieces), null while anything else is. */
static thread_local const DrawStep *g_piece_step = nullptr;

namespace {
/* While it lives, a step's pieces are what its layers are masked for, and it is the piece drawn. */
class StepScope {
 public:
  explicit StepScope(const DrawStep &step)
      : pieces_(step.pieces), was_(std::exchange(g_piece_step, step.pieces.empty() ? nullptr : &step))
  {
  }
  ~StepScope()
  {
    g_piece_step = was_;
  }
  StepScope(const StepScope &) = delete;
  StepScope &operator=(const StepScope &) = delete;

 private:
  MaskPiecesScope pieces_;
  const DrawStep *was_;
};
}  // namespace

/* The layers cut to their Alpha Mask area's parts (AreaParts::trims) are masked, by themselves, with masks or none. */
static void area_steps_masked(std::vector<DrawStep> &steps);

std::vector<DrawStep> SceneRenderer::steps_of(const Document &doc, const std::vector<Layer> &layers) const
{
  /* (In a masking layer's picture, each layer in its own place: what it lies on may be outside it.) */
  std::vector<DrawStep> steps = draw_order_steps(doc, layers, [this](const Layer &l) { return shown(l); },
                                                 alpha_source_pass_ ? DrawPieces::None :
                                                 final_render_      ? DrawPieces::Render :
                                                                      DrawPieces::Viewport);
  area_steps_masked(steps);
  return steps;
}

bool SceneRenderer::ghosts_before(const DrawStep &step) const
{
  return step.layer == ghosts_under_ && draw_step_id(step) == ghosts_step_;
}

void SceneRenderer::draw_layers(const Document &doc, const std::vector<Layer> &layers, const Transform2D & /*parent*/,
                                Target *target, float opacity)
{
  /* Bottom first, in Draw Order, each with the masks of it and the groups holding it. */
  const std::vector<DrawStep> steps = steps_of(doc, layers);
  const unsigned outer_required = required_stencil_, outer_line_free = line_free_stencil_,
                 outer_edge_free = edge_free_stencil_, outer_fill_free = fill_free_stencil_,
                 outer_depth = depth_required_;
  const std::vector<const Layer *> outer_step = step_masks_;
  for (const DrawStep &step : steps) {
    if (&layers == &doc.layers && !alpha_source_pass_ && ghosts_before(step)) {
      draw_ghosts(target);
    }
    const StepScope scope(step);
    if (masks_outer_.empty()) {
      step_masks_ = step.masked;
      required_stencil_ = outer_required | apply_masks(doc, step.masked);
      depth_required_ = std::max(outer_depth, applied_depth_);
      line_free_stencil_ = outer_line_free | applied_line_free_;
      edge_free_stencil_ = outer_edge_free | applied_edge_free_;
      fill_free_stencil_ = outer_fill_free | applied_fill_free_;
    }
    else {
      /* Inside a group drawn whole on this target: its masks first, as held (the same levels, kept), then the
       * layer's own after them. */
      step_masks_ = masks_outer_;
      step_masks_.insert(step_masks_.end(), step.masked.begin(), step.masked.end());
      required_stencil_ = apply_masks(doc, step_masks_);
      depth_required_ = applied_depth_;
      line_free_stencil_ = applied_line_free_;
      edge_free_stencil_ = applied_edge_free_;
      fill_free_stencil_ = applied_fill_free_;
    }
    draw_layer(doc, *step.layer, Transform2D(), target, opacity * step.opacity);
  }
  step_masks_ = outer_step;
  required_stencil_ = outer_required;
  depth_required_ = outer_depth;
  line_free_stencil_ = outer_line_free;
  edge_free_stencil_ = outer_edge_free;
  fill_free_stencil_ = outer_fill_free;
}

void SceneRenderer::draw_ghosts(Target *target)
{
  if (ghosts_.texture == 0) {
    return;
  }
  flush_batch();
  bind_target(target);
  const float w = float(ghosts_.width), h = float(ghosts_.height);
  gpu::Draw draw;
  draw.state = color_state(0);
  draw.state.program = gpu::Program::Media;
  draw.to_clip = to_clip(ghosts_.to_document);
  draw.stream_layout = gpu::Layout::Brush;
  draw.count = 6;
  /* Made for this view: each pixel read whole. */
  const Transform2D to_pixels = document_to_pixels_ * ghosts_.to_document;
  const auto whole = [](float v) { return std::abs(v - std::round(v)) < 1e-2f; };
  draw.pixel_exact = std::abs(to_pixels.a - 1.0f) < 1e-5f && std::abs(to_pixels.d - 1.0f) < 1e-5f &&
                     std::abs(to_pixels.b) < 1e-6f && std::abs(to_pixels.c) < 1e-6f && whole(to_pixels.tx) &&
                     whole(to_pixels.ty);
  const BrushVertex v[6] = {{0, 0, 0, 0, 1, 1, 1, 1}, {w, 0, 1, 0, 1, 1, 1, 1}, {w, h, 1, 1, 1, 1, 1, 1},
                            {0, 0, 0, 0, 1, 1, 1, 1}, {w, h, 1, 1, 1, 1, 1, 1}, {0, h, 0, 1, 1, 1, 1, 1}};
  draw.texture = device_->texture_borrow(ghosts_.texture);
  draw.stream = v;
  draw.stream_bytes = sizeof(v);
  device_->draw(draw);
}

void SceneRenderer::draw_step(const Document &doc, const DrawStep &step, Target *target)
{
  if (!alpha_source_pass_ && ghosts_before(step)) {
    draw_ghosts(target);
  }
  const StepScope scope(step);
  step_masks_ = step.masked;
  required_stencil_ = apply_masks(doc, step.masked);
  depth_required_ = applied_depth_;
  line_free_stencil_ = applied_line_free_;
  edge_free_stencil_ = applied_edge_free_;
  fill_free_stencil_ = applied_fill_free_;
  draw_layer(doc, *step.layer, Transform2D(), target, step.opacity);
  step_masks_.clear();
  required_stencil_ = 0;
  depth_required_ = 0;
  line_free_stencil_ = 0;
  edge_free_stencil_ = 0;
  fill_free_stencil_ = 0;
}

/* The masking layer being drawn for an Alpha Mask: it masks under its own masks, but not cut by its own Clip to Below, which
 * says how it shows (0: none). */
static thread_local uint64_t g_clip_aside = 0;

namespace {
/* Which parts of its vector layers an Alpha Mask's area is made of (its step's Mask With, Fill Every Shape and Grow);
 * its other layers count as drawn. Fills end at their lines' inner edge. */
struct AreaParts {
  bool fills_only = false;
  bool strokes_only = false;
  bool filled = false;
  float grow = 0.0f;
  bool operator==(const AreaParts &) const = default;
  AreaParts() = default;
  explicit AreaParts(const MaskStep &s)
      : fills_only(s.fills_only), strokes_only(s.strokes_only), filled(s.filled && !s.strokes_only), grow(s.grow)
  {
  }
  /* Whether something is cut away from what is drawn: worked out in the stencil, as a Shape Mask's (cards_of). */
  bool trims() const { return fills_only || grow < 0.0f; }
};
}  // namespace

/* Those of the masking layer being drawn for an Alpha Mask: null as drawn. */
static thread_local const AreaParts *g_area = nullptr;
/* Whether a masking layer's picture for an Alpha Mask is being drawn, its parts or all of it. */
static thread_local bool g_in_mask_picture = false;

static bool area_takes(const Layer &layer)
{
  return g_area && !layer.is_group() && layer.has_shapes() && !layer.is_gradient();
}

static bool clip_pictured(const Document &doc, const Layer &layer, bool stamp_alpha);
static bool piece_on_pictured(const Document &doc, const Layer &layer, bool render, bool stamp_alpha);
static std::vector<LayerMask> alpha_cards_pictured(const Document &doc, const Layer &layer, bool render,
                                                    bool stamp_alpha);

static void area_steps_masked(std::vector<DrawStep> &steps)
{
  if (!g_area || !g_area->trims()) {
    return;
  }
  for (DrawStep &step : steps) {
    if (area_takes(*step.layer) && (step.masked.empty() || step.masked.back() != step.layer)) {
      step.masked.push_back(step.layer);
    }
  }
}

void SceneRenderer::draw_layer(const Document &doc, const Layer &layer, const Transform2D & /*parent*/, Target *target,
                               float opacity)
{
  if (!shown(layer) || layer.opacity <= 0.0f) {
    return;
  }
  /* Line: Under's lines: pictures and gradients have none. */
  if (lines_only_ && (layer.is_media() || layer.is_raster() || layer.is_gradient())) {
    return;
  }
  /* Where the layer is, bones included: a Parent Bone (its own, or a group's above it) moves it,
   * as everything else that places layers sees it. */
  const Transform2D transform = layer_world_transform(doc, layer.id);
  const float layer_opacity = opacity * layer.opacity;

  /* A blend mode: the layer drawn into an image of its own (a group as one, its layers put together Normally), then
   * laid on what is under it by the mode. Its masks clip it as it is laid on. Not in a mask's coverage, which has no
   * colour. */
  if (layer_blended(layer) && blending_layer_ != layer.id && !(layer.is_media() && layer.media.in_front)) {
    flush_batch();
    /* An image only the size of what it draws (a canvas-sized one each, hundreds of megabytes zoomed out), laid on
     * within it: outside, what is under it stays as it was. */
    const PixelRect region = layer_region(doc, layer);
    Target *own = acquire_placed_target(region);
    bind_target(own);
    clear(Color{0, 0, 0, 0});
    /* Its masks clip it as it is laid on; where some cut only its lines or only its fills, it is drawn under them. */
    const bool masks_inside = masks_apart();
    const uint64_t blending_was = std::exchange(blending_layer_, layer.id);
    const auto draw_it = [&] { draw_layer(doc, layer, Transform2D(), own, opacity); };
    if (masks_inside) {
      draw_masked_within(doc, std::vector<const Layer *>(step_masks_), draw_it);
    }
    else {
      draw_unmasked(draw_it);
    }
    blending_layer_ = blending_was;
    const unsigned required_was = required_stencil_, depth_was = depth_required_;
    if (masks_inside) {
      required_stencil_ = 0;
      depth_required_ = 0;
    }
    resolve(own);
    if (own->placed) {
      within(region, [&]() { lay_layer_blended(own, target, layer.blend_mode); });
    }
    else {
      lay_layer_blended(own, target, layer.blend_mode);
    }
    required_stencil_ = required_was;
    depth_required_ = depth_was;
    release_target(own);
    return;
  }
  /* Alpha Masks or Line: Under: its picture made whole first, a layer's masking this one too. */
  if (picturing_layer_ != layer.id && !lines_only_ && !coverage_pass_ &&
      (layer_masks_need_picture(layer) || (!alpha_source_pass_ && !layer_lines_over(doc, layer, final_render_, layers_drawn()).empty()) ||
        clip_pictured(doc, layer, !solid_) || piece_on_pictured(doc, layer, final_render_, !solid_)) &&
      std::find(clip_busy_.begin(), clip_busy_.end(), layer.id) == clip_busy_.end())
  {
    /* (One reached again through its own masks' layers, drawn plainly.) */
    clip_busy_.push_back(layer.id);
    const bool drawn = draw_layer_pictured(doc, layer, target, opacity);
    clip_busy_.pop_back();
    if (drawn) {
      return;
    }
  }

  if (!layer.is_group()) {
    /* Drawn anew: its place noted as it is drawn (its steps, a media clip's picture, raster tiles; a gradient fills the
     * camera frame, which a canvas holds). */
    if (bounds_begun_.insert(layer.id).second) {
      layer_bounds_[layer.id] = LayerBounds();
    }
    /* Another file's layers have the same ids: a drawing of this one's id is off the image now. */
    if ((layer.is_media() || layer.is_raster() || layer.is_gradient()) && !coverage_pass_ && !preparing_) {
      last_drawn_.erase(layer.id);
    }
  }
  if (layer.is_media()) {
    if (!layer.media.in_front) {
      use_color_stencil();
      draw_media(doc, layer, transform, layer_opacity);
    }
    return;
  }
  if (layer.is_gradient()) {
    use_color_stencil();
    draw_gradient(doc, layer, layer_opacity);
    return;
  }
  if (layer.is_raster()) {
    use_color_stencil();
    draw_raster(doc, layer, transform, layer_opacity);
    return;
  }
  if (!layer.is_group()) {
    const uint64_t bounds_was = std::exchange(bounds_layer_, layer.id);
    if (fade_whole(layer, layer_opacity) || blends_whole(doc, layer, layer_opacity)) {
      draw_faded_drawing(doc, layer, transform, target, layer_opacity);
    }
    else {
      use_color_stencil();
      draw_drawing(doc, layer, transform, layer_opacity);
    }
    bounds_layer_ = bounds_was;
    return;
  }
  if (layer.opacity < 1.0f) {
    /* Fade the group as a whole, so its overlapping children don't show through each other. Its
     * own image has its own stencil for the masks inside it; the masks it has (and those of the
     * groups holding it) clip it when it is composited back. */
    /* Laid back over sample for sample where it draws, where that is known (below): only that much of its image
     * cleared (what it holds elsewhere is never read); otherwise resolved and laid over whole. An image only that size
     * (one the canvas's size each, hundreds of megabytes zoomed out), laid within it. */
    const PixelRect r = layer_region(doc, layer);
    Target *group = acquire_placed_target(r);
    bind_target(group);
    const bool per_sample = !r.whole && device_->caps().sample_shading && device_->has_sample_texture(group->target);
    clear_within(per_sample ? r : PixelRect(), Color{0, 0, 0, 0});
    /* (Masks that cut only its lines or only its fills can't cut the image: its layers are drawn under them.) */
    const bool masks_inside = masks_apart();
    if (masks_inside) {
      const std::vector<const Layer *> masks = step_masks_;
      draw_masked_within(doc, masks, [&] {
        masks_outer_ = masks;
        draw_layers(doc, layer.children, transform, group, 1.0f);
      });
    }
    else {
      draw_unmasked([&] { draw_layers(doc, layer.children, transform, group, 1.0f); });
    }
    const unsigned required_was = required_stencil_, depth_was = depth_required_;
    if (masks_inside) {
      required_stencil_ = 0;
      depth_required_ = 0;
    }
    bind_target(target);
    use_color_stencil();
    /* Laid over sample for sample where it draws (no image resolved, nothing laid over the rest), where that is
     * known; otherwise resolved and laid over the whole image. */
    if (per_sample) {
      lay_samples(group, layer_opacity,
                  float2(float(r.x0) / float(width_) * 2.0f - 1.0f, float(r.y0) / float(height_) * 2.0f - 1.0f),
                  float2(float(r.x1) / float(width_) * 2.0f - 1.0f, float(r.y1) / float(height_) * 2.0f - 1.0f));
    }
    else {
      resolve(group);
      bind_target(target);
      use_color_stencil();
      if (group->placed) {
        within(r, [&]() { composite(group, layer_opacity); });
      }
      else {
        composite(group, layer_opacity);
      }
    }
    required_stencil_ = required_was;
    depth_required_ = depth_was;
    release_target(group);
    return;
  }
  /* Drawn straight on the target, under the masks of it and the groups holding it, which its layers' own masks add
   * to. */
  std::vector<const Layer *> outer = std::exchange(masks_outer_, step_masks_);
  draw_layers(doc, layer.children, transform, target, layer_opacity);
  masks_outer_ = std::move(outer);
}

void SceneRenderer::draw_unmasked(const std::function<void()> &draw)
{
  flush_batch();
  const unsigned outer_required = required_stencil_, outer_line_free = line_free_stencil_,
                 outer_edge_free = edge_free_stencil_, outer_fill_free = fill_free_stencil_,
                 outer_depth = depth_required_;
  const HeldMasks outer_clauses = std::move(mask_clauses_);
  mask_clauses_.clear();
  const std::vector<const Layer *> outer_step = std::move(step_masks_), outer_masks = std::move(masks_outer_);
  step_masks_.clear();
  masks_outer_.clear();
  required_stencil_ = 0;
  depth_required_ = 0;
  line_free_stencil_ = 0;
  edge_free_stencil_ = 0;
  fill_free_stencil_ = 0;
  draw();
  flush_batch();
  required_stencil_ = outer_required;
  depth_required_ = outer_depth;
  line_free_stencil_ = outer_line_free;
  edge_free_stencil_ = outer_edge_free;
  fill_free_stencil_ = outer_fill_free;
  mask_clauses_ = outer_clauses;
  step_masks_ = outer_step;
  masks_outer_ = outer_masks;
}

bool SceneRenderer::masks_apart() const
{
  return !coverage_pass_ && (line_free_stencil_ | fill_free_stencil_) != 0;
}

void SceneRenderer::draw_masked_within(const Document &doc, const std::vector<const Layer *> &masks,
                                       const std::function<void()> &draw)
{
  draw_unmasked([&] {
    step_masks_ = masks;
    required_stencil_ = apply_masks(doc, masks);
    depth_required_ = applied_depth_;
    line_free_stencil_ = applied_line_free_;
    edge_free_stencil_ = applied_edge_free_;
    fill_free_stencil_ = applied_fill_free_;
    draw();
  });
}

/* Masks taken from the image that holds them already (alpha_mask_steps): on, but for comparing. */
static bool g_mask_images_taken = true;

bool SceneRenderer::draw_layer_pictured(const Document &doc, const Layer &layer, Target *target, float opacity)
{
  const std::vector<LayerMask> alpha = alpha_cards_pictured(doc, layer, final_render_, !solid_);
  /* Under with a hidden masking layer is Middle: no line there to draw again. */
  std::vector<uint64_t> under = layer_lines_over(doc, layer, final_render_, layers_drawn());
  std::erase_if(under, [&](uint64_t id) {
    const Layer *l = layer_find(const_cast<Document &>(doc), id);
    return !l || !layer_shown_through_parents(doc, *l);
  });
  if (alpha.empty() && under.empty()) {
    return false;
  }
  if (alpha.empty() && under_marked(doc, layer, opacity, under)) {
    draw_under_marked(doc, layer, target, opacity, under);
    return true;
  }
  flush_batch();
  /* Only where it can show (its masks' areas, its own drawing's), an image of that part of the canvas. */
  const PixelRect region = layer_shown_region(doc, layer);
  /* (A partial render's changes away from it: nothing of it is drawn again.) */
  if (!limit_.whole && limited(target)) {
    const PixelRect drawn = rect_met(region, limit_);
    if (!drawn.whole && (drawn.x0 >= drawn.x1 || drawn.y0 >= drawn.y1)) {
      /* The image is right without it, its drawing as it is now: that one is what a next change is told from. Told from
       * the one drawn before, a drawing put back (an undo) looked there already and was never drawn. */
      if (const auto now = drawn_.find(layer.id); now != drawn_.end()) {
        note_drawn(layer.id, now->second.key, now->second.transform);
      }
      else {
        last_drawn_.erase(layer.id);
      }
      return true;
    }
  }
  /* Its masks' layers, as alpha_mask_image comes to them. */
  std::vector<std::pair<const MaskStep *, uint64_t>> sources;
  const auto gather = [&](auto &&self, const std::vector<MaskStep> &steps) -> void {
    for (const MaskStep &step : steps) {
      if (step.whole) {
        continue;
      }
      if (step.group) {
        self(self, step.children);
        continue;
      }
      for (const uint64_t id : step.layers) {
        sources.push_back({&step, id});
      }
    }
  };
  for (const LayerMask &card : alpha) {
    gather(gather, card.steps);
  }
  /* Shape Masks that cut only its lines or only its fills can't cut the picture laid on as one: worked out again in its
   * own stencil, as draw_faded_drawing does, and the picture laid on under none. */
  const bool masks_inside = masks_apart();
  const std::vector<const Layer *> masks = step_masks_;
  PictureSlots slots;
  if (!sources.empty() && !masks_inside) {
    slots = picture_slots_make(region, 1 + int(sources.size()));
  }
  Target *own = slots.target ? slots.target : acquire_placed_target(region);
  const auto draw_own = [&] { draw_unmasked([&] {
    const uint64_t was = std::exchange(picturing_layer_, layer.id);
    const auto draw_it = [&] { draw_layer(doc, layer, Transform2D(), own, opacity); };
    if (masks_inside) {
      draw_masked_within(doc, masks, draw_it);
    }
    else {
      draw_it();
    }
    picturing_layer_ = was;
    if (!under.empty()) {
      /* The masking layers' lines drawn again over it, only where it is (atop), so its own line, which the area
       * reaches the middle of, goes under theirs; masked with it after. */
      Target *lines = acquire_placed_target(region);
      bind_target(lines);
      clear(Color{0, 0, 0, 0});
      lines_only_ = true;
      for (const uint64_t id : under) {
        const Layer &other = *layer_find(const_cast<Document &>(doc), id);
        const auto draw_lines = [&] {
          lines_over_ = joint_patch_shaped(doc, layer, other) ? layer.id : 0;
          draw_layer(doc, other, Transform2D(), lines, 1.0f);
          lines_over_ = 0;
        };
        /* A piece this one is patched over shows its line as its own masks leave it. */
        if (joint_patch_over(doc, layer, other)) {
          std::vector<const Layer *> own_masks;
          for (const Layer *l = &other; l; l = layer_parent(doc, l->id)) {
            if (!layer_holds(doc, *l, layer.id)) {
              own_masks.insert(own_masks.begin(), l);
            }
          }
          draw_masked_within(doc, own_masks, draw_lines);
        }
        else {
          draw_lines();
        }
      }
      lines_only_ = false;
      flush_batch();
      resolve(lines);
      bind_target(own);
      within(region, [&] {
        gpu::Draw draw;
        draw.state.stencil.test = false;
        draw.state.program = gpu::Program::Composite;
        draw.state.blend = gpu::Blend::Atop;
        draw.texture = device_->resolved_texture(lines->target);
        draw.opacity = 1.0f;
        draw.count = 3;
        device_->draw(draw);
      });
      release_target(lines);
    }
  }); };
  if (slots.target) {
    picture_slot_draw(slots, 0, draw_own);
    for (size_t i = 0; i < sources.size(); i++) {
      const auto &[step, id] = sources[i];
      picture_slot_draw(slots, int(i) + 1, [&] {
        slot_clear_ = true;
        if (step->clip) {
          draw_clip_source(doc, id, step->fills_only, slots.target);
        }
        else {
          draw_alpha_source(doc, id, *step, slots.target);
        }
      });
    }
    /* All of them averaged at once, placed where the first is. */
    device_->target_place(own->target, region.x0, region.y0, width_, height_);
    const PixelRect limit_was = std::exchange(limit_, PixelRect()), scissor_was = scissor_asked_;
    scissor(PixelRect());
    resolve(own);
    limit_ = limit_was;
    scissor(scissor_was);
  }
  else {
    bind_target(own);
    clear(Color{0, 0, 0, 0});
    draw_own();
    resolve(own);
  }
  PictureSlots *slots_was = std::exchange(picture_slots_, slots.target ? &slots : nullptr);
  const AlphaMaskImage mask = alpha.empty() ? AlphaMaskImage() : alpha_mask_image(doc, alpha, region);
  bind_target(target);
  const unsigned required_was = required_stencil_, depth_was = depth_required_;
  if (masks_inside) {
    required_stencil_ = 0;
    depth_required_ = 0;
  }
  use_color_stencil();
  required_stencil_ = required_was;
  depth_required_ = depth_was;
  within(region, [&] {
    if (mask.target) {
      lay_alpha({own},
                gpu::ALPHA_MASK_LAY | (mask.red ? 0 : gpu::ALPHA_MASK_BASE_ALPHA) |
                    (mask.invert ? gpu::ALPHA_MASK_BASE_INVERT : 0),
                gpu::Blend::Over, mask);
    }
    else {
      composite(own, 1.0f);
    }
  });
  release_mask(mask);
  picture_slots_ = slots_was;
  release_target(own);
  return true;
}

/* On, but for comparing. */
static bool g_picture_slots_on = true;

bool picture_slots(int on)
{
  if (on >= 0) {
    g_picture_slots_on = on != 0;
  }
  return g_picture_slots_on;
}

SceneRenderer::PictureSlots SceneRenderer::picture_slots_make(const PixelRect &region, int count)
{
  /* As big an image as they take: past this, what an image of its own costs is small beside drawing it, and one for
   * them all would take much more memory than the few taken in turn. */
  constexpr int SIZE_MOST = 1024;
  /* In a viewport only, and Solid: the same shape drawn at another place in an image can round to another level of 255 (5
   * pixels of a whole picture, one level each, in a rig zoomed in). What is exported, or kept in the document, is drawn
   * with an image a picture. */
  const bool viewport = interactive_ && !final_render_;
  PictureSlots slots;
  const int w = region.x1 - region.x0, h = region.y1 - region.y0;
  if (!(solid_ || viewport) || !g_picture_slots_on || !g_placed_on || !g_mask_images_taken || region.whole || w <= 0 ||
      h <= 0 || w > SIZE_MOST || h > SIZE_MOST)
  {
    return slots;
  }
  slots.region = region;
  slots.columns = std::min(count, SIZE_MOST / w);
  const int rows = (count + slots.columns - 1) / slots.columns;
  if (rows * h > SIZE_MOST) {
    return slots;
  }
  /* (Its size in steps of 256, so other layers' and the next render's find it again.) */
  const auto up = [](int v) { return (v + 255) / 256 * 256; };
  Target *target = acquire_placed_target({0, 0, up(slots.columns * w), up(rows * h), false}, false, false, true);
  slots.target = target;
  target->region = region;
  device_->target_resize(target->target, slots.columns * w, rows * h);
  device_->target_place(target->target, region.x0, region.y0, width_, height_);
  const PixelRect limit_was = std::exchange(limit_, PixelRect()), scissor_was = scissor_asked_;
  scissor(PixelRect());
  bind_target(target);
  clear(Color{0, 0, 0, 0});
  limit_ = limit_was;
  scissor(scissor_was);
  return slots;
}

void SceneRenderer::picture_slot_draw(const PictureSlots &slots, int slot, const std::function<void()> &draw)
{
  flush_batch();
  int shift[2];
  slots.place(slot, shift);
  device_->target_place(slots.target->target, slots.region.x0 - shift[0], slots.region.y0 - shift[1], width_, height_);
  /* Nothing drawn here goes past it, into the next one's: every scissor keeps within the limit. */
  const PixelRect limit_was = std::exchange(limit_, rect_met(limit_, slots.region)), scissor_was = scissor_asked_;
  bind_target(slots.target);
  /* (Clear as it was made: no mask levels in its depth yet, whatever the slot before was left holding.) */
  slots.target->depth_levels.clear();
  scissor(PixelRect());
  draw();
  flush_batch();
  limit_ = limit_was;
  scissor(scissor_was);
}

void SceneRenderer::release_mask(const AlphaMaskImage &image)
{
  if (image.target && !(picture_slots_ && image.target == picture_slots_->target)) {
    release_target(image.target);
  }
}

bool mask_images_taken(int on)
{
  if (on >= 0) {
    g_mask_images_taken = on != 0;
  }
  return g_mask_images_taken;
}

SceneRenderer::AlphaMaskImage SceneRenderer::alpha_mask_image(const Document &doc, const std::vector<LayerMask> &cards,
                                                              const PixelRect &region)
{
  /* Its pieces all of the masked layer's region (acquire_placed_target), as its own image. */
  if (cards.size() == 1 && g_mask_images_taken) {
    return alpha_mask_steps(doc, cards[0].steps, cards[0].start_shown, region);
  }
  Target *mask = acquire_placed_target(region, false, true);
  bind_target(mask);
  clear(Color{1, 1, 1, 1});
  for (const LayerMask &card : cards) {
    const AlphaMaskImage shows = alpha_mask_steps(doc, card.steps, card.start_shown, region);
    /* Cards multiply. */
    bind_target(mask);
    lay_alpha(shows, (shows.red ? gpu::ALPHA_MASK_RED : 0) | (shows.invert ? gpu::ALPHA_MASK_INVERT : 0),
              gpu::Blend::Multiply);
    release_mask(shows);
  }
  resolve(mask);
  return {mask, true, false};
}

SceneRenderer::AlphaMaskImage SceneRenderer::alpha_mask_steps(const Document &doc, const std::vector<MaskStep> &steps,
                                                              bool start_shown, const PixelRect &region)
{
  /* One step added to nothing is its area, one taken from everything the rest: no image of their own needed, as most
   * masks are. (Every image is read at the pixel it is drawn at, a level of 255 as it was written, so the mask is the
   * same to the bit.) */
  if (steps.size() == 1 && !steps[0].whole && (steps[0].mode == MaskMode::Add) != start_shown && g_mask_images_taken) {
    AlphaMaskImage area = alpha_mask_area(doc, steps[0], region);
    area.invert = area.invert != (steps[0].invert != (steps[0].mode == MaskMode::Subtract));
    return area;
  }
  Target *shows = acquire_placed_target(region, false, true);
  bind_target(shows);
  clear(start_shown ? Color{1, 1, 1, 1} : Color{0, 0, 0, 0});
  for (const MaskStep &step : steps) {
    if (step.whole) {
      /* Show All or Hide All: the whole canvas painted. */
      bind_target(shows);
      clear(step.mode == MaskMode::Add ? Color{1, 1, 1, 1} : Color{0, 0, 0, 0});
      continue;
    }
    const AlphaMaskImage area = alpha_mask_area(doc, step, region);
    /* Add takes the mask up by the area (its outside with Inverse), Subtract down; Subtract of the outside is
     * Intersect. */
    bind_target(shows);
    lay_alpha(area,
              (area.red ? gpu::ALPHA_MASK_RED : 0) | (area.invert != step.invert ? gpu::ALPHA_MASK_INVERT : 0) |
                  (step.mode == MaskMode::Subtract ? gpu::ALPHA_MASK_BLACK : 0),
              gpu::Blend::Over);
    release_mask(area);
  }
  resolve(shows);
  return {shows, true, false};
}

SceneRenderer::AlphaMaskImage SceneRenderer::alpha_mask_area(const Document &doc, const MaskStep &step,
                                                             const PixelRect &region)
{
  /* A group's areas are worked out from nothing; a step's layers put together by its Combine. */
  if (step.group) {
    return alpha_mask_steps(doc, step.children, false, region);
  }
  const auto draw_source = [&](uint64_t id, Target *picture) {
    if (step.clip) {
      draw_clip_source(doc, id, step.fills_only, picture);
    }
    else {
      draw_alpha_source(doc, id, step, picture);
    }
    resolve(picture);
  };
  if (picture_slots_ && step.layers.size() == 1) {
    AlphaMaskImage picture{picture_slots_->target, false, false};
    picture_slots_->place(picture_slots_->next++, picture.shift);
    return picture;
  }
  if (step.layers.size() == 1 && g_mask_images_taken) {
    Target *picture = acquire_placed_target(region);
    draw_source(step.layers[0], picture);
    return {picture, false, false};
  }
  Target *area = acquire_placed_target(region, false, true);
  bind_target(area);
  clear(Color{0, 0, 0, 0});
  AlphaMaskImage picture;
  picture.target = picture_slots_ ? picture_slots_->target : acquire_placed_target(region);
  for (size_t i = 0; i < step.layers.size(); i++) {
    if (picture_slots_) {
      picture_slots_->place(picture_slots_->next++, picture.shift);
    }
    else {
      draw_source(step.layers[i], picture.target);
    }
    bind_target(area);
    const int mode = i == 0 || step.combine == MaskCombine::Union ? 0
                     : step.combine == MaskCombine::Difference    ? gpu::ALPHA_MASK_BLACK
                                                                  : gpu::ALPHA_MASK_BLACK | gpu::ALPHA_MASK_INVERT;
    lay_alpha(picture, mode, gpu::Blend::Over);
  }
  release_mask(picture);
  resolve(area);
  return {area, true, false};
}

void SceneRenderer::draw_alpha_source(const Document &doc, uint64_t id, const MaskStep &area, Target *into)
{
  const std::vector<uint64_t> &left_out = area.left_out;
  if (!std::exchange(slot_clear_, false)) {
    bind_target(into);
    clear(Color{0, 0, 0, 0});
  }
  const Layer *source = layer_find(const_cast<Document &>(doc), id);
  if (!source) {
    return;
  }
  draw_unmasked([&] {
    const bool was = std::exchange(alpha_source_pass_, true);
    /* A group that masks looks as it does shown, whatever its own eye: so do the masks of what is in it. */
    const MasksShownWithin within(doc, id);
    /* What is left out is left out of this one's picture alone, not of those of its layers' own masks. */
    const std::vector<uint64_t> *left_out_was = std::exchange(alpha_left_out_, left_out.empty() ? nullptr : &left_out);
    const uint64_t aside_was = std::exchange(g_clip_aside, id);
    /* Its parts are its own too: a layer masking one of its layers is drawn with those its own area asks for. */
    const AreaParts parts(area);
    const AreaParts *parts_was = std::exchange(g_area, parts == AreaParts() ? nullptr : &parts);
    const bool in_mask_was = std::exchange(g_in_mask_picture, true);
    auto area_regions_was = std::exchange(area_regions_, {});
    /* As it renders: under its own masks. (Masked by itself through others, it is drawn without them the second time,
     * alpha_sources_.) */
    const bool again = std::find(alpha_sources_.begin(), alpha_sources_.end(), id) != alpha_sources_.end();
    alpha_sources_.push_back(id);
    const auto draw_it = [&] {
      if (again) {
        draw_layer(doc, *source, Transform2D(), into, 1.0f);
        return;
      }
      DrawStep step;
      step.layer = source;
      step.masked = {source};
      draw_step(doc, step, into);
    };
    if (!alpha_left_out_ && !left_out_was) {
      draw_it();
    }
    else {
      /* (Where its groups are, worked out without those, is no other area's.) */
      const auto regions = std::exchange(regions_[true], {});
      draw_it();
      regions_[true] = regions;
    }
    alpha_left_out_ = left_out_was;
    alpha_source_pass_ = was;
    alpha_sources_.pop_back();
    g_clip_aside = aside_was;
    g_area = parts_was;
    g_in_mask_picture = in_mask_was;
    area_regions_ = std::move(area_regions_was);
  });
}

SceneRenderer::LocalViewAway::LocalViewAway(SceneRenderer &renderer) : renderer_(renderer), away_(!renderer.local_view_.empty())
{
  if (away_) {
    ids_ = std::exchange(renderer_.local_view_, {});
    regions_ = std::exchange(renderer_.regions_[false], {});
  }
}

SceneRenderer::LocalViewAway::~LocalViewAway()
{
  if (away_) {
    renderer_.local_view_ = std::move(ids_);
    renderer_.regions_[false] = std::move(regions_);
  }
}

void SceneRenderer::draw_clip_source(const Document &doc, uint64_t id, bool fills_only, Target *into)
{
  const LocalViewAway away(*this);
  if (!std::exchange(slot_clear_, false)) {
    bind_target(into);
    clear(Color{0, 0, 0, 0});
  }
  const Layer *source = layer_find(const_cast<Document &>(doc), id);
  if (!source || !shown(*source) || source->opacity <= 0.0f) {
    return;
  }
  draw_unmasked([&] {
    const bool source_was = std::exchange(alpha_source_pass_, false);
    const bool fills_was = std::exchange(fills_only_, fills_only);
    const AreaParts *parts_was = std::exchange(g_area, nullptr);
    DrawStep step;
    step.layer = source;
    step.masked = {source};
    draw_step(doc, step, into);
    flush_batch();
    fills_only_ = fills_was;
    g_area = parts_was;
    alpha_source_pass_ = source_was;
  });
}

void SceneRenderer::lay_alpha(const AlphaMaskImage &source, int mode, gpu::Blend blend, const AlphaMaskImage &mask)
{
  flush_batch();
  gpu::Draw draw;
  if (mask.target) {
    /* Under the Shape Masks of it and the groups holding it (the stencil). */
    draw.state = paint_;
    draw.base = device_->resolved_texture(mask.target->target);
    std::copy_n(mask.shift, 2, draw.base_shift);
  }
  else {
    draw.state.stencil.test = false;
  }
  draw.state.program = gpu::Program::AlphaMask;
  draw.state.blend = blend;
  draw.texture = device_->resolved_texture(source.target->target);
  std::copy_n(source.shift, 2, draw.texture_shift);
  draw.line_blend = mode;
  draw.opacity = 1.0f;
  draw.count = 3;
  device_->draw(draw);
}

/* Alpha Masks through the stencil (alpha_card_hard): on, but for comparing (_oanim.alpha_masks_stencil), and how many
 * cards have gone that way. */
static bool g_alpha_stencil_on = true;
static uint64_t g_alpha_stencil_taken = 0;

/* Whether a masking layer draws only fully solid or fully clear (sample for sample), and the same as an Alpha Mask's
 * picture of it (draw_alpha_source) as a Shape Mask's coverage (draw_coverage): its fills solid colours, each line
 * solid (a plain Round line, solid colour, every point fully opaque) or wholly over its own solid fill (Inside, its
 * stamps not scattered, no brush layers, normal blend); at full opacity, normal blend, no masks of its own (the
 * coverage leaves them out, the picture keeps them); a group or switch of such layers, every one of them (the
 * coverage draws them as the picture does, MaskRow::as_drawn: a switch only the drawing it shows, whichever that is
 * this frame; cutters made of switches). Then the mask is the same either way, but for edges crossing
 * the same pixel: the picture multiplies their coverages, the stencil keeps the samples both cover. With
 * `stamp_alpha` (Rendered, and every render to a file), a brushed line over its fill is not: the picture keeps its
 * stamps' soft outer pixels, which a Shape Mask's coverage leaves out (a test rig's irises: a ring a pixel or two wide,
 * up to 130 levels off); Solid takes the stencil's edge for the speed. */
/* (layer_draws_hard works it out.) A masking layer with masks of its own is pictured: it masks as it renders, under them,
 * and the coverage leaves them out. */
static bool alpha_card_hard(const Document &doc, const LayerMask &card, bool stamp_alpha)
{
  const auto hard = [&](auto &&self, const MaskStep &s) -> bool {
    if (!s.left_out.empty()) {
      return false;
    }
    for (const uint64_t id : s.layers) {
      const Layer *l = layer_find(doc, id);
      if (l && !layer_draws_hard(*l, false, stamp_alpha, &s)) {
        return false;
      }
    }
    return std::all_of(s.children.begin(), s.children.end(), [&](const MaskStep &c) { return self(self, c); });
  };
  return card.kind == MaskKind::Alpha && !card.steps.empty() &&
         std::all_of(card.steps.begin(), card.steps.end(), [&](const MaskStep &s) { return hard(hard, s); });
}

/* Whether a layer's Clip to Below goes by its base's alpha, pictured (the stencil otherwise). With the stencil off for
 * comparing, every layer's but a group's, whose place in the order goes by what it is. */
static bool clip_pictured(const Document &doc, const Layer &layer, bool stamp_alpha)
{
  return layer.clip_to_below && layer.clip_show && layer.id != g_clip_aside &&
         (layer_clip_soft(doc, layer, stamp_alpha) ||
          (!g_alpha_stencil_on && !layer.is_group() && layer_clip_base(doc, layer)));
}

/* --- Cuts tucked under what cuts them ----------------------------------------------------------------------------
 * A layer cut away by one drawn over it: both edges are smoothed over the same pixels, each half clear there, so what is
 * under them showed between the two as a thin rim. Such a cut ends this many pixels further in, under the layer over it,
 * which hides it (a stamped line's soft edge is up to a pixel and a half wide). */
static constexpr float CUT_TUCK = 1.5f;

/* Each layer's place in the drawing order, bottom first, as the viewport or a render shows them; worked out again only
 * once a revision has been given since. */
static const std::unordered_map<uint64_t, int> &drawn_places(const Document &doc, bool render)
{
  struct Kept {
    uint64_t latest = ~uint64_t(0);
    const Document *doc = nullptr;
    std::unordered_map<uint64_t, int> places;
  };
  static thread_local Kept kept[2];
  Kept &k = kept[render ? 1 : 0];
  if (k.latest != revision_latest() || k.doc != &doc) {
    k.places.clear();
    int place = 0;
    for (const Layer *l : draw_order_layers(doc, [render](const Layer &l) {
           return !l.patch_shape && (render ? l.shown_in_render() && l.render_visible : l.shown());
         }))
    {
      k.places[l->id] = place++;
    }
    k.latest = revision_latest();
    k.doc = &doc;
  }
  return k.places;
}

/* Whether nothing makes what is drawn of a layer clearer than its drawings are (their edges then hide what is under). */
static bool lies_solid(const Layer &l)
{
  return l.opacity >= 1.0f && l.blend_mode == 0 && !l.clip_to_below && !l.is_reference() &&
         std::none_of(l.masks.begin(), l.masks.end(), [](const LayerMask &m) { return (m.enabled || m.render) && !m.steps.empty(); });
}

/* Whether a masking layer, in the picture over place `under`, covers the edge of the area it makes: by a solid line along
 * it, or a solid fill where there is none. */
static bool covers_its_edge(const Layer &l, const MaskStep &s, bool alpha, int under,
                            const std::unordered_map<uint64_t, int> &places)
{
  if (!lies_solid(l)) {
    return false;
  }
  if (l.is_group()) {
    return std::all_of(l.children.begin(), l.children.end(), [&](const Layer &c) {
      return (alpha && c.switched_out) || covers_its_edge(c, s, alpha, under, places);
    });
  }
  const auto place = places.find(l.id);
  if (place == places.end() || place->second <= under || l.type != LayerType::Vector || l.is_gradient()) {
    return false;
  }
  const bool points_solid = std::all_of(l.drawing.points.begin(), l.drawing.points.end(),
                                        [](const MeshPoint &p) { return p.opacity >= 1.0f; });
  for (const Shape &shape : l.drawing.shapes) {
    if (shape.hidden || !shape.shown) {
      continue;
    }
    if (shape.has_outline && shape.style.line_width > 0.0f) {
      /* (Fills end inside their line, or in its middle: not at an edge of what is drawn.) */
      if (s.fills_only || shape.style.line.a < 1.0f || !points_solid) {
        return false;
      }
    }
    else if (!s.strokes_only && (shape.has_fill ? shape.style.fill.a < 1.0f : s.filled)) {
      return false;
    }
  }
  return true;
}

/* `cards` (a layer's) with the cuts by layers drawn over it tucked under them (CUT_TUCK). One with a Grow of its own ends
 * where that puts it. */
static void cuts_tuck(const Document &doc, const Layer &layer, bool render, std::vector<LayerMask> &cards)
{
  /* (In an Alpha Mask's picture the layer over it isn't drawn; pieces lie in more places than one.) */
  if (g_in_mask_picture || std::any_of(cards.begin(), cards.end(), [](const LayerMask &m) { return m.follow_order; })) {
    return;
  }
  /* The highest place of what the layer draws, looked up for the first cut. */
  int under = -1;
  const auto highest = [&](auto &&self, const Layer &l, const std::unordered_map<uint64_t, int> &places) -> void {
    if (const auto it = places.find(l.id); it != places.end()) {
      under = std::max(under, it->second);
    }
    for (const Layer &c : l.children) {
      self(self, c, places);
    }
  };
  for (LayerMask &card : cards) {
    for (MaskStep &s : card.steps) {
      if ((s.mode == MaskMode::Subtract) == s.invert || s.grow != 0.0f || s.group || s.whole || s.clip ||
          s.extend != MaskExtend::None || (s.layers.size() > 1 && s.combine != MaskCombine::Union))
      {
        continue;
      }
      const std::unordered_map<uint64_t, int> &places = drawn_places(doc, render);
      if (under < 0) {
        highest(highest, layer, places);
        if (under < 0) {
          return;
        }
      }
      const bool covered = std::all_of(s.layers.begin(), s.layers.end(), [&](uint64_t id) {
        const Layer *l = layer_find(doc, id);
        if (!l || id == layer.id) {
          return true;
        }
        /* The groups holding it that don't hold the layer it cuts too. */
        for (const Layer *g = layer_parent(doc, id); g && !layer_inside(doc, layer.id, g->id); g = layer_parent(doc, g->id)) {
          if (!lies_solid(*g)) {
            return false;
          }
        }
        return covers_its_edge(*l, s, card.kind == MaskKind::Alpha, under, places);
      });
      if (covered) {
        s.grow = -CUT_TUCK;
      }
    }
  }
}

/* A layer's Alpha Masks that are on, and after them its Clip to Below where that is pictured. */
static std::vector<LayerMask> alpha_cards(const Document &doc, const Layer &layer, bool render, bool stamp_alpha)
{
  std::vector<LayerMask> cards = layer_alpha_cards(doc, layer, render);
  cuts_tuck(doc, layer, render, cards);
  LayerMask clip;
  if (clip_pictured(doc, layer, stamp_alpha) && layer_clip_card(doc, layer, MaskKind::Alpha, &clip)) {
    cards.push_back(std::move(clip));
  }
  return cards;
}

/* A layer's Alpha Masks that are pictured: those that don't go through the stencil (alpha_card_hard). */
static std::vector<LayerMask> alpha_cards_pictured(const Document &doc, const Layer &layer, bool render,
                                                    bool stamp_alpha)
{
  std::vector<LayerMask> cards = alpha_cards(doc, layer, render, stamp_alpha);
  if (g_alpha_stencil_on && layer_takes_shape_masks(layer)) {
    std::erase_if(cards, [&](const LayerMask &m) { return !m.clip && alpha_card_hard(doc, m, stamp_alpha); });
  }
  /* A piece (Follow Draw Order) shows as far as the layer it lies on does: that one's pictured masks too (those in the
   * stencil are the step's own, DrawStep::masked). */
  if (g_piece_step && g_piece_step->layer->id == layer.id) {
    for (const MaskPiece &piece : g_piece_step->pieces) {
      const Layer *onto = piece.rest ? nullptr : layer_find(doc, piece.onto.front());
      if (onto && onto->id != layer.id) {
        for (LayerMask &m : alpha_cards_pictured(doc, *onto, render, stamp_alpha)) {
          cards.push_back(std::move(m));
        }
      }
    }
  }
  return cards;
}

static bool piece_on_pictured(const Document &doc, const Layer &layer, bool render, bool stamp_alpha)
{
  return g_piece_step && g_piece_step->layer->id == layer.id && !alpha_cards_pictured(doc, layer, render, stamp_alpha).empty();
}

uint64_t alpha_masks_stencil(int on)
{
  if (on >= 0) {
    g_alpha_stencil_on = on != 0;
  }
  return g_alpha_stencil_taken;
}

/* Line: Under through a depth mark (draw_under_marked): on, but for comparing, and how many layers so far. */
static bool g_under_marked_on = true;

/* A zoom's new stamps made in the background (SceneRenderer::stamps_ask), and how many lines' have been asked for. */
static std::atomic<bool> g_stamps_ahead_on{true};
static std::atomic<uint64_t> g_stamps_asked{0};
/* SceneRenderer::uploaded_'s limit a render (a test's smaller). */
static std::atomic<size_t> g_upload_most{size_t(32) << 20};

size_t stamps_upload_most(int64_t bytes)
{
  if (bytes >= 0) {
    g_upload_most = size_t(bytes);
  }
  return g_upload_most.load();
}
/* Set by make_steps on the thread making a job when a line of it waits for its stamps (Job::waiting). */
static thread_local bool t_stamps_waiting = false;

uint64_t stamps_ahead(int on)
{
  if (on >= 0) {
    g_stamps_ahead_on = on != 0;
  }
  return g_stamps_asked.load();
}

size_t SceneRenderer::steps_upload_bytes(const std::vector<PaintStep> &steps) const
{
  size_t bytes = 0;
  for (const PaintStep &step : steps) {
    if (!step.is_dabs || step.picture || stream_stamps_) {
      continue;
    }
    const BrushDabs &dabs = step.dabs_drawn();
    const std::vector<gpu::Mesh> &meshes = step.shared && step.traced ? step.shared->meshes : step.dab_meshes;
    for (size_t i = 0; i < dabs.per_image.size(); i++) {
      if (i >= meshes.size() || !meshes[i]) {
        bytes += dabs.per_image[i].size() * sizeof(BrushVertex);
      }
    }
  }
  return bytes;
}

bool SceneRenderer::stamps_coming() const
{
  if (!stamps_waited()) {
    return false;
  }
  const std::lock_guard<std::mutex> lock(ahead_->mutex);
  return !ahead_->making.empty() && ahead_->made.empty();
}

bool SceneRenderer::stamps_ask(uint64_t key, const VectorDrawing &shown, const Shape &shape, const VectorDrawing *rest,
                               const Shape *rest_shape, const BrushSettings &brush, Color main, Color sub, float pixel,
                               uint32_t seed, int boil, std::shared_ptr<const VectorDrawing> &shown_copy,
                               std::shared_ptr<const VectorDrawing> &rest_copy)
{
  {
    const std::lock_guard<std::mutex> lock(ahead_->mutex);
    for (const auto &[k, dabs] : ahead_->made) {
      if (k == key) {
        /* Made since this render began: taken now, as the next render would. */
        const std::lock_guard<std::mutex> hold(line_dabs_mutex_);
        dabs->used = render_serial_;
        line_dabs_.emplace(k, dabs);
        return false;
      }
    }
    if (!ahead_->making.insert(key).second) {
      return true;
    }
  }
  g_stamps_asked++;
  /* Copies of what they are laid from, one a drawing for all its lines. */
  if (!shown_copy) {
    shown_copy = std::make_shared<const VectorDrawing>(shown);
  }
  if (rest && !rest_copy) {
    rest_copy = std::make_shared<const VectorDrawing>(*rest);
  }
  struct Ask {
    uint64_t key = 0, moved = 0;
    std::shared_ptr<const VectorDrawing> shown, rest;
    Shape shape, rest_shape;
    BrushSettings brush;
    Color main, sub;
    float pixel = 1.0f, paper = 1.0f;
    uint32_t seed = 0;
    int boil = -1;
  };
  Ask ask{key,  ahead_->moved.load(), shown_copy, rest ? rest_copy : nullptr, shape, rest_shape ? *rest_shape : Shape(),
          brush, main, sub,         pixel,          traced_paper_frame(), seed,     boil};
  parallel_background([ahead = ahead_, ask = std::move(ask)] {
    std::shared_ptr<SharedDabs> made;
    /* Let go of unmade once the zoom has moved on (asked again at the next rest if still wanted). */
    if (ahead->moved.load() == ask.moved) {
      OANIM_PROFILE("stamps_ahead");
      traced_paper_frame_hold(ask.paper);
      made = std::make_shared<SharedDabs>();
      traced_line_dabs(*ask.shown, ask.shape, ask.rest.get(), ask.rest ? &ask.rest_shape : nullptr, ask.brush,
                       ask.main, ask.sub, ask.pixel, ask.seed, false, made->dabs, nullptr, nullptr, nullptr, ask.boil);
      traced_paper_frame_hold(0.0f);
    }
    const std::lock_guard<std::mutex> lock(ahead->mutex);
    ahead->making.erase(ask.key);
    if (made) {
      ahead->made.push_back({ask.key, std::move(made)});
    }
  });
  return true;
}
static uint64_t g_under_marked = 0;

uint64_t under_lines_marked(int on)
{
  if (on >= 0) {
    g_under_marked_on = on != 0;
  }
  return g_under_marked;
}

bool SceneRenderer::under_marked(const Document &doc, const Layer &layer, float opacity,
                                 const std::vector<uint64_t> &under) const
{
  /* A solid drawing at full strength (layer_draws_hard, its own masks aside): where it shows is where its samples are
   * covered, and its picture with the lines laid Atop it is the lines drawn over it there. A group's layers are each
   * drawn under their own masks, which a coverage of the group leaves out. Its masks and its groups' all cutting fills
   * and lines alike (no Fills Only or Lines Only card: the picture is laid on under the fills' masks, its lines
   * apart). The masking layers not groups (draw_layers would put their layers' masks in the stencil, over the
   * mark). The mark takes a stencil bit the masks' levels leave; GPU Geometry keeps the layer's own masks in the
   * depth. */
  return g_under_marked_on && gpu_geometry_ && !dry_masks_ && bound_ && opacity == 1.0f && !layer.is_group() &&
         (line_free_stencil_ | fill_free_stencil_) == 0 && layer_draws_hard(layer, true, false) &&
         mask_clauses_.levels.size() < size_t(MASK_LEVELS_MAX) &&
         std::all_of(under.begin(), under.end(), [&](uint64_t id) {
           const Layer *l = layer_find(const_cast<Document &>(doc), id);
           /* (Nor a piece it is patched over that has masks of its own: its line goes under those.) */
           return l && !l->is_group() && !(joint_patch_over(doc, layer, *l) && joint_masked_apart(doc, layer, *l));
         });
}

bool SceneRenderer::lines_twice_show(const Document &doc, const Layer &layer, const Layer &other)
{
  if (!joint_patch_over(doc, layer, other) || !layer_lines_see_through(doc, other)) {
    return false;
  }
  /* With another layer over the first, only the second shows there: all of it. */
  const std::vector<uint64_t> between = joint_layers_between(
      doc, layer, other, final_render_, [&](const Layer &l, Transform2D &r_rigid) -> const VectorDrawing * {
        if (!layer_has_modifier_effect(doc, l, final_render_)) {
          return &layer_drawing(doc, l);
        }
        const Evaluated &e = evaluated(doc, l);
        r_rigid = e.rigid;
        return &e.drawing;
      });
  return std::none_of(between.begin(), between.end(), [&](uint64_t id) {
    const Layer *l = layer_find(doc, id);
    return l && layer_shown_through_parents(doc, *l);
  });
}

void SceneRenderer::draw_under_marked(const Document &doc, const Layer &layer, Target *target, float opacity,
                                      const std::vector<uint64_t> &under)
{
  g_under_marked++;
  /* The layer as any other, under its masks. */
  {
    const uint64_t was = std::exchange(picturing_layer_, layer.id);
    draw_layer(doc, layer, Transform2D(), target, opacity);
    picturing_layer_ = was;
  }
  flush_batch();
  const PixelRect scissor_was = scissor_asked_;
  scissor(layer_region(doc, layer));
  /* What it draws, in the first stencil bit the masks' levels leave, where those levels hold (a coverage: a line's
   * pixels half opaque or more, so its soft outer row isn't, where the picture laid the lines on by its alpha). Not a
   * depth level: taking one back writes the depth the other way, which turns off the card's early depth test for
   * the rest of the frame (a test rig's fills and gradients after it took 15 ms more). Its lines Inside over their
   * own fill (line_covered) as plain solid lines on the same wire: a brushed line's coverage is all its stamps, where
   * its colour is one picture painted on the CPU (a test rig's Bangs: 11 ms of GPU and 11 of CPU a render). */
  const unsigned bit = 1u << mask_clauses_.levels.size();
  const MaskPass pass_was = mask_pass_;
  /* (A see-through line of a piece it is patched over shows beside it already, where its own line is cut away: again
   * there it would be darker.) */
  std::vector<const Layer *> whole, as_cut;
  for (const uint64_t id : under) {
    const Layer *other = layer_find(const_cast<Document &>(doc), id);
    (lines_twice_show(doc, layer, *other) ? as_cut : whole).push_back(other);
  }
  for (const std::vector<const Layer *> *others : {&whole, &as_cut}) {
    if (others->empty()) {
      continue;
    }
    mask_pass_ = MaskPass();
    coverage_test_ = required_stencil_;
    mask_pass_.covered_lines_plain = true;
    mask_pass_.joint_cut = others == &as_cut;
    draw_coverage(doc, layer, Transform2D(), bit, true);
    coverage_test_ = 0;
    mask_pass_ = pass_was;
    /* The lines drawn only there, within the layer's masks (its depth levels and stencil levels); the bit cleared. */
    const unsigned required_was = required_stencil_;
    required_stencil_ |= bit;
    lines_only_ = true;
    for (const Layer *other : *others) {
      lines_over_ = joint_patch_shaped(doc, layer, *other) ? layer.id : 0;
      draw_layer(doc, *other, Transform2D(), target, 1.0f);
      lines_over_ = 0;
    }
    lines_only_ = false;
    flush_batch();
    required_stencil_ = required_was;
    stencil_fill(bit, false);
  }
  scissor(scissor_was);
  use_color_stencil();
}

/* A layer's mask cards that are on (in renders or the viewport): each its steps, with the layers
 * still there (a step left with none is left out, and so is a card left with none). Clip to Below
 * comes in as a card (layer_mask_cards), first. */
struct CardRows {
  std::vector<SceneRenderer::MaskRow> steps;
  MaskCuts cuts = MaskCuts::All;
  /* End Lines at Edge with Ends: Brush (the lines it ends aren't sliced by it). */
  bool brush_ends = false;
  /* Its place among the layer's cards. */
  int index = 0;
};
static std::vector<CardRows> cards_of(const Document &doc, const Layer &layer, bool render, bool stamp_alpha)
{
  std::vector<CardRows> cards;
  int index = -1;
  const bool alpha_through = g_alpha_stencil_on && layer_takes_shape_masks(layer);
  std::vector<LayerMask> masks = alpha_through ? layer_mask_cards_both(doc, layer) : layer_mask_cards(doc, layer);
  cuts_tuck(doc, layer, render, masks);
  for (const LayerMask &m : masks) {
    index++;
    if (!(render ? m.render : m.enabled)) {
      continue;
    }
    /* An Alpha Mask whose layers are hard (alpha_card_hard) is a Shape Mask of them: through the stencil,
     * sample for sample, with no images of its own. The others are pictured (draw_layer_pictured). */
    const bool alpha = m.kind == MaskKind::Alpha;
    if (m.clip && (layer.id == g_clip_aside || clip_pictured(doc, layer, stamp_alpha))) {
      continue;
    }
    if (alpha && !alpha_card_hard(doc, m, stamp_alpha)) {
      continue;
    }
    g_alpha_stencil_taken += alpha ? 1 : 0;
    CardRows card;
    card.cuts = m.clip || alpha ? MaskCuts::All : m.cuts;
    bool flat = false;
    card.brush_ends = !alpha && mask_card_ends_lines(m, &flat) && !flat;
    card.index = index;
    const auto make_row = [&](auto &&make, const MaskStep &s, bool start) -> SceneRenderer::MaskRow {
      SceneRenderer::MaskRow row;
      row.step = s.order;
      row.mode = s.mode;
      row.invert = s.invert;
      row.combine = s.combine;
      row.grow = s.grow;
      row.fills_only = s.fills_only;
      row.strokes_only = s.strokes_only;
      row.filled = s.filled;
      /* (An Alpha Mask's Fills end at their lines' inner edge.) */
      row.inside_stroke = s.fills_only && (alpha || s.inside_stroke);
      if (!alpha) {
        row.extend = int(s.extend);
        row.clip = s.clip;
      }
      row.start_shown = start;
      row.group = s.group;
      row.whole = s.whole;
      row.as_drawn = alpha;
      for (const uint64_t id : s.layers) {
        if (id != 0 && id != layer.id && layer_find(doc, id)) {
          row.layers.push_back(id);
        }
      }
      for (const MaskStep &child : s.children) {
        SceneRenderer::MaskRow kid = make(make, child, false);
        if (!kid.layers.empty() || kid.whole) {
          row.kids.push_back(std::move(kid));
        }
      }
      return row;
    };
    for (const MaskStep &s : m.steps) {
      SceneRenderer::MaskRow row = make_row(make_row, s, m.start_shown);
      if (!row.layers.empty() || !row.kids.empty() || row.whole) {
        card.steps.push_back(std::move(row));
      }
    }
    if (!card.steps.empty()) {
      cards.push_back(std::move(card));
    }
  }
  std::stable_partition(cards.begin(), cards.end(), [](const CardRows &c) { return c.steps.front().clip; });
  /* Drawn for an Alpha Mask's area of its fills, or a shrunk one: cut to that part of its own shapes. */
  if (area_takes(layer) && g_area->trims()) {
    SceneRenderer::MaskRow row;
    row.layers = {layer.id};
    row.grow = g_area->grow;
    row.fills_only = row.inside_stroke = g_area->fills_only;
    row.strokes_only = g_area->strokes_only;
    row.filled = g_area->filled;
    row.as_drawn = true;
    CardRows card;
    card.index = -1;
    card.steps.push_back(std::move(row));
    cards.push_back(std::move(card));
  }
  return cards;
}

/* A layer's cards (cards_of), worked out again only once a revision has been given since (see Revision): they
 * depend on other layers too (Clip to Below, the layers rows name), so any change at all may change them. */
static const std::vector<CardRows> &kept_cards(const Document &doc, const Layer &layer, bool render,
                                               bool stamp_alpha)
{
  struct Kept {
    uint64_t latest = ~uint64_t(0);
    const Document *doc = nullptr;
    bool alpha_on = true, clip_aside = false;
    /* (Nor as an Alpha Mask's area of only some of it.) */
    AreaParts area;
    /* (Nor in an Alpha Mask's picture: cuts_tuck.) */
    bool in_mask = false;
    /* (In a hidden group's picture they aren't what they are elsewhere: MasksShownWithin.) */
    std::vector<uint64_t> within;
    /* (Nor for one piece of it: MaskPiecesScope.) */
    MaskPiece piece;
    std::vector<CardRows> cards;
  };
  static std::unordered_map<uint64_t, Kept> kept;
  const MaskPiece *now = mask_piece_now(layer.id);
  const MaskPiece piece = now ? *now : MaskPiece();
  const AreaParts area = area_takes(layer) && g_area->trims() ? *g_area : AreaParts();
  /* (Pieces kept side by side, by the layer they lie on; and areas.) */
  Kept &k = kept[(layer.id << 2 | (render ? 1 : 0) | (stamp_alpha ? 2 : 0) |
                  (now && !now->onto.empty() ? now->onto.front() << 32 : 0)) ^
                 (g_in_mask_picture ? uint64_t(1) << 59 : 0) ^
                 (area == AreaParts() ? 0 :
                                        (uint64_t(area.fills_only) << 61 | uint64_t(area.strokes_only) << 62 |
                                         uint64_t(area.filled) << 63 | uint64_t(1) << 60))];
  if (k.latest != revision_latest() || k.doc != &doc || k.alpha_on != g_alpha_stencil_on ||
      k.within != masks_shown_within() || !(k.piece == piece) || k.clip_aside != (layer.id == g_clip_aside) ||
      !(k.area == area) || k.in_mask != g_in_mask_picture)
  {
    k.cards = cards_of(doc, layer, render, stamp_alpha);
    k.latest = revision_latest();
    k.doc = &doc;
    k.alpha_on = g_alpha_stencil_on;
    k.within = masks_shown_within();
    k.piece = piece;
    k.clip_aside = layer.id == g_clip_aside;
    k.area = area;
    k.in_mask = g_in_mask_picture;
  }
  return k.cards;
}

/* Stencil bits: one result per masked level (0 to 3, MASK_LEVELS_MAX above), a spare for combining a clip base's
 * levels (4), the scratch a row's shape goes in (5), and the same two for a mask layer's own rows (6, 7). */
static constexpr unsigned MASK_SPARE = 1u << 4;
static constexpr unsigned MASK_SCRATCH = 1u << 5;
static constexpr unsigned MASK_NESTED = 1u << 6;
static constexpr unsigned MASK_NESTED_SCRATCH = 1u << 7;
static_assert(WINDING_BITS == (MASK_SPARE | MASK_SCRATCH | MASK_NESTED | MASK_NESTED_SCRATCH),
              "fills count winding only in the bits masks are worked out in");

const SceneRenderer::Evaluated &SceneRenderer::evaluated(const Document &doc, const Layer &layer)
{
  auto it = evaluated_.find(layer.id);
  if (it == evaluated_.end()) {
    Evaluated e;
    {
      const StatTimer stat_evaluate(STAT_EVALUATE);
      e.drawing = layer_evaluated_drawing(doc, layer, final_render_, &e.rigid);
    }
    it = evaluated_.emplace(layer.id, std::move(e)).first;
  }
  return it->second;
}

bool SceneRenderer::lines_by_edges(const Document &doc, const Layer &layer)
{
  if (layer.is_group()) {
    return std::any_of(layer.children.begin(), layer.children.end(),
                       [&](const Layer &child) { return lines_by_edges(doc, child); });
  }
  if (!layer.has_drawing() || !layer_has_modifier_effect(doc, layer, final_render_)) {
    return false;
  }
  const std::vector<Shape> &shapes = evaluated(doc, layer).drawing.shapes;
  return std::any_of(shapes.begin(), shapes.end(), [](const Shape &s) { return !s.line_edges.empty(); });
}

unsigned SceneRenderer::apply_masks(const Document &doc, const std::vector<const Layer *> &masked)
{
  MaskLevels levels;
  applied_line_free_ = 0;
  applied_edge_free_ = 0;
  applied_fill_free_ = 0;
  applied_depth_ = 0;
  /* GPU Geometry: the levels cutting fills and lines alike, for the depth (no limit but the depth's); the stencil
   * keeps the others, one bit of its four for working a depth level out in. */
  MaskLevels depth;
  std::vector<PixelRect> level_regions, depth_regions;
  const int stencil_max = gpu_geometry_ ? MASK_LEVELS_MAX - 1 : MASK_LEVELS_MAX;
  for (const Layer *l : masked) {
    const PixelRect region = layer_region(doc, *l);
    /* Its cards by what they cut: fills and lines (sliced), fills only (lines left alone or ended with
     * a brush), lines only (sliced); each kind a level its cards must all show in. */
    std::vector<std::vector<MaskRow>> both, fills, lines;
    /* A line drawn by its edges can't be ended with a brush: those cards cut it. They get levels of their own only
     * where there is such a line (there are few). */
    std::vector<std::vector<MaskRow>> fills_edges, edges;
    int by_edges = -1;
    for (const CardRows &card : kept_cards(doc, *l, final_render_, !solid_)) {
      const bool f = card.cuts != MaskCuts::Lines;
      const bool lp = card.cuts != MaskCuts::Fills && !card.brush_ends;
      if (card.brush_ends) {
        if (by_edges < 0) {
          by_edges = lines_by_edges(doc, *l);
        }
        if (by_edges > 0) {
          (f ? fills_edges : edges).push_back(card.steps);
          continue;
        }
      }
      if (f || lp) {
        (f && lp ? both : f ? fills : lines).push_back(card.steps);
      }
    }
    const auto push = [&](std::vector<std::vector<MaskRow>> &cards, bool line_free, bool fill_free,
                          bool edge_free = false) {
      if (gpu_geometry_ && !line_free && !fill_free && !cards.empty()) {
        if (depth.size() < DEPTH_LEVELS_MAX) {
          depth.push_back(std::move(cards));
          depth_regions.push_back(region);
        }
        return;
      }
      if (cards.empty() || int(levels.size()) >= stencil_max) {
        return;
      }
      applied_line_free_ |= line_free ? 1u << levels.size() : 0u;
      applied_edge_free_ |= edge_free ? 1u << levels.size() : 0u;
      applied_fill_free_ |= fill_free ? 1u << levels.size() : 0u;
      levels.push_back(std::move(cards));
      level_regions.push_back(region);
    };
    push(both, false, false);
    push(fills, true, false, true);
    push(fills_edges, true, false);
    push(lines, false, true);
    push(edges, true, true);
  }
  unsigned required = 0;
  for (size_t k = 0; k < levels.size(); k++) {
    required |= 1u << k;
  }
  if (gpu_geometry_ && bound_) {
    /* The depth's levels: those it holds already, in order (the masks of the groups shared with the last layer
     * drawn, usually), stay; the rest are let go of and the new ones pushed. Fewer than it holds need nothing. */
    HeldMasks &held = bound_->depth_levels;
    size_t same = 0;
    while (same < depth.size() && held.holds(same, depth[same], depth_regions[same])) {
      same++;
    }
    if (same < depth.size()) {
      flush_batch();
      /* Each level only where its layer draws (a level within one holding it: a group's layers draw inside it). */
      if (held.levels.size() > same) {
        scissor(depth_regions[same]);
        if (!scissor_empty()) {
          pop_depth_levels(unsigned(same));
        }
      }
      /* Worked out in the first bit the stencil's levels leave, with those above it free. */
      const unsigned bit = 1u << levels.size();
      const unsigned free = (MASK_SPARE | (MASK_SPARE - 1u)) & ~((bit << 1) - 1u);
      for (size_t k = same; k < depth.size(); k++) {
        scissor(depth_regions[k]);
        if (scissor_empty()) {
          continue;
        }
        evaluate_mask_cards(doc, depth[k], bit, MASK_SCRATCH, free);
        push_depth_level(unsigned(k + 1), bit);
      }
      scissor(PixelRect());
      held.levels.resize(same);
      held.regions.resize(same);
      held.levels.insert(held.levels.end(), depth.begin() + same, depth.end());
      held.regions.insert(held.regions.end(), depth_regions.begin() + same, depth_regions.end());
    }
    applied_depth_ = unsigned(depth.size());
  }
  bool held = levels.size() == mask_clauses_.levels.size();
  for (size_t k = 0; held && k < levels.size(); k++) {
    held = mask_clauses_.holds(k, levels[k], level_regions[k]);
  }
  if (held) {
    /* The same as the last thing drawn (its neighbour, usually): the stencil already holds them, and what waits
     * to be drawn in a batch can wait on (a flush for every layer drawn costs more than the drawing). */
    return required;
  }
  /* What waits is drawn under the stencil as it is, before the masks change it. */
  flush_batch();
  for (size_t k = 0; k < levels.size(); k++) {
    /* The levels after this one, and the spare, are free while it is worked out. Only where its layer draws. */
    const unsigned free = (MASK_SPARE | (MASK_SPARE - 1u)) & ~((2u << k) - 1u);
    scissor(level_regions[k]);
    if (scissor_empty()) {
      continue;
    }
    evaluate_mask_cards(doc, levels[k], 1u << k, MASK_SCRATCH, free);
  }
  scissor(PixelRect());
  mask_clauses_.levels = std::move(levels);
  mask_clauses_.regions = std::move(level_regions);
  return required;
}

void SceneRenderer::scissor(const PixelRect &rect)
{
  scissor_asked_ = rect;
  PixelRect r = rect;
  if (!limit_.whole && limited(bound_)) {
    if (r.whole) {
      r = limit_;
    }
    else {
      r.x0 = std::max(r.x0, limit_.x0);
      r.y0 = std::max(r.y0, limit_.y0);
      r.x1 = std::max(std::min(r.x1, limit_.x1), r.x0);
      r.y1 = std::max(std::min(r.y1, limit_.y1), r.y0);
    }
  }
  scissor_now_ = r;
  if (r.whole) {
    device_->set_scissor(false);
  }
  else {
    device_->set_scissor(true, r.x0, r.y0, r.x1, r.y1);
  }
}

bool SceneRenderer::changed_region(const Document &doc, const std::vector<DrawStep> &steps,
                                   const std::vector<uint64_t> &signatures, PixelRect *r_rect)
{
  if (steps.size() != last_layers_.size() || steps.size() != last_signatures_.size() ||
      signatures.size() != steps.size())
  {
    whole_reason_ = "layers added or taken out";
    return false;
  }
  float2 lo(1e30f, 1e30f), hi(-1e30f, -1e30f);
  const auto add = [&](const float2 p) {
    lo = float2(std::min(lo.x, p.x), std::min(lo.y, p.y));
    hi = float2(std::max(hi.x, p.x), std::max(hi.y, p.y));
  };
  /* Where a layer drew in the render that last drew it (layer_bounds_, in the document): one with no place noted
   * drew nothing then. */
  const auto drew_one = [&](uint64_t id) {
    const auto it = layer_bounds_.find(id);
    if (it == layer_bounds_.end()) {
      return true;
    }
    if (it->second.anywhere) {
      return false;
    }
    const LayerBounds &b = it->second;
    if (b.lo.x <= b.hi.x) {
      for (const float2 c : {b.lo, b.hi, float2(b.lo.x, b.hi.y), float2(b.hi.x, b.lo.y)}) {
        add(document_to_pixels_.apply(c));
      }
    }
    return true;
  };
  const std::function<bool(const Layer &)> drew = [&](const Layer &layer) {
    return layer.is_group() ? std::all_of(layer.children.begin(), layer.children.end(), drew) : drew_one(layer.id);
  };
  const auto make = [&](const Layer &layer) { make_drawn(doc, layer); };
  /* (What is made here doesn't count against this render's time for making drawings.) */
  const double made_was = made_ms_;
  const std::vector<uint64_t> &rests = rests_now_;
  bool known = true;
  for (size_t i = 0; i < steps.size() && known; i++) {
    if (draw_step_id(steps[i]) != last_layers_[i]) {
      whole_reason_ = "layers reordered";
      known = false;
      break;
    }
    if (signatures[i] == last_signatures_[i]) {
      continue;
    }
    const Layer &layer = *steps[i].layer;
    const MaskPiecesScope pieces(steps[i].pieces);
    const float2 lo_was = lo, hi_was = hi;
    lo = float2(1e30f, 1e30f);
    hi = float2(-1e30f, -1e30f);
    bool drew_known = drew(layer);
    /* (A group drawn as one: those deleted from it since, or moved out, drew there too.) */
    if (layer.is_group() && last_inside_.size() == steps.size()) {
      drew_known = drew_known && std::all_of(last_inside_[i].begin(), last_inside_[i].end(), drew_one);
    }
    const float2 then_lo = lo, then_hi = hi;
    lo = float2(std::min(lo.x, lo_was.x), std::min(lo.y, lo_was.y));
    hi = float2(std::max(hi.x, hi_was.x), std::max(hi.y, hi_was.y));
    if (render_stats_on()) {
      char text[160];
      std::snprintf(text, sizeof(text), "%s then %d %d %d %d; ", layer.name.c_str(), int(then_lo.x), int(then_lo.y),
                    int(then_hi.x), int(then_hi.y));
      changed_list_ += text;
    }
    if (rests.size() == steps.size() && last_rests_.size() == steps.size() && rests[i] == last_rests_[i]) {
      /* Only its drawing changed: where its paint steps that differ drew then and draw now. */
      float2 slo(1e30f, 1e30f), shi(-1e30f, -1e30f);
      const auto add_step = [&](const float2 p) {
        slo = float2(std::min(slo.x, p.x), std::min(slo.y, p.y));
        shi = float2(std::max(shi.x, p.x), std::max(shi.y, p.y));
      };
      if (changed_steps_region(doc, layer, [&] { make(layer); }, add_step)) {
        lo = lo_was;
        hi = hi_was;
        if (slo.x <= shi.x) {
          add(slo);
          add(shi);
        }
        if (render_stats_on()) {
          char text[160];
          std::snprintf(text, sizeof(text), "%s steps %d %d %d %d | ", layer.name.c_str(), int(slo.x), int(slo.y),
                        int(shi.x), int(shi.y));
          changed_list_ += text;
        }
        continue;
      }
    }
    if (!drew_known) {
      whole_reason_ = "a changed layer drew anywhere";
      known = false;
      break;
    }
    make(layer);
    const PixelRect now = layer_shown_region(doc, layer);
    if (now.whole) {
      whole_reason_ = "a changed layer draws anywhere";
      known = false;
      break;
    }
    if (render_stats_on()) {
      char text[80];
      std::snprintf(text, sizeof(text), "now %d %d %d %d | ", now.x0, now.y0, now.x1, now.y1);
      changed_list_ += text;
    }
    if (now.x0 < now.x1 && now.y0 < now.y1) {
      add(float2(float(now.x0), float(now.y0)));
      add(float2(float(now.x1), float(now.y1)));
    }
  }
  made_ms_ = made_was;
  if (!known) {
    return false;
  }
  PixelRect r;
  r.whole = false;
  if (lo.x <= hi.x) {
    /* A few pixels more all round, for edges smoothed over a pixel's samples. */
    constexpr int PAD = 4;
    r.x0 = std::clamp(int(std::floor(lo.x)) - PAD, 0, width_);
    r.y0 = std::clamp(int(std::floor(lo.y)) - PAD, 0, height_);
    r.x1 = std::clamp(int(std::ceil(hi.x)) + PAD, r.x0, width_);
    r.y1 = std::clamp(int(std::ceil(hi.y)) + PAD, r.y0, height_);
  }
  /* Most of the image: drawn whole, which may make the layers' runs (a part drawn can't). */
  if (double(r.x1 - r.x0) * double(r.y1 - r.y0) > 0.5 * double(width_) * double(height_)) {
    whole_reason_ = "over half the image changed";
    return false;
  }
  *r_rect = r;
  return true;
}

bool SceneRenderer::limited(const Target *target) const
{
  /* An image of its own size (a line painted finer) has its own pixels; a line's picture kept for the next render
   * is drawn whole. */
  if (!target || target->width > 0) {
    return false;
  }
  return true;
}

void SceneRenderer::step_bounds(PaintStep &step)
{
  if (step.bounded) {
    return;
  }
  float2 lo(1e30f, 1e30f), hi(-1e30f, -1e30f);
  const auto add = [&](float x, float y) {
    lo = float2(std::min(lo.x, x), std::min(lo.y, y));
    hi = float2(std::max(hi.x, x), std::max(hi.y, y));
  };
  for (const Vertex &v : step.vertices) {
    add(v.x, v.y);
  }
  for (const std::vector<BrushVertex> &list : step.dabs_drawn().per_image) {
    for (const BrushVertex &v : list) {
      add(v.x, v.y);
    }
  }
  if (step.picture) {
    const float side = step.picture->pixel_size * float(RASTER_TILE);
    for (const auto &item : step.picture->tiles) {
      const float x0 = float(raster_tile_x(item.first)) * side, y0 = float(raster_tile_y(item.first)) * side;
      add(x0, y0);
      add(x0 + side, y0 + side);
    }
  }
  step.lo = lo;
  step.hi = hi;
  step.bounded = true;
}

SceneRenderer::PixelRect SceneRenderer::layer_region(const Document &doc, const Layer &layer)
{
  auto &regions = g_area ? area_regions_ : regions_[alpha_source_pass_];
  if (auto it = regions.find(layer.id); it != regions.end()) {
    return it->second;
  }
  float2 lo(1e30f, 1e30f), hi(-1e30f, -1e30f);
  bool whole = false;
  const auto add = [&](const PixelRect &r) {
    if (r.whole) {
      whole = true;
    }
    else if (r.x0 < r.x1 && r.y0 < r.y1) {
      lo = float2(std::min(lo.x, float(r.x0)), std::min(lo.y, float(r.y0)));
      hi = float2(std::max(hi.x, float(r.x1)), std::max(hi.y, float(r.y1)));
    }
  };
  if (layer.is_group()) {
    for (const Layer &child : layer.children) {
      if (shown(child) && child.opacity > 0.0f) {
        add(layer_region(doc, child));
      }
    }
  }
  else if (layer.is_media() || layer.is_raster() || layer.is_gradient() || !layer.has_shapes()) {
    /* (A gradient fills the frame, with no shapes to go by.) */
    whole = layer.is_media() || layer.is_gradient() || (layer.is_raster() && !layer.raster.tiles.empty());
  }
  else if (const auto drawn = drawn_.find(layer.id); drawn == drawn_.end()) {
    /* Unknown, so anywhere; but a drawing with no shapes (a switch's or a group's empty one) covers nothing. Taken for
     * the whole canvas, each made every mask of its group's work on all of it, and any change redraw everything. */
    whole = !drew_nothing_.contains(layer.id) &&
            (!layer_drawing(doc, layer).shapes.empty() || layer_has_modifier_effect(doc, layer, final_render_));
  }
  else if (auto kept = tessellated_.find(drawn->second.key);
           kept == tessellated_.end() &&
           [&] {
             /* Not made yet: what stands in for it (the same shapes in the layer's space, made for another zoom). */
             const auto other = drawn->second.any_zoom ? tessellated_any_zoom_.find(drawn->second.any_zoom)
                                                       : tessellated_any_zoom_.end();
             if (other != tessellated_any_zoom_.end()) {
               kept = tessellated_.find(other->second);
             }
             return kept == tessellated_.end();
           }())
  {
    whole = true;
  }
  else {
    const Transform2D m = document_to_pixels_ * drawn->second.transform;
    for (PaintStep &step : kept->second.steps) {
      step_bounds(step);
      if (step.lo.x > step.hi.x) {
        continue;
      }
      for (const float2 c : {step.lo, step.hi, float2(step.lo.x, step.hi.y), float2(step.hi.x, step.lo.y)}) {
        const float2 p = m.apply(c);
        lo = float2(std::min(lo.x, p.x), std::min(lo.y, p.y));
        hi = float2(std::max(hi.x, p.x), std::max(hi.y, p.y));
      }
    }
  }
  /* An Alpha Mask's area of its shapes filled, or grown, reaches past what is drawn. */
  whole |= area_takes(layer) && g_area->filled;
  PixelRect r;
  if (!whole) {
    r.whole = false;
    if (lo.x <= hi.x) {
      /* A few pixels more all round: a drawing standing in as made for a nearby zoom lies a little differently. */
      const int PAD = 3 + (area_takes(layer) ? int(std::ceil(std::max(g_area->grow, 0.0f) * 1.1f)) : 0);
      r.x0 = std::clamp(int(std::floor(lo.x)) - PAD, 0, width_);
      r.y0 = std::clamp(int(std::floor(lo.y)) - PAD, 0, height_);
      r.x1 = std::clamp(int(std::ceil(hi.x)) + PAD, 0, width_);
      r.y1 = std::clamp(int(std::ceil(hi.y)) + PAD, 0, height_);
    }
  }
  regions[layer.id] = r;
  return r;
}

SceneRenderer::PixelRect SceneRenderer::rect_met(const PixelRect &a, const PixelRect &b)
{
  if (a.whole) {
    return b;
  }
  if (b.whole) {
    return a;
  }
  PixelRect r;
  r.whole = false;
  r.x0 = std::max(a.x0, b.x0);
  r.y0 = std::max(a.y0, b.y0);
  r.x1 = std::max(std::min(a.x1, b.x1), r.x0);
  r.y1 = std::max(std::min(a.y1, b.y1), r.y0);
  return r;
}

SceneRenderer::PixelRect SceneRenderer::mask_source_region(const Document &doc, const Layer &layer, bool every)
{
  if (!layer.is_group()) {
    /* (Asked for before its drawing was made, it was anywhere: made now, its place is known.) */
    auto &regions = regions_[alpha_source_pass_];
    if (const auto it = regions.find(layer.id); it != regions.end() && it->second.whole) {
      regions.erase(it);
    }
    return layer_region(doc, layer);
  }
  PixelRect r;
  r.whole = false;
  for (const Layer &child : layer.children) {
    if (!every && (!shown(child) || child.opacity <= 0.0f)) {
      continue;
    }
    const PixelRect c = mask_source_region(doc, child, every);
    if (c.whole) {
      return c;
    }
    if (c.x0 < c.x1 && c.y0 < c.y1) {
      const bool first = r.x0 >= r.x1 || r.y0 >= r.y1;
      r.x0 = first ? c.x0 : std::min(r.x0, c.x0);
      r.y0 = first ? c.y0 : std::min(r.y0, c.y0);
      r.x1 = first ? c.x1 : std::max(r.x1, c.x1);
      r.y1 = first ? c.y1 : std::max(r.y1, c.y1);
    }
  }
  return r;
}

bool SceneRenderer::masks_bound(const Document &doc, const Layer &layer, PixelRect *r_bound)
{
  bool bounded = false;
  PixelRect bound;
  /* (An Alpha Mask's Fill Every Shape fills shapes that draw nothing, whose place isn't known.) */
  const auto fills_unseen = [](const auto &s) {
    if constexpr (requires { s.as_drawn; }) {
      return s.as_drawn;
    }
    else {
      return true;
    }
  };
  /* A card bounds the layer where it starts with nothing shown, masks all of it, and every step that adds paints its
   * layers' own shapes (not their outside, a group's, Show All, an Extend or a Grow outwards): only where those
   * layers show can anything. Steps that take away only take away. */
  const auto card_bound = [&](bool start_shown, MaskCuts cuts, const auto &steps, bool alpha, bool clip, PixelRect *r_card) {
    if (start_shown || cuts != MaskCuts::All || steps.empty()) {
      return false;
    }
    /* (Its layers' places as they are drawn, whatever area the layer itself is drawn for.) */
    struct AreaAway {
      const AreaParts *was = std::exchange(g_area, nullptr);
      ~AreaAway() { g_area = was; }
    } area_away;
    float2 lo(1e30f, 1e30f), hi(-1e30f, -1e30f);
    for (const auto &s : steps) {
      if (s.mode != MaskMode::Add) {
        continue;
      }
      if (s.invert || s.group || s.whole || int(s.extend) != 0 || s.grow > 0.0f || (s.filled && fills_unseen(s))) {
        return false;
      }
      for (const uint64_t id : s.layers) {
        const Layer *l = layer_find(doc, id);
        if (!l) {
          continue;
        }
        /* (Made now if it isn't yet, as the changed layer is, so its region is known: shown or hidden, as a mask shape
         * is often kept hidden, and unbounded its layer took an image the canvas's size. What Clip to Below clips to
         * lends only what shows.) */
        PixelRect r;
        if (clip) {
          const LocalViewAway away(*this);
          make_drawn(doc, *l);
          r = layer_shown_region(doc, *l);
        }
        else {
          /* (Nor is what the picture being drawn leaves out left out of its layers' own masks: draw_alpha_source.) */
          const bool alpha_was = std::exchange(alpha_source_pass_, true);
          const std::vector<uint64_t> *left_out_was = std::exchange(alpha_left_out_, nullptr);
          make_drawn(doc, *l);
          r = mask_source_region(doc, *l, !alpha);
          alpha_left_out_ = left_out_was;
          alpha_source_pass_ = alpha_was;
        }
        if (r.whole) {
          return false;
        }
        if (r.x0 < r.x1 && r.y0 < r.y1) {
          lo = float2(std::min(lo.x, float(r.x0)), std::min(lo.y, float(r.y0)));
          hi = float2(std::max(hi.x, float(r.x1)), std::max(hi.y, float(r.y1)));
        }
      }
    }
    r_card->whole = false;
    if (lo.x <= hi.x) {
      r_card->x0 = int(lo.x);
      r_card->y0 = int(lo.y);
      r_card->x1 = int(hi.x);
      r_card->y1 = int(hi.y);
    }
    else {
      r_card->x0 = r_card->y0 = r_card->x1 = r_card->y1 = 0;
    }
    return true;
  };
  for (const CardRows &card : kept_cards(doc, layer, final_render_, !solid_)) {
    PixelRect r;
    if (card_bound(card.steps.front().start_shown, card.cuts, card.steps, false, false, &r)) {
      bound = bounded ? rect_met(bound, r) : r;
      bounded = true;
    }
  }
  for (const LayerMask &card : alpha_cards(doc, layer, final_render_, !solid_)) {
    PixelRect r;
    if (card_bound(card.start_shown, MaskCuts::All, card.steps, true, card.clip, &r)) {
      bound = bounded ? rect_met(bound, r) : r;
      bounded = true;
    }
  }
  if (bounded) {
    *r_bound = bound;
  }
  return bounded;
}

void SceneRenderer::make_drawn(const Document &doc, const Layer &layer)
{
  if (layer.is_group()) {
    for (const Layer &child : layer.children) {
      make_drawn(doc, child);
    }
    return;
  }
  if (layer.is_media() || layer.is_raster() || !layer.has_drawing() || drawn_.count(layer.id) ||
      !layer_shown_through_parents(doc, layer) || !shown(layer))
  {
    return;
  }
  preparing_ = true;
  make_only_ = true;
  draw_drawing(doc, layer, layer_world_transform(doc, layer.id), 1.0f);
  make_only_ = false;
  preparing_ = false;
}

SceneRenderer::PixelRect SceneRenderer::layer_shown_region(const Document &doc, const Layer &layer)
{
  /* A layer reached again through masks of its own masks' layers: what it draws, unbounded. */
  if (std::find(shown_region_busy_.begin(), shown_region_busy_.end(), layer.id) != shown_region_busy_.end()) {
    return layer_region(doc, layer);
  }
  shown_region_busy_.push_back(layer.id);
  PixelRect r;
  if (layer.is_group()) {
    r.whole = false;
    float2 lo(1e30f, 1e30f), hi(-1e30f, -1e30f);
    for (const Layer &child : layer.children) {
      if (!shown(child) || child.opacity <= 0.0f) {
        continue;
      }
      const PixelRect c = layer_shown_region(doc, child);
      if (c.whole) {
        r.whole = true;
        break;
      }
      if (c.x0 < c.x1 && c.y0 < c.y1) {
        lo = float2(std::min(lo.x, float(c.x0)), std::min(lo.y, float(c.y0)));
        hi = float2(std::max(hi.x, float(c.x1)), std::max(hi.y, float(c.y1)));
      }
    }
    if (!r.whole && lo.x <= hi.x) {
      r.x0 = int(lo.x);
      r.y0 = int(lo.y);
      r.x1 = int(hi.x);
      r.y1 = int(hi.y);
    }
  }
  else {
    r = layer_region(doc, layer);
  }
  PixelRect bound;
  if (masks_bound(doc, layer, &bound)) {
    r = rect_met(r, bound);
  }
  shown_region_busy_.pop_back();
  return r;
}

void SceneRenderer::push_depth_level(unsigned level, unsigned bit)
{
  flush_batch();
  /* The bit kept only where the levels before hold (from the second level on; everything holds level 0). */
  if (level > 1) {
    gpu::Draw keep;
    keep.state.program = gpu::Program::Stencil;
    keep.state.write_color = false;
    keep.state.stencil = {true, gpu::Compare::Equal, stencil_bits(bit), stencil_bits(bit), gpu::StencilOp::Keep,
                          gpu::StencilOp::Keep, stencil_bits(bit), false, gpu::StencilOp::Zero};
    keep.state.depth = short_of_level(level - 1);
    keep.state.depth_test = gpu::Compare::LessEqual;
    keep.count = 3;
    device_->draw(keep);
  }
  /* Then the level written there, and the bit cleared. */
  gpu::Draw write;
  write.state.program = gpu::Program::Stencil;
  write.state.write_color = false;
  write.state.stencil = {true,
                         gpu::Compare::Equal,
                         stencil_bits(bit),
                         stencil_bits(bit),
                         gpu::StencilOp::Keep,
                         gpu::StencilOp::Zero,
                         stencil_bits(bit)};
  write.state.depth = level_depth(level);
  write.state.depth_write = true;
  write.count = 3;
  device_->draw(write);
}

void SceneRenderer::pop_depth_levels(unsigned level)
{
  flush_batch();
  gpu::Draw back;
  back.state.program = gpu::Program::Stencil;
  back.state.write_color = false;
  back.state.stencil.test = false;
  back.state.depth = level_depth(level);
  back.state.depth_test = gpu::Compare::Less;
  back.state.depth_write = true;
  back.count = 3;
  device_->draw(back);
}

void SceneRenderer::evaluate_mask_cards(const Document &doc, const std::vector<std::vector<MaskRow>> &cards,
                                        unsigned result, unsigned scratch, unsigned free)
{
  for (size_t c = 0; c < cards.size(); c++) {
    if (c == 0) {
      evaluate_mask_rows(doc, cards[c], result, scratch, false, free);
      continue;
    }
    if (!(free & MASK_SPARE)) {
      break;
    }
    evaluate_mask_rows(doc, cards[c], MASK_SPARE, scratch, false, free & ~MASK_SPARE);
    stencil_where(MASK_SPARE, 0, result, 0);
  }
}

void SceneRenderer::stencil_where(unsigned test, unsigned value, unsigned write, unsigned ref)
{
  if (dry_masks_) {
    return;
  }
  flush_batch();
  gpu::Draw draw;
  /* The reference holds both the value tested (under `test`) and the one written (under `write`). */
  draw.state = stencil_state(gpu::Compare::Equal, value | (ref & ~test), test, write);
  draw.count = 3;
  device_->draw(draw);
  if (write & WINDING_BITS) {
    bound_->fan_dirty = true;
  }
}

void SceneRenderer::evaluate_mask_rows(const Document &doc, const std::vector<MaskRow> &rows, unsigned result,
                                       unsigned scratch, bool nested, unsigned free)
{
  /* The card starts as its Start With says (white: everything shown), and its steps paint on it, top
   * to bottom. */
  stencil_fill(result, rows.front().start_shown);
  const bool as_drawn_was = coverage_as_drawn_;
  const AreaParts *area_was = std::exchange(g_area, nullptr);
  for (const MaskRow &row : rows) {
    coverage_as_drawn_ = row.as_drawn;
    /* Painted on the result: where the row's shape is (or with Invert, where it isn't). */
    const auto paint = [&]() {
      const unsigned inside = row.invert ? 0u : scratch;
      switch (row.mode) {
        case MaskMode::Add:
          stencil_where(scratch, inside, result, result);
          break;
        case MaskMode::Subtract:
          stencil_where(scratch, inside, result, 0);
          break;
      }
    };
    if (row.whole) {
      stencil_fill(result, row.mode == MaskMode::Add);
      continue;
    }
    /* A group's shape is its own rows on nothing, worked out into the scratch with a scratch of their own. With no
     * bit for that, deep in a clip base's masks, it paints nothing. */
    if (row.group) {
      const unsigned inner = !nested ? MASK_NESTED : (free & (~free + 1u));
      if (inner && !row.kids.empty()) {
        evaluate_mask_rows(doc, row.kids, scratch, inner, true, (nested ? free : free | MASK_NESTED_SCRATCH) & ~inner & ~scratch);
        paint();
      }
      continue;
    }
    /* The row's shape: its layers combined (as one, or the first minus the others, or where they all
     * are), grown or shrunk. Shrinking draws the areas, then clears a band around each area's edge,
     * then draws the lines (thinner). */
    stencil_fill(scratch, false);
    static const MaskPass::Stage SHRINK[] = {MaskPass::Areas, MaskPass::Bands, MaskPass::Lines};
    static const MaskPass::Stage GROW[] = {MaskPass::All};
    /* Inside the Stroke shrinks each area by its line's half width (worked out per shape). */
    const bool shrink = row.grow < 0.0f || row.inside_stroke;
    /* Each layer's lines trim only its own fills: worked out a layer at a time on a spare bit, then
     * added, so a group's inner lines (strands drawn over another layer's fill) don't cut the
     * fills of the layers around them. */
    const unsigned own = !nested ? MASK_NESTED_SCRATCH : 0u;
    const bool per_leaf = row.inside_stroke && !row.clip && own;
    /* One of the row's layers (a group: its layers together) into `bit`, a layer at a time with
     * Inside the Stroke. */
    const auto draw_one = [&](const Layer &source, unsigned bit) {
      if (!per_leaf) {
        for (int s = 0; s < (shrink ? 3 : 1); s++) {
          mask_pass_ = {row.grow, shrink ? SHRINK[s] : GROW[0], row.fills_only, row.filled, row.extend,
                        row.strokes_only, row.inside_stroke, row.as_drawn};
          draw_mask_source(doc, source, bit, nested);
        }
        return;
      }
      stencil_fill(own, false);
      std::function<void(const Layer &)> each_layer = [&](const Layer &layer) {
        if (layer.is_group()) {
          for (const Layer &child : layer.children) {
            each_layer(child);
          }
          return;
        }
        for (const MaskPass::Stage stage : SHRINK) {
          mask_pass_ = {row.grow, stage, row.fills_only, row.filled, row.extend, row.strokes_only, row.inside_stroke,
                        row.as_drawn};
          draw_mask_source(doc, layer, own, nested);
        }
        /* Into the shape, and the bit cleared for the next. */
        stencil_where(own, own, bit, bit);
        stencil_fill(own, false);
      };
      each_layer(source);
    };
    /* Difference and Intersection: each layer's shape on a bit of its own, then into the row's (a
     * Clip to Below step has one layer). Short of a bit (deep in a clip base's masks), as one. */
    unsigned operand = 0;
    if (row.combine != MaskCombine::Union && !row.clip && row.layers.size() > 1) {
      operand = !nested ? MASK_NESTED : (free & (~free + 1u));
    }
    if (operand) {
      bool first = true;
      for (const uint64_t id : row.layers) {
        const Layer *source = layer_find(doc, id);
        if (!source) {
          continue;
        }
        stencil_fill(operand, false);
        draw_one(*source, operand);
        if (first) {
          stencil_where(operand, operand, scratch, scratch);
        }
        else if (row.combine == MaskCombine::Difference) {
          stencil_where(operand, operand, scratch, 0);
        }
        else {
          stencil_where(operand, 0, scratch, 0);
        }
        first = false;
      }
      stencil_fill(operand, false);
    }
    else if (per_leaf) {
      for (const uint64_t id : row.layers) {
        if (const Layer *source = layer_find(doc, id)) {
          draw_one(*source, scratch);
        }
      }
    }
    for (int s = 0; s < (shrink ? 3 : 1) && !per_leaf && !operand; s++) {
      for (const uint64_t id : row.layers) {
        if (const Layer *source = layer_find(doc, id)) {
          mask_pass_ = {row.grow, shrink ? SHRINK[s] : GROW[0], row.fills_only, row.filled, row.extend,
                        row.strokes_only, row.inside_stroke, row.as_drawn};
          if (row.clip) {
            /* Clip to Below: what the base shows, not every shape in it. */
            std::vector<const Layer *> chain;
            mask_pass_ = {};
            mask_pass_.exclude_strokes = row.fills_only;
            draw_clip_base(doc, *source, scratch, nested, free, chain);
          }
          else {
            draw_mask_source(doc, *source, scratch, nested);
          }
        }
      }
    }
    mask_pass_ = {};
    paint();
  }
  coverage_as_drawn_ = as_drawn_was;
  g_area = area_was;
}

void SceneRenderer::draw_mask_preview(const Document &doc, const Layer &layer)
{
  flush_batch();
  /* The card alone (all of the layer's cards that mask that part without one); lines ended at an
   * edge count by their card's shape. */
  const MaskCuts skip = mask_preview_lines_ ? MaskCuts::Fills : MaskCuts::Lines;
  std::vector<std::vector<MaskRow>> cards;
  for (CardRows &card : cards_of(doc, layer, false, !solid_)) {
    const bool picked = mask_preview_upto_ >= 0 ? card.index == mask_preview_upto_ : card.cuts != skip;
    if (picked) {
      /* A masking area's own View: only as far as that area. */
      if (mask_preview_step_ >= 0) {
        std::erase_if(card.steps, [&](const MaskRow &row) { return row.step > mask_preview_step_; });
        for (MaskRow &row : card.steps) {
          std::erase_if(row.kids, [&](const MaskRow &kid) { return kid.step > mask_preview_step_; });
        }
      }
      if (!card.steps.empty()) {
        cards.push_back(std::move(card.steps));
      }
    }
  }
  unsigned required = 0;
  if (!cards.empty()) {
    evaluate_mask_cards(doc, cards, 1u, MASK_SCRATCH, (MASK_SPARE | (MASK_SPARE - 1u)) & ~1u);
    required = 1u;
  }
  mask_clauses_.clear();
  required_stencil_ = 0;
  /* Over the drawing at 90%, so it shows faintly through: white where every level shows the layer,
   * black elsewhere. */
  const Transform2D to_document = document_to_pixels_.inverted();
  const float2 a = to_document.apply({0.0f, 0.0f}), b = to_document.apply({float(width_), float(height_)});
  const float x0 = std::min(a.x, b.x), x1 = std::max(a.x, b.x), y0 = std::min(a.y, b.y), y1 = std::max(a.y, b.y);
  constexpr float alpha = 0.9f;
  for (const bool shows : {true, false}) {
    if (required == 0 && !shows) {
      continue;
    }
    paint_ = color_state(required, 0);
    if (!shows) {
      paint_.stencil.compare = gpu::Compare::NotEqual;
    }
    /* Premultiplied. */
    const float v = shows ? alpha : 0.0f;
    const std::vector<Vertex> quad = {{x0, y0, v, v, v, alpha}, {x1, y0, v, v, v, alpha}, {x1, y1, v, v, v, alpha},
                                      {x0, y0, v, v, v, alpha}, {x1, y1, v, v, v, alpha}, {x0, y1, v, v, v, alpha}};
    draw_vertices(quad, Transform2D());
  }
}

void SceneRenderer::draw_clip_base(const Document &doc, const Layer &layer, unsigned bit, bool nested, unsigned free,
                                    std::vector<const Layer *> &chain)
{
  const LocalViewAway away(*this);
  /* Hidden layers (and guides in a render) don't show, so they don't clip, unlike a mask row's. */
  if (!shown(layer) || layer.opacity <= 0.0f) {
    return;
  }
  chain.push_back(&layer);
  if (layer.is_group()) {
    for (const Layer &child : layer.children) {
      draw_clip_base(doc, child, bit, nested, free, chain);
    }
  }
  else {
    /* Where the layer's masks and its groups' (down from the base) all show it, as they draw: each
     * level's rows into a result bit (their layers' own masks counting), the next levels into another
     * and kept only where both hold. Short of free bits, one level deep in the nested bits. */
    unsigned bits[3] = {0, 0, 0};
    int count = 0;
    for (unsigned b = 1; b <= MASK_SPARE && count < 3; b <<= 1) {
      if (free & b) {
        bits[count++] = b;
      }
    }
    const bool deep = count >= 2;
    const unsigned result = deep ? bits[0] : MASK_NESTED;
    const unsigned scratch = deep ? bits[1] : MASK_NESTED_SCRATCH;
    const unsigned more = deep ? bits[2] : MASK_SPARE & free;
    unsigned test = 0;
    if (!nested) {
      const MaskPass pass = mask_pass_;
      for (const Layer *l : chain) {
        /* The base shows as its fills do: its cards that mask only lines left out. */
        for (const CardRows &card : cards_of(doc, *l, final_render_, !solid_)) {
          if (card.cuts == MaskCuts::Lines) {
            continue;
          }
          if (test == 0) {
            evaluate_mask_rows(doc, card.steps, result, scratch, !deep);
            test = result;
          }
          else if (more) {
            evaluate_mask_rows(doc, card.steps, more, scratch, !deep);
            stencil_where(more, 0, result, 0);
          }
        }
      }
      mask_pass_ = pass;
    }
    coverage_test_ = test;
    draw_coverage(doc, layer, Transform2D(), bit, true);
    coverage_test_ = 0;
  }
  chain.pop_back();
}

void SceneRenderer::draw_mask_source(const Document &doc, const Layer &source, unsigned bit, bool /*nested*/)
{
  /* The mask layer's shapes as drawn, before any masks of its own (they mask how it shows, not the
   * shape it lends; only Clip to Below takes what its base shows). */
  coverage_test_ = 0;
  draw_coverage(doc, source, Transform2D(), bit, mask_pass_.stage != MaskPass::Bands);
}

void SceneRenderer::draw_coverage(const Document &doc, const Layer &layer, const Transform2D & /*parent*/, unsigned bit,
                                  bool set)
{
  /* An Alpha Mask's: as its picture draws it (shown(), alpha_source_pass_): a switch's drawing it doesn't show left
   * out, a layer hidden by its own eye still there. */
  if (coverage_as_drawn_ && (final_render_ ? layer.switched_out : layer.edit_out)) {
    return;
  }
  if (!dry_masks_) {
    flush_batch();
  }
  /* Hidden layers still mask: a mask shape is often kept hidden. */
  if (layer.is_group()) {
    for (const Layer &child : layer.children) {
      draw_coverage(doc, child, Transform2D(), bit, set);
    }
    return;
  }
  const Transform2D transform = layer_world_transform(doc, layer.id);
  /* With coverage_test_, only where those bits are set (the mask layer's own masks). */
  if (!dry_masks_) {
    paint_ = stencil_state(coverage_test_ ? gpu::Compare::Equal : gpu::Compare::Always,
                           (set ? bit : 0u) | coverage_test_, coverage_test_ ? coverage_test_ : bit, bit);
    if (bit & WINDING_BITS) {
      bound_->fan_dirty = true;
    }
  }
  coverage_pass_ = true;
  draw_drawing(doc, layer, transform, 1.0f);
  coverage_pass_ = false;
}

static uint64_t hash_mix(uint64_t h, uint64_t v)
{
  h ^= v + 0x9e3779b97f4a7c15ull + (h << 6) + (h >> 2);
  return h * 0xff51afd7ed558ccdull;
}

static uint64_t hash_float(uint64_t h, float f)
{
  uint32_t bits;
  std::memcpy(&bits, &f, sizeof(bits));
  return hash_mix(h, bits);
}

static uint64_t hash_color(uint64_t h, const Color &c)
{
  return hash_float(hash_float(hash_float(hash_float(h, c.r), c.g), c.b), c.a);
}

/* A hash of many numbers, quick: four lanes a processor works side by side, two floats a step, joined at the end. (Every
 * drawing of a rig is hashed at each edit, tens of thousands of points: one float after another took a fifth of a
 * frame.) */
struct LaneHash {
  uint64_t lane[4] = {0x9e3779b97f4a7c15ull, 0xc2b2ae3d27d4eb4full, 0x165667b19e3779f9ull, 0x27d4eb2f165667c5ull};

  static uint64_t pair(float a, float b)
  {
    return uint64_t(std::bit_cast<uint32_t>(a)) << 32 | std::bit_cast<uint32_t>(b);
  }
  void four(uint64_t a, uint64_t b, uint64_t c, uint64_t d)
  {
    lane[0] = hash_mix(lane[0], a);
    lane[1] = hash_mix(lane[1], b);
    lane[2] = hash_mix(lane[2], c);
    lane[3] = hash_mix(lane[3], d);
  }
  uint64_t joined(uint64_t h) const
  {
    for (const uint64_t l : lane) {
      h = hash_mix(h, l);
    }
    return h;
  }
};

/* Everything a drawing's outlines and triangles are made from (shape_outline, shape_runs and the
 * tessellators), and nothing they aren't (selection, keys, weights, names). With `unit`, the points are
 * taken relative to the first, to that size (the same for the drawing moved whole). */
static uint64_t drawing_geometry_hash(const VectorDrawing &d, float unit = 0.0f)
{
  uint64_t h = hash_mix(0, d.points.size());
  const float2 origin = unit > 0.0f && !d.points.empty() ? d.points[0].pos : float2();
  const auto pair = LaneHash::pair;
  /* (To the unit: 64 bits a number, as far apart as they may be.) */
  const auto rounded = [unit](float v) { return uint64_t(std::llround(v / unit)); };
  LaneHash points;
  for (const MeshPoint &p : d.points) {
    /* What the pen did there and the point's own size and flow (Thickness on the setup frame) too: a brushed line's
     * stamps are made from them. */
    const uint64_t place = unit > 0.0f ? hash_mix(rounded(p.pos.x - origin.x), rounded(p.pos.y - origin.y)) :
                                         pair(p.pos.x, p.pos.y);
    points.four(place, pair(p.radius, p.opacity), pair(p.stamp_turn, p.pressure), pair(p.tilt, p.speed));
    points.four(pair(p.azimuth, p.taper), pair(p.size_scale, p.flow_scale),
                uint64_t(std::bit_cast<uint32_t>(p.stamp_carry)) << 32 | uint64_t(p.size_fixed) |
                    uint64_t(p.flow_fixed) << 1 | uint64_t(p.added) << 2,
                uint64_t(p.stamp_random) << 32 | uint64_t(uint32_t(p.stamp_count)));
  }
  h = hash_mix(points.joined(h), d.curves.size());
  LaneHash curves;
  for (const Curve &c : d.curves) {
    h = hash_mix(hash_mix(h, c.points.size()), c.closed ? 1 : 0);
    for (const CurvePoint &cp : c.points) {
      curves.four(uint64_t(cp.point), pair(cp.curvature, cp.weight_in), pair(cp.weight_out, cp.offset_in),
                  uint64_t(std::bit_cast<uint32_t>(cp.offset_out)) << 32 | uint64_t(cp.edge_hidden) |
                      uint64_t(cp.handles_set) << 1 | uint64_t(cp.aligned) << 2 | uint64_t(cp.line_joined) << 3);
      if (unit > 0.0f) {
        /* Handles are worked out again as their points move: a hair apart is the same. */
        curves.four(rounded(cp.handle_in.x), rounded(cp.handle_in.y), rounded(cp.handle_out.x),
                    rounded(cp.handle_out.y));
      }
      else {
        curves.four(pair(cp.handle_in.x, cp.handle_in.y), pair(cp.handle_out.x, cp.handle_out.y), 0, 0);
      }
    }
  }
  h = hash_mix(curves.joined(h), d.shapes.size());
  for (const Shape &s : d.shapes) {
    h = hash_mix(h, s.edges.size());
    for (const ShapeEdge &e : s.edges) {
      h = hash_mix(h, uint64_t(uint32_t(e.curve)) << 32 | uint64_t(uint32_t(e.segment)));
    }
    h = hash_mix(h, uint64_t(s.has_fill) | uint64_t(s.has_outline) << 1 | uint64_t(s.hidden) << 2 |
                        uint64_t(s.merged_fill) << 3 | uint64_t(s.merged_line) << 4);
    h = hash_float(hash_color(hash_color(h, s.style.fill), s.style.line), s.style.line_width);
    h = hash_mix(h, uint64_t(s.line_align));
  }
  return h;
}

static uint64_t hash_transform(uint64_t h, const Transform2D &t)
{
  for (const float v : {t.a, t.b, t.c, t.d, t.tx, t.ty}) {
    h = hash_float(h, v);
  }
  return h;
}

/* What the Line Art layers seen from `layer` are made of (each one's id, where it is from `layer`, its picture's tiles
 * or its drawing), so lines clipped to them are painted again once they change. */
static uint64_t line_art_hash(const Document &doc, const Layer &layer)
{
  uint64_t h = 0x6c696e65ull;
  const std::vector<const Layer *> sources = line_art_sources(doc, layer);
  for (const Layer *l : sources) {
    h = hash_transform(hash_mix(h, l->id), layer_relative_transform(doc, layer.id, l->id));
    if (l->is_raster()) {
      h = hash_float(h, l->raster.pixel_size);
      for (const auto &[key, tile] : l->raster.tiles) {
        h = hash_mix(hash_mix(h, uint64_t(key)), tile ? tile->serial : 0);
      }
    }
    else {
      h = hash_mix(hash_mix(h, drawing_geometry_hash(line_art_drawing(doc, *l))), line_art_cuts(doc, *l, sources).mark);
    }
  }
  return h;
}

static uint64_t hash_value(uint64_t h, float v) { return hash_float(h, v); }
static uint64_t hash_value(uint64_t h, int v) { return hash_mix(h, uint64_t(uint32_t(v))); }
static uint64_t hash_value(uint64_t h, bool v) { return hash_mix(h, v ? 1 : 2); }
static uint64_t hash_value(uint64_t h, const std::string &v) { return hash_mix(h, std::hash<std::string>()(v)); }
static uint64_t hash_value(uint64_t h, const TimingCurve &c)
{
  h = hash_mix(h, c.points.size());
  for (const TimingPoint &p : c.points) {
    for (const float v : {p.co.x, p.co.y, p.in.x, p.in.y, p.out.x, p.out.y}) {
      h = hash_float(h, v);
    }
    h = hash_mix(h, p.aligned ? 1 : 2);
  }
  return h;
}

static uint64_t hash_value(uint64_t h, const BrushDynamicsSet &set)
{
  for (const BrushDynamics &d : set.of) {
    for (const BrushInputDynamics &i : d.inputs) {
      h = hash_mix(h, i.on ? 1 : 2);
      if (i.on) {
        h = hash_value(hash_float(hash_float(h, i.min), i.max), i.curve);
      }
    }
  }
  return h;
}
static uint64_t brush_settings_hash(uint64_t h, const BrushSettings &b);
static uint64_t hash_value(uint64_t h, const BrushDual &dual)
{
  h = hash_mix(h, dual.tip.size());
  for (const BrushSettings &tip : dual.tip) {
    h = brush_settings_hash(h, tip);
  }
  return h;
}

/* Every setting of a brush (they all change its stamps). */
static uint64_t brush_settings_hash(uint64_t h, const BrushSettings &b)
{
#define OANIM_BRUSH_HASH(type, field, key) h = hash_value(h, b.field);
  OANIM_BRUSH_SETTINGS(OANIM_BRUSH_HASH)
#undef OANIM_BRUSH_HASH
  /* And which picture its paper is: one put in after the stamps were made (the iPad's come after the layers,
   * grain_put; the PC's when the library changes) is read by stamps made again, only the lines using that paper. */
  if (b.grain) {
    h = hash_mix(h, traced_grain_id(b.grain_name));
  }
  return h;
}

int SceneRenderer::boil_step(const Document &doc, const Layer &layer, const BrushSettings &brush)
{
  if (brush.boil_mode == int(BrushBoil::Off)) {
    return -1;
  }
  const std::array<uint64_t, 4> key{layer.id, uint64_t(brush.boil_mode), uint64_t(brush.boil_every),
                                    uint64_t(brush.boil_variants)};
  {
    const std::lock_guard<std::mutex> lock(boil_mutex_);
    if (boil_serial_ != render_serial_) {
      boil_steps_.clear();
      boil_serial_ = render_serial_;
    }
    if (const auto it = boil_steps_.find(key); it != boil_steps_.end()) {
      return it->second;
    }
  }
  /* Read only: the layer's keys and those around it. */
  const int step = brush_boil_step(const_cast<Document &>(doc), layer, brush, doc.frame_current);
  const std::lock_guard<std::mutex> lock(boil_mutex_);
  boil_steps_[key] = step;
  return step;
}

static bool shape_boils(const Shape &s)
{
  return s.has_outline && s.style.brush.boil_mode != int(BrushBoil::Off) && !s.style.brush.name.empty();
}

uint64_t SceneRenderer::boil_hash(uint64_t h, const Document &doc, const Layer &layer, const VectorDrawing &drawing)
{
  for (const Shape &s : drawing.shapes) {
    if (shape_boils(s)) {
      h = hash_mix(h, uint64_t(uint32_t(boil_step(doc, layer, s.style.brush))) + 1);
    }
  }
  return h;
}

/* The setup pose brushed lines lay their stamps out on: the points' and handles' rest places. */
static uint64_t setup_hash(const VectorDrawing &d)
{
  uint64_t h = hash_mix(0, d.points.size());
  for (const MeshPoint &p : d.points) {
    h = hash_float(hash_float(h, p.setup_pos.x), p.setup_pos.y);
  }
  for (const Curve &c : d.curves) {
    for (const CurvePoint &cp : c.points) {
      h = hash_float(hash_float(hash_float(hash_float(h, cp.setup_in.x), cp.setup_in.y), cp.setup_out.x), cp.setup_out.y);
    }
  }
  return h;
}

void SceneRenderer::draw_dabs_step(PaintStep &step, const Transform2D &transform, float opacity)
{
  /* A Traced line painted on the CPU (traced_line_paint): its picture, as a raster layer's tiles are drawn. */
  line_cap_ = step.line_cap;
  if (step.picture) {
    const int mode = std::clamp(step.settings.blend, 0, BRUSH_BLEND_COUNT - 1);
    if (!blend_image_ || coverage_pass_ || mode == int(BrushBlend::Normal) || !bound_) {
      draw_raster_tiles(*step.picture, transform, opacity);
      return;
    }
    /* A blend mode: the picture drawn into an image of its own, then laid on the layer's pixels by it. Only as big as
     * the picture's tiles (a canvas-sized one for each such line, hundreds of megabytes zoomed out). */
    const PixelRect box = raster_tiles_box(*step.picture, transform);
    if (box.x0 >= box.x1 || box.y0 >= box.y1) {
      return;
    }
    flush_batch();
    const Target *outer = bound_;
    /* In half floats: LineBlend reads the picture's straight colour back from it (draw_dabs' own image too). */
    Target *own = acquire_placed_target(box, true);
    g_placed_lines += own->placed ? 1 : 0;
    bind_target(own);
    clear_within(own->placed ? box : PixelRect(), Color{0, 0, 0, 0});
    gpu::DrawState was = paint_;
    paint_ = gpu::DrawState();
    paint_.stencil.test = false;
    draw_raster_tiles(*step.picture, transform, 1.0f);
    paint_ = was;
    resolve(own);
    bind_target(outer);
    within(box, [&] { lay_blended(own, outer, mode, opacity); });
    release_target(own);
    return;
  }
  /* The brush's images (a brush reloaded since gets its textures again). */
  if (const Brush *brush = brush_find(step.brush)) {
    coverage_alpha_ = step.coverage_alpha;
    tip_full_ = step.traced && step.tip_full;
    tip_finer_ = step.traced ? step.tip_finer : 1.0f;
    live_shared_ = stream_stamps_ ? step.shared : nullptr;
    draw_dabs(step.dabs_drawn(), brush_tip_images(*brush, step.settings, tip_full_), step.own_colors, step.merged_alpha,
              transform, opacity,
              stream_stamps_                 ? nullptr
              : step.shared && step.traced ? &step.shared->meshes
                                           : &step.dab_meshes,
              &step.settings,
              step.traced);
    live_shared_.reset();
    coverage_alpha_ = 0.5f;
    tip_full_ = false;
    tip_finer_ = 1.0f;
  }
}

bool SceneRenderer::fade_whole(const Layer &layer, float opacity) const
{
  /* One whose lines and fills are masked apart too: draw_faded_drawing works its masks out in its own image then. */
  return gpu_geometry_ && !coverage_pass_ && opacity < 1.0f && opacity > 0.0f && !layer.is_media();
}

void SceneRenderer::draw_faded_drawing(const Document &doc, const Layer &layer, const Transform2D &transform,
                                       Target *target, float opacity)
{
  flush_batch();
  /* An image only the size of its region (a canvas-sized one each, hundreds of megabytes zoomed out), laid within it. */
  const PixelRect region = layer_region(doc, layer);
  Target *own = acquire_placed_target(region);
  bind_target(own);
  /* Laid back over only what its steps cover (below), within its region: only that cleared, where known. */
  const bool per_sample = device_->caps().sample_shading && device_->has_sample_texture(own->target);
  clear_within(per_sample ? region : PixelRect(), Color{0, 0, 0, 0});
  /* Its own image has no masks of its own (they apply as it is laid over); but where some cut only its lines or only
   * its fills (its line_free and fill_free bits), the image laid as one couldn't be cut both ways, so all its masks are
   * worked out again in its own stencil and its shapes drawn under them there, as on the target (a blended line laid
   * on only what shows of the shapes under it), and the image laid over unmasked. */
  const unsigned outer_required = required_stencil_, outer_depth = depth_required_,
                 outer_line_free = line_free_stencil_, outer_edge_free = edge_free_stencil_,
                 outer_fill_free = fill_free_stencil_;
  const bool masks_inside = !coverage_pass_ && (line_free_stencil_ | fill_free_stencil_) != 0;
  HeldMasks outer_clauses;
  if (masks_inside) {
    outer_clauses = std::move(mask_clauses_);
    mask_clauses_.clear();
    required_stencil_ = apply_masks(doc, step_masks_);
    depth_required_ = applied_depth_;
    line_free_stencil_ = applied_line_free_;
    edge_free_stencil_ = applied_edge_free_;
    fill_free_stencil_ = applied_fill_free_;
  }
  else {
    required_stencil_ = 0;
    depth_required_ = 0;
  }
  track_bounds_ = true;
  bounds_lo_ = float2(1e30f, 1e30f);
  bounds_hi_ = float2(-1e30f, -1e30f);
  use_color_stencil();
  const bool blend_image_was = blend_image_;
  blend_image_ = true;
  draw_drawing(doc, layer, transform, 1.0f);
  flush_batch();
  blend_image_ = blend_image_was;
  track_bounds_ = false;
  if (masks_inside) {
    mask_clauses_ = std::move(outer_clauses);
  }
  /* Resolving leaves its own image's buffer bound, so before the target is bound again (resolved after, the image was
   * laid over itself and the target got nothing: one sample a pixel showed such a layer empty). */
  if (!per_sample) {
    resolve(own);
  }
  bind_target(target);
  /* Masked already in its own image: laid over as it is. */
  required_stencil_ = masks_inside ? 0 : outer_required;
  depth_required_ = masks_inside ? 0 : outer_depth;
  use_color_stencil();
  required_stencil_ = outer_required;
  depth_required_ = outer_depth;
  line_free_stencil_ = outer_line_free;
  edge_free_stencil_ = outer_edge_free;
  fill_free_stencil_ = outer_fill_free;
  const auto lay = [&]() {
    if (!per_sample) {
      composite(own, opacity);
    }
    else if (bounds_lo_.x <= bounds_hi_.x) {
      /* Over what it covers, a pixel more all round (clip space), not the whole image. */
      const float px = 2.0f / float(width_), py = 2.0f / float(height_);
      const float x0 = std::max(bounds_lo_.x - px, -1.0f), y0 = std::max(bounds_lo_.y - py, -1.0f);
      const float x1 = std::min(bounds_hi_.x + px, 1.0f), y1 = std::min(bounds_hi_.y + py, 1.0f);
      lay_samples(own, opacity, float2(x0, y0), float2(x1, y1));
    }
  };
  if (own->placed) {
    within(region, lay);
  }
  else {
    lay();
  }
  release_target(own);
}

void SceneRenderer::lay_samples(const Target *source, float opacity, float2 lo, float2 hi)
{
  if (!(lo.x < hi.x && lo.y < hi.y)) {
    return;
  }
  const Vertex quad[6] = {{lo.x, lo.y, 0, 0, 0, 0}, {hi.x, lo.y, 0, 0, 0, 0}, {hi.x, hi.y, 0, 0, 0, 0},
                          {lo.x, lo.y, 0, 0, 0, 0}, {hi.x, hi.y, 0, 0, 0, 0}, {lo.x, hi.y, 0, 0, 0, 0}};
  gpu::Draw draw;
  draw.state = paint_;
  draw.state.program = gpu::Program::FadeSamples;
  draw.texture = device_->sample_texture(source->target);
  draw.stream = quad;
  draw.stream_bytes = sizeof(quad);
  draw.stream_layout = gpu::Layout::Color;
  draw.count = 6;
  draw.opacity = opacity;
  device_->draw(draw);
}

void SceneRenderer::note_bounds(PaintStep &step, const Transform2D &transform)
{
  step_bounds(step);
  if (step.lo.x > step.hi.x) {
    return;
  }
  const Transform2D m = to_clip(transform);
  for (const float2 corner : {step.lo, step.hi, float2(step.lo.x, step.hi.y), float2(step.hi.x, step.lo.y)}) {
    const float2 p = m.apply(corner);
    bounds_lo_ = float2(std::min(bounds_lo_.x, p.x), std::min(bounds_lo_.y, p.y));
    bounds_hi_ = float2(std::max(bounds_hi_.x, p.x), std::max(bounds_hi_.y, p.y));
  }
}

void SceneRenderer::note_layer_bounds(std::vector<PaintStep> &steps, const Transform2D &transform)
{
  LayerBounds &b = layer_bounds_[bounds_layer_];
  for (PaintStep &step : steps) {
    step_bounds(step);
    if (step.lo.x > step.hi.x) {
      continue;
    }
    for (const float2 corner : {step.lo, step.hi, float2(step.lo.x, step.hi.y), float2(step.hi.x, step.lo.y)}) {
      const float2 p = transform.apply(corner);
      b.lo = float2(std::min(b.lo.x, p.x), std::min(b.lo.y, p.y));
      b.hi = float2(std::max(b.hi.x, p.x), std::max(b.hi.y, p.y));
    }
  }
}

void SceneRenderer::note_layer_corners(uint64_t layer, const float2 *corners, int n, const Transform2D &transform)
{
  if (coverage_pass_) {
    return;
  }
  LayerBounds &b = layer_bounds_[layer];
  /* A box's other two corners too (turned, they may reach further). */
  const auto add = [&](const float2 c) {
    const float2 p = transform.apply(c);
    b.lo = float2(std::min(b.lo.x, p.x), std::min(b.lo.y, p.y));
    b.hi = float2(std::max(b.hi.x, p.x), std::max(b.hi.y, p.y));
  };
  for (int i = 0; i < n; i++) {
    add(corners[i]);
  }
  if (n == 2) {
    add(float2(corners[0].x, corners[1].y));
    add(float2(corners[1].x, corners[0].y));
  }
}

bool SceneRenderer::content_bounds(const Document &doc, float2 *r_lo, float2 *r_hi) const
{
  float2 lo(1e30f, 1e30f), hi(-1e30f, -1e30f);
  bool known = true;
  const std::function<void(const std::vector<Layer> &)> add = [&](const std::vector<Layer> &layers) {
    for (const Layer &layer : layers) {
      if (!known || !shown(layer)) {
        continue;
      }
      if (layer.is_group()) {
        add(layer.children);
        continue;
      }
      /* One not drawn yet adds nothing: the render about to be made draws it and notes where (and the canvas is made
       * again if it falls outside). */
      const auto it = layer_bounds_.find(layer.id);
      if (it == layer_bounds_.end()) {
        continue;
      }
      if (it->second.anywhere) {
        known = false;
        return;
      }
      lo = float2(std::min(lo.x, it->second.lo.x), std::min(lo.y, it->second.lo.y));
      hi = float2(std::max(hi.x, it->second.hi.x), std::max(hi.y, it->second.hi.y));
    }
  };
  add(doc.layers);
  *r_lo = lo;
  *r_hi = hi;
  return known;
}

bool SceneRenderer::outside_limit(PaintStep &step, const Transform2D &transform)
{
  if (limit_.whole || scissor_now_.whole || !limited(bound_)) {
    return false;
  }
  step_bounds(step);
  if (step.lo.x > step.hi.x) {
    return true;
  }
  const Transform2D m = document_to_pixels_ * transform;
  float2 lo(1e30f, 1e30f), hi(-1e30f, -1e30f);
  for (const float2 c : {step.lo, step.hi, float2(step.lo.x, step.hi.y), float2(step.hi.x, step.lo.y)}) {
    const float2 p = m.apply(c);
    lo = float2(std::min(lo.x, p.x), std::min(lo.y, p.y));
    hi = float2(std::max(hi.x, p.x), std::max(hi.y, p.y));
  }
  /* (A few pixels' spare, for edges smoothed over a pixel's samples.) */
  constexpr float PAD = 4.0f;
  return hi.x + PAD < float(scissor_now_.x0) || lo.x - PAD > float(scissor_now_.x1) ||
         hi.y + PAD < float(scissor_now_.y0) || lo.y - PAD > float(scissor_now_.y1);
}

void SceneRenderer::draw_steps(std::vector<PaintStep> &steps, const Transform2D &transform, float opacity,
                               uint64_t key)
{
  OANIM_PROFILE("draw_steps");
  if (bounds_layer_ != 0 && !coverage_pass_) {
    note_layer_bounds(steps, transform);
  }
  /* (Lines alone are what is laid on: a shape masking them masks whole.) */
  const auto left_out = [&](const PaintStep &step) {
    return (lines_only_ && !coverage_pass_ && !step.is_line) || (fills_only_ && step.is_line);
  };
  if (key != 0 && !coverage_pass_ && device_->caps().batching) {
    const Transform2D step_to_clip = to_clip(transform);
    for (size_t i = 0; i < steps.size(); i++) {
      PaintStep &step = steps[i];
      if (left_out(step)) {
        continue;
      }
      if (track_bounds_) {
        note_bounds(step, transform);
      }
      if (step.is_dabs && outside_limit(step, transform)) {
        continue;
      }
      if (step.is_dabs) {
        /* Stamps draw at once (draw_dabs flushes what waits before them), under the masks lines are. */
        if ((line_free_stencil_ | fill_free_stencil_) != 0) {
          use_color_stencil(step.paints());
        }
        draw_dabs_step(step, transform, opacity);
        continue;
      }
      if (step.vertices.empty()) {
        continue;
      }
      const unsigned required = paint_required(step.paints());
      if (step.stencil_fan) {
        draw_stencil_fill(step, step_to_clip, opacity, required);
        continue;
      }
      batch_.push_back({&step, (key ^ (uint64_t(i) + 1) * 0x9e3779b97f4a7c15ull) * 1099511628211ull, step_to_clip,
                        opacity, required, depth_required_});
    }
    return;
  }
  flush_batch();
  /* In colour, a layer's lines leave out the masks that end them (End Lines at Edge, Brush), and its
   * fills the Lines Only ones. */
  const bool lines_apart = !coverage_pass_ && (line_free_stencil_ | fill_free_stencil_) != 0;
  for (PaintStep &step : steps) {
    if (left_out(step)) {
      continue;
    }
    if (track_bounds_) {
      note_bounds(step, transform);
    }
    if (step.is_dabs && outside_limit(step, transform)) {
      continue;
    }
    if (lines_apart) {
      use_color_stencil(step.paints());
    }
    if (!step.is_dabs) {
      if (step.stencil_fan) {
        draw_stencil_fill(step, to_clip(transform), opacity, paint_required(step.paints()));
        continue;
      }
      if (!step.vertices.empty()) {
        if (!step.mesh) {
          step.mesh = device_->make_mesh(gpu::Layout::Color, step.vertices.data(),
                                         step.vertices.size() * sizeof(Vertex));
        }
        gpu::Draw draw;
        draw.state = paint_;
        draw.state.program = gpu::Program::Color;
        draw.mesh = step.mesh;
        draw.count = int(step.vertices.size());
        draw.to_clip = to_clip(transform);
        draw.opacity = opacity;
        device_->draw(draw);
      }
      continue;
    }
    draw_dabs_step(step, transform, opacity);
  }
}

uint64_t SceneRenderer::geometry_hash(const Layer &layer, const VectorDrawing &drawing, bool modified)
{
  /* A drawing that is its layer's own (no modifiers, not a reference built from another) changes only with the
   * layer: its hash holds while the layer's revision does. */
  if (modified || layer.is_reference() || &drawing != &layer.drawing) {
    /* Worked out for this render (evaluated_): once however often it is asked, for its colours, masks and signature. */
    if (const auto it = evaluated_.find(layer.id); it != evaluated_.end() && &it->second.drawing == &drawing) {
      if (!it->second.hashed) {
        it->second.hash = drawing_geometry_hash(drawing);
        it->second.hashed = true;
      }
      return it->second.hash;
    }
    return drawing_geometry_hash(drawing);
  }
  const auto [it, added] = geometry_hashes_.try_emplace(layer.id);
  if (added || it->second.revision != layer.revision.value) {
    it->second = {layer.revision.value, drawing_geometry_hash(drawing)};
  }
  return it->second.hash;
}

void SceneRenderer::note_drawn(uint64_t layer, uint64_t key, const Transform2D &transform)
{
  if (lines_over_ != 0) {
    return;
  }
  /* (Some of it, for an Alpha Mask's area: not what the image holds of it.) */
  if (mask_pass_.area) {
    if (const auto it = last_drawn_.find(layer); it != last_drawn_.end() && it->second.serial != render_serial_) {
      last_drawn_.erase(it);
    }
    return;
  }
  LastDrawn &d = last_drawn_[layer];
  if (d.serial == render_serial_) {
    d.mixed = d.mixed || d.key != key || std::memcmp(&d.transform, &transform, sizeof(Transform2D)) != 0;
    return;
  }
  d = {key, transform, render_serial_, false};
}

/* Everything a paint step draws (vertices, stamps, picture, how it is drawn); a line's stamps kept whole (`shared`) by
 * which they are: kept alive by the steps holding them, the same stamps are the same object. */
static uint64_t bytes_hash(uint64_t h, const void *data, size_t size)
{
  const unsigned char *p = static_cast<const unsigned char *>(data);
  size_t i = 0;
  for (; i + 8 <= size; i += 8) {
    uint64_t v;
    std::memcpy(&v, p + i, 8);
    h = (h ^ v) * 0x100000001b3ull;
    h ^= h >> 29;
  }
  for (; i < size; i++) {
    h = (h ^ p[i]) * 0x100000001b3ull;
  }
  return hash_mix(h, size);
}

uint64_t SceneRenderer::paint_step_hash(PaintStep &step)
{
  if (step.hashed) {
    return step.hash;
  }
  uint64_t h = 0x5e9ull;
  h = bytes_hash(h, step.vertices.data(), step.vertices.size() * sizeof(Vertex));
  h = hash_mix(h, uint64_t(step.is_dabs) | uint64_t(step.merged_alpha) << 2 | uint64_t(step.traced) << 3 |
                      uint64_t(step.by_edges) << 4 | uint64_t(step.is_line) << 5 | uint64_t(step.stencil_fan) << 6 |
                      uint64_t(step.even_odd) << 7 | uint64_t(step.own_colors) << 8);
  if (step.shared) {
    /* (Both drawings compared hold theirs, so what is filled again for a line being drawn is never either's.) */
    h = hash_mix(h, uint64_t(reinterpret_cast<uintptr_t>(step.shared.get())));
  }
  else {
    const BrushDabs &d = step.dabs;
    for (const std::vector<BrushVertex> &list : d.per_image) {
      h = bytes_hash(h, list.data(), list.size() * sizeof(BrushVertex));
    }
    h = hash_mix(hash_mix(hash_mix(h, uint64_t(uint32_t(d.grain_level))), uint64_t(uint32_t(d.grain_snap))),
                 d.per_image.size());
    h = hash_float(h, d.traced_pixel);
    h = bytes_hash(h, d.grain_cell, sizeof(d.grain_cell));
    h = bytes_hash(h, d.grain_map, sizeof(d.grain_map));
  }
  h = hash_mix(h, uint64_t(reinterpret_cast<uintptr_t>(step.picture.get())));
  h = hash_mix(h, step.line_art);
  h = hash_float(hash_float(h, step.line_cap), step.coverage_alpha);
  h = hash_mix(h, std::hash<std::string>{}(step.brush));
  h = brush_settings_hash(h, step.settings);
  h = bytes_hash(h, step.fan_indices.data(), step.fan_indices.size() * sizeof(uint32_t));
  step.hash = h;
  step.hashed = true;
  return step.hash;
}

bool SceneRenderer::changed_steps_region(const Document &doc, const Layer &layer, const std::function<void()> &make_now,
                                         const std::function<void(float2)> &add)
{
  if (layer.is_group() || layer.is_media() || layer.is_raster() || layer.is_gradient() || !layer.has_drawing()) {
    return false;
  }
  const auto then = last_drawn_.find(layer.id);
  if (then == last_drawn_.end() || then->second.mixed) {
    return false;
  }
  make_now();
  const auto now = drawn_.find(layer.id);
  if (now == drawn_.end() ||
      std::memcmp(&now->second.transform, &then->second.transform, sizeof(Transform2D)) != 0)
  {
    return false;
  }
  if (now->second.key == then->second.key) {
    return true;
  }
  const auto was = tessellated_.find(then->second.key);
  const auto is = tessellated_.find(now->second.key);
  if (was == tessellated_.end() || is == tessellated_.end()) {
    return false;
  }
  std::vector<PaintStep> &a = was->second.steps;
  std::vector<PaintStep> &b = is->second.steps;
  /* The same at the start and the end (a line added on top, one taken away, one changed): what lies between, on
   * either side, is what changed. */
  size_t head = 0;
  while (head < a.size() && head < b.size() && paint_step_hash(a[head]) == paint_step_hash(b[head])) {
    head++;
  }
  size_t tail = 0;
  while (tail < a.size() - head && tail < b.size() - head &&
         paint_step_hash(a[a.size() - 1 - tail]) == paint_step_hash(b[b.size() - 1 - tail]))
  {
    tail++;
  }
  const Transform2D m = document_to_pixels_ * now->second.transform;
  for (std::vector<PaintStep> *list : {&a, &b}) {
    for (size_t k = head; k + tail < list->size(); k++) {
      PaintStep &step = (*list)[k];
      step_bounds(step);
      if (step.lo.x > step.hi.x) {
        continue;
      }
      for (const float2 c : {step.lo, step.hi, float2(step.lo.x, step.hi.y), float2(step.hi.x, step.lo.y)}) {
        add(m.apply(c));
      }
    }
  }
  (void)doc;
  return true;
}

/* Lines placed Inside or Outside (anim/line_align.hh), kept for every renderer, the last few hundred drawings'. */
struct AlignedLines {
  VectorDrawing shown, setup;
};
static std::mutex g_aligned_lines_mutex;
static std::unordered_map<uint64_t, std::shared_ptr<const AlignedLines>> g_aligned_lines;
static std::deque<uint64_t> g_aligned_lines_order;
static std::atomic<int> g_aligned_lines_made{0};
static constexpr size_t ALIGNED_LINES_KEPT = 256;

static std::shared_ptr<const AlignedLines> aligned_lines_find(uint64_t key)
{
  std::lock_guard lock(g_aligned_lines_mutex);
  const auto it = g_aligned_lines.find(key);
  return it == g_aligned_lines.end() ? nullptr : it->second;
}

static void aligned_lines_keep(uint64_t key, const VectorDrawing &shown, const VectorDrawing &setup)
{
  auto kept = std::make_shared<AlignedLines>();
  kept->shown = shown;
  kept->setup = setup;
  std::lock_guard lock(g_aligned_lines_mutex);
  if (g_aligned_lines.emplace(key, std::move(kept)).second) {
    g_aligned_lines_order.push_back(key);
  }
  while (g_aligned_lines_order.size() > ALIGNED_LINES_KEPT) {
    g_aligned_lines.erase(g_aligned_lines_order.front());
    g_aligned_lines_order.pop_front();
  }
}

int aligned_lines_made()
{
  return g_aligned_lines_made.load();
}

int gradient_images_made()
{
  return g_gradient_images_made.load();
}

int brushed_lines_made_alone()
{
  return g_brushed_made_alone.load();
}

void placed_images_set(bool on)
{
  g_placed_on = on;
}

int placed_images_taken()
{
  return g_placed_taken - g_placed_lines;
}

int placed_line_images_taken()
{
  return g_placed_lines;
}

std::pair<int, int> sized_line_images(int loose)
{
  if (loose >= 0) {
    g_sized_loose = loose != 0;
  }
  return {g_sized_taken, g_sized_made};
}

/* A line's stamps `by` bigger all round (layer units), or smaller: a mask's Grow, a line shrunk away by it gone. */
static void dabs_grow(BrushDabs &dabs, float by)
{
  for (std::vector<BrushVertex> &list : dabs.per_image) {
    /* (Six to a stamp, as traced_line_dabs lays them: two corners across the middle from each other first and third.) */
    for (size_t i = 0; i + 5 < list.size(); i += 6) {
      BrushVertex *v = &list[i];
      const float2 middle = (float2(v[0].x, v[0].y) + float2(v[2].x, v[2].y)) * 0.5f;
      const float2 across = (float2(v[1].x, v[1].y) - float2(v[0].x, v[0].y)) * 0.5f;
      const float2 down = (float2(v[2].x, v[2].y) - float2(v[1].x, v[1].y)) * 0.5f;
      const auto scale = [&](float half, float2 side) {
        const float was = std::fabs(half) > 0.0f ? std::fabs(half) * dabs.traced_pixel : length(side);
        return was > 0.0f ? std::max((was + by) / was, 0.0f) : 0.0f;
      };
      const float sx = scale(v[0].tip_rx, across), sy = scale(v[0].tip_ry, down);
      const bool gone = sx <= 0.0f || sy <= 0.0f;
      const float2 a = across * (gone ? 0.0f : sx), d = down * (gone ? 0.0f : sy);
      const float2 corners[] = {middle - a - d, middle + a - d, middle + a + d, middle - a - d, middle + a + d, middle - a + d};
      if (v[0].gd < 0.0f) {
        /* A flat end (stamps_end_flat) stays where it is: how far past it each corner is now. */
        for (float BrushVertex::*g : {&BrushVertex::gx, &BrushVertex::gy}) {
          const float mid = (v[0].*g + v[2].*g) * 0.5f, ga = (v[1].*g - v[0].*g) * 0.5f, gd = (v[2].*g - v[1].*g) * 0.5f;
          const float x = gone ? 0.0f : ga * sx, y = gone ? 0.0f : gd * sy;
          const float at[] = {mid - x - y, mid + x - y, mid + x + y, mid - x - y, mid + x + y, mid - x + y};
          for (int c = 0; c < 6; c++) {
            v[c].*g = at[c];
          }
        }
      }
      for (int c = 0; c < 6; c++) {
        v[c].x = corners[c].x;
        v[c].y = corners[c].y;
        v[c].tip_rx *= sx;
        v[c].tip_ry *= sy;
      }
    }
  }
}

VectorDrawing SceneRenderer::setup_drawing_of(const Document &doc, const Layer &layer) const
{
  VectorDrawing setup = layer_setup_drawing(doc, layer, final_render_);
  if (rest_from_) {
    for (MeshPoint &p : setup.points) {
      p.pos = rest_from_->apply(p.pos);
    }
    for (Curve &curve : setup.curves) {
      for (CurvePoint &cp : curve.points) {
        cp.handle_in = rest_from_->apply_vector(cp.handle_in);
        cp.handle_out = rest_from_->apply_vector(cp.handle_out);
      }
    }
  }
  return setup;
}

/* The joins of a rim along a closed outline (a mask's Grow, and its shrink): round at its corners, as wide there as
 * anywhere, where a mitre would reach nearly three times as far. A curve's own small turns stay mitred, which tells no
 * difference and costs no circle each. */
static std::vector<StrokeJoin> rim_joins(const std::vector<float2> &outline)
{
  constexpr float CORNER_COS = 0.94f; /* Some 20 degrees: a mitre reaches 1.5% too far. */
  const size_t n = outline.size();
  std::vector<StrokeJoin> joins(n, StrokeJoin::Smooth);
  /* Samples on one another have no direction between them: each turn is from the last that had one. */
  float2 way(0.0f, 0.0f);
  for (size_t i = 0; i < 2 * n; i++) {
    const float2 on = outline[(i + 1) % n] - outline[i % n];
    const float size = length(on);
    if (size <= 1e-9f) {
      continue;
    }
    const float2 next = on / size;
    if (i >= n && dot(way, next) < CORNER_COS) {
      joins[i % n] = StrokeJoin::Round;
    }
    way = next;
  }
  return joins;
}

/* `pieces`, whose edges are `loops`, grown by `by` (shrunk, below 0) all round. */
static std::vector<FillPiece> pieces_grown(std::vector<FillPiece> pieces, const std::vector<std::vector<float2>> &loops,
                                           float by, float pixel)
{
  for (const std::vector<float2> &loop : loops) {
    if (loop.size() < 2) {
      continue;
    }
    std::vector<float2> round = loop;
    round.push_back(loop.front());
    pieces = fill_boolean(pieces, fill_sweep(round, std::vector<float>(round.size(), std::fabs(by)), pixel * 0.1f),
                          by > 0.0f ? FillBoolean::Union : FillBoolean::Subtract);
  }
  return pieces;
}

std::vector<SceneRenderer::PaintStep> SceneRenderer::make_steps(const MakeArgs &args)
{
  OANIM_PROFILE("make_steps");
  const StatTimer stat_make(STAT_MAKE);
  /* Masks' shapes are made as they are drawn, one at a time, not before with the rest. */
  const StatTimer stat_make_mask(STAT_MAKE_MASK, args.coverage);
  if (stat_make.on) {
    g_stat_made++;
  }
  const Document &doc = *args.doc;
  const Layer &layer = *args.layer;
  const Transform2D &transform = args.transform;
  const float pixel = args.pixel;
  /* A banded drawing's pixel at the band's nearest zoom and farthest (MakeArgs::banded). */
  const float band_reach = args.banded ? std::exp2(0.5f * ZOOM_BAND_OCTAVES) : 1.0f;
  const float pixel_nearest = pixel / band_reach, pixel_farthest = pixel * band_reach;
  /* The drawing as on the setup frame, which brushed lines lay their dabs out on (made when the
   * first one needs it). */
  VectorDrawing setup;
  bool setup_made = false;
  /* Copies of the drawing as shown and on the setup frame for lines whose stamps are asked of the background. */
  std::shared_ptr<const VectorDrawing> ahead_shown, ahead_rest;
  /* Lines placed inside or outside their wireframe (anim/line_align.hh) are drawn from a moved copy, within a quarter
   * pixel; a brushed one's setup line moved and cut alike, so its stamps carry over piece for piece. */
  VectorDrawing aligned;
  const bool aligns = drawing_has_aligned_lines(*args.drawing);
  if (aligns) {
    OANIM_PROFILE("line_align");
    const bool brushed_aligned = std::any_of(args.drawing->shapes.begin(), args.drawing->shapes.end(),
                                             [](const Shape &s) {
                                               return s.line_align != LineAlign::Middle && s.has_outline &&
                                                      !s.style.brush.name.empty();
                                             });
    const float tolerance = 0.25f * pixel_nearest;
    /* Shared by every renderer drawing the document as it is now (memo_stamp_: its frame, revisions and settings),
     * so views at the same pixel (Camera detail's at one level) place a drawing's lines once, and by its colour and
     * its masks' coverage passes (the placing is the drawing's alone: Line Under's mark placed a test rig's Bangs again,
     * 11 ms a render). */
    uint64_t shared = 0;
    if (memo_stamp_ != 0 && !rest_from_) {
      shared = hash_float(hash_mix(hash_mix(memo_stamp_, layer.id), drawing_geometry_hash(*args.drawing)), tolerance);
      shared = hash_mix(shared, uint64_t(brushed_aligned) | uint64_t(final_render_) << 6);
    }
    std::shared_ptr<const AlignedLines> found = shared ? aligned_lines_find(shared) : nullptr;
    if (found) {
      aligned = found->shown;
      if (brushed_aligned) {
        setup = found->setup;
        setup_made = true;
      }
    }
    else {
      OANIM_PROFILE("line_align_placed");
      aligned = *args.drawing;
      if (brushed_aligned) {
        setup = setup_drawing_of(doc, layer);
        setup_made = true;
      }
      drawing_lines_align_pair(aligned, setup_made ? &setup : nullptr, tolerance);
      g_aligned_lines_made++;
      if (shared) {
        aligned_lines_keep(shared, aligned, setup_made ? setup : VectorDrawing());
      }
    }
  }
  const VectorDrawing &drawing = aligns ? aligned : *args.drawing;
  const LineCutter &cutter = args.cutter;
  /* An Alpha Mask's area drawn in colour (MaskPass::area) takes only the parts asked for, as a mask's coverage does. */
  const bool area_pass = !args.coverage && args.mask_pass.area, parts = args.coverage || area_pass;
  constexpr float feather = 0.0f;
  /* A point of a line (layer space) shows by those rows. */
  const auto line_shows = [&](float2 p) { return line_cutter_shows(cutter, transform.apply(p)); };
  BrushCut brush_cut;
  brush_cut.shows = line_shows;
  brush_cut.taper = !cutter.flat;
  brush_cut.reach = cutter.reach;
  joint_cut_set(brush_cut, cutter, transform);
  std::vector<PaintStep> steps;
  /* With set_drawn_from: where the steps of the shapes drawn begin (those before only lay down what they mix with). */
  const int drawn_from = args.coverage ? -1 : drawn_from_;
  size_t drawn_first = SIZE_MAX;
  const auto drawn_begins = [&](int shape_index) {
    if (drawn_from >= 0 && shape_index >= drawn_from && drawn_first == SIZE_MAX) {
      drawn_first = steps.size();
    }
  };

  std::vector<Vertex> vertices;
  std::vector<float2> outline;
  std::vector<float> radii;
  /* Each sample's opacity (its points'), for lines drawn solid. */
  std::vector<float> opacity;
  std::vector<bool> visible;
  std::vector<StrokeJoin> joins;

  /* The colour batch so far, as a step: before a brushed line so shapes keep their stacking order. */
  /* Whether the batch so far holds lines (they may be drawn under fewer masks than fills). */
  bool batch_lines = false;
  /* Lines drawn by their edges (PaintStep::by_edges). */
  bool batch_edges = false;
  const auto flush = [&] {
    if (!vertices.empty()) {
      PaintStep step;
      step.vertices = std::move(vertices);
      step.is_line = batch_lines;
      step.by_edges = batch_edges;
      steps.push_back(std::move(step));
      vertices.clear();
    }
  };
  /* Starts a batch of lines or of fills, closing one of the other kind. */
  const auto batch = [&](bool lines, bool by_edges = false) {
    if (batch_lines != lines || batch_edges != by_edges) {
      flush();
      batch_lines = lines;
      batch_edges = by_edges;
    }
  };
  /* GPU Geometry: a colour fill this big (outline points) is drawn by stencil-then-cover, not cut into triangles,
   * which costs more than drawing it twice once the outline is long (cutting grows about as its square on a spiky
   * one); smaller ones stay in the batches, drawing two passes each costing more than cutting them (a test rig, a new
   * zoom: 85 ms Classic, 64 with this at 256 points, 60 at 1,024; drawn again as kept: 31, 37, 32). Masks' shapes
   * are always cut: the stencil is theirs while they are worked out. OANIM_FAN_MIN_POINTS sets another size (0:
   * every fill), for render_check. */
  static const size_t fan_min_points = [] {
#pragma warning(suppress : 4996)
    const char *v = std::getenv("OANIM_FAN_MIN_POINTS");
    return v ? size_t(std::strtoul(v, nullptr, 10)) : size_t(1024);
  }();
  const auto fan_fill = [&](size_t points) { return gpu_geometry_ && !args.coverage && points >= fan_min_points; };
  /* A fill as a step of its own, between the batches before and after it. */
  const auto stencil_step = [&](const std::vector<const std::vector<float2> *> &rings, Color color, bool even_odd,
                                bool line_by_edges = false) {
    flush();
    PaintStep step;
    step.is_line = step.by_edges = line_by_edges;
    const StatTimer stat_fan(STAT_FAN);
    tessellate_stencil_fan(rings, color, pixel_farthest, step.vertices, step.fan_indices);
    if (step.vertices.size() > 6) {
      step.stencil_fan = true;
      step.even_odd = even_odd;
      steps.push_back(std::move(step));
    }
  };
  const Brush *brush = nullptr;
  const std::vector<BrushImage> *images = nullptr;
  BrushDabs dabs;
  /* One stroke (the whole outline, or a run between hidden edges). */
  const auto stroke = [&](const Shape &shape, const std::vector<float2> &pts, const std::vector<float> &half,
                          bool is_closed, const std::vector<StrokeJoin> &stroke_joins,
                          const std::vector<float> &stroke_opacity) {
    const StatTimer stat_stroke(STAT_STROKE);
    batch(!args.coverage);
    /* A line thinner than a pixel is drawn a pixel wide and as much fainter, so its weight stays true however far
     * the view is zoomed out rather than every hairline looking a pixel thick: by the GPU, from each vertex's
     * offset from the line (Vertex), so the triangles serve every zoom. A mask takes it as it is (its widths kept
     * a pixel wide where it's made). */
    const size_t first = vertices.size();
    /* A mask's coverage is the line's whole width, however faint the points make it. */
    tessellate_stroke(pts, half, is_closed, shape.style.line, feather, vertices, &stroke_joins,
                      args.coverage || stroke_opacity.empty() ? nullptr : &stroke_opacity);
    if (args.coverage) {
      for (size_t i = first; i < vertices.size(); i++) {
        vertices[i].w = 0;
      }
    }
  };

  /* Each shape's steps as made last time, kept while the shape, its curves and their points are as they were. */
  ShapesKept &kept_shapes = *args.kept;
  kept_shapes.shapes.resize(drawing.shapes.size());
  /* What is picked changes nothing drawn: a stroke, which unpicks every point, keeps the lines it didn't touch (a long
   * painted line made again whole each time the pen lifted after something was picked). */
  const auto same_point = [](MeshPoint a, const MeshPoint &b) {
    a.selected = b.selected;
    return a == b;
  };
  const auto same_curve = [](const Curve &a, const Curve &b) {
    if (a.closed != b.closed || a.points.size() != b.points.size()) {
      return false;
    }
    for (size_t i = 0; i < a.points.size(); i++) {
      CurvePoint p = a.points[i];
      p.select_in = b.points[i].select_in;
      p.select_out = b.points[i].select_out;
      if (!(p == b.points[i])) {
        return false;
      }
    }
    return true;
  };
  const auto shape_unchanged = [&](const Shape &shape, const ShapeKept &k) {
    if (!(k.shape == shape) || (k.steps.empty() && k.curves.empty())) {
      return false;
    }
    for (const auto &[index, curve] : k.curves) {
      /* (-1: a shape that made nothing, remember_shape's mark; no curve of the drawing.) */
      if (index < 0) {
        continue;
      }
      if (index >= int(drawing.curves.size()) || !same_curve(drawing.curves[size_t(index)], curve)) {
        return false;
      }
    }
    for (const auto &[index, point] : k.points) {
      if (index >= int(drawing.points.size()) || !same_point(drawing.points[size_t(index)], point)) {
        return false;
      }
    }
    return true;
  };
  const auto remember_shape = [&](const Shape &shape, ShapeKept &k, size_t first_step, size_t first_vertex) {
    OANIM_PROFILE("remember_shape");
    k.shape = shape;
    k.curves.clear();
    k.points.clear();
    std::vector<int> curves;
    for (const ShapeEdge &e : shape.edges) {
      if (e.curve >= 0 && e.curve < int(drawing.curves.size())) {
        curves.push_back(e.curve);
      }
    }
    std::sort(curves.begin(), curves.end());
    curves.erase(std::unique(curves.begin(), curves.end()), curves.end());
    std::vector<int> points;
    for (const int c : curves) {
      k.curves.emplace_back(c, drawing.curves[size_t(c)]);
      for (const CurvePoint &cp : drawing.curves[size_t(c)].points) {
        points.push_back(cp.point);
      }
    }
    std::sort(points.begin(), points.end());
    points.erase(std::unique(points.begin(), points.end()), points.end());
    for (const int i : points) {
      if (i >= 0 && i < int(drawing.points.size())) {
        k.points.emplace_back(i, drawing.points[size_t(i)]);
      }
    }
    /* What the shape made: from where the batch stood when it began (the rest of that batch the shapes' before it)
     * to the batch as it stands now. */
    k.steps.clear();
    const auto add_plain = [&](const std::vector<Vertex> &from, size_t begin, bool is_line, bool by_edges) {
      if (begin < from.size()) {
        PaintStep piece;
        piece.is_line = is_line;
        piece.by_edges = by_edges;
        piece.vertices.assign(from.begin() + std::ptrdiff_t(begin), from.end());
        k.steps.push_back(std::move(piece));
      }
    };
    if (steps.size() > first_step) {
      /* (Stamps and stencil fills flush the batch before them, so one of them comes first only whole.) */
      const PaintStep &head = steps[first_step];
      if (head.is_dabs || head.stencil_fan) {
        k.steps.push_back(head);
      }
      else {
        add_plain(head.vertices, first_vertex, head.is_line, head.by_edges);
      }
      k.steps.insert(k.steps.end(), steps.begin() + std::ptrdiff_t(first_step) + 1, steps.end());
      add_plain(vertices, 0, batch_lines, batch_edges);
    }
    else {
      add_plain(vertices, first_vertex, batch_lines, batch_edges);
    }
    /* A shape that made nothing still counts as made (`curves` says so). */
    if (k.curves.empty()) {
      k.curves.emplace_back(-1, Curve());
    }
  };

  /* The pixels the Traced lines painted on the CPU (traced_line_paint) are painted in, and nothing under them: vector
   * lines don't mix, so a line is painted alone. */
  RasterImage painted_under;
  painted_under.pixel_size = 2.0f / std::max(float(doc.height), 1.0f);
  /* The Line Art layers' lines as walls in those pixels, for lines that stay inside them (made when the first needs
   * them, kept from render to render while the line art is as it was), and a hash of what it is made of. */
  const Document &art_doc = line_art_doc_ ? *line_art_doc_ : doc;
  const Layer *art_layer = line_art_doc_ ? layer_find(art_doc, layer.id) : &layer;
  uint64_t line_art_now = 0;
  const auto line_art_seen = [&]() {
    if (line_art_now == 0) {
      line_art_now = (art_layer ? line_art_hash(art_doc, *art_layer) : 0) | 1;
    }
    return line_art_now;
  };
  const auto line_art = [&]() -> std::shared_ptr<const LineArtWalls> {
    if (!art_layer) {
      return nullptr;
    }
    if (line_art_kept_.hash != line_art_seen() || line_art_kept_.ps != painted_under.pixel_size) {
      line_art_kept_ = {line_art_seen(), painted_under.pixel_size,
                        line_art_walls(art_doc, *art_layer, RasterImage(), painted_under.pixel_size)};
    }
    return line_art_kept_.walls;
  };
  /* Which Traced lines are painted so: those that have a water edge or a dual tip, stay inside the line art or are
   * painted at less than the canvas's detail (brush_paint_cells) (none
   * mix: vector lines lay plain paint, brush_paints_by_stamps), and a Light Glaze's of more than one colour, whose
   * strongest stamp's colour the graphics card's greatest of each channel can't keep. Solid (set_solid): none, but
   * those kept inside the line art, painted plain (solid_paint). Erasers stay stamps. */
  const auto painted = [&](int i) {
    const BrushSettings &b = drawing.shapes[size_t(i)].style.brush;
    /* (An area's Grow makes a line's stamps bigger: it is laid by them.) */
    if (args.coverage || b.blend == int(BrushBlend::Erase) || (area_pass && args.mask_pass.grow > 0.0f)) {
      return false;
    }
    if (args.paint_all) {
      return true;
    }
    if (solid_) {
      return solid_line_art_ && b.stay_inside_line_art;
    }
    if (brush_rendering(b) == BrushRendering::LightGlaze) {
      const Brush *tip = brush_find(b.name);
      if (brush_stamp_colors_vary(b) || (tip && brush_tip_colors(b, brush_tip_is_color(*tip, b)) != 0)) {
        return true;
      }
    }
    return brush_paints_by_stamps(b) ||
           brush_paint_cells(b, drawing.shapes[size_t(i)].style.line_width, painted_under.pixel_size) > 1;
  };
  /* What a line is painted with: in Solid, plain (no mixing, water edge or dual tip), only kept inside the line art. */
  const auto solid_paint = [&](const BrushSettings &b) {
    BrushSettings plain = b;
    if (solid_ && !args.paint_all) {
      plain.raster_mode = 0;
      plain.water_edge = false;
      plain.dual.tip.clear();
    }
    if (paint_light_ && plain.paint_detail == int(BrushDetail::Full)) {
      plain.paint_detail = int(BrushDetail::Auto);
    }
    return plain;
  };
  for (int shape_index = 0; shape_index < int(drawing.shapes.size()); shape_index++) {
    ShapeKept &kept_shape = kept_shapes.shapes[size_t(shape_index)];
    /* Kept, unless it is to be painted now and wasn't (or the other way round), or it mixed with lines painted before
     * it that have changed since, or was clipped to line art that has. */
    const auto kept_picture = [&] {
      return std::any_of(kept_shape.steps.begin(), kept_shape.steps.end(),
                         [](const PaintStep &step) { return bool(step.picture); });
    };
    const Shape &kept_as = drawing.shapes[size_t(shape_index)];
    if (shape_unchanged(kept_as, kept_shape) &&
        (!kept_as.has_outline || kept_picture() == painted(shape_index)) &&
        std::none_of(kept_shape.steps.begin(), kept_shape.steps.end(), [&](const PaintStep &step) {
          return step.picture && step.line_art != 0 && step.line_art != line_art_seen();
        }))
    {
      /* Into the batch as it goes, as made (stamps and stencil-then-cover fills as steps of their own). */
      for (PaintStep &step : kept_shape.steps) {
        if (step.is_dabs || step.stencil_fan) {
          flush();
          drawn_begins(shape_index);
          steps.push_back(step);
          continue;
        }
        batch(step.is_line, step.by_edges);
        vertices.insert(vertices.end(), step.vertices.begin(), step.vertices.end());
      }
      continue;
    }
    /* The batch goes on across shapes (each keeps its part, remember_shape), so a drawing's steps are as few as
     * its kinds of drawing allow without joining them again after. */
    const size_t first_step = steps.size(), first_vertex = vertices.size();
    /* A line of it waiting for its stamps (MakeArgs::ahead): made again once they come, not kept without them. */
    bool shape_waits = false;
    struct Remember {
      const std::function<void()> fn;
      ~Remember() { fn(); }
    } remember{[&] {
      /* (Not a line being drawn: it changes every frame, and remembering it, as long as the line, would be for
       * nothing.) */
      if (shape_waits) {
        kept_shape = ShapeKept();
      }
      else if (!stream_stamps_) {
        remember_shape(drawing.shapes[size_t(shape_index)], kept_shape, first_step, first_vertex);
      }
    }};
    /* Each connected run of the shape's edges draws on its own (see shape_runs). */
    const std::vector<Shape> runs = [&] {
      OANIM_PROFILE("shape_runs");
      return shape_runs(drawing, drawing.shapes[shape_index]);
    }();
    /* With a fill rule its closed runs fill together, holes and all (once, at the first run that fills);
     * the lines still go round each run. */
    const Shape &whole = drawing.shapes[shape_index];
    const bool fills_together = whole.fill_rule != FillRule::Loops && runs.size() > 1;
    bool filled_together = false;
    /* A brushed line's runs as the setup frame has them (worked out once per shape, at its first brushed run). */
    std::vector<Shape> setup_runs;
    bool setup_runs_made = false;
    for (size_t run_index = 0; run_index < runs.size(); run_index++) {
      Shape shape = runs[run_index];
      /* Merged: another layer's Boolean draws its fill or line (or both), as part of its outline, and
       * masks with them. */
      if (shape.hidden || (shape.merged_fill && shape.merged_line)) {
        continue;
      }
      shape.has_fill = shape.has_fill && !shape.merged_fill;
      shape.has_outline = shape.has_outline && !shape.merged_line;
      bool closed = false;
      /* Quality sets the samples per segment, and the stray allowed where handles stretch a
       * segment: a quarter pixel at the viewport's default 12, finer for renders. */
      {
        const StatTimer stat_outline(STAT_OUTLINE);
        OANIM_PROFILE("shape_outline");
        shape_outline(drawing, shape, quality_, outline, &radii, &closed, &visible, &joins,
                      pixel_nearest * 3.0f / float(quality_), &opacity);
        if (outline.size() < 2) {
          continue;
        }
      }
      /* A mask's Extend: the edges that mask swept to far off in the layer's own direction, so the
       * shape and everything beyond it that way masks. A filled shape (or Filled Shape) sweeps its
       * whole outline; an outline-only one just the edges it draws, so a line with hidden edges (an
       * upper lip drawn from a whole mouth shape) cuts along what shows. */
      const MaskPass::Stage stage = args.coverage ? args.mask_pass.stage : MaskPass::All;
      const float grow = parts ? args.mask_pass.grow * pixel : 0.0f;
      const bool is_area = !(parts && args.mask_pass.exclude_fills) &&
                           ((shape.has_fill && closed) || (parts && args.mask_pass.filled));
      /* A shape with no fill of its own, filled for an Alpha Mask's area: solid. */
      if (area_pass && !shape.has_fill) {
        shape.style.fill.a = 1.0f;
      }
      /* Inside the Stroke: the area ends at its line's inner edge, where the line is seen to end (a Round tip's soft
       * edge is centred on its width): the line's half width in from the outline at each point (as wide as the line
       * is there), less any grow, and wherever the line itself is drawn (a brushed line's dabs, turned or jittered,
       * reach past its width). */
      const bool inside_stroke = args.coverage && args.mask_pass.inside_stroke && shape.has_outline &&
                                 shape.style.line_width > 0.0f;
      /* The line as drawn, to clear (Bands with Inside the Stroke): no grow, whatever the row's. */
      bool line_as_drawn = false;
      if (stage == MaskPass::Bands) {
        /* Shrinking: clear a band as wide as the shrink around the area's edge. */
        if (is_area) {
          std::vector<float> band(outline.size(), std::max(-grow, 0.0f));
          if (inside_stroke) {
            /* To where the line is seen to end: its width (a Round tip's soft edge is centred on it). */
            for (size_t k = 0; k < band.size(); k++) {
              const float r = (k < radii.size() ? radii[k] : 1.0f) * shape.style.line_width * 0.5f;
              band[k] = std::max(r - grow, 0.0f);
            }
          }
          else if (shape.has_outline && !args.mask_pass.exclude_strokes) {
            /* What masks ends at its line's outer edge: the shrink takes the line first, the area by the rest. */
            for (size_t k = 0; k < band.size(); k++) {
              if ((k < visible.size() && visible[k]) || (k > 0 && k - 1 < visible.size() && visible[k - 1])) {
                const float r = (k < radii.size() ? radii[k] : 1.0f) * shape.style.line_width * 0.5f;
                band[k] = std::max(-grow - r, 0.0f);
              }
            }
          }
          const std::vector<StrokeJoin> round = rim_joins(outline);
          tessellate_stroke(outline, band, true, shape.style.fill, feather, vertices, &round);
        }
        if (!(is_area && inside_stroke)) {
          continue;
        }
        line_as_drawn = true;
      }
      if (args.coverage && args.mask_pass.extend != 0 && stage != MaskPass::Lines && !line_as_drawn) {
        static const float2 DIRS[] = {{0, 0}, {0, 1}, {0, -1}, {-1, 0}, {1, 0}};
        const float2 reach = DIRS[std::clamp(args.mask_pass.extend, 0, 4)] * (pixel * 100000.0f);
        const bool area = !args.mask_pass.exclude_fills && ((shape.has_fill && closed) || args.mask_pass.filled);
        const bool strokes = shape.has_outline && !args.mask_pass.exclude_strokes;
        const size_t n = outline.size();
        for (size_t i = 0; i + 1 < n + (closed ? 1 : 0); i++) {
          if (!area && !(strokes && i < visible.size() && visible[i])) {
            continue;
          }
          const float2 a = outline[i], b = outline[(i + 1) % n];
          batch(false);
          tessellate_fill({a, b, b + reach, a + reach}, shape.style.fill, feather, vertices);
        }
        /* Neighbours share an edge, but corners that far off are clipped, each triangle rounded its own way, so a crack
         * can open up along it, one sample wide, and move as the line does: a strip a pixel wide across each joint. */
        const float2 across = float2(reach.y, -reach.x) * (0.5f / 100000.0f);
        const auto swept = [&](size_t i) { return area || (strokes && i < visible.size() && visible[i]); };
        for (size_t i = closed ? 0 : 1; i < n; i++) {
          if (swept(i) && swept((i + n - 1) % n)) {
            const float2 joint = outline[i];
            batch(false);
            tessellate_fill({joint - across, joint + across, joint + across + reach, joint - across + reach}, shape.style.fill,
                            feather, vertices);
          }
        }
      }
      /* A mask's Filled Shape: any shape masks with its inside, an open one closed straight across. */
      if (is_area && stage != MaskPass::Lines && !line_as_drawn) {
        batch(false);
        /* A see-through one grown is one piece: its rim laid over it would show through. */
        const bool grown_whole = area_pass && grow > 0.0f && shape.style.fill.a < 1.0f;
        if (grown_whole) {
          if (!fills_together || !filled_together) {
            filled_together = fills_together;
            const std::vector<std::vector<float2>> loops =
                fills_together ? shape_fill_loops(drawing, whole, quality_, pixel_nearest * 3.0f / float(quality_)) :
                                 std::vector<std::vector<float2>>{outline};
            tessellate_fill_pieces(pieces_grown(fill_area(loops, whole.fill_rule), loops, grow, pixel_nearest),
                                   shape.style.fill, feather, vertices);
          }
        }
        else if (!fills_together) {
          if (fan_fill(outline.size())) {
            /* One outline fills where it winds round (as fill_contains finds), or Even-Odd where it does so an odd
             * number of times. */
            stencil_step({&outline}, shape.style.fill, whole.fill_rule == FillRule::EvenOdd);
          }
          else {
            const StatTimer stat_earcut(STAT_EARCUT);
            tessellate_fill(outline, shape.style.fill, feather, vertices);
          }
        }
        else if (!filled_together) {
          filled_together = true;
          const std::vector<std::vector<float2>> loops =
              shape_fill_loops(drawing, whole, quality_, pixel_nearest * 3.0f / float(quality_));
          if (gpu_geometry_ && !args.coverage) {
            /* GPU Geometry: the loops as they are, their fill rule worked out by the stencil's count (Even-Odd: where
             * it's odd; Nonzero: where it isn't 0), not cut into pieces on the CPU first (fill_area: Rainbow Dash's
             * holed fills, imported from an .fla, 452 ms of making to 360, summed over the cores). */
            std::vector<const std::vector<float2> *> rings;
            for (const std::vector<float2> &loop : loops) {
              rings.push_back(&loop);
            }
            stencil_step(rings, shape.style.fill, whole.fill_rule == FillRule::EvenOdd);
          }
          else {
            const StatTimer stat_earcut(STAT_EARCUT);
            tessellate_fill_pieces(fill_area(loops, whole.fill_rule), shape.style.fill, feather, vertices);
          }
        }
        if (grow > 0.0f && !grown_whole && (!inside_stroke || args.mask_pass.as_drawn)) {
          /* A mask's Grow: a rim that wide around the area. */
          const std::vector<StrokeJoin> round = rim_joins(outline);
          std::vector<float> rim(outline.size(), grow);
          if (inside_stroke) {
            /* An Alpha Mask's Fills grow from their line's inner edge: out past the line only by what is left. */
            for (size_t k = 0; k < rim.size(); k++) {
              rim[k] = std::max(grow - (k < radii.size() ? radii[k] : 1.0f) * shape.style.line_width * 0.5f, 0.0f);
            }
          }
          tessellate_stroke(outline, rim, true, shape.style.fill, feather, vertices, &round);
        }
      }
      if (shape.has_outline && shape.style.line_width > 0.0f &&
          (line_as_drawn || !(parts && args.mask_pass.exclude_strokes)) && stage != MaskPass::Areas)
      {
        /* (An Alpha Mask's Fills grown reach into the line: that much less of it is cleared.) */
        const float line_grow = !line_as_drawn             ? grow :
                                args.mask_pass.as_drawn ? -std::max(grow, 0.0f) :
                                                             0.0f;
        /* A line Envelope Deform bent by its edges (Shape::line_edges): those rings filled where they
         * wind round, in the line's colour, once for the whole shape. */
        if (!whole.line_edges.empty()) {
          if (run_index == 0) {
            if ((area_pass && line_grow > 0.0f) || (line_as_drawn && line_grow < 0.0f)) {
              batch(!args.coverage, !args.coverage);
              tessellate_fill_pieces(pieces_grown(fill_area(whole.line_edges, FillRule::NonZero), whole.line_edges,
                                                  line_grow, pixel_nearest),
                                     shape.style.line, feather, vertices);
            }
            else if (gpu_geometry_ && !args.coverage) {
              std::vector<const std::vector<float2> *> rings;
              for (const std::vector<float2> &ring : whole.line_edges) {
                rings.push_back(&ring);
              }
              stencil_step(rings, shape.style.line, false, true);
            }
            else {
              batch(!args.coverage, !args.coverage);
              const StatTimer stat_earcut(STAT_EARCUT);
              if (line_grow > -0.5f * shape.style.line_width) {
                tessellate_fill_pieces(fill_area(whole.line_edges, FillRule::NonZero), shape.style.line, feather,
                                       vertices);
              }
              for (const std::vector<float2> &ring : whole.line_edges) {
                if (line_grow > 0.0f) {
                  const std::vector<StrokeJoin> round = rim_joins(ring);
                  tessellate_stroke(ring, std::vector<float>(ring.size(), line_grow), true, shape.style.line, feather,
                                    vertices, &round);
                }
              }
            }
          }
          continue;
        }
        /* A brushed line, if its brush is in the library and has images (the Round tip's circle stamps too);
         * otherwise solid. */
        brush = brush_find(shape.style.brush.name);
        images = brush ? &brush_tip_images(*brush, shape.style.brush) : nullptr;
        if ((images && images->empty()) ||
            (args.coverage && args.mask_pass.covered_lines_plain && shape_line_covered(shape)))
        {
          brush = nullptr;
        }
        if (brush) {
          for (auto &list : dabs.per_image) {
            list.clear();
          }
          dabs.centers.clear();
          dabs.alphas.clear();
          dabs.count = 0;
          /* Dabs stick to the artwork: laid out on the line as on the setup frame, put on it as it
           * is now (hidden edges get none). */
          if (!setup_made) {
            OANIM_PROFILE("layer_setup_drawing");
            setup = setup_drawing_of(doc, layer);
            setup_made = true;
          }
          if (!setup_runs_made && !shape.merge_made && shape_index < int(setup.shapes.size()) &&
              setup.shapes.size() == drawing.shapes.size())
          {
            OANIM_PROFILE("setup_runs");
            setup_runs = shape_runs(setup, setup.shapes[shape_index]);
          }
          setup_runs_made = true;
          if (painted(shape_index)) {
            /* A line that has a water edge or a dual tip or stays inside the line art: painted on the CPU by the
             * Traced engine's painter, as a raster layer's stroke is (alone: vector lines don't mix), and drawn as that
             * picture. */
            const Shape *rest_shape = run_index < setup_runs.size() ? &setup_runs[run_index] : nullptr;
            const std::shared_ptr<const LineArtWalls> walls =
                shape.style.brush.stay_inside_line_art ? line_art() : nullptr;
            auto picture = std::make_shared<RasterImage>();
            const BrushSettings paint = solid_paint(shape.style.brush);
            traced_line_paint(drawing, shape, rest_shape ? &setup : nullptr, rest_shape, paint,
                              shape.style.line, shape.style.sub, painted_under.pixel_size,
                              traced_line_seed(whole, layer.id, shape_index), false, painted_under,
                              *picture, walls, cutter.empty() ? nullptr : &brush_cut, traced_memo_.get(),
                              paint_memo_ ? paint_memo_.get() : handover_memo_.get(), paint_memo_ != nullptr,
                              boil_step(doc, layer, shape.style.brush));
            if (!picture->tiles.empty()) {
              flush();
              drawn_begins(shape_index);
              PaintStep step;
              step.is_dabs = true;
              step.is_line = true;
              step.traced = true;
              step.brush = shape.style.brush.name;
              step.picture = std::move(picture);
              step.settings = paint;
              step.line_cap = shape.style.line.a;
              step.line_art = shape.style.brush.stay_inside_line_art ? line_art_seen() : 0;
              steps.push_back(std::move(step));
            }
            continue;
          }
          /* Inside the Stroke clears the line as drawn: a Round tip's where it is solid (the band clears to where it is
           * seen to end and the area covers its faint edge, so nothing under the line shows between them); any other
           * tip's wherever it reaches. */
          const float as_drawn =
              traced_tip_round(shape.style.brush.name) && shape.style.brush.anti_alias > 0 ? 0.75f : 0.02f;
          {
            /* A Traced line: stamped by the Traced engine's rules on its setup line, in the document's pixels, and
             * carried onto the line as shown. Seen finer than them (zoomed in, or rendered larger than the document),
             * in the screen's, in steps of 2^(1/8) (traced_line_pixel): a line is a vector, drawn again as finely as
             * it is seen, not the document's pixels blown up into a blur; a picture tip's from its pictures at their
             * own size (brush_tip_images' `full`). At the document's size, or within a step of it, its own. */
            const float doc_pixel = 2.0f / std::max(float(doc.height), 1.0f);
            const float traced_pixel = traced_line_pixel(doc_pixel, pixel);
            const Shape *rest_shape = run_index < setup_runs.size() ? &setup_runs[run_index] : nullptr;
            const uint32_t line_seed = traced_line_seed(whole, layer.id, shape_index);
            const int boil = boil_step(doc, layer, shape.style.brush);
            /* A line at no opacity lays no stamps: as a mask it does all the same (draw_dabs' alpha test). */
            if (args.coverage && shape.style.line.a <= 0.0f) {
              shape.style.line.a = 1.0f;
            }
            /* Kept whole by what it is made from (not the line being drawn, laid on from its memo, nor one ended at
             * masks' edges, which go by where the masks are). */
            uint64_t kept_key = 0;
            if (!stream_stamps_ && cutter.empty()) {
              kept_key = traced_line_dabs_key(drawing, shape, rest_shape ? &setup : nullptr, rest_shape,
                                              shape.style.line, shape.style.sub, traced_pixel, line_seed, false);
              if (kept_key != 0) {
                kept_key = hash_mix(hash_mix(brush_settings_hash(kept_key, shape.style.brush),
                                             uint64_t(uintptr_t(images->data())) ^ uint64_t(images->size()) << 48),
                                    uint64_t(int64_t(boil)));
              }
            }
            std::shared_ptr<SharedDabs> kept;
            if (kept_key != 0) {
              const std::lock_guard<std::mutex> lock(line_dabs_mutex_);
              if (auto it = line_dabs_.find(kept_key); it != line_dabs_.end()) {
                kept = it->second;
                kept->used = render_serial_;
              }
            }
            if (!kept && kept_key != 0 && args.ahead &&
                stamps_ask(kept_key, drawing, shape, rest_shape ? &setup : nullptr, rest_shape, shape.style.brush,
                           shape.style.line, shape.style.sub, traced_pixel, line_seed, boil, ahead_shown, ahead_rest))
            {
              shape_waits = true;
              t_stamps_waiting = true;
              continue;
            }
            if (!kept && kept_key != 0 && args.ahead) {
              /* Came in since this render began (stamps_ask took them). */
              const std::lock_guard<std::mutex> lock(line_dabs_mutex_);
              if (auto it = line_dabs_.find(kept_key); it != line_dabs_.end()) {
                kept = it->second;
              }
            }
            if (!kept && stream_stamps_) {
              kept = live_dabs_take();
              traced_line_dabs(drawing, shape, rest_shape ? &setup : nullptr, rest_shape, shape.style.brush,
                               shape.style.line, shape.style.sub, traced_pixel, line_seed, false, kept->dabs, nullptr,
                               cutter.empty() ? nullptr : &brush_cut, traced_memo_.get(), boil);
            }
            if (!kept) {
              traced_line_dabs(drawing, shape, rest_shape ? &setup : nullptr, rest_shape, shape.style.brush,
                               shape.style.line, shape.style.sub, traced_pixel, line_seed, false, dabs, nullptr,
                               cutter.empty() ? nullptr : &brush_cut, traced_memo_.get(), boil);
              if (kept_key != 0) {
                kept = std::make_shared<SharedDabs>();
                kept->dabs = std::move(dabs);
                dabs = BrushDabs();
                kept->used = render_serial_;
                const std::lock_guard<std::mutex> lock(line_dabs_mutex_);
                /* Made side by side with the same line elsewhere: the first kept. */
                kept = line_dabs_.emplace(kept_key, kept).first->second;
              }
            }
            if (line_grow != 0.0f) {
              /* A mask's Grow: the stamps that much bigger, or smaller. */
              if (kept) {
                dabs = kept->dabs;
                kept = nullptr;
              }
              dabs_grow(dabs, line_grow);
            }
            if (kept && kept->dabs.count > 0) {
              flush();
              drawn_begins(shape_index);
              PaintStep step;
              step.is_dabs = true;
              step.shared = kept;
              step.brush = shape.style.brush.name;
              step.settings = shape.style.brush;
              step.line_cap = shape.style.line.a;
              step.own_colors = brush_tip_colors(shape.style.brush, brush_tip_is_color(*brush, shape.style.brush));
              step.merged_alpha = brush_rendering(shape.style.brush) == BrushRendering::LightGlaze;
              step.traced = true;
              step.tip_full = traced_pixel < doc_pixel;
              step.tip_finer = traced_pixel < doc_pixel ? doc_pixel / traced_pixel : 1.0f;
              step.coverage_alpha = line_as_drawn ? as_drawn : 0.5f;
              step.is_line = !args.coverage;
              steps.push_back(std::move(step));
              continue;
            }
            if (kept) {
              continue;
            }
          }
          if (dabs.count > 0) {
            flush();
            drawn_begins(shape_index);
            PaintStep step;
            step.is_dabs = true;
            /* Handed over, not copied: a long line has thousands of dabs. */
            step.dabs = std::move(dabs);
            dabs = BrushDabs();
            step.brush = shape.style.brush.name;
            step.settings = shape.style.brush;
            step.line_cap = shape.style.line.a;
            step.own_colors = brush_tip_colors(shape.style.brush, brush_tip_is_color(*brush, shape.style.brush));
            step.merged_alpha = brush_rendering(shape.style.brush) == BrushRendering::LightGlaze;
            step.traced = true;
            step.tip_full = step.dabs.traced_pixel > 0.0f &&
                            step.dabs.traced_pixel < 2.0f / std::max(float(doc.height), 1.0f);
            step.tip_finer = step.tip_full ? 2.0f / std::max(float(doc.height), 1.0f) / step.dabs.traced_pixel : 1.0f;
            step.coverage_alpha = line_as_drawn ? as_drawn : 0.5f;
            step.is_line = !args.coverage;
            steps.push_back(std::move(step));
          }
          continue;
        }
        /* Half widths for the tessellator: the shape's width scaled by each point's radius, a pixel
         * wider when the mask expands. A mask keeps hairlines a pixel wide; in colour they keep their
         * true width here, and the stroke draws them a pixel wide and as much fainter. */
        bool any_width = false;
        for (float &r : radii) {
          r = r * shape.style.line_width * 0.5f + line_grow;
          /* A line shrunk away is gone. */
          r = line_grow < 0.0f || !args.coverage ? std::max(r, 0.0f) : std::max(r, pixel * 0.5f);
          any_width |= r > 0.0f;
        }
        if (!any_width) {
          continue;
        }
        const bool cut = !args.coverage || args.mask_pass.joint_cut;
        if (cut) {
          line_joint_widths(cutter, transform, outline, radii, visible, joins, closed, &opacity);
        }
        /* Hidden edges (and End Lines at Edge) break the outline into open runs, each stroked. */
        line_runs(outline, radii, visible, joins, closed, cutter.empty() || !cut ? nullptr : &cutter,
                  transform,
                  [&](const std::vector<float2> &pts, const std::vector<float> &half, bool is_closed,
                      const std::vector<StrokeJoin> &stroke_joins, const std::vector<float> &stroke_opacity) {
                    stroke(shape, pts, half, is_closed, stroke_joins, stroke_opacity);
                  },
                  &opacity);
      }
    }
  }
  flush();
  if (drawn_from >= 0) {
    steps.erase(steps.begin(), steps.begin() + std::ptrdiff_t(std::min(drawn_first, steps.size())));
  }
  return steps;
}

std::vector<std::shared_ptr<const RasterImage>> SceneRenderer::painted_lines(const Document &doc, const Layer &layer,
                                                                             const VectorDrawing &drawing, bool every)
{
  traced_paper_frame_set(float(doc.width) / float(std::max(doc.height, 1)),
                         2.0f / float(std::max(doc.height, 1)));
  MakeArgs args;
  args.doc = &doc;
  args.layer = &layer;
  args.drawing = &drawing;
  args.pixel = 2.0f / std::max(float(doc.height), 1.0f);
  args.kept = &painted_lines_kept_;
  args.paint_all = every;
  std::vector<std::shared_ptr<const RasterImage>> out;
  for (const PaintStep &step : make_steps(args)) {
    if (step.picture) {
      out.push_back(step.picture);
    }
  }
  return out;
}

void SceneRenderer::prepare_drawings(const Document &doc, const std::function<bool()> &before_making)
{
  /* Found as the render would draw them (and their modifiers worked out, as it would), nothing drawn. */
  preparing_ = true;
  jobs_.clear();
  queued_.clear();
  std::vector<const Layer *> drawn;
  for (const Layer *l : document_layers_flat(doc)) {
    if (l->is_group() || l->is_media() || !l->has_drawing() || !layer_shown_through_parents(doc, *l)) {
      continue;
    }
    if (l->opacity <= 0.0f || skip_prepare_.count(l->id)) {
      continue;
    }
    drawn.push_back(l);
  }
  /* Alpha Masks' layers too, shown or hidden (a mask shape is often kept hidden): drawn into the masks, and what they
   * cover bounds the images the layers they mask are drawn in (unknown, those took images the canvas's size). */
  {
    const size_t shown_count = drawn.size();
    std::unordered_set<const Layer *> taken(drawn.begin(), drawn.end());
    const auto add_source = [&](const auto &self, const Layer &l) -> void {
      if (l.opacity <= 0.0f) {
        return;
      }
      if (l.is_group()) {
        for (const Layer &child : l.children) {
          self(self, child);
        }
        return;
      }
      if (l.is_media() || !l.has_drawing() || skip_prepare_.count(l.id) || !taken.insert(&l).second) {
        return;
      }
      drawn.push_back(&l);
    };
    for (size_t i = 0; i < shown_count; i++) {
      for (const LayerMask &card : alpha_cards(doc, *drawn[i], final_render_, !solid_)) {
        for (const auto &step : card.steps) {
          for (const uint64_t id : step.layers) {
            if (const Layer *source = layer_find(const_cast<Document &>(doc), id)) {
              add_source(add_source, *source);
            }
          }
        }
      }
    }
    /* (A group's cards: its layers' are asked above; the group's own here.) */
    for (const Layer *g : document_layers_flat(doc)) {
      if (!g->is_group() || !layer_shown_through_parents(doc, *g)) {
        continue;
      }
      for (const LayerMask &card : alpha_cards(doc, *g, final_render_, !solid_)) {
        for (const auto &step : card.steps) {
          for (const uint64_t id : step.layers) {
            if (const Layer *source = layer_find(const_cast<Document &>(doc), id)) {
              add_source(add_source, *source);
            }
          }
        }
      }
    }
  }
  /* Their bones and modifiers worked out first, side by side on the cores (a rig's drawings each bent by the deforms
   * around them take most of a frame, one after another). */
  std::vector<const Layer *> bent;
  for (const Layer *l : drawn) {
    if (!evaluated_.contains(l->id) && layer_has_modifier_effect(doc, *l, final_render_)) {
      bent.push_back(l);
    }
  }
  if (bent.size() > 1) {
    std::vector<EvaluatedDrawing> made;
    {
      OANIM_PROFILE("bend_drawings");
      const StatTimer stat_evaluate(STAT_EVALUATE);
      made = layers_evaluated_drawings(doc, bent, final_render_);
    }
    for (size_t i = 0; i < bent.size(); i++) {
      evaluated_.emplace(bent[i]->id, Evaluated{std::move(made[i].drawing), made[i].rigid});
    }
  }
  /* What each drawing is known by (geometry_hash), side by side too: asked for one after another it was a good part of a
   * frame with many drawings bent or changed. */
  {
    struct Unknown {
      const VectorDrawing *drawing;
      uint64_t hash;
      Evaluated *evaluated;
      const Layer *layer;
    };
    std::vector<Unknown> unknown;
    for (const Layer *l : drawn) {
      if (const auto it = evaluated_.find(l->id); it != evaluated_.end()) {
        if (!it->second.hashed) {
          unknown.push_back({&it->second.drawing, 0, &it->second, nullptr});
        }
      }
      else if (!l->is_reference()) {
        const auto kept = geometry_hashes_.find(l->id);
        if (kept == geometry_hashes_.end() || kept->second.revision != l->revision.value) {
          unknown.push_back({&l->drawing, 0, nullptr, l});
        }
      }
    }
    parallel_for(unknown.size(), 8, [&](size_t begin, size_t end) {
      for (size_t i = begin; i < end; i++) {
        unknown[i].hash = drawing_geometry_hash(*unknown[i].drawing);
      }
    });
    for (const Unknown &u : unknown) {
      if (u.evaluated) {
        u.evaluated->hash = u.hash;
        u.evaluated->hashed = true;
      }
      else {
        geometry_hashes_[u.layer->id] = {u.layer->revision.value, u.hash};
      }
    }
  }
  for (const Layer *l : drawn) {
    draw_drawing(doc, *l, layer_world_transform(doc, l->id), 1.0f);
  }
  /* Line: Under's marks (draw_under_marked): what a layer draws, as its coverage, with the rest (made when drawn, on
   * the main thread, it was a test rig's Bangs' line placement again at each new zoom). */
  if (g_under_marked_on && gpu_geometry_) {
    const MaskPass pass_was = mask_pass_;
    mask_pass_ = MaskPass();
    mask_pass_.covered_lines_plain = true;
    coverage_pass_ = true;
    for (const Layer *l : drawn) {
      if (!l->is_group() && layer_draws_hard(*l, true, false) && !layer_lines_over(doc, *l, final_render_, layers_drawn()).empty()) {
        draw_drawing(doc, *l, layer_world_transform(doc, l->id), 1.0f);
        const std::vector<uint64_t> over = layer_lines_over(doc, *l, final_render_, layers_drawn());
        mask_pass_.joint_cut = std::any_of(over.begin(), over.end(), [&](uint64_t id) {
          const Layer *other = layer_find(doc, id);
          return other && joint_patch_over(doc, *l, *other) && layer_lines_see_through(doc, *other);
        });
        if (mask_pass_.joint_cut) {
          draw_drawing(doc, *l, layer_world_transform(doc, l->id), 1.0f);
          mask_pass_.joint_cut = false;
        }
      }
    }
    coverage_pass_ = false;
    mask_pass_ = pass_was;
  }
  /* The masks' shapes too (a render worked out with masks' layers moving, or bent, makes many). */
  if (mask_preview_layer_ == 0) {
    dry_masks_ = true;
    prepared_masks_.clear();
    prepare_masks(doc, doc.layers);
    dry_masks_ = false;
  }
  preparing_ = false;
  if (before_making && before_making()) {
    return;
  }
  /* Those with nothing to stand in for them first, all of them; then those that could be drawn as made for another
   * zoom (a zoom just rested), a few at a time over the cores while this render has time for them: the rest stand in
   * and are made over the next renders, so a big drawing sharpens over a few frames rather than in one long one. */
  std::stable_partition(jobs_.begin(), jobs_.end(), [](const Job &job) { return !job.optional; });
  const size_t needed = size_t(std::count_if(jobs_.begin(), jobs_.end(), [](const Job &job) { return !job.optional; }));
  /* With what each step covers (layer_region asks), worked out on the thread making it. */
  const auto make = [&](Job &job) {
    t_stamps_waiting = false;
    job.steps = make_steps(job.args);
    job.waiting = t_stamps_waiting;
    t_stamps_waiting = false;
    if (!job.args.coverage) {
      for (PaintStep &step : job.steps) {
        step_bounds(step);
      }
    }
  };
  parallel_for(needed, 1, [&](size_t begin, size_t end) {
    for (size_t i = begin; i < end; i++) {
      make(jobs_[i]);
    }
  });
  constexpr double OPTIONAL_MS = 8.0;
  const auto optional_start = std::chrono::steady_clock::now();
  const size_t piece = size_t(parallel_threads()) * 2;
  size_t made = needed;
  while (made < jobs_.size() &&
         std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - optional_start).count() <
             OPTIONAL_MS)
  {
    const size_t end = std::min(made + piece, jobs_.size());
    parallel_for(end - made, 1, [&](size_t begin, size_t stop) {
      for (size_t i = made + begin; i < made + stop; i++) {
        make(jobs_[i]);
      }
    });
    made = end;
  }
  for (size_t i = made; i < jobs_.size(); i++) {
    deferred_.insert(jobs_[i].key);
  }
  jobs_.resize(made);
  for (Job &job : jobs_) {
    /* Stood in for until its lines' stamps come (stamps_coming). */
    if (job.waiting) {
      deferred_.insert(job.key);
      stamps_waiting_.insert(job.key);
      /* (Its steps hold no meshes of their own yet: those of shapes kept are the kept shapes'.) */
      continue;
    }
    tessellated_[job.key] = {std::move(job.steps), render_serial_};
    /* (tessellated_any_zoom_ once drawn: until then the one drawn before stands in, if its stamps wait for a later
     * render, uploaded_.) */
    tessellated_any_zoom_.try_emplace(job.any_zoom, job.key);
    if (job.movable) {
      tessellated_anywhere_[job.anywhere] = {job.key, job.origin};
    }
  }
  jobs_.clear();
}

void SceneRenderer::prepare_masks(const Document &doc, const std::vector<Layer> &layers)
{
  for (const DrawStep &step : steps_of(doc, layers)) {
    for (const Layer *masked : step.masked) {
      if (!prepared_masks_.insert(masked->id).second) {
        continue;
      }
      /* As apply_masks works a level out first: in the lowest bit, the bits above it free. */
      for (const CardRows &card : kept_cards(doc, *masked, final_render_, !solid_)) {
        evaluate_mask_rows(doc, card.steps, 1u, MASK_SCRATCH, false, (MASK_SPARE | (MASK_SPARE - 1u)) & ~1u);
      }
    }
    /* A faded group's layers, drawn in its own image under their own masks. */
    if (step.layer->is_group()) {
      prepare_masks(doc, step.layer->children);
    }
  }
}

void SceneRenderer::draw_drawing(const Document &doc, const Layer &layer, const Transform2D &layer_transform,
                                 float opacity)
{
  /* For an Alpha Mask's area, only the parts it takes, grown (what is cut away from them is the stencil's, cards_of). */
  struct AreaPass {
    MaskPass &pass;
    const MaskPass was;
    ~AreaPass() { pass = was; }
  } area_pass{mask_pass_, mask_pass_};
  if (!coverage_pass_ && area_takes(layer)) {
    mask_pass_ = MaskPass();
    mask_pass_.area = true;
    mask_pass_.grow = std::max(g_area->grow, 0.0f);
    mask_pass_.exclude_strokes = g_area->fills_only;
    mask_pass_.exclude_fills = g_area->strokes_only;
    mask_pass_.filled = g_area->filled;
  }
  const bool area = mask_pass_.area;
  /* Modifiers (the bones, Bevel) draw from an evaluated copy, made once per render; otherwise the
   * drawing itself. A drawing the bones carry as one piece is drawn moved instead, so turning a bone
   * draws again what was made of it before rather than making it anew. */
  /* While only the view has changed since the last render (set_content), what this layer's key holds but the view is
   * as it was: kept (by the pass too: a mask's coverage keys apart). */
  const uint64_t pass = hash_float(
      hash_mix(layer.id ^ (uint64_t(area) << 63 | uint64_t(mask_pass_.as_drawn) << 62), uint64_t(coverage_pass_) | uint64_t(mask_pass_.stage) << 1 |
                             uint64_t(mask_pass_.exclude_strokes) << 4 | uint64_t(mask_pass_.filled) << 5 |
                             uint64_t(mask_pass_.extend) << 6 | uint64_t(mask_pass_.exclude_fills) << 9 |
                             uint64_t(mask_pass_.inside_stroke) << 10 |
                             uint64_t(mask_pass_.covered_lines_plain) << 11 |
                             uint64_t(local_view_.empty()) << 12 | uint64_t(mask_pass_.joint_cut) << 13 | lines_over_ << 14),
      coverage_pass_ || area ? mask_pass_.grow : 0.0f);
  KeyMemo *memo = memo_stamp_ != 0 ? &key_memo_[pass] : nullptr;
  const bool memo_hit = memo && memo->made;
  const bool modified = memo_hit ? memo->modified : layer_has_modifier_effect(doc, layer, final_render_);
  const VectorDrawing *source = &layer_drawing(doc, layer);
  Transform2D rigid;
  if (modified) {
    const Evaluated &e = evaluated(doc, layer);
    source = &e.drawing;
    rigid = e.rigid;
  }
  const Transform2D transform = layer_transform * rigid;
  const VectorDrawing &drawing = *source;
  if (drawing.shapes.empty()) {
    drew_nothing_.insert(layer.id);
    /* What it drew before is off the image now: back with the same drawing (an undo), it is drawn, not taken for there. */
    if (!coverage_pass_ && !preparing_) {
      last_drawn_.erase(layer.id);
    }
    return;
  }
  const Transform2D to_pixels = document_to_pixels_ * transform;
  /* One pixel in layer space. Edges are hard: multisampling smooths them, and a soft edge
   * strip would bring back seams where edges meet. */
  /* Zooming reuses what was drawn: the pixel size goes in steps (a band of zooms for most drawings, 2^(1/8) for the
   * rest; below, once what the drawing has is known), so a zoom redoes a drawing's triangles and stamps only now and
   * then, not on each wheel notch. */
  const float pixel_log2 = std::log2(1.0f / std::max(to_pixels.scale(), 1e-6f));

  /* What it's drawn as is kept, and drawn again while what makes it stays the same. Brushed lines
   * add their brushes (a brush that isn't there draws a solid line, so it counts once it's found),
   * the setup shape their stamps are laid out on. */
  /* kept: the same but the shapes' own brushes and the setup drawing, which each shape kept is checked against on
   * its own (make_steps' shape_unchanged: the shape, its curves and points, setup places and all), so a line added
   * to a drawing remakes that line alone. */
  uint64_t key = 0, settings = 0, kept = 0;
  bool brushed = false;
  LineCutter own_cutter;
  if (memo_hit) {
    key = memo->any_zoom;
    settings = memo->settings;
    kept = memo->kept;
    brushed = memo->brushed;
  }
  else {
    uint64_t shapes_part = hash_mix(0x9e3779b97f4a7c15ull, layer.id);
    for (const Shape &s : drawing.shapes) {
      const bool has_brush = s.has_outline && !s.style.brush.name.empty() && brush_find(s.style.brush.name);
      shapes_part = hash_mix(shapes_part, has_brush ? 1 : 0);
      if (has_brush) {
        brushed = true;
        shapes_part = brush_settings_hash(shapes_part, s.style.brush);
      }
    }
    key = hash_mix(0x7f4a7c159e3779b9ull, layer.id);
    if (brushed) {
      shapes_part = hash_mix(shapes_part, setup_hash(layer.drawing));
      key = hash_mix(key, uint64_t(final_render_) | uint64_t(solid_) << 1 | uint64_t(solid_ && solid_line_art_) << 2 |
                              uint64_t(glaze_plain_) << 3);
      key = boil_hash(key, doc, layer, drawing);
      /* (Where papers are laid from, and how big they are: both go by the document's size.) */
      key = hash_float(hash_float(key, traced_paper_frame()), traced_paper_pixel());
    }
    key = hash_mix(key, uint64_t(quality_) | uint64_t(gpu_geometry_ && !coverage_pass_) << 8);
    key = hash_mix(key, uint64_t(coverage_pass_) | uint64_t(mask_pass_.stage) << 1 |
                            uint64_t(mask_pass_.exclude_strokes) << 4 | uint64_t(mask_pass_.filled) << 5 |
                            uint64_t(mask_pass_.extend) << 6 | uint64_t(mask_pass_.exclude_fills) << 9 |
                            uint64_t(mask_pass_.inside_stroke) << 10 |
                            uint64_t(mask_pass_.covered_lines_plain) << 11 | uint64_t(area) << 12 |
                            uint64_t(mask_pass_.as_drawn) << 13 | uint64_t(mask_pass_.joint_cut) << 14);
    key = hash_float(key, coverage_pass_ || area ? mask_pass_.grow : 0.0f);
    /* End Lines at Edge: where the masks' rows with it on let the lines show (in the colour pass; a
     * layer lends its shapes to masks as drawn). Its shapes and where this layer is go in the key. */
    if (!coverage_pass_ || mask_pass_.joint_cut) {
      own_cutter = line_cutter(doc, layer, final_render_, lines_over_, layers_drawn());
      if (coverage_pass_) {
        own_cutter.levels.clear();
      }
    }
    if (!own_cutter.empty()) {
      key = hash_float(hash_mix(key, own_cutter.flat ? 0x5eedu : 0xf1a7u), own_cutter.reach);
      for (const auto &rows : own_cutter.levels) {
        for (const LineCutter::Row &row : rows) {
          key = hash_mix(key, uint64_t(row.mode) | uint64_t(row.invert) << 4 | uint64_t(row.fills_only) << 5 |
                                  uint64_t(row.strokes_only) << 6 | uint64_t(row.inside_stroke) << 7 |
                                  uint64_t(row.combine) << 8);
          for (const LineCutter::Piece &piece : row.pieces) {
            key = hash_mix(key, uint64_t(piece.area) | uint64_t(piece.line) << 1 | uint64_t(piece.closed) << 2 |
                                    uint64_t(piece.source) << 3);
            key = hash_float(key, piece.half);
            for (const float2 &p : piece.outline) {
              key = hash_float(hash_float(key, p.x), p.y);
            }
          }
        }
      }
      const auto mix_line = [&](const std::vector<float2> &line) {
        key = hash_mix(key, line.size());
        for (const float2 &p : line) {
          key = hash_float(hash_float(key, p.x), p.y);
        }
      };
      const auto mix_pieces = [&](const std::vector<LineCutter::Piece> &pieces) {
        key = hash_mix(key, pieces.size());
        for (const LineCutter::Piece &piece : pieces) {
          mix_line(piece.outline);
        }
      };
      if (const LineCutter::Joint &joint = own_cutter.joint; joint.on) {
        key = hash_mix(key, 0x6a6f696e74ull | uint64_t(joint.front) << 48);
        for (const LineCutter::Joint::Cover &cover : joint.covers) {
          mix_pieces(cover.pieces);
          mix_pieces(cover.zone);
          key = hash_mix(key, uint64_t(cover.zoned));
        }
        for (const LineCutter::Joint::Crease &crease : joint.creases) {
          mix_line(crease.points);
          for (const float w : crease.widths) {
            key = hash_float(key, w);
          }
          key = hash_float(hash_mix(key, uint64_t(crease.ends)), crease.within);
        }
        for (const LineCutter::Joint::Corner &corner : joint.corners) {
          mix_line(corner.points);
          for (const float w : corner.widths) {
            key = hash_float(key, w);
          }
        }
        for (const LineTip &tip : joint.tips) {
          key = hash_mix(key, uint64_t(tip.flat));
        }
      }
      mix_pieces(own_cutter.only_in);
      for (const float v : {transform.apply({0.0f, 0.0f}).x, transform.apply({0.0f, 0.0f}).y,
                            transform.apply({1.0f, 0.0f}).x, transform.apply({1.0f, 0.0f}).y,
                            transform.apply({0.0f, 1.0f}).x, transform.apply({0.0f, 1.0f}).y})
      {
        key = hash_float(key, v);
      }
    }
    /* Lines that stay inside the line art: what the line art is made of. */
    if (!coverage_pass_ &&
        std::any_of(drawing.shapes.begin(), drawing.shapes.end(), [](const Shape &s) {
          return s.has_outline && s.style.brush.stay_inside_line_art;
        }))
    {
      const Document &art_doc = line_art_doc_ ? *line_art_doc_ : doc;
      const Layer *art_layer = line_art_doc_ ? layer_find(art_doc, layer.id) : &layer;
      key = hash_mix(key, art_layer ? line_art_hash(art_doc, *art_layer) : 0);
    }
    /* Everything but the drawing's shape and place, then those. (Whether a brush is found goes by the library's
     * generation, for the shapes kept.) */
    kept = hash_mix(key, brushes_generation());
    settings = hash_mix(key, shapes_part);
    key = hash_mix(settings, geometry_hash(layer, drawing, modified));
  }
  if (memo && !memo_hit) {
    *memo = {true, modified, brushed, settings, key, std::move(own_cutter)};
    memo->kept = kept;
  }
  const LineCutter &cutter = memo ? memo->cutter : own_cutter;
  /* A colour drawing comes out the same at every zoom but for how finely its curves are cut where handles stretch
   * them, and how far a stencil fill's cover reaches (a hairline is the GPU's, Vertex): in the viewport it is made
   * for a band of zooms ZOOM_BAND_OCTAVES wide, cut for the band's nearest and covered for its farthest, and drawn as
   * it is across the band, so a zoom remakes nothing until it leaves the band. Brushed lines (their dabs' spacing),
   * lines ended at masks' edges, masks' shapes (grown by pixels) and final renders go in steps of 2^(1/8). */
  const bool banded = interactive_ && !final_render_ && !coverage_pass_ && !area && !brushed && cutter.empty();
  const float steps_per_octave = banded ? 1.0f / ZOOM_BAND_OCTAVES : 8.0f;
  const float pixel = std::exp2(std::round(pixel_log2 * steps_per_octave) / steps_per_octave);
  const uint64_t any_zoom = key;
  key = hash_float(key, pixel);
  if (!coverage_pass_ && !area && lines_over_ == 0) {
    uint64_t drawn = key;
    for (const float v : {transform.a, transform.b, transform.c, transform.d, transform.tx, transform.ty}) {
      drawn = hash_float(drawn, v);
    }
    drawn_signature_[layer.id] = drawn;
  }
  if (auto it = tessellated_.find(key); it != tessellated_.end()) {
    if (preparing_) {
      if (!coverage_pass_) {
        drawn_[layer.id] = {key, transform};
      }
      return;
    }
    it->second.used = render_serial_;
    /* Its stamps put on the GPU a few drawings a render while another zoom's stands in (uploaded_). */
    const size_t bytes = interactive_ && !final_render_ ? steps_upload_bytes(it->second.steps) : 0;
    if (bytes > 0 && uploaded_ > 0) {
      if (uploaded_ + bytes > g_upload_most.load()) {
        if (auto other = tessellated_any_zoom_.find(any_zoom); other != tessellated_any_zoom_.end() && other->second != key) {
          if (auto was = tessellated_.find(other->second); was != tessellated_.end()) {
            complete_ = false;
            waiting_only_ = false;
            was->second.used = render_serial_;
            if (!coverage_pass_) {
              note_drawn(layer.id, other->second, transform);
            }
            draw_steps(was->second.steps, transform, opacity, other->second);
            return;
          }
        }
      }
    }
    uploaded_ += bytes;
    tessellated_any_zoom_[any_zoom] = key;
    if (!coverage_pass_) {
      note_drawn(layer.id, key, transform);
    }
    draw_steps(it->second.steps, transform, opacity, key);
    return;
  }
  /* Moved whole (every point the same way, as when all of it is dragged): what was made of it before,
   * moved. Not with lines ended at masks' edges or brushed ones, which depend on where it is. A 16th of a
   * pixel apart is the same. */
  const bool movable = cutter.empty() && !brushed && !drawing.points.empty();
  uint64_t anywhere = 0;
  if (movable) {
    if (memo && memo->anywhere_pixel == pixel) {
      anywhere = memo->anywhere;
    }
    else {
      anywhere = hash_mix(hash_float(settings, pixel), drawing_geometry_hash(drawing, pixel / 16.0f));
      if (memo) {
        memo->anywhere = anywhere;
        memo->anywhere_pixel = pixel;
      }
    }
  }
  if (movable) {
    if (auto placed = tessellated_anywhere_.find(anywhere); placed != tessellated_anywhere_.end()) {
      if (auto it = tessellated_.find(placed->second.key); it != tessellated_.end()) {
        if (preparing_) {
          if (!coverage_pass_) {
            drawn_[layer.id] = {placed->second.key,
                                transform * Transform2D::translate(drawing.points[0].pos - placed->second.origin)};
          }
          return;
        }
        it->second.used = render_serial_;
        if (!coverage_pass_) {
          note_drawn(layer.id, placed->second.key,
                     transform * Transform2D::translate(drawing.points[0].pos - placed->second.origin));
        }
        draw_steps(it->second.steps, transform * Transform2D::translate(drawing.points[0].pos - placed->second.origin),
                   opacity, placed->second.key);
        return;
      }
    }
  }
  /* Zooming: once this frame's time is used, what was made for another zoom stands in (the same
   * shapes, edges a little finer or coarser). */
  constexpr double budget_ms = 6.0;
  if (preparing_) {
    /* Lines ended at masks' edges are made as they are drawn. Everything else is made here, brushed lines too (their
     * stamps and line placement, most of a first visit to a frame, were made one layer after another on drawing), a
     * new zoom's too, once the zoom rests; while it moves (each step drawn, Zoom Preview off) a drawing made for
     * another zoom stands in as it is (draw_drawing). */
    if (!cutter.empty()) {
      return;
    }
    const bool stands_in = zooming_ && interactive_ && !final_render_ && tessellated_any_zoom_.count(any_zoom);
    if (make_only_ && (brushed || !stands_in)) {
      /* A partial render working out where a changed layer draws now (changed_region): made here, as it would be
       * when drawn, and kept for that. One that isn't drawn at all, a hidden mask shape, too: left to be made with the
       * others it stayed unmade, its place unknown, and what it masks drew the whole view again. */
      const auto making = std::chrono::steady_clock::now();
      if (brushed && !coverage_pass_) {
        g_brushed_made_alone++;
      }
      std::vector<PaintStep> steps = make_steps({&doc, &layer, &drawing, transform, pixel, cutter,
                                                 &shapes_kept_[hash_float(kept, pixel)], coverage_pass_, mask_pass_,
                                                 banded});
      for (PaintStep &step : steps) {
        step_bounds(step);
      }
      made_ms_ += std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - making).count();
      shapes_kept_[hash_float(kept, pixel)].used = render_serial_;
      tessellated_[key] = {std::move(steps), render_serial_};
      tessellated_any_zoom_[any_zoom] = key;
      if (!coverage_pass_) {
        drawn_[layer.id] = {key, transform, any_zoom};
      }
      return;
    }
    if (stands_in) {
      if (!coverage_pass_) {
        drawn_[layer.id] = {key, transform, any_zoom};
      }
      return;
    }
    /* A mask's shape asked for by more than one row (or card) is made once. */
    if (!queued_.insert(key).second) {
      return;
    }
    Job job;
    job.args = {&doc,   &layer, &drawing, transform, pixel, cutter, &shapes_kept_[hash_float(kept, pixel)],
                coverage_pass_, mask_pass_, banded};
    job.args.kept->used = render_serial_;
    job.optional = interactive_ && !final_render_ && tessellated_any_zoom_.count(any_zoom) != 0;
    job.args.ahead = job.optional && g_stamps_ahead_on.load();
    job.key = key;
    job.any_zoom = any_zoom;
    job.anywhere = anywhere;
    job.movable = movable;
    job.origin = movable ? drawing.points[0].pos : float2();
    jobs_.push_back(std::move(job));
    if (!coverage_pass_) {
      drawn_[layer.id] = {key, transform, any_zoom};
    }
    return;
  }
  if (interactive_ && !final_render_ && (made_ms_ > budget_ms || zooming_ || deferred_.count(key))) {
    if (auto other = tessellated_any_zoom_.find(any_zoom); other != tessellated_any_zoom_.end()) {
      if (auto it = tessellated_.find(other->second); it != tessellated_.end()) {
        complete_ = false;
        waiting_only_ = waiting_only_ && stamps_waiting_.count(key) != 0;
        it->second.used = render_serial_;
        if (!coverage_pass_) {
          note_drawn(layer.id, other->second, transform);
        }
        draw_steps(it->second.steps, transform, opacity, other->second);
        return;
      }
    }
  }
  const auto making = std::chrono::steady_clock::now();
  if (brushed && cutter.empty() && !coverage_pass_) {
    g_brushed_made_alone++;
  }
  std::vector<PaintStep> steps = make_steps({&doc, &layer, &drawing, transform, pixel, cutter,
                                             &shapes_kept_[hash_float(kept, pixel)], coverage_pass_, mask_pass_,
                                             banded});
  made_ms_ += std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - making).count();
  shapes_kept_[hash_float(kept, pixel)].used = render_serial_;
  /* Made here, kept in tessellated_ (the steps keep their place in memory as the vector moves there). */
  if (!coverage_pass_) {
    note_drawn(layer.id, key, transform);
  }
  draw_steps(steps, transform, opacity, key);
  tessellated_[key] = {std::move(steps), render_serial_};
  tessellated_any_zoom_[any_zoom] = key;
  if (tessellated_any_zoom_.size() > 4 * tessellated_.size() + 256) {
    tessellated_any_zoom_.clear();
  }
  if (movable) {
    tessellated_anywhere_[anywhere] = {key, drawing.points[0].pos};
    if (tessellated_anywhere_.size() > 4 * tessellated_.size() + 256) {
      tessellated_anywhere_.clear();
    }
  }
}

/* A batched vertex: a tessellated one and its step's slot in the chunk. */

void SceneRenderer::draw_stencil_fill(PaintStep &step, const Transform2D &step_to_clip, float opacity,
                                      unsigned required)
{
  flush_batch();
  if (!step.mesh) {
    step.mesh = device_->make_mesh(gpu::Layout::Color, step.vertices.data(), step.vertices.size() * sizeof(Vertex),
                                   step.fan_indices.data(), step.fan_indices.size());
  }
  const int cover = int(step.vertices.size()) - 6;
  /* Masks worked out since the target was cleared leave their scratch where the count goes: cleared under the cover
   * (all a fill can reach), not the whole image, which at 16 samples costs more than most fills. */
  if (bound_->fan_dirty) {
    gpu::Draw clear;
    clear.state.write_color = false;
    clear.state.stencil = {true,
                           gpu::Compare::Always,
                           0,
                           0,
                           gpu::StencilOp::Zero,
                           gpu::StencilOp::Zero,
                           stencil_bits(WINDING_BITS)};
    clear.mesh = step.mesh;
    clear.first = cover;
    clear.count = 6;
    clear.to_clip = step_to_clip;
    device_->draw(clear);
  }
  /* The winding counted where the masks show the fill (elsewhere it stays 0, so the cover needn't test them too). */
  gpu::Draw fan;
  fan.state = color_state(required, depth_required_);
  fan.state.write_color = false;
  fan.state.stencil.write_mask = stencil_bits(WINDING_BITS);
  fan.state.stencil.winding = true;
  fan.mesh = step.mesh;
  fan.indexed = true;
  fan.count = int(step.fan_indices.size());
  fan.to_clip = step_to_clip;
  device_->draw(fan);
  /* The colour where the count isn't 0 (or is odd), each sample once; the count cleared again all over the cover. */
  gpu::Draw draw;
  draw.state.stencil = {true,
                        gpu::Compare::NotEqual,
                        0,
                        stencil_bits(step.even_odd ? WINDING_ODD : WINDING_BITS),
                        gpu::StencilOp::Zero,
                        gpu::StencilOp::Zero,
                        stencil_bits(WINDING_BITS)};
  draw.mesh = step.mesh;
  draw.first = cover;
  draw.count = 6;
  draw.to_clip = step_to_clip;
  draw.opacity = opacity;
  device_->draw(draw);
}

void SceneRenderer::flush_batch()
{
  if (batch_.empty()) {
    return;
  }
  constexpr size_t SLOTS = 32;
  std::vector<gpu::BatchVertex> vertices;
  float slots[SLOTS * 8];
  for (size_t i = 0; i < batch_.size();) {
    const unsigned required = batch_[i].required, depth = batch_[i].depth;
    size_t j = i;
    uint64_t chunk_key = 1469598103934665603ull;
    while (j < batch_.size() && j - i < SLOTS && batch_[j].required == required && batch_[j].depth == depth) {
      chunk_key = (chunk_key ^ batch_[j].id) * 1099511628211ull;
      j++;
    }
    Chunk &chunk = chunks_[chunk_key];
    chunk.used = render_serial_;
    if (!chunk.mesh) {
      vertices.clear();
      for (size_t k = i; k < j; k++) {
        for (const Vertex &v : batch_[k].step->vertices) {
          vertices.push_back({v.x, v.y, v.rgba, v.ox, v.oy, v.w, uint16_t(k - i)});
        }
      }
      chunk.mesh = device_->make_mesh(gpu::Layout::Batch, vertices.data(), vertices.size() * sizeof(gpu::BatchVertex));
      chunk.vertices = int(vertices.size());
    }
    for (size_t k = i; k < j; k++) {
      const Batched &b = batch_[k];
      float *slot = slots + (k - i) * 8;
      slot[0] = b.to_clip.a;
      slot[1] = b.to_clip.b;
      slot[2] = b.to_clip.c;
      slot[3] = b.to_clip.d;
      slot[4] = b.to_clip.tx;
      slot[5] = b.to_clip.ty;
      slot[6] = b.opacity;
      slot[7] = 0.0f;
    }
    gpu::Draw draw;
    draw.state = color_state(required, depth);
    draw.state.program = gpu::Program::Batch;
    draw.mesh = chunk.mesh;
    draw.count = chunk.vertices;
    draw.slots = slots;
    draw.slot_count = int(j - i);
    device_->draw(draw);
    i = j;
  }
  batch_.clear();
}

Transform2D SceneRenderer::to_clip(const Transform2D &transform) const
{
  return Transform2D::translate({-1.0f, -1.0f}) * Transform2D::scaling({2.0f / float(width_), 2.0f / float(height_)}) *
         document_to_pixels_ * transform;
}

gpu::Texture SceneRenderer::brush_texture(const BrushImage &image)
{
  if (auto it = brush_textures_.find(image.id); it != brush_textures_.end()) {
    return it->second;
  }
  const gpu::Texture texture = device_->make_texture();
  device_->upload_texture(texture, image.width, image.height, image.rgba.data());
  brush_textures_[image.id] = texture;
  return texture;
}

gpu::Texture SceneRenderer::grain_texture(const BrushImage &image, int level)
{
  if (auto it = grain_textures_.find({image.id, level}); it != grain_textures_.end()) {
    return it->second;
  }
  /* A Traced line's paper (level 0 and up): the halving its painter reads (traced_paper_level), nearest, as the
   * painter reads it (grain_t in raster_traced.cc); other lines' mipmapped. */
  const gpu::Texture texture = device_->make_texture(true, level >= 0);
  if (level >= 0) {
    int w = 0, h = 0;
    const std::vector<uint8_t> rgba = traced_paper_level_rgba(image, level, w, h);
    device_->upload_texture(texture, w, h, rgba.data());
  }
  else {
    device_->upload_texture(texture, image.width, image.height, image.rgba.data());
  }
  grain_textures_[{image.id, level}] = texture;
  return texture;
}

float SceneRenderer::grain_mean(const BrushImage &image)
{
  if (auto it = grain_means_.find(image.id); it != grain_means_.end()) {
    return it->second;
  }
  return grain_means_[image.id] = brush_grain_mean(image.rgba);
}

void SceneRenderer::free_step(PaintStep &step)
{
  device_->free_mesh(step.mesh);
  for (gpu::Mesh &mesh : step.dab_meshes) {
    device_->free_mesh(mesh);
  }
  step.dab_meshes.clear();
}

void SceneRenderer::draw_dabs(const BrushDabs &dabs, const std::vector<BrushImage> &images, int own_colors,
                              bool merged, const Transform2D &transform, float opacity, std::vector<gpu::Mesh> *meshes,
                              const BrushSettings *settings, bool traced)
{
  OANIM_PROFILE("draw_dabs");
  flush_batch();
  const Target *outer = bound_;
  Target *own = nullptr;
  /* Laid on (below, from an image of its own) under the masks it would be drawn under: a line's, which a Lines-only
   * mask with Sliced ends cuts, not the fills' (which leave that mask out). */
  const Paint laid_as = paint_as_;
  gpu::Draw draw;
  draw.state = paint_;
  /* A mask's coverage goes by the stamps alone. */
  gpu::Texture grain;
  if (settings && settings->grain && !coverage_pass_) {
    if (const BrushImage *picture = grain_image(settings->grain_name)) {
      grain = grain_texture(*picture, traced ? std::max(dabs.grain_level, 0) : -1);
      draw.grain_contrast = settings->grain_contrast;
      draw.grain_invert = settings->grain_invert;
      draw.grain_mode = brush_grain_mode_drawn(*settings);
      draw.grain_brightness = settings->grain_brightness;
      draw.grain_levels = traced;
      draw.grain_snap = traced ? dabs.grain_snap : 0;
      std::copy(std::begin(dabs.grain_cell), std::end(dabs.grain_cell), std::begin(draw.grain_cell));
      draw.grain_emphasize = settings->grain_emphasize;
      if (draw.grain_emphasize) {
        const float mean = grain_mean(*picture);
        draw.grain_mean = settings->grain_invert ? 1.0f - mean : mean;
      }
    }
  }
  /* A Fixed grain lies on the paper: the line is built up first, its dabs adding up as they overlap, and the grain
   * printed through the whole of it once. Printed through each dab instead, the dabs overlapping at a tight spacing
   * would fill its hollows in, one after another, until none showed. (A Rolling grain goes with each dab.) */
  const bool grain_once = grain && !settings->grain_each_stamp &&
                          settings->grain_place == int(BrushGrainPlace::Canvas) &&
                          (traced || !settings->grain_rolling) && outer;
  /* A blend mode (in a layer drawn into an image of its own): the line built up in an image of its own, then laid on
   * the layer's pixels by it. */
  const int line_blend = settings && blend_image_ && outer && !coverage_pass_
                             ? std::clamp(settings->blend, 0, BRUSH_BLEND_COUNT - 1)
                             : int(BrushBlend::Normal);
  draw.grain = grain_once ? gpu::Texture() : grain;
  /* Rendering: a glaze other than Light builds the stamps up without the line's opacity, laid on after with the
   * grain. (A mask's coverage goes by the stamps as they are.) */
  const BrushRendering rendering = settings && !coverage_pass_ ? brush_rendering(*settings)
                                                                : BrushRendering::UniformBlending;
  /* A Traced line always builds up on its own (each stamp taking it toward its cap by its amount, or with Light Glaze
   * to the stronger of the two), its stamps' flow already in their strength. */
  const bool glaze = outer && (traced ? !merged && !coverage_pass_
                                      : rendering == BrushRendering::UniformGlaze ||
                                            rendering == BrushRendering::IntenseGlaze ||
                                            rendering == BrushRendering::HeavyGlaze);
  draw.flow = settings && !coverage_pass_ && !traced ? settings->flow : 1.0f;
  draw.build = traced                                                                                 ? 1.0f
               : rendering == BrushRendering::IntenseGlaze || rendering == BrushRendering::IntenseBlending ? 2.0f
               : rendering == BrushRendering::HeavyGlaze                                             ? 4.0f
                                                                                                     : 1.0f;
  draw.glaze = glaze;
  /* A Traced line's stamps sample their tip as its engine does. */
  draw.traced_tip = traced && settings;
  draw.tip_round = settings && traced_tip_round(settings->name);
  draw.tip_inside = draw.tip_round && brush_edge_inside(*settings, false);
  draw.tip_aa = settings ? std::clamp(settings->anti_alias, 0.0f, BRUSH_EDGE_MOST) : 1.0f;
  draw.tip_emphasised = settings && draw.traced_tip && draw.grain ? brush_emphasised_tip(*settings) : 0.0f;
  draw.tip_smooth = draw.traced_tip && !draw.tip_round && tip_full_;
  draw.tip_finer = draw.traced_tip ? tip_finer_ : 1.0f;
  if (draw.traced_tip) {
    const Transform2D to_pixels = document_to_pixels_ * transform;
    draw.tip_pixel = std::max(std::sqrt(std::abs(to_pixels.a * to_pixels.d - to_pixels.b * to_pixels.c)) *
                                  std::max(dabs.traced_pixel, 1e-9f),
                              1e-4f);
  }
  /* Merged alpha (a Light Glaze), another glaze, or a grain printed once: the dabs go into an image of their own
   * (merged: keeping the strongest one where they overlap), which is then laid over the layer. (Mask coverage needs
   * no merging.) */
  const PixelRect scissor_was = scissor_now_;
  /* A Traced line painted in an image of its engine's pixels (`fine` of them a screen pixel, from screen place
   * `fine_from`), then laid on the screen's box `fine_box`, shrunk or enlarged. */
  bool resized = false;
  float fine = 1.0f;
  float2 fine_from(0.0f, 0.0f);
  PixelRect fine_box;
  int fine_w = 0, fine_h = 0;
  PixelRect box;
  if ((merged || glaze || grain_once || line_blend != int(BrushBlend::Normal)) && !coverage_pass_ && outer) {
    /* Only the line's own pixels: an image cleared, resolved and laid over the layer whole for every line costs
     * more than drawing it. */
    float2 lo(1e30f, 1e30f), hi(-1e30f, -1e30f);
    for (const std::vector<BrushVertex> &list : dabs.per_image) {
      for (const BrushVertex &v : list) {
        lo = float2(std::min(lo.x, v.x), std::min(lo.y, v.y));
        hi = float2(std::max(hi.x, v.x), std::max(hi.y, v.y));
      }
    }
    if (lo.x > hi.x) {
      return;
    }
    const Transform2D m = document_to_pixels_ * transform;
    float2 plo(1e30f, 1e30f), phi(-1e30f, -1e30f);
    for (const float2 c : {lo, hi, float2(lo.x, hi.y), float2(hi.x, lo.y)}) {
      const float2 p = m.apply(c);
      plo = float2(std::min(plo.x, p.x), std::min(plo.y, p.y));
      phi = float2(std::max(phi.x, p.x), std::max(phi.y, p.y));
    }
    box.whole = false;
    constexpr int PAD = 2;
    box.x0 = std::clamp(int(std::floor(plo.x)) - PAD, 0, width_);
    box.y0 = std::clamp(int(std::floor(plo.y)) - PAD, 0, height_);
    box.x1 = std::clamp(int(std::ceil(phi.x)) + PAD, 0, width_);
    box.y1 = std::clamp(int(std::ceil(phi.y)) + PAD, 0, height_);
    /* The box a whole render has (the scissor asked for, not a partial render's limit): whether the line is painted in
     * an image of its engine's pixels goes by it, so a partial render draws it as the whole render did. (Its box cut to
     * the part redrawn fit an image a whole one's didn't: zoomed out, a line under an edit came out painted finely there
     * and faintly around it.) */
    PixelRect whole_box = box;
    if (!scissor_asked_.whole) {
      whole_box.x0 = std::max(whole_box.x0, scissor_asked_.x0);
      whole_box.y0 = std::max(whole_box.y0, scissor_asked_.y0);
      whole_box.x1 = std::max(std::min(whole_box.x1, scissor_asked_.x1), whole_box.x0);
      whole_box.y1 = std::max(std::min(whole_box.y1, scissor_asked_.y1), whole_box.y0);
    }
    if (!scissor_was.whole) {
      box.x0 = std::max(box.x0, scissor_was.x0);
      box.y0 = std::max(box.y0, scissor_was.y0);
      box.x1 = std::min(box.x1, scissor_was.x1);
      box.y1 = std::min(box.y1, scissor_was.y1);
    }
    if (box.x0 >= box.x1 || box.y0 >= box.y1) {
      return;
    }
    /* A glaze in half floats: its stamps each take the line a little further, by steps a byte would round away. A
     * Traced line's at one sample a pixel: its engine lays each stamp's edge itself, by its Anti-aliasing, pixel by
     * pixel; sampled finer, a hard-edged stamp's (none) came out smoothed, and every overlap's pattern with it. */
    /* A Traced line seen smaller than its engine's pixels (zoomed out): painted at them, in an image `fine` times the
     * screen's, then shrunk onto the screen by averaging, as a painted picture is shown zoomed out. Its stamps, under
     * a screen pixel, laid straight on the screen mostly missed the pixels' middles: the line came out faint and
     * broken. (At most 32 times, in an image up to 4096 pixels a side.) The image's pixels lie on the engine's, from
     * the layer's origin, so the grain stays put as the line is panned or grows. */
    if (const float f = traced && draw.traced_tip ? traced_line_image_scale(draw.tip_pixel) : 0.0f;
        f > 0.0f)
    {
      const float2 lattice = (document_to_pixels_ * transform).apply(float2(0.0f, 0.0f));
      const auto from_of = [&](const PixelRect &b) {
        return float2(lattice.x + std::floor((float(b.x0) - lattice.x) * f) / f,
                      lattice.y + std::floor((float(b.y0) - lattice.y) * f) / f);
      };
      const float2 from = from_of(box), whole_from = from_of(whole_box);
      const int w = int(std::ceil((float(box.x1) - from.x) * f)), h = int(std::ceil((float(box.y1) - from.y) * f));
      const int whole_w = int(std::ceil((float(whole_box.x1) - whole_from.x) * f)),
                whole_h = int(std::ceil((float(whole_box.y1) - whole_from.y) * f));
      if (w >= 1 && h >= 1 && whole_w <= 4096 && whole_h <= 4096) {
        resized = true;
        fine = f;
        fine_from = from;
        fine_box = box;
        fine_w = w;
        fine_h = h;
      }
    }
    /* A grain printed once through a Fitted line: its stamps built up in half floats too, so the many faint ones of a
     * pencil add up the same whichever order its tip images' come in (a line being drawn lays its settled ones
     * first; in bytes each step's rounding went its own way, and the line shown while drawn came out a few levels off
     * the line it ends as). */
    /* A blended line's too: LineBlend reads its straight colour back from it (premultiplied in bytes, a faint pixel's
     * colour came back a level or two off, and the modes that divide, Vivid Light's dodge, made several of that). */
    const bool float_own = glaze || (grain_once && !traced) || line_blend != int(BrushBlend::Normal);
    /* Only as big as the line's box (a canvas-sized one each was most of a render's images, zoomed out). */
    own = resized ? acquire_sized_target(fine_w, fine_h, glaze || line_blend != int(BrushBlend::Normal))
                  : acquire_placed_target(box, float_own, traced);
    g_placed_lines += own->placed ? 1 : 0;
    bind_target(own);
    if (resized) {
      PixelRect inner;
      inner.whole = false;
      inner.x1 = fine_w;
      inner.y1 = fine_h;
      scissor(inner);
    }
    else {
      scissor(box);
    }
    clear(Color{0, 0, 0, 0});
    /* Cleared only in the box: outside it the stencil may hold what the image was last used for. */
    own->fan_dirty = true;
    draw.state = gpu::DrawState();
    draw.state.stencil.test = false;
    draw.state.blend = merged ? gpu::Blend::Max : glaze ? gpu::Blend::Glaze : gpu::Blend::Over;
  }
  draw.state.program = gpu::Program::Brush;
  draw.to_clip = to_clip(transform);
  /* The screen's pixels from `fine_from`, `fine` of the image's each, on `image`'s (by its size, which may be bigger
   * than was asked for: acquire_sized_target). */
  const auto fine_clip = [&](const Target *image) {
    return Transform2D::translate({-1.0f, -1.0f}) *
           Transform2D::scaling({2.0f / float(image->width), 2.0f / float(image->height)}) *
           Transform2D::scaling({fine, fine}) * Transform2D::translate({-fine_from.x, -fine_from.y}) *
           document_to_pixels_ * transform;
  };
  if (resized) {
    draw.to_clip = fine_clip(own);
    draw.tip_pixel *= fine;
  }
  draw.opacity = own ? 1.0f : opacity;
  draw.own_colors = own_colors;
  /* (Out of the line's own opacity, which its stamps hold: a see-through line masks as a solid one does, as a see-through
   * fill or layer. Taken as it is, one under half its opacity masked nothing. A plain line out of its points' opacity too,
   * each stamp's own; a brush's stamps, which may be made faint by the pen, mask where they are half as strong as the
   * line.) */
  draw.alpha_test = !coverage_pass_                              ? 0.0f :
                    settings && brush_round_plain(*settings) ? -coverage_alpha_ :
                                                               coverage_alpha_ * std::clamp(line_cap_, 0.0f, 1.0f);
  if (meshes) {
    meshes->resize(dabs.per_image.size());
  }
  /* A Traced line's glaze never takes a pixel down: a stamp is laid only where the line is fainter than its cap (a
   * fainter stamp over a stronger one, as where an end fades out, leaves it be). The blend takes every stamp toward its
   * cap either way, so a stamp whose cap is under an earlier one's it overlaps is laid on its own, reading the line
   * so far (Draw::glaze_exact). Not in Solid (set_glaze_plain): all by the blend. */
  const bool exact_glaze = traced && glaze && own && !merged && !glaze_plain_;
  /* Where the GPU can, all of them in one draw, each pixel read and written in the stamps' order (Program::BrushOrdered):
   * the same line, without reading the line back for each stamp laid on its own (a brush whose stamps' strengths vary,
   * as by Opacity Jitter, has most of them so: hundreds of copies a redraw). */
  const bool ordered_glaze = exact_glaze && own->float_color && device_->caps().glaze_ordered && g_glaze_ordered;
  if (exact_glaze && device_->caps().glaze_ordered) {
    g_glaze_ordered_found = true;
  }
  /* Each picture's stamps `from` to `to` of its list (all of them by default) drawn into `into` (the line's own image
   * by default; the kept image of a line being drawn, LiveKept, drawn through `draw.to_clip` as set for it). */
  const auto draw_all = [&](bool first, const BrushDabs &which, Target *into = nullptr, size_t from = 0,
                            size_t to = SIZE_MAX) {
    if (!into) {
      into = own;
    }
    for (size_t i = 0; i < which.per_image.size() && i < images.size(); i++) {
      const std::vector<BrushVertex> &list = which.per_image[i];
      const size_t end = std::min(to, list.size() / 6);
      if (from >= end) {
        continue;
      }
      draw.texture = brush_texture(images[i]);
      draw.tip_halvings = std::max(BRUSH_PICTURE_HALVINGS - images[i].halved, 0);
      /* (Which are laid alone goes by the stamps before them: the whole list's.) */
      const std::vector<uint8_t> exact = first && exact_glaze ? glaze_stamps_alone(list) : std::vector<uint8_t>();
      if (!exact.empty()) {
        const size_t n = end;
        if (ordered_glaze) {
          /* Those laid alone marked by their strength's sign, then all at once onto the line's image, the line so far
           * copied there first and back after. Marked in the list itself and put back once the draw has taken its
           * copy (a copy of the list was 17 MB a frame of a moving 48,000-stamp line). */
          std::vector<BrushVertex> &marked = const_cast<std::vector<BrushVertex> &>(list);
          const auto mark = [&](bool on) {
            for (size_t k = from; k < n; k++) {
              if (exact[k]) {
                for (size_t c = k * 6; c < k * 6 + 6; c++) {
                  marked[c].strength = on ? std::copysign(marked[c].strength, -1.0f) : std::abs(marked[c].strength);
                }
              }
            }
          };
          int box[4];
          stamps_box(into, list.data() + from * 6, (n - from) * 6, draw.to_clip, box);
          Target *so_far = line_copy(into);
          copy_line(into, so_far, box);
          bind_target(into);
          gpu::Draw ordered = draw;
          ordered.state.program = gpu::Program::BrushOrdered;
          ordered.state.write_color = false;
          ordered.line = device_->resolved_texture(so_far->target);
          ordered.mesh = gpu::Mesh();
          ordered.stream = marked.data() + from * 6;
          ordered.stream_bytes = (n - from) * 6 * sizeof(BrushVertex);
          ordered.stream_layout = gpu::Layout::Brush;
          ordered.count = int((n - from) * 6);
          mark(true);
          device_->draw(ordered);
          mark(false);
          copy_line(so_far, into, box);
          release_target(so_far);
          bind_target(into);
          continue;
        }
        const auto lay = [&](gpu::Draw &d, size_t from, size_t to) {
          d.mesh = gpu::Mesh();
          d.stream = list.data() + from * 6;
          d.stream_bytes = (to - from) * 6 * sizeof(BrushVertex);
          d.stream_layout = gpu::Layout::Brush;
          d.count = int((to - from) * 6);
          device_->draw(d);
        };
        Target *so_far = nullptr;
        for (size_t k = from; k < n;) {
          size_t e = k;
          while (e < n && !exact[e]) {
            e++;
          }
          if (e > k) {
            lay(draw, k, e);
          }
          if (e < n) {
            /* Only where it lands: it reads just its own pixels of the line (the whole box's copy for each such stamp
             * took most of a render with many fading ends, 0.1 to 0.8 s). */
            if (!so_far) {
              so_far = line_copy(into);
            }
            int box[4];
            stamps_box(into, list.data() + e * 6, 6, draw.to_clip, box);
            copy_line(into, so_far, box);
            bind_target(into);
            gpu::Draw alone = draw;
            alone.state.blend = gpu::Blend::Replace;
            alone.glaze_exact = true;
            alone.line = device_->resolved_texture(so_far->target);
            lay(alone, e, e + 1);
            e++;
          }
          k = e;
        }
        if (so_far) {
          release_target(so_far);
        }
        continue;
      }
      if (meshes) {
        if (!(*meshes)[i]) {
          OANIM_PROFILE("dab_mesh_make");
          (*meshes)[i] = device_->make_mesh(gpu::Layout::Brush, list.data(), list.size() * sizeof(BrushVertex));
        }
        draw.mesh = (*meshes)[i];
      }
      else {
        draw.stream = list.data() + from * 6;
        draw.stream_bytes = (end - from) * 6 * sizeof(BrushVertex);
        draw.stream_layout = gpu::Layout::Brush;
      }
      draw.count = int(meshes ? list.size() : (end - from) * 6);
      device_->draw(draw);
    }
  };
  /* A line being drawn: its settled stamps from the image kept for them, only the rest drawn (LiveKept). */
  if (!live_kept_draw(dabs, settings, own, draw, resized, fine, fine_from, box, merged, glaze, grain_once, own_colors,
                      traced, transform,
                      [&](Target *into, size_t from, size_t to) { draw_all(true, dabs, into, from, to); }))
  {
    draw_all(true, dabs);
  }
  if (own && grain_once) {
    /* The grain through the line: every dab's square again, each pixel once (the first square over it marks it in
     * the stencil). The squares cover every pixel the line does. In Multiply, what is there is multiplied by how much
     * the grain lets through (by that dab's depth); in another mode the line drawn so far is read back and laid down
     * again through the grain, into an image of its own. */
    draw.state.stencil = gpu::StencilState();
    draw.state.stencil.compare = gpu::Compare::NotEqual;
    draw.state.stencil.ref = draw.state.stencil.read_mask = draw.state.stencil.write_mask = 1;
    draw.state.stencil.pass = gpu::StencilOp::Replace;
    draw.grain = grain;
    if (draw.grain_mode == int(BrushGrainMode::Multiply)) {
      draw.state.blend = gpu::Blend::Multiply;
      draw.multiply = true;
      draw_all(false, dabs);
    }
    else {
      resolve(own);
      Target *through = resized ? acquire_sized_target(fine_w, fine_h, own->float_color)
                                    : acquire_placed_target(box, own->float_color, own->single);
      g_placed_lines += through->placed ? 1 : 0;
      bind_target(through);
      scissor(scissor_now_);
      clear(Color{0, 0, 0, 0});
      through->fan_dirty = true;
      draw.state.blend = gpu::Blend::Over;
      draw.line = device_->resolved_texture(own->target);
      if (resized) {
        /* (Another spare, of a size of its own: placed by the line's, the line fell outside it, all or part.) */
        draw.to_clip = fine_clip(through);
      }
      draw_all(false, dabs);
      draw.line = gpu::Texture();
      release_target(own);
      own = through;
    }
  }
  if (own) {
    resolve(own);
    if (resized) {
      /* Onto an image the screen's size, each pixel the average of the image's under it (by how much of each: zoomed
       * in, one, but where its edge crosses the pixel). */
      Target *shown = acquire_placed_target(fine_box, own->float_color, true);
      g_placed_lines += shown->placed ? 1 : 0;
      bind_target(shown);
      scissor(fine_box);
      clear(Color{0, 0, 0, 0});
      shown->fan_dirty = true;
      gpu::Draw shrink;
      shrink.state.program = gpu::Program::Media;
      shrink.state.stencil.test = false;
      shrink.state.blend = gpu::Blend::Over;
      shrink.to_clip = Transform2D::translate({-1.0f, -1.0f}) *
                       Transform2D::scaling({2.0f / float(width_), 2.0f / float(height_)});
      shrink.texture = device_->resolved_texture(own->target);
      shrink.shrink[0] = shrink.shrink[1] = fine;
      const float x0 = float(fine_box.x0), y0 = float(fine_box.y0), x1 = float(fine_box.x1),
                  y1 = float(fine_box.y1);
      const float u0 = (x0 - fine_from.x) * fine / float(own->width), v0 = (y0 - fine_from.y) * fine / float(own->height);
      const float u1 = (x1 - fine_from.x) * fine / float(own->width), v1 = (y1 - fine_from.y) * fine / float(own->height);
      const BrushVertex v[6] = {{x0, y0, u0, v0, 1, 1, 1, 1}, {x1, y0, u1, v0, 1, 1, 1, 1},
                                {x1, y1, u1, v1, 1, 1, 1, 1}, {x0, y0, u0, v0, 1, 1, 1, 1},
                                {x1, y1, u1, v1, 1, 1, 1, 1}, {x0, y1, u0, v1, 1, 1, 1, 1}};
      shrink.stream = v;
      shrink.stream_bytes = sizeof(v);
      shrink.stream_layout = gpu::Layout::Brush;
      shrink.count = 6;
      device_->draw(shrink);
      release_target(own);
      own = shown;
      resolve(own);
    }
    bind_target(outer);
    /* Laid within the line's box: its image may be only that big (acquire_placed_target). */
    within(resized ? fine_box : box, [&] {
      use_color_stencil(laid_as);
      if (line_blend != int(BrushBlend::Normal)) {
        lay_blended(own, outer, line_blend, opacity);
      }
      else {
        composite(own, opacity, traced && settings && settings->edge_inside);
      }
    });
    release_target(own);
    scissor(scissor_was);
  }
}

static std::atomic<bool> g_live_kept{true}, g_live_kept_whole{false};
static LiveKeptStats g_live_kept_stats;

void live_kept_set(bool on, bool whole)
{
  g_live_kept = on;
  g_live_kept_whole = whole;
}

LiveKeptStats live_kept_stats()
{
  return g_live_kept_stats;
}

void live_kept_stats_clear()
{
  g_live_kept_stats = LiveKeptStats();
}

bool SceneRenderer::live_kept_draw(const BrushDabs &dabs, const BrushSettings *settings, Target *&own,
                                   gpu::Draw &draw, bool resized, float fine, float2 &fine_from, const PixelRect &box,
                                   bool merged, bool glaze, bool grain_once, int own_colors, bool traced,
                                   const Transform2D &transform,
                                   const std::function<void(Target *, size_t, size_t)> &draw_range)
{
  LiveKept &k = live_kept_;
  if (k.serial == render_serial_ && render_serial_ != 0) {
    return false;
  }
  k.serial = render_serial_;
  /* One picture's stamps (the order two pictures' are drawn in, each list after the other, would change), in an image
   * of one sample a pixel (copied as it is); zoomed out, not with a grain printed through it after (its image sized
   * by the line's own). */
  if (!g_live_kept || !stream_stamps_ || !own || !settings || coverage_pass_ || dabs.per_image.size() != 1 ||
      !(resized || own->single || target_samples_ <= 1) || (resized && grain_once) || !live_shared_ ||
      &live_shared_->dabs != &dabs)
  {
    if (k.image || k.last) {
      live_kept_free();
    }
    return false;
  }
  const std::vector<BrushVertex> &list = dabs.per_image[0];
  const size_t n = list.size() / 6;
  const Transform2D to_pixels = document_to_pixels_ * transform;
  const bool same_kind = k.image && k.sized == resized && k.fine == fine && k.canvas_w == width_ &&
                         k.canvas_h == height_ && k.to_pixels == to_pixels && k.settings == *settings &&
                         k.own_colors == own_colors && k.merged == merged && k.glaze == glaze && k.traced == traced &&
                         k.float_color == own->float_color && k.tip_full == tip_full_ && k.tip_finer == tip_finer_ &&
                         k.glaze_plain == glaze_plain_;
  /* The stamps the same as the frame before, from the first (compared in runs, then one at a time). */
  const std::vector<BrushVertex> none;
  const std::vector<BrushVertex> &last_list = k.last ? k.last->dabs.per_image[0] : none;
  const size_t last_n = last_list.size() / 6;
  size_t common = 0;
  {
    const size_t most = std::min(n, last_n);
    constexpr size_t RUN = 64;
    const size_t stamp_bytes = 6 * sizeof(BrushVertex);
    while (common + RUN <= most &&
           std::memcmp(list.data() + common * 6, last_list.data() + common * 6, RUN * stamp_bytes) == 0)
    {
      common += RUN;
    }
    while (common < most && std::memcmp(list.data() + common * 6, last_list.data() + common * 6, stamp_bytes) == 0) {
      common++;
    }
  }
  /* One in the kept image changed, or what they are drawn with: begun again. */
  if (!same_kind || common < k.count) {
    k.count = 0;
  }
  /* How many at the end change as it grows (none the same: another line), slowly let go of as fewer do. */
  if (common == 0) {
    k.tail = 0;
  }
  else if (common < n || n != last_n) {
    k.tail = std::max(n - common, k.tail > 0 ? k.tail - 1 : 0);
  }
  /* (Held, not copied: a long line's stamps are megabytes.) */
  k.last = live_shared_;
  /* Those to keep: the same as the frame before and twice the changing end back from the last (a pause, every stamp
   * the same, keeps no more than that: the end moves on when the pen does). */
  size_t settle = common > 0 && n > 2 * k.tail ? std::min(common, n - 2 * k.tail) : 0;
  settle = std::max(settle, k.count);
  if (g_live_kept_whole) {
    k.count = settle = 0;
  }
  else if (settle == 0) {
    return false;
  }
  /* Where the kept image lies: the line's box with room to grow (canvas pixels); zoomed out, in an image `fine` times
   * the screen's from a place on the engine's pixels, as the line's own (draw_dabs). */
  const auto contains = [](const PixelRect &outer, const PixelRect &inner) {
    return inner.x0 >= outer.x0 && inner.y0 >= outer.y0 && inner.x1 <= outer.x1 && inner.y1 <= outer.y1;
  };
  const float2 lattice = to_pixels.apply(float2(0.0f, 0.0f));
  if (!same_kind || !contains(k.box, box)) {
    /* Room to grow by half as much again each way (at least 256 pixels), so a line across the view outgrows it a few
     * times at most: each time begun again in the new one, which is placed elsewhere (what it had, copied over, came
     * out a hair off what drawing there gives, the GPU rounding the stamps' edges by where an image lies). */
    const int grow = std::max({256, (box.x1 - box.x0) / 2, (box.y1 - box.y0) / 2});
    PixelRect room;
    room.whole = false;
    room.x0 = std::max(box.x0 - grow, 0);
    room.y0 = std::max(box.y0 - grow, 0);
    room.x1 = std::min(box.x1 + grow, width_);
    room.y1 = std::min(box.y1 + grow, height_);
    float2 from(lattice.x + std::floor((float(room.x0) - lattice.x) * fine) / fine,
                lattice.y + std::floor((float(room.y0) - lattice.y) * fine) / fine);
    int w = room.x1 - room.x0, h = room.y1 - room.y0;
    if (resized) {
      w = int(std::ceil((float(room.x1) - from.x) * fine));
      h = int(std::ceil((float(room.y1) - from.y) * fine));
      /* (Up to 4096 pixels a side, as the line's own: draw_dabs.) */
      if (w > 4096 || h > 4096) {
        const int fit_w = int(std::ceil((float(box.x1 - box.x0) + 2.0f) * fine)),
                  fit_h = int(std::ceil((float(box.y1 - box.y0) + 2.0f) * fine));
        if (fit_w > 4096 || fit_h > 4096) {
          live_kept_free();
          return false;
        }
        /* As much room as still fits (the box alone, with none, was outgrown by the next stamp: the line begun again
         * every frame from there on, a long one zoomed out drawn whole at its end). */
        const auto fit = [&](int room_grow_x, int room_grow_y) {
          room.x0 = std::max(box.x0 - room_grow_x, 0);
          room.y0 = std::max(box.y0 - room_grow_y, 0);
          room.x1 = std::min(box.x1 + room_grow_x, width_);
          room.y1 = std::min(box.y1 + room_grow_y, height_);
          from = float2(lattice.x + std::floor((float(room.x0) - lattice.x) * fine) / fine,
                        lattice.y + std::floor((float(room.y0) - lattice.y) * fine) / fine);
          w = int(std::ceil((float(room.x1) - from.x) * fine));
          h = int(std::ceil((float(room.y1) - from.y) * fine));
        };
        const float most = 4096.0f / fine - 2.0f;
        fit(std::clamp(int((most - float(box.x1 - box.x0)) * 0.5f), 0, grow),
            std::clamp(int((most - float(box.y1 - box.y0)) * 0.5f), 0, grow));
        if (w > 4096 || h > 4096) {
          fit(0, 0);
        }
      }
    }
    flush_batch();
    /* The kept image and the one the line is drawn in each frame: made alike, placed alike, so a stamp lands on the
     * same pixels in both (placed elsewhere, the GPU rounds its edges a hair differently). */
    const auto make = [&] {
      Target *made = new Target;
      gpu::TargetDesc desc;
      desc.width = std::max(w, 1);
      desc.height = std::max(h, 1);
      desc.samples = 1;
      desc.direct = true;
      desc.float_color = own->float_color;
      made->target = device_->make_target(desc);
      made->in_use = true;
      made->float_color = own->float_color;
      made->single = true;
      if (resized) {
        made->width = desc.width;
        made->height = desc.height;
      }
      else {
        device_->target_place(made->target, room.x0, room.y0, width_, height_);
        made->placed = true;
        made->region = room;
      }
      bind_target(made);
      PixelRect all = room;
      if (resized) {
        all.x0 = all.y0 = 0;
        all.x1 = desc.width;
        all.y1 = desc.height;
      }
      scissor(all);
      clear(Color{0, 0, 0, 0});
      made->fan_dirty = true;
      return made;
    };
    Target *image = make(), *work = make();
    g_live_kept_stats.begun++;
    std::shared_ptr<const SharedDabs> last = std::move(k.last);
    const size_t tail = k.tail;
    live_kept_free();
    k.image = image;
    k.work = work;
    k.count = 0;
    k.last = std::move(last);
    k.tail = tail;
    k.serial = render_serial_;
    k.sized = resized;
    k.fine = fine;
    k.from = from;
    k.box = room;
    k.canvas_w = width_;
    k.canvas_h = height_;
    k.to_pixels = to_pixels;
    k.settings = *settings;
    k.own_colors = own_colors;
    k.merged = merged;
    k.glaze = glaze;
    k.traced = traced;
    k.float_color = own->float_color;
    k.tip_full = tip_full_;
    k.tip_finer = tip_finer_;
    k.glaze_plain = glaze_plain_;
  }
  else if (k.count == 0 && k.soiled) {
    /* Kept where it is, emptied (begun again on this frame or one before that drew the line whole). */
    bind_target(k.image);
    PixelRect all = k.box;
    if (resized) {
      all.x0 = all.y0 = 0;
      all.x1 = k.image->width;
      all.y1 = k.image->height;
    }
    scissor(all);
    clear(Color{0, 0, 0, 0});
    k.image->fan_dirty = true;
    k.soiled = false;
    g_live_kept_stats.begun++;
  }
  /* The line's box in the images' pixels. */
  PixelRect inside = box;
  if (resized) {
    inside.x0 = std::max(int(std::floor((float(box.x0) - k.from.x) * fine)), 0);
    inside.y0 = std::max(int(std::floor((float(box.y0) - k.from.y) * fine)), 0);
    inside.x1 = std::min(int(std::ceil((float(box.x1) - k.from.x) * fine)), k.image->width);
    inside.y1 = std::min(int(std::ceil((float(box.y1) - k.from.y) * fine)), k.image->height);
  }
  if (resized) {
    draw.to_clip = Transform2D::translate({-1.0f, -1.0f}) *
                   Transform2D::scaling({2.0f / float(k.image->width), 2.0f / float(k.image->height)}) *
                   Transform2D::scaling({fine, fine}) * Transform2D::translate({-k.from.x, -k.from.y}) * to_pixels;
  }
  g_live_kept_stats.drawn = int64_t(n - settle);
  g_live_kept_stats.sized = resized;
  /* The newly settled into the kept image. */
  if (settle > k.count) {
    bind_target(k.image);
    scissor(inside);
    draw_range(k.image, k.count, settle);
    flush_batch();
    k.soiled = true;
    g_live_kept_stats.drawn += int64_t(settle - k.count);
    k.count = settle;
  }
  /* It laid in the image the line is drawn in (cleared first: its stencil too), then the rest after it. */
  bind_target(k.work);
  scissor(inside);
  clear(Color{0, 0, 0, 0});
  k.work->fan_dirty = true;
  if (k.count > 0) {
    device_->copy_part(k.image->target, k.work->target, inside.x0, inside.y0, inside.x1, inside.y1, inside.x0,
                       inside.y0);
  }
  draw_range(k.work, k.count, n);
  /* It is the line's image from here on. */
  release_target(own);
  own = k.work;
  fine_from = k.from;
  g_live_kept_stats.kept = int64_t(k.count);
  return true;
}

void glaze_ordered_set(bool on)
{
  g_glaze_ordered = on;
}

bool glaze_ordered_on()
{
  return g_glaze_ordered;
}

bool glaze_ordered_found()
{
  return g_glaze_ordered_found;
}

std::vector<uint8_t> glaze_stamps_alone(const std::vector<BrushVertex> &list)
{
  /* Each stamp's six corners (tl, tr, br, tl, br, bl), all with its cap as their alpha. */
  const size_t n = list.size() / 6;
  std::vector<uint8_t> alone;
  constexpr float EPS = 1.0f / 4096.0f;
  float most = -1.0f;
  for (size_t k = 0; k < n; k++) {
    const float cap = list[k * 6].a;
    if (cap < most - EPS) {
      if (alone.empty()) {
        alone.assign(n, 0);
      }
      alone[k] = 2;
    }
    most = std::max(most, cap);
  }
  if (alone.empty()) {
    return alone;
  }
  /* Only where it overlaps a stamp before it with a higher cap. */
  std::vector<float2> mid(n);
  std::vector<float> reach(n);
  for (size_t k = 0; k < n; k++) {
    const BrushVertex &tl = list[k * 6], &br = list[k * 6 + 2];
    mid[k] = float2((tl.x + br.x) * 0.5f, (tl.y + br.y) * 0.5f);
    reach[k] = 0.5f * length(float2(br.x - tl.x, br.y - tl.y));
  }
  /* The stamps before each one found in a grid of squares as wide as a stamp on average, each stamp listed in every
   * square its bounds touch, in their order: two that overlap share a point, which is in a square both touch.
   * (Comparing each with every one before it took a long Watery ink line, its stamps mostly fainter than one before,
   * hundreds of milliseconds a redraw; a hash map of squares still about 18 ms a frame of a moving 48,000-stamp line.)
   * The squares one array over the stamps' bounds, made bigger where the stamps are spread so thin that it would hold
   * more than a few squares a stamp. */
  double across = 0.0;
  float2 lo(1e30f, 1e30f), hi(-1e30f, -1e30f);
  for (size_t k = 0; k < n; k++) {
    across += 2.0 * reach[k];
    lo = float2(std::min(lo.x, mid[k].x - reach[k]), std::min(lo.y, mid[k].y - reach[k]));
    hi = float2(std::max(hi.x, mid[k].x + reach[k]), std::max(hi.y, mid[k].y + reach[k]));
  }
  float cell = std::max(float(across / double(n)), 1e-6f);
  int64_t gx0 = 0, gy0 = 0, nx = 1, ny = 1;
  for (;;) {
    gx0 = int64_t(std::floor(lo.x / cell));
    gy0 = int64_t(std::floor(lo.y / cell));
    nx = int64_t(std::floor(hi.x / cell)) - gx0 + 1;
    ny = int64_t(std::floor(hi.y / cell)) - gy0 + 1;
    const double squares_most = 4.0 * double(n) + 64.0;
    if (double(nx) * double(ny) <= squares_most) {
      break;
    }
    cell *= float(std::max(std::sqrt(double(nx) * double(ny) / squares_most), 1.01));
  }
  const auto span = [&](size_t k, int64_t &x0, int64_t &x1, int64_t &y0, int64_t &y1) {
    x0 = int64_t(std::floor((mid[k].x - reach[k]) / cell)) - gx0;
    x1 = int64_t(std::floor((mid[k].x + reach[k]) / cell)) - gx0;
    y0 = int64_t(std::floor((mid[k].y - reach[k]) / cell)) - gy0;
    y1 = int64_t(std::floor((mid[k].y + reach[k]) / cell)) - gy0;
  };
  /* Each square's stamps: counted, then laid in order (first[square] up to first[square + 1]). */
  std::vector<uint32_t> first(size_t(nx * ny) + 1, 0);
  for (size_t k = 0; k < n; k++) {
    int64_t x0, x1, y0, y1;
    span(k, x0, x1, y0, y1);
    for (int64_t y = y0; y <= y1; y++) {
      for (int64_t x = x0; x <= x1; x++) {
        first[size_t(y * nx + x) + 1]++;
      }
    }
  }
  for (size_t c = 1; c < first.size(); c++) {
    first[c] += first[c - 1];
  }
  std::vector<uint32_t> in_square(first.back());
  std::vector<uint32_t> filled(first.begin(), first.end() - 1);
  for (size_t k = 0; k < n; k++) {
    int64_t x0, x1, y0, y1;
    span(k, x0, x1, y0, y1);
    for (int64_t y = y0; y <= y1; y++) {
      for (int64_t x = x0; x <= x1; x++) {
        in_square[filled[size_t(y * nx + x)]++] = uint32_t(k);
      }
    }
  }
  /* Each square's strongest cap so far, entry by entry: a square with none stronger before this stamp is passed over
   * at once; otherwise its stamps are looked at newest first (those just before it along the line, most likely to
   * overlap it). */
  std::vector<float> strongest(in_square.size());
  for (size_t c = 0; c + 1 < first.size(); c++) {
    float most_here = -1.0f;
    for (uint32_t e = first[c]; e < first[c + 1]; e++) {
      most_here = std::max(most_here, list[size_t(in_square[e]) * 6].a);
      strongest[e] = most_here;
    }
  }
  bool any = false;
  for (size_t k = 0; k < n; k++) {
    if (alone[k] != 2) {
      continue;
    }
    alone[k] = 0;
    const float cap = list[k * 6].a;
    int64_t x0, x1, y0, y1;
    span(k, x0, x1, y0, y1);
    for (int64_t y = y0; y <= y1 && !alone[k]; y++) {
      for (int64_t x = x0; x <= x1 && !alone[k]; x++) {
        const size_t c = size_t(y * nx + x);
        /* The square's stamps before this one: those up to it (it is in the square, laid in order). */
        const uint32_t *from = in_square.data() + first[c], *to = in_square.data() + first[c + 1];
        const uint32_t before = uint32_t(std::lower_bound(from, to, uint32_t(k)) - in_square.data());
        if (before == first[c] || strongest[before - 1] <= cap + EPS) {
          continue;
        }
        for (uint32_t e = before; e-- > first[c];) {
          const uint32_t j = in_square[e];
          if (list[size_t(j) * 6].a > cap + EPS && length(mid[j] - mid[k]) < reach[j] + reach[k]) {
            alone[k] = 1;
            any = true;
            break;
          }
          if (strongest[e] <= cap + EPS) {
            break;
          }
        }
      }
    }
  }
  if (!any) {
    alone.clear();
  }
  return alone;
}

void SceneRenderer::draw_media(const Document &doc, const Layer &layer, const Transform2D &transform, float opacity)
{
  flush_batch();
  const MediaShown shown_now = media_shown_at(doc, layer, doc.frame_current);
  if (!shown_now.clip || opacity <= 0.0f) {
    return;
  }
  const MediaClip &clip = *shown_now.clip;
  const std::string file = media_clip_file(clip);
  /* A render waits for the exact frame; the viewport shows the nearest one until it comes. */
  const MediaFramePtr frame = media_frame(file, clip.sequence, shown_now.seconds, final_render_ || wait_for_media_);
  if (!frame || frame->rgba.empty()) {
    /* Not decoded yet: where it will be isn't known until it is (a render follows when it comes). */
    layer_bounds_[layer.id].anywhere = true;
    return;
  }
  MediaTexture &tex = media_textures_[layer.id];
  if (!tex.texture) {
    tex.texture = device_->make_texture();
  }
  if (tex.serial != frame->serial) {
    device_->upload_texture(tex.texture, frame->width, frame->height, frame->rgba.data());
    tex.serial = frame->serial;
  }
  const MediaInfo info = media_clip_info(clip);
  float2 q[4];
  media_quad(doc, layer, info.source_width > 0 ? info.source_width : frame->width,
             info.source_height > 0 ? info.source_height : frame->height, q);
  note_layer_corners(layer.id, q, 4, transform);
  /* Texture rows run top first: v 0 is the top edge. */
  const BrushVertex v[6] = {{q[0].x, q[0].y, 0, 1, 1, 1, 1, 1}, {q[1].x, q[1].y, 1, 1, 1, 1, 1, 1},
                            {q[2].x, q[2].y, 1, 0, 1, 1, 1, 1}, {q[0].x, q[0].y, 0, 1, 1, 1, 1, 1},
                            {q[2].x, q[2].y, 1, 0, 1, 1, 1, 1}, {q[3].x, q[3].y, 0, 0, 1, 1, 1, 1}};
  gpu::Draw draw;
  draw.state = paint_;
  draw.state.program = gpu::Program::Media;
  draw.to_clip = to_clip(transform);
  draw.opacity = opacity;
  draw.grey = layer.media.greyscale ? 1.0f : 0.0f;
  const Color &tint = layer.media.tint;
  draw.tint[0] = tint.r;
  draw.tint[1] = tint.g;
  draw.tint[2] = tint.b;
  draw.tint[3] = layer.media.tint_amount;
  draw.texture = tex.texture;
  draw.stream = v;
  draw.stream_bytes = sizeof(v);
  draw.stream_layout = gpu::Layout::Brush;
  draw.count = 6;
  device_->draw(draw);
}

void SceneRenderer::draw_raster(const Document & /*doc*/, const Layer &layer, const Transform2D &transform,
                                float opacity)
{
  /* Every tile, in view or not. */
  const float side = layer.raster.pixel_size * float(RASTER_TILE);
  for (const auto &[key, tile] : layer.raster.tiles) {
    const float x0 = float(raster_tile_x(key)) * side, y0 = float(raster_tile_y(key)) * side;
    const float2 corners[2] = {{x0, y0}, {x0 + side, y0 + side}};
    note_layer_corners(layer.id, corners, 2, transform);
  }
  draw_raster_tiles(layer.raster, transform, opacity);
}

SceneRenderer::PixelRect SceneRenderer::raster_tiles_box(const RasterImage &image, const Transform2D &transform) const
{
  const float side = image.pixel_size * float(RASTER_TILE);
  const Transform2D to_pixels = document_to_pixels_ * transform;
  float2 lo(1e30f, 1e30f), hi(-1e30f, -1e30f);
  for (const auto &[key, tile] : image.tiles) {
    const float x0 = float(raster_tile_x(key)) * side, y0 = float(raster_tile_y(key)) * side;
    for (const float2 c : {float2(x0, y0), float2(x0 + side, y0), float2(x0, y0 + side), float2(x0 + side, y0 + side)}) {
      const float2 p = to_pixels.apply(c);
      lo = float2(std::min(lo.x, p.x), std::min(lo.y, p.y));
      hi = float2(std::max(hi.x, p.x), std::max(hi.y, p.y));
    }
  }
  PixelRect box;
  box.whole = false;
  if (lo.x > hi.x) {
    return box;
  }
  /* A pixel more all round: the tiles' edges read smoothly. */
  box.x0 = std::clamp(int(std::floor(lo.x)) - 1, 0, width_);
  box.y0 = std::clamp(int(std::floor(lo.y)) - 1, 0, height_);
  box.x1 = std::clamp(int(std::ceil(hi.x)) + 1, 0, width_);
  box.y1 = std::clamp(int(std::ceil(hi.y)) + 1, 0, height_);
  return box;
}

void SceneRenderer::draw_raster_tiles(const RasterImage &image, const Transform2D &transform, float opacity)
{
  flush_batch();
  if (opacity <= 0.0f || image.tiles.empty()) {
    return;
  }
  gpu::Draw draw;
  draw.state = paint_;
  draw.state.program = gpu::Program::Media;
  draw.to_clip = to_clip(transform);
  draw.opacity = opacity;
  draw.stream_layout = gpu::Layout::Brush;
  draw.count = 6;
  const float side = image.pixel_size * float(RASTER_TILE);
  /* Only the tiles in view. */
  const Transform2D to_pixels = document_to_pixels_ * transform;
  /* Its pixels the target's, unturned and on them (a line painted for this render): each read whole. */
  {
    const float2 o = to_pixels.apply(float2(0.0f, 0.0f));
    const auto whole = [](float v) { return std::abs(v - std::round(v)) < 1e-3f; };
    const float sx = to_pixels.a * image.pixel_size, sy = to_pixels.d * image.pixel_size;
    draw.pixel_exact = std::abs(to_pixels.b) < 1e-6f && std::abs(to_pixels.c) < 1e-6f &&
                       std::abs(std::abs(sx) - 1.0f) < 1e-4f && std::abs(std::abs(sy) - 1.0f) < 1e-4f && whole(o.x) &&
                       whole(o.y);
    /* Shown larger than its pixels (zoomed in) by more than a zoom step: each still one colour, read whole, as a painted
     * picture is shown, not blurred between them (a brush's grain, a painted line's, smoothed away). */
    const float shown = std::sqrt(std::abs(to_pixels.a * to_pixels.d - to_pixels.b * to_pixels.c)) * image.pixel_size;
    draw.pixel_exact = draw.pixel_exact || picture_read_whole(shown);
  }
  const Transform2D from_pixels = to_pixels.inverted();
  float2 lo(1e30f, 1e30f), hi(-1e30f, -1e30f);
  for (const float2 c : {float2(0, 0), float2(float(width_), 0), float2(float(width_), float(height_)), float2(0, float(height_))}) {
    const float2 p = from_pixels.apply(c);
    lo = float2(std::min(lo.x, p.x), std::min(lo.y, p.y));
    hi = float2(std::max(hi.x, p.x), std::max(hi.y, p.y));
  }
  for (const auto &[key, tile] : image.tiles) {
    const float x0 = float(raster_tile_x(key)) * side, y0 = float(raster_tile_y(key)) * side;
    const float x1 = x0 + side, y1 = y0 + side;
    if (x1 < lo.x || x0 > hi.x || y1 < lo.y || y0 > hi.y) {
      continue;
    }
    RasterTexture &tex = raster_textures_[tile->serial];
    if (!tex.texture) {
      tex.texture = device_->make_texture();
      device_->upload_texture_half(tex.texture, RASTER_TILE, RASTER_TILE, tile->rgba.data());
    }
    tex.used = render_serial_;
    /* Rows run up from the tile's bottom: v 0 is its bottom edge. */
    const BrushVertex v[6] = {{x0, y0, 0, 0, 1, 1, 1, 1}, {x1, y0, 1, 0, 1, 1, 1, 1}, {x1, y1, 1, 1, 1, 1, 1, 1},
                              {x0, y0, 0, 0, 1, 1, 1, 1}, {x1, y1, 1, 1, 1, 1, 1, 1}, {x0, y1, 0, 1, 1, 1, 1, 1}};
    draw.texture = tex.texture;
    draw.stream = v;
    draw.stream_bytes = sizeof(v);
    device_->draw(draw);
  }
}

void SceneRenderer::draw_gradient(const Document &doc, const Layer &layer, float opacity)
{
  flush_batch();
  if (opacity <= 0.0f) {
    return;
  }
  OANIM_PROFILE("gradient_paint");
  const GradientShown shown = [&] {
    OANIM_PROFILE("gradient_shown");
    return gradient_shown(doc, layer, final_render_);
  }();
  const GradientField &f = shown.field;
  if (!f.valid || f.lut.size() != size_t(GRADIENT_LUT_SIZE) + 1) {
    return;
  }
  const float2 *q = shown.frame;
  const Transform2D to_pixels = document_to_pixels_ * shown.to_document;
  /* Its place noted, so what a later change uncovers is drawn again: the frame, or only where its masks can show it (a
   * moved mask over an eye then redraws the eye, not the view). */
  {
    const gpu::DrawState paint_was = paint_;
    PixelRect bound;
    bool bounded = false;
    for (const Layer *l = &layer; l && !alpha_source_pass_; l = layer_parent(const_cast<Document &>(doc), l->id)) {
      /* (Its own masks, and those of the groups holding it.) */
      PixelRect r;
      if (masks_bound(doc, *l, &r) && !r.whole) {
        bound = bounded ? rect_met(bound, r) : r;
        bounded = true;
      }
    }
    if (bounded) {
      if (bound.x0 < bound.x1 && bound.y0 < bound.y1) {
        const float2 corners[4] = {float2(float(bound.x0), float(bound.y0)), float2(float(bound.x1), float(bound.y0)),
                                   float2(float(bound.x1), float(bound.y1)), float2(float(bound.x0), float(bound.y1))};
        note_layer_corners(layer.id, corners, 4, document_to_pixels_.inverted());
      }
    }
    else {
      note_layer_corners(layer.id, q, 4, shown.to_document);
    }
    paint_ = paint_was;
  }
  /* What it shows, not where. */
  uint64_t content = 0x6a7d1e5ull;
  for (const float2 &p : f.path) {
    content = hash_float(hash_float(content, p.x), p.y);
  }
  const GradientSettings &g = layer.gradient;
  content = hash_mix(hash_mix(hash_mix(content, uint64_t(g.type)), uint64_t(g.ends)), uint64_t(g.mix));
  content = hash_float(content, g.squash);
  for (const GradientStop &s : g.stops) {
    content = hash_float(hash_mix(hash_color(content, s.color), uint64_t(s.falloff)), s.midpoint);
  }
  GradientPaint &paint = gradient_paints_[layer.id];
  if (!paint.ramp) {
    paint.ramp = device_->make_texture();
    paint.pieces = device_->make_texture();
    paint.field = device_->make_texture();
  }
  /* Its ramp and pieces: again only when what it shows changes. */
  if (paint.content != content) {
    double lo_x = f.path[0].x, lo_y = f.path[0].y, hi_x = lo_x, hi_y = lo_y;
    for (const float2 &p : f.path) {
      lo_x = std::min(lo_x, double(p.x));
      lo_y = std::min(lo_y, double(p.y));
      hi_x = std::max(hi_x, double(p.x));
      hi_y = std::max(hi_y, double(p.y));
    }
    paint.centre_x = 0.5 * (lo_x + hi_x);
    paint.centre_y = 0.5 * (lo_y + hi_y);
    paint.scale = std::max(double(f.total), 1e-6);
    device_->upload_texture_float(paint.ramp, GRADIENT_LUT_SIZE + 1, 1, 4, f.lut[0].data());
    const int n = int(f.px.size());
    const int row = gpu::PAINT_PIECES_ROW;
    const int width = std::clamp(n, 1, row), rows = std::max((n + row - 1) / row, 1);
    std::vector<float> texels(size_t(width) * size_t(rows) * 2 * 4, 0.0f);
    const double s = 1.0 / paint.scale;
    for (int j = 0; j < n; j++) {
      float *a = &texels[(size_t(2 * (j / row)) * size_t(width) + size_t(j % row)) * 4];
      float *b = a + size_t(width) * 4;
      a[0] = float((double(f.px[size_t(j)]) - paint.centre_x) * s);
      a[1] = float((double(f.py[size_t(j)]) - paint.centre_y) * s);
      a[2] = f.ex[size_t(j)];
      a[3] = f.ey[size_t(j)];
      b[0] = std::isinf(f.len[size_t(j)]) ? -1.0f : float(double(f.len[size_t(j)]) * s);
      b[1] = float(double(f.along[size_t(j)]) * s);
      b[2] = f.way[size_t(j)];
    }
    device_->upload_texture_float(paint.pieces, width, rows * 2, 4, texels.data());
    paint.content = content;
    paint.field_key = 0;
  }
  const double s = 1.0 / paint.scale;
  const auto local = [&](float2 p) {
    return float2(float((double(p.x) - paint.centre_x) * s), float((double(p.y) - paint.centre_y) * s));
  };
  gpu::Draw draw;
  draw.state = paint_;
  draw.state.program = gpu::Program::Paint;
  float *num = draw.paint_numbers;
  num[0] = float(int(f.ends == GradientEnds::Repeat ? 1 : f.ends == GradientEnds::Reflect ? 2 : 0));
  num[1] = float(double(f.total) * s);
  num[2] = float(double(f.soft) * s * s);
  num[3] = float(f.px.size());
  draw.paint_ramp = paint.ramp;
  if (f.type == GradientType::Radial) {
    draw.paint = gpu::PaintKind::GradientRadial;
    const float2 start = local(f.start);
    num[4] = start.x;
    num[5] = start.y;
    num[6] = f.start_dir.x;
    num[7] = f.start_dir.y;
    num[8] = f.squash;
  }
  else {
    /* The lattice over what the view shows of the frame, at the pixels the frame takes. */
    const float w_px = distance(to_pixels.apply(q[0]), to_pixels.apply(q[1]));
    const float h_px = distance(to_pixels.apply(q[0]), to_pixels.apply(q[3]));
    const double unit_px = std::max(double(distance(q[0], q[1])) / std::max(double(w_px), 1e-9),
                                    double(distance(q[0], q[3])) / std::max(double(h_px), 1e-9));
    const Transform2D from_pixels = to_pixels.inverted();
    float2 lo = q[0], hi = q[0];
    for (int i = 1; i < 4; i++) {
      lo = float2(std::min(lo.x, q[i].x), std::min(lo.y, q[i].y));
      hi = float2(std::max(hi.x, q[i].x), std::max(hi.y, q[i].y));
    }
    const float big = std::numeric_limits<float>::max();
    float2 vlo(big, big), vhi(-big, -big);
    for (const float2 corner : {float2(0.0f, 0.0f), float2(float(width_), 0.0f), float2(float(width_), float(height_)),
                                float2(0.0f, float(height_))})
    {
      const float2 p = from_pixels.apply(corner);
      vlo = float2(std::min(vlo.x, p.x), std::min(vlo.y, p.y));
      vhi = float2(std::max(vhi.x, p.x), std::max(vhi.y, p.y));
    }
    lo = float2(std::max(lo.x, vlo.x), std::max(lo.y, vlo.y));
    hi = float2(std::min(hi.x, vhi.x), std::min(hi.y, vhi.y));
    if (hi.x < lo.x || hi.y < lo.y) {
      return;
    }
    const GradientLattice lattice = gradient_lattice(f, lo, hi, unit_px);
    if (!lattice.on) {
      return;
    }
    draw.paint = gpu::PaintKind::GradientLattice;
    num[4] = float((double(lattice.x0) * lattice.spacing - paint.centre_x) * s);
    num[5] = float((double(lattice.y0) * lattice.spacing - paint.centre_y) * s);
    num[6] = float(lattice.spacing * s);
    /* The lattice's size: its texture may be bigger (gpu_device_gl.cc's paint_field). */
    num[8] = float(lattice.width);
    num[9] = float(lattice.height);
    uint64_t key = hash_mix(hash_mix(content, uint64_t(lattice.x0)), uint64_t(lattice.y0));
    key = hash_mix(hash_mix(hash_mix(key, uint64_t(lattice.width)), uint64_t(lattice.height)),
                   uint64_t(std::bit_cast<uint64_t>(lattice.spacing)));
    if (paint.field_key != key) {
      OANIM_PROFILE("gradient_field");
      if (device_->caps().paint_fields) {
        gpu::PaintField field;
        field.kind = gpu::PaintKind::GradientLattice;
        field.pieces = paint.pieces;
        std::copy(num, num + gpu::PAINT_NUMBERS, field.numbers);
        field.out = paint.field;
        field.width = lattice.width;
        field.height = lattice.height;
        device_->paint_field(field);
      }
      else {
        std::vector<float> along;
        gradient_lattice_along(f, lattice, along);
        for (float &a : along) {
          a = float(double(a) * s);
        }
        device_->upload_texture_float(paint.field, lattice.width, lattice.height, 1, along.data());
      }
      paint.field_key = key;
    }
    draw.paint_field = paint.field;
  }
  BrushVertex v[6];
  const int corner[6] = {0, 1, 2, 0, 2, 3};
  for (int i = 0; i < 6; i++) {
    const float2 p = q[corner[i]], uv = local(p);
    v[i] = BrushVertex{p.x, p.y, uv.x, uv.y, 1, 1, 1, 1};
  }
  draw.to_clip = to_clip(shown.to_document);
  draw.opacity = opacity;
  draw.stream = v;
  draw.stream_bytes = sizeof(v);
  draw.stream_layout = gpu::Layout::Brush;
  draw.count = 6;
  OANIM_PROFILE("gradient_draw");
  device_->draw(draw);
}

void SceneRenderer::draw_vertices(const std::vector<Vertex> &vertices, const Transform2D &transform)
{
  flush_batch();
  gpu::Draw draw;
  draw.state = paint_;
  draw.state.program = gpu::Program::Color;
  draw.stream = vertices.data();
  draw.stream_bytes = vertices.size() * sizeof(Vertex);
  draw.stream_layout = gpu::Layout::Color;
  draw.count = int(vertices.size());
  draw.to_clip = to_clip(transform);
  device_->draw(draw);
}

bool SceneRenderer::pan_to(int width, int height, const Transform2D &document_to_pixels)
{
  if (!overscan_ || width != asked_width_ || height != asked_height_ || width_ != width + 2 * margin_ ||
      height_ != height + 2 * margin_ || !output_)
  {
    return false;
  }
  const Transform2D &at = document_to_pixels_;
  const float scale = std::max({std::fabs(at.a), std::fabs(at.b), std::fabs(at.c), std::fabs(at.d), 1e-12f});
  for (const auto &[x, y] : {std::pair{at.a, document_to_pixels.a}, std::pair{at.b, document_to_pixels.b},
                             std::pair{at.c, document_to_pixels.c}, std::pair{at.d, document_to_pixels.d}})
  {
    if (std::fabs(x - y) > scale * 1e-6f) {
      return false;
    }
  }
  /* Where the part asked for starts in the image: whole pixels (a hair off is the same), within the margin. */
  const float dx = at.tx - document_to_pixels.tx, dy = at.ty - document_to_pixels.ty;
  const float rx = std::round(dx), ry = std::round(dy);
  if (std::fabs(dx - rx) > 1e-3f || std::fabs(dy - ry) > 1e-3f || rx < 0.0f || ry < 0.0f ||
      rx > float(2 * margin_) || ry > float(2 * margin_))
  {
    return false;
  }
  uv_[0] = rx / float(width_);
  uv_[1] = ry / float(height_);
  uv_[2] = (rx + float(width)) / float(width_);
  uv_[3] = (ry + float(height)) / float(height_);
  return true;
}

/* --- Layer runs ------------------------------------------------------------------------------------------------ */

uint64_t SceneRenderer::masks_signature(const Document &doc, const Layer &layer)
{
  uint64_t h = 0x6d61736b73ull;
  for (const CardRows &card : kept_cards(doc, layer, final_render_, !solid_)) {
    h = hash_mix(h, uint64_t(card.cuts) | uint64_t(card.brush_ends) << 4 | uint64_t(uint32_t(card.index)) << 8);
    const auto mix_row = [&](auto &&self, const MaskRow &row) -> void {
      h = hash_mix(h, uint64_t(row.mode) | uint64_t(row.invert) << 4 | uint64_t(row.combine) << 5 |
                          uint64_t(row.fills_only) << 8 | uint64_t(row.strokes_only) << 9 | uint64_t(row.filled) << 10 |
                          uint64_t(row.inside_stroke) << 11 | uint64_t(row.clip) << 12 |
                          uint64_t(row.start_shown) << 13 | uint64_t(row.group) << 14 | uint64_t(row.whole) << 15 |
                          uint64_t(row.as_drawn) << 48 |
                          uint64_t(uint32_t(row.extend)) << 16);
      h = hash_float(h, row.grow);
      for (const uint64_t id : row.layers) {
        const Layer *source = layer_find(doc, id);
        h = hash_mix(h, source ? layer_signature(doc, *source) : id);
      }
      for (const MaskRow &kid : row.kids) {
        self(self, kid);
      }
      h = hash_mix(h, row.kids.size());
    };
    for (const MaskRow &row : card.steps) {
      mix_row(mix_row, row);
    }
  }
  /* Alpha Masks and Line: Under's lines. */
  for (const LayerMask &card : alpha_cards(doc, layer, final_render_, !solid_)) {
    h = hash_mix(h, 0x616c706861ull | uint64_t(card.start_shown) << 40);
    const auto mix_step = [&](auto &&self, const MaskStep &s) -> void {
      h = hash_mix(h, uint64_t(s.mode) | uint64_t(s.invert) << 4 | uint64_t(s.combine) << 5 | uint64_t(s.group) << 8 |
                          uint64_t(s.whole) << 9 | uint64_t(s.clip) << 10 | uint64_t(s.fills_only) << 11 |
                          uint64_t(s.strokes_only) << 12 | uint64_t(s.filled) << 13);
      h = hash_float(h, s.grow);
      for (const uint64_t id : s.layers) {
        const Layer *source = layer_find(doc, id);
        h = hash_mix(h, source ? layer_signature(doc, *source) : id);
      }
      for (const MaskStep &kid : s.children) {
        self(self, kid);
      }
      h = hash_mix(h, s.children.size());
    };
    for (const MaskStep &s : card.steps) {
      mix_step(mix_step, s);
    }
  }
  for (const uint64_t id : layer_lines_over(doc, layer, final_render_, layers_drawn())) {
    const Layer *source = layer_find(doc, id);
    h = hash_mix(h, source ? layer_signature(doc, *source) ^ 0x756e646572ull : id);
    h = hash_mix(h, source && lines_twice_show(doc, layer, *source) ? 1 : 2);
  }
  return h;
}

uint64_t SceneRenderer::layer_signature(const Document &doc, const Layer &layer)
{
  if (const auto it = signature_memo_.find(layer.id); it != signature_memo_.end()) {
    if (const auto open = signature_open_.find(layer.id); open != signature_open_.end()) {
      signature_low_ = std::min(signature_low_, open->second);
    }
    return it->second;
  }
  /* A layer reached again through its own masks' layers: counts as itself only. */
  if (const auto busy = std::find(signature_busy_.begin(), signature_busy_.end(), layer.id); busy != signature_busy_.end()) {
    signature_low_ = std::min(signature_low_, size_t(busy - signature_busy_.begin()));
    return hash_mix(0xb05ull, layer.id);
  }
  const size_t depth = signature_busy_.size();
  const size_t low_outer = std::exchange(signature_low_, SIZE_MAX);
  signature_busy_.push_back(layer.id);
  uint64_t h = hash_mix(hash_mix(0x51647e5ull, layer.id), uint64_t(layer.type));
  h = hash_mix(h, uint64_t(shown(layer)) | uint64_t(layer.visible) << 1);
  h = hash_float(h, layer.opacity);
  h = hash_mix(h, uint64_t(uint32_t(layer.blend_mode)));
  h = hash_transform(h, layer_world_transform(doc, layer.id));
  if (layer.is_group()) {
    for (const Layer &child : layer.children) {
      h = hash_mix(h, layer_signature(doc, child));
    }
  }
  else if (layer.is_gradient()) {
    /* What its picture is made from (draw_gradient): the path as it shows, the stops and the camera frame (not the
     * colour table, which the stops stand for: building it was a third of a new frame's signatures). */
    const GradientShown shown = gradient_shown(doc, layer, final_render_, false);
    for (const float2 &p : shown.field.path) {
      h = hash_float(hash_float(h, p.x), p.y);
    }
    for (int i = 0; i < 4; i++) {
      h = hash_float(hash_float(h, shown.frame[i].x), shown.frame[i].y);
    }
    const GradientSettings &g = layer.gradient;
    h = hash_float(hash_mix(hash_mix(hash_mix(h, uint64_t(g.type)), uint64_t(g.ends)), uint64_t(g.mix)), g.squash);
    for (const GradientStop &s : g.stops) {
      h = hash_float(hash_mix(hash_color(h, s.color), uint64_t(s.falloff)), s.midpoint);
    }
  }
  else if (layer.is_raster()) {
    /* Its tiles (each never changes once made) and their size. */
    h = hash_float(h, layer.raster.pixel_size);
    for (const auto &[key, tile] : layer.raster.tiles) {
      h = hash_mix(hash_mix(h, uint64_t(key)), tile->serial);
    }
  }
  else if (layer.is_media()) {
    /* What it shows (draw_media): the clip and its time, how it looks, the document's size it fits, and what has been
     * decoded. Not its revision: a drag or a Python run touches every layer's, and a layer masked by this one would
     * look changed after every stroke. */
    const MediaShown at = media_shown_at(doc, layer, doc.frame_current);
    if (at.clip) {
      h = hash_mix(h, std::hash<std::string>{}(at.clip->filepath));
      h = hash_mix(h, std::hash<std::string>{}(at.clip->packed));
      h = hash_mix(hash_mix(h, at.clip->id), uint64_t(at.clip->sequence));
      h = hash_mix(h, std::bit_cast<uint64_t>(at.seconds));
    }
    const MediaSettings &m = layer.media;
    h = hash_mix(h, uint64_t(m.fit) | uint64_t(m.greyscale) << 8 | uint64_t(m.in_front) << 9);
    h = hash_float(hash_color(h, m.tint), m.tint_amount);
    h = hash_mix(hash_mix(h, uint64_t(uint32_t(doc.width))), uint64_t(uint32_t(doc.height)));
    h = hash_mix(h, media_generation());
  }
  else if (const auto drawn = drawn_signature_.find(layer.id); drawn != drawn_signature_.end()) {
    h = hash_mix(h, drawn->second);
  }
  else if (layer.has_shapes()) {
    /* Not drawn in this render (hidden, a mask's layer) or a text, which isn't made ahead: its shapes as they are now. */
    const bool modified = layer_has_modifier_effect(doc, layer, final_render_);
    if (modified) {
      auto it = evaluated_.find(layer.id);
      if (it == evaluated_.end()) {
        Evaluated e;
        {
          const StatTimer stat_evaluate(STAT_EVALUATE);
          e.drawing = layer_evaluated_drawing(doc, layer, final_render_, &e.rigid);
        }
        it = evaluated_.emplace(layer.id, std::move(e)).first;
      }
      h = hash_transform(hash_mix(h, geometry_hash(layer, it->second.drawing, true)), it->second.rigid);
      h = boil_hash(h, doc, layer, it->second.drawing);
    }
    else {
      h = hash_mix(h, geometry_hash(layer, layer_drawing(doc, layer), false));
      h = boil_hash(h, doc, layer, layer_drawing(doc, layer));
    }
  }
  h = hash_mix(h, masks_signature(doc, layer));
  signature_busy_.pop_back();
  signature_memo_[layer.id] = h;
  if (signature_low_ < depth) {
    /* In a loop of masks (each masked by the next, the last by the first) begun by a layer still being worked out: what
     * that one shows isn't in here yet, so it stands until that one is done. Kept as it was, a change there went
     * unseen in this layer and its old picture stayed. */
    signature_open_[layer.id] = signature_low_;
    /* What waited for this one waits for that one too (left waiting for this one, a layer outside the loop worked out
     * next at this depth was taken for the loop's first, and lent them its own signature). */
    for (auto &[id, low] : signature_open_) {
      low = low >= depth ? signature_low_ : low;
    }
  }
  else if (!signature_open_.empty()) {
    /* The loop's first: it holds all of them, so each one's is this one's (and its own id). */
    for (auto it = signature_open_.begin(); it != signature_open_.end();) {
      if (it->second >= depth) {
        signature_memo_[it->first] = hash_mix(h, it->first);
        it = signature_open_.erase(it);
      }
      else {
        ++it;
      }
    }
  }
  signature_low_ = std::min(low_outer, signature_low_ < depth ? signature_low_ : SIZE_MAX);
  return h;
}

uint64_t SceneRenderer::group_steps_signature(const Document &doc, const Layer &group)
{
  uint64_t h = 0x67726f7570ull;
  for (const DrawStep &step : steps_of(doc, group.children)) {
    h = hash_mix(h, draw_step_id(step));
    if (!layer_inside(doc, step.layer->id, group.id)) {
      h = hash_float(hash_mix(h, layer_signature(doc, *step.layer)), step.opacity);
      for (const Layer *m : step.masked) {
        if (m != step.layer && !layer_inside(doc, m->id, group.id)) {
          h = hash_mix(h, masks_signature(doc, *m));
        }
      }
    }
    if (step.layer->is_group()) {
      h = hash_mix(h, group_steps_signature(doc, *step.layer));
    }
  }
  return h;
}

uint64_t SceneRenderer::step_signature(const Document &doc, const DrawStep &step)
{
  uint64_t h = layer_signature(doc, *step.layer);
  if (step.layer->is_group()) {
    h = hash_mix(h, group_steps_signature(doc, *step.layer));
  }
  for (const Layer *m : step.masked) {
    if (m != step.layer) {
      h = hash_mix(h, masks_signature(doc, *m));
    }
  }
  h = hash_float(h, layer_opacity_through_parents(doc, *step.layer));
  if (!step.pieces.empty()) {
    h = hash_mix(h, draw_step_id(step));
  }
  if (ghosts_before(step)) {
    h = hash_mix(h, ghosts_.look);
  }
  return h;
}

uint64_t SceneRenderer::step_rest_signature(const Document &doc, const DrawStep &step)
{
  const Layer &layer = *step.layer;
  uint64_t h = hash_mix(hash_mix(0x7e57ull, layer.id), uint64_t(layer.type));
  h = hash_mix(h, uint64_t(shown(layer)) | uint64_t(layer.visible) << 1 |
                      uint64_t(layer.is_group()) << 3);
  h = hash_float(h, layer.opacity);
  h = hash_mix(h, uint64_t(uint32_t(layer.blend_mode)));
  h = hash_transform(h, layer_world_transform(doc, layer.id));
  h = hash_mix(h, masks_signature(doc, layer));
  for (const Layer *m : step.masked) {
    if (m != step.layer) {
      h = hash_mix(h, masks_signature(doc, *m));
    }
  }
  h = hash_float(h, layer_opacity_through_parents(doc, layer));
  if (!step.pieces.empty()) {
    h = hash_mix(h, draw_step_id(step));
  }
  return h;
}

SceneRenderer::Target *SceneRenderer::make_run_image()
{
  flush_batch();
  if (!idle_run_images_.empty()) {
    /* Kept from a bigger canvas (set_roomy), drawn now at this one's size. */
    Target *target = idle_run_images_.back();
    idle_run_images_.pop_back();
    device_->target_resize(target->target, width_, height_);
    return target;
  }
  if (!run_depth_stencil_) {
    /* Roomy, rounded up as a loose image is, so a canvas a little bigger at the next rest fits too. */
    const auto up = [this](int v) {
      return roomy_ ? (std::max(v, 1) + gpu::TARGET_STEP - 1) / gpu::TARGET_STEP * gpu::TARGET_STEP : v;
    };
    run_stored_width_ = up(width_);
    run_stored_height_ = up(height_);
    run_depth_stencil_ = device_->make_depth_stencil(run_stored_width_, run_stored_height_, target_samples_);
  }
  OANIM_PROFILE("make_target");
  Target *target = new Target;
  gpu::TargetDesc desc;
  desc.width = width_;
  desc.height = height_;
  desc.stored_width = run_stored_width_;
  desc.stored_height = run_stored_height_;
  desc.samples = target_samples_;
  desc.resolved = false;
  desc.depth_stencil = run_depth_stencil_;
  target->target = device_->make_target(desc);
  return target;
}

void SceneRenderer::free_run_image(Target *target)
{
  if (!target) {
    return;
  }
  device_->free_target(target->target);
  delete target;
}

/* Runs let go of keep their images at the same size (off: only a roomy canvas's, as before, to measure). */
static bool g_run_images_kept = true;

bool run_images_kept(int on)
{
  if (on >= 0) {
    g_run_images_kept = on != 0;
  }
  return g_run_images_kept;
}

void SceneRenderer::runs_let_go()
{
  /* Any renderer's, not only a roomy one's: a view's renderer let its runs go at every move and at every render while
   * its stamps were still being made, deleting the images and making them anew at the same size on the next (a test rig
   * zoomed in on the face: 240 images of the view's size, 64 MB each, in 60 wheel ticks, the card paging them). */
  if ((!roomy_ && !g_run_images_kept) || !run_depth_stencil_) {
    free_runs();
    return;
  }
  for (LayerRun &run : runs_) {
    if (run.image) {
      idle_run_images_.push_back(run.image);
    }
  }
  runs_.clear();
  run_layers_.clear();
}

void SceneRenderer::free_runs()
{
  for (LayerRun &run : runs_) {
    free_run_image(run.image);
  }
  runs_.clear();
  run_layers_.clear();
  for (Target *target : idle_run_images_) {
    free_run_image(target);
  }
  idle_run_images_.clear();
  if (run_depth_stencil_) {
    device_->free_depth_stencil(run_depth_stencil_);
  }
  run_stored_width_ = run_stored_height_ = 0;
}

void SceneRenderer::composite_run(const Target *run)
{
  flush_batch();
  gpu::Draw draw;
  draw.state.program = gpu::Program::Run;
  draw.texture = device_->sample_texture(run->target);
  draw.count = 3;
  device_->draw(draw);
}

uint64_t SceneRenderer::runs_view() const
{
  uint64_t view = hash_transform(0x76696577ull, document_to_pixels_);
  return hash_mix(hash_mix(hash_mix(view, uint64_t(width_) << 32 | uint64_t(height_)), uint64_t(samples_)),
                  uint64_t(quality_) | uint64_t(show_guides_) << 8 |
                      uint64_t(gpu_geometry_) << 10 | uint64_t(solid_) << 11 |
                      uint64_t(solid_ && solid_line_art_) << 12 | uint64_t(glaze_plain_) << 13 |
                      uint64_t(paint_light_) << 14);
}

std::vector<char> SceneRenderer::clean_steps(const Document &doc, const std::vector<DrawStep> &steps, uint64_t view)
{
  std::vector<char> clean(steps.size(), 0);
  /* The layers with a new revision since the last render. */
  std::set<uint64_t> changed;
  for (const Layer *l : document_layers_flat(doc)) {
    uint64_t &seen = seen_revisions_[l->id];
    if (seen != l->revision.value) {
      changed.insert(l->id);
      seen = l->revision.value;
    }
  }
  constexpr size_t CHANGED_MAX = 16;
  constexpr int CHECK_EVERY = 30;
  if (runs_.empty() || view != run_view_ || changed.size() > CHANGED_MAX || ++clean_renders_ >= CHECK_EVERY ||
      dynamics_live_running() || steps.size() != run_layers_.size() || last_layers_ != run_layers_)
  {
    clean_renders_ = 0;
    return clean;
  }
  /* Which steps lie in a run (the rest are drawn live anyway). */
  std::vector<char> in_run(steps.size(), 0);
  for (const LayerRun &run : runs_) {
    for (size_t i = run.begin; i < run.end && i < steps.size(); i++) {
      in_run[i] = 1;
    }
  }
  for (size_t i = 0; i < steps.size(); i++) {
    const Layer &layer = *steps[i].layer;
    if (!in_run[i] || layer.id != run_layers_[i] || !steps[i].masked.empty() || layer.is_group() || layer.is_media() ||
        layer.is_reference() || !layer.has_drawing())
    {
      continue;
    }
    /* (A line that boils looks another way at each step, with no new revision.) */
    bool plain = std::none_of(layer.drawing.shapes.begin(), layer.drawing.shapes.end(), shape_boils);
    for (const Modifier &m : layer.modifiers) {
      plain = plain && m.type == ModifierType::Armature;
    }
    /* (layer_parent only reads the document; it takes it as it is for those who change what it finds.) */
    Document &read = const_cast<Document &>(doc);
    for (const Layer *p = &layer; p && plain; p = layer_parent(read, p->id)) {
      plain = !changed.count(p->id) && p->masks.empty();
    }
    /* (How a Joint Patch's pieces are drawn goes by the others, and by what lies between them.) */
    clean[i] = plain && joint_pairs(doc, layer).empty();
  }
  return clean;
}

void SceneRenderer::draw_layers_in_runs(const Document &doc, const std::vector<DrawStep> &steps,
                                        const std::vector<char> &clean, std::vector<uint64_t> signatures,
                                        bool partial)
{
  /* At most this many drawn live: more, and drawing everything is as quick and needs no images. */
  constexpr size_t LIVE_MAX = 4;
  const uint64_t view = runs_view();
  std::vector<uint64_t> layers(steps.size());
  const bool known = signatures.size() == steps.size();
  signatures.resize(steps.size());
  std::vector<uint64_t> rests = rests_now_.size() == steps.size() ? rests_now_ : std::vector<uint64_t>(steps.size());
  const bool rests_known = rests_now_.size() == steps.size(), last_rests_known = last_rests_.size() == steps.size();
  for (size_t i = 0; i < steps.size(); i++) {
    layers[i] = draw_step_id(steps[i]);
    if (!known) {
      signatures[i] = clean[i] ? last_signatures_[i] : step_signature(doc, steps[i]);
    }
    if (!rests_known) {
      rests[i] = clean[i] && last_rests_known ? last_rests_[i] : step_rest_signature(doc, steps[i]);
    }
  }
  /* What this render drew, for the next to be told from. */
  const auto remember = [&] {
    std::vector<std::vector<uint64_t>> inside(steps.size());
    for (size_t i = 0; i < steps.size(); i++) {
      if (!steps[i].layer->is_group()) {
        continue;
      }
      if (last_inside_.size() == steps.size() && last_layers_.size() == steps.size() && last_signatures_.size() == steps.size() &&
          last_layers_[i] == layers[i] && last_signatures_[i] == signatures[i])
      {
        inside[i] = std::move(last_inside_[i]);
        continue;
      }
      const auto add = [&](auto &&self, const Layer &group) -> void {
        for (const Layer &child : group.children) {
          if (child.is_group()) {
            self(self, child);
          }
          else {
            inside[i].push_back(child.id);
          }
        }
      };
      add(add, *steps[i].layer);
    }
    last_inside_ = std::move(inside);
    last_layers_ = layers;
    last_signatures_ = signatures;
    last_rests_ = rests;
    last_view_ = view;
  };
  /* The view has just moved (a zoom, a pan past the margin): every step drawn as it is, with no image made of it (the
   * next frame most likely moves the view again). What was drawn is noted, so a next render at this view redraws only
   * what changes: the camera moving under a canvas held still (Solid) drew it all again, its first step after a stop
   * 0.15 to 0.2 seconds on a test rig. Nothing live yet: the first frame at a view that holds makes the runs. */
  if (view != last_view_) {
    runs_let_go();
    for (const DrawStep &step : steps) {
      draw_step(doc, step, output_);
    }
    last_live_.clear();
    remember();
    return;
  }

  const auto draw_all = [&] {
    for (const DrawStep &step : steps) {
      draw_step(doc, step, output_);
    }
  };
  /* The runs kept still hold: draw them and what's live between them. */
  bool held = !runs_.empty() && view == run_view_ && layers == run_layers_;
  for (size_t r = 0; held && r < runs_.size(); r++) {
    const LayerRun &run = runs_[r];
    held = std::equal(run.signatures.begin(), run.signatures.end(), signatures.begin() + std::ptrdiff_t(run.begin));
  }
  if (!held && partial) {
    /* Only the part that changed is drawn: an image made of a run now would hold that part alone. */
    runs_let_go();
    draw_all();
    remember();
    return;
  }
  if (!held) {
    runs_let_go();
    /* Live: those changed since the last render (the same layers in the same view). */
    std::vector<size_t> live;
    if (view == last_view_ && layers == last_layers_) {
      for (size_t i = 0; i < steps.size() && live.size() <= LIVE_MAX; i++) {
        if (signatures[i] != last_signatures_[i]) {
          live.push_back(i);
        }
      }
    }
    const bool again = live.empty() || live == last_live_;
    last_live_ = live;
    if (live.size() > LIVE_MAX || steps.empty() || !again) {
      draw_all();
      remember();
      return;
    }
    /* A blended step is laid on everything under it, which a run's image (begun clear) hasn't got: never in a run,
     * drawn each time as live ones are. */
    for (size_t i = 0; i < steps.size(); i++) {
      if (step_blended(doc, steps[i]) && std::find(live.begin(), live.end(), i) == live.end()) {
        live.insert(std::upper_bound(live.begin(), live.end(), i), i);
      }
    }
    /* Each stretch between them a run, its image made now (with none live, one run of everything: a frame drawn
     * again unchanged, a pan within the margin, lays down that image alone). */
    size_t begin = 0;
    for (size_t k = 0; k <= live.size(); k++) {
      const size_t end = k < live.size() ? live[k] : steps.size();
      if (end > begin) {
        LayerRun run;
        run.begin = begin;
        run.end = end;
        run.signatures.assign(signatures.begin() + std::ptrdiff_t(begin), signatures.begin() + std::ptrdiff_t(end));
        run.image = make_run_image();
        bind_target(run.image);
        mask_clauses_.clear();
        clear(Color{0, 0, 0, 0});
        for (size_t i = begin; i < end; i++) {
          draw_step(doc, steps[i], run.image);
        }
        flush_batch();
        mask_clauses_.clear();
        runs_.push_back(std::move(run));
      }
      begin = end + 1;
    }
    run_layers_ = layers;
    run_view_ = view;
    bind_target(output_);
    /* Those not taken again (fewer runs now) go. */
    for (Target *target : idle_run_images_) {
      free_run_image(target);
    }
    idle_run_images_.clear();
  }
  /* Bottom first: each run's image, and each live step drawn as it is. */
  size_t r = 0;
  for (size_t i = 0; i < steps.size();) {
    if (r < runs_.size() && runs_[r].begin == i) {
      composite_run(runs_[r].image);
      /* The stencil holds no masks the live steps can reuse. */
      mask_clauses_.clear();
      i = runs_[r].end;
      r++;
      continue;
    }
    draw_step(doc, steps[i], output_);
    i++;
  }
  remember();
  /* A drawing drawn as made for another zoom (still being made) mustn't stay in a run's image. */
  if (!complete_) {
    /* (Their images kept for the next runs.) */
    if (g_run_images_kept) {
      runs_let_go();
    }
    else {
      free_runs();
    }
    last_layers_.clear();
  }
}

void SceneRenderer::lay_blended(const Target *line, const Target *under, int mode, float opacity)
{
  flush_batch();
  gpu::Draw draw;
  /* Under the masks the line is drawn under (paint_, as the caller set it): a layer masked apart has them in its own
   * image (draw_faded_drawing), and where they hide the line its pixels stay as they were. */
  draw.state = paint_;
  draw.state.program = gpu::Program::LineBlend;
  draw.state.blend = gpu::Blend::Replace;
  draw.texture = device_->resolved_texture(line->target);
  if (line_under_ != 0) {
    /* The line being drawn (set_line_under): what is under it is the layer's own picture rendered apart, and what it
     * writes is only the change it makes, for the canvas to lay over the layer it already shows. */
    bind_target(under);
    draw.base = device_->texture_borrow(line_under_);
    draw.line_blend = mode | gpu::LINE_BLEND_CHANGE;
  }
  else {
    /* Resolving leaves the target unbound. */
    resolve(under);
    bind_target(under);
    draw.base = device_->resolved_texture(under->target);
    draw.line_blend = mode;
  }
  draw.line_cap = line_cap_;
  draw.opacity = opacity;
  draw.count = 3;
  device_->draw(draw);
}

bool SceneRenderer::layer_blended(const Layer &layer) const
{
  return layer.blend_mode > 0 && layer.blend_mode < LAYER_BLEND_COUNT && !coverage_pass_;
}

bool SceneRenderer::step_blended(const Document &doc, const DrawStep &step) const
{
  /* (A faded, blended or pictured group is an image of its own, which its layers blend within.) */
  const auto blended = [&](auto &&self, const Layer &layer) -> bool {
    if (!shown(layer) || layer.opacity <= 0.0f) {
      return false;
    }
    if (layer_blended(layer)) {
      return true;
    }
    if (!layer.is_group() || layer.opacity < 1.0f || !alpha_cards_pictured(doc, layer, final_render_, !solid_).empty()) {
      return false;
    }
    return std::any_of(layer.children.begin(), layer.children.end(), [&](const Layer &child) { return self(self, child); });
  };
  return layer_blended(*step.layer) || blended(blended, *step.layer);
}

void SceneRenderer::lay_layer_blended(const Target *layer, Target *under, int mode)
{
  flush_batch();
  /* What is under it, read from its resolved image (resolving leaves the target unbound). */
  resolve(under);
  bind_target(under);
  use_color_stencil();
  gpu::Draw draw;
  /* Under the masks of it and the groups holding it (the stencil), its share laid over what is there. */
  draw.state = paint_;
  draw.state.program = gpu::Program::LayerBlend;
  draw.state.blend = gpu::Blend::Over;
  draw.texture = device_->resolved_texture(layer->target);
  draw.base = device_->resolved_texture(under->target);
  draw.line_blend = mode;
  if (under == output_) {
    const float page[4] = {page_.r, page_.g, page_.b, page_.a};
    std::copy_n(page, 4, draw.page);
  }
  draw.opacity = 1.0f;
  draw.count = 3;
  device_->draw(draw);
}

bool SceneRenderer::blends_whole(const Document &doc, const Layer &layer, float opacity) const
{
  /* Either renderer, and a layer whose lines and fills are masked apart too: draw_faded_drawing works its masks out in
   * its own image then. */
  if (coverage_pass_ || opacity <= 0.0f || layer.is_media()) {
    return false;
  }
  const VectorDrawing &drawing = layer_drawing(doc, layer);
  return std::any_of(drawing.shapes.begin(), drawing.shapes.end(), [](const Shape &shape) {
    return shape.has_outline && shape.style.brush.blend != int(BrushBlend::Normal);
  });
}

void SceneRenderer::composite(const Target *source, float opacity, bool whole_levels)
{
  flush_batch();
  gpu::Draw draw;
  draw.state = paint_;
  draw.state.program = gpu::Program::Composite;
  draw.texture = device_->resolved_texture(source->target);
  draw.opacity = opacity;
  draw.whole_levels = whole_levels;
  draw.count = 3;
  device_->draw(draw);
}

}  // namespace oanim
