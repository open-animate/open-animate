#include "data/vector.hh"

#include "data/fill_area.hh"

#include <algorithm>
#include <cfloat>
#include <array>
#include <cmath>
#include <deque>
#include <functional>
#include <limits>
#include <map>
#include <numeric>
#include <queue>
#include <set>
#include <tuple>
#include <unordered_map>

namespace oanim {

static void brush_lengths_scale(BrushSettings &brush, float by)
{
  for (float *length : {&brush.draw_size, &brush.taper_start_length, &brush.taper_end_length, &brush.fade_length}) {
    *length *= by;
  }
  if (brush.particle_unit == int(BrushParticleUnit::Pixels)) {
    brush.particle_size *= by;
  }
  for (BrushSettings &layer : brush.dual.tip) {
    brush_lengths_scale(layer, by);
  }
}

void style_lengths_scale(Style &style, float by)
{
  style.line_width *= by;
  brush_lengths_scale(style.brush, by);
}

int Curve::segment_count() const
{
  const int n = int(points.size());
  if (n < 2) {
    return 0;
  }
  return closed ? n : n - 1;
}

/* ---------------------------------------------------------------------------------
 * Curve geometry
 */

/* A handle worked out from the neighbours, for a point without its own yet. `mode` 0: smooth
 * (from curvature, weights and offsets), or straight when the curvature
 * is 0; 1: straight (a third of the way to the neighbour); 2: smooth even where curvature is 0. */
static float2 computed_handle(const VectorDrawing &drawing, const Curve &curve, int i, bool pre, int mode)
{
  const int n = int(curve.points.size());
  const CurvePoint &cp = curve.points[i];
  const float2 here = drawing.points[cp.point].pos;
  if (mode == 1 || (mode == 0 && cp.curvature <= 0.0f)) {
    /* A third of the way to the neighbour on that side; none past an open curve's end. */
    const int other = pre ? i - 1 : i + 1;
    if (n < 2 || (!curve.closed && (other < 0 || other >= n))) {
      return here;
    }
    const float2 there = drawing.points[curve.points[(other + n) % n].point].pos;
    return here + (there - here) / 3.0f;
  }
  const auto pos = [&](int index) { return drawing.points[curve.points[index].point].pos; };
  if (n < 2) {
    return here;
  }
  const auto in_range = [&](int p) {
    if (curve.closed) {
      return (p % n + n) % n;
    }
    return std::clamp(p, 0, n - 1);
  };
  const int post_id = in_range(i + 1);
  const int pre_id = in_range(i - 1);
  const int second_id = pre ? pre_id : post_id;
  if (second_id == i) {
    return here;
  }
  /* The tangent bisects the directions to the next point and from the previous one, not the line between the neighbours: a point with one neighbour close by (a cheek's
   * corner) keeps the curve's own direction there. */
  const float2 to_next = pos(post_id) - here, from_prev = here - pos(pre_id);
  const float next_len = length(to_next), prev_len = length(from_prev);
  float2 dir = (next_len > 1e-9f ? to_next / next_len : float2()) + (prev_len > 1e-9f ? from_prev / prev_len : float2());
  if (length(dir) < 1e-9f) {
    /* Neighbours straight back the way it came: across, as the old line between them was. */
    dir = pos(post_id) - pos(pre_id);
  }
  dir = normalize(dir);
  if (pre) {
    dir = -dir;
  }
  const float curvature = mode == 2 ? std::max(cp.curvature, CURVATURE_SMOOTH) : cp.curvature;
  const float len = distance(pos(second_id), here) * curvature * (pre ? cp.weight_in : cp.weight_out);
  return here + rotate(dir * len, pre ? cp.offset_in : cp.offset_out);
}

float2 curve_handle(const VectorDrawing &drawing, const Curve &curve, int i, bool pre)
{
  const CurvePoint &cp = curve.points[i];
  if (!cp.handles_set) {
    return computed_handle(drawing, curve, i, pre, 0);
  }
  return drawing.points[cp.point].pos + (pre ? cp.handle_in : cp.handle_out);
}

/* Stores handle offsets, keeping a channel without keys from treating it as an edit. */
static void set_handles(const VectorDrawing &drawing, CurvePoint &cp, float2 in, float2 out, bool quiet)
{
  (void)drawing;
  cp.handle_in = in;
  cp.handle_out = out;
  cp.handles_set = true;
  if (quiet) {
    /* Not an edit: without keys, this is the setup shape (no change from it). */
    for (const bool pre : {true, false}) {
      Channel<float2> &ch = pre ? cp.handle_in_keys : cp.handle_out_keys;
      if (!ch.animated()) {
        (pre ? cp.setup_in : cp.setup_out) = pre ? in : out;
        (pre ? cp.change_in : cp.change_out) = {};
        ch.last = {};
        ch.has_last = true;
      }
    }
  }
}


/* The frame-0 key, or for a value without keys the one from before any edit not yet recorded
 * (an edit away from frame 0 is about to become a key, not the setup). */
template<typename T> static T setup_of(const Channel<T> &ch, const T &value)
{
  return ch.animated() ? ch.evaluate(0) : (ch.has_last ? ch.last : value);
}

/* Just the points' setup-pose (frame 0) positions, light enough to build once per change. */
static VectorDrawing setup_points(const VectorDrawing &drawing)
{
  VectorDrawing setup;
  setup.points.resize(drawing.points.size());
  for (size_t i = 0; i < drawing.points.size(); i++) {
    setup.points[i].pos = point_setup_pos(drawing.points[i]);
  }
  return setup;
}

static Curve setup_curve(const Curve &curve)
{
  Curve c;
  c.closed = curve.closed;
  c.points = curve.points;
  for (CurvePoint &cp : c.points) {
    cp.curvature = setup_of(cp.curvature_keys, cp.curvature);
    cp.handles_set = false;
  }
  return c;
}

/* Curve point i's handles (offsets from it) as worked out from its neighbours in the setup
 * pose: what a point that never had its own handles looks like on frame 0. */
static void setup_handles(const VectorDrawing &setup, const Curve &curve, int i, float2 *r_in, float2 *r_out)
{
  const Curve c = setup_curve(curve);
  const float2 here = setup.points[c.points[i].point].pos;
  *r_in = computed_handle(setup, c, i, true, 0) - here;
  *r_out = computed_handle(setup, c, i, false, 0) - here;
}

/* Makes sure a point's handles are stored (so they can be moved by hand): what it shows now.
 * A channel without keys remembers the setup-pose handles as its value before this edit, so a
 * first key away from frame 0 keys frame 0 with the setup shape (anim/animation.hh). */
/* `setup_drawing` and `setup_c`: setup_points of the drawing and setup_curve of the curve, made once for many points (each is
 * a copy of every point). */
static void own_handles_with(VectorDrawing &drawing, Curve &curve, int i, const VectorDrawing &setup_drawing,
                             const Curve &setup_c)
{
  CurvePoint &cp = curve.points[i];
  if (cp.handles_set) {
    return;
  }
  const float2 here = drawing.points[cp.point].pos;
  const float2 in = computed_handle(drawing, curve, i, true, 0) - here;
  const float2 out = computed_handle(drawing, curve, i, false, 0) - here;
  const float2 rest = setup_drawing.points[setup_c.points[i].point].pos;
  const float2 setup_in = computed_handle(setup_drawing, setup_c, i, true, 0) - rest;
  const float2 setup_out = computed_handle(setup_drawing, setup_c, i, false, 0) - rest;
  cp.handle_in = in;
  cp.handle_out = out;
  cp.handles_set = true;
  /* Without keys, the setup shape is what the neighbours give in the setup pose, and what it
   * shows now (posed) is a change from it, as if just edited. */
  for (const bool pre : {true, false}) {
    Channel<float2> &ch = pre ? cp.handle_in_keys : cp.handle_out_keys;
    if (!ch.animated()) {
      float2 &setup = pre ? cp.setup_in : cp.setup_out;
      setup = pre ? setup_in : setup_out;
      (pre ? cp.change_in : cp.change_out) = handle_change(setup, pre ? in : out, 0.0f, pre);
      ch.last = {};
      ch.has_last = true;
    }
  }
}

static void own_handles(VectorDrawing &drawing, Curve &curve, int i)
{
  if (curve.points[i].handles_set) {
    return;
  }
  own_handles_with(drawing, curve, i, setup_points(drawing), setup_curve(curve));
}

/* own_handles for several points of one curve, the setup made once. */
static void own_handles_many(VectorDrawing &drawing, Curve &curve, const std::vector<int> &which)
{
  VectorDrawing setup;
  Curve setup_c;
  bool built = false;
  for (const int i : which) {
    if (curve.points[size_t(i)].handles_set) {
      continue;
    }
    if (!built) {
      setup = setup_points(drawing);
      setup_c = setup_curve(curve);
      built = true;
    }
    own_handles_with(drawing, curve, i, setup, setup_c);
  }
}

void point_pen_data_blend(MeshPoint &into, const MeshPoint &a, const MeshPoint &b, float t)
{
  const auto mix = [t](float x, float y) { return x + (y - x) * t; };
  const auto turn = [t](float x, float y) {
    float d = y - x;
    d -= 2.0f * PI * std::round(d / (2.0f * PI));
    return x + d * t;
  };
  into.opacity = mix(a.opacity, b.opacity);
  into.pressure = mix(a.pressure, b.pressure);
  into.tilt = mix(a.tilt, b.tilt);
  into.speed = mix(a.speed, b.speed);
  into.taper = mix(a.taper, b.taper);
  into.size_scale = mix(a.size_scale, b.size_scale);
  into.flow_scale = mix(a.flow_scale, b.flow_scale);
  into.stamp_turn = turn(a.stamp_turn, b.stamp_turn);
  into.azimuth = turn(a.azimuth, b.azimuth);
  into.size_fixed = a.size_fixed;
  into.flow_fixed = a.flow_fixed;
  into.added = true;
}

std::vector<char> drawing_traced_points(const VectorDrawing &drawing)
{
  std::vector<char> out(drawing.points.size(), 0);
  for (const Shape &shape : drawing.shapes) {
    for (const ShapeEdge &e : shape.edges) {
      if (e.curve < 0 || size_t(e.curve) >= drawing.curves.size()) {
        continue;
      }
      int from = 0, to = 0;
      curve_segment_points(drawing.curves[size_t(e.curve)], e.segment, &from, &to);
      for (const int p : {from, to}) {
        if (p >= 0 && size_t(p) < out.size()) {
          out[size_t(p)] = 1;
        }
      }
    }
  }
  return out;
}

void curve_point_set_handles(CurvePoint &cp, float2 in, float2 out)
{
  set_handles(VectorDrawing(), cp, in, out, true);
}

void drawing_init_handles(VectorDrawing &drawing)
{
  /* Handles are setup data: worked out from the setup pose, they hold on every frame. */
  VectorDrawing setup;
  bool built = false;
  for (Curve &curve : drawing.curves) {
    for (int i = 0; i < int(curve.points.size()); i++) {
      CurvePoint &cp = curve.points[i];
      if (cp.handles_set) {
        continue;
      }
      if (!built) {
        setup = setup_points(drawing);
        built = true;
      }
      float2 in, out;
      setup_handles(setup, curve, i, &in, &out);
      /* Smooth handles come out in line; keep them so. */
      cp.aligned = cp.curvature > 0.0f;
      set_handles(drawing, cp, in, out, true);
    }
  }
}

float2 handle_blend(float2 from, float2 to, float t)
{
  if (t >= 1.0f) {
    return to;
  }
  /* Exactly as it was where it needn't move: a rounding step off reads as an edit, and is keyed. */
  if (t <= 0.0f || from == to) {
    return from;
  }
  const float from_len = length(from), to_len = length(to);
  if (from_len <= 1e-9f || to_len <= 1e-9f) {
    return from + (to - from) * t;
  }
  const float turn = std::atan2(from.x * to.y - from.y * to.x, dot(from, to)) * t;
  const float len = from_len + (to_len - from_len) * t;
  const float2 dir = from / from_len;
  const float c = std::cos(turn), s = std::sin(turn);
  return float2(dir.x * c - dir.y * s, dir.x * s + dir.y * c) * len;
}

void curve_point_move_handle(VectorDrawing &drawing, Curve &curve, int i, bool pre, float2 pos, bool keep_other)
{
  own_handles(drawing, curve, i);
  CurvePoint &cp = curve.points[i];
  const float2 offset = pos - drawing.points[cp.point].pos;
  (pre ? cp.handle_in : cp.handle_out) = offset;
  if (cp.aligned && !keep_other && length(offset) > 1e-9f) {
    float2 &other = pre ? cp.handle_out : cp.handle_in;
    other = -normalize(offset) * length(other);
  }
}

void curve_point_align(VectorDrawing &drawing, Curve &curve, int i, bool turn_out)
{
  own_handles(drawing, curve, i);
  CurvePoint &cp = curve.points[i];
  const float2 in = cp.handle_in, out = cp.handle_out;
  if (turn_out ? length(in) > 1e-9f : length(out) <= 1e-9f) {
    if (length(in) > 1e-9f) {
      cp.handle_out = -normalize(in) * length(out);
    }
  }
  else if (length(out) > 1e-9f) {
    cp.handle_in = -normalize(out) * length(in);
  }
  cp.aligned = true;
}

void curve_point_align_both(VectorDrawing &drawing, Curve &curve, int i)
{
  own_handles(drawing, curve, i);
  CurvePoint &cp = curve.points[i];
  const float in_len = length(cp.handle_in), out_len = length(cp.handle_out);
  cp.aligned = true;
  if (in_len <= 1e-9f || out_len <= 1e-9f) {
    return;
  }
  /* Where the in handle points, and where the out handle would have it point: aligned, the two are the same. */
  const float2 a = cp.handle_in / in_len, b = -cp.handle_out / out_len;
  float2 back = a + b;
  if (length(back) < 1e-4f) {
    /* Folded back on each other: the way the curve runs through the point, from the one before to the one after. */
    const int n = int(curve.points.size());
    const bool has_before = curve.closed || i > 0, has_after = curve.closed || i + 1 < n;
    if (!has_before || !has_after) {
      return;
    }
    const float2 before = drawing.points[curve.points[size_t((i - 1 + n) % n)].point].pos;
    const float2 after = drawing.points[curve.points[size_t((i + 1) % n)].point].pos;
    back = before - after;
    if (length(back) < 1e-9f) {
      return;
    }
  }
  back = normalize(back);
  cp.handle_in = back * in_len;
  cp.handle_out = -back * out_len;
}

static float wrap_turn(float a);

/* One timeline of an aligned point's two handle channels (keys hold each handle's turn and growth from its setup):
 * the follower takes the other's turn at every frame either is keyed. `setup_frame`: an action's keys start after
 * frame 0, which is the setup (no change). */
static bool align_timeline(std::vector<Key<float2>> &in, std::vector<Key<float2>> &out, AlignFollow follow,
                           bool setup_frame)
{
  if (in.empty() && out.empty()) {
    return false;
  }
  const auto evaluated = [setup_frame](const std::vector<Key<float2>> &keys) {
    Channel<float2> ch;
    ch.keys = keys;
    if (setup_frame && !keys.empty() && !ch.key_at(0)) {
      ch.set_key(0, float2());
    }
    return ch;
  };
  const Channel<float2> ci = evaluated(in), co = evaluated(out);
  const CycleKeysOwnValues own_values;
  std::set<int> frames;
  for (const auto *keys : {&in, &out}) {
    for (const Key<float2> &k : *keys) {
      frames.insert(k.frame);
    }
  }
  const auto value = [](const Channel<float2> &ch, int frame) { return ch.animated() ? ch.evaluate(frame) : float2(); };
  /* `lead`: the keys whose interpolation (and the rest of how they play) the rebuilt ones take on the frames both are
   * keyed on, or the two would turn apart between keys. */
  const auto rebuilt = [&](const std::vector<Key<float2>> &own, const std::vector<Key<float2>> &other,
                           const Channel<float2> &own_ch, const auto &turn, const std::vector<Key<float2>> *lead) {
    std::vector<Key<float2>> keys;
    for (const int f : frames) {
      const auto at = [f](const Key<float2> &k) { return k.frame == f; };
      const auto mine = std::find_if(own.begin(), own.end(), at);
      /* A frame only the other is keyed on takes its key's timing. */
      Key<float2> k = mine != own.end() ? *mine : *std::find_if(other.begin(), other.end(), at);
      if (lead) {
        if (const auto led = std::find_if(lead->begin(), lead->end(), at); led != lead->end()) {
          key_settings_apply(k, key_settings(*led));
        }
      }
      k.frame = f;
      k.value = float2(turn(f), value(own_ch, f).y);
      keys.push_back(k);
    }
    return keys;
  };
  const std::vector<Key<float2>> was_in = in, was_out = out;
  if (follow == AlignFollow::In) {
    in = rebuilt(was_in, was_out, ci, [&](int f) { return value(co, f).x; }, &was_out);
  }
  else if (follow == AlignFollow::Out) {
    out = rebuilt(was_out, was_in, co, [&](int f) { return value(ci, f).x; }, &was_in);
  }
  else {
    const auto halfway = [&](int f) {
      const float a = value(ci, f).x;
      return a + wrap_turn(value(co, f).x - a) * 0.5f;
    };
    in = rebuilt(was_in, was_out, ci, halfway, nullptr);
    out = rebuilt(was_out, was_in, co, halfway, &was_in);
  }
  const auto same = [](const std::vector<Key<float2>> &a, const std::vector<Key<float2>> &b) {
    return a.size() == b.size() && std::equal(a.begin(), a.end(), b.begin(), [](const Key<float2> &x, const Key<float2> &y) {
             return x.frame == y.frame && x.value == y.value && key_settings(x) == key_settings(y);
           });
  };
  return !same(in, was_in) || !same(out, was_out);
}

bool curve_point_align_keys(CurvePoint &cp, AlignFollow follow)
{
  Channel<float2> &ci = cp.handle_in_keys, &co = cp.handle_out_keys;
  bool changed = false;
  /* The setups in line first: then the same turn keeps them so. */
  const float2 si = handle_setup(cp, true), so = handle_setup(cp, false);
  const float li = length(si), lo = length(so);
  float2 new_in = si, new_out = so;
  if (li > 1e-9f && lo > 1e-9f) {
    if (follow == AlignFollow::In) {
      new_in = -so / lo * li;
    }
    else if (follow == AlignFollow::Out) {
      new_out = -si / li * lo;
    }
    else if (const float2 back = si / li - so / lo; length(back) > 1e-6f) {
      new_in = normalize(back) * li;
      new_out = -normalize(back) * lo;
    }
  }
  else {
    /* A setup handle with no length points nowhere: its keys' turns are measured from pointing back (an in handle) or
     * on (an out handle, handle_from_change). It takes a length too small to see, in line with the other (or along
     * those, as its turns were measured), its keys measured again from it below so each frame shows the handle it
     * did. */
    const float tiny = 1e-5f;
    if (li > 1e-9f) {
      new_out = -si / li * tiny;
    }
    else if (lo > 1e-9f) {
      new_in = -so / lo * tiny;
    }
    else {
      new_in = float2(-tiny, 0.0f);
      new_out = float2(tiny, 0.0f);
    }
  }
  std::set<std::string> names;
  for (const auto *ch : {&ci, &co}) {
    for (const auto &[name, keys] : ch->actions) {
      names.insert(name);
    }
  }
  const bool keyed = ci.animated() || co.animated() || !names.empty();
  if (!keyed) {
    return false;
  }
  if (li <= 1e-9f || lo <= 1e-9f) {
    for (const bool in : {true, false}) {
      const float2 was = in ? si : so, now = in ? new_in : new_out;
      if (now == was) {
        continue;
      }
      Channel<float2> &ch = in ? ci : co;
      if (!ch.animated() && ch.actions.empty()) {
        /* Never keyed: the handle is its setup. */
        (in ? cp.handle_in : cp.handle_out) = now;
        (in ? cp.change_in : cp.change_out) = {};
        ch.last = {};
        ch.has_last = true;
        continue;
      }
      const auto remeasure = [&](std::vector<Key<float2>> &keys) {
        float near_turn = 0.0f;
        for (Key<float2> &k : keys) {
          /* Frame 0 is the setup itself: no change from it. */
          k.value = k.frame == 0 ? float2() : handle_change(now, handle_from_change(was, k.value, in), near_turn, in);
          near_turn = k.value.x;
        }
      };
      remeasure(ch.keys);
      for (auto &[name, keys] : ch.actions.writable()) {
        remeasure(keys);
      }
    }
  }
  /* Keys with no setup of their own yet: the handle as it is. */
  cp.setup_in = new_in;
  cp.setup_out = new_out;
  changed = new_in != si || new_out != so;
  changed |= align_timeline(ci.keys, co.keys, follow, false);
  for (const std::string &name : names) {
    changed |= curve_point_align_action_keys(cp, name, follow);
  }
  for (Channel<float2> *ch : {&ci, &co}) {
    ch->has_last = true;
  }
  return changed;
}

bool curve_point_align_action_keys(CurvePoint &cp, const std::string &name, AlignFollow follow)
{
  Channel<float2> &ci = cp.handle_in_keys, &co = cp.handle_out_keys;
  std::vector<Key<float2>> in, out;
  if (auto it = ci.actions.find(name); it != ci.actions.end()) {
    in = it->second;
  }
  if (auto it = co.actions.find(name); it != co.actions.end()) {
    out = it->second;
  }
  /* "" is the mainline, put away while an action is edited: it has its own frame 0. */
  if (!align_timeline(in, out, follow, !name.empty())) {
    return false;
  }
  for (auto [ch, keys] : {std::pair{&ci, &in}, std::pair{&co, &out}}) {
    if (keys->empty()) {
      ch->actions.erase(name);
    }
    else {
      ch->actions[name] = *keys;
    }
  }
  return true;
}

void curve_segment_points(const Curve &curve, int segment, int *r_from, int *r_to)
{
  const int n = int(curve.points.size());
  *r_from = curve.points[segment].point;
  *r_to = curve.points[(segment + 1) % n].point;
}

float SegmentWidths::at(float blend) const
{
  const float s = std::clamp(blend, 0.0f, 1.0f), s2 = s * s, s3 = s2 * s;
  const float r = (2.0f * s3 - 3.0f * s2 + 1.0f) * r0 + (s3 - 2.0f * s2 + s) * m0 + (-2.0f * s3 + 3.0f * s2) * r1 +
                  (s3 - s2) * m1;
  /* Monotone already; the clamp only catches rounding. */
  return std::clamp(r, std::min(r0, r1), std::max(r0, r1));
}

float bezier_length_share(const float2 ctrl[4], float t)
{
  constexpr int STEPS = 32;
  const float at = std::clamp(t, 0.0f, 1.0f);
  float upto = 0.0f, total = 0.0f;
  float2 last = ctrl[0];
  for (int i = 1; i <= STEPS; i++) {
    const float u = float(i) / float(STEPS);
    const float2 p = bezier_eval(ctrl, u);
    const float piece = distance(last, p);
    total += piece;
    if (u <= at) {
      upto += piece;
    }
    else if (float(i - 1) / float(STEPS) < at) {
      upto += distance(last, bezier_eval(ctrl, at));
    }
    last = p;
  }
  return total > 1e-12f ? upto / total : at;
}

/* A segment's length, near enough to weigh slopes by: between its chord and its control polygon. */
static float segment_length_rough(const VectorDrawing &drawing, const Curve &curve, int segment)
{
  float2 c[4];
  curve_segment_bezier(drawing, curve, segment, c);
  return 0.5f * (distance(c[0], c[3]) + distance(c[0], c[1]) + distance(c[1], c[2]) + distance(c[2], c[3]));
}

/* A point's slope (width per length) from the secants either side: Brodlie's weighted harmonic mean, which keeps the
 * curve between its points' widths; level where they turn back. */
static float width_slope(float before, float before_length, float after, float after_length)
{
  if (before * after <= 0.0f) {
    return 0.0f;
  }
  const float w0 = 2.0f * after_length + before_length, w1 = after_length + 2.0f * before_length;
  return (w0 + w1) / (w0 / before + w1 / after);
}

SegmentWidths segment_widths(float r0, float r1, float length, float before_change, float before_length,
                             float after_change, float after_length)
{
  SegmentWidths w;
  w.r0 = r0;
  w.r1 = r1;
  const float d = r1 - r0;
  if (d == 0.0f) {
    return w;
  }
  if (length <= 1e-9f) {
    w.m0 = w.m1 = d;
    return w;
  }
  const float here = d / length;
  w.m0 = (before_length > 1e-9f ? width_slope(before_change / before_length, before_length, here, length) : here) *
         length;
  w.m1 = (after_length > 1e-9f ? width_slope(here, length, after_change / after_length, after_length) : here) *
         length;
  return w;
}

SegmentWidths curve_segment_widths(const VectorDrawing &drawing, const Curve &curve, int segment)
{
  const int n = int(curve.points.size());
  const int segments = curve.closed ? n : n - 1;
  int from = 0, to = 0;
  curve_segment_points(curve, segment, &from, &to);
  const float r0 = drawing.points[size_t(from)].radius, r1 = drawing.points[size_t(to)].radius;
  if (r1 == r0) {
    return segment_widths(r0, r1, 0.0f, 0.0f, 0.0f, 0.0f, 0.0f);
  }
  const float length = segment_length_rough(drawing, curve, segment);
  /* A neighbouring run's change and length (length 0: none, or one too short to say). */
  const auto run = [&](int other, float *r_change, float *r_length) {
    *r_change = *r_length = 0.0f;
    if (other < 0 || other >= segments || segments < 2) {
      return;
    }
    int a = 0, b = 0;
    curve_segment_points(curve, other, &a, &b);
    *r_change = drawing.points[size_t(b)].radius - drawing.points[size_t(a)].radius;
    *r_length = segment_length_rough(drawing, curve, other);
  };
  float before_change, before_length, after_change, after_length;
  run(curve.closed ? (segment + segments - 1) % segments : segment - 1, &before_change, &before_length);
  run(curve.closed ? (segment + 1) % segments : segment + 1, &after_change, &after_length);
  return segment_widths(r0, r1, length, before_change, before_length, after_change, after_length);
}

void curve_segment_bezier(const VectorDrawing &drawing, const Curve &curve, int segment, float2 r_ctrl[4])
{
  const int n = int(curve.points.size());
  const int next = (segment + 1) % n;
  r_ctrl[0] = drawing.points[curve.points[segment].point].pos;
  r_ctrl[1] = curve_handle(drawing, curve, segment, false);
  r_ctrl[2] = curve_handle(drawing, curve, next, true);
  r_ctrl[3] = drawing.points[curve.points[next].point].pos;
}

std::vector<bool> drawing_grid_nodes(const VectorDrawing &drawing)
{
  if (drawing.grids.empty()) {
    return {};
  }
  std::unordered_map<uint64_t, int> index;
  for (int i = 0; i < int(drawing.points.size()); i++) {
    index.emplace(drawing.points[size_t(i)].id, i);
  }
  std::vector<bool> r(drawing.points.size(), false);
  for (const DrawingGrid &grid : drawing.grids) {
    for (const uint64_t id : grid.nodes) {
      if (const auto it = index.find(id); it != index.end()) {
        r[size_t(it->second)] = true;
      }
    }
  }
  return r;
}

void bezier_grid_side(float2 ctrl[4], bool from_node, bool to_node)
{
  const float2 third = (ctrl[3] - ctrl[0]) * (1.0f / 3.0f);
  const float reach = length(third);
  if (reach < 1e-12f) {
    return;
  }
  /* The part of a third added, from all of it for a handle of no length to none for one a third long: no jump as a
   * handle is pulled out. */
  const auto lengthen = [&](float2 &handle, float2 end, float2 along) {
    const float w = 1.0f - length(handle - end) / reach;
    if (w > 0.0f) {
      handle = handle + along * w;
    }
  };
  if (from_node) {
    lengthen(ctrl[1], ctrl[0], third);
  }
  if (to_node) {
    lengthen(ctrl[2], ctrl[3], third * -1.0f);
  }
}

float2 bezier_eval(const float2 c[4], float t)
{
  const float u = 1.0f - t;
  return c[0] * (u * u * u) + c[1] * (3.0f * u * u * t) + c[2] * (3.0f * u * t * t) + c[3] * (t * t * t);
}

float2 bezier_sample(const float2 c[4], int i, int steps)
{
  if (2 * i == steps) {
    return ((c[0] + c[3]) + (c[1] + c[2]) * 3.0f) * 0.125f;
  }
  if (2 * i < steps) {
    return bezier_eval(c, float(i) / float(steps));
  }
  const float2 reversed[4] = {c[3], c[2], c[1], c[0]};
  return bezier_eval(reversed, float(steps - i) / float(steps));
}

int bezier_steps(const float2 ctrl[4], int min_steps, float tolerance)
{
  if (tolerance <= 0.0f) {
    return min_steps;
  }
  /* Wang's formula: n pieces keep a cubic within `tolerance` of its chords when
   * n >= sqrt(3/4 * L / tolerance), L the larger second difference of the control points. Each worked out as
   * (outer + outer) - 2 inner, which gives the very same number for the segment run the other way, so two outlines
   * sharing an edge cut it into as many pieces (and bezier_sample gives them the same points). */
  const float L = std::max(length((ctrl[0] + ctrl[2]) - ctrl[1] * 2.0f), length((ctrl[1] + ctrl[3]) - ctrl[2] * 2.0f));
  const int n = int(std::ceil(std::sqrt(0.75f * L / tolerance)));
  return std::clamp(n, min_steps, 1024);
}

void curve_segment_sample(const VectorDrawing &drawing, const Curve &curve, int segment, int steps,
                          std::vector<float2> &r_points, float tolerance)
{
  float2 ctrl[4];
  curve_segment_bezier(drawing, curve, segment, ctrl);
  steps = bezier_steps(ctrl, steps, tolerance);
  for (int i = 0; i < steps; i++) {
    r_points.push_back(bezier_sample(ctrl, i, steps));
  }
}

bool drawing_ensure_ids(VectorDrawing &drawing)
{
  /* Nearly always every id is there and its own (this runs before each undo step, over every drawing):
   * seen with a sorted list, without a set's allocation per point. */
  {
    std::vector<uint64_t> point_ids, shape_ids;
    point_ids.reserve(drawing.points.size());
    shape_ids.reserve(drawing.shapes.size());
    bool fine = true;
    for (const MeshPoint &p : drawing.points) {
      fine = fine && p.id != 0 && p.id < drawing.next_id;
      point_ids.push_back(p.id);
    }
    for (const Shape &sh : drawing.shapes) {
      fine = fine && sh.id != 0 && sh.id < drawing.next_id;
      shape_ids.push_back(sh.id);
    }
    if (fine) {
      std::sort(point_ids.begin(), point_ids.end());
      std::sort(shape_ids.begin(), shape_ids.end());
      if (std::adjacent_find(point_ids.begin(), point_ids.end()) == point_ids.end() &&
          std::adjacent_find(shape_ids.begin(), shape_ids.end()) == shape_ids.end())
      {
        return false;
      }
    }
  }
  for (const MeshPoint &p : drawing.points) {
    drawing.next_id = std::max(drawing.next_id, p.id + 1);
  }
  for (const Shape &s : drawing.shapes) {
    drawing.next_id = std::max(drawing.next_id, s.id + 1);
  }
  bool changed = false;
  std::set<uint64_t> seen;
  for (MeshPoint &p : drawing.points) {
    if (p.id == 0 || !seen.insert(p.id).second) {
      const uint64_t copied = p.id;
      p.id = drawing.next_id++;
      seen.insert(p.id);
      changed = true;
      /* A copy (Duplicate) is in its original's point groups too, with its weights. */
      for (PointGroup &g : drawing.groups) {
        if (const auto it = g.weights.find(copied); copied != 0 && it != g.weights.end()) {
          g.weights[p.id] = it->second;
        }
      }
    }
  }
  seen.clear();
  for (Shape &s : drawing.shapes) {
    if (s.id == 0 || !seen.insert(s.id).second) {
      s.id = drawing.next_id++;
      seen.insert(s.id);
      changed = true;
    }
  }
  return changed;
}

std::string drawing_group_unique_name(const VectorDrawing &drawing, const std::string &base)
{
  const auto taken = [&](const std::string &name) {
    return std::any_of(drawing.groups.begin(), drawing.groups.end(), [&](const PointGroup &g) { return g.name == name; });
  };
  if (!taken(base)) {
    return base;
  }
  for (int n = 1;; n++) {
    char suffix[16];
    std::snprintf(suffix, sizeof(suffix), ".%03d", n);
    if (!taken(base + suffix)) {
      return base + suffix;
    }
  }
}

void drawing_groups_prune(VectorDrawing &drawing)
{
  /* A grid with a node gone is ordinary drawing from then on. */
  std::erase_if(drawing.grids, [&](const DrawingGrid &g) { return !grid_valid(drawing, g); });
  if (drawing.groups.empty()) {
    return;
  }
  std::set<uint64_t> ids;
  for (const MeshPoint &p : drawing.points) {
    ids.insert(p.id);
  }
  for (PointGroup &g : drawing.groups) {
    std::erase_if(g.weights, [&](const auto &entry) { return !ids.contains(entry.first); });
  }
}

int drawing_point_index(const VectorDrawing &drawing, uint64_t id)
{
  for (int i = 0; i < int(drawing.points.size()); i++) {
    if (drawing.points[i].id == id) {
      return i;
    }
  }
  return -1;
}

int drawing_active_point(const VectorDrawing &drawing)
{
  if (drawing.active_point == 0) {
    return -1;
  }
  const int p = drawing_point_index(drawing, drawing.active_point);
  return p >= 0 && drawing.points[size_t(p)].selected ? p : -1;
}

int drawing_shape_index(const VectorDrawing &drawing, uint64_t id)
{
  for (int i = 0; i < int(drawing.shapes.size()); i++) {
    if (drawing.shapes[i].id == id) {
      return i;
    }
  }
  return -1;
}

void drawing_keys_drop(VectorDrawing &drawing)
{
  for (MeshPoint &p : drawing.points) {
    p.pos_keys = Channel<float2>::traced_place();
    p.radius_keys = {};
  }
  for (Curve &curve : drawing.curves) {
    for (CurvePoint &cp : curve.points) {
      cp.curvature_keys = {};
      cp.handle_in_keys = {};
      cp.handle_out_keys = {};
    }
  }
}

/* A colour as it is on frame 0, `color` being what shows: its key there, or its own without what the actions add. */
static Color color_setup(const ColorKeys &keys, Color color)
{
  if (!keys.made()) {
    return color;
  }
  for (size_t i = 0; i < COLOR_PARTS; i++) {
    const Channel<float> &ch = keys[i];
    color_part(color, i) = ch.animated() ? ch.evaluate(0) : color_part(color, i) - ch.from_action_bones - ch.fix_between;
  }
  return color_in_range(color);
}

VectorDrawing drawing_setup_pose(const VectorDrawing &drawing)
{
  VectorDrawing setup = drawing;
  for (MeshPoint &p : setup.points) {
    p.pos = point_setup_pos(p);
    p.radius = setup_of(p.radius_keys, p.radius);
  }
  for (Curve &curve : setup.curves) {
    for (CurvePoint &cp : curve.points) {
      cp.curvature = setup_of(cp.curvature_keys, cp.curvature);
      cp.handle_in = handle_setup(cp, true);
      cp.handle_out = handle_setup(cp, false);
    }
  }
  for (Shape &shape : setup.shapes) {
    shape.smoothing = setup_of(shape.smoothing_keys, shape.smoothing);
    shape_each_color(shape, [](const ColorKeys &keys, Color &color, bool /*fill*/) { color = color_setup(keys, color); });
  }
  return setup;
}

Color shape_setup_color(const Shape &shape, bool fill)
{
  return fill ? color_setup(shape.fill_color_keys, shape.style.fill) : color_setup(shape.line_color_keys, shape.style.line);
}

void shape_color_keys_drop(Shape &shape)
{
  shape_each_color(shape, [](ColorKeys &keys, Color &color, bool /*fill*/) {
    for (size_t i = 0; i < COLOR_PARTS && keys.made(); i++) {
      color_part(color, i) -= keys[i].from_action_bones + keys[i].fix_between;
    }
    color = keys.made() ? color_in_range(color) : color;
    keys.clear();
  });
}

/* A line's edges in order from one end to the other (or round) where it runs through a point more than once: there it
 * goes on along the curve it is on, as it was drawn. False where they are no such line. */
static bool line_walk(const VectorDrawing &drawing, const Shape &shape, std::vector<OrientedEdge> &r_chain, bool *r_closed)
{
  struct Way {
    size_t edge;
    bool reversed;
    int to;
  };
  std::map<int, std::vector<Way>> from;
  for (size_t i = 0; i < shape.edges.size(); i++) {
    const ShapeEdge &e = shape.edges[i];
    int a, b;
    curve_segment_points(drawing.curves[size_t(e.curve)], e.segment, &a, &b);
    from[a].push_back({i, false, b});
    from[b].push_back({i, true, a});
  }
  std::vector<int> loose;
  for (const auto &[point, ways] : from) {
    if (ways.size() % 2 == 1) {
      loose.push_back(point);
    }
  }
  if (loose.size() > 2) {
    return false;
  }
  int first, unused;
  curve_segment_points(drawing.curves[size_t(shape.edges[0].curve)], shape.edges[0].segment, &first, &unused);
  /* From the first edge's start where the line can begin there, which keeps the way it was drawn. */
  std::vector<int> starts = loose.empty() ? std::vector<int>{first} : loose;
  std::stable_partition(starts.begin(), starts.end(), [&](int p) { return p == first; });
  for (const int start : starts) {
    for (const Way &begin : from[start]) {
      std::vector<bool> used(shape.edges.size(), false);
      std::vector<OrientedEdge> chain;
      int at = start;
      for (const Way *next = &begin; next;) {
        const Way way = *next;
        used[way.edge] = true;
        chain.push_back({shape.edges[way.edge], way.reversed});
        at = way.to;
        next = nullptr;
        const std::vector<Way> &ways = from[at];
        const ShapeEdge &on = shape.edges[way.edge];
        const int segments = drawing.curves[size_t(on.curve)].segment_count();
        for (const Way &w : ways) {
          const ShapeEdge &e = shape.edges[w.edge];
          const int along = way.reversed ? (on.segment + segments - 1) % segments : (on.segment + 1) % segments;
          if (!used[w.edge] && (ways.size() == 2 || (e.curve == on.curve && e.segment == along && w.reversed == way.reversed))) {
            next = &w;
            break;
          }
        }
      }
      if (chain.size() == shape.edges.size()) {
        r_chain = std::move(chain);
        *r_closed = at == start;
        return true;
      }
    }
  }
  return false;
}

bool shape_chain(const VectorDrawing &drawing, const Shape &shape, std::vector<OrientedEdge> &r_chain,
                 bool *r_closed)
{
  r_chain.clear();
  *r_closed = false;
  if (shape.edges.empty()) {
    return false;
  }
  using Oriented = OrientedEdge;
  /* Chain the edges by shared points, so the order they're stored in doesn't matter. */
  const auto ends = [&](const ShapeEdge &e, int *from, int *to) {
    curve_segment_points(drawing.curves[e.curve], e.segment, from, to);
  };
  std::vector<bool> used(shape.edges.size(), false);
  std::deque<Oriented> chain;
  int first_from, last_to;
  ends(shape.edges[0], &first_from, &last_to);
  chain.push_back({shape.edges[0], false});
  used[0] = true;
  bool grew = true;
  while (grew) {
    grew = false;
    for (size_t i = 0; i < shape.edges.size(); i++) {
      if (used[i]) {
        continue;
      }
      int a, b;
      ends(shape.edges[i], &a, &b);
      if (a == last_to || b == last_to) {
        const bool reversed = (b == last_to);
        chain.push_back({shape.edges[i], reversed});
        last_to = reversed ? a : b;
      }
      else if (a == first_from || b == first_from) {
        const bool reversed = (a == first_from);
        chain.push_front({shape.edges[i], reversed});
        first_from = reversed ? b : a;
      }
      else {
        continue;
      }
      used[i] = true;
      grew = true;
      /* Round to its start: a loop, which a line running on from it (a joined shape's) doesn't take open. */
      if (first_from == last_to && chain.size() > 1) {
        grew = false;
        break;
      }
    }
  }
  const bool connected = std::all_of(used.begin(), used.end(), [](bool u) { return u; });
  if (!connected && !shape.has_fill && line_walk(drawing, shape, r_chain, r_closed)) {
    return true;
  }
  r_chain.assign(chain.begin(), chain.end());
  *r_closed = (first_from == last_to) && chain.size() > 1;
  return connected;
}

bool shape_outline(const VectorDrawing &drawing, const Shape &shape, int min_steps,
                   std::vector<float2> &r_points, std::vector<float> *r_radii, bool *r_closed,
                   std::vector<bool> *r_visible, std::vector<StrokeJoin> *r_joins, float tolerance,
                   std::vector<float> *r_opacity)
{
  if (r_joins) {
    r_joins->clear();
  }
  if (r_opacity) {
    r_opacity->clear();
  }

  r_points.clear();
  if (r_radii) {
    r_radii->clear();
  }
  if (r_visible) {
    r_visible->clear();
  }
  *r_closed = false;
  std::vector<OrientedEdge> chain;
  bool closed = false;
  const bool connected = shape_chain(drawing, shape, chain, &closed);
  if (chain.empty()) {
    return false;
  }
  for (const OrientedEdge &o : chain) {
    const Curve &curve = drawing.curves[o.edge.curve];
    float2 ctrl[4];
    curve_segment_bezier(drawing, curve, o.edge.segment, ctrl);
    int from, to;
    curve_segment_points(curve, o.edge.segment, &from, &to);
    if (o.reversed) {
      std::swap(ctrl[0], ctrl[3]);
      std::swap(ctrl[1], ctrl[2]);
      std::swap(from, to);
    }
    const int steps_per_segment = bezier_steps(ctrl, min_steps, tolerance);
    SegmentWidths widths;
    if (r_radii) {
      widths = curve_segment_widths(drawing, curve, o.edge.segment);
      if (o.reversed) {
        widths = widths.reversed();
      }
    }
    const float o0 = drawing.points[from].opacity, o1 = drawing.points[to].opacity;
    const bool visible = !curve.points[o.edge.segment].edge_hidden;
    /* Where another look's line goes on (a sub shape's own, anim/shape_tree.hh): a run ending here ends flat. */
    const bool joined = curve.points[size_t(o.reversed ? (o.edge.segment + 1) % int(curve.points.size()) : o.edge.segment)]
                            .line_joined;
    /* The radius blends by distance along the segment, not by the curve parameter: samples
     * bunch up near points (a peaked segment eases in and out), and blending by parameter
     * would bend a tapered stroke's straight edges there. */
    std::vector<float2> samples(steps_per_segment + 1);
    std::vector<float> along(steps_per_segment + 1, 0.0f);
    for (int i = 0; i <= steps_per_segment; i++) {
      samples[i] = bezier_sample(ctrl, i, steps_per_segment);
      if (i > 0) {
        along[i] = along[i - 1] + distance(samples[i - 1], samples[i]);
      }
    }
    const float total = along.back();
    for (int i = 0; i < steps_per_segment; i++) {
      r_points.push_back(samples[i]);
      const float blend = total > 1e-9f ? along[i] / total : float(i) / float(steps_per_segment);
      if (r_radii) {
        r_radii->push_back(widths.at(blend));
      }
      if (r_opacity) {
        r_opacity->push_back(o0 + (o1 - o0) * blend);
      }
      if (r_visible) {
        r_visible->push_back(visible);
      }
      if (r_joins) {
        r_joins->push_back(i != 0 ? StrokeJoin::Smooth : joined ? StrokeJoin::Sharp : StrokeJoin::Round);
      }
    }
  }
  *r_closed = closed;
  if (!*r_closed) {
    /* Open runs end on their last point. */
    int last_to, unused;
    const OrientedEdge &end = chain.back();
    curve_segment_points(drawing.curves[end.edge.curve], end.edge.segment, &unused, &last_to);
    if (end.reversed) {
      last_to = unused;
    }
    r_points.push_back(drawing.points[last_to].pos);
    if (r_radii) {
      r_radii->push_back(drawing.points[last_to].radius);
    }
    if (r_opacity) {
      r_opacity->push_back(drawing.points[last_to].opacity);
    }
    if (r_visible) {
      r_visible->push_back(false);
    }
    if (r_joins) {
      r_joins->push_back(StrokeJoin::Round);
    }
  }
  return connected;
}

/* An outline-only shape's runs where its lines meet three or more at a point (a grid's crossings, a branch):
 * each curve's run of segments on its own, joined to another only where just those two meet. Walking edges
 * into chains could turn back on itself there, and a stroke folded on itself draws as a hairline. Empty when
 * no point has three edges (the shape is chained as before). */
static std::vector<Shape> shape_line_runs(const VectorDrawing &drawing, const Shape &shape)
{
  std::map<int, int> degree;
  const auto ends = [&](const ShapeEdge &e, int *a, int *b) {
    curve_segment_points(drawing.curves[size_t(e.curve)], e.segment, a, b);
  };
  bool junction = false;
  for (const ShapeEdge &e : shape.edges) {
    int a, b;
    ends(e, &a, &b);
    junction |= ++degree[a] >= 3;
    junction |= ++degree[b] >= 3;
  }
  if (!junction) {
    return {};
  }
  /* Each curve's segments in the shape, in runs of neighbours along it (round the end of a closed curve). */
  struct Run {
    std::vector<ShapeEdge> edges;
    int first, last;
  };
  std::vector<Run> runs;
  std::vector<int> order;
  for (const ShapeEdge &e : shape.edges) {
    if (std::find(order.begin(), order.end(), e.curve) == order.end()) {
      order.push_back(e.curve);
    }
  }
  for (const int c : order) {
    const Curve &curve = drawing.curves[size_t(c)];
    std::vector<int> segs;
    for (const ShapeEdge &e : shape.edges) {
      if (e.curve == c) {
        segs.push_back(e.segment);
      }
    }
    std::sort(segs.begin(), segs.end());
    segs.erase(std::unique(segs.begin(), segs.end()), segs.end());
    std::vector<std::vector<int>> pieces;
    for (const int s : segs) {
      if (pieces.empty() || pieces.back().back() != s - 1) {
        pieces.push_back({});
      }
      pieces.back().push_back(s);
    }
    if (curve.closed && pieces.size() > 1 && pieces.front().front() == 0 &&
        pieces.back().back() == curve.segment_count() - 1)
    {
      pieces.back().insert(pieces.back().end(), pieces.front().begin(), pieces.front().end());
      pieces.erase(pieces.begin());
    }
    for (const std::vector<int> &piece : pieces) {
      Run run;
      for (const int s : piece) {
        run.edges.push_back({c, s});
      }
      int a, b;
      ends(run.edges.front(), &a, &b);
      run.first = a;
      ends(run.edges.back(), &a, &b);
      run.last = b;
      runs.push_back(std::move(run));
    }
  }
  /* Runs meeting at a point only the two of them reach join into one (the order of a run's edges doesn't
   * matter: drawing chains them by their points). */
  bool joined = true;
  while (joined) {
    joined = false;
    for (size_t i = 0; i < runs.size() && !joined; i++) {
      for (size_t j = i + 1; j < runs.size() && !joined; j++) {
        Run &r = runs[i];
        const Run &q = runs[j];
        if (r.first == r.last || q.first == q.last) {
          continue;
        }
        for (const int p : {r.first, r.last}) {
          if (degree[p] != 2 || (q.first != p && q.last != p)) {
            continue;
          }
          const int r_other = p == r.first ? r.last : r.first, q_other = p == q.first ? q.last : q.first;
          r.edges.insert(r.edges.end(), q.edges.begin(), q.edges.end());
          r.first = r_other;
          r.last = q_other;
          runs.erase(runs.begin() + std::ptrdiff_t(j));
          joined = true;
          break;
        }
      }
    }
  }
  std::vector<Shape> out;
  for (const Run &run : runs) {
    Shape s = shape;
    s.edges = run.edges;
    out.push_back(std::move(s));
  }
  return out;
}

std::vector<Shape> shape_runs(const VectorDrawing &drawing, const Shape &shape)
{
  if (!shape.has_fill && shape.edges.size() > 2) {
    std::vector<Shape> lines = shape_line_runs(drawing, shape);
    if (!lines.empty()) {
      return lines;
    }
  }
  std::vector<OrientedEdge> chain;
  bool closed = false;
  if (shape.edges.empty() || shape_chain(drawing, shape, chain, &closed)) {
    return {shape};
  }
  std::vector<Shape> runs;
  Shape rest = shape;
  while (!rest.edges.empty()) {
    shape_chain(drawing, rest, chain, &closed);
    Shape run = shape;
    run.edges.clear();
    for (const OrientedEdge &o : chain) {
      run.edges.push_back(o.edge);
      std::erase(rest.edges, o.edge);
    }
    runs.push_back(std::move(run));
  }
  return runs;
}

/* ---------------------------------------------------------------------------------
 * The shape tree
 */

bool shape_closed_all(const VectorDrawing &drawing, const Shape &shape)
{
  if (shape.edges.empty()) {
    return false;
  }
  std::vector<OrientedEdge> chain;
  for (const Shape &run : shape_runs(drawing, shape)) {
    bool closed = false;
    if (!shape_chain(drawing, run, chain, &closed) || !closed) {
      return false;
    }
  }
  return true;
}

bool drawing_has_shape_tree(const VectorDrawing &drawing)
{
  return std::any_of(drawing.shapes.begin(), drawing.shapes.end(),
                     [](const Shape &s) { return s.parent != 0 || !s.shown; });
}

std::vector<int> shape_children(const VectorDrawing &drawing, uint64_t id)
{
  std::vector<int> out;
  if (id == 0) {
    return out;
  }
  for (int s = 0; s < int(drawing.shapes.size()); s++) {
    if (drawing.shapes[s].parent == id) {
      out.push_back(s);
    }
  }
  return out;
}

/* The sub shapes of shape `from`, about to be part of shape `into`, go on under that one. */
static void shape_children_take(VectorDrawing &drawing, uint64_t from, uint64_t into)
{
  if (from == 0 || into == 0 || from == into) {
    return;
  }
  const auto parent_of = [&](uint64_t id) -> uint64_t {
    const int s = drawing_shape_index(drawing, id);
    return s < 0 ? 0 : drawing.shapes[size_t(s)].parent;
  };
  /* (Under it itself: it takes its place first.) */
  uint64_t up = parent_of(into);
  for (size_t n = 0; n < drawing.shapes.size() && up != 0 && up != from; n++) {
    up = parent_of(up);
  }
  if (up == from) {
    drawing.shapes[size_t(drawing_shape_index(drawing, into))].parent = parent_of(from);
  }
  for (Shape &shape : drawing.shapes) {
    if (shape.parent == from && shape.id != into) {
      shape.parent = into;
    }
  }
}

int shape_tree_root(const VectorDrawing &drawing, int s)
{
  /* As many steps as there are shapes: a loop (which mending never leaves) can't run on. */
  for (size_t step = 0; step < drawing.shapes.size() && s >= 0 && drawing.shapes[s].parent != 0; step++) {
    const int up = drawing_shape_index(drawing, drawing.shapes[s].parent);
    if (up < 0) {
      break;
    }
    s = up;
  }
  return s;
}

bool shape_is_under(const VectorDrawing &drawing, int s, uint64_t ancestor)
{
  for (size_t step = 0; step < drawing.shapes.size() && s >= 0; step++) {
    const uint64_t up = drawing.shapes[s].parent;
    if (up == 0) {
      return false;
    }
    if (up == ancestor) {
      return true;
    }
    s = drawing_shape_index(drawing, up);
  }
  return false;
}

std::vector<int> shape_tree_members(const VectorDrawing &drawing, int s)
{
  std::vector<int> out;
  if (s < 0 || s >= int(drawing.shapes.size())) {
    return out;
  }
  out.push_back(s);
  for (size_t i = 0; i < out.size() && out.size() <= drawing.shapes.size(); i++) {
    for (const int c : shape_children(drawing, drawing.shapes[out[i]].id)) {
      if (std::find(out.begin(), out.end(), c) == out.end()) {
        out.push_back(c);
      }
    }
  }
  return out;
}

std::vector<int> shapes_topmost(const VectorDrawing &drawing, std::vector<int> picked)
{
  std::sort(picked.begin(), picked.end());
  picked.erase(std::unique(picked.begin(), picked.end()), picked.end());
  std::vector<int> out;
  for (const int s : picked) {
    const bool under = std::any_of(picked.begin(), picked.end(),
                                   [&](int other) { return shape_is_under(drawing, s, drawing.shapes[size_t(other)].id); });
    if (!under) {
      out.push_back(s);
    }
  }
  return out;
}

bool drawing_shape_tree_mend(VectorDrawing &drawing)
{
  bool changed = false;
  /* Until nothing changes: one let go can leave its own sub shapes under a shape no longer closed... */
  for (bool again = true; again;) {
    again = false;
    for (int s = 0; s < int(drawing.shapes.size()); s++) {
      Shape &shape = drawing.shapes[s];
      if (shape.parent == 0) {
        continue;
      }
      const int p = drawing_shape_index(drawing, shape.parent);
      const bool bad = p < 0 || p == s || shape_is_under(drawing, p, shape.id) ||
                       !shape_closed_all(drawing, drawing.shapes[p]) || !shape_closed_all(drawing, shape);
      if (bad) {
        shape.parent = 0;
        changed = again = true;
      }
    }
  }
  /* Each tree stands together in the stacking order, its root lowest and each sub shape's own tree just above the one
   * before it (what Make Sub Shape and the list's drops keep): an edit that put a shape in between (a new shape, a
   * paste) can't leave a tree in two pieces. */
  if (std::none_of(drawing.shapes.begin(), drawing.shapes.end(), [](const Shape &x) { return x.parent != 0; })) {
    return changed;
  }
  std::vector<int> order;
  order.reserve(drawing.shapes.size());
  std::vector<bool> placed(drawing.shapes.size(), false);
  const std::function<void(int)> place = [&](int s) {
    if (placed[size_t(s)]) {
      return;
    }
    placed[size_t(s)] = true;
    order.push_back(s);
    for (const int c : shape_children(drawing, drawing.shapes[size_t(s)].id)) {
      place(c);
    }
  };
  for (int s = 0; s < int(drawing.shapes.size()); s++) {
    if (drawing.shapes[size_t(s)].parent == 0) {
      place(s);
    }
  }
  bool moved = false;
  for (int i = 0; i < int(order.size()); i++) {
    moved |= order[size_t(i)] != i;
  }
  if (moved && order.size() == drawing.shapes.size()) {
    std::vector<Shape> shapes;
    shapes.reserve(order.size());
    for (const int s : order) {
      shapes.push_back(std::move(drawing.shapes[size_t(s)]));
    }
    drawing.shapes = std::move(shapes);
    changed = true;
  }
  return changed;
}

void drawing_shapes_copied(VectorDrawing &drawing, size_t from, const std::vector<uint64_t> &source_ids,
                           bool keep_outside)
{
  if (from >= drawing.shapes.size()) {
    return;
  }
  for (const MeshPoint &p : drawing.points) {
    drawing.next_id = std::max(drawing.next_id, p.id + 1);
  }
  for (const Shape &s : drawing.shapes) {
    drawing.next_id = std::max(drawing.next_id, s.id + 1);
  }
  std::map<uint64_t, uint64_t> copy_of;
  for (size_t k = from; k < drawing.shapes.size(); k++) {
    drawing.shapes[k].id = drawing.next_id++;
    if (k - from < source_ids.size() && source_ids[k - from] != 0) {
      copy_of[source_ids[k - from]] = drawing.shapes[k].id;
    }
  }
  for (size_t k = from; k < drawing.shapes.size(); k++) {
    Shape &shape = drawing.shapes[k];
    if (shape.parent == 0) {
      continue;
    }
    if (const auto it = copy_of.find(shape.parent); it != copy_of.end()) {
      shape.parent = it->second;
    }
    else if (!keep_outside || std::none_of(drawing.shapes.begin(), drawing.shapes.begin() + long(from),
                                           [&](const Shape &s) { return s.id == shape.parent; }))
    {
      shape.parent = 0;
    }
  }
}

/* ---------------------------------------------------------------------------------
 * Editing helpers
 */

int drawing_add_point(VectorDrawing &drawing, float2 pos)
{
  drawing.points.push_back({pos});
  return int(drawing.points.size()) - 1;
}

/* Renumbers the shapes' curves and, where `segment_remap` has an entry for a curve (empty: it kept
 * its segments), their segments: segments that joined into one become one edge. A shape that lost a piece
 * (a curve gone, or a segment, -1) keeps the segments it has left, and goes only with the last of them. Its Fill stays
 * on: it shows once the outline goes round again. */
static void shapes_remap_curves(VectorDrawing &drawing, const std::vector<int> &curve_remap,
                                const std::vector<std::vector<int>> &segment_remap)
{
  const auto new_segment = [&](const ShapeEdge &e) {
    const std::vector<int> &map = segment_remap[e.curve];
    return map.empty() ? e.segment : (e.segment >= 0 && e.segment < int(map.size()) ? map[e.segment] : -1);
  };
  const auto lost = [&](const ShapeEdge &e) { return curve_remap[e.curve] < 0 || new_segment(e) < 0; };
  std::erase_if(drawing.shapes, [&](const Shape &shape) {
    return std::all_of(shape.edges.begin(), shape.edges.end(), lost);
  });
  for (Shape &shape : drawing.shapes) {
    std::vector<ShapeEdge> edges;
    for (const ShapeEdge &e : shape.edges) {
      if (lost(e)) {
        continue;
      }
      const ShapeEdge moved{curve_remap[e.curve], new_segment(e)};
      /* Once each: a shape's edges needn't run in the curve's order, so the two joined segments' edges may be
       * anywhere in the list. */
      if (std::find(edges.begin(), edges.end(), moved) == edges.end()) {
        edges.push_back(moved);
      }
    }
    shape.edges = std::move(edges);
  }
}

/* Where each segment of a curve goes when the marked points leave it (`removed`, one per curve
 * point; `closed_after`: still a loop): the two segments either side of a removed point join into
 * one; a segment past the last kept point at an open end, -1. */
static std::vector<int> curve_segment_remap(const std::vector<bool> &removed, bool closed_before, bool closed_after)
{
  const int n = int(removed.size());
  std::vector<int> new_index(n, -1);
  int m = 0;
  for (int i = 0; i < n; i++) {
    if (!removed[i]) {
      new_index[i] = m++;
    }
  }
  const int segments = closed_before ? n : n - 1;
  std::vector<int> map(std::max(segments, 0), -1);
  if (m < 2) {
    return map;
  }
  /* In one pass each way (a long run of removed points is walked once, not once per segment): the last kept point at
   * or before each point (round a loop from its end), and whether one comes after it. */
  std::vector<int> kept_before(size_t(n), -1);
  int run = -1;
  if (closed_before) {
    for (int i = n - 1; i >= 0 && run < 0; i--) {
      run = removed[i] ? -1 : new_index[i];
    }
  }
  for (int i = 0; i < n; i++) {
    if (!removed[i]) {
      run = new_index[i];
    }
    kept_before[size_t(i)] = run;
  }
  /* Closed after (an open curve whose ends met), the last kept point runs on round to the first. */
  std::vector<bool> kept_after(size_t(n), closed_before || closed_after);
  if (!closed_before && !closed_after) {
    bool any = false;
    for (int i = n - 1; i >= 0; i--) {
      kept_after[size_t(i)] = any;
      any = any || !removed[i];
    }
  }
  for (int s = 0; s < segments; s++) {
    /* The segment now starting here: from the last kept point at or before s to the first kept point after it, which
     * must be there. */
    const int start = kept_before[size_t(s)];
    if (start < 0 || !kept_after[size_t(s)]) {
      continue;
    }
    const int new_segments = closed_after ? m : m - 1;
    map[s] = start < new_segments ? start : -1;
  }
  return map;
}

/* Points gone from a curve can leave two of its points side by side that are one point (a curve through a merged point
 * twice, what was between gone), or a loop's last on its first: the one after goes as well, the one before taking its
 * handle out (the first its handle in). `removed` is by place on the curve. */
/* Where a curve's point and the one after it became one point (merged, or what was between them gone), the one kept
 * takes the other's side out of it: its handle out with what goes with it, and the segment after it, shown or hidden
 * and picked or not as that point's was. Aligned only where the two handles were in line already. */
static void curve_point_take_out(CurvePoint &into, const CurvePoint &from)
{
  into.handle_out = from.handle_out;
  into.setup_out = from.setup_out;
  into.change_out = from.change_out;
  into.weight_out = from.weight_out;
  into.offset_out = from.offset_out;
  into.select_out = from.select_out;
  into.wire_fit_out = from.wire_fit_out;
  into.handle_out_keys = from.handle_out_keys;
  into.edge_hidden = from.edge_hidden;
  into.edge_deselected = from.edge_deselected;
  into.handles_set = into.handles_set || from.handles_set;
  const float2 in = into.handle_in, out = into.handle_out;
  const bool in_line = length(in) > 1e-9f && length(out) > 1e-9f &&
                       dot(in / length(in), out / length(out)) < -0.9999f;
  into.aligned = (into.aligned || from.aligned) && (in_line || length(in) <= 1e-9f || length(out) <= 1e-9f);
}

static void curve_point_take_in(CurvePoint &into, const CurvePoint &from);

static void curve_fold_repeats(Curve &curve, std::vector<bool> &removed)
{
  int first = -1;
  int prev = -1;
  for (size_t k = 0; k < curve.points.size(); k++) {
    if (removed[k]) {
      continue;
    }
    if (prev >= 0 && curve.points[k].point == curve.points[size_t(prev)].point) {
      curve_point_take_out(curve.points[size_t(prev)], curve.points[k]);
      removed[k] = true;
      continue;
    }
    if (first < 0) {
      first = int(k);
    }
    prev = int(k);
  }
  if (curve.closed && first >= 0 && prev > first && curve.points[size_t(prev)].point == curve.points[size_t(first)].point)
  {
    curve_point_take_in(curve.points[size_t(first)], curve.points[size_t(prev)]);
    removed[size_t(prev)] = true;
  }
}

void drawing_remove_points(VectorDrawing &drawing, const std::vector<bool> &remove)
{
  std::vector<int> point_remap(drawing.points.size(), -1);
  std::vector<MeshPoint> points;
  for (size_t i = 0; i < drawing.points.size(); i++) {
    if (!remove[i]) {
      point_remap[i] = int(points.size());
      points.push_back(drawing.points[i]);
    }
  }

  std::vector<int> curve_remap(drawing.curves.size(), -1);
  std::vector<std::vector<int>> segment_remap(drawing.curves.size());
  std::vector<Curve> curves;
  for (size_t c = 0; c < drawing.curves.size(); c++) {
    Curve curve = drawing.curves[c];
    const bool closed_before = curve.closed;
    std::vector<bool> removed;
    for (const CurvePoint &cp : curve.points) {
      removed.push_back(remove[cp.point]);
    }
    if (std::find(removed.begin(), removed.end(), true) != removed.end()) {
      curve_fold_repeats(curve, removed);
    }
    {
      size_t w = 0;
      for (size_t k = 0; k < curve.points.size(); k++) {
        if (!removed[k]) {
          curve.points[w++] = curve.points[k];
        }
      }
      curve.points.resize(w);
    }
    for (CurvePoint &cp : curve.points) {
      cp.point = point_remap[cp.point];
    }
    /* A loop that lost points down to two is a line; one that lost none (a two-point loop the fill tools make) stays
     * as it is, its shapes' edges unchanged. */
    if (curve.closed && curve.points.size() < 3 && curve.points.size() != removed.size()) {
      curve.closed = false;
    }
    if (curve.points.size() != removed.size()) {
      /* Shapes along it keep going round where the curve joins across the gap. */
      segment_remap[c] = curve_segment_remap(removed, closed_before, curve.closed);
    }
    if (curve.points.size() >= 2) {
      curve_remap[c] = int(curves.size());
      curves.push_back(std::move(curve));
    }
  }
  shapes_remap_curves(drawing, curve_remap, segment_remap);
  drawing.points = std::move(points);
  drawing.curves = std::move(curves);
  /* A point whose curve went with its neighbours (a line of two, one end deleted) stays, on no curve, as
   * deleting one end of an edge leaves the other: only what was picked goes. */
  /* The points gone leave their groups. */
  drawing_groups_prune(drawing);
}

/* The joined point of two curve ends takes the side into it from `from` (the end a curve came in by): its handle in,
 * with what goes with it. Aligned only where the two handles were in line already. */
static void curve_point_take_in(CurvePoint &into, const CurvePoint &from)
{
  into.handle_in = from.handle_in;
  into.setup_in = from.setup_in;
  into.change_in = from.change_in;
  into.weight_in = from.weight_in;
  into.offset_in = from.offset_in;
  into.select_in = from.select_in;
  into.wire_fit_in = from.wire_fit_in;
  into.handle_in_keys = from.handle_in_keys;
  const float2 in = into.handle_in, out = into.handle_out;
  const bool in_line = length(in) > 1e-9f && length(out) > 1e-9f &&
                       dot(in / length(in), out / length(out)) < -0.9999f;
  into.aligned = (into.aligned || from.aligned) && in_line;
}

/* After Merge, where the ends of two open curves are now one point (and no curve runs through it), the two curves join
 * into one there, as Make Segment joins them: each end's handle pointing away from its curve has no segment, and kept
 * beside the other curve's two it showed as a point of three handles. Both ends of one curve close it. `r_closed` (by
 * curve, as they are now) loses the curves that went and marks the ones closed. */
static void merged_ends_join(VectorDrawing &drawing, const std::vector<int> &points, std::vector<bool> *r_closed)
{
  bool handles_owned = false;
  for (const int p : points) {
    std::vector<CurveEnd> ends;
    bool through = false;
    for (int c = 0; c < int(drawing.curves.size()); c++) {
      const Curve &curve = drawing.curves[size_t(c)];
      const int n = int(curve.points.size());
      for (int k = 0; k < n; k++) {
        if (curve.points[size_t(k)].point != p) {
          continue;
        }
        if (!curve.closed && k == 0) {
          ends.push_back({c, false});
        }
        else if (!curve.closed && k == n - 1) {
          ends.push_back({c, true});
        }
        else {
          through = true;
        }
      }
    }
    if (through || ends.size() != 2) {
      continue;
    }
    if (ends[0].curve == ends[1].curve && drawing.curves[size_t(ends[0].curve)].points.size() < 4) {
      continue;
    }
    /* Handles still worked out from their neighbours would change with the new ones: they keep how they show. */
    if (!handles_owned) {
      drawing_init_handles(drawing);
      handles_owned = true;
    }
    if (ends[0].curve == ends[1].curve) {
      /* Its last segment runs on to its first point: the segments keep their numbers. */
      const int c = ends[0].curve;
      Curve &curve = drawing.curves[size_t(c)];
      const CurvePoint last = curve.points.back();
      curve.points.pop_back();
      curve_point_take_in(curve.points.front(), last);
      curve.closed = true;
      if (r_closed && c < int(r_closed->size())) {
        (*r_closed)[size_t(c)] = true;
      }
      continue;
    }
    /* The first curve ends at the point, the second starts there: then one runs on into the other. */
    if (!ends[0].at_end && ends[1].at_end) {
      std::swap(ends[0], ends[1]);
    }
    if (!ends[0].at_end) {
      drawing_reverse_curve(drawing, ends[0].curve);
    }
    if (ends[1].at_end) {
      drawing_reverse_curve(drawing, ends[1].curve);
    }
    const int ca = ends[0].curve, cb = ends[1].curve;
    Curve &first = drawing.curves[size_t(ca)];
    const Curve &second = drawing.curves[size_t(cb)];
    const int na = int(first.points.size());
    CurvePoint joint = second.points.front();
    curve_point_take_in(joint, first.points.back());
    first.points.back() = joint;
    first.points.insert(first.points.end(), second.points.begin() + 1, second.points.end());
    drawing.curves.erase(drawing.curves.begin() + cb);
    const int joined = ca > cb ? ca - 1 : ca;
    for (Shape &shape : drawing.shapes) {
      for (ShapeEdge &e : shape.edges) {
        if (e.curve == cb) {
          e = {joined, na - 1 + e.segment};
        }
        else if (e.curve == ca) {
          e.curve = joined;
        }
        else if (e.curve > cb) {
          e.curve--;
        }
      }
    }
    if (r_closed && cb < int(r_closed->size())) {
      r_closed->erase(r_closed->begin() + cb);
    }
  }
}

void drawing_pen_end_press(VectorDrawing &drawing, int point)
{
  if (point < 0 || point >= int(drawing.points.size()) || drawing.points[size_t(point)].pressure > 0.0f) {
    return;
  }
  const CurveEnd end = drawing_curve_end_at(drawing, point);
  if (end.curve < 0) {
    return;
  }
  const std::vector<CurvePoint> &on = drawing.curves[size_t(end.curve)].points;
  if (on.size() >= 2) {
    const int beside = (end.at_end ? on[on.size() - 2] : on[1]).point;
    drawing.points[size_t(point)].pressure = drawing.points[size_t(beside)].pressure;
  }
}

int drawing_merge_points(VectorDrawing &drawing, const std::vector<std::vector<int>> &groups,
                         std::vector<bool> *r_closed)
{
  drawing_ensure_ids(drawing);
  for (const std::vector<int> &group : groups) {
    for (const int p : group) {
      if (group.size() > 1) {
        drawing_pen_end_press(drawing, p);
      }
    }
  }
  const int n_points = int(drawing.points.size());
  /* Where each point goes: the first of its group. */
  std::vector<int> into(static_cast<size_t>(n_points));
  std::iota(into.begin(), into.end(), 0);
  int merged = 0;
  for (const std::vector<int> &group : groups) {
    if (group.size() < 2) {
      continue;
    }
    const int keep = group.front();
    float2 middle(0.0f, 0.0f);
    for (const int p : group) {
      middle = middle + drawing.points[size_t(p)].pos;
      into[size_t(p)] = keep;
      /* The active point merged: the point they became is the active one. */
      if (drawing.points[size_t(p)].id == drawing.active_point) {
        drawing.active_point = drawing.points[size_t(keep)].id;
      }
    }
    drawing.points[size_t(keep)].pos = middle / float(group.size());
    drawing.points[size_t(keep)].selected = true;
    merged += int(group.size()) - 1;
  }
  if (r_closed) {
    r_closed->clear();
  }
  if (merged == 0) {
    return 0;
  }

  /* Curves run through the kept point; where two of a group came one after the other, the one after goes, the
   * curve going on from the kept one (its handle out the one that went's). */
  std::vector<int> curve_remap(drawing.curves.size(), -1);
  std::vector<std::vector<int>> segment_remap(drawing.curves.size());
  std::vector<Curve> curves;
  for (size_t c = 0; c < drawing.curves.size(); c++) {
    Curve curve = drawing.curves[c];
    const bool closed_before = curve.closed;
    for (CurvePoint &cp : curve.points) {
      cp.point = into[size_t(cp.point)];
    }
    const int n = int(curve.points.size());
    std::vector<bool> removed(size_t(n), false);
    for (int k = 1; k < n; k++) {
      int before = k - 1;
      while (before > 0 && removed[size_t(before)]) {
        before--;
      }
      if (curve.points[size_t(k)].point == curve.points[size_t(before)].point) {
        removed[size_t(k)] = true;
        curve_point_take_out(curve.points[size_t(before)], curve.points[size_t(k)]);
      }
    }
    /* A loop's last point on its first; and an open curve whose two ends were merged goes round now, a loop (left
     * open, it showed as one but nothing took it for one: F made no fill of it). */
    if (n > 1 && !removed[0]) {
      int last = n - 1;
      while (last > 0 && removed[size_t(last)]) {
        last--;
      }
      const int kept_n = int(std::count(removed.begin(), removed.end(), false));
      if (last > 0 && curve.points[size_t(last)].point == curve.points[0].point && (curve.closed || kept_n >= 4)) {
        removed[size_t(last)] = true;
        curve_point_take_in(curve.points[0], curve.points[size_t(last)]);
        curve.closed = true;
      }
    }
    std::vector<CurvePoint> kept;
    for (int k = 0; k < n; k++) {
      if (!removed[size_t(k)]) {
        kept.push_back(curve.points[size_t(k)]);
      }
    }
    curve.points = std::move(kept);
    /* (One that lost none, a two-point loop the fill tools make, stays as it is: see drawing_remove_points.) */
    if (curve.closed && curve.points.size() < 3 && int(curve.points.size()) != n) {
      curve.closed = false;
    }
    if (int(curve.points.size()) != n) {
      segment_remap[c] = curve_segment_remap(removed, closed_before, curve.closed);
    }
    if (curve.points.size() >= 2) {
      curve_remap[c] = int(curves.size());
      if (r_closed) {
        r_closed->push_back(curve.closed && !closed_before);
      }
      curves.push_back(std::move(curve));
    }
  }
  shapes_remap_curves(drawing, curve_remap, segment_remap);
  drawing.curves = std::move(curves);
  std::vector<int> kept_points;
  for (const std::vector<int> &group : groups) {
    if (group.size() >= 2) {
      kept_points.push_back(group.front());
    }
  }
  merged_ends_join(drawing, kept_points, r_closed);

  /* The points that went (no curve uses them now). */
  std::vector<bool> gone(drawing.points.size(), false);
  for (int p = 0; p < n_points; p++) {
    gone[size_t(p)] = into[size_t(p)] != p;
  }
  drawing_remove_points(drawing, gone);
  return merged;
}

std::vector<std::vector<int>> drawing_points_within(const VectorDrawing &drawing, float distance)
{
  std::vector<int> selected;
  for (int p = 0; p < int(drawing.points.size()); p++) {
    if (drawing.points[size_t(p)].selected) {
      selected.push_back(p);
    }
  }
  /* Those within reach of one another, by way of each other (union-find). */
  std::vector<int> parent(selected.size());
  std::iota(parent.begin(), parent.end(), 0);
  const auto root = [&](int i) {
    while (parent[size_t(i)] != i) {
      parent[size_t(i)] = parent[size_t(parent[size_t(i)])];
      i = parent[size_t(i)];
    }
    return i;
  };
  for (size_t i = 0; i < selected.size(); i++) {
    for (size_t j = i + 1; j < selected.size(); j++) {
      if (length(drawing.points[size_t(selected[i])].pos - drawing.points[size_t(selected[j])].pos) <= distance) {
        parent[size_t(root(int(j)))] = root(int(i));
      }
    }
  }
  std::map<int, std::vector<int>> by_root;
  for (size_t i = 0; i < selected.size(); i++) {
    by_root[root(int(i))].push_back(selected[i]);
  }
  std::vector<std::vector<int>> groups;
  for (auto &[r, group] : by_root) {
    if (group.size() > 1) {
      groups.push_back(std::move(group));
    }
  }
  return groups;
}

void drawing_remove_curves(VectorDrawing &drawing, const std::vector<bool> &remove)
{
  std::vector<int> curve_remap(drawing.curves.size(), -1);
  std::vector<Curve> curves;
  for (size_t c = 0; c < drawing.curves.size(); c++) {
    if (!remove[c]) {
      curve_remap[c] = int(curves.size());
      curves.push_back(drawing.curves[c]);
    }
  }
  shapes_remap_curves(drawing, curve_remap, std::vector<std::vector<int>>(drawing.curves.size()));
  drawing.curves = std::move(curves);
}

CurveEnd drawing_curve_end_at(const VectorDrawing &drawing, int point)
{
  for (size_t c = 0; c < drawing.curves.size(); c++) {
    const Curve &curve = drawing.curves[c];
    if (curve.closed || curve.points.empty()) {
      continue;
    }
    if (curve.points.back().point == point) {
      return {int(c), true};
    }
    if (curve.points.front().point == point) {
      return {int(c), false};
    }
  }
  return {};
}

int drawing_extrude_branch(VectorDrawing &drawing, int point, const Style &style)
{
  const std::vector<ShapeEdge> touching = drawing_segments_at_point(drawing, point);
  const auto through = [&](const Shape &shape) {
    for (const ShapeEdge &e : shape.edges) {
      if (std::find(touching.begin(), touching.end(), e) != touching.end()) {
        return true;
      }
    }
    return false;
  };
  const int added = drawing_add_point(drawing, drawing.points[size_t(point)].pos);
  Curve curve;
  curve.closed = false;
  curve.points.push_back({point});
  curve.points.push_back({added});
  drawing.curves.push_back(std::move(curve));
  const ShapeEdge edge{int(drawing.curves.size()) - 1, 0};
  for (Shape &shape : drawing.shapes) {
    if (shape.has_outline && !shape.has_fill && through(shape)) {
      shape.edges.push_back(edge);
      return added;
    }
  }
  Shape line;
  line.name = "Line";
  line.style = style;
  for (const Shape &shape : drawing.shapes) {
    if (through(shape)) {
      line.name = shape.name;
      line.style = shape.style;
      shape_color_keys_copy(line, shape);
      line.material = shape.material;
      break;
    }
  }
  line.has_outline = true;
  line.has_fill = false;
  line.edges.push_back(edge);
  drawing.shapes.push_back(std::move(line));
  return added;
}

/* The handle out of what was a line's end, now it leads on: new shape, not an edit, so no key is made of it. With `turns` it
 * turns as the handle in does on every frame, in line with it. */
static void end_handle_lead(CurvePoint &cp, float2 handle, bool turns)
{
  Channel<float2> keys;
  float2 change;
  if (turns) {
    keys = cp.handle_in_keys;
    change = {cp.change_in.x, 0.0f};
    const auto turn_alone = [](std::vector<Key<float2>> &on) {
      for (Key<float2> &k : on) {
        k.value.y = k.rest.y = 0.0f;
      }
    };
    turn_alone(keys.keys);
    for (auto &[name, on] : keys.actions.writable()) {
      turn_alone(on);
    }
    keys.from_action_bones.y = 0.0f;
  }
  keys.last = change;
  keys.has_last = true;
  cp.setup_out = handle_from_change(handle, float2(-change.x, 0.0f), false);
  cp.change_out = change;
  cp.handle_out = handle_from_change(cp.setup_out, change, false);
  cp.handle_out_keys = std::move(keys);
}

void drawing_extrude_align(VectorDrawing &drawing, int point)
{
  const CurveEnd end = drawing_curve_end_at(drawing, point);
  if (end.curve < 0 || !end.at_end) {
    return;
  }
  Curve &curve = drawing.curves[size_t(end.curve)];
  const int n = int(curve.points.size());
  /* A branch or a lone point has no way it was going: its new segment runs straight, worked out from the points. */
  if (n < 3) {
    return;
  }
  const CurvePoint &grew_from = curve.points[size_t(n - 2)];
  const float2 here = drawing.points[size_t(grew_from.point)].pos;
  const float2 before = drawing.points[size_t(curve.points[size_t(n - 3)].point)].pos;
  const float2 chord = drawing.points[size_t(point)].pos - here;
  const float2 in = curve_handle(drawing, curve, n - 2, true) - here;
  const float chord_len = length(chord);
  const bool corner = !grew_from.aligned && grew_from.curvature <= 0.0f;
  if (chord_len < 1e-6f || (length(in) < 1e-6f && length(here - before) < 1e-6f)) {
    return;
  }
  own_handles(drawing, curve, n - 2);
  own_handles(drawing, curve, n - 1);
  /* New shape, not an edit: without keys it is what the setup holds too. */
  const auto set_handle = [](CurvePoint &cp, bool pre, float2 value) {
    (pre ? cp.handle_in : cp.handle_out) = value;
    Channel<float2> &ch = pre ? cp.handle_in_keys : cp.handle_out_keys;
    if (!ch.animated()) {
      (pre ? cp.setup_in : cp.setup_out) = value;
      (pre ? cp.change_in : cp.change_out) = {};
      ch.last = {};
      ch.has_last = true;
    }
  };
  CurvePoint &from = curve.points[size_t(n - 2)], &to = curve.points[size_t(n - 1)];
  if (corner) {
    /* A corner stays a corner: straight toward the new point, as a peaked point's handles run. */
    end_handle_lead(from, chord / 3.0f, false);
    set_handle(to, true, chord / -3.0f);
    return;
  }
  /* The way the curve is going, and at the new end that way mirrored across the chord: one even bend. */
  const float2 way = length(in) > 1e-6f ? -normalize(in) : normalize(here - before);
  const float2 along = chord / chord_len;
  const float2 arrives = along * (2.0f * dot(way, along)) - way;
  /* Shorter the further it turns (none straight back), so a sharp turn doesn't swing out in a loop first. */
  const float reach = chord_len / 3.0f * (1.0f + dot(way, along)) * 0.5f;
  end_handle_lead(from, way * reach, true);
  set_handle(to, true, arrives * -reach);
  from.aligned = to.aligned = true;
}

std::vector<int> drawing_extrude_selected(VectorDrawing &drawing, const Style &style)
{
  std::vector<int> new_points;
  const int count = int(drawing.points.size());
  for (int i = 0; i < count; i++) {
    if (!drawing.points[size_t(i)].selected) {
      continue;
    }
    const CurveEnd end = drawing_curve_end_at(drawing, i);
    if (end.curve < 0) {
      new_points.push_back(drawing_extrude_branch(drawing, i, style));
      continue;
    }
    if (!end.at_end) {
      drawing_reverse_curve(drawing, end.curve);
    }
    drawing_pen_end_press(drawing, i);
    const int added = drawing_add_point(drawing, drawing.points[size_t(i)].pos);
    Curve &curve = drawing.curves[size_t(end.curve)];
    /* The end had no handle out (nothing to lead to); now it leads on to the new point, so it takes one the way
     * the curve came in, as long as its handle in, and the curve runs on smoothly rather than turning there. */
    CurvePoint &was_end = curve.points.back();
    if (was_end.handles_set && (was_end.aligned || was_end.curvature > 0.0f) && length(was_end.handle_out) < 1e-6f &&
        length(was_end.handle_in) > 1e-6f)
    {
      end_handle_lead(was_end, -was_end.handle_in, true);
    }
    curve.points.push_back({added});
    /* Shapes that cover the whole curve grow with it. */
    const int new_segment = curve.segment_count() - 1;
    for (Shape &shape : drawing.shapes) {
      int on_curve = 0;
      for (const ShapeEdge &e : shape.edges) {
        on_curve += e.curve == end.curve;
      }
      if (on_curve == new_segment && !shape.has_fill) {
        shape.edges.push_back({end.curve, new_segment});
      }
    }
    new_points.push_back(added);
  }
  for (MeshPoint &p : drawing.points) {
    p.selected = false;
  }
  drawing_deselect_handles(drawing);
  for (const int p : new_points) {
    drawing.points[size_t(p)].selected = true;
  }
  return new_points;
}

std::vector<ShapeEdge> drawing_segments_at_point(const VectorDrawing &drawing, int point)
{
  std::vector<ShapeEdge> result;
  for (size_t c = 0; c < drawing.curves.size(); c++) {
    const Curve &curve = drawing.curves[c];
    for (int s = 0; s < curve.segment_count(); s++) {
      int a, b;
      curve_segment_points(curve, s, &a, &b);
      if (a == point || b == point) {
        result.push_back({int(c), s});
      }
    }
  }
  return result;
}

int drawing_pick_point(const VectorDrawing &drawing, float2 pos, float radius)
{
  int best = -1;
  float best_dist = radius;
  for (size_t i = 0; i < drawing.points.size(); i++) {
    const float d = distance(drawing.points[i].pos, pos);
    if (d <= best_dist) {
      best_dist = d;
      best = int(i);
    }
  }
  return best;
}

static constexpr int PICK_STEPS = 24;

bool drawing_pick_segment(const VectorDrawing &drawing, float2 pos, float radius, ShapeEdge *r_edge, float *r_t)
{
  float best = radius;
  bool found = false;
  std::vector<float2> samples;
  for (size_t c = 0; c < drawing.curves.size(); c++) {
    const Curve &curve = drawing.curves[c];
    for (int s = 0; s < curve.segment_count(); s++) {
      float2 ctrl[4];
      curve_segment_bezier(drawing, curve, s, ctrl);
      float2 prev = ctrl[0];
      for (int i = 1; i <= PICK_STEPS; i++) {
        const float2 p = bezier_eval(ctrl, float(i) / PICK_STEPS);
        float t_local;
        const float d = distance_to_segment(pos, prev, p, &t_local);
        if (d <= best) {
          best = d;
          found = true;
          *r_edge = {int(c), s};
          *r_t = (float(i - 1) + t_local) / PICK_STEPS;
        }
        prev = p;
      }
    }
  }
  return found;
}

std::vector<SegmentNear> drawing_segments_near(const VectorDrawing &drawing, float2 pos, float radius,
                                               const std::function<float(ShapeEdge)> &half_width)
{
  std::vector<SegmentNear> found;
  for (size_t c = 0; c < drawing.curves.size(); c++) {
    const Curve &curve = drawing.curves[c];
    for (int s = 0; s < curve.segment_count(); s++) {
      const ShapeEdge edge{int(c), s};
      float2 ctrl[4];
      curve_segment_bezier(drawing, curve, s, ctrl);
      float best = FLT_MAX, best_t = 0.0f;
      float2 prev = ctrl[0];
      for (int i = 1; i <= PICK_STEPS; i++) {
        const float2 p = bezier_eval(ctrl, float(i) / PICK_STEPS);
        float t_local;
        const float d = distance_to_segment(pos, prev, p, &t_local);
        if (d < best) {
          best = d;
          best_t = (float(i - 1) + t_local) / PICK_STEPS;
        }
        prev = p;
      }
      const float outside = std::max(best - half_width(edge), 0.0f);
      if (outside <= radius) {
        found.push_back({edge, best_t, best, outside});
      }
    }
  }
  return found;
}

int drawing_pick_shape(const VectorDrawing &drawing, float2 pos, float radius)
{
  std::vector<float2> outline;
  for (int s = int(drawing.shapes.size()) - 1; s >= 0; s--) {
    const Shape &shape = drawing.shapes[s];
    /* Not shown (its eye closed, or a reference hiding it): not picked. */
    if (shape.hidden || !shape.shown) {
      continue;
    }
    /* Inside its fill (not in a hole), or on a line round any of its runs. */
    if (shape.has_fill && shape_fill_contains(drawing, shape, pos)) {
      return s;
    }
    for (const Shape &run : shape_runs(drawing, shape)) {
      bool closed;
      shape_outline(drawing, run, 12, outline, nullptr, &closed);
      const size_t n = outline.size();
      for (size_t i = 0; n >= 2 && i + 1 < n + (closed ? 1 : 0); i++) {
        if (distance_to_segment(pos, outline[i], outline[(i + 1) % n]) <= radius) {
          return s;
        }
      }
    }
  }
  return -1;
}

/* A handle made `share` of its length as the segment it shapes is cut there: on every frame and in every action,
 * since a Bezier cut at one place along it leaves its end handles the same share of theirs whatever pose it is in. (Only
 * shortened as shown, the cut would be an edit on this frame alone, and every other frame would show another curve.) */
static void handle_shorten(CurvePoint &cp, bool in, float share)
{
  float2 &handle = in ? cp.handle_in : cp.handle_out;
  float2 &setup = in ? cp.setup_in : cp.setup_out;
  float2 &change = in ? cp.change_in : cp.change_out;
  Channel<float2> &ch = in ? cp.handle_in_keys : cp.handle_out_keys;
  if (!ch.has_last && !ch.animated() && ch.actions.empty()) {
    handle = handle * share;
    return;
  }
  /* (An edit to it not recorded yet stays one.) */
  if (handle != handle_from_change(setup, change, in)) {
    change = handle_change(setup, handle, change.x, in);
  }
  setup = setup * share;
  change.y *= share;
  ch.last.y *= share;
  ch.from_action_bones.y *= share;
  ch.fix_between.y *= share;
  const auto shorten = [&](Key<float2> &k) {
    k.value.y *= share;
    k.rest.y *= share;
  };
  for (Key<float2> &k : ch.keys) {
    shorten(k);
  }
  if (!ch.actions.empty()) {
    for (auto &[name, keys] : ch.actions.writable()) {
      for (Key<float2> &k : keys) {
        shorten(k);
      }
    }
  }
  if (!ch.action_setup.empty()) {
    for (auto &[name, key] : ch.action_setup.writable()) {
      shorten(key);
    }
  }
  handle = handle_from_change(setup, change, in);
}

void curve_point_handle_take(CurvePoint &cp, bool in, const CurvePoint &from, bool from_in, float share)
{
  const Channel<float2> &keys = from_in ? from.handle_in_keys : from.handle_out_keys;
  const float2 change = from_in ? from.change_in : from.change_out;
  /* (One nothing moves is where it is put, its setup taken from there.) */
  if (!from.handles_set || (!keys.animated() && keys.actions.empty() && change == float2() && keys.from_action_bones == float2())) {
    return;
  }
  float2 setup = from_in ? from.setup_in : from.setup_out, handle = from_in ? from.handle_in : from.handle_out;
  if (in != from_in && length(setup) <= 1e-9f) {
    /* A handle of no length turns from the way its side points, the other way on the other side: a length too short to
     * show keeps the way it was. */
    setup = {from_in ? -1e-6f : 1e-6f, 0.0f};
    handle = handle_from_change(setup, change, in);
  }
  (in ? cp.handle_in : cp.handle_out) = handle;
  (in ? cp.setup_in : cp.setup_out) = setup;
  (in ? cp.change_in : cp.change_out) = change;
  (in ? cp.handle_in_keys : cp.handle_out_keys) = keys;
  handle_shorten(cp, in, share);
}

/* A handle made `to` where a segment is made of several: turned and lengthened as much on every frame and in every action
 * (exact for a line that keeps its shape, or moves whole), as a cut shortens it. */
static void handle_refit(CurvePoint &cp, bool in, float2 to)
{
  float2 &handle = in ? cp.handle_in : cp.handle_out;
  float2 &setup = in ? cp.setup_in : cp.setup_out;
  const Channel<float2> &ch = in ? cp.handle_in_keys : cp.handle_out_keys;
  const float was = length(handle), now = length(to);
  /* (A stub too short to tell how much it grows by, or a handle not kept yet: made so where it shows.) */
  if ((!ch.has_last && !ch.animated() && ch.actions.empty()) || was < now * 1e-3f || was < 1e-9f || now < 1e-9f) {
    handle = to;
    return;
  }
  handle_shorten(cp, in, now / was);
  const float2 a = handle / length(handle), b = to / now;
  const float c = dot(a, b), s = cross(a, b);
  if (std::fabs(s) > 1e-5f || c < 0.0f) {
    const auto turned = [&](float2 v) { return float2(c * v.x - s * v.y, s * v.x + c * v.y); };
    setup = turned(setup);
    handle = turned(handle);
  }
}

int drawing_split_segment(VectorDrawing &drawing, ShapeEdge edge, float t)
{
  Curve &curve = drawing.curves[edge.curve];
  float2 ctrl[4];
  curve_segment_bezier(drawing, curve, edge.segment, ctrl);
  const int point = drawing_add_point(drawing, bezier_eval(ctrl, t));
  /* The line's width there, which runs by distance along the segment, not by the curve parameter. */
  {
    float upto = 0.0f, total = 0.0f;
    float2 last = ctrl[0];
    for (int i = 1; i <= 32; i++) {
      const float2 p = bezier_eval(ctrl, float(i) / 32.0f);
      total += distance(last, p);
      if (float(i) / 32.0f <= t) {
        upto += distance(last, p);
      }
      else if (float(i - 1) / 32.0f < t) {
        /* The step the cut falls in: as far as the cut, not none of it. */
        upto += distance(last, bezier_eval(ctrl, t));
      }
      last = p;
    }
    int from = 0, to = 0;
    curve_segment_points(curve, edge.segment, &from, &to);
    const float blend = total > 1e-12f ? upto / total : t;
    drawing.points[point].radius = curve_segment_widths(drawing, curve, edge.segment).at(blend);
    /* Its opacity and what the pen did too, as the line showed them there. */
    point_pen_data_blend(drawing.points[point], drawing.points[from], drawing.points[to], blend);
  }
  /* A point added between two of a group's is in it, weighted between theirs. */
  if (!drawing.groups.empty()) {
    drawing_ensure_ids(drawing);
    const uint64_t a = drawing.points[curve.points[edge.segment].point].id;
    const uint64_t b = drawing.points[curve.points[(edge.segment + 1) % int(curve.points.size())].point].id;
    for (PointGroup &g : drawing.groups) {
      const auto wa = g.weights.find(a), wb = g.weights.find(b);
      if (wa != g.weights.end() && wb != g.weights.end()) {
        g.weights[drawing.points[point].id] = wa->second + (wb->second - wa->second) * t;
      }
    }
  }

  /* Split the Bezier exactly (de Casteljau), so the line doesn't move: the ends' facing handles
   * shorten, and the new point gets aligned handles along the curve. */
  CurvePoint cp;
  cp.point = point;
  const int n = int(curve.points.size());
  own_handles(drawing, curve, edge.segment);
  own_handles(drawing, curve, (edge.segment + 1) % n);
  CurvePoint &from = curve.points[edge.segment];
  CurvePoint &to = curve.points[(edge.segment + 1) % n];
  const auto lerp2 = [](float2 a, float2 b, float u) { return a + (b - a) * u; };
  const float2 p01 = lerp2(ctrl[0], ctrl[1], t), p12 = lerp2(ctrl[1], ctrl[2], t), p23 = lerp2(ctrl[2], ctrl[3], t);
  const float2 p012 = lerp2(p01, p12, t), p123 = lerp2(p12, p23, t);
  const float2 mid = drawing.points[point].pos;
  handle_shorten(from, false, t);
  handle_shorten(to, true, 1.0f - t);
  cp.aligned = true;
  cp.handles_set = true;
  cp.handle_in = p012 - mid;
  cp.handle_out = p123 - mid;
  cp.curvature = 0.5f * (curve.points[edge.segment].curvature + curve.points[(edge.segment + 1) % n].curvature);
  cp.edge_hidden = curve.points[edge.segment].edge_hidden;
  if (cp.curvature > 0.0f) {
    cp.curvature = std::max(cp.curvature, CURVATURE_SMOOTH);
  }
  curve.points.insert(curve.points.begin() + edge.segment + 1, cp);

  /* Segments after the split move up by one; the split segment becomes two. */
  for (Shape &shape : drawing.shapes) {
    std::vector<ShapeEdge> edges;
    for (const ShapeEdge &e : shape.edges) {
      if (e.curve != edge.curve) {
        edges.push_back(e);
      }
      else if (e.segment < edge.segment) {
        edges.push_back(e);
      }
      else if (e.segment == edge.segment) {
        edges.push_back({e.curve, e.segment});
        edges.push_back({e.curve, e.segment + 1});
      }
      else {
        edges.push_back({e.curve, e.segment + 1});
      }
    }
    shape.edges = std::move(edges);
  }
  return point;
}

std::vector<int> drawing_split_segments(VectorDrawing &drawing, int curve_index,
                                        const std::vector<SegmentSplits> &splits)
{
  std::vector<int> made;
  if (splits.empty()) {
    return made;
  }
  Curve &curve = drawing.curves[size_t(curve_index)];
  const int n = int(curve.points.size());
  /* The ends of every split segment keep their handles as they show now, before any point goes in beside them (a
   * handle worked out from the neighbours would change). */
  std::vector<int> ends;
  for (const SegmentSplits &sp : splits) {
    ends.push_back(sp.segment);
    ends.push_back((sp.segment + 1) % n);
  }
  own_handles_many(drawing, curve, ends);
  if (!drawing.groups.empty()) {
    /* The ends' ids, which the new points' group weights go by. */
    drawing_ensure_ids(drawing);
  }
  std::vector<const SegmentSplits *> at(size_t(n), nullptr);
  /* Each split segment's Bezier and what its new points take from its ends, while the curve is as it was (its points
   * are moved, not copied, into the new curve below: they carry their animation). */
  struct Ends {
    float2 ctrl[4];
    float curvature = 0.0f;
    bool edge_hidden = false;
    SegmentWidths widths;
  };
  std::vector<Ends> ends_of(static_cast<size_t>(n));
  for (const SegmentSplits &sp : splits) {
    at[size_t(sp.segment)] = &sp;
    Ends &e = ends_of[size_t(sp.segment)];
    curve_segment_bezier(drawing, curve, sp.segment, e.ctrl);
    e.curvature = 0.5f * (curve.points[size_t(sp.segment)].curvature +
                          curve.points[size_t((sp.segment + 1) % n)].curvature);
    e.edge_hidden = curve.points[size_t(sp.segment)].edge_hidden;
    e.widths = curve_segment_widths(drawing, curve, sp.segment);
  }
  /* Each split segment's pieces, exactly (the piece from t0 to t1 of a Bezier has handles a third of (t1 - t0) along
   * its derivative at either end); the new points go in after the segment's first. */
  std::vector<CurvePoint> points;
  points.reserve(size_t(n) + splits.size() * 4);
  /* Where each old segment's first piece now starts. */
  std::vector<int> first(size_t(n), 0);
  std::vector<std::pair<int, float>> handles_in;
  struct Grouped {
    int point;
    float t;
    uint64_t a, b;
  };
  std::vector<Grouped> grouped;
  for (int k = 0; k < n; k++) {
    first[size_t(k)] = int(points.size());
    points.push_back(std::move(curve.points[size_t(k)]));
    const SegmentSplits *sp = at[size_t(k)];
    if (!sp || sp->t.empty()) {
      continue;
    }
    const float2 *ctrl = ends_of[size_t(k)].ctrl;
    const auto derivative = [&](float t) {
      const float u = 1.0f - t;
      return ((ctrl[1] - ctrl[0]) * (u * u) + (ctrl[2] - ctrl[1]) * (2.0f * u * t) + (ctrl[3] - ctrl[2]) * (t * t)) *
             3.0f;
    };
    int from = 0, to = 0;
    curve_segment_points(curve, k, &from, &to);
    /* The width runs by distance along the segment, not by the parameter. */
    float lengths[33];
    lengths[0] = 0.0f;
    float2 last = ctrl[0];
    for (int i = 1; i <= 32; i++) {
      const float2 q = bezier_eval(ctrl, float(i) / 32.0f);
      lengths[i] = lengths[i - 1] + distance(last, q);
      last = q;
    }
    const float total = lengths[32];
    const SegmentWidths &widths = ends_of[size_t(k)].widths;
    const uint64_t id_a = drawing.points[size_t(from)].id, id_b = drawing.points[size_t(to)].id;
    std::vector<float> ts;
    ts.push_back(0.0f);
    ts.insert(ts.end(), sp->t.begin(), sp->t.end());
    ts.push_back(1.0f);
    handle_shorten(points.back(), false, ts[1]);
    for (size_t j = 1; j + 1 < ts.size(); j++) {
      const float t = ts[j];
      const int point = drawing_add_point(drawing, bezier_eval(ctrl, t));
      const float f = std::clamp(t, 0.0f, 1.0f) * 32.0f;
      const int step = std::min(int(f), 31);
      const float upto = lengths[step] + (lengths[step + 1] - lengths[step]) * (f - float(step));
      const float blend = total > 1e-12f ? upto / total : t;
      drawing.points[size_t(point)].radius = widths.at(blend);
      point_pen_data_blend(drawing.points[size_t(point)], drawing.points[size_t(from)], drawing.points[size_t(to)],
                           blend);
      if (!drawing.groups.empty()) {
        grouped.push_back({point, t, id_a, id_b});
      }
      CurvePoint cp;
      cp.point = point;
      cp.aligned = true;
      cp.handles_set = true;
      const float2 d = derivative(t);
      cp.handle_in = d * (-(t - ts[j - 1]) / 3.0f);
      cp.handle_out = d * ((ts[j + 1] - t) / 3.0f);
      cp.curvature = ends_of[size_t(k)].curvature;
      if (cp.curvature > 0.0f) {
        cp.curvature = std::max(cp.curvature, CURVATURE_SMOOTH);
      }
      cp.edge_hidden = ends_of[size_t(k)].edge_hidden;
      points.push_back(cp);
      made.push_back(point);
    }
    handles_in.push_back({(k + 1) % n, 1.0f - ts[ts.size() - 2]});
  }
  curve.points = std::move(points);
  for (const auto &[k, share] : handles_in) {
    handle_shorten(curve.points[size_t(first[size_t(k)])], true, share);
  }
  /* A point between two of a group's is in it, weighted between theirs. */
  if (!grouped.empty()) {
    drawing_ensure_ids(drawing);
    for (PointGroup &g : drawing.groups) {
      for (const Grouped &q : grouped) {
        const auto wa = g.weights.find(q.a), wb = g.weights.find(q.b);
        if (wa != g.weights.end() && wb != g.weights.end()) {
          g.weights[drawing.points[size_t(q.point)].id] = wa->second + (wb->second - wa->second) * q.t;
        }
      }
    }
  }
  /* Shapes along a split segment run through its pieces; the others are renumbered. */
  for (Shape &shape : drawing.shapes) {
    std::vector<ShapeEdge> edges;
    edges.reserve(shape.edges.size());
    for (const ShapeEdge &e : shape.edges) {
      if (e.curve != curve_index || e.segment < 0 || e.segment >= n) {
        edges.push_back(e);
        continue;
      }
      const SegmentSplits *sp = at[size_t(e.segment)];
      const int pieces = sp ? int(sp->t.size()) + 1 : 1;
      for (int j = 0; j < pieces; j++) {
        edges.push_back({e.curve, first[size_t(e.segment)] + j});
      }
    }
    shape.edges = std::move(edges);
  }
  return made;
}

void drawing_remove_unused_points(VectorDrawing &drawing)
{
  std::vector<int> remap(drawing.points.size(), -1);
  std::vector<bool> used(drawing.points.size(), false);
  for (const Curve &curve : drawing.curves) {
    for (const CurvePoint &cp : curve.points) {
      used[cp.point] = true;
    }
  }
  std::vector<MeshPoint> points;
  for (size_t i = 0; i < drawing.points.size(); i++) {
    if (used[i]) {
      remap[i] = int(points.size());
      points.push_back(drawing.points[i]);
    }
  }
  for (Curve &curve : drawing.curves) {
    for (CurvePoint &cp : curve.points) {
      cp.point = remap[cp.point];
    }
  }
  drawing.points = std::move(points);
}

/* Where segment s goes when curve point i is removed from a curve of n points, or -1 if the
 * segment disappears (an end segment of an open curve). */
static int segment_after_removal(int s, int i, int n, bool closed)
{
  if (!closed) {
    if (i == 0) {
      return s == 0 ? -1 : s - 1;
    }
    if (i == n - 1) {
      return s == n - 2 ? -1 : s;
    }
  }
  else if (i == 0) {
    /* The last segment and the first join into the new last segment. */
    return (s == 0 || s == n - 1) ? n - 2 : s - 1;
  }
  /* Segments i-1 and i join into i-1; later ones move down. */
  if (s == i) {
    return i - 1;
  }
  return s > i ? s - 1 : s;
}

void drawing_dissolve_point(VectorDrawing &drawing, int point)
{
  std::vector<bool> remove_curve(drawing.curves.size(), false);
  for (size_t c = 0; c < drawing.curves.size(); c++) {
    Curve &curve = drawing.curves[c];
    for (int i = int(curve.points.size()) - 1; i >= 0; i--) {
      if (curve.points[i].point != point) {
        continue;
      }
      const int n = int(curve.points.size());
      for (Shape &shape : drawing.shapes) {
        std::vector<ShapeEdge> edges;
        for (ShapeEdge e : shape.edges) {
          if (e.curve == int(c)) {
            e.segment = segment_after_removal(e.segment, i, n, curve.closed);
            if (e.segment < 0) {
              continue;
            }
          }
          if (std::find(edges.begin(), edges.end(), e) == edges.end()) {
            edges.push_back(e);
          }
        }
        shape.edges = std::move(edges);
      }
      curve.points.erase(curve.points.begin() + i);
      if (curve.closed && curve.points.size() < 3) {
        /* Too few points to stay closed: keep the one segment left as an open line. */
        curve.closed = false;
        for (Shape &shape : drawing.shapes) {
          std::erase_if(shape.edges, [&](const ShapeEdge &e) {
            return e.curve == int(c) && e.segment >= curve.segment_count();
          });
        }
      }
    }
    if (curve.points.size() < 2) {
      remove_curve[c] = true;
    }
  }
  std::erase_if(drawing.shapes, [](const Shape &shape) { return shape.edges.empty(); });
  drawing_remove_curves(drawing, remove_curve);
  drawing_remove_unused_points(drawing);
  /* As Delete: the point leaves its groups, and a grid it was a node of is ordinary drawing from then on. */
  drawing_groups_prune(drawing);
}

/* drawing_dissolve_point for every point marked `gone` (by index) at once: one pass over the curves and shapes however
 * many go, the same result as dissolving them one at a time. */
static void dissolve_marked(VectorDrawing &drawing, const std::vector<bool> &gone, std::vector<int> *r_curve_index = nullptr)
{
  if (r_curve_index) {
    /* Where each curve is after (-1: gone with its points): none goes unless something below says so. */
    r_curve_index->resize(drawing.curves.size());
    for (size_t c = 0; c < drawing.curves.size(); c++) {
      (*r_curve_index)[c] = int(c);
    }
  }
  std::vector<std::vector<int>> segment_remap(drawing.curves.size());
  std::vector<bool> remove_curve(drawing.curves.size(), false);
  bool any = false;
  for (size_t c = 0; c < drawing.curves.size(); c++) {
    Curve &curve = drawing.curves[c];
    std::vector<bool> removed(curve.points.size(), false);
    bool here = false;
    for (size_t k = 0; k < curve.points.size(); k++) {
      const int p = curve.points[k].point;
      removed[k] = p >= 0 && size_t(p) < gone.size() && gone[size_t(p)];
      here = here || removed[k];
    }
    if (!here) {
      continue;
    }
    any = true;
    const bool closed_before = curve.closed;
    curve_fold_repeats(curve, removed);
    size_t w = 0;
    for (size_t k = 0; k < curve.points.size(); k++) {
      if (!removed[k]) {
        curve.points[w++] = curve.points[k];
      }
    }
    curve.points.resize(w);
    if (curve.closed && curve.points.size() < 3) {
      /* Too few points to stay closed: the one segment left is an open line. */
      curve.closed = false;
    }
    segment_remap[c] = curve_segment_remap(removed, closed_before, curve.closed);
    remove_curve[c] = curve.points.size() < 2;
  }
  if (!any) {
    return;
  }
  /* Each shape's edges along the joined segments; one that loses them all goes. */
  for (Shape &shape : drawing.shapes) {
    std::vector<ShapeEdge> edges;
    std::set<std::pair<int, int>> seen;
    for (ShapeEdge e : shape.edges) {
      const std::vector<int> &map = segment_remap[size_t(e.curve)];
      if (!map.empty()) {
        e.segment = e.segment >= 0 && e.segment < int(map.size()) ? map[size_t(e.segment)] : -1;
        if (e.segment < 0) {
          continue;
        }
      }
      if (seen.insert({e.curve, e.segment}).second) {
        edges.push_back(e);
      }
    }
    shape.edges = std::move(edges);
  }
  std::erase_if(drawing.shapes, [](const Shape &shape) { return shape.edges.empty(); });
  if (r_curve_index) {
    int next = 0;
    for (size_t c = 0; c < remove_curve.size(); c++) {
      (*r_curve_index)[c] = remove_curve[c] ? -1 : next++;
    }
  }
  drawing_remove_curves(drawing, remove_curve);
  drawing_remove_unused_points(drawing);
  drawing_groups_prune(drawing);
}

/* Schneider's fit of one cubic from `p0` to `p3`, its handles along `t1` (out of p0) and `t2` (out of
 * p3, back along the curve), to the samples `d`: the two handle lengths, by least squares, with the
 * samples' places along the curve refined by Newton steps. */
/* The handles (as offsets: `r_h1` from p0, `r_h2` from p3) of the cubic from p0 to p3 nearest the samples
 * `pts` (least squares). The samples were made evenly spaced in the segment's own parameter, and keep it as
 * they move: fitted at those parameters, samples nobody moved give back the curve they came from exactly
 * (guessing the parameters from distances along them bends sharply curved segments out of shape). A
 * handle given (`fix1`, `fix2`) stays as it is; `was` is the longest the segment's handles were. */
void bezier_fit_handles(const std::vector<float2> &pts, const std::vector<float> &params, float2 p0, float2 p3,
                        const float2 *fix1, const float2 *fix2, float was, float2 *r_h1, float2 *r_h2)
{
  const size_t m = pts.size();
  float total = 0.0f;
  for (size_t k = 1; k < m; k++) {
    total += distance(pts[k], pts[k - 1]);
  }
  const float2 chord = p3 - p0;
  float2 h1 = fix1 ? *fix1 : chord / 3.0f, h2 = fix2 ? *fix2 : -chord / 3.0f;
  if (m > 2) {
    float s11 = 0.0f, s12 = 0.0f, s22 = 0.0f;
    float2 r1, r2;
    for (size_t k = 0; k < m; k++) {
      const float t = params[k], s = 1.0f - t;
      const float b0 = s * s * s, b1 = 3.0f * s * s * t, b2 = 3.0f * s * t * t, b3 = t * t * t;
      const float2 rest = pts[k] - (p0 * (b0 + b1) + p3 * (b2 + b3));
      s11 += b1 * b1;
      s12 += b1 * b2;
      s22 += b2 * b2;
      r1 += rest * b1;
      r2 += rest * b2;
    }
    if (fix1 && fix2) {
      /* Both kept. */
    }
    else if (fix1) {
      h2 = s22 > 1e-12f ? (r2 - h1 * s12) / s22 : h2;
    }
    else if (fix2) {
      h1 = s11 > 1e-12f ? (r1 - h2 * s12) / s11 : h1;
    }
    else {
      const float det = s11 * s22 - s12 * s12;
      if (det > 1e-12f * s11 * s22) {
        h1 = (r1 * s22 - r2 * s12) / det;
        h2 = (r2 * s11 - r1 * s12) / det;
      }
    }
  }
  /* A handle reaching far past the segment is a fit gone wrong: a third of the way along. */
  const float most = std::max({length(chord), total, was}) * 1.5f;
  if (!fix1 && length(h1) > most) {
    h1 = chord / 3.0f;
  }
  if (!fix2 && length(h2) > most) {
    h2 = -chord / 3.0f;
  }
  *r_h1 = h1;
  *r_h2 = h2;
}

void bezier_fit_handle_lengths(float2 p0, float2 p3, float2 t1, float2 t2, const std::vector<float2> &d,
                               float *r_a1, float *r_a2, bool steady)
{
  const float chord = distance(p0, p3);
  *r_a1 = *r_a2 = chord / 3.0f;
  const size_t n = d.size();
  if (n < 3 || chord < 1e-9f) {
    return;
  }
  /* Places along the curve by distance along the samples (the first and last stay at the ends). */
  std::vector<float> u(n, 0.0f);
  for (size_t i = 1; i < n; i++) {
    u[i] = u[i - 1] + distance(d[i], d[i - 1]);
  }
  for (float &x : u) {
    x /= std::max(u.back(), 1e-9f);
  }
  const auto curve = [&](float a1, float a2, float2 c[4]) {
    c[0] = p0;
    c[1] = p0 + t1 * a1;
    c[2] = p3 + t2 * a2;
    c[3] = p3;
  };
  /* A handle turned back or vanishing means no good fit this way: thirds of the chord (steady: held short, and on; and
   * never longer than the chord, longer the segment loops on itself). */
  const auto held = [&](float &a1, float &a2) {
    if (steady) {
      a1 = std::clamp(a1, chord * 1e-3f, chord);
      a2 = std::clamp(a2, chord * 1e-3f, chord);
      return true;
    }
    return a1 >= chord * 1e-3f && a2 >= chord * 1e-3f;
  };
  /* Each inner sample's place moved to the nearest point of the curve `c` (Newton steps from where it was), and how
   * far the samples are from it then (squared, summed); `r_ordered`: their places still run in the samples' order. */
  const auto settle = [&](const float2 c[4], std::vector<float> &places, bool *r_ordered) {
    double sum = 0.0;
    *r_ordered = true;
    for (size_t i = 1; i + 1 < n; i++) {
      float t = places[i];
      for (int k = 0; k < 3; k++) {
        const float s = 1.0f - t;
        const float2 q = bezier_eval(c, t);
        const float2 q1 = (c[1] - c[0]) * (3 * s * s) + (c[2] - c[1]) * (6 * s * t) + (c[3] - c[2]) * (3 * t * t);
        const float2 q2 = (c[2] - c[1] * 2.0f + c[0]) * (6 * s) + (c[3] - c[2] * 2.0f + c[1]) * (6 * t);
        const float num = dot(q - d[i], q1), den = dot(q1, q1) + dot(q - d[i], q2);
        if (std::fabs(den) <= 1e-12f) {
          break;
        }
        t = std::clamp(t - num / den, 0.0f, 1.0f);
      }
      places[i] = t;
      *r_ordered = *r_ordered && t >= places[i - 1];
      const float2 e = bezier_eval(c, t) - d[i];
      sum += double(dot(e, e));
    }
    return sum;
  };
  /* First the lengths by least squares with the samples' places by distance (Schneider's). */
  float a1 = chord / 3.0f, a2 = chord / 3.0f;
  {
    double c00 = 0, c01 = 0, c11 = 0, x0 = 0, x1 = 0;
    for (size_t i = 0; i < n; i++) {
      const float t = u[i], s = 1.0f - t;
      const float b0 = s * s * s, b1 = 3 * s * s * t, b2 = 3 * s * t * t, b3 = t * t * t;
      const float2 A1 = t1 * b1, A2 = t2 * b2;
      const float2 rest = d[i] - (p0 * (b0 + b1) + p3 * (b2 + b3));
      c00 += dot(A1, A1);
      c01 += dot(A1, A2);
      c11 += dot(A2, A2);
      x0 += dot(rest, A1);
      x1 += dot(rest, A2);
    }
    const double det = c00 * c11 - c01 * c01;
    if (std::fabs(det) < 1e-12) {
      return;
    }
    a1 = float((x0 * c11 - x1 * c01) / det);
    a2 = float((c00 * x1 - c01 * x0) / det);
    if (!held(a1, a2)) {
      return;
    }
  }
  /* Then Gauss-Newton on the two lengths, each sample's miss read across the curve at its nearest point (tangent
   * distance minimisation, Wang, Pottmann and Liu 2006), damped as Levenberg and Marquardt do. Settling the places and
   * refitting the lengths in turn instead (point distance minimisation, Schneider's own) creeps: it stopped after its
   * rounds well short of the best fit (a deformed segment's wire half again as far from the bend as one Bezier can be).
   * Undamped, where the two lengths can stand in for each other (a gentle bend, sampled evenly) the step shoots a
   * handle to nothing and the other past the chord, and no halving of it, held to the chord, comes nearer. A step is
   * kept only if the samples come nearer and their places stay in order; each one refused damps the next harder (more
   * a small step down the slope), each kept less. */
  float2 c[4];
  curve(a1, a2, c);
  bool ordered = true;
  double now = settle(c, u, &ordered);
  std::vector<float> trial(u);
  double damping = 1e-3;
  float taken = chord;
  for (int tries = 0; tries < 24 && taken > chord * 1e-6f;) {
    double j00 = 0, j01 = 0, j11 = 0, g0 = 0, g1 = 0;
    for (size_t i = 1; i + 1 < n; i++) {
      const float t = u[i], s = 1.0f - t;
      const float2 q1 = (c[1] - c[0]) * (3 * s * s) + (c[2] - c[1]) * (6 * s * t) + (c[3] - c[2]) * (3 * t * t);
      const float speed = length(q1);
      if (speed < 1e-12f) {
        continue;
      }
      const float2 across = perpendicular(q1 / speed);
      const double miss = dot(across, bezier_eval(c, t) - d[i]);
      const double e1 = dot(across, t1) * (3 * s * s * t), e2 = dot(across, t2) * (3 * s * t * t);
      j00 += e1 * e1;
      j01 += e1 * e2;
      j11 += e2 * e2;
      g0 += e1 * miss;
      g1 += e2 * miss;
    }
    /* Settled (the lengths changed by less than a millionth of the chord), or no step brings the samples nearer. */
    taken = 0.0f;
    for (; tries < 24; tries++) {
      const double k00 = j00 * (1.0 + damping), k11 = j11 * (1.0 + damping), det = k00 * k11 - j01 * j01;
      float b1 = a1, b2 = a2;
      if (std::fabs(det) > 1e-30) {
        b1 = a1 + float(-(k11 * g0 - j01 * g1) / det);
        b2 = a2 + float(-(k00 * g1 - j01 * g0) / det);
      }
      float2 cb[4];
      bool in_order = false;
      double after = now;
      if (std::fabs(det) > 1e-30 && held(b1, b2)) {
        curve(b1, b2, cb);
        std::copy(u.begin(), u.end(), trial.begin());
        in_order = true;
        after = settle(cb, trial, &in_order);
      }
      /* Nearer only by a loop or a bulge the samples' nearest points skip (their places out of order) isn't nearer. */
      if (in_order && after <= now) {
        taken = std::max(std::fabs(b1 - a1), std::fabs(b2 - a2));
        now = after;
        a1 = b1;
        a2 = b2;
        std::copy(cb, cb + 4, c);
        u.swap(trial);
        damping *= 0.3;
        tries++;
        break;
      }
      damping *= 4.0;
    }
  }
  *r_a1 = a1;
  *r_a2 = a2;
}

void drawing_dissolve_points(VectorDrawing &drawing, const std::vector<int> &points)
{
  /* Points are followed by id through the removals. */
  drawing_ensure_ids(drawing);
  std::vector<bool> gone(drawing.points.size(), false);
  for (const int p : points) {
    if (p >= 0 && p < int(gone.size())) {
      gone[p] = true;
    }
  }
  /* First, while the curves are as they were: each span from a kept point over removed ones to the
   * next kept point, sampled, and the handle lengths that fit one segment to it. */
  struct Fit {
    uint64_t from = 0, to = 0;
    float2 out, in;
    /* The curve the span was on: another that runs straight from `from` to `to` (a diagonal across a loop) keeps
     * its own handles. */
    int curve = 0;
  };
  std::vector<Fit> fits;
  for (int curve_index = 0; curve_index < int(drawing.curves.size()); curve_index++) {
    Curve &curve = drawing.curves[size_t(curve_index)];
    const int n = int(curve.points.size());
    /* The spans: from a kept point over removed ones to the next kept point. */
    struct Span {
      int a = 0, b = 0, steps = 0;
    };
    std::vector<Span> spans;
    for (int a = 0; a < n; a++) {
      if (gone[curve.points[a].point] || (!curve.closed && a == n - 1)) {
        continue;
      }
      /* The run of removed points after a, and the kept point that ends it. */
      int b = a, steps = 0;
      do {
        b = (b + 1) % n;
        steps++;
      } while (gone[curve.points[b].point] && steps < n && (curve.closed || b < n - 1));
      if (steps < 2 || gone[curve.points[b].point] || b == a || (!curve.closed && b < a)) {
        continue;
      }
      spans.push_back({a, b, steps});
    }
    /* The ends of a span keep their handles as they show now (worked out from their neighbours, they
     * would change with a neighbour gone). */
    std::vector<int> ends;
    for (const Span &s : spans) {
      ends.push_back(s.a);
      ends.push_back(s.b);
    }
    own_handles_many(drawing, curve, ends);
    for (const Span &s : spans) {
      const int a = s.a, b = s.b, steps = s.steps;
      std::vector<float2> samples;
      float2 t1, t2;
      for (int k = 0; k < steps; k++) {
        float2 ctrl[4];
        curve_segment_bezier(drawing, curve, (a + k) % n, ctrl);
        /* An end aligned with a handle on its other side: the new one points straight away from that, and the point
         * stays smooth (its own may be a stub too short to have a true direction). Else along its handle, or with none
         * the chord. */
        if (k == 0) {
          const CurvePoint &end = curve.points[size_t(a)];
          t1 = end.aligned && length(end.handle_in) > 1e-6f ? -end.handle_in :
               length(ctrl[1] - ctrl[0]) > 1e-9f            ? ctrl[1] - ctrl[0] :
                                                              ctrl[3] - ctrl[0];
        }
        if (k == steps - 1) {
          const CurvePoint &end = curve.points[size_t(b)];
          t2 = end.aligned && length(end.handle_out) > 1e-6f ? -end.handle_out :
               length(ctrl[2] - ctrl[3]) > 1e-9f             ? ctrl[2] - ctrl[3] :
                                                               ctrl[0] - ctrl[3];
        }
        for (int j = k == 0 ? 0 : 1; j <= 24; j++) {
          samples.push_back(bezier_eval(ctrl, float(j) / 24.0f));
        }
      }
      if (length(t1) < 1e-9f || length(t2) < 1e-9f) {
        continue;
      }
      t1 = normalize(t1);
      t2 = normalize(t2);
      float a1 = 0.0f, a2 = 0.0f;
      bezier_fit_handle_lengths(samples.front(), samples.back(), t1, t2, samples, &a1, &a2);
      fits.push_back({drawing.points[curve.points[a].point].id, drawing.points[curve.points[b].point].id, t1 * a1, t2 * a2,
                      curve_index});
    }
  }
  /* Then the points go, all at once... */
  std::vector<int> curve_index_after;
  dissolve_marked(drawing, gone, &curve_index_after);
  /* ...and the joined segments take the fitted handles (the other handle of each point stays). */
  if (fits.empty()) {
    return;
  }
  std::unordered_map<uint64_t, int> index_of;
  for (int i = 0; i < int(drawing.points.size()); i++) {
    index_of[drawing.points[size_t(i)].id] = i;
  }
  /* Each point's places on the curves (curve, index), to find each span's segment without a search. */
  std::unordered_map<int, std::vector<std::pair<int, int>>> on_curves;
  for (int c = 0; c < int(drawing.curves.size()); c++) {
    for (int i = 0; i < int(drawing.curves[size_t(c)].points.size()); i++) {
      on_curves[drawing.curves[size_t(c)].points[size_t(i)].point].push_back({c, i});
    }
  }
  for (const Fit &f : fits) {
    const auto fi = index_of.find(f.from), ti = index_of.find(f.to);
    if (fi == index_of.end() || ti == index_of.end()) {
      continue;
    }
    const int from = fi->second, to = ti->second;
    const int on = f.curve < int(curve_index_after.size()) ? curve_index_after[size_t(f.curve)] : -1;
    for (const auto &[c, i] : on_curves[from]) {
      if (c != on) {
        continue;
      }
      Curve &curve = drawing.curves[size_t(c)];
      const int n = int(curve.points.size());
      const int j = (i + 1) % n;
      if (curve.points[size_t(j)].point != to || (!curve.closed && j == 0)) {
        continue;
      }
      own_handles(drawing, curve, i);
      own_handles(drawing, curve, j);
      handle_refit(curve.points[size_t(i)], false, f.out);
      handle_refit(curve.points[size_t(j)], true, f.in);
    }
  }
}

void drawing_reverse_curve(VectorDrawing &drawing, int curve_index)
{
  Curve &curve = drawing.curves[curve_index];
  const int segments = curve.segment_count();
  std::vector<bool> hidden(segments);
  for (int s = 0; s < segments; s++) {
    hidden[s] = curve.points[s].edge_hidden;
  }
  std::reverse(curve.points.begin(), curve.points.end());
  for (CurvePoint &cp : curve.points) {
    std::swap(cp.weight_in, cp.weight_out);
    std::swap(cp.offset_in, cp.offset_out);
    std::swap(cp.handle_in, cp.handle_out);
    std::swap(cp.select_in, cp.select_out);
    /* The setup pose and the animation go with the handles. */
    std::swap(cp.setup_in, cp.setup_out);
    std::swap(cp.change_in, cp.change_out);
    std::swap(cp.handle_in_keys, cp.handle_out_keys);
  }
  if (curve.closed) {
    /* Keep the same first point: [p0, p(n-1), ..., p1]. */
    std::rotate(curve.points.rbegin(), curve.points.rbegin() + 1, curve.points.rend());
  }
  /* Either way, old segment s now runs the other way as segment (segments - 1 - s). */
  for (int k = 0; k < int(curve.points.size()); k++) {
    curve.points[k].edge_hidden = k < segments && hidden[segments - 1 - k];
  }
  for (Shape &shape : drawing.shapes) {
    for (ShapeEdge &e : shape.edges) {
      if (e.curve == curve_index) {
        e.segment = segments - 1 - e.segment;
      }
    }
  }
}

/* How many of `shape`'s edges run to or from point `p`: 1 where one of its runs stops there (a shape can be
 * several runs, as a stroke shape of loose lines). */
static int shape_edges_at(const VectorDrawing &drawing, const Shape &shape, int p)
{
  int count = 0;
  for (const ShapeEdge &e : shape.edges) {
    if (e.curve < 0 || e.curve >= int(drawing.curves.size())) {
      continue;
    }
    int from, to;
    curve_segment_points(drawing.curves[size_t(e.curve)], e.segment, &from, &to);
    count += (from == p ? 1 : 0) + (to == p ? 1 : 0);
  }
  return count;
}

/* Two points that aren't both curve ends (F between any two points): a new segment of their own, welded
 * to both, drawn as the line through either draws (a line's shape takes it as another run; a filled shape lends a
 * line-only copy of its look, so its fill keeps going round). */
static bool make_segment_between(VectorDrawing &drawing, int a, int b)
{
  for (const Curve &curve : drawing.curves) {
    for (int s = 0; s < curve.segment_count(); s++) {
      int from, to;
      curve_segment_points(curve, s, &from, &to);
      if ((from == a && to == b) || (from == b && to == a)) {
        return false;
      }
    }
  }
  Curve curve;
  CurvePoint ca, cb;
  ca.point = a;
  cb.point = b;
  curve.points = {ca, cb};
  drawing.curves.push_back(std::move(curve));
  const ShapeEdge added{int(drawing.curves.size()) - 1, 0};
  int line = -1, look = -1;
  for (int s = int(drawing.shapes.size()) - 1; s >= 0; s--) {
    const Shape &shape = drawing.shapes[size_t(s)];
    if (shape_edges_at(drawing, shape, a) == 0 && shape_edges_at(drawing, shape, b) == 0) {
      continue;
    }
    look = look < 0 ? s : look;
    if (!shape.has_fill && line < 0) {
      line = s;
    }
  }
  if (line >= 0) {
    drawing.shapes[size_t(line)].edges.push_back(added);
    return true;
  }
  Shape shape;
  if (look >= 0) {
    shape.style = drawing.shapes[size_t(look)].style;
    shape_color_keys_copy(shape, drawing.shapes[size_t(look)]);
    shape.material = drawing.shapes[size_t(look)].material;
  }
  shape.name = "Line";
  shape.has_fill = false;
  shape.has_outline = true;
  /* A fill with no outline has no width to show the line with: the default one. */
  if (shape.style.line_width <= 0.0f) {
    shape.style.line_width = Style().line_width;
  }
  shape.edges.push_back(added);
  drawing.shapes.push_back(std::move(shape));
  drawing_ensure_ids(drawing);
  return true;
}

/* Whether any of `drawing`'s keys play again (Cycle) on `frame`. A key made there would stop them, the whole drawing's with Key
 * Whole Drawing, so there a new point or handle goes where its keys have it, which between them can be a little off the line. */
static bool drawing_loops_at(const VectorDrawing &drawing, int frame)
{
  const auto loops = [&](const auto &ch) {
    const auto after = std::find_if(ch.keys.begin(), ch.keys.end(), [&](const auto &k) { return k.frame > frame; });
    return after != ch.keys.begin() && std::prev(after)->interp == Interp::Cycle;
  };
  return std::any_of(drawing.points.begin(), drawing.points.end(),
                     [&](const MeshPoint &p) { return loops(p.pos_keys) || loops(p.radius_keys); }) ||
         std::any_of(drawing.curves.begin(), drawing.curves.end(), [&](const Curve &curve) {
           return std::any_of(curve.points.begin(), curve.points.end(), [&](const CurvePoint &cp) {
             return loops(cp.handle_in_keys) || loops(cp.handle_out_keys) || loops(cp.curvature_keys);
           });
         });
}

bool drawing_make_segment(VectorDrawing &drawing, int a, int b, int frame)
{
  const int n_points = int(drawing.points.size());
  if (a == b || a < 0 || b < 0 || a >= n_points || b >= n_points) {
    return false;
  }
  drawing_pen_end_press(drawing, a);
  drawing_pen_end_press(drawing, b);
  /* The open curves each point ends; both ends of one curve close it. */
  const auto ends_of = [&](int p) {
    std::vector<CurveEnd> ends;
    for (int c = 0; c < int(drawing.curves.size()); c++) {
      const Curve &curve = drawing.curves[c];
      if (curve.closed || curve.points.size() < 2) {
        continue;
      }
      if (curve.points.front().point == p) {
        ends.push_back({c, false});
      }
      if (curve.points.back().point == p) {
        ends.push_back({c, true});
      }
    }
    return ends;
  };
  const std::vector<CurveEnd> ends_a = ends_of(a), ends_b = ends_of(b);
  if (ends_a.empty() || ends_b.empty()) {
    return make_segment_between(drawing, a, b);
  }
  CurveEnd end_a = ends_a.front(), end_b = ends_b.front();
  for (const CurveEnd &ea : ends_a) {
    for (const CurveEnd &eb : ends_b) {
      if (ea.curve == eb.curve && ea.at_end != eb.at_end) {
        end_a = ea;
        end_b = eb;
      }
    }
  }
  const bool close = end_a.curve == end_b.curve;
  if (close && drawing.curves[end_a.curve].points.size() < 3) {
    return make_segment_between(drawing, a, b);
  }
  if (!close && std::find_if(ends_b.begin(), ends_b.end(), [&](const CurveEnd &e) { return e.curve != end_a.curve; }) ==
                    ends_b.end())
  {
    return make_segment_between(drawing, a, b);
  }
  if (!close && end_b.curve == end_a.curve) {
    end_b = *std::find_if(ends_b.begin(), ends_b.end(), [&](const CurveEnd &e) { return e.curve != end_a.curve; });
  }
  /* The shapes that stop at either point, before anything moves: one of their runs ends there (a shape of
   * several runs too). */
  int shape_a = -1, shape_b = -1;
  for (int s = 0; s < int(drawing.shapes.size()); s++) {
    const bool at_a = shape_edges_at(drawing, drawing.shapes[s], a) == 1;
    const bool at_b = shape_edges_at(drawing, drawing.shapes[s], b) == 1;
    if (close) {
      /* Closing: the one that runs from one end to the other. */
      if (shape_a < 0 && at_a && at_b) {
        shape_a = s;
      }
      continue;
    }
    if (shape_a < 0 && at_a) {
      shape_a = s;
    }
    if (shape_b < 0 && at_b) {
      shape_b = s;
    }
  }

  /* A handle with nothing to say about the new segment's way leans a third of the way along it. */
  const auto lean = [&](CurvePoint &cp, bool out, int toward) {
    float2 &h = out ? cp.handle_out : cp.handle_in;
    if (cp.handles_set && length(h) < 1e-6f) {
      h = (drawing.points[toward].pos - drawing.points[cp.point].pos) / 3.0f;
      /* At rest too, as on frame 0: a key's turn from a handle of no length goes round from no way in particular, between
       * the keys bulging to one side, and a mirrored line's other side otherwise. */
      if (float2 &rest = out ? cp.setup_out : cp.setup_in; length(rest) < 1e-6f) {
        rest = (point_setup_pos(drawing.points[toward]) - point_setup_pos(drawing.points[cp.point])) / 3.0f;
        /* And on every frame its ends are keyed on. (On this one too, an edit to key where its keys turn it otherwise, but not
         * where that would stop a loop.) */
        const float2 leans = h;
        handle_follow_shares(cp, !out, drawing.points[cp.point], drawing, {{cp.point, 2.0f / 3.0f}, {toward, 1.0f / 3.0f}}, frame);
        if (distance(h, leans) > 1e-5f && !drawing_loops_at(drawing, frame_from_start(frame))) {
          h = leans;
        }
      }
      /* An open curve's smooth end is aligned with nothing to line up (its far handle had no length). Leaning that
       * handle out of line with the other, it stays aligned no more: it is free as it shows, or the first drag of
       * either handle would swing the other into line. */
      const float2 other = out ? cp.handle_in : cp.handle_out;
      if (cp.aligned && length(other) > 1e-6f && length(h) > 1e-6f &&
          dot(h / length(h), other / length(other)) > -0.9999f)
      {
        cp.aligned = false;
      }
    }
  };
  ShapeEdge added;
  if (close) {
    Curve &curve = drawing.curves[end_a.curve];
    curve.closed = true;
    curve.points.back().edge_hidden = false;
    lean(curve.points.back(), true, curve.points.front().point);
    lean(curve.points.front(), false, curve.points.back().point);
    added = {end_a.curve, curve.segment_count() - 1};
  }
  else {
    /* `a` last on its curve, `b` first on its own: then one runs on into the other. */
    if (!end_a.at_end) {
      drawing_reverse_curve(drawing, end_a.curve);
    }
    if (end_b.at_end) {
      drawing_reverse_curve(drawing, end_b.curve);
    }
    const int ca = end_a.curve, cb = end_b.curve;
    Curve &first = drawing.curves[ca];
    const int na = int(first.points.size());
    first.points.back().edge_hidden = false;
    lean(first.points.back(), true, b);
    lean(drawing.curves[cb].points.front(), false, a);
    first.points.insert(first.points.end(), drawing.curves[cb].points.begin(), drawing.curves[cb].points.end());
    drawing.curves.erase(drawing.curves.begin() + cb);
    const int joined = ca > cb ? ca - 1 : ca;
    for (Shape &shape : drawing.shapes) {
      for (ShapeEdge &e : shape.edges) {
        if (e.curve == cb) {
          e = {joined, na + e.segment};
        }
        else if (e.curve == ca) {
          e.curve = joined;
        }
        else if (e.curve > cb) {
          e.curve--;
        }
      }
    }
    added = {joined, na - 1};
  }
  /* The shapes run on along it: one each side become one. */
  int grown = shape_a >= 0 ? shape_a : shape_b;
  if (grown >= 0) {
    drawing.shapes[grown].edges.push_back(added);
    if (shape_a >= 0 && shape_b >= 0 && shape_a != shape_b) {
      Shape &into = drawing.shapes[shape_a];
      const std::vector<ShapeEdge> more = drawing.shapes[shape_b].edges;
      into.edges.insert(into.edges.end(), more.begin(), more.end());
      drawing.joined.made.push_back({drawing.shapes[shape_b].id, into.id});
      drawing.shapes.erase(drawing.shapes.begin() + shape_b);
      grown = shape_b < shape_a ? shape_a - 1 : shape_a;
    }
    std::vector<OrientedEdge> chain;
    bool closed = false;
    if (shape_chain(drawing, drawing.shapes[grown], chain, &closed) && closed) {
      /* Finished: it goes all the way round. */
      drawing.shapes[grown].has_fill = true;
    }
  }
  return true;
}

bool drawing_selection_bounds(const VectorDrawing &drawing, float2 *r_min, float2 *r_max)
{
  bool any = false;
  float2 lo(std::numeric_limits<float>::max(), std::numeric_limits<float>::max());
  float2 hi(-std::numeric_limits<float>::max(), -std::numeric_limits<float>::max());
  for (const MeshPoint &p : drawing.points) {
    if (p.selected) {
      any = true;
      lo = {std::min(lo.x, p.pos.x), std::min(lo.y, p.pos.y)};
      hi = {std::max(hi.x, p.pos.x), std::max(hi.y, p.pos.y)};
    }
  }
  *r_min = lo;
  *r_max = hi;
  return any;
}

/* For each selected point on a line: whether a point next to it on any of the first `curves` curves is selected too. */
static std::vector<bool> points_beside_picked(const VectorDrawing &drawing, int curves)
{
  std::vector<bool> beside_picked(drawing.points.size(), false);
  for (int c = 0; c < curves; c++) {
    const Curve &curve = drawing.curves[size_t(c)];
    const int n = int(curve.points.size());
    for (int k = 0; k < n; k++) {
      const int p = curve.points[size_t(k)].point;
      if (!drawing.points[size_t(p)].selected || n < 2) {
        continue;
      }
      for (const int step : {-1, 1}) {
        int j = k + step;
        if (!curve.closed && (j < 0 || j >= n)) {
          continue;
        }
        j = (j % n + n) % n;
        const MeshPoint &q = drawing.points[size_t(curve.points[size_t(j)].point)];
        beside_picked[size_t(p)] = beside_picked[size_t(p)] || q.selected;
      }
    }
  }
  return beside_picked;
}

bool drawing_duplicate_selected(VectorDrawing &drawing, std::map<uint64_t, uint64_t> *r_shapes)
{
  const int old_point_count = int(drawing.points.size());
  const int old_curve_count = int(drawing.curves.size());
  std::vector<int> point_copy(old_point_count, -1);
  const auto copy_point = [&](int p) {
    if (point_copy[p] < 0) {
      MeshPoint point = drawing.points[p];
      drawing.points.push_back(point);
      point_copy[p] = int(drawing.points.size()) - 1;
    }
    return point_copy[p];
  };
  /* (curve, segment) in the original to (curve, segment) in the copy, for shapes. */
  std::map<std::pair<int, int>, ShapeEdge> segment_copy;

  for (int c = 0; c < old_curve_count; c++) {
    const Curve curve = drawing.curves[c];
    const int n = int(curve.points.size());
    const auto selected = [&](int k) { return drawing.points[curve.points[k].point].selected; };
    int selected_count = 0;
    for (int k = 0; k < n; k++) {
      selected_count += selected(k);
    }
    if (selected_count < 2) {
      continue;
    }
    if (curve.closed && selected_count == n) {
      Curve copy = curve;
      for (CurvePoint &cp : copy.points) {
        cp.point = copy_point(cp.point);
      }
      drawing.curves.push_back(std::move(copy));
      for (int s = 0; s < curve.segment_count(); s++) {
        segment_copy[{c, s}] = {int(drawing.curves.size()) - 1, s};
      }
      continue;
    }
    /* Start each run at a selected point whose predecessor isn't selected; on a closed curve
     * a run may wrap past the last point. */
    for (int start = 0; start < n; start++) {
      const int prev = curve.closed ? (start + n - 1) % n : start - 1;
      if (!selected(start) || (prev >= 0 && selected(prev))) {
        continue;
      }
      std::vector<int> run;
      std::vector<int> segments;
      int k = start;
      for (int steps = 0; steps < n && selected(k); steps++) {
        run.push_back(k);
        const int next = k + 1;
        if (next >= n && !curve.closed) {
          break;
        }
        if (selected(next % n) && steps + 1 < n) {
          segments.push_back(k);
        }
        k = next % n;
      }
      /* A point alone on this curve has no piece of it to copy: it is copied below, as a point on no curve. */
      if (run.size() < 2) {
        continue;
      }
      Curve copy;
      for (const int r : run) {
        CurvePoint cp = curve.points[r];
        cp.point = copy_point(cp.point);
        copy.points.push_back(cp);
      }
      drawing.curves.push_back(std::move(copy));
      const int new_curve = int(drawing.curves.size()) - 1;
      for (int i = 0; i < int(segments.size()); i++) {
        segment_copy[{c, segments[i]}] = {new_curve, i};
      }
    }
  }
  /* Selected points no copied piece took and with no picked point shown beside them on any of their lines (alone,
   * or on no curve) are copied on their own, on no curve, as loose points: any number of points
   * can be duplicated. */
  const std::vector<bool> beside_picked = points_beside_picked(drawing, old_curve_count);
  for (int p = 0; p < old_point_count; p++) {
    if (drawing.points[p].selected && point_copy[p] < 0 && !beside_picked[size_t(p)]) {
      copy_point(p);
    }
  }
  if (int(drawing.points.size()) == old_point_count) {
    return false;
  }

  /* A shape the copied pieces wholly cover is copied as it is. One they cover only part of gives the copy a
   * shape of its own in the same look, once however many shapes drew those pieces: a piece of a stroke keeps
   * its line (without the fill it can't close); a piece of a fill with no line stays a fill with no line (it
   * shows once closed), never gaining a stroke the original didn't have. */
  const int old_shape_count = int(drawing.shapes.size());
  std::vector<std::vector<ShapeEdge>> lines;
  std::vector<uint64_t> copied_from;
  for (int s = 0; s < old_shape_count; s++) {
    Shape copy = drawing.shapes[s];
    std::vector<ShapeEdge> edges;
    for (const ShapeEdge &edge : copy.edges) {
      if (auto it = segment_copy.find({edge.curve, edge.segment}); it != segment_copy.end()) {
        edges.push_back(it->second);
      }
    }
    if (edges.empty()) {
      continue;
    }
    const bool covered = edges.size() == copy.edges.size();
    if (!covered) {
      std::vector<ShapeEdge> sorted = edges;
      std::sort(sorted.begin(), sorted.end(), [](const ShapeEdge &x, const ShapeEdge &y) {
        return x.curve != y.curve ? x.curve < y.curve : x.segment < y.segment;
      });
      if (std::find(lines.begin(), lines.end(), sorted) != lines.end()) {
        continue;
      }
      lines.push_back(std::move(sorted));
      if (copy.has_outline) {
        copy.has_fill = false;
      }
    }
    copy.edges = std::move(edges);
    copied_from.push_back(copy.id);
    drawing.shapes.push_back(std::move(copy));
  }
  /* A copied tree stands on its own: its sub shapes under the copied parent. */
  drawing_shapes_copied(drawing, size_t(old_shape_count), copied_from, true);
  for (size_t k = 0; r_shapes && k < copied_from.size(); k++) {
    (*r_shapes)[copied_from[k]] = drawing.shapes[size_t(old_shape_count) + k].id;
  }

  for (int p = 0; p < int(drawing.points.size()); p++) {
    drawing.points[p].selected = p >= old_point_count;
  }
  /* The selection is the copy now: handles picked on their own stay behind no more (moving the copy would
   * swing them over with it, the original's points staying put). */
  for (Curve &curve : drawing.curves) {
    for (CurvePoint &cp : curve.points) {
      cp.select_in = cp.select_out = false;
    }
  }
  return true;
}

void drawing_remove_separated(VectorDrawing &drawing)
{
  const std::vector<ShapeEdge> edges = drawing_selected_edges(drawing);
  std::vector<bool> on_edge(drawing.points.size(), false);
  for (const ShapeEdge &e : edges) {
    int a, b;
    curve_segment_points(drawing.curves[size_t(e.curve)], e.segment, &a, &b);
    on_edge[size_t(a)] = on_edge[size_t(b)] = true;
  }
  /* Copied on their own (drawing_duplicate_selected): picked, on no picked segment, with no picked point beside them. */
  const std::vector<bool> beside = points_beside_picked(drawing, int(drawing.curves.size()));
  std::set<uint64_t> alone;
  for (size_t i = 0; i < drawing.points.size(); i++) {
    if (drawing.points[i].selected && !on_edge[i] && !beside[i]) {
      alone.insert(drawing.points[i].id);
    }
  }
  const auto on_curves = [&] {
    std::vector<bool> used(drawing.points.size(), false);
    for (const Curve &curve : drawing.curves) {
      for (const CurvePoint &cp : curve.points) {
        used[size_t(cp.point)] = true;
      }
    }
    return used;
  };
  /* Points on a line now: one the taking leaves on none (the other end of a line of two) goes with it. */
  std::set<uint64_t> were_on;
  {
    const std::vector<bool> used = on_curves();
    for (size_t i = 0; i < drawing.points.size(); i++) {
      if (used[i]) {
        were_on.insert(drawing.points[i].id);
      }
    }
  }
  drawing_delete_edges(drawing, edges);
  {
    const std::vector<bool> used = on_curves();
    std::vector<bool> remove(drawing.points.size(), false);
    for (size_t i = 0; i < drawing.points.size(); i++) {
      remove[i] = alone.count(drawing.points[i].id) || (!used[i] && (drawing.points[i].selected ||
                                                                      were_on.count(drawing.points[i].id)));
    }
    drawing_remove_points(drawing, remove);
  }
  {
    /* Taking a lone point off a line of two leaves the other end on no line. */
    const std::vector<bool> used = on_curves();
    std::vector<bool> remove(drawing.points.size(), false);
    bool any = false;
    for (size_t i = 0; i < drawing.points.size(); i++) {
      remove[i] = !used[i] && were_on.count(drawing.points[i].id);
      any = any || remove[i];
    }
    if (any) {
      drawing_remove_points(drawing, remove);
    }
  }
  for (MeshPoint &p : drawing.points) {
    p.selected = false;
  }
}

std::vector<bool> drawing_selected_shapes(const VectorDrawing &drawing)
{
  std::vector<bool> selected(drawing.shapes.size(), false);
  for (size_t s = 0; s < drawing.shapes.size(); s++) {
    for (const ShapeEdge &edge : drawing.shapes[s].edges) {
      int a, b;
      curve_segment_points(drawing.curves[edge.curve], edge.segment, &a, &b);
      if (drawing.points[a].selected || drawing.points[b].selected) {
        selected[s] = true;
        break;
      }
    }
  }
  return selected;
}

/* Whether every point along the shape's edges is selected. */
static bool shape_all_selected(const VectorDrawing &drawing, const Shape &shape)
{
  for (const ShapeEdge &edge : shape.edges) {
    int a, b;
    curve_segment_points(drawing.curves[edge.curve], edge.segment, &a, &b);
    if (!drawing.points[a].selected || !drawing.points[b].selected) {
      return false;
    }
  }
  return !shape.edges.empty();
}

int drawing_join_fills(VectorDrawing &drawing, bool *r_intersects)
{
  std::vector<int> picked;
  std::vector<float2> outline;
  for (int s = 0; s < int(drawing.shapes.size()); s++) {
    const Shape &shape = drawing.shapes[s];
    if (!shape_all_selected(drawing, shape)) {
      continue;
    }
    bool goes_round = false;
    for (const Shape &run : shape_runs(drawing, shape)) {
      bool closed = false;
      shape_outline(drawing, run, 1, outline, nullptr, &closed);
      goes_round |= closed;
    }
    if (goes_round) {
      picked.push_back(s);
    }
  }
  drawing_ensure_ids(drawing);
  /* A sub shape of one of them goes along with it, as it is, where that leaves some to join. */
  {
    std::set<uint64_t> ids;
    for (const int s : picked) {
      ids.insert(drawing.shapes[size_t(s)].id);
    }
    std::vector<int> tops;
    for (const int s : picked) {
      uint64_t up = drawing.shapes[size_t(s)].parent;
      for (size_t n = 0; n < drawing.shapes.size() && up != 0 && !ids.contains(up); n++) {
        const int above = drawing_shape_index(drawing, up);
        up = above < 0 ? 0 : drawing.shapes[size_t(above)].parent;
      }
      if (up == 0) {
        tops.push_back(s);
      }
    }
    if (tops.size() >= 2) {
      picked = std::move(tops);
    }
  }
  std::erase_if(picked, [&](int s) {
    const uint64_t id = drawing.shapes[size_t(s)].id;
    const bool intersects = std::any_of(drawing.shapes.begin(), drawing.shapes.end(), [&](const Shape &shape) {
      return shape.parent == id && shape.op == ShapeOp::Intersect;
    });
    if (intersects && r_intersects) {
      *r_intersects = true;
    }
    return intersects;
  });
  if (picked.size() < 2) {
    return 0;
  }
  Shape &joined = drawing.shapes[picked.front()];
  for (size_t k = 1; k < picked.size(); k++) {
    for (const ShapeEdge &edge : drawing.shapes[picked[k]].edges) {
      if (std::find(joined.edges.begin(), joined.edges.end(), edge) == joined.edges.end()) {
        joined.edges.push_back(edge);
      }
    }
  }
  joined.has_fill = true;
  if (joined.fill_rule == FillRule::Loops) {
    joined.fill_rule = FillRule::EvenOdd;
  }
  for (size_t k = picked.size() - 1; k >= 1; k--) {
    drawing.joined.made.push_back({drawing.shapes[size_t(picked[k])].id, joined.id});
    shape_children_take(drawing, drawing.shapes[size_t(picked[k])].id, joined.id);
  }
  for (size_t k = picked.size() - 1; k >= 1; k--) {
    drawing.shapes.erase(drawing.shapes.begin() + picked[k]);
  }
  return int(picked.size());
}

/* A new shape in `style` filling and outlining curve `c`, all the way round. */
static void loop_shape_add(VectorDrawing &drawing, int c, const Style &style)
{
  Shape shape;
  shape.name = "Shape";
  shape.style = style;
  shape.has_fill = true;
  shape.has_outline = true;
  for (int seg = 0; seg < drawing.curves[size_t(c)].segment_count(); seg++) {
    shape.edges.push_back({c, seg});
  }
  drawing.shapes.push_back(std::move(shape));
}

int drawing_fill_bare_loops(VectorDrawing &drawing, const Style &style, const std::vector<bool> &closed)
{
  std::vector<bool> on_shape(drawing.curves.size(), false);
  for (const Shape &shape : drawing.shapes) {
    for (const ShapeEdge &e : shape.edges) {
      if (e.curve >= 0 && e.curve < int(on_shape.size())) {
        on_shape[size_t(e.curve)] = true;
      }
    }
  }
  int filled = 0;
  for (int c = 0; c < int(drawing.curves.size()); c++) {
    const Curve &curve = drawing.curves[size_t(c)];
    if (size_t(c) >= closed.size() || !closed[size_t(c)] || on_shape[size_t(c)] || !curve.closed ||
        curve.points.size() < 3)
    {
      continue;
    }
    loop_shape_add(drawing, c, style);
    filled++;
  }
  if (filled > 0) {
    drawing_ensure_ids(drawing);
  }
  return filled;
}

int drawing_fill_loops(VectorDrawing &drawing, const Style &style)
{
  int filled = 0;
  for (int c = 0; c < int(drawing.curves.size()); c++) {
    Curve &curve = drawing.curves[size_t(c)];
    if (!std::all_of(curve.points.begin(), curve.points.end(),
                     [&](const CurvePoint &cp) { return drawing.points[size_t(cp.point)].selected; }))
    {
      continue;
    }
    /* Ends merged before merging closed loops: its last point its first again. Closed only as it is filled (with
     * nothing to fill, F changes nothing); its segments keep their numbers. */
    Curve shut = curve;
    if (!shut.closed && shut.points.size() >= 4 && shut.points.back().point == shut.points.front().point) {
      shut.points.front().handle_in = shut.points.back().handle_in;
      shut.points.pop_back();
      shut.closed = true;
    }
    if (!shut.closed || shut.points.size() < 3) {
      continue;
    }
    const int segments = shut.segment_count();
    /* A filled shape all the way round it (a fill joined with others, or with holes, too) has it filled already; a
     * line all the way round it, on nothing else, is filled. */
    int round = -1;
    bool has_fill = false;
    for (int s = 0; s < int(drawing.shapes.size()) && !has_fill; s++) {
      const Shape &shape = drawing.shapes[size_t(s)];
      std::vector<bool> on(size_t(segments), false);
      bool only_here = !shape.edges.empty();
      for (const ShapeEdge &e : shape.edges) {
        if (e.curve != c || e.segment < 0 || e.segment >= segments) {
          only_here = false;
          continue;
        }
        on[size_t(e.segment)] = true;
      }
      if (!std::all_of(on.begin(), on.end(), [](bool b) { return b; })) {
        continue;
      }
      if (shape.has_fill) {
        has_fill = true;
      }
      else if (only_here) {
        round = s;
      }
    }
    if (has_fill) {
      continue;
    }
    curve = std::move(shut);
    if (round >= 0) {
      drawing.shapes[size_t(round)].has_fill = true;
      filled++;
      continue;
    }
    loop_shape_add(drawing, c, style);
    filled++;
  }
  if (filled > 0) {
    drawing_ensure_ids(drawing);
  }
  return filled;
}

/* Union-find over a drawing's points: those a curve runs through are one part. */
static std::vector<int> point_part_roots(const VectorDrawing &drawing)
{
  std::vector<int> up(drawing.points.size());
  std::iota(up.begin(), up.end(), 0);
  const auto find = [&](int i) {
    while (up[size_t(i)] != i) {
      up[size_t(i)] = up[size_t(up[size_t(i)])];
      i = up[size_t(i)];
    }
    return i;
  };
  for (const Curve &curve : drawing.curves) {
    for (size_t k = 1; k < curve.points.size(); k++) {
      const int a = find(curve.points[0].point), b = find(curve.points[k].point);
      if (a != b) {
        up[size_t(std::max(a, b))] = std::min(a, b);
      }
    }
  }
  for (int i = 0; i < int(up.size()); i++) {
    up[size_t(i)] = find(i);
  }
  return up;
}

std::map<uint64_t, int> drawing_point_parts(const VectorDrawing &drawing)
{
  const std::vector<int> roots = point_part_roots(drawing);
  std::map<uint64_t, int> parts;
  for (size_t i = 0; i < drawing.points.size(); i++) {
    parts[drawing.points[i].id] = roots[i];
  }
  return parts;
}

/* The point a shape's edge starts at (-1 for an edge off its curve). */
static int edge_first_point(const VectorDrawing &drawing, const ShapeEdge &e)
{
  if (e.curve < 0 || e.curve >= int(drawing.curves.size()) || e.segment < 0 ||
      e.segment >= drawing.curves[size_t(e.curve)].segment_count())
  {
    return -1;
  }
  int a, b;
  curve_segment_points(drawing.curves[size_t(e.curve)], e.segment, &a, &b);
  return a;
}

int drawing_shapes_join(VectorDrawing &drawing, uint64_t look, bool at_selected)
{
  if (drawing.shapes.size() < 2) {
    return 0;
  }
  const std::vector<int> part = point_part_roots(drawing);
  /* Shapes sharing a part, under the same parent, by union-find. */
  std::vector<int> up(drawing.shapes.size());
  std::iota(up.begin(), up.end(), 0);
  const auto find = [&](int i) {
    while (up[size_t(i)] != i) {
      up[size_t(i)] = up[size_t(up[size_t(i)])];
      i = up[size_t(i)];
    }
    return i;
  };
  std::map<std::pair<uint64_t, int>, int> first;
  for (int s = 0; s < int(drawing.shapes.size()); s++) {
    for (const ShapeEdge &e : drawing.shapes[size_t(s)].edges) {
      const int p = edge_first_point(drawing, e);
      if (p < 0) {
        continue;
      }
      const auto [it, added] = first.try_emplace({drawing.shapes[size_t(s)].parent, part[size_t(p)]}, s);
      if (!added) {
        const int a = find(s), b = find(it->second);
        if (a != b) {
          up[size_t(std::max(a, b))] = std::min(a, b);
        }
      }
    }
  }
  std::map<int, std::vector<int>> groups;
  for (int s = 0; s < int(drawing.shapes.size()); s++) {
    groups[find(s)].push_back(s);
  }
  std::vector<bool> gone(drawing.shapes.size(), false);
  std::map<uint64_t, uint64_t> into;
  int joined = 0;
  /* Whether shape `m` runs through a selected point. */
  const auto at_pick = [&](int m) {
    for (const ShapeEdge &e : drawing.shapes[size_t(m)].edges) {
      if (e.curve < 0 || e.curve >= int(drawing.curves.size())) {
        continue;
      }
      int a, b;
      curve_segment_points(drawing.curves[size_t(e.curve)], e.segment, &a, &b);
      if (drawing.points[size_t(a)].selected || drawing.points[size_t(b)].selected) {
        return true;
      }
    }
    return false;
  };
  for (const auto &[root, all] : groups) {
    std::vector<int> members;
    for (const int m : all) {
      if (!at_selected || at_pick(m)) {
        members.push_back(m);
      }
    }
    if (members.size() < 2) {
      continue;
    }
    int looked = -1;
    for (const int m : members) {
      looked = drawing.shapes[size_t(m)].id == look && look != 0 ? m : looked;
    }
    const int owner = looked >= 0 ? looked : members.front();
    const auto source = [&](bool fill) {
      const auto has = [&](int m) {
        return fill ? drawing.shapes[size_t(m)].has_fill : drawing.shapes[size_t(m)].has_outline;
      };
      if (looked >= 0 && has(looked)) {
        return looked;
      }
      for (const int m : members) {
        if (has(m)) {
          return m;
        }
      }
      return -1;
    };
    const int fill_from = source(true), line_from = source(false);
    /* Its loops first, so each still goes round when chained (a line running on from one doesn't take it open). */
    std::vector<int> order = {owner};
    for (const int m : members) {
      if (m != owner) {
        order.push_back(m);
      }
    }
    std::vector<ShapeEdge> loops, rest;
    for (const int m : order) {
      for (const Shape &run : shape_runs(drawing, drawing.shapes[size_t(m)])) {
        std::vector<OrientedEdge> chain;
        bool closed = false;
        shape_chain(drawing, run, chain, &closed);
        std::vector<ShapeEdge> &to = closed ? loops : rest;
        to.insert(to.end(), run.edges.begin(), run.edges.end());
      }
    }
    Shape merged = drawing.shapes[size_t(owner)];
    merged.edges.clear();
    for (const std::vector<ShapeEdge> *list : {&loops, &rest}) {
      for (const ShapeEdge &e : *list) {
        if (std::find(merged.edges.begin(), merged.edges.end(), e) == merged.edges.end()) {
          merged.edges.push_back(e);
        }
      }
    }
    merged.has_fill = fill_from >= 0;
    if (fill_from >= 0) {
      merged.style.fill = drawing.shapes[size_t(fill_from)].style.fill;
      merged.fill_color_keys = drawing.shapes[size_t(fill_from)].fill_color_keys;
      merged.fill_rule = drawing.shapes[size_t(fill_from)].fill_rule;
    }
    merged.has_outline = line_from >= 0;
    if (line_from >= 0) {
      const Style &line = drawing.shapes[size_t(line_from)].style;
      merged.style.line = line.line;
      merged.line_color_keys = drawing.shapes[size_t(line_from)].line_color_keys;
      merged.style.line_width = line.line_width;
      merged.style.brush = line.brush;
      merged.line_align = drawing.shapes[size_t(line_from)].line_align;
    }
    /* A material is the whole look: the active point's shape's, else the fill's, else the line's. */
    const int material_from = looked >= 0 ? looked : fill_from >= 0 ? fill_from : line_from >= 0 ? line_from : owner;
    merged.material = drawing.shapes[size_t(material_from)].material;
    merged.material_last = drawing.shapes[size_t(material_from)].material_last;
    drawing.shapes[size_t(owner)] = std::move(merged);
    for (const int m : members) {
      if (m != owner) {
        gone[size_t(m)] = true;
        into[drawing.shapes[size_t(m)].id] = drawing.shapes[size_t(owner)].id;
        drawing.joined.made.push_back({drawing.shapes[size_t(m)].id, drawing.shapes[size_t(owner)].id, m == fill_from, m == line_from});
        joined++;
      }
    }
  }
  if (joined == 0) {
    return 0;
  }
  for (Shape &shape : drawing.shapes) {
    const auto it = into.find(shape.parent);
    if (it != into.end()) {
      shape.parent = it->second;
    }
  }
  size_t w = 0;
  for (size_t s = 0; s < drawing.shapes.size(); s++) {
    if (!gone[s]) {
      if (w != s) {
        drawing.shapes[w] = std::move(drawing.shapes[s]);
      }
      w++;
    }
  }
  drawing.shapes.resize(w);
  return joined;
}

/* A shape name not taken in the drawing: `name` without its number, then .001 on. */
static std::string shape_copy_name(const VectorDrawing &drawing, const std::string &name)
{
  std::string base = name;
  const size_t dot = base.rfind('.');
  if (dot != std::string::npos && dot + 4 == base.size() &&
      std::all_of(base.begin() + std::ptrdiff_t(dot) + 1, base.end(), [](char c) { return c >= '0' && c <= '9'; }))
  {
    base.resize(dot);
  }
  for (int n = 1;; n++) {
    char suffix[16];
    std::snprintf(suffix, sizeof(suffix), ".%03d", n);
    const std::string candidate = base + suffix;
    if (std::none_of(drawing.shapes.begin(), drawing.shapes.end(),
                     [&](const Shape &s) { return s.name == candidate; }))
    {
      return candidate;
    }
  }
}

/* What a shape's loops and those of the shapes under it cover, on its own or all together. */
static void tree_loops(const VectorDrawing &drawing, const Shape &shape, std::vector<std::vector<float2>> &loops)
{
  for (std::vector<float2> &loop : shape_fill_loops(drawing, shape, 12)) {
    loops.push_back(std::move(loop));
  }
  for (const int c : shape_children(drawing, shape.id)) {
    tree_loops(drawing, drawing.shapes[size_t(c)], loops);
  }
}

/* `drawing` as its points are now and as they are on frame 0 and on each frame one of them is keyed: a sub shape moves over
 * a part it isn't on now. */
static std::vector<VectorDrawing> drawing_as_keyed(const VectorDrawing &drawing)
{
  std::vector<VectorDrawing> out = {drawing};
  std::set<int> frames;
  for (const MeshPoint &p : drawing.points) {
    for (const auto &key : p.pos_keys.keys) {
      frames.insert(key.frame);
    }
  }
  for (const int frame : frames) {
    VectorDrawing &then = out.emplace_back(drawing);
    for (MeshPoint &p : then.points) {
      if (p.pos_keys.animated()) {
        p.pos = p.setup_pos + p.pos_keys.evaluate(frame);
      }
    }
  }
  return out;
}

/* Whether two points' keys move them alike, on every timeline (but for rounding: a whole drawing moved). */
static bool keys_alike(const std::vector<Key<float2>> &a, const std::vector<Key<float2>> &b)
{
  const auto near = [](float2 p, float2 q) { return distance(p, q) <= 1e-4f; };
  return std::equal(a.begin(), a.end(), b.begin(), b.end(), [&](Key<float2> k, const Key<float2> &o) {
    if (!near(k.value, o.value) || !near(k.rest, o.rest) || !near(k.path_in, o.path_in) || !near(k.path_out, o.path_out)) {
      return false;
    }
    k.value = o.value;
    k.rest = o.rest;
    k.path_in = o.path_in;
    k.path_out = o.path_out;
    k.selected = o.selected;
    return k == o;
  });
}

/* Whether a channel's keys, on any timeline, ever change what they key. */
template<typename T> static bool keys_change(const Channel<T> &ch, const T &rest)
{
  const auto change = [&](const std::vector<Key<T>> &keys) {
    return std::any_of(keys.begin(), keys.end(), [&](const Key<T> &k) {
      if constexpr (std::is_same_v<T, float>) {
        return std::fabs(k.value - rest) > 1e-4f;
      }
      else {
        return distance(k.value, rest) > 1e-4f;
      }
    });
  };
  return change(ch.keys) || std::any_of(ch.actions.begin(), ch.actions.end(), [&](const auto &a) { return change(a.second); });
}

/* Whether some of `points` can move against the others: by keys on any timeline, or by bones they follow otherwise. On which
 * frames, and how far, isn't asked: an action bone turned, a pose or a frame between two keys can put them anywhere. */
static bool points_move_apart(const VectorDrawing &drawing, const std::set<int> &points)
{
  if (points.empty()) {
    return false;
  }
  const MeshPoint &first = drawing.points[size_t(*points.begin())];
  for (const int i : points) {
    const MeshPoint &p = drawing.points[size_t(i)];
    if (p.weights != first.weights || !keys_alike(p.pos_keys.keys, first.pos_keys.keys) ||
        p.pos_keys.actions.size() != first.pos_keys.actions.size())
    {
      return true;
    }
    for (const auto &[name, keys] : p.pos_keys.actions) {
      const auto other = first.pos_keys.actions.find(name);
      if (other == first.pos_keys.actions.end() || !keys_alike(keys, other->second)) {
        return true;
      }
    }
  }
  for (const Curve &curve : drawing.curves) {
    for (const CurvePoint &cp : curve.points) {
      if (points.contains(cp.point) &&
          (keys_change(cp.handle_in_keys, float2()) || keys_change(cp.handle_out_keys, float2()) ||
           keys_change(cp.curvature_keys, cp.curvature_keys.keys.empty() ? cp.curvature : cp.curvature_keys.keys.front().value)))
      {
        return true;
      }
    }
  }
  return false;
}

/* The points a shape and all those under it run through. */
static void tree_points(const VectorDrawing &drawing, const Shape &shape, std::set<int> &points)
{
  const std::vector<int> own = shape_points(drawing, shape);
  points.insert(own.begin(), own.end());
  for (const int c : shape_children(drawing, shape.id)) {
    tree_points(drawing, drawing.shapes[size_t(c)], points);
  }
}

/* Which parts of a shape about to be split its sub shapes go on with, so that it looks the same after. */
struct PartsSubShapes {
  /* Each part's group: the parts one shape is made of. A sub shape added to two parts (Union, Exclude) keeps them one, as
   * what it adds lies over both. */
  std::vector<int> group;
  /* Each sub shape (by id) with the groups it acts on, which have a shape of it each. */
  std::vector<std::pair<uint64_t, std::vector<int>>> under;
};

/* `parts[0]` is the one that stays the shape `shape` was. `asked`: the parts are to be split (Separate Fills), one shape
 * added to two of them staying with the first. `bent`: more than their keys and bones moves the points apart. */
static PartsSubShapes parts_sub_shapes(const VectorDrawing &drawing, const Shape &shape, const std::vector<Shape> &parts,
                                       bool asked, bool bent)
{
  PartsSubShapes out;
  out.group.resize(parts.size());
  std::iota(out.group.begin(), out.group.end(), 0);
  const std::vector<int> children = shape_children(drawing, shape.id);
  if (children.empty()) {
    return out;
  }
  /* (An open one has no fill for them to act on.) */
  std::vector<bool> closed;
  for (const Shape &part : parts) {
    closed.push_back(shape_closed_all(drawing, part));
  }
  std::vector<std::vector<bool>> on(children.size(), std::vector<bool>(parts.size(), false));
  for (const VectorDrawing &then : drawing_as_keyed(drawing)) {
    /* A part reaches as far as what is added to it. */
    std::vector<std::vector<std::vector<float2>>> loops(parts.size());
    for (size_t k = 0; k < parts.size(); k++) {
      if (closed[k]) {
        loops[k] = shape_fill_loops(then, parts[k], 12);
      }
    }
    for (size_t c = 0; c < children.size(); c++) {
      const Shape &child = then.shapes[size_t(children[c])];
      std::vector<std::vector<float2>> covers;
      tree_loops(then, child, covers);
      const std::vector<FillPiece> area = fill_area(covers, FillRule::Loops);
      const bool adds = child.op == ShapeOp::Union || child.op == ShapeOp::Exclude;
      for (size_t k = 0; k < parts.size(); k++) {
        /* What lies outside an Intersect goes: a part wholly outside it isn't shown at all. */
        if (!closed[k] || (child.op != ShapeOp::Intersect &&
                           !fill_overlap(std::vector<FillPiece>(fill_area(loops[k], FillRule::Loops)), area)))
        {
          continue;
        }
        on[c][k] = true;
        if (adds && child.shown) {
          loops[k].insert(loops[k].end(), covers.begin(), covers.end());
        }
      }
    }
  }
  /* A hole over a part on none of those frames can come over it on another, by an action, a bone or between two keys, when
   * either moves: it is given to that part too, which looks no different until it does. (An Exclude too, which would show as
   * a fill of its own beside either: the parts stay one.) */
  const std::vector<std::vector<bool>> over = on;
  std::set<int> added;
  for (const int c : children) {
    if (const Shape &child = drawing.shapes[size_t(c)];
        child.shown && (child.op == ShapeOp::Union || child.op == ShapeOp::Exclude))
    {
      tree_points(drawing, child, added);
    }
  }
  for (size_t c = 0; c < children.size(); c++) {
    const Shape &child = drawing.shapes[size_t(children[c])];
    if (child.op != ShapeOp::Subtract && !(child.op == ShapeOp::Exclude && child.shown)) {
      continue;
    }
    std::set<int> with = added;
    tree_points(drawing, child, with);
    for (size_t k = 0; k < parts.size(); k++) {
      if (!closed[k] || on[c][k]) {
        continue;
      }
      std::set<int> points = with;
      const std::vector<int> own = shape_points(drawing, parts[k]);
      points.insert(own.begin(), own.end());
      on[c][k] = bent || points_move_apart(drawing, points);
    }
  }
  for (size_t c = 0; c < children.size(); c++) {
    const Shape &child = drawing.shapes[size_t(children[c])];
    const auto first = std::find(on[c].begin(), on[c].end(), true);
    if (first == on[c].end() || !child.shown ||
        !(child.op == ShapeOp::Exclude || (child.op == ShapeOp::Union && !asked)))
    {
      continue;
    }
    for (size_t k = 0; k < parts.size(); k++) {
      if (on[c][k]) {
        const int was = out.group[k], into = out.group[size_t(first - on[c].begin())], low = std::min(was, into), high = std::max(was, into);
        std::replace(out.group.begin(), out.group.end(), high, low);
      }
    }
  }
  for (size_t c = 0; c < children.size(); c++) {
    const Shape &child = drawing.shapes[size_t(children[c])];
    /* (Those it is over first: the first has the shape itself, the others a copy.) */
    std::vector<int> groups;
    for (const bool now : {true, false}) {
      for (size_t k = 0; k < parts.size(); k++) {
        if (on[c][k] && over[c][k] == now && std::find(groups.begin(), groups.end(), out.group[k]) == groups.end()) {
          groups.push_back(out.group[k]);
        }
      }
    }
    if (child.op == ShapeOp::Union && !groups.empty()) {
      groups.resize(1);
    }
    out.under.push_back({child.id, std::move(groups)});
  }
  return out;
}

/* A sub shape that acts on shapes split off: it goes under the first of `parents`, a copy of it (and of what is under it),
 * on points of its own, under each other. */
struct SubShapeShared {
  uint64_t shape = 0;
  std::vector<uint64_t> parents;
};

/* `ids`: the shape each group is now. */
static void sub_shapes_shared_add(std::vector<SubShapeShared> &shared, const PartsSubShapes &subs,
                                  const std::vector<uint64_t> &ids)
{
  for (const auto &[child, groups] : subs.under) {
    /* (On the first alone, it is there.) */
    if (groups.empty() || groups == std::vector<int>{0}) {
      continue;
    }
    SubShapeShared &share = shared.emplace_back(SubShapeShared{.shape = child, .parents = {}});
    for (const int g : groups) {
      share.parents.push_back(ids[size_t(g)]);
    }
  }
}

static void sub_shapes_share(VectorDrawing &drawing, const std::vector<SubShapeShared> &shared)
{
  for (const SubShapeShared &share : shared) {
    const int at = drawing_shape_index(drawing, share.shape);
    if (at < 0) {
      continue;
    }
    drawing.shapes[size_t(at)].parent = share.parents.front();
    for (size_t n = 1; n < share.parents.size(); n++) {
      /* Its points alone picked, for a Duplicate of them. */
      std::vector<char> picked;
      std::vector<std::pair<bool, bool>> handles;
      for (MeshPoint &p : drawing.points) {
        picked.push_back(char(p.selected));
        p.selected = false;
      }
      for (const Curve &curve : drawing.curves) {
        for (const CurvePoint &cp : curve.points) {
          handles.push_back({cp.select_in, cp.select_out});
        }
      }
      std::set<uint64_t> tree;
      const std::function<void(const Shape &)> pick = [&](const Shape &shape) {
        tree.insert(shape.id);
        for (const ShapeEdge &e : shape.edges) {
          int a, b;
          curve_segment_points(drawing.curves[size_t(e.curve)], e.segment, &a, &b);
          drawing.points[size_t(a)].selected = drawing.points[size_t(b)].selected = true;
        }
        for (const int c : shape_children(drawing, shape.id)) {
          pick(drawing.shapes[size_t(c)]);
        }
      };
      pick(drawing.shapes[size_t(drawing_shape_index(drawing, share.shape))]);
      const size_t points = drawing.points.size();
      std::map<uint64_t, uint64_t> copies;
      const bool copied = drawing_duplicate_selected(drawing, &copies);
      for (size_t i = 0; i < drawing.points.size(); i++) {
        drawing.points[i].selected = i < points && picked[i];
      }
      size_t h = 0;
      for (Curve &curve : drawing.curves) {
        for (CurvePoint &cp : curve.points) {
          if (h < handles.size()) {
            std::tie(cp.select_in, cp.select_out) = handles[h++];
          }
        }
      }
      if (!copied) {
        continue;
      }
      drawing_ensure_ids(drawing);
      /* (Not those of other shapes on the same points.) */
      for (const auto &[from, into] : copies) {
        const int c = drawing_shape_index(drawing, into);
        if (!tree.contains(from)) {
          drawing.shapes.erase(drawing.shapes.begin() + c);
          continue;
        }
        /* (Copied whole, its edges are in the order of the other's.) */
        const std::vector<ShapeEdge> &of = drawing.shapes[size_t(drawing_shape_index(drawing, from))].edges;
        const std::vector<ShapeEdge> &made = drawing.shapes[size_t(c)].edges;
        for (size_t e = 0; e < made.size() && e < of.size(); e++) {
          int was[2], is[2];
          curve_segment_points(drawing.curves[size_t(of[e].curve)], of[e].segment, &was[0], &was[1]);
          curve_segment_points(drawing.curves[size_t(made[e].curve)], made[e].segment, &is[0], &is[1]);
          for (const int end : {0, 1}) {
            drawing.joined.points[drawing.points[size_t(was[end])].id].insert(drawing.points[size_t(is[end])].id);
          }
        }
        Shape copy = std::move(drawing.shapes[size_t(c)]);
        drawing.shapes.erase(drawing.shapes.begin() + c);
        const int beside = drawing_shape_index(drawing, from);
        copy.name = shape_copy_name(drawing, drawing.shapes[size_t(beside)].name);
        if (from == share.shape) {
          copy.parent = share.parents[n];
        }
        drawing.joined.made.push_back({.from = from, .into = copy.id, .split = true});
        /* Just after the one it is of: they act on their parent in this order. */
        drawing.shapes.insert(drawing.shapes.begin() + beside + 1, std::move(copy));
      }
    }
  }
  if (!shared.empty()) {
    drawing_shape_tree_mend(drawing);
  }
}

int drawing_shapes_split(VectorDrawing &drawing, const std::map<uint64_t, int> &before, bool bent)
{
  std::vector<SubShapeShared> shared;
  const std::vector<int> part = point_part_roots(drawing);
  int made = 0;
  for (int s = int(drawing.shapes.size()) - 1; s >= 0; s--) {
    /* (Two that each cut their parent down to themselves would leave nothing of it.) */
    if (drawing.shapes[size_t(s)].parent != 0 && drawing.shapes[size_t(s)].op == ShapeOp::Intersect) {
      continue;
    }
    /* Its edges by the part they are on now, in the order they first come; each part's part before. */
    std::vector<int> roots;
    std::vector<std::vector<ShapeEdge>> parts;
    std::vector<int> was;
    for (const ShapeEdge &e : drawing.shapes[size_t(s)].edges) {
      const int p = edge_first_point(drawing, e);
      if (p < 0) {
        continue;
      }
      const auto at = std::find(roots.begin(), roots.end(), part[size_t(p)]);
      if (at == roots.end()) {
        roots.push_back(part[size_t(p)]);
        parts.push_back({e});
        const auto b = before.find(drawing.points[size_t(p)].id);
        was.push_back(b == before.end() ? -1 : b->second);
      }
      else {
        parts[size_t(at - roots.begin())].push_back(e);
      }
    }
    if (parts.size() < 2) {
      continue;
    }
    /* Of the parts that were one before, all but the biggest go (the first of the biggest stays). */
    std::vector<size_t> off;
    for (size_t i = 0; i < parts.size(); i++) {
      if (was[i] < 0) {
        continue;
      }
      size_t keep = parts.size();
      for (size_t j = 0; j < parts.size(); j++) {
        if (was[j] == was[i] && (keep == parts.size() || parts[j].size() > parts[keep].size())) {
          keep = j;
        }
      }
      if (keep != i) {
        off.push_back(i);
      }
    }
    if (off.empty()) {
      continue;
    }
    drawing_ensure_ids(drawing);
    Shape &shape = drawing.shapes[size_t(s)];
    std::vector<Shape> pieces = {shape};
    for (const size_t i : off) {
      std::erase_if(pieces[0].edges, [&](const ShapeEdge &e) {
        return std::find(parts[i].begin(), parts[i].end(), e) != parts[i].end();
      });
      pieces.push_back(shape);
      pieces.back().edges = parts[i];
    }
    const PartsSubShapes subs = parts_sub_shapes(drawing, shape, pieces, false, bent);
    std::vector<Shape> copies;
    std::vector<uint64_t> ids(pieces.size(), shape.id);
    for (size_t k = 1; k < pieces.size(); k++) {
      const size_t g = size_t(subs.group[k]);
      if (g != k) {
        pieces[g].edges.insert(pieces[g].edges.end(), pieces[k].edges.begin(), pieces[k].edges.end());
      }
    }
    if (subs.group == std::vector<int>(pieces.size(), 0)) {
      continue;
    }
    /* (In the order they were in.) */
    std::erase_if(shape.edges, [&](const ShapeEdge &e) {
      return std::find(pieces[0].edges.begin(), pieces[0].edges.end(), e) == pieces[0].edges.end();
    });
    for (size_t k = 1; k < pieces.size(); k++) {
      if (size_t(subs.group[k]) != k) {
        continue;
      }
      Shape copy = std::move(pieces[k]);
      copy.id = ids[k] = drawing.next_id++;
      drawing.joined.made.push_back({.from = shape.id, .into = copy.id, .split = true});
      copies.push_back(std::move(copy));
    }
    sub_shapes_shared_add(shared, subs, ids);
    for (size_t k = 0; k < copies.size(); k++) {
      copies[k].name = shape_copy_name(drawing, drawing.shapes[size_t(s)].name);
      drawing.shapes.insert(drawing.shapes.begin() + std::ptrdiff_t(s) + 1 + std::ptrdiff_t(k), std::move(copies[k]));
      made++;
    }
  }
  sub_shapes_share(drawing, shared);
  return made;
}

int drawing_shapes_cover(VectorDrawing &drawing)
{
  if (drawing.shapes.empty() || drawing.curves.empty()) {
    return 0;
  }
  /* Each curve's first segment in one flat list, and which are drawn. */
  std::vector<size_t> first(drawing.curves.size() + 1, 0);
  for (size_t c = 0; c < drawing.curves.size(); c++) {
    first[c + 1] = first[c] + size_t(std::max(drawing.curves[c].segment_count(), 0));
  }
  std::vector<char> drawn(first.back(), 0);
  /* The shapes at each point, with the curve they run along there: a segment joins only a shape on its own curve, so
   * one never spreads through a point another curve is welded to (a bare loop with a line welded on stays bare). */
  std::vector<std::vector<std::pair<int, int>>> at(drawing.points.size());
  const auto touch = [&](int p, int s, int c) {
    const std::pair<int, int> key{s, c};
    if (p >= 0 && size_t(p) < at.size() &&
        std::find(at[size_t(p)].begin(), at[size_t(p)].end(), key) == at[size_t(p)].end())
    {
      at[size_t(p)].push_back(key);
    }
  };
  for (int s = 0; s < int(drawing.shapes.size()); s++) {
    for (const ShapeEdge &e : drawing.shapes[size_t(s)].edges) {
      if (e.curve < 0 || size_t(e.curve) >= drawing.curves.size() || e.segment < 0 ||
          e.segment >= drawing.curves[size_t(e.curve)].segment_count())
      {
        continue;
      }
      drawn[first[size_t(e.curve)] + size_t(e.segment)] = 1;
      int a, b;
      curve_segment_points(drawing.curves[size_t(e.curve)], e.segment, &a, &b);
      touch(a, s, e.curve);
      touch(b, s, e.curve);
    }
  }
  if (std::all_of(drawn.begin(), drawn.end(), [](char d) { return d != 0; })) {
    return 0;
  }
  int added = 0;
  for (bool changed = true; changed;) {
    changed = false;
    for (size_t c = 0; c < drawing.curves.size(); c++) {
      const Curve &curve = drawing.curves[c];
      for (int seg = 0; seg < curve.segment_count(); seg++) {
        if (drawn[first[c] + size_t(seg)]) {
          continue;
        }
        int a, b;
        curve_segment_points(curve, seg, &a, &b);
        if (a < 0 || b < 0 || size_t(a) >= at.size() || size_t(b) >= at.size()) {
          continue;
        }
        /* A shape on this curve at both ends (the gap that closes it), else the lowest on it at either. */
        const auto on = [&](const std::pair<int, int> &k) { return k.second == int(c); };
        int take = -1;
        for (const auto &k : at[size_t(a)]) {
          if (on(k) && std::find(at[size_t(b)].begin(), at[size_t(b)].end(), k) != at[size_t(b)].end() &&
              (take < 0 || k.first < take))
          {
            take = k.first;
          }
        }
        if (take < 0) {
          for (const int p : {a, b}) {
            for (const auto &k : at[size_t(p)]) {
              if (on(k)) {
                take = take < 0 ? k.first : std::min(take, k.first);
              }
            }
          }
        }
        if (take < 0) {
          continue;
        }
        drawing.shapes[size_t(take)].edges.push_back({int(c), seg});
        drawn[first[c] + size_t(seg)] = 1;
        touch(a, take, int(c));
        touch(b, take, int(c));
        added++;
        changed = true;
      }
    }
  }
  return added;
}

int drawing_fill_closed_lines(VectorDrawing &drawing, const std::vector<bool> &closed)
{
  int filled = 0;
  for (Shape &shape : drawing.shapes) {
    if (shape.has_fill) {
      continue;
    }
    for (int c = 0; c < int(std::min(closed.size(), drawing.curves.size())); c++) {
      if (!closed[size_t(c)] || !drawing.curves[size_t(c)].closed) {
        continue;
      }
      bool all = true;
      for (int seg = 0; seg < drawing.curves[size_t(c)].segment_count() && all; seg++) {
        all = std::find(shape.edges.begin(), shape.edges.end(), ShapeEdge{c, seg}) != shape.edges.end();
      }
      if (all) {
        shape.has_fill = true;
        shape.style.fill = shape.style.line;
        shape.fill_color_keys = shape.line_color_keys;
        filled++;
        break;
      }
    }
  }
  return filled;
}

uint64_t drawing_active_point_shape(const VectorDrawing &drawing, uint64_t active_shape)
{
  const int p = drawing_active_point(drawing);
  if (p < 0) {
    return 0;
  }
  const auto on = [&](const Shape &shape) {
    for (const ShapeEdge &e : shape.edges) {
      if (e.curve < 0 || e.curve >= int(drawing.curves.size())) {
        continue;
      }
      int a, b;
      curve_segment_points(drawing.curves[size_t(e.curve)], e.segment, &a, &b);
      if (a == p || b == p) {
        return true;
      }
    }
    return false;
  };
  const int active = active_shape ? drawing_shape_index(drawing, active_shape) : -1;
  if (active >= 0 && on(drawing.shapes[size_t(active)])) {
    return active_shape;
  }
  for (int s = int(drawing.shapes.size()) - 1; s >= 0; s--) {
    if (on(drawing.shapes[size_t(s)])) {
      return drawing.shapes[size_t(s)].id;
    }
  }
  return 0;
}

int drawing_separate_fills(VectorDrawing &drawing, bool bent)
{
  int made = 0;
  std::vector<SubShapeShared> shared;
  for (int s = int(drawing.shapes.size()) - 1; s >= 0; s--) {
    /* (Two that each cut their parent down to themselves would leave nothing of it.) */
    if (!shape_all_selected(drawing, drawing.shapes[s]) ||
        (drawing.shapes[s].parent != 0 && drawing.shapes[s].op == ShapeOp::Intersect))
    {
      continue;
    }
    std::vector<Shape> runs = shape_runs(drawing, drawing.shapes[s]);
    if (runs.size() < 2) {
      continue;
    }
    drawing_ensure_ids(drawing);
    const PartsSubShapes subs = parts_sub_shapes(drawing, drawing.shapes[s], runs, true, bent);
    std::vector<uint64_t> ids(runs.size(), drawing.shapes[s].id);
    for (size_t k = runs.size() - 1; k > 0; k--) {
      /* (Held to a run before it by a sub shape added over both.) */
      if (const size_t g = size_t(subs.group[k]); g != k) {
        runs[g].edges.insert(runs[g].edges.end(), runs[k].edges.begin(), runs[k].edges.end());
        runs[k].edges.clear();
      }
    }
    const std::string name = drawing.shapes[s].name;
    const uint64_t whole = drawing.shapes[s].id;
    drawing.shapes[s] = std::move(runs.front());
    drawing.shapes[s].id = whole;
    int at = s;
    for (size_t k = 1; k < runs.size(); k++) {
      Shape &piece = runs[k];
      if (piece.edges.empty()) {
        continue;
      }
      piece.id = ids[k] = drawing.next_id++;
      drawing.joined.made.push_back({.from = whole, .into = piece.id, .split = true});
      piece.name = name + " " + std::to_string(k + 1);
      drawing.shapes.insert(drawing.shapes.begin() + ++at, std::move(piece));
      made++;
    }
    sub_shapes_shared_add(shared, subs, ids);
  }
  sub_shapes_share(drawing, shared);
  return made;
}

bool drawing_arrange_shapes(VectorDrawing &drawing, ShapeArrange arrange)
{
  std::vector<bool> selected = drawing_selected_shapes(drawing);
  const int n = int(drawing.shapes.size());
  std::vector<int> order(n);
  for (int s = 0; s < n; s++) {
    order[s] = s;
  }
  switch (arrange) {
    case ShapeArrange::Forward:
      /* From the top down, so a block of selected shapes moves up together. */
      for (int s = n - 2; s >= 0; s--) {
        if (selected[order[s]] && !selected[order[s + 1]]) {
          std::swap(order[s], order[s + 1]);
        }
      }
      break;
    case ShapeArrange::Backward:
      for (int s = 1; s < n; s++) {
        if (selected[order[s]] && !selected[order[s - 1]]) {
          std::swap(order[s], order[s - 1]);
        }
      }
      break;
    case ShapeArrange::ToFront:
      std::stable_partition(order.begin(), order.end(), [&](int s) { return !selected[s]; });
      break;
    case ShapeArrange::ToBack:
      std::stable_partition(order.begin(), order.end(), [&](int s) { return selected[s]; });
      break;
  }
  bool changed = false;
  for (int s = 0; s < n; s++) {
    changed = changed || order[s] != s;
  }
  if (!changed) {
    return false;
  }
  std::vector<Shape> shapes;
  shapes.reserve(n);
  for (const int s : order) {
    shapes.push_back(std::move(drawing.shapes[s]));
  }
  drawing.shapes = std::move(shapes);
  return true;
}

float drawing_selected_mean_radius(const VectorDrawing &drawing)
{
  float sum = 0.0f;
  int count = 0;
  for (const MeshPoint &p : drawing.points) {
    if (p.selected) {
      sum += p.radius;
      count++;
    }
  }
  return count ? sum / float(count) : -1.0f;
}

float drawing_selected_mean_opacity(const VectorDrawing &drawing)
{
  float sum = 0.0f;
  int count = 0;
  for (const MeshPoint &p : drawing.points) {
    if (p.selected) {
      sum += p.opacity;
      count++;
    }
  }
  return count ? sum / float(count) : -1.0f;
}

void drawing_set_selected_mean_opacity(VectorDrawing &drawing, float mean)
{
  const float current = drawing_selected_mean_opacity(drawing);
  if (current < 0.0f || std::isnan(mean)) {
    return;
  }
  const float delta = std::clamp(mean, 0.0f, 1.0f) - current;
  for (MeshPoint &p : drawing.points) {
    if (p.selected) {
      p.opacity = std::clamp(p.opacity + delta, 0.0f, 1.0f);
    }
  }
}

void drawing_set_selected_mean_radius(VectorDrawing &drawing, float mean)
{
  const float current = drawing_selected_mean_radius(drawing);
  if (current < 0.0f || std::isnan(mean)) {
    return;
  }
  const float delta = std::clamp(mean, 0.0f, POINT_RADIUS_MAX) - current;
  for (MeshPoint &p : drawing.points) {
    if (p.selected) {
      p.radius = std::clamp(p.radius + delta, 0.0f, POINT_RADIUS_MAX);
    }
  }
}

/* ---------------------------------------------------------------------------------
 * Shape tool primitives
 */

const char *primitive_name(PrimitiveKind kind)
{
  switch (kind) {
    case PrimitiveKind::Box:
      return "Box";
    case PrimitiveKind::Circle:
      return "Circle";
    case PrimitiveKind::Grid:
      return "Grid";
  }
  return "Shape";
}

const char *primitive_identifier(PrimitiveKind kind)
{
  switch (kind) {
    case PrimitiveKind::Box:
      return "BOX";
    case PrimitiveKind::Circle:
      return "CIRCLE";
    case PrimitiveKind::Grid:
      return "GRID";
  }
  return "BOX";
}

bool primitive_from_identifier(const std::string &identifier, PrimitiveKind *r_kind)
{
  for (const PrimitiveKind kind : PRIMITIVE_KINDS) {
    if (identifier == primitive_identifier(kind)) {
      *r_kind = kind;
      return true;
    }
  }
  return false;
}

VectorDrawing primitive_drawing(PrimitiveKind kind, const std::vector<float2> &points, const Style &style,
                                bool fill, int columns, int rows)
{
  VectorDrawing drawing;
  if (kind == PrimitiveKind::Grid) {
    return points.size() < 2 ? drawing : grid_drawing(points.front(), points.back(), columns, rows, style);
  }
  constexpr float EPS = 1e-5f;
  /* Circle curvature: four smooth points make a circle when each handle is 0.5523 of
   * the radius (the usual Bezier circle), handles measured from the neighbour. */
  constexpr float BEZIER_CIRCLE = 0.5523f;

  std::vector<float2> pos;
  std::vector<float> curvature;
  bool is_closed = false;
  const float2 a = points.empty() ? float2() : points.front();
  const float2 b = points.empty() ? float2() : points.back();

  switch (kind) {
    case PrimitiveKind::Box: {
      if (points.size() < 2 || std::abs(b.x - a.x) < EPS || std::abs(b.y - a.y) < EPS) {
        return drawing;
      }
      pos = {a, {b.x, a.y}, b, {a.x, b.y}};
      curvature.assign(4, CURVATURE_PEAKED);
      is_closed = true;
      break;
    }
    case PrimitiveKind::Grid:
      break;
    case PrimitiveKind::Circle: {
      const float rx = std::abs(b.x - a.x) * 0.5f, ry = std::abs(b.y - a.y) * 0.5f;
      if (points.size() < 2 || rx < EPS || ry < EPS) {
        return drawing;
      }
      const float2 c = (a + b) * 0.5f;
      const float neighbour = std::sqrt(rx * rx + ry * ry);
      pos = {{c.x + rx, c.y}, {c.x, c.y + ry}, {c.x - rx, c.y}, {c.x, c.y - ry}};
      const float on_x = BEZIER_CIRCLE * ry / neighbour, on_y = BEZIER_CIRCLE * rx / neighbour;
      curvature = {on_x, on_y, on_x, on_y};
      is_closed = true;
      break;
    }
  }

  Curve curve;
  curve.closed = is_closed;
  for (size_t k = 0; k < pos.size(); k++) {
    drawing.points.push_back({pos[k]});
    CurvePoint cp;
    cp.point = int(k);
    /* Box corners have curvature 0: their handles point straight along the sides. */
    cp.curvature = curvature[k];
    curve.points.push_back(cp);
  }
  drawing.curves.push_back(std::move(curve));

  Shape shape;
  shape.name = primitive_name(kind);
  shape.style = style;
  shape.has_outline = true;
  shape.has_fill = fill && is_closed;
  for (int seg = 0; seg < drawing.curves[0].segment_count(); seg++) {
    shape.edges.push_back({0, seg});
  }
  drawing.shapes.push_back(std::move(shape));
  return drawing;
}

void drawing_append_selected(VectorDrawing &dst, const VectorDrawing &src)
{
  for (MeshPoint &p : dst.points) {
    p.selected = false;
  }
  const int point_offset = int(dst.points.size());
  const int curve_offset = int(dst.curves.size());
  for (MeshPoint p : src.points) {
    p.selected = true;
    /* A new id here (a grid's nodes are named by their ids in `src`, found again below). */
    p.id = 0;
    dst.points.push_back(p);
  }
  drawing_ensure_ids(dst);
  for (DrawingGrid grid : src.grids) {
    for (uint64_t &node : grid.nodes) {
      const int k = drawing_point_index(src, node);
      node = k >= 0 ? dst.points[size_t(point_offset + k)].id : 0;
    }
    dst.grids.push_back(std::move(grid));
  }
  for (Curve curve : src.curves) {
    for (CurvePoint &cp : curve.points) {
      cp.point += point_offset;
    }
    dst.curves.push_back(std::move(curve));
  }
  const size_t shape_offset = dst.shapes.size();
  std::vector<uint64_t> copied_from;
  for (Shape shape : src.shapes) {
    for (ShapeEdge &edge : shape.edges) {
      edge.curve += curve_offset;
    }
    shape.name += " " + std::to_string(dst.shapes.size() + 1);
    copied_from.push_back(shape.id);
    dst.shapes.push_back(std::move(shape));
  }
  drawing_shapes_copied(dst, shape_offset, copied_from, false);
}

bool drawing_edge_selected(const VectorDrawing &drawing, const Curve &curve, int s)
{
  if (s < 0 || s >= curve.segment_count()) {
    return false;
  }
  int a, b;
  curve_segment_points(curve, s, &a, &b);
  return drawing.points[size_t(a)].selected && drawing.points[size_t(b)].selected &&
         !curve.points[size_t(s)].edge_deselected;
}

std::vector<ShapeEdge> drawing_selected_edges(const VectorDrawing &drawing)
{
  std::vector<ShapeEdge> edges;
  for (int c = 0; c < int(drawing.curves.size()); c++) {
    for (int s = 0; s < drawing.curves[c].segment_count(); s++) {
      if (drawing_edge_selected(drawing, drawing.curves[c], s)) {
        edges.push_back({c, s});
      }
    }
  }
  return edges;
}

void drawing_edges_select(VectorDrawing &drawing, const std::vector<ShapeEdge> &edges)
{
  std::vector<std::vector<char>> on(drawing.curves.size());
  for (size_t c = 0; c < drawing.curves.size(); c++) {
    on[c].assign(drawing.curves[c].points.size(), 0);
  }
  for (MeshPoint &p : drawing.points) {
    p.selected = false;
  }
  for (const ShapeEdge &e : edges) {
    if (e.curve < 0 || e.curve >= int(drawing.curves.size()) || e.segment < 0 ||
        e.segment >= drawing.curves[size_t(e.curve)].segment_count())
    {
      continue;
    }
    on[size_t(e.curve)][size_t(e.segment)] = 1;
    int a, b;
    curve_segment_points(drawing.curves[size_t(e.curve)], e.segment, &a, &b);
    drawing.points[size_t(a)].selected = drawing.points[size_t(b)].selected = true;
  }
  for (size_t c = 0; c < drawing.curves.size(); c++) {
    Curve &curve = drawing.curves[c];
    for (int s = 0; s < int(curve.points.size()); s++) {
      bool both = false;
      if (s < curve.segment_count()) {
        int a, b;
        curve_segment_points(curve, s, &a, &b);
        both = drawing.points[size_t(a)].selected && drawing.points[size_t(b)].selected;
      }
      curve.points[size_t(s)].edge_deselected = both && !on[c][size_t(s)];
    }
  }
}

int drawing_edge_deselected_mend(VectorDrawing &drawing, bool all)
{
  int cleared = 0;
  for (Curve &curve : drawing.curves) {
    for (int s = 0; s < int(curve.points.size()); s++) {
      CurvePoint &cp = curve.points[size_t(s)];
      if (!cp.edge_deselected) {
        continue;
      }
      bool both = false;
      if (!all && s < curve.segment_count()) {
        int a, b;
        curve_segment_points(curve, s, &a, &b);
        both = drawing.points[size_t(a)].selected && drawing.points[size_t(b)].selected;
      }
      if (!both) {
        cp.edge_deselected = false;
        cleared++;
      }
    }
  }
  return cleared;
}

void drawing_set_edges_hidden(VectorDrawing &drawing, const std::vector<ShapeEdge> &edges, bool hidden)
{
  for (const ShapeEdge &e : edges) {
    drawing.curves[e.curve].points[e.segment].edge_hidden = hidden;
  }
}

std::vector<int> drawing_selected_points(const VectorDrawing &drawing)
{
  std::vector<int> points;
  for (int i = 0; i < int(drawing.points.size()); i++) {
    if (drawing.points[i].selected) {
      points.push_back(i);
    }
  }
  return points;
}

std::vector<int> shape_points(const VectorDrawing &drawing, const Shape &shape)
{
  std::vector<int> points;
  for (const ShapeEdge &e : shape.edges) {
    if (e.curve < 0 || e.curve >= int(drawing.curves.size())) {
      continue;
    }
    int a, b;
    curve_segment_points(drawing.curves[e.curve], e.segment, &a, &b);
    for (const int p : {a, b}) {
      if (std::find(points.begin(), points.end(), p) == points.end()) {
        points.push_back(p);
      }
    }
  }
  return points;
}

bool drawing_points_mean(const VectorDrawing &drawing, const std::vector<int> &points, float2 *r_mean)
{
  if (points.empty()) {
    return false;
  }
  float2 sum;
  for (const int p : points) {
    sum += drawing.points[p].pos;
  }
  *r_mean = sum / float(points.size());
  return true;
}

void drawing_points_move(VectorDrawing &drawing, const std::vector<int> &points, float2 delta)
{
  for (const int p : points) {
    drawing.points[p].pos += delta;
  }
}

void drawing_deselect_handles(VectorDrawing &drawing)
{
  for (Curve &curve : drawing.curves) {
    for (CurvePoint &cp : curve.points) {
      cp.select_in = cp.select_out = false;
    }
  }
}

bool curve_point_selected(const VectorDrawing &drawing, const CurvePoint &cp)
{
  return drawing.points[cp.point].selected || cp.select_in || cp.select_out;
}

/* Aligned already with its handles in line (to float error, as turning both halfway leaves them): nothing to turn,
 * so nothing to key. */
static bool handles_in_line(const CurvePoint &cp)
{
  if (!cp.aligned) {
    return false;
  }
  const float li = length(cp.handle_in), lo = length(cp.handle_out);
  return li <= 1e-9f || lo <= 1e-9f || length(cp.handle_in / li + cp.handle_out / lo) < 1e-4f;
}

int drawing_align_selected_handles(VectorDrawing &drawing, bool align,
                                   std::vector<std::tuple<int, int, AlignFollow>> *r_aligned)
{
  int changed = 0;
  for (int c = 0; c < int(drawing.curves.size()); c++) {
    Curve &curve = drawing.curves[size_t(c)];
    for (int i = 0; i < int(curve.points.size()); i++) {
      CurvePoint &cp = curve.points[i];
      if (!curve_point_selected(drawing, cp)) {
        continue;
      }
      if (align) {
        /* One handle picked: that one turns into line (the handle you pick is the one you are aligning). The point
         * picked (or both handles): both turn, halfway each. */
        const bool point = drawing.points[cp.point].selected || (cp.select_in && cp.select_out);
        if (handles_in_line(cp)) {
          /* Its keys are still made to agree with the line (curve_point_align_keys). */
          if (r_aligned) {
            r_aligned->emplace_back(c, i, point ? AlignFollow::Both : cp.select_out ? AlignFollow::Out : AlignFollow::In);
          }
          continue;
        }
        if (point) {
          curve_point_align_both(drawing, curve, i);
        }
        else {
          curve_point_align(drawing, curve, i, cp.select_out);
        }
        if (r_aligned) {
          /* curve_point_align turns the out handle when the out is picked (or the in has no length to follow). */
          r_aligned->emplace_back(c, i, point ? AlignFollow::Both : cp.select_out ? AlignFollow::Out : AlignFollow::In);
        }
        changed++;
      }
      else if (cp.aligned) {
        own_handles(drawing, curve, i);
        curve.points[i].aligned = false;
        changed++;
      }
    }
  }
  return changed;
}

int drawing_selected_alignment(const VectorDrawing &drawing)
{
  int found = -1;
  for (const Curve &curve : drawing.curves) {
    for (const CurvePoint &cp : curve.points) {
      if (!curve_point_selected(drawing, cp)) {
        continue;
      }
      const int a = cp.aligned ? 1 : 0;
      if (found == -1) {
        found = a;
      }
      else if (found != a) {
        return -2;
      }
    }
  }
  return found;
}

int drawing_set_selected_handles_shape(VectorDrawing &drawing, bool peak)
{
  int changed = 0;
  for (Curve &curve : drawing.curves) {
    std::vector<std::pair<float2, float2>> handles(curve.points.size());
    for (int i = 0; i < int(curve.points.size()); i++) {
      const float2 here = drawing.points[curve.points[i].point].pos;
      handles[i] = {computed_handle(drawing, curve, i, true, peak ? 1 : 2) - here,
                    computed_handle(drawing, curve, i, false, peak ? 1 : 2) - here};
    }
    for (int i = 0; i < int(curve.points.size()); i++) {
      CurvePoint &cp = curve.points[i];
      if (!drawing.points[cp.point].selected) {
        continue;
      }
      own_handles(drawing, curve, i);
      cp.handle_in = handles[i].first;
      cp.handle_out = handles[i].second;
      cp.aligned = !peak;
      cp.curvature = peak ? CURVATURE_PEAKED : std::max(cp.curvature, CURVATURE_SMOOTH);
      changed++;
    }
  }
  return changed;
}

void drawing_repair_stale_handle_keys(VectorDrawing &drawing)
{
  for (Curve &curve : drawing.curves) {
    for (int i = 0; i < int(curve.points.size()); i++) {
      CurvePoint &cp = curve.points[i];
      if (!cp.handles_set) {
        continue;
      }
      Key<float2> *in = cp.handle_in_keys.key_at(0);
      Key<float2> *out = cp.handle_out_keys.key_at(0);
      if (!in || !out || in->posed || out->posed || !(in->value == float2()) || !(out->value == float2())) {
        continue;
      }
      /* Both handles zero on frame 0: the stale values the bug keyed. Use the handles the point
       * had in the setup pose, worked out from its neighbours. */
      CurvePoint saved = cp;
      cp.handles_set = false;
      cp.handle_in_keys = {};
      cp.handle_out_keys = {};
      float2 setup_in, setup_out;
      setup_handles(setup_points(drawing), curve, i, &setup_in, &setup_out);
      cp = saved;
      cp.handle_in_keys.key_at(0)->value = setup_in;
      cp.handle_out_keys.key_at(0)->value = setup_out;
    }
  }
}

static int delete_edges_keep_points(VectorDrawing &drawing, const std::vector<ShapeEdge> &edges)
{
  const auto doomed = [&](int c, int seg) {
    return std::find(edges.begin(), edges.end(), ShapeEdge{c, seg}) != edges.end();
  };
  /* Where each old segment is now: (new curve, new segment), or curve -1 when deleted. */
  std::vector<std::vector<ShapeEdge>> moved(drawing.curves.size());
  std::vector<Curve> curves;
  int deleted = 0;
  for (int c = 0; c < int(drawing.curves.size()); c++) {
    const Curve &curve = drawing.curves[c];
    const int segs = curve.segment_count();
    moved[c].assign(std::max(segs, 0), ShapeEdge{-1, -1});
    int first_doomed = -1;
    for (int s = 0; s < segs && first_doomed < 0; s++) {
      first_doomed = doomed(c, s) ? s : -1;
    }
    if (first_doomed < 0) {
      for (int s = 0; s < segs; s++) {
        moved[c][s] = {int(curves.size()), s};
      }
      curves.push_back(curve);
      continue;
    }
    /* Walk the segments, starting just after a deleted one on a closed curve, and cut a new open
     * curve at every deleted segment. */
    const int n = int(curve.points.size());
    const int start = curve.closed ? first_doomed + 1 : 0;
    Curve run;
    const auto flush = [&] {
      if (run.points.size() >= 2) {
        run.closed = false;
        run.points.back().edge_hidden = false;
        curves.push_back(run);
      }
      run = Curve();
    };
    for (int k = 0; k < segs; k++) {
      const int s = (start + k) % std::max(segs, 1);
      if (doomed(c, s)) {
        deleted++;
        flush();
        continue;
      }
      if (run.points.empty()) {
        run.points.push_back(curve.points[s]);
      }
      moved[c][s] = {int(curves.size()), int(run.points.size()) - 1};
      run.points.push_back(curve.points[(s + 1) % n]);
    }
    flush();
  }
  /* Shapes: their surviving segments, renumbered; a shape is kept if anything is left. */
  std::vector<Shape> shapes;
  for (Shape shape : drawing.shapes) {
    std::vector<ShapeEdge> kept;
    bool lost = false;
    for (const ShapeEdge &e : shape.edges) {
      const bool known = e.curve >= 0 && e.curve < int(moved.size()) && e.segment >= 0 &&
                         e.segment < int(moved[e.curve].size());
      if (known && moved[e.curve][e.segment].curve >= 0) {
        kept.push_back(moved[e.curve][e.segment]);
      }
      else {
        lost = true;
      }
    }
    if (kept.empty()) {
      continue;
    }
    shape.edges = kept;
    shapes.push_back(std::move(shape));
    if (lost) {
      /* A gap in its outline: it can't fill unless what is left still closes. */
      VectorDrawing probe;
      probe.points = drawing.points;
      probe.curves = curves;
      std::vector<float2> outline;
      bool closed = false;
      shape_outline(probe, shapes.back(), 1, outline, nullptr, &closed);
      if (!closed) {
        shapes.back().has_fill = false;
        /* A fill with no line (the Fill Bucket's) has nothing left to draw: it goes. */
        if (!shapes.back().has_outline) {
          shapes.pop_back();
        }
      }
    }
  }
  drawing.curves = std::move(curves);
  drawing.shapes = std::move(shapes);
  return deleted;
}

int drawing_delete_edges(VectorDrawing &drawing, const std::vector<ShapeEdge> &edges)
{
  /* The deleted edges' points: those left on no curve go too, so deleting edges
   * leaves no loose points behind. A point loose before stays. */
  std::vector<bool> ends(drawing.points.size(), false);
  for (const ShapeEdge &e : edges) {
    if (e.curve >= 0 && e.curve < int(drawing.curves.size()) && e.segment >= 0 &&
        e.segment < drawing.curves[size_t(e.curve)].segment_count())
    {
      int a, b;
      curve_segment_points(drawing.curves[size_t(e.curve)], e.segment, &a, &b);
      ends[size_t(a)] = ends[size_t(b)] = true;
    }
  }
  const int deleted = delete_edges_keep_points(drawing, edges);
  if (deleted > 0) {
    std::vector<bool> loose = ends;
    for (const Curve &curve : drawing.curves) {
      for (const CurvePoint &cp : curve.points) {
        loose[size_t(cp.point)] = false;
      }
    }
    if (std::find(loose.begin(), loose.end(), true) != loose.end()) {
      drawing_remove_points(drawing, loose);
    }
  }
  return deleted;
}

/* Whether the `pre` handle of `cp` holds anything: an offset, a setup, a change, a key or action key, a pick. */
static bool handle_holds_any(const CurvePoint &cp, bool pre)
{
  const Channel<float2> &ch = pre ? cp.handle_in_keys : cp.handle_out_keys;
  const float2 zero{};
  if (!((pre ? cp.handle_in : cp.handle_out) == zero) || !((pre ? cp.setup_in : cp.setup_out) == zero) ||
      !((pre ? cp.change_in : cp.change_out) == zero) || (pre ? cp.select_in : cp.select_out) || !(ch.last == zero))
  {
    return true;
  }
  const auto any = [&](const std::vector<Key<float2>> &keys) {
    return std::any_of(keys.begin(), keys.end(), [&](const Key<float2> &k) { return !(k.value == zero); });
  };
  if (any(ch.keys)) {
    return true;
  }
  for (const auto &[name, keys] : ch.actions) {
    if (any(keys)) {
      return true;
    }
  }
  for (const auto &[name, key] : ch.action_setup) {
    if (!(key.value == zero)) {
      return true;
    }
  }
  return false;
}

static void handle_clear(CurvePoint &cp, bool pre)
{
  Channel<float2> &ch = pre ? cp.handle_in_keys : cp.handle_out_keys;
  (pre ? cp.handle_in : cp.handle_out) = {};
  (pre ? cp.setup_in : cp.setup_out) = {};
  (pre ? cp.change_in : cp.change_out) = {};
  (pre ? cp.wire_fit_in : cp.wire_fit_out) = {};
  (pre ? cp.select_in : cp.select_out) = false;
  /* Its keys stay (the frames other channels are keyed on), holding no change. */
  for (Key<float2> &k : ch.keys) {
    k.value = {};
  }
  for (auto &[name, keys] : ch.actions.writable()) {
    for (Key<float2> &k : keys) {
      k.value = {};
    }
  }
  for (auto &[name, key] : ch.action_setup.writable()) {
    key.value = {};
  }
  ch.last = {};
  ch.from_action_bones = {};
  ch.fix_between = {};
}

int drawing_open_end_handles_clear(VectorDrawing &drawing)
{
  int cleared = 0;
  for (Curve &curve : drawing.curves) {
    if (curve.closed || curve.points.empty()) {
      continue;
    }
    for (const bool pre : {true, false}) {
      CurvePoint &cp = pre ? curve.points.front() : curve.points.back();
      if (handle_holds_any(cp, pre)) {
        handle_clear(cp, pre);
        cleared++;
      }
    }
  }
  return cleared;
}

static float2 reflect2(float2 v, bool x, bool y)
{
  return {x ? -v.x : v.x, y ? -v.y : v.y};
}

float2 point_setup_pos(const MeshPoint &point)
{
  /* Not seen by the keys yet (just drawn): where it is, is its setup. */
  return point.pos_keys.has_last || point.pos_keys.animated() ? point.setup_pos : point.pos;
}

float2 handle_setup(const CurvePoint &cp, bool in)
{
  const Channel<float2> &ch = in ? cp.handle_in_keys : cp.handle_out_keys;
  return ch.has_last || ch.animated() ? (in ? cp.setup_in : cp.setup_out) : (in ? cp.handle_in : cp.handle_out);
}

static float wrap_turn(float a)
{
  return a - 2.0f * PI * std::floor((a + PI) / (2.0f * PI));
}

/* The angle a handle's turn is measured from: its setup's, or with no length, pointing back for an in handle. */
static float handle_setup_angle(const float2 setup, const float setup_length, const bool in)
{
  return setup_length > 1e-9f ? std::atan2(setup.y, setup.x) : in ? PI : 0.0f;
}

float2 handle_change(float2 setup, float2 handle, float near_turn, bool in)
{
  const float setup_length = length(setup), handle_length = length(handle);
  const float setup_angle = handle_setup_angle(setup, setup_length, in);
  const float handle_angle = handle_length > 1e-9f ? std::atan2(handle.y, handle.x) : setup_angle + near_turn;
  return {near_turn + wrap_turn(handle_angle - setup_angle - near_turn), handle_length - setup_length};
}

float2 handle_from_change(float2 setup, float2 change, bool in)
{
  if (change == float2()) {
    return setup;
  }
  const float setup_length = length(setup);
  const float angle = handle_setup_angle(setup, setup_length, in) + change.x;
  const float l = std::max(0.0f, setup_length + change.y);
  return {std::cos(angle) * l, std::sin(angle) * l};
}

void place_keys_carry(Channel<float2> &ch, const Transform2D &by)
{
  const auto each = [&](std::vector<Key<float2>> &keys) {
    for (Key<float2> &k : keys) {
      for (float2 *v : {&k.value, &k.rest, &k.path_in, &k.path_out}) {
        *v = by.apply_vector(*v);
      }
      for (float2 &c : k.path_controls) {
        c = by.apply_vector(c);
      }
      for (PathControlHandles &h : k.path_control_handles) {
        h.in = by.apply_vector(h.in);
        h.out = by.apply_vector(h.out);
      }
    }
  };
  each(ch.keys);
  for (auto &[name, keys] : ch.actions.writable()) {
    each(keys);
  }
  for (auto &[name, k] : ch.action_setup.writable()) {
    k.path_in = by.apply_vector(k.path_in);
    k.path_out = by.apply_vector(k.path_out);
  }
  ch.last = by.apply_vector(ch.last);
  ch.from_action_bones = by.apply_vector(ch.from_action_bones);
  ch.fix_between = by.apply_vector(ch.fix_between);
}

void handle_keys_carry(CurvePoint &cp, bool in, const Transform2D &by)
{
  Channel<float2> &ch = in ? cp.handle_in_keys : cp.handle_out_keys;
  float2 &stored = in ? cp.setup_in : cp.setup_out;
  float2 &change = in ? cp.change_in : cp.change_out;
  const float2 from = handle_setup(cp, in), to = by.apply(from);
  const float way = by.a * by.d - by.b * by.c < 0.0f ? -1.0f : 1.0f;
  const auto turned = [&](float2 c) {
    return c == float2() ? c : handle_change(to, by.apply(handle_from_change(from, c, in)), way * c.x, in);
  };
  const auto each = [&](std::vector<Key<float2>> &keys) {
    for (Key<float2> &k : keys) {
      k.value = turned(k.value);
      k.rest = turned(k.rest);
    }
  };
  each(ch.keys);
  for (auto &[name, keys] : ch.actions.writable()) {
    each(keys);
  }
  ch.last = turned(ch.last);
  const float2 less = turned(change - ch.from_action_bones);
  const float2 keyed = turned(change - ch.from_action_bones - ch.fix_between);
  change = turned(change);
  ch.from_action_bones = change - less;
  ch.fix_between = less - keyed;
  stored = by.apply(stored);
}

void drawing_changes_from_values(VectorDrawing &drawing)
{
  for (MeshPoint &p : drawing.points) {
    if (!p.pos_keys.has_last && !p.pos_keys.animated()) {
      p.setup_pos = p.pos;
      p.transform = {};
    }
    else if (p.pos != p.setup_pos + p.transform) {
      p.transform = p.pos - p.setup_pos;
    }
  }
  for (Curve &curve : drawing.curves) {
    for (CurvePoint &cp : curve.points) {
      for (const bool in : {true, false}) {
        const Channel<float2> &ch = in ? cp.handle_in_keys : cp.handle_out_keys;
        float2 &change = in ? cp.change_in : cp.change_out;
        const float2 handle = in ? cp.handle_in : cp.handle_out;
        float2 &setup = in ? cp.setup_in : cp.setup_out;
        if (!ch.has_last && !ch.animated()) {
          setup = handle;
          change = {};
        }
        else if (handle != handle_from_change(setup, change, in)) {
          change = handle_change(setup, handle, change.x, in);
        }
      }
    }
  }
}

void drawing_values_from_changes(VectorDrawing &drawing)
{
  for (MeshPoint &p : drawing.points) {
    p.pos = p.setup_pos + p.transform;
  }
  for (Curve &curve : drawing.curves) {
    for (CurvePoint &cp : curve.points) {
      cp.handle_in = handle_from_change(cp.setup_in, cp.change_in, true);
      cp.handle_out = handle_from_change(cp.setup_out, cp.change_out, false);
    }
  }
}

void drawing_take_setup(VectorDrawing &drawing)
{
  for (MeshPoint &p : drawing.points) {
    p.setup_pos = p.pos - p.pos_keys.from_action_bones;
    p.transform = p.pos - p.setup_pos;
  }
  for (Curve &curve : drawing.curves) {
    for (CurvePoint &cp : curve.points) {
      cp.setup_in = cp.handle_in;
      cp.setup_out = cp.handle_out;
      cp.change_in = cp.change_out = {};
    }
  }
}

int drawing_clear_selected_pose(VectorDrawing &drawing, bool positions, bool handles)
{
  /* Back to the setup pose plus what action bone actions add now (their part of the channel), so a cleared
   * point lands where the action bones put it rather than keying a change that cancels them. */
  int changed = 0;
  for (MeshPoint &p : drawing.points) {
    const float2 rest = point_setup_pos(p) + p.pos_keys.from_action_bones;
    if (positions && p.selected && p.pos != rest) {
      p.pos = rest;
      changed++;
    }
  }
  for (Curve &curve : drawing.curves) {
    for (CurvePoint &cp : curve.points) {
      if (!handles) {
        break;
      }
      const bool point = drawing.points[cp.point].selected;
      for (const bool in : {true, false}) {
        float2 &handle = in ? cp.handle_in : cp.handle_out;
        /* A handle's action bone part is a change of its Angle and Length. */
        const float2 rest = handle_from_change(handle_setup(cp, in), (in ? cp.handle_in_keys : cp.handle_out_keys).from_action_bones, in);
        if (cp.handles_set && (point || (in ? cp.select_in : cp.select_out)) && handle != rest) {
          handle = rest;
          changed++;
        }
      }
    }
  }
  return changed;
}

/* A point's channel on another timeline (an action's, or the main one while an action is open): its keys there, from its
 * setup, which an action's own leave out. */
template<typename T> static Channel<T> on_timeline(const Channel<T> &ch, const std::string &name, const T &setup)
{
  Channel<T> there;
  there.last = setup;
  if (const auto it = ch.actions.find(name); it != ch.actions.end()) {
    there.keys = it->second;
    if (!there.keys.empty() && there.keys.front().frame != 0) {
      there.keys.insert(there.keys.begin(), {0, setup});
    }
  }
  return there;
}

/* (An action keeps no key of its own on frame 0 but a pose.) */
template<typename T> static void put_away(Channel<T> &ch, const std::string &name, std::vector<Key<T>> keys)
{
  if (!name.empty()) {
    std::erase_if(keys, [](const Key<T> &k) { return k.frame == 0 && !k.posed; });
  }
  if (!keys.empty()) {
    ch.actions[name] = std::move(keys);
  }
}

/* Not seen by the keys yet: put in since they were last recorded. */
static bool point_is_new(const MeshPoint &p)
{
  return !p.pos_keys.has_last && !p.pos_keys.animated();
}

/* Gives new point `p` the motion of the `sides` of `drawing`'s points, blended by their shares, on the open timeline and on every
 * action's; it stays where it is on `frame`. False, and nothing changed: none of them moves. */
static bool point_motion_take(MeshPoint &p, const VectorDrawing &drawing, const std::vector<MotionShare> &sides, int frame)
{
  const std::vector<MeshPoint> &points = drawing.points;
  std::set<std::string> names;
  bool moves = false;
  for (const MotionShare &side : sides) {
    const Channel<float2> &ch = points[size_t(side.point)].pos_keys;
    moves = moves || ch.animated();
    for (const auto &[name, keys] : ch.actions) {
      names.insert(name);
    }
  }
  if (!moves && names.empty()) {
    return false;
  }
  const size_t count = sides.size();
  /* `of(i)`: the i-th side's. */
  const auto blended = [&](const auto &of) {
    float2 sum;
    for (size_t i = 0; i < count; i++) {
      const float2 by = of(i);
      sum += by * sides[i].share + float2(-by.y, by.x) * sides[i].turn;
    }
    return sum;
  };
  const auto channel_of = [&](size_t i) -> const Channel<float2> & { return points[size_t(sides[i].point)].pos_keys; };
  /* Its keys on a timeline where they have `on`: each a channel, held at its `last` with no key. */
  const auto motion_keys = [&](const std::vector<Channel<float2>> &on) {
    const CycleKeysOwnValues own_values;
    const auto change_at = [&](int f) { return blended([&](size_t i) { return on[i].evaluate(f); }); };
    std::set<int> frames{0};
    bool posed = false;
    /* Timed as the one it follows most. */
    const Channel<float2> *lead = nullptr;
    float most = 0.0f;
    for (size_t i = 0; i < count; i++) {
      for (const Key<float2> &k : on[i].keys) {
        frames.insert(k.frame);
      }
      posed = posed || on[i].posed();
      if (on[i].animated() && (!lead || sides[i].share > most)) {
        lead = &on[i];
        most = sides[i].share;
      }
    }
    Channel<float2> made = Channel<float2>::traced_place();
    for (const int f : frames) {
      Key<float2> &key = made.set_key(f, change_at(f));
      if (const Key<float2> *src = lead ? lead->key_at(f) : nullptr) {
        key_settings_apply(key, key_settings(*src));
      }
    }
    if (posed) {
      made.set_key(FRAME_POSE, change_at(FRAME_POSE));
    }
    return made.keys;
  };
  /* What moves it on the frame it was made on: their keys, what action bone actions add, and what a Replace fix being edited
   * takes out. */
  const float2 added = blended([&](size_t i) { return channel_of(i).from_action_bones; });
  const float2 between = blended([&](size_t i) { return channel_of(i).fix_between; });
  float2 now = added + between;
  std::vector<Channel<float2>> on(count);
  if (moves) {
    for (size_t i = 0; i < count; i++) {
      const MeshPoint &m = points[size_t(sides[i].point)];
      on[i] = m.pos_keys;
      if (!m.pos_keys.animated()) {
        /* (One not recorded yet rests where it is.) */
        on[i].last = point_is_new(m) ? float2() : m.pos - m.setup_pos - m.pos_keys.from_action_bones;
      }
    }
    now += blended([&](size_t i) { return on[i].evaluate(frame_from_start(frame)); });
    p.pos_keys.keys = motion_keys(on);
  }
  for (const std::string &name : names) {
    /* (A copied point brings its own.) */
    if (p.pos_keys.actions.contains(name)) {
      continue;
    }
    for (size_t i = 0; i < count; i++) {
      on[i] = on_timeline(channel_of(i), name, float2());
    }
    put_away(p.pos_keys, name, motion_keys(on));
  }
  /* Moved by an edit with no key made of it (Auto Keying off), they are where they are on this frame alone: so is it. */
  const float2 unkeyed = blended([&](size_t i) {
    const Channel<float2> &ch = channel_of(i);
    const float2 by = ch.animated() && ch.has_last ? ch.last - ch.from_action_bones - ch.fix_between - ch.evaluate(frame_from_start(frame)) : float2();
    return length(by) > 1e-5f ? by : float2();
  });
  now += unkeyed;
  p.setup_pos = p.pos - now;
  p.transform = now;
  /* (To the last digit, or it reads as moved, and is keyed.) */
  p.pos = p.setup_pos + now;
  p.pos_keys.from_action_bones = added;
  p.pos_keys.fix_between = between;
  p.pos_keys.last = now;
  if (p.pos_keys.animated()) {
    /* Between keys its own needn't give the place it was added at (points timed differently either side): there it is
     * moved off them, an edit to key. */
    const float2 keyed = p.pos_keys.evaluate(frame_from_start(frame)) + added + between + unkeyed;
    if (distance(keyed, now) > 1e-5f) {
      p.pos_keys.last = keyed;
    }
  }
  p.pos_keys.has_last = true;
  return true;
}

/* Gives `p`, which has none, the bone weights of the `shares` of `points` that have some. */
static void point_weights_take(MeshPoint &p, const std::vector<MeshPoint> &points, const std::vector<MotionShare> &shares)
{
  float share = 0.0f, whole = 0.0f;
  for (const MotionShare &s : shares) {
    if (const std::vector<BoneWeight> &weights = points[size_t(s.point)].weights; !weights.empty()) {
      share += s.share;
      for (const BoneWeight &w : weights) {
        whole += w.weight * s.share;
        const auto it = std::find_if(p.weights.begin(), p.weights.end(), [&](const BoneWeight &b) { return b.bone == w.bone; });
        if (it == p.weights.end()) {
          p.weights.push_back({w.bone, w.weight * s.share});
        }
        else {
          it->weight += w.weight * s.share;
        }
      }
    }
  }
  if (share < 1e-3f) {
    p.weights.clear();
    return;
  }
  /* A share can be under 0 (a place past a dent in the outline); a weight can't, and the rest still add up as theirs do. */
  float kept = 0.0f;
  for (BoneWeight &w : p.weights) {
    w.weight = std::max(w.weight, 0.0f);
    kept += w.weight;
  }
  for (BoneWeight &w : p.weights) {
    w.weight *= kept > 1e-9f ? std::max(whole, 0.0f) / (share * kept) : 0.0f;
  }
}

bool drawing_points_move(const VectorDrawing &drawing)
{
  const auto keyed = [](const auto &ch) { return ch.animated() || !ch.actions.empty(); };
  return std::any_of(drawing.points.begin(), drawing.points.end(),
                     [&](const MeshPoint &p) { return keyed(p.pos_keys) || keyed(p.radius_keys) || !p.weights.empty(); }) ||
         std::any_of(drawing.curves.begin(), drawing.curves.end(), [&](const Curve &curve) {
           return std::any_of(curve.points.begin(), curve.points.end(), [&](const CurvePoint &cp) {
             return keyed(cp.handle_in_keys) || keyed(cp.handle_out_keys) || keyed(cp.curvature_keys);
           });
         });
}

void point_follow_shares(MeshPoint &p, const VectorDrawing &from, const std::vector<MotionShare> &shares, int frame)
{
  if (point_is_new(p)) {
    point_motion_take(p, from, shares, frame);
  }
  if (p.weights.empty()) {
    point_weights_take(p, from.points, shares);
  }
}

void handle_follow_shares(CurvePoint &cp, bool in, const MeshPoint &p, const VectorDrawing &from,
                          const std::vector<MotionShare> &shares, int frame)
{
  const float2 handle = in ? cp.handle_in : cp.handle_out;
  /* Its end moves as the place it is at does: the handle is what lies between the two. */
  MeshPoint end;
  end.pos = p.pos + handle;
  if (length(handle) < 1e-9f || !p.pos_keys.has_last || !point_motion_take(end, from, shares, frame)) {
    return;
  }
  const float2 setup = end.setup_pos - p.setup_pos;
  bool turns = false;
  /* Its keys on a timeline, where the two have `on_end` and `on_p`. */
  const auto handle_keys = [&](const Channel<float2> &on_end, const Channel<float2> &on_p) {
    const CycleKeysOwnValues own_values;
    Channel<float2> made;
    bool changes = false;
    float turn = 0.0f;
    const auto put = [&](int f) {
      const float2 by = on_end.evaluate(f) - on_p.evaluate(f);
      changes = changes || length(by) > 1e-5f;
      const float2 change = length(by) > 1e-5f ? handle_change(setup, setup + by, turn, in) : float2();
      turn = change.x;
      Key<float2> &key = made.set_key(f, change);
      if (const Key<float2> *src = on_end.key_at(f) ? on_end.key_at(f) : on_p.key_at(f)) {
        key_settings_apply(key, key_settings(*src));
      }
    };
    std::set<int> frames;
    for (const Channel<float2> *ch : {&on_end, &on_p}) {
      for (const Key<float2> &k : ch->keys) {
        frames.insert(k.frame);
      }
    }
    for (const int f : frames) {
      put(f);
    }
    if (on_end.posed() || on_p.posed()) {
      put(FRAME_POSE);
    }
    turns = turns || changes;
    return changes ? made.keys : std::vector<Key<float2>>();
  };
  Channel<float2> keys;
  keys.keys = handle_keys(end.pos_keys, p.pos_keys);
  std::set<std::string> names;
  for (const MeshPoint *m : {static_cast<const MeshPoint *>(&end), &p}) {
    for (const auto &[name, there] : m->pos_keys.actions) {
      names.insert(name);
    }
  }
  for (const std::string &name : names) {
    put_away(keys, name, handle_keys(on_timeline(end.pos_keys, name, float2()), on_timeline(p.pos_keys, name, float2())));
  }
  if (!turns) {
    return;
  }
  /* What turns it on this frame: its keys, what action bone actions add, what a Replace fix being edited takes out, and an
   * edit with no key made of it. */
  const float2 keyed = keys.animated() ? keys.evaluate(frame_from_start(frame)) : float2();
  const float2 bones = end.pos_keys.from_action_bones - p.pos_keys.from_action_bones;
  const float2 now = handle_change(setup, handle, keyed.x, in);
  const float2 less = length(bones) > 1e-6f ? handle_change(setup, handle - bones, now.x, in) : now;
  const float2 out = end.pos_keys.fix_between - p.pos_keys.fix_between;
  const float2 own = length(out) > 1e-6f ? handle_change(setup, handle - bones - out, less.x, in) : less;
  const float2 by_keys = setup + end.pos_keys.evaluate(frame_from_start(frame)) - p.pos_keys.evaluate(frame_from_start(frame));
  const float2 line = handle_change(setup, by_keys, now.x, in);
  const float2 unkeyed = distance(handle - bones - out, by_keys) > 1e-5f ? own - line : float2();
  keys.from_action_bones = now - less;
  keys.fix_between = less - own;
  /* (Between two keys it turns as any handle does there, not straight from one to the other: no edit to key.) */
  const float2 change = keyed + unkeyed + keys.from_action_bones + keys.fix_between;
  keys.last = change;
  keys.has_last = true;
  (in ? cp.setup_in : cp.setup_out) = setup;
  (in ? cp.change_in : cp.change_out) = change;
  (in ? cp.handle_in : cp.handle_out) = handle_from_change(setup, change, in);
  (in ? cp.handle_in_keys : cp.handle_out_keys) = std::move(keys);
}

void drawing_new_points_follow(VectorDrawing &drawing, int frame)
{
  const auto is_new = [&](int pi) { return point_is_new(drawing.points[size_t(pi)]); };
  std::vector<bool> done(drawing.points.size(), false);
  for (const Curve &curve : drawing.curves) {
    const int n = int(curve.points.size());
    /* A curve all new has nothing to follow. */
    if (std::all_of(curve.points.begin(), curve.points.end(), [&](const CurvePoint &cp) { return is_new(cp.point); })) {
      continue;
    }
    for (int i = 0; i < n; i++) {
      const int pi = curve.points[i].point;
      if (done[pi] || !is_new(pi)) {
        continue;
      }
      /* The nearest recorded point each way along the curve, and how far along the curve it is. */
      const auto neighbour = [&](int step, float *r_distance) -> int {
        float d = 0.0f;
        int j = i;
        for (int walked = 0; walked < n; walked++) {
          const int k = j + step;
          if (k < 0 || k >= n) {
            if (!curve.closed) {
              return -1;
            }
          }
          const int next = (k + n) % n;
          d += distance(drawing.points[curve.points[j].point].pos, drawing.points[curve.points[next].point].pos);
          j = next;
          if (j == i) {
            return -1;
          }
          if (!is_new(curve.points[j].point)) {
            *r_distance = d;
            return curve.points[j].point;
          }
        }
        return -1;
      };
      float d_prev = 0.0f, d_next = 0.0f;
      const int prev = neighbour(-1, &d_prev), next = neighbour(1, &d_next);
      const auto names_of = [&](auto member) {
        std::set<std::string> names;
        for (const int q : {prev, next}) {
          if (q >= 0) {
            for (const auto &[name, keys] : (drawing.points[size_t(q)].*member).actions) {
              names.insert(name);
            }
          }
        }
        return names;
      };
      const std::set<std::string> width_names = names_of(&MeshPoint::radius_keys);
      if (prev >= 0 && next >= 0 &&
          (drawing.points[prev].radius_keys.animated() || drawing.points[next].radius_keys.animated() || !width_names.empty()) &&
          !drawing.points[pi].radius_keys.animated() && !drawing.points[pi].radius_keys.has_last)
      {
        /* Widths keyed either side: the new point's width on each of their keyed frames is the line's there, smooth
         * through the points around it as on that frame, put right by what it shows on the frame it was made on. */
        /* The recorded point past `q`, `d` on from it along the curve (by its points), or -1. */
        const auto beyond = [&](int q, int step, float *r_d) {
          int at = -1;
          for (int k = 0; k < n; k++) {
            if (curve.points[size_t(k)].point == q) {
              at = k;
            }
          }
          float d = 0.0f;
          for (int walked = 1, j = at; at >= 0 && walked < n; walked++) {
            int k = j + step;
            if ((k < 0 || k >= n) && !curve.closed) {
              return -1;
            }
            k = (k + n) % n;
            d += distance(drawing.points[size_t(curve.points[size_t(j)].point)].pos,
                          drawing.points[size_t(curve.points[size_t(k)].point)].pos);
            j = k;
            if (!is_new(curve.points[size_t(j)].point)) {
              *r_d = d;
              return curve.points[size_t(j)].point;
            }
          }
          return -1;
        };
        float d_before = 0.0f, d_after = 0.0f;
        const int before = beyond(prev, -1, &d_before), after = beyond(next, 1, &d_after);
        const float span = d_prev + d_next;
        /* What the points around it give, by `radius_of(point, frame)`. */
        const auto width_on = [&](const auto &radius_of, int f) {
          const float r0 = radius_of(prev, f), r1 = radius_of(next, f);
          if (span <= 1e-9f) {
            return r0;
          }
          const float here = (r1 - r0) / span;
          const float m0 = before >= 0 && before != next && d_before > 1e-9f ?
                               width_slope((r0 - radius_of(before, f)) / d_before, d_before, here, span) :
                               here;
          const float m1 = after >= 0 && after != prev && d_after > 1e-9f ?
                               width_slope(here, span, (radius_of(after, f) - r1) / d_after, d_after) :
                               here;
          return SegmentWidths{r0, r1, m0 * span, m1 * span}.at(d_prev / span);
        };
        /* Its keys on a timeline where the points either side have `on_prev` and `on_next`: as large a share of the line's width
         * there as it is on frame `at`, where it is `own` wide. Between theirs, unless it was made narrower or wider than both
         * of them (a line thinned where it is trimmed). */
        const auto width_keys = [&](const auto &radius_of, const Channel<float> &on_prev, const Channel<float> &on_next,
                                    float own, int at) {
          Channel<float> made;
          const float line = width_on(radius_of, at), by = line > 1e-6f ? own / line : 1.0f;
          const float r0_at = radius_of(prev, at), r1_at = radius_of(next, at), slack = 1e-4f * std::max(r0_at, r1_at);
          const bool apart = own < std::min(r0_at, r1_at) - slack || own > std::max(r0_at, r1_at) + slack;
          const auto width = [&](int f) {
            const float r0 = radius_of(prev, f), r1 = radius_of(next, f), here = width_on(radius_of, f) * by;
            return apart ? here : std::clamp(here, std::min(r0, r1), std::max(r0, r1));
          };
          const CycleKeysOwnValues own_values;
          std::set<int> frames{0};
          for (const Channel<float> *ch : {&on_prev, &on_next}) {
            for (const Key<float> &k : ch->keys) {
              frames.insert(k.frame);
            }
          }
          for (const int f : frames) {
            Key<float> &key = made.set_key(f, width(f));
            if (const Key<float> *src = (d_prev <= d_next ? on_prev : on_next).key_at(f)) {
              key_settings_apply(key, key_settings(*src));
            }
          }
          if (on_prev.posed() || on_next.posed()) {
            made.set_key(FRAME_POSE, width(FRAME_POSE));
          }
          return made.keys;
        };
        const auto open_radius = [&](int q, int f) {
          const MeshPoint &m = drawing.points[size_t(q)];
          return m.radius_keys.animated() ? m.radius_keys.evaluate(f) : m.radius - m.radius_keys.from_action_bones;
        };
        const auto width_unkeyed = [&](int q) {
          const Channel<float> &ch = drawing.points[size_t(q)].radius_keys;
          const float by = ch.animated() && ch.has_last ? ch.last - ch.from_action_bones - ch.fix_between - ch.evaluate(frame_from_start(frame)) : 0.0f;
          return std::fabs(by) > 1e-6f ? by : 0.0f;
        };
        MeshPoint &p = drawing.points[size_t(pi)];
        /* (Less what action bone actions add around it there, which they add to it too.) */
        const float share = span > 1e-9f ? d_prev / span : 0.0f;
        const float added = drawing.points[size_t(prev)].radius_keys.from_action_bones * (1.0f - share) +
                            drawing.points[size_t(next)].radius_keys.from_action_bones * share;
        const float between = drawing.points[size_t(prev)].radius_keys.fix_between * (1.0f - share) +
                              drawing.points[size_t(next)].radius_keys.fix_between * share;
        if (drawing.points[size_t(prev)].radius_keys.animated() || drawing.points[size_t(next)].radius_keys.animated()) {
          /* (Less what an edit with no key made of it has moved them by: that is there on this frame alone, on it too.) */
          const float unkeyed = width_unkeyed(prev) * (1.0f - share) + width_unkeyed(next) * share;
          p.radius_keys.keys = width_keys(open_radius, drawing.points[size_t(prev)].radius_keys,
                                          drawing.points[size_t(next)].radius_keys, p.radius - added - between - unkeyed,
                                          frame_from_start(frame));
        }
        const float setup = p.radius_keys.animated() ? p.radius_keys.evaluate(0) : p.radius - added - between;
        for (const std::string &name : width_names) {
          if (p.radius_keys.actions.contains(name)) {
            continue;
          }
          std::map<int, Channel<float>> there;
          for (const int q : {prev, next, before, after}) {
            if (q >= 0) {
              there[q] = on_timeline(drawing.points[size_t(q)].radius_keys, name, open_radius(q, 0));
            }
          }
          const auto radius_there = [&](int q, int f) { return there.at(q).evaluate(f); };
          put_away(p.radius_keys, name,
                   width_keys(radius_there, there.at(prev), there.at(next), setup, 0));
        }
        p.radius_keys.from_action_bones = added;
        p.radius_keys.fix_between = between;
        p.radius_keys.last = p.radius;
        p.radius_keys.has_last = true;
      }
      /* Between two, blended by distance along the curve; past an end, the end's motion. */
      const float t = prev >= 0 && next >= 0 && d_prev + d_next > 1e-9f ? d_prev / (d_prev + d_next) : (prev >= 0 ? 0.0f : 1.0f);
      std::vector<MotionShare> sides;
      if (prev >= 0) {
        sides.push_back({prev, 1.0f - t});
      }
      if (next >= 0) {
        sides.push_back({next, t});
      }
      if (!point_motion_take(drawing.points[size_t(pi)], drawing, sides, frame)) {
        continue;
      }
      done[pi] = true;
    }
  }
}

/* A drawing's segment on any frame of a timeline: its ends' places and the handles between them, as their keys have them. */
namespace {
struct SegmentMotion {
  const MeshPoint *a = nullptr, *b = nullptr;
  const CurvePoint *from = nullptr, *to = nullptr;
  /* What moves them: `a`, its handle, `b`'s, `b`. */
  std::array<const Channel<float2> *, 4> ch{};
  using Changes = std::array<float2, 4>;
  using Timeline = std::array<Channel<float2>, 4>;
  /* As shown, less what action bone actions add, and (`own`) what a Replace fix being edited takes out; the open timeline, held at
   * the first where there are no keys. */
  Changes less, own;
  Timeline open;

  SegmentMotion(const VectorDrawing &drawing, ShapeEdge edge)
  {
    const Curve &curve = drawing.curves[size_t(edge.curve)];
    from = &curve.points[size_t(edge.segment)];
    to = &curve.points[size_t(edge.segment + 1) % curve.points.size()];
    a = &drawing.points[size_t(from->point)];
    b = &drawing.points[size_t(to->point)];
    ch = {&a->pos_keys, &from->handle_out_keys, &to->handle_in_keys, &b->pos_keys};
    const Changes now = {a->pos - point_setup_pos(*a), from->change_out, to->change_in, b->pos - point_setup_pos(*b)};
    for (size_t i = 0; i < 4; i++) {
      less[i] = ch[i]->has_last || ch[i]->animated() ? now[i] - ch[i]->from_action_bones : float2();
      own[i] = less[i] - ch[i]->fix_between;
      open[i].keys = ch[i]->keys;
      open[i].last = less[i];
    }
  }

  /* Put in since the keys were last recorded, both ends: nothing moves it yet. */
  bool is_new() const { return point_is_new(*a) && point_is_new(*b); }

  Timeline action(const std::string &name) const
  {
    Timeline on;
    for (size_t i = 0; i < 4; i++) {
      on[i] = on_timeline(*ch[i], name, float2());
    }
    return on;
  }

  std::set<std::string> actions() const
  {
    std::set<std::string> names;
    for (const Channel<float2> *c : ch) {
      for (const auto &[name, keys] : c->actions) {
        names.insert(name);
      }
    }
    return names;
  }

  static Changes at(const Timeline &on, int frame)
  {
    return {on[0].evaluate(frame), on[1].evaluate(frame), on[2].evaluate(frame), on[3].evaluate(frame)};
  }

  void bezier(const Changes &c, float2 r_ctrl[4]) const
  {
    r_ctrl[0] = point_setup_pos(*a) + c[0];
    r_ctrl[3] = point_setup_pos(*b) + c[3];
    r_ctrl[1] = r_ctrl[0] + handle_from_change(handle_setup(*from, false), c[1], false);
    r_ctrl[2] = r_ctrl[3] + handle_from_change(handle_setup(*to, true), c[2], true);
  }

  /* Keys of what `change_of` makes of the segment on each frame `on` keys it, timed as the end nearer `t` is: none where
   * that never changes. */
  std::vector<Key<float2>> keys(const Timeline &on, float t, Channel<float2> made,
                                const std::function<float2(const Changes &)> &change_of) const
  {
    const CycleKeysOwnValues own_values;
    std::set<int> frames;
    bool posed = false, changes = false;
    for (const Channel<float2> &c : on) {
      for (const Key<float2> &k : c.keys) {
        frames.insert(k.frame);
      }
      posed = posed || c.posed();
    }
    if (posed) {
      frames.insert(FRAME_POSE);
    }
    const std::array<size_t, 4> order = t <= 0.5f ? std::array<size_t, 4>{0, 3, 1, 2} : std::array<size_t, 4>{3, 0, 2, 1};
    /* (Frame 0's own key before its pose, which is kept in it.) */
    for (const bool pose : {false, true}) {
      for (const int f : frames) {
        if ((f == FRAME_POSE) != pose) {
          continue;
        }
        const float2 change = change_of(at(on, f));
        changes = changes || length(change) > 1e-6f;
        Key<float2> &key = made.set_key(f, change);
        for (const size_t i : order) {
          if (const Key<float2> *src = pose ? nullptr : on[i].key_at(f)) {
            key_settings_apply(key, key_settings(*src));
            break;
          }
        }
      }
    }
    return changes ? made.keys : std::vector<Key<float2>>();
  }

  /* Between keys, where the ends are timed or turn differently, what `keys` made so give isn't quite what `change_of` makes of
   * the segment on `frame`: by this much. There the new point or handle is moved off its keys, an edit to key, but not where
   * the drawing loops (drawing_loops_at). */
  float2 off_keys(const Channel<float2> &keys, int frame, const std::function<float2(const Changes &)> &change_of) const
  {
    if (!keys.animated()) {
      return {};
    }
    const int f = frame_from_start(frame);
    const float2 off = change_of(at(open, f)) - keys.evaluate(f);
    return length(off) > 1e-5f ? off : float2();
  }
};
}  // namespace

/* Its derivative there, a third of it as long as `to` is on from `t`: the handle of a piece that goes from one to the other. */
static float2 bezier_piece_handle(const float2 c[4], float t, float to)
{
  const float u = 1.0f - t;
  return ((c[1] - c[0]) * (u * u) + (c[2] - c[1]) * (2.0f * u * t) + (c[3] - c[2]) * (t * t)) * (to - t);
}

void drawing_place_follow(const VectorDrawing &drawing, ShapeEdge edge, float t, MeshPoint &p, int frame)
{
  const Curve &curve = drawing.curves[size_t(edge.curve)];
  const SegmentMotion segment(drawing, edge);
  float2 shown[4];
  curve_segment_bezier(drawing, curve, edge.segment, shown);
  if (!segment.a->weights.empty() || !segment.b->weights.empty()) {
    const float share = bezier_length_share(shown, t);
    /* (Made apart: `p` can be a point of the drawing, and an end of this segment itself.) */
    MeshPoint made;
    point_weights_take(made, drawing.points, {{segment.from->point, 1.0f - share}, {segment.to->point, share}});
    p.weights = std::move(made.weights);
  }
  if (segment.is_new() || !point_is_new(p)) {
    return;
  }
  if (std::any_of(curve.points.begin(), curve.points.end(), [&](const CurvePoint &cp) {
        const Channel<float> &ch = drawing.points[size_t(cp.point)].radius_keys;
        return ch.animated() || !ch.actions.empty();
      }))
  {
    /* As wide as a point put in there is. */
    VectorDrawing line;
    line.curves = {curve};
    for (CurvePoint &cp : line.curves.front().points) {
      line.points.push_back(drawing.points[size_t(cp.point)]);
      cp.point = int(line.points.size()) - 1;
    }
    const size_t made = size_t(drawing_split_segment(line, {0, edge.segment}, t));
    line.points[made].radius = p.radius;
    drawing_new_points_follow(line, frame);
    if (line.points[made].radius_keys.has_last) {
      p.radius_keys = line.points[made].radius_keys;
    }
  }
  const auto place = [&](const SegmentMotion::Changes &c) {
    float2 ctrl[4];
    segment.bezier(c, ctrl);
    return bezier_eval(ctrl, t);
  };
  const float2 rest = place({});
  const auto change_of = [&](const SegmentMotion::Changes &c) { return place(c) - rest; };
  p.pos_keys.keys = segment.keys(segment.open, t, Channel<float2>::traced_place(), change_of);
  for (const std::string &name : segment.actions()) {
    put_away(p.pos_keys, name, segment.keys(segment.action(name), t, Channel<float2>::traced_place(), change_of));
  }
  const float2 now = bezier_eval(shown, t) - rest, off = segment.off_keys(p.pos_keys, frame, change_of);
  p.setup_pos = p.pos - now;
  p.transform = off != float2() && drawing_loops_at(drawing, frame_from_start(frame)) ? now - off : now;
  /* (To the last digit, or it reads as moved, and is keyed.) */
  p.pos = p.setup_pos + p.transform;
  p.pos_keys.from_action_bones = now - change_of(segment.less);
  p.pos_keys.fix_between = change_of(segment.less) - change_of(segment.own);
  p.pos_keys.last = now - off;
  p.pos_keys.has_last = true;
}

void drawing_place_offset_follow(const VectorDrawing &drawing, ShapeEdge edge, float t, float2 offset, MeshPoint &p)
{
  if (!p.pos_keys.animated() && p.pos_keys.actions.empty()) {
    return;
  }
  const SegmentMotion segment(drawing, edge);
  const auto way = [&](const float2 ctrl[4]) {
    const float2 by = bezier_eval(ctrl, std::min(t + 0.01f, 1.0f)) - bezier_eval(ctrl, std::max(t - 0.01f, 0.0f));
    return length(by) > 1e-9f ? normalize(by) : float2(1.0f, 0.0f);
  };
  float2 shown[4];
  curve_segment_bezier(drawing, drawing.curves[size_t(edge.curve)], edge.segment, shown);
  const float2 here = way(shown);
  const auto offset_on = [&](const SegmentMotion::Changes &c) {
    float2 ctrl[4];
    segment.bezier(c, ctrl);
    const float2 there = way(ctrl);
    const float co = dot(here, there), si = cross(here, there);
    return float2(co * offset.x - si * offset.y, si * offset.x + co * offset.y);
  };
  const float2 rest = offset_on({});
  const auto turn = [&](std::vector<Key<float2>> &keys, const SegmentMotion::Timeline &on) {
    const CycleKeysOwnValues own_values;
    for (Key<float2> &key : keys) {
      key.value += offset_on(SegmentMotion::at(on, key.frame)) - rest;
    }
  };
  turn(p.pos_keys.keys, segment.open);
  for (auto &[name, keys] : p.pos_keys.actions.writable()) {
    turn(keys, segment.action(name));
  }
  const float2 by = offset - rest;
  p.transform += by;
  p.pos_keys.last += by;
  p.setup_pos = p.pos - p.transform;
}

void drawing_place_handle_follow(const VectorDrawing &drawing, ShapeEdge edge, float t, float to, CurvePoint &cp, bool in,
                                 int frame)
{
  const SegmentMotion segment(drawing, edge);
  if (segment.is_new()) {
    return;
  }
  const auto handle_on = [&](const SegmentMotion::Changes &c) {
    float2 ctrl[4];
    segment.bezier(c, ctrl);
    return bezier_piece_handle(ctrl, t, to);
  };
  float2 shown[4];
  curve_segment_bezier(drawing, drawing.curves[size_t(edge.curve)], edge.segment, shown);
  const float2 handle = in ? cp.handle_in : cp.handle_out, rest = handle_on({});
  /* (Its own, where it is a little off the segment's.) */
  const float2 off = handle - bezier_piece_handle(shown, t, to), setup = rest + off;
  /* It turns the way the handles either side do, as far round. */
  const auto turn = [&](const SegmentMotion::Changes &c) { return c[1].x * (1.0f - t) + c[2].x * t; };
  const auto change_of = [&](const SegmentMotion::Changes &c) {
    const float2 there = handle_on(c) + off;
    return distance(there, setup) > 1e-6f ? handle_change(setup, there, turn(c), in) : float2();
  };
  Channel<float2> keys;
  keys.keys = segment.keys(segment.open, t, {}, change_of);
  for (const std::string &name : segment.actions()) {
    put_away(keys, name, segment.keys(segment.action(name), t, {}, change_of));
  }
  if (!keys.animated() && keys.actions.empty()) {
    return;
  }
  const float2 less = change_of(segment.less);
  const float2 now = distance(handle, setup) > 1e-6f ? handle_change(setup, handle, less.x, in) : float2();
  keys.from_action_bones = now - less;
  keys.fix_between = less - change_of(segment.own);
  keys.last = now - segment.off_keys(keys, frame, change_of);
  keys.has_last = true;
  const float2 change = keys.last != now && drawing_loops_at(drawing, frame_from_start(frame)) ? keys.last : now;
  (in ? cp.setup_in : cp.setup_out) = setup;
  (in ? cp.change_in : cp.change_out) = change;
  (in ? cp.handle_in : cp.handle_out) = handle_from_change(setup, change, in);
  (in ? cp.handle_in_keys : cp.handle_out_keys) = std::move(keys);
}

void drawing_splits_follow(VectorDrawing &drawing, const VectorDrawing &was, ShapeEdge edge, const std::vector<float> &ts,
                           int frame, bool into_setup)
{
  const Curve &old = was.curves[size_t(edge.curve)];
  const int n = int(old.points.size()), next = (edge.segment + 1) % n;
  const SegmentMotion segment(was, edge);
  if (std::none_of(segment.ch.begin(), segment.ch.end(),
                   [](const Channel<float2> *ch) { return ch->animated() || !ch->actions.empty(); }))
  {
    return;
  }
  /* (Its ends have handles of their own since the split.) */
  const VectorDrawing *from = &was;
  VectorDrawing owned;
  if (!old.points[size_t(edge.segment)].handles_set || !old.points[size_t(next)].handles_set) {
    owned = was;
    own_handles_many(owned, owned.curves[size_t(edge.curve)], {edge.segment, next});
    from = &owned;
  }
  Curve &curve = drawing.curves[size_t(edge.curve)];
  for (size_t i = 0; i < ts.size(); i++) {
    CurvePoint &cp = curve.points[size_t(edge.segment) + 1 + i];
    MeshPoint &p = drawing.points[size_t(cp.point)];
    drawing_place_follow(*from, edge, ts[i], p, frame);
    drawing_place_handle_follow(*from, edge, ts[i], i > 0 ? ts[i - 1] : 0.0f, cp, true, frame);
    drawing_place_handle_follow(*from, edge, ts[i], i + 1 < ts.size() ? ts[i + 1] : 1.0f, cp, false, frame);
    if (!into_setup) {
      continue;
    }
    /* Off its keys, it would be taken into the setup, and every keyed frame be off by that: it is where they have it. */
    if (p.pos_keys.last != p.transform) {
      p.transform = p.pos_keys.last;
      p.pos = p.setup_pos + p.transform;
    }
    for (const bool in : {true, false}) {
      const Channel<float2> &keys = in ? cp.handle_in_keys : cp.handle_out_keys;
      if (float2 &change = in ? cp.change_in : cp.change_out; keys.has_last && keys.last != change) {
        change = keys.last;
        (in ? cp.handle_in : cp.handle_out) = handle_from_change(in ? cp.setup_in : cp.setup_out, change, in);
      }
    }
  }
}

int drawing_image_among(const VectorDrawing &drawing, int point, const VectorDrawing &other, const Transform2D &to, int nearest,
                        float tolerance)
{
  const auto at_place = [](const VectorDrawing &d, float2 at) {
    const float eps = 1e-6f + 1e-6f * (std::fabs(at.x) + std::fabs(at.y));
    std::vector<int> found;
    for (int i = 0; i < int(d.points.size()); i++) {
      if (distance(point_setup_pos(d.points[size_t(i)]), at) <= eps) {
        found.push_back(i);
      }
    }
    return found;
  };
  if (nearest < 0) {
    return nearest;
  }
  const std::vector<int> theirs = at_place(other, point_setup_pos(other.points[size_t(nearest)]));
  if (theirs.size() < 2) {
    return nearest;
  }
  const std::vector<int> ours = at_place(drawing, point_setup_pos(drawing.points[size_t(point)]));
  /* What each is joined to, ours through `to`. */
  const auto around = [](const VectorDrawing &d, const std::vector<int> &points, const Transform2D &by) {
    std::vector<std::vector<float2>> out(points.size());
    for (const Curve &curve : d.curves) {
      for (int s = 0; s < curve.segment_count(); s++) {
        int a, b;
        curve_segment_points(curve, s, &a, &b);
        for (size_t i = 0; i < points.size(); i++) {
          if (a == points[i] || b == points[i]) {
            out[i].push_back(by.apply(point_setup_pos(d.points[size_t(a == points[i] ? b : a)])));
          }
        }
      }
    }
    return out;
  };
  const std::vector<std::vector<float2>> our_ends = around(drawing, ours, to), their_ends = around(other, theirs, Transform2D());
  struct Match {
    int alike, ours, theirs;
  };
  std::vector<Match> matches;
  for (size_t i = 0; i < ours.size(); i++) {
    for (size_t j = 0; j < theirs.size(); j++) {
      /* (Each of theirs for one of ours: a line that goes there and back ends at the same place twice.) */
      std::vector<float2> left = their_ends[j];
      const int alike = int(std::count_if(our_ends[i].begin(), our_ends[i].end(), [&](float2 e) {
        const auto it = std::find_if(left.begin(), left.end(), [&](float2 o) { return distance(e, o) <= tolerance; });
        return it != left.end() && (left.erase(it), true);
      }));
      matches.push_back({alike, int(i), int(j)});
    }
  }
  std::stable_sort(matches.begin(), matches.end(), [](const Match &a, const Match &b) { return a.alike > b.alike; });
  std::vector<bool> ours_done(ours.size(), false), theirs_done(theirs.size(), false);
  for (const Match &m : matches) {
    if (!ours_done[size_t(m.ours)] && !theirs_done[size_t(m.theirs)]) {
      ours_done[size_t(m.ours)] = theirs_done[size_t(m.theirs)] = true;
      if (ours[size_t(m.ours)] == point) {
        return theirs[size_t(m.theirs)];
      }
    }
  }
  /* More of them here than there. */
  return nearest;
}

int drawing_find_mirror_point(const VectorDrawing &drawing, int point, bool x, bool y)
{
  const float2 here = point_setup_pos(drawing.points[point]);
  const float2 target = reflect2(here, x, y);
  const float eps = 1e-4f + 1e-4f * (std::fabs(here.x) + std::fabs(here.y));
  if (distance(target, here) <= eps) {
    return -1;
  }
  /* The nearest: two points almost on top of each other (a mouth's corner) each have their own image. */
  int image = -1;
  float nearest = eps;
  for (int j = 0; j < int(drawing.points.size()); j++) {
    const float d = distance(point_setup_pos(drawing.points[j]), target);
    if (j != point && d <= nearest) {
      image = j;
      nearest = d;
    }
  }
  return drawing_image_among(drawing, point, drawing, Transform2D::scaling({x ? -1.0f : 1.0f, y ? -1.0f : 1.0f}), image, eps);
}

void drawing_mirror_handles(VectorDrawing &drawing, int src, int dst, bool x, bool y)
{
  const auto neighbour = [&](const Curve &curve, int i, int dir) {
    const int n = int(curve.points.size());
    const int k = i + dir;
    if (!curve.closed && (k < 0 || k >= n)) {
      return -1;
    }
    return curve.points[(k % n + n) % n].point;
  };
  const auto near = [&](int a, float2 b) {
    return a >= 0 && distance(point_setup_pos(drawing.points[a]), b) <= 1e-4f + 1e-4f * (std::fabs(b.x) + std::fabs(b.y));
  };
  /* The image's place in a line is the one with both the point's neighbours there mirrored; only where none has, one with
   * either (the other moved apart, or not there). Of two lines along one another, or a line through one point twice, each
   * takes its own. */
  std::set<std::pair<int, int>> given, taken;
  for (const bool both : {true, false}) {
    for (int c = 0; c < int(drawing.curves.size()); c++) {
      const Curve &curve = drawing.curves[size_t(c)];
      for (int i = 0; i < int(curve.points.size()); i++) {
        if (curve.points[i].point != src || given.count({c, i})) {
          continue;
        }
        const CurvePoint from = curve.points[i];
        const int prev = neighbour(curve, i, -1), next = neighbour(curve, i, 1);
        const auto mirrored = [&](int a, int b) {
          return a >= 0 && near(b, reflect2(point_setup_pos(drawing.points[a]), x, y));
        };
        for (int o = 0; o < int(drawing.curves.size()); o++) {
          Curve &other = drawing.curves[size_t(o)];
          for (int j = 0; j < int(other.points.size()); j++) {
            if (other.points[j].point != dst || taken.count({o, j})) {
              continue;
            }
            /* Same direction when the neighbours mirror onto the same sides, else swapped. */
            const int oprev = neighbour(other, j, -1), onext = neighbour(other, j, 1);
            const auto all = [&](int a, int b) { return (a < 0 && b < 0) || mirrored(a, b); };
            bool swap;
            if (both ? all(prev, oprev) && all(next, onext) : mirrored(prev, oprev)) {
              swap = false;
            }
            else if (both ? all(prev, onext) && all(next, oprev) : mirrored(prev, onext)) {
              swap = true;
            }
            else if (!both && mirrored(next, onext)) {
              swap = false;
            }
            else if (!both && mirrored(next, oprev)) {
              swap = true;
            }
            else {
              continue;
            }
            if (both) {
              given.insert({c, i});
              taken.insert({o, j});
            }
            CurvePoint &to = other.points[j];
            to.aligned = from.aligned;
            to.handles_set = from.handles_set;
            to.curvature = from.curvature;
            to.handle_in = reflect2(swap ? from.handle_out : from.handle_in, x, y);
            to.handle_out = reflect2(swap ? from.handle_in : from.handle_out, x, y);
          }
        }
      }
    }
  }
}

std::vector<MirrorPair> drawing_mirror_pairs(const VectorDrawing &drawing, const std::vector<int> &moving, bool mirror_x)
{
  std::vector<MirrorPair> pairs;
  if (!mirror_x) {
    return pairs;
  }
  std::vector<bool> taken(drawing.points.size(), false);
  for (const int src : moving) {
    const float2 here = point_setup_pos(drawing.points[src]);
    const float eps = 1e-4f + 1e-4f * (std::fabs(here.x) + std::fabs(here.y));
    const float2 target = reflect2(here, true, false);
    if (distance(target, here) <= eps) {
      continue; /* On the axis: its own mirror. */
    }
    /* Its own, or the nearest no other point has: of two almost on top of each other, each moves its own. */
    int image = drawing_find_mirror_point(drawing, src, true, false);
    if (image >= 0 && (drawing.points[size_t(image)].selected || taken[size_t(image)])) {
      image = -1;
    }
    const bool own = image >= 0;
    float nearest = eps;
    for (int j = 0; !own && j < int(drawing.points.size()); j++) {
      if (!drawing.points[j].selected && !taken[size_t(j)]) {
        if (const float d = distance(point_setup_pos(drawing.points[j]), target); d <= eps && (image < 0 || d < nearest)) {
          image = j;
          nearest = d;
        }
      }
    }
    if (image >= 0) {
      taken[size_t(image)] = true;
      pairs.push_back({src, image, true, false});
    }
  }
  return pairs;
}

void drawing_apply_mirror(VectorDrawing &drawing, const std::vector<MirrorPair> &pairs)
{
  for (const MirrorPair &m : pairs) {
    drawing.points[m.dst].pos = reflect2(drawing.points[m.src].pos, m.x, m.y);
  }
  /* (All of them there first: in a drawing with no setup of its own, a point's neighbours are told by where they are.) */
  for (const MirrorPair &m : pairs) {
    drawing_mirror_handles(drawing, m.src, m.dst, m.x, m.y);
  }
}

void drawing_mirror_selected_handles(VectorDrawing &drawing, bool mirror_x)
{
  if (!mirror_x) {
    return;
  }
  std::vector<int> sources;
  for (const Curve &curve : drawing.curves) {
    for (const CurvePoint &cp : curve.points) {
      if (curve_point_selected(drawing, cp) &&
          std::find(sources.begin(), sources.end(), cp.point) == sources.end()) {
        sources.push_back(cp.point);
      }
    }
  }
  for (const int src : sources) {
    const int dst = drawing_find_mirror_point(drawing, src, true, false);
    if (dst >= 0 && std::find(sources.begin(), sources.end(), dst) == sources.end()) {
      drawing_mirror_handles(drawing, src, dst, true, false);
    }
  }
}

/* --- Proportional editing ----------------------------------------------------------------- */

static const char *const FALLOFF_NAMES[PROPORTIONAL_FALLOFF_COUNT][2] = {
    {"Smooth", "SMOOTH"}, {"Sphere", "SPHERE"}, {"Root", "ROOT"},         {"Inverse Square", "INVERSE_SQUARE"},
    {"Sharp", "SHARP"},   {"Linear", "LINEAR"}, {"Constant", "CONSTANT"}, {"Random", "RANDOM"}};

const char *proportional_falloff_name(ProportionalFalloff falloff)
{
  return FALLOFF_NAMES[int(falloff)][0];
}

const char *proportional_falloff_identifier(ProportionalFalloff falloff)
{
  return FALLOFF_NAMES[int(falloff)][1];
}

bool proportional_falloff_from_identifier(const std::string &id, ProportionalFalloff *r_falloff)
{
  for (int i = 0; i < PROPORTIONAL_FALLOFF_COUNT; i++) {
    if (id == FALLOFF_NAMES[i][1]) {
      *r_falloff = ProportionalFalloff(i);
      return true;
    }
  }
  return false;
}

std::vector<float> drawing_proportional_distances(const VectorDrawing &drawing, const std::vector<float2> &positions,
                                                  bool connected)
{
  const int n = int(drawing.points.size());
  std::vector<float> dist(n, std::numeric_limits<float>::infinity());
  std::vector<int> selected;
  for (int i = 0; i < n; i++) {
    if (drawing.points[i].selected) {
      dist[i] = 0.0f;
      selected.push_back(i);
    }
  }
  if (selected.empty() || int(positions.size()) < n) {
    return dist;
  }
  if (!connected) {
    for (int i = 0; i < n; i++) {
      for (const int s : selected) {
        dist[i] = std::min(dist[i], distance(positions[i], positions[s]));
      }
    }
    return dist;
  }
  /* Along the curves: out from the selection to each point's neighbours, nearest first. */
  std::vector<std::vector<int>> next(n);
  for (const Curve &curve : drawing.curves) {
    const int m = int(curve.points.size());
    for (int k = 0; k < m; k++) {
      const int a = curve.points[k].point;
      const int b = k + 1 < m ? curve.points[k + 1].point : (curve.closed && m > 2 ? curve.points[0].point : -1);
      if (b >= 0 && a != b && a < n && b < n) {
        next[a].push_back(b);
        next[b].push_back(a);
      }
    }
  }
  using Entry = std::pair<float, int>;
  std::priority_queue<Entry, std::vector<Entry>, std::greater<Entry>> queue;
  for (const int s : selected) {
    queue.push({0.0f, s});
  }
  while (!queue.empty()) {
    const auto [d, i] = queue.top();
    queue.pop();
    if (d > dist[i]) {
      continue;
    }
    for (const int j : next[i]) {
      const float through = d + distance(positions[i], positions[j]);
      if (through < dist[j]) {
        dist[j] = through;
        queue.push({through, j});
      }
    }
  }
  return dist;
}

float taper_shape_at(int shape, const TimingCurve &curve, float f)
{
  f = std::isfinite(f) ? std::clamp(f, 0.0f, 1.0f) : 1.0f;
  ProportionalFalloff kind = ProportionalFalloff::InverseSquare;
  switch (BrushFalloff(taper_shape_clamp(shape))) {
    case BrushFalloff::Custom:
      if (!curve.empty()) {
        return std::clamp(timing_progress(curve, f), 0.0f, 1.0f);
      }
      break;
    case BrushFalloff::Smooth:
      kind = ProportionalFalloff::Smooth;
      break;
    case BrushFalloff::Sphere:
      kind = ProportionalFalloff::Sphere;
      break;
    case BrushFalloff::Root:
      kind = ProportionalFalloff::Root;
      break;
    case BrushFalloff::Sharp:
      kind = ProportionalFalloff::Sharp;
      break;
    case BrushFalloff::Linear:
      kind = ProportionalFalloff::Linear;
      break;
    case BrushFalloff::Sine:
      /* A quarter of a sine wave: steep at the tip, easing into the line's width. */
      return std::sin(f * PI * 0.5f);
    default:
      break;
  }
  /* From the stamp's edge in: the tip is the edge (nothing), the line's width the middle (all of it). */
  return proportional_weight(kind, 1.0f - f, 1.0f, 0);
}

/* A straight TimingCurve from (0, 0) to (1, 1) with these two handles (offsets from their points, as the Path Timing
 * graph's). */
static TimingCurve curve_with_handles(float2 a, float2 b)
{
  TimingCurve c;
  TimingPoint first, last;
  first.co = {0.0f, 0.0f};
  first.out = a;
  last.co = {1.0f, 1.0f};
  last.in = b - float2{1.0f, 1.0f};
  c.points = {first, last};
  return c;
}

/* What a Fitted brush's Drawing and Shape Dynamics settings (draw_pressure, draw_min_size and the rest) made its
 * dynamics: the Size's and Opacity's every input, Flow's pressure, the colour's random drifts; the rest its own. */
static BrushDynamicsSet fitted_dynamics(const BrushSettings &b)
{
  BrushDynamicsSet set = b.dynamics;
  const TimingCurve pressure_curve = curve_with_handles({b.draw_curve_ax, b.draw_curve_ay},
                                                        {b.draw_curve_bx, b.draw_curve_by});
  const auto input = [](bool on, float min, float max, const TimingCurve &curve = {}) {
    BrushInputDynamics d;
    d.on = on;
    d.min = min;
    d.max = max;
    d.curve = curve;
    return d;
  };
  /* Speed keeps 1 - amount of a line when fast for a positive amount, 1 + amount when slow for a negative one
   * (speed_keeps in ink_stroke.cc). */
  const auto speed = [&](float amount) {
    return amount >= 0.0f ? input(amount != 0.0f, 1.0f, 1.0f - amount) : input(true, 1.0f + amount, 1.0f);
  };
  BrushDynamics &size = set[BrushDynamic::Size];
  size[BrushInput::Pressure] = input(b.draw_pressure, b.draw_min_size, 1.0f, pressure_curve);
  size[BrushInput::Speed] = speed(b.draw_speed_size);
  /* Upright, 1 - amount of the width; at 60 degrees' lean all of it. */
  size[BrushInput::Tilt] = input(b.draw_tilt_size > 0.0f, 1.0f - b.draw_tilt_size, 1.0f);
  size[BrushInput::Random] = input(b.shape_dynamics && b.size_jitter > 0.0f,
                                   std::max(b.size_min, 1.0f - b.size_jitter), 1.0f);
  size[BrushInput::Taper] = input(b.draw_start_taper > 0.0f || b.draw_end_taper > 0.0f, 0.0f, 1.0f);
  BrushDynamics &opacity = set[BrushDynamic::Opacity];
  opacity[BrushInput::Pressure] = input(b.draw_opacity_pressure, b.draw_min_opacity, 1.0f, pressure_curve);
  opacity[BrushInput::Speed] = speed(b.draw_speed_opacity);
  opacity[BrushInput::Tilt] = input(b.draw_tilt_opacity > 0.0f, 1.0f, 1.0f - b.draw_tilt_opacity);
  opacity[BrushInput::Random] = input(b.opacity_jitter > 0.0f, 1.0f - b.opacity_jitter, 1.0f);
  opacity[BrushInput::Taper] = input(b.draw_start_opacity_taper > 0.0f || b.draw_end_opacity_taper > 0.0f, 0.0f,
                                     1.0f);
  set[BrushDynamic::Flow][BrushInput::Pressure] = input(b.draw_flow_pressure > 0.0f, 1.0f - b.draw_flow_pressure,
                                                        1.0f, pressure_curve);
  /* The colour drifts: each stamp's change a random share of the amount, either way. */
  set[BrushDynamic::Hue][BrushInput::Random] = input(b.color_dynamics && b.hue_drift > 0.0f, -1.0f, 1.0f);
  set[BrushDynamic::Saturation][BrushInput::Random] = input(b.color_dynamics && b.sat_drift > 0.0f, -1.0f, 1.0f);
  set[BrushDynamic::Value][BrushInput::Random] = input(b.color_dynamics && b.val_drift > 0.0f, -1.0f, 1.0f);
  return set;
}

void brush_from_fitted(BrushSettings &b)
{
  b.dynamics = fitted_dynamics(b);
  /* Its opacity jitter is the opacity's random input now. */
  b.opacity_jitter = 0.0f;
  if (b.grain_mode == int(BrushGrainMode::Normal)) {
    b.grain_mode = int(BrushGrainMode::Multiply);
  }
  /* Its lag was the amount squared in seconds; the moving average of about as many of the pen's samples (some 200 a
   * second) trails by half its window. */
  const float a = std::isfinite(b.draw_stabilization) ? std::clamp(b.draw_stabilization, 0.0f, 1.0f) : 0.0f;
  b.stabilize_window = std::clamp(int(std::lround(400.0f * a * a)), 0, 100);
  /* The opacity's own tapers: Opacity by Taper, as long as the size's, or theirs when the size has none. */
  const bool size_tapers = b.draw_start_taper > 0.0f || b.draw_end_taper > 0.0f;
  if (!size_tapers && (b.draw_start_opacity_taper > 0.0f || b.draw_end_opacity_taper > 0.0f)) {
    b.draw_start_taper = b.draw_start_opacity_taper;
    b.draw_end_taper = b.draw_end_opacity_taper;
  }
  b.draw_start_opacity_taper = b.draw_end_opacity_taper = 0.0f;
  if (b.draw_taper_time) {
    b.taper_by_speed = true;
    b.draw_taper_time = false;
  }
  /* Grain Pressure thinned the grain where the line was pressed wide: the depth by pressure, from what the lightest
   * touch's width left of it to all but the amount at full. */
  if (b.grain_pressure > 0.0f) {
    const float amount = std::clamp(b.grain_pressure, 0.0f, 1.0f);
    BrushInputDynamics &d = b.dynamics[BrushDynamic::GrainDepth][BrushInput::Pressure];
    d.on = true;
    d.min = 1.0f - amount * (b.draw_pressure ? std::clamp(b.draw_min_size, 0.0f, 1.0f) : 1.0f);
    d.max = 1.0f - amount;
    d.curve = curve_with_handles({b.draw_curve_ax, b.draw_curve_ay}, {b.draw_curve_bx, b.draw_curve_by});
    b.grain_pressure = 0.0f;
  }
  /* Follow Size made the grain's tile a share of the brush's own width; the frame's height is 2 units. Rolling grain
   * has nothing to become: it lies on the paper. */
  if (b.grain_follow_size) {
    if (b.draw_size > 0.0f) {
      b.grain_scale *= b.draw_size / 2.0f;
    }
    b.grain_follow_size = false;
  }
  b.grain_rolling = false;
  brush_settings_clamp_shared(b);
}

/* The lean a point from the Fitted engine is given where its brush follows the pen: too little to change anything the
 * lean drives, enough that its turn is made. */
static constexpr float FITTED_FOLLOW_LEAN = 1e-6f;

void drawing_points_from_fitted(VectorDrawing &drawing, const std::vector<char> &fitted)
{
  /* Each point's Fitted line (the last one met, but a Follow Pen one over one that isn't: only it turns by the point's
   * lean, which the other's stamps don't read), and whether a line of another engine uses it. */
  std::vector<int> owner(drawing.points.size(), -1);
  std::vector<char> shared(drawing.points.size(), 0);
  for (size_t s = 0; s < drawing.shapes.size(); s++) {
    const Shape &shape = drawing.shapes[s];
    if (!shape.has_outline) {
      continue;
    }
    const bool is_fitted = s < fitted.size() && fitted[s];
    for (const ShapeEdge &e : shape.edges) {
      if (e.curve < 0 || size_t(e.curve) >= drawing.curves.size()) {
        continue;
      }
      int from = -1, to = -1;
      curve_segment_points(drawing.curves[size_t(e.curve)], e.segment, &from, &to);
      for (const int i : {from, to}) {
        if (i < 0 || size_t(i) >= drawing.points.size()) {
          continue;
        }
        if (is_fitted && (owner[size_t(i)] < 0 || shape.style.brush.draw_follow_pen ||
                          !drawing.shapes[size_t(owner[size_t(i)])].style.brush.draw_follow_pen))
        {
          owner[size_t(i)] = int(s);
        }
        else {
          shared[size_t(i)] = 1;
        }
      }
    }
  }
  for (size_t i = 0; i < drawing.points.size(); i++) {
    if (owner[i] < 0 || shared[i]) {
      continue;
    }
    const BrushSettings &b = drawing.shapes[size_t(owner[i])].style.brush;
    MeshPoint &p = drawing.points[i];
    /* Its width (the pen's pressure, tilt, speed, nib and the tapers in it) is its size, whatever the dynamics: its
     * radius, which the line's stamps are sized by, with the size fixed at its own. */
    p.size_fixed = true;
    if (b.draw_flow_pressure > 0.0f && !p.flow_fixed) {
      p.flow_scale *= 1.0f - std::clamp(b.draw_flow_pressure, 0.0f, 1.0f) * (1.0f - std::clamp(p.pressure, 0.0f, 1.0f));
      p.flow_fixed = true;
    }
    /* Follow Pen turned its stamps by amount times the lean plus the offset: the lean, for the same turn (the turn
     * past the offset the nearest way round, and kept to what a file holds, so it reads back as it is). */
    const float offset = b.draw_pen_offset * PI / 180.0f;
    p.azimuth = std::clamp(b.draw_follow_pen && b.draw_pen_amount > 0.0f ?
                               wrap_turn(p.stamp_turn - offset) / b.draw_pen_amount :
                               p.stamp_turn,
                           -MESH_POINT_AZIMUTH_MOST, MESH_POINT_AZIMUTH_MOST);
    /* Its opacity holds what the pen did to it already: the dynamics see a full, upright, slow pen. */
    p.pressure = 1.0f;
    /* Upright, but leaning the least there is where Follow Pen turned it, so its turn (an offset's too, a mouse's
     * included) is still made (raster_traced.cc's pen_turn turns only a leaning pen). */
    p.tilt = b.draw_follow_pen ? FITTED_FOLLOW_LEAN : 0.0f;
    p.speed = 0.0f;
    p.stamp_turn = 0.0f;
    p.taper = 0.0f;
  }
  for (size_t s = 0; s < drawing.shapes.size() && s < fitted.size(); s++) {
    if (fitted[s]) {
      /* Its opacity's tapers are in its points' opacity too. */
      drawing.shapes[s].style.brush.dynamics[BrushDynamic::Opacity][BrushInput::Taper] = BrushInputDynamics();
    }
  }
}

void brush_settings_clamp_shared(BrushSettings &b)
{
  const auto finite = [](float &v, float lo, float hi, float otherwise) {
    v = std::isfinite(v) ? std::clamp(v, lo, hi) : otherwise;
  };
  b.anti_alias = std::isfinite(b.anti_alias) ? std::clamp(b.anti_alias, 0.0f, BRUSH_EDGE_MOST) : 1.6f;
  b.min_width = std::isfinite(b.min_width) ? std::clamp(b.min_width, 0.0f, BRUSH_MIN_WIDTH_MOST) : 0.0f;
  b.stabilize_window = std::clamp(b.stabilize_window, 0, 100);
  b.post_correction = std::clamp(b.post_correction, 0, 100);
  b.stabilize_settle = std::clamp(b.stabilize_settle, 0, 100);
  b.wobble_filter = std::clamp(b.wobble_filter, 0, 100);
  b.wobble_expression = std::clamp(b.wobble_expression, 0, 100);
  b.stabilize_by_speed = std::clamp(b.stabilize_by_speed, 0, 2);
  for (int w = 0; w < BRUSH_DYNAMIC_COUNT; w++) {
    for (int i = 0; i < BRUSH_INPUT_COUNT; i++) {
      BrushInputDynamics &d = b.dynamics.of[size_t(w)].inputs[size_t(i)];
      finite(d.min, -BRUSH_INPUT_MOST, BRUSH_INPUT_MOST, 0.0f);
      finite(d.max, -BRUSH_INPUT_MOST, BRUSH_INPUT_MOST, 1.0f);
      brush_falloff_curve_clamp(d.curve);
    }
  }
  b.blend = std::clamp(b.blend, 0, BRUSH_BLEND_COUNT - 1);
  finite(b.sub_color, 0.0f, 1.0f, 0.0f);
  b.grain_mode = std::clamp(b.grain_mode, 0, BRUSH_GRAIN_MODE_COUNT - 1);
  finite(b.grain_brightness, -1.0f, 1.0f, 0.0f);
  b.color_target = std::clamp(b.color_target, 0, int(BrushColorTarget::MainAlone));
  finite(b.line_hue_drift, 0.0f, 2.0f, 0.0f);
  for (float *v : {&b.line_sat_drift, &b.line_val_drift, &b.line_layer_color}) {
    finite(*v, 0.0f, 1.0f, 0.0f);
  }
  b.tip_order = std::clamp(b.tip_order, 0, BRUSH_TIP_ORDER_COUNT - 1);
  if (b.tip_order == int(BrushTipOrder::OnceHoldLast)) {
    b.tip_order = int(BrushTipOrder::HoldLast);
  }
  /* random_order is the older In Turn or Random: whichever of those two the order is follows it. */
  if (b.tip_order == int(BrushTipOrder::InTurn) || b.tip_order == int(BrushTipOrder::Random)) {
    b.tip_order = int(b.random_order ? BrushTipOrder::Random : BrushTipOrder::InTurn);
  }
  else {
    b.random_order = false;
  }
  for (auto [mode, flip] : {std::pair{&b.flip_x_mode, &b.flip_x}, std::pair{&b.flip_y_mode, &b.flip_y}}) {
    *mode = std::clamp(*mode, 0, int(BrushFlip::Alternate));
    if (*mode == int(BrushFlip::Off) || *mode == int(BrushFlip::Always)) {
      *mode = int(*flip ? BrushFlip::Always : BrushFlip::Off);
    }
    else {
      *flip = false;
    }
  }
  /* As a file holds them. */
  finite(b.spacing, 0.001f, FLT_MAX, 0.25f);
  finite(b.roundness, 0.01f, BRUSH_ROUNDNESS_MOST, 1.0f);
  finite(b.size_jitter, 0.0f, 1.0f, 0.0f);
  finite(b.roundness_jitter, 0.0f, 1.0f, 0.0f);
  finite(b.scatter, 0.0f, BRUSH_SCATTER_MOST, 0.0f);
  b.count = std::clamp(b.count, 1, BRUSH_COUNT_MOST);
  finite(b.count_jitter, 0.0f, 1.0f, 0.0f);
  finite(b.opacity_jitter, 0.0f, 1.0f, 0.0f);
  b.tip_color = std::clamp(b.tip_color, 0, BRUSH_TIP_COLOR_COUNT - 1);
  b.tip_image_mode = std::clamp(b.tip_image_mode, 0, BRUSH_TIP_IMAGE_MODE_COUNT - 1);
  finite(b.spray_bias, -1.0f, 1.0f, 0.0f);
  b.dual_mode = std::clamp(b.dual_mode, 0, BRUSH_DUAL_MODE_COUNT - 1);
  if (b.dual.tip.size() > size_t(BRUSH_LAYERS_MOST - 1)) {
    b.dual.tip.resize(size_t(BRUSH_LAYERS_MOST - 1));
  }
  b.layer_affects = std::clamp(b.layer_affects, 0, BRUSH_LAYER_AFFECTS_COUNT - 1);
  b.layer_color_from = std::clamp(b.layer_color_from, 0, 1);
  b.layer_opacity = std::isfinite(b.layer_opacity) ? std::clamp(b.layer_opacity, 0.0f, 1.0f) : 1.0f;
  for (float *c : {&b.layer_color_r, &b.layer_color_g, &b.layer_color_b}) {
    finite(*c, 0.0f, 1.0f, 1.0f);
  }
  finite(b.layer_color_strength, 0.0f, 1.0f, 1.0f);
  b.layer_color_blend = std::clamp(b.layer_color_blend, 0, BRUSH_LAYER_COLOR_BLEND_COUNT - 1);
  for (BrushSettings &tip : b.dual.tip) {
    /* A dual tip has no dual tip of its own. */
    tip.dual.tip.clear();
    /* Saved without its share of the brush's size (a dual tip, or a layer from before Scale With Brush Size): the
     * share its size was of the brush's, which is how it was drawn. */
    if (!std::isfinite(tip.layer_scale) || tip.layer_scale < 0.0f) {
      tip.layer_scale = b.draw_size > 0.0f ? tip.draw_size / b.draw_size : 0.5f;
    }
    tip.layer_scale = std::clamp(tip.layer_scale, 0.0f, BRUSH_LAYER_SCALE_MOST);
    brush_settings_clamp(tip);
  }
  b.taper_kind = std::clamp(b.taper_kind, 0, int(BrushTaperKind::Share));
  finite(b.taper_start_length, 0.0f, 100.0f, 0.0f);
  finite(b.taper_end_length, 0.0f, 100.0f, 0.0f);
  finite(b.taper_start_share, 0.0f, 1.0f, 0.0f);
  finite(b.taper_end_share, 0.0f, 1.0f, 0.0f);
  b.anim_middle = int(brush_anim_stamps(b));
  finite(b.anim_follow, 0.0f, 1.0f, 1.0f);
  b.anim_from = std::clamp(b.anim_from, 0, int(BrushAnimFrom::Middle));
  b.anim_ends = std::clamp(b.anim_ends, 0, int(BrushAnimEnds::Grow));
  finite(b.stretch_length, BRUSH_STRETCH_LENGTH_LEAST, BRUSH_STRETCH_LENGTH_MOST, 1.0f);
  b.grain_place = std::clamp(b.grain_place, 0, BRUSH_GRAIN_PLACE_COUNT - 1);
  b.boil_mode = std::clamp(b.boil_mode, 0, int(BrushBoil::WhileMoving));
  b.boil_every = std::clamp(b.boil_every, 1, BOIL_EVERY_MOST);
  b.boil_variants = std::clamp(b.boil_variants, 0, BOIL_VARIANTS_MOST);
  finite(b.boil_amount, 0.0f, 1.0f, 1.0f);
  finite(b.boil_shift, 0.0f, 1.0f, 0.15f);
  b.boil_seed = std::clamp(b.boil_seed, 0, 9999);
}

float proportional_weight(ProportionalFalloff falloff, float distance, float size, int point)
{
  if (distance <= 0.0f) {
    return 1.0f;
  }
  if (!(distance < size)) {
    return 0.0f;
  }
  /* 1 at the selection, 0 at the edge of the size. */
  const float d = 1.0f - distance / size;
  switch (falloff) {
    case ProportionalFalloff::Smooth:
      return 3.0f * d * d - 2.0f * d * d * d;
    case ProportionalFalloff::Sphere:
      return std::sqrt(std::max(0.0f, 2.0f * d - d * d));
    case ProportionalFalloff::Root:
      return std::sqrt(d);
    case ProportionalFalloff::InverseSquare:
      return d * (2.0f - d);
    case ProportionalFalloff::Sharp:
      return d * d;
    case ProportionalFalloff::Linear:
      return d;
    case ProportionalFalloff::Constant:
      return 1.0f;
    case ProportionalFalloff::Random: {
      /* The same amount for a point every time (a hash of its index). */
      uint32_t x = uint32_t(point) * 2654435761u + 0x9e3779b9u;
      x ^= x >> 16;
      x *= 0x7feb352du;
      x ^= x >> 15;
      x *= 0x846ca68bu;
      x ^= x >> 16;
      return float(x >> 8) / float(1u << 24) * d;
    }
  }
  return d;
}

}  // namespace oanim

namespace oanim {

bool symmetrize_near_pair(float2 a, float2 b, float axis, float threshold)
{
  const float ax = a.x - axis, bx = b.x - axis;
  if ((ax > 0.0f) == (bx > 0.0f) || ax == 0.0f || bx == 0.0f) {
    return false;
  }
  const float d = distance(float2(-ax, a.y), float2(bx, b.y));
  return d <= threshold && d < std::fabs(ax) + std::fabs(bx);
}

SymmetrizeResult drawing_symmetrize(VectorDrawing &drawing, bool right_to_left, float threshold, bool setup_frame,
                                    const std::map<uint64_t, uint64_t> *weight_flip, const SymmetrizeMatch *match,
                                    const std::vector<bool> *gives)
{
  SymmetrizeResult result;
  const auto skin = [&](int i) {
    return match && size_t(i) < match->skins.size() ? match->skins[size_t(i)] : Transform2D();
  };
  /* Matching the shape: where each point shows, before anything moves. */
  std::vector<float2> shown;
  if (match) {
    for (int i = 0; i < int(drawing.points.size()); i++) {
      shown.push_back(skin(i).apply(drawing.points[i].pos));
    }
  }
  const auto place = [&](int i) {
    return match ? shown[size_t(i)] : setup_frame ? drawing.points[i].pos : point_setup_pos(drawing.points[i]);
  };
  float axis = match ? match->axis : 0.0f;
  if (match && match->middle) {
    float lo = std::numeric_limits<float>::max(), hi = -lo;
    for (int i = 0; i < int(drawing.points.size()); i++) {
      if (drawing.points[i].selected) {
        lo = std::min(lo, shown[size_t(i)].x);
        hi = std::max(hi, shown[size_t(i)].x);
      }
    }
    axis = lo <= hi ? (lo + hi) * 0.5f : 0.0f;
  }
  const auto across = [&](float2 p) { return float2(2.0f * axis - p.x, p.y); };
  const auto handle_shown = [&](int i, float2 h) { return match ? skin(i).apply_vector(h) : h; };
  const auto handle_stored = [&](int i, float2 h) { return match ? skin(i).inverted().apply_vector(h) : h; };
  const float thr = std::max(threshold, 0.0f);
  std::vector<int> right, left, centre;
  for (int i = 0; i < int(drawing.points.size()); i++) {
    if (!drawing.points[i].selected) {
      continue;
    }
    const float x = place(i).x - axis;
    (x > thr ? right : x < -thr ? left : centre).push_back(i);
  }
  struct Candidate {
    float d;
    int r, l;
  };
  /* Each right point against each left one, the nearest reflection first. */
  const auto nearest_first = [&](const std::vector<int> &rs, const std::vector<int> &ls) {
    std::vector<Candidate> candidates;
    for (const int r : rs) {
      for (const int l : ls) {
        candidates.push_back({distance(across(place(r)), place(l)), r, l});
      }
    }
    std::sort(candidates.begin(), candidates.end(), [](const Candidate &a, const Candidate &b) { return a.d < b.d; });
    return candidates;
  };
  /* A point the threshold counts as on the axis goes back to its side when it has a partner there. The points off the
   * axis are in this too, or one could take the partner of another. */
  if (!centre.empty()) {
    std::vector<int> rs = right, ls = left;
    const auto is_centre = [&](int i) { return std::find(centre.begin(), centre.end(), i) != centre.end(); };
    for (const int c : centre) {
      if (place(c).x != axis) {
        (place(c).x > axis ? rs : ls).push_back(c);
      }
    }
    std::set<int> partnered;
    for (const Candidate &c : nearest_first(rs, ls)) {
      if (!partnered.count(c.r) && !partnered.count(c.l) &&
          ((!is_centre(c.r) && !is_centre(c.l)) || symmetrize_near_pair(place(c.r), place(c.l), axis, thr)))
      {
        partnered.insert(c.r);
        partnered.insert(c.l);
      }
    }
    for (const int c : centre) {
      if (partnered.count(c)) {
        (place(c).x > axis ? right : left).push_back(c);
      }
    }
    centre.erase(std::remove_if(centre.begin(), centre.end(), [&](int c) { return partnered.count(c) > 0; }),
                 centre.end());
  }
  result.right = int(right.size());
  result.left = int(left.size());
  result.centre = int(centre.size());
  std::set<int> used;
  std::vector<std::pair<int, int>> pairs;
  /* Matching the shape: a line mirrored onto itself runs backwards, so a curve's two sides pair from opposite ends (a
   * closed one's from where they fit best). The nearest first could cross them: the points would mirror, the line
   * through them wouldn't. */
  if (match) {
    const auto on = [](const std::vector<int> &side, int point) {
      return std::find(side.begin(), side.end(), point) != side.end();
    };
    for (const Curve &curve : drawing.curves) {
      std::vector<int> r, l;
      for (const CurvePoint &cp : curve.points) {
        if (used.count(cp.point) || on(r, cp.point) || on(l, cp.point)) {
          continue;
        }
        if (on(right, cp.point)) {
          r.push_back(cp.point);
        }
        else if (on(left, cp.point)) {
          l.push_back(cp.point);
        }
      }
      const int n = int(r.size());
      if (n == 0 || n != int(l.size())) {
        continue;
      }
      int start = 0;
      float least = std::numeric_limits<float>::max();
      for (int s = 0; s < (curve.closed ? n : 1); s++) {
        float d = 0.0f;
        for (int i = 0; i < n; i++) {
          d += distance(across(place(r[size_t((s + i) % n)])), place(l[size_t(n - 1 - i)]));
        }
        if (d < least) {
          least = d;
          start = s;
        }
      }
      for (int i = 0; i < n; i++) {
        const int a = r[size_t((start + i) % n)], b = l[size_t(n - 1 - i)];
        used.insert(a);
        used.insert(b);
        pairs.push_back({a, b});
      }
    }
  }
  /* Pairs: the nearest reflection first, each point used once. */
  for (const Candidate &c : nearest_first(right, left)) {
    if (!used.count(c.r) && !used.count(c.l)) {
      used.insert(c.r);
      used.insert(c.l);
      pairs.push_back({c.r, c.l});
    }
  }
  if (right.size() != left.size() || (pairs.empty() && centre.empty())) {
    for (const int i : right) {
      if (!used.count(i)) {
        result.unmatched.push_back(i);
      }
    }
    for (const int i : left) {
      if (!used.count(i)) {
        result.unmatched.push_back(i);
      }
    }
    return result;
  }

  /* Every handle involved is stored, so it can be copied and set. */
  std::set<int> involved(centre.begin(), centre.end());
  for (const auto &[r, l] : pairs) {
    involved.insert(r);
    involved.insert(l);
  }
  for (Curve &curve : drawing.curves) {
    for (int i = 0; i < int(curve.points.size()); i++) {
      if (involved.count(curve.points[i].point)) {
        own_handles(drawing, curve, i);
      }
    }
  }
  /* The next point along a curve that a handle reaches. -1 past a line's end. */
  const auto neighbour = [&](const Curve &curve, int i, int dir) {
    const int n = int(curve.points.size());
    const int k = i + dir;
    if (n < 2 || (!curve.closed && (k < 0 || k >= n))) {
      return -1;
    }
    return curve.points[(k % n + n) % n].point;
  };
  struct HandleOf {
    CurvePoint *curve_point;
    bool out;
    /* The point it reaches for. */
    int faces;
    float2 &handle() const
    {
      return out ? curve_point->handle_out : curve_point->handle_in;
    }
  };
  /* A point's handles, on every curve through it: a welded point has some on each. A line's end has none past it. */
  const auto handles_of = [&](int point) {
    std::vector<HandleOf> handles;
    for (int c = 0; c < int(drawing.curves.size()); c++) {
      Curve &curve = drawing.curves[size_t(c)];
      const int n = int(curve.points.size());
      for (int i = 0; i < n; i++) {
        if (curve.points[i].point == point) {
          const int before = neighbour(curve, i, -1), after = neighbour(curve, i, 1);
          if (before >= 0) {
            handles.push_back({&curve.points[i], false, before});
          }
          if (after >= 0) {
            handles.push_back({&curve.points[i], true, after});
          }
        }
      }
    }
    return handles;
  };
  /* Which handle of `to` each one of `from` lands on, by what they face: its partner, else the point nearest its
   * reflection, the nearest first and each handle used once. Where everything was before anything moves. */
  std::map<int, int> partner;
  for (const auto &[r, l] : pairs) {
    partner[r] = l;
    partner[l] = r;
  }
  std::vector<float2> before;
  for (int i = 0; i < int(drawing.points.size()); i++) {
    before.push_back(place(i));
  }
  const auto gap = [&](int a, int b) {
    const auto it = partner.find(a);
    return it != partner.end() && it->second == b ? 0.0f : distance(across(before[size_t(a)]), before[size_t(b)]);
  };
  struct HandleMatch {
    HandleOf source, image;
  };
  const auto match_handles = [&](const std::vector<HandleOf> &from, const std::vector<HandleOf> &to) {
    struct Fit {
      float d;
      size_t from, to;
    };
    std::vector<Fit> fits;
    for (size_t f = 0; f < from.size(); f++) {
      for (size_t t = 0; t < to.size(); t++) {
        fits.push_back({gap(from[f].faces, to[t].faces), f, t});
      }
    }
    std::stable_sort(fits.begin(), fits.end(), [](const Fit &a, const Fit &b) { return a.d < b.d; });
    std::vector<HandleMatch> matched;
    std::set<size_t> used_from, used_to;
    for (const Fit &fit : fits) {
      if (!used_from.count(fit.from) && !used_to.count(fit.to)) {
        used_from.insert(fit.from);
        used_to.insert(fit.to);
        const HandleOf &source = from[fit.from], &image = to[fit.to];
        matched.push_back({source, image});
      }
    }
    return matched;
  };

  for (const auto &[r, l] : pairs) {
    const bool right_gives = gives && (*gives)[size_t(r)] != (*gives)[size_t(l)] ? (*gives)[size_t(r)] : right_to_left;
    const int src = right_gives ? r : l, dst = right_gives ? l : r;
    result.copied.push_back({src, dst});
    /* The copy's two handles stay in line only if they came from a pair in line. */
    std::map<const CurvePoint *, const CurvePoint *> given;
    for (const auto &[source, image] : match_handles(handles_of(src), handles_of(dst))) {
      const CurvePoint &from = *source.curve_point;
      CurvePoint &to = *image.curve_point;
      image.handle() = handle_stored(dst, reflect2(handle_shown(src, source.handle()), true, false));
      (image.out ? to.weight_out : to.weight_in) = source.out ? from.weight_out : from.weight_in;
      (image.out ? to.offset_out : to.offset_in) = -(source.out ? from.offset_out : from.offset_in);
      to.curvature = from.curvature;
      const auto [it, first] = given.try_emplace(&to, &from);
      to.aligned = from.aligned && (first || it->second == &from);
      to.handles_set = true;
    }
    MeshPoint &to = drawing.points[dst];
    const MeshPoint &from = drawing.points[src];
    if (match) {
      to.pos = skin(dst).inverted().apply(across(shown[size_t(src)]));
    }
    else if (setup_frame) {
      to.pos = reflect2(from.pos, true, false);
    }
    else {
      to.pos = point_setup_pos(to) + reflect2(from.pos - point_setup_pos(from), true, false);
    }
    to.radius = from.radius;
    to.opacity = from.opacity;
    to.pressure = from.pressure;
    to.tilt = from.tilt;
    to.speed = from.speed;
    to.taper = from.taper;
    to.size_scale = from.size_scale;
    to.flow_scale = from.flow_scale;
    to.size_fixed = from.size_fixed;
    to.flow_fixed = from.flow_fixed;
    to.added = from.added;
    /* The pen's direction as seen in the mirror. */
    to.azimuth = PI - from.azimuth;
    if (weight_flip) {
      to.weights = from.weights;
      for (BoneWeight &w : to.weights) {
        if (const auto it = weight_flip->find(w.bone); it != weight_flip->end()) {
          w.bone = it->second;
        }
      }
    }
  }

  /* The axis's own points: on it, their handles mirroring each other (flat when within 10 degrees
   * of flat). */
  const float nearly_flat = std::tan(10.0f * PI / 180.0f);
  for (const int c : centre) {
    MeshPoint &p = drawing.points[c];
    if (match) {
      p.pos = skin(c).inverted().apply(float2(axis, shown[size_t(c)].y));
    }
    else {
      p.pos.x = setup_frame ? 0.0f : point_setup_pos(p).x;
    }
    /* Handles going each way, on any of its curves: the source side's set their images. */
    std::vector<HandleOf> sources, images;
    for (const HandleOf &handle : handles_of(c)) {
      if (!handle.curve_point->handles_set) {
        continue;
      }
      float2 h = handle_shown(c, handle.handle());
      if (std::fabs(h.y) <= nearly_flat * std::fabs(h.x)) {
        h.y = 0.0f;
      }
      handle.handle() = handle_stored(c, h);
      if (std::fabs(h.x) > 1e-9f) {
        ((h.x > 0.0f) == right_to_left ? sources : images).push_back(handle);
      }
    }
    for (const auto &[source, image] : match_handles(sources, images)) {
      image.handle() = handle_stored(c, reflect2(handle_shown(c, source.handle()), true, false));
    }
    /* A smooth point whose handles now make a V across the axis is a corner: left aligned, the next drag of one
     * handle would swing the other into line, off the mirror image. */
    for (const HandleOf &handle : handles_of(c)) {
      CurvePoint &cp = *handle.curve_point;
      const float in_len = length(cp.handle_in), out_len = length(cp.handle_out);
      if (cp.aligned && cp.handles_set && in_len > 1e-9f && out_len > 1e-9f &&
          dot(cp.handle_in, cp.handle_out) > -0.9999f * in_len * out_len)
      {
        cp.aligned = false;
      }
    }
  }
  result.centre_points = centre;
  /* The shapes on the copied side give their looks to their images. */
  if (!match) {
    std::map<int, int> image;
    for (const auto &[src, dst] : result.copied) {
      image[src] = dst;
    }
    for (const int c : centre) {
      image[c] = c;
    }
    drawing_copy_shape_looks(drawing, drawing, image);
  }
  result.done = true;
  return result;
}

int drawing_copy_shape_looks(const VectorDrawing &from, VectorDrawing &to, const std::map<int, int> &image)
{
  const auto point_set = [](const VectorDrawing &d, const Shape &shape) {
    std::vector<int> points = shape_points(d, shape);
    std::sort(points.begin(), points.end());
    points.erase(std::unique(points.begin(), points.end()), points.end());
    return points;
  };
  /* Worked out first, then set, as `from` and `to` may be the same drawing. */
  std::vector<std::pair<int, Shape>> looks;
  for (int s = 0; s < int(from.shapes.size()); s++) {
    std::vector<int> mapped;
    bool all = true;
    for (const int p : point_set(from, from.shapes[s])) {
      const auto it = image.find(p);
      all = all && it != image.end();
      if (all) {
        mapped.push_back(it->second);
      }
    }
    if (!all || mapped.empty()) {
      continue;
    }
    std::sort(mapped.begin(), mapped.end());
    mapped.erase(std::unique(mapped.begin(), mapped.end()), mapped.end());
    for (int t = 0; t < int(to.shapes.size()); t++) {
      if ((&from == &to && t == s) || point_set(to, to.shapes[t]) != mapped) {
        continue;
      }
      looks.push_back({t, from.shapes[s]});
    }
  }
  for (const auto &[t, look] : looks) {
    Shape &shape = to.shapes[t];
    shape.has_fill = look.has_fill;
    shape.has_outline = look.has_outline;
    shape.style = look.style;
    shape_color_keys_copy(shape, look);
    shape.material = look.material;
    shape.material_last = look.material_last;
  }
  return int(looks.size());
}

}  // namespace oanim

namespace oanim {

void drawing_mirror_setup_x(VectorDrawing &drawing)
{
  const auto flip = [](float2 v) { return float2(-v.x, v.y); };
  for (MeshPoint &p : drawing.points) {
    /* From what shows on the setup frame. */
    p.pos = flip(p.pos);
    p.setup_pos = p.pos;
    p.transform = {};
    p.pos_keys = Channel<float2>::traced_place();
    p.radius_keys = {};
    p.selected = false;
  }
  for (Curve &curve : drawing.curves) {
    for (CurvePoint &cp : curve.points) {
      /* Handles not stored yet follow the (flipped) neighbours by themselves. */
      if (cp.handles_set) {
        cp.handle_in = flip(cp.handle_in);
        cp.handle_out = flip(cp.handle_out);
        cp.setup_in = cp.handle_in;
        cp.setup_out = cp.handle_out;
      }
      cp.offset_in = -cp.offset_in;
      cp.offset_out = -cp.offset_out;
      cp.change_in = {};
      cp.change_out = {};
      cp.curvature_keys = {};
      cp.handle_in_keys = {};
      cp.handle_out_keys = {};
      cp.select_in = cp.select_out = false;
    }
  }
}

/* ---------------------------------------------------------------------------------
 * Slide (G G)
 */

namespace {

/* A curve's line as it was before the slide: segment k runs from u = k to u = k + 1. */
struct SlidePath {
  std::vector<std::array<float2, 4>> segments;
  bool closed = false;

  int count() const { return int(segments.size()); }
  /* The segment u falls in and how far along it. `end`: a whole u is the end of the segment
   * before it rather than the start of the next. */
  int locate(float u, bool end, float *r_t) const
  {
    const int n = count();
    if (closed) {
      u = std::fmod(u, float(n));
      if (u < 0.0f) {
        u += float(n);
      }
    }
    int k = int(std::floor(u));
    if (end && float(k) == u) {
      k -= 1;
    }
    if (closed) {
      k = (k % n + n) % n;
      float t = u - std::floor(u);
      if (end && t == 0.0f) {
        t = 1.0f;
      }
      *r_t = t;
      return k;
    }
    k = std::clamp(k, 0, n - 1);
    *r_t = std::clamp(u - float(k), 0.0f, 1.0f);
    return k;
  }
  float2 eval(float u) const
  {
    float t;
    const int k = locate(u, false, &t);
    return bezier_eval(segments[k].data(), t);
  }
  /* Which way the line runs at u, coming in (`end`) or going out. */
  float2 tangent(float u, bool end) const
  {
    float t;
    const std::array<float2, 4> &c = segments[locate(u, end, &t)];
    const float s = 1.0f - t;
    float2 d = (c[1] - c[0]) * (3.0f * s * s) + (c[2] - c[1]) * (6.0f * s * t) + (c[3] - c[2]) * (3.0f * t * t);
    if (dot(d, d) < 1e-14f) {
      /* A handle of no length: the line leaves toward the far handle. */
      d = t < 0.5f ? (c[2] - c[0]) : (c[3] - c[1]);
      if (dot(d, d) < 1e-14f) {
        d = c[3] - c[0];
      }
    }
    return normalize(d);
  }
};

/* The Bezier that best follows the old line from ua to ub (ua < ub): exactly the piece of it where
 * both lie in one old segment, else a least-squares fit with the line's own directions at the
 * ends (Schneider's curve fitting). */
void slide_fit(const SlidePath &path, float ua, float ub, float2 r_ctrl[4])
{
  const float2 a = path.eval(ua), b = path.eval(ub);
  float ta, tb;
  const int ka = path.locate(ua, false, &ta);
  const int kb = path.locate(ub, true, &tb);
  r_ctrl[0] = a;
  r_ctrl[3] = b;
  if (ka == kb && ta <= tb) {
    /* A piece of one cubic is a cubic: its handles are a third of its span of the derivative. */
    const std::array<float2, 4> &c = path.segments[ka];
    const auto deriv = [&](float t) {
      const float s = 1.0f - t;
      return (c[1] - c[0]) * (3.0f * s * s) + (c[2] - c[1]) * (6.0f * s * t) + (c[3] - c[2]) * (3.0f * t * t);
    };
    const float span = (tb - ta) / 3.0f;
    r_ctrl[1] = a + deriv(ta) * span;
    r_ctrl[2] = b - deriv(tb) * span;
    return;
  }
  const float2 out = path.tangent(ua, false);
  const float2 in = path.tangent(ub, true) * -1.0f;
  /* Samples of the old line, given parameters by how far along it they are. */
  std::vector<float2> samples;
  const int steps = std::max(8, int(std::ceil((ub - ua) * 16.0f)));
  for (int i = 0; i <= steps; i++) {
    samples.push_back(path.eval(ua + (ub - ua) * float(i) / float(steps)));
  }
  std::vector<float> along(samples.size(), 0.0f);
  for (size_t i = 1; i < samples.size(); i++) {
    along[i] = along[i - 1] + distance(samples[i], samples[i - 1]);
  }
  const float total = along.back();
  const float chord = distance(a, b);
  float alpha_a = chord / 3.0f, alpha_b = chord / 3.0f;
  std::vector<float> params(samples.size());
  for (size_t i = 0; i < samples.size(); i++) {
    params[i] = total > 1e-9f ? along[i] / total : 0.0f;
  }
  /* Fit, then move each sample's parameter to its nearest place on the fit (one Newton step) and
   * fit again: chord lengths alone leave the handles a little off on a long bend. */
  for (int pass = 0; pass < 5 && total > 1e-9f; pass++) {
    double c00 = 0.0, c01 = 0.0, c11 = 0.0, x0 = 0.0, x1 = 0.0;
    for (size_t i = 0; i < samples.size(); i++) {
      const float t = params[i], s = 1.0f - t;
      const float b0 = s * s * s, b1 = 3.0f * s * s * t, b2 = 3.0f * s * t * t, b3 = t * t * t;
      const float2 A1 = out * b1, A2 = in * b2;
      const float2 rest = samples[i] - (a * (b0 + b1) + b * (b2 + b3));
      c00 += dot(A1, A1);
      c01 += dot(A1, A2);
      c11 += dot(A2, A2);
      x0 += dot(rest, A1);
      x1 += dot(rest, A2);
    }
    const double det = c00 * c11 - c01 * c01;
    if (std::abs(det) > 1e-18) {
      const double fa = (x0 * c11 - c01 * x1) / det, fb = (c00 * x1 - c01 * x0) / det;
      /* A handle backwards or nearly none is no fit; the plain third of the chord is safer. */
      if (fa > 1e-4 * chord && fb > 1e-4 * chord) {
        alpha_a = float(fa);
        alpha_b = float(fb);
      }
      else {
        break;
      }
    }
    const float2 c[4] = {a, a + out * alpha_a, b + in * alpha_b, b};
    for (size_t i = 1; i + 1 < samples.size(); i++) {
      const float t = params[i], s = 1.0f - t;
      const float2 q = bezier_eval(c, t) - samples[i];
      const float2 d1 = (c[1] - c[0]) * (3.0f * s * s) + (c[2] - c[1]) * (6.0f * s * t) + (c[3] - c[2]) * (3.0f * t * t);
      const float2 d2 = (c[2] - c[1] * 2.0f + c[0]) * (6.0f * s) + (c[3] - c[2] * 2.0f + c[1]) * (6.0f * t);
      const float den = dot(d1, d1) + dot(q, d2);
      if (std::abs(den) > 1e-12f) {
        params[i] = std::clamp(t - dot(q, d1) / den, 0.0f, 1.0f);
      }
    }
  }
  r_ctrl[1] = a + out * alpha_a;
  r_ctrl[2] = b + in * alpha_b;
}

}  // namespace

int drawing_slide_points(VectorDrawing &drawing, const std::vector<int> &points, float factor)
{
  factor = std::clamp(factor, -0.999f, 0.999f);
  std::vector<bool> sliding(drawing.points.size(), false);
  for (const int p : points) {
    if (p >= 0 && p < int(drawing.points.size())) {
      sliding[p] = true;
    }
  }
  /* A point on two curves slides along the first. */
  std::vector<bool> taken(drawing.points.size(), false);
  int moved = 0;
  for (Curve &curve : drawing.curves) {
    const int n = int(curve.points.size());
    const int segs = curve.segment_count();
    if (segs < 1) {
      continue;
    }
    std::vector<int> here;
    for (int i = 0; i < n; i++) {
      const int p = curve.points[i].point;
      if (sliding[p] && !taken[p]) {
        here.push_back(i);
      }
    }
    if (here.empty()) {
      continue;
    }
    for (int i = 0; i < n; i++) {
      own_handles(drawing, curve, i);
    }
    SlidePath path;
    path.closed = curve.closed;
    for (int k = 0; k < segs; k++) {
      std::array<float2, 4> c;
      curve_segment_bezier(drawing, curve, k, c.data());
      path.segments.push_back(c);
    }
    std::vector<float> u(n);
    std::vector<bool> slides(n, false);
    for (int i = 0; i < n; i++) {
      u[i] = float(i);
    }
    for (const int i : here) {
      taken[curve.points[i].point] = true;
      /* An open curve's end can only slide inward. */
      const float to = curve.closed ? float(i) + factor : std::clamp(float(i) + factor, 0.0f, float(n - 1));
      if (to != u[i]) {
        u[i] = to;
        slides[i] = true;
      }
    }
    /* Refit every segment next to a sliding point to the old line, then move the points. */
    std::vector<std::array<float2, 4>> fits(segs);
    std::vector<bool> refit(segs, false);
    for (int k = 0; k < segs; k++) {
      const int j = (k + 1) % n;
      if (!slides[k] && !slides[j]) {
        continue;
      }
      float ua = u[k], ub = u[j];
      if (curve.closed) {
        while (ub <= ua) {
          ub += float(n);
        }
        while (ub - ua > float(n)) {
          ub -= float(n);
        }
      }
      if (ub - ua < 1e-5f) {
        continue;
      }
      slide_fit(path, ua, ub, fits[k].data());
      refit[k] = true;
    }
    for (int i = 0; i < n; i++) {
      if (slides[i]) {
        drawing.points[curve.points[i].point].pos = path.eval(u[i]);
        moved++;
      }
    }
    for (int k = 0; k < segs; k++) {
      if (!refit[k]) {
        continue;
      }
      CurvePoint &from = curve.points[k];
      CurvePoint &to = curve.points[(k + 1) % n];
      from.handle_out = fits[k][1] - drawing.points[from.point].pos;
      to.handle_in = fits[k][2] - drawing.points[to.point].pos;
    }
  }
  return moved;
}

int drawing_slide_points_mirrored(VectorDrawing &drawing, const std::vector<int> &points, float factor)
{
  /* Paired before anything moves: a frame-by-frame drawing's points rest where they are. */
  const std::vector<MirrorPair> pairs = drawing_mirror_pairs(drawing, points, true);
  std::vector<int> image(drawing.points.size());
  for (size_t i = 0; i < image.size(); i++) {
    image[i] = drawing_find_mirror_point(drawing, int(i), true, false);
  }
  const VectorDrawing before = drawing;
  const int moved = drawing_slide_points(drawing, points, factor);
  if (moved == 0) {
    return moved;
  }
  std::set<int> done;
  for (const MirrorPair &m : pairs) {
    drawing.points[size_t(m.dst)].pos = reflect2(drawing.points[size_t(m.src)].pos, true, false);
    done.insert(m.dst);
  }
  /* Every handle the slide changed, onto the image's handle that reaches for the image of what it reaches for; a point
   * on the axis is its own image. Read from the slide's own result, so none is reflected twice. */
  const VectorDrawing slid = drawing;
  const auto image_of = [&](int p) { return p < 0 ? -1 : image[size_t(p)] >= 0 ? image[size_t(p)] : p; };
  const auto beside = [](const Curve &curve, int i, int dir) {
    const int n = int(curve.points.size()), k = i + dir;
    return !curve.closed && (k < 0 || k >= n) ? -1 : curve.points[size_t((k + n) % n)].point;
  };
  const std::set<int> sliding(points.begin(), points.end());
  for (size_t c = 0; c < slid.curves.size(); c++) {
    const Curve &curve = slid.curves[c];
    for (int i = 0; i < int(curve.points.size()); i++) {
      const CurvePoint &now = curve.points[size_t(i)], &was = before.curves[c].points[size_t(i)];
      for (const bool in : {true, false}) {
        const float2 handle = in ? now.handle_in : now.handle_out;
        const int toward = beside(curve, i, in ? -1 : 1);
        if (handle == (in ? was.handle_in : was.handle_out) || toward < 0) {
          continue;
        }
        const int at = image_of(now.point), to = image_of(toward);
        /* (An image sliding by itself has its own.) */
        if ((at == now.point && to == toward) || (sliding.count(at) && !done.count(at) && at != now.point)) {
          continue;
        }
        for (Curve &other : drawing.curves) {
          for (int j = 0; j < int(other.points.size()); j++) {
            CurvePoint &cp = other.points[size_t(j)];
            if (cp.point != at) {
              continue;
            }
            if (beside(other, j, -1) == to) {
              cp.handle_in = reflect2(handle, true, false);
              cp.handles_set = now.handles_set;
            }
            else if (beside(other, j, 1) == to) {
              cp.handle_out = reflect2(handle, true, false);
              cp.handles_set = now.handles_set;
            }
          }
        }
      }
    }
  }
  return moved;
}

/* ---------------------------------------------------------------------------------
 * Smooth Points
 */

namespace {

/* Where a point is on a curve: the points before and after it (-1 at an open end). */
struct SmoothSlot {
  int curve, index, prev, next;
};

std::vector<SmoothSlot> smooth_slots(const VectorDrawing &drawing)
{
  std::vector<SmoothSlot> slots;
  for (int c = 0; c < int(drawing.curves.size()); c++) {
    const Curve &curve = drawing.curves[c];
    std::vector<int> shown;
    for (int i = 0; i < int(curve.points.size()); i++) {
      shown.push_back(i);
    }
    const int n = int(shown.size());
    if (n < 2) {
      continue;
    }
    for (int k = 0; k < n; k++) {
      int prev = k > 0 ? shown[k - 1] : (curve.closed ? shown[n - 1] : -1);
      int next = k + 1 < n ? shown[k + 1] : (curve.closed ? shown[0] : -1);
      slots.push_back({c, shown[k], prev, next});
    }
  }
  return slots;
}

}  // namespace

int drawing_smooth_points(VectorDrawing &drawing, const SmoothPointsSettings &s)
{
  const float factor = std::clamp(s.factor, 0.0f, 1.0f);
  const int repeat = std::clamp(s.repeat, 1, 1000);
  const int np = int(drawing.points.size());
  for (Curve &curve : drawing.curves) {
    for (int i = 0; i < int(curve.points.size()); i++) {
      own_handles(drawing, curve, i);
    }
  }
  const std::vector<SmoothSlot> slots = smooth_slots(drawing);
  /* Each point's neighbours along every curve it is on (a welded point averages them all, as a mesh
   * vertex does), and whether it ends an open curve. */
  std::vector<std::vector<int>> around(np);
  std::vector<bool> end(np, false);
  for (const SmoothSlot &slot : slots) {
    const Curve &curve = drawing.curves[slot.curve];
    const int p = curve.points[slot.index].point;
    for (const int j : {slot.prev, slot.next}) {
      if (j >= 0) {
        around[p].push_back(curve.points[j].point);
      }
      else {
        end[p] = true;
      }
    }
  }
  std::vector<bool> moves(np, false);
  int count = 0;
  for (int p = 0; p < np; p++) {
    const MeshPoint &mp = drawing.points[p];
    moves[p] = mp.selected && !around[p].empty() && (s.ends || !end[p]);
    count += moves[p];
  }
  if (count == 0) {
    return 0;
  }
  /* One Laplacian step: each point `amount` of the way to its neighbours' middle (negative: away,
   * Taubin's inflating step, so Keep Shape doesn't shrink a shape). */
  const auto step = [&](float amount) {
    const std::vector<MeshPoint> was = drawing.points;
    for (int p = 0; p < np; p++) {
      if (!moves[p]) {
        continue;
      }
      float2 mid;
      float radius = 0.0f;
      for (const int q : around[p]) {
        mid += was[q].pos;
        radius += was[q].radius;
      }
      mid = mid / float(around[p].size());
      radius /= float(around[p].size());
      if (s.position) {
        drawing.points[p].pos = was[p].pos + (mid - was[p].pos) * amount;
      }
      if (s.radius) {
        drawing.points[p].radius = std::clamp(was[p].radius + (radius - was[p].radius) * amount, 0.0f,
                                              POINT_RADIUS_MAX);
      }
    }
  };
  /* The handles toward smooth ones: in line along the way from the point before to the one after,
   * each a third of its side's length. */
  const auto smooth_handles = [&]() {
    for (const SmoothSlot &slot : slots) {
      Curve &curve = drawing.curves[slot.curve];
      CurvePoint &cp = curve.points[slot.index];
      if (!moves[cp.point]) {
        continue;
      }
      const float2 here = drawing.points[cp.point].pos;
      const float2 before = slot.prev >= 0 ? drawing.points[curve.points[slot.prev].point].pos : here;
      const float2 after = slot.next >= 0 ? drawing.points[curve.points[slot.next].point].pos : here;
      const float2 dir = normalize(after - before);
      if (dot(dir, dir) < 0.5f) {
        continue;
      }
      if (slot.prev >= 0) {
        cp.handle_in = handle_blend(cp.handle_in, dir * (-distance(here, before) / 3.0f), factor);
      }
      if (slot.next >= 0) {
        cp.handle_out = handle_blend(cp.handle_out, dir * (distance(here, after) / 3.0f), factor);
      }
      cp.handles_set = true;
      /* All the way smooth, they stay in line from now on. */
      if (factor >= 0.999f) {
        cp.aligned = true;
      }
    }
  };
  /* A point goes half its Smoothing toward the middle, so 1 takes a zigzag flat in one go: a whole
   * step would flip it over instead (each point onto the other side). */
  const float lambda = factor * 0.5f;
  for (int r = 0; r < repeat; r++) {
    step(lambda);
    if (s.keep_shape && s.position) {
      /* Taubin: lambda then mu, mu just beyond -lambda (pass-band 0.1). */
      step(-lambda / (1.0f - 0.1f * lambda));
    }
    if (s.handles) {
      smooth_handles();
    }
  }
  return count;
}

}  // namespace oanim
