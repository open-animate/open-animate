#include "gpu/line_art_trim.hh"

#include <algorithm>
#include <cmath>
#include <limits>

#include "anim/edit_pose.hh"
#include "core/parallel.hh"
#include "core/profile.hh"
#include "data/document.hh"
#include "data/fill_bucket.hh"
#include "data/layer.hh"

namespace oanim {

/* The most pixels the grid has: line art bigger than that is read in bigger ones. */
static constexpr float GRID_MOST = 4.0e6f;
/* How much of a line outside its area shows while it is drawn. */
static constexpr float OUTSIDE_OPACITY = 0.25f;

int32_t LineArtRegions::at(float2 p) const
{
  if (!std::isfinite(p.x) || !std::isfinite(p.y) || std::abs(p.x / ps) > 1e9f || std::abs(p.y / ps) > 1e9f) {
    return 1;
  }
  const int64_t x = int64_t(std::floor(p.x / ps)) - x0, y = int64_t(std::floor(p.y / ps)) - y0;
  return x < 0 || y < 0 || x >= w || y >= h ? 1 : area[size_t(y) * size_t(w) + size_t(x)];
}

namespace {

/* Everything the areas are made from, to tell whether those last made still hold. */
struct Source {
  uint64_t layer = 0;
  Transform2D to_painted;
  VectorDrawing drawing;
  LineArtCuts cuts;
  RasterImage picture;
  bool raster = false;
};

bool source_same(const Source &a, const Source &b)
{
  const Transform2D &p = a.to_painted, &q = b.to_painted;
  return a.layer == b.layer && a.raster == b.raster && p.a == q.a && p.b == q.b && p.c == q.c && p.d == q.d &&
         p.tx == q.tx && p.ty == q.ty &&
         (a.raster ? a.picture.pixel_size == b.picture.pixel_size && a.picture.tiles == b.picture.tiles :
                     a.cuts.mark == b.cuts.mark && a.drawing == b.drawing);
}

/* Each open pixel's area. The parts a ball `r` pixels in radius can be in are told apart first; what is left (corners,
 * narrow places, the gaps) goes to the one it is reached from first, so two that meet through a gap part in its middle. */
void areas_find(LineArtRegions &out, const std::vector<uint8_t> &walls, float r)
{
  const BucketGrid g{out.w, out.h};
  const size_t n = g.size();
  const std::vector<float> dist = bucket_wall_distance(g, walls);
  std::vector<int32_t> &area = out.area;
  area.assign(n, 0);
  std::vector<int32_t> queue;
  queue.reserve(n);
  const int w = out.w, h = out.h;
  const auto each_near = [&](int32_t i, auto &&f) {
    const int x = i % w, y = i / w;
    if (x > 0) {
      f(i - 1);
    }
    if (x < w - 1) {
      f(i + 1);
    }
    if (y > 0) {
      f(i - w);
    }
    if (y < h - 1) {
      f(i + w);
    }
  };
  const auto flood = [&](int32_t from, int32_t id, float least) {
    size_t next = queue.size();
    area[size_t(from)] = id;
    queue.push_back(from);
    for (; next < queue.size(); next++) {
      each_near(queue[next], [&](int32_t j) {
        if (!area[size_t(j)] && !walls[size_t(j)] && dist[size_t(j)] > least) {
          area[size_t(j)] = id;
          queue.push_back(j);
        }
      });
    }
  };
  /* The grid's edge is clear of the lines all round: outside. */
  flood(0, 1, r);
  int32_t made = 1;
  for (size_t i = 0; i < n; i++) {
    if (!area[i] && !walls[i] && dist[i] > r) {
      flood(int32_t(i), ++made, r);
    }
  }
  for (size_t next = 0; next < queue.size(); next++) {
    const int32_t id = area[size_t(queue[next])];
    each_near(queue[next], [&](int32_t j) {
      if (!area[size_t(j)] && !walls[size_t(j)]) {
        area[size_t(j)] = id;
        queue.push_back(j);
      }
    });
  }
  /* Areas too narrow for the ball anywhere. */
  for (size_t i = 0; i < n; i++) {
    if (!area[i] && !walls[i]) {
      flood(int32_t(i), ++made, -1.0f);
    }
  }
}

}  // namespace

std::shared_ptr<const LineArtRegions> line_art_regions(const Document &edited, const Layer &painted)
{
  /* The line art where it is seen: on the frame shown while its artwork is worked on through frame 0, and posed there. */
  const Document &doc = edited.placed_from && layer_find(*edited.placed_from, painted.id) ? *edited.placed_from :
                                                                                             document_as_shown(edited);
  if (!layer_find(doc, painted.id)) {
    return nullptr;
  }
  std::vector<const Layer *> layers = line_art_sources(doc, painted);
  std::erase_if(layers, [&](const Layer *l) { return l->id == painted.id; });
  if (layers.empty()) {
    return nullptr;
  }
  OANIM_PROFILE("line_art_regions");
  const Transform2D from_world = layer_world_transform(doc, painted.id).inverted();
  std::vector<Source> sources;
  for (const Layer *l : layers) {
    Source s;
    s.layer = l->id;
    s.to_painted = from_world * layer_world_transform(doc, l->id);
    s.raster = l->is_raster();
    if (s.raster) {
      s.picture = l->raster;
    }
    else {
      s.drawing = line_art_drawing(doc, *l);
      s.cuts = line_art_cuts(doc, *l, layers);
    }
    sources.push_back(std::move(s));
  }
  /* One of the document's pixels in the drawing's units. */
  const float pixel = 2.0f / float(std::max(doc.height, 1)) * from_world.scale();
  if (!std::isfinite(pixel) || !(pixel > 0.0f)) {
    return nullptr;
  }
  static std::vector<Source> kept_from;
  static float kept_pixel = 0.0f;
  static std::shared_ptr<const LineArtRegions> kept;
  if (kept && kept_pixel == pixel && std::equal(sources.begin(), sources.end(), kept_from.begin(), kept_from.end(), source_same)) {
    return kept;
  }
  float2 lo(1e30f, 1e30f), hi(-1e30f, -1e30f);
  const auto reach = [&](float2 p, float r) {
    if (std::isfinite(p.x) && std::isfinite(p.y)) {
      lo = {std::min(lo.x, p.x - r), std::min(lo.y, p.y - r)};
      hi = {std::max(hi.x, p.x + r), std::max(hi.y, p.y + r)};
    }
  };
  for (const Source &s : sources) {
    if (s.raster) {
      const float side = float(RASTER_TILE) * s.picture.pixel_size;
      for (const auto &[key, tile] : s.picture.tiles) {
        const int tx = raster_tile_x(key), ty = raster_tile_y(key);
        for (const float2 corner : {float2(0, 0), float2(1, 0), float2(0, 1), float2(1, 1)}) {
          reach(s.to_painted.apply({(float(tx) + corner.x) * side, (float(ty) + corner.y) * side}), 0.0f);
        }
      }
      continue;
    }
    float widest = 0.0f, line = 0.0f;
    for (const MeshPoint &p : s.drawing.points) {
      widest = std::max(widest, p.radius);
    }
    for (const Shape &shape : s.drawing.shapes) {
      line = std::max(line, shape.has_outline && !shape.hidden ? shape.style.line_width * 0.5f : 0.0f);
    }
    for (const std::vector<float2> &path : drawing_line_paths(s.drawing, 2.0f / float(std::max(doc.height, 1)))) {
      for (const float2 p : path) {
        reach(s.to_painted.apply(p), widest * line * s.to_painted.scale());
      }
    }
  }
  if (!(lo.x <= hi.x && lo.y <= hi.y)) {
    return nullptr;
  }
  auto out = std::make_shared<LineArtRegions>();
  const float margin = pixel * (LINE_ART_GAP + 4.0f);
  lo = lo - float2(margin, margin);
  hi = hi + float2(margin, margin);
  out->ps = std::max(pixel, std::sqrt((hi.x - lo.x) / GRID_MOST * (hi.y - lo.y)));
  LineArtWalls walls;
  walls.x0 = out->x0 = int64_t(std::floor(lo.x / out->ps));
  walls.y0 = out->y0 = int64_t(std::floor(lo.y / out->ps));
  walls.w = out->w = int(std::ceil(hi.x / out->ps) - double(out->x0)) + 1;
  walls.h = out->h = int(std::ceil(hi.y / out->ps) - double(out->y0)) + 1;
  if (out->w <= 0 || out->h <= 0 || float(out->w) * float(out->h) > GRID_MOST * 2.0f) {
    return nullptr;
  }
  walls.wall.assign(size_t(walls.w) * size_t(walls.h), 0);
  const Transform2D to_grid = Transform2D::scaling({1.0f / out->ps, 1.0f / out->ps});
  for (const Source &s : sources) {
    if (s.raster) {
      const float its = std::max(s.picture.pixel_size, 1e-9f);
      line_art_picture_walls(walls, s.picture, Transform2D::scaling({1.0f / its, 1.0f / its}) * s.to_painted.inverted() *
                                                   Transform2D::scaling({out->ps, out->ps}));
    }
    else {
      line_art_drawing_walls(walls, s.drawing, to_grid * s.to_painted, s.cuts);
    }
  }
  areas_find(*out, walls.wall, LINE_ART_GAP * 0.5f * pixel / out->ps);
  kept_from = std::move(sources);
  kept_pixel = pixel;
  kept = out;
  return kept;
}

int32_t line_art_region_of(const LineArtRegions &regions, const std::vector<float2> &path)
{
  if (path.size() == 1) {
    return regions.at(path[0]);
  }
  std::vector<std::pair<int32_t, float>> in;
  for (size_t i = 0; i + 1 < path.size(); i++) {
    const float along = distance(path[i], path[i + 1]);
    const int32_t id = regions.at((path[i] + path[i + 1]) * 0.5f);
    if (id == 0) {
      continue;
    }
    const auto it = std::find_if(in.begin(), in.end(), [&](const auto &a) { return a.first == id; });
    if (it == in.end()) {
      in.push_back({id, along});
    }
    else {
      it->second += along;
    }
  }
  /* A line begun in a closed area belongs to one, however far it runs on outside. */
  if (in.size() > 1 && in.front().first != 1) {
    std::erase_if(in, [](const auto &a) { return a.first == 1; });
  }
  const auto most = std::max_element(in.begin(), in.end(), [](const auto &a, const auto &b) { return a.second < b.second; });
  return most == in.end() ? 0 : most->first;
}

namespace {

constexpr float FAR = 1e18f;

/* The distance to the nearest 0 along a row of squared distances `f`, squared (Felzenszwalb and Huttenlocher, "Distance
 * Transforms of Sampled Functions", 2012). */
void distances_row(const float *f, int n, float *d, std::vector<int> &v, std::vector<float> &z)
{
  v.resize(size_t(n));
  z.resize(size_t(n) + 1);
  int k = -1;
  for (int q = 0; q < n; q++) {
    if (f[q] >= FAR) {
      continue;
    }
    float s = -std::numeric_limits<float>::infinity();
    while (k >= 0) {
      const int p = v[size_t(k)];
      s = ((f[q] + float(q) * float(q)) - (f[p] + float(p) * float(p))) / (2.0f * float(q - p));
      if (s > z[size_t(k)]) {
        break;
      }
      k--;
    }
    k++;
    v[size_t(k)] = q;
    z[size_t(k)] = k == 0 ? -std::numeric_limits<float>::infinity() : s;
    z[size_t(k) + 1] = std::numeric_limits<float>::infinity();
  }
  if (k < 0) {
    std::fill(d, d + n, FAR);
    return;
  }
  int at = 0;
  for (int q = 0; q < n; q++) {
    while (z[size_t(at) + 1] < float(q)) {
      at++;
    }
    const float away = float(q - v[size_t(at)]);
    d[q] = away * away + f[v[size_t(at)]];
  }
}

/* A piece of the grid: how far each pixel is from the nearest one `is` is true of, in pixels. */
template<typename F> std::vector<float> distances(int w, int h, F &&is)
{
  std::vector<float> across(size_t(w) * size_t(h)), out(across.size());
  parallel_for(size_t(h), 32, [&](size_t begin, size_t end) {
    std::vector<int> v;
    std::vector<float> z, f(static_cast<size_t>(w));
    for (size_t y = begin; y < end; y++) {
      for (int x = 0; x < w; x++) {
        f[size_t(x)] = is(x, int(y)) ? 0.0f : FAR;
      }
      distances_row(f.data(), w, &across[y * size_t(w)], v, z);
    }
  });
  parallel_for(size_t(w), 32, [&](size_t begin, size_t end) {
    std::vector<int> v;
    std::vector<float> z, f(static_cast<size_t>(h)), d(static_cast<size_t>(h));
    for (size_t x = begin; x < end; x++) {
      for (int y = 0; y < h; y++) {
        f[size_t(y)] = across[size_t(y) * size_t(w) + x];
      }
      distances_row(f.data(), h, d.data(), v, z);
      for (int y = 0; y < h; y++) {
        out[size_t(y) * size_t(w) + x] = std::sqrt(d[size_t(y)]);
      }
    }
  });
  return out;
}

/* Distances round one line, read between pixels' middles. */
struct Field {
  float x0 = 0.0f, y0 = 0.0f, ps = 1.0f;
  int w = 0, h = 0;
  std::vector<float> value;

  float at(float2 p) const
  {
    const float x = std::clamp(p.x / ps - x0 - 0.5f, 0.0f, float(w - 1));
    const float y = std::clamp(p.y / ps - y0 - 0.5f, 0.0f, float(h - 1));
    const int ix = std::min(int(x), std::max(w - 2, 0)), iy = std::min(int(y), std::max(h - 2, 0));
    const float fx = x - float(ix), fy = y - float(iy);
    const auto v = [&](int i, int j) {
      return value[size_t(std::min(j, h - 1)) * size_t(w) + size_t(std::min(i, w - 1))];
    };
    return ((v(ix, iy) * (1.0f - fx) + v(ix + 1, iy) * fx) * (1.0f - fy) +
            (v(ix, iy + 1) * (1.0f - fx) + v(ix + 1, iy + 1) * fx) * fy) * ps;
  }
};

}  // namespace

std::optional<LineKeep> line_art_keep(const LineArtRegions &regions, const std::vector<float2> &path, float half)
{
  const int32_t own = line_art_region_of(regions, path);
  if (own == 0) {
    return std::nullopt;
  }
  float2 lo(1e30f, 1e30f), hi(-1e30f, -1e30f);
  for (const float2 p : path) {
    lo = {std::min(lo.x, p.x), std::min(lo.y, p.y)};
    hi = {std::max(hi.x, p.x), std::max(hi.y, p.y)};
  }
  /* Out past the line's width, and the line art's (as wide as that may be, up to a point). The grid holds everything there
   * is to find, and a little past it is all outside. */
  const double around = double(half / regions.ps) + 64.0;
  const int64_t gx0 = std::max(regions.x0 - 2, int64_t(std::floor(double(lo.x / regions.ps) - around)));
  const int64_t gy0 = std::max(regions.y0 - 2, int64_t(std::floor(double(lo.y / regions.ps) - around)));
  const int64_t gx1 = std::min(regions.x0 + regions.w + 2, int64_t(std::ceil(double(hi.x / regions.ps) + around)));
  const int64_t gy1 = std::min(regions.y0 + regions.h + 2, int64_t(std::ceil(double(hi.y / regions.ps) + around)));
  if (gx1 <= gx0 || gy1 <= gy0) {
    return std::nullopt;
  }
  const int w = int(gx1 - gx0), h = int(gy1 - gy0);
  const auto area = [&](int x, int y) {
    const int64_t rx = gx0 + x - regions.x0, ry = gy0 + y - regions.y0;
    return rx < 0 || ry < 0 || rx >= regions.w || ry >= regions.h ? 1 :
                                                                    regions.area[size_t(ry) * size_t(regions.w) + size_t(rx)];
  };
  const auto other = [&](int x, int y) {
    const int32_t a = area(x, y);
    return a != 0 && a != own;
  };
  const std::vector<float> to_other = distances(w, h, other);
  const std::vector<float> to_own = distances(w, h, [&](int x, int y) { return area(x, y) == own; });
  const std::vector<float> to_kept = distances(w, h, [&](int x, int y) { return !other(x, y); });
  auto within = std::make_shared<Field>();
  within->x0 = float(gx0);
  within->y0 = float(gy0);
  within->ps = regions.ps;
  within->w = w;
  within->h = h;
  auto cover = std::make_shared<Field>(*within);
  within->value.resize(to_own.size());
  cover->value.resize(to_own.size());
  for (size_t i = 0; i < to_own.size(); i++) {
    const float o = std::min(to_other[i], 1e6f), s = std::min(to_own[i], 1e6f), k = std::min(to_kept[i], 1e6f);
    within->value[i] = s > 0.0f ? o - s : o;
    cover->value[i] = o > 0.0f ? o - 0.5f : 0.5f - k;
  }
  LineKeep keep;
  keep.within = [within](float2 p) { return within->at(p); };
  keep.cover = [cover](float2 p) { return cover->at(p); };
  keep.slack = regions.ps * 1.5f;
  return keep;
}

bool line_art_trim_added(const Document &doc, const Layer &layer, VectorDrawing &drawing, const LineArtTrim &trim)
{
  if (!trim.on || drawing.shapes.empty()) {
    return false;
  }
  const std::shared_ptr<const LineArtRegions> regions = line_art_regions(doc, layer);
  if (!regions) {
    return false;
  }
  std::vector<int> curves;
  for (const ShapeEdge &e : drawing.shapes.back().edges) {
    if (std::find(curves.begin(), curves.end(), e.curve) == curves.end()) {
      curves.push_back(e.curve);
    }
  }
  if (curves.empty()) {
    return false;
  }
  const bool filled = drawing.shapes.back().has_fill;
  drawing_lines_keep(
      drawing, curves,
      [&](const std::vector<float2> &path, float half) { return line_art_keep(*regions, path, half); }, regions->ps,
      trim.thin, true);
  return filled && !drawing.shapes.back().has_fill;
}

void line_art_fade_outside(VectorDrawing &drawing, int shape, const LineArtRegions &regions)
{
  if (shape < 0 || shape >= int(drawing.shapes.size()) || drawing.shapes[size_t(shape)].edges.empty()) {
    return;
  }
  const int c = drawing.shapes[size_t(shape)].edges.front().curve;
  const auto place = [&](int segment, float t) {
    float2 b[4];
    curve_segment_bezier(drawing, drawing.curves[size_t(c)], segment, b);
    const float u = 1.0f - t;
    return b[0] * (u * u * u) + b[1] * (3.0f * u * u * t) + b[2] * (3.0f * u * t * t) + b[3] * (t * t * t);
  };
  const int segments = drawing.curves[size_t(c)].segment_count();
  std::vector<float2> path;
  /* Each segment's samples, about a pixel or two apart. */
  std::vector<int> steps;
  for (int s = 0; s < segments; s++) {
    float2 b[4];
    curve_segment_bezier(drawing, drawing.curves[size_t(c)], s, b);
    const float rough = distance(b[0], b[1]) + distance(b[1], b[2]) + distance(b[2], b[3]);
    steps.push_back(std::clamp(int(rough / (regions.ps * 2.0f)), 1, 400));
    for (int k = s == 0 ? 0 : 1; k <= steps.back(); k++) {
      path.push_back(place(s, float(k) / float(steps.back())));
    }
  }
  const int32_t own = line_art_region_of(regions, path);
  if (own == 0) {
    return;
  }
  const auto outside = [&](float2 p) {
    const int32_t a = regions.at(p);
    return a != 0 && a != own;
  };
  /* From the last segment back, so those before keep their numbers. */
  std::vector<std::pair<int, float>> faint;
  for (int s = segments - 1; s >= 0; s--) {
    const int n = steps[size_t(s)];
    std::vector<std::pair<float, bool>> cuts;
    bool was = outside(place(s, 0.0f));
    for (int k = 1; k <= n; k++) {
      const bool now = outside(place(s, float(k) / float(n)));
      if (now != was) {
        cuts.push_back({(float(k) - 0.5f) / float(n), now});
      }
      was = now;
    }
    const float beside = 0.25f / float(n);
    float end = 1.0f;
    const auto split = [&](float t, bool out) {
      const int p = drawing_split_segment(drawing, {c, s}, t / end);
      drawing.points[size_t(p)].opacity = out ? OUTSIDE_OPACITY : 1.0f;
      end = t;
    };
    /* The ends first: a split gives its new point what lies between them, set over just after. */
    for (size_t i = cuts.size(); i-- > 0;) {
      split(cuts[i].first + beside, cuts[i].second);
      split(cuts[i].first - beside, !cuts[i].second);
    }
  }
  for (const CurvePoint &cp : drawing.curves[size_t(c)].points) {
    MeshPoint &p = drawing.points[size_t(cp.point)];
    if (outside(p.pos)) {
      p.opacity = OUTSIDE_OPACITY;
    }
  }
}

}  // namespace oanim
