#include "anim/edit_frame_zero.hh"

#include <algorithm>
#include <cmath>
#include <utility>
#include <vector>

#include "anim/animation.hh"
#include "anim/deform.hh"
#include "anim/edit_pose.hh"
#include "anim/frame_by_frame.hh"
#include "anim/vector_deform.hh"
#include "core/log.hh"
#include "core/profile.hh"
#include "data/document.hh"
#include "data/layer.hh"

namespace oanim {

/* A drawing of its own (a reference's comes from its original). */
static bool draws_itself(const Layer &layer)
{
  return layer.type == LayerType::Vector && !layer.is_reference() && !layer.drawing.points.empty();
}

/* Where the drawing's points show in the layer's space, and its handles, put into `r_drawing`, which has the same points
 * and curves. */
static void drawing_as_shown(const Document &doc, const Layer &layer, VectorDrawing &r_drawing)
{
  const VectorDrawing &stored = layer.drawing;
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
  *doc_ = std::move(*before_);
  doc_ = nullptr;
  before_.reset();
  given_.clear();
}

namespace {

/* A curve's handle to show at `at` (layer space). */
struct HandlePlace {
  int curve = 0, index = 0;
  bool in = false;
  float2 at;
};

/* What a layer's drawing has that wasn't there, or was moved. */
struct Placed {
  uint64_t layer = 0;
  std::vector<std::pair<int, float2>> points;
  std::vector<HandlePlace> handles;
};

}  // namespace

/* Puts back at rest what `layer`'s drawing still has as it was given; what else it has, and where it is to show, goes in
 * `r_placed`. */
static void untouched_back(Layer &layer, const VectorDrawing &given, const VectorDrawing &rest, Placed &r_placed)
{
  std::map<uint64_t, size_t> by_id;
  for (size_t i = 0; i < given.points.size() && i < rest.points.size(); i++) {
    by_id[given.points[i].id] = i;
  }
  /* The handles each point had, as given and at rest. */
  struct Handles {
    float2 given_in, given_out, rest_in, rest_out;
    bool set = false;
  };
  std::multimap<uint64_t, Handles> handles;
  for (size_t c = 0; c < given.curves.size() && c < rest.curves.size(); c++) {
    for (size_t i = 0; i < given.curves[c].points.size() && i < rest.curves[c].points.size(); i++) {
      const CurvePoint &g = given.curves[c].points[i], &r = rest.curves[c].points[i];
      handles.insert({given.points[size_t(g.point)].id,
                      {g.handle_in, g.handle_out, handle_setup(r, true), handle_setup(r, false), r.handles_set}});
    }
  }
  VectorDrawing &now = layer.drawing;
  for (Curve &curve : now.curves) {
    const int c = int(&curve - now.curves.data());
    for (CurvePoint &cp : curve.points) {
      const int i = int(&cp - curve.points.data());
      const float2 at = now.points[size_t(cp.point)].pos;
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
        float2 &handle = in ? cp.handle_in : cp.handle_out;
        if (float2 back; rest_of(handle, back)) {
          handle = back;
        }
        else if (cp.handles_set) {
          r_placed.handles.push_back({c, i, in, at + handle});
        }
      }
    }
  }
  for (size_t i = 0; i < now.points.size(); i++) {
    MeshPoint &p = now.points[i];
    const auto it = by_id.find(p.id);
    if (it != by_id.end() && given.points[it->second].pos == p.pos) {
      p.pos = point_setup_pos(rest.points[it->second]) + p.pos_keys.from_action_bones;
    }
    else {
      r_placed.points.push_back({int(i), p.pos});
    }
  }
}

/* Puts what `placed` has where it shows at its places on the frame shown; how far off the worst point is left (layer
 * space). */
static float placed_settle(const Document &doc, Layer &layer, const Placed &placed)
{
  VectorDrawing &drawing = layer.drawing;
  const bool bent = layer_has_modifier_effect(doc, layer, false);
  const auto skins_now = [&]() {
    std::vector<Transform2D> skins = bent ? layer_point_skins(doc, layer) : std::vector<Transform2D>();
    skins.resize(drawing.points.size());
    return skins;
  };
  std::vector<Transform2D> skins = skins_now();
  for (const auto &[i, at] : placed.points) {
    drawing.points[size_t(i)].pos = skins[size_t(i)].inverted().apply(at);
  }
  if (bent && !placed.points.empty()) {
    skins = skins_now();
    std::vector<PointTarget> targets;
    for (const auto &[i, at] : placed.points) {
      const float2 stored = drawing.points[size_t(i)].pos;
      targets.push_back({i, at, skins[size_t(i)].inverted(), std::max(distance(stored, at), 0.05f), at, true});
    }
    layer_points_settle(doc, layer, targets);
    skins = skins_now();
  }
  for (const HandlePlace &h : placed.handles) {
    CurvePoint &cp = drawing.curves[size_t(h.curve)].points[size_t(h.index)];
    const float2 at = skins[size_t(cp.point)].apply(drawing.points[size_t(cp.point)].pos);
    (h.in ? cp.handle_in : cp.handle_out) = skins[size_t(cp.point)].inverted().apply_vector(h.at - at);
  }
  if (bent && !placed.handles.empty()) {
    std::vector<HandleTarget> targets;
    for (const HandlePlace &h : placed.handles) {
      const CurvePoint &cp = drawing.curves[size_t(h.curve)].points[size_t(h.index)];
      const float2 handle = h.in ? cp.handle_in : cp.handle_out;
      if (length(handle) > 1e-7f) {
        targets.push_back({h.curve, h.index, h.in, true, h.at, skins[size_t(cp.point)].inverted(), length(handle)});
      }
    }
    layer_handles_settle(doc, layer, targets);
  }
  float worst = 0.0f;
  for (const auto &[i, at] : placed.points) {
    worst = std::max(worst, distance(skins[size_t(i)].apply(drawing.points[size_t(i)].pos), at));
  }
  return worst;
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
  /* New points get their ids, weights and neighbours' keys. */
  animation_record(doc);
  std::vector<Placed> placed;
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
    untouched_back(layer, given != given_.end() ? given->second : nothing, was ? was->drawing : nothing, of);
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
    const float size = layer_world_transform(doc, of.layer).scale();
    const float off = placed_settle(doc, *layer, of) * size;
    if (!(off <= close_enough) || size < SQUASHED_FLAT) {
      const std::string name = layer->name;
      cancel();
      report_banner(ReportType::Warning,
                    name + " is folded, torn or squashed flat there by what bends it: draw it on frame 0, or where it lies flatter");
      return false;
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
      placed.points.push_back({int(i), p.pos});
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
          placed.handles.push_back({int(c), int(i), in, drawing.points[size_t(cp.point)].pos + handle});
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
