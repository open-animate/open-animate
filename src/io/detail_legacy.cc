#include "io/detail_legacy.hh"

#include <algorithm>
#include <cmath>
#include <set>
#include <string>

namespace oanim {

namespace {

/* The detail points of one level between two parents (points of lower level), in curve order, with
 * where each sits along the parents' segment. */
struct Run {
  int a = 0, b = 0;
  std::vector<int> points;
  std::vector<float> ts;
};

/* A parent segment's frame at t: along it, across it (to the left), and its length (the chord, or a
 * quarter of the control polygon where the chord is short). */
struct SegmentFrame {
  float2 along, across;
  float length = 1.0f;
  float2 world(float2 v) const { return (along * v.x + across * v.y) * length; }
};

struct Layout {
  std::vector<float2> pos, in, out;
};

}  // namespace

static float2 bezier_derivative(const float2 ctrl[4], float t)
{
  const float u = 1.0f - t;
  return (ctrl[1] - ctrl[0]) * (3.0f * u * u) + (ctrl[2] - ctrl[1]) * (6.0f * u * t) + (ctrl[3] - ctrl[2]) * (3.0f * t * t);
}

static SegmentFrame segment_frame(const float2 ctrl[4], float t)
{
  SegmentFrame f;
  const float chord = distance(ctrl[0], ctrl[3]);
  const float polygon = distance(ctrl[0], ctrl[1]) + distance(ctrl[1], ctrl[2]) + distance(ctrl[2], ctrl[3]);
  f.length = std::max({chord, 0.25f * polygon, 1e-6f});
  float2 d = bezier_derivative(ctrl, t);
  if (length(d) < 1e-9f) {
    d = ctrl[3] - ctrl[0];
  }
  if (length(d) < 1e-9f) {
    d = {1.0f, 0.0f};
  }
  f.along = d / length(d);
  f.across = {-f.along.y, f.along.x};
  return f;
}

/* Each curve point's level, as the old files read them: an open curve's ends, every point of a curve
 * too short, and one point of a closed curve with no base point are base points. */
static std::vector<int> curve_levels(const Curve &curve, const std::vector<LegacyDetail> &details)
{
  const int n = int(curve.points.size());
  std::vector<int> levels(size_t(n), 0);
  for (int i = 0; i < n; i++) {
    levels[size_t(i)] = details[size_t(curve.points[size_t(i)].point)].level;
  }
  if (n < 3) {
    std::fill(levels.begin(), levels.end(), 0);
  }
  else if (!curve.closed) {
    levels.front() = levels.back() = 0;
  }
  else if (std::none_of(levels.begin(), levels.end(), [](int l) { return l == 0; })) {
    levels.front() = 0;
  }
  return levels;
}

static std::vector<Run> curve_runs(const Curve &curve, const std::vector<int> &levels,
                                   const std::vector<LegacyDetail> &details)
{
  std::vector<Run> runs;
  const int n = int(curve.points.size());
  const int top = levels.empty() ? 0 : *std::max_element(levels.begin(), levels.end());
  for (int k = 1; k <= top; k++) {
    std::vector<int> parents;
    for (int i = 0; i < n; i++) {
      if (levels[size_t(i)] < k) {
        parents.push_back(i);
      }
    }
    const int count = int(parents.size());
    if (count == 0) {
      continue;
    }
    const int pairs = curve.closed ? count : count - 1;
    for (int j = 0; j < pairs; j++) {
      Run run;
      run.a = parents[size_t(j)];
      run.b = parents[size_t((j + 1) % count)];
      for (int i = (run.a + 1) % n; i != run.b; i = (i + 1) % n) {
        if (levels[size_t(i)] == k) {
          run.points.push_back(i);
        }
      }
      if (run.points.empty()) {
        continue;
      }
      /* Strictly in order along the segment, and off its ends. */
      float last = 0.0f;
      for (const int i : run.points) {
        const float t = std::clamp(details[size_t(curve.points[size_t(i)].point)].t, 1e-3f, 1.0f - 1e-3f);
        last = std::min(std::max(t, last + 1e-4f), 1.0f - 1e-4f);
        run.ts.push_back(last);
      }
      runs.push_back(std::move(run));
    }
  }
  return runs;
}

/* The curve as it showed: base points and handles from `base`, detail points placed from their offsets
 * (`offsets`, indexed as the curve's points) level by level, then every handle facing finer detail
 * shortened as its segment split. */
static Layout curve_place(const std::vector<Run> &runs, const Layout &base, const Layout &offsets)
{
  /* `work`: the curve as built up level by level (a parent's handle shortened by each run it faces);
   * `own`: each point's handles at its own level, as the old files stored them. */
  Layout work = base, own = base;
  std::vector<float> f_in(base.pos.size(), 1.0f), f_out(base.pos.size(), 1.0f);
  for (const Run &run : runs) {
    const size_t a = size_t(run.a), b = size_t(run.b);
    const float2 ctrl[4] = {work.pos[a], work.pos[a] + work.out[a], work.pos[b] + work.in[b], work.pos[b]};
    const size_t m = run.points.size();
    for (size_t j = 0; j < m; j++) {
      const size_t i = size_t(run.points[j]);
      const float t = run.ts[j];
      const float before = j > 0 ? run.ts[j - 1] : 0.0f, after = j + 1 < m ? run.ts[j + 1] : 1.0f;
      const SegmentFrame frame = segment_frame(ctrl, t);
      const float2 at = bezier_eval(ctrl, t), d = bezier_derivative(ctrl, t);
      work.pos[i] = own.pos[i] = at + frame.world(offsets.pos[i]);
      work.in[i] = own.in[i] = d * (-(t - before) / 3.0f) + frame.world(offsets.in[i]);
      work.out[i] = own.out[i] = d * ((after - t) / 3.0f) + frame.world(offsets.out[i]);
    }
    work.out[a] = work.out[a] * run.ts.front();
    work.in[b] = work.in[b] * (1.0f - run.ts.back());
    f_out[a] *= run.ts.front();
    f_in[b] *= 1.0f - run.ts.back();
  }
  /* As drawn: every handle shortened by all the runs it faces. */
  for (size_t i = 0; i < own.pos.size(); i++) {
    own.in[i] = own.in[i] * f_in[i];
    own.out[i] = own.out[i] * f_out[i];
  }
  return own;
}

/* A channel's keys on a timeline ("" the mainline), or none. */
static const std::vector<Key<float2>> *timeline_keys(const Channel<float2> &ch, const std::string &timeline)
{
  if (timeline.empty()) {
    return &ch.keys;
  }
  const auto it = ch.actions.find(timeline);
  return it == ch.actions.end() ? nullptr : &it->second;
}

static float2 change_at(const Channel<float2> &ch, const std::string &timeline, int frame)
{
  const std::vector<Key<float2>> *keys = timeline_keys(ch, timeline);
  if (keys == nullptr || keys->empty()) {
    return {};
  }
  Channel<float2> c;
  c.keys = *keys;
  return c.evaluate(frame);
}

static void flatten_curve(VectorDrawing &drawing, Curve &curve, const std::vector<LegacyDetail> &details)
{
  const std::vector<int> levels = curve_levels(curve, details);
  const std::vector<Run> runs = curve_runs(curve, levels, details);
  if (runs.empty()) {
    return;
  }
  const size_t n = curve.points.size();
  const auto detail_of = [&](size_t i) -> const LegacyDetail & { return details[size_t(curve.points[i].point)]; };
  const auto is_detail = [&](size_t i) { return levels[i] > 0; };
  const auto keyed = [](const Channel<float2> &ch) { return ch.has_last || ch.animated(); };

  /* The layout for one timeline's changes at a frame (no timeline: the setup). */
  const auto layout_at = [&](const std::string *timeline, int frame) {
    Layout base, off;
    base.pos.resize(n), base.in.resize(n), base.out.resize(n);
    off.pos.resize(n), off.in.resize(n), off.out.resize(n);
    for (size_t i = 0; i < n; i++) {
      const CurvePoint &cp = curve.points[i];
      const MeshPoint &p = drawing.points[size_t(cp.point)];
      const float2 dp = timeline ? change_at(p.pos_keys, *timeline, frame) : float2();
      const float2 din = timeline ? change_at(cp.handle_in_keys, *timeline, frame) : float2();
      const float2 dout = timeline ? change_at(cp.handle_out_keys, *timeline, frame) : float2();
      if (is_detail(i)) {
        const LegacyDetail &d = detail_of(i);
        off.pos[i] = (keyed(p.pos_keys) ? d.setup_pos : d.pos) + dp;
        off.in[i] = (keyed(cp.handle_in_keys) ? d.setup_in : d.in) + din;
        off.out[i] = (keyed(cp.handle_out_keys) ? d.setup_out : d.out) + dout;
        continue;
      }
      base.pos[i] = point_setup_pos(p) + dp;
      base.in[i] = handle_from_change(handle_setup(cp, true), din, true);
      base.out[i] = handle_from_change(handle_setup(cp, false), dout, false);
    }
    return curve_place(runs, base, off);
  };

  const Layout setup = layout_at(nullptr, 0);

  /* Each timeline's frames with a key on any point or handle of the curve. */
  std::set<std::string> timelines = {""};
  for (size_t i = 0; i < n; i++) {
    const CurvePoint &cp = curve.points[i];
    for (const Channel<float2> *ch : {static_cast<const Channel<float2> *>(&drawing.points[size_t(cp.point)].pos_keys), &cp.handle_in_keys, &cp.handle_out_keys}) {
      for (const auto &[name, keys] : ch->actions) {
        if (!name.empty() && !keys.empty()) {
          timelines.insert(name);
        }
      }
    }
  }
  struct Baked {
    std::vector<Key<float2>> pos, in, out;
  };
  /* By timeline, by curve point (detail points only). */
  std::vector<std::pair<std::string, std::vector<Baked>>> baked;
  for (const std::string &timeline : timelines) {
    /* A key at each frame, its settings from a key there on the curve (the point's own first). */
    std::vector<std::pair<int, Key<float2>>> frames;
    const auto take = [&](const Channel<float2> &ch) {
      if (const std::vector<Key<float2>> *keys = timeline_keys(ch, timeline)) {
        for (const Key<float2> &k : *keys) {
          if (std::none_of(frames.begin(), frames.end(), [&](const auto &f) { return f.first == k.frame; })) {
            frames.push_back({k.frame, k});
          }
        }
      }
    };
    for (size_t i = 0; i < n; i++) {
      const CurvePoint &cp = curve.points[i];
      take(drawing.points[size_t(cp.point)].pos_keys);
      take(cp.handle_in_keys);
      take(cp.handle_out_keys);
    }
    std::sort(frames.begin(), frames.end(), [](const auto &a, const auto &b) { return a.first < b.first; });
    std::vector<Baked> out(n);
    for (const auto &[frame, settings] : frames) {
      const Layout now = layout_at(&timeline, frame);
      for (size_t i = 0; i < n; i++) {
        if (!is_detail(i)) {
          continue;
        }
        const CurvePoint &cp = curve.points[i];
        const MeshPoint &p = drawing.points[size_t(cp.point)];
        const auto key = [&, frame = frame](const Channel<float2> &own, float2 value) {
          Key<float2> k = settings;
          if (const std::vector<Key<float2>> *keys = timeline_keys(own, timeline)) {
            for (const Key<float2> &o : *keys) {
              if (o.frame == frame) {
                k = o;
              }
            }
          }
          k.frame = frame;
          k.value = value;
          k.path_handles = PathHandles::Auto;
          k.path_in = k.path_out = k.path_offset = {};
          k.path_controls.clear();
          k.path_control_handles.clear();
          k.selected = false;
          return k;
        };
        Baked &b = out[i];
        b.pos.push_back(key(p.pos_keys, now.pos[i] - setup.pos[i]));
        const float near_in = b.in.empty() ? 0.0f : b.in.back().value.x;
        const float near_out = b.out.empty() ? 0.0f : b.out.back().value.x;
        b.in.push_back(key(cp.handle_in_keys, handle_change(setup.in[i], now.in[i], near_in, true)));
        b.out.push_back(key(cp.handle_out_keys, handle_change(setup.out[i], now.out[i], near_out, false)));
      }
    }
    if (!frames.empty()) {
      baked.push_back({timeline, std::move(out)});
    }
  }

  /* The parents' handles take their drawn length; their keys hold a turn and an added length, which
   * scales with them. */
  std::vector<float> f_in(n, 1.0f), f_out(n, 1.0f);
  for (const Run &run : runs) {
    f_out[size_t(run.a)] *= run.ts.front();
    f_in[size_t(run.b)] *= 1.0f - run.ts.back();
  }
  for (size_t i = 0; i < n; i++) {
    CurvePoint &cp = curve.points[i];
    MeshPoint &p = drawing.points[size_t(cp.point)];
    cp.handles_set = true;
    if (is_detail(i)) {
      p.setup_pos = setup.pos[i];
      p.pos = setup.pos[i];
      p.transform = {};
      p.pos_keys = Channel<float2>::traced_place();
      cp.handle_in = cp.setup_in = setup.in[i];
      cp.handle_out = cp.setup_out = setup.out[i];
      cp.change_in = cp.change_out = {};
      cp.handle_in_keys = {};
      cp.handle_out_keys = {};
      continue;
    }
    for (const bool side_in : {true, false}) {
      const float f = side_in ? f_in[i] : f_out[i];
      if (f == 1.0f) {
        continue;
      }
      (side_in ? cp.handle_in : cp.handle_out) = (side_in ? cp.handle_in : cp.handle_out) * f;
      (side_in ? cp.setup_in : cp.setup_out) = (side_in ? cp.setup_in : cp.setup_out) * f;
      (side_in ? cp.change_in : cp.change_out).y *= f;
      Channel<float2> &ch = side_in ? cp.handle_in_keys : cp.handle_out_keys;
      for (Key<float2> &k : ch.keys) {
        k.value.y *= f;
      }
      for (auto &[name, keys] : ch.actions.writable()) {
        for (Key<float2> &k : keys) {
          k.value.y *= f;
        }
      }
    }
  }
  for (auto &[timeline, points] : baked) {
    for (size_t i = 0; i < n; i++) {
      if (!is_detail(i) || points[i].pos.empty()) {
        continue;
      }
      CurvePoint &cp = curve.points[i];
      MeshPoint &p = drawing.points[size_t(cp.point)];
      if (timeline.empty()) {
        p.pos_keys.keys = std::move(points[i].pos);
        cp.handle_in_keys.keys = std::move(points[i].in);
        cp.handle_out_keys.keys = std::move(points[i].out);
      }
      else {
        p.pos_keys.actions[timeline] = std::move(points[i].pos);
        cp.handle_in_keys.actions[timeline] = std::move(points[i].in);
        cp.handle_out_keys.actions[timeline] = std::move(points[i].out);
      }
    }
  }
}

void drawing_detail_flatten(VectorDrawing &drawing, const std::vector<LegacyDetail> &details)
{
  if (details.size() != drawing.points.size() ||
      std::none_of(details.begin(), details.end(), [](const LegacyDetail &d) { return d.level > 0; }))
  {
    return;
  }
  for (Curve &curve : drawing.curves) {
    flatten_curve(drawing, curve, details);
  }
}

}  // namespace oanim
