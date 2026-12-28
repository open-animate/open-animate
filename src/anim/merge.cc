#include "anim/merge.hh"

#include <algorithm>
#include <cmath>
#include <map>
#include <utility>

#include "anim/deform.hh"
#include "anim/shape_tree.hh"
#include "data/document.hh"
#include "data/fill_area.hh"

namespace oanim {

bool merge_takes_shape(const VectorDrawing &drawing, const Shape &shape, const std::vector<uint64_t> &ids)
{
  /* A sub shape acts in its own tree (and the Boolean's copies are its own), and one its tree left nothing of has no
   * outline to give. */
  if (shape.parent != 0 || shape.tree_empty) {
    return false;
  }
  if (!ids.empty() && std::find(ids.begin(), ids.end(), shape.id) == ids.end()) {
    return false;
  }
  /* (One with a hole, or in several pieces, has a run round each.) */
  return shape_closed_all(drawing, shape);
}

/* The own shapes a Boolean takes, by index: shown, going all the way round, the first the one the others act on. */
static std::vector<int> own_taken(const VectorDrawing &drawing, const std::vector<uint64_t> &own)
{
  std::vector<int> taken;
  for (int s = 0; s < int(drawing.shapes.size()); s++) {
    const Shape &shape = drawing.shapes[size_t(s)];
    if (!shape.hidden && shape.shown && merge_takes_shape(drawing, shape, own)) {
      taken.push_back(s);
    }
  }
  return taken;
}

/* With no closed shape in `now`, what a frame-by-frame layer shows: a shape in its other drawings that a Boolean takes
 * (`ids`; empty: any). Null: there is one now, or none in any. */
static const Shape *frames_shape_taken(const Document &doc, const Layer &of, const VectorDrawing &now,
                                       const std::vector<uint64_t> &ids)
{
  /* (A live copy shows its original's drawings, by its timing: it has none itself.) */
  const Layer *source = of.is_reference() ? layer_find(doc, of.reference_source) : nullptr;
  const Layer &layer = source ? *source : of;
  if (!layer.frame_by_frame || std::any_of(now.shapes.begin(), now.shapes.end(),
                                           [&](const Shape &shape) { return shape_closed_all(now, shape); }))
  {
    return nullptr;
  }
  for (const FrameDrawing &d : layer.frame_drawings) {
    if (d.vector && d.id != layer.frame_loaded) {
      for (const Shape &shape : d.vector->shapes) {
        if (!shape.hidden && shape.shown && merge_takes_shape(*d.vector, shape, ids)) {
          return &shape;
        }
      }
    }
  }
  return nullptr;
}

/* Puts a source's shapes into `dst` as sub shapes under shape id `parent`, at index `at` (in order): the first with the
 * source's Operation, Smoothing and Use Parent Line, the others joining it first (its own sub shapes, Union). Only the
 * curves they are on come in, with their points, moved into the layer's space (handles too). Its shapes have their own sub
 * shapes worked in. Returns how many shapes went in. */
static int source_put(VectorDrawing &dst, const MergeSource &source, uint64_t parent, int at)
{
  const VectorDrawing &src = *source.drawing;
  std::vector<int> picked;
  for (int s = 0; s < int(src.shapes.size()); s++) {
    const Shape &shape = src.shapes[size_t(s)];
    if (!shape.hidden && shape.shown && merge_takes_shape(src, shape, source.shapes)) {
      picked.push_back(s);
    }
  }
  /* What is left where both are, of a source whose own tree leaves nothing of it on this frame, is nothing: it goes in as
   * empty as it is. (Left out, the shape it cuts down was whole again.) */
  if (picked.empty() && source.op == ShapeOp::Intersect) {
    for (int s = 0; s < int(src.shapes.size()) && picked.empty(); s++) {
      Shape shape = src.shapes[size_t(s)];
      const bool empty = std::exchange(shape.tree_empty, false);
      if (empty && !shape.hidden && shape.shown && merge_takes_shape(src, shape, source.shapes)) {
        picked.push_back(s);
      }
    }
  }
  if (picked.empty() && source.blank && source.op == ShapeOp::Intersect) {
    Shape nothing;
    nothing.id = dst.next_id++;
    nothing.parent = parent;
    nothing.op = source.op;
    nothing.tree_empty = true;
    dst.shapes.insert(dst.shapes.begin() + std::clamp(at, 0, int(dst.shapes.size())), std::move(nothing));
    return 1;
  }
  if (picked.empty()) {
    return 0;
  }
  const Transform2D &t = source.to_layer;
  std::vector<int> curve_to(src.curves.size(), -1), point_to(src.points.size(), -1);
  const auto point_in = [&](int k) {
    if (point_to[size_t(k)] < 0) {
      MeshPoint p;
      const MeshPoint &from = src.points[size_t(k)];
      p.pos = t.apply(from.pos);
      p.setup_pos = p.pos;
      p.radius = from.radius;
      p.opacity = from.opacity;
      p.id = dst.next_id++;
      dst.points.push_back(std::move(p));
      point_to[size_t(k)] = int(dst.points.size()) - 1;
    }
    return point_to[size_t(k)];
  };
  std::vector<Shape> made;
  const auto shape_in = [&](int s) {
    Shape shape = src.shapes[size_t(s)];
    for (ShapeEdge &e : shape.edges) {
      if (curve_to[size_t(e.curve)] < 0) {
        Curve curve = src.curves[size_t(e.curve)];
        for (CurvePoint &cp : curve.points) {
          cp.point = point_in(cp.point);
          cp.handle_in = cp.setup_in = t.apply_vector(cp.handle_in);
          cp.handle_out = cp.setup_out = t.apply_vector(cp.handle_out);
        }
        dst.curves.push_back(std::move(curve));
        curve_to[size_t(e.curve)] = int(dst.curves.size()) - 1;
      }
      e.curve = curve_to[size_t(e.curve)];
    }
    shape.id = dst.next_id++;
    shape.smoothing_keys = {};
    shape.merged_fill = shape.merged_line = shape.merge_made = false;
    shape.line_edges.clear();
    return shape;
  };
  for (const int s : picked) {
    const bool first = made.empty();
    Shape shape = shape_in(s);
    shape.parent = first ? parent : made.front().id;
    shape.op = first ? source.op : ShapeOp::Union;
    shape.smoothing = first ? std::clamp(source.smoothing, 0.0f, SHAPE_SMOOTHING_MAX) : 0.0f;
    shape.use_parent_line = first ? source.use_parent_line : true;
    shape.shown = true;
    shape.hidden = false;
    shape.name = (first ? "" : "+") + shape.name;
    made.push_back(std::move(shape));
  }
  at = std::clamp(at, 0, int(dst.shapes.size()));
  dst.shapes.insert(dst.shapes.begin() + at, made.begin(), made.end());
  return int(made.size());
}

bool drawing_merge(VectorDrawing &drawing, const std::vector<uint64_t> &own, const std::vector<MergeSource> &sources)
{
  const std::vector<int> taken = own_taken(drawing, own);
  if (taken.empty()) {
    return false;
  }
  const int root = taken.front();
  const uint64_t root_id = drawing.shapes[size_t(root)].id;
  /* Its own sub shapes act after the Boolean (drawing_shape_tree_apply, at the end of the stack): out of the way while
   * the Boolean's work out. */
  std::vector<int> own_subs;
  for (int s = 0; s < int(drawing.shapes.size()); s++) {
    if (drawing.shapes[size_t(s)].parent == root_id) {
      own_subs.push_back(s);
      drawing.shapes[size_t(s)].parent = 0;
    }
  }
  /* The other own shapes join it first, then each source acts in turn: all at the end, so no shape before them moves. */
  const size_t had = drawing.shapes.size();
  std::vector<uint64_t> joined;
  for (size_t k = 1; k < taken.size(); k++) {
    Shape copy = drawing.shapes[size_t(taken[k])];
    /* Drawn by the first now, as a sub shape is. */
    drawing.shapes[size_t(taken[k])].hidden = true;
    drawing.shapes[size_t(taken[k])].merged_fill = drawing.shapes[size_t(taken[k])].merged_line = true;
    copy.id = drawing.next_id++;
    copy.parent = root_id;
    copy.op = ShapeOp::Union;
    copy.smoothing = 0.0f;
    copy.use_parent_line = true;
    copy.merge_made = false;
    /* With its own sub shapes, as drawn before. */
    std::vector<int> members = shape_tree_members(drawing, taken[k]);
    std::sort(members.begin(), members.end());
    std::map<uint64_t, uint64_t> id_to{{drawing.shapes[size_t(taken[k])].id, copy.id}};
    std::vector<Shape> subs;
    for (const int m : members) {
      if (m != taken[k]) {
        subs.push_back(drawing.shapes[size_t(m)]);
        subs.back().id = id_to[subs.back().id] = drawing.next_id++;
        drawing.shapes[size_t(m)].hidden = true;
      }
    }
    drawing.shapes.push_back(std::move(copy));
    for (Shape &sub : subs) {
      sub.parent = id_to[sub.parent];
      drawing.shapes.push_back(std::move(sub));
    }
  }
  for (const MergeSource &source : sources) {
    source_put(drawing, source, root_id, int(drawing.shapes.size()));
  }
  const bool acted = drawing_shape_tree_apply_one(drawing, root);
  for (const int s : own_subs) {
    drawing.shapes[size_t(s)].parent = root_id;
  }
  /* The shapes put in were the Boolean's alone: they go, but for those drawing their own line along the result
   * (sub_lines_own made them a line on the result's curves), kept apart from the drawing's own shapes (never picked
   * or merged again). Their curves and points stay, on no shape, drawing nothing. */
  for (size_t s = had; s < drawing.shapes.size(); s++) {
    Shape &shape = drawing.shapes[s];
    const bool own_line = acted && shape.merge_made && !shape.has_fill && !shape.merged_line;
    shape.parent = own_line ? MERGE_COPY_PARENT : 0;
    shape.hidden = !own_line;
  }
  for (size_t s = drawing.shapes.size(); s-- > had;) {
    if (drawing.shapes[s].hidden) {
      drawing.shapes.erase(drawing.shapes.begin() + std::ptrdiff_t(s));
    }
  }
  return acted || taken.size() > 1;
}

bool drawing_merge_apply(VectorDrawing &drawing, const std::vector<uint64_t> &own,
                         const std::vector<MergeSource> &sources)
{
  const std::vector<int> taken = own_taken(drawing, own);
  if (taken.empty()) {
    return false;
  }
  const uint64_t root_id = drawing.shapes[size_t(taken.front())].id;
  std::vector<uint64_t> ids;
  /* The other own shapes join it first. */
  std::vector<Shape> others;
  for (size_t k = 1; k < taken.size(); k++) {
    others.push_back(drawing.shapes[size_t(taken[k])]);
  }
  for (Shape &other : others) {
    other.parent = root_id;
    other.op = ShapeOp::Union;
    other.smoothing = 0.0f;
    other.use_parent_line = true;
    ids.push_back(other.id);
  }
  std::erase_if(drawing.shapes, [&](const Shape &x) { return std::find(ids.begin(), ids.end(), x.id) != ids.end(); });
  /* Its sub shapes already there stay, acting after: the Boolean's go in before them. */
  int at = int(drawing.shapes.size());
  for (int s = 0; s < int(drawing.shapes.size()); s++) {
    if (drawing.shapes[size_t(s)].parent == root_id) {
      at = s;
      break;
    }
    at = s + 1;
  }
  drawing.shapes.insert(drawing.shapes.begin() + at, others.begin(), others.end());
  int last = at + int(others.size()) - 1;
  int put = at + int(others.size());
  for (const MergeSource &source : sources) {
    /* (Its sub shapes worked in where it is, as while the Boolean is live: a Smoothing is a length there, and rounds
     * otherwise in a layer sized unevenly; taken in by two layers, its edges didn't meet.) */
    VectorDrawing shown = *source.drawing;
    drawing_shape_tree_apply(shown);
    MergeSource worked = source;
    worked.drawing = &shown;
    const int n = source_put(drawing, worked, root_id, put);
    if (n > 0) {
      last = put;
      put += n;
    }
  }
  if (last < at) {
    return false;
  }
  drawing_ensure_ids(drawing);
  return drawing_shape_apply(drawing, last);
}

static bool shown_in(const std::vector<Layer> &list, uint64_t id, bool *r_shown)
{
  for (const Layer &layer : list) {
    if (layer.id == id) {
      *r_shown = layer.shown_in_render();
      return true;
    }
    if (shown_in(layer.children, id, r_shown)) {
      *r_shown = *r_shown && layer.shown_in_render();
      return true;
    }
  }
  return false;
}

bool layer_shown_in_document(const Document &doc, uint64_t id)
{
  bool shown = false;
  return shown_in(doc.layers, id, &shown) && shown;
}

static bool merge_on(const Modifier &m, bool /*render*/)
{
  return m.type == ModifierType::Boolean && m.show;
}

/* The layers whose Boolean modifiers are being worked out: one asking for its own merge again (two
 * layers merging each other) stops there. On each thread its own. */
static thread_local std::vector<uint64_t> g_merging;

bool merge_target_acts(const Document &doc, const MergeTarget &t)
{
  /* Joined, a hidden layer is out of it; cutting, it cuts as a mask shape does, hidden or not. */
  return t.show && (t.op != ShapeOp::Union || layer_shown_in_document(doc, t.layer));
}

std::vector<MergeSource> merge_sources(const Document &doc, const Layer &layer, const Modifier &m, bool render,
                                       bool setup, std::vector<VectorDrawing> &r_drawings)
{
  const Transform2D to_layer = layer_world_transform(doc, layer.id).inverted();
  r_drawings.clear();
  r_drawings.reserve(m.merge_targets.size());
  std::vector<MergeSource> sources;
  for (const MergeTarget &t : m.merge_targets) {
    const Layer *target = layer_find(doc, t.layer);
    if (!target || target->id == layer.id || target->type != LayerType::Vector ||
        std::find(g_merging.begin(), g_merging.end(), target->id) != g_merging.end() || !merge_target_acts(doc, t))
    {
      continue;
    }
    r_drawings.push_back(setup ? target->drawing : layer_evaluated_drawing(doc, *target, render));
    MergeSource source;
    source.to_layer = to_layer * layer_world_transform(doc, target->id);
    source.shapes = t.shapes;
    source.op = t.op;
    source.smoothing = t.smoothing;
    source.use_parent_line = t.use_parent_line;
    source.blank = frames_shape_taken(doc, *target, r_drawings.back(), t.shapes) != nullptr;
    sources.push_back(std::move(source));
  }
  for (size_t i = 0; i < sources.size(); i++) {
    sources[i].drawing = &r_drawings[i];
  }
  return sources;
}

void merge_modifier_apply(const Document &doc, const Layer &layer, const Modifier &m, VectorDrawing &drawing,
                          bool render)
{
  if (std::find(g_merging.begin(), g_merging.end(), layer.id) != g_merging.end()) {
    return;
  }
  g_merging.push_back(layer.id);
  std::vector<VectorDrawing> drawings;
  const std::vector<MergeSource> sources = merge_sources(doc, layer, m, render, false, drawings);
  drawing_merge(drawing, m.merge_shapes, sources);
  g_merging.pop_back();
}

/* Calls `f(owner, modifier, target)` for each Boolean, on and shown, taking shapes from `layer`. */
template<typename F> static void each_merge_into(const Document &doc, const std::vector<Layer> &list,
                                                 const Layer &layer, bool render, F &&f)
{
  for (const Layer &owner : list) {
    for (const Modifier &m : owner.modifiers) {
      if (!merge_on(m, render) || owner.id == layer.id) {
        continue;
      }
      for (const MergeTarget &t : m.merge_targets) {
        if (t.layer == layer.id && layer_shown_in_document(doc, owner.id) && merge_target_acts(doc, t))
        {
          f(owner, m, t);
        }
      }
    }
    each_merge_into(doc, owner.children, layer, render, f);
  }
}

bool merge_takes_from(const Document &doc, const Layer &layer, bool render)
{
  if (layer_index_no_boolean_from(doc, layer.id)) {
    return false;
  }
  bool any = false;
  each_merge_into(doc, doc.layers, layer, render, [&](const Layer &, const Modifier &, const MergeTarget &) {
    any = true;
  });
  return any;
}

/* The shape of its own a Boolean of `owner` merges `t`'s into, whose fill and line it draws in place of theirs; null where
 * there is none. (A cutter is taken on the frames where there is no drawing to cut either; what would join one shows there.) */
static const Shape *merge_look(const Document &doc, const Layer &owner, const Modifier &m, const MergeTarget &t)
{
  const VectorDrawing &own = layer_drawing(doc, owner);
  const auto found = std::find_if(own.shapes.begin(), own.shapes.end(), [&](const Shape &s) {
    return !s.hidden && merge_takes_shape(own, s, m.merge_shapes);
  });
  const Shape *look = found != own.shapes.end() ? &*found : nullptr;
  return !look && t.op != ShapeOp::Union ? frames_shape_taken(doc, owner, own, m.merge_shapes) : look;
}

MergeUse merge_shape_use(const Document &doc, const Layer &layer, const Shape &shape)
{
  MergeUse use;
  const VectorDrawing &drawing = layer.drawing;
  for (const bool render : {false, true}) {
    each_merge_into(doc, doc.layers, layer, render, [&](const Layer &owner, const Modifier &m, const MergeTarget &t) {
      const Shape *look = merge_takes_shape(drawing, shape, t.shapes) ? merge_look(doc, owner, m, t) : nullptr;
      if (!look) {
        return;
      }
      if (!use.used) {
        use.by = owner.name;
      }
      use.used = true;
      use.fill |= look->has_fill;
      use.line |= look->has_outline;
    });
  }
  return use;
}

void merge_mark_taken(const Document &doc, const Layer &layer, VectorDrawing &drawing, bool render)
{
  if (layer_index_no_boolean_from(doc, layer.id)) {
    return;
  }
  each_merge_into(doc, doc.layers, layer, render, [&](const Layer &owner, const Modifier &m, const MergeTarget &t) {
    /* Only when the owner really has a shape of its own to merge them into; and only what it
     * draws (a fill layer takes the fills, an outline layer the lines). */
    const Shape *look = merge_look(doc, owner, m, t);
    if (!look) {
      return;
    }
    for (Shape &shape : drawing.shapes) {
      if (merge_takes_shape(drawing, shape, t.shapes)) {
        shape.merged_fill |= look->has_fill;
        shape.merged_line |= look->has_outline;
      }
    }
  });
}

}  // namespace oanim
