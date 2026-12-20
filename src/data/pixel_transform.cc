#include "data/pixel_transform.hh"

#include <algorithm>
#include <climits>
#include <cmath>
#include <functional>

#include "core/parallel.hh"
#include "core/profile.hh"
#include "data/document.hh"
#include "data/layer.hh"

namespace oanim {

static constexpr int T = RASTER_TILE;
/* No picture is mapped to more pixels than this (a scale flung far out would take all the memory). */
static constexpr int64_t MOST_PIXELS = int64_t(1) << 26;

PixelTransformPtr pixel_transform_begin(const Document &doc, const Layer &layer)
{
  if (!layer.is_raster()) {
    return nullptr;
  }
  auto t = std::make_shared<PixelTransform>();
  t->layer = layer.id;
  t->original = layer.raster;
  t->selection = doc.raster_selection;
  const float ps = std::max(layer.raster.pixel_size, 1e-9f);
  RasterImage lifted;
  float2 lo, hi;
  bool box = false;
  if (const std::shared_ptr<const RasterClip> clip = raster_clip(doc, layer)) {
    lifted = raster_copy(layer.raster, *clip);
    t->under = layer.raster;
    raster_clear(t->under, *clip);
    const RasterMask &m = *clip->mask;
    if (m.outside == 0 && m.w > 0 && m.h > 0) {
      /* The selection's window, in the layer's space. */
      const Transform2D to_layer = Transform2D::scaling({ps, ps}) * clip->to_mask.inverted();
      lo = {1e30f, 1e30f};
      hi = {-1e30f, -1e30f};
      for (int k = 0; k < 4; k++) {
        const float2 p = to_layer.apply(
            {float(k & 1 ? m.x0 + m.w : m.x0), float(k & 2 ? m.y0 + m.h : m.y0)});
        lo = {std::min(lo.x, p.x), std::min(lo.y, p.y)};
        hi = {std::max(hi.x, p.x), std::max(hi.y, p.y)};
      }
      box = true;
    }
  }
  else {
    lifted = layer.raster;
    t->under = layer.raster;
    t->under.tiles.clear();
  }
  float2 plo, phi;
  const bool painted = raster_painted_bounds(lifted, plo, phi);
  if (!box) {
    if (!painted) {
      return nullptr;
    }
    lo = plo;
    hi = phi;
  }
  if (!(hi.x > lo.x && hi.y > lo.y) || !std::isfinite(lo.x + lo.y + hi.x + hi.y)) {
    return nullptr;
  }
  t->lo = lo;
  t->hi = hi;
  /* The lifted pixels' window: round the box and everything lifted. */
  float2 wlo = lo, whi = hi;
  if (painted) {
    wlo = {std::min(wlo.x, plo.x), std::min(wlo.y, plo.y)};
    whi = {std::max(whi.x, phi.x), std::max(whi.y, phi.y)};
  }
  const double fx0 = std::floor(wlo.x / ps + 1e-3), fy0 = std::floor(wlo.y / ps + 1e-3);
  const double fx1 = std::ceil(whi.x / ps - 1e-3), fy1 = std::ceil(whi.y / ps - 1e-3);
  if ((fx1 - fx0) * (fy1 - fy0) > double(MOST_PIXELS) || fx1 - fx0 > 65536.0 || fy1 - fy0 > 65536.0) {
    return nullptr;
  }
  t->x0 = int(fx0);
  t->y0 = int(fy0);
  t->w = std::max(int(fx1 - fx0), 1);
  t->h = std::max(int(fy1 - fy0), 1);
  auto px = std::make_shared<std::vector<float>>(size_t(t->w) * size_t(t->h) * 4, 0.0f);
  std::vector<float> tile(size_t(T) * T * 4);
  for (const auto &[key, ptr] : lifted.tiles) {
    const int tx0 = raster_tile_x(key) * T, ty0 = raster_tile_y(key) * T;
    if (tx0 >= t->x0 + t->w || ty0 >= t->y0 + t->h || tx0 + T <= t->x0 || ty0 + T <= t->y0) {
      continue;
    }
    raster_tile_floats(*ptr, tile.data());
    for (int y = std::max(ty0, t->y0); y < std::min(ty0 + T, t->y0 + t->h); y++) {
      for (int x = std::max(tx0, t->x0); x < std::min(tx0 + T, t->x0 + t->w); x++) {
        const float *s = &tile[(size_t(y - ty0) * T + size_t(x - tx0)) * 4];
        std::copy(s, s + 4, &(*px)[(size_t(y - t->y0) * size_t(t->w) + size_t(x - t->x0)) * 4]);
      }
    }
  }
  t->lifted = std::move(px);
  return t;
}

static float2 step_map(const PixelStep &s, float2 p)
{
  if (s.turn == 0.0f) {
    return s.cage.map(p);
  }
  return Transform2D::rotate(s.turn).apply(s.cage.map(Transform2D::rotate(-s.turn).apply(p)));
}

float2 pixel_transform_map(const PixelTransform &t, float2 p)
{
  for (const PixelStep &s : t.steps) {
    p = step_map(s, p);
  }
  return p;
}

std::vector<float2> pixel_transform_outline(const PixelTransform &t)
{
  /* Enough along each side for a warp's bends to show in the box round it. */
  const int n = t.steps.empty() ? 1 : 24;
  const float2 c[4] = {t.lo, {t.hi.x, t.lo.y}, t.hi, {t.lo.x, t.hi.y}};
  std::vector<float2> out;
  for (int k = 0; k < 4; k++) {
    for (int i = 0; i < n; i++) {
      out.push_back(pixel_transform_map(t, c[k] + (c[(k + 1) % 4] - c[k]) * (float(i) / float(n))));
    }
  }
  return out;
}

void pixel_transform_bounds(const PixelTransform &t, float angle, float2 &r_lo, float2 &r_hi)
{
  const Transform2D to = Transform2D::rotate(-angle);
  r_lo = {1e30f, 1e30f};
  r_hi = {-1e30f, -1e30f};
  for (const float2 &p : pixel_transform_outline(t)) {
    const float2 q = to.apply(p);
    r_lo = {std::min(r_lo.x, q.x), std::min(r_lo.y, q.y)};
    r_hi = {std::max(r_hi.x, q.x), std::max(r_hi.y, q.y)};
  }
}

float2 pixel_transform_pivot(const PixelTransform &t)
{
  if (t.pivot) {
    return *t.pivot;
  }
  float2 lo, hi;
  pixel_transform_bounds(t, t.box_angle, lo, hi);
  return Transform2D::rotate(t.box_angle).apply((lo + hi) * 0.5f);
}

const PixelStep *pixel_transform_bent(const PixelTransform &t)
{
  if (t.steps.empty()) {
    return nullptr;
  }
  const PixelStep &s = t.steps.back();
  return s.bent && s.cage.cells == 1 && s.turn == t.box_angle ? &s : nullptr;
}

bool pixel_transform_box_square(const PixelTransform &t)
{
  return t.box_angle == 0.0f && (t.steps.empty() || (!t.steps.back().bent && t.steps.back().cage.cells == 1));
}

void pixel_transform_affine(PixelTransform &t, const Transform2D &map)
{
  if (t.steps.empty() || t.steps.back().cage.cells != 1) {
    PixelStep s;
    s.turn = t.box_angle;
    float2 lo, hi;
    pixel_transform_bounds(t, s.turn, lo, hi);
    s.cage.reset(lo, hi, 1);
    t.steps.push_back(std::move(s));
  }
  /* The cage is linear in its nodes, so moving them all by one map maps everything it bends by it. */
  PixelStep &s = t.steps.back();
  const Transform2D in_box = Transform2D::rotate(-s.turn) * map * Transform2D::rotate(s.turn);
  for (float2 &p : s.cage.nodes) {
    p = in_box.apply(p);
  }
  if (t.pivot) {
    t.pivot = map.apply(*t.pivot);
  }
}

CageMap pixel_transform_cage_start(const PixelTransform &t, int cells, bool &r_kept)
{
  r_kept = false;
  if (!t.steps.empty()) {
    const PixelStep &s = t.steps.back();
    r_kept = s.turn == t.box_angle && s.cage.cells == cells && (cells == 1 ? s.bent : !s.bent);
    if (r_kept) {
      return s.cage;
    }
  }
  float2 lo, hi;
  pixel_transform_bounds(t, t.box_angle, lo, hi);
  CageMap cage;
  cage.reset(lo, hi, cells);
  return cage;
}

void pixel_transform_cage_set(PixelTransform &t, const CageMap &cage, bool kept, bool bent)
{
  if (!kept || t.steps.empty()) {
    t.steps.push_back({});
  }
  PixelStep &s = t.steps.back();
  s.cage = cage;
  s.turn = t.box_angle;
  s.bent = bent;
}

/* --- Mapping pixels. --- */

/* A picture of `ch` floats a pixel, w * h from (x0, y0), the bottom row first. */
struct Dense {
  int x0 = 0, y0 = 0, w = 0, h = 0, ch = 4;
  std::vector<float> px;
};

/* `src` taken through `fwd` (its pixels' places to the new ones): the source's pixel corners every few pixels are
 * mapped and each triangle between them filled, each new pixel read back from where it came from (Smooth: between the
 * four nearest; Nearest: the one it falls in). Exact for moves, turns, scales and shears; a cage's bends within a
 * fraction of a pixel. */
static Dense dense_mapped(const Dense &src, const std::function<float2(float2)> &fwd, bool smooth)
{
  OANIM_PROFILE("pixel_transform_map");
  Dense out;
  out.ch = src.ch;
  if (src.w <= 0 || src.h <= 0) {
    return out;
  }
  constexpr int G = 8;
  /* One pixel round, so a smooth edge fades out rather than stopping. */
  const int ax = src.x0 - 1, ay = src.y0 - 1, aw = src.w + 2, ah = src.h + 2;
  const int nx = (aw + G - 1) / G + 1, ny = (ah + G - 1) / G + 1;
  std::vector<float2> from(size_t(nx) * ny), to(size_t(nx) * ny);
  for (int j = 0; j < ny; j++) {
    for (int i = 0; i < nx; i++) {
      from[size_t(j) * nx + i] = {float(std::min(ax + i * G, ax + aw)), float(std::min(ay + j * G, ay + ah))};
    }
  }
  parallel_for(from.size(), 256, [&](size_t b, size_t e) {
    for (size_t k = b; k < e; k++) {
      to[k] = fwd(from[k]);
    }
  });
  float2 lo(1e30f, 1e30f), hi(-1e30f, -1e30f);
  for (const float2 &p : to) {
    if (!std::isfinite(p.x) || !std::isfinite(p.y)) {
      return out;
    }
    lo = {std::min(lo.x, p.x), std::min(lo.y, p.y)};
    hi = {std::max(hi.x, p.x), std::max(hi.y, p.y)};
  }
  const double fx0 = std::floor(double(lo.x)), fy0 = std::floor(double(lo.y));
  const double fx1 = std::ceil(double(hi.x)), fy1 = std::ceil(double(hi.y));
  if (fx1 - fx0 > 65536.0 || fy1 - fy0 > 65536.0 || (fx1 - fx0) * (fy1 - fy0) > double(MOST_PIXELS) ||
      std::fabs(fx0) > 1e8 || std::fabs(fy0) > 1e8)
  {
    return out;
  }
  out.x0 = int(fx0);
  out.y0 = int(fy0);
  out.w = std::max(int(fx1 - fx0), 1);
  out.h = std::max(int(fy1 - fy0), 1);
  out.px.assign(size_t(out.w) * size_t(out.h) * size_t(out.ch), 0.0f);

  /* The triangles, by the bands of rows they reach. */
  constexpr int BAND = 32;
  const int bands = (out.h + BAND - 1) / BAND;
  std::vector<std::vector<uint32_t>> in_band(static_cast<size_t>(bands));
  const int cells_x = nx - 1, cells_y = ny - 1;
  const auto corners = [&](uint32_t tri, int r_k[3]) {
    const int cell = int(tri >> 1), i = cell % cells_x, j = cell / cells_x;
    const int k00 = j * nx + i, k10 = k00 + 1, k01 = k00 + nx, k11 = k01 + 1;
    r_k[0] = k00;
    r_k[1] = tri & 1 ? k11 : k10;
    r_k[2] = tri & 1 ? k01 : k11;
  };
  for (uint32_t tri = 0; tri < uint32_t(cells_x * cells_y * 2); tri++) {
    int k[3];
    corners(tri, k);
    const float y0 = std::min({to[size_t(k[0])].y, to[size_t(k[1])].y, to[size_t(k[2])].y});
    const float y1 = std::max({to[size_t(k[0])].y, to[size_t(k[1])].y, to[size_t(k[2])].y});
    const int b0 = std::clamp(int(std::floor(y0 - float(out.y0))) / BAND, 0, bands - 1);
    const int b1 = std::clamp(int(std::floor(y1 - float(out.y0))) / BAND, 0, bands - 1);
    for (int b = b0; b <= b1; b++) {
      in_band[size_t(b)].push_back(tri);
    }
  }
  const int ch = src.ch;
  const auto read = [&](int x, int y, float *r) {
    if (x < src.x0 || y < src.y0 || x >= src.x0 + src.w || y >= src.y0 + src.h) {
      return false;
    }
    const float *p = &src.px[(size_t(y - src.y0) * size_t(src.w) + size_t(x - src.x0)) * size_t(ch)];
    for (int c = 0; c < ch; c++) {
      r[c] = p[c];
    }
    return true;
  };
  parallel_for(size_t(bands), 1, [&](size_t b0, size_t b1) {
    std::vector<uint8_t> taken;
    float v[4][4];
    for (size_t b = b0; b < b1; b++) {
      const int row0 = int(b) * BAND, row1 = std::min(row0 + BAND, out.h);
      taken.assign(size_t(row1 - row0) * size_t(out.w), 0);
      for (const uint32_t tri : in_band[b]) {
        int k[3];
        corners(tri, k);
        const float2 p0 = to[size_t(k[0])] - float2(float(out.x0), float(out.y0));
        const float2 p1 = to[size_t(k[1])] - float2(float(out.x0), float(out.y0));
        const float2 p2 = to[size_t(k[2])] - float2(float(out.x0), float(out.y0));
        const float area = (p1.x - p0.x) * (p2.y - p0.y) - (p2.x - p0.x) * (p1.y - p0.y);
        if (std::fabs(area) < 1e-9f) {
          continue;
        }
        const float2 s0 = from[size_t(k[0])], s1 = from[size_t(k[1])], s2 = from[size_t(k[2])];
        const int xa = std::max(int(std::floor(std::min({p0.x, p1.x, p2.x}))), 0);
        const int xb = std::min(int(std::ceil(std::max({p0.x, p1.x, p2.x}))), out.w - 1);
        const int ya = std::max(int(std::floor(std::min({p0.y, p1.y, p2.y}))), row0);
        const int yb = std::min(int(std::ceil(std::max({p0.y, p1.y, p2.y}))), row1 - 1);
        const float eps = -1e-5f * std::fabs(area);
        for (int y = ya; y <= yb; y++) {
          for (int x = xa; x <= xb; x++) {
            uint8_t &done = taken[size_t(y - row0) * size_t(out.w) + size_t(x)];
            if (done) {
              continue;
            }
            const float cx = float(x) + 0.5f, cy = float(y) + 0.5f;
            float l1 = ((cx - p0.x) * (p2.y - p0.y) - (p2.x - p0.x) * (cy - p0.y)) / area;
            float l2 = ((p1.x - p0.x) * (cy - p0.y) - (cx - p0.x) * (p1.y - p0.y)) / area;
            float l0 = 1.0f - l1 - l2;
            if (l0 * std::fabs(area) < eps || l1 * std::fabs(area) < eps || l2 * std::fabs(area) < eps) {
              continue;
            }
            done = 1;
            const float sx = s0.x * l0 + s1.x * l1 + s2.x * l2, sy = s0.y * l0 + s1.y * l1 + s2.y * l2;
            float *o = &out.px[(size_t(y) * size_t(out.w) + size_t(x)) * size_t(ch)];
            if (!smooth) {
              read(int(std::floor(sx + 1e-3f)), int(std::floor(sy + 1e-3f)), o);
              continue;
            }
            /* A place within a thousandth of a pixel's middle is on it (whole-pixel moves stay exact). */
            const float fx = std::round((sx - 0.5f) * 1000.0f) / 1000.0f, fy = std::round((sy - 0.5f) * 1000.0f) / 1000.0f;
            const int ix = int(std::floor(fx)), iy = int(std::floor(fy));
            const float tx = fx - float(ix), ty = fy - float(iy);
            const float wgt[4] = {(1 - tx) * (1 - ty), tx * (1 - ty), (1 - tx) * ty, tx * ty};
            for (int n = 0; n < 4; n++) {
              if (!read(ix + (n & 1), iy + (n >> 1), v[n])) {
                std::fill(v[n], v[n] + ch, 0.0f);
              }
            }
            for (int c = 0; c < ch; c++) {
              o[c] = v[0][c] * wgt[0] + v[1][c] * wgt[1] + v[2][c] * wgt[2] + v[3][c] * wgt[3];
            }
          }
        }
      }
    }
  });
  return out;
}

/* A dense picture's pixels as tiles (premultiplied RGBA). */
static RasterImage dense_tiles(const Dense &d, float pixel_size)
{
  RasterImage out;
  out.pixel_size = pixel_size;
  if (d.w <= 0 || d.h <= 0) {
    return out;
  }
  const auto floor_tile = [](int v) { return int(std::floor(double(v) / T)); };
  std::vector<int64_t> keys;
  for (int ty = floor_tile(d.y0); ty <= floor_tile(d.y0 + d.h - 1); ty++) {
    for (int tx = floor_tile(d.x0); tx <= floor_tile(d.x0 + d.w - 1); tx++) {
      keys.push_back(raster_tile_key(tx, ty));
    }
  }
  std::vector<RasterTilePtr> made(keys.size());
  parallel_for(keys.size(), 1, [&](size_t b, size_t e) {
    std::vector<float> px(size_t(T) * T * 4);
    for (size_t k = b; k < e; k++) {
      std::fill(px.begin(), px.end(), 0.0f);
      const int tx0 = raster_tile_x(keys[k]) * T, ty0 = raster_tile_y(keys[k]) * T;
      for (int y = std::max(ty0, d.y0); y < std::min(ty0 + T, d.y0 + d.h); y++) {
        for (int x = std::max(tx0, d.x0); x < std::min(tx0 + T, d.x0 + d.w); x++) {
          const float *s = &d.px[(size_t(y - d.y0) * size_t(d.w) + size_t(x - d.x0)) * 4];
          std::copy(s, s + 4, &px[(size_t(y - ty0) * T + size_t(x - tx0)) * 4]);
        }
      }
      made[k] = raster_tile_make(px.data());
    }
  });
  for (size_t k = 0; k < keys.size(); k++) {
    if (made[k]) {
      out.tiles[keys[k]] = std::move(made[k]);
    }
  }
  return out;
}

void pixel_transform_show(Document &doc, const PixelTransform &t)
{
  OANIM_PROFILE("pixel_transform_show");
  Layer *layer = layer_find(doc, t.layer);
  if (!layer) {
    return;
  }
  if (t.steps.empty()) {
    layer->raster = t.original;
    doc.raster_selection = t.selection;
    layer_touch(*layer);
    return;
  }
  const float ps = std::max(t.original.pixel_size, 1e-9f);
  /* The changes in the layer's pixels. */
  const auto in_pixels = [&](float2 p) { return pixel_transform_map(t, p * ps) * (1.0f / ps); };
  Dense src;
  src.x0 = t.x0;
  src.y0 = t.y0;
  src.w = t.w;
  src.h = t.h;
  src.ch = 4;
  src.px = *t.lifted;
  const Dense moved = dense_mapped(src, in_pixels, t.smooth);
  layer->raster = raster_laid(t.under, dense_tiles(moved, t.original.pixel_size), 0, 0);
  layer_touch(*layer);

  /* The selection, the same way in its own pixels. */
  if (!t.selection) {
    doc.raster_selection = nullptr;
    return;
  }
  const RasterMask &m = *t.selection;
  const float mask_px = std::max(m.pixel_size, 1e-9f);
  const Transform2D to_mask = Transform2D::scaling({1.0f / mask_px, 1.0f / mask_px}) *
                              layer_world_transform(doc, layer->id);
  const Transform2D from_mask = to_mask.inverted();
  Dense sel;
  sel.ch = 1;
  if (m.outside == 0) {
    sel.x0 = m.x0;
    sel.y0 = m.y0;
    sel.w = m.w;
    sel.h = m.h;
  }
  else {
    /* A selection without end: what of it lay in the box. */
    float2 lo(1e30f, 1e30f), hi(-1e30f, -1e30f);
    for (int k = 0; k < 4; k++) {
      const float2 p = to_mask.apply({k & 1 ? t.hi.x : t.lo.x, k & 2 ? t.hi.y : t.lo.y});
      lo = {std::min(lo.x, p.x), std::min(lo.y, p.y)};
      hi = {std::max(hi.x, p.x), std::max(hi.y, p.y)};
    }
    sel.x0 = int(std::floor(lo.x));
    sel.y0 = int(std::floor(lo.y));
    sel.w = std::max(int(std::ceil(hi.x)) - sel.x0, 1);
    sel.h = std::max(int(std::ceil(hi.y)) - sel.y0, 1);
  }
  sel.px.resize(size_t(sel.w) * size_t(sel.h));
  for (int y = 0; y < sel.h; y++) {
    for (int x = 0; x < sel.w; x++) {
      sel.px[size_t(y) * size_t(sel.w) + size_t(x)] = float(m.at(sel.x0 + x, sel.y0 + y)) / 255.0f;
    }
  }
  const Dense shaped = dense_mapped(
      sel, [&](float2 q) { return to_mask.apply(pixel_transform_map(t, from_mask.apply(q))); }, t.smooth);
  RasterMask out;
  out.pixel_size = m.pixel_size;
  out.x0 = shaped.x0;
  out.y0 = shaped.y0;
  out.w = shaped.w;
  out.h = shaped.h;
  out.px.resize(shaped.px.size());
  for (size_t k = 0; k < shaped.px.size(); k++) {
    out.px[k] = uint8_t(std::lround(std::clamp(shaped.px[k], 0.0f, 1.0f) * 255.0f));
  }
  doc.raster_selection = out.w > 0 ? raster_mask_make(std::move(out)) : nullptr;
}

}  // namespace oanim
