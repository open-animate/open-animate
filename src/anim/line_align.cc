#include "anim/line_align.hh"

#include <algorithm>
#include <array>
#include <cfloat>
#include <cmath>
#include <iterator>

#include "core/parallel.hh"
#include "data/document.hh"
#include "data/fill_area.hh"

namespace oanim {

namespace {

/* How many times a segment's part may be halved to fit its moved line (so at most 64 parts, the finest only by a kink
 * in its width, such as where a sharp corner's narrowing ends), and how far a miter may reach (in half widths) before
 * the outside of a corner is cut off flat: a corner sharper than that on the inside is a sharp one, where the line
 * narrows into it (a line's round join can't reach into a long miter, so the tip would show bare). */
constexpr int HALVINGS_MOST = 6;
constexpr float MITER_LIMIT = 4.0f;
/* The share of a bend's radius the move may take where it curls toward the moved side. */
constexpr float BEND_SHARE = 0.9f;
/* How far along a bend a corner's trim is shared out (times its length). */
constexpr float TRIM_REACH = 4.0f;
/* A line as wide as the room it has, its whole width wherever that fits, met by a smooth minimum this share
 * of its half width wide, so it eases off its width a little before the room runs out rather than turning a corner in
 * its width there. And how near the room's circle must come to the wireframe to be taken as touching it (a share of its
 * radius), and the most rounds it is shrunk in. */
constexpr float ROOM_KNEE = 0.2f;
constexpr float ROOM_EXACT = 1e-4f;
constexpr int ROOM_ROUNDS = 40;
/* Auto Scale: a corner turning toward the moved side tapers the line into its tip when it is sharp (the sine of half
 * its angle up to ROOM_SHARP, 60 degrees), and keeps the line whole round it as a miter when it is blunt (from
 * ROOM_BLUNT, 90 degrees, so a box keeps its corners), blending between, and only where the miter's own place has the
 * room for the line's whole width (not in a bar thinner than the line, say). A miter's room is read without the other
 * side near the corner (the miter's trims keep the line off it), within ROOM_NEAR of the line's widest half width. */
constexpr float ROOM_SHARP = 0.5f;
constexpr float ROOM_BLUNT = 0.70710678f;
constexpr float ROOM_NEAR = 3.0f;
/* How far (a share of its whole half width) a line's edge may come past the wireframe and still fit: the wireframe is
 * read as lines through it, and a joint between two widths tilts the line a little off its own side. And the share of
 * the room a line that doesn't fit is given. */
constexpr float FIT_SLACK = 0.05f;
constexpr float FIT_SHARE = 0.98f;
/* The steps each of a run's segments is cut into to find the room (each step's nearest place then found on the segment
 * itself, so the room isn't the chords'). */
constexpr int ROOM_STEPS = 24;
constexpr int SCALE_SAMPLES = 33;
/* Samples a piece is fitted to, and the fitted piece is read at to measure how far it strays. */
constexpr int FIT_SAMPLES = 8;
constexpr int CHECK_STEPS = 24;

bool shape_aligned(const Shape &shape)
{
  /* With its outline off (or drawn by another layer's Boolean) there is no line to make room for. A sub shape with a
   * line of its own (Use Parent Line off) is placed as its root is (anim/shape_tree.cc). */
  return shape.line_align != LineAlign::Middle && shape.has_outline && !shape.merged_line &&
         (shape.parent == 0 || shape.merge_made) &&
         shape.shown && !shape.hidden && shape.style.line_width > 0.0f && shape.line_edges.empty() && !shape.edges.empty();
}

float2 lerp2(float2 a, float2 b, float t)
{
  return a + (b - a) * t;
}

float2 bezier_derivative(const float2 c[4], float t)
{
  const float u = 1.0f - t;
  return (c[1] - c[0]) * (3.0f * u * u) + (c[2] - c[1]) * (6.0f * u * t) + (c[3] - c[2]) * (3.0f * t * t);
}

float2 bezier_second(const float2 c[4], float t)
{
  return (c[2] - c[1] * 2.0f + c[0]) * (6.0f * (1.0f - t)) + (c[3] - c[2] * 2.0f + c[1]) * (6.0f * t);
}

/* The way a segment runs at `t`, even where a handle has no length (the next control point along, then the chord). */
float2 bezier_tangent(const float2 c[4], float t)
{
  float2 d = bezier_derivative(c, t);
  if (length(d) > 1e-9f * (1.0f + distance(c[0], c[3]))) {
    return normalize(d);
  }
  if (t < 0.5f) {
    d = length(c[2] - c[0]) > 1e-12f ? c[2] - c[0] : c[3] - c[0];
  }
  else {
    d = length(c[3] - c[1]) > 1e-12f ? c[3] - c[1] : c[3] - c[0];
  }
  return normalize(d);
}

/* One segment of a closed run as the run goes round, with its widths that way. */
struct Piece {
  float2 c[4];
  SegmentWidths widths;
  int from = 0, to = 0;
  bool hidden = false;
  /* Another look's line goes on where it starts (CurvePoint::line_joined). */
  bool joined = false;
  /* Length share at evenly spaced t, for the width at a place; and the share of its width the line keeps there, where it
   * can't fit (1: all of it). */
  std::array<float, SCALE_SAMPLES> share{};
  std::array<float, SCALE_SAMPLES> scale{};
  float length = 0.0f;
  float half_width = 0.0f;
  /* +1: moved to the run's left; -1: to its right. */
  float side = 1.0f;
  /* Where it begins and ends once moved (its joints with the pieces either side, run_joints), and how far those are
   * from its own ends moved straight out, along the piece there and to its left: a miter trims or lengthens it there. */
  float2 start, end, fix0, fix1;
  /* Its handles lie along its chord (a straight segment), and how far along it each reaches. */
  bool straight = false;
  float reach1 = 0.0f, reach2 = 1.0f;

  void setup()
  {
    float total = 0.0f;
    float2 last = c[0];
    share[0] = 0.0f;
    for (int i = 1; i < int(share.size()); i++) {
      const float2 p = bezier_eval(c, float(i) / float(share.size() - 1));
      total += distance(last, p);
      share[size_t(i)] = total;
      last = p;
    }
    for (float &s : share) {
      s = total > 1e-12f ? s / total : 0.0f;
    }
    length = total;
    scale.fill(1.0f);
    if (total <= 1e-12f) {
      for (int i = 0; i < int(share.size()); i++) {
        share[size_t(i)] = float(i) / float(share.size() - 1);
      }
    }
    const float2 chord = c[3] - c[0];
    const float l2 = dot(chord, chord);
    if (l2 > 1e-18f) {
      const float l = std::sqrt(l2);
      reach1 = dot(c[1] - c[0], chord) / l2;
      reach2 = dot(c[2] - c[0], chord) / l2;
      straight = std::abs(cross(c[1] - c[0], chord)) / l < 1e-5f * l &&
                 std::abs(cross(c[2] - c[0], chord)) / l < 1e-5f * l && reach1 >= 0.0f && reach1 <= 1.0f &&
                 reach2 >= 0.0f && reach2 <= 1.0f;
    }
  }
  float share_at(float t) const
  {
    const float f = std::clamp(t, 0.0f, 1.0f) * float(share.size() - 1);
    const int i = std::min(int(f), int(share.size()) - 2);
    return share[size_t(i)] + (share[size_t(i) + 1] - share[size_t(i)]) * (f - float(i));
  }
  /* The place at a share of the length (share_at's inverse, held to the ends). */
  float t_at(float s) const
  {
    const float at = std::clamp(s, 0.0f, 1.0f);
    for (size_t i = 1; i < share.size(); i++) {
      if (share[i] >= at) {
        const float step = share[i] - share[i - 1];
        return (float(i - 1) + (step > 0.0f ? (at - share[i - 1]) / step : 0.0f)) / float(share.size() - 1);
      }
    }
    return 1.0f;
  }
  float scale_at(float t) const
  {
    const float f = std::clamp(t, 0.0f, 1.0f) * float(SCALE_SAMPLES - 1);
    const int i = std::min(int(f), SCALE_SAMPLES - 2);
    return scale[size_t(i)] + (scale[size_t(i) + 1] - scale[size_t(i)]) * (f - float(i));
  }
  /* Half the line's width at `t` as drawn. */
  float half_at(float t) const
  {
    return half_width * widths.at(share_at(t));
  }
  /* The share of the width a bend that curls toward the moved side leaves the line at `t`: the move (half the width)
   * held to most of the bend's radius. */
  float bend_scale(float t) const
  {
    const float d = half_at(t);
    const float2 d1 = bezier_derivative(c, t);
    const float speed = oanim::length(d1);
    if (speed > 1e-9f && d > 0.0f) {
      /* Signed curvature, positive turning left: its centre is on the moved side when it has the side's sign. */
      const float k = cross(d1, bezier_second(c, t)) / (speed * speed * speed);
      if (k * side > 0.0f) {
        return std::min(1.0f, BEND_SHARE / (std::abs(k) * d));
      }
    }
    return 1.0f;
  }
  /* How far the line moves at `t`: half its width there, as narrowed where it can't fit. */
  float move_at(float t) const
  {
    return half_at(t) * scale_at(t);
  }
  float2 normal_at(float t) const
  {
    return perpendicular(bezier_tangent(c, t)) * side;
  }
  /* The line moved out, without its ends' joints. */
  float2 moved_out(float t) const
  {
    return bezier_eval(c, t) + normal_at(t) * move_at(t);
  }
  /* The line moved, its ends brought onto their joints: each end's trim shared out along it by length, so a straight
   * piece stays straight (its trims run along it) and the line runs on evenly from the joint. The trims follow the
   * piece's bend (kept one way, a corner's pushed the line back over the wireframe, and it was narrowed to nothing to
   * fit). */
  float2 moved_at(float t) const
  {
    const float w = share_at(t);
    const float move = side * move_at(t);
    float2 fix = fix0 * (1.0f - w) + fix1 * w;
    if (!straight) {
      /* On a bend each trim eases out over a few times its own length, leaving the rest where it was moved. */
      const auto eased = [&](float from_end, float2 trim) {
        const float over = std::min(length, TRIM_REACH * oanim::length(trim));
        const float left = over > 0.0f ? std::max(1.0f - from_end * length / over, 0.0f) : 0.0f;
        return trim * (left * left);
      };
      fix = eased(w, fix0) + eased(1.0f - w, fix1);
    }
    const float2 way = bezier_tangent(c, t);
    const float2 d1 = bezier_derivative(c, t);
    const float speed = oanim::length(d1), slide = std::abs(fix.x);
    if (!straight && speed > 1e-9f && slide > 0.0f) {
      /* Slid along the moved line, not its tangent: it bends off that as far as it slides on the piece, and goes
       * straight on past its ends (so the joints stay where they are). */
      const float k = cross(d1, bezier_second(c, t)) / (speed * speed * speed);
      const float bend = k / std::max(1.0f - k * move, 1.0f - BEND_SHARE);
      const float on = std::min({slide, w * length, (1.0f - w) * length});
      fix.y += std::clamp(on * bend, -1.0f, 1.0f) * (slide - 0.5f * on);
    }
    return bezier_eval(c, t) + way * fix.x + perpendicular(way) * (move + fix.y);
  }
  /* The way the moved line runs at `t`: tilted off the segment's own way where its width changes or a joint's trim
   * spreads along it (read just either side of `t`, within the piece; the segment's own way where it has no length). */
  float2 moved_tangent(float t) const
  {
    constexpr float e = 1.0f / 1024.0f;
    const float2 own = bezier_tangent(c, t);
    const float2 d = moved_at(std::min(t + e, 1.0f)) - moved_at(std::max(t - e, 0.0f));
    const float l = oanim::length(d);
    /* Folded back on itself (a cusp): the segment's way is as good as any. */
    if (l <= 1e-7f * (1.0f + length) || dot(d, own) <= 0.0f) {
      return own;
    }
    return d / l;
  }
};

/* How far the true moved line from `t0` to `t1` of a piece strays from its Bezier `r`: each of its samples (finer than
 * those fitted to) to the Bezier read as a polyline. */
float part_stray(const Piece &p, float t0, float t1, const float2 r[4])
{
  std::array<float2, CHECK_STEPS + 1> fitted;
  for (int i = 0; i <= CHECK_STEPS; i++) {
    fitted[size_t(i)] = bezier_eval(r, float(i) / float(CHECK_STEPS));
  }
  float worst = 0.0f;
  for (int i = 1; i < 2 * FIT_SAMPLES; i++) {
    const float2 s = p.moved_at(t0 + (t1 - t0) * float(i) / float(2 * FIT_SAMPLES));
    float nearest = 1e30f;
    for (int k = 0; k < CHECK_STEPS; k++) {
      nearest = std::min(nearest, distance_to_segment(s, fitted[size_t(k)], fitted[size_t(k) + 1]));
    }
    worst = std::max(worst, nearest);
  }
  return worst;
}

/* The moved line from `t0` to `t1` of a piece with the piece's own handles there, as much longer or shorter as the part
 * is. False where that strays too far for `tolerance`. */
bool part_as_piece(const Piece &p, float t0, float t1, float2 q0, float2 q3, float tolerance, float2 r[4],
                   float *r_stray)
{
  const float own = distance(bezier_eval(p.c, t0), bezier_eval(p.c, t1));
  if (own <= 1e-9f) {
    return false;
  }
  const float as = (t1 - t0) / 3.0f * distance(q0, q3) / own;
  r[0] = q0;
  r[1] = q0 + p.moved_tangent(t0) * (length(bezier_derivative(p.c, t0)) * as);
  r[2] = q3 - p.moved_tangent(t1) * (length(bezier_derivative(p.c, t1)) * as);
  r[3] = q3;
  *r_stray = part_stray(p, t0, t1, r);
  return *r_stray <= 0.5f * tolerance;
}

/* The moved line from `t0` to `t1` of a piece, as one Bezier from `q0` to `q3`; how far it strays from the true moved
 * line in `r_error`. Its handles are the piece's own there, as much longer or shorter as the part is, wherever that
 * stays well within `tolerance`: it then runs along itself as the piece does, on this frame as on the setup frame, and
 * a brushed line's stamps, carried by where along it they were laid, stay evenly spread. (Fitted, the handles of a part
 * nearly straight could be any length, different from one frame to the next, and the stamps bunched up.) */
void fit_part(const Piece &p, float t0, float t1, float2 q0, float2 q3, float tolerance, float2 r[4], float *r_error)
{
  if (p.straight && t0 == 0.0f && t1 == 1.0f) {
    /* A straight segment moved whole stays straight, its handles as far along it as they were. */
    r[0] = q0;
    r[1] = q0 + (q3 - q0) * p.reach1;
    r[2] = q0 + (q3 - q0) * p.reach2;
    r[3] = q3;
    if (r_error) {
      *r_error = part_stray(p, t0, t1, r);
    }
    return;
  }
  const float2 a = p.moved_tangent(t0), b = p.moved_tangent(t1);
  if (float stray = 0.0f; part_as_piece(p, t0, t1, q0, q3, tolerance, r, &stray)) {
    if (r_error) {
      *r_error = stray;
    }
    return;
  }
  /* Its ends among them: the fit places the samples along the curve by their distances from the first to the last. */
  std::vector<float2> samples;
  samples.reserve(FIT_SAMPLES + 1);
  samples.push_back(q0);
  for (int i = 1; i < FIT_SAMPLES; i++) {
    samples.push_back(p.moved_at(t0 + (t1 - t0) * float(i) / float(FIT_SAMPLES)));
  }
  samples.push_back(q3);
  float a1 = 0.0f, a2 = 0.0f;
  bezier_fit_handle_lengths(q0, q3, a, b * -1.0f, samples, &a1, &a2);
  /* Longer than the chord, a handle can send a part that folds back far away: held to it. */
  if (std::max(a1, a2) > distance(q0, q3)) {
    bezier_fit_handle_lengths(q0, q3, a, b * -1.0f, samples, &a1, &a2, true);
  }
  r[0] = q0;
  r[1] = q0 + a * a1;
  r[2] = q3 - b * a2;
  r[3] = q3;
  if (r_error) {
    *r_error = part_stray(p, t0, t1, r);
  }
}

/* Where two moved pieces meet at their shared point: `end` of the one before, `start` of the one after. One place
 * where they turn smoothly or meet at a miter short enough; two (a flat cut) past the limit on a corner's outside. */
struct Joint {
  float2 before, after;
};
/* Where two looks' lines cross, each moved by its own width (line_halves), `da` and `db`: false where they hardly turn
 * or that is too far off to be a corner. */
bool looks_cross(const Piece &prev, const Piece &next, float da, float db, float2 &r_at)
{
  const float2 ta = bezier_tangent(prev.c, 1.0f), tb = bezier_tangent(next.c, 0.0f);
  const float turn = cross(ta, tb) * next.side;
  if (std::abs(turn) <= 1e-3f) {
    return false;
  }
  const float along = (da * dot(ta, tb) - db) / turn;
  if (std::abs(along) > MITER_LIMIT * std::max(da, db)) {
    return false;
  }
  r_at = next.c[0] + perpendicular(ta) * (next.side * da) + ta * along;
  return true;
}
Joint joint_at(const Piece &prev, const Piece &next)
{
  const float2 at = next.c[0];
  const float2 ta = bezier_tangent(prev.c, 1.0f), tb = bezier_tangent(next.c, 0.0f);
  const float2 na = perpendicular(ta) * next.side, nb = perpendicular(tb) * next.side;
  if (prev.half_width != next.half_width) {
    /* Two looks' lines: where they cross, else each straight out, and a step from one to the other. */
    const float da = prev.move_at(1.0f), db = next.move_at(0.0f);
    if (float2 to; looks_cross(prev, next, da, db, to)) {
      return {to, to};
    }
    return {at + na * da, at + nb * db};
  }
  const float d = 0.5f * (prev.move_at(1.0f) + next.move_at(0.0f));
  if (dot(ta, tb) > 0.9994f) {
    const float2 m = normalize(na + nb);
    return {at + m * d, at + m * d};
  }
  const float2 sum = na + nb;
  /* Turned right back on itself: no miter to speak of. */
  if (length(sum) < 1e-4f) {
    return {at + na * d, at + nb * d};
  }
  const float2 m = normalize(sum);
  const float cos_half = std::max(dot(m, na), 1e-4f);
  const float reach = d / cos_half;
  /* The moved side is the corner's inside where the run turns toward it: there the line takes its whole miter, its
   * outer edge running to the corner (the width narrowed first where it can't fit, fit_widths). */
  const bool inside = cross(ta, tb) * next.side > 0.0f;
  if (reach <= MITER_LIMIT * d || inside) {
    /* (No longer than the limit at the line's whole width: a corner folded nearly shut would send it far away.) */
    const float most = MITER_LIMIT * 0.5f * (prev.half_at(1.0f) + next.half_at(0.0f));
    const float2 to = at + m * std::min(reach, most);
    return {to, to};
  }
  return {at + na * d, at + nb * d};
}

/* Which side of a closed run its shape's fill is on: +1 its left, -1 its right. */
float fill_side(const std::vector<float2> &loop, const std::vector<std::vector<float2>> &loops, FillRule rule)
{
  double area = 0.0;
  float2 lo = loop.front(), hi = loop.front();
  for (size_t i = 0; i < loop.size(); i++) {
    const float2 a = loop[i], b = loop[(i + 1) % loop.size()];
    area += double(a.x) * double(b.y) - double(b.x) * double(a.y);
    lo = {std::min(lo.x, a.x), std::min(lo.y, a.y)};
    hi = {std::max(hi.x, a.x), std::max(hi.y, a.y)};
  }
  const float by_area = area >= 0.0 ? 1.0f : -1.0f;
  if (loops.size() < 2 || rule == FillRule::Loops) {
    return by_area;
  }
  /* Loops filled together: which side of the run the fill covers, by a few places along it. */
  const float eps = std::max(1e-6f, 1e-3f * distance(lo, hi));
  int votes = 0;
  const size_t n = loop.size();
  for (int k = 0; k < 7; k++) {
    const size_t i = (size_t(k) * n) / 7;
    const float2 a = loop[i], b = loop[(i + 1) % n];
    if (distance(a, b) < 1e-12f) {
      continue;
    }
    const float2 mid = lerp2(a, b, 0.5f), left = perpendicular(normalize(b - a));
    const bool l = fill_contains(loops, rule, mid + left * eps), r = fill_contains(loops, rule, mid - left * eps);
    votes += l && !r ? 1 : r && !l ? -1 : 0;
  }
  return votes > 0 ? 1.0f : votes < 0 ? -1.0f : by_area;
}

/* Whether a loop lies all along one line. */
bool loop_flat(const std::vector<float2> &loop)
{
  size_t far = 0;
  for (size_t i = 0; i < loop.size(); i++) {
    far = distance(loop[0], loop[i]) > distance(loop[0], loop[far]) ? i : far;
  }
  const float most = distance(loop[0], loop[far]);
  if (most <= 0.0f) {
    return true;
  }
  const float2 off = perpendicular((loop[far] - loop[0]) / most);
  /* As near as its places can be told apart where they are. */
  float out = 0.0f;
  for (const float2 p : loop) {
    out = std::max({out, std::abs(p.x), std::abs(p.y)});
  }
  const float near = 3e-6f * most + 4.0f * FLT_EPSILON * out;
  return std::all_of(loop.begin(), loop.end(), [&](float2 p) { return std::abs(dot(p - loop[0], off)) <= near; });
}

/* A shape's closed runs, each as its pieces in order round it (open runs left out, `r_open` gets their edges). */
struct Run {
  std::vector<Piece> pieces;
};
void fit_widths(std::vector<Run> &runs);
void run_joints(Run &run);
/* Half how wide the line along each of a shape's edges is: its own, or, in a shape tree's result, that of the sub shape
 * whose own line runs there (Use Parent Line off, anim/shape_tree.cc), where the root's is hidden; none where that has its
 * Outline off, and the fill goes to the edge. The root and every
 * such sub shape, on copies of one outline, are so moved alike, and the fill reaches the middle of each line. */
std::vector<float> line_halves(const VectorDrawing &drawing, const Shape &shape)
{
  std::vector<float> halves(shape.edges.size(), 0.5f * shape.style.line_width);
  if (!shape.merge_made) {
    return halves;
  }
  const auto root_of = [&](const Shape &of) {
    const Shape *at = &of;
    for (int guard = 0; at->parent != 0 && guard < 256; guard++) {
      const int up = drawing_shape_index(drawing, at->parent);
      if (up < 0) {
        break;
      }
      at = &drawing.shapes[size_t(up)];
    }
    return at;
  };
  const Shape *root = root_of(shape);
  /* (A Boolean's result may have been cut on since: then each goes by its own.) */
  if (!root->merge_made || root->edges.size() != shape.edges.size()) {
    return halves;
  }
  std::fill(halves.begin(), halves.end(), 0.5f * root->style.line_width);
  for (const Shape &sub : drawing.shapes) {
    const bool bare = !sub.has_outline && sub.shown && !sub.hidden && !sub.merged_line;
    if (&sub == root || sub.parent == 0 || !sub.merge_made || (!bare && !shape_aligned(sub)) || root_of(sub) != root ||
        sub.edges.size() != halves.size())
    {
      continue;
    }
    for (size_t i = 0; i < halves.size(); i++) {
      const ShapeEdge &e = sub.edges[i];
      if (!drawing.curves[size_t(e.curve)].points[size_t(e.segment)].edge_hidden) {
        halves[i] = bare ? 0.0f : 0.5f * sub.style.line_width;
      }
    }
  }
  return halves;
}

std::vector<Run> closed_runs(const VectorDrawing &drawing, const Shape &shape, std::vector<ShapeEdge> *r_open)
{
  const std::vector<float> halves = line_halves(drawing, shape);
  const bool one_width = std::all_of(halves.begin(), halves.end(), [&](float h) { return h == halves[0]; });
  std::vector<Run> runs;
  std::vector<std::vector<float2>> loops;
  std::vector<OrientedEdge> chain;
  for (const Shape &run : shape_runs(drawing, shape)) {
    bool closed = false;
    if (!shape_chain(drawing, run, chain, &closed) || !closed || chain.empty()) {
      if (r_open) {
        r_open->insert(r_open->end(), run.edges.begin(), run.edges.end());
      }
      continue;
    }
    Run r;
    for (const OrientedEdge &o : chain) {
      const Curve &curve = drawing.curves[size_t(o.edge.curve)];
      Piece p;
      curve_segment_bezier(drawing, curve, o.edge.segment, p.c);
      curve_segment_points(curve, o.edge.segment, &p.from, &p.to);
      p.widths = curve_segment_widths(drawing, curve, o.edge.segment);
      p.hidden = curve.points[size_t(o.edge.segment)].edge_hidden;
      p.joined =
          curve.points[size_t(o.reversed ? (o.edge.segment + 1) % int(curve.points.size()) : o.edge.segment)].line_joined;
      if (o.reversed) {
        std::swap(p.c[0], p.c[3]);
        std::swap(p.c[1], p.c[2]);
        std::swap(p.from, p.to);
        p.widths = p.widths.reversed();
      }
      p.half_width = halves[0];
      if (!one_width) {
        const auto edge = std::find_if(shape.edges.begin(), shape.edges.end(), [&](const ShapeEdge &e) {
          return e.curve == o.edge.curve && e.segment == o.edge.segment;
        });
        p.half_width = halves[size_t(edge - shape.edges.begin()) % halves.size()];
      }
      p.setup();
      r.pieces.push_back(p);
    }
    std::vector<float2> loop;
    bool loop_closed = false;
    shape_outline(drawing, run, 8, loop, nullptr, &loop_closed);
    if (loop.size() < 3) {
      if (r_open) {
        r_open->insert(r_open->end(), run.edges.begin(), run.edges.end());
      }
      continue;
    }
    loops.push_back(std::move(loop));
    runs.push_back(std::move(r));
  }
  const float toward_fill = shape.line_align == LineAlign::Inside ? 1.0f : -1.0f;
  for (size_t i = 0; i < runs.size(); i++) {
    const float side = fill_side(loops[i], loops, shape.fill_rule) * toward_fill;
    for (Piece &p : runs[i].pieces) {
      p.side = side;
    }
  }
  fit_widths(runs);
  /* Squeezed flat it has no inside for a line. (Its two sides in one place, each read as having all its room.) */
  for (size_t i = 0; i < runs.size() && shape.line_align == LineAlign::Inside; i++) {
    if (loop_flat(loops[i])) {
      for (Piece &p : runs[i].pieces) {
        p.scale.fill(0.0f);
      }
      run_joints(runs[i]);
    }
  }
  return runs;
}

/* Each piece's joints (where it begins and ends once moved), and its trims to them. */
void run_joints(Run &run)
{
  const size_t n = run.pieces.size();
  for (size_t i = 0; i < n; i++) {
    Piece &prev = run.pieces[(i + n - 1) % n];
    Piece &next = run.pieces[i];
    const Joint j = joint_at(prev, next);
    prev.end = j.before;
    next.start = j.after;
  }
  for (Piece &p : run.pieces) {
    const auto along = [&](float2 fix, float t) {
      const float2 way = bezier_tangent(p.c, t);
      return float2(dot(fix, way), dot(fix, perpendicular(way)));
    };
    p.fix0 = along(p.start - p.moved_out(0.0f), 0.0f);
    p.fix1 = along(p.end - p.moved_out(1.0f), 1.0f);
  }
}

/* The wireframe (the runs' segments as drawn) in cells, to find how near a place is to it. Each segment is cut into
 * steps, kept in the cells they cross; a step's nearest place is found on the segment itself (from the nearest place
 * on its chord, by Newton's method held to the step), since a chord lies inside a curve by up to its sagitta, as much
 * as a thin line's slack, and read as the wireframe it narrowed a line every other step. */
class RoomGrid {
 public:
  /* Part of a piece (by its place among all the runs' pieces in order) a read leaves out. */
  struct Skip {
    int piece = -1;
    float t0 = 0.0f, t1 = 0.0f;
  };
  RoomGrid(const std::vector<Run> &runs, float reach)
  {
    float2 lo(1e30f, 1e30f), hi(-1e30f, -1e30f);
    int piece = 0;
    for (const Run &run : runs) {
      for (const Piece &p : run.pieces) {
        float2 last = p.c[0];
        for (int i = 1; i <= ROOM_STEPS; i++) {
          Step step;
          step.piece = piece;
          std::copy(p.c, p.c + 4, step.c);
          step.t0 = float(i - 1) / float(ROOM_STEPS);
          step.t1 = float(i) / float(ROOM_STEPS);
          step.a = last;
          step.b = bezier_eval(p.c, step.t1);
          /* How far the segment strays from the chord, a little over (read at a few places). */
          for (int k = 1; k < 4; k++) {
            const float2 q = bezier_eval(p.c, step.t0 + (step.t1 - step.t0) * float(k) / 4.0f);
            step.bulge = std::max(step.bulge, distance_to_segment(q, step.a, step.b));
          }
          step.bulge = 1.5f * step.bulge + 1e-9f;
          last = step.b;
          lo = {std::min({lo.x, step.a.x - step.bulge}), std::min({lo.y, step.a.y - step.bulge})};
          hi = {std::max({hi.x, step.a.x + step.bulge}), std::max({hi.y, step.a.y + step.bulge})};
          steps_.push_back(step);
        }
        piece++;
      }
    }
    if (steps_.empty()) {
      return;
    }
    cell_ = std::max({reach, distance(lo, hi) / 256.0f, 1e-6f});
    lo_ = lo;
    nx_ = std::max(1, int((hi.x - lo.x) / cell_) + 1);
    ny_ = std::max(1, int((hi.y - lo.y) / cell_) + 1);
    cells_.resize(size_t(nx_) * size_t(ny_));
    for (int k = 0; k < int(steps_.size()); k++) {
      const Step &st = steps_[size_t(k)];
      const int x0 = cx(std::min(st.a.x, st.b.x) - st.bulge), x1 = cx(std::max(st.a.x, st.b.x) + st.bulge);
      const int y0 = cy(std::min(st.a.y, st.b.y) - st.bulge), y1 = cy(std::max(st.a.y, st.b.y) + st.bulge);
      for (int y = y0; y <= y1; y++) {
        for (int x = x0; x <= x1; x++) {
          cells_[size_t(y) * size_t(nx_) + size_t(x)].push_back(k);
        }
      }
    }
  }
  /* How near `p` is to the wireframe, read no further than `most` (past it, `most`); the nearest place in `r_at` (left
   * as it was past `most`), leaving out the parts in `skips`. */
  float nearest(float2 p, float most, float2 *r_at = nullptr, const std::vector<Skip> *skips = nullptr) const
  {
    float best = most;
    if (steps_.empty()) {
      return best;
    }
    const int x0 = cx(p.x - most), x1 = cx(p.x + most), y0 = cy(p.y - most), y1 = cy(p.y + most);
    for (int y = y0; y <= y1; y++) {
      for (int x = x0; x <= x1; x++) {
        for (const int k : cells_[size_t(y) * size_t(nx_) + size_t(x)]) {
          const Step &st = steps_[size_t(k)];
          if (skips && std::any_of(skips->begin(), skips->end(), [&](const Skip &sk) {
                return sk.piece == st.piece && st.t1 > sk.t0 && st.t0 < sk.t1;
              }))
          {
            continue;
          }
          float u = 0.0f;
          const float chord = distance_to_segment(p, st.a, st.b, &u);
          /* The segment is no nearer than its chord less its bulge. */
          if (chord - st.bulge >= best) {
            continue;
          }
          float2 at;
          const float d = on_segment(st, p, st.t0 + (st.t1 - st.t0) * u, &at);
          if (d < best) {
            best = d;
            if (r_at) {
              *r_at = at;
            }
          }
        }
      }
    }
    return best;
  }

 private:
  struct Step {
    int piece = 0;
    float2 c[4];
    float t0 = 0.0f, t1 = 1.0f;
    float2 a, b;
    float bulge = 0.0f;
  };
  /* How far `p` is from the step's part of its segment: the nearest place found by Newton's method from `t`, held to
   * the step (its ends are the segment's own, so they count too). */
  static float on_segment(const Step &st, float2 p, float t, float2 *r_at)
  {
    for (int i = 0; i < 4; i++) {
      const float2 d = bezier_eval(st.c, t) - p;
      const float2 d1 = bezier_derivative(st.c, t);
      const float g = dot(d, d1);
      const float g1 = dot(d1, d1) + dot(d, bezier_second(st.c, t));
      if (g1 <= 1e-20f) {
        break;
      }
      t = std::clamp(t - g / g1, st.t0, st.t1);
    }
    const float2 on = bezier_eval(st.c, t);
    const float d_on = distance(on, p), d_a = distance(st.a, p), d_b = distance(st.b, p);
    *r_at = d_on <= d_a && d_on <= d_b ? on : d_a <= d_b ? st.a : st.b;
    return std::min({d_on, d_a, d_b});
  }
  int cx(float x) const
  {
    return std::clamp(int(std::floor((x - lo_.x) / cell_)), 0, nx_ - 1);
  }
  int cy(float y) const
  {
    return std::clamp(int(std::floor((y - lo_.y) / cell_)), 0, ny_ - 1);
  }
  std::vector<Step> steps_;
  std::vector<std::vector<int>> cells_;
  float2 lo_;
  float cell_ = 1.0f;
  int nx_ = 1, ny_ = 1;
};

/* The share of its width a moved place keeps so that it fits: going out from where it stands on the wireframe to
 * where it is moved, every place on the way stays about as far from the wireframe as the line's half width there
 * (the share of the way times `half`, less FIT_SLACK of `half`), so the line never shows past the wireframe on the far
 * side. 1 where it fits. */
float fit_share(const RoomGrid &grid, float2 foot, float2 moved, float half,
                const std::vector<RoomGrid::Skip> *skips = nullptr)
{
  if (half <= 1e-12f) {
    return 1.0f;
  }
  const float2 way = moved - foot;
  const auto fits = [&](float f) {
    const float want = (f - FIT_SLACK) * half;
    return want <= 0.0f || grid.nearest(foot + way * f, want + 1e-9f, nullptr, skips) >= want;
  };
  /* In steps of half a half width along the way, so a wall it would go through isn't stepped over. */
  const int steps = std::clamp(int(std::ceil(length(way) / (0.5f * half))), 2, 64);
  float good = 0.0f;
  for (int i = 1; i <= steps; i++) {
    const float f = float(i) / float(steps);
    if (fits(f)) {
      good = f;
      continue;
    }
    float bad = f;
    for (int k = 0; k < 10; k++) {
      const float mid = 0.5f * (good + bad);
      if (fits(mid)) {
        good = mid;
      }
      else {
        bad = mid;
      }
    }
    return good * FIT_SHARE;
  }
  return 1.0f;
}

/* The room a line moved off the wireframe at `foot` along `normal` has there: the radius of the biggest circle on that
 * side touching the wireframe at `foot` and crossing it nowhere, read no bigger than `most`. The shrinking ball of medial
 * axis work (Ma, Bae, Choi and Srinivasan 2012): while the wireframe's nearest place to the circle's middle lies inside
 * it, the circle shrinks to the one through `foot` and that place. Every place counts, those right beside `foot` too: on
 * a smooth stretch they lie on the circle or outside it (or, in a bend tighter than the circle, inside, shrinking it to
 * the bend), and at a sharp corner they are the other side coming in, so the room runs out at the tip. A piece's way at
 * its ends is its own, not the corner's, so the circle starts on the moved side of the piece it is on. `skips`: parts of
 * the wireframe left out (beside a blunt corner, whose miter keeps the line off them). */
float room_at(const RoomGrid &grid, float2 foot, float2 normal, float most,
              const std::vector<RoomGrid::Skip> *skips = nullptr)
{
  float r = most;
  for (int round = 0; round < ROOM_ROUNDS; round++) {
    float2 q = foot;
    const float d = grid.nearest(foot + normal * r, r, &q, skips);
    if (d >= r * (1.0f - ROOM_EXACT)) {
      return r;
    }
    const float2 v = q - foot;
    const float along = dot(v, normal);
    const float next = along > 1e-12f ? 0.5f * dot(v, v) / along : 0.0f;
    if (!(next < r)) {
      return r;
    }
    r = next;
    if (r <= most * 1e-6f) {
      return 0.0f;
    }
  }
  return r;
}

/* The smaller of `a` and `b`, eased over `k` either side of where they cross (a polynomial smooth minimum). */
float smooth_min(float a, float b, float k)
{
  if (k <= 0.0f) {
    return std::min(a, b);
  }
  const float h = std::max(k - std::abs(a - b), 0.0f) / k;
  return std::min(a, b) - h * h * k * 0.25f;
}

/* What of a run lies within `near` along it of where its piece `i` starts, on that piece's side (`after`) or the one
 * before's, as far as it runs straight on: the side of the corner there a place on its other side leaves out. `first`:
 * the run's first piece among all the runs'. */
void corner_side(const Run &run, int first, size_t i, bool after, float near, std::vector<RoomGrid::Skip> &r_skips)
{
  const size_t n = run.pieces.size();
  size_t at = after ? i : (i + n - 1) % n;
  /* Going on straight from the corner, only what lies past it: curled back over the other side, it is in the way. */
  const float2 corner = run.pieces[i].c[0];
  const float2 in = bezier_tangent(run.pieces[(i + n - 1) % n].c, 1.0f), out = bezier_tangent(run.pieces[i].c, 0.0f);
  const bool straight = dot(in, out) > 0.9994f;
  const float2 past = after ? in : out * -1.0f;
  for (size_t k = 0; k + 1 < n && near > 0.0f; k++) {
    const Piece &p = run.pieces[at];
    if (straight) {
      float gone = 0.0f;
      for (int j = 1; j < SCALE_SAMPLES && gone < near; j++) {
        const float t = float(j) / float(SCALE_SAMPLES - 1);
        if (dot(bezier_eval(p.c, after ? t : 1.0f - t) - corner, past) < 0.0f) {
          near = gone;
          break;
        }
        gone = (after ? p.share_at(t) : 1.0f - p.share_at(1.0f - t)) * p.length;
      }
    }
    const float share = near / std::max(p.length, 1e-12f);
    r_skips.push_back(after ? RoomGrid::Skip{first + int(at), 0.0f, p.t_at(share)} :
                              RoomGrid::Skip{first + int(at), p.t_at(1.0f - share), 1.0f});
    near -= p.length;
    const size_t on = after ? (at + 1) % n : (at + n - 1) % n;
    const Piece &q = run.pieces[on];
    if (dot(bezier_tangent(p.c, after ? 1.0f : 0.0f), bezier_tangent(q.c, after ? 0.0f : 1.0f)) <= 0.9994f) {
      break;
    }
    at = on;
  }
}

/* Where a line can't fit, the share of its width it keeps (each piece's `scale`). It fills the room: at each place the
 * line is as wide as the room there (room_at), its whole width wherever that fits, so it narrows only where it must and
 * right into a sharp corner's tip. Leaves the runs' joints worked out. */
void fit_widths(std::vector<Run> &runs)
{
  float widest = 0.0f;
  for (Run &run : runs) {
    for (Piece &p : run.pieces) {
      for (int i = 0; i < SCALE_SAMPLES; i++) {
        const float t = float(i) / float(SCALE_SAMPLES - 1);
        p.scale[size_t(i)] = p.bend_scale(t);
        widest = std::max(widest, p.half_at(t));
      }
    }
  }
  if (widest <= 0.0f) {
    for (Run &run : runs) {
      run_joints(run);
    }
    return;
  }
  const RoomGrid grid(runs, 2.0f * widest);
  {
    const float near = ROOM_NEAR * (1.0f + ROOM_KNEE) * widest;
    int first = 0;
    for (Run &run : runs) {
      const size_t n = run.pieces.size();
      /* How blunt each piece's start corner is (0 sharp or turning away from the moved side, 1 blunt), and how much of
       * the piece before it lies within `near` of it, and of the piece itself after it. */
      std::vector<float> blunt(n, 0.0f), tail(n, 1.0f), head(n, 0.0f);
      std::vector<RoomGrid::Skip> skips;
      for (size_t i = 0; i < n; i++) {
        const Piece &prev = run.pieces[(i + n - 1) % n], &next = run.pieces[i];
        const float2 ta = bezier_tangent(prev.c, 1.0f), tb = bezier_tangent(next.c, 0.0f);
        if (n > 1 && dot(ta, tb) <= 0.9994f && cross(ta, tb) * next.side > 0.0f) {
          const float2 sum = perpendicular(ta) * next.side + perpendicular(tb) * next.side;
          const float sine = length(sum) < 1e-6f ?
                                 0.0f :
                                 std::clamp(dot(normalize(sum), perpendicular(ta) * next.side), 0.0f, 1.0f);
          const auto ease = [](float x) { return x * x * (3.0f - 2.0f * x); };
          float b = ease(std::clamp((sine - ROOM_SHARP) / (ROOM_BLUNT - ROOM_SHARP), 0.0f, 1.0f));
          /* Where the miter puts the line's middle, and whether its whole width fits there. */
          float h = 0.5f * (prev.half_at(1.0f) + next.half_at(0.0f));
          float2 miter = next.c[0] + normalize(sum) * (h / std::max(sine, 1e-6f));
          if (prev.half_width != next.half_width &&
              looks_cross(prev, next, prev.half_at(1.0f), next.half_at(0.0f), miter))
          {
            h = std::min(prev.half_at(1.0f), next.half_at(0.0f));
          }
          if (b > 0.0f && h > 0.0f) {
            b *= ease(std::clamp((grid.nearest(miter, h) / h - 0.9f) / 0.09f, 0.0f, 1.0f));
          }
          blunt[i] = b;
        }
        else if (n > 1 && dot(ta, tb) > 0.9994f && prev.half_width != next.half_width) {
          /* Another look's line goes on straight from it, then may curl round (a small Smoothing's rounding): that isn't
           * in the way of this one, which ends there, where its whole width fits but for that. */
          float fits = 1.0f;
          for (const bool after : {false, true}) {
            const Piece &p = after ? next : prev;
            const float h = p.half_at(after ? 0.0f : 1.0f);
            if (h > 0.0f) {
              skips.clear();
              corner_side(run, first, i, !after, near, skips);
              const float2 middle = next.c[0] + p.normal_at(after ? 0.0f : 1.0f) * h;
              fits = std::min(fits, (grid.nearest(middle, h, nullptr, &skips) / h - 0.9f) / 0.09f);
            }
          }
          blunt[i] = std::clamp(fits, 0.0f, 1.0f);
        }
        /* (Between the samples too: on a long side the first one in may be further off than `near`.) */
        tail[i] = prev.t_at(1.0f - near / std::max(prev.length, 1e-12f));
        head[i] = next.t_at(near / std::max(next.length, 1e-12f));
      }
      for (size_t i = 0; i < n; i++) {
        Piece &p = run.pieces[i];
        const size_t after = (i + 1) % n;
        for (int k = 0; k < SCALE_SAMPLES; k++) {
          const float t = float(k) / float(SCALE_SAMPLES - 1);
          const float half = p.half_at(t);
          if (half <= 0.0f) {
            continue;
          }
          const float2 foot = bezier_eval(p.c, t), normal = p.normal_at(t);
          /* A room this big or more leaves the line its whole width (the smooth minimum is the line's there). */
          const float most = (1.0f + ROOM_KNEE) * half;
          float room = room_at(grid, foot, normal, most);
          /* Beside a blunt corner, the room as the miter leaves it: without the other side near the corner. */
          skips.clear();
          float b = 0.0f;
          if (blunt[i] > 0.0f && p.share[size_t(k)] * p.length <= near) {
            if (run.pieces[(i + n - 1) % n].half_width != p.half_width) {
              corner_side(run, first, i, false, near, skips);
            }
            else {
              skips.push_back({first + int((i + n - 1) % n), tail[i], 1.0f});
            }
            b = blunt[i];
          }
          if (blunt[after] > 0.0f && (1.0f - p.share[size_t(k)]) * p.length <= near) {
            if (run.pieces[after].half_width != p.half_width) {
              corner_side(run, first, after, true, near, skips);
            }
            else {
              skips.push_back({first + int(after), 0.0f, head[after]});
            }
            b = std::max(b, blunt[after]);
          }
          if (b > 0.0f && room < most) {
            room += (room_at(grid, foot, normal, most, &skips) - room) * b;
          }
          const float fill = std::max(smooth_min(half, room, ROOM_KNEE * half), 0.0f) / half;
          p.scale[size_t(k)] = std::min(p.scale[size_t(k)], fill);
        }
      }
      first += int(n);
    }
  }
  /* Narrowing a place moves its joints and those of its neighbours: a few rounds settle it (the room leaves
   * little to narrow: where a joint's trims or a blunt corner's miter would still show the line past the wireframe). */
  const auto joints = [&]() {
    for (Run &run : runs) {
      /* A corner is one place of the line: both its pieces end at the width of the narrower. */
      const size_t n = run.pieces.size();
      for (size_t i = 0; i < n; i++) {
        float &before = run.pieces[(i + n - 1) % n].scale.back(), &after = run.pieces[i].scale.front();
        before = after = std::min(before, after);
      }
      run_joints(run);
    }
  };
  for (int round = 0; round < 3; round++) {
    joints();
    bool narrowed = false;
    int first = 0;
    std::vector<RoomGrid::Skip> skips;
    for (Run &run : runs) {
      const size_t n = run.pieces.size();
      for (size_t k = 0; k < n; k++) {
        Piece &p = run.pieces[k];
        /* Where another look's line goes on, the wider of the two ends nearer the other's side than half its width
         * (looks_cross): that side isn't in its way near the corner. */
        const float near = ROOM_NEAR * (1.0f + ROOM_KNEE) * widest;
        const Piece &prev = run.pieces[(k + n - 1) % n], &next = run.pieces[(k + 1) % n];
        const bool after_look = prev.half_width != p.half_width, before_look = next.half_width != p.half_width;
        for (int i = 0; i < SCALE_SAMPLES; i++) {
          const float t = float(i) / float(SCALE_SAMPLES - 1);
          skips.clear();
          if (after_look && p.share[size_t(i)] * p.length <= near) {
            corner_side(run, first, k, false, near, skips);
          }
          if (before_look && (1.0f - p.share[size_t(i)]) * p.length <= near) {
            corner_side(run, first, (k + 1) % n, true, near, skips);
          }
          const float f = fit_share(grid, bezier_eval(p.c, t), p.moved_at(t), p.move_at(t),
                                    skips.empty() ? nullptr : &skips);
          if (f < 1.0f) {
            p.scale[size_t(i)] *= f;
            narrowed = true;
          }
        }
      }
      first += int(n);
    }
    if (!narrowed) {
      break;
    }
  }
  joints();
}

/* Whether the moved line from `t0` to `t1` of a piece is one Bezier within `tolerance`: its place, and its width, which
 * runs smoothly between the cuts' points, as it narrows. */
bool part_fits(const Piece &p, float t0, float t1, float tolerance)
{
  float2 r[4];
  float error = 0.0f;
  fit_part(p, t0, t1, p.moved_at(t0), p.moved_at(t1), tolerance, r, &error);
  if (error > tolerance) {
    return false;
  }
  const float w0 = p.move_at(t0), w1 = p.move_at(t1);
  for (int s = 1; s < 4; s++) {
    const float t = t0 + (t1 - t0) * float(s) / 4.0f;
    const float f = (p.share_at(t) - p.share_at(t0)) / std::max(p.share_at(t1) - p.share_at(t0), 1e-9f);
    if (std::abs(p.move_at(t) - (w0 + (w1 - w0) * f)) > tolerance) {
      return false;
    }
  }
  return true;
}

/* Where to cut a piece so each moved part stays within `tolerance` (the places inside it, in order): a part that
 * doesn't fit is halved, and only it, so a kink in the width (where a corner's narrowing meets the whole width) is cut
 * finely around it and the rest of the segment stays in few pieces. Cutting evenly instead, every part as fine as the
 * kink needed, the kink still fell inside a part and bent the fit on either side of it. */
void piece_breaks(const Piece &p, float t0, float t1, float tolerance, int depth, std::vector<float> &r_breaks)
{
  if (depth >= HALVINGS_MOST || part_fits(p, t0, t1, tolerance)) {
    return;
  }
  const float mid = 0.5f * (t0 + t1);
  piece_breaks(p, t0, mid, tolerance, depth + 1, r_breaks);
  r_breaks.push_back(mid);
  piece_breaks(p, mid, t1, tolerance, depth + 1, r_breaks);
}

std::vector<float> piece_breaks(const Piece &p, float tolerance)
{
  std::vector<float> breaks;
  if (distance(p.c[0], p.c[3]) + distance(p.c[0], p.c[1]) + distance(p.c[2], p.c[3]) < 1e-9f) {
    return breaks;
  }
  piece_breaks(p, 0.0f, 1.0f, tolerance, 0, breaks);
  return breaks;
}

/* Both sets of cuts (in order, each place once). */
std::vector<float> breaks_union(const std::vector<float> &a, const std::vector<float> &b)
{
  std::vector<float> all;
  all.reserve(a.size() + b.size());
  std::merge(a.begin(), a.end(), b.begin(), b.end(), std::back_inserter(all));
  all.erase(std::unique(all.begin(), all.end(), [](float x, float y) { return std::abs(x - y) < 1e-7f; }), all.end());
  return all;
}

/* Where to cut each piece of a run (as piece_breaks, and wherever `given` cuts too, from the run's first piece at
 * `given_from`), then cut further wherever the width drawn between the cuts would stray: a line's width runs between its
 * points as a monotone cubic whose slopes come from its neighbours (segment_widths), which follows a width that bends
 * only where the parts beside it are alike; a long part beside short ones (by a kink) sags or bulges. `scaled`: the
 * width as narrowed (the line shown), not as drawn (a setup line). `own_given`: `given` holds this run's own cuts
 * already (its run_breaks merged in), so its pieces' own aren't worked out again (the union would add none). */
std::vector<std::vector<float>> run_breaks(const Run &run, float tolerance,
                                           const std::vector<std::vector<float>> *given, size_t given_from, bool scaled,
                                           bool own_given = false)
{
  const size_t n = run.pieces.size();
  std::vector<std::vector<float>> breaks(n);
  for (size_t i = 0; i < n; i++) {
    const bool has_given = given && given_from + i < given->size();
    if (has_given && own_given) {
      breaks[i] = (*given)[given_from + i];
      continue;
    }
    breaks[i] = piece_breaks(run.pieces[i], tolerance);
    if (has_given) {
      breaks[i] = breaks_union(breaks[i], (*given)[given_from + i]);
    }
  }
  struct Part {
    size_t piece;
    float t0, t1, r0, r1, length;
  };
  const auto radius = [&](const Piece &p, float t) {
    return p.widths.at(p.share_at(t)) * (scaled ? p.scale_at(t) : 1.0f);
  };
  for (int round = 0; round < HALVINGS_MOST; round++) {
    std::vector<Part> parts;
    for (size_t i = 0; i < n; i++) {
      const Piece &p = run.pieces[i];
      float t0 = 0.0f;
      for (size_t j = 0; j <= breaks[i].size(); j++) {
        const float t1 = j < breaks[i].size() ? breaks[i][j] : 1.0f;
        parts.push_back({i, t0, t1, radius(p, t0), radius(p, t1), p.length * (p.share_at(t1) - p.share_at(t0))});
        t0 = t1;
      }
    }
    const size_t m = parts.size();
    std::vector<std::pair<size_t, float>> halve;
    for (size_t k = 0; k < m; k++) {
      const Part &a = parts[k];
      const Piece &p = run.pieces[a.piece];
      if (a.t1 - a.t0 <= 1.0f / float(1 << HALVINGS_MOST) + 1e-7f || p.half_width <= 0.0f) {
        continue;
      }
      const Part &before = parts[(k + m - 1) % m], &after = parts[(k + 1) % m];
      const SegmentWidths drawn = segment_widths(a.r0, a.r1, a.length, before.r1 - before.r0, m > 1 ? before.length : 0.0f,
                                                 after.r1 - after.r0, m > 1 ? after.length : 0.0f);
      const float s0 = p.share_at(a.t0), s1 = p.share_at(a.t1);
      for (int q = 1; q < 4; q++) {
        const float t = a.t0 + (a.t1 - a.t0) * float(q) / 4.0f;
        const float f = (p.share_at(t) - s0) / std::max(s1 - s0, 1e-9f);
        if (std::abs(drawn.at(f) - radius(p, t)) * p.half_width > tolerance) {
          halve.push_back({a.piece, 0.5f * (a.t0 + a.t1)});
          break;
        }
      }
    }
    if (halve.empty()) {
      break;
    }
    for (const auto &[piece, mid] : halve) {
      breaks[piece] = breaks_union(breaks[piece], {mid});
    }
  }
  return breaks;
}

/* A drawing's shapes as their lines move: each moved shape's closed runs with their joints, and the edges of its open
 * runs (which stay as drawn). Worked out once and read both for the cuts and for the move. Every shape's are found on
 * the drawing as it is, before any moved curves go in: a shape's runs read only its own edges, which the curves added
 * for the shapes before it leave alone. */
struct ShapeRuns {
  std::vector<Run> runs;
  std::vector<ShapeEdge> open;
};

std::vector<ShapeRuns> drawing_runs(const VectorDrawing &drawing)
{
  std::vector<ShapeRuns> shapes(drawing.shapes.size());
  for (size_t s = 0; s < drawing.shapes.size(); s++) {
    if (!shape_aligned(drawing.shapes[s])) {
      continue;
    }
    shapes[s].runs = closed_runs(drawing, drawing.shapes[s], &shapes[s].open);
    for (Run &run : shapes[s].runs) {
      run_joints(run);
    }
  }
  return shapes;
}

LineAlignCuts runs_cuts(const std::vector<ShapeRuns> &shapes, float tolerance)
{
  LineAlignCuts cuts;
  cuts.shapes.resize(shapes.size());
  for (size_t s = 0; s < shapes.size(); s++) {
    for (const Run &run : shapes[s].runs) {
      for (std::vector<float> &breaks : run_breaks(run, tolerance, nullptr, 0, true)) {
        cuts.shapes[s].push_back(std::move(breaks));
      }
    }
  }
  return cuts;
}

/* `into` cut wherever `other` is too, where the two have the same segments; which shapes took `other`'s cuts. */
std::vector<bool> cuts_merge(LineAlignCuts &into, const LineAlignCuts &other)
{
  std::vector<bool> merged(into.shapes.size(), false);
  if (into.shapes.size() != other.shapes.size()) {
    return merged;
  }
  for (size_t s = 0; s < into.shapes.size(); s++) {
    std::vector<std::vector<float>> &a = into.shapes[s];
    const std::vector<std::vector<float>> &b = other.shapes[s];
    if (a.size() != b.size()) {
      continue;
    }
    for (size_t i = 0; i < a.size(); i++) {
      a[i] = breaks_union(a[i], b[i]);
    }
    merged[s] = true;
  }
  return merged;
}

/* Whether a piece starts with its corner cut off flat. */
bool corner_flat(const Run &run, size_t piece)
{
  const size_t n = run.pieces.size();
  const Joint corner = joint_at(run.pieces[(piece + n - 1) % n], run.pieces[piece]);
  return distance(corner.before, corner.after) > 1e-9f;
}

/* The part from `t0` to `t1` halved (and halved again) wherever it can't take the piece's own handles (part_as_piece). */
void part_halve(const Piece &p, float t0, float t1, float tolerance, std::vector<float> &breaks)
{
  float2 r[4];
  float stray = 0.0f;
  if ((p.straight && t0 == 0.0f && t1 == 1.0f) || t1 - t0 <= 1.0f / float(1 << HALVINGS_MOST) + 1e-7f ||
      part_as_piece(p, t0, t1, p.moved_at(t0), p.moved_at(t1), tolerance, r, &stray))
  {
    return;
  }
  const float mid = 0.5f * (t0 + t1);
  part_halve(p, t0, mid, tolerance, breaks);
  breaks.push_back(mid);
  part_halve(p, mid, t1, tolerance, breaks);
}

/* `breaks` with every part of the piece between them halved so. */
void breaks_as_piece(const Piece &p, float tolerance, std::vector<float> &breaks)
{
  if (p.half_width <= 0.0f || p.length <= 1e-9f) {
    return;
  }
  std::vector<float> all;
  float t0 = 0.0f;
  for (const float t1 : breaks) {
    part_halve(p, t0, t1, tolerance, all);
    all.push_back(t1);
    t0 = t1;
  }
  part_halve(p, t0, 1.0f, tolerance, all);
  breaks = std::move(all);
}

/* The shapes in `merged` (their `cuts` holding both drawings' own) cut on until neither drawing needs more: each one's
 * widths ask for cuts of their own as it is moved, and with those in one drawing only, its pieces and the other's no
 * longer matched and a brushed line's stamps bunched up. (Each round only halves, so it ends.) */
void cuts_settle(LineAlignCuts &cuts, const std::vector<bool> &merged, const std::vector<ShapeRuns> &shown,
                 const std::vector<ShapeRuns> &rest, float tolerance)
{
  cuts.settled.assign(cuts.shapes.size(), false);
  cuts.flats.assign(cuts.shapes.size(), {});
  for (size_t s = 0; s < cuts.shapes.size(); s++) {
    const std::vector<Run> &a = shown[s].runs, &b = rest[s].runs;
    if (!merged[s] || !std::equal(a.begin(), a.end(), b.begin(), b.end(), [](const Run &x, const Run &y) {
          return x.pieces.size() == y.pieces.size();
        }))
    {
      continue;
    }
    std::vector<std::vector<float>> &all = cuts.shapes[s];
    size_t first = 0;
    for (size_t r = 0; r < a.size(); r++) {
      const size_t n = a[r].pieces.size();
      std::vector<size_t> looked(n, size_t(-1));
      for (bool more = true; more;) {
        more = false;
        const std::vector<std::vector<float>> of_a = run_breaks(a[r], tolerance, &all, first, true, true);
        const std::vector<std::vector<float>> of_b = run_breaks(b[r], tolerance, &all, first, false, true);
        for (size_t i = 0; i < n; i++) {
          std::vector<float> both = breaks_union(of_a[i], of_b[i]);
          /* (Cuts are only added: as many as when last looked at are the same ones.) */
          if (both.size() != looked[i]) {
            breaks_as_piece(a[r].pieces[i], tolerance, both);
            breaks_as_piece(b[r].pieces[i], tolerance, both);
            looked[i] = both.size();
          }
          more = more || both.size() != all[first + i].size();
          all[first + i] = std::move(both);
        }
      }
      for (size_t i = 0; i < n; i++) {
        cuts.flats[s].push_back(corner_flat(a[r], i) || corner_flat(b[r], i));
      }
      first += n;
    }
    cuts.settled[s] = true;
  }
}

/* drawing_lines_align on runs worked out already (drawing_runs of `drawing`). `own_given`: the shapes whose `cuts`
 * hold their own already (null: none). */
bool runs_align(VectorDrawing &drawing, const std::vector<ShapeRuns> &shapes, float tolerance,
                const LineAlignCuts *cuts, bool setup_line, const std::vector<bool> *own_given)
{
  bool moved = false;
  for (size_t s = 0; s < drawing.shapes.size(); s++) {
    if (!shape_aligned(drawing.shapes[s])) {
      continue;
    }
    const std::vector<Run> &runs = shapes[s].runs;
    if (runs.empty()) {
      continue;
    }
    std::vector<ShapeEdge> edges = shapes[s].open;
    const std::vector<std::vector<float>> *given = cuts && s < cuts->shapes.size() ? &cuts->shapes[s] : nullptr;
    const bool own = own_given && s < own_given->size() && (*own_given)[s];
    const bool settled = given && s < cuts->settled.size() && cuts->settled[s];
    size_t piece_index = 0;
    for (const Run &run : runs) {
      /* The moved run as Bezier segments in order, each with the point it starts at (like which of the drawing's). */
      struct Segment {
        float2 r[4];
        MeshPoint like;
        bool hidden = false;
        bool joined = false;
      };
      std::vector<Segment> segments;
      const size_t n = run.pieces.size();
      const std::vector<std::vector<float>> run_cuts =
          settled ? std::vector<std::vector<float>>(given->begin() + std::ptrdiff_t(piece_index),
                                                    given->begin() + std::ptrdiff_t(piece_index + n)) :
                    run_breaks(run, tolerance, given, piece_index, !setup_line, own);
      for (size_t i = 0; i < n; i++, piece_index++) {
        const Piece &p = run.pieces[i];
        std::vector<float> breaks = run_cuts[i];
        breaks.insert(breaks.begin(), 0.0f);
        breaks.push_back(1.0f);
        const MeshPoint &a = drawing.points[size_t(p.from)], &b = drawing.points[size_t(p.to)];
        /* A corner cut off flat: the straight piece across it first. */
        const Joint corner = joint_at(run.pieces[(i + n - 1) % n], p);
        if (settled ? cuts->flats[s][piece_index] : corner_flat(run, i)) {
          Segment flat;
          flat.r[0] = flat.r[1] = corner.before;
          flat.r[2] = flat.r[3] = corner.after;
          flat.like = a;
          if (!setup_line) {
            flat.like.radius *= p.scale_at(0.0f);
          }
          /* (Between two looks' lines it is a step from the end of one to the start of the other: no line's.) */
          const Piece &before = run.pieces[(i + n - 1) % n];
          flat.hidden = (p.hidden && before.hidden) || p.half_width != before.half_width;
          flat.joined = p.joined;
          segments.push_back(std::move(flat));
        }
        for (size_t j = 0; j + 1 < breaks.size(); j++) {
          const float t0 = breaks[j], t1 = breaks[j + 1];
          Segment seg;
          fit_part(p, t0, t1, p.moved_at(t0), p.moved_at(t1), tolerance, seg.r, nullptr);
          seg.like = a;
          if (j > 0) {
            const float share = p.share_at(t0);
            point_pen_data_blend(seg.like, a, b, share);
            seg.like.radius = p.widths.at(share);
          }
          /* Narrowed where it can't fit. */
          if (!setup_line) {
            seg.like.radius *= p.scale_at(t0);
          }
          seg.hidden = p.hidden;
          seg.joined = p.joined && j == 0;
          segments.push_back(std::move(seg));
        }
      }
      Curve curve;
      curve.closed = true;
      const size_t m = segments.size();
      for (size_t i = 0; i < m; i++) {
        const Segment &seg = segments[i];
        const Segment &prev = segments[(i + m - 1) % m];
        MeshPoint q = seg.like;
        q.pos = q.setup_pos = seg.r[0];
        q.transform = {};
        q.selected = false;
        q.weights.clear();
        q.pos_keys = Channel<float2>::traced_place();
        q.radius_keys = {};
        q.id = 0;
        drawing.points.push_back(std::move(q));
        CurvePoint cp;
        cp.point = int(drawing.points.size()) - 1;
        cp.handles_set = true;
        cp.edge_hidden = seg.hidden;
        cp.line_joined = seg.joined;
        cp.handle_out = cp.setup_out = seg.r[1] - seg.r[0];
        cp.handle_in = cp.setup_in = prev.r[2] - prev.r[3];
        const float li = length(cp.handle_in), lo = length(cp.handle_out);
        cp.aligned = li > 1e-12f && lo > 1e-12f && dot(cp.handle_in / li, cp.handle_out / lo) < -0.9999f;
        curve.points.push_back(std::move(cp));
      }
      const int c = int(drawing.curves.size());
      const int count = int(curve.points.size());
      drawing.curves.push_back(std::move(curve));
      for (int seg = 0; seg < count; seg++) {
        edges.push_back({c, seg});
      }
      moved = true;
    }
    drawing.shapes[s].edges = std::move(edges);
  }
  return moved;
}

}  // namespace

bool drawing_has_aligned_lines(const VectorDrawing &drawing)
{
  return std::any_of(drawing.shapes.begin(), drawing.shapes.end(), shape_aligned);
}

LineAlignCuts line_align_cuts(const VectorDrawing &drawing, float tolerance)
{
  return runs_cuts(drawing_runs(drawing), tolerance);
}

LineAlignCuts line_align_cuts_pair(const VectorDrawing &shown, const VectorDrawing &rest, float tolerance)
{
  const std::vector<ShapeRuns> of_shown = drawing_runs(shown), of_rest = drawing_runs(rest);
  LineAlignCuts cuts = runs_cuts(of_shown, tolerance);
  const std::vector<bool> merged = cuts_merge(cuts, runs_cuts(of_rest, tolerance));
  cuts_settle(cuts, merged, of_shown, of_rest, tolerance);
  return cuts;
}

bool drawing_lines_align(VectorDrawing &drawing, float tolerance, const LineAlignCuts *cuts, bool setup_line)
{
  return runs_align(drawing, drawing_runs(drawing), tolerance, cuts, setup_line, nullptr);
}

float line_align_tolerance(const Document &doc)
{
  return 0.25f * 2.0f / float(std::max(doc.height, 1));
}

void drawing_lines_align_pair(VectorDrawing &shown, VectorDrawing *rest, float tolerance)
{
  if (!rest) {
    drawing_lines_align(shown, tolerance);
    return;
  }
  /* Each drawing's runs and own cuts worked out once, read by both the cuts and the move; the two drawings side by
   * side (the renderer places drawings on the pool's threads, a line placed in one drawing often the slowest of all,
   * so its halves are shared with threads left idle). Nothing here reads thread_local state. */
  std::vector<ShapeRuns> runs[2];
  LineAlignCuts own[2];
  VectorDrawing *drawings[2] = {&shown, rest};
  parallel_for_shared(2, 1, [&](size_t begin, size_t end) {
    for (size_t i = begin; i < end; i++) {
      runs[i] = drawing_runs(*drawings[i]);
      own[i] = runs_cuts(runs[i], tolerance);
    }
  });
  LineAlignCuts &cuts = own[0];
  const std::vector<bool> rest_merged = cuts_merge(cuts, own[1]);
  cuts_settle(cuts, rest_merged, runs[0], runs[1], tolerance);
  const std::vector<bool> all(cuts.shapes.size(), true);
  parallel_for_shared(2, 1, [&](size_t begin, size_t end) {
    for (size_t i = begin; i < end; i++) {
      runs_align(*drawings[i], runs[i], tolerance, &cuts, i == 1, i == 0 ? &all : &rest_merged);
    }
  });
}

}  // namespace oanim
