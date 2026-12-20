#include "data/raster_warp.hh"

#include <algorithm>
#include <cmath>

#include "core/profile.hh"
#include "data/document.hh"
#include "data/layer.hh"

namespace oanim {

static constexpr int T = WARP_TILE;

static int floor_div(int64_t v, int t)
{
  return int(v >= 0 ? v / t : (v - t + 1) / t);
}

RasterWarp raster_warp_for(const Document &doc, const Layer &layer)
{
  if (doc.raster_warp && doc.raster_warp->layer == layer.id) {
    return *doc.raster_warp;
  }
  RasterWarp warp;
  warp.layer = layer.id;
  warp.original = layer.raster;
  return warp;
}

float2 raster_warp_at(const RasterWarp &warp, int64_t x, int64_t y)
{
  const int tx = floor_div(x, T), ty = floor_div(y, T);
  const auto it = warp.tiles.find(raster_tile_key(tx, ty));
  if (it == warp.tiles.end()) {
    return {0.0f, 0.0f};
  }
  const float *o = &(*it->second)[(size_t(y - int64_t(ty) * T) * T + size_t(x - int64_t(tx) * T)) * 2];
  return {o[0], o[1]};
}

float2 raster_warp_sample(const RasterWarp &warp, float2 p)
{
  if (warp.tiles.empty()) {
    return {0.0f, 0.0f};
  }
  const float fx = std::floor(p.x), fy = std::floor(p.y);
  const int64_t x = int64_t(fx), y = int64_t(fy);
  const float u = p.x - fx, v = p.y - fy;
  return raster_warp_at(warp, x, y) * ((1.0f - u) * (1.0f - v)) + raster_warp_at(warp, x + 1, y) * (u * (1.0f - v)) +
         raster_warp_at(warp, x, y + 1) * ((1.0f - u) * v) + raster_warp_at(warp, x + 1, y + 1) * (u * v);
}

bool raster_warp_any(const RasterWarp &warp)
{
  for (const auto &[key, tile] : warp.tiles) {
    for (const float v : *tile) {
      if (v != 0.0f) {
        return true;
      }
    }
  }
  return false;
}

float2 raster_warp_shown_at(const RasterWarp &warp, float2 source)
{
  return source - raster_warp_sample(warp, source);
}

/* The new offsets, written into the tiles (each copied before its first change); tiles left all zero go. */
struct WarpWrite {
  int64_t x, y;
  float2 v;
};

static void warp_write(RasterWarp &warp, const std::vector<WarpWrite> &writes)
{
  std::map<int64_t, std::shared_ptr<std::vector<float>>> fresh;
  for (const WarpWrite &w : writes) {
    const int tx = floor_div(w.x, T), ty = floor_div(w.y, T);
    const int64_t key = raster_tile_key(tx, ty);
    auto it = fresh.find(key);
    if (it == fresh.end()) {
      const auto had = warp.tiles.find(key);
      auto tile = had != warp.tiles.end() ? std::make_shared<std::vector<float>>(*had->second)
                                          : std::make_shared<std::vector<float>>(size_t(T) * T * 2, 0.0f);
      it = fresh.emplace(key, std::move(tile)).first;
    }
    float *o = &(*it->second)[(size_t(w.y - int64_t(ty) * T) * T + size_t(w.x - int64_t(tx) * T)) * 2];
    o[0] = w.v.x;
    o[1] = w.v.y;
  }
  for (auto &[key, tile] : fresh) {
    /* Offsets under a hundredth of a pixel show nothing: let them go, so a warp taken back ends as none. */
    const bool any = std::any_of(tile->begin(), tile->end(), [](float v) { return std::fabs(v) >= 0.01f; });
    if (any) {
      warp.tiles[key] = std::move(tile);
    }
    else {
      warp.tiles.erase(key);
    }
  }
}

WarpArea raster_warp_area(const Document &doc)
{
  const float half_w = float(doc.width) / float(std::max(doc.height, 1));
  WarpArea frame{{-half_w, -1.0f}, {half_w, 1.0f}};
  const RasterMask *mask = doc.raster_selection.get();
  /* A selection with no end (inverted) reaches past the frame, which is then the box. */
  if (!mask || mask->outside != 0 || mask->w <= 0 || mask->h <= 0) {
    return frame;
  }
  /* The mask's window is cut down to what is selected (raster_mask_make). */
  const float s = mask->pixel_size;
  WarpArea box{{float(mask->x0) * s, float(mask->y0) * s},
               {float(int64_t(mask->x0) + mask->w) * s, float(int64_t(mask->y0) + mask->h) * s}};
  WarpArea in{{std::max(box.lo.x, frame.lo.x), std::max(box.lo.y, frame.lo.y)},
              {std::min(box.hi.x, frame.hi.x), std::min(box.hi.y, frame.hi.y)}};
  /* All of it outside the frame: its own box. */
  return in.lo.x < in.hi.x && in.lo.y < in.hi.y ? in : box;
}

WarpBox raster_warp_dab(RasterWarp &warp, const Document &doc, const Layer &layer, const WarpDab &dab)
{
  OANIM_PROFILE("raster_warp_dab");
  const float r = std::max(dab.radius, 0.5f);
  const float2 c = dab.center;
  /* The document's place of a pixel's middle, for Pin Edges and the selection. */
  const float ps = std::max(warp.original.pixel_size, 1e-9f);
  const Transform2D to_doc = layer_world_transform(doc, layer.id) * Transform2D::scaling({ps, ps});
  /* The brush is round in the document, where it is seen: `seen` takes a way in the layer's pixels there, at the
   * radius's size (raster_warp_layer_pixels' pixels), and `back` brings it back. A layer only moved, turned and scaled
   * evenly has both as they are. */
  Transform2D seen, back;
  bool as_is = true;
  {
    const float2 x = to_doc.apply_vector({1.0f, 0.0f}), y = to_doc.apply_vector({0.0f, 1.0f});
    const float size = std::fabs(x.x * y.y - x.y * y.x);
    as_is = size <= 0.0f || (x.x * y.y - x.y * y.x > 0.0f && std::fabs(dot(x, x) - dot(y, y)) <= size * 1e-3f &&
                             std::fabs(dot(x, y)) <= size * 1e-3f);
    if (!as_is) {
      const float per_unit = length(to_doc.inverted().apply_vector({1.0f, 0.0f}));
      seen = {x.x * per_unit, x.y * per_unit, y.x * per_unit, y.y * per_unit, 0.0f, 0.0f};
      back = seen.inverted();
    }
  }
  const float rx = as_is ? r : r * length(float2(back.a, back.c)), ry = as_is ? r : r * length(float2(back.b, back.d));
  const int64_t x0 = int64_t(std::floor(c.x - rx)), x1 = int64_t(std::ceil(c.x + rx));
  const int64_t y0 = int64_t(std::floor(c.y - ry)), y1 = int64_t(std::ceil(c.y + ry));
  const RasterMask *selection = doc.raster_selection.get();
  const float frame_px = 2.0f / float(std::max(doc.height, 1));
  const WarpArea area = raster_warp_area(doc);
  const ProportionalFalloff falloff = dab.falloff == ProportionalFalloff::Random ? ProportionalFalloff::Smooth
                                                                                 : dab.falloff;

  /* Smooth: the field's average over a quarter of the radius round each pixel, from a summed table. */
  const int64_t k = std::max<int64_t>(3, int64_t(std::lround(r / 4.0f)));
  const bool smooth = dab.brush == RasterSculptBrush::Smooth;
  const int64_t sx0 = x0 - k, sy0 = y0 - k, sw = (x1 + k) - sx0 + 2, sh = (y1 + k) - sy0 + 2;
  std::vector<double> sum_x, sum_y;
  if (smooth) {
    sum_x.assign(size_t(sw * sh), 0.0);
    sum_y.assign(size_t(sw * sh), 0.0);
    for (int64_t y = sy0; y <= y1 + k; y++) {
      for (int64_t x = sx0; x <= x1 + k; x++) {
        const float2 o = raster_warp_at(warp, x, y);
        const size_t a = size_t((y - sy0 + 1) * sw + (x - sx0 + 1));
        sum_x[a] = o.x + sum_x[a - 1] + sum_x[a - size_t(sw)] - sum_x[a - size_t(sw) - 1];
        sum_y[a] = o.y + sum_y[a - 1] + sum_y[a - size_t(sw)] - sum_y[a - size_t(sw) - 1];
      }
    }
  }
  const auto box_sum = [&](const std::vector<double> &t, int64_t ax, int64_t ay, int64_t bx, int64_t by) {
    const auto at = [&](int64_t x, int64_t y) { return t[size_t((y - sy0) * sw + (x - sx0))]; };
    return at(bx + 1, by + 1) - at(ax, by + 1) - at(bx + 1, ay) + at(ax, ay);
  };

  std::vector<WarpWrite> writes;
  WarpBox changed;
  changed.x0 = changed.y0 = INT64_MAX;
  changed.x1 = changed.y1 = INT64_MIN;
  for (int64_t y = y0; y <= y1; y++) {
    for (int64_t x = x0; x <= x1; x++) {
      const float2 p{float(x), float(y)};
      const float2 off = as_is ? p - c : seen.apply_vector(p - c);
      const float t = length(off) / r;
      if (t >= 1.0f) {
        continue;
      }
      float w = proportional_weight(falloff, t, 1.0f, 0);
      if (dab.pin || selection) {
        const float2 at_doc = to_doc.apply({float(x) + 0.5f, float(y) + 0.5f});
        if (dab.pin) {
          /* Within six of the frame's pixels of the work area's edge (the frame's, or the selection's box) the brush
           * fades out, so the edge never pulls in. Measured to the pixel's side nearer the edge, so the outermost
           * pixels stay. */
          const float edge = std::min(std::min(at_doc.x - area.lo.x, area.hi.x - at_doc.x),
                                      std::min(at_doc.y - area.lo.y, area.hi.y - at_doc.y)) /
                                 frame_px -
                             0.5f;
          w *= std::clamp(edge / 6.0f, 0.0f, 1.0f);
        }
        if (selection) {
          const float mpx = std::max(selection->pixel_size, 1e-9f);
          w *= float(selection->at(int64_t(std::floor(at_doc.x / mpx)), int64_t(std::floor(at_doc.y / mpx)))) / 255.0f;
        }
      }
      if (w <= 0.0f) {
        continue;
      }
      const float2 was = raster_warp_at(warp, x, y);
      float2 now = was;
      /* Each brush says where the pixel reads from now (q), the field there carrying on. */
      const auto read_from = [&](float2 q) { return raster_warp_sample(warp, q) + q - p; };
      switch (dab.brush) {
        case RasterSculptBrush::Push:
          now = read_from(p - dab.move * (w * dab.amount));
          break;
        case RasterSculptBrush::Twirl: {
          /* Clockwise as seen (y up): each pixel reads from a little counterclockwise of it. */
          const float a = (dab.other_way ? -1.0f : 1.0f) * 0.09f * dab.amount * w;
          const float co = std::cos(a), si = std::sin(a);
          const float2 turned(off.x * co - off.y * si, off.x * si + off.y * co);
          now = read_from(c + (as_is ? turned : back.apply_vector(turned)));
          break;
        }
        case RasterSculptBrush::Pinch: {
          /* Pinch reads from further out, drawing in to the middle; Bloat the other way. */
          const float s = 1.0f + (dab.other_way ? -1.0f : 1.0f) * 0.05f * dab.amount * w;
          now = read_from(c + (p - c) * s);
          break;
        }
        case RasterSculptBrush::Smooth: {
          const int64_t ax = x - k, bx = x + k, ay = y - k, by = y + k;
          const double n = double((bx - ax + 1) * (by - ay + 1));
          const float2 mean(float(box_sum(sum_x, ax, ay, bx, by) / n), float(box_sum(sum_y, ax, ay, bx, by) / n));
          now = was + (mean - was) * std::min(1.0f, 0.6f * dab.amount * w);
          break;
        }
        case RasterSculptBrush::Reconstruct:
          now = was * (1.0f - std::min(1.0f, 0.12f * dab.amount * w));
          break;
      }
      if (now.x == was.x && now.y == was.y) {
        continue;
      }
      writes.push_back({x, y, now});
      changed.x0 = std::min(changed.x0, x);
      changed.y0 = std::min(changed.y0, y);
      changed.x1 = std::max(changed.x1, x);
      changed.y1 = std::max(changed.y1, y);
    }
  }
  if (writes.empty()) {
    return {};
  }
  warp_write(warp, writes);
  return changed;
}

void raster_warp_scale(RasterWarp &warp, float amount)
{
  std::map<int64_t, WarpTilePtr> scaled;
  for (const auto &[key, tile] : warp.tiles) {
    auto now = std::make_shared<std::vector<float>>(*tile);
    for (float &v : *now) {
      v *= amount;
    }
    if (std::any_of(now->begin(), now->end(), [](float v) { return std::fabs(v) >= 0.01f; })) {
      scaled.emplace(key, std::move(now));
    }
  }
  warp.tiles = std::move(scaled);
}

/* The untouched picture's pixels, a tile at a time. */
struct OriginalReader {
  const RasterImage &image;
  int64_t key = 0;
  const RasterTile *tile = nullptr;
  bool have = false;

  void pixel(int64_t x, int64_t y, float r_px[4])
  {
    const int tx = floor_div(x, RASTER_TILE), ty = floor_div(y, RASTER_TILE);
    const int64_t k = raster_tile_key(tx, ty);
    if (!have || k != key) {
      have = true;
      key = k;
      const auto it = image.tiles.find(k);
      tile = it != image.tiles.end() ? it->second.get() : nullptr;
    }
    if (!tile) {
      r_px[0] = r_px[1] = r_px[2] = r_px[3] = 0.0f;
      return;
    }
    const uint16_t *q = &tile->rgba[(size_t(y - int64_t(ty) * RASTER_TILE) * RASTER_TILE +
                                     size_t(x - int64_t(tx) * RASTER_TILE)) *
                                    4];
    for (int i = 0; i < 4; i++) {
      r_px[i] = raster_float(q[i]);
    }
  }

  /* Read smoothly between pixels (premultiplied, so soft edges stay clean). */
  void sample(float2 p, float r_px[4])
  {
    const float fx = std::floor(p.x), fy = std::floor(p.y);
    const int64_t x = int64_t(fx), y = int64_t(fy);
    const float u = p.x - fx, v = p.y - fy;
    const float weights[4] = {(1.0f - u) * (1.0f - v), u * (1.0f - v), (1.0f - u) * v, u * v};
    const int64_t xs[4] = {x, x + 1, x, x + 1}, ys[4] = {y, y, y + 1, y + 1};
    r_px[0] = r_px[1] = r_px[2] = r_px[3] = 0.0f;
    for (int i = 0; i < 4; i++) {
      if (weights[i] <= 0.0f) {
        continue;
      }
      float q[4];
      pixel(xs[i], ys[i], q);
      for (int c = 0; c < 4; c++) {
        r_px[c] += q[c] * weights[i];
      }
    }
  }
};

void raster_warp_show(Document &doc, const RasterWarp &warp, const WarpBox &box)
{
  OANIM_PROFILE("raster_warp_show");
  Layer *layer = layer_find(doc, warp.layer);
  if (!layer || box.empty()) {
    return;
  }
  RasterImage &image = layer->raster;
  OriginalReader original{warp.original};
  std::vector<float> px(size_t(RASTER_TILE) * RASTER_TILE * 4);
  const int tx0 = floor_div(box.x0, RASTER_TILE), tx1 = floor_div(box.x1, RASTER_TILE);
  const int ty0 = floor_div(box.y0, RASTER_TILE), ty1 = floor_div(box.y1, RASTER_TILE);
  for (int ty = ty0; ty <= ty1; ty++) {
    for (int tx = tx0; tx <= tx1; tx++) {
      const int64_t key = raster_tile_key(tx, ty);
      const auto had = image.tiles.find(key);
      if (had != image.tiles.end()) {
        raster_tile_floats(*had->second, px.data());
      }
      else {
        std::fill(px.begin(), px.end(), 0.0f);
      }
      const int64_t ox = int64_t(tx) * RASTER_TILE, oy = int64_t(ty) * RASTER_TILE;
      const int64_t ax = std::max(box.x0, ox), bx = std::min(box.x1, ox + RASTER_TILE - 1);
      const int64_t ay = std::max(box.y0, oy), by = std::min(box.y1, oy + RASTER_TILE - 1);
      for (int64_t y = ay; y <= by; y++) {
        for (int64_t x = ax; x <= bx; x++) {
          float *o = &px[(size_t(y - oy) * RASTER_TILE + size_t(x - ox)) * 4];
          const float2 off = raster_warp_at(warp, x, y);
          if (off.x == 0.0f && off.y == 0.0f) {
            original.pixel(x, y, o);
          }
          else {
            original.sample(float2(float(x), float(y)) + off, o);
          }
        }
      }
      RasterTilePtr made = raster_tile_make(px.data());
      if (made) {
        image.tiles[key] = std::move(made);
      }
      else {
        image.tiles.erase(key);
      }
    }
  }
  layer_touch(*layer);
}

void raster_warp_show_all(Document &doc, const RasterWarp &warp)
{
  Layer *layer = layer_find(doc, warp.layer);
  if (!layer) {
    return;
  }
  layer->raster = warp.original;
  layer_touch(*layer);
  for (const auto &[key, tile] : warp.tiles) {
    WarpBox box;
    box.x0 = int64_t(raster_tile_x(key)) * T;
    box.y0 = int64_t(raster_tile_y(key)) * T;
    box.x1 = box.x0 + T - 1;
    box.y1 = box.y0 + T - 1;
    raster_warp_show(doc, warp, box);
  }
}

}  // namespace oanim
