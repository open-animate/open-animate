#include "gpu/raster_paint.hh"
#include "gpu/line_art.hh"

#include <algorithm>
#include <bit>
#include <cmath>
#include <set>

#include "anim/line_align.hh"
#include "anim/deform.hh"
#include "anim/joint_patch.hh"
#include "core/parallel.hh"
#include "core/profile.hh"
#include "data/document.hh"
#include "data/layer.hh"
#include "data/vector.hh"

namespace oanim {

static constexpr int T = RASTER_TILE;
/* The walls' window: clear pixels round the lines, and the most it is across and in all. */
static constexpr int64_t WINDOW_MARGIN = 4;
static constexpr int64_t WINDOW_SIDE_MOST = 16384;
static constexpr int64_t WINDOW_MOST = int64_t(1) << 27;

static int tile_of(int64_t pixel)
{
  return int(std::floor(double(pixel) / T));
}

/* A raster line art picture's pixels at least half opaque, sampled at each window pixel's middle (`to_its`: the window's
 * pixels to the picture's). */
static void walls_from_raster(LineArtWalls &walls, const RasterImage &picture, const Transform2D &to_its)
{
  if (picture.tiles.empty()) {
    return;
  }
  parallel_for(size_t(walls.h), 16, [&](size_t begin, size_t end) {
    for (size_t row = begin; row < end; row++) {
      const RasterTile *tile = nullptr;
      int64_t key = 0;
      bool have = false;
      for (int col = 0; col < walls.w; col++) {
        uint8_t &wall = walls.wall[row * size_t(walls.w) + size_t(col)];
        if (wall) {
          continue;
        }
        const float2 p = to_its.apply({float(walls.x0 + col) + 0.5f, float(walls.y0 + int64_t(row)) + 0.5f});
        if (!std::isfinite(p.x) || !std::isfinite(p.y) || std::abs(p.x) > 1e9f || std::abs(p.y) > 1e9f) {
          continue;
        }
        const int64_t x = int64_t(std::floor(p.x)), y = int64_t(std::floor(p.y));
        const int tx = tile_of(x), ty = tile_of(y);
        const int64_t k = raster_tile_key(tx, ty);
        if (!have || k != key) {
          have = true;
          key = k;
          const auto it = picture.tiles.find(k);
          tile = it != picture.tiles.end() ? it->second.get() : nullptr;
        }
        if (!tile) {
          continue;
        }
        const size_t i = (size_t(y - int64_t(ty) * T) * T + size_t(x - int64_t(tx) * T)) * 4 + 3;
        if (raster_float(tile->rgba[i]) >= 0.5f) {
          wall = 1;
        }
      }
    }
  });
}

/* A piece of a line, `ra` wide each side of it at `a` and `rb` at `b`. */
struct Capsule {
  float2 a, b;
  float ra, rb;
};

static void walls_from_pieces(LineArtWalls &walls, const std::vector<Capsule> &pieces)
{
  for (const auto &[a, b, ra, rb] : pieces) {
    const float reach = std::max(ra, rb) + 1.0f;
    const int64_t x0 = std::max(walls.x0, int64_t(std::floor(std::min(a.x, b.x) - reach)));
    const int64_t y0 = std::max(walls.y0, int64_t(std::floor(std::min(a.y, b.y) - reach)));
    const int64_t x1 = std::min(walls.x0 + walls.w, int64_t(std::ceil(std::max(a.x, b.x) + reach)));
    const int64_t y1 = std::min(walls.y0 + walls.h, int64_t(std::ceil(std::max(a.y, b.y) + reach)));
    const float2 ab = b - a;
    const float len2 = dot(ab, ab);
    for (int64_t y = y0; y < y1; y++) {
      for (int64_t x = x0; x < x1; x++) {
        const float2 p(float(x) + 0.5f, float(y) + 0.5f);
        const float t = len2 > 0.0f ? std::clamp(dot(p - a, ab) / len2, 0.0f, 1.0f) : 0.0f;
        const float r = ra + (rb - ra) * t;
        const float2 d = p - (a + ab * t);
        if (dot(d, d) <= r * r) {
          walls.wall[size_t(y - walls.y0) * size_t(walls.w) + size_t(x - walls.x0)] = 1;
        }
      }
    }
  }
}

/* A vector line art drawing's lines, at their width (at least a pixel across, so a thin line still closes), `to_its`
 * taking the drawing's space to the window's pixels. Only where `cuts` leave them. */
static std::vector<Capsule> drawing_pieces(const VectorDrawing &drawing, const Transform2D &to_its, const LineArtCuts &cuts)
{
  /* (As finely as the patches' creases are read along the line.) */
  const int each = cuts.mark ? 32 : 8;
  const float scale = to_its.scale();
  std::vector<Capsule> pieces;
  std::vector<float2> pts;
  std::vector<float> radii;
  std::vector<bool> visible;
  const auto capsule = [&](float2 a, float2 b, float ra, float rb) {
    /* (No number, or too far off for a pixel's place.) */
    if (std::abs(a.x) < 1e9f && std::abs(a.y) < 1e9f && std::abs(b.x) < 1e9f && std::abs(b.y) < 1e9f && ra < 1e9f &&
        rb < 1e9f)
    {
      pieces.push_back({a, b, ra, rb});
    }
  };
  for (const Shape &whole : drawing.shapes) {
    if (whole.hidden || !whole.has_outline || !(whole.style.line_width > 0.0f) || whole.merged_line) {
      continue;
    }
    for (const Shape &run : shape_runs(drawing, whole)) {
      bool closed = false;
      pts.clear();
      radii.clear();
      visible.clear();
      if (!shape_outline(drawing, run, each, pts, &radii, &closed, &visible) || pts.size() < 1) {
        continue;
      }
      const auto at = [&](size_t i) { return to_its.apply(pts[i]); };
      const auto radius = [&](size_t i) {
        const float r = (i < radii.size() ? radii[i] : 1.0f) * whole.style.line_width * 0.5f * scale;
        return std::max(r, 0.75f);
      };
      const size_t n = pts.size();
      const size_t segments = closed ? n : n - 1;
      for (size_t i = 0; i < segments; i++) {
        if (i < visible.size() && !visible[i]) {
          continue;
        }
        const size_t j = (i + 1) % n;
        if (!cuts.mark) {
          capsule(at(i), at(j), radius(i), radius(j));
          continue;
        }
        /* A pixel at a time. */
        const float2 a = at(i), b = at(j);
        const int steps = int(std::clamp(distance(a, b), 1.0f, 4096.0f));
        for (int k = 0; k < steps; k++) {
          const float from = float(k) / float(steps), to = float(k + 1) / float(steps), mid = (from + to) * 0.5f;
          const float wide = line_joint_width(cuts.joint, cuts.to_document.apply(pts[i] + (pts[j] - pts[i]) * mid));
          if (wide > 0.0f) {
            const auto half = [&](float t) { return std::max((radius(i) + (radius(j) - radius(i)) * t) * wide, 0.75f); };
            capsule(a + (b - a) * from, a + (b - a) * to, half(from), half(to));
          }
        }
      }
      if (n == 1) {
        capsule(at(0), at(0), radius(0), radius(0));
      }
    }
  }
  return pieces;
}

/* Whether `l` shows where `painted` does: neither it nor a group around it that isn't around `painted` too is hidden (a
 * hidden group both are in may still be drawn, as a mask). */
static bool seen_beside(const Document &doc, const Layer &l, const Layer &painted)
{
  if (!l.shown()) {
    return false;
  }
  Document &tree = const_cast<Document &>(doc);
  for (const Layer *g = layer_parent(tree, l.id); g; g = layer_parent(tree, g->id)) {
    if (g->shown()) {
      continue;
    }
    const Layer *around = layer_parent(tree, painted.id);
    while (around && around->id != g->id) {
      around = layer_parent(tree, around->id);
    }
    if (!around) {
      return false;
    }
  }
  return true;
}

std::vector<const Layer *> line_art_sources(const Document &doc, const Layer &painted)
{
  std::vector<const Layer *> sources;
  for (const Layer *l : document_layers_flat(doc)) {
    /* (Not one in a hidden group: nothing of it is seen.) */
    if (l->line_art && seen_beside(doc, *l, painted) && !l->patch_shape &&
        (l->is_raster() || l->type == LayerType::Vector) &&
        (l->id != painted.id || painted.is_raster()))
    {
      sources.push_back(l);
    }
  }
  return sources;
}

VectorDrawing line_art_drawing(const Document &doc, const Layer &l)
{
  VectorDrawing drawing = layer_has_modifier_effect(doc, l, false) ? layer_evaluated_drawing(doc, l, false)
                                                                   : layer_drawing(doc, l);
  /* Its lines where they are drawn (placed inside or outside their wireframe). */
  drawing_lines_align(drawing, line_align_tolerance(doc));
  return drawing;
}

void line_art_picture_walls(LineArtWalls &walls, const RasterImage &picture, const Transform2D &to_its)
{
  walls_from_raster(walls, picture, to_its);
}

LineArtCuts line_art_cuts(const Document &doc, const Layer &l, const std::vector<const Layer *> &sources)
{
  LineArtCuts cuts;
  if (doc.joint_patches.empty() || l.is_raster()) {
    return cuts;
  }
  std::set<uint64_t> ids;
  for (const Layer *source : sources) {
    ids.insert(source->id);
  }
  cuts.joint = joint_line_cuts(doc, l, false, &ids);
  if (!cuts.joint.on) {
    return cuts;
  }
  cuts.to_document = layer_world_transform(doc, l.id);
  uint64_t h = 0xcbf29ce484222325ull;
  const auto mix = [&](float v) { h = (h ^ std::bit_cast<uint32_t>(v)) * 0x100000001b3ull; };
  const auto mix_pieces = [&](const std::vector<LineCutter::Piece> &pieces) {
    mix(float(pieces.size()));
    for (const LineCutter::Piece &piece : pieces) {
      for (const float2 p : piece.outline) {
        mix(p.x);
        mix(p.y);
      }
    }
  };
  for (const LineCutter::Joint::Cover &cover : cuts.joint.covers) {
    mix_pieces(cover.pieces);
    mix_pieces(cover.zone);
  }
  for (const LineCutter::Joint::Crease &crease : cuts.joint.creases) {
    mix(crease.within);
    for (size_t i = 0; i < crease.points.size(); i++) {
      mix(crease.points[i].x);
      mix(crease.points[i].y);
      mix(crease.widths[i]);
    }
  }
  cuts.mark = h | 1;
  return cuts;
}

void line_art_drawing_walls(LineArtWalls &walls, const VectorDrawing &drawing, const Transform2D &to_its,
                            const LineArtCuts &cuts)
{
  walls_from_pieces(walls, drawing_pieces(drawing, to_its, cuts));
}

std::shared_ptr<const LineArtWalls> line_art_walls(const Document &doc, const Layer &painted, const RasterImage &own,
                                                   float ps, float2 middle)
{
  OANIM_PROFILE("line_art_walls");
  ps = std::max(ps, 1e-9f);
  const std::vector<const Layer *> sources = line_art_sources(doc, painted);
  if (sources.empty()) {
    return nullptr;
  }
  /* The window: all of the lines, wherever they lie, and some clear pixels round them, so what is past it is outside. */
  float2 lo(1e30f, 1e30f), hi(-1e30f, -1e30f);
  const auto reach = [&](float2 p, float r) {
    if (std::abs(p.x) < 1e9f && std::abs(p.y) < 1e9f) {
      lo = float2(std::min(lo.x, p.x - r), std::min(lo.y, p.y - r));
      hi = float2(std::max(hi.x, p.x + r), std::max(hi.y, p.y + r));
    }
  };
  const Transform2D to_pixels = Transform2D::scaling({1.0f / ps, 1.0f / ps});
  std::vector<std::vector<Capsule>> lines(sources.size());
  for (size_t i = 0; i < sources.size(); i++) {
    const Layer &l = *sources[i];
    const Transform2D from_its = to_pixels * layer_relative_transform(doc, painted.id, l.id);
    if (!l.is_raster()) {
      lines[i] = drawing_pieces(line_art_drawing(doc, l), from_its, line_art_cuts(doc, l, sources));
      for (const Capsule &c : lines[i]) {
        reach(c.a, c.ra);
        reach(c.b, c.rb);
      }
      continue;
    }
    const RasterImage &picture = l.id == painted.id ? own : l.raster;
    const float side = float(T) * std::max(picture.pixel_size, 1e-9f);
    for (const auto &[key, tile] : picture.tiles) {
      for (int k = 0; k < 4; k++) {
        reach(from_its.apply({float(raster_tile_x(key) + (k & 1)) * side, float(raster_tile_y(key) + (k >> 1)) * side}), 0.0f);
      }
    }
  }
  if (!(lo.x <= hi.x && lo.y <= hi.y)) {
    return nullptr;
  }
  /* Too many pixels: those round `middle`. */
  const float2 centre = (to_pixels * layer_world_transform(doc, painted.id).inverted()).apply(middle);
  const auto cut = [](float from, float to, float at, int64_t most, int64_t *r_from) {
    int64_t a = int64_t(std::floor(from)) - WINDOW_MARGIN;
    const int64_t b = int64_t(std::ceil(to)) + WINDOW_MARGIN;
    if (b - a > most) {
      a = std::clamp(int64_t(std::abs(at) < 1e9f ? at : 0.0f) - most / 2, a, b - most);
    }
    *r_from = a;
    return int(std::min(b - a, most));
  };
  auto walls = std::make_shared<LineArtWalls>();
  walls->w = cut(lo.x, hi.x, centre.x, WINDOW_SIDE_MOST, &walls->x0);
  walls->h = cut(lo.y, hi.y, centre.y, std::min(WINDOW_SIDE_MOST, WINDOW_MOST / walls->w), &walls->y0);
  walls->wall.assign(size_t(walls->w) * size_t(walls->h), 0);
  const Transform2D pixel_to_layer = Transform2D::scaling({ps, ps});
  for (size_t i = 0; i < sources.size(); i++) {
    const Layer &l = *sources[i];
    if (l.is_raster()) {
      const RasterImage &picture = l.id == painted.id ? own : l.raster;
      const float its_ps = std::max(picture.pixel_size, 1e-9f);
      const Transform2D to_its = Transform2D::scaling({1.0f / its_ps, 1.0f / its_ps}) *
                                 layer_relative_transform(doc, l.id, painted.id) * pixel_to_layer;
      walls_from_raster(*walls, picture, to_its);
    }
    else {
      walls_from_pieces(*walls, lines[i]);
    }
  }
  return walls;
}

void line_art_layer_walls(LineArtWalls &walls, const Document &doc, const Layer &l, float ps,
                          const std::vector<const Layer *> &sources)
{
  const Transform2D world = layer_world_transform(doc, l.id);
  const float its_ps = l.is_raster() ? std::max(l.raster.pixel_size, 1e-9f) : 1.0f;
  if (l.is_raster()) {
    walls_from_raster(walls, l.raster,
                      Transform2D::scaling({1.0f / its_ps, 1.0f / its_ps}) * world.inverted() *
                          Transform2D::scaling({ps, ps}));
  }
  else {
    walls_from_pieces(walls, drawing_pieces(line_art_drawing(doc, l), Transform2D::scaling({1.0f / ps, 1.0f / ps}) * world,
                                            line_art_cuts(doc, l, sources)));
  }
}

std::shared_ptr<const LineArtArea> line_art_area(const LineArtWalls &walls, int64_t x, int64_t y)
{
  OANIM_PROFILE("line_art_area");
  const int w = walls.w, h = walls.h;
  const auto open_at = [&](int64_t px, int64_t py) {
    return px >= walls.x0 && py >= walls.y0 && px < walls.x0 + w && py < walls.y0 + h &&
           !walls.wall[size_t(py - walls.y0) * size_t(w) + size_t(px - walls.x0)];
  };
  if (w <= 0 || h <= 0) {
    return nullptr;
  }
  /* Off the window: outside all the lines, as the window's edge is. */
  x = std::clamp(x, walls.x0, walls.x0 + w - 1);
  y = std::clamp(y, walls.y0, walls.y0 + h - 1);
  /* Started on a line: the nearest pixel off it, within 3. */
  if (!open_at(x, y)) {
    int64_t best_x = 0, best_y = 0;
    int64_t best = -1;
    for (int64_t dy = -3; dy <= 3; dy++) {
      for (int64_t dx = -3; dx <= 3; dx++) {
        const int64_t d = dx * dx + dy * dy;
        if (d <= 9 && open_at(x + dx, y + dy) && (best < 0 || d < best)) {
          best = d;
          best_x = x + dx;
          best_y = y + dy;
        }
      }
    }
    if (best < 0) {
      return nullptr;
    }
    x = best_x;
    y = best_y;
  }
  auto area = std::make_shared<LineArtArea>();
  area->x0 = walls.x0;
  area->y0 = walls.y0;
  area->w = w;
  area->h = h;
  area->in.assign(size_t(w) * size_t(h), 0);
  std::vector<uint8_t> &in = area->in;
  std::vector<int32_t> todo;
  const int32_t first = int32_t((y - walls.y0) * w + (x - walls.x0));
  in[size_t(first)] = 1;
  todo.push_back(first);
  while (!todo.empty()) {
    const int32_t i = todo.back();
    todo.pop_back();
    const int cx = i % w, cy = i / w;
    if (cx == 0 || cy == 0 || cx == w - 1 || cy == h - 1) {
      area->open = true;
    }
    const auto visit = [&](int nx, int ny) {
      if (nx < 0 || ny < 0 || nx >= w || ny >= h) {
        return;
      }
      const int32_t j = int32_t(ny) * w + nx;
      if (!in[size_t(j)] && !walls.wall[size_t(j)]) {
        in[size_t(j)] = 1;
        todo.push_back(j);
      }
    };
    visit(cx - 1, cy);
    visit(cx + 1, cy);
    visit(cx, cy - 1);
    visit(cx, cy + 1);
  }
  /* A pixel into the lines all round, so no gap shows under their soft edges. */
  std::vector<uint8_t> grown = in;
  for (int cy = 0; cy < h; cy++) {
    for (int cx = 0; cx < w; cx++) {
      if (in[size_t(cy) * size_t(w) + size_t(cx)]) {
        continue;
      }
      bool near = false;
      for (int dy = -1; dy <= 1 && !near; dy++) {
        for (int dx = -1; dx <= 1 && !near; dx++) {
          const int nx = cx + dx, ny = cy + dy;
          near = nx >= 0 && ny >= 0 && nx < w && ny < h && in[size_t(ny) * size_t(w) + size_t(nx)];
        }
      }
      if (near) {
        grown[size_t(cy) * size_t(w) + size_t(cx)] = 1;
      }
    }
  }
  area->in = std::move(grown);
  return area;
}

}  // namespace oanim
