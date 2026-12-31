#include "anim/edit_frame_zero.hh"

#include <algorithm>
#include <array>
#include <cfloat>
#include <cmath>
#include <functional>
#include <iterator>
#include <optional>
#include <utility>
#include <vector>

#include "anim/animation.hh"
#include "anim/deform.hh"
#include "anim/edit_pose.hh"
#include "anim/frame_by_frame.hh"
#include "anim/subdivide.hh"
#include "anim/vector_deform.hh"
#include "core/log.hh"
#include "core/profile.hh"
#include "data/bones.hh"
#include "data/document.hh"
#include "data/layer.hh"

namespace oanim {

/* A drawing of its own (a reference's comes from its original). */
static bool draws_itself(const Layer &layer)
{
  return layer.type == LayerType::Vector && !layer.is_reference() && !layer.drawing.points.empty();
}

/* Where the drawing's points show in the layer's space, and its handles, put into `r_drawing`, which has the same points
 * and curves. `fits`: with what the deforms' fit of each segment adds to each handle for the line as it is drawn beside it
 * (CurvePoint::wire_fit_in). */
static void drawing_as_shown(const Document &doc, const Layer &layer, VectorDrawing &r_drawing, bool fits = false)
{
  const VectorDrawing &stored = layer_drawing(doc, layer);
  if (!layer_has_modifier_effect(doc, layer, false)) {
    for (size_t i = 0; i < stored.points.size(); i++) {
      r_drawing.points[i].pos = stored.points[i].pos;
    }
    for (size_t c = 0; c < stored.curves.size(); c++) {
      for (size_t i = 0; i < stored.curves[c].points.size(); i++) {
        r_drawing.curves[c].points[i].handle_in = stored.curves[c].points[i].handle_in;
        r_drawing.curves[c].points[i].handle_out = stored.curves[c].points[i].handle_out;
      }
    }
    return;
  }
  std::vector<Transform2D> skins = layer_point_skins(doc, layer);
  skins.resize(stored.points.size());
  for (size_t i = 0; i < stored.points.size(); i++) {
    r_drawing.points[i].pos = skins[i].apply(stored.points[i].pos);
  }
  const ResampleLeftOutScope own(layer.id);
  const VectorDeformWireScope wire;
  const VectorDrawing shown = layer_evaluated_drawing(doc, layer, false);
  for (size_t c = 0; c < stored.curves.size(); c++) {
    const Curve &curve = stored.curves[c];
    const bool there = c < shown.curves.size() && shown.curves[c].points.size() == curve.points.size();
    for (size_t i = 0; i < curve.points.size(); i++) {
      CurvePoint &cp = r_drawing.curves[c].points[i];
      const Transform2D &skin = skins[size_t(curve.points[i].point)];
      cp.handle_in = there ? shown.curves[c].points[i].handle_in - shown.curves[c].points[i].wire_fit_in :
                             skin.apply_vector(curve.points[i].handle_in);
      cp.handle_out = there ? shown.curves[c].points[i].handle_out - shown.curves[c].points[i].wire_fit_out :
                              skin.apply_vector(curve.points[i].handle_out);
      if (fits && there) {
        cp.wire_fit_in = shown.curves[c].points[i].wire_fit_in;
        cp.wire_fit_out = shown.curves[c].points[i].wire_fit_out;
      }
    }
  }
}

/* The layers' own, children too. */
template<typename F> static void each_layer(std::vector<Layer> &layers, F &&f)
{
  for (Layer &layer : layers) {
    f(layer);
    each_layer(layer.children, f);
  }
}

FrameZeroEdit::~FrameZeroEdit()
{
  cancel();
}

/* Calls f(shape, colour, one of its numbers, that number's keys, which) for each of a drawing's colours that have keys. */
template<typename F> static void each_color_part(VectorDrawing &drawing, F &&f)
{
  for (Shape &shape : drawing.shapes) {
    shape_each_color(shape, [&](ColorKeys &keys, Color &color, bool fill) {
      for (size_t i = 0; i < COLOR_PARTS && !keys.blank(); i++) {
        f(shape, color_part(color, i), keys[i], i, fill);
      }
    });
  }
}

/* The colours with keys as they show on the frame edited, for the operator to look at and change those: what that is more
 * than on frame 0 stands as an action's part, so nothing takes it for an edit and frame 0 stays what it is. */
static void colors_as_shown(const VectorDrawing &shown, VectorDrawing &r_drawing)
{
  each_color_part(r_drawing, [&](Shape &shape, float &value, Channel<float> &ch, size_t part, bool fill) {
    if (const int s = drawing_shape_index(shown, shape.id); s >= 0) {
      Style style = shown.shapes[size_t(s)].style;
      const float by = color_part(fill ? style.fill : style.line, part) - value;
      value += by;
      ch.last = value;
      ch.has_last = true;
      ch.from_action_bones += by;
    }
  });
}

void FrameZeroEdit::begin(Document &doc)
{
  if (doc_ || !(doc.edit_frame_zero || frames_empty_here(doc)) || frame_number(doc.frame_current) == 0) {
    return;
  }
  OANIM_PROFILE("frame_zero_edit_begin");
  animation_sync(doc);
  animation_record(doc);
  before_ = std::make_unique<Document>(doc);
  const Document &before = *before_;
  doc.edit_frame_zero = false;
  doc.frames_held = true;
  doc.frame_current = 0;
  doc.child_edited.carry(0);
  animation_evaluate(doc, 0);
  each_layer(doc.layers, [&](Layer &layer) {
    const Layer *was = layer_find(before, layer.id);
    if (!was) {
      return;
    }
    /* The drawing of a switch shown there is the one worked on. */
    layer.switched_out = was->switched_out;
    layer.edit_out = was->edit_out;
    if (draws_itself(layer)) {
      drawing_as_shown(before, *was, layer.drawing);
    }
  });
  animation_record(doc);
  doc.placed_from = before_.get();
  each_layer(doc.layers, [&](Layer &layer) {
    if (layer.type == LayerType::Vector && !layer.is_reference()) {
      if (const Layer *was = layer.frame_by_frame ? nullptr : layer_find(before, layer.id)) {
        colors_as_shown(was->drawing, layer.drawing);
      }
      given_[layer.id] = layer.drawing;
      layer_touch(layer);
    }
  });
  doc_ = &doc;
}

void FrameZeroEdit::cancel()
{
  if (!doc_) {
    return;
  }
  /* (Copied, not moved: every layer stays where it is in memory, and a menu or panel going through them goes on.) */
  *doc_ = *before_;
  doc_ = nullptr;
  before_.reset();
  given_.clear();
  made_.clear();
}

Transform2D place_to_place(const Transform2D &into, const Transform2D &from)
{
  const Transform2D to = into * from;
  const float off = std::max({std::fabs(to.a - 1.0f), std::fabs(to.d - 1.0f), std::fabs(to.b), std::fabs(to.c), std::fabs(to.tx),
                              std::fabs(to.ty)});
  return off < 2e-6f ? Transform2D() : to;
}

namespace {

/* A point to show at `at` (layer space). `from`: made from one that was there, where that is stored on the frame it shows on,
 * its keys counted. */
struct PointPlace {
  int point = 0;
  float2 at;
  std::optional<float2> from;
  /* Stays just where `from` is (EdgeKept): `at` is where that shows. */
  bool stays = false;
};

/* A curve's handle to show at `at` (its end, layer space). `from`: as a point's (from its point). `fit`: `at` is where the line
 * is drawn with it, this much of it what fitted the line to the bend it was in (CurvePoint::wire_fit_in). */
struct HandlePlace {
  int curve = 0, index = 0;
  bool in = false;
  float2 at;
  std::optional<float2> from;
  std::optional<float2> fit;
  /* Stays just as `from` is. */
  bool stays = false;
};

/* What a layer's drawing has that wasn't there, or was moved. */
struct Placed {
  uint64_t layer = 0;
  std::vector<PointPlace> points;
  std::vector<HandlePlace> handles;
};

/* The handles a point had on one curve, as given and at rest (its setup, and as stored on the frame it was given for). */
struct HandlesGiven {
  float2 given_in, given_out, rest_in, rest_out, pose_in, pose_out, fit_in, fit_out;
};

/* A drawing as it was given, for what was made from it: a piece copied, or taken out into a layer of its own, lies just on
 * what it came from. That has its place at rest, and where a deform bends it no other shows the same on every frame, nor bends
 * the line between its points alike: worked out backwards from where it shows, the piece would land on one that has only its
 * points right, and only on this frame. */
class GivenArtwork {
 public:
  /* `to`: from its layer's space to that of the layer it is looked for from. `same_ids`: only as the point it was. `fits`:
   * `given` has what fitted its lines to their bend (drawing_drawn), for a layer that may bend another way. */
  GivenArtwork(const VectorDrawing &given, const VectorDrawing &rest, const Transform2D &to, bool same_ids, bool fits)
      : given_(given), rest_(rest), to_(to), same_ids_(same_ids), fits_(fits)
  {
    for (size_t i = 0; i < given.points.size() && i < rest.points.size(); i++) {
      by_x_.emplace_back(to.apply(given.points[i].pos).x, i);
    }
    std::sort(by_x_.begin(), by_x_.end());
    handles_ = handles_given(given, rest);
  }

  /* The point given where `p` is: of several there, the one it is most like. -1: none. */
  int find(const MeshPoint &p) const
  {
    const float near = SAME * std::max(1.0f, length(p.pos));
    int best = -1, best_like = -1;
    for (auto it = std::lower_bound(by_x_.begin(), by_x_.end(), std::pair(p.pos.x - near, size_t(0)));
         it != by_x_.end() && it->first <= p.pos.x + near; ++it)
    {
      const MeshPoint &g = given_.points[it->second];
      if (distance(to_.apply(g.pos), p.pos) > near || (same_ids_ && g.id != p.id)) {
        continue;
      }
      const int like = int(g.pos_keys.keys.size() == p.pos_keys.keys.size()) * 2 + int(g.weights == p.weights);
      if (like > best_like) {
        best = int(it->second);
        best_like = like;
      }
    }
    return best;
  }
  float2 setup(int i) const { return to_.apply(point_setup_pos(rest_.points[size_t(i)])); }
  float2 pose(int i) const { return to_.apply(rest_.points[size_t(i)].pos); }
  /* `handle` of a point made from point `i`, at rest: false where it is none of that one's. `r_fit`: what fitted the line
   * beside it, where that is known. */
  bool handle(int i, float2 handle, float2 &r_setup, float2 &r_pose, std::optional<float2> &r_fit) const
  {
    const auto same = [&](float2 g) {
      return distance(to_.apply_vector(g), handle) <= SAME * std::max(1.0f, length(handle));
    };
    const auto [first, last] = handles_.equal_range(given_.points[size_t(i)].id);
    for (auto it = first; it != last; ++it) {
      if (const bool in = same(it->second.given_in); in || same(it->second.given_out)) {
        r_setup = to_.apply_vector(in ? it->second.rest_in : it->second.rest_out);
        r_pose = to_.apply_vector(in ? it->second.pose_in : it->second.pose_out);
        if (fits_) {
          r_fit = to_.apply_vector(in ? it->second.fit_in : it->second.fit_out);
        }
        return true;
      }
    }
    return false;
  }

  static std::multimap<uint64_t, HandlesGiven> handles_given(const VectorDrawing &given, const VectorDrawing &rest)
  {
    std::multimap<uint64_t, HandlesGiven> handles;
    for (size_t c = 0; c < given.curves.size() && c < rest.curves.size(); c++) {
      for (size_t i = 0; i < given.curves[c].points.size() && i < rest.curves[c].points.size(); i++) {
        const CurvePoint &g = given.curves[c].points[i], &r = rest.curves[c].points[i];
        handles.insert({given.points[size_t(g.point)].id,
                        {g.handle_in, g.handle_out, handle_setup(r, true), handle_setup(r, false), r.handle_in, r.handle_out,
                         g.wire_fit_in, g.wire_fit_out}});
      }
    }
    return handles;
  }

 private:
  /* (Carried from one layer's space to another's, the last digits differ.) */
  static constexpr float SAME = 5e-6f;
  const VectorDrawing &given_, &rest_;
  Transform2D to_;
  bool same_ids_ = false, fits_ = false;
  std::vector<std::pair<float, size_t>> by_x_;
  std::multimap<uint64_t, HandlesGiven> handles_;
};

/* How many places the drawing's curves have. */
size_t curve_points_count(const VectorDrawing &d)
{
  size_t count = 0;
  for (const Curve &curve : d.curves) {
    count += curve.points.size();
  }
  return count;
}

}  // namespace

/* The place on Bezier `c` nearest `p`, and how far off that is. */
static float bezier_nearest(const float2 (&c)[4], float2 p, float *r_off)
{
  constexpr int STEPS = 32;
  const auto at = [&](float t) {
    const float u = 1.0f - t;
    return c[0] * (u * u * u) + c[1] * (3.0f * u * u * t) + c[2] * (3.0f * u * t * t) + c[3] * (t * t * t);
  };
  float best = 0.0f, off = FLT_MAX, from = 0.0f, step = 1.0f / float(STEPS);
  for (int round = 0; round < 4; round++) {
    for (int k = 0; k <= STEPS; k++) {
      const float t = std::clamp(from + step * float(k), 0.0f, 1.0f);
      if (const float d = distance(at(t), p); d < off) {
        off = d;
        best = t;
      }
    }
    from = best - step;
    step *= 2.0f / float(STEPS);
  }
  *r_off = off;
  return best;
}

/* The stretch of `c` from t0 to t1, which may run back along it. */
static std::array<float2, 4> bezier_stretch(const float2 (&c)[4], float t0, float t1)
{
  /* (Its control points by the blossom: exact at both ends.) */
  const auto blossom = [&](float a, float b, float d) {
    const auto mix = [](float2 x, float2 y, float t) { return x * (1.0f - t) + y * t; };
    const float2 p = mix(c[0], c[1], a), q = mix(c[1], c[2], a), r = mix(c[2], c[3], a);
    return mix(mix(p, q, b), mix(q, r, b), d);
  };
  return {blossom(t0, t0, t0), blossom(t0, t0, t1), blossom(t0, t1, t1), blossom(t1, t1, t1)};
}

/* What is left of an edge that was cut, or opened: segment `segment` of curve `curve` now runs along the given drawing's
 * `from_segment` of `from_curve` from t0 to t1. */
struct EdgeKept {
  int curve = 0, segment = 0, from_curve = 0, from_segment = 0;
  float t0 = 0.0f, t1 = 1.0f;
};

/* Those of `now` with an end or a handle that isn't as it was `given`; not of points `said` where to rest already. */
static std::vector<EdgeKept> edges_kept(const VectorDrawing &now, const VectorDrawing &given, const std::vector<bool> &said)
{
  struct Edge {
    int curve, segment;
    float2 c[4], lo, hi;
  };
  std::vector<Edge> edges;
  for (int c = 0; c < int(given.curves.size()); c++) {
    for (int i = 0; i < given.curves[size_t(c)].segment_count(); i++) {
      Edge e{c, i, {}, {}, {}};
      curve_segment_bezier(given, given.curves[size_t(c)], i, e.c);
      e.lo = {std::min({e.c[0].x, e.c[1].x, e.c[2].x, e.c[3].x}), std::min({e.c[0].y, e.c[1].y, e.c[2].y, e.c[3].y})};
      e.hi = {std::max({e.c[0].x, e.c[1].x, e.c[2].x, e.c[3].x}), std::max({e.c[0].y, e.c[1].y, e.c[2].y, e.c[3].y})};
      edges.push_back(e);
    }
  }
  std::map<uint64_t, float2> places;
  std::multimap<uint64_t, float2> handles;
  for (const MeshPoint &p : given.points) {
    places[p.id] = p.pos;
  }
  for (const Curve &curve : given.curves) {
    for (const CurvePoint &cp : curve.points) {
      if (cp.handles_set) {
        handles.insert({given.points[size_t(cp.point)].id, cp.handle_in});
        handles.insert({given.points[size_t(cp.point)].id, cp.handle_out});
      }
    }
  }
  const auto as_given = [&](const CurvePoint &cp, bool in) {
    const MeshPoint &p = now.points[size_t(cp.point)];
    const auto place = places.find(p.id);
    if (place == places.end() || place->second != p.pos) {
      return false;
    }
    const auto [first, last] = handles.equal_range(p.id);
    return !cp.handles_set ||
           std::any_of(first, last, [&](const auto &h) { return h.second == (in ? cp.handle_in : cp.handle_out); });
  };
  std::vector<EdgeKept> kept;
  for (int c = 0; c < int(now.curves.size()); c++) {
    const Curve &curve = now.curves[size_t(c)];
    for (int i = 0; i < curve.segment_count(); i++) {
      const CurvePoint &a = curve.points[size_t(i)], &b = curve.points[size_t(i + 1) % curve.points.size()];
      if (said[size_t(a.point)] || said[size_t(b.point)] || (as_given(a, false) && as_given(b, true))) {
        continue;
      }
      float2 n[4];
      curve_segment_bezier(now, curve, i, n);
      const float near = 1e-4f * std::max({1.0f, length(n[0]), length(n[3])});
      for (const Edge &e : edges) {
        const auto by = [&](float2 p) {
          return p.x > e.lo.x - near && p.x < e.hi.x + near && p.y > e.lo.y - near && p.y < e.hi.y + near;
        };
        if (!by(n[0]) || !by(n[3])) {
          continue;
        }
        /* (Just at an end of it, to the last digits, it ends there.) */
        const auto place = [&](float2 p, float *r_off) {
          const float same = near * 0.05f;
          const float t = distance(p, e.c[0]) <= same ? 0.0f : distance(p, e.c[3]) <= same ? 1.0f : -1.0f;
          *r_off = 0.0f;
          return t >= 0.0f ? t : bezier_nearest(e.c, p, r_off);
        };
        float off0, off1;
        const float t0 = place(n[0], &off0);
        if (off0 > near) {
          continue;
        }
        const float t1 = place(n[3], &off1);
        if (off1 > near || std::fabs(t1 - t0) < 1e-4f) {
          continue;
        }
        const std::array<float2, 4> stretch = bezier_stretch(e.c, t0, t1);
        if (distance(stretch[1], n[1]) <= near * 3.0f && distance(stretch[2], n[2]) <= near * 3.0f) {
          kept.push_back({c, i, e.curve, e.segment, t0, t1});
          break;
        }
      }
    }
  }
  return kept;
}

/* Puts what is left of the edges cut in `layer`'s drawing where that rests, on the edge as it was stored: what bends the
 * drawing bends it as it did, where handles made to show at its new ends would bend the line between them another way.
 * What is said of them so goes in `r_placed`; `r_shown`: where each point shows. */
static void edges_kept_back(Layer &layer, const VectorDrawing &given, const Document &before, const Layer &was,
                            const std::vector<bool> &said, std::vector<float2> &r_shown, std::vector<bool> &r_said,
                            std::vector<std::vector<std::array<bool, 2>>> &r_handles, Placed &r_placed)
{
  VectorDrawing &now = layer.drawing;
  std::vector<EdgeKept> kept = edges_kept(now, given, said);
  if (kept.empty()) {
    return;
  }
  const VectorDrawing &rest = was.drawing;
  const VectorDrawing setup = subdivide_setup_shape(rest);
  /* The new ends: where on the edge at rest shows nearest them. */
  struct End {
    size_t edge;
    bool last;
    float2 c[4], to, shown;
    int point;
    float t, off = FLT_MAX;
  };
  std::vector<End> ends;
  std::vector<float> ways;
  for (size_t k = 0; k < kept.size(); k++) {
    const EdgeKept &e = kept[k];
    ways.push_back(e.t1 - e.t0);
    const Curve &from = given.curves[size_t(e.from_curve)];
    for (const bool last : {false, true}) {
      const float t = last ? e.t1 : e.t0;
      if (t <= 0.0f || t >= 1.0f) {
        continue;
      }
      End end{k, last, {}, {}, {}, 0, t};
      curve_segment_bezier(rest, rest.curves[size_t(e.from_curve)], e.from_segment, end.c);
      const Curve &curve = now.curves[size_t(e.curve)];
      end.to = now.points[size_t(curve.points[size_t(e.segment + int(last)) % curve.points.size()].point)].pos;
      end.point = from.points[size_t(e.from_segment)].point;
      ends.push_back(end);
    }
  }
  constexpr int LOOKS = 24;
  float reach = 0.25f;
  for (int round = 0; round < 3 && !ends.empty(); round++) {
    std::vector<StackPlace> places;
    std::vector<float> at;
    for (const End &end : ends) {
      for (int k = 0; k <= LOOKS; k++) {
        at.push_back(std::clamp(end.t + reach * (2.0f * float(k) / float(LOOKS) - 1.0f), 0.0f, 1.0f));
        places.push_back({end.point, bezier_stretch(end.c, at.back(), at.back())[0]});
      }
    }
    const std::vector<float2> shown = layer_places_shown(before, was, places);
    for (size_t i = 0; i < places.size(); i++) {
      End &end = ends[i / size_t(LOOKS + 1)];
      if (const float off = distance(shown[i], end.to); off < end.off) {
        end.off = off;
        end.shown = shown[i];
        end.t = at[i];
      }
    }
    reach *= 2.0f / float(LOOKS);
  }
  /* (Where the bend has folded the line it can show nowhere near there, or its two ends the wrong way round: such an edge is put
   * where it shows as the rest is.) */
  std::vector<bool> lost(kept.size());
  for (const End &end : ends) {
    EdgeKept &e = kept[end.edge];
    lost[end.edge] = lost[end.edge] || end.off > 0.05f * std::max(1.0f, length(end.to));
    (end.last ? e.t1 : e.t0) = end.t;
  }
  for (size_t k = 0; k < kept.size(); k++) {
    lost[k] = lost[k] || (kept[k].t1 - kept[k].t0) * ways[k] <= 0.0f;
  }
  /* (Two edges that cross only as the bend has them meet in one point now, which can't rest on both.) */
  std::map<int, std::pair<size_t, float2>> rests;
  for (const End &end : ends) {
    const EdgeKept &e = kept[end.edge];
    const Curve &curve = now.curves[size_t(e.curve)];
    const int point = curve.points[size_t(e.segment + int(end.last)) % curve.points.size()].point;
    const float2 at = bezier_stretch(end.c, end.t, end.t)[0];
    const auto [other, first] = rests.insert({point, {end.edge, at}});
    if (!first && distance(other->second.second, at) > 0.002f * std::max(1.0f, length(at))) {
      lost[end.edge] = lost[other->second.first] = true;
    }
  }
  for (size_t k = 0; k < kept.size(); k++) {
    const EdgeKept &e = kept[k];
    if (lost[k]) {
      continue;
    }
    float2 pose[4], start[4];
    curve_segment_bezier(rest, rest.curves[size_t(e.from_curve)], e.from_segment, pose);
    curve_segment_bezier(setup, setup.curves[size_t(e.from_curve)], e.from_segment, start);
    const std::array<float2, 4> now_rests = bezier_stretch(pose, e.t0, e.t1), at_setup = bezier_stretch(start, e.t0, e.t1);
    Curve &curve = now.curves[size_t(e.curve)];
    for (const bool last : {false, true}) {
      const int index = (e.segment + int(last)) % int(curve.points.size());
      CurvePoint &cp = curve.points[size_t(index)];
      for (const End &end : ends) {
        if (end.edge == k && end.last == last && !r_said[size_t(cp.point)]) {
          MeshPoint &p = now.points[size_t(cp.point)];
          r_said[size_t(cp.point)] = true;
          r_shown[size_t(cp.point)] = end.shown;
          r_placed.points.push_back({cp.point, end.shown, now_rests[last ? 3 : 0], true});
          p.pos = at_setup[last ? 3 : 0] + p.pos_keys.from_action_bones;
        }
      }
      if (cp.handles_set) {
        r_placed.handles.push_back({e.curve, index, last, {}, last ? now_rests[2] - now_rests[3] : now_rests[1] - now_rests[0],
                                    std::nullopt, true});
        (last ? cp.handle_in : cp.handle_out) = last ? at_setup[2] - at_setup[3] : at_setup[1] - at_setup[0];
        r_handles[size_t(e.curve)][size_t(index)][last ? 0 : 1] = true;
      }
    }
  }
}

/* Puts back at rest what `layer`'s drawing still has as it was given; what else it has, and where it is to show, goes in
 * `r_placed`, with where it rests if it was made from any of what `sources` gives (asked only where there is something new). */
static void untouched_back(Layer &layer, const VectorDrawing &given, const VectorDrawing &rest,
                           const std::function<std::vector<GivenArtwork>()> &sources, const Document &before, const Layer *was,
                           Placed &r_placed)
{
  std::map<uint64_t, size_t> by_id;
  for (size_t i = 0; i < given.points.size() && i < rest.points.size(); i++) {
    by_id[given.points[i].id] = i;
  }
  const std::multimap<uint64_t, HandlesGiven> handles = GivenArtwork::handles_given(given, rest);
  VectorDrawing &now = layer.drawing;
  /* What each new point was made from. */
  struct MadeFrom {
    const GivenArtwork *source = nullptr;
    int point = -1;
  };
  std::vector<MadeFrom> made_from(now.points.size());
  /* (Its places said already.) */
  std::vector<bool> said(now.points.size());
  for (const PointPlace &p : r_placed.points) {
    said[size_t(p.point)] = true;
  }
  const auto is_new = [&](const MeshPoint &p) { return !by_id.contains(p.id) && !said[size_t(&p - now.points.data())]; };
  const std::vector<GivenArtwork> from_there = std::any_of(now.points.begin(), now.points.end(), is_new) ?
                                                   sources() :
                                                   std::vector<GivenArtwork>();
  for (size_t i = 0; i < now.points.size() && !from_there.empty(); i++) {
    for (size_t s = 0; s < from_there.size() && !made_from[i].source && is_new(now.points[i]); s++) {
      if (const int point = from_there[s].find(now.points[i]); point >= 0) {
        made_from[i] = {&from_there[s], point};
      }
    }
  }
  /* What is left of an edge that was cut, and where each point shows. Not where bones bend it too: they move its points, not
   * the line between, and one more point there changes that. */
  std::vector<bool> on_edge(now.points.size());
  std::vector<float2> shown;
  for (const MeshPoint &p : now.points) {
    shown.push_back(p.pos);
  }
  std::vector<std::vector<std::array<bool, 2>>> kept_handles;
  for (const Curve &curve : now.curves) {
    kept_handles.emplace_back(curve.points.size(), std::array<bool, 2>{false, false});
  }
  if (was && !was->drawing.curves.empty() && layer_is_deformed(before, *was) && !layer_bones_bend(before, *was)) {
    edges_kept_back(layer, given, before, *was, said, shown, on_edge, kept_handles, r_placed);
  }
  for (Curve &curve : now.curves) {
    const int c = int(&curve - now.curves.data());
    for (CurvePoint &cp : curve.points) {
      const int i = int(&cp - curve.points.data());
      if (said[size_t(cp.point)]) {
        continue;
      }
      const float2 at = shown[size_t(cp.point)];
      const auto [first, last] = handles.equal_range(now.points[size_t(cp.point)].id);
      /* (A point of a curve reversed has its handles the other way round.) */
      const auto rest_of = [&](const float2 &handle, float2 &r_rest) {
        for (auto it = first; it != last; ++it) {
          if (it->second.given_in == handle || it->second.given_out == handle) {
            r_rest = it->second.given_in == handle ? it->second.rest_in : it->second.rest_out;
            return true;
          }
        }
        return false;
      };
      for (const bool in : {true, false}) {
        if (kept_handles[size_t(c)][size_t(i)][in ? 0 : 1]) {
          continue;
        }
        float2 &handle = in ? cp.handle_in : cp.handle_out;
        const MadeFrom &from = made_from[size_t(cp.point)];
        std::optional<float2> fit;
        if (float2 back; rest_of(handle, back)) {
          handle = back;
        }
        else if (float2 pose; from.source && from.source->handle(from.point, handle, back, pose, fit)) {
          if (cp.handles_set) {
            /* (Past a line's open end there is nothing to fit.) */
            if (!curve.closed && &cp == (in ? &curve.points.front() : &curve.points.back())) {
              fit.reset();
            }
            r_placed.handles.push_back({c, i, in, at + handle + fit.value_or(float2()), pose, fit});
          }
          handle = back;
        }
        else if (cp.handles_set) {
          r_placed.handles.push_back({c, i, in, at + handle, std::nullopt, std::nullopt});
        }
      }
    }
  }
  for (size_t i = 0; i < now.points.size(); i++) {
    MeshPoint &p = now.points[i];
    if (said[i] || on_edge[i]) {
      continue;
    }
    const auto it = by_id.find(p.id);
    if (it != by_id.end() && given.points[it->second].pos == p.pos) {
      p.pos = point_setup_pos(rest.points[it->second]) + p.pos_keys.from_action_bones;
    }
    else if (const auto [source, point] = made_from[i]; source) {
      r_placed.points.push_back({int(i), p.pos, source->pose(point)});
      p.pos = source->setup(point) + p.pos_keys.from_action_bones;
    }
    else {
      r_placed.points.push_back({int(i), p.pos, std::nullopt});
    }
  }
}

/* Puts what `placed` has where it shows at its places on the frame shown; how far off the worst point is left (layer
 * space). What was made from artwork that was there stays just where that is stored if it shows at its place from there, and
 * is settled from there if not. */
static float placed_settle(const Document &doc, Layer &layer, const Placed &placed)
{
  VectorDrawing &drawing = layer.drawing;
  const bool bent = layer_has_modifier_effect(doc, layer, false);
  const auto skins_now = [&]() {
    std::vector<Transform2D> skins = bent ? layer_point_skins(doc, layer) : std::vector<Transform2D>();
    skins.resize(drawing.points.size());
    return skins;
  };
  const auto handle_of = [](VectorDrawing &d, const HandlePlace &h) -> float2 & {
    CurvePoint &cp = d.curves[size_t(h.curve)].points[size_t(h.index)];
    return h.in ? cp.handle_in : cp.handle_out;
  };
  /* What fits the line to the bend there, of a drawing as shown. */
  const auto fit_of = [](const VectorDrawing &d, const HandlePlace &h) {
    const CurvePoint &cp = d.curves[size_t(h.curve)].points[size_t(h.index)];
    return !h.fit ? float2() : h.in ? cp.wire_fit_in : cp.wire_fit_out;
  };
  /* (Left as its keys have it, to the last digit, where that is the same.) */
  const auto start = [](float2 &place, const std::optional<float2> &from) {
    if (from && distance(place, *from) > 2.5e-7f * std::max(1.0f, length(*from))) {
      place = *from;
    }
    return from.has_value();
  };
  bool known = false;
  for (const PointPlace &p : placed.points) {
    known |= start(drawing.points[size_t(p.point)].pos, p.from) && !p.stays;
  }
  for (const HandlePlace &h : placed.handles) {
    known |= start(handle_of(drawing, h), h.from) && !h.stays;
  }
  std::vector<PointPlace> points;
  std::vector<HandlePlace> handles;
  if (known) {
    const auto there = [](float2 shown, float2 at) { return distance(shown, at) <= 1e-5f * std::max(1.0f, length(at)); };
    VectorDrawing shown = drawing;
    drawing_as_shown(doc, layer, shown, true);
    for (const PointPlace &p : placed.points) {
      if (!p.stays && (!p.from || !there(shown.points[size_t(p.point)].pos, p.at))) {
        points.push_back(p);
      }
    }
    const auto end_of = [&](const HandlePlace &h) {
      return shown.points[size_t(drawing.curves[size_t(h.curve)].points[size_t(h.index)].point)].pos + handle_of(shown, h);
    };
    /* All of it bent as it was: its lines are fitted as they were, but for a bend with a fold in it, where what falls to
     * which side goes by the last digits. */
    const bool bent_alike = points.empty() && layer_is_deformed(doc, layer) &&
                            std::all_of(placed.handles.begin(), placed.handles.end(), [&](const HandlePlace &h) {
                              return h.stays || (h.from && there(end_of(h), h.at - h.fit.value_or(float2())));
                            });
    for (const HandlePlace &h : placed.handles) {
      if (!bent_alike && !h.stays && (!h.from || !there(end_of(h) + fit_of(shown, h), h.at))) {
        handles.push_back(h);
      }
    }
  }
  else {
    std::copy_if(placed.points.begin(), placed.points.end(), std::back_inserter(points),
                 [](const PointPlace &p) { return !p.stays; });
    std::copy_if(placed.handles.begin(), placed.handles.end(), std::back_inserter(handles),
                 [](const HandlePlace &h) { return !h.stays; });
  }
  std::vector<Transform2D> skins = skins_now();
  for (const PointPlace &p : points) {
    drawing.points[size_t(p.point)].pos = skins[size_t(p.point)].inverted().apply(p.at);
  }
  if (bent && !points.empty()) {
    skins = skins_now();
    std::vector<PointTarget> targets;
    for (const PointPlace &p : points) {
      const float2 stored = drawing.points[size_t(p.point)].pos;
      targets.push_back({p.point, p.at, skins[size_t(p.point)].inverted(), std::max(distance(stored, p.at), 0.05f),
                         p.from.value_or(p.at), true});
    }
    layer_points_settle(doc, layer, targets);
    skins = skins_now();
  }
  const std::vector<Curve> stored = drawing.curves;
  for (const HandlePlace &h : handles) {
    const CurvePoint &cp = drawing.curves[size_t(h.curve)].points[size_t(h.index)];
    const float2 at = skins[size_t(cp.point)].apply(drawing.points[size_t(cp.point)].pos);
    handle_of(drawing, h) = skins[size_t(cp.point)].inverted().apply_vector(h.at - at);
  }
  const auto handles_settle = [&](const std::vector<float2> &fits) {
    std::vector<HandleTarget> targets;
    for (size_t i = 0; i < handles.size(); i++) {
      const HandlePlace &h = handles[i];
      const CurvePoint &cp = drawing.curves[size_t(h.curve)].points[size_t(h.index)];
      const float2 handle = handle_of(drawing, h);
      if (length(handle) > 1e-7f) {
        targets.push_back({h.curve, h.index, h.in, true, h.at - fits[i], skins[size_t(cp.point)].inverted(), length(handle)});
      }
    }
    layer_handles_settle(doc, layer, targets);
  };
  if (!handles.empty() && known && layer_is_deformed(doc, layer)) {
    /* From how their points are moved there, and from where they are stored where they come from. The fit of the lines goes by
     * the handles, and they by it: a few turns each, the nearest kept. */
    std::vector<Curve> best;
    float best_off = FLT_MAX;
    for (const std::vector<Curve> &from : {drawing.curves, stored}) {
      drawing.curves = from;
      std::vector<float2> fits(handles.size());
      for (int pass = 0; pass < 5; pass++) {
        if (pass > 0) {
          handles_settle(fits);
        }
        VectorDrawing shown = drawing;
        drawing_as_shown(doc, layer, shown, true);
        float off = 0.0f, changed = 0.0f;
        for (size_t i = 0; i < handles.size(); i++) {
          const HandlePlace &h = handles[i];
          const int point = drawing.curves[size_t(h.curve)].points[size_t(h.index)].point;
          const float2 fit = fit_of(shown, h);
          off = std::max(off, distance(shown.points[size_t(point)].pos + handle_of(shown, h) + fit, h.at));
          changed = std::max(changed, distance(fits[i], fit));
          fits[i] = fit;
        }
        if (off < best_off) {
          best_off = off;
          best = drawing.curves;
        }
        if (pass > 0 && changed < 1e-6f) {
          break;
        }
      }
    }
    drawing.curves = std::move(best);
  }
  else if (bent && !handles.empty()) {
    handles_settle(std::vector<float2>(handles.size()));
  }
  float worst = 0.0f;
  for (const PointPlace &p : placed.points) {
    worst = std::max(worst, distance(skins[size_t(p.point)].apply(drawing.points[size_t(p.point)].pos), p.at));
  }
  return worst;
}

/* The piece of artwork in `drawing` from `made.point` and `made.curve` on, stored where it is to show with its lines as they
 * are to be drawn: where each of it goes. It is left as it was stored where it comes from, to the last digit. */
static void piece_places(VectorDrawing &drawing, const ArtworkMade &made, Placed &r_placed)
{
  for (size_t c = 0; c < made.stored.curves.size() && made.curve + c < drawing.curves.size(); c++) {
    Curve &curve = drawing.curves[made.curve + c];
    const Curve &stored = made.stored.curves[c];
    for (size_t i = 0; i < curve.points.size() && i < stored.points.size(); i++) {
      CurvePoint &cp = curve.points[i];
      const CurvePoint &was = stored.points[i];
      const float2 at = drawing.points[size_t(cp.point)].pos;
      for (const bool in : {true, false}) {
        if (cp.handles_set) {
          float2 &handle = in ? cp.handle_in : cp.handle_out;
          const float2 from = in ? was.handle_in : was.handle_out;
          r_placed.handles.push_back({int(made.curve + c), int(i), in, at + handle, from, in ? was.wire_fit_in : was.wire_fit_out});
          handle = from;
        }
      }
    }
  }
  for (size_t i = 0; i < made.stored.points.size() && made.point + i < drawing.points.size(); i++) {
    float2 &pos = drawing.points[made.point + i].pos;
    r_placed.points.push_back({int(made.point + i), pos, made.stored.points[i].pos});
    pos = made.stored.points[i].pos;
  }
}

void artwork_put_where_shown(const Document &doc, Layer &layer, const std::vector<ArtworkMade> &made)
{
  Placed placed;
  for (const ArtworkMade &piece : made) {
    piece_places(layer.drawing, piece, placed);
  }
  placed_settle(doc, layer, placed);
  layer_touch(layer);
}

void FrameZeroEdit::made_from(uint64_t layer, std::vector<ArtworkMade> made)
{
  if (doc_) {
    made_[layer] = std::move(made);
  }
}

VectorDrawing drawing_drawn(const Document &doc, const Layer &layer)
{
  VectorDrawing drawing = layer_drawing(doc, layer);
  drawing_as_shown(doc, layer, drawing, true);
  return drawing;
}

void drawing_fits_add(VectorDrawing &drawing, const VectorDrawing &drawn)
{
  for (size_t c = 0; c < drawing.curves.size() && c < drawn.curves.size(); c++) {
    std::vector<CurvePoint> &points = drawing.curves[c].points;
    for (size_t i = 0; i < points.size() && i < drawn.curves[c].points.size(); i++) {
      for (const bool in : {true, false}) {
        CurvePoint &cp = points[i];
        const float2 fit = in ? drawn.curves[c].points[i].wire_fit_in : drawn.curves[c].points[i].wire_fit_out;
        /* (Past a line's open end there is nothing to fit.) */
        if (fit == float2() || (!drawing.curves[c].closed && i == (in ? 0 : points.size() - 1))) {
          continue;
        }
        float2 &handle = in ? cp.handle_in : cp.handle_out;
        handle += fit;
        /* Its rest such that its keys turn it here as they did. */
        (in ? cp.setup_in : cp.setup_out) = handle_from_change(handle, (in ? cp.change_in : cp.change_out) * -1.0f, in);
      }
    }
  }
}

/* Whether the drawings differ in more than what is picked. */
static bool artwork_differs(const VectorDrawing &a, const VectorDrawing &b)
{
  if (a == b) {
    return false;
  }
  VectorDrawing one = a, two = b;
  for (VectorDrawing *d : {&one, &two}) {
    d->active_point = 0;
    d->active_group = 0;
    for (MeshPoint &p : d->points) {
      p.selected = false;
    }
    drawing_deselect_handles(*d);
    for (Curve &curve : d->curves) {
      for (CurvePoint &cp : curve.points) {
        cp.edge_deselected = false;
      }
    }
  }
  return !(one == two);
}

bool FrameZeroEdit::finish()
{
  if (!doc_) {
    return true;
  }
  OANIM_PROFILE("frame_zero_edit_finish");
  Document &doc = *doc_;
  const Document &before = *before_;
  doc.placed_from = nullptr;
  /* Colours with keys given another: that is for the frame edited, where it is put again below. */
  struct ColorGiven {
    uint64_t layer = 0;
    int shape = 0;
    bool fill = false;
    Color color;
  };
  std::vector<ColorGiven> colors;
  each_layer(doc.layers, [&](Layer &layer) {
    if (layer.type != LayerType::Vector || layer.is_reference() || layer.frame_by_frame) {
      return;
    }
    each_color_part(layer.drawing, [&](Shape &shape, float &value, Channel<float> &ch, size_t /*part*/, bool fill) {
      const int s = int(&shape - layer.drawing.shapes.data());
      if (ch.has_last && value != ch.last &&
          (colors.empty() || colors.back().layer != layer.id || colors.back().shape != s || colors.back().fill != fill))
      {
        colors.push_back({layer.id, s, fill, fill ? shape.style.fill : shape.style.line});
      }
    });
    each_color_part(layer.drawing, [](Shape &, float &value, Channel<float> &ch, size_t, bool) {
      value = ch.has_last ? ch.last : value;
    });
  });
  /* New points get their ids, weights and neighbours' keys. */
  animation_record(doc);
  std::vector<Placed> placed;
  /* The drawings something was taken out of: what another has new may be that. */
  std::vector<uint64_t> taken_from;
  std::map<uint64_t, VectorDrawing> drawn;
  each_layer(doc.layers, [&](Layer &layer) {
    if (const auto it = given_.find(layer.id); it != given_.end()) {
      const VectorDrawing &given = it->second, &now = layer.drawing;
      if (now.points.size() < given.points.size() || curve_points_count(now) < curve_points_count(given)) {
        taken_from.push_back(layer.id);
      }
    }
  });
  each_layer(doc.layers, [&](Layer &layer) {
    if (layer.is_reference() || layer.type != LayerType::Vector) {
      return;
    }
    /* (A layer the edit made has all it holds put where it shows.) */
    const auto given = given_.find(layer.id);
    const Layer *was = layer_find(before, layer.id);
    static const VectorDrawing nothing;
    Placed of;
    of.layer = layer.id;
    const auto sources = [&]() {
      std::vector<GivenArtwork> from;
      if (was && given != given_.end()) {
        from.emplace_back(given->second, was->drawing, Transform2D(), false, false);
      }
      for (const uint64_t id : taken_from) {
        const Layer *source = id == layer.id ? nullptr : layer_find(before, id);
        if (source) {
          /* (A layer the edit made from one, as Separate does, lies where that does.) */
          const auto [as_drawn, fresh] = drawn.try_emplace(id);
          if (fresh) {
            as_drawn->second = drawing_drawn(before, *source);
          }
          from.emplace_back(as_drawn->second, source->drawing,
                            was ? place_to_place(layer_world_transform(before, layer.id).inverted(),
                                                 layer_world_transform(before, id)) :
                                  Transform2D(),
                            was == nullptr, true);
        }
      }
      return from;
    };
    /* What says itself where it was stored needs no looking for. */
    const auto made = made_.find(layer.id);
    if (made != made_.end()) {
      for (const ArtworkMade &piece : made->second) {
        piece_places(layer.drawing, piece, of);
      }
    }
    untouched_back(layer, given != given_.end() ? given->second : nothing, was ? was->drawing : nothing, sources, before, was, of);
    if (!of.points.empty() || !of.handles.empty()) {
      placed.push_back(std::move(of));
    }
  });
  animation_record(doc);
  doc.frame_current = before.frame_current;
  doc.child_edited.carry(doc.frame_current);
  doc.edit_frame_zero = true;
  animation_evaluate(doc, doc.frame_current);
  doc.frames_held = false;
  /* Half a pixel at the document's own size. */
  const float close_enough = 1.0f / std::max(float(doc.height), 1.0f);
  for (const Placed &of : placed) {
    Layer *layer = layer_find(doc, of.layer);
    if (!layer) {
      continue;
    }
    const Transform2D world = layer_world_transform(doc, of.layer);
    const float size = world.scale();
    const float off = placed_settle(doc, *layer, of) * size;
    if (!(off <= close_enough) || squashed_flat(world)) {
      const std::string name = layer->name;
      cancel();
      report_banner(ReportType::Warning,
                    name + " is folded, torn or squashed flat there by what bends it: draw it on frame 0, or where it lies flatter");
      return false;
    }
  }
  for (const ColorGiven &given : colors) {
    Layer *layer = layer_find(doc, given.layer);
    if (layer && given.shape < int(layer->drawing.shapes.size())) {
      Style &style = layer->drawing.shapes[size_t(given.shape)].style;
      (given.fill ? style.fill : style.line) = given.color;
    }
  }
  /* In Edit Frame 0 what was just moved is taken into the setup. */
  animation_record(doc);
  animation_evaluate(doc, doc.frame_current);
  /* Edit Drawing is for frame-by-frame layers' drawings: one selected along with them, whose artwork is every frame's,
   * isn't changed from here. */
  if (document_edits_drawing(doc)) {
    std::string kept;
    each_layer(doc.layers, [&](Layer &layer) {
      const Layer *was = layer.frame_by_frame || !given_.contains(layer.id) ? nullptr : layer_find(before, layer.id);
      if (was && artwork_differs(was->drawing, layer.drawing)) {
        kept = layer.name;
      }
    });
    if (!kept.empty()) {
      cancel();
      report_banner(ReportType::Warning, kept + " has the same artwork on every frame: change it on frame 0, or select it on its own");
      return false;
    }
  }
  each_layer(doc.layers, [&](Layer &layer) {
    if (given_.contains(layer.id)) {
      const Layer *was = layer_find(before, layer.id);
      if (was && *was == layer) {
        layer.revision = was->revision;
      }
      else {
        layer_touch(layer);
      }
    }
  });
  doc_ = nullptr;
  before_.reset();
  given_.clear();
  made_.clear();
  return true;
}

/* How far a point or handle, `change` from its rest, is from where its keys have it on `frame`. */
static float2 off_keys(const Channel<float2> &ch, float2 change, int frame)
{
  const float2 off = ch.animated() && ch.has_last ?
                         change - ch.from_action_bones - ch.fix_between - ch.evaluate(frame_from_start(frame)) :
                         float2();
  return length(off) > 1e-5f ? off : float2();
}

/* Whether anything keys where `d`'s points or handles are, on any timeline. */
static bool drawing_keyed(const VectorDrawing &d)
{
  const auto keyed = [](const Channel<float2> &ch) { return ch.animated() || !ch.actions.empty(); };
  return std::any_of(d.points.begin(), d.points.end(), [&](const MeshPoint &p) { return keyed(p.pos_keys); }) ||
         std::any_of(d.curves.begin(), d.curves.end(), [&](const Curve &curve) {
           return std::any_of(curve.points.begin(), curve.points.end(), [&](const CurvePoint &cp) {
             return keyed(cp.handle_in_keys) || keyed(cp.handle_out_keys);
           });
         });
}

/* Whether a bend carries what is there somewhere it can be taken back from. */
static bool goes_back(const Transform2D &by)
{
  const float size = by.a * by.a + by.b * by.b + by.c * by.c + by.d * by.d;
  return std::fabs(by.a * by.d - by.b * by.c) > 1e-4f * size;
}

/* How the bend of `layer` on `doc`'s frame, its points' `skins`, turns and sizes what moves each of them, for what is put in
 * between them to be given a share of. Bones move a place by the blend of what moves the points round it, so each point has its own; a deform
 * bends every place its own way, no blend of theirs, so all have the same: the middle of them. */
static std::vector<Transform2D> skins_shared(const Document &doc, const Layer &layer, std::vector<Transform2D> skins)
{
  if (!layer_is_deformed(doc, layer) || skins.empty()) {
    return skins;
  }
  Transform2D by{0.0f, 0.0f, 0.0f, 0.0f, 0.0f, 0.0f};
  const float share = 1.0f / float(skins.size());
  for (const Transform2D &skin : skins) {
    by.a += skin.a * share;
    by.b += skin.b * share;
    by.c += skin.c * share;
    by.d += skin.d * share;
  }
  return std::vector<Transform2D>(skins.size(), by);
}

/* `by`, which carries `from` to `to`. */
static Transform2D carrying(Transform2D by, float2 from, float2 to)
{
  const float2 at = by.apply_vector(from);
  by.tx = to.x - at.x;
  by.ty = to.y - at.y;
  return by;
}

/* Each point's place in `d`, by its id. */
static std::map<uint64_t, size_t> points_by_id(const VectorDrawing &d)
{
  std::map<uint64_t, size_t> at;
  for (size_t i = 0; i < d.points.size(); i++) {
    at[d.points[i].id] = i;
  }
  return at;
}

RestKnown::RestKnown(const Document &doc, const std::vector<Layer *> &layers, const Layer *into)
{
  if (!doc.placed_from) {
    return;
  }
  const Document &there = *doc.placed_from;
  there_ = &there;
  frame_ = there.frame_current;
  for (Layer *layer : layers) {
    const Layer *was = layer_find(there, layer->id);
    const bool takes = layer == into && layer->type == LayerType::Vector && !layer->is_reference();
    if (!was || layer->frame_by_frame || (!takes && (!draws_itself(*layer) || !drawing_points_move(was->drawing))) ||
        std::any_of(drawings_.begin(), drawings_.end(), [&](const Known &k) { return k.drawing == &layer->drawing; }))
    {
      continue;
    }
    VectorDrawing &drawing = layer->drawing;
    const VectorDrawing &shown = was->drawing;
    /* Just as it was given: not one changed since. */
    const auto same_places = [&](const std::vector<Transform2D> &skins) {
      for (size_t i = 0; i < drawing.points.size(); i++) {
        const float2 stored = shown.points[i].pos;
        if (drawing.points[i].id != shown.points[i].id ||
            drawing.points[i].pos != (skins.empty() ? stored : skins[i].apply(stored)))
        {
          return false;
        }
      }
      return true;
    };
    const auto same_curves = [&](const bool handles) {
      return std::equal(drawing.curves.begin(), drawing.curves.end(), shown.curves.begin(), shown.curves.end(),
                        [&](const Curve &a, const Curve &b) {
                          return std::equal(a.points.begin(), a.points.end(), b.points.begin(), b.points.end(),
                                            [&](const CurvePoint &x, const CurvePoint &y) {
                                              return x.point == y.point && (!handles || (x.handle_in == y.handle_in &&
                                                                                        x.handle_out == y.handle_out));
                                            });
                        });
    };
    /* What it can't have the rest of: `into` still takes what is new in it, its own left at rest as it shows. */
    const auto unknown = [&]() {
      if (takes) {
        drawings_.push_back({&drawing, shown.next_id});
      }
    };
    if (drawing.points.size() != shown.points.size() || !same_curves(false)) {
      unknown();
      continue;
    }
    /* Bent there, its points and handles are where that shows them. */
    const bool bent = !same_places({}) || !same_curves(true) ||
                      (takes && shown.points.empty() && layer_has_modifier_effect(there, *was, false));
    std::vector<Transform2D> skins;
    if (bent) {
      if (!layer_has_modifier_effect(there, *was, false) || (!takes && !drawing_keyed(shown))) {
        unknown();
        continue;
      }
      skins = layer_point_skins(there, *was);
      skins.resize(shown.points.size());
      if (!same_places(skins)) {
        unknown();
        continue;
      }
      skins = skins_shared(there, *was, std::move(skins));
      if (!std::all_of(skins.begin(), skins.end(), goes_back)) {
        unknown();
        continue;
      }
    }
    const auto take = [](Channel<float2> &ch, const Channel<float2> &from) {
      ch.from_action_bones = from.from_action_bones;
      ch.fix_between = from.fix_between;
      ch.last = from.last;
      ch.has_last = from.has_last;
    };
    for (size_t i = 0; i < shown.points.size(); i++) {
      drawing.points[i].setup_pos = shown.points[i].setup_pos;
      drawing.points[i].transform = shown.points[i].transform;
      take(drawing.points[i].pos_keys, shown.points[i].pos_keys);
      if (bent) {
        MeshPoint &p = drawing.points[i];
        p.transform = skins[i].apply_vector(p.transform);
        p.setup_pos = p.pos - p.transform;
        place_keys_carry(p.pos_keys, skins[i]);
      }
    }
    for (size_t c = 0; c < shown.curves.size(); c++) {
      for (size_t i = 0; i < shown.curves[c].points.size(); i++) {
        CurvePoint &cp = drawing.curves[c].points[i];
        const CurvePoint &from = shown.curves[c].points[i];
        cp.setup_in = from.setup_in;
        cp.setup_out = from.setup_out;
        cp.change_in = from.change_in;
        cp.change_out = from.change_out;
        take(cp.handle_in_keys, from.handle_in_keys);
        take(cp.handle_out_keys, from.handle_out_keys);
        for (const bool in : {true, false}) {
          if (float2 &handle = in ? cp.handle_in : cp.handle_out; bent) {
            const float2 there_shown = std::exchange(handle, in ? from.handle_in : from.handle_out);
            handle_keys_carry(cp, in, carrying(skins[size_t(cp.point)], handle, there_shown));
            handle = there_shown;
          }
        }
      }
    }
    Known known{&drawing, shown.next_id};
    if (bent) {
      known.bent = was;
      known.deformed = layer_is_deformed(there, *was);
      known.by = skins.empty() ? Transform2D() : skins.front();
      known.carried = drawing;
    }
    for (const MeshPoint &p : shown.points) {
      known.keyed = known.keyed && off_keys(p.pos_keys, p.transform, frame_) == float2();
    }
    for (const Curve &curve : shown.curves) {
      for (const CurvePoint &cp : curve.points) {
        known.keyed = known.keyed && off_keys(cp.handle_in_keys, cp.change_in, frame_) == float2() &&
                      off_keys(cp.handle_out_keys, cp.change_out, frame_) == float2();
      }
    }
    drawings_.push_back(known);
  }
}

/* Between two keys what was put in shows where its keys have it: anything else would go into the setup, and move it on
 * every frame it is keyed on. Whether that is so of a point, or of a handle of it: not where it was moved on since, for
 * its keys say nothing of its place then. In a bent drawing it is measured with its keys as they are stored: turned with the bend
 * they don't ease quite alike. */
bool RestKnown::as_keyed(const Known &known, const MeshPoint &p) const
{
  return known.keyed && (p.id == 0 || p.id >= known.next_id) && distance(p.pos, p.setup_pos + p.transform) < 1e-5f;
}

bool RestKnown::as_keyed(const Known &known, const MeshPoint &p, const CurvePoint &cp, bool in) const
{
  return known.keyed && (p.id == 0 || p.id >= known.next_id) &&
         distance(in ? cp.handle_in : cp.handle_out,
                  handle_from_change(in ? cp.setup_in : cp.setup_out, in ? cp.change_in : cp.change_out, in)) < 1e-5f;
}

void RestKnown::keys_unbend(const Known &known) const
{
  VectorDrawing &drawing = *known.drawing;
  const VectorDrawing &carried = known.carried, &stored = known.bent->drawing;
  const std::map<uint64_t, size_t> at = points_by_id(carried);
  std::multimap<uint64_t, std::pair<const CurvePoint *, const CurvePoint *>> handles;
  for (size_t c = 0; c < carried.curves.size(); c++) {
    for (size_t i = 0; i < carried.curves[c].points.size(); i++) {
      const CurvePoint &cp = carried.curves[c].points[i];
      handles.insert({carried.points[size_t(cp.point)].id, {&cp, &stored.curves[c].points[i]}});
    }
  }
  /* Where what was put in or moved is stored, to show there as it does here. */
  Layer layer = *known.bent;
  layer.drawing = drawing;
  Placed placed;
  for (size_t i = 0; i < drawing.points.size(); i++) {
    const MeshPoint &p = drawing.points[i];
    const auto was = at.find(p.id);
    if (p.id != 0 && was != at.end() && carried.points[was->second].pos == p.pos) {
      layer.drawing.points[i].pos = stored.points[was->second].pos;
    }
    else {
      placed.points.push_back({int(i), p.pos, std::nullopt});
    }
  }
  /* The one it was, where `same` holds for it. */
  const auto was_handle = [&](const CurvePoint &cp, const auto &same) -> const CurvePoint * {
    const uint64_t id = drawing.points[size_t(cp.point)].id;
    const auto [first, last] = id == 0 ? std::pair(handles.end(), handles.end()) : handles.equal_range(id);
    for (auto it = first; it != last; ++it) {
      if (same(*it->second.first)) {
        return it->second.second;
      }
    }
    return nullptr;
  };
  for (size_t c = 0; c < drawing.curves.size(); c++) {
    for (size_t i = 0; i < drawing.curves[c].points.size(); i++) {
      const CurvePoint &cp = drawing.curves[c].points[i];
      for (const bool in : {true, false}) {
        const float2 handle = in ? cp.handle_in : cp.handle_out;
        CurvePoint &to = layer.drawing.curves[c].points[i];
        if (const CurvePoint *was = was_handle(
                cp, [&](const CurvePoint &o) { return (in ? o.handle_in : o.handle_out) == handle; }))
        {
          (in ? to.handle_in : to.handle_out) = in ? was->handle_in : was->handle_out;
        }
        else if (cp.handles_set) {
          placed.handles.push_back({int(c), int(i), in, drawing.points[size_t(cp.point)].pos + handle, std::nullopt, std::nullopt});
        }
      }
    }
  }
  placed_settle(*there_, layer, placed);
  std::vector<Transform2D> back(drawing.points.size(), known.by);
  if (!known.deformed) {
    back = layer_point_skins(*there_, layer);
    back.resize(drawing.points.size());
  }
  for (Transform2D &by : back) {
    by = goes_back(by) ? by.inverted() : known.by.inverted();
  }
  for (size_t i = 0; i < drawing.points.size(); i++) {
    MeshPoint &p = drawing.points[i];
    const auto was = at.find(p.id);
    /* (What was left alone just as it is stored, to the last digit.) */
    if (p.id != 0 && was != at.end() && carried.points[was->second].pos_keys == p.pos_keys) {
      p.pos_keys = stored.points[was->second].pos_keys;
    }
    else {
      const bool keyed = as_keyed(known, p);
      const float2 change = back[i].apply_vector(p.transform);
      place_keys_carry(p.pos_keys, back[i]);
      p.pos = p.pos - (keyed ? back[i].inverted().apply_vector(off_keys(p.pos_keys, change, frame_)) : float2());
    }
  }
  for (size_t c = 0; c < drawing.curves.size(); c++) {
    for (size_t i = 0; i < drawing.curves[c].points.size(); i++) {
      CurvePoint &cp = drawing.curves[c].points[i];
      const CurvePoint &to = layer.drawing.curves[c].points[i];
      for (const bool in : {true, false}) {
        Channel<float2> &keys = in ? cp.handle_in_keys : cp.handle_out_keys;
        const float2 setup = in ? cp.setup_in : cp.setup_out;
        if (const CurvePoint *was = was_handle(cp, [&](const CurvePoint &o) {
              return (in ? o.setup_in : o.setup_out) == setup && (in ? o.handle_in_keys : o.handle_out_keys) == keys;
            }))
        {
          keys = in ? was->handle_in_keys : was->handle_out_keys;
        }
        else {
          float2 &handle = in ? cp.handle_in : cp.handle_out;
          const bool keyed = as_keyed(known, drawing.points[size_t(cp.point)], cp, in);
          const Transform2D by = carrying(back[size_t(cp.point)], handle, in ? to.handle_in : to.handle_out);
          handle_keys_carry(cp, in, by);
          const float2 change = in ? cp.change_in : cp.change_out;
          if (const float2 off = keyed ? off_keys(keys, change, frame_) : float2(); off != float2()) {
            handle = by.inverted().apply(handle_from_change(in ? cp.setup_in : cp.setup_out, change - off, in));
          }
        }
      }
    }
  }
}

RestKnown::~RestKnown()
{
  /* At rest as they are, as they were given. */
  const auto rest = [](Channel<float2> &ch) {
    ch.from_action_bones = {};
    ch.fix_between = {};
    ch.last = {};
  };
  for (const Known &known : drawings_) {
    VectorDrawing &drawing = *known.drawing;
    if (known.bent) {
      keys_unbend(known);
    }
    else {
      for (MeshPoint &p : drawing.points) {
        p.pos = p.pos - (as_keyed(known, p) ? off_keys(p.pos_keys, p.transform, frame_) : float2());
      }
      for (Curve &curve : drawing.curves) {
        for (CurvePoint &cp : curve.points) {
          for (const bool in : {true, false}) {
            const float2 change = in ? cp.change_in : cp.change_out;
            if (const float2 off = as_keyed(known, drawing.points[size_t(cp.point)], cp, in) ?
                                       off_keys(in ? cp.handle_in_keys : cp.handle_out_keys, change, frame_) :
                                       float2();
                off != float2())
            {
              (in ? cp.handle_in : cp.handle_out) =
                  handle_from_change(in ? cp.setup_in : cp.setup_out, change - off, in);
            }
          }
        }
      }
    }
    for (MeshPoint &p : drawing.points) {
      p.setup_pos = p.pos;
      p.transform = {};
      rest(p.pos_keys);
    }
    for (Curve &curve : drawing.curves) {
      for (CurvePoint &cp : curve.points) {
        cp.setup_in = cp.handle_in;
        cp.setup_out = cp.handle_out;
        cp.change_in = cp.change_out = {};
        rest(cp.handle_in_keys);
        rest(cp.handle_out_keys);
      }
    }
  }
}

bool splits_as_stored(const Document &doc, const Layer &layer)
{
  if (!(doc.edit_frame_zero || frames_empty_here(doc)) || frame_number(doc.frame_current) == 0) {
    return true;
  }
  /* (Edit Drawing refuses a layer whose artwork is every frame's: finish says so.) */
  if (frames_empty_here(doc) || (document_edits_drawing(doc) && !layer.frame_by_frame)) {
    return false;
  }
  if (!layer_has_modifier_effect(doc, layer, false) || layer_has_group_deforms(doc, layer, false) ||
      std::any_of(layer.modifiers.begin(), layer.modifiers.end(),
                  [](const Modifier &m) { return m.show && modifier_is_deform(m.type) && m.deform_layer != 0; }))
  {
    return true;
  }
  const std::vector<Transform2D> skins = layer_point_skins(doc, layer);
  return std::all_of(skins.begin(), skins.end(), [&](const Transform2D &skin) {
    const Transform2D &one = skins.front();
    const auto same = [](float a, float b) { return std::fabs(a - b) < 1e-5f; };
    return same(skin.a, one.a) && same(skin.b, one.b) && same(skin.c, one.c) && same(skin.d, one.d) &&
           same(skin.tx, one.tx) && same(skin.ty, one.ty);
  });
}

bool edits_go_into_setup(const Document &doc)
{
  return doc.edit_frame_zero && !document_edits_drawing(doc) && frame_number(doc.frame_current) != 0;
}

VectorDrawing drawing_given(const Document &doc, const Layer &layer)
{
  VectorDrawing drawing = layer.drawing;
  drawing_as_shown(doc, layer, drawing);
  return drawing;
}

}  // namespace oanim
