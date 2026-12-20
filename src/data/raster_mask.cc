#include "data/raster_mask.hh"

#include <algorithm>
#include <atomic>
#include <cmath>
#include <functional>

#include "core/parallel.hh"
#include "core/profile.hh"
#include "data/document.hh"
#include "data/layer.hh"

namespace oanim {

static constexpr int T = RASTER_TILE;

static std::atomic<uint64_t> g_serial{1};

/* --- Masks. --- */

/* A mask's pixels over another window. */
static std::vector<uint8_t> mask_window(const RasterMask &m, int x0, int y0, int w, int h)
{
  std::vector<uint8_t> out(size_t(w) * size_t(h), m.outside);
  const int fx = std::max(x0, m.x0), tx = std::min(x0 + w, m.x0 + m.w);
  if (fx >= tx) {
    return out;
  }
  for (int y = std::max(y0, m.y0); y < std::min(y0 + h, m.y0 + m.h); y++) {
    const uint8_t *from = &m.px[size_t(y - m.y0) * size_t(m.w) + size_t(fx - m.x0)];
    std::copy(from, from + (tx - fx), &out[size_t(y - y0) * size_t(w) + size_t(fx - x0)]);
  }
  return out;
}

RasterMaskPtr raster_mask_make(RasterMask &&m)
{
  int x0 = m.w, y0 = m.h, x1 = 0, y1 = 0;
  for (int y = 0; y < m.h; y++) {
    const uint8_t *row = m.px.data() + size_t(y) * size_t(m.w);
    int a = 0, b = m.w;
    while (a < m.w && row[a] == m.outside) {
      a++;
    }
    if (a == m.w) {
      continue;
    }
    while (row[b - 1] == m.outside) {
      b--;
    }
    x0 = std::min(x0, a);
    x1 = std::max(x1, b);
    y0 = std::min(y0, y);
    y1 = y + 1;
  }
  if (x0 >= x1 || y0 >= y1) {
    if (m.outside == 0) {
      return nullptr;
    }
    x0 = y0 = x1 = y1 = 0;
  }
  auto out = std::make_shared<RasterMask>();
  out->pixel_size = m.pixel_size;
  out->outside = m.outside;
  out->serial = g_serial++;
  out->x0 = m.x0 + x0;
  out->y0 = m.y0 + y0;
  out->w = x1 - x0;
  out->h = y1 - y0;
  if (out->w > 0 && out->w == m.w && out->h == m.h) {
    out->px = std::move(m.px);
  }
  else if (out->w > 0) {
    out->px = mask_window(m, out->x0, out->y0, out->w, out->h);
  }
  return out;
}

RasterMaskPtr raster_mask_all(float pixel_size)
{
  RasterMask m;
  m.pixel_size = pixel_size;
  m.outside = 255;
  return raster_mask_make(std::move(m));
}

static uint8_t combined(uint8_t a, uint8_t b, RasterMaskMode mode)
{
  switch (mode) {
    case RasterMaskMode::New:
      return b;
    case RasterMaskMode::Add:
      return std::max(a, b);
    case RasterMaskMode::Subtract:
      return std::min(a, uint8_t(255 - b));
    case RasterMaskMode::Invert:
      return uint8_t((int(a) * (255 - b) + int(b) * (255 - a) + 127) / 255);
    case RasterMaskMode::Intersect:
      return std::min(a, b);
  }
  return b;
}

RasterMaskPtr raster_mask_combine(const RasterMaskPtr &base, const RasterMaskPtr &add, RasterMaskMode mode)
{
  if (mode == RasterMaskMode::New) {
    return add;
  }
  if (!base) {
    return mode == RasterMaskMode::Add || mode == RasterMaskMode::Invert ? add : nullptr;
  }
  if (!add) {
    return mode == RasterMaskMode::Intersect ? nullptr : base;
  }
  RasterMask out;
  out.pixel_size = base->pixel_size;
  out.outside = combined(base->outside, add->outside, mode);
  /* Both windows (one with nothing in it reaches nowhere). */
  int x0 = INT32_MAX, y0 = INT32_MAX, x1 = INT32_MIN, y1 = INT32_MIN;
  for (const RasterMask *m : {base.get(), add.get()}) {
    if (m->w > 0 && m->h > 0) {
      x0 = std::min(x0, m->x0);
      y0 = std::min(y0, m->y0);
      x1 = std::max(x1, m->x0 + m->w);
      y1 = std::max(y1, m->y0 + m->h);
    }
  }
  if (x0 < x1 && y0 < y1) {
    out.x0 = x0;
    out.y0 = y0;
    out.w = x1 - x0;
    out.h = y1 - y0;
    out.px = mask_window(*base, x0, y0, out.w, out.h);
    const std::vector<uint8_t> b = mask_window(*add, x0, y0, out.w, out.h);
    for (size_t i = 0; i < out.px.size(); i++) {
      out.px[i] = combined(out.px[i], b[i], mode);
    }
  }
  return raster_mask_make(std::move(out));
}

RasterMaskPtr raster_mask_inverted(const RasterMaskPtr &mask, float pixel_size)
{
  if (!mask) {
    return raster_mask_all(pixel_size);
  }
  RasterMask out = *mask;
  out.outside = uint8_t(255 - out.outside);
  for (uint8_t &v : out.px) {
    v = uint8_t(255 - v);
  }
  return raster_mask_make(std::move(out));
}

/* A mask's window grown by `pad` pixels either side, with its pixels there, to work on. */
static RasterMask padded(const RasterMask &m, int pad)
{
  RasterMask out;
  out.pixel_size = m.pixel_size;
  out.outside = m.outside;
  if (m.w > 0 && m.h > 0) {
    out.x0 = m.x0 - pad;
    out.y0 = m.y0 - pad;
    out.w = m.w + pad * 2;
    out.h = m.h + pad * 2;
    out.px = mask_window(m, out.x0, out.y0, out.w, out.h);
  }
  return out;
}

/* Each of a line's `n` pixels, `step` apart, made the most (or least) of those within `r` of it, in the same time
 * whatever `r` is: the most so far from either end of each block of 2r + 1 (van Herk's). */
static void spread_line(uint8_t *line, size_t step, int n, int r, bool grow, uint8_t outside, std::vector<uint8_t> &a,
                        std::vector<uint8_t> &left, std::vector<uint8_t> &right)
{
  const int k = 2 * r + 1, len = n + 2 * r;
  a.assign(size_t(len), outside);
  left.resize(size_t(len));
  right.resize(size_t(len));
  for (int i = 0; i < n; i++) {
    a[size_t(i + r)] = line[size_t(i) * step];
  }
  const auto pick = [grow](uint8_t p, uint8_t q) { return grow ? std::max(p, q) : std::min(p, q); };
  for (int i = 0; i < len; i++) {
    left[size_t(i)] = i % k == 0 ? a[size_t(i)] : pick(left[size_t(i - 1)], a[size_t(i)]);
  }
  for (int i = len - 1; i >= 0; i--) {
    right[size_t(i)] = i == len - 1 || i % k == k - 1 ? a[size_t(i)] : pick(right[size_t(i + 1)], a[size_t(i)]);
  }
  for (int i = 0; i < n; i++) {
    line[size_t(i) * step] = pick(right[size_t(i)], left[size_t(i + 2 * r)]);
  }
}

static void spread(RasterMask &m, int r, bool grow)
{
  if (r <= 0 || m.w <= 0) {
    return;
  }
  parallel_for(size_t(m.h), 32, [&](size_t begin, size_t end) {
    std::vector<uint8_t> a, l, q;
    for (size_t y = begin; y < end; y++) {
      spread_line(&m.px[y * size_t(m.w)], 1, m.w, r, grow, m.outside, a, l, q);
    }
  });
  parallel_for(size_t(m.w), 32, [&](size_t begin, size_t end) {
    std::vector<uint8_t> a, l, q;
    for (size_t x = begin; x < end; x++) {
      spread_line(&m.px[x], size_t(m.w), m.h, r, grow, m.outside, a, l, q);
    }
  });
}

/* Two box blurs each way: a soft fade about `radius` pixels either side. */
static std::vector<float> blurred(const RasterMask &m, int radius)
{
  std::vector<float> v(m.px.begin(), m.px.end());
  if (radius <= 0 || m.w <= 0) {
    return v;
  }
  const int r = std::max(1, int(std::lround(float(radius) / 2.0f)));
  const float outside = float(m.outside);
  const auto pass = [&](size_t lines, size_t jump, size_t n, size_t step) {
    parallel_for(lines, 32, [&](size_t begin, size_t end) {
      std::vector<float> src(n);
      for (size_t l = begin; l < end; l++) {
        for (size_t i = 0; i < n; i++) {
          src[i] = v[l * jump + i * step];
        }
        const auto at = [&](int64_t i) { return i < 0 || i >= int64_t(n) ? outside : src[size_t(i)]; };
        double sum = 0.0;
        for (int64_t i = -r; i <= r; i++) {
          sum += at(i);
        }
        for (int64_t i = 0; i < int64_t(n); i++) {
          v[l * jump + size_t(i) * step] = float(sum / (2 * r + 1));
          sum += at(i + r + 1) - at(i - r);
        }
      }
    });
  };
  for (int i = 0; i < 2; i++) {
    pass(size_t(m.h), size_t(m.w), size_t(m.w), 1);
    pass(size_t(m.w), 1, size_t(m.h), size_t(m.w));
  }
  return v;
}

static uint8_t byte_of(float v)
{
  return uint8_t(std::lround(std::clamp(v, 0.0f, 255.0f)));
}

RasterMaskPtr raster_mask_expanded(const RasterMaskPtr &mask, int pixels)
{
  if (!mask || pixels == 0) {
    return mask;
  }
  RasterMask m = padded(*mask, std::abs(pixels));
  spread(m, std::abs(pixels), pixels > 0);
  return raster_mask_make(std::move(m));
}

RasterMaskPtr raster_mask_border(const RasterMaskPtr &mask, int width)
{
  if (!mask || width <= 0) {
    return mask;
  }
  RasterMask outer = padded(*mask, width + 2);
  for (uint8_t &v : outer.px) {
    v = v >= 128 ? 255 : 0;
  }
  outer.outside = outer.outside >= 128 ? 255 : 0;
  RasterMask inner = outer;
  spread(outer, (width + 1) / 2, true);
  spread(inner, width / 2, false);
  for (size_t i = 0; i < outer.px.size(); i++) {
    outer.px[i] = uint8_t(std::max(0, int(outer.px[i]) - int(inner.px[i])));
  }
  outer.outside = 0;
  const std::vector<float> soft = blurred(outer, 1);
  for (size_t i = 0; i < outer.px.size(); i++) {
    outer.px[i] = byte_of(soft[i]);
  }
  return raster_mask_make(std::move(outer));
}

RasterMaskPtr raster_mask_smooth(const RasterMaskPtr &mask, int radius)
{
  if (!mask || radius <= 0) {
    return mask;
  }
  RasterMask m = padded(*mask, radius + 2);
  const std::vector<float> soft = blurred(m, radius);
  for (size_t i = 0; i < m.px.size(); i++) {
    m.px[i] = byte_of((soft[i] - 127.5f) * 3.0f + 127.5f);
  }
  return raster_mask_make(std::move(m));
}

RasterMaskPtr raster_mask_feather(const RasterMaskPtr &mask, int radius)
{
  if (!mask || radius <= 0) {
    return mask;
  }
  RasterMask m = padded(*mask, radius + 2);
  const std::vector<float> soft = blurred(m, radius);
  for (size_t i = 0; i < m.px.size(); i++) {
    m.px[i] = byte_of(soft[i]);
  }
  return raster_mask_make(std::move(m));
}

RasterMaskPtr raster_mask_shifted(const RasterMaskPtr &mask, int dx, int dy)
{
  if (!mask || (dx == 0 && dy == 0)) {
    return mask;
  }
  auto out = std::make_shared<RasterMask>(*mask);
  out->x0 += dx;
  out->y0 += dy;
  out->serial = g_serial++;
  /* No mask reaches past RASTER_MASK_REACH (joined with another far off, its window would hold everything between). */
  constexpr int reach = RASTER_MASK_REACH;
  if (out->w > 0 && (out->x0 < -reach || out->y0 < -reach || out->x0 + out->w > reach || out->y0 + out->h > reach)) {
    RasterMask cut;
    cut.pixel_size = out->pixel_size;
    cut.outside = out->outside;
    cut.x0 = std::clamp(out->x0, -reach, reach);
    cut.y0 = std::clamp(out->y0, -reach, reach);
    cut.w = std::clamp(out->x0 + out->w, -reach, reach) - cut.x0;
    cut.h = std::clamp(out->y0 + out->h, -reach, reach) - cut.y0;
    if (cut.w > 0 && cut.h > 0) {
      cut.px = mask_window(*out, cut.x0, cut.y0, cut.w, cut.h);
    }
    else {
      cut.w = cut.h = 0;
    }
    return raster_mask_make(std::move(cut));
  }
  return out;
}

/* A shape's mask from where it crosses each of eight lines a row of pixels (`crossings`, sorted, each two a span inside
 * it), the spans' ends read exactly along them. */
static RasterMaskPtr mask_from_spans(float pixel_size, double lo_x, double lo_y, double hi_x, double hi_y, bool antialias,
                                     const std::function<void(double y, std::vector<double> &r_x)> &crossings)
{
  const double reach = RASTER_MASK_REACH;
  const int x0 = int(std::floor(std::clamp(lo_x, -reach, reach))), x1 = int(std::ceil(std::clamp(hi_x, -reach, reach)));
  const int y0 = int(std::floor(std::clamp(lo_y, -reach, reach))), y1 = int(std::ceil(std::clamp(hi_y, -reach, reach)));
  if (x0 >= x1 || y0 >= y1) {
    return nullptr;
  }
  RasterMask m;
  m.pixel_size = pixel_size;
  m.x0 = x0;
  m.y0 = y0;
  m.w = x1 - x0;
  m.h = y1 - y0;
  m.px.assign(size_t(m.w) * size_t(m.h), 0);
  static constexpr int LINES = 8;
  parallel_for(size_t(m.h), 16, [&](size_t begin, size_t end) {
    std::vector<double> xs;
    std::vector<float> row;
    for (size_t j = begin; j < end; j++) {
      row.assign(size_t(m.w), 0.0f);
      for (int k = 0; k < LINES; k++) {
        xs.clear();
        crossings(double(y0) + double(j) + (k + 0.5) / LINES, xs);
        for (size_t i = 0; i + 1 < xs.size(); i += 2) {
          const double a = std::clamp(xs[i] - x0, 0.0, double(m.w)), b = std::clamp(xs[i + 1] - x0, 0.0, double(m.w));
          if (a >= b) {
            continue;
          }
          const int ia = int(a), ib = std::min(int(b), m.w - 1);
          if (ia == ib) {
            row[size_t(ia)] += float(b - a) / LINES;
            continue;
          }
          row[size_t(ia)] += float(ia + 1 - a) / LINES;
          for (int x = ia + 1; x < ib; x++) {
            row[size_t(x)] += 1.0f / LINES;
          }
          row[size_t(ib)] += float(b - ib) / LINES;
        }
      }
      for (int x = 0; x < m.w; x++) {
        const float v = row[size_t(x)];
        m.px[j * size_t(m.w) + size_t(x)] = antialias ? byte_of(v * 255.0f) : v >= 0.5f ? 255 : 0;
      }
    }
  });
  return raster_mask_make(std::move(m));
}

RasterMaskPtr raster_mask_box(float pixel_size, double x0, double y0, double x1, double y1, bool circle)
{
  if (x1 < x0) {
    std::swap(x0, x1);
  }
  if (y1 < y0) {
    std::swap(y0, y1);
  }
  if (!circle) {
    /* A box sits on whole pixels. */
    x0 = std::round(x0);
    y0 = std::round(y0);
    x1 = std::round(x1);
    y1 = std::round(y1);
    return mask_from_spans(pixel_size, x0, y0, x1, y1, false, [&](double, std::vector<double> &xs) {
      xs = {x0, x1};
    });
  }
  const double cx = (x0 + x1) * 0.5, cy = (y0 + y1) * 0.5, rx = (x1 - x0) * 0.5, ry = (y1 - y0) * 0.5;
  if (!(rx > 0.0 && ry > 0.0)) {
    return nullptr;
  }
  return mask_from_spans(pixel_size, x0, y0, x1, y1, true, [&](double y, std::vector<double> &xs) {
    const double t = (y - cy) / ry;
    if (std::abs(t) < 1.0) {
      const double half = rx * std::sqrt(1.0 - t * t);
      xs = {cx - half, cx + half};
    }
  });
}

RasterMaskPtr raster_mask_polygon(float pixel_size, const std::vector<float2> &points, bool antialias)
{
  if (points.size() < 3) {
    return nullptr;
  }
  double lo_x = 1e30, lo_y = 1e30, hi_x = -1e30, hi_y = -1e30;
  for (const float2 p : points) {
    lo_x = std::min(lo_x, double(p.x));
    lo_y = std::min(lo_y, double(p.y));
    hi_x = std::max(hi_x, double(p.x));
    hi_y = std::max(hi_y, double(p.y));
  }
  if (!std::isfinite(lo_x + lo_y + hi_x + hi_y)) {
    return nullptr;
  }
  /* The sides each row of pixels meets, so a long line costs a row only its own. */
  const double reach = RASTER_MASK_REACH;
  const int first = int(std::floor(std::clamp(lo_y, -reach, reach)));
  const int rows = int(std::ceil(std::clamp(hi_y, -reach, reach))) - first;
  std::vector<std::vector<uint32_t>> met(size_t(std::max(rows, 0)));
  for (size_t i = 0; i < points.size(); i++) {
    const float2 a = points[i], b = points[(i + 1) % points.size()];
    const int from = std::max(int(std::floor(std::clamp(double(std::min(a.y, b.y)), -reach, reach))) - first, 0);
    const int to = std::min(int(std::floor(std::clamp(double(std::max(a.y, b.y)), -reach, reach))) - first, rows - 1);
    for (int r = from; r <= to; r++) {
      met[size_t(r)].push_back(uint32_t(i));
    }
  }
  return mask_from_spans(pixel_size, lo_x, lo_y, hi_x, hi_y, antialias, [&](double y, std::vector<double> &xs) {
    for (const uint32_t i : met[size_t(int(std::floor(y)) - first)]) {
      const float2 a = points[i], b = points[(i + 1) % points.size()];
      if ((double(a.y) <= y) != (double(b.y) <= y)) {
        xs.push_back(double(a.x) + (double(b.x) - a.x) * (y - a.y) / (double(b.y) - a.y));
      }
    }
    std::sort(xs.begin(), xs.end());
  });
}

int64_t raster_mask_count(const RasterMaskPtr &mask)
{
  return mask ? int64_t(std::count_if(mask->px.begin(), mask->px.end(), [](uint8_t v) { return v >= 128; })) : 0;
}

std::vector<RasterMaskRun> raster_mask_edges(const RasterMask &m, int level)
{
  std::vector<RasterMaskRun> runs;
  if (m.w <= 0 || m.h <= 0) {
    return runs;
  }
  const int s = 1 << level;
  const auto floor_to = [s](int v) { return v >= 0 ? v / s : -((-v + s - 1) / s); };
  /* A block past the window each way, where the mask is its outside. */
  const int x0 = floor_to(m.x0) - 1, y0 = floor_to(m.y0) - 1;
  const int w = floor_to(m.x0 + m.w - 1) + 2 - x0, h = floor_to(m.y0 + m.h - 1) + 2 - y0;
  std::vector<uint8_t> in(size_t(w) * size_t(h));
  parallel_for(size_t(h), 32, [&](size_t begin, size_t end) {
    for (size_t j = begin; j < end; j++) {
      for (int i = 0; i < w; i++) {
        /* A block's middle pixel stands for it. */
        in[j * size_t(w) + size_t(i)] = m.at(int64_t(x0 + i) * s + s / 2, int64_t(y0 + int(j)) * s + s / 2) >= 128;
      }
    }
  });
  const auto at = [&](int i, int j) { return in[size_t(j) * size_t(w) + size_t(i)]; };
  for (int j = 1; j < h; j++) {
    for (int i = 0; i < w; i++) {
      if (at(i, j) == at(i, j - 1)) {
        continue;
      }
      const int from = i;
      while (i < w && at(i, j) != at(i, j - 1)) {
        i++;
      }
      runs.push_back({(x0 + from) * s, (y0 + j) * s, (x0 + i) * s, (y0 + j) * s});
    }
  }
  for (int i = 1; i < w; i++) {
    for (int j = 0; j < h; j++) {
      if (at(i, j) == at(i - 1, j)) {
        continue;
      }
      const int from = j;
      while (j < h && at(i, j) != at(i - 1, j)) {
        j++;
      }
      runs.push_back({(x0 + i) * s, (y0 + from) * s, (x0 + i) * s, (y0 + j) * s});
    }
  }
  return runs;
}

/* --- In a layer's pixels. --- */

float RasterClip::at(int64_t x, int64_t y) const
{
  const RasterMask &m = *mask;
  const Transform2D &t = to_mask;
  const double u = t.a * (double(x) + 0.5) + t.c * (double(y) + 0.5) + t.tx;
  const double v = t.b * (double(x) + 0.5) + t.d * (double(y) + 0.5) + t.ty;
  if (!(std::abs(u) < 1e9 && std::abs(v) < 1e9)) {
    return float(m.outside) / 255.0f;
  }
  /* Between the four pixels round a point of the mask. */
  const auto read = [&m](double px, double py) {
    px -= 0.5;
    py -= 0.5;
    const double fx = std::floor(px), fy = std::floor(py);
    const float kx = float(px - fx), ky = float(py - fy);
    const int64_t ix = int64_t(fx), iy = int64_t(fy);
    /* On a pixel's middle (the layer's pixels are the mask's): that pixel. */
    const int64_t nx = kx > 0.5f ? ix + 1 : ix, ny = ky > 0.5f ? iy + 1 : iy;
    if (std::abs(px - double(nx)) < 0.02 && std::abs(py - double(ny)) < 0.02) {
      return float(m.at(nx, ny));
    }
    const float a = float(m.at(ix, iy)) + (float(m.at(ix + 1, iy)) - float(m.at(ix, iy))) * kx;
    const float b = float(m.at(ix, iy + 1)) + (float(m.at(ix + 1, iy + 1)) - float(m.at(ix, iy + 1))) * kx;
    return a + (b - a) * ky;
  };
  /* A layer's pixel over several of the mask's: read at that many places in it. */
  const int n = std::clamp(int(std::lround(t.scale())), 1, 8);
  if (n == 1) {
    return read(u, v) / 255.0f;
  }
  float sum = 0.0f;
  for (int j = 0; j < n; j++) {
    for (int i = 0; i < n; i++) {
      const double dx = (i + 0.5) / n - 0.5, dy = (j + 0.5) / n - 0.5;
      sum += read(u + t.a * dx + t.c * dy, v + t.b * dx + t.d * dy);
    }
  }
  return sum / float(n * n) / 255.0f;
}

float RasterClip::over(int64_t x, int64_t y, int size) const
{
  const RasterMask &m = *mask;
  if (m.outside != 0 && m.outside != 255) {
    return -1.0f;
  }
  double lo_x = 1e30, lo_y = 1e30, hi_x = -1e30, hi_y = -1e30;
  for (int k = 0; k < 4; k++) {
    const double px = double(x) + (k & 1 ? size : 0), py = double(y) + (k & 2 ? size : 0);
    const double u = to_mask.a * px + to_mask.c * py + to_mask.tx, v = to_mask.b * px + to_mask.d * py + to_mask.ty;
    lo_x = std::min(lo_x, u);
    hi_x = std::max(hi_x, u);
    lo_y = std::min(lo_y, v);
    hi_y = std::max(hi_y, v);
  }
  if (m.w > 0 && hi_x + 2.0 > m.x0 && lo_x - 2.0 < double(m.x0) + m.w && hi_y + 2.0 > m.y0 &&
      lo_y - 2.0 < double(m.y0) + m.h)
  {
    return -1.0f;
  }
  return m.outside ? 1.0f : 0.0f;
}

float raster_mask_pixel_size(const Document &doc)
{
  return 2.0f / float(std::max(doc.height, 1));
}

std::shared_ptr<const RasterClip> raster_clip(const Document &doc, const Layer &layer)
{
  if (!doc.raster_selection) {
    return nullptr;
  }
  auto clip = std::make_shared<RasterClip>();
  clip->mask = doc.raster_selection;
  const float mask_px = std::max(doc.raster_selection->pixel_size, 1e-9f);
  const float ps = std::max(layer.raster.pixel_size, 1e-9f);
  clip->to_mask = Transform2D::scaling({1.0f / mask_px, 1.0f / mask_px}) * layer_world_transform(doc, layer.id) *
                  Transform2D::scaling({ps, ps});
  return clip;
}

/* Each of `keys`' tiles made again from its pixels (premultiplied floats) as `change` leaves them. */
static void tiles_changed(RasterImage &image, const std::vector<int64_t> &keys,
                          const std::function<void(int64_t key, std::vector<float> &px)> &change)
{
  std::vector<RasterTilePtr> made(keys.size());
  parallel_for(keys.size(), 1, [&](size_t begin, size_t end) {
    std::vector<float> px(size_t(T) * T * 4);
    for (size_t k = begin; k < end; k++) {
      const auto it = image.tiles.find(keys[k]);
      if (it != image.tiles.end()) {
        raster_tile_floats(*it->second, px.data());
      }
      else {
        std::fill(px.begin(), px.end(), 0.0f);
      }
      change(keys[k], px);
      made[k] = raster_tile_make(px.data());
    }
  });
  for (size_t k = 0; k < keys.size(); k++) {
    if (made[k]) {
      image.tiles[keys[k]] = std::move(made[k]);
    }
    else {
      image.tiles.erase(keys[k]);
    }
  }
}

void raster_fill(RasterImage &image, const RasterClip &clip, const Document &doc, Color color, bool behind_soft)
{
  OANIM_PROFILE("raster_fill");
  /* Where the mask's window reaches (and the frame, past which a selection without end isn't filled), in the layer's
   * pixels. */
  const RasterMask &m = *clip.mask;
  const double half_w = double(doc.width) / double(std::max(doc.height, 1)) / m.pixel_size, half_h = 1.0 / m.pixel_size;
  double box[4] = {-half_w, -half_h, half_w, half_h};
  if (m.outside == 0) {
    box[0] = m.x0;
    box[1] = m.y0;
    box[2] = double(m.x0) + m.w;
    box[3] = double(m.y0) + m.h;
  }
  else if (m.w > 0) {
    box[0] = std::min(box[0], double(m.x0));
    box[1] = std::min(box[1], double(m.y0));
    box[2] = std::max(box[2], double(m.x0) + m.w);
    box[3] = std::max(box[3], double(m.y0) + m.h);
  }
  const Transform2D to_layer = clip.to_mask.inverted();
  float2 lo(1e30f, 1e30f), hi(-1e30f, -1e30f);
  for (int k = 0; k < 4; k++) {
    const float2 p = to_layer.apply({float(box[k & 1 ? 2 : 0]), float(box[k & 2 ? 3 : 1])});
    lo = float2(std::min(lo.x, p.x), std::min(lo.y, p.y));
    hi = float2(std::max(hi.x, p.x), std::max(hi.y, p.y));
  }
  if (!(lo.x < hi.x && lo.y < hi.y) || !std::isfinite(lo.x + lo.y + hi.x + hi.y) || hi.x - lo.x > 65536.0f ||
      hi.y - lo.y > 65536.0f)
  {
    return;
  }
  const float px0 = std::floor(lo.x + 0.01f), py0 = std::floor(lo.y + 0.01f);
  const float px1 = std::ceil(hi.x - 0.01f), py1 = std::ceil(hi.y - 0.01f);
  std::vector<int64_t> keys;
  for (int ty = int(std::floor(py0 / T)); ty <= int(std::floor((py1 - 1.0f) / T)); ty++) {
    for (int tx = int(std::floor(px0 / T)); tx <= int(std::floor((px1 - 1.0f) / T)); tx++) {
      if (clip.over(int64_t(tx) * T, int64_t(ty) * T, T) != 0.0f) {
        keys.push_back(raster_tile_key(tx, ty));
      }
    }
  }
  /* A selection without end: the pixels that reach into that box as it lies on a turned layer, too. */
  const double reach_x = 0.5 * (std::fabs(clip.to_mask.a) + std::fabs(clip.to_mask.c)) - 0.01;
  const double reach_y = 0.5 * (std::fabs(clip.to_mask.b) + std::fabs(clip.to_mask.d)) - 0.01;
  tiles_changed(image, keys, [&](int64_t key, std::vector<float> &px) {
    const int64_t x0 = int64_t(raster_tile_x(key)) * T, y0 = int64_t(raster_tile_y(key)) * T;
    for (int y = 0; y < T; y++) {
      for (int x = 0; x < T; x++) {
        if (m.outside) {
          const float2 at = clip.to_mask.apply({float(x0 + x) + 0.5f, float(y0 + y) + 0.5f});
          if (at.x < box[0] - reach_x || at.x > box[2] + reach_x || at.y < box[1] - reach_y || at.y > box[3] + reach_y) {
            continue;
          }
        }
        const float s = clip.at(x0 + x, y0 + y);
        if (s <= 0.0f) {
          continue;
        }
        float *o = &px[(size_t(y) * T + size_t(x)) * 4];
        if (behind_soft && o[3] < 1.0f) {
          /* Behind half-transparent paint (the Fill Bucket's): what is there stays over it. */
          const float under = s * (1.0f - o[3]);
          o[0] += color.r * under;
          o[1] += color.g * under;
          o[2] += color.b * under;
          o[3] += under;
          continue;
        }
        o[0] = color.r * s + o[0] * (1.0f - s);
        o[1] = color.g * s + o[1] * (1.0f - s);
        o[2] = color.b * s + o[2] * (1.0f - s);
        o[3] = s + o[3] * (1.0f - s);
      }
    }
  });
}

/* The picture's tiles the mask reaches. */
static std::vector<int64_t> tiles_reached(const RasterImage &image, const RasterClip &clip)
{
  std::vector<int64_t> keys;
  for (const auto &[key, tile] : image.tiles) {
    if (clip.over(int64_t(raster_tile_x(key)) * T, int64_t(raster_tile_y(key)) * T, T) != 0.0f) {
      keys.push_back(key);
    }
  }
  return keys;
}

/* Every pixel of a tile times how much of it is selected (or isn't: `rest`). */
static void tile_masked(int64_t key, const RasterClip &clip, bool rest, std::vector<float> &px)
{
  const int64_t x0 = int64_t(raster_tile_x(key)) * T, y0 = int64_t(raster_tile_y(key)) * T;
  for (int y = 0; y < T; y++) {
    for (int x = 0; x < T; x++) {
      const float s = clip.at(x0 + x, y0 + y);
      const float k = rest ? 1.0f - s : s;
      float *o = &px[(size_t(y) * T + size_t(x)) * 4];
      for (int c = 0; c < 4; c++) {
        o[c] *= k;
      }
    }
  }
}

void raster_clear(RasterImage &image, const RasterClip &clip)
{
  OANIM_PROFILE("raster_clear");
  tiles_changed(image, tiles_reached(image, clip),
                [&](int64_t key, std::vector<float> &px) { tile_masked(key, clip, true, px); });
}

RasterImage raster_copy(const RasterImage &image, const RasterClip &clip)
{
  OANIM_PROFILE("raster_copy");
  RasterImage out = image;
  const std::vector<int64_t> keys = tiles_reached(image, clip);
  out.tiles.clear();
  for (const int64_t key : keys) {
    out.tiles[key] = image.tiles.at(key);
  }
  tiles_changed(out, keys, [&](int64_t key, std::vector<float> &px) { tile_masked(key, clip, false, px); });
  return out;
}

RasterImage raster_laid(const RasterImage &under, const RasterImage &top, int dx, int dy)
{
  OANIM_PROFILE("raster_laid");
  RasterImage out = under;
  /* The tiles the moved ones reach: up to four each. */
  const auto floor_tile = [](int64_t v) { return int(std::floor(double(v) / T)); };
  std::vector<int64_t> keys;
  for (const auto &[key, tile] : top.tiles) {
    const int64_t x0 = int64_t(raster_tile_x(key)) * T + dx, y0 = int64_t(raster_tile_y(key)) * T + dy;
    for (int ty = floor_tile(y0); ty <= floor_tile(y0 + T - 1); ty++) {
      for (int tx = floor_tile(x0); tx <= floor_tile(x0 + T - 1); tx++) {
        keys.push_back(raster_tile_key(tx, ty));
      }
    }
  }
  std::sort(keys.begin(), keys.end());
  keys.erase(std::unique(keys.begin(), keys.end()), keys.end());
  tiles_changed(out, keys, [&](int64_t key, std::vector<float> &px) {
    const int64_t x0 = int64_t(raster_tile_x(key)) * T, y0 = int64_t(raster_tile_y(key)) * T;
    const int stx = floor_tile(x0 - dx), sty = floor_tile(y0 - dy);
    for (int j = 0; j < 2; j++) {
      for (int i = 0; i < 2; i++) {
        const auto it = top.tiles.find(raster_tile_key(stx + i, sty + j));
        if (it == top.tiles.end()) {
          continue;
        }
        const RasterTile &from = *it->second;
        const int64_t ox = int64_t(stx + i) * T + dx - x0, oy = int64_t(sty + j) * T + dy - y0;
        for (int64_t y = std::max<int64_t>(oy, 0); y < std::min<int64_t>(oy + T, T); y++) {
          for (int64_t x = std::max<int64_t>(ox, 0); x < std::min<int64_t>(ox + T, T); x++) {
            const uint16_t *q = &from.rgba[(size_t(y - oy) * T + size_t(x - ox)) * 4];
            const float a = raster_float(q[3]);
            if (a <= 0.0f) {
              continue;
            }
            float *o = &px[(size_t(y) * T + size_t(x)) * 4];
            for (int c = 0; c < 4; c++) {
              o[c] = raster_float(q[c]) + o[c] * (1.0f - a);
            }
          }
        }
      }
    }
  });
  return out;
}

}  // namespace oanim
