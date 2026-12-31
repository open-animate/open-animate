#include "data/fill_paint.hh"

#include <algorithm>
#include <cfloat>
#include <cmath>
#include <functional>
#include <map>
#include <utility>
#include <set>

#include "anim/shape_tree.hh"

#include "data/ink_stroke.hh"

namespace oanim {

/* What a shape's fill covers. */
static std::vector<FillPiece> shape_area(const VectorDrawing &drawing, const Shape &shape, float pixel)
{
  return fill_area(shape_fill_loops(drawing, shape, 12, pixel * 0.1f), shape.fill_rule);
}

/* The pieces as shapes on new curves, each like `like`, filled and without an outline. */
static std::vector<Shape> pieces_to_shapes(VectorDrawing &drawing, const std::vector<FillPiece> &pieces, const Shape &like,
                                           float pixel, float tolerance)
{
  std::vector<Shape> shapes;
  for (const FillPiece &piece : pieces) {
    Shape shape = like;
    shape.edges.clear();
    shape.id = 0;
    shape.has_fill = true;
    shape.has_outline = false;
    shape.fill_rule = piece.rings.size() > 1 ? FillRule::EvenOdd : FillRule::Loops;
    for (const std::vector<float2> &ring : piece.rings) {
      const std::vector<InkKnot> knots = ink_fit_ring(ring, tolerance, pixel);
      if (knots.size() < 3) {
        continue;
      }
      Curve curve;
      curve.closed = true;
      for (const InkKnot &knot : knots) {
        CurvePoint cp{drawing_add_point(drawing, knot.pos)};
        cp.curvature = knot.corner ? CURVATURE_PEAKED : CURVATURE_SMOOTH;
        cp.aligned = !knot.corner;
        curve_point_set_handles(cp, knot.handle_in, knot.handle_out);
        curve.points.push_back(cp);
      }
      drawing.curves.push_back(std::move(curve));
      for (int s = 0; s < drawing.curves.back().segment_count(); s++) {
        shape.edges.push_back({int(drawing.curves.size()) - 1, s});
      }
    }
    if (!shape.edges.empty()) {
      shapes.push_back(std::move(shape));
    }
  }
  return shapes;
}

/* Takes away the curves the shapes in `was` ran along that no shape runs along now, and their points. */
static void remove_curves_left(VectorDrawing &drawing, const std::vector<Shape> &was)
{
  std::vector<bool> used(drawing.curves.size(), false), remove(drawing.curves.size(), false);
  for (const Shape &shape : drawing.shapes) {
    for (const ShapeEdge &edge : shape.edges) {
      used[edge.curve] = true;
    }
  }
  for (const Shape &shape : was) {
    for (const ShapeEdge &edge : shape.edges) {
      remove[edge.curve] = !used[edge.curve];
    }
  }
  drawing_remove_curves(drawing, remove);
  drawing_remove_unused_points(drawing);
}

/* How many stretches each segment of a loop is sampled by. */
static constexpr int LOOP_STEPS = 12;

/* A loop of a fill's outline: its points round it, the edge from each to the next, and it as it is drawn. */
struct FillLoop {
  std::vector<int> points;
  /* Those of them that say how it moves: not what the same stroke put in on the mirrored side just now. */
  std::vector<int> fit;
  std::vector<OrientedEdge> edges;
  std::vector<float2> samples;
  /* Which of `samples`' stretches (each to the next) what was joined to it covers (loop_covered_find). Empty: not looked for. */
  std::vector<char> covered;
  double area = 0.0;
  /* Inside how many of the others: an even one has fill just in it, an odd one is a hole. */
  int depth = 0;
};

static bool loop_contains(const FillLoop &loop, float2 p)
{
  bool in = false;
  const size_t n = loop.samples.size();
  for (size_t i = 0, j = n - 1; i < n; j = i++) {
    const float2 a = loop.samples[i], b = loop.samples[j];
    if ((a.y > p.y) != (b.y > p.y) && p.x < a.x + (b.x - a.x) * (p.y - a.y) / (b.y - a.y)) {
      in = !in;
    }
  }
  return in;
}

static float loop_distance(const FillLoop &loop, float2 p)
{
  float nearest = FLT_MAX;
  const size_t n = loop.samples.size();
  for (size_t i = 0, j = n - 1; i < n; j = i++) {
    float t = 0.0f;
    nearest = std::min(nearest, distance_to_segment(p, loop.samples[j], loop.samples[i], &t));
  }
  return nearest;
}

static std::vector<FillLoop> fill_loops(const VectorDrawing &drawing, const Shape &shape)
{
  std::vector<FillLoop> loops;
  std::vector<OrientedEdge> chain;
  for (const Shape &run : shape_runs(drawing, shape)) {
    bool closed = false;
    if (!shape_chain(drawing, run, chain, &closed) || !closed) {
      continue;
    }
    FillLoop loop;
    for (const OrientedEdge &o : chain) {
      const Curve &curve = drawing.curves[size_t(o.edge.curve)];
      float2 ctrl[4];
      curve_segment_bezier(drawing, curve, o.edge.segment, ctrl);
      int from = 0, to = 0;
      curve_segment_points(curve, o.edge.segment, &from, &to);
      if (o.reversed) {
        std::swap(from, to);
        std::swap(ctrl[0], ctrl[3]);
        std::swap(ctrl[1], ctrl[2]);
      }
      loop.points.push_back(from);
      loop.edges.push_back(o);
      for (int i = 0; i < LOOP_STEPS; i++) {
        loop.samples.push_back(bezier_eval(ctrl, float(i) / LOOP_STEPS));
      }
    }
    for (size_t i = 0, j = loop.samples.size() - 1; i < loop.samples.size(); j = i++) {
      const float2 a = loop.samples[j], b = loop.samples[i];
      loop.area += 0.5 * (double(a.x) * b.y - double(b.x) * a.y);
    }
    loops.push_back(std::move(loop));
  }
  if (shape.fill_rule != FillRule::Loops) {
    for (FillLoop &loop : loops) {
      for (const FillLoop &other : loops) {
        loop.depth += &other != &loop && std::fabs(other.area) > std::fabs(loop.area) &&
                              loop_contains(other, loop.samples.front()) ?
                          1 :
                          0;
      }
    }
  }
  return loops;
}

/* Whether the side of a shape changes between its ends, by more than `small`: held between them as they turn and draw apart, it
 * isn't at rest, or on a frame it is keyed on, what it is here (`ctrl`). */
static bool side_changes(const VectorDrawing &drawing, const ShapeEdge &edge, const float2 (&ctrl)[4], float small)
{
  const Curve &curve = drawing.curves[size_t(edge.curve)];
  const CurvePoint &a = curve.points[size_t(edge.segment)];
  const CurvePoint &b = curve.points[(size_t(edge.segment) + 1) % curve.points.size()];
  const MeshPoint &from = drawing.points[size_t(a.point)], &to = drawing.points[size_t(b.point)];
  const float2 way = ctrl[3] - ctrl[0];
  std::set<int> frames{0};
  for (const Channel<float2> *ch : {&from.pos_keys, &to.pos_keys, &a.handle_out_keys, &b.handle_in_keys}) {
    /* (An action's keys aren't looked through: it may.) */
    if (!ch->actions.empty()) {
      return true;
    }
    for (const Key<float2> &k : ch->keys) {
      frames.insert(k.frame);
    }
  }
  const CycleKeysOwnValues own_values;
  const auto on = [](const Channel<float2> &ch, int f) { return ch.animated() ? ch.evaluate(f) : float2(); };
  const auto handle_on = [&](const CurvePoint &cp, bool in, float2 here, int f) {
    return cp.handles_set ? handle_from_change(handle_setup(cp, in), on(in ? cp.handle_in_keys : cp.handle_out_keys, f), in) :
                            here;
  };
  for (const int f : frames) {
    float2 then[4];
    then[0] = point_setup_pos(from) + on(from.pos_keys, f);
    then[3] = point_setup_pos(to) + on(to.pos_keys, f);
    then[1] = then[0] + handle_on(a, false, ctrl[1] - ctrl[0], f);
    then[2] = then[3] + handle_on(b, true, ctrl[2] - ctrl[3], f);
    const float2 was = then[3] - then[0];
    const float size = dot(was, was);
    if (!(size > 1e-12f)) {
      return true;
    }
    /* What turns and sizes the way between its ends then into the one here. */
    const float2 by(dot(was, way) / size, (was.x * way.y - was.y * way.x) / size);
    for (const float t : {0.25f, 0.5f, 0.75f}) {
      const float2 off = bezier_eval(then, t) - then[0];
      const float2 carried(off.x * by.x - off.y * by.y, off.x * by.y + off.y * by.x);
      if (length(ctrl[0] + carried - bezier_eval(ctrl, t)) > small) {
        return true;
      }
    }
  }
  return false;
}

/* A loop's points say how the inside moves, but not where its sides go between them, which its handles move: a cut beside a
 * side that bulges here and not at rest ended up past the side there. Three places along each side that changes are points of
 * it too then: put in `drawing`, on none of its curves, moving as the outline does there. So are every side's in a loop that is
 * mostly bulge (a leaf's two corners, some in a row under an arch): its points go round next to nothing, and can't tell it
 * squashed or turned over from it turned. */
static void loop_sides_add(VectorDrawing &drawing, FillLoop &loop, int frame, uint64_t own_from)
{
  const auto own = [&](int i) { return drawing.points[size_t(i)].id >= own_from; };
  double round = 0.0;
  for (size_t i = 0, j = loop.points.size() - 1; i < loop.points.size(); j = i++) {
    const float2 a = drawing.points[size_t(loop.points[j])].pos, b = drawing.points[size_t(loop.points[i])].pos;
    round += 0.5 * (double(a.x) * b.y - double(b.x) * a.y);
  }
  const bool every = std::fabs(round) <= 0.2 * std::fabs(loop.area);
  const float small = 0.01f * float(std::sqrt(std::fabs(loop.area)));
  std::vector<int> points;
  for (size_t i = 0; i < loop.points.size(); i++) {
    points.push_back(loop.points[i]);
    const bool fits = !own(loop.points[i]);
    if (fits) {
      loop.fit.push_back(loop.points[i]);
    }
    const ShapeEdge edge = loop.edges[i].edge;
    float2 ctrl[4];
    curve_segment_bezier(drawing, drawing.curves[size_t(edge.curve)], edge.segment, ctrl);
    if (!every && !side_changes(drawing, edge, ctrl, small)) {
      continue;
    }
    for (int k = 1; k <= 3; k++) {
      const float t = float(loop.edges[i].reversed ? 4 - k : k) / 4.0f;
      MeshPoint at;
      at.pos = bezier_eval(ctrl, t);
      drawing_place_follow(drawing, edge, t, at, frame);
      points.push_back(int(drawing.points.size()));
      if (fits && !own(loop.points[(i + 1) % loop.points.size()])) {
        loop.fit.push_back(points.back());
      }
      drawing.points.push_back(std::move(at));
    }
  }
  loop.points = std::move(points);
  if (loop.fit.size() < 3) {
    loop.fit = loop.points;
  }
}

/* Mean value coordinates (Floater; Hormann's signed form for polygons in one another) of `p` in `rings`, the outer ones
 * going one way round and the holes the other: how much of each corner it is, smooth over the inside, a corner's own at it
 * and the two ends' along an edge, and any even move, turn or scaling of the corners the same one of `p`. False where they
 * say nothing (a ring with no inside). */
static bool ring_shares(const std::vector<std::vector<float2>> &rings, float2 p, std::vector<std::vector<double>> &r_shares)
{
  r_shares.clear();
  double sum = 0.0, all = 0.0, reach = 0.0;
  for (const std::vector<float2> &ring : rings) {
    r_shares.emplace_back(ring.size(), 0.0);
    for (const float2 q : ring) {
      reach = std::max(reach, double(distance(p, q)));
    }
  }
  const double eps = std::max(reach, 1e-9) * 1e-6;
  for (size_t k = 0; k < rings.size(); k++) {
    const std::vector<float2> &ring = rings[k];
    const size_t n = ring.size();
    for (size_t i = 0; i < n; i++) {
      const size_t j = (i + 1) % n;
      const double ax = double(ring[i].x) - p.x, ay = double(ring[i].y) - p.y;
      const double bx = double(ring[j].x) - p.x, by = double(ring[j].y) - p.y;
      const double ra = std::hypot(ax, ay), rb = std::hypot(bx, by);
      const double side = ax * by - ay * bx, along = ax * bx + ay * by;
      const bool on_edge = std::fabs(side) <= eps * (ra + rb) && along < 0.0;
      if (ra < eps || on_edge) {
        for (std::vector<double> &shares : r_shares) {
          std::fill(shares.begin(), shares.end(), 0.0);
        }
        const double share = ra < eps ? 0.0 : ra / (ra + rb);
        r_shares[k][i] = 1.0 - share;
        r_shares[k][j] += share;
        return true;
      }
      if (rb < eps || std::fabs(side) < 1e-300) {
        continue;
      }
      /* The tangent of half the angle the edge spans at `p`. */
      const double half = (ra * rb - along) / side;
      r_shares[k][i] += half / ra;
      r_shares[k][j] += half / rb;
    }
  }
  for (const std::vector<double> &shares : r_shares) {
    for (const double w : shares) {
      sum += w;
      all += std::fabs(w);
    }
  }
  /* (Far over the whole: corners that cross over each other, as an outline's points alone may.) */
  if (!(std::fabs(sum) * 4.0 > all)) {
    return false;
  }
  for (std::vector<double> &shares : r_shares) {
    for (double &w : shares) {
      w /= sum;
    }
  }
  return true;
}

/* A place's shares, by point. */
using Shares = std::map<int, MotionShare>;

static void share_add(Shares &shares, int point, double share, double turn = 0.0)
{
  MotionShare &s = shares.emplace(point, MotionShare{point}).first->second;
  s.share += float(share);
  s.turn += float(turn);
}

/* Adds to `r_shares`, a place `by` from the one they are of, what it is moved by besides: as the part of the fill there turns
 * and stretches, by the even move, turn and stretch that fits its loop's points best, those near it first (moving least
 * squares). Across a loop with little breadth its points don't tell a stretch from a bend, and followed closely they would
 * send a place beside it far off: there it only turns and grows as the loop does along it. */
static void shares_step(const FillLoop &loop, float2 from, float2 by, const VectorDrawing &drawing, Shares &r_shares)
{
  constexpr double PLAIN = 0.01;
  const auto at = [&](int i) { return drawing.points[size_t(i)].pos; };
  const auto middle = [&](const auto &weight, double *r_x, double *r_y) {
    double sum = 0.0;
    *r_x = *r_y = 0.0;
    for (const int i : loop.fit) {
      const double w = weight(i);
      sum += w;
      *r_x += w * at(i).x;
      *r_y += w * at(i).y;
    }
    *r_x /= sum;
    *r_y /= sum;
  };
  double x, y, spread = 0.0;
  middle([](int) { return 1.0; }, &x, &y);
  for (const int i : loop.fit) {
    spread += (at(i).x - x) * (at(i).x - x) + (at(i).y - y) * (at(i).y - y);
  }
  spread /= double(std::max<size_t>(loop.fit.size(), 1));
  if (!(spread > 1e-16)) {
    return;
  }
  const auto weight = [&](int i) {
    const double dx = at(i).x - from.x, dy = at(i).y - from.y;
    return spread / (dx * dx + dy * dy + 0.25 * spread);
  };
  middle(weight, &x, &y);
  double xx = 0.0, xy = 0.0, yy = 0.0;
  for (const int i : loop.fit) {
    const double w = weight(i), dx = at(i).x - x, dy = at(i).y - y;
    xx += w * dx * dx;
    xy += w * dx * dy;
    yy += w * dy * dy;
  }
  const double plain = PLAIN * (xx + yy);
  xx += plain;
  yy += plain;
  const double det = xx * yy - xy * xy;
  if (!(det > 0.0)) {
    return;
  }
  const double ux = (yy * by.x - xy * by.y) / det, uy = (xx * by.y - xy * by.x) / det;
  for (const int i : loop.fit) {
    const double w = weight(i), dx = at(i).x - x, dy = at(i).y - y;
    share_add(r_shares, i, w * (1.0 + PLAIN) * (dx * ux + dy * uy), w * PLAIN * (dx * uy - dy * ux));
  }
}

static std::vector<MotionShare> shares_list(const Shares &shares)
{
  std::vector<MotionShare> out;
  for (const auto &[point, share] : shares) {
    if (std::fabs(share.share) > 1e-6f || std::fabs(share.turn) > 1e-6f) {
      out.push_back(share);
    }
  }
  return out;
}

/* The place of a ring nearest `p`: on the edge that starts at the one returned, `r_t` along it. */
static size_t ring_nearest(const std::vector<float2> &ring, float2 p, float *r_t, const std::vector<char> &among = {})
{
  size_t at = 0;
  float nearest = FLT_MAX;
  for (size_t i = 0; i < ring.size(); i++) {
    if (!among.empty() && !among[i]) {
      continue;
    }
    float t = 0.0f;
    if (const float d = distance_to_segment(p, ring[i], ring[(i + 1) % ring.size()], &t); d < nearest) {
      nearest = d;
      at = i;
      *r_t = t;
    }
  }
  return at;
}

/* How much of each of `loops`' points the place `p`, inside the first and outside the others, is. */
static Shares place_shares(const std::vector<const FillLoop *> &loops, float2 p, const VectorDrawing &drawing)
{
  std::vector<std::vector<float2>> rings;
  for (const FillLoop *loop : loops) {
    std::vector<float2> &ring = rings.emplace_back();
    for (const int i : loop->points) {
      ring.push_back(drawing.points[size_t(i)].pos);
    }
    /* (Every hole the other way round from the outline.) */
    if ((loop->area < 0.0) != (loop != loops.front())) {
      std::reverse(ring.begin(), ring.end());
    }
  }
  const auto point_of = [&](size_t k, size_t i) {
    const FillLoop &loop = *loops[k];
    const size_t n = loop.points.size();
    return loop.points[(loop.area < 0.0) != (k != 0) ? n - 1 - i : i];
  };
  /* The points alone say how it moves with a drawing turned or scaled as a whole, wherever its curves bulge. Where a hole's go
   * past the outline's (cut in a bulge of it) the outline's alone do. */
  Shares of;
  std::vector<std::vector<double>> shares;
  for (const size_t count : {rings.size(), size_t(1)}) {
    rings.resize(count);
    if (ring_shares(rings, p, shares)) {
      for (size_t k = 0; k < rings.size(); k++) {
        for (size_t i = 0; i < shares[k].size(); i++) {
          share_add(of, point_of(k, i), shares[k][i]);
        }
      }
      return of;
    }
  }
  /* They go round nothing (two of them, or bulges past each other): on from the nearest place between two. */
  const std::vector<float2> &ring = rings.front();
  float t = 0.0f;
  const size_t i = ring_nearest(ring, p, &t), next = (i + 1) % ring.size();
  share_add(of, point_of(0, i), 1.0 - t);
  share_add(of, point_of(0, next), t);
  const float2 on = ring[i] + (ring[next] - ring[i]) * t;
  shares_step(*loops.front(), on, p - on, drawing, of);
  return of;
}

/* Marks where `now`, the outline since something was joined to it, has left `loop`'s and runs outside it: what grew out of it
 * there goes on from there, not from another part of the outline its end happens to come near (an ear on the other side). */
static void loop_covered_find(FillLoop &loop, const std::vector<FillLoop> &now, float pixel)
{
  const size_t n = loop.samples.size();
  loop.covered.assign(n, 0);
  /* (How far a stretch, straight here, may be from its curve: the new outline has points of its own along that. At the segment's
   * ends as just inside them: a corner there is no bend.) */
  const auto bow = [&](size_t i) {
    return distance(loop.samples[i], (loop.samples[(i + n - 1) % n] + loop.samples[(i + 1) % n]) * 0.5f);
  };
  for (size_t i = 0; i < n; i++) {
    const float2 a = loop.samples[i], b = loop.samples[(i + 1) % n];
    const size_t next = (i + 1) % n;
    const float clear = pixel + std::max(bow(i % LOOP_STEPS == 0 ? next : i), bow(next % LOOP_STEPS == 0 ? i : next));
    /* Close enough together for a thin stroke across it. */
    const int steps = std::clamp(int(std::ceil(distance(a, b) / (2.0f * pixel))), 4, 32);
    for (int k = 0; k < steps && !loop.covered[i]; k++) {
      const float2 p = a + (b - a) * ((float(k) + 0.5f) / float(steps));
      const auto holds = std::count_if(now.begin(), now.end(), [&](const FillLoop &other) { return loop_contains(other, p); });
      loop.covered[i] = holds % 2 == 1 && std::all_of(now.begin(), now.end(), [&](const FillLoop &other) {
        return loop_distance(other, p) > clear;
      });
    }
  }
  if (std::find(loop.covered.begin(), loop.covered.end(), 1) == loop.covered.end()) {
    loop.covered.clear();
  }
}

/* The covered stretches of `loop` nearest round it from each of `meets`, where what grew out of it comes back to it: a
 * stroke through two of its parts goes on from the one it is joined to there, however near the other it ends. */
static std::vector<char> loop_covered_at(const FillLoop &loop, const std::vector<float2> &meets)
{
  std::vector<char> covered;
  const size_t n = loop.samples.size();
  if (loop.covered.empty()) {
    return covered;
  }
  covered.assign(n, 0);
  const auto along = [&](size_t k) { return distance(loop.samples[k], loop.samples[(k + 1) % n]); };
  for (const float2 meet : meets) {
    float t = 0.0f;
    const size_t at = ring_nearest(loop.samples, meet, &t);
    size_t after = at, before = at;
    float to_after = along(at) * (1.0f - t), to_before = along(at) * t;
    while (!loop.covered[after]) {
      after = (after + 1) % n;
      to_after += along(after);
    }
    while (!loop.covered[before]) {
      before = (before + n - 1) % n;
      to_before += along(before);
    }
    const size_t from = to_after - along(after) <= to_before - along(before) ? after : before;
    for (size_t k = from; loop.covered[k] && !covered[k]; k = (k + 1) % n) {
      covered[k] = 1;
    }
    for (size_t k = (from + n - 1) % n; loop.covered[k] && !covered[k]; k = (k + n - 1) % n) {
      covered[k] = 1;
    }
  }
  return covered;
}

/* The stretch of `loop`'s outline the place `p` outside it goes on from, and how far along that: the nearest, unless that is
 * much further round the outline from what is covered (`covered`: empty where nothing is) than `p` is from it. Then it is
 * another part, only near `p` by chance, and the nearest covered one is. */
static size_t loop_grown_from(const FillLoop &loop, const std::vector<char> &covered, float2 p, float *r_t)
{
  const std::vector<float2> &ring = loop.samples;
  const size_t n = ring.size(), i = ring_nearest(ring, p, r_t);
  if (covered.empty() || covered[i]) {
    return i;
  }
  const auto along = [&](size_t k) { return distance(ring[k], ring[(k + 1) % n]); };
  float after = along(i) * (1.0f - *r_t), before = along(i) * *r_t;
  for (size_t k = (i + 1) % n; !covered[k]; k = (k + 1) % n) {
    after += along(k);
  }
  for (size_t k = (i + n - 1) % n; !covered[k]; k = (k + n - 1) % n) {
    before += along(k);
  }
  float t = 0.0f;
  const size_t from = ring_nearest(ring, p, &t, covered);
  const float off = distance(p, ring[from] + (ring[(from + 1) % n] - ring[from]) * t);
  if (std::min(after, before) <= 1.25f * off) {
    return i;
  }
  *r_t = t;
  return from;
}

/* The same for a place in the fill that goes round `loops`, or outside it: there, on from the outline it grew from. */
static std::vector<MotionShare> fill_shares(const std::vector<const FillLoop *> &loops, const std::vector<char> &covered,
                                            float2 p, const VectorDrawing &drawing)
{
  const FillLoop &outer = *loops.front();
  if (loop_contains(outer, p)) {
    return shares_list(place_shares(loops, p, drawing));
  }
  const std::vector<float2> &outline = outer.samples;
  float t = 0.0f;
  const size_t i = loop_grown_from(outer, covered, p, &t);
  const float2 on = outline[i] + (outline[(i + 1) % outline.size()] - outline[i]) * t;
  Shares of = place_shares(loops, on, drawing);
  shares_step(outer, on, p - on, drawing, of);
  return shares_list(of);
}

/* Gives `p` the width keys the outline of `before`'s `shape` has there, where it runs within `reach` of it. */
static void outline_widths_take(MeshPoint &p, const VectorDrawing &before, const Shape &shape, float reach, int frame)
{
  float nearest = reach;
  ShapeEdge edge{-1, 0};
  float at = 0.0f;
  for (const ShapeEdge &e : shape.edges) {
    float2 ctrl[4];
    curve_segment_bezier(before, before.curves[size_t(e.curve)], e.segment, ctrl);
    constexpr int STEPS = 48;
    float2 last = ctrl[0];
    for (int i = 1; i <= STEPS; i++) {
      const float2 now = bezier_eval(ctrl, float(i) / STEPS);
      float t = 0.0f;
      if (const float d = distance_to_segment(p.pos, last, now, &t); d < nearest) {
        nearest = d;
        edge = e;
        at = (float(i - 1) + t) / STEPS;
      }
      last = now;
    }
  }
  if (edge.curve < 0) {
    return;
  }
  /* As a point put in there. */
  VectorDrawing line = before;
  const size_t made = size_t(drawing_split_segment(line, edge, std::clamp(at, 0.0f, 1.0f)));
  line.points[made].radius = p.radius;
  drawing_new_points_follow(line, frame);
  if (line.points[made].radius_keys.has_last) {
    p.radius_keys = line.points[made].radius_keys;
  }
}

void drawing_fill_points_follow(VectorDrawing &drawing, int s, const VectorDrawing &was, const std::vector<int> &shapes,
                                float pixel, int frame, uint64_t own_from)
{
  if (!drawing_points_move(was)) {
    return;
  }
  const auto put_in = [&](const CurvePoint &cp) { return drawing.points[size_t(cp.point)].id >= was.next_id; };
  std::set<int> curves;
  for (const ShapeEdge &e : drawing.shapes[size_t(s)].edges) {
    const Curve &curve = drawing.curves[size_t(e.curve)];
    if (std::any_of(curve.points.begin(), curve.points.end(), put_in)) {
      curves.insert(e.curve);
    }
  }
  if (curves.empty()) {
    return;
  }
  VectorDrawing before = was;
  drawing_new_points_follow(before, frame);
  std::vector<std::vector<FillLoop>> fills;
  const std::vector<FillLoop> now = fill_loops(drawing, drawing.shapes[size_t(s)]);
  for (const int k : shapes) {
    fills.push_back(fill_loops(before, before.shapes[size_t(k)]));
    for (FillLoop &loop : fills.back()) {
      loop_sides_add(before, loop, frame, own_from);
      loop_covered_find(loop, now, pixel);
    }
  }
  const bool widths = std::any_of(before.points.begin(), before.points.end(), [](const MeshPoint &p) {
    return p.radius_keys.animated() || !p.radius_keys.actions.empty();
  });
  /* The part of the fill `places` were cut from, or are by: the smallest outline they go inside of, or the nearest (`off`: how far
   * they are off one, where that isn't to its nearest place), and the holes in it. */
  const auto part = [&](const std::vector<float2> &places, const std::function<float(const FillLoop &)> &off) {
    const std::vector<FillLoop> *fill = nullptr;
    const FillLoop *in = nullptr, *near = nullptr;
    const std::vector<FillLoop> *near_fill = nullptr;
    float nearest = FLT_MAX;
    for (const std::vector<FillLoop> &loops : fills) {
      for (const FillLoop &loop : loops) {
        if (loop.depth % 2 != 0) {
          continue;
        }
        bool inside = false;
        float gap = 0.0f;
        for (const float2 p : places) {
          const float d = loop_distance(loop, p);
          const bool within = loop_contains(loop, p);
          inside = inside || (within && d > pixel * 0.5f);
          gap += within ? 0.0f : d;
        }
        if (inside && (!in || std::fabs(loop.area) < std::fabs(in->area))) {
          in = &loop;
          fill = &loops;
        }
        if (off) {
          gap = off(loop);
        }
        if (gap < nearest) {
          nearest = gap;
          near = &loop;
          near_fill = &loops;
        }
      }
    }
    std::vector<const FillLoop *> around;
    if (const FillLoop *outer = in ? in : near) {
      around.push_back(outer);
      for (const FillLoop &loop : in ? *fill : *near_fill) {
        if (loop.depth == outer->depth + 1 && loop_contains(*outer, loop.samples.front())) {
          around.push_back(&loop);
        }
      }
    }
    return around;
  };
  /* Along an outline that still has some of the old one, a width between those either side. */
  VectorDrawing between;
  if (widths) {
    between = drawing;
    drawing_new_points_follow(between, frame);
  }
  for (const int c : curves) {
    Curve &curve = drawing.curves[size_t(c)];
    const bool apart = std::all_of(curve.points.begin(), curve.points.end(), put_in);
    std::vector<const FillLoop *> around;
    if (apart) {
      std::vector<float2> places;
      for (int i = 0; i < curve.segment_count(); i++) {
        float2 ctrl[4];
        curve_segment_bezier(drawing, curve, i, ctrl);
        places.push_back(ctrl[0]);
        places.push_back(bezier_eval(ctrl, 0.5f));
      }
      around = part(places, nullptr);
    }
    /* The outlines what is off them all at a point is joined to, followed from there either way: an arm goes on from the fill it
     * grew out of, not from another its end comes near. Empty for one on an outline. */
    const auto joined_to = [&](size_t i) {
      std::set<const FillLoop *> on;
      const auto look = [&](size_t k) {
        const float2 at = drawing.points[size_t(curve.points[k].point)].pos;
        for (const std::vector<FillLoop> &loops : fills) {
          for (const FillLoop &loop : loops) {
            if (loop.depth % 2 == 0 && loop_distance(loop, at) <= pixel) {
              on.insert(&loop);
            }
          }
        }
        return !on.empty();
      };
      if (look(i)) {
        return std::set<const FillLoop *>();
      }
      std::set<const FillLoop *> joined;
      const size_t many = curve.points.size();
      for (const size_t step : {size_t(1), many - 1}) {
        on.clear();
        for (size_t k = (i + step) % many; k != i && !look(k); k = (k + step) % many) {
        }
        joined.insert(on.begin(), on.end());
      }
      return joined;
    };
    /* Where the outline, followed from a point either way, comes back to `outer`'s. */
    std::map<std::pair<const FillLoop *, std::pair<size_t, size_t>>, std::vector<char>> grown;
    const size_t count = curve.points.size();
    const auto covered_from = [&](const FillLoop &outer, size_t i) -> const std::vector<char> & {
      const auto met = [&](size_t step) {
        size_t k = i;
        do {
          k = (k + step) % count;
        } while (k != i && put_in(curve.points[k]) &&
                 loop_distance(outer, drawing.points[size_t(curve.points[k].point)].pos) > pixel);
        return k;
      };
      const size_t after = met(1), before = met(count - 1);
      if (apart || !curve.closed || after == i || before == i) {
        return outer.covered;
      }
      const auto [it, first] = grown.try_emplace({&outer, {before, after}});
      if (first) {
        it->second = loop_covered_at(outer, {drawing.points[size_t(curve.points[before].point)].pos,
                                             drawing.points[size_t(curve.points[after].point)].pos});
      }
      return it->second;
    };
    for (size_t at = 0; at < count; at++) {
      CurvePoint &cp = curve.points[at];
      if (!put_in(cp)) {
        continue;
      }
      MeshPoint &p = drawing.points[size_t(cp.point)];
      if (!apart) {
        const std::set<const FillLoop *> joined = fills.size() > 1 && curve.closed ? joined_to(at) : std::set<const FillLoop *>();
        /* (As near as the place on it this would go on from.) */
        const auto off = [&](const FillLoop &loop) {
          if (!joined.count(&loop)) {
            return FLT_MAX;
          }
          float t = 0.0f;
          const size_t from = loop_grown_from(loop, covered_from(loop, at), p.pos, &t);
          const float2 a = loop.samples[from], b = loop.samples[(from + 1) % loop.samples.size()];
          return distance(p.pos, a + (b - a) * t);
        };
        around = part({p.pos}, joined.empty() ? std::function<float(const FillLoop &)>() : off);
      }
      if (around.empty()) {
        continue;
      }
      if (widths && !p.radius_keys.has_last) {
        if (apart) {
          outline_widths_take(p, before, before.shapes[size_t(shapes.front())], pixel, frame);
        }
        else if (between.points[size_t(cp.point)].radius_keys.has_last) {
          p.radius_keys = between.points[size_t(cp.point)].radius_keys;
        }
      }
      const std::vector<char> &covered = covered_from(*around.front(), at);
      const std::vector<MotionShare> of = fill_shares(around, covered, p.pos, before);
      /* One put on the outline goes with that already. Its handles go by where the fill round it takes the place, all the same:
       * they don't make up for how far the outline is bent from there. */
      MeshPoint by_fill;
      by_fill.pos = p.pos;
      const bool on_outline = p.pos_keys.has_last || p.pos_keys.animated();
      if (on_outline) {
        point_follow_shares(by_fill, before, of, frame);
      }
      point_follow_shares(p, before, of, frame);
      for (const bool in : {true, false}) {
        if (cp.handles_set && !(in ? cp.handle_in_keys : cp.handle_out_keys).has_last) {
          const float2 end = p.pos + (in ? cp.handle_in : cp.handle_out);
          handle_follow_shares(cp, in, on_outline ? by_fill : p, before, fill_shares(around, covered, end, before), frame);
        }
      }
    }
  }
}

/* Whether a point's two handles turn alike from key to key, so in line on the setup frame they are on every other. */
static bool handles_turn_alike(const std::vector<Key<float2>> &in, const std::vector<Key<float2>> &out)
{
  const auto still = [](const std::vector<Key<float2>> &keys) {
    return std::all_of(keys.begin(), keys.end(), [](const Key<float2> &k) { return std::fabs(k.value.x) < 1e-4f; });
  };
  if (still(in) && still(out)) {
    return true;
  }
  return in.size() == out.size() && std::equal(in.begin(), in.end(), out.begin(), [](const auto &a, const auto &b) {
           return a.frame == b.frame && std::fabs(std::remainder(a.value.x - b.value.x, 2.0f * PI)) < 1e-3f &&
                  key_settings(a) == key_settings(b);
         });
}

static bool handles_keyed_in_line(const CurvePoint &cp)
{
  const Channel<float2> &in = cp.handle_in_keys, &out = cp.handle_out_keys;
  std::set<std::string> names;
  for (const Channel<float2> *ch : {&in, &out}) {
    for (const auto &[name, keys] : ch->actions) {
      names.insert(name);
    }
  }
  static const std::vector<Key<float2>> none;
  const auto of = [](const Channel<float2> &ch, const std::string &name) -> const std::vector<Key<float2>> & {
    const auto it = ch.actions.find(name);
    return it != ch.actions.end() ? it->second : none;
  };
  return handles_turn_alike(in.keys, out.keys) && std::all_of(names.begin(), names.end(), [&](const std::string &name) {
           return handles_turn_alike(of(in, name), of(out, name));
         });
}

/* The points shape `s`'s outline has that `was` hadn't are Align only where their handles lie in line on every frame: each
 * goes on with the fill by where it lies, and where that is bent out of shape on another frame the two aren't in line there
 * (held in line, they would move the outline). */
static void fill_points_align_check(VectorDrawing &drawing, int s, const VectorDrawing &was)
{
  std::set<uint64_t> there;
  for (const MeshPoint &p : was.points) {
    there.insert(p.id);
  }
  for (const ShapeEdge &e : drawing.shapes[size_t(s)].edges) {
    Curve &curve = drawing.curves[size_t(e.curve)];
    CurvePoint &cp = curve.points[size_t(e.segment)];
    if (!cp.aligned || !cp.handles_set || there.count(drawing.points[size_t(cp.point)].id) != 0) {
      continue;
    }
    const float a = length(cp.handle_in), b = length(cp.handle_out);
    const bool in_line = a > 1e-9f && b > 1e-9f && dot(cp.handle_in / a, cp.handle_out / b) < -0.9999f;
    const bool keyed = cp.handle_in_keys.animated() || cp.handle_out_keys.animated() || !cp.handle_in_keys.actions.empty() ||
                       !cp.handle_out_keys.actions.empty();
    if (!in_line || (keyed && !handles_keyed_in_line(cp))) {
      cp.aligned = false;
    }
  }
}

/* Works `area` into shape `s` as a sub shape of it doing `op`, applied: its points stay where its outline doesn't
 * change, new ones going in where it does. False when that can't be done (it doesn't go round, or nothing is left:
 * `r_empty`), the drawing left as it was. `with`: how many sub shapes under it already are applied too. What goes in moves on
 * with it (drawing_fill_points_follow, on `frame`). */
static bool shape_work_in(VectorDrawing &drawing, int s, const std::vector<FillPiece> &area, ShapeOp op, float pixel,
                          float tolerance, bool *r_empty, int with = 0, int frame = 0, uint64_t own_from = UINT64_MAX)
{
  *r_empty = false;
  if (!shape_closed_all(drawing, drawing.shapes[size_t(s)])) {
    return false;
  }
  const VectorDrawing was = drawing;
  Shape like;
  like.name = "Fill";
  std::vector<Shape> made = pieces_to_shapes(drawing, area, like, pixel, tolerance);
  if (made.empty()) {
    drawing = was;
    return false;
  }
  /* Its lowest sub shapes, so they act first and only they are applied. */
  for (Shape &m : made) {
    m.parent = drawing.shapes[size_t(s)].id;
    m.op = op;
    /* What it puts in the outline is Align where it is smooth (fill_points_align_check after); the outline's own points keep
     * theirs. */
    for (const ShapeEdge &e : m.edges) {
      drawing.curves[size_t(e.curve)].points[size_t(e.segment)].curvature = CURVATURE_SMOOTH;
    }
  }
  const int n = int(made.size()) + with;
  drawing.shapes.insert(drawing.shapes.begin() + s + 1, made.begin(), made.end());
  drawing_ensure_ids(drawing);
  bool empty = false;
  shape_tree_solve(drawing, s, s + n, &empty);
  if (empty || !drawing_shape_apply(drawing, s + n, false)) {
    drawing = was;
    *r_empty = empty;
    return false;
  }
  std::vector<int> fills;
  for (int k = s; k <= s + with; k++) {
    fills.push_back(k);
  }
  drawing_fill_points_follow(drawing, s, was, fills, pixel, frame, own_from);
  fill_points_align_check(drawing, s, was);
  return true;
}

/* A box round something; empty until something is put in it. */
struct Box {
  float2 lo = {FLT_MAX, FLT_MAX}, hi = {-FLT_MAX, -FLT_MAX};
  void add(float2 p)
  {
    lo = {std::min(lo.x, p.x), std::min(lo.y, p.y)};
    hi = {std::max(hi.x, p.x), std::max(hi.y, p.y)};
  }
  bool meets(const Box &o) const { return lo.x <= o.hi.x && o.lo.x <= hi.x && lo.y <= o.hi.y && o.lo.y <= hi.y; }
};

static Box pieces_box(const std::vector<FillPiece> &pieces)
{
  Box box;
  for (const FillPiece &piece : pieces) {
    for (const std::vector<float2> &ring : piece.rings) {
      for (const float2 p : ring) {
        box.add(p);
      }
    }
  }
  return box;
}

/* Round a shape's curves (their control points hold them) and half its line's width. */
static Box shape_box(const VectorDrawing &drawing, const Shape &shape)
{
  Box box;
  float widest = 0.0f;
  for (const ShapeEdge &e : shape.edges) {
    float2 ctrl[4];
    curve_segment_bezier(drawing, drawing.curves[size_t(e.curve)], e.segment, ctrl);
    for (const float2 p : ctrl) {
      box.add(p);
    }
    int from = -1, to = -1;
    curve_segment_points(drawing.curves[size_t(e.curve)], e.segment, &from, &to);
    widest = std::max({widest, drawing.points[size_t(from)].radius, drawing.points[size_t(to)].radius});
  }
  if (shape.has_outline && !shape.edges.empty()) {
    const float half = shape.style.line_width * 0.5f * widest;
    box.lo = box.lo - float2(half, half);
    box.hi = box.hi + float2(half, half);
  }
  return box;
}

/* What a shape's line covers, as plain as it is wide. */
static std::vector<FillPiece> line_area(const VectorDrawing &drawing, const Shape &shape, float pixel)
{
  std::vector<FillPiece> out;
  for (const Shape &run : shape_runs(drawing, shape)) {
    std::vector<float2> outline;
    std::vector<float> radii;
    bool closed = false;
    shape_outline(drawing, run, 12, outline, &radii, &closed);
    if (closed && !outline.empty()) {
      outline.push_back(outline.front());
      radii.push_back(radii.front());
    }
    for (float &r : radii) {
      r *= shape.style.line_width * 0.5f;
    }
    for (FillPiece &piece : fill_sweep(outline, radii, pixel * 0.1f)) {
      out.push_back(std::move(piece));
    }
  }
  return out;
}

/* The same colour, opacity included (to less than what a file or a picker's sums round away). */
static bool same_color(const Color &a, const Color &b)
{
  const auto near = [](float x, float y) { return std::abs(x - y) < 1.0f / 4096.0f; };
  return near(a.r, b.r) && near(a.g, b.g) && near(a.b, b.b) && near(a.a, b.a);
}

/* Which shapes the paint joins: the one that takes it in (`into`, -1: none, a new shape), and the others going into that
 * one with it. */
struct PaintJoin {
  int into = -1;
  std::vector<int> others;
};

static PaintJoin paint_join(const VectorDrawing &drawing, const std::vector<FillPiece> &area, const Color &color,
                            float pixel, float2 start, int join_from, const std::vector<int> &images, bool image,
                            const FillJoin *as)
{
  PaintJoin join;
  const int n = int(drawing.shapes.size());
  /* As it shows: a shape with sub shapes covers what they leave of it. */
  VectorDrawing solved;
  const VectorDrawing *shown = &drawing;
  if (std::any_of(drawing.shapes.begin(), drawing.shapes.end(), [](const Shape &s) { return s.parent != 0; })) {
    solved = drawing;
    drawing_shape_tree_apply(solved);
    shown = &solved;
  }
  const auto draws = [&](int s) {
    const Shape &shape = shown->shapes[size_t(s)];
    return drawing.shapes[size_t(s)].parent == 0 && drawing.shapes[size_t(s)].shown && !shape.hidden &&
           !shape.edges.empty();
  };
  const auto same_paint = [&](int s) {
    const Shape &shape = drawing.shapes[size_t(s)];
    return shape.has_fill && shape.material == 0 && same_color(shape.style.fill, color);
  };
  /* Whether what shape `s` shows lies over `pieces`: its fill, and with `lines` its line. */
  const auto over = [&](int s, const std::vector<FillPiece> &pieces, const Box &box, bool lines) {
    const Shape &shape = shown->shapes[size_t(s)];
    if (!shape_box(*shown, shape).meets(box)) {
      return false;
    }
    return (shape.has_fill && fill_overlap(shape_area(*shown, shape, pixel), pieces)) ||
           (lines && shape.has_outline && fill_overlap(line_area(*shown, shape, pixel), pieces));
  };
  /* Whether a sub shape of `s` that takes away or cuts down lies over `pieces`, which would lose some of what goes in. */
  const auto cut_by_sub = [&](int s, const std::vector<FillPiece> &pieces, const Box &box) {
    for (const Shape &sub : drawing.shapes) {
      if (sub.parent == drawing.shapes[size_t(s)].id && sub.shown &&
          (sub.op == ShapeOp::Intersect ||
           (sub.op != ShapeOp::Union && shape_box(drawing, sub).meets(box) &&
            fill_overlap(shape_area(drawing, sub, pixel), pieces))))
      {
        return true;
      }
    }
    return false;
  };

  /* From the top down: once a fill of another look lies over the paint, what is under that one would show the paint
   * hidden. (A line on its own hides nothing to speak of: paint goes on under line art.) */
  const Box box = pieces_box(area);
  std::vector<int> touched;
  for (int s = n - 1; s >= 0; s--) {
    if (!draws(s) || !shown->shapes[size_t(s)].has_fill || !over(s, area, box, false)) {
      continue;
    }
    if (!same_paint(s)) {
      break;
    }
    if (s >= join_from && shape_closed_all(drawing, drawing.shapes[size_t(s)]) && !cut_by_sub(s, area, box)) {
      touched.push_back(s);
    }
  }
  if (touched.empty() && !as) {
    return join;
  }
  join.into = touched.empty() ? -1 : touched.back();
  for (const int s : touched) {
    if (shape_fill_contains(*shown, shown->shapes[size_t(s)], start)) {
      join.into = s;
      break;
    }
  }
  const auto joins_too = [&](int b) {
    return size_t(b) < images.size() && images[size_t(b)] >= 0 && same_paint(b) &&
           std::find(touched.begin(), touched.end(), images[size_t(b)]) != touched.end();
  };
  /* Each other one goes to that one's place, unless that would show: something of another look between the two over it
   * (or its line), or sub shapes of its own, which would act on the whole. */
  const auto fits_into = [&](int s, int into) {
    if (std::any_of(drawing.shapes.begin(), drawing.shapes.end(),
                    [&](const Shape &x) { return x.parent == drawing.shapes[size_t(s)].id; }))
    {
      return false;
    }
    const std::vector<FillPiece> own = shape_area(drawing, drawing.shapes[size_t(s)], pixel);
    const Box own_box = pieces_box(own);
    bool fits = !cut_by_sub(into, own, own_box);
    for (int b = std::min(s, into) + 1; fits && b < std::max(s, into); b++) {
      if (!draws(b) || std::find(touched.begin(), touched.end(), b) != touched.end() || joins_too(b)) {
        continue;
      }
      const bool same = same_paint(b) && color.a >= 1.0f && !shown->shapes[size_t(b)].has_outline;
      fits = same || !over(b, own, own_box, true);
    }
    return fits;
  };
  const auto fit_into = [&](int into) {
    std::vector<int> others;
    for (const int s : touched) {
      if (s != into && fits_into(s, into)) {
        others.push_back(s);
      }
    }
    std::sort(others.begin(), others.end());
    return others;
  };
  /* A mirrored stroke's other side joins the images of what the first side joined, whatever fits here by itself: the drawing
   * has the first side's paint in it by now, and the two sides would not be alike. */
  if (as) {
    const auto place = [&](uint64_t id) {
      for (int s = 0; s < n; s++) {
        if (id != 0 && drawing.shapes[size_t(s)].id == id) {
          return s;
        }
      }
      return -1;
    };
    join.into = place(as->into);
    for (const uint64_t id : as->others) {
      if (const int s = place(id); s >= 0 && s != join.into) {
        join.others.push_back(s);
      }
    }
    /* The first side's paint too, where the two meet: in this side's place, or this side's in its. */
    for (const uint64_t id : as->near) {
      const int s = place(id);
      if (s < 0 || s == join.into || std::find(touched.begin(), touched.end(), s) == touched.end()) {
        continue;
      }
      if (join.into < 0) {
        join.into = s;
      }
      else if (fits_into(s, join.into)) {
        join.others.push_back(s);
      }
      else if (fits_into(join.into, s)) {
        join.others.push_back(std::exchange(join.into, s));
      }
    }
    std::sort(join.others.begin(), join.others.end());
    return join;
  }
  join.others = fit_into(join.into);
  /* A mirrored stroke's other side: what the first side made one lies across both now, its paint too, and may not fit where
   * this side's shape is; this side's goes to its place then, so the two sides join the same fills. */
  for (size_t i = 0; image && i < touched.size() && join.others.size() + 1 < touched.size(); i++) {
    if (std::vector<int> others = fit_into(touched[i]); others.size() > join.others.size()) {
      join = {touched[i], std::move(others)};
    }
  }
  return join;
}

/* Puts shapes `others` into shape `into` as sub shapes of it, its lowest, for shape_work_in's Union to apply with the
 * paint. Returns where `into` is then. */
static int shapes_under(VectorDrawing &drawing, int into, const std::vector<int> &others)
{
  std::vector<Shape> moved;
  for (const int s : others) {
    moved.push_back(drawing.shapes[size_t(s)]);
    moved.back().parent = drawing.shapes[size_t(into)].id;
    moved.back().op = ShapeOp::Union;
    moved.back().smoothing = 0.0f;
    moved.back().smoothing_keys = {};
    moved.back().use_parent_line = true;
  }
  for (auto s = others.rbegin(); s != others.rend(); ++s) {
    drawing.shapes.erase(drawing.shapes.begin() + *s);
    into -= *s < into ? 1 : 0;
  }
  drawing.shapes.insert(drawing.shapes.begin() + into + 1, moved.begin(), moved.end());
  return into;
}

void drawing_fill_paint(VectorDrawing &drawing, const std::vector<FillPiece> &area, const Style &style, float pixel,
                        float tolerance, float2 start, int join_from, uint64_t own_from, const std::vector<int> &images,
                        const FillJoin *as, FillJoin *r_join)
{
  drawing_ensure_ids(drawing);
  const PaintJoin join =
      paint_join(drawing, area, style.fill, pixel, start, join_from, images, own_from != UINT64_MAX, as);
  FillJoin done;
  if (join.into >= 0) {
    bool empty = false;
    done.into = drawing.shapes[size_t(join.into)].id;
    for (const int s : join.others) {
      done.others.push_back(drawing.shapes[size_t(s)].id);
    }
    if (!join.others.empty()) {
      const VectorDrawing was = drawing;
      const int into = shapes_under(drawing, join.into, join.others);
      if (shape_work_in(drawing, into, area, ShapeOp::Union, pixel, tolerance, &empty, int(join.others.size()), 0, own_from)) {
        if (r_join) {
          *r_join = done;
        }
        return;
      }
      drawing = was;
      done.others.clear();
    }
    if (shape_work_in(drawing, join.into, area, ShapeOp::Union, pixel, tolerance, &empty, 0, 0, own_from)) {
      if (r_join) {
        *r_join = done;
      }
      return;
    }
  }
  /* Nothing of its colour there: a new shape on top. */
  Shape like;
  like.style = style;
  like.name = "Fill " + std::to_string(drawing.shapes.size() + 1);
  std::vector<Shape> made = pieces_to_shapes(drawing, area, like, pixel, tolerance);
  drawing.shapes.insert(drawing.shapes.end(), made.begin(), made.end());
  drawing_ensure_ids(drawing);
  if (r_join) {
    *r_join = {};
    for (size_t s = drawing.shapes.size() - made.size(); s < drawing.shapes.size(); s++) {
      r_join->near.push_back(drawing.shapes[s].id);
    }
  }
}

/* Takes shape `id` out with the sub shapes under it, and the curves only they had. */
static void shape_remove(VectorDrawing &drawing, uint64_t id)
{
  std::vector<uint64_t> gone = {id};
  std::vector<Shape> was;
  for (size_t i = 0; i < gone.size(); i++) {
    for (const Shape &shape : drawing.shapes) {
      if (shape.id == gone[i]) {
        was.push_back(shape);
      }
      else if (shape.parent == gone[i]) {
        gone.push_back(shape.id);
      }
    }
  }
  std::erase_if(drawing.shapes,
                [&](const Shape &shape) { return std::find(gone.begin(), gone.end(), shape.id) != gone.end(); });
  remove_curves_left(drawing, was);
}

/* Cuts `area` out of shape `id`'s fill; all of it cut, the shape goes. The sub shapes that add fill to it are cut as well,
 * each on its own (the cut goes in under them, so they would lay theirs back over it, and one that leaves out what both
 * cover would fill what was erased). False: nothing was cut. */
static bool shape_erase(VectorDrawing &drawing, uint64_t id, const std::vector<FillPiece> &area, float pixel,
                        float tolerance, int frame)
{
  const auto place = [&]() {
    const auto it = std::find_if(drawing.shapes.begin(), drawing.shapes.end(), [&](const Shape &x) { return x.id == id; });
    return it == drawing.shapes.end() ? -1 : int(it - drawing.shapes.begin());
  };
  bool cut = false;
  std::vector<uint64_t> adding;
  for (const Shape &shape : drawing.shapes) {
    if (shape.parent == id && shape.shown && (shape.op == ShapeOp::Union || shape.op == ShapeOp::Exclude)) {
      adding.push_back(shape.id);
    }
  }
  for (const uint64_t sub : adding) {
    cut |= shape_erase(drawing, sub, area, pixel, tolerance, frame);
  }
  const int s = place();
  if (s < 0 || !fill_overlap(shape_area(drawing, drawing.shapes[size_t(s)], pixel), area)) {
    return cut;
  }
  bool empty = false;
  if (shape_work_in(drawing, s, area, ShapeOp::Subtract, pixel, tolerance, &empty, 0, frame)) {
    return true;
  }
  if (!empty) {
    return cut;
  }
  /* All its own is erased: the lowest sub shape that adds to it is what it is from now on, and those that cut it before that
   * one go (on their own they would be fills). With none that adds, all of it goes. */
  std::vector<uint64_t> cutting;
  int next = -1;
  for (int i = 0; i < int(drawing.shapes.size()) && next < 0; i++) {
    const Shape &sub = drawing.shapes[size_t(i)];
    if (sub.parent == id && sub.shown) {
      if (sub.op == ShapeOp::Union || sub.op == ShapeOp::Exclude) {
        next = i;
      }
      else {
        cutting.push_back(sub.id);
      }
    }
  }
  if (next < 0) {
    shape_remove(drawing, id);
  }
  else {
    const Shape was = drawing.shapes[size_t(s)], stands = drawing.shapes[size_t(next)];
    Shape &now = drawing.shapes[size_t(s)];
    now.edges = stands.edges;
    now.fill_rule = stands.fill_rule;
    if (!stands.use_parent_line) {
      /* A line of its own goes on being its; the others that drew theirs with the parent's keep that one. (A sub
       * shape's fill is never used, so those can take the parent's whole look.) */
      const Shape *drawn = &was; /* The one whose line it showed: its own, or the nearest above it that has one. */
      for (size_t up = 0; up < drawing.shapes.size() && drawn->parent != 0 && drawn->use_parent_line; up++) {
        const auto above = std::find_if(drawing.shapes.begin(), drawing.shapes.end(),
                                        [&](const Shape &shape) { return shape.id == drawn->parent; });
        if (above == drawing.shapes.end()) {
          break;
        }
        drawn = &*above;
      }
      const Shape line = *drawn;
      for (Shape &sub : drawing.shapes) {
        if (sub.parent == id && sub.id != stands.id && sub.use_parent_line) {
          sub.style = line.style;
          shape_color_keys_copy(sub, line);
          sub.material = line.material;
          sub.has_outline = line.has_outline;
          sub.seed = line.seed;
          sub.use_parent_line = false;
        }
      }
      /* (The parent's fill with the sub shape's line is no material's look.) */
      now.style = stands.style;
      now.style.fill = was.style.fill;
      now.line_color_keys = stands.line_color_keys;
      now.fill_color_keys = was.fill_color_keys;
      now.material = 0;
      now.has_outline = stands.has_outline;
      now.seed = stands.seed;
      if (now.parent != 0) {
        now.use_parent_line = false;
      }
    }
    for (Shape &sub : drawing.shapes) {
      if (sub.parent == stands.id) {
        sub.parent = id;
      }
    }
    drawing.joined.made.push_back({stands.id, id, false, !stands.use_parent_line});
    drawing.shapes.erase(drawing.shapes.begin() + next);
    /* (Before the others go: that moves the curves' places.) */
    remove_curves_left(drawing, {was});
    for (const uint64_t sub : cutting) {
      shape_remove(drawing, sub);
    }
  }
  drawing_shape_tree_mend(drawing);
  return true;
}

bool drawing_fill_erase(VectorDrawing &drawing, const std::vector<FillPiece> &area, float pixel, float tolerance,
                        bool selected_only, int frame)
{
  /* Every shown filled shape the area touches, wherever the stroke started, its sub shapes with it. Top first, so a shape cut away or worked on leaves the places of those below. */
  drawing_ensure_ids(drawing);
  const std::vector<bool> selected = drawing_selected_shapes(drawing);
  std::vector<uint64_t> touched;
  for (int s = int(drawing.shapes.size()) - 1; s >= 0; s--) {
    const Shape &shape = drawing.shapes[size_t(s)];
    if (shape.parent != 0 || shape.hidden || !shape.shown || !shape.has_fill || shape.edges.empty() ||
        (selected_only && !selected[size_t(s)]))
    {
      continue;
    }
    touched.push_back(shape.id);
  }
  bool cut = false;
  for (const uint64_t s : touched) {
    cut |= shape_erase(drawing, s, area, pixel, tolerance, frame);
  }
  return cut;
}

}  // namespace oanim
