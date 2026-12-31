/* The shape tree's operators (anim/shape_tree.hh): making a shape a sub shape of another (a drop onto its row in the
 * Shapes list) and taking it out again, its Operation, Smoothing and eye, and Apply. */

#include "ops/shape_tree_ops.hh"

#include <algorithm>
#include <cstdlib>
#include <sstream>
#include <string>

#include "anim/animation.hh"
#include "anim/edit_pose.hh"
#include "anim/shape_tree.hh"
#include "core/id_text.hh"
#include "core/log.hh"
#include "data/document.hh"
#include "data/layer.hh"
#include "anim/edit_frame_zero.hh"
#include "ops/edit_ops.hh"
#include "ops/operator.hh"
#include "ops/undo.hh"
#include "wm/context.hh"

namespace oanim {

static constexpr unsigned UNDO = OPTYPE_REGISTER | OPTYPE_UNDO;

/* The layer an operator works on (layer=, else the active one), if it has a drawing of its own. */
static Layer *tree_layer(Context &C)
{
  Document &doc = *C.document;
  Layer *layer = op_has_arg(C, "layer") ? layer_by_name_or_id(doc, op_arg(C, "layer")) : document_active_layer(doc);
  if (!layer || !layer->has_drawing()) {
    report(ReportType::Error, "No layer with a drawing");
    return nullptr;
  }
  if (layer->is_reference()) {
    report(ReportType::Warning, "A copy (reference layer) keeps its original's shapes: Break Reference to change them");
    return nullptr;
  }
  if (layer->is_gradient()) {
    report(ReportType::Warning, "A gradient's one path is its colour stops");
    return nullptr;
  }
  return layer_locked_refused(*layer) ? nullptr : layer;
}

/* A shape named by name, id, or (from the active one) nothing: its index, or -1. */
static int shape_named(const Document &doc, const Layer &layer, const std::string &text)
{
  const VectorDrawing &d = layer.drawing;
  if (text.empty()) {
    return doc.active_shape_layer == layer.id ? drawing_shape_index(d, doc.active_shape) : -1;
  }
  if (const std::optional<uint64_t> only = id_from_text(text)) {
    return drawing_shape_index(d, *only);
  }
  for (int s = 0; s < int(d.shapes.size()); s++) {
    if (d.shapes[s].name == text) {
      return s;
    }
  }
  char *end = nullptr;
  const unsigned long long id = std::strtoull(text.c_str(), &end, 10);
  return end && *end == '\0' ? drawing_shape_index(d, uint64_t(id)) : -1;
}

static int shape_arg(Context &C, const Layer &layer, const char *key)
{
  const int s = shape_named(*C.document, layer, op_arg(C, key, ""));
  if (s < 0) {
    report(ReportType::Error, op_arg(C, key, "").empty() ? "No active shape" : layer.name + " has no shape \"" +
                                                                                    op_arg(C, key, "") + "\"");
  }
  return s;
}

/* The shapes an operator moves: shapes= (names or ids, a comma between), else the one shape= names (or the active one).
 * Those under another of them are left out, as they go along with it. Empty, having said why, if one isn't there. */
static std::vector<int> shapes_arg(Context &C, const Layer &layer)
{
  std::vector<int> picked;
  if (!op_has_arg(C, "shapes")) {
    if (const int s = shape_arg(C, layer, "shape"); s >= 0) {
      picked.push_back(s);
    }
    return picked;
  }
  std::stringstream list(op_arg(C, "shapes", ""));
  std::string name;
  while (std::getline(list, name, ',')) {
    const int s = name.empty() ? -1 : shape_named(*C.document, layer, name);
    if (s < 0) {
      report(ReportType::Error, layer.name + " has no shape \"" + name + "\"");
      return {};
    }
    picked.push_back(s);
  }
  if (picked.empty()) {
    report(ReportType::Error, "No shapes to move");
  }
  return shapes_topmost(layer.drawing, std::move(picked));
}

/* Every shape of the trees under `moving`. */
static std::vector<int> trees_members(const VectorDrawing &d, const std::vector<int> &moving)
{
  std::vector<int> out;
  for (const int s : moving) {
    for (const int m : shape_tree_members(d, s)) {
      out.push_back(m);
    }
  }
  return out;
}

/* Moves the shapes at `members` (whole trees, keeping their order) to stand together just above index `above` (one not among
 * them; -1: at the bottom). */
static void shapes_move_together(VectorDrawing &d, std::vector<int> members, int above)
{
  std::sort(members.begin(), members.end());
  std::vector<Shape> moved;
  for (const int m : members) {
    moved.push_back(d.shapes[size_t(m)]);
  }
  const uint64_t anchor = above >= 0 ? d.shapes[size_t(above)].id : 0;
  for (auto it = members.rbegin(); it != members.rend(); ++it) {
    d.shapes.erase(d.shapes.begin() + *it);
  }
  const int at = anchor != 0 ? drawing_shape_index(d, anchor) + 1 : 0;
  d.shapes.insert(d.shapes.begin() + at, moved.begin(), moved.end());
}

/* Puts the shapes at `moving` (each with its own tree) under shape `p` as its sub shapes, on top of the ones already
 * there, in the order they were in. */
static OpStatus make_sub_shape(Context &C, VectorDrawing &d, const std::vector<int> &moving, int p)
{
  const uint64_t parent = d.shapes[size_t(p)].id;
  bool changes = false;
  for (const int s : moving) {
    if (p == s || shape_is_under(d, p, d.shapes[size_t(s)].id)) {
      report(ReportType::Error, "A shape can't go under itself or one of its own sub shapes");
      return OpStatus::Cancelled;
    }
    if (!shape_closed_all(d, d.shapes[size_t(s)]) || !shape_closed_all(d, d.shapes[size_t(p)])) {
      report(ReportType::Error, "Only closed shapes can be sub shapes or have them");
      return OpStatus::Cancelled;
    }
    changes = changes || d.shapes[size_t(s)].parent != parent;
  }
  if (!changes) {
    return OpStatus::Cancelled;
  }
  const std::vector<int> members = trees_members(d, moving);
  /* On top of the parent's tree (as it is before this joins it): the last to act on it. A shape already under it
   * moves up too. */
  int top = p;
  for (const int m : shape_tree_members(d, p)) {
    if (std::find(members.begin(), members.end(), m) == members.end()) {
      top = std::max(top, m);
    }
  }
  for (const int s : moving) {
    Shape &shape = d.shapes[size_t(s)];
    /* One already under it keeps its Operation. */
    if (shape.parent != parent) {
      shape.parent = parent;
      shape.op = ShapeOp::Union;
    }
  }
  shapes_move_together(d, members, top);
  C.undo_name = moving.size() > 1 ? "Make Sub Shapes" : "Make Sub Shape";
  return OpStatus::Finished;
}

static bool shape_op_from(const std::string &text, ShapeOp *r_op)
{
  static const std::pair<const char *, ShapeOp> NAMES[] = {
      {"UNION", ShapeOp::Union}, {"SUBTRACT", ShapeOp::Subtract}, {"INTERSECT", ShapeOp::Intersect},
      {"EXCLUDE", ShapeOp::Exclude}};
  for (const auto &[name, op] : NAMES) {
    if (text == name) {
      *r_op = op;
      return true;
    }
  }
  return false;
}

static void tree_operator(const char *idname, const char *name, const char *description,
                          std::function<OpStatus(Context &)> exec, std::vector<OpProperty> props = {})
{
  OperatorType ot;
  ot.idname = idname;
  ot.name = name;
  ot.description = description;
  ot.flag = UNDO;
  ot.poll = [](Context &C) { return C.document != nullptr; };
  ot.exec = std::move(exec);
  ot.props = std::move(props);
  operators().add(std::move(ot));
}

void shape_tree_operators_register()
{
  tree_operator(
      "mesh.shape_parent_set", "Make Sub Shape",
      "Put a closed shape under another as its sub shape, or take it out",
      [](Context &C) {
        Layer *layer = tree_layer(C);
        if (!layer) {
          return OpStatus::Cancelled;
        }
        VectorDrawing &d = layer->drawing;
        const int s = shape_arg(C, *layer, "shape");
        if (s < 0) {
          return OpStatus::Cancelled;
        }
        const std::string parent_text = op_arg(C, "parent", "");
        if (parent_text.empty()) {
          /* Take Out of Parent: just above the tree it was in, with the look it kept. */
          if (d.shapes[size_t(s)].parent == 0) {
            return OpStatus::Cancelled;
          }
          const std::vector<int> members = shape_tree_members(d, s);
          /* The top of the tree it leaves, not counting what goes with it. */
          int top = shape_tree_root(d, s);
          for (const int m : shape_tree_members(d, top)) {
            if (std::find(members.begin(), members.end(), m) == members.end()) {
              top = std::max(top, m);
            }
          }
          d.shapes[size_t(s)].parent = 0;
          shapes_move_together(d, members, top);
          C.undo_name = "Take Out of Parent";
          return OpStatus::Finished;
        }
        const int p = shape_named(*C.document, *layer, parent_text);
        if (p < 0) {
          report(ReportType::Error, layer->name + " has no shape \"" + parent_text + "\"");
          return OpStatus::Cancelled;
        }
        return make_sub_shape(C, d, {s}, p);
      });

  tree_operator(
      "mesh.shape_move", "Move Shape",
      "Move shapes, with their sub shapes, in the stacking order",
      [](Context &C) {
        Layer *layer = tree_layer(C);
        if (!layer) {
          return OpStatus::Cancelled;
        }
        VectorDrawing &d = layer->drawing;
        const std::vector<int> moving = shapes_arg(C, *layer);
        const int t = !moving.empty() ? shape_named(*C.document, *layer, op_arg(C, "target", "")) : -1;
        if (moving.empty() || t < 0) {
          if (!moving.empty()) {
            report(ReportType::Error, layer->name + " has no shape \"" + op_arg(C, "target", "") + "\"");
          }
          return OpStatus::Cancelled;
        }
        const std::string place = op_arg(C, "place", "ABOVE");
        if (place == "INTO") {
          return make_sub_shape(C, d, moving, t);
        }
        if (place != "ABOVE" && place != "BELOW") {
          report(ReportType::Error, "place is ABOVE, BELOW or INTO");
          return OpStatus::Cancelled;
        }
        const uint64_t parent = d.shapes[size_t(t)].parent;
        for (const int s : moving) {
          if (t == s || shape_is_under(d, t, d.shapes[size_t(s)].id)) {
            return OpStatus::Cancelled;
          }
          if (parent != 0 && !shape_closed_all(d, d.shapes[size_t(s)])) {
            report(ReportType::Error, "Only closed shapes can be sub shapes");
            return OpStatus::Cancelled;
          }
        }
        std::vector<std::pair<uint64_t, uint64_t>> before;
        for (const Shape &x : d.shapes) {
          before.emplace_back(x.id, x.parent);
        }
        const std::vector<int> members = trees_members(d, moving);
        const auto goes = [&](int i) { return std::find(members.begin(), members.end(), i) != members.end(); };
        /* Above: over the target's whole tree. Below: under the target itself (the lowest of its tree), so beside
         * it among the sub shapes of the one it is under. */
        int anchor = -1;
        if (place == "ABOVE") {
          anchor = t;
          for (const int m : shape_tree_members(d, t)) {
            if (!goes(m)) {
              anchor = std::max(anchor, m);
            }
          }
        }
        else {
          for (int i = t - 1; i >= 0; i--) {
            if (!goes(i)) {
              anchor = i;
              break;
            }
          }
        }
        for (const int s : moving) {
          Shape &shape = d.shapes[size_t(s)];
          if (shape.parent == 0 && parent != 0) {
            shape.op = ShapeOp::Union;
          }
          shape.parent = parent;
        }
        shapes_move_together(d, members, anchor);
        std::vector<std::pair<uint64_t, uint64_t>> after;
        for (const Shape &x : d.shapes) {
          after.emplace_back(x.id, x.parent);
        }
        if (after == before) {
          return OpStatus::Cancelled;
        }
        if (moving.size() > 1) {
          C.undo_name = "Move Shapes";
        }
        return OpStatus::Finished;
      });

  tree_operator(
      "mesh.shape_op_set", "Set Operation",
      "What a sub shape does to its parent: Union, Subtract, Intersect or Exclude",
      [](Context &C) {
        Layer *layer = tree_layer(C);
        if (!layer) {
          return OpStatus::Cancelled;
        }
        const int s = shape_arg(C, *layer, "shape");
        ShapeOp op = ShapeOp::Union;
        if (s < 0 || !shape_op_from(op_arg(C, "op", ""), &op)) {
          if (s >= 0) {
            report(ReportType::Error, "op is UNION, SUBTRACT, INTERSECT or EXCLUDE");
          }
          return OpStatus::Cancelled;
        }
        Shape &shape = layer->drawing.shapes[size_t(s)];
        if (shape.parent == 0) {
          report(ReportType::Error, "Only a sub shape has an Operation");
          return OpStatus::Cancelled;
        }
        if (shape.op == op) {
          return OpStatus::Cancelled;
        }
        shape.op = op;
        return OpStatus::Finished;
      });

  tree_operator(
      "mesh.shape_smoothing_set", "Set Smoothing",
      "How far a sub shape rounds the corners where it crosses its parent",
      [](Context &C) {
        Layer *layer = tree_layer(C);
        if (!layer) {
          return OpStatus::Cancelled;
        }
        const int s = shape_arg(C, *layer, "shape");
        if (s < 0) {
          return OpStatus::Cancelled;
        }
        Shape &shape = layer->drawing.shapes[size_t(s)];
        if (shape.parent == 0) {
          report(ReportType::Error, "Only a sub shape has a Smoothing");
          return OpStatus::Cancelled;
        }
        const float value = std::clamp(op_arg_float(C, "value", shape.smoothing), 0.0f, SHAPE_SMOOTHING_MAX);
        if (value == shape.smoothing) {
          return OpStatus::Cancelled;
        }
        /* Edits not yet recorded belong to the frame they were made at. */
        animation_record(*C.document);
        shape.smoothing = value;
        return OpStatus::Finished;
      });

  tree_operator(
      "mesh.shape_show_set", "Show Shape",
      "Show or hide a shape",
      [](Context &C) {
        Layer *layer = tree_layer(C);
        if (!layer) {
          return OpStatus::Cancelled;
        }
        const int s = shape_arg(C, *layer, "shape");
        if (s < 0) {
          return OpStatus::Cancelled;
        }
        Shape &shape = layer->drawing.shapes[size_t(s)];
        const std::string show = op_arg(C, "show", "TOGGLE");
        const bool on = show == "TOGGLE" ? !shape.shown : show == "TRUE";
        if (show != "TOGGLE" && show != "TRUE" && show != "FALSE") {
          report(ReportType::Error, "show is TRUE, FALSE or TOGGLE");
          return OpStatus::Cancelled;
        }
        if (on == shape.shown) {
          return OpStatus::Cancelled;
        }
        shape.shown = on;
        C.undo_name = on ? "Show Shape" : "Hide Shape";
        return OpStatus::Finished;
      });

  tree_operator(
      "mesh.shape_apply", "Apply Sub Shape",
      "Bake a sub shape into the shape it is under",
      [](Context &C) {
        Layer *layer = tree_layer(C);
        if (!layer) {
          return OpStatus::Cancelled;
        }
        const int s = shape_arg(C, *layer, "shape");
        if (s < 0) {
          return OpStatus::Cancelled;
        }
        if (layer->drawing.shapes[size_t(s)].parent == 0) {
          report(ReportType::Error, "Only a sub shape can be applied");
          return OpStatus::Cancelled;
        }
        if (C.document->frame_current != 0) {
          report(ReportType::Warning, setup_only_text(*C.document, "apply"));
          return OpStatus::Cancelled;
        }
        /* The sub shapes applied (it and the ones below it, with theirs) that drew lines of their own: baked in, their
         * edges take the parent's line. */
        std::string own_lines;
        int own_count = 0;
        {
          const VectorDrawing &d = layer->drawing;
          const int p = drawing_shape_index(d, d.shapes[size_t(s)].parent);
          for (const int c : p >= 0 ? shape_children(d, d.shapes[size_t(p)].id) : std::vector<int>{}) {
            for (const int m : shape_tree_members(d, c)) {
              if (!d.shapes[size_t(m)].use_parent_line && d.shapes[size_t(m)].shown) {
                const std::string &name = d.shapes[size_t(m)].name;
                own_lines += (own_count++ > 0 ? ", " : "") + (name.empty() ? std::string("unnamed") : name);
              }
            }
            if (c == s) {
              break;
            }
          }
        }
        animation_record(*C.document);
        bool applied = false;
        {
          const RestKnown rest(*C.document, {layer});
          applied = drawing_shape_apply(layer->drawing, s);
        }
        if (!applied) {
          report(ReportType::Warning, "Nothing to apply: it is hidden, open, or leaves nothing");
          return OpStatus::Cancelled;
        }
        layer_touch(*layer);
        if (own_count > 0) {
          report(ReportType::Warning, "Applied: " + own_lines + (own_count == 1 ? "'s own line" : "'s own lines") +
                                          " went, the edges take the parent's line");
        }
        return OpStatus::Finished;
      });
}

}  // namespace oanim
