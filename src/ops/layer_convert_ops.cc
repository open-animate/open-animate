/* Converting layers: media and vector layers to raster ones, raster and media layers traced to vector ones. What is
 * converted is the picture in the layer's own space; the layer keeps its transform, its keys, its masks and the rest, so
 * it shows where it did and nothing is resampled. */

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <functional>
#include <map>
#include <memory>

#include "anim/animation.hh"
#include "anim/bone_curve.hh"
#include "anim/drivers.hh"
#include "anim/reference.hh"
#include "core/log.hh"
#include "data/bones.hh"
#include "data/document.hh"
#include "data/layer.hh"
#include "data/media_layer.hh"
#include "data/raster.hh"
#include "data/raster_trace.hh"
#include "gpu/scene_renderer.hh"
#include "media/media.hh"
#include "ops/edit_ops.hh"
#include "ops/operator.hh"

namespace oanim {

static constexpr int T = RASTER_TILE;
/* The longest side, in pixels, a vector layer is drawn at. */
static constexpr int64_t CONVERT_MOST = 32768;

/* The active and picked layers of these kinds, top first. */
static std::vector<uint64_t> to_convert(const Document &doc, bool (*kind)(const Layer &))
{
  std::vector<uint64_t> ids;
  for (const Layer *l : document_layers_flat(doc)) {
    if ((l->id == doc.active_layer || l->selected) && kind(*l)) {
      ids.push_back(l->id);
    }
  }
  return ids;
}

static bool plain_vector(const Layer &l)
{
  return l.type == LayerType::Vector && !l.is_gradient();
}

static bool becomes_raster(const Layer &l)
{
  return plain_vector(l) || l.is_media();
}

static bool becomes_vector(const Layer &l)
{
  return l.is_raster() || l.is_media();
}

/* --- What a Media layer shows. --- */

/* Its picture now, with its Greyscale and Tint, placed by its Fit. False, saying why. */
static bool media_picture(const Document &doc, const Layer &layer, TracePicture &r_picture, std::string &r_why)
{
  const MediaShown shown = media_shown_at(doc, layer, doc.frame_current);
  if (!shown.clip) {
    r_why = "no clip shows on this frame";
    return false;
  }
  const MediaInfo info = media_clip_info(*shown.clip);
  if (info.kind == MediaKind::Audio) {
    r_why = "its clip is only sound";
    return false;
  }
  const MediaFramePtr frame = media_frame(media_clip_file(*shown.clip), shown.clip->sequence, shown.seconds, true);
  if (!frame || frame->rgba.empty()) {
    r_why = "its file can't be read";
    return false;
  }
  const int w = frame->width, h = frame->height;
  r_picture.w = w;
  r_picture.h = h;
  float2 q[4];
  media_quad(doc, layer, info.source_width > 0 ? info.source_width : w, info.source_height > 0 ? info.source_height : h, q);
  r_picture.origin = q[0];
  r_picture.pixel = {(q[2].x - q[0].x) / float(w), (q[2].y - q[0].y) / float(h)};
  r_picture.rgba.resize(size_t(w) * size_t(h) * 4);
  const MediaSettings &m = layer.media;
  const bool plain = !m.greyscale && m.tint_amount == 0.0f;
  const float tint[3] = {m.tint.r, m.tint.g, m.tint.b};
  for (int y = 0; y < h; y++) {
    const uint8_t *from = &frame->rgba[size_t(h - 1 - y) * size_t(w) * 4];
    uint8_t *to = &r_picture.rgba[size_t(y) * size_t(w) * 4];
    if (plain) {
      std::copy_n(from, size_t(w) * 4, to);
      continue;
    }
    /* As the media shader draws it. */
    for (int x = 0; x < w; x++, from += 4, to += 4) {
      const float a = float(from[3]) / 255.0f;
      float c[3] = {};
      for (int i = 0; i < 3 && a > 0.0f; i++) {
        c[i] = float(from[i]) / 255.0f / a;
      }
      const float l = 0.299f * c[0] + 0.587f * c[1] + 0.114f * c[2];
      for (int i = 0; i < 3; i++) {
        float v = m.greyscale ? l : c[i];
        v += (tint[i] + (1.0f - tint[i]) * l - v) * m.tint_amount;
        to[i] = uint8_t(std::clamp(v * a, 0.0f, 1.0f) * 255.0f + 0.5f);
      }
      to[3] = from[3];
    }
  }
  return true;
}

/* A picture as a raster layer's: its bottom left pixel at (x0, y0), each of its pixels `times` by `times`. */
static RasterImage raster_from_pixels(const std::vector<uint8_t> &rgba, int w, int h, int x0, int y0, float pixel_size,
                                      int times = 1)
{
  RasterImage out;
  out.pixel_size = pixel_size;
  const auto floor_tile = [](int v) { return v >= 0 ? v / T : (v - T + 1) / T; };
  std::vector<float> px;
  for (int ty = floor_tile(y0); ty <= floor_tile(y0 + h * times - 1); ty++) {
    for (int tx = floor_tile(x0); tx <= floor_tile(x0 + w * times - 1); tx++) {
      px.assign(size_t(T) * T * 4, 0.0f);
      const int bx = tx * T - x0, by = ty * T - y0;
      for (int y = std::max(0, -by); y < std::min(T, h * times - by); y++) {
        for (int x = std::max(0, -bx); x < std::min(T, w * times - bx); x++) {
          const uint8_t *q = &rgba[(size_t((by + y) / times) * size_t(w) + size_t((bx + x) / times)) * 4];
          for (int c = 0; c < 4; c++) {
            px[(size_t(y) * T + size_t(x)) * 4 + size_t(c)] = float(q[c]) / 255.0f;
          }
        }
      }
      if (RasterTilePtr tile = raster_tile_make(px.data())) {
        out.tiles[raster_tile_key(tx, ty)] = std::move(tile);
      }
    }
  }
  return out;
}

static RasterImage raster_from_picture(const Document &doc, TracePicture p)
{
  /* A raster layer's pixels are square: one stretched out of shape is drawn again over the finer way's. */
  float fine = std::min(p.pixel.x, p.pixel.y);
  const float most = std::max(p.pixel.x, p.pixel.y);
  if (most > fine * 1.005f) {
    /* Whole pixels that end where it does, or within a document pixel. */
    const auto off = [](float length, float pixel) { return std::abs(std::round(length / pixel) * pixel - length); };
    const float close = 2.0f / float(std::max(doc.height, 1));
    while (fine > close && (off(p.pixel.x * float(p.w), fine) > close || off(p.pixel.y * float(p.h), fine) > close)) {
      fine *= 0.5f;
    }
    const int w = std::max(int(std::lround(p.pixel.x * float(p.w) / fine)), 1);
    const int h = std::max(int(std::lround(p.pixel.y * float(p.h) / fine)), 1);
    std::vector<uint8_t> rgba(size_t(w) * size_t(h) * 4);
    for (int y = 0; y < h; y++) {
      const float v = std::clamp((float(y) + 0.5f) * float(p.h) / float(h) - 0.5f, 0.0f, float(p.h - 1));
      const int y0 = int(v), y1 = std::min(y0 + 1, p.h - 1);
      for (int x = 0; x < w; x++) {
        const float u = std::clamp((float(x) + 0.5f) * float(p.w) / float(w) - 0.5f, 0.0f, float(p.w - 1));
        const int x0 = int(u), x1 = std::min(x0 + 1, p.w - 1);
        for (int c = 0; c < 4; c++) {
          const auto at = [&](int i, int j) {
            return float(p.rgba[(size_t(j) * size_t(p.w) + size_t(i)) * 4 + size_t(c)]);
          };
          const float a = at(x0, y0) + (at(x1, y0) - at(x0, y0)) * (u - float(x0));
          const float b = at(x0, y1) + (at(x1, y1) - at(x0, y1)) * (u - float(x0));
          rgba[(size_t(y) * size_t(w) + size_t(x)) * 4 + size_t(c)] = uint8_t(a + (b - a) * (v - float(y0)) + 0.5f);
        }
      }
    }
    p.rgba = std::move(rgba);
    p.w = w;
    p.h = h;
  }
  /* Its pixels on the layer's, whose corners run through the layer's origin: an odd side's middle pixel doesn't, so it
   * sits half a pixel off, unless that would show, when every pixel is two by two. */
  const bool odd = p.w % 2 || p.h % 2;
  const int times = odd && fine * 0.25f * float(doc.height) > 0.5f ? 2 : 1;
  const float size = fine / float(times);
  return raster_from_pixels(p.rgba, p.w, p.h, int(std::floor(p.origin.x / size + 0.5f)),
                            int(std::floor(p.origin.y / size + 0.5f)), size, times);
}

/* --- A vector layer, drawn. --- */

/* Its setup drawing (with its modifiers, and what bends it there) in the layer's own space, at the camera's resolution.
 * False, saying why. */
static bool vector_picture(const Context &C, const Document &doc, uint64_t id, RasterImage &r_image, std::string &r_why)
{
  if (!C.wm || C.wm->background) {
    r_why = "it can't be drawn without OpenGL";
    return false;
  }
  Document copy = doc;
  if (copy.frame_current != 0) {
    animation_record(copy);
    copy.frame_current = 0;
    animation_evaluate(copy, 0);
  }
  const Layer &layer = *layer_find(copy, id);
  const float ps = raster_pixel_size_for(copy, raster_camera_resolution(copy, layer));
  const Transform2D world = layer_world_transform(copy, id);
  if (std::abs(world.a * world.d - world.b * world.c) < 1e-12f) {
    r_why = "it is scaled to nothing";
    return false;
  }
  /* Only itself: nothing around it fades, masks or hides it here, as they still will. Its own Shape Masks are the
   * exception: a raster layer can't take them, so they're baked into its pixels (its Alpha Masks stay live). */
  for (const Layer *other : document_layers_flat(copy)) {
    if (other->id != id) {
      std::erase_if(layer_find(copy, other->id)->modifiers,
                    [](const Modifier &m) { return m.type == ModifierType::Boolean; });
    }
  }
  for (Layer *l = layer_find(copy, id); l; l = layer_parent(copy, l->id)) {
    l->opacity = 1.0f;
    l->blend_mode = 0;
    if (l->id == id) {
      std::erase_if(l->masks, [](const LayerMask &m) { return m.kind != MaskKind::Shape; });
    }
    else {
      l->masks.clear();
    }
    l->clip_to_below = false;
    l->visible = l->render_visible = true;
    l->edit_out = l->switched_out = false;
  }
  document_touch_all(copy);
  static SceneRenderer *kept = new SceneRenderer();
  SceneRenderer &renderer = *kept;
  renderer.set_show_guides(true);
  renderer.set_local_view(copy, {id});
  renderer.set_force_shown(copy, id);
  const Transform2D to_layer = world.inverted();
  const Transform2D to_pixels = Transform2D::scaling({1.0f / ps, 1.0f / ps}) * to_layer;
  if (renderer.render(copy, 64, 64, to_pixels, copy.render_quality, copy.render_samples) == 0) {
    r_why = "it can't be drawn without OpenGL";
    return false;
  }
  float2 lo, hi;
  r_image = RasterImage();
  r_image.pixel_size = ps;
  if (!renderer.content_bounds(copy, &lo, &hi) || lo.x > hi.x) {
    return true;
  }
  float2 plo(1e30f, 1e30f), phi(-1e30f, -1e30f);
  for (const float2 c : {lo, hi, float2(lo.x, hi.y), float2(hi.x, lo.y)}) {
    const float2 p = to_pixels.apply(c);
    plo = float2(std::min(plo.x, p.x), std::min(plo.y, p.y));
    phi = float2(std::max(phi.x, p.x), std::max(phi.y, p.y));
  }
  if (!(phi.x - plo.x < float(CONVERT_MOST) && phi.y - plo.y < float(CONVERT_MOST) && std::abs(plo.x) < 1e8f &&
        std::abs(plo.y) < 1e8f))
  {
    r_why = "it is too big";
    return false;
  }
  const auto tile_of = [](float v) { return int(std::floor(v / float(T))); };
  const int tx0 = tile_of(plo.x - 1.0f), ty0 = tile_of(plo.y - 1.0f), tx1 = tile_of(phi.x + 1.0f),
            ty1 = tile_of(phi.y + 1.0f);
  constexpr int AT_ONCE = 8;
  for (int ty = ty0; ty <= ty1; ty += AT_ONCE) {
    for (int tx = tx0; tx <= tx1; tx += AT_ONCE) {
      const int w = std::min(tx1 - tx + 1, AT_ONCE) * T, h = std::min(ty1 - ty + 1, AT_ONCE) * T;
      Transform2D here = to_pixels;
      here.tx -= float(tx * T);
      here.ty -= float(ty * T);
      std::vector<uint8_t> rgba;
      int rw = 0, rh = 0;
      if (renderer.render(copy, w, h, here, copy.render_quality, copy.render_samples) == 0 ||
          !renderer.read_pixels(rgba, &rw, &rh) || rw != w || rh != h)
      {
        r_why = "it can't be drawn at that size";
        return false;
      }
      for (int y = 0; y < h / 2; y++) {
        std::swap_ranges(rgba.begin() + int64_t(y) * w * 4, rgba.begin() + int64_t(y + 1) * w * 4,
                         rgba.begin() + int64_t(h - 1 - y) * w * 4);
      }
      r_image.tiles.merge(raster_from_pixels(rgba, w, h, tx * T, ty * T, ps).tiles);
    }
  }
  return true;
}

/* --- The layer itself. --- */

static std::string listed(const std::vector<std::string> &items)
{
  std::string out;
  for (size_t i = 0; i < items.size(); i++) {
    out += (i == 0 ? "" : i + 1 == items.size() ? " and " : ", ") + items[i];
  }
  return out;
}

/* What of a layer the conversion lets go of: said, not asked. */
static std::vector<std::string> let_go(const Document &doc, const Layer &layer, LayerType to)
{
  std::vector<std::string> gone;
  if (layer.is_media()) {
    const MediaShown shown = media_shown_at(doc, layer, doc.frame_current);
    const size_t others = layer.media.clips.size() - (shown.clip ? 1 : 0);
    if (others > 0) {
      gone.push_back(std::to_string(others) + (others == 1 ? " other clip" : " other clips"));
    }
    if (shown.clip) {
      const MediaInfo info = media_clip_info(*shown.clip);
      if (info.kind == MediaKind::Video || info.kind == MediaKind::Sequence) {
        gone.push_back("its other frames");
      }
    }
    if (std::any_of(layer.media.clips.begin(), layer.media.clips.end(),
                    [](const MediaClip &c) { return media_clip_info(c).has_audio; }))
    {
      gone.push_back("its sound");
    }
  }
  if (layer.type == LayerType::Vector && to == LayerType::Raster) {
    const VectorDrawing &d = layer.drawing;
    bool keyed = std::any_of(d.points.begin(), d.points.end(), [](const MeshPoint &p) {
      return p.pos_keys.animated() || p.radius_keys.animated();
    });
    for (const Curve &c : d.curves) {
      for (const CurvePoint &p : c.points) {
        keyed = keyed || p.curvature_keys.animated() || p.handle_in_keys.animated() || p.handle_out_keys.animated();
      }
    }
    if (keyed) {
      gone.push_back("its points' animation");
    }
    if (std::any_of(d.shapes.begin(), d.shapes.end(), [](const Shape &s) { return shape_colors_keyed(s); })) {
      gone.push_back("its colors' animation");
    }
    if (layer_armature(doc, layer.id) && (layer.parent_bone == 0 || layer.points_follow_bone())) {
      const bool weighted = std::any_of(d.points.begin(), d.points.end(),
                                        [](const MeshPoint &p) { return !p.weights.empty(); });
      if (weighted || layer_bends_along_curve(doc, layer)) {
        gone.push_back("its bending with bones");
      }
    }
  }
  return gone;
}

/* The layer to change: itself, or with `keep` a copy above it, the original hidden. */
static Layer &target_layer(Document &doc, uint64_t id, bool keep)
{
  if (!keep) {
    /* Copies that follow its drawing keep what they show. */
    std::vector<uint64_t> ids;
    for (const Layer *l : document_layers_flat(doc)) {
      if (l->reference_source == id || l->id == id) {
        ids.push_back(l->id);
      }
    }
    for (const uint64_t i : ids) {
      reference_break(doc, *layer_find(doc, i));
    }
    return *layer_find(doc, id);
  }
  int index = 0;
  std::vector<Layer> *container = layer_container(doc, id, &index);
  std::map<uint64_t, uint64_t> remap;
  Layer copy = layer_copy_with_new_ids(doc, (*container)[size_t(index)], &remap);
  copy.name = document_layer_unique_name(doc, copy.name);
  const uint64_t copy_id = copy.id;
  (*container)[size_t(index)].visible = false;
  layer_touch((*container)[size_t(index)]);
  container->insert(container->begin() + index, std::move(copy));
  drivers_copy_for_layers(doc, remap);
  Layer &out = *layer_find(doc, copy_id);
  reference_break(doc, out);
  return out;
}

/* `layer` made the other kind, with what it was let go. */
static void become(Layer &layer, LayerType type)
{
  const bool media = layer.is_media();
  layer.type = type;
  layer.drawing = VectorDrawing();
  layer.modifiers.clear();
  layer.media = MediaSettings();
  layer.raster = RasterImage();
  if (media) {
    /* A Media layer is a guide to start with: what it became is the drawing's own. */
    layer.render_visible = true;
  }
  if (type == LayerType::Raster && layer.parent_bone != 0) {
    /* It has no points to bend: it goes with its bone as a whole. */
    layer.parent_bone_points = false;
  }
  layer_touch(layer);
}

/* Converts every layer of the kind: `make(layer, why)` works out the new contents and gives what puts them in (null:
 * it can't, saying why). */
static OpStatus convert(Context &C, bool (*kind)(const Layer &), LayerType type, bool keep,
                        const std::function<std::function<void(Layer &)>(const Layer &, std::string &)> &make)
{
  Document &doc = *C.document;
  const std::vector<uint64_t> ids = to_convert(doc, kind);
  const uint64_t active = doc.active_layer;
  references_capture(doc);
  /* All worked out from the document as it is, then changed. */
  std::vector<std::pair<uint64_t, std::function<void(Layer &)>>> made;
  std::vector<std::string> failed, lost;
  for (const uint64_t id : ids) {
    const Layer &layer = *layer_find(doc, id);
    std::string why;
    if (layer.locked) {
      why = "it is locked";
    }
    else if (layer.frame_by_frame) {
      why = "its Frame by Frame drawings can't be converted together: Convert To Switch first, then its layers";
    }
    else if (auto put = make(layer, why)) {
      made.emplace_back(id, std::move(put));
      continue;
    }
    failed.push_back(layer.name + ": " + why);
  }
  for (const std::string &f : failed) {
    report_banner(ReportType::Warning, f);
  }
  if (made.empty()) {
    return OpStatus::Cancelled;
  }
  uint64_t now_active = 0;
  std::vector<uint64_t> results;
  for (auto &[id, put] : made) {
    if (!keep) {
      const Layer &was = *layer_find(doc, id);
      const std::vector<std::string> gone = let_go(doc, was, type);
      if (!gone.empty()) {
        lost.push_back(was.name + ": " + listed(gone) + (gone.size() == 1 && gone[0].back() != 's' ? " was" : " were") +
                       " let go");
      }
    }
    if (!keep && type == LayerType::Raster && layer_find(doc, id)->has_drawing()) {
      std::vector<std::string> masked;
      for (const Layer *l : document_layers_flat(doc)) {
        for (const LayerMask &mask : layer_mask_cards(doc, *l)) {
          const std::vector<uint64_t> named = mask_card_layers(mask);
          /* (Named itself, or in a group that is.) */
          bool in = false;
          for (const Layer *at = layer_find(doc, id); at && !in; at = layer_parent(doc, at->id)) {
            in = std::find(named.begin(), named.end(), at->id) != named.end();
          }
          if (in) {
            masked.push_back(l->name);
            break;
          }
        }
      }
      if (!masked.empty()) {
        lost.push_back(layer_find(doc, id)->name + " no longer masks in " + listed(masked) +
                       "'s Shape Masks: those mask with vector layers only (an Alpha Mask can use it)");
      }
      std::vector<std::string> taken;
      for (const Layer *l : document_layers_flat(doc)) {
        const bool in = std::any_of(l->modifiers.begin(), l->modifiers.end(), [&](const Modifier &m) {
          return std::any_of(m.merge_targets.begin(), m.merge_targets.end(),
                             [&](const MergeTarget &t) { return t.layer == id; });
        });
        if (in && l->id != id) {
          taken.push_back(l->name);
        }
      }
      if (!taken.empty()) {
        lost.push_back(layer_find(doc, id)->name + " no longer takes part in " + listed(taken) +
                       "'s Boolean: those work with vector layers only");
      }
    }
    Layer &layer = target_layer(doc, id, keep);
    const bool had_drawing = layer.has_drawing();
    become(layer, type);
    put(layer);
    /* A raster layer takes Alpha Masks only: its Shape Masks were baked into its pixels as it was drawn. */
    if (type == LayerType::Raster && had_drawing &&
        std::erase_if(layer.masks, [](const LayerMask &m) { return m.kind == MaskKind::Shape; }) > 0)
    {
      lost.push_back(layer.name + ": its Shape Masks are baked into its pixels, as they were on the setup frame" +
                     (layer.masks.empty() ? std::string() : "; its Alpha Masks stay"));
    }
    layer_touch(layer);
    results.push_back(layer.id);
    if (id == active) {
      now_active = layer.id;
    }
  }
  for (const Layer *l : document_layers_flat(doc)) {
    layer_find(doc, l->id)->selected = false;
  }
  for (const uint64_t id : results) {
    layer_find(doc, id)->selected = results.size() > 1 && id != now_active;
  }
  doc.active_layer = now_active ? now_active : results.front();
  references_build(doc);
  for (const std::string &l : lost) {
    report_banner(ReportType::Info, l);
  }
  return OpStatus::Finished;
}

static OpProperty keep_property()
{
  return op_bool_property("keep_original", "Keep Original",
                          "Make a new layer and hide this one; off, this layer changes", "0");
}

static std::string number(float v)
{
  char text[32];
  std::snprintf(text, sizeof(text), "%g", double(v));
  return text;
}

void layer_convert_operators_register()
{
  {
    OperatorType ot;
    ot.idname = "layer.convert_to_raster";
    ot.name = "Convert to Raster";
    ot.description =
        "Turn the active and picked vector and media layers into raster layers";
    ot.flag = OPTYPE_REGISTER | OPTYPE_UNDO;
    ot.poll = [](Context &C) { return C.document && !to_convert(*C.document, becomes_raster).empty(); };
    ot.exec = [](Context &C) {
      const Document &doc = *C.document;
      const bool keep = op_arg_bool(C, "keep_original");
      return convert(C, becomes_raster, LayerType::Raster, keep,
                     [&C, &doc](const Layer &layer, std::string &why) -> std::function<void(Layer &)> {
                       auto image = std::make_shared<RasterImage>();
                       if (layer.is_media()) {
                         TracePicture picture;
                         if (!media_picture(doc, layer, picture, why)) {
                           return nullptr;
                         }
                         *image = raster_from_picture(doc, std::move(picture));
                       }
                       else if (!vector_picture(C, doc, layer.id, *image, why)) {
                         return nullptr;
                       }
                       return [image](Layer &to) { to.raster = *image; };
                     });
    };
    ot.props = {keep_property()};
    operators().add(std::move(ot));
  }
  {
    OperatorType ot;
    ot.idname = "layer.trace_to_vector";
    ot.name = "Trace to Vector";
    ot.description =
        "Trace the active and picked raster and media layers into vector layers";
    ot.flag = OPTYPE_REGISTER | OPTYPE_UNDO;
    ot.poll = [](Context &C) { return C.document && !to_convert(*C.document, becomes_vector).empty(); };
    ot.exec = [](Context &C) {
      const Document &doc = *C.document;
      const bool keep = op_arg_bool(C, "keep_original");
      const std::string by = op_arg(C, "trace_by");
      if (!by.empty() && by != "OPACITY" && by != "DARKNESS") {
        report(ReportType::Error, "Unknown trace_by '" + by + "'");
        return OpStatus::Cancelled;
      }
      TraceSettings settings;
      settings.threshold = std::clamp(op_arg_float(C, "threshold", settings.threshold), 1.0f, 99.0f);
      settings.smoothness = std::clamp(op_arg_float(C, "smoothness", settings.smoothness), 0.0f, 100.0f);
      settings.specks = std::clamp(op_arg_int(C, "specks", settings.specks), 0, 100000);
      op_arg_used(C, "threshold", number(settings.threshold));
      op_arg_used(C, "smoothness", number(settings.smoothness));
      op_arg_used(C, "specks", std::to_string(settings.specks));
      const Style &style = C.wm->tool_settings.style;
      TraceBy used = by == "DARKNESS" ? TraceBy::Darkness : TraceBy::Opacity;
      const OpStatus status = convert(
          C, becomes_vector, LayerType::Vector, keep,
          [&](const Layer &layer, std::string &why) -> std::function<void(Layer &)> {
            TracePicture picture;
            bool too_big = false;
            if (layer.is_media()) {
              if (!media_picture(doc, layer, picture, why)) {
                return nullptr;
              }
            }
            else {
              picture = trace_picture(layer.raster, &too_big);
            }
            if (picture.empty()) {
              why = too_big ? "it is too big to trace" : "nothing is painted on it";
              return nullptr;
            }
            TraceSettings s = settings;
            s.by = !by.empty() ? used : trace_paper(picture) ? TraceBy::Darkness : TraceBy::Opacity;
            if (layer.id == doc.active_layer || by.empty()) {
              used = s.by;
            }
            auto drawing = std::make_shared<VectorDrawing>();
            int left_out = 0, specks = 0;
            const int made = trace_shapes(picture, s, style, *drawing, &left_out, &specks);
            if (left_out > 0) {
              report_banner(ReportType::Warning, layer.name + ": only its biggest outlines were traced, " +
                                                     std::to_string(left_out) +
                                                     " left out; raise Ignore Specks for fewer");
            }
            if (made == 0 && specks > 0) {
              report_banner(ReportType::Warning, layer.name + ": nothing is " + std::to_string(s.specks) +
                                                     " pixels or more; lower Ignore Specks");
            }
            else if (made == 0) {
              report_banner(ReportType::Warning, layer.name + ": nothing is " + number(s.threshold) + "% " +
                                                     (s.by == TraceBy::Darkness ? "dark" : "solid") +
                                                     "; lower the Threshold");
            }
            return [drawing](Layer &to) { to.drawing = *drawing; };
          });
      op_arg_used(C, "trace_by", used == TraceBy::Darkness ? "DARKNESS" : "OPACITY");
      return status;
    };
    OpProperty by;
    by.name = "trace_by";
    by.label = "Trace By";
    by.description = "What counts as painted: opacity, or darkness for drawings on paper";
    by.fallback = "OPACITY";
    by.items = {{"OPACITY", "Opacity"}, {"DARKNESS", "Darkness"}};
    by.expand = true;
    OpProperty specks;
    specks.name = "specks";
    specks.label = "Ignore Specks";
    specks.description = "Leave out areas and holes of fewer pixels than this";
    specks.kind = OpProperty::Kind::Int;
    specks.fallback = "10";
    specks.min = 0.0f;
    specks.max = 1000.0f;
    specks.step = 1.0f;
    ot.props = {by,
                op_float_property("threshold", "Threshold", "How solid (or dark) paint must be to count, in percent", "50",
                                  1.0f, 99.0f, 0.25f),
                op_float_property("smoothness", "Smoothness",
                                  "How far the curves may be off the edge: more is fewer points", "50", 0.0f, 100.0f, 0.25f),
                specks, keep_property()};
    operators().add(std::move(ot));
  }
}

}  // namespace oanim
