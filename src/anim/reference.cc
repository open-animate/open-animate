#include "anim/reference.hh"

#include <algorithm>
#include <optional>
#include <cctype>
#include <cmath>
#include <map>
#include <set>
#include <type_traits>
#include <vector>

#include "anim/animation.hh"
#include "anim/draw_order.hh"
#include "anim/edit_pose.hh"
#include "anim/frame_by_frame.hh"
#include "anim/switch.hh"
#include "core/log.hh"
#include "data/bones.hh"
#include "data/document.hh"
#include "data/layer.hh"
#include "text/text_outline.hh"

namespace oanim {

static bool same_color(Color a, Color b)
{
  return std::fabs(a.r - b.r) < 1e-4f && std::fabs(a.g - b.g) < 1e-4f && std::fabs(a.b - b.b) < 1e-4f &&
         std::fabs(a.a - b.a) < 1e-4f;
}

/* Every layer, parents before their children. */
template<typename F> static void visit_layers(std::vector<Layer> &layers, F &&f)
{
  for (Layer &layer : layers) {
    f(layer);
    visit_layers(layer.children, f);
  }
}

/* The path from the top of the tree down to a layer (its parents, then it). */
static bool layer_path_to(const std::vector<Layer> &layers, uint64_t id, std::vector<const Layer *> &r_path)
{
  for (const Layer &layer : layers) {
    r_path.push_back(&layer);
    if (layer.id == id || layer_path_to(layer.children, id, r_path)) {
      return true;
    }
    r_path.pop_back();
  }
  return false;
}

Style reference_swapped_style(const Layer &ref, const Style &style)
{
  Style s = style;
  for (const ReferenceSwap &sw : ref.reference.swaps) {
    if (sw.fill && same_color(style.fill, sw.from)) {
      s.fill = sw.to;
    }
    if (sw.line && same_color(style.line, sw.from)) {
      s.line = sw.to;
    }
  }
  return s;
}

static void apply_look(Shape &shape, const ReferenceLook &look)
{
  if (look.fill_set) {
    shape.style.fill = look.fill;
  }
  if (look.line_set) {
    shape.style.line = look.line;
  }
  if (look.width_set) {
    shape.style.line_width = look.line_width;
  }
  if (look.align_set) {
    shape.line_align = look.line_align;
  }
  if (look.brush_set) {
    shape.style.brush = look.brush;
  }
  if (look.has_fill_set) {
    shape.has_fill = look.has_fill;
  }
  if (look.has_outline_set) {
    shape.has_outline = look.has_outline;
  }
  shape.hidden = look.hidden;
}

/* The keys of a curve point's two handles: by its point and the neighbours they point toward. */
static ReferenceHandleKey handle_key(const VectorDrawing &d, const Curve &curve, int i, bool in)
{
  const int n = int(curve.points.size());
  const int j = in ? (i > 0 ? i - 1 : (curve.closed ? n - 1 : -1)) : (i + 1 < n ? i + 1 : (curve.closed ? 0 : -1));
  const uint64_t toward = j >= 0 && j != i ? d.points[curve.points[j].point].id : 0;
  return {d.points[curve.points[i].point].id, toward, in};
}

/* An edge's key: the ids of the points at either end, in curve order. */
static std::pair<uint64_t, uint64_t> edge_key(const VectorDrawing &d, const Curve &curve, int segment)
{
  int a, b;
  curve_segment_points(curve, segment, &a, &b);
  return {d.points[a].id, d.points[b].id};
}

/* An offset's value: as on the setup frame, or as now. */
static float2 offset_value(const ReferencePoint &o, bool setup)
{
  return setup && o.offset_keys.animated() ? o.offset_keys.evaluate(0) : o.offset;
}

/* `original` as `ref` shows it: its own changes on top. */
static VectorDrawing reference_built_from(const VectorDrawing &original, const Layer &ref, bool setup)
{
  const ReferenceSettings &rs = ref.reference;
  VectorDrawing d = setup || !rs.follow_animation ? drawing_setup_pose(original) : original;
  for (MeshPoint &p : d.points) {
    p.selected = false;
    if (const auto it = rs.points.find(p.id); it != rs.points.end()) {
      p.pos += offset_value(it->second, setup);
    }
    if (!rs.match_original) {
      const auto w = rs.weights.find(p.id);
      p.weights = w != rs.weights.end() ? w->second : std::vector<BoneWeight>{};
    }
  }
  for (Curve &curve : d.curves) {
    if (!rs.edges.empty()) {
      for (int s = 0; s < curve.segment_count(); s++) {
        if (const auto it = rs.edges.find(edge_key(d, curve, s)); it != rs.edges.end()) {
          curve.points[s].edge_hidden = it->second;
        }
      }
    }
    for (int i = 0; i < int(curve.points.size()); i++) {
      CurvePoint &cp = curve.points[i];
      cp.select_in = cp.select_out = false;
      if (!rs.handles.empty()) {
        for (const bool in : {true, false}) {
          if (const auto it = rs.handles.find(handle_key(d, curve, i, in)); it != rs.handles.end()) {
            (in ? cp.handle_in : cp.handle_out) += offset_value(it->second, setup);
          }
        }
      }
    }
  }
  for (Shape &shape : d.shapes) {
    shape.style = reference_swapped_style(ref, shape.style);
    if (const auto it = rs.looks.find(shape.id); it != rs.looks.end()) {
      apply_look(shape, it->second);
    }
  }
  return d;
}

VectorDrawing reference_build(const Document &doc, const Layer &ref, bool setup)
{
  const Layer *source = layer_find(doc, ref.reference_source);
  if (!source || source->is_group()) {
    return ref.drawing;
  }
  return reference_built_from(source->drawing, ref, setup);
}

static bool same_curves(const std::vector<Curve> &a, const std::vector<Curve> &b)
{
  if (a.size() != b.size()) {
    return false;
  }
  for (size_t c = 0; c < a.size(); c++) {
    if (a[c].closed != b[c].closed || a[c].points.size() != b[c].points.size()) {
      return false;
    }
    for (size_t i = 0; i < a[c].points.size(); i++) {
      if (a[c].points[i].point != b[c].points[i].point) {
        return false;
      }
    }
  }
  return true;
}

/* Calls f(name, the reference's channel, its value, the original's value, built value) for each
 * layer channel a reference can follow. */
template<typename F> static void for_each_layer_channel(Layer &ref, const Layer &source, F &&f)
{
  ReferenceSettings &rs = ref.reference;
  f("position", ref.position_keys, ref.position, source.position, rs.built_position);
  f("rotation", ref.rotation_keys, ref.rotation, source.rotation, rs.built_rotation);
  f("scale", ref.scale_keys, ref.scale, source.scale, rs.built_scale);
  f("shear", ref.shear_keys, ref.shear, source.shear, rs.built_shear);
  f("opacity", ref.opacity_keys, ref.opacity, source.opacity, rs.built_opacity);
}

/* The layer channels it hasn't taken over show the original's (its animation too); keyed on the
 * reference, a channel is its own. */
static void follow_channels(Layer &ref, const Layer &source)
{
  ReferenceSettings &rs = ref.reference;
  for_each_layer_channel(ref, source, [&](const char *name, auto &ch, auto &value, const auto &original, auto &built) {
    if (ch.animated()) {
      rs.own_channels.insert(name);
    }
    if (!rs.own_channels.count(name)) {
      value = original;
      /* Not an edit of its own. */
      ch.last = value;
      ch.has_last = true;
    }
    built = value;
  });
}

/* A live copy of a text: its words and their box are its original's, as its letters are. */
static void build_text(const Document &doc, Layer &ref)
{
  const Layer *source = layer_find(doc, ref.reference_source);
  if (source && source->is_text() && ref.is_text()) {
    ref.text = source->text;
    ref.text_built = source->text_built;
  }
  else if (source && source->has_drawing() && ref.is_text()) {
    /* The original was made drawings (Convert to Vectors): the copy shows them on. */
    ref.type = LayerType::Vector;
    ref.text = ref.text_built = {};
  }
}

/* The original text's runs as the copy shows them: with its colour swaps and the looks its letters were given. */
static TextSettings reference_broken_text(const Layer &source, const Layer &ref)
{
  TextSettings text = source.text;
  for (TextRun &run : text.runs) {
    const Style style = reference_swapped_style(ref, run.style);
    if (!(style == run.style)) {
      run.style = style;
      run.material = 0;
    }
  }
  if (ref.reference.looks.empty()) {
    return text;
  }
  std::vector<int> chars;
  const VectorDrawing letters = text_outline_drawing(source.text, &chars);
  for (size_t s = 0; s < letters.shapes.size() && s < source.drawing.shapes.size(); s++) {
    const auto it = ref.reference.looks.find(source.drawing.shapes[s].id);
    if (it == ref.reference.looks.end()) {
      continue;
    }
    for (TextRun *run : text_runs_between(text, chars[s], chars[s] + 1)) {
      Shape shape;
      shape.style = run->style;
      shape.has_fill = run->has_fill;
      shape.has_outline = run->has_outline;
      apply_look(shape, it->second);
      run->material = shape.style == run->style ? run->material : 0;
      run->style = shape.style;
      run->has_fill = shape.has_fill && !shape.hidden;
      run->has_outline = shape.has_outline && !shape.hidden;
    }
  }
  text_tidy(text);
  return text;
}

static void build_one(const Document &doc, Layer &ref)
{
  build_text(doc, ref);
  ReferenceSettings &rs = ref.reference;
  /* What was picked stays picked: points by id, handles by curve point. */
  std::set<uint64_t> picked;
  for (const MeshPoint &p : ref.drawing.points) {
    if (p.selected) {
      picked.insert(p.id);
    }
  }
  VectorDrawing d = reference_build(doc, ref, false);
  for (MeshPoint &p : d.points) {
    p.selected = picked.count(p.id) > 0;
  }
  if (same_curves(d.curves, ref.drawing.curves)) {
    for (size_t c = 0; c < d.curves.size(); c++) {
      for (size_t i = 0; i < d.curves[c].points.size(); i++) {
        d.curves[c].points[i].select_in = ref.drawing.curves[c].points[i].select_in;
        d.curves[c].points[i].select_out = ref.drawing.curves[c].points[i].select_out;
      }
    }
  }
  /* Copied over the drawing it had rather than swapped for it: the points, curves and shapes stay
   * where they are in memory (their lists are refilled in place), so an editor drawing a row of
   * them when an undo step rebuilds the copy isn't left holding freed ones. */
  ref.drawing = d;
  rs.built = true;
  rs.built_ids.clear();
  rs.built_pos.clear();
  rs.built_radius.clear();
  rs.built_point_opacity.clear();
  rs.built_weights.clear();
  for (const MeshPoint &p : ref.drawing.points) {
    rs.built_ids.push_back(p.id);
    rs.built_pos.push_back(p.pos);
    rs.built_radius.push_back(p.radius);
    rs.built_point_opacity.push_back(p.opacity);
    rs.built_weights.push_back(p.weights);
  }
  rs.built_shapes = ref.drawing.shapes;
  rs.built_curves = ref.drawing.curves;
}

void references_build(Document &doc)
{
  visit_layers(doc.layers, [&](Layer &ref) {
    if (!ref.is_reference()) {
      return;
    }
    Layer *source = layer_find(doc, ref.reference_source);
    if (!source) {
      /* Its original is gone: it keeps what it showed, as an ordinary layer. */
      ref.reference_source = 0;
      ref.reference = ReferenceSettings();
      return;
    }
    follow_channels(ref, *source);
    if (ref.is_group() || source->is_group()) {
      return;
    }
    drawing_ensure_ids(source->drawing);
    build_one(doc, ref);
  });
}

/* Whether a point's weights only lost bones that are gone (deleting bones takes their weights off
 * every point, leaving at most an empty entry): not an edit to the copy, which rebuilds from its
 * original. */
static bool only_lost_gone_bones(const std::vector<BoneWeight> &now, const std::vector<BoneWeight> &was,
                                 const Layer *armature)
{
  const auto living = [&](const std::vector<BoneWeight> &weights) {
    std::vector<BoneWeight> kept;
    for (const BoneWeight &w : weights) {
      if (w.weight > 0.0f && armature && bone_find(*armature, w.bone)) {
        kept.push_back(w);
      }
    }
    return kept;
  };
  const std::vector<BoneWeight> kept = living(was);
  return kept.size() != was.size() && living(now) == kept;
}

/* Edits to one reference's drawing since it was built, into its overrides. */
static void capture_one(const Document &doc, Layer &ref)
{
  const Layer *source = layer_find(doc, ref.reference_source);
  ReferenceSettings &rs = ref.reference;
  if (!source || !rs.built) {
    return;
  }
  const VectorDrawing &d = ref.drawing;
  std::string refused;
  if (ref.is_text() && source->is_text() && !(ref.text == ref.text_built)) {
    report_banner(ReportType::Warning, "\"" + ref.name + "\": a copy's words follow its original (Break Reference to change "
                                       "them)");
  }
  bool refused_locked = false;
  const auto refuse = [&](const char *why) {
    if (refused.empty()) {
      refused = why;
      refused_locked = std::string(why).rfind("its points are locked", 0) == 0;
    }
  };

  bool same = d.points.size() == rs.built_ids.size() && d.shapes.size() == rs.built_shapes.size() &&
              same_curves(d.curves, rs.built_curves);
  for (size_t i = 0; same && i < d.points.size(); i++) {
    same = d.points[i].id == rs.built_ids[i];
  }
  for (size_t i = 0; same && i < d.shapes.size(); i++) {
    same = d.shapes[i].id == rs.built_shapes[i].id && d.shapes[i].edges == rs.built_shapes[i].edges;
  }
  if (!same) {
    refuse("a copy's points, curves and shapes come from its original, so they can't be added, deleted "
           "or rearranged here (Break Reference to change its drawing)");
  }
  else {
    /* What it shows built again from its original now. An edit that moved the original's points too (both picked, or a
     * group with Edit Descendants moved) has already moved the copy's that way: the offset is only what is left to
     * where the edit put them, or they would move twice. */
    std::optional<VectorDrawing> fresh;
    const auto rebuilt = [&]() -> const VectorDrawing & {
      if (!fresh) {
        fresh = reference_build(doc, ref, false);
      }
      return *fresh;
    };
    const auto moved = [](float2 v) { return std::fabs(v.x) > 1e-7f || std::fabs(v.y) > 1e-7f; };
    for (size_t i = 0; i < d.points.size(); i++) {
      const MeshPoint &p = d.points[i];
      float2 delta = p.pos - rs.built_pos[i];
      if (moved(delta)) {
        const VectorDrawing &again = rebuilt();
        if (i < again.points.size() && again.points[i].id == p.id) {
          delta = p.pos - again.points[i].pos;
        }
      }
      if (moved(delta)) {
        if (!rs.edit_points) {
          refuse("its points are locked: unlock them in the Reference tab (or the lock in the viewport header) to move them");
        }
        else {
          auto [it, added] = rs.points.try_emplace(p.id);
          if (added) {
            /* Nothing was moved before: a key made now starts from no offset. */
            it->second.offset_keys.last = float2();
            it->second.offset_keys.has_last = true;
          }
          it->second.offset += delta;
        }
      }
      if (p.radius != rs.built_radius[i]) {
        refuse("a copy's line widths follow its original");
      }
      if (i < rs.built_point_opacity.size() && p.opacity != rs.built_point_opacity[i]) {
        refuse("a copy's line opacity follows its original");
      }
      if (p.weights != rs.built_weights[i] &&
          !only_lost_gone_bones(p.weights, rs.built_weights[i],
                                layer_armature(doc, rs.match_original ? source->id : ref.id)))
      {
        if (rs.match_original) {
          refuse("its pose is Same as Original, so it moves with the original's bones (choose Own Bones in "
                 "the Reference tab to bind it yourself)");
        }
        else {
          rs.weights[p.id] = p.weights;
        }
      }
    }
    for (size_t c = 0; c < d.curves.size(); c++) {
      for (size_t i = 0; i < d.curves[c].points.size(); i++) {
        const CurvePoint &now = d.curves[c].points[i], &was = rs.built_curves[c].points[i];
        if (now.curvature != was.curvature) {
          refuse("a copy's curve types follow its original");
        }
        if (now.edge_hidden != was.edge_hidden && int(i) < d.curves[c].segment_count()) {
          /* Shown or hidden on this copy alone; back to the original's, it follows it again. */
          const auto key = edge_key(d, d.curves[c], int(i));
          bool original = false;
          if (c < source->drawing.curves.size() && i < source->drawing.curves[c].points.size()) {
            original = source->drawing.curves[c].points[i].edge_hidden;
          }
          if (now.edge_hidden == original) {
            rs.edges.erase(key);
          }
          else {
            rs.edges[key] = now.edge_hidden;
          }
        }
        /* Handles turned or lengthened (R or S on its points, or dragged): offsets, as points. */
        for (const bool in : {true, false}) {
          float2 delta = (in ? now.handle_in : now.handle_out) - (in ? was.handle_in : was.handle_out);
          if (!moved(delta)) {
            continue;
          }
          /* Less what the original's handle did in the same edit, as for points. */
          if (const VectorDrawing &again = rebuilt(); same_curves(again.curves, d.curves)) {
            const CurvePoint &fresh_point = again.curves[c].points[i];
            delta = (in ? now.handle_in : now.handle_out) - (in ? fresh_point.handle_in : fresh_point.handle_out);
            if (!moved(delta)) {
              continue;
            }
          }
          if (!rs.edit_points) {
            refuse("its points are locked: unlock them in the Reference tab (or the lock in the viewport header) to change its handles");
            continue;
          }
          auto [it, added] = rs.handles.try_emplace(handle_key(d, d.curves[c], int(i), in));
          if (added) {
            it->second.offset_keys.last = float2();
            it->second.offset_keys.has_last = true;
          }
          it->second.offset += delta;
        }
      }
    }
    for (size_t i = 0; i < d.shapes.size(); i++) {
      const Shape &now = d.shapes[i], &was = rs.built_shapes[i];
      const int si = drawing_shape_index(source->drawing, now.id);
      if (si < 0) {
        continue;
      }
      const Shape &original = source->drawing.shapes[si];
      const Style base = reference_swapped_style(ref, original.style);
      ReferenceLook look = rs.looks.count(now.id) ? rs.looks[now.id] : ReferenceLook();
      bool changed = false;
      if (!same_color(now.style.fill, was.style.fill)) {
        look.fill_set = !same_color(now.style.fill, base.fill);
        look.fill = now.style.fill;
        changed = true;
      }
      if (!same_color(now.style.line, was.style.line)) {
        look.line_set = !same_color(now.style.line, base.line);
        look.line = now.style.line;
        changed = true;
      }
      if (now.style.line_width != was.style.line_width) {
        look.width_set = now.style.line_width != base.line_width;
        look.line_width = now.style.line_width;
        changed = true;
      }
      if (now.line_align != was.line_align) {
        look.align_set = now.line_align != original.line_align;
        look.line_align = now.line_align;
        changed = true;
      }
      if (!(now.style.brush == was.style.brush)) {
        look.brush_set = !(now.style.brush == base.brush);
        look.brush = now.style.brush;
        changed = true;
      }
      if (now.has_fill != was.has_fill) {
        look.has_fill_set = now.has_fill != original.has_fill;
        look.has_fill = now.has_fill;
        changed = true;
      }
      if (now.has_outline != was.has_outline) {
        look.has_outline_set = now.has_outline != original.has_outline;
        look.has_outline = now.has_outline;
        changed = true;
      }
      if (now.hidden != was.hidden) {
        look.hidden = now.hidden;
        changed = true;
      }
      if (now.name != was.name) {
        refuse("a copy's shapes are named by its original");
      }
      if (changed) {
        if (look.empty()) {
          rs.looks.erase(now.id);
        }
        else {
          rs.looks[now.id] = look;
        }
      }
    }
  }
  if (!refused.empty()) {
    /* Beside the cursor too: what was just tried isn't allowed on a copy. Locked points say so in
     * a bold line, and where to unlock them. */
    if (refused_locked) {
      report_banner(ReportType::Warning, "\"" + ref.name + "\": " + refused,
                      "Go to the Reference tab in Properties to unlock", "Reference layer points locked");
    }
    else {
      std::string at_mouse = refused;
      at_mouse[0] = char(std::toupper(static_cast<unsigned char>(at_mouse[0])));
      report_banner(ReportType::Warning, "\"" + ref.name + "\": " + refused, at_mouse);
    }
  }
}

void references_capture(Document &doc)
{
  visit_layers(doc.layers, [&](Layer &ref) {
    if (!ref.is_reference()) {
      return;
    }
    if (const Layer *source = layer_find(doc, ref.reference_source)) {
      for_each_layer_channel(ref, *source, [&](const char *name, auto &ch, auto &value, const auto &, auto &built) {
        if (!(value == built) || ch.animated()) {
          ref.reference.own_channels.insert(name);
        }
      });
    }
    if (!ref.is_group()) {
      capture_one(doc, ref);
    }
  });
  references_build(doc);
}

/* The world transform of a layer's parents and its own transform, without a parent bone's. */
static Transform2D placement(const Document &doc, const std::vector<const Layer *> &path)
{
  const Layer &layer = *path.back();
  const Transform2D parents = path.size() > 1 ? layer_world_transform(doc, path[path.size() - 2]->id) : Transform2D();
  return parents * layer.local_transform();
}

Transform2D reference_match_transform(const Document &doc, const Layer &ref)
{
  const Layer *source = layer_find(doc, ref.reference_source);
  std::vector<const Layer *> path;
  if (!source || !layer_path_to(doc.layers, ref.id, path)) {
    return Transform2D();
  }
  /* The top reference: this one, or the outermost referenced group it is in. Its own transform
   * takes the place of its original's; everything below follows the original. */
  size_t top = path.size() - 1;
  while (top > 0 && path[top - 1]->is_reference()) {
    top--;
  }
  std::vector<const Layer *> top_path(path.begin(), path.begin() + top + 1);
  const Layer *source_top = layer_find(doc, path[top]->reference_source);
  std::vector<const Layer *> source_path;
  if (!source_top || !layer_path_to(doc.layers, source_top->id, source_path)) {
    return Transform2D();
  }
  const Transform2D ref_world = layer_world_transform(doc, ref.id);
  Transform2D source_place = placement(doc, source_path);
  /* In a copy of the group whose Parent Bone carries its original (put in a group of its own there), the bone moves it as
   * it does the rest of that copy: its original's place is the one that bone hasn't moved yet. */
  const bool copied_group = std::any_of(path.begin(), path.begin() + top, [](const Layer *l) { return l->is_reference(); });
  if (const Layer *by = copied_group ? layer_binding_group(doc, source_top->id) : nullptr;
      by && by->followed_bone() != 0 && !layer_binding_group(doc, path[top]->id) &&
      std::any_of(path.begin(), path.begin() + top, [&](const Layer *l) { return l->reference_source == by->id; }))
  {
    std::vector<const Layer *> by_path;
    layer_path_to(doc.layers, by->id, by_path);
    source_place = placement(doc, by_path) * layer_world_transform(doc, by->id).inverted() * source_place;
  }
  return ref_world.inverted() * placement(doc, top_path) * source_place.inverted() * layer_world_transform(doc, source->id);
}

void reference_set_match(Document &doc, Layer &ref, bool on)
{
  ReferenceSettings &rs = ref.reference;
  rs.match_original = on;
  if (on || !rs.weights.empty()) {
    return;
  }
  /* Its own weights start as the original's, for its own bone layer's bones of the same names. */
  const Layer *source = layer_find(doc, ref.reference_source);
  const Layer *from = source ? layer_armature(doc, source->id) : nullptr;
  const Layer *to = layer_armature(doc, ref.id);
  if (!source || !from || !to) {
    return;
  }
  for (const MeshPoint &p : source->drawing.points) {
    std::vector<BoneWeight> weights;
    for (const BoneWeight &w : p.weights) {
      const Bone *bone = bone_find(*from, w.bone);
      if (const Bone *own = bone ? bone_find_by_name(*to, bone->name) : nullptr) {
        weights.push_back({own->id, w.weight});
      }
    }
    if (!weights.empty()) {
      rs.weights[p.id] = std::move(weights);
    }
  }
}

bool reference_kind_from_identifier(const std::string &id, ReferenceKind *r_kind)
{
  static const std::pair<const char *, ReferenceKind> KINDS[] = {
      {"ALL", ReferenceKind::All},       {"POINTS", ReferenceKind::Points}, {"LOOKS", ReferenceKind::Looks},
      {"SWAPS", ReferenceKind::Swaps},   {"WEIGHTS", ReferenceKind::Weights}, {"POINT", ReferenceKind::Point},
      {"LOOK", ReferenceKind::Look},     {"SWAP", ReferenceKind::Swap},     {"CHANNELS", ReferenceKind::Channels},
      {"CHANNEL", ReferenceKind::Channel}, {"SELECTED", ReferenceKind::Selected}, {"STYLES", ReferenceKind::Styles}};
  for (const auto &[name, kind] : KINDS) {
    if (id == name) {
      *r_kind = kind;
      return true;
    }
  }
  return false;
}

/* The ids of the points picked on a reference. */
static std::set<uint64_t> picked_points(const Layer &ref)
{
  std::set<uint64_t> ids;
  for (const MeshPoint &p : ref.drawing.points) {
    if (p.selected) {
      ids.insert(p.id);
    }
  }
  return ids;
}

/* How many style settings a look changes (hiding aside). */
static int look_settings_count(const ReferenceLook &l)
{
  return int(l.fill_set) + int(l.line_set) + int(l.width_set) + int(l.brush_set) + int(l.has_fill_set) +
         int(l.has_outline_set) + int(l.align_set);
}

/* Clears one setting of a look ("fill", "line", "line_width", "line_align", "brush", "has_fill", "has_outline",
 * "hidden"). */
static void clear_look_setting(ReferenceLook &look, const std::string &setting)
{
  if (setting == "fill") {
    look.fill_set = false;
  }
  else if (setting == "line") {
    look.line_set = false;
  }
  else if (setting == "line_width") {
    look.width_set = false;
  }
  else if (setting == "line_align") {
    look.align_set = false;
  }
  else if (setting == "brush") {
    look.brush_set = false;
  }
  else if (setting == "has_fill") {
    look.has_fill_set = false;
  }
  else if (setting == "has_outline") {
    look.has_outline_set = false;
  }
  else if (setting == "hidden") {
    look.hidden = false;
  }
}

int reference_revert(Document &doc, Layer &ref, ReferenceKind kind, uint64_t which, const std::string &detail)
{
  (void)doc;
  ReferenceSettings &rs = ref.reference;
  int gone = 0;
  const bool all = kind == ReferenceKind::All;
  if (all || kind == ReferenceKind::Points) {
    gone += int(rs.points.size() + rs.handles.size());
    rs.points.clear();
    rs.handles.clear();
  }
  if (all || kind == ReferenceKind::Channels) {
    gone += int(rs.own_channels.size());
    for (const std::string &name : std::set<std::string>(rs.own_channels)) {
      reference_sync_channel(ref, name);
    }
  }
  if (kind == ReferenceKind::Channel && rs.own_channels.count(detail)) {
    reference_sync_channel(ref, detail);
    gone++;
  }
  if (all || kind == ReferenceKind::Looks) {
    gone += int(rs.looks.size() + rs.edges.size());
    rs.looks.clear();
    rs.edges.clear();
  }
  if (all || kind == ReferenceKind::Swaps || kind == ReferenceKind::Styles) {
    gone += int(rs.swaps.size());
    rs.swaps.clear();
  }
  if (kind == ReferenceKind::Styles) {
    /* Every look but hiding. */
    for (auto it = rs.looks.begin(); it != rs.looks.end();) {
      const bool hidden = it->second.hidden;
      gone += look_settings_count(it->second) > 0;
      it->second = ReferenceLook();
      it->second.hidden = hidden;
      it = it->second.empty() ? rs.looks.erase(it) : std::next(it);
    }
  }
  if (all || kind == ReferenceKind::Weights) {
    gone += int(rs.weights.size());
    rs.weights.clear();
  }
  if (kind == ReferenceKind::Point || kind == ReferenceKind::Selected) {
    const std::set<uint64_t> ids = kind == ReferenceKind::Point ? std::set<uint64_t>{which} : picked_points(ref);
    gone += int(std::erase_if(rs.points, [&](const auto &e) { return ids.count(e.first) > 0; }));
    gone += int(std::erase_if(rs.handles, [&](const auto &e) { return ids.count(e.first.point) > 0; }));
  }
  if (kind == ReferenceKind::Look) {
    if (detail.empty()) {
      gone += int(rs.looks.erase(which));
    }
    else if (const auto it = rs.looks.find(which); it != rs.looks.end()) {
      clear_look_setting(it->second, detail);
      gone++;
      if (it->second.empty()) {
        rs.looks.erase(it);
      }
    }
  }
  if (kind == ReferenceKind::Swap && which < rs.swaps.size()) {
    rs.swaps.erase(rs.swaps.begin() + std::ptrdiff_t(which));
    gone++;
  }
  return gone;
}

/* Which actions a change may be put in the keys of (none given: any). */
using ActionTaken = std::function<bool(const std::string &)>;

/* The frames an offset keys a channel at: every frame either has a key (none for a still offset). */
static std::set<int> offset_frames(const Channel<float2> &ch, const ReferencePoint &o)
{
  std::set<int> frames;
  if (!o.offset_keys.animated()) {
    return frames;
  }
  frames.insert(0);
  for (const Key<float2> &k : ch.keys) {
    frames.insert(k.frame);
  }
  for (const Key<float2> &k : o.offset_keys.keys) {
    frames.insert(k.frame);
  }
  return frames;
}

/* An offset (`at_setup` on frame 0), and what it goes on, in the timeline of action `name`, which isn't open: each in
 * `r_offset` and `r_channel` as if it were, starting from the setup, which an action's keys leave out. */
static void offset_in_action(const std::string &name, const Channel<float2> &ch, const ReferencePoint &o, float2 at_setup,
                             ReferencePoint &r_offset, Channel<float2> &r_channel)
{
  const auto opened = [&](const Channel<float2> &c, float2 start) {
    Channel<float2> out = c;
    const auto it = c.actions.find(name);
    out.keys = it == c.actions.end() ? std::vector<Key<float2>>() : it->second;
    if (!out.keys.empty()) {
      if (out.keys.front().frame != 0) {
        Key<float2> first = out.keys.front();
        first.frame = 0;
        out.keys.insert(out.keys.begin(), first);
        out.keys.front().posed = false;
      }
      (out.keys.front().posed ? out.keys.front().rest : out.keys.front().value) = start;
    }
    return out;
  };
  r_offset = o;
  r_offset.offset_keys = opened(o.offset_keys, at_setup);
  r_channel = opened(ch, float2());
}

/* The keys made of the two, an action's start left out again (not the main timeline's, ""). */
static void offset_action_keep(Channel<float2> &ch, const std::string &name, Channel<float2> &made)
{
  if (!name.empty() && !made.keys.empty() && made.keys.front().frame == 0 && !made.keys.front().posed) {
    made.keys.erase(made.keys.begin());
  }
  if (!made.keys.empty()) {
    ch.actions[name] = made.keys;
  }
}

/* The actions, but for the one open, that a channel or an offset for it has keys in: those `takes` lets it have. */
static std::set<std::string> offset_actions(const Channel<float2> &ch, const ReferencePoint &o, const ActionTaken &takes)
{
  std::set<std::string> names;
  for (const auto &[name, keys] : ch.actions) {
    names.insert(name);
  }
  for (const auto &[name, keys] : o.offset_keys.actions) {
    if (!takes || takes(name)) {
      names.insert(name);
    }
  }
  return names;
}

/* Adds a reference's offset to a point of the original: to its setup position (frame 0's offset)
 * and, for a keyed offset, to its Transform keys (the rest of it), in every timeline. */
static void add_offset(MeshPoint &p, const ReferencePoint &o, const ActionTaken &takes = {})
{
  Channel<float2> &ch = p.pos_keys;
  const float2 at_setup = o.offset_keys.animated() ? o.offset_keys.evaluate(0) : o.offset;
  const float2 now = p.pos - p.setup_pos;
  const auto add = [&](Channel<float2> &to, const ReferencePoint &from, float2 still) {
    std::vector<std::pair<int, float2>> values;
    for (const int f : offset_frames(to, from)) {
      values.push_back({f, (to.animated() ? to.evaluate(f) : still) + from.offset_keys.evaluate(f) - at_setup});
    }
    for (const auto &[f, v] : values) {
      to.set_key(f, v);
    }
  };
  for (const std::string &name : offset_actions(ch, o, takes)) {
    ReferencePoint from;
    Channel<float2> to;
    offset_in_action(name, ch, o, at_setup, from, to);
    if (from.offset_keys.animated()) {
      add(to, from, float2());
      offset_action_keep(ch, name, to);
    }
  }
  if (o.offset_keys.animated()) {
    add(ch, o, now);
  }
  p.setup_pos += at_setup;
  p.pos += o.offset;
  p.transform = p.pos - p.setup_pos;
  ch.last = p.transform;
  ch.has_last = true;
}

/* A handle's keys in one timeline, its setup handle going from `was_setup` to `new_setup` and `offset` (at a frame) added
 * to it. */
static void handle_keys_offset(Channel<float2> &ch, bool in, float2 was_setup, float2 was_change, float2 new_setup,
                               const std::set<int> &frames, const std::function<float2(int)> &offset)
{
  const Channel<float2> was = ch;
  const auto shown_at = [&](int f) {
    return handle_from_change(was_setup, was.animated() ? was.evaluate(f) : was_change, in) + offset(f);
  };
  std::vector<std::pair<int, float2>> values;
  float turn = 0.0f;
  for (const int f : frames) {
    const float2 c = handle_change(new_setup, shown_at(f), turn, in);
    turn = c.x;
    values.push_back({f, c});
  }
  for (const auto &[f, v] : values) {
    ch.set_key(f, v);
  }
  /* The offset adds as a straight move between its keys, but the keys made turn and stretch the handle: where the two
   * part, a key more, the one furthest off first, until every frame between shows as it did. */
  if (frames.size() > 1) {
    std::set<int> keyed = frames;
    for (int round = 0; round < 256; round++) {
      int worst_frame = -1;
      float worst = 1e-5f;
      for (int f = *frames.begin(); f <= *frames.rbegin(); f++) {
        const float off = length(handle_from_change(new_setup, ch.evaluate(f), in) - shown_at(f));
        if (off > worst && !keyed.count(f)) {
          worst = off;
          worst_frame = f;
        }
      }
      if (worst_frame < 0) {
        break;
      }
      ch.set_key(worst_frame, handle_change(new_setup, shown_at(worst_frame), ch.evaluate(worst_frame).x, in));
      keyed.insert(worst_frame);
    }
  }
}

/* The same for a handle: the offsets add to the handle itself, its Angle and Length worked out
 * again from the setup handle they make. */
static void add_handle_offset(CurvePoint &cp, bool in, const ReferencePoint &o, const ActionTaken &takes = {})
{
  Channel<float2> &ch = in ? cp.handle_in_keys : cp.handle_out_keys;
  float2 &handle = in ? cp.handle_in : cp.handle_out;
  float2 &setup = in ? cp.setup_in : cp.setup_out;
  float2 &change = in ? cp.change_in : cp.change_out;
  const float2 at_setup = o.offset_keys.animated() ? o.offset_keys.evaluate(0) : o.offset;
  const float2 was_setup = handle_setup(cp, in), new_setup = was_setup + at_setup;
  const auto frames_of = [](const Channel<float2> &c, const ReferencePoint &from) {
    std::set<int> all = offset_frames(c, from);
    for (const Key<float2> &k : c.keys) {
      all.insert(k.frame);
    }
    return all;
  };
  for (const std::string &name : offset_actions(ch, o, takes)) {
    ReferencePoint from;
    Channel<float2> to;
    offset_in_action(name, ch, o, at_setup, from, to);
    if (takes && !takes(name)) {
      from.offset_keys.keys.clear();
    }
    /* (Its own keys there turn the setup handle, which moves: worked out again though the offset isn't keyed there.) */
    handle_keys_offset(to, in, was_setup, float2(), new_setup, frames_of(to, from),
                       [&](int f) { return from.offset_keys.animated() ? from.offset_keys.evaluate(f) : at_setup; });
    offset_action_keep(ch, name, to);
  }
  handle_keys_offset(ch, in, was_setup, change, new_setup, frames_of(ch, o),
                     [&](int f) { return o.offset_keys.animated() ? o.offset_keys.evaluate(f) : o.offset; });
  setup = new_setup;
  handle += o.offset;
  change = handle_change(setup, handle, change.x, in);
  ch.last = change;
  ch.has_last = true;
}

/* Adds a reference's handle offsets to a drawing's handles (and their keys). `only`: just those of
 * this point (0: all). Returns how many. */
static int add_handle_offsets(VectorDrawing &d, const ReferenceSettings &rs, uint64_t only,
                              const ActionTaken &takes = {})
{
  int n = 0;
  for (Curve &curve : d.curves) {
    for (int i = 0; i < int(curve.points.size()); i++) {
      CurvePoint &cp = curve.points[i];
      for (const bool in : {true, false}) {
        const ReferenceHandleKey key = handle_key(d, curve, i, in);
        if (only != 0 && key.point != only) {
          continue;
        }
        if (const auto it = rs.handles.find(key); it != rs.handles.end()) {
          add_handle_offset(cp, in, it->second, takes);
          cp.handles_set = true;
          n++;
        }
      }
    }
  }
  return n;
}

/* The modifiers a Match Original reference shows through, as an ordinary layer's own (stack_evaluated in
 * src/anim/deform.cc): the original's stack in its order, its bones being the reference's own Armature where it has one,
 * else the original's where it is `in_bones` (in the same bone layer, the same pose), and its Booleans left out (they never showed); then the reference's own
 * Booleans, which come last. Its own other modifiers didn't show: they are kept, turned off. */
static std::vector<Modifier> reference_shown_modifiers(const Layer &source, const Layer &ref, bool in_bones)
{
  std::vector<Modifier> stack;
  const auto own_armature = std::find_if(ref.modifiers.begin(), ref.modifiers.end(),
                                         [](const Modifier &m) { return m.type == ModifierType::Armature; });
  bool armature_placed = false;
  for (const Modifier &m : source.modifiers) {
    if (m.type == ModifierType::Boolean) {
      continue;
    }
    if (m.type == ModifierType::Armature) {
      if (!armature_placed && (own_armature != ref.modifiers.end() || in_bones)) {
        stack.push_back(own_armature != ref.modifiers.end() ? *own_armature : m);
        armature_placed = true;
      }
      continue;
    }
    stack.push_back(m);
  }
  for (const Modifier &m : ref.modifiers) {
    if (m.type == ModifierType::Armature) {
      if (!armature_placed) {
        stack.push_back(m);
        armature_placed = true;
      }
      continue;
    }
    Modifier own = m;
    if (m.type != ModifierType::Boolean) {
      own.show = false;
    }
    stack.push_back(own);
  }
  return stack;
}

/* One drawing of `source`'s as an ordinary layer's own: built without the reference's offsets, which then go into its
 * points and their keys. */
static VectorDrawing reference_broken_drawing(const VectorDrawing &original, const Layer &ref)
{
  Layer plain = ref;
  plain.reference.points.clear();
  plain.reference.handles.clear();
  VectorDrawing d = reference_built_from(original, plain, false);
  if (!ref.reference.follow_animation) {
    /* Only the original's setup shape showed: none of its animation, on any timeline. */
    const auto still = [](auto &ch) {
      ch.keys.clear();
      ch.actions.clear();
      ch.action_setup.clear();
    };
    for (MeshPoint &p : d.points) {
      still(p.pos_keys);
      still(p.radius_keys);
    }
    for (Curve &curve : d.curves) {
      for (CurvePoint &cp : curve.points) {
        still(cp.curvature_keys);
        still(cp.handle_in_keys);
        still(cp.handle_out_keys);
      }
    }
  }
  add_handle_offsets(d, ref.reference, 0);
  for (MeshPoint &p : d.points) {
    if (const auto it = ref.reference.points.find(p.id); it != ref.reference.points.end()) {
      add_offset(p, it->second);
    }
  }
  std::erase_if(d.shapes, [](const Shape &s) { return s.hidden; });
  return d;
}

/* Gives `layer` the Parent Bone of `by`, with its settings. */
static void bone_taken(Layer &layer, const Layer &by)
{
  layer.parent_bone = by.parent_bone;
  layer.parent_bone_points = by.parent_bone_points;
  layer.parent_bone_curve = by.parent_bone_curve;
  layer.parent_bone_chain_end = by.parent_bone_chain_end;
  layer.parent_bone_attach = by.parent_bone_attach;
  layer.parent_bone_turn = by.parent_bone_turn;
}

/* Where a layer has to be on a frame (FRAME_POSE too), in its group's space, as its keys hold it: without what actions
 * add. */
struct FramePlace {
  int frame = 0;
  float2 position, shear, scale;
  float rotation = 0.0f;
};

/* How far off a place may be on any frame: a tenth of a pixel, and as little for a layer turned, scaled and tilted. */
static constexpr float PLACE_OFF = 2e-4f, PLACE_TURN_OFF = 0.01f;

/* `t` as `layer`'s own position, rotation, shear and scale, as near as they come to those it has: flipped as it is, its X
 * axis tilted as much. `layer` keeps its turn and size where it has no width or height. */
static FramePlace place_of(const Transform2D &t, const Layer &layer, int frame)
{
  FramePlace place{frame, t.apply({}), layer.shear, layer.scale, layer.rotation};
  if (std::fabs(layer.scale.x) < 1e-6f || std::fabs(layer.scale.y) < 1e-6f) {
    return place;
  }
  Layer made;
  made.set_local_transform(t, layer.scale.x < 0.0f);
  place.rotation = made.rotation - layer.shear.x;
  place.shear.y = made.shear.y + layer.shear.x;
  place.scale = made.scale;
  return place;
}

/* Whether a reference took over any of its original's transform. */
static bool placed_itself(const Layer &ref)
{
  const std::set<std::string> &own = ref.reference.own_channels;
  return own.count("position") || own.count("rotation") || own.count("scale") || own.count("shear");
}

/* Whether a reference can show elsewhere than its original: it, or a referenced group it is in, has a place of its own or
 * is in another group. */
static bool reference_aside(const Document &doc, uint64_t id)
{
  const auto parent = [&](const Layer *layer) { return layer_parent(const_cast<Document &>(doc), layer->id); };
  const Layer *at = layer_find(doc, id);
  const Layer *original = at ? layer_find(doc, at->reference_source) : nullptr;
  while (at && original && at != original) {
    if (at->reference_source != original->id || placed_itself(*at)) {
      return true;
    }
    at = parent(at);
    original = parent(original);
  }
  return at != original;
}

/* Takes the drawings out of a copy only looked at for where its layers are: a rig's points are most of what working a
 * frame out costs. Not those a driver reads, nor any where bones go by the drawings. */
static void drawings_let_go(Document &doc)
{
  std::set<uint64_t> read;
  for (const Driver &driver : doc.drivers) {
    read.insert(driver.target.layer);
    for (const DriverVar &var : driver.vars) {
      read.insert(var.source.layer);
    }
  }
  const std::vector<const Layer *> layers = document_layers_flat(doc);
  for (const Layer *layer : layers) {
    for (const Bone &bone : layer->bones) {
      for (const BoneConstraint &c : bone.constraints) {
        if (c.type == BoneConstraintType::LimitShape || c.type == BoneConstraintType::LookAt ||
            c.type == BoneConstraintType::FollowPoint)
        {
          return;
        }
      }
    }
  }
  for (const Layer *layer : layers) {
    Layer &l = *layer_find(doc, layer->id);
    if (l.type == LayerType::Vector && !l.is_gradient() && !l.frame_by_frame && !read.count(l.id)) {
      l.drawing = VectorDrawing();
      l.reference.built = false;
    }
  }
}

/* What makes a reference in a copy of the document broken, following the bone of `by` and carried whole (or in the group
 * `by`, which carries it); and swapped with the layer's, so it can be a reference again. */
static Layer carried_form(const Document &doc, const Layer &ref, const Layer &by)
{
  Layer form;
  form.modifiers = ref.modifiers;
  if (layer_inside(doc, ref.id, by.id)) {
    bone_taken(form, ref);
    return form;
  }
  bone_taken(form, by);
  form.parent_bone_points = false;
  return form;
}

static void carried_swap(Layer &layer, Layer &form)
{
  std::swap(layer.reference_source, form.reference_source);
  std::swap(layer.reference, form.reference);
  std::swap(layer.modifiers, form.modifiers);
  Layer had;
  bone_taken(had, layer);
  bone_taken(layer, form);
  bone_taken(form, had);
}

static bool transforms_near(const Transform2D &a, const Transform2D &b)
{
  const float off = PLACE_OFF / 20;
  return std::fabs(a.a - b.a) < off && std::fabs(a.b - b.b) < off && std::fabs(a.c - b.c) < off &&
         std::fabs(a.d - b.d) < off && std::fabs(a.tx - b.tx) < off && std::fabs(a.ty - b.ty) < off;
}

/* Works `frame` out in a copy of the document. */
static void frame_look(Document &doc, int frame)
{
  /* (Where layers are is worked out for the document's own frame, on frame 0 without the bones' pose.) */
  doc.frame_current = frame;
  animation_evaluate(doc, frame);
}

/* Frames nothing moves on in a row, past the last key, that say nothing will again: more than a spring takes to turn
 * back. */
static constexpr int PLACES_STILL = 12;

/* Where `ref` has to be on each frame of the timeline being edited, following the bone of `by` (itself, or in the group
 * `by`), to show where it does in `was`, a reference still. `now`: with it broken and what it was keyed so far, null where
 * that is nothing yet. `last`: the last frame to look at; `keyed`: the timeline's last key, past which it is looked at till
 * it stands still. */
static std::vector<FramePlace> places_kept(Document &was, Document *now, const Layer &ref, const Layer &by, int keyed, int last)
{
  std::vector<FramePlace> places;
  float turned = 0.0f;
  int still = 0;
  Layer form = carried_form(was, ref, by);
  const bool in_group = layer_inside(was, ref.id, by.id);
  std::optional<std::pair<Transform2D, Transform2D>> before;
  for (int frame = FRAME_POSE; frame <= last && still < PLACES_STILL; frame++) {
    if (frame == FRAME_POSE && !document_posed(was) && !(now && document_posed(*now))) {
      continue;
    }
    Transform2D world;
    {
      const LayerIndexScope index(was);
      frame_look(was, frame);
      const Layer &there = *layer_find(was, ref.id);
      Layer &binder = *layer_find(was, by.id);
      world = layer_world_transform(was, ref.id) * reference_match_transform(was, there);
      /* A bone moving the drawing's points moves them all as it would the layer (but along its curve, near enough). */
      const bool points = binder.parent_bone_points;
      const Transform2D unmoved = layer_world_transform(was, there.reference_source);
      binder.parent_bone_points = false;
      world = world * (unmoved.inverted() * layer_world_transform(was, there.reference_source));
      binder.parent_bone_points = points;
    }
    Document &broken = now ? *now : was;
    const LayerIndexScope index(broken);
    Layer &shown = *layer_find(broken, ref.id);
    if (now) {
      frame_look(broken, frame);
    }
    else {
      carried_swap(shown, form);
    }
    /* (The group it is in moves the points in it as it would it whole, too.) */
    Layer &group = *layer_find(broken, by.id);
    const bool points = group.parent_bone_points;
    group.parent_bone_points = points && !in_group;
    const Transform2D carried = layer_world_transform_with(broken, ref.id, Transform2D(), frame == 0);
    group.parent_bone_points = points;
    FramePlace place = place_of(carried.inverted() * world, shown, frame);
    /* A whole turn more or less is the same place: the way it went on from the frame before. */
    const float turn = place.rotation - shown.rotation;
    turned = turn + 360.0f * std::round((turned - turn) / 360.0f);
    place.rotation = shown.rotation + turned;
    place.position = place.position - shown.position_keys.from_action_bones;
    place.rotation -= shown.rotation_keys.from_action_bones;
    place.shear = place.shear - shown.shear_keys.from_action_bones;
    place.scale = place.scale - shown.scale_keys.from_action_bones;
    places.push_back(place);
    if (!now) {
      carried_swap(shown, form);
    }
    still = frame > keyed && before && transforms_near(before->first, world) && transforms_near(before->second, carried) ?
                still + 1 :
                0;
    before = {world, carried};
  }
  return places;
}

/* Keys that hold `value` (a layer's `ch`, on the timeline being edited) at what the places have for it (`of`), as few as
 * show each within `off`. False and none where it is there already. */
template<typename T>
static bool place_key(const std::vector<FramePlace> &places, T FramePlace::*of, Channel<T> &ch, const T &value, float off)
{
  const auto apart = [](const T &a, const T &b) {
    if constexpr (std::is_same_v<T, float>) {
      return std::fabs(a - b);
    }
    else {
      return length(a - b);
    }
  };
  const T still = value - ch.from_action_bones;
  const auto shown = [&](int frame) { return ch.animated() ? ch.evaluate(frame) : still; };
  if (std::none_of(places.begin(), places.end(),
                   [&](const FramePlace &p) { return apart(shown(p.frame), p.*of) > off / 2; }))
  {
    return false;
  }
  /* (Whatever is set for new keys: a Hold, an interval or a Cycle would play here.) */
  const NewKeysPlain plain(true);
  std::set<int> keyed = {0, places.back().frame};
  for (const Key<T> &k : ch.keys) {
    keyed.insert(k.frame);
  }
  /* (What is there already stays to the last digit, the setup first of all.) */
  std::vector<std::pair<int, T>> first;
  for (const FramePlace &place : places) {
    if (keyed.count(place.frame)) {
      const T now = shown(place.frame);
      first.push_back({place.frame, apart(now, place.*of) > off / 20 ? place.*of : now});
    }
  }
  for (const auto &[frame, at] : first) {
    ch.set_key(frame, at);
  }
  for (size_t round = 0; round < places.size(); round++) {
    float worst = off;
    const FramePlace *furthest = nullptr;
    for (const FramePlace &place : places) {
      const float d = apart(ch.evaluate(place.frame), place.*of);
      if (d > worst && !keyed.count(place.frame)) {
        worst = d;
        furthest = &place;
      }
    }
    if (!furthest) {
      break;
    }
    ch.set_key(furthest->frame, furthest->*of);
    keyed.insert(furthest->frame);
  }
  return true;
}

/* Gives a reference being broken the bone its original follows (`by`'s; none where that is the group both are in), still
 * showing where it did on every frame of every timeline. Moved aside from its original it turned with it, about the bone
 * as far aside, and turned over or stretched it turned the way its original does; following that bone itself, it turns
 * about the bone where the bone is, and the way it is turned over. So it is keyed to be where that shows the same, on the
 * timelines and in the channels where it isn't. */
static void bone_taken_in_place(const Document &doc, Layer &ref, const Layer &by)
{
  const bool takes = !layer_inside(doc, ref.id, by.id);
  if (!reference_aside(doc, ref.id)) {
    if (takes) {
      bone_taken(ref, by);
    }
    return;
  }
  /* The document with it a reference still, and with it broken. */
  Document was = doc;
  drawings_let_go(was);
  for (const Layer *layer : document_layers_flat(was)) {
    for (BoneFix &fix : layer_find(was, layer->id)->bone_fixes) {
      /* (Left, one is named anew, its keys too.) */
      fix.auto_name = false;
    }
  }
  const auto channels_from = [](Layer &to, const Layer &from) {
    to.position_keys = from.position_keys;
    to.rotation_keys = from.rotation_keys;
    to.shear_keys = from.shear_keys;
    to.scale_keys = from.scale_keys;
    to.position = from.position;
    to.rotation = from.rotation;
    to.shear = from.shear;
    to.scale = from.scale;
  };
  channels_from(*layer_find(was, ref.id), ref);
  const EditedAction edited = edited_action_save(was);
  Document now = was;
  Layer form = carried_form(was, ref, by);
  carried_swap(*layer_find(now, ref.id), form);
  if (takes) {
    bone_taken(ref, by);
  }
  /* The actions played into others first, the main timeline, which any may be played into, last. */
  struct Timeline {
    uint64_t owner = 0;
    std::string action;
    bool adds = false;
  };
  std::vector<Timeline> timelines;
  for (const Layer *owner : action_owners(was, ref.id)) {
    for (const std::string &action : owner->actions) {
      timelines.push_back({owner->id, action, action_adds(*owner, action)});
    }
  }
  std::stable_partition(timelines.begin(), timelines.end(), [](const Timeline &t) { return t.adds; });
  timelines.push_back({});
  bool changed = false;
  for (const Timeline &timeline : timelines) {
    if (!document_set_action(was, timeline.owner, timeline.action) ||
        !document_set_action(now, timeline.owner, timeline.action))
    {
      continue;
    }
    int keyed_to = 0;
    bool any = timeline.action.empty();
    for (const Layer *layer : document_layers_flat(was)) {
      /* (The layers outside an action's bone layer hold still in it.) */
      if (timeline.owner == 0 || layer_inside(was, layer->id, timeline.owner)) {
        for (const int frame : layer_key_frames(*layer)) {
          keyed_to = std::max(keyed_to, frame);
          any = any || frame != 0;
        }
        any = any || layer_posed(*layer);
      }
    }
    if (!any) {
      continue;
    }
    /* (The main timeline, with what plays into it, is looked at to its end.) */
    const int last = std::max({document_play_last(doc), doc.frame_end, keyed_to});
    const std::vector<FramePlace> places =
        places_kept(was, changed ? &now : nullptr, ref, by, timeline.action.empty() ? last : keyed_to, last);
    Layer &broken = *layer_find(now, ref.id);
    bool keyed = place_key(places, &FramePlace::position, broken.position_keys, broken.position, PLACE_OFF);
    keyed |= place_key(places, &FramePlace::rotation, broken.rotation_keys, broken.rotation, PLACE_TURN_OFF);
    keyed |= place_key(places, &FramePlace::shear, broken.shear_keys, broken.shear, PLACE_TURN_OFF);
    keyed |= place_key(places, &FramePlace::scale, broken.scale_keys, broken.scale, PLACE_OFF);
    if (keyed) {
      animation_evaluate(now, now.frame_current);
      changed = true;
    }
  }
  if (changed) {
    now.frame_current = doc.frame_current;
    animation_evaluate(now, now.frame_current);
    edited_action_restore(now, edited);
    channels_from(ref, *layer_find(now, ref.id));
  }
}

/* Whether a copied group holds what isn't where its original has it: a drawing of its own (one broken by itself, one put
 * in), a reference of something else, one put in another group in it or given a place of its own (which shows only once
 * the group is broken). */
static bool holds_own(const Document &doc, const Layer &group)
{
  return std::any_of(group.children.begin(), group.children.end(), [&](const Layer &layer) {
    if (!layer.is_reference()) {
      return !layer.is_group() || layer.is_bone_layer() || layer.parent_bone != 0 || holds_own(doc, layer);
    }
    const Layer *in = layer_parent(const_cast<Document &>(doc), layer.reference_source);
    return !in || in->id != group.reference_source || placed_itself(layer) ||
           (!layer.is_bone_layer() && holds_own(doc, layer));
  });
}

/* A bone layer in a group that bends its drawings (Deform: Points or Curve) isn't moved by the group's bone. */
static bool not_moved_by(const Layer &ref, const Layer &by)
{
  return ref.is_bone_layer() && by.id != ref.reference_source && by.points_follow_bone();
}

/* The layer whose Parent Bone moves what a reference shows (its original, or a group around that), where it can follow
 * that bone itself: in the same bone layer, showing it so, with none of its own and in no group that has one. */
static const Layer *bone_shown_by(const Document &doc, const Layer &ref)
{
  const Layer *source = layer_find(doc, ref.reference_source);
  if (!source || !ref.reference.match_original || ref.parent_bone != 0) {
    return nullptr;
  }
  const Layer &by = layer_bone_binder(doc, *source);
  const Layer *rig = layer_armature(doc, source->id), *own_rig = layer_armature(doc, ref.id);
  if (by.parent_bone == 0 || !rig || !own_rig || rig->id != own_rig->id || layer_binding_group(doc, ref.id) ||
      not_moved_by(ref, by))
  {
    return nullptr;
  }
  return &by;
}

/* The layer whose Parent Bone moves what a reference shows and goes on moving it broken: bone_shown_by's, or the group it
 * is in with its original where that bends its drawings (Deform: Points or Curve). A reference in one turns as its
 * original does, about the bone as far aside as it is; broken, its points turn about the bone itself. (Carried whole by
 * the group it does so already.) */
static const Layer *bone_moved_by(const Document &doc, const Layer &ref)
{
  if (const Layer *by = bone_shown_by(doc, ref)) {
    return by;
  }
  const Layer *source = layer_find(doc, ref.reference_source);
  const Layer *group = source && ref.reference.match_original ? layer_binding_group(doc, ref.id) : nullptr;
  return group && group->points_follow_bone() && layer_binding_group(doc, source->id) == group &&
                 !not_moved_by(ref, *group) ?
             group :
             nullptr;
}

static bool holds_bones(const Layer &group)
{
  return std::any_of(group.children.begin(), group.children.end(),
                     [](const Layer &layer) { return layer.is_bone_layer() || holds_bones(layer); });
}

/* A copied group takes the bone its original follows (or is kept in place on the bone of the group it is in) and carries
 * what is in it, but not where some of that isn't as its original has it (holds_own: drawings of its own stood still
 * beside the references) or where the bone moves only some of it (a bone layer beside drawings it bends). Then each
 * reference takes the bone for itself, as one broken alone does. */
static bool group_takes_bone(const Document &doc, const Layer &group)
{
  const Layer *by = bone_moved_by(doc, group);
  return by && (group.is_bone_layer() || (!holds_own(doc, group) && !(by->points_follow_bone() && holds_bones(group))));
}

/* Whether a reference moved aside from its original can't go on showing just as it did once broken: bent along a bone's
 * curve or by weights on several bones, it bends from where it is then, not as its original does. */
bool reference_bends_apart(const Document &doc, const Layer &ref)
{
  const Layer *source = layer_find(doc, ref.reference_source);
  if (!source || !ref.reference.match_original || !source->has_drawing() || !layer_bones_bend(doc, *source) ||
      layer_armature(doc, source->id) != layer_armature(doc, ref.id) || !reference_aside(doc, ref.id))
  {
    return false;
  }
  const Layer &by = layer_bone_binder(doc, *source);
  return by.parent_bone != 0 ? by.parent_bone_points && by.parent_bone_curve : layer_weighted(*source);
}

/* Who takes the bone as a reference is broken: it does if it can (Own), or not, the group it is in taking it (Group). */
enum class BoneTaken { Own, Group };

/* A reference of a switch shows its original's picks, which name the original's drawings: its own are found as references
 * of them. Before one of those stops being one, the picks become the switch's own, naming its own drawings. */
static void reference_switch_take_picks(Document &doc, Layer &sw)
{
  const Layer *source = layer_find(doc, sw.reference_source);
  if (!sw.is_switch() || !source || !source->is_switch() || sw.switch_link || source->switch_link) {
    return;
  }
  if (!sw.switch_keys.animated() && sw.switch_keys.actions.empty() && !switch_child(sw, sw.switch_value)) {
    sw.switch_keys = source->switch_keys;
    sw.switch_value = source->switch_value;
  }
  std::map<uint64_t, uint64_t> own;
  for (const Layer &child : sw.children) {
    if (child.is_reference()) {
      own[child.reference_source] = child.id;
    }
  }
  switch_remap(sw, own);
}

static void reference_break_one(Document &doc, Layer &ref, BoneTaken bone)
{
  if (const Layer *around = layer_parent(doc, ref.id); around && around->is_reference()) {
    reference_switch_take_picks(doc, *layer_find(doc, around->id));
  }
  if (ref.is_switch()) {
    reference_switch_take_picks(doc, ref);
  }
  const Layer *source = layer_find(doc, ref.reference_source);
  if (source) {
    /* The layer channels it followed: their keys come too, in every timeline. */
    const auto follow = [&](const char *name, auto channel, auto value) {
      if (ref.reference.own_channels.count(name) || (ref.*channel).animated()) {
        return;
      }
      ref.*channel = source->*channel;
      ref.*value = source->*value;
      for (auto &k : (ref.*channel).keys) {
        k.selected = false;
      }
    };
    follow("position", &Layer::position_keys, &Layer::position);
    follow("rotation", &Layer::rotation_keys, &Layer::rotation);
    follow("scale", &Layer::scale_keys, &Layer::scale);
    follow("shear", &Layer::shear_keys, &Layer::shear);
    follow("opacity", &Layer::opacity_keys, &Layer::opacity);
  }
  if (source && !ref.is_group() && !source->is_group()) {
    VectorDrawing d = reference_broken_drawing(source->drawing, ref);
    for (MeshPoint &p : d.points) {
      p.selected = drawing_point_index(ref.drawing, p.id) >= 0 &&
                   ref.drawing.points[drawing_point_index(ref.drawing, p.id)].selected;
    }
    ref.drawing = std::move(d);
    build_text(doc, ref);
    if (source->is_text() && ref.is_text()) {
      ref.text = ref.text_built = reference_broken_text(*source, ref);
    }
    if (source->frame_by_frame && source->has_drawing()) {
      /* Its drawings and their timing (a group's, as the original kept it beside it). */
      ref.frame_by_frame = true;
      ref.key_whole_drawing = source->key_whole_drawing;
      ref.frame_drawings = source->frame_drawings;
      ref.frame_next_id = source->frame_next_id;
      ref.frame_step = source->frame_step;
      ref.frame_value = source->frame_value;
      ref.frame_keys = source->frame_keys;
      ref.frame_loaded = source->frame_loaded;
      ref.frame_group = source->frame_group;
      frame_drawings_each(ref, [&](VectorDrawing &other) { other = reference_broken_drawing(other, ref); });
    }
    if (ref.reference.match_original) {
      ref.modifiers = reference_shown_modifiers(*source, ref, layer_armature(doc, ref.id) != nullptr);
      ref.armature_removed = source->armature_removed;
    }
  }
  if (const Layer *by = bone == BoneTaken::Own ? bone_moved_by(doc, ref) : nullptr) {
    bone_taken_in_place(doc, ref, *by);
  }
  ref.reference_source = 0;
  ref.reference = ReferenceSettings();
}

/* Breaks `layer` and every reference in it, `with_group` where the group around it takes the bone for it. `of`: only the
 * references of what is in that layer (0: every one). */
static void break_tree(Document &doc, Layer &layer, bool with_group, uint64_t of)
{
  const bool breaks = layer.is_reference() && (of == 0 || layer_inside(doc, layer.reference_source, of));
  const bool group = breaks && layer.is_group();
  const bool takes = group && !with_group && group_takes_bone(doc, layer);
  for (Layer &child : layer.children) {
    /* (A bone layer's bones move what is in it, whatever moves the bone layer.) */
    break_tree(doc, child, !layer.is_bone_layer() && (with_group || takes), of);
  }
  if (breaks) {
    /* (Its references broken, a group that took no bone holds only what took it.) */
    reference_break_one(doc, layer, with_group || (group && !takes) ? BoneTaken::Group : BoneTaken::Own);
  }
}

/* Whether a reference is outside the bone layer of the action being edited and what it shows is inside: the original's
 * channels hold that action's keys now, which aren't the reference's to take. */
static bool reference_out_of_action(const Document &doc, const Layer &ref)
{
  return !doc.action.empty() && ref.is_reference() && !layer_inside(doc, ref.id, doc.action_layer) &&
         layer_inside(doc, ref.reference_source, doc.action_layer);
}

/* Runs `work` on the main timeline, the action being edited opened again after. */
template<typename F> static void on_main_timeline(Document &doc, F &&work)
{
  const EditedAction edited = edited_action_save(doc);
  document_set_action(doc, edited.owner, "");
  work();
  edited_action_restore(doc, edited);
}

void reference_break_tree(Document &doc, Layer &layer)
{
  bool out = reference_out_of_action(doc, layer);
  visit_layers(layer.children, [&](Layer &child) { out = out || reference_out_of_action(doc, child); });
  if (out) {
    on_main_timeline(doc, [&, id = layer.id] { reference_break_tree(doc, *layer_find(doc, id)); });
    return;
  }
  std::vector<std::string> bent;
  visit_layers(layer.children, [&](Layer &child) {
    if (reference_bends_apart(doc, child)) {
      bent.push_back(child.name);
    }
  });
  if (reference_bends_apart(doc, layer)) {
    bent.push_back(layer.name);
  }
  break_tree(doc, layer, false, 0);
  reference_bends_apart_say(bent);
}

void reference_bends_apart_say(const std::vector<std::string> &names)
{
  if (names.empty()) {
    return;
  }
  const bool one = names.size() == 1;
  report(ReportType::Warning, (one ? "\"" + names.front() + "\" bends" : std::to_string(names.size()) + " drawings bend") +
                                  " with the bones from where " + (one ? "it is" : "they are") +
                                  " now, no longer as the original does: check the other frames");
}

void reference_break(Document &doc, Layer &ref, bool with_group)
{
  if (reference_out_of_action(doc, ref) && layer_find(doc, ref.id) == &ref) {
    on_main_timeline(doc, [&, id = ref.id] { reference_break(doc, *layer_find(doc, id), with_group); });
    return;
  }
  /* (A layer in the document: a group around it broken first has the bone by now.) */
  bool group = with_group && layer_find(doc, ref.id) != &ref;
  if (group) {
    const Layer *source = layer_find(doc, ref.reference_source);
    const Layer *by = source ? layer_binding_group(doc, source->id) : nullptr;
    group = false;
    for (const Layer *around = layer_parent(doc, ref.id); by && around; around = layer_parent(doc, around->id)) {
      group = group || around->reference_source == by->id ||
              (around->is_reference() && layer_inside(doc, around->id, by->id) && group_takes_bone(doc, *around));
    }
  }
  if (!group && ref.is_reference() && ref.is_group() && bone_moved_by(doc, ref) && !group_takes_bone(doc, ref)) {
    /* The references of what its original holds take the bone themselves, while the group still shows how. */
    for (Layer &child : ref.children) {
      break_tree(doc, child, false, ref.reference_source);
    }
    group = true;
  }
  else if (!group && ref.is_reference() && ref.is_group() && !bone_shown_by(doc, ref) && group_takes_bone(doc, ref) &&
           layer_find(doc, ref.id) == &ref)
  {
    /* Kept in place on the bone of the group it is in, it carries them: those broken after it would each be kept in place
     * again. */
    for (Layer &child : ref.children) {
      break_tree(doc, child, true, ref.reference_source);
    }
  }
  reference_break_one(doc, ref, group ? BoneTaken::Group : BoneTaken::Own);
}

int reference_apply(Document &doc, Layer &ref, ReferenceKind kind, uint64_t which, const std::string &detail)
{
  Layer *source = layer_find(doc, ref.reference_source);
  if (!source) {
    return 0;
  }
  ReferenceSettings &rs = ref.reference;
  VectorDrawing &original = source->drawing;
  int applied = 0;
  const bool all = kind == ReferenceKind::All;
  /* Changes made in actions go to the original's keys in them, where its bone layer has them. */
  const Layer *rig = layer_armature(doc, source->id);
  const ActionTaken takes = [&](const std::string &name) {
    /* ("": the main timeline, while an action is open.) */
    return name.empty() || (rig && std::find(rig->actions.begin(), rig->actions.end(), name) != rig->actions.end());
  };
  const auto push_keys = [&](auto &to, const auto &from) {
    to.keys = from.keys;
    for (const auto &[name, keys] : from.actions) {
      if (takes(name)) {
        to.actions[name] = keys;
      }
    }
  };
  /* Points (their handles first): all, one, or the picked ones. */
  if (all || kind == ReferenceKind::Points || kind == ReferenceKind::Point || kind == ReferenceKind::Selected) {
    const bool some = kind == ReferenceKind::Point || kind == ReferenceKind::Selected;
    const std::set<uint64_t> ids = kind == ReferenceKind::Point ? std::set<uint64_t>{which}
                                   : kind == ReferenceKind::Selected ? picked_points(ref)
                                                                     : std::set<uint64_t>{};
    if (some) {
      for (const uint64_t id : ids) {
        applied += add_handle_offsets(original, rs, id, takes);
      }
    }
    else {
      applied += add_handle_offsets(original, rs, 0, takes);
    }
    std::erase_if(rs.handles, [&](const auto &e) { return !some || ids.count(e.first.point) > 0; });
    for (auto it = rs.points.begin(); it != rs.points.end();) {
      if (some && !ids.count(it->first)) {
        ++it;
        continue;
      }
      if (const int i = drawing_point_index(original, it->first); i >= 0) {
        add_offset(original.points[i], it->second, takes);
        applied++;
      }
      it = rs.points.erase(it);
    }
  }
  /* Its own layer channels go into the original's (keys and all): all, or one. */
  if (all || kind == ReferenceKind::Channels || kind == ReferenceKind::Channel) {
    for_each_layer_channel(ref, *source, [&](const char *name, auto &, auto &, const auto &, auto &) {
      if (!rs.own_channels.count(name) || (kind == ReferenceKind::Channel && detail != name)) {
        return;
      }
      const std::string n = name;
      if (n == "position") {
        source->position = ref.position;
        push_keys(source->position_keys, ref.position_keys);
        source->position_keys.last = source->position;
      }
      else if (n == "rotation") {
        source->rotation = ref.rotation;
        push_keys(source->rotation_keys, ref.rotation_keys);
        source->rotation_keys.last = source->rotation;
      }
      else if (n == "shear") {
        source->shear = ref.shear;
        push_keys(source->shear_keys, ref.shear_keys);
        source->shear_keys.last = source->shear;
      }
      else if (n == "scale") {
        source->scale = ref.scale;
        push_keys(source->scale_keys, ref.scale_keys);
        source->scale_keys.last = source->scale;
      }
      else {
        source->opacity = ref.opacity;
        push_keys(source->opacity_keys, ref.opacity_keys);
        source->opacity_keys.last = source->opacity;
      }
      reference_sync_channel(ref, n);
      applied++;
    });
  }
  /* Recolors, worked out on the original's colours as they are, as the reference shows them: not one on another's, nor on
   * a colour of its own just put there. */
  std::vector<Style> recolored;
  if (all || kind == ReferenceKind::Swaps || kind == ReferenceKind::Styles) {
    for (const Shape &shape : original.shapes) {
      Style s = reference_swapped_style(ref, shape.style);
      if (const auto look = rs.looks.find(shape.id); look != rs.looks.end() && kind != ReferenceKind::Swaps) {
        s.fill = look->second.fill_set ? look->second.fill : s.fill;
        s.line = look->second.line_set ? look->second.line : s.line;
      }
      recolored.push_back(std::move(s));
    }
  }
  /* Looks: all, one shape's, or one setting of it (hiding stays this reference's). */
  if (all || kind == ReferenceKind::Looks || kind == ReferenceKind::Look || kind == ReferenceKind::Styles) {
    for (auto it = rs.looks.begin(); it != rs.looks.end();) {
      if (kind == ReferenceKind::Look && it->first != which) {
        ++it;
        continue;
      }
      ReferenceLook push = it->second;
      push.hidden = false;
      if (!detail.empty()) {
        /* Just that setting. */
        for (const char *s : {"fill", "line", "line_width", "line_align", "brush", "has_fill", "has_outline"}) {
          if (detail != s) {
            clear_look_setting(push, s);
          }
        }
      }
      if (const int i = drawing_shape_index(original, it->first); i >= 0 && !push.empty()) {
        apply_look(original.shapes[i], push);
        original.shapes[i].hidden = false;
        applied++;
      }
      for (const char *s : {"fill", "line", "line_width", "line_align", "brush", "has_fill", "has_outline"}) {
        if (detail.empty() || detail == s) {
          clear_look_setting(it->second, s);
        }
      }
      it = it->second.empty() ? rs.looks.erase(it) : std::next(it);
    }
  }
  /* Recolors change the original's shapes: all of them, or one. */
  if (!rs.swaps.empty() && (all || kind == ReferenceKind::Swaps || kind == ReferenceKind::Styles)) {
    for (size_t i = 0; i < recolored.size(); i++) {
      original.shapes[i].style.fill = recolored[i].fill;
      original.shapes[i].style.line = recolored[i].line;
    }
    applied += int(rs.swaps.size());
    rs.swaps.clear();
  }
  else if (kind == ReferenceKind::Swap && which < rs.swaps.size()) {
    const ReferenceSwap sw = rs.swaps[which];
    for (Shape &shape : original.shapes) {
      if (sw.fill && same_color(shape.style.fill, sw.from)) {
        shape.style.fill = sw.to;
      }
      if (sw.line && same_color(shape.style.line, sw.from)) {
        shape.style.line = sw.to;
      }
    }
    rs.swaps.erase(rs.swaps.begin() + std::ptrdiff_t(which));
    applied++;
  }
  return applied;
}

/* How many changes of its own a reference has. */
int reference_change_count(const Layer &ref)
{
  const ReferenceSettings &rs = ref.reference;
  return int(rs.points.size() + rs.handles.size() + rs.looks.size() + rs.edges.size() + rs.swaps.size() +
             rs.own_channels.size() +
             (rs.weights.empty() ? 0 : 1));
}

int reference_remove_unused(Document &doc, Layer &ref)
{
  const Layer *source = layer_find(doc, ref.reference_source);
  if (!source) {
    return 0;
  }
  ReferenceSettings &rs = ref.reference;
  int gone = 0;
  std::erase_if(rs.points, [&](const auto &e) {
    const bool unused = drawing_point_index(source->drawing, e.first) < 0;
    gone += unused;
    return unused;
  });
  std::erase_if(rs.weights, [&](const auto &e) {
    const bool unused = drawing_point_index(source->drawing, e.first) < 0;
    gone += unused;
    return unused;
  });
  std::erase_if(rs.handles, [&](const auto &e) {
    const bool unused = drawing_point_index(source->drawing, e.first.point) < 0 ||
                        (e.first.toward != 0 && drawing_point_index(source->drawing, e.first.toward) < 0);
    gone += unused;
    return unused;
  });
  std::erase_if(rs.looks, [&](const auto &e) {
    const bool unused = drawing_shape_index(source->drawing, e.first) < 0;
    gone += unused;
    return unused;
  });
  std::erase_if(rs.edges, [&](const auto &e) {
    const bool unused = drawing_point_index(source->drawing, e.first.first) < 0 ||
                        drawing_point_index(source->drawing, e.first.second) < 0;
    gone += unused;
    return unused;
  });
  return gone;
}

void reference_sync_channel(Layer &ref, const std::string &name)
{
  ReferenceSettings &rs = ref.reference;
  rs.own_channels.erase(name);
  /* Its keys go: the original's animation shows again (on the next build). */
  if (name == "position") {
    ref.position_keys.keys.clear();
  }
  else if (name == "rotation") {
    ref.rotation_keys.keys.clear();
  }
  else if (name == "scale") {
    ref.scale_keys.keys.clear();
  }
  else if (name == "shear") {
    ref.shear_keys.keys.clear();
  }
  else if (name == "opacity") {
    ref.opacity_keys.keys.clear();
  }
}

void reference_hide_shape(Layer &ref, uint64_t shape_id, bool hide)
{
  ReferenceLook &look = ref.reference.looks[shape_id];
  look.hidden = hide;
  if (look.empty()) {
    ref.reference.looks.erase(shape_id);
  }
}

void reference_swap_color(Layer &ref, Color from, Color to, bool fill, bool line)
{
  std::vector<ReferenceSwap> &swaps = ref.reference.swaps;
  std::erase_if(swaps, [&](const ReferenceSwap &s) { return same_color(s.from, from) && s.fill == fill && s.line == line; });
  if (!same_color(from, to)) {
    swaps.push_back({from, to, fill, line});
  }
}

}  // namespace oanim
