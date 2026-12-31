#include "gpu/raster_wand.hh"

#include "data/fill_bucket.hh"

#include <algorithm>
#include <array>
#include <cmath>
#include <cstdlib>
#include <set>

#include "anim/joint_patch.hh"
#include "core/parallel.hh"
#include "core/profile.hh"
#include "data/camera.hh"
#include "data/document.hh"
#include "data/layer.hh"
#include "gpu/line_art.hh"
#include "gpu/raster_paint.hh"
#include "gpu/scene_renderer.hh"

namespace oanim {

static constexpr int T = RASTER_TILE;
/* The most pixels read either way. */
static constexpr int READ_MAX = 8192;
/* How many of 255 steps past the tolerance Anti-alias fades over. */
static constexpr float SOFT = 10.0f;

/* What the layers show on the mask's pixels: premultiplied, 8 bits a channel, the bottom row first. Its outermost ring
 * of pixels is what everything past it is. */
struct Seen {
  float pixel_size = 0.0f;
  int x0 = 0, y0 = 0, w = 0, h = 0;
  std::vector<uint8_t> rgba;
};

static uint64_t hash_mix(uint64_t h, uint64_t v)
{
  return (h ^ v) * 1099511628211ull ^ (h >> 29);
}

/* Changes whenever what is read may have. */
static uint64_t seen_key(const Document &doc, const Layer &layer, float pixel_size, RasterSample sample, bool gpu)
{
  uint64_t h = hash_mix(1469598103934665603ull, uint64_t(sample) * 2 + (gpu ? 1 : 0));
  const auto number = [&](float v) { h = hash_mix(h, uint64_t(int64_t(double(v) * 1e6))); };
  number(pixel_size);
  h = hash_mix(h, uint64_t(doc.width) << 32 | uint64_t(uint32_t(doc.height)));
  h = hash_mix(h, uint64_t(doc.frame_current));
  h = hash_mix(h, doc.tree_revision.value);
  const Transform2D camera = camera_to_frame(doc);
  for (const float v : {camera.a, camera.b, camera.c, camera.d, camera.tx, camera.ty}) {
    number(v);
  }
  number(doc.background.r);
  number(doc.background.g);
  number(doc.background.b);
  number(doc.background.a);
  if (sample == RasterSample::Active) {
    h = hash_mix(h, layer.id);
  }
  for (const Layer *l : document_layers_flat(doc)) {
    h = hash_mix(h, l->id);
    h = hash_mix(h, l->revision.value);
    h = hash_mix(h, (l->shown() ? 1 : 0) + (l->line_art ? 2 : 0));
    number(l->opacity);
    const Transform2D t = layer_world_transform(doc, l->id);
    for (const float v : {t.a, t.b, t.c, t.d, t.tx, t.ty}) {
      number(v);
    }
    if (l->is_raster()) {
      number(l->raster.pixel_size);
      for (const auto &[key, tile] : l->raster.tiles) {
        h = hash_mix(h, uint64_t(key));
        h = hash_mix(h, tile->serial);
      }
    }
  }
  return h;
}

/* A raster layer's picture laid over `seen` at an opacity, each of its pixels read under this one's middle. */
static void lay_picture(Seen &seen, const Document &doc, const Layer &l, float opacity)
{
  if (l.raster.tiles.empty()) {
    return;
  }
  const float its_ps = std::max(l.raster.pixel_size, 1e-9f);
  const Transform2D to_its = Transform2D::scaling({1.0f / its_ps, 1.0f / its_ps}) *
                             layer_world_transform(doc, l.id).inverted() *
                             Transform2D::scaling({seen.pixel_size, seen.pixel_size});
  parallel_for(size_t(seen.h), 16, [&](size_t begin, size_t end) {
    for (size_t j = begin; j < end; j++) {
      int64_t cached = 0;
      bool have = false;
      const RasterTile *tile = nullptr;
      for (int i = 0; i < seen.w; i++) {
        const float2 p = to_its.apply({float(seen.x0 + i) + 0.5f, float(seen.y0 + int(j)) + 0.5f});
        if (!(std::abs(p.x) < 1e9f && std::abs(p.y) < 1e9f)) {
          continue;
        }
        const int64_t sx = int64_t(std::floor(p.x)), sy = int64_t(std::floor(p.y));
        const int tx = int(sx >= 0 ? sx / T : (sx - T + 1) / T), ty = int(sy >= 0 ? sy / T : (sy - T + 1) / T);
        const int64_t key = raster_tile_key(tx, ty);
        if (!have || key != cached) {
          have = true;
          cached = key;
          const auto it = l.raster.tiles.find(key);
          tile = it != l.raster.tiles.end() ? it->second.get() : nullptr;
        }
        if (!tile) {
          continue;
        }
        const uint16_t *q = &tile->rgba[(size_t(sy - int64_t(ty) * T) * T + size_t(sx - int64_t(tx) * T)) * 4];
        const float a = raster_float(q[3]) * opacity;
        if (a <= 0.0f) {
          continue;
        }
        uint8_t *o = &seen.rgba[(j * size_t(seen.w) + size_t(i)) * 4];
        for (int c = 0; c < 4; c++) {
          o[c] = uint8_t(std::clamp(raster_float(q[c]) * opacity * 255.0f + float(o[c]) * (1.0f - a) + 0.5f, 0.0f, 255.0f));
        }
      }
    }
  });
}

static bool seen_by_gpu(Seen &seen, const Document &doc, const std::vector<uint64_t> &only)
{
  static SceneRenderer *renderer = new SceneRenderer();
  renderer->set_show_guides(!only.empty());
  renderer->set_local_view(doc, only);
  const float s = 1.0f / seen.pixel_size;
  const Transform2D to_render = {s, 0.0f, 0.0f, s, -float(seen.x0), -float(seen.y0)};
  std::vector<uint8_t> rgba;
  int w = 0, h = 0;
  if (renderer->render(doc, seen.w, seen.h, to_render, 8, 4) == 0 || !renderer->read_pixels(rgba, &w, &h) || w != seen.w ||
      h != seen.h)
  {
    return false;
  }
  const size_t row = size_t(w) * 4;
  for (int j = 0; j < h; j++) {
    std::copy_n(&rgba[size_t(h - 1 - j) * row], row, &seen.rgba[size_t(j) * row]);
  }
  return true;
}

/* The layers as `sample` reads them, kept until they change (the panel's redos and a wand's drag read them again and
 * again). */
static std::shared_ptr<const Seen> layers_seen(const Document &doc, const Layer &layer, float pixel_size,
                                               RasterSample sample, bool gpu, uint64_t *r_key)
{
  static std::shared_ptr<const Seen> kept;
  static uint64_t kept_key = 0;
  const uint64_t key = seen_key(doc, layer, pixel_size, sample, gpu);
  *r_key = key;
  if (kept && kept_key == key) {
    return kept;
  }
  OANIM_PROFILE("raster_layers_read");
  auto seen = std::make_shared<Seen>();
  seen->pixel_size = pixel_size;
  /* The window: the document's frame and the camera's, and the paint of the raster layers read. */
  PaintWindow window;
  paint_window(doc, Transform2D::scaling({1.0f / pixel_size, 1.0f / pixel_size}), READ_MAX, &window);
  float2 lo{float(window.x0), float(window.y0)}, hi = lo + float2(float(window.w), float(window.h));
  const float2 middle((lo.x + hi.x) * 0.5f, (lo.y + hi.y) * 0.5f);
  std::vector<std::pair<const Layer *, float>> pictures;
  std::vector<uint64_t> line_art;
  const std::vector<const Layer *> flat = document_layers_flat(doc);
  for (auto it = flat.rbegin(); it != flat.rend(); ++it) {
    const Layer &l = **it;
    float opacity = 1.0f;
    const bool shown = layer_seen(doc, l, &opacity);
    if (sample == RasterSample::Active ? l.id != layer.id :
        sample == RasterSample::LineArt ? !(shown && l.line_art && (l.is_raster() || l.type == LayerType::Vector)) :
                                          !(shown && l.is_raster()))
    {
      continue;
    }
    pictures.emplace_back(&l, sample == RasterSample::Active ? 1.0f : opacity);
    line_art.push_back(l.id);
    if (!l.is_raster()) {
      continue;
    }
    const float ps = std::max(l.raster.pixel_size, 1e-9f);
    const Transform2D to_mask = Transform2D::scaling({1.0f / pixel_size, 1.0f / pixel_size}) *
                                layer_world_transform(doc, l.id) * Transform2D::scaling({ps, ps});
    for (const auto &[tile_key, tile] : l.raster.tiles) {
      for (int k = 0; k < 4; k++) {
        const float2 p = to_mask.apply({float((raster_tile_x(tile_key) + (k & 1)) * T),
                                        float((raster_tile_y(tile_key) + (k >> 1)) * T)});
        if (std::isfinite(p.x) && std::isfinite(p.y)) {
          lo = float2(std::min(lo.x, p.x), std::min(lo.y, p.y));
          hi = float2(std::max(hi.x, p.x), std::max(hi.y, p.y));
        }
      }
    }
  }
  /* No more of it than that each way from the frames' middle. */
  const auto reach = [](float v, float from) {
    return int(std::clamp(v, std::floor(from) - float(READ_MAX / 2), std::floor(from) + float(READ_MAX / 2)));
  };
  seen->x0 = reach(std::floor(lo.x), middle.x) - 1;
  seen->y0 = reach(std::floor(lo.y), middle.y) - 1;
  seen->w = reach(std::ceil(hi.x), middle.x) + 1 - seen->x0;
  seen->h = reach(std::ceil(hi.y), middle.y) + 1 - seen->y0;
  seen->rgba.assign(size_t(seen->w) * size_t(seen->h) * 4, 0);
  if (sample == RasterSample::Active) {
    lay_picture(*seen, doc, layer, 1.0f);
  }
  else if (sample == RasterSample::LineArt && line_art.empty()) {
    /* Nothing to read. */
  }
  else if (!gpu || !seen_by_gpu(*seen, doc, sample == RasterSample::LineArt ? line_art : std::vector<uint64_t>())) {
    std::fill(seen->rgba.begin(), seen->rgba.end(), uint8_t(0));
    std::vector<const Layer *> vectors;
    for (const auto &[l, opacity] : pictures) {
      vectors.push_back(l);
    }
    for (const auto &[l, opacity] : pictures) {
      if (l->is_raster()) {
        lay_picture(*seen, doc, *l, opacity);
        continue;
      }
      LineArtWalls walls;
      walls.x0 = seen->x0;
      walls.y0 = seen->y0;
      walls.w = seen->w;
      walls.h = seen->h;
      walls.wall.assign(size_t(seen->w) * size_t(seen->h), 0);
      line_art_layer_walls(walls, doc, *l, pixel_size, vectors);
      for (size_t i = 0; i < walls.wall.size(); i++) {
        if (walls.wall[i]) {
          uint8_t *o = &seen->rgba[i * 4];
          o[0] = o[1] = o[2] = 0;
          o[3] = 255;
        }
      }
    }
  }
  /* The ring is clear, whatever runs off the window. */
  const int w = seen->w, h = seen->h;
  for (int j = 0; j < h; j++) {
    for (int i = 0; i < w; i += j == 0 || j == h - 1 ? 1 : w - 1) {
      std::fill_n(&seen->rgba[(size_t(j) * size_t(w) + size_t(i)) * 4], 4, uint8_t(0));
    }
  }
  if (sample == RasterSample::All) {
    const float a = std::clamp(doc.background.a, 0.0f, 1.0f);
    const float under[4] = {doc.background.r * a * 255.0f, doc.background.g * a * 255.0f, doc.background.b * a * 255.0f,
                            a * 255.0f};
    for (size_t i = 0; i < seen->rgba.size(); i += 4) {
      uint8_t *o = &seen->rgba[i];
      const float rest = 1.0f - float(o[3]) / 255.0f;
      if (rest > 0.0f) {
        for (int c = 0; c < 4; c++) {
          o[c] = uint8_t(std::clamp(float(o[c]) + under[c] * rest + 0.5f, 0.0f, 255.0f));
        }
      }
    }
  }
  kept = seen;
  kept_key = key;
  return kept;
}

/* The least tolerance at which each pixel is reached from the seeds: the largest colour step on the best path to it. */
static std::vector<uint8_t> flooded(const std::vector<uint8_t> &dist, int w, int h, const std::vector<uint32_t> &seeds)
{
  OANIM_PROFILE("raster_wand_flood");
  std::vector<uint8_t> cost(dist.size(), 255);
  std::vector<uint8_t> done(dist.size(), 0);
  std::vector<std::vector<uint32_t>> buckets(256);
  for (const uint32_t s : seeds) {
    if (!done[s]) {
      done[s] = 1;
      buckets[dist[s]].push_back(s);
    }
  }
  /* A pixel is first met from the least costly neighbour it has (the buckets are emptied in order), so once is enough. */
  for (int level = 0; level < 256; level++) {
    std::vector<uint32_t> &b = buckets[size_t(level)];
    while (!b.empty()) {
      const uint32_t p = b.back();
      b.pop_back();
      cost[p] = uint8_t(level);
      const int x = int(p % uint32_t(w)), y = int(p / uint32_t(w));
      const auto visit = [&](uint32_t q) {
        if (!done[q]) {
          done[q] = 1;
          buckets[size_t(std::max(level, int(dist[q])))].push_back(q);
        }
      };
      if (x > 0) {
        visit(p - 1);
      }
      if (x < w - 1) {
        visit(p + 1);
      }
      if (y > 0) {
        visit(p - uint32_t(w));
      }
      if (y < h - 1) {
        visit(p + uint32_t(w));
      }
    }
  }
  return cost;
}

/* What is selected of each pixel, by what reaching it costs. */
static uint8_t selected_at(uint8_t cost, const RasterWand &wand)
{
  const float t = std::clamp(wand.tolerance, 0.0f, 100.0f) * 2.55f;
  const float over = float(cost) - t;
  if (over <= 0.001f) {
    return 255;
  }
  if (!wand.antialias || over >= SOFT) {
    return 0;
  }
  return uint8_t(std::lround((1.0f - over / SOFT) * 255.0f));
}

static std::array<uint8_t, 256> selected_table(const RasterWand &wand)
{
  std::array<uint8_t, 256> table;
  for (int i = 0; i < 256; i++) {
    table[size_t(i)] = selected_at(uint8_t(i), wand);
  }
  return table;
}

RasterMaskPtr raster_wand(const Document &doc, const Layer &layer, float pixel_size, int64_t x, int64_t y,
                          const RasterWand &wand, bool gpu)
{
  uint64_t key = 0;
  const std::shared_ptr<const Seen> seen = layers_seen(doc, layer, pixel_size, wand.sample, gpu, &key);
  /* A press past the window is on what surrounds it. */
  const bool in = x >= seen->x0 && y >= seen->y0 && x < seen->x0 + seen->w && y < seen->y0 + seen->h;
  const uint32_t seed = in ? uint32_t((y - seen->y0) * seen->w + (x - seen->x0)) : 0;
  /* What was found for the last press, kept (its tolerance is dragged, its panel redone). */
  static std::vector<uint8_t> cost;
  static uint64_t cost_key = 0;
  static const Seen *cost_seen = nullptr;
  const uint64_t this_key = hash_mix(hash_mix(key, seed), wand.contiguous ? 1 : 2);
  if (cost_key != this_key || cost_seen != seen.get() || cost.size() * 4 != seen->rgba.size()) {
    std::vector<uint8_t> dist(size_t(seen->w) * size_t(seen->h));
    const uint8_t *from = &seen->rgba[size_t(seed) * 4];
    const int f[4] = {from[0], from[1], from[2], from[3]};
    parallel_for(dist.size(), 1 << 16, [&](size_t begin, size_t end) {
      for (size_t i = begin; i < end; i++) {
        const uint8_t *q = &seen->rgba[i * 4];
        dist[i] = uint8_t(std::max({std::abs(q[0] - f[0]), std::abs(q[1] - f[1]), std::abs(q[2] - f[2]),
                                    std::abs(q[3] - f[3])}));
      }
    });
    cost = wand.contiguous ? flooded(dist, seen->w, seen->h, {seed}) : std::move(dist);
    cost_key = this_key;
    cost_seen = seen.get();
  }
  RasterMask m;
  m.pixel_size = pixel_size;
  m.x0 = seen->x0;
  m.y0 = seen->y0;
  m.w = seen->w;
  m.h = seen->h;
  m.px.resize(cost.size());
  const std::array<uint8_t, 256> table = selected_table(wand);
  for (size_t i = 0; i < cost.size(); i++) {
    m.px[i] = table[cost[i]];
  }
  m.outside = m.px[0];
  return raster_mask_expanded(raster_mask_make(std::move(m)), wand.expand);
}

RasterMaskPtr raster_bucket(const Document &doc, const Layer &layer, float pixel_size, int64_t x, int64_t y,
                            const RasterBucket &bucket, bool gpu)
{
  OANIM_PROFILE("raster_bucket");
  uint64_t key = 0;
  const std::shared_ptr<const Seen> seen = layers_seen(doc, layer, pixel_size, bucket.sample, gpu, &key);
  if (x <= seen->x0 || y <= seen->y0 || x >= seen->x0 + seen->w - 1 || y >= seen->y0 + seen->h - 1) {
    return nullptr;
  }
  const BucketGrid g{seen->w, seen->h};
  const size_t seed = size_t(y - seen->y0) * size_t(seen->w) + size_t(x - seen->x0);
  const uint8_t *c0 = &seen->rgba[seed * 4];
  const bool line_art = bucket.sample == RasterSample::LineArt;
  const float tol = std::clamp(bucket_tolerance(bucket), 0.0f, 100.0f);
  const float lim = tol / 100.0f * 255.0f;
  const auto diff = [&](size_t p) {
    const uint8_t *q = &seen->rgba[p * 4];
    return float(std::max({std::abs(q[0] - c0[0]), std::abs(q[1] - c0[1]), std::abs(q[2] - c0[2]),
                           std::abs(q[3] - c0[3])}));
  };
  /* The walls and how far each pixel is from them, kept while Close Gaps is dragged. Higher Tolerance fills more
   * either way: read from the Line Art layers a pixel stops the fill when it is at least Tolerance opaque (never one
   * with nothing in it); else when its colour is past the Tolerance from the clicked one and it is near solid, so the
   * fill goes in behind a soft edge. */
  const float solid = BUCKET_SOLID * 255.0f;
  static std::vector<uint8_t> walls;
  static std::vector<float> dist;
  static uint64_t walls_key = 0;
  static const Seen *walls_seen = nullptr;
  uint64_t this_key = hash_mix(hash_mix(key, uint64_t(std::lround(tol * 100.0f))), line_art ? 1 : 2);
  if (!line_art) {
    this_key = hash_mix(this_key, uint64_t(c0[0]) | uint64_t(c0[1]) << 8 | uint64_t(c0[2]) << 16 | uint64_t(c0[3]) << 24);
  }
  if (walls_key != this_key || walls_seen != seen.get() || walls.size() != g.size()) {
    walls.assign(g.size(), 0);
    parallel_for(g.size(), 1 << 16, [&](size_t begin, size_t end) {
      for (size_t p = begin; p < end; p++) {
        const float a = float(seen->rgba[p * 4 + 3]);
        walls[p] = line_art ? uint8_t(a >= std::max(1.0f, lim)) : uint8_t(diff(p) > lim && a >= solid);
      }
    });
    dist.clear();
    walls_key = this_key;
    walls_seen = seen.get();
  }
  if (walls[seed]) {
    return nullptr;
  }
  const float r = std::clamp(bucket.close_gaps, 0.0f, BUCKET_GAPS_MAX) * 0.5f;
  std::vector<uint8_t> cov;
  if (r > 0.0f && (bucket.contiguous || line_art)) {
    if (dist.size() != g.size()) {
      dist = bucket_wall_distance(g, walls);
    }
    cov = bucket_close_gaps(g, walls, dist, seed, r);
  }
  else if (!bucket.contiguous && !line_art) {
    cov.resize(g.size());
    for (size_t p = 0; p < g.size(); p++) {
      cov[p] = !walls[p];
    }
  }
  else {
    cov = bucket_flood(g, walls, seed);
  }
  RasterMask m;
  m.pixel_size = pixel_size;
  m.x0 = seen->x0;
  m.y0 = seen->y0;
  m.w = seen->w;
  m.h = seen->h;
  m.px.resize(g.size());
  for (size_t p = 0; p < g.size(); p++) {
    m.px[p] = cov[p] ? 255 : 0;
  }
  if (line_art) {
    /* On two rings in under the lines' middles (the line art covers them): no pale rim between fill and line. */
    bucket_grow_into(g, cov, walls, 2);
    for (size_t p = 0; p < g.size(); p++) {
      m.px[p] = cov[p] ? 255 : 0;
    }
  }
  else if (bucket.antialias) {
    /* The edge pixels take part coverage, as the wand's Anti-alias. */
    const int W = g.w;
    for (int py = 1; py < g.h - 1; py++) {
      for (int px = 1; px < W - 1; px++) {
        const size_t p = size_t(py) * W + px;
        if (cov[p]) {
          continue;
        }
        const int s = cov[p - 1] + cov[p + 1] + cov[p - W] + cov[p + W];
        if (s) {
          const float k = std::min(1.0f, float(s) * 0.25f) * std::max(0.0f, 1.0f - (diff(p) - lim) / 128.0f);
          m.px[p] = uint8_t(std::lround(k * 255.0f));
        }
      }
    }
  }
  m.outside = 0;
  return raster_mask_make(std::move(m));
}

RasterMaskPtr raster_grow(const Document &doc, const Layer &layer, const RasterMaskPtr &mask, const RasterWand &wand,
                          bool gpu)
{
  if (!mask) {
    return nullptr;
  }
  uint64_t key = 0;
  const std::shared_ptr<const Seen> seen = layers_seen(doc, layer, mask->pixel_size, wand.sample, gpu, &key);
  const size_t n = size_t(seen->w) * size_t(seen->h);
  std::vector<uint32_t> seeds;
  std::array<std::array<uint32_t, 256>, 4> hist{};
  for (int j = 0; j < seen->h; j++) {
    for (int i = 0; i < seen->w; i++) {
      if (mask->at(seen->x0 + i, seen->y0 + j) < 128) {
        continue;
      }
      const size_t p = size_t(j) * size_t(seen->w) + size_t(i);
      seeds.push_back(uint32_t(p));
      for (size_t c = 0; c < 4; c++) {
        hist[c][seen->rgba[p * 4 + c]]++;
      }
    }
  }
  if (seeds.empty()) {
    return mask;
  }
  /* The range of colours selected, but for the outermost 2% of each channel: a few stray pixels (a line's edge taken in
   * by Expand) don't stretch it. */
  int lo[4], hi[4];
  const uint64_t cut = seeds.size() / 50;
  for (size_t c = 0; c < 4; c++) {
    uint64_t sum = 0;
    int v = 0;
    while (v < 255 && sum + hist[c][size_t(v)] <= cut) {
      sum += hist[c][size_t(v++)];
    }
    lo[c] = v;
    sum = 0;
    v = 255;
    while (v > 0 && sum + hist[c][size_t(v)] <= cut) {
      sum += hist[c][size_t(v--)];
    }
    hi[c] = v;
  }
  std::vector<uint8_t> dist(n);
  for (size_t p = 0; p < n; p++) {
    int d = 0;
    for (int c = 0; c < 4; c++) {
      const int v = seen->rgba[p * 4 + size_t(c)];
      d = std::max({d, lo[c] - v, v - hi[c]});
    }
    dist[p] = uint8_t(d);
  }
  const std::vector<uint8_t> cost = flooded(dist, seen->w, seen->h, seeds);
  const std::array<uint8_t, 256> table = selected_table(wand);
  RasterMask m;
  m.pixel_size = mask->pixel_size;
  m.x0 = seen->x0;
  m.y0 = seen->y0;
  m.w = seen->w;
  m.h = seen->h;
  m.px.resize(n);
  for (size_t p = 0; p < n; p++) {
    m.px[p] = table[cost[p]];
  }
  m.outside = m.px[0];
  return raster_mask_combine(mask, raster_mask_make(std::move(m)), RasterMaskMode::Add);
}

bool bucket_vector_sources(const Document &doc, const Layer &layer, RasterSample sample,
                           std::vector<VectorFillSource> &r_sources, int *r_target)
{
  r_sources.clear();
  *r_target = -1;
  if (layer.type != LayerType::Vector || layer.is_gradient() || layer.is_reference()) {
    return false;
  }
  const auto add = [&](const Layer &l) {
    if (l.id == layer.id) {
      *r_target = int(r_sources.size());
    }
    r_sources.push_back({&l.drawing, layer_world_transform(doc, l.id), l.id});
  };
  if (sample == RasterSample::Active) {
    add(layer);
    return true;
  }
  for (const Layer *l : document_layers_flat(doc)) {
    if (l->type == LayerType::Group || l->type == LayerType::Bone || l->type == LayerType::Switch) {
      continue;
    }
    float opacity = 1.0f;
    if (!layer_seen(doc, *l, &opacity) || (sample == RasterSample::LineArt && !l->line_art)) {
      continue;
    }
    if (l->type != LayerType::Vector || l->is_gradient() || l->is_reference()) {
      /* Something read as pixels: the whole fill is. */
      r_sources.clear();
      *r_target = -1;
      return false;
    }
    add(*l);
  }
  /* A line Joint Patches hide between two of them closes nothing there. */
  if (!doc.joint_patches.empty()) {
    std::set<uint64_t> ids;
    for (const VectorFillSource &source : r_sources) {
      ids.insert(source.layer);
    }
    for (VectorFillSource &source : r_sources) {
      const LineCutter::Joint joint = joint_line_cuts(doc, *layer_find(doc, source.layer), false, &ids);
      if (joint.on) {
        source.shows = [joint](float2 p) { return line_joint_width(joint, p) > 0.0f; };
      }
    }
  }
  return !r_sources.empty();
}

}  // namespace oanim
