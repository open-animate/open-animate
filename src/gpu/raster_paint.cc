#include "gpu/raster_paint.hh"

#include <algorithm>
#include <cmath>
#include <map>
#include <utility>

#include "anim/timing_curve.hh"
#include "assets/brushes.hh"
#include "core/parallel.hh"
#include "core/profile.hh"
#include "gpu/line_art.hh"
#include "gpu/scene_renderer.hh"
#include "gpu/traced_line.hh"
#include "gpu/traced_stroke.hh"
#include "data/camera.hh"
#include "data/document.hh"
#include "data/layer.hh"
#include "data/raster_mask.hh"
#include "data/vector.hh"
#include "data/wobble_filter.hh"

namespace oanim {

static constexpr int T = RASTER_TILE;

void raster_stroke_begin(RasterStroke &stroke, const Layer &layer, bool erase)
{
  stroke = RasterStroke();
  stroke.active = true;
  stroke.erase = erase;
  stroke.layer = layer.id;
  stroke.before = layer.raster;
}

/* A picture's pixels, tile by tile as floats, written into and made tiles at the end. */
static int raster_tile_of(int64_t pixel)
{
  return int(pixel >= 0 ? pixel / T : (pixel - T + 1) / T);
}

bool layer_seen(const Document &doc, const Layer &layer, float *r_opacity)
{
  float opacity = layer.opacity;
  if (!layer.shown()) {
    return false;
  }
  for (const Layer *g = layer_parent(const_cast<Document &>(doc), layer.id); g;
       g = layer_parent(const_cast<Document &>(doc), g->id))
  {
    if (!g->shown()) {
      return false;
    }
    opacity *= g->opacity;
  }
  *r_opacity = std::clamp(opacity, 0.0f, 1.0f);
  return true;
}

bool paint_window(const Document &doc, const Transform2D &to_pixels, int64_t most, PaintWindow *r_window)
{
  const float half_w = float(std::max(doc.width, 1)) / float(std::max(doc.height, 1));
  float2 camera[4];
  camera_frame_corners(doc, camera);
  const float2 middle = (camera[0] + camera[2]) * 0.5f;
  /* The camera's frame so many times its size, and with `middle_too` the document's own. */
  const auto fit = [&](float size, bool middle_too, float2 *r_lo, float2 *r_hi) {
    float2 lo(1e30f, 1e30f), hi(-1e30f, -1e30f);
    for (int k = 0; k < (middle_too ? 8 : 4); k++) {
      const float2 corner = k < 4 ? middle + (camera[k] - middle) * size :
                                    float2(k == 4 || k == 7 ? -half_w : half_w, k < 6 ? -1.0f : 1.0f) * size;
      const float2 p = to_pixels.apply(corner);
      if (!(std::abs(p.x) < 1e9f && std::abs(p.y) < 1e9f)) {
        return false;
      }
      lo = float2(std::min(lo.x, p.x), std::min(lo.y, p.y));
      hi = float2(std::max(hi.x, p.x), std::max(hi.y, p.y));
    }
    *r_lo = lo;
    *r_hi = hi;
    return lo.x < hi.x && lo.y < hi.y;
  };
  float2 lo, hi;
  int64_t w = 0, h = 0;
  /* The first that isn't too many pixels, or what of the camera's frame lies nearest its middle. */
  for (const auto &[size, middle_too] : {std::pair(1.5f, true), std::pair(1.5f, false), std::pair(1.0f, false)}) {
    if (!fit(size, middle_too, &lo, &hi)) {
      if (middle_too) {
        continue;
      }
      return false;
    }
    r_window->x0 = int64_t(std::floor(lo.x));
    r_window->y0 = int64_t(std::floor(lo.y));
    w = int64_t(std::ceil(hi.x)) - r_window->x0;
    h = int64_t(std::ceil(hi.y)) - r_window->y0;
    if (w <= most && h <= most && w * h <= PAINT_WINDOW_MOST) {
      break;
    }
  }
  const int64_t cut_w = std::min(w, most), cut_h = std::min({h, most, PAINT_WINDOW_MOST / cut_w});
  r_window->x0 += (w - cut_w) / 2;
  r_window->y0 += (h - cut_h) / 2;
  r_window->w = int(cut_w);
  r_window->h = int(cut_h);
  return true;
}

std::shared_ptr<const RasterImage> raster_layers_seen(const Document &doc, const Layer &painted, const RasterImage &own,
                                                      bool gpu)
{
  OANIM_PROFILE("raster_layers_seen");
  const float ps = std::max(own.pixel_size, 1e-9f);
  const Transform2D to_pixels = Transform2D::scaling({1.0f / ps, 1.0f / ps}) *
                                layer_world_transform(doc, painted.id).inverted();
  PaintWindow window;
  if (!paint_window(doc, to_pixels, 8192, &window)) {
    return nullptr;
  }
  const int64_t x0 = window.x0, y0 = window.y0;
  const int w = window.w, h = window.h;

  /* On the GPU: the document rendered as the viewport shows it (no guides), the layer's pixel (i, j) on the render's
   * (i - x0, j - y0) from its bottom left. */
  static SceneRenderer *renderer = new SceneRenderer();
  renderer->set_show_guides(false);
  const Transform2D to_render = Transform2D{1.0f, 0.0f, 0.0f, 1.0f, -float(x0), -float(y0)} * to_pixels;
  std::vector<uint8_t> rgba;
  int rw = 0, rh = 0;
  std::vector<float> laid;
  if (!(gpu && renderer->render(doc, w, h, to_render, 8, 4) != 0 && renderer->read_pixels(rgba, &rw, &rh) && rw == w &&
        rh == h))
  {
    /* Without one: the shown raster layers laid over each other at their opacities, bottom first, each read at the
     * pixel under this one's middle. */
    rgba.clear();
    laid.assign(size_t(w) * size_t(h) * 4, 0.0f);
    const std::vector<const Layer *> flat = document_layers_flat(doc);
    for (auto it = flat.rbegin(); it != flat.rend(); ++it) {
      const Layer &l = **it;
      float opacity = 1.0f;
      if (!l.is_raster() || !layer_seen(doc, l, &opacity) || opacity <= 0.0f) {
        continue;
      }
      const RasterImage &picture = l.id == painted.id ? own : l.raster;
      if (picture.tiles.empty()) {
        continue;
      }
      const float its_ps = std::max(picture.pixel_size, 1e-9f);
      const Transform2D to_its = Transform2D::scaling({1.0f / its_ps, 1.0f / its_ps}) *
                                 layer_relative_transform(doc, l.id, painted.id) * Transform2D::scaling({ps, ps});
      int64_t cached = INT64_MIN;
      const RasterTile *tile = nullptr;
      std::vector<float> px(size_t(RASTER_TILE) * RASTER_TILE * 4);
      for (int j = 0; j < h; j++) {
        for (int i = 0; i < w; i++) {
          const float2 p = to_its.apply(float2(float(x0 + i) + 0.5f, float(y0 + j) + 0.5f));
          const int64_t sx = int64_t(std::floor(p.x)), sy = int64_t(std::floor(p.y));
          const int tx = int(sx >= 0 ? sx / T : (sx - T + 1) / T), ty = int(sy >= 0 ? sy / T : (sy - T + 1) / T);
          const int64_t key = raster_tile_key(tx, ty);
          if (key != cached) {
            cached = key;
            const auto found = picture.tiles.find(key);
            tile = found != picture.tiles.end() ? found->second.get() : nullptr;
            if (tile) {
              raster_tile_floats(*tile, px.data());
            }
          }
          if (!tile) {
            continue;
          }
          const float *q = &px[(size_t(sy - int64_t(ty) * T) * size_t(T) + size_t(sx - int64_t(tx) * T)) * 4];
          const float a = q[3] * opacity;
          if (a <= 0.0f) {
            continue;
          }
          float *o = &laid[(size_t(j) * size_t(w) + size_t(i)) * 4];
          for (int c = 0; c < 4; c++) {
            o[c] = q[c] * opacity + o[c] * (1.0f - a);
          }
        }
      }
    }
  }
  /* Its own pixels past the window: there it takes up only its own. */
  auto image = std::make_shared<RasterImage>();
  image->pixel_size = own.pixel_size;
  std::vector<int64_t> keys;
  for (int ty = raster_tile_of(y0); ty <= raster_tile_of(y0 + h - 1); ty++) {
    for (int tx = raster_tile_of(x0); tx <= raster_tile_of(x0 + w - 1); tx++) {
      keys.push_back(raster_tile_key(tx, ty));
    }
  }
  std::vector<RasterTilePtr> made(keys.size());
  parallel_for(keys.size(), 4, [&](size_t begin, size_t end) {
    std::vector<float> px(size_t(T) * T * 4);
    for (size_t k = begin; k < end; k++) {
      const int64_t left = int64_t(raster_tile_x(keys[k])) * T - x0, bottom = int64_t(raster_tile_y(keys[k])) * T - y0;
      const auto found = own.tiles.find(keys[k]);
      const bool whole = left >= 0 && bottom >= 0 && left + T <= w && bottom + T <= h;
      if (!whole && found != own.tiles.end()) {
        raster_tile_floats(*found->second, px.data());
      }
      else {
        std::fill(px.begin(), px.end(), 0.0f);
      }
      for (int64_t j = std::max<int64_t>(bottom, 0); j < std::min<int64_t>(bottom + T, h); j++) {
        for (int64_t i = std::max<int64_t>(left, 0); i < std::min<int64_t>(left + T, w); i++) {
          float *o = &px[(size_t(j - bottom) * T + size_t(i - left)) * 4];
          if (!laid.empty()) {
            std::copy_n(&laid[(size_t(j) * size_t(w) + size_t(i)) * 4], 4, o);
            continue;
          }
          const uint8_t *q = &rgba[(size_t(h - 1 - j) * size_t(w) + size_t(i)) * 4];
          for (int c = 0; c < 4; c++) {
            o[c] = q[3] ? float(q[c]) / 255.0f : 0.0f;
          }
        }
      }
      made[k] = raster_tile_make(px.data());
    }
  });
  image->tiles = own.tiles;
  for (size_t k = 0; k < keys.size(); k++) {
    if (made[k]) {
      image->tiles[keys[k]] = std::move(made[k]);
    }
    else {
      image->tiles.erase(keys[k]);
    }
  }
  return image;
}

void raster_stroke_sample(RasterStroke &stroke, const Document &doc, const Layer &layer, const BrushSettings &brush,
                          bool gpu)
{
  stroke.sample = brush.raster_all_layers && brush_wet_mode(brush) != 0 && !stroke.erase ?
                      raster_layers_seen(doc, layer, stroke.before, gpu) :
                      nullptr;
}

void raster_stroke_line_art(RasterStroke &stroke, const Document &doc, const Layer &layer, bool inside)
{
  stroke.line_art = inside ? line_art_walls(doc, layer, stroke.before, stroke.before.pixel_size, doc.camera.position) :
                             nullptr;
}

void raster_stroke_selection(RasterStroke &stroke, const Document &doc, const Layer &layer)
{
  stroke.clip = raster_clip(doc, layer);
}

struct RasterMirror {
  /* The stroke on the picture turned over, and that picture; and the stroke's own, apart from its image. */
  RasterStroke turned;
  Layer turned_layer, own_layer;
  /* The tiles put together last time, by their places in the layer: what they were made of, still good while it is. */
  struct Joined {
    RasterTilePtr own, turned, made;
  };
  std::map<int64_t, Joined> joined;
};

/* A tile's pixels the other way round across: pixel x of the picture goes to -1 - x. */
static RasterTilePtr tile_turned(const RasterTile &tile)
{
  std::vector<uint16_t> out(tile.rgba.size());
  for (int y = 0; y < T; y++) {
    for (int x = 0; x < T; x++) {
      std::copy_n(&tile.rgba[(size_t(y) * T + size_t(x)) * 4], 4, &out[(size_t(y) * T + size_t(T - 1 - x)) * 4]);
    }
  }
  return raster_tile_from_halves(std::move(out));
}

static int64_t key_turned(int64_t key)
{
  return raster_tile_key(-1 - raster_tile_x(key), raster_tile_y(key));
}

static RasterImage image_turned(const RasterImage &image)
{
  RasterImage out = image;
  out.tiles.clear();
  std::vector<std::pair<int64_t, RasterTilePtr>> tiles(image.tiles.begin(), image.tiles.end());
  parallel_for(tiles.size(), 1, [&](size_t begin, size_t end) {
    for (size_t i = begin; i < end; i++) {
      tiles[i] = {key_turned(tiles[i].first), tile_turned(*tiles[i].second)};
    }
  });
  for (auto &[key, tile] : tiles) {
    if (tile) {
      out.tiles.emplace(key, std::move(tile));
    }
  }
  return out;
}

void raster_stroke_mirror(RasterStroke &stroke, const Layer &layer)
{
  if (!layer.mirror_x) {
    return;
  }
  stroke.mirror = std::make_shared<RasterMirror>();
  RasterMirror &m = *stroke.mirror;
  RasterStroke &turned = m.turned;
  turned.active = true;
  turned.erase = stroke.erase;
  turned.layer = stroke.layer;
  turned.before = image_turned(stroke.before);
  if (stroke.sample) {
    turned.sample = std::make_shared<RasterImage>(image_turned(*stroke.sample));
  }
  if (stroke.clip) {
    auto clip = std::make_shared<RasterClip>(*stroke.clip);
    clip->to_mask = clip->to_mask * Transform2D::scaling({-1.0f, 1.0f});
    turned.clip = std::move(clip);
  }
  if (stroke.line_art) {
    auto walls = std::make_shared<LineArtWalls>(*stroke.line_art);
    walls->x0 = -(walls->x0 + walls->w);
    for (int y = 0; y < walls->h; y++) {
      const auto row = walls->wall.begin() + ptrdiff_t(size_t(y) * size_t(walls->w));
      std::reverse(row, row + walls->w);
    }
    turned.line_art = std::move(walls);
  }
  /* The same layer to the stroke (its random numbers go by its id), with nothing but the picture. */
  for (Layer *l : {&m.turned_layer, &m.own_layer}) {
    l->id = layer.id;
    l->type = layer.type;
  }
  m.turned_layer.raster = turned.before;
  m.own_layer.raster = stroke.before;
}

/* How much a pixel changed from `was` (all three premultiplied RGBA). */
static float pixel_change(const uint16_t *now, const uint16_t *was)
{
  float sum = 0.0f;
  for (int c = 0; c < 4; c++) {
    sum += std::abs(raster_float(now[c]) - (was ? raster_float(was[c]) : 0.0f));
  }
  return sum;
}

bool raster_stroke_paint_mirrored(RasterStroke &stroke, Layer &layer,
                                  const std::function<bool(RasterStroke &, Layer &)> &paint)
{
  RasterMirror &m = *stroke.mirror;
  const bool other = paint(m.turned, m.turned_layer);
  const bool own = paint(stroke, m.own_layer);
  stroke.last_pixels += m.turned.last_pixels;
  if (!other && !own) {
    return false;
  }
  const auto find = [](const RasterImage &image, int64_t key) {
    const auto it = image.tiles.find(key);
    return it != image.tiles.end() ? it->second : RasterTilePtr();
  };
  /* The tiles either of them changed since the stroke began. */
  std::map<int64_t, RasterMirror::Joined> wanted;
  const auto changed = [&](const RasterImage &now, const RasterImage &was, bool turned) {
    const auto add = [&](int64_t key) {
      if (find(now, key) != find(was, key)) {
        wanted.emplace(turned ? key_turned(key) : key, RasterMirror::Joined());
      }
    };
    for (const auto &[key, tile] : now.tiles) {
      add(key);
    }
    for (const auto &[key, tile] : was.tiles) {
      add(key);
    }
  };
  changed(m.own_layer.raster, stroke.before, false);
  changed(m.turned_layer.raster, m.turned.before, true);
  std::vector<std::pair<const int64_t, RasterMirror::Joined> *> make;
  for (auto &entry : wanted) {
    RasterMirror::Joined &j = entry.second;
    j.own = find(m.own_layer.raster, entry.first);
    j.turned = find(m.turned_layer.raster, key_turned(entry.first));
    const auto kept = m.joined.find(entry.first);
    if (kept != m.joined.end() && kept->second.own == j.own && kept->second.turned == j.turned) {
      j.made = kept->second.made;
    }
    else {
      make.push_back(&entry);
    }
  }
  parallel_for(make.size(), 1, [&](size_t begin, size_t end) {
    for (size_t k = begin; k < end; k++) {
      const int64_t key = make[k]->first;
      RasterMirror::Joined &j = make[k]->second;
      const RasterTilePtr was = find(stroke.before, key);
      if (j.turned == find(m.turned.before, key_turned(key))) {
        j.made = j.own;
        continue;
      }
      std::vector<uint16_t> out(size_t(T) * T * 4, 0);
      const uint16_t clear[4] = {0, 0, 0, 0};
      for (int y = 0; y < T; y++) {
        for (int x = 0; x < T; x++) {
          const size_t i = (size_t(y) * T + size_t(x)) * 4, t = (size_t(y) * T + size_t(T - 1 - x)) * 4;
          const uint16_t *a = j.own ? &j.own->rgba[i] : clear, *b = j.turned ? &j.turned->rgba[t] : clear;
          const uint16_t *base = was ? &was->rgba[i] : nullptr;
          std::copy_n(std::equal(a, a + 4, b) || pixel_change(a, base) >= pixel_change(b, base) ? a : b, 4, &out[i]);
        }
      }
      j.made = raster_tile_from_halves(std::move(out));
    }
  });
  bool any = false;
  const auto put = [&](int64_t key, const RasterTilePtr &tile) {
    const auto it = layer.raster.tiles.find(key);
    if (tile == (it != layer.raster.tiles.end() ? it->second : nullptr)) {
      return;
    }
    any = true;
    if (tile) {
      layer.raster.tiles[key] = tile;
    }
    else {
      layer.raster.tiles.erase(it);
    }
  };
  for (const auto &[key, j] : wanted) {
    put(key, j.made);
  }
  /* What only the line's last tail reached. */
  for (const auto &[key, j] : m.joined) {
    if (!wanted.count(key)) {
      put(key, find(stroke.before, key));
    }
  }
  m.joined = std::move(wanted);
  return any;
}

void raster_stroke_end(RasterStroke &stroke, Layer &layer)
{
  if (stroke.active && layer.raster.tiles != stroke.before.tiles) {
    layer.raster.strokes = stroke.before.strokes + 1;
  }
  stroke = RasterStroke();
}

void raster_stroke_start(RasterStroke &stroke, const Document &doc, const Layer &layer, const BrushSettings &brush,
                         bool erase, bool inside_line_art, bool gpu, const Document *shown)
{
  traced_paper_frame_set(float(doc.width) / float(std::max(doc.height, 1)), 2.0f / float(std::max(doc.height, 1)));
  raster_stroke_begin(stroke, layer, erase);
  raster_stroke_selection(stroke, doc, layer);
  const Layer *shown_layer = shown ? layer_find(*shown, layer.id) : nullptr;
  const Document &there = shown_layer ? *shown : doc;
  raster_stroke_line_art(stroke, there, shown_layer ? *shown_layer : layer, inside_line_art);
  raster_stroke_sample(stroke, there, shown_layer ? *shown_layer : layer, brush, gpu);
  raster_stroke_mirror(stroke, layer);
}

bool raster_stroke_paint(RasterStroke &stroke, const Style &style, const InkStroke &ink, const TimingCurve &pressure_curve,
                         bool lifted, Layer &layer)
{
  if (stroke.mirror) {
    return raster_stroke_paint_mirrored(stroke, layer, [&](RasterStroke &part, Layer &on) {
      const std::shared_ptr<RasterMirror> mirror = std::exchange(part.mirror, nullptr);
      const bool painted = raster_stroke_paint(part, style, ink, pressure_curve, lifted, on);
      part.mirror = mirror;
      return painted;
    });
  }
  /* The line through the pen's samples after the brush's own stabilizer, fed as they come. */
  BrushSettings brush = traced_stroke_brush(style.brush, ink);
  brush.stay_inside_line_art = stroke.line_art != nullptr;
  /* (A pen shows by a sample pressed less than fully: one that began at full pressure begins again there, or its start would
   * stay a mouse's.) */
  const bool pen = ink.settings().pen || ink.settings().touch;
  if (!stroke.stabilizer_begun || stroke.stabilizer_pen != pen) {
    stroke.stabilizer.begin(traced_stabilizer_settings(brush, pen));
    stroke.feed = {};
    stroke.stabilizer_begun = true;
    stroke.stabilizer_pen = pen;
  }
  const float pixel = ink.begun_view().pixel;
  std::vector<InkSample> inputs = traced_inputs(ink, pressure_curve);
  std::vector<InkSample> samples;
  size_t settled = inputs.size();
  if (brush.wobble_filter > 0) {
    inputs = wobble_filtered(inputs, brush.wobble_filter, brush.wobble_expression, pixel, &settled);
  }
  if (lifted || settled == inputs.size()) {
    stabilizer_feed(stroke.stabilizer, stroke.feed, inputs, pixel);
    if (lifted) {
      stroke.stabilizer.lift();
    }
    samples = traced_samples(stroke.stabilizer, pixel);
  }
  else {
    /* What the wobble filter may still move goes through a copy of the stabilizer, for this frame only. */
    std::vector<InkSample> kept(inputs.begin(), inputs.begin() + std::ptrdiff_t(settled));
    stabilizer_feed(stroke.stabilizer, stroke.feed, kept, pixel);
    TracedStabilizer ahead = stroke.stabilizer;
    StabilizerFeed feed = stroke.feed;
    stabilizer_feed(ahead, feed, inputs, pixel);
    samples = traced_samples(ahead, pixel);
  }
  const TracedLook look = traced_look(style, ink, pixel, stroke.before.pixel_size);
  return raster_stroke_paint_traced(stroke, samples, brush, look, lifted, layer);
}

}  // namespace oanim
