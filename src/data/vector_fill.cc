#include "data/vector_fill.hh"

#include <algorithm>
#include <cmath>
#include <functional>
#include <map>
#include <numeric>
#include <unordered_map>

#include "data/bones.hh"
#include "data/document.hh"
#include "data/layer.hh"
#include "data/vector.hh"

namespace oanim {

namespace {

/* One cubic the fill can run along: a segment of a line, or a bridge. */
struct Piece {
  float2 c[4];
  int source = -1, curve = -1, segment = -1, bridge = -1;
  float h0 = 0.0f, h1 = 0.0f;
  /* Flattened: places and their parameters. */
  std::vector<float2> pts;
  std::vector<float> ts;
  /* Where other pieces cross or land on it: its parameter there and the place (shared with the other piece). */
  std::vector<std::pair<float, float2>> splits;
  float half(float t) const { return h0 + (h1 - h0) * std::clamp(t, 0.0f, 1.0f); }
};

/* An open end of a line no other line goes on from: its piece, which end, and the way out of the line there. */
struct FreeEnd {
  int piece = -1;
  bool last = false;
  float2 out;
};

/* A stretch of a piece between two places where the fill can turn. */
struct GraphEdge {
  int piece = -1;
  float ta = 0.0f, tb = 1.0f;
  int na = -1, nb = -1;
  std::vector<float2> pts;
  bool dead = false;
};

float2 sub_point(const float2 a, const float2 b, float t) { return a + (b - a) * t; }

/* The part of a cubic from `t0` to `t1` (either way round), exact. */
void bezier_part(const float2 c[4], float t0, float t1, float2 r[4])
{
  const bool back = t1 < t0;
  if (back) {
    std::swap(t0, t1);
  }
  float2 p[4] = {c[0], c[1], c[2], c[3]};
  /* Split at t1, keep the first part. */
  {
    const float t = t1;
    const float2 a = sub_point(p[0], p[1], t), b = sub_point(p[1], p[2], t), d = sub_point(p[2], p[3], t);
    const float2 ab = sub_point(a, b, t), bd = sub_point(b, d, t);
    const float2 m = sub_point(ab, bd, t);
    p[1] = a;
    p[2] = ab;
    p[3] = m;
  }
  /* Then at t0 of that, keep the second part. */
  if (t1 > 1e-9f && t0 > 0.0f) {
    const float t = t0 / t1;
    const float2 a = sub_point(p[0], p[1], t), b = sub_point(p[1], p[2], t), d = sub_point(p[2], p[3], t);
    const float2 ab = sub_point(a, b, t), bd = sub_point(b, d, t);
    const float2 m = sub_point(ab, bd, t);
    p[0] = m;
    p[1] = bd;
    p[2] = d;
  }
  if (back) {
    std::swap(p[0], p[3]);
    std::swap(p[1], p[2]);
  }
  for (int k = 0; k < 4; k++) {
    r[k] = p[k];
  }
}

/* The way a cubic leaves its start (`at_end`: arrives at its end), from its handle, or its chord where that has none. */
float2 bezier_way(const float2 c[4], bool at_end)
{
  const float2 from = at_end ? c[3] : c[0];
  for (const int k : {1, 2, 3}) {
    const float2 other = at_end ? c[3 - k] : c[k];
    const float2 d = at_end ? from - other : other - from;
    if (length(d) > 1e-9f) {
      return normalize(d);
    }
  }
  return {1.0f, 0.0f};
}

float polygon_area(const std::vector<float2> &p)
{
  float a = 0.0f;
  for (size_t i = 0; i < p.size(); i++) {
    const float2 u = p[i], v = p[(i + 1) % p.size()];
    a += u.x * v.y - v.x * u.y;
  }
  return 0.5f * a;
}

bool polygon_contains(const std::vector<float2> &p, float2 q)
{
  bool in = false;
  for (size_t i = 0, j = p.size() - 1; i < p.size(); j = i++) {
    if ((p[i].y > q.y) != (p[j].y > q.y) &&
        q.x < (p[j].x - p[i].x) * (q.y - p[i].y) / (p[j].y - p[i].y) + p[i].x)
    {
      in = !in;
    }
  }
  return in;
}

int64_t cell_key(int64_t x, int64_t y) { return (x << 32) ^ (y & 0xffffffff); }

VectorFillMade g_last;

}  // namespace

bool vector_fill_plan(const std::vector<VectorFillSource> &sources, float2 at, float reach, float pixel,
                      VectorFillPlan &r_plan)
{
  r_plan = {};
  pixel = std::max(pixel, 1e-7f);
  const float eps = 0.02f * pixel;
  std::vector<Piece> pieces;
  std::vector<FreeEnd> ends;
  /* Each line's segments' lengths, for leaving out an end's own last stretch (it touches its own ink). */
  std::map<std::pair<int, int>, std::vector<float>> along_start;

  /* ---- The lines: every segment an outline that shows runs along. */
  for (int s = 0; s < int(sources.size()); s++) {
    const VectorDrawing &d = *sources[size_t(s)].drawing;
    const Transform2D &to_doc = sources[size_t(s)].to_doc;
    const float scale = to_doc.scale();
    std::map<std::pair<int, int>, float> width;
    for (const Shape &shape : d.shapes) {
      if (!shape.has_outline || shape.hidden || !shape.shown) {
        continue;
      }
      for (const ShapeEdge &e : shape.edges) {
        if (e.curve < 0 || e.curve >= int(d.curves.size()) || e.segment < 0 ||
            e.segment >= d.curves[size_t(e.curve)].segment_count())
        {
          continue;
        }
        float &w = width[{e.curve, e.segment}];
        w = std::max(w, shape.style.line_width);
      }
    }
    std::map<int, int> uses;
    std::map<std::pair<int, int>, int> piece_of;
    for (const auto &[edge, line_width] : width) {
      const Curve &curve = d.curves[size_t(edge.first)];
      Piece p;
      float2 ctrl[4];
      curve_segment_bezier(d, curve, edge.second, ctrl);
      for (int k = 0; k < 4; k++) {
        p.c[k] = to_doc.apply(ctrl[k]);
      }
      if (!std::isfinite(p.c[0].x + p.c[1].x + p.c[2].x + p.c[3].x + p.c[0].y + p.c[1].y + p.c[2].y + p.c[3].y)) {
        continue;
      }
      const SegmentWidths w = curve_segment_widths(d, curve, edge.second);
      p.source = s;
      p.curve = edge.first;
      p.segment = edge.second;
      p.h0 = 0.5f * line_width * w.r0 * scale;
      p.h1 = 0.5f * line_width * w.r1 * scale;
      int a, b;
      curve_segment_points(curve, edge.second, &a, &b);
      uses[a]++;
      uses[b]++;
      piece_of[edge] = int(pieces.size());
      pieces.push_back(p);
    }
    for (int c = 0; c < int(d.curves.size()); c++) {
      const Curve &curve = d.curves[size_t(c)];
      const int n = int(curve.points.size());
      if (curve.closed || n < 2) {
        continue;
      }
      for (const bool last : {false, true}) {
        const int seg = last ? n - 2 : 0;
        const auto it = piece_of.find({c, seg});
        if (it == piece_of.end() || uses[curve.points[size_t(last ? n - 1 : 0)].point] != 1) {
          continue;
        }
        const Piece &p = pieces[size_t(it->second)];
        const float2 way = bezier_way(p.c, last);
        ends.push_back({it->second, last, last ? way : float2(-way.x, -way.y)});
      }
      std::vector<float> starts(size_t(n), 0.0f);
      for (int seg = 0; seg + 1 < n; seg++) {
        float2 ctrl[4];
        curve_segment_bezier(d, curve, seg, ctrl);
        float len = 0.0f;
        float2 prev = to_doc.apply(ctrl[0]);
        for (int i = 1; i <= 16; i++) {
          const float2 q = to_doc.apply(bezier_eval(ctrl, float(i) / 16.0f));
          len += distance(prev, q);
          prev = q;
        }
        starts[size_t(seg + 1)] = starts[size_t(seg)] + len;
      }
      along_start[{s, c}] = std::move(starts);
    }
  }
  if (pieces.empty()) {
    return false;
  }
  for (Piece &p : pieces) {
    const int n = std::clamp(bezier_steps(p.c, 4, 0.2f * pixel), 4, 512);
    for (int i = 0; i <= n; i++) {
      p.ts.push_back(float(i) / float(n));
      p.pts.push_back(bezier_eval(p.c, float(i) / float(n)));
    }
  }

  /* ---- The bridges: each free end to the nearest ink within Close Gaps, edge to edge. */
  const size_t walls = pieces.size();
  for (const FreeEnd &end : ends) {
    const Piece &own = pieces[size_t(end.piece)];
    const float2 p = end.last ? own.c[3] : own.c[0];
    const float h = end.last ? own.h1 : own.h0;
    const std::vector<float> &starts = along_start[{own.source, own.curve}];
    const float total = starts.back();
    const float room = 2.0f * h + reach + 4.0f * pixel;
    struct Best {
      float gap = 0.0f;
      int piece = -1;
      float t = 0.0f;
    } best;
    for (size_t o = 0; o < walls; o++) {
      const Piece &q = pieces[o];
      const bool same_line = q.source == own.source && q.curve == own.curve;
      float seg_along = same_line ? starts[size_t(q.segment)] : 0.0f;
      for (size_t i = 0; i + 1 < q.pts.size(); i++) {
        const float2 a = q.pts[i], b = q.pts[i + 1], ab = b - a;
        const float l2 = dot(ab, ab);
        const float u = l2 > 0.0f ? std::clamp(dot(p - a, ab) / l2, 0.0f, 1.0f) : 0.0f;
        if (same_line) {
          const float here = seg_along + std::sqrt(l2) * u;
          const float from_end = end.last ? total - here : here;
          seg_along += std::sqrt(l2);
          if (from_end < room) {
            continue;
          }
        }
        const float t = q.ts[i] + (q.ts[i + 1] - q.ts[i]) * u;
        const float2 on = bezier_eval(q.c, t);
        const float dist = distance(p, on);
        if (dist < eps) {
          /* It meets the line there already. */
          best = {-1.0f, -2, 0.0f};
          break;
        }
        const float gap = dist - h - q.half(t);
        if (gap <= reach && (best.piece == -1 || gap < best.gap)) {
          best = {gap, int(o), t};
        }
      }
      if (best.piece == -2) {
        break;
      }
    }
    if (best.piece < 0) {
      continue;
    }
    Piece &land = pieces[size_t(best.piece)];
    if (best.t < 1e-4f) {
      best.t = 0.0f;
    }
    else if (best.t > 1.0f - 1e-4f) {
      best.t = 1.0f;
    }
    const float2 q = best.t == 0.0f ? land.c[0] : best.t == 1.0f ? land.c[3] : bezier_eval(land.c, best.t);
    /* Two ends facing each other find each other: one bridge between them. */
    bool twice = false;
    for (const VectorFillBridge &b : r_plan.bridges) {
      twice = twice || (distance(b.c[0], q) < pixel && distance(b.c[3], p) < pixel);
    }
    if (twice) {
      continue;
    }
    /* Landing on another free end: its way out shapes the bridge too. */
    const FreeEnd *other = nullptr;
    for (const FreeEnd &e : ends) {
      if (e.piece == best.piece && ((e.last && best.t == 1.0f) || (!e.last && best.t == 0.0f))) {
        other = &e;
      }
    }
    VectorFillBridge br;
    const float L = distance(p, q) / 3.0f;
    br.c[0] = p;
    br.c[1] = p + end.out * L;
    br.c[2] = other ? q + other->out * L : q;
    br.c[3] = q;
    br.h0 = h;
    br.h1 = land.half(best.t);
    br.from = {own.source, own.curve, own.segment, end.last ? 1.0f : 0.0f};
    br.to = {land.source, land.curve, land.segment, best.t};
    if (best.t > 0.0f && best.t < 1.0f) {
      land.splits.push_back({best.t, q});
    }
    Piece bp;
    for (int k = 0; k < 4; k++) {
      bp.c[k] = br.c[k];
    }
    bp.bridge = int(r_plan.bridges.size());
    bp.h0 = br.h0;
    bp.h1 = br.h1;
    const int n = std::clamp(bezier_steps(bp.c, 4, 0.2f * pixel), 4, 512);
    for (int i = 0; i <= n; i++) {
      bp.ts.push_back(float(i) / float(n));
      bp.pts.push_back(bezier_eval(bp.c, float(i) / float(n)));
    }
    r_plan.bridges.push_back(br);
    pieces.push_back(std::move(bp));
  }

  /* ---- Where pieces cross: each crossing splits both, at one shared place. */
  {
    float2 lo = pieces[0].pts[0], hi = lo;
    for (const Piece &p : pieces) {
      for (const float2 q : p.pts) {
        lo = float2(std::min(lo.x, q.x), std::min(lo.y, q.y));
        hi = float2(std::max(hi.x, q.x), std::max(hi.y, q.y));
      }
    }
    const float cell = std::max({16.0f * pixel, (hi.x - lo.x) / 512.0f, (hi.y - lo.y) / 512.0f});
    std::unordered_map<int64_t, std::vector<std::pair<int, int>>> grid;
    const auto cell_of = [&](float v, float o) { return int64_t(std::floor((v - o) / cell)); };
    for (int pi = 0; pi < int(pieces.size()); pi++) {
      const Piece &p = pieces[size_t(pi)];
      for (int i = 0; i + 1 < int(p.pts.size()); i++) {
        const float2 a = p.pts[size_t(i)], b = p.pts[size_t(i + 1)];
        for (int64_t x = cell_of(std::min(a.x, b.x), lo.x); x <= cell_of(std::max(a.x, b.x), lo.x); x++) {
          for (int64_t y = cell_of(std::min(a.y, b.y), lo.y); y <= cell_of(std::max(a.y, b.y), lo.y); y++) {
            grid[cell_key(x, y)].push_back({pi, i});
          }
        }
      }
    }
    for (const auto &[key, list] : grid) {
      for (size_t m = 0; m < list.size(); m++) {
        for (size_t k = m + 1; k < list.size(); k++) {
          const auto [pa, ia] = list[m];
          const auto [pb, ib] = list[k];
          if (pa == pb && std::abs(ia - ib) <= 1) {
            continue;
          }
          Piece &A = pieces[size_t(pa)], &B = pieces[size_t(pb)];
          const float2 a0 = A.pts[size_t(ia)], a1 = A.pts[size_t(ia + 1)];
          const float2 b0 = B.pts[size_t(ib)], b1 = B.pts[size_t(ib + 1)];
          const float2 r = a1 - a0, q = b1 - b0;
          const float den = r.x * q.y - r.y * q.x;
          if (std::fabs(den) < 1e-20f) {
            continue;
          }
          const float2 w = b0 - a0;
          const float u = (w.x * q.y - w.y * q.x) / den, v = (w.x * r.y - w.y * r.x) / den;
          if (u < -1e-6f || u > 1.0f + 1e-6f || v < -1e-6f || v > 1.0f + 1e-6f) {
            continue;
          }
          const float2 x = a0 + r * std::clamp(u, 0.0f, 1.0f);
          /* Counted once: in the cell the crossing is in. */
          if (cell_key(cell_of(x.x, lo.x), cell_of(x.y, lo.y)) != key) {
            continue;
          }
          const float ta = A.ts[size_t(ia)] + (A.ts[size_t(ia + 1)] - A.ts[size_t(ia)]) * std::clamp(u, 0.0f, 1.0f);
          const float tb = B.ts[size_t(ib)] + (B.ts[size_t(ib + 1)] - B.ts[size_t(ib)]) * std::clamp(v, 0.0f, 1.0f);
          const bool a_end = ta < 1e-5f || ta > 1.0f - 1e-5f, b_end = tb < 1e-5f || tb > 1.0f - 1e-5f;
          if (a_end && b_end) {
            continue;
          }
          /* Landing on a piece's end, the place is that end's. */
          const float2 place = a_end ? (ta < 0.5f ? A.c[0] : A.c[3]) : b_end ? (tb < 0.5f ? B.c[0] : B.c[3]) : x;
          if (!a_end) {
            A.splits.push_back({ta, place});
          }
          if (!b_end) {
            B.splits.push_back({tb, place});
          }
        }
      }
    }
  }

  /* ---- The graph: places where the fill can turn, and the stretches between them. */
  std::vector<float2> nodes;
  std::unordered_map<int64_t, std::vector<int>> node_grid;
  const float node_cell = eps * 4.0f;
  const auto node_at = [&](float2 p) {
    const int64_t cx = int64_t(std::floor(p.x / node_cell)), cy = int64_t(std::floor(p.y / node_cell));
    for (int64_t x = cx - 1; x <= cx + 1; x++) {
      for (int64_t y = cy - 1; y <= cy + 1; y++) {
        const auto it = node_grid.find(cell_key(x, y));
        if (it == node_grid.end()) {
          continue;
        }
        for (const int n : it->second) {
          if (distance(nodes[size_t(n)], p) <= eps) {
            return n;
          }
        }
      }
    }
    nodes.push_back(p);
    node_grid[cell_key(cx, cy)].push_back(int(nodes.size()) - 1);
    return int(nodes.size()) - 1;
  };
  std::vector<GraphEdge> edges;
  for (int pi = 0; pi < int(pieces.size()); pi++) {
    Piece &p = pieces[size_t(pi)];
    std::vector<std::pair<float, float2>> cuts = p.splits;
    cuts.push_back({0.0f, p.c[0]});
    cuts.push_back({1.0f, p.c[3]});
    std::sort(cuts.begin(), cuts.end(), [](const auto &a, const auto &b) { return a.first < b.first; });
    std::vector<std::pair<float, float2>> kept;
    for (const auto &cut : cuts) {
      if (!kept.empty() && (cut.first - kept.back().first < 1e-6f || distance(cut.second, kept.back().second) <= eps)) {
        if (cut.first >= 1.0f) {
          kept.back() = cut;
        }
        continue;
      }
      kept.push_back(cut);
    }
    for (size_t k = 0; k + 1 < kept.size(); k++) {
      GraphEdge e;
      e.piece = pi;
      e.ta = kept[k].first;
      e.tb = kept[k + 1].first;
      e.pts.push_back(kept[k].second);
      for (size_t i = 0; i < p.ts.size(); i++) {
        if (p.ts[i] > e.ta + 1e-7f && p.ts[i] < e.tb - 1e-7f) {
          e.pts.push_back(p.pts[i]);
        }
      }
      e.pts.push_back(kept[k + 1].second);
      e.na = node_at(e.pts.front());
      e.nb = node_at(e.pts.back());
      float len = 0.0f;
      for (size_t i = 1; i < e.pts.size(); i++) {
        len += distance(e.pts[i - 1], e.pts[i]);
      }
      if (e.na == e.nb && len < 4.0f * eps) {
        continue;
      }
      edges.push_back(std::move(e));
    }
  }
  /* Lines running on loose (a tail past a crossing) bound nothing: let them go. */
  {
    std::vector<int> degree(nodes.size(), 0);
    for (const GraphEdge &e : edges) {
      degree[size_t(e.na)]++;
      degree[size_t(e.nb)]++;
    }
    bool any = true;
    while (any) {
      any = false;
      for (GraphEdge &e : edges) {
        if (!e.dead && (degree[size_t(e.na)] == 1 || degree[size_t(e.nb)] == 1)) {
          e.dead = true;
          degree[size_t(e.na)]--;
          degree[size_t(e.nb)]--;
          any = true;
        }
      }
    }
  }
  /* Half-edges: 2e from na to nb, 2e + 1 back. Each node's leaving it, by the way they leave. */
  const auto he_from = [&](int he) { return he & 1 ? edges[size_t(he >> 1)].nb : edges[size_t(he >> 1)].na; };
  const auto he_to = [&](int he) { return he & 1 ? edges[size_t(he >> 1)].na : edges[size_t(he >> 1)].nb; };
  const auto he_points = [&](int he) {
    std::vector<float2> pts = edges[size_t(he >> 1)].pts;
    if (he & 1) {
      std::reverse(pts.begin(), pts.end());
    }
    return pts;
  };
  std::vector<std::vector<std::pair<float, int>>> leaving(nodes.size());
  for (int e = 0; e < int(edges.size()); e++) {
    if (edges[size_t(e)].dead) {
      continue;
    }
    for (const int he : {2 * e, 2 * e + 1}) {
      const std::vector<float2> pts = he_points(he);
      float2 way = pts.back() - pts.front();
      for (size_t i = 1; i < pts.size(); i++) {
        if (distance(pts[i], pts[0]) > 2.0f * eps) {
          way = pts[i] - pts[0];
          break;
        }
      }
      leaving[size_t(he_from(he))].push_back({std::atan2(way.y, way.x), he});
    }
  }
  for (auto &l : leaving) {
    std::sort(l.begin(), l.end());
  }
  const auto next_he = [&](int he) {
    const int v = he_to(he), back = he ^ 1;
    const auto &l = leaving[size_t(v)];
    for (size_t i = 0; i < l.size(); i++) {
      if (l[i].second == back) {
        return l[(i + l.size() - 1) % l.size()].second;
      }
    }
    return -1;
  };
  /* The faces, each with its inside on the left: bounded ones go anticlockwise. */
  struct Face {
    std::vector<int> hes;
    std::vector<float2> outline;
    float area = 0.0f;
    int component = -1;
  };
  std::vector<Face> faces;
  std::vector<uint8_t> walked(edges.size() * 2, 0);
  for (int start = 0; start < int(edges.size()) * 2; start++) {
    if (walked[size_t(start)] || edges[size_t(start >> 1)].dead) {
      continue;
    }
    Face f;
    int he = start;
    bool ok = true;
    for (size_t guard = 0; guard <= edges.size() * 2; guard++) {
      walked[size_t(he)] = 1;
      f.hes.push_back(he);
      const std::vector<float2> pts = he_points(he);
      f.outline.insert(f.outline.end(), pts.begin(), pts.end() - 1);
      he = next_he(he);
      if (he < 0) {
        ok = false;
        break;
      }
      if (he == start) {
        break;
      }
    }
    if (!ok || he != start || f.outline.size() < 3) {
      continue;
    }
    f.area = polygon_area(f.outline);
    faces.push_back(std::move(f));
  }
  /* Which faces belong together (one connected web of lines). */
  {
    std::vector<int> parent(nodes.size());
    std::iota(parent.begin(), parent.end(), 0);
    const std::function<int(int)> root = [&](int n) { return parent[size_t(n)] == n ? n : parent[size_t(n)] = root(parent[size_t(n)]); };
    for (const GraphEdge &e : edges) {
      if (!e.dead) {
        parent[size_t(root(e.na))] = root(e.nb);
      }
    }
    for (Face &f : faces) {
      f.component = root(he_from(f.hes[0]));
    }
  }
  int chosen = -1;
  for (int i = 0; i < int(faces.size()); i++) {
    const Face &f = faces[size_t(i)];
    if (f.area > 0.0f && polygon_contains(f.outline, at) && (chosen < 0 || f.area < faces[size_t(chosen)].area)) {
      chosen = i;
    }
  }
  if (chosen < 0) {
    return false;
  }
  std::vector<int> loops = {chosen};
  /* Holes: another web's outside within the face, and in no smaller area of another web in it. */
  for (int i = 0; i < int(faces.size()); i++) {
    const Face &h = faces[size_t(i)];
    if (h.area >= 0.0f || h.component == faces[size_t(chosen)].component) {
      continue;
    }
    const float2 v = h.outline[0];
    int smallest = -1;
    for (int j = 0; j < int(faces.size()); j++) {
      const Face &g = faces[size_t(j)];
      if (g.area > 0.0f && g.component != h.component && polygon_contains(g.outline, v) &&
          (smallest < 0 || g.area < faces[size_t(smallest)].area))
      {
        smallest = j;
      }
    }
    if (smallest == chosen) {
      loops.push_back(i);
    }
  }
  for (const int i : loops) {
    std::vector<VectorFillRun> runs;
    for (const int he : faces[size_t(i)].hes) {
      const GraphEdge &e = edges[size_t(he >> 1)];
      const Piece &p = pieces[size_t(e.piece)];
      VectorFillRun r;
      r.source = p.source;
      r.curve = p.curve;
      r.segment = p.segment;
      r.bridge = p.bridge;
      r.t0 = he & 1 ? e.tb : e.ta;
      r.t1 = he & 1 ? e.ta : e.tb;
      const auto same = [](const VectorFillRun &a, const VectorFillRun &b) {
        return a.source == b.source && a.curve == b.curve && a.segment == b.segment && a.bridge == b.bridge &&
               std::fabs(a.t1 - b.t0) < 1e-6f;
      };
      if (!runs.empty() && same(runs.back(), r)) {
        runs.back().t1 = r.t1;
      }
      else {
        runs.push_back(r);
      }
    }
    if (runs.size() > 1) {
      const VectorFillRun &a = runs.back(), &b = runs.front();
      if (a.source == b.source && a.curve == b.curve && a.segment == b.segment && a.bridge == b.bridge &&
          std::fabs(a.t1 - b.t0) < 1e-6f)
      {
        runs.front().t0 = a.t0;
        runs.pop_back();
      }
    }
    r_plan.loops.push_back(std::move(runs));
    r_plan.outlines.push_back(faces[size_t(i)].outline);
  }
  return true;
}

namespace {

/* What a new curve point is made of: where it is (the target's space), and the point made there once two stretches
 * meet (-1 before). */
struct Anchor {
  int point = -1;
  float2 pos;
  std::vector<BoneWeight> weights;
};

/* One stretch of a loop as the shape will have it: a cubic copied from a line or a bridge, or made. */
struct Element {
  float2 c[4];
  bool hidden = false;
  Anchor a, b;
};

std::vector<BoneWeight> weights_blend(const std::vector<BoneWeight> &wa, const std::vector<BoneWeight> &wb, float t)
{
  std::map<uint64_t, float> sum;
  for (const BoneWeight &w : wa) {
    sum[w.bone] += w.weight * (1.0f - t);
  }
  for (const BoneWeight &w : wb) {
    sum[w.bone] += w.weight * t;
  }
  std::vector<BoneWeight> out;
  for (const auto &[bone, w] : sum) {
    if (w > 1e-6f) {
      out.push_back({bone, w});
    }
  }
  return out;
}

}  // namespace

VectorFillMade vector_fill_apply(const Document &doc, Layer &target, int target_source,
                                 const std::vector<VectorFillSource> &sources, const VectorFillPlan &plan,
                                 const Style &style)
{
  VectorFillMade made;
  VectorDrawing &drawing = target.drawing;
  const Transform2D to_target = layer_world_transform(doc, target.id).inverted();
  const Layer *armature = layer_armature(doc, target.id);
  std::vector<bool> weighted(sources.size(), false);
  for (int s = 0; s < int(sources.size()); s++) {
    weighted[size_t(s)] = s == target_source || (armature && layer_armature(doc, sources[size_t(s)].layer) == armature);
  }
  const auto weights_at = [&](int source, int curve, int segment, float t) {
    if (source < 0 || !weighted[size_t(source)]) {
      return std::vector<BoneWeight>();
    }
    const VectorDrawing &d = *sources[size_t(source)].drawing;
    int a, b;
    curve_segment_points(d.curves[size_t(curve)], segment, &a, &b);
    return weights_blend(d.points[size_t(a)].weights, d.points[size_t(b)].weights, t);
  };
  const auto place_anchor = [&](const VectorFillPlace &p, float2 doc_pos) {
    Anchor an;
    an.pos = to_target.apply(doc_pos);
    an.weights = weights_at(p.source, p.curve, p.segment, p.t);
    return an;
  };
  const auto set_cubic = [&](Element &el, const float2 c[4]) {
    for (int k = 0; k < 4; k++) {
      el.c[k] = to_target.apply(c[k]);
    }
  };

  Shape shape;
  shape.style = style;
  shape.has_fill = true;
  shape.has_outline = false;
  shape.fill_rule = plan.loops.size() > 1 ? FillRule::EvenOdd : FillRule::Loops;
  made.holes = int(plan.loops.size()) - 1;
  for (const std::vector<VectorFillRun> &loop : plan.loops) {
    std::vector<Element> els;
    for (const VectorFillRun &run : loop) {
      if (run.bridge >= 0) {
        const VectorFillBridge &br = plan.bridges[size_t(run.bridge)];
        made.bridges++;
        /* The bridge out to the ink's outer edge: off the fill's side by the ink's half width (a jump in, under the
         * end's round ink, at each end). The fill is on the left, so out is to the right. */
        float2 B[4];
        bezier_part(br.c, run.t0, run.t1, B);
        const float hA = br.h0 + (br.h1 - br.h0) * run.t0, hB = br.h0 + (br.h1 - br.h0) * run.t1;
        const float2 dA = bezier_way(B, false), dB = bezier_way(B, true);
        const float2 nA(dA.y, -dA.x), nB(dB.y, -dB.x);
        const float2 O[4] = {B[0] + nA * hA, B[1] + nA * hA, B[2] + nB * hB, B[3] + nB * hB};
        const auto end_anchor = [&](float t, float2 at) {
          if (t < 1e-5f) {
            return place_anchor(br.from, at);
          }
          if (t > 1.0f - 1e-5f) {
            return place_anchor(br.to, at);
          }
          Anchor an;
          an.pos = to_target.apply(at);
          const Anchor f = place_anchor(br.from, br.c[0]), g = place_anchor(br.to, br.c[3]);
          an.weights = weights_blend(f.weights, g.weights, t);
          return an;
        };
        const Anchor A = end_anchor(run.t0, B[0]), Bn = end_anchor(run.t1, B[3]);
        Anchor oa, ob;
        oa.pos = to_target.apply(O[0]);
        oa.weights = A.weights;
        ob.pos = to_target.apply(O[3]);
        ob.weights = Bn.weights;
        const auto straight = [&](const Anchor &from, const Anchor &to) {
          Element el;
          el.hidden = true;
          el.a = from;
          el.b = to;
          el.c[0] = from.pos;
          el.c[3] = to.pos;
          el.c[1] = from.pos + (to.pos - from.pos) / 3.0f;
          el.c[2] = to.pos + (from.pos - to.pos) / 3.0f;
          return el;
        };
        if (hA > 1e-7f) {
          els.push_back(straight(A, oa));
        }
        Element mid;
        mid.hidden = true;
        set_cubic(mid, O);
        mid.a = hA > 1e-7f ? oa : A;
        mid.b = hB > 1e-7f ? ob : Bn;
        mid.c[0] = mid.a.pos;
        mid.c[3] = mid.b.pos;
        els.push_back(mid);
        if (hB > 1e-7f) {
          els.push_back(straight(ob, Bn));
        }
        continue;
      }
      Element el;
      const VectorFillSource &src = sources[size_t(run.source)];
      const VectorDrawing &d = *src.drawing;
      float2 ctrl[4], doc_c[4], part[4];
      curve_segment_bezier(d, d.curves[size_t(run.curve)], run.segment, ctrl);
      for (int k = 0; k < 4; k++) {
        doc_c[k] = src.to_doc.apply(ctrl[k]);
      }
      bezier_part(doc_c, run.t0, run.t1, part);
      set_cubic(el, part);
      el.a = place_anchor({run.source, run.curve, run.segment, run.t0}, part[0]);
      el.b = place_anchor({run.source, run.curve, run.segment, run.t1}, part[3]);
      els.push_back(std::move(el));
    }
    if (els.empty()) {
      continue;
    }
    /* Where one stretch meets the next: one new point. */
    for (size_t i = 0; i < els.size(); i++) {
      Element &prev = els[(i + els.size() - 1) % els.size()];
      Element &cur = els[i];
      const int made_point = drawing_add_point(drawing, prev.b.pos);
      drawing.points[size_t(made_point)].weights = prev.b.weights;
      prev.b.point = cur.a.point = made_point;
    }
    const auto point_of = [&](const Element &el, bool start, float2 in, float2 out) {
      CurvePoint cp;
      cp.point = start ? el.a.point : el.b.point;
      const bool smooth = length(in) > 1e-9f && length(out) > 1e-9f && dot(normalize(in), normalize(out)) < -0.999f;
      cp.curvature = smooth ? CURVATURE_SMOOTH : CURVATURE_PEAKED;
      curve_point_set_handles(cp, in, out);
      return cp;
    };
    /* The loop as one closed curve of its own. */
    Curve curve;
    curve.closed = true;
    for (size_t i = 0; i < els.size(); i++) {
      const Element &el = els[i];
      const Element &before = els[(i + els.size() - 1) % els.size()];
      CurvePoint cp = point_of(el, true, before.c[2] - before.c[3], el.c[1] - el.c[0]);
      cp.edge_hidden = el.hidden;
      curve.points.push_back(cp);
      made.copied++;
    }
    drawing.curves.push_back(std::move(curve));
    for (int s = 0; s < drawing.curves.back().segment_count(); s++) {
      shape.edges.push_back({int(drawing.curves.size()) - 1, s});
    }
  }
  if (shape.edges.empty()) {
    g_last = made;
    return made;
  }
  drawing.shapes.insert(drawing.shapes.begin(), std::move(shape));
  drawing_ensure_ids(drawing);
  g_last = made;
  return made;
}

RasterMaskPtr vector_fill_mask(const VectorFillPlan &plan, float pixel_size)
{
  if (plan.outlines.empty()) {
    return nullptr;
  }
  float2 lo = plan.outlines[0][0], hi = lo;
  for (const auto &o : plan.outlines) {
    for (const float2 p : o) {
      lo = float2(std::min(lo.x, p.x), std::min(lo.y, p.y));
      hi = float2(std::max(hi.x, p.x), std::max(hi.y, p.y));
    }
  }
  const float reach = float(RASTER_MASK_REACH) * pixel_size;
  if (!(lo.x > -reach && lo.y > -reach && hi.x < reach && hi.y < reach)) {
    return nullptr;
  }
  RasterMask m;
  m.pixel_size = pixel_size;
  m.x0 = int(std::floor(lo.x / pixel_size)) - 1;
  m.y0 = int(std::floor(lo.y / pixel_size)) - 1;
  m.w = int(std::ceil(hi.x / pixel_size)) + 2 - m.x0;
  m.h = int(std::ceil(hi.y / pixel_size)) + 2 - m.y0;
  m.px.assign(size_t(m.w) * size_t(m.h), 0);
  std::vector<float> xs;
  for (int j = 0; j < m.h; j++) {
    const float y = (float(m.y0 + j) + 0.5f) * pixel_size;
    xs.clear();
    for (const auto &o : plan.outlines) {
      for (size_t i = 0; i < o.size(); i++) {
        const float2 a = o[i], b = o[(i + 1) % o.size()];
        if ((a.y > y) != (b.y > y)) {
          xs.push_back(a.x + (y - a.y) / (b.y - a.y) * (b.x - a.x));
        }
      }
    }
    std::sort(xs.begin(), xs.end());
    for (size_t k = 0; k + 1 < xs.size(); k += 2) {
      const int i0 = std::max(0, int(std::ceil(xs[k] / pixel_size - 0.5f)) - m.x0);
      const int i1 = std::min(m.w - 1, int(std::floor(xs[k + 1] / pixel_size - 0.5f)) - m.x0);
      for (int i = i0; i <= i1; i++) {
        m.px[size_t(j) * size_t(m.w) + size_t(i)] = 255;
      }
    }
  }
  m.outside = 0;
  return raster_mask_make(std::move(m));
}

VectorFillMade vector_fill_last() { return g_last; }

}  // namespace oanim
