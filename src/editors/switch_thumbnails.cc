#include "editors/switch_thumbnails.hh"

#include <algorithm>
#include <bit>
#include <cfloat>
#include <map>
#include <memory>
#include <vector>

#include "imgui.h"
#include <SDL3/SDL_opengl.h>

#include "anim/deform.hh"
#include "anim/frame_by_frame.hh"
#include "data/bones.hh"
#include "data/document.hh"
#include "gpu/scene_renderer.hh"
#include "media/media.hh"
#include "core/profile.hh"

namespace oanim {

namespace {

struct Thumb {
  GLuint texture = 0;
  uint64_t stamp = 0;
  bool drawn = false;
};

std::map<uint64_t, Thumb> g_thumbs;
std::unique_ptr<SceneRenderer> g_renderer;
bool g_hold = false;
int g_budget_frame = -1;
int g_budget = 0;
/* Drawn again per frame at most: the rest wait their turn, showing their last picture. */
constexpr int PER_FRAME = 2;
/* Seconds the document stays unchanged before pictures out of date are drawn again. */
constexpr double QUIET = 0.3;

uint64_t mix(uint64_t h, uint64_t v)
{
  return (h ^ v) * 0x100000001b3ull + 0x9e3779b97f4a7c15ull;
}

/* The drawing's points, and places along its curves: a round one goes well past its points. */
template<typename Fn> void drawing_places_each(const VectorDrawing &drawing, const Fn &fn)
{
  for (const MeshPoint &p : drawing.points) {
    fn(p.pos);
  }
  for (const Curve &curve : drawing.curves) {
    for (int s = 0; s < curve.segment_count(); s++) {
      float2 ctrl[4];
      curve_segment_bezier(drawing, curve, s, ctrl);
      for (int i = 1; i < 8; i++) {
        fn(bezier_eval(ctrl, float(i) / 8.0f));
      }
    }
  }
}

/* The box of everything the switch's children draw, as they are now (document space). */
bool children_bounds(const Document &doc, const Layer &sw, float2 *r_min, float2 *r_max)
{
  bool any = false;
  const auto add = [&](auto &&self, const Layer &l) -> void {
    if (l.has_shapes()) {
      const VectorDrawing drawing = layer_has_modifier_effect(doc, l, false) ? layer_evaluated_drawing(doc, l, false)
                                                                              : layer_drawing(doc, l);
      const Transform2D to_document = layer_world_transform(doc, l.id);
      drawing_places_each(drawing, [&](const float2 &p) {
        const float2 q = to_document.apply(p);
        *r_min = any ? float2(std::min(r_min->x, q.x), std::min(r_min->y, q.y)) : q;
        *r_max = any ? float2(std::max(r_max->x, q.x), std::max(r_max->y, q.y)) : q;
        any = true;
      });
    }
    for (const Layer &c : l.children) {
      self(self, c);
    }
  };
  for (const Layer &c : sw.children) {
    add(add, c);
  }
  return any;
}

uint64_t mix(uint64_t h, const Transform2D &t)
{
  for (const float v : {t.a, t.b, t.c, t.d, t.tx, t.ty}) {
    h = mix(h, uint64_t(std::bit_cast<uint32_t>(v)));
  }
  return h;
}

/* What the child's picture is drawn from: its layers as they are (their revisions), where the switch is, and
 * the poses of the bones that move them. Not the whole document's latest revision: picking a bone or any other
 * edit elsewhere would draw every thumbnail again. */
uint64_t content_stamp(const Document &doc, const Layer &sw, const Layer &child)
{
  uint64_t h = mix(0, layer_world_transform(doc, sw.id));
  const auto pose = [&](const Layer &armature) {
    for (const BonePose &p : armature_pose(armature, doc.frame_current == 0)) {
      h = mix(mix(h, p.id), p.skin);
    }
  };
  if (const Layer *armature = layer_armature(doc, sw.id)) {
    pose(*armature);
  }
  const auto walk = [&](auto &&self, const Layer &l) -> void {
    h = mix(h, l.revision.value);
    if (l.is_bone_layer()) {
      pose(l);
    }
    for (const Layer &c : l.children) {
      self(self, c);
    }
  };
  walk(walk, child);
  return h;
}

/* What g_renderer drew, read back into `thumb`'s texture. */
void texture_take(Thumb &thumb)
{
  std::vector<uint8_t> rgba;
  int w = 0, h = 0;
  if (!g_renderer->read_pixels(rgba, &w, &h)) {
    return;
  }
  /* Straight alpha, as ImGui blends. */
  for (size_t i = 0; i + 3 < rgba.size(); i += 4) {
    const int a = rgba[i + 3];
    if (a > 0 && a < 255) {
      for (int k = 0; k < 3; k++) {
        rgba[i + size_t(k)] = uint8_t(std::min(255, rgba[i + size_t(k)] * 255 / a));
      }
    }
  }
  if (!thumb.texture) {
    glGenTextures(1, &thumb.texture);
  }
  glBindTexture(GL_TEXTURE_2D, thumb.texture);
  glPixelStorei(GL_UNPACK_ALIGNMENT, 1);
  glTexImage2D(GL_TEXTURE_2D, 0, GL_RGBA8, w, h, 0, GL_RGBA, GL_UNSIGNED_BYTE, rgba.data());
  glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_LINEAR);
  glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, GL_LINEAR);
}

/* Whether a picture out of date may be drawn on this frame: once the document has been still a moment (a click or an undo
 * can touch every layer, and drawing a big switch's pictures again, each read back from the GPU, right then makes the click
 * itself slow), and only a few a frame. */
uint64_t g_last_latest = 0;
bool turn_taken(bool drawn)
{
  static double changed_at = 0.0;
  const double now = ImGui::GetTime();
  if (revision_latest() != g_last_latest) {
    g_last_latest = revision_latest();
    changed_at = now;
  }
  if (drawn && now - changed_at < QUIET) {
    return false;
  }
  if (g_budget_frame != ImGui::GetFrameCount()) {
    g_budget_frame = ImGui::GetFrameCount();
    g_budget = PER_FRAME;
  }
  return g_budget-- > 0;
}

/* Frame-by-frame drawings' pictures, by layer and drawing, with the artwork they show held, so another is told from it. */
struct FrameThumb {
  Thumb thumb;
  std::vector<std::shared_ptr<const void>> from;
};
std::map<std::pair<uint64_t, int>, FrameThumb> g_frame_thumbs;

}  // namespace

unsigned int frame_thumbnail(Document &doc, const Layer &owner, int drawing, uint64_t member, int size)
{
  OANIM_PROFILE("frame_thumbnail");
  FrameThumb &kept = g_frame_thumbs[{owner.id, drawing}];
  Thumb &thumb = kept.thumb;
  if (thumb.drawn && g_hold) {
    return thumb.texture;
  }
  std::vector<const Layer *> layers;
  if (owner.is_group()) {
    for (const Layer &child : owner.children) {
      if (child.visible && layer_is_frames(child)) {
        layers.push_back(&child);
      }
    }
  }
  else {
    layers.push_back(&owner);
  }
  std::vector<std::shared_ptr<const void>> from;
  uint64_t stamp = mix(mix(uint64_t(size), member), layers.size());
  for (const Layer *l : layers) {
    const FrameDrawing *d = frame_drawing_find(*l, drawing);
    const bool loaded = l->frame_loaded == drawing;
    from.push_back(loaded || !d ? nullptr : d->vector ? std::shared_ptr<const void>(d->vector) : std::shared_ptr<const void>(d->raster));
    /* The one shown is the layer's own, which changes as it is drawn on. */
    stamp = mix(mix(stamp, l->id), loaded ? l->revision.value + 1 : 0);
    /* (All of them say how big it is drawn.) */
    stamp = mix(stamp, l->frame_drawings.size());
    for (const FrameDrawing &other : l->frame_drawings) {
      if (other.id == l->frame_loaded) {
        stamp = mix(stamp, l->revision.value + 1);
      }
      from.push_back(other.id == l->frame_loaded ? nullptr :
                     other.vector                ? std::shared_ptr<const void>(other.vector) :
                                                   std::shared_ptr<const void>(other.raster));
    }
  }
  if (thumb.drawn && thumb.stamp == stamp && kept.from == from) {
    return thumb.texture;
  }
  if (!turn_taken(thumb.drawn)) {
    return thumb.texture;
  }
  /* All of the owner's drawings framed alike, so each keeps its size and place against the others. */
  bool any = false;
  float2 lo, hi;
  const auto add = [&](const float2 &p) {
    lo = any ? float2(std::min(lo.x, p.x), std::min(lo.y, p.y)) : p;
    hi = any ? float2(std::max(hi.x, p.x), std::max(hi.y, p.y)) : p;
    any = true;
  };
  for (const Layer *l : layers) {
    for (const FrameDrawing &d : owner.frame_drawings) {
      if (const RasterImage *picture = l->is_raster() ? frame_picture(*l, d.id) : nullptr) {
        float2 a, b;
        if (raster_painted_bounds(*picture, a, b)) {
          add(a);
          add(b);
        }
      }
      else if (const VectorDrawing *artwork = l->is_raster() ? nullptr : frame_artwork(*l, d.id)) {
        drawing_places_each(*artwork, add);
      }
    }
  }
  kept.from = std::move(from);
  thumb.stamp = stamp;
  thumb.drawn = true;
  if (!any) {
    /* Nothing drawn in any of them: no picture. */
    if (thumb.texture) {
      glDeleteTextures(1, &thumb.texture);
      thumb.texture = 0;
    }
    return 0;
  }
  /* A document of these layers alone, at rest, holding the drawing. (Its layers are new ones: the document hasn't changed,
   * so the other pictures don't wait for it to be still again.) */
  struct Unchanged {
    ~Unchanged() { g_last_latest = revision_latest(); }
  } unchanged;
  std::vector<Layer> away;
  away.swap(doc.layers);
  Document small = doc;
  away.swap(doc.layers);
  small.frame_current = 0;
  for (const Layer *l : layers) {
    Layer copy;
    copy.id = l->id;
    copy.type = l->type;
    copy.name = l->name;
    copy.opacity = member == 0 || member == l->id ? 1.0f : 0.3f;
    copy.clip_to_below = l->clip_to_below;
    copy.line_art = l->line_art;
    if (const VectorDrawing *artwork = l->is_raster() ? nullptr : frame_artwork(*l, drawing)) {
      copy.drawing = *artwork;
    }
    else if (const RasterImage *picture = l->is_raster() ? frame_picture(*l, drawing) : nullptr) {
      copy.raster = *picture;
    }
    layer_touch(copy);
    small.layers.push_back(std::move(copy));
  }
  small.active_layer = small.layers.empty() ? 0 : small.layers.front().id;
  const float2 center = (lo + hi) * 0.5f;
  const float extent = std::max(std::max(hi.x - lo.x, hi.y - lo.y), 1e-3f) * 1.12f, scale = float(size) / extent;
  const Transform2D to_pixels{scale, 0, 0, scale, float(size) * 0.5f - center.x * scale, float(size) * 0.5f - center.y * scale};
  if (!g_renderer) {
    g_renderer = std::make_unique<SceneRenderer>();
  }
  g_renderer->set_show_guides(true);
  g_renderer->set_local_view(small, {});
  g_renderer->set_force_shown(small, 0);
  if (g_renderer->render(small, size, size, to_pixels, 8, 4) != 0) {
    texture_take(thumb);
  }
  return thumb.texture;
}

void switch_thumbnails_hold(bool hold)
{
  g_hold = hold;
}

unsigned int switch_thumbnail(Document &doc, const Layer &sw, const Layer &child, int size)
{
  OANIM_PROFILE("switch_thumbnail");
  Thumb &thumb = g_thumbs[child.id];
  if (thumb.drawn && g_hold) {
    return thumb.texture;
  }
  const uint64_t stamp = mix(mix(mix(mix(content_stamp(doc, sw, child), uint64_t(doc.frame_current)), uint64_t(size)),
                                 media_generation()),
                             sw.id);
  if (thumb.drawn && thumb.stamp == stamp) {
    return thumb.texture;
  }
  if (!turn_taken(thumb.drawn)) {
    return thumb.texture;
  }
  /* The box is the same for every child of the switch: worked out once for this state of the document (a big
   * switch's children are thousands of layers), with each layer and bone pose found once. */
  static struct {
    uint64_t sw = 0, stamp = 0;
    bool any = false;
    float2 lo, hi;
  } box;
  const uint64_t box_stamp = mix(mix(revision_latest(), uint64_t(doc.frame_current)), media_generation());
  if (box.sw != sw.id || box.stamp != box_stamp) {
    const LayerIndexScope layer_index(doc);
    const ArmaturePoseCacheScope poses;
    box.sw = sw.id;
    box.stamp = box_stamp;
    box.any = children_bounds(doc, sw, &box.lo, &box.hi);
  }
  const float2 lo = box.lo, hi = box.hi;
  if (!box.any) {
    thumb.stamp = stamp;
    thumb.drawn = true;
    return thumb.texture;
  }
  /* Square, with a margin, the switch's children all framed alike. */
  const float2 center = (lo + hi) * 0.5f;
  const float extent = std::max(std::max(hi.x - lo.x, hi.y - lo.y), 1e-3f) * 1.12f;
  const float scale = float(size) / extent;
  const Transform2D to_pixels{scale, 0, 0, scale, float(size) * 0.5f - center.x * scale, float(size) * 0.5f - center.y * scale};

  if (!g_renderer) {
    g_renderer = std::make_unique<SceneRenderer>();
  }
  g_renderer->set_show_guides(false);
  g_renderer->set_local_view(doc, {child.id});
  g_renderer->set_force_shown(doc, child.id);
  const unsigned int rendered = g_renderer->render(doc, size, size, to_pixels, 8, 4);
  thumb.stamp = stamp;
  thumb.drawn = true;
  if (rendered != 0) {
    texture_take(thumb);
  }
  return thumb.texture;
}

}  // namespace oanim
