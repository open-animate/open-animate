#include "data/raster_trace.hh"

#include <algorithm>
#include <cfloat>
#include <cmath>
#include <unordered_map>

#include "core/profile.hh"
#include "data/ink_stroke.hh"
#include "data/raster.hh"

namespace oanim {

/* The most pixels read of a picture. */
static constexpr int64_t TRACE_MOST = 200'000'000;
/* The most outlines made: a noisy picture's hundreds of thousands would be no use, and take minutes. */
static constexpr size_t TRACE_OUTLINES = 5000;

TracePicture trace_picture(const RasterImage &image, bool *r_too_big)
{
  *r_too_big = false;
  TracePicture out;
  if (image.tiles.empty()) {
    return out;
  }
  constexpr int T = RASTER_TILE;
  int tx0 = INT32_MAX, ty0 = INT32_MAX, tx1 = INT32_MIN, ty1 = INT32_MIN;
  for (const auto &[key, tile] : image.tiles) {
    tx0 = std::min(tx0, raster_tile_x(key));
    ty0 = std::min(ty0, raster_tile_y(key));
    tx1 = std::max(tx1, raster_tile_x(key));
    ty1 = std::max(ty1, raster_tile_y(key));
  }
  const int64_t w = (int64_t(tx1) - tx0 + 1) * T, h = (int64_t(ty1) - ty0 + 1) * T;
  if (w > TRACE_MOST || h > TRACE_MOST || w * h > TRACE_MOST) {
    *r_too_big = true;
    return out;
  }
  out.w = int(w);
  out.h = int(h);
  out.pixel = {image.pixel_size, image.pixel_size};
  out.origin = float2(float(tx0) * T, float(ty0) * T) * image.pixel_size;
  out.rgba.assign(size_t(w) * size_t(h) * 4, 0);
  for (const auto &[key, tile] : image.tiles) {
    const size_t x0 = size_t(raster_tile_x(key) - tx0) * T, y0 = size_t(raster_tile_y(key) - ty0) * T;
    for (size_t y = 0; y < size_t(T); y++) {
      for (size_t i = 0; i < size_t(T) * 4; i++) {
        out.rgba[((y0 + y) * size_t(w) + x0) * 4 + i] =
            uint8_t(std::clamp(raster_float(tile->rgba[y * T * 4 + i]), 0.0f, 1.0f) * 255.0f + 0.5f);
      }
    }
  }
  return out;
}

/* How dark a pixel looks on white paper. */
static uint8_t darkness(const uint8_t *q)
{
  const float l = 0.299f * q[0] + 0.587f * q[1] + 0.114f * q[2] + float(255 - q[3]);
  return uint8_t(std::clamp(255.0f - l, 0.0f, 255.0f) + 0.5f);
}

bool trace_paper(const TracePicture &picture)
{
  int x0 = picture.w, y0 = picture.h, x1 = -1, y1 = -1;
  for (int y = 0; y < picture.h; y++) {
    for (int x = 0; x < picture.w; x++) {
      if (picture.rgba[(size_t(y) * size_t(picture.w) + size_t(x)) * 4 + 3]) {
        x0 = std::min(x0, x);
        x1 = std::max(x1, x);
        y0 = std::min(y0, y);
        y1 = y;
      }
    }
  }
  if (x1 < 0) {
    return false;
  }
  bool dark = false, light = false;
  for (int y = y0; y <= y1; y++) {
    for (int x = x0; x <= x1; x++) {
      const uint8_t *q = &picture.rgba[(size_t(y) * size_t(picture.w) + size_t(x)) * 4];
      if (q[3] < 250) {
        return false;
      }
      const uint8_t d = darkness(q);
      dark = dark || d >= 128;
      light = light || d < 128;
    }
  }
  return dark && light;
}

namespace {

using Ring = std::vector<float2>;

float2 scaled(float2 p, float2 by)
{
  return {p.x * by.x, p.y * by.y};
}

float ring_area(const Ring &ring)
{
  double sum = 0.0;
  for (size_t i = 0; i < ring.size(); i++) {
    const float2 a = ring[i], b = ring[(i + 1) % ring.size()];
    sum += double(a.x) * b.y - double(b.x) * a.y;
  }
  return float(sum * 0.5);
}

bool ring_holds(const Ring &ring, float2 p)
{
  bool in = false;
  for (size_t i = 0, j = ring.size() - 1; i < ring.size(); j = i++) {
    const float2 a = ring[i], b = ring[j];
    if ((a.y > p.y) != (b.y > p.y) && p.x < (b.x - a.x) * (p.y - a.y) / (b.y - a.y) + a.x) {
      in = !in;
    }
  }
  return in;
}

/* How much paint is at each pixel's middle, by the settings. */
struct Field {
  int w, h;
  std::vector<uint8_t> v;
  /* Pixel (-1, -1) to (w, h): clear around the picture. */
  float at(int x, int y) const
  {
    return x < 0 || y < 0 || x >= w || y >= h ? 0.0f : float(v[size_t(y) * size_t(w) + size_t(x)]);
  }
};

/* The lines along which the field is `level`, round the paint with it on their left (areas anticlockwise, holes
 * clockwise), in pixels from the picture's corner: marching squares between the pixels' middles, so a soft edge is
 * followed to a part of a pixel. */
std::vector<Ring> field_rings(const Field &f, float level)
{
  const int64_t stride = f.w + 2;
  /* An edge of the grid of middles: going right (even) or up (odd) from a middle. */
  const auto edge = [stride](int x, int y, bool up) { return (int64_t(y + 1) * stride + (x + 1)) * 2 + (up ? 1 : 0); };
  const auto place = [&](int64_t id) {
    const int x = int((id / 2) % stride) - 1, y = int((id / 2) / stride) - 1;
    const bool up = id & 1;
    const float a = f.at(x, y), b = up ? f.at(x, y + 1) : f.at(x + 1, y);
    const float t = std::clamp((level - a) / (b - a), 0.02f, 0.98f);
    return float2(float(x) + 0.5f + (up ? 0.0f : t), float(y) + 0.5f + (up ? t : 0.0f));
  };
  std::unordered_map<int64_t, int64_t> next;
  std::vector<int64_t> order;
  for (int y = -1; y < f.h; y++) {
    for (int x = -1; x < f.w; x++) {
      const float v00 = f.at(x, y), v10 = f.at(x + 1, y), v01 = f.at(x, y + 1), v11 = f.at(x + 1, y + 1);
      const int code = (v00 >= level ? 1 : 0) | (v10 >= level ? 2 : 0) | (v11 >= level ? 4 : 0) | (v01 >= level ? 8 : 0);
      if (code == 0 || code == 15) {
        continue;
      }
      const int64_t bottom = edge(x, y, false), top = edge(x, y + 1, false), left = edge(x, y, true),
                    right = edge(x + 1, y, true);
      const auto add = [&](int64_t from, int64_t to) {
        next[from] = to;
        order.push_back(from);
      };
      const bool middle = (v00 + v10 + v01 + v11) * 0.25f >= level;
      switch (code) {
        case 1: add(bottom, left); break;
        case 2: add(right, bottom); break;
        case 3: add(right, left); break;
        case 4: add(top, right); break;
        case 6: add(top, bottom); break;
        case 7: add(top, left); break;
        case 8: add(left, top); break;
        case 9: add(bottom, top); break;
        case 11: add(right, top); break;
        case 12: add(left, right); break;
        case 13: add(bottom, right); break;
        case 14: add(left, bottom); break;
        case 5:
          add(bottom, middle ? right : left);
          add(top, middle ? left : right);
          break;
        case 10:
          add(right, middle ? top : bottom);
          add(left, middle ? bottom : top);
          break;
      }
    }
  }
  std::vector<Ring> rings;
  for (const int64_t start : order) {
    Ring ring;
    /* Round from `start`, each edge used up as it is passed. */
    int64_t at = start;
    for (auto step = next.find(at); step != next.end(); step = next.find(at)) {
      ring.push_back(place(at));
      at = step->second;
      next.erase(step);
    }
    if (ring.size() >= 3) {
      rings.push_back(std::move(ring));
    }
  }
  return rings;
}

/* A ring every `step` pixels of its way round. */
Ring ring_even(const Ring &ring, float step)
{
  double length = 0.0;
  for (size_t i = 0; i < ring.size(); i++) {
    length += distance(ring[i], ring[(i + 1) % ring.size()]);
  }
  const int n = std::max(int(std::lround(length / step)), 8);
  const double each = length / n;
  Ring out;
  out.reserve(size_t(n));
  double gone = 0.0;
  for (size_t i = 0; i < ring.size() && int(out.size()) < n; i++) {
    const float2 a = ring[i], b = ring[(i + 1) % ring.size()];
    const double side = distance(a, b);
    while (int(out.size()) < n && double(out.size()) * each <= gone + side) {
      out.push_back(side > 1e-9 ? lerp(a, b, float((double(out.size()) * each - gone) / side)) : a);
    }
    gone += side;
  }
  return out;
}

float turn_between(float2 a, float2 b)
{
  return std::acos(std::clamp(dot(normalize(a), normalize(b)), -1.0f, 1.0f));
}

/* Where two lines cross, each the best through the points from `from` to `to` steps away from `i`. */
bool corner_at(const Ring &p, int i, int from, int to, float2 *r_at)
{
  const int n = int(p.size());
  float2 mid[2], dir[2];
  for (int side = 0; side < 2; side++) {
    const int s = side ? 1 : -1;
    const float2 a = p[size_t((i + s * from + n * 4) % n)], b = p[size_t((i + s * to + n * 4) % n)];
    mid[side] = a;
    dir[side] = normalize(b - a);
  }
  const float den = dir[0].x * dir[1].y - dir[0].y * dir[1].x;
  if (std::abs(den) < 0.2f) {
    return false;
  }
  const float2 d = mid[1] - mid[0];
  *r_at = mid[0] + dir[0] * ((d.x * dir[1].y - d.y * dir[1].x) / den);
  return true;
}

/* A ring without the pixels' own steps, its corners single points: ready to fit curves to. */
Ring ring_cleaned(const Ring &ring)
{
  const Ring p = ring_even(ring, 1.0f);
  const int n = int(p.size());
  const auto at = [&](int i) { return p[size_t(((i % n) + n) % n)]; };
  /* Corners: where it turns sharply, as much within a short way as within a longer one (a small circle turns half as
   * much in half the way). */
  const int far = std::clamp(n / 8, 2, 5), near = std::max(far / 2 + 1, 2);
  std::vector<float> turn(static_cast<size_t>(n));
  for (int i = 0; i < n; i++) {
    const float a = turn_between(at(i) - at(i - far), at(i + far) - at(i));
    const float b = turn_between(at(i) - at(i - near), at(i + near) - at(i));
    if (a > 50.0f * PI / 180.0f && b > a * 0.72f) {
      turn[size_t(i)] = a + b * 0.01f;
    }
  }
  std::vector<bool> corner(static_cast<size_t>(n));
  std::vector<float2> tip(static_cast<size_t>(n));
  for (int i = 0; i < n; i++) {
    bool most = turn[size_t(i)] > 0.0f;
    for (int k = 1; k <= far && most; k++) {
      most = turn[size_t(i)] > turn[size_t((i - k + n) % n)] && turn[size_t(i)] >= turn[size_t((i + k) % n)];
    }
    if (most) {
      corner[size_t(i)] = true;
      float2 c;
      tip[size_t(i)] = n > 16 && corner_at(p, i, 2, far, &c) && distance(c, at(i)) < 1.5f ? c : at(i);
    }
  }
  /* The rest smoothed a little, not across a corner. */
  Ring now = p;
  for (int i = 0; i < n; i++) {
    if (corner[size_t(i)]) {
      now[size_t(i)] = tip[size_t(i)];
    }
  }
  for (int pass = 0; pass < (n < 24 ? 1 : 3); pass++) {
    const Ring was = now;
    for (int i = 0; i < n; i++) {
      if (!corner[size_t(i)]) {
        now[size_t(i)] = was[size_t(i)] * 0.5f + (was[size_t((i + n - 1) % n)] + was[size_t((i + 1) % n)]) * 0.25f;
      }
    }
  }
  /* Beside a corner the edge was rounded off by the pixels: straight to the tip from a little way along. */
  Ring out;
  for (int i = 0; i < n; i++) {
    const bool beside = !corner[size_t(i)] && (corner[size_t((i + 1) % n)] || corner[size_t((i + n - 1) % n)]);
    if (!beside || n < 16) {
      out.push_back(now[size_t(i)]);
    }
  }
  return out;
}

struct Piece {
  std::vector<Ring> rings;
  float area = 0.0f;
  float2 lo, hi;
};

/* The colour most of a piece has, as it looks there (its own opacity too). */
Color piece_color(const TracePicture &picture, const Piece &piece, bool by_darkness)
{
  struct Bin {
    uint32_t count = 0;
    double sum[4] = {};
  };
  std::unordered_map<uint32_t, Bin> bins;
  const int y0 = std::max(int(std::floor(piece.lo.y)), 0), y1 = std::min(int(std::ceil(piece.hi.y)), picture.h);
  std::vector<std::vector<float>> cross(size_t(std::max(y1 - y0, 0)));
  for (const Ring &ring : piece.rings) {
    for (size_t i = 0; i < ring.size(); i++) {
      const float2 a = ring[i], b = ring[(i + 1) % ring.size()];
      const float lo = std::min(a.y, b.y), hi = std::max(a.y, b.y);
      for (int y = std::max(int(std::ceil(lo - 0.5f)), y0); y < y1 && float(y) + 0.5f < hi; y++) {
        cross[size_t(y - y0)].push_back(a.x + (b.x - a.x) * (float(y) + 0.5f - a.y) / (b.y - a.y));
      }
    }
  }
  const Bin *best = nullptr;
  for (int y = y0; y < y1; y++) {
    std::vector<float> &xs = cross[size_t(y - y0)];
    std::sort(xs.begin(), xs.end());
    for (size_t k = 0; k + 1 < xs.size(); k += 2) {
      for (int x = std::max(int(std::ceil(xs[k] - 0.5f)), 0); x < picture.w && float(x) + 0.5f < xs[k + 1]; x++) {
        const uint8_t *q = &picture.rgba[(size_t(y) * size_t(picture.w) + size_t(x)) * 4];
        if (q[3] == 0) {
          continue;
        }
        const double a = q[3] / 255.0;
        double c[4] = {q[0] / 255.0 / a, q[1] / 255.0 / a, q[2] / 255.0 / a, by_darkness ? 1.0 : a};
        uint32_t bin = 0;
        for (double &v : c) {
          v = std::min(v, 1.0);
          bin = bin << 4 | uint32_t(std::min(int(v * 16.0), 15));
        }
        Bin &b = bins[bin];
        b.count++;
        for (int i = 0; i < 4; i++) {
          b.sum[i] += c[i];
        }
      }
    }
  }
  for (const auto &[key, b] : bins) {
    if (!best || b.count > best->count) {
      best = &b;
    }
  }
  if (!best) {
    return {0.0f, 0.0f, 0.0f, 1.0f};
  }
  const double n = best->count;
  /* All but solid is solid: an anti-aliased hairline has no quite solid pixel. */
  const float a = float(best->sum[3] / n);
  return {float(best->sum[0] / n), float(best->sum[1] / n), float(best->sum[2] / n), a > 0.97f ? 1.0f : a};
}

}  // namespace

int trace_shapes(const TracePicture &picture, const TraceSettings &settings, const Style &style, VectorDrawing &drawing,
                 int *r_left_out, int *r_specks)
{
  OANIM_PROFILE("raster_trace");
  if (picture.empty()) {
    return 0;
  }
  const bool dark = settings.by == TraceBy::Darkness;
  Field field{picture.w, picture.h, std::vector<uint8_t>(size_t(picture.w) * size_t(picture.h))};
  for (size_t i = 0; i < field.v.size(); i++) {
    field.v[i] = dark ? darkness(&picture.rgba[i * 4]) : picture.rgba[i * 4 + 3];
  }
  const float level = std::clamp(settings.threshold, 1.0f, 99.0f) * 2.55f;
  std::vector<std::pair<Ring, float>> rings;
  for (Ring &ring : field_rings(field, level)) {
    const float area = ring_area(ring);
    if (std::abs(area) >= float(std::max(settings.specks, 0))) {
      rings.emplace_back(std::move(ring), area);
    }
    else if (r_specks) {
      (*r_specks)++;
    }
  }
  /* The biggest kept. (A hole is smaller than what it is in, so none is left without it.) */
  if (r_left_out) {
    *r_left_out = int(rings.size() - std::min(rings.size(), TRACE_OUTLINES));
  }
  if (rings.size() > TRACE_OUTLINES) {
    std::stable_sort(rings.begin(), rings.end(),
                     [](const auto &a, const auto &b) { return std::abs(a.second) > std::abs(b.second); });
    rings.resize(TRACE_OUTLINES);
  }
  std::vector<Piece> pieces;
  std::vector<std::pair<Ring, float>> holes;
  for (auto &[ring, area] : rings) {
    if (area < 0.0f) {
      holes.emplace_back(std::move(ring), -area);
      continue;
    }
    Piece piece;
    piece.area = area;
    piece.lo = piece.hi = ring.front();
    for (const float2 &p : ring) {
      piece.lo = float2(std::min(piece.lo.x, p.x), std::min(piece.lo.y, p.y));
      piece.hi = float2(std::max(piece.hi.x, p.x), std::max(piece.hi.y, p.y));
    }
    piece.rings.push_back(std::move(ring));
    pieces.push_back(std::move(piece));
  }
  std::stable_sort(pieces.begin(), pieces.end(), [](const Piece &a, const Piece &b) { return a.area > b.area; });
  /* A hole is in the smallest area round it. */
  for (auto &[ring, area] : holes) {
    const float2 p = ring.front();
    for (size_t i = pieces.size(); i-- > 0;) {
      Piece &piece = pieces[i];
      if (piece.area > area && p.x >= piece.lo.x && p.x <= piece.hi.x && p.y >= piece.lo.y && p.y <= piece.hi.y &&
          ring_holds(piece.rings.front(), p))
      {
        piece.rings.push_back(std::move(ring));
        break;
      }
    }
  }
  /* A tenth of a pixel off at 0%, half at 50%, two and a half at 100%. */
  const float tolerance = 0.1f * std::pow(25.0f, std::clamp(settings.smoothness, 0.0f, 100.0f) / 100.0f);
  int made = 0;
  for (const Piece &piece : pieces) {
    Shape shape;
    shape.style = style;
    shape.style.fill = piece_color(picture, piece, dark);
    shape.has_fill = true;
    shape.has_outline = false;
    shape.fill_rule = piece.rings.size() > 1 ? FillRule::EvenOdd : FillRule::Loops;
    for (const Ring &ring : piece.rings) {
      const std::vector<InkKnot> knots = ink_fit_ring(ring_cleaned(ring), tolerance, 1.0f);
      if (knots.size() < 3) {
        continue;
      }
      Curve curve;
      curve.closed = true;
      for (const InkKnot &knot : knots) {
        CurvePoint cp{drawing_add_point(drawing, picture.origin + scaled(knot.pos, picture.pixel))};
        cp.curvature = knot.corner ? CURVATURE_PEAKED : CURVATURE_SMOOTH;
        cp.aligned = !knot.corner;
        curve_point_set_handles(cp, scaled(knot.handle_in, picture.pixel), scaled(knot.handle_out, picture.pixel));
        curve.points.push_back(cp);
      }
      drawing.curves.push_back(std::move(curve));
      for (int s = 0; s < drawing.curves.back().segment_count(); s++) {
        shape.edges.push_back({int(drawing.curves.size()) - 1, s});
      }
    }
    if (!shape.edges.empty()) {
      drawing.shapes.push_back(std::move(shape));
      made++;
    }
  }
  drawing_ensure_ids(drawing);
  return made;
}

}  // namespace oanim
