#include "gpu/raster_paint.hh"

#include "gpu/line_art.hh"

#include <algorithm>
#include <cmath>
#include <map>

#include "assets/brushes.hh"
#include "core/profile.hh"
#include "gpu/scene_renderer.hh"
#include "data/document.hh"
#include "data/layer.hh"
#include "data/raster_mask.hh"
#include "data/vector.hh"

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
struct TileFloats {
  std::map<int64_t, std::vector<float>> tiles;
  float *at(int64_t x, int64_t y)
  {
    const int tx = int(x >= 0 ? x / T : (x - T + 1) / T), ty = int(y >= 0 ? y / T : (y - T + 1) / T);
    std::vector<float> &t = tiles[raster_tile_key(tx, ty)];
    if (t.empty()) {
      t.assign(size_t(T * T * 4), 0.0f);
    }
    return &t[(size_t(y - int64_t(ty) * T) * size_t(T) + size_t(x - int64_t(tx) * T)) * 4];
  }
};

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

std::shared_ptr<const RasterImage> raster_layers_seen(const Document &doc, const Layer &painted, const RasterImage &own,
                                                      bool gpu)
{
  OANIM_PROFILE("raster_layers_seen");
  const float ps = std::max(own.pixel_size, 1e-9f);
  /* The window: the camera's frame, a quarter wider each way, in the layer's pixels (as Line Art's walls). */
  const float half_w = float(std::max(doc.width, 1)) / float(std::max(doc.height, 1));
  const Transform2D to_pixels = Transform2D::scaling({1.0f / ps, 1.0f / ps}) *
                                layer_world_transform(doc, painted.id).inverted();
  float2 lo(1e30f, 1e30f), hi(-1e30f, -1e30f);
  for (const float2 c : {float2(-half_w, -1.0f), float2(half_w, -1.0f), float2(half_w, 1.0f), float2(-half_w, 1.0f)}) {
    const float2 p = to_pixels.apply(c * 1.5f);
    lo = float2(std::min(lo.x, p.x), std::min(lo.y, p.y));
    hi = float2(std::max(hi.x, p.x), std::max(hi.y, p.y));
  }
  if (!(lo.x < hi.x && lo.y < hi.y) || !std::isfinite(lo.x) || !std::isfinite(hi.y)) {
    return nullptr;
  }
  const int64_t x0 = int64_t(std::floor(lo.x)), y0 = int64_t(std::floor(lo.y));
  const int w = int(std::clamp<int64_t>(int64_t(std::ceil(hi.x)) - x0, 1, 4096));
  const int h = int(std::clamp<int64_t>(int64_t(std::ceil(hi.y)) - y0, 1, 4096));

  /* Its own pixels everywhere first: past the window it takes up only its own. */
  TileFloats out;
  {
    std::vector<float> px(size_t(RASTER_TILE) * RASTER_TILE * 4);
    for (const auto &[key, tile] : own.tiles) {
      raster_tile_floats(*tile, px.data());
      out.tiles[key] = px;
    }
  }
  const auto clear_window = [&]() {
    for (int j = 0; j < h; j++) {
      for (int i = 0; i < w; i++) {
        float *o = out.at(x0 + i, y0 + j);
        o[0] = o[1] = o[2] = o[3] = 0.0f;
      }
    }
  };

  /* On the GPU: the document rendered as the viewport shows it (no guides), the layer's pixel (i, j) on the render's
   * (i - x0, j - y0) from its bottom left. */
  static SceneRenderer *renderer = new SceneRenderer();
  renderer->set_show_guides(false);
  const Transform2D to_render = Transform2D{1.0f, 0.0f, 0.0f, 1.0f, -float(x0), -float(y0)} * to_pixels;
  std::vector<uint8_t> rgba;
  int rw = 0, rh = 0;
  if (gpu && renderer->render(doc, w, h, to_render, 8, 4) != 0 && renderer->read_pixels(rgba, &rw, &rh) && rw == w &&
      rh == h)
  {
    clear_window();
    for (int r = 0; r < h; r++) {
      const int j = h - 1 - r;
      for (int i = 0; i < w; i++) {
        const uint8_t *q = &rgba[(size_t(r) * size_t(w) + size_t(i)) * 4];
        if (q[3] == 0) {
          continue;
        }
        float *o = out.at(x0 + i, y0 + j);
        for (int c = 0; c < 4; c++) {
          o[c] = float(q[c]) / 255.0f;
        }
      }
    }
  }
  else {
    /* Without one: the shown raster layers laid over each other at their opacities, bottom first, each read at the
     * pixel under this one's middle. */
    clear_window();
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
          float *o = out.at(x0 + i, y0 + j);
          for (int c = 0; c < 4; c++) {
            o[c] = q[c] * opacity + o[c] * (1.0f - a);
          }
        }
      }
    }
  }
  auto image = std::make_shared<RasterImage>();
  image->pixel_size = own.pixel_size;
  for (auto &[key, px] : out.tiles) {
    if (RasterTilePtr tile = raster_tile_make(px.data())) {
      image->tiles[key] = std::move(tile);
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

void raster_stroke_line_art(RasterStroke &stroke, const Document &doc, const Layer &layer, const BrushSettings &brush)
{
  stroke.line_art = brush.stay_inside_line_art ? line_art_walls(doc, layer, stroke.before, stroke.before.pixel_size)
                                               : nullptr;
}

void raster_stroke_selection(RasterStroke &stroke, const Document &doc, const Layer &layer)
{
  stroke.clip = raster_clip(doc, layer);
}

void raster_stroke_end(RasterStroke &stroke, Layer &layer)
{
  if (stroke.active && layer.raster.tiles != stroke.before.tiles) {
    layer.raster.strokes = stroke.before.strokes + 1;
  }
  stroke = RasterStroke();
}

}  // namespace oanim
