#include "anim/reference.hh"

#include <algorithm>
#include <atomic>
#include <functional>
#include <iterator>
#include <optional>
#include <cctype>
#include <cfloat>
#include <cmath>
#include <cstdlib>
#include <map>
#include <memory>
#include <set>
#include <type_traits>
#include <vector>

#include "anim/animation.hh"
#include "anim/bone_curve.hh"
#include "anim/deform.hh"
#include "anim/draw_order.hh"
#include "anim/drivers.hh"
#include "anim/dynamics.hh"
#include "anim/edit_pose.hh"
#include "anim/frame_by_frame.hh"
#include "anim/joint_patch.hh"
#include "anim/switch.hh"
#include "core/log.hh"
#include "core/parallel.hh"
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

/* A shape of the original's as this copy recolours it. A colour with keys is matched by its setup, so a recolour holds on
 * every frame, not only where the keys pass the colour it was picked from. */
static Style swapped_look(const Layer &ref, const Shape &shape)
{
  Style rest = shape.style;
  rest.fill = shape_setup_color(shape, true);
  rest.line = shape_setup_color(shape, false);
  const Style to = reference_swapped_style(ref, rest);
  Style style = shape.style;
  style.fill = to.fill == rest.fill ? style.fill : to.fill;
  style.line = to.line == rest.line ? style.line : to.line;
  return style;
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

/* An offset's value: as on the setup frame (never what action bone actions add to it on the frame shown), or as now. */
static float2 offset_value(const ReferencePoint &o, bool setup)
{
  return !setup                     ? o.offset :
         o.offset_keys.animated() ? o.offset_keys.evaluate(0) :
                                      o.offset - o.offset_keys.from_action_bones;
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
    const Style style = shape.style;
    if (!rs.swaps.empty()) {
      shape.style = shape_colors_keyed(shape) ? swapped_look(ref, shape) : reference_swapped_style(ref, style);
    }
    if (const auto it = rs.looks.find(shape.id); it != rs.looks.end()) {
      apply_look(shape, it->second);
    }
    /* A colour of its own isn't the one the original's keys move (they would take it back once it is a layer of its
     * own). */
    const ReferenceLook *look = rs.looks.contains(shape.id) ? &rs.looks.at(shape.id) : nullptr;
    if (!rs.follow_animation || (look && look->fill_set) || !(shape.style.fill == style.fill)) {
      shape.fill_color_keys.clear();
    }
    if (!rs.follow_animation || (look && look->line_set) || !(shape.style.line == style.line)) {
      shape.line_color_keys.clear();
    }
    /* A look of its own isn't the material's: linked still once it is an ordinary layer's (broken, pasted, symmetrized),
     * it would count as an edit of the material and change every shape using it. */
    shape.material = shape.style == style ? shape.material : 0;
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

/* The driver of number `component` of a layer's channel `name`, or null. */
static const Driver *driver_of(const Document &doc, uint64_t layer, const char *name, int component)
{
  const auto it = std::find_if(doc.drivers.begin(), doc.drivers.end(), [&](const Driver &d) {
    return d.target.layer == layer && d.target.path == name && std::max(d.target.component, 0) == component;
  });
  return it != doc.drivers.end() ? &*it : nullptr;
}

/* (One that can't be worked out leaves its number alone: the original's shows, as an ordinary layer's own keys do.) */
static bool driven(const Document &doc, uint64_t layer, const char *name, int component)
{
  const Driver *d = driver_of(doc, layer, name, component);
  return d && d->error.empty();
}

/* Whether a layer's channel `name` is 2-Way Linked, each number of it (`numbers`: 1 or 2): it plays the keys of what it is
 * linked with and has none of its own, which would go there. */
static bool linked_whole(const Document &doc, uint64_t layer, const char *name, int numbers)
{
  for (int c = 0; c < numbers; c++) {
    const Driver *d = driver_of(doc, layer, name, c);
    if (!d || !d->two_way || d->vars.size() != 1 || !d->error.empty()) {
      return false;
    }
  }
  return true;
}

/* `value` with the numbers a driver works out in the copy's channel `name` as they are `now`: those are the driver's,
 * neither the original's nor an edit of the copy's. */
static float with_driven(const Document &doc, uint64_t layer, const char *name, float value, float now)
{
  return driven(doc, layer, name, 0) ? now : value;
}

static float2 with_driven(const Document &doc, uint64_t layer, const char *name, float2 value, float2 now)
{
  return {driven(doc, layer, name, 0) ? now.x : value.x, driven(doc, layer, name, 1) ? now.y : value.y};
}

/* A channel's value whichever kind it is, one number as the first of two. */
static float2 as_pair(float value)
{
  return {value, 0.0f};
}
static float2 as_pair(float2 value)
{
  return value;
}

/* What a layer's channel shows on frame 0: its setup, and the pose there where it has one apart. */
template<typename T> struct ShownFirst {
  T rest{};
  std::optional<T> pose;
};

/* Of `source`'s channel `name` (an original's: copies never follow copies). Null where a driver works it out: what that gives
 * on frame 0 isn't known here. */
template<typename T> static std::optional<ShownFirst<T>> shown_first(const Document &doc, const Layer &source, const char *name)
{
  if (driven(doc, source.id, name, 0) || driven(doc, source.id, name, 1)) {
    return std::nullopt;
  }
  std::optional<ShownFirst<T>> first;
  /* (Only read.) */
  for_each_layer_channel(const_cast<Layer &>(source), source, [&](const char *of, auto &ch, auto &value, const auto &, auto &) {
    if constexpr (std::is_same_v<std::decay_t<decltype(value)>, T>) {
      if (std::string_view(of) != name) {
        return;
      }
      first = ShownFirst<T>();
      first->rest = ch.animated() ? ch.evaluate(0) : value - ch.from_action_bones;
      if (ch.posed()) {
        first->pose = ch.evaluate(FRAME_POSE);
      }
    }
  });
  return first;
}

std::optional<float2> reference_followed_rest(const Document &doc, const Layer &ref, const std::string &name)
{
  const Layer *source = ref.is_reference() && !ref.reference.own_channels.count(name) ? layer_find(doc, ref.reference_source) : nullptr;
  std::optional<float2> rest;
  if (source) {
    for_each_layer_channel(const_cast<Layer &>(ref), ref, [&](const char *of, auto &ch, auto &value, const auto &, auto &) {
      if (of == name && !ch.animated()) {
        if (const auto first = shown_first<std::decay_t<decltype(value)>>(doc, *source, of)) {
          rest = as_pair(first->rest);
        }
      }
    });
  }
  return rest;
}

/* `ch` followed the original's channel `name` until its first keys, which it has now: given what it showed on the frame keyed
 * for frame 0 too (first_setup_key), it gets what it showed there. (Another value there was put there by the edit.) */
template<typename T>
static void first_keys_mend(const Document &doc, const Layer &ref, const Layer &source, const char *name, Channel<T> &ch,
                            float2 shown)
{
  if (driven(doc, ref.id, name, 0) || driven(doc, ref.id, name, 1) || ch.keys.front().frame != 0 || (ch.keys.size() < 2 && !ch.posed())) {
    return;
  }
  const float2 put = as_pair(ch.evaluate(0)), was = shown - as_pair(ch.from_action_bones);
  const std::optional<ShownFirst<T>> first = shown_first<T>(doc, source, name);
  const auto same = [&](float2 other) { return std::abs(put.x - other.x) <= 1e-5f && std::abs(put.y - other.y) <= 1e-5f; };
  if (!first || (!same(was) && !same(as_pair(first->rest)))) {
    return;
  }
  const bool posed = ch.posed();
  ch.set_key(0, first->rest);
  if (first->pose && !posed) {
    ch.set_key(FRAME_POSE, *first->pose);
  }
}

/* The layer channels it hasn't taken over show the original's (its animation too); keyed on the
 * reference, a channel is its own. */
static void follow_channels(const Document &doc, Layer &ref, const Layer &source)
{
  ReferenceSettings &rs = ref.reference;
  for_each_layer_channel(ref, source, [&](const char *name, auto &ch, auto &value, const auto &original, auto &built) {
    if (ch.animated()) {
      rs.own_channels.insert(name);
      if (const auto it = rs.taken.following.find(name); it != rs.taken.following.end()) {
        first_keys_mend(doc, ref, source, name, ch, it->second);
        rs.taken.following.erase(it);
      }
    }
    if (!rs.own_channels.count(name)) {
      value = with_driven(doc, ref.id, name, original, value);
      /* Not an edit of its own. */
      ch.last = value;
      ch.has_last = true;
      rs.taken.following[name] = as_pair(value);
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
    follow_channels(doc, ref, *source);
    ref.patch_shape = source->patch_shape;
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
/* The looks its shapes were given since it was last built, taken as its own. (Its shapes are the ones it was built with.) */
static void capture_looks(const Layer &source, Layer &ref)
{
  const VectorDrawing &d = ref.drawing;
  ReferenceSettings &rs = ref.reference;
  for (size_t i = 0; i < d.shapes.size(); i++) {
    const Shape &now = d.shapes[i], &was = rs.built_shapes[i];
    const int si = drawing_shape_index(source.drawing, now.id);
    if (si < 0) {
      continue;
    }
    const Shape &original = source.drawing.shapes[si];
    const Style base = shape_colors_keyed(original) ? swapped_look(ref, original) : reference_swapped_style(ref, original.style);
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
      if (drawing_shape_index(source->drawing, d.shapes[i].id) >= 0 && d.shapes[i].name != rs.built_shapes[i].name) {
        refuse("a copy's shapes are named by its original");
      }
    }
    capture_looks(*source, ref);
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
      ReferenceSettings &rs = ref.reference;
      for_each_layer_channel(ref, *source, [&](const char *name, auto &ch, auto &value, const auto &original, auto &built) {
        if (!(value == with_driven(doc, ref.id, name, built, value)) || ch.animated()) {
          if (rs.own_channels.insert(name).second) {
            rs.taken.channels[name] = as_pair(built);
          }
        }
        if (const auto was = rs.taken.channels.find(name);
            was != rs.taken.channels.end() && !ch.animated() && as_pair(value) == was->second &&
            value == with_driven(doc, ref.id, name, original, value))
        {
          rs.own_channels.erase(name);
          rs.taken.channels.erase(was);
        }
      });
    }
    if (!ref.is_group()) {
      capture_one(doc, ref);
    }
  });
  references_build(doc);
}

void references_driven_looks(Document &doc)
{
  std::set<uint64_t> seen;
  for (const Driver &driver : doc.drivers) {
    if (driver.target.path.rfind("shapes[", 0) != 0 || !seen.insert(driver.target.layer).second) {
      continue;
    }
    Layer *ref = layer_find(doc, driver.target.layer);
    const Layer *source = ref && ref->is_reference() && !ref->is_group() ? layer_find(doc, ref->reference_source) : nullptr;
    if (!source || !ref->reference.built) {
      continue;
    }
    const std::vector<Shape> &now = ref->drawing.shapes, &was = ref->reference.built_shapes;
    if (std::equal(now.begin(), now.end(), was.begin(), was.end(),
                   [](const Shape &a, const Shape &b) { return a.id == b.id; })) {
      capture_looks(*source, *ref);
    }
  }
}

void references_first_keys(Document &doc)
{
  visit_layers(doc.layers, [&](Layer &ref) {
    ReferenceSettings &rs = ref.reference;
    const Layer *source = ref.is_reference() && !rs.taken.following.empty() ? layer_find(doc, ref.reference_source) : nullptr;
    if (!source) {
      return;
    }
    for_each_layer_channel(ref, *source, [&](const char *name, auto &ch, auto & /*value*/, const auto & /*original*/, auto & /*built*/) {
      const auto it = rs.taken.following.find(name);
      if (it == rs.taken.following.end() || !(ch.animated() || rs.own_channels.count(name))) {
        return;
      }
      if (ch.animated()) {
        first_keys_mend(doc, ref, *source, name, ch, it->second);
      }
      /* (Its own with no key, Auto Keying off: what it is on every frame.) */
      rs.taken.following.erase(it);
    });
  });
}

void references_taken_keep(Document &doc)
{
  visit_layers(doc.layers, [](Layer &ref) { ref.reference.taken.channels.clear(); });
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

const char *REFERENCE_PLACE_UNSEEN = "It is in a live copy of a group, which shows it where its original is: move the copy, or break the reference";

bool reference_place_unseen(const Document &doc, const Layer &ref)
{
  const Layer *in = layer_parent(const_cast<Document &>(doc), ref.id);
  if (!ref.is_reference() || !in || !in->is_reference()) {
    return false;
  }
  /* (A drawing of its own in there, one with Own Bones, a picture: these go by the places of what they are in.) */
  bool any = false;
  const auto by_original = [&](auto &&self, const Layer &layer) -> bool {
    if (layer.is_group()) {
      return std::all_of(layer.children.begin(), layer.children.end(), [&](const Layer &child) { return self(self, child); });
    }
    any = true;
    return layer.has_drawing() && !layer.is_gradient() && layer.is_reference() && layer.reference.match_original &&
           layer_find(doc, layer.reference_source);
  };
  return by_original(by_original, ref) && any;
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

/* What there is to say once offsets are in a drawing's keys. */
struct OffsetSaid {
  /* The frame a Cycle that can't go on as one is keyed to (0: none). */
  int cycles_to = 0;
  /* The end of the animation where that is further than a Cycle is keyed (0: it is keyed to it). */
  int cycles_short_of = 0;
  /* A handle moved both by keys and in an action shows apart from how it did where both play. */
  bool handles_apart = false;
  /* The same between the whole frames of an action a bone (or a knob, a fix) plays, which it stops at as it likes. */
  bool handles_apart_between = false;
  /* The frames keyed more, by timeline, where a point eased both on the original and here. */
  std::map<std::string, std::set<int>> eased;
};
/* What offsets being put into a drawing need to know of the timelines its keys are for. */
struct OffsetPlay {
  /* Which actions a change may be put in the keys of (none given: any). */
  std::function<bool(const std::string &)> takes;
  /* The timeline whose keys the channels hold: the action being edited, or the main one (""). */
  std::string open;
  /* The last frame a timeline is seen to play. */
  std::function<int(const std::string &timeline)> end;
  /* Whether an action adds to the main timeline (played by a bone, a knob, a fix or its own Frame). */
  std::function<bool(const std::string &action)> adds;
  /* Key Whole Drawing: a key for one point is one for them all, so where any eases they are held to what they showed together
   * (whole_joined). */
  bool whole = false;
  std::shared_ptr<OffsetSaid> said = std::make_shared<OffsetSaid>();
};
using ActionTaken = std::function<bool(const std::string &)>;

/* What the keys of a channel and of an offset on it show together, and what one key of the channel shows alone. */
struct JoinedShown {
  /* Of the channel's value and the offset's. */
  std::function<float2(float2 value, float2 offset)> both;
  std::function<float2(float2 value)> one;
  /* The value that shows as `shown` (a turn: the one nearest `near`). */
  std::function<float2(float2 shown, float2 near)> value;
  /* Where the two both ease through their keys (Smooth), one Smooth through the keys of both is held to what they showed only as
   * nearly as the eye sees: as few keys more as that takes. */
  bool eases = false;
  /* But not here: left to who joins them all (OffsetPlay::whole). */
  bool eased_later = false;
};
/* How far what is shown may be off, in the layer's units: under a tenth of a pixel, and half of one where both ease. */
static constexpr float JOINED_OFF = 1e-4f, EASED_OFF = 9e-4f;

/* How far a Cycle is keyed frame by frame: this many frames for a drawing of one point, half as many for two and so on (keys
 * of some 700 megabytes, a frame change taking a fifth of a second), but the fewest in any drawing. */
static constexpr int CYCLE_KEYED_MOST = 500000, CYCLE_KEYED_LEAST = 500;

/* Puts the keys of an offset, `by`, into those of the channel it is on, showing on every frame what the two did. Each
 * stretch is timed as the one of the two that moves in it was (its interpolation, hold, interval and path), whatever is
 * set for new keys; where both move, or one can't say it, keys more where it would be furthest off. Not animated, the
 * two are `still` and `by_still`. A Cycle goes on as one where the other rests, else is keyed as far as `end`: true if
 * one was. `r_eased` (optional): the frames keyed more where both ease are put in it. */
static bool keys_joined(Channel<float2> &ch, const Channel<float2> &by, float2 still, float2 by_still, int end,
                        const JoinedShown &shown, std::set<int> *r_eased = nullptr)
{
  using K = Key<float2>;
  const Channel<float2> was = ch;
  const auto was_at = [&](int f) { return was.animated() ? was.evaluate(f) : still; };
  const auto by_at = [&](int f) { return by.animated() ? by.evaluate(f) : by_still; };
  const auto want = [&](int f) { return shown.both(was_at(f), by_at(f)); };
  std::set<int> frames;
  for (const Channel<float2> *c : {&was, &by}) {
    for (const K &k : c->keys) {
      frames.insert(k.frame);
    }
  }
  if (frames.empty()) {
    return false;
  }
  frames.insert(0);
  const int last = *frames.rbegin();
  const auto rests = [](const Channel<float2> &c, int from, int to) {
    if (!c.animated()) {
      return true;
    }
    const float2 there = c.evaluate(frame_played(from));
    for (int f = from + 1; f <= to; f++) {
      if (length(c.evaluate(f) - there) > 1e-6f) {
        return false;
      }
    }
    return true;
  };
  /* Whether `c`'s Cycle at `k` can go on as one: the other rests from what it plays again to the end, with no key to cut
   * it short. */
  const auto cycles_alone = [&](const Channel<float2> &c, const K *k, const Channel<float2> &other) {
    if (!k || k->interp != Interp::Cycle) {
      return false;
    }
    const auto next = std::find_if(c.keys.begin(), c.keys.end(), [&](const K &n) { return n.frame > k->frame; });
    const int until = next != c.keys.end() ? next->frame : last + 1;
    return std::none_of(other.keys.begin(), other.keys.end(), [&](const K &o) { return o.frame > k->frame && o.frame < until; }) &&
           rests(other, 0, until - 1);
  };
  /* The key a stretch of `c` over frame `f` arrives at (null: none after its last). */
  const auto arrives = [](const Channel<float2> &c, int f) -> const K * {
    const auto k = std::find_if(c.keys.begin(), c.keys.end(), [&](const K &n) { return n.frame >= f; });
    return k != c.keys.end() && k != c.keys.begin() ? &*k : nullptr;
  };
  std::vector<K> keys;
  /* How far the keys' values have gone from the channel's own (a turn counts on from there). */
  float2 drift;
  for (auto it = frames.begin(); it != frames.end(); ++it) {
    const int f = *it;
    const int before = it == frames.begin() ? f : *std::prev(it), after = std::next(it) == frames.end() ? f : *std::next(it);
    const K *mine = was.key_at(f), *its = by.key_at(f);
    /* Whose stretch arrives here, and whose leaves. */
    const bool mine_moves = !rests(was, before, f), mine_goes = !rests(was, f, after);
    const K *in = its && (!mine || !mine_moves) ? its : mine;
    const K *out = mine_goes ? mine : its;
    const bool cycles_its = cycles_alone(by, its, was), cycles_mine = !cycles_its && cycles_alone(was, mine, by);
    const bool cycles = cycles_its || cycles_mine;
    out = cycles ? (cycles_its ? its : mine) : out;
    K k = mine ? *mine : its ? *its : K();
    k.frame = f;
    k.selected = mine && mine->selected;
    if (in) {
      k.interp = in->interp;
      k.ease = in->ease;
      k.overshoot = in->overshoot;
      k.elastic_amplitude = in->elastic_amplitude;
      k.elastic_period = in->elastic_period;
      k.noise_amplitude = in->noise_amplitude;
      k.noise_frequency = in->noise_frequency;
      k.bezier = in->bezier;
      k.timing = in->timing;
      k.use_handles = in->use_handles;
      k.path_in = in->path_in;
      k.path_controls = in->path_controls;
      k.path_control_handles = in->path_control_handles;
    }
    if (const K *to = mine_moves ? arrives(was, f) : arrives(by, f);
        to && to != in && (mine_moves ? rests(by, before, f) : true) &&
        (to->interp == Interp::Smooth || to->interp == Interp::Linear || to->interp == Interp::Step))
    {
      /* (Part of the way of the one that moves.) */
      k.interp = to->interp;
    }
    k.hold = 0;
    k.interval = 1;
    k.path_out = float2();
    if (out) {
      k.hold = out->hold;
      k.interval = out->interval;
      k.cycle_back = out->cycle_back;
      k.cycle_absolute = out->cycle_absolute;
      k.cycle_frame = out->cycle_frame;
      k.path_out = out->path_out;
    }
    if (in != out && in && out) {
      const bool own = in->path_handles != PathHandles::Auto || out->path_handles != PathHandles::Auto;
      k.path_handles = own ? PathHandles::Broken : PathHandles::Auto;
    }
    else if (in) {
      k.path_handles = in->path_handles;
    }
    /* (A Cycle's own frame shows the start of what it plays again, not where its key is.) */
    const auto held = [&](const K *key, float2 at) { return cycles && key && key->interp == Interp::Cycle ? key->value : at; };
    const float2 w = held(mine, was_at(f));
    const auto value = [&](float2 v, float2 o) { return shown.value(shown.both(v, o), v + drift); };
    k.value = value(w, held(its, by_at(f)));
    if (cycles) {
      k.interp = Interp::Cycle;
    }
    else if (k.interp == Interp::Cycle) {
      k.interp = Interp::Smooth;
    }
    k.posed = false;
    k.rest = float2();
    if (f == 0 && (was.posed() || by.posed())) {
      k.posed = true;
      k.rest = k.value;
      k.value = value(was_at(FRAME_POSE), by_at(FRAME_POSE));
    }
    if (in) {
      for (float2 &c : k.path_controls) {
        c += k.value - in->value;
      }
    }
    drift = k.value - (k.posed ? was_at(FRAME_POSE) : w);
    keys.push_back(std::move(k));
  }
  ch.keys = std::move(keys);
  const auto eases = [&](const Channel<float2> &c, int from, int to) {
    const K *in = arrives(c, to);
    if (!in || rests(c, from, to)) {
      return rests(c, from, to);
    }
    const K &out = *std::prev(c.keys.begin() + (in - c.keys.data()));
    return in->interp == Interp::Smooth && in->path_handles == PathHandles::Auto && in->path_controls.empty() &&
           out.interp != Interp::Cycle && out.hold <= 0 && out.interval <= 1 && out.path_handles == PathHandles::Auto;
  };
  std::set<int> eased;
  if (shown.eases) {
    for (size_t i = 0; i + 1 < ch.keys.size(); i++) {
      if (eases(was, ch.keys[i].frame, ch.keys[i + 1].frame) && eases(by, ch.keys[i].frame, ch.keys[i + 1].frame)) {
        eased.insert(ch.keys[i].frame);
      }
    }
  }
  const int until = channel_loops_on(was) || channel_loops_on(by) ? std::max(last, end) : last;
  /* Where a Cycle plays, each time round shows the same again: looked through a loop at a time, as all of it at once would
   * find the first peak alone, over and over. */
  int loops_from = until + 1, loop = 0;
  for (const Channel<float2> *c : {&was, &by}) {
    for (const K &k : c->keys) {
      if (k.interp == Interp::Cycle) {
        const int start = k.cycle_absolute ? k.cycle_frame : k.cycle_back > 0 ? k.frame - k.cycle_back : c->keys.front().frame;
        loops_from = std::min(loops_from, k.frame);
        loop = std::max(loop, k.frame - start);
      }
    }
  }
  std::vector<float2> wanted;
  for (int f = 0; f <= until; f++) {
    wanted.push_back(want(f));
  }
  std::set<int> added;
  const float eased_most = shown.eased_later ? FLT_MAX : EASED_OFF;
  const auto off_at = [&](int f) { return length(shown.one(ch.evaluate(f)) - wanted[size_t(f)]); };
  for (;;) {
    std::vector<std::pair<size_t, K>> more;
    for (size_t i = 0; i < ch.keys.size(); i++) {
      const int next = i + 1 < ch.keys.size() ? ch.keys[i + 1].frame : until + 1;
      const float most = eased.contains(ch.keys[i].frame) ? eased_most : JOINED_OFF;
      float worst = most;
      int frame = -1;
      const auto found = [&] {
        if (frame >= 0) {
          K k;
          k.frame = frame;
          /* (After another of this stretch, near that: a turn doesn't jump between them.) */
          const bool another = !more.empty() && more.back().first == i;
          k.value = shown.value(wanted[size_t(frame)], another ? more.back().second.value : ch.evaluate(frame));
          more.push_back({i, k});
        }
        worst = most;
        frame = -1;
      };
      for (int f = std::max(ch.keys[i].frame, 0) + 1; f < next; f++) {
        if (const float off = off_at(f); off > worst) {
          worst = off;
          frame = f;
        }
        if (loop > 1 && f > loops_from && (f - loops_from) % loop == 0) {
          found();
        }
      }
      found();
    }
    if (more.empty()) {
      break;
    }
    for (auto &[i, k] : more) {
      /* The stretch in two, smooth still where it was, else straight: neither can be timed as the whole was. */
      K &from = ch.keys[i];
      if (eased.contains(from.frame)) {
        eased.insert(k.frame);
        added.insert(k.frame);
      }
      from.hold = 0;
      from.interval = 1;
      if (from.interp == Interp::Cycle) {
        from.interp = Interp::Smooth;
        from.value = shown.value(want(from.frame), from.value);
      }
      k.interp = Interp::Linear;
      if (i + 1 < ch.keys.size()) {
        K &to = ch.keys[i + 1];
        k.interp = to.interp == Interp::Smooth || to.interp == Interp::Cycle ? Interp::Smooth : Interp::Linear;
        k.use_handles = to.use_handles;
        to.interp = to.interp == Interp::Cycle ? to.interp : k.interp;
        to.path_controls.clear();
        to.path_control_handles.clear();
      }
    }
    std::vector<K> with;
    with.reserve(ch.keys.size() + more.size());
    auto next = more.begin();
    for (size_t i = 0; i < ch.keys.size(); i++) {
      with.push_back(std::move(ch.keys[i]));
      for (; next != more.end() && next->first == i; ++next) {
        with.push_back(std::move(next->second));
      }
    }
    ch.keys = std::move(with);
  }
  /* Those that others keyed after them do without: a key bends the stretches two keys away. */
  for (bool fewer = !added.empty(); fewer;) {
    fewer = false;
    for (auto it = added.begin(); it != added.end();) {
      const size_t i = size_t(ch.key_at(*it) - ch.keys.data());
      const int from = ch.keys[i - std::min<size_t>(i, 3)].frame, to = ch.keys[std::min(i + 3, ch.keys.size() - 1)].frame;
      const K without = ch.keys[i];
      ch.keys.erase(ch.keys.begin() + std::ptrdiff_t(i));
      size_t in = i - std::min<size_t>(i, 3);
      bool same = true;
      for (int f = std::max(from, 0) + 1; f < to && same; f++) {
        while (in + 1 < ch.keys.size() && ch.keys[in + 1].frame <= f) {
          in++;
        }
        same = off_at(f) <= (eased.contains(ch.keys[in].frame) ? EASED_OFF : JOINED_OFF);
      }
      if (same) {
        it = added.erase(it);
        fewer = true;
        continue;
      }
      ch.keys.insert(ch.keys.begin() + std::ptrdiff_t(i), without);
      ++it;
    }
  }
  if (r_eased) {
    r_eased->insert(added.begin(), added.end());
  }
  channel_keys_changed();
  return ch.keys.back().frame > last;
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
      /* (A plain key, as the action's is once open or played: not with the hold and interval of its first.) */
      Key<float2> &first = channel_setup_key(out, start);
      if (const auto setup = c.action_setup.find(name); setup != c.action_setup.end() && !first.posed) {
        first.path_handles = setup->second.path_handles;
        first.path_in = setup->second.path_in;
        first.path_out = setup->second.path_out;
      }
    }
    return out;
  };
  r_offset = o;
  r_offset.offset_keys = opened(o.offset_keys, at_setup);
  r_channel = opened(ch, float2());
}

/* The keys made of the two, an action's start left out again (not the main timeline's, ""). */
template<typename T> static void offset_action_keep(Channel<T> &ch, const std::string &name, Channel<T> &made)
{
  if (!name.empty() && !made.keys.empty() && made.keys.front().frame == 0 && !made.keys.front().posed) {
    if (made.keys.front().path_handles != PathHandles::Auto) {
      ch.action_setup[name] = made.keys.front();
    }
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

/* What action bone actions add to an offset now, where what it goes into has its keys in them all: else those that play
 * there are worked out anew. */
static float2 offset_added(const ReferencePoint &o, const ActionTaken &takes)
{
  const bool all = !takes || std::all_of(o.offset_keys.actions.begin(), o.offset_keys.actions.end(),
                                         [&](const auto &action) { return takes(action.first); });
  return all ? o.offset_keys.from_action_bones : float2();
}

/* Adds a reference's offset to a point of the original: to its setup position (frame 0's offset)
 * and, for a keyed offset, to its Transform keys (the rest of it), in every timeline. */
static void add_offset(MeshPoint &p, const ReferencePoint &o, const OffsetPlay &play)
{
  Channel<float2> &ch = p.pos_keys;
  const float2 at_setup = offset_value(o, true), added = offset_added(o, play.takes);
  const float2 now = p.pos - p.setup_pos - ch.from_action_bones;
  const JoinedShown shown = {[&](float2 value, float2 offset) { return value + offset - at_setup; },
                             [](float2 value) { return value; }, [](float2 at, float2 /*near*/) { return at; }, true, play.whole};
  for (const std::string &name : offset_actions(ch, o, play.takes)) {
    ReferencePoint from;
    Channel<float2> to;
    offset_in_action(name, ch, o, at_setup, from, to);
    if (from.offset_keys.animated()) {
      keys_joined(to, from.offset_keys, float2(), at_setup, play.end(name), shown, &play.said->eased[name]);
      offset_action_keep(ch, name, to);
    }
  }
  if (o.offset_keys.animated() &&
      keys_joined(ch, o.offset_keys, now, at_setup, play.end(play.open), shown, &play.said->eased[play.open])) {
    play.said->cycles_to = ch.keys.back().frame;
  }
  p.setup_pos += at_setup;
  p.pos += o.offset - o.offset_keys.from_action_bones + added;
  p.transform = p.pos - p.setup_pos;
  ch.from_action_bones += added;
  ch.last = p.transform;
  ch.has_last = true;
}

/* Whether a handle that has taken an offset (`now` its keys, `was` before) shows apart from how it did where the main
 * timeline and an action both move it: a reference adds what each does as straight moves, a layer of its own as turns and
 * lengths, which come to the same only one at a time. */
static bool handle_adds_apart(const Channel<float2> &was, float2 still, const Channel<float2> &now, const ReferencePoint &o,
                              const JoinedShown &shown, const OffsetPlay &play)
{
  const float2 at_setup = offset_value(o, true);
  struct Timeline {
    Channel<float2> was, by, now;
    std::set<int> frames;
  };
  const auto timeline = [&](const std::string &name) {
    Timeline t{was, o.offset_keys, now, {FRAME_POSE}};
    if (name != play.open) {
      ReferencePoint by, none;
      offset_in_action(name, was, o, at_setup, by, t.was);
      offset_in_action(name, now, o, at_setup, none, t.now);
      t.by = by.offset_keys;
    }
    for (const Channel<float2> *c : {&t.was, &t.by}) {
      for (const Key<float2> &k : c->keys) {
        t.frames.insert(k.frame);
      }
    }
    return t;
  };
  const auto at = [](const Channel<float2> &c, int frame, float2 rest) { return c.animated() ? c.evaluate(frame) : rest; };
  std::optional<Timeline> main;
  std::set<std::string> names = offset_actions(was, o, play.takes);
  names.insert(play.open);
  for (const std::string &name : names) {
    if (name.empty() || !play.adds(name) || (play.takes && !play.takes(name))) {
      continue;
    }
    if (!main) {
      main = timeline("");
      if (!main->was.animated() && !main->by.animated()) {
        return false;
      }
    }
    const Timeline action = timeline(name);
    const float2 rest = play.open.empty() ? still : float2();
    for (const int f : main->frames) {
      for (const int k : action.frames) {
        const float2 before = shown.both(at(main->was, f, rest) + at(action.was, k, float2()),
                                         at(main->by, f, at_setup) + at(action.by, k, at_setup) - at_setup);
        const float2 after = shown.one(at(main->now, f, float2()) + at(action.now, k, float2()));
        if (length(after - before) > 0.002f) {
          return true;
        }
      }
    }
  }
  return false;
}

/* Whether such a handle shows apart from how it did between the frames of an action that is played at any part of a frame: there
 * a reference's offset is part of the way straight, a layer's own handle part of the turn, and no key can go between. */
static bool handle_between_apart(const Channel<float2> &was, const Channel<float2> &now, const ReferencePoint &o, const JoinedShown &shown,
                                 const OffsetPlay &play)
{
  const float2 at_setup = offset_value(o, true);
  std::set<std::string> names = offset_actions(was, o, play.takes);
  /* (The one open too, whose keys the channels hold.) */
  names.insert(play.open);
  for (const std::string &name : names) {
    if (name.empty() || !play.adds(name) || (play.takes && !play.takes(name))) {
      continue;
    }
    ReferencePoint by = o, none;
    Channel<float2> on = was, made = now;
    if (name != play.open) {
      offset_in_action(name, was, o, at_setup, by, on);
      offset_in_action(name, now, o, at_setup, none, made);
    }
    const Channel<float2> &offset = by.offset_keys;
    const auto halfway = [](const Channel<float2> &c, int f, float2 rest) {
      return c.animated() ? (c.evaluate(f) + c.evaluate(f + 1)) * 0.5f : rest;
    };
    for (int f = 0; made.animated() && f < made.keys.back().frame; f++) {
      const float2 before = shown.both(halfway(on, f, float2()), halfway(offset, f, at_setup));
      if (length(shown.one(halfway(made, f, float2())) - before) > 0.002f) {
        return true;
      }
    }
  }
  return false;
}

/* The same for a handle: the offsets add to the handle itself, its Angle and Length worked out
 * again from the setup handle they make. */
static void add_handle_offset(CurvePoint &cp, bool in, const ReferencePoint &o, const OffsetPlay &play)
{
  Channel<float2> &ch = in ? cp.handle_in_keys : cp.handle_out_keys;
  float2 &handle = in ? cp.handle_in : cp.handle_out;
  float2 &setup = in ? cp.setup_in : cp.setup_out;
  float2 &change = in ? cp.change_in : cp.change_out;
  const float2 at_setup = offset_value(o, true), added = offset_added(o, play.takes);
  const float2 own = o.offset - o.offset_keys.from_action_bones;
  const float2 was_setup = handle_setup(cp, in), new_setup = was_setup + at_setup;
  /* Without what the actions add now. */
  const float2 was_change = change - ch.from_action_bones;
  const Channel<float2> was = ch;
  /* (The offset adds as a straight move, but the keys turn and stretch the handle.) */
  const JoinedShown shown = {
      [&](float2 value, float2 offset) { return handle_from_change(was_setup, value, in) + offset; },
      [&](float2 value) { return handle_from_change(new_setup, value, in); },
      [&](float2 at, float2 near) { return handle_change(new_setup, at, near.x, in); }};
  for (const std::string &name : offset_actions(ch, o, play.takes)) {
    ReferencePoint from;
    Channel<float2> to;
    offset_in_action(name, ch, o, at_setup, from, to);
    if (play.takes && !play.takes(name)) {
      from.offset_keys.keys.clear();
    }
    /* (Its own keys there turn the setup handle, which moves: worked out again though the offset isn't keyed there.) */
    keys_joined(to, from.offset_keys, float2(), at_setup, play.end(name), shown);
    offset_action_keep(ch, name, to);
  }
  if (keys_joined(ch, o.offset_keys, was_change, at_setup, play.end(play.open), shown)) {
    play.said->cycles_to = ch.keys.back().frame;
  }
  play.said->handles_apart = play.said->handles_apart || handle_adds_apart(was, was_change, ch, o, shown, play);
  play.said->handles_apart_between = play.said->handles_apart_between || handle_between_apart(was, ch, o, shown, play);
  setup = new_setup;
  const bool adds = !(ch.from_action_bones == float2()) || !(added == float2());
  handle += own + added;
  change = handle_change(setup, handle, change.x, in);
  ch.from_action_bones =
      adds ? change - handle_change(setup, handle_from_change(was_setup, was_change, in) + own, was_change.x, in) : float2();
  ch.last = change;
  ch.has_last = true;
}

/* Adds a reference's handle offsets to a drawing's handles (and their keys). Returns how many. */
static int add_handle_offsets(VectorDrawing &d, const ReferenceSettings &rs, const OffsetPlay &play)
{
  int n = 0;
  for (Curve &curve : d.curves) {
    for (int i = 0; i < int(curve.points.size()); i++) {
      CurvePoint &cp = curve.points[i];
      for (const bool in : {true, false}) {
        if (const auto it = rs.handles.find(handle_key(d, curve, i, in)); it != rs.handles.end()) {
          add_handle_offset(cp, in, it->second, play);
          cp.handles_set = true;
          n++;
        }
      }
    }
  }
  return n;
}

/* The channels of a drawing's shape, with what each is at (a change, for a point's place and a handle). */
template<typename F> static void shape_channels(VectorDrawing &d, F &&f)
{
  for (MeshPoint &p : d.points) {
    f(p.pos_keys, p.transform, true);
    f(p.radius_keys, p.radius, false);
  }
  for (Curve &curve : d.curves) {
    for (CurvePoint &cp : curve.points) {
      f(cp.curvature_keys, cp.curvature, false);
      f(cp.handle_in_keys, cp.change_in, true);
      f(cp.handle_out_keys, cp.change_out, true);
    }
  }
}

/* A drawing with action `name`, which isn't open, open in it: starting from the setup, which an action's keys leave out. */
static VectorDrawing drawing_in_action(const VectorDrawing &d, const std::string &name)
{
  VectorDrawing out = d;
  shape_channels(out, [&](auto &ch, auto &value, bool change) {
    using T = std::decay_t<decltype(value)>;
    const T setup = change ? T{} : ch.posed() ? ch.keys.front().rest : ch.animated() ? ch.evaluate(0) : value - ch.from_action_bones;
    const auto it = ch.actions.find(name);
    ch.keys = it == ch.actions.end() ? std::vector<Key<T>>() : it->second;
    ch.from_action_bones = {};
    if (!ch.keys.empty()) {
      Key<T> &first = channel_setup_key(ch, setup);
      if (const auto start = ch.action_setup.find(name); start != ch.action_setup.end() && !first.posed) {
        first.path_handles = start->second.path_handles;
        first.path_in = start->second.path_in;
        first.path_out = start->second.path_out;
      }
    }
    value = setup;
  });
  drawing_values_from_changes(out);
  return out;
}

/* Keyed as one (Key Whole Drawing), a drawing's points bend each other's stretches: one with a reference's offsets in it (`d`, as
 * `before` without) and all keyed on each frame any is may show up to many pixels from what the two showed. Keys them together on
 * more frames then, as few as hold every one of them within half a pixel. */
static void whole_joined(VectorDrawing &d, const VectorDrawing &before, const ReferenceSettings &rs, const OffsetPlay &play)
{
  std::set<std::string> names;
  const auto keyed_in = [&](const auto &offsets) {
    for (const auto &[key, o] : offsets) {
      if (!o.offset_keys.keys.empty()) {
        names.insert(play.open);
      }
      for (const auto &[name, keys] : o.offset_keys.actions) {
        if (!play.takes || play.takes(name)) {
          names.insert(name);
        }
      }
    }
  };
  keyed_in(rs.points);
  keyed_in(rs.handles);
  for (const std::string &name : names) {
    const bool open = name == play.open;
    const VectorDrawing was = open ? before : drawing_in_action(before, name);
    Layer keyed;
    keyed.type = LayerType::Vector;
    keyed.key_whole_drawing = true;
    keyed.drawing = open ? d : drawing_in_action(d, name);
    drawing_key_whole(keyed, true, name);
    VectorDrawing &now = keyed.drawing;
    std::set<int> frames;
    bool loops = false;
    shape_channels(now, [&](auto &ch, auto &, bool) {
      for (const auto &k : ch.keys) {
        frames.insert(k.frame);
        loops = loops || k.interp == Interp::Cycle;
      }
    });
    if (frames.size() < 2 || loops) {
      continue;
    }
    const int last = *frames.rbegin();
    /* What each channel that moves is held to, and how it shows. */
    struct Held {
      Channel<float2> *pair = nullptr;
      Channel<float> *one = nullptr;
      std::vector<float2> wanted;
      std::function<float2(float2)> shown;
      std::function<float2(float2, float2)> value;

      float2 at(int f) const { return pair ? pair->evaluate(f) : float2(one->evaluate(f), 0.0f); }
      float off(int f) const { return length(shown(at(f)) - wanted[size_t(f)]); }
    };
    std::vector<Held> all;
    const auto hold = [&](auto &ch, const std::function<float2(int)> &want, std::function<float2(float2)> shown,
                          std::function<float2(float2, float2)> value) {
      if (!ch.animated()) {
        return;
      }
      Held held;
      if constexpr (std::is_same_v<std::decay_t<decltype(ch)>, Channel<float2>>) {
        held.pair = &ch;
      }
      else {
        held.one = &ch;
      }
      held.shown = std::move(shown);
      held.value = std::move(value);
      bool moves = false;
      for (int f = 0; f <= last; f++) {
        held.wanted.push_back(want(f));
        moves = moves || length(held.wanted.back() - held.wanted.front()) > 1e-6f;
      }
      if (moves) {
        all.push_back(std::move(held));
      }
    };
    const auto itself = [](float2 v) { return v; };
    const auto the_same = [](float2 at, float2 /*near*/) { return at; };
    /* An offset on this timeline. */
    const auto offset_of = [&](const ReferencePoint &o) {
      ReferencePoint by = o;
      Channel<float2> on;
      if (!open) {
        offset_in_action(name, Channel<float2>(), o, offset_value(o, true), by, on);
      }
      const float2 still = open ? o.offset - o.offset_keys.from_action_bones : offset_value(o, true);
      return [by, still](int f) { return by.offset_keys.animated() ? by.offset_keys.evaluate(f) : still; };
    };
    const auto own = [](const auto &ch, const auto &value) {
      return [&ch, still = value - ch.from_action_bones](int f) { return ch.animated() ? ch.evaluate(f) : still; };
    };
    for (size_t i = 0; i < now.points.size(); i++) {
      MeshPoint &p = now.points[i];
      const MeshPoint &had = was.points[i];
      const auto o = rs.points.find(p.id);
      std::function<float2(int)> want = own(had.pos_keys, had.transform);
      if (o != rs.points.end()) {
        want = [was_at = want, by = offset_of(o->second), at_setup = offset_value(o->second, true)](int f) {
          return was_at(f) + by(f) - at_setup;
        };
      }
      hold(p.pos_keys, want, itself, the_same);
      hold(p.radius_keys, [at = own(had.radius_keys, had.radius)](int f) { return float2(at(f), 0.0f); }, itself, the_same);
    }
    for (size_t c = 0; c < now.curves.size(); c++) {
      for (size_t i = 0; i < now.curves[c].points.size(); i++) {
        CurvePoint &cp = now.curves[c].points[i];
        const CurvePoint &had = was.curves[c].points[i];
        hold(cp.curvature_keys, [at = own(had.curvature_keys, had.curvature)](int f) { return float2(at(f), 0.0f); }, itself,
             the_same);
        for (const bool in : {true, false}) {
          if (!cp.handles_set) {
            continue;
          }
          const auto o = rs.handles.find(handle_key(now, now.curves[c], int(i), in));
          const float2 was_setup = handle_setup(had, in), setup = handle_setup(cp, in);
          std::function<float2(int)> want = [at = in ? own(had.handle_in_keys, had.change_in) : own(had.handle_out_keys, had.change_out),
                                             was_setup, in](int f) { return handle_from_change(was_setup, at(f), in); };
          if (o != rs.handles.end()) {
            want = [was_at = want, by = offset_of(o->second)](int f) { return was_at(f) + by(f); };
          }
          hold(in ? cp.handle_in_keys : cp.handle_out_keys, want,
               [setup, in](float2 v) { return handle_from_change(setup, v, in); },
               [setup, in](float2 at, float2 near) { return handle_change(setup, at, near.x, in); });
        }
      }
    }
    /* (A key put on another's frame has what the point's keys showed there, bent by the offset's that came after.) */
    bool moved = false;
    for (Held &held : all) {
      const auto put = [&](auto &ch) {
        for (auto &k : ch.keys) {
          if (k.frame > 0 && held.off(k.frame) > JOINED_OFF) {
            const float2 value = held.value(held.wanted[size_t(k.frame)], held.at(k.frame));
            moved = moved || held.off(k.frame) > EASED_OFF;
            if constexpr (std::is_same_v<std::decay_t<decltype(k.value)>, float2>) {
              k.value = value;
            }
            else {
              k.value = value.x;
            }
          }
        }
      };
      held.pair ? put(*held.pair) : put(*held.one);
    }
    std::set<int> added;
    /* The frame furthest off of each stretch between two keyed frames. */
    const auto furthest = [&] {
      std::vector<int> found;
      for (auto it = frames.begin(); std::next(it) != frames.end(); ++it) {
        float worst = EASED_OFF;
        int frame = -1;
        for (int f = std::max(*it, 0) + 1; f < *std::next(it); f++) {
          for (const Held &held : all) {
            if (const float off = held.off(f); off > worst) {
              worst = off;
              frame = f;
            }
          }
        }
        if (frame >= 0) {
          found.push_back(frame);
        }
      }
      return found;
    };
    /* (A key put in a stretch: smooth still where it was, else straight, as neither part can be timed as the whole was.) */
    const auto key_put = [](auto &ch, int frame, const auto &value) {
      const size_t to = size_t(std::upper_bound(ch.keys.begin(), ch.keys.end(), frame,
                                                [](int f, const auto &k) { return f < k.frame; }) - ch.keys.begin());
      const bool smooth = to < ch.keys.size() && ch.keys[to].interp == Interp::Smooth;
      std::decay_t<decltype(ch.keys.front())> k;
      k.frame = frame;
      k.value = value;
      k.interp = smooth ? Interp::Smooth : Interp::Linear;
      if (to < ch.keys.size()) {
        ch.keys[to].interp = k.interp;
        ch.keys[to].path_controls.clear();
        ch.keys[to].path_control_handles.clear();
      }
      if (to > 0) {
        ch.keys[to - 1].hold = 0;
        ch.keys[to - 1].interval = 1;
      }
      ch.keys.insert(ch.keys.begin() + std::ptrdiff_t(to), std::move(k));
    };
    for (std::vector<int> more = furthest(); !more.empty(); more = furthest()) {
      for (Held &held : all) {
        std::vector<float2> values;
        for (const int f : more) {
          values.push_back(held.value(held.wanted[size_t(f)], values.empty() ? held.at(f) : values.back()));
        }
        for (size_t i = 0; i < more.size(); i++) {
          held.pair ? key_put(*held.pair, more[i], values[i]) : key_put(*held.one, more[i], values[i].x);
        }
      }
      frames.insert(more.begin(), more.end());
      added.insert(more.begin(), more.end());
      channel_keys_changed();
    }
    if (added.empty() && !moved) {
      continue;
    }
    /* Those that others keyed after them do without. */
    for (bool fewer = !added.empty(); fewer;) {
      fewer = false;
      for (auto it = added.begin(); it != added.end();) {
        const int frame = *it;
        const auto at = frames.find(frame);
        auto from = at, to = at;
        for (int i = 0; i < 3; i++) {
          from = from == frames.begin() ? from : std::prev(from);
          to = std::next(to) == frames.end() ? to : std::next(to);
        }
        std::vector<Channel<float2>> pairs;
        std::vector<Channel<float>> ones;
        for (Held &held : all) {
          held.pair ? pairs.push_back(*held.pair) : ones.push_back(*held.one);
          const auto out = [&](auto &ch) { std::erase_if(ch.keys, [&](const auto &k) { return k.frame == frame; }); };
          held.pair ? out(*held.pair) : out(*held.one);
        }
        const bool same = std::all_of(all.begin(), all.end(), [&](const Held &held) {
          for (int f = std::max(*from, 0) + 1; f < *to; f++) {
            if (held.off(f) > EASED_OFF) {
              return false;
            }
          }
          return true;
        });
        if (same) {
          frames.erase(frame);
          it = added.erase(it);
          fewer = true;
          continue;
        }
        size_t pair = 0, one = 0;
        for (Held &held : all) {
          held.pair ? void(*held.pair = std::move(pairs[pair++])) : void(*held.one = std::move(ones[one++]));
        }
        ++it;
      }
    }
    play.said->eased[name].insert(added.begin(), added.end());
    /* Into the drawing's own. */
    std::vector<Channel<float2> *> pairs;
    std::vector<Channel<float> *> ones;
    shape_channels(now, [&](auto &ch, auto &, bool) {
      if constexpr (std::is_same_v<std::decay_t<decltype(ch)>, Channel<float2>>) {
        pairs.push_back(&ch);
      }
      else {
        ones.push_back(&ch);
      }
    });
    size_t pair = 0, one = 0;
    shape_channels(d, [&](auto &ch, auto &, bool) {
      if constexpr (std::is_same_v<std::decay_t<decltype(ch)>, Channel<float2>>) {
        if (open) {
          ch.keys = std::move(pairs[pair++]->keys);
        }
        else {
          offset_action_keep(ch, name, *pairs[pair++]);
        }
      }
      else {
        if (open) {
          ch.keys = std::move(ones[one++]->keys);
        }
        else {
          offset_action_keep(ch, name, *ones[one++]);
        }
      }
    });
    channel_keys_changed();
  }
}

/* The timeline a layer's channels hold the keys of: the action being edited, or the main one (""). */
static std::string timeline_open(const Document &doc, const Layer &layer)
{
  return layer_keys_editable(doc, layer.id) ? doc.action : std::string();
}

/* How offsets go into the keys of `ref`'s original or of itself, `takes` the actions they may (none given: any). */
static OffsetPlay offset_play(const Document &doc, const Layer &ref, const ActionTaken &takes = {})
{
  OffsetPlay play;
  play.takes = takes;
  play.open = timeline_open(doc, ref);
  /* How far a Cycle is keyed at most: its keys, every point's with Key Whole Drawing, would make each edit take seconds and
   * fill the memory in a long animation. (A frame-by-frame layer's take turns with the drawings there are: as far as it goes.) */
  const Layer *source = layer_find(doc, ref.reference_source);
  const bool keyed = source && !source->frame_by_frame;
  play.whole = keyed && source->key_whole_drawing;
  const size_t points = !keyed ? 0 : source->key_whole_drawing ? source->drawing.points.size() : ref.reference.points.size();
  const int most = keyed ? std::max(CYCLE_KEYED_MOST / std::max(int(points), 1), CYCLE_KEYED_LEAST) : INT32_MAX;
  play.end = [&doc, rig = layer_armature(doc, ref.id), open = play.open, most, said = play.said](const std::string &timeline) {
    /* (An action plays as long as it is; keys past its end would make it longer.) */
    const int end = !timeline.empty() && rig ? int(std::ceil(action_length(*rig, timeline, timeline == open))) :
                                               std::max(doc.frame_end, document_play_last(doc));
    said->cycles_short_of = end > most ? std::max(said->cycles_short_of, end) : said->cycles_short_of;
    return std::min(end, most);
  };
  play.adds = [rig = layer_armature(doc, ref.id)](const std::string &action) {
    if (!rig || action_muted(*rig, action)) {
      return false;
    }
    const ActionPlay *own = action_play_find(*rig, action);
    return action_frame_by(*rig, action) != ActionFrameBy::Own || (own && (own->frame > 0.0f || own->frame_keys.animated()));
  };
  return play;
}

/* An offset on a frame of a timeline, `open` the one its channel holds the keys of. */
static float2 offset_on(const ReferencePoint &o, const FrameShown &on, const std::string &open)
{
  const float2 rest = offset_value(o, true);
  if (on.timeline == open) {
    return o.offset_keys.animated() ? o.offset_keys.evaluate(on.frame) : rest;
  }
  if (!o.offset_keys.actions.contains(on.timeline)) {
    return rest;
  }
  ReferencePoint there;
  Channel<float2> none;
  offset_in_action(on.timeline, Channel<float2>(), o, rest, there, none);
  return there.offset_keys.animated() ? there.offset_keys.evaluate(on.frame) : rest;
}

/* What a copy's points are moved by as it plays where an action playing by its own Frame has drawings to pick, by the timeline
 * the drawing shown is from (the main one: "") and its frame there: they go by both, which neither's own frames say. */
struct PlayedOffsets {
  struct Moved {
    /* The action's frames that hold the drawing: from its key until the next. */
    int from = 0, until = INT32_MAX;
    std::map<uint64_t, float2> points;
    std::map<ReferenceHandleKey, float2> handles;
    bool operator==(const Moved &) const = default;
  };
  std::map<std::string, std::map<int, Moved>> on;
  /* The first frame with a drawing of its own in each action that plays: before it the main timeline's shows, and would no more
   * with a drawing there. */
  std::map<std::string, int> starts;
  /* Whether they are at several places while an action holds one drawing, which can show but one. */
  bool apart = false;
};

/* A copy's offsets on the drawings of a frame-by-frame layer, which hold still: each drawing takes them as they are where it
 * is shown, and one shown while they move gets a copy for each place. */
struct DrawingOffsets {
  std::string open;
  std::map<int, FrameShown> shown;
  /* Those worked out as it plays, by the timeline and its frame (PlayedOffsets). */
  struct Played {
    int from = 0, until = INT32_MAX;
    std::map<const ReferencePoint *, float2> by;
  };
  std::map<std::string, std::map<int, Played>> played;
  int added = 0;
  /* Whether they move in an action before its first drawing, which that can't show. */
  bool moved_before = false;
  /* The frame a Cycle was followed to on the main timeline (0: none). */
  int cycles_to = 0;
};
static PlayedOffsets offsets_played(const Document &doc, const Layer &ref);

/* What an offset is where a drawing is shown. */
static float2 offset_shown(const DrawingOffsets &by, const ReferencePoint &o, const FrameShown &on)
{
  if (const auto there = by.played.find(on.timeline); there != by.played.end()) {
    /* (Those of the last frame it played the drawing on before this one, or the first it does, but where the action has them
     * elsewhere on this one: never played, it is seen with the action open, as that has them.) */
    const auto next = there->second.upper_bound(on.frame);
    const float2 own = offset_on(o, on, by.open);
    const auto as_played = [&](const auto &played) -> const float2 * {
      const auto it = played.second.by.find(&o);
      return it != played.second.by.end() &&
                     (played.first == on.frame || length(offset_on(o, {on.timeline, played.first}, by.open) - own) < 1e-6f) ?
                 &it->second :
                 nullptr;
    };
    const float2 *at = nullptr;
    if (next != there->second.begin() && on.frame < std::prev(next)->second.until) {
      at = as_played(*std::prev(next));
    }
    if (!at && next != there->second.end() && on.frame >= next->second.from) {
      at = as_played(*next);
    }
    return at ? *at : own;
  }
  return offset_on(o, on, by.open);
}

/* `was`: what of the offsets played as the copy still was one (offsets_played). */
static DrawingOffsets offsets_by_drawing(Document &doc, Layer &frames, const Layer &ref, const ReferenceSettings &rs,
                                         const PlayedOffsets &was)
{
  const OffsetPlay play = offset_play(doc, ref);
  DrawingOffsets by;
  by.open = timeline_open(doc, ref);
  const auto moves = [](const ReferencePoint &o) { return o.offset_keys.animated() || !o.offset_keys.actions.empty(); };
  const auto any_moves = [&](const auto &offsets) {
    return std::any_of(offsets.begin(), offsets.end(), [&](const auto &e) { return moves(e.second); });
  };
  if (!any_moves(rs.points) && !any_moves(rs.handles)) {
    return by;
  }
  for (const auto &[action, frames_on] : was.on) {
    for (const auto &[frame, moved] : frames_on) {
      by.played[action][frame] = {moved.from, moved.until, {}};
      auto &at = by.played[action][frame].by;
      for (const auto &[point, by_much] : moved.points) {
        if (const auto o = rs.points.find(point); o != rs.points.end()) {
          at[&o->second] = by_much;
        }
      }
      for (const auto &[key, by_much] : moved.handles) {
        if (const auto o = rs.handles.find(key); o != rs.handles.end()) {
          at[&o->second] = by_much;
        }
      }
    }
  }
  /* Those that move something of a drawing. */
  std::map<int, std::vector<const ReferencePoint *>> found;
  const auto moving_in = [&](int id) -> const std::vector<const ReferencePoint *> & {
    const auto [it, added] = found.try_emplace(id);
    const VectorDrawing *d = added ? frame_artwork(frames, id) : nullptr;
    if (d) {
      for (const auto &[point, o] : rs.points) {
        if (moves(o) && drawing_point_index(*d, point) >= 0) {
          it->second.push_back(&o);
        }
      }
      for (const Curve &curve : d->curves) {
        for (int i = 0; i < int(curve.points.size()) && !rs.handles.empty(); i++) {
          for (const bool in : {true, false}) {
            if (const auto o = rs.handles.find(handle_key(*d, curve, i, in)); o != rs.handles.end() && moves(o->second)) {
              it->second.push_back(&o->second);
            }
          }
        }
      }
    }
    return it->second;
  };
  std::map<std::string, int> lasts;
  std::map<int, std::vector<float>> firsts;
  by.shown = frame_drawings_part(
      doc, frames,
      [&](int id, const FrameShown &on) {
        std::vector<float> values;
        const auto first = firsts.find(id);
        const auto starts = was.starts.find(on.timeline);
        const bool before = first != firsts.end() && starts != was.starts.end() && on.frame < starts->second;
        for (const ReferencePoint *o : moving_in(id)) {
          const float2 v = offset_shown(by, *o, on);
          values.insert(values.end(), {v.x, v.y});
        }
        if (before) {
          /* (As on the main timeline first, which makes no drawing.) */
          by.moved_before = by.moved_before || values != first->second;
          return first->second;
        }
        firsts.try_emplace(id, values);
        return values;
      },
      [&](const std::string &timeline) {
        if (const auto it = lasts.find(timeline); it != lasts.end()) {
          return it->second;
        }
        int last = 0;
        bool cycles = false;
        const auto until = [&](const auto &offsets) {
          for (const auto &[key, o] : offsets) {
            const auto there = o.offset_keys.actions.find(timeline);
            const std::vector<Key<float2>> *keys = timeline == by.open                    ? &o.offset_keys.keys :
                                                   there != o.offset_keys.actions.end() ? &there->second :
                                                                                          nullptr;
            if (keys && !keys->empty()) {
              last = std::max(last, keys->back().frame);
              Channel<float2> there_on;
              there_on.keys = *keys;
              /* (An action's only key after its setup plays from there.) */
              cycles = cycles || channel_loops_on(there_on) || (keys->size() == 1 && keys->back().interp == Interp::Cycle);
            }
          }
        };
        until(rs.points);
        until(rs.handles);
        if (const auto played = was.on.find(timeline); played != was.on.end() && !played->second.empty()) {
          last = std::max(last, played->second.rbegin()->first);
        }
        if (cycles) {
          /* It goes on past its last key, as far as the timeline plays: its drawings by turns. */
          last = std::max(last, play.end(timeline));
          if (timeline.empty()) {
            const Layer *timing = frames_owner(doc, frames.id);
            const Channel<float> &blocks = (timing ? timing : &frames)->frame_keys;
            const auto main = blocks.actions.find("");
            const std::vector<Key<float>> *keys = main != blocks.actions.end()                        ? &main->second :
                                                  timeline_open(doc, timing ? *timing : frames).empty() ? &blocks.keys :
                                                                                                          nullptr;
            last = keys && !keys->empty() ? std::max(last, keys->back().frame) : last;
            by.cycles_to = last;
          }
        }
        lasts[timeline] = last;
        return last;
      },
      &by.added);
  return by;
}

/* `rs`'s offsets as drawing `id` takes them: still ones. */
static void offsets_held(const DrawingOffsets &by, int id, const ReferenceSettings &rs, ReferenceSettings &r_held)
{
  const auto on = by.shown.find(id);
  const auto hold = [&](const auto &from, auto &to) {
    to.clear();
    for (const auto &[key, o] : from) {
      to[key].offset = on != by.shown.end() ? offset_shown(by, o, on->second) : offset_value(o, true);
    }
  };
  hold(rs.points, r_held.points);
  hold(rs.handles, r_held.handles);
}

/* Whether an offset moves where drawings can't take it, having no keys: in an action that doesn't say which drawings show,
 * or one a bone (or a fix) plays, which picks none on the main timeline (a turn has no holds to give them), so what is
 * drawn for it shows only while the action is open. */
static bool offset_left_out(const Document &doc, const ReferencePoint &o, const Layer &ref, const Layer &timing)
{
  const std::string open = timeline_open(doc, ref), timing_open = timeline_open(doc, timing);
  const Layer *rig = layer_armature(doc, ref.id);
  const auto times = [&](const std::string &name) {
    const std::vector<Key<float>> *keys = &timing.frame_keys.keys;
    if (name != timing_open) {
      const auto it = timing.frame_keys.actions.find(name);
      keys = it != timing.frame_keys.actions.end() ? &it->second : nullptr;
    }
    return keys && !keys->empty() && (!rig || action_frame_by(*rig, name) == ActionFrameBy::Own);
  };
  if (!open.empty() && o.offset_keys.animated() && !times(open)) {
    return true;
  }
  return std::any_of(o.offset_keys.actions.begin(), o.offset_keys.actions.end(),
                     [&](const auto &action) { return !action.first.empty() && !action.second.empty() && !times(action.first); });
}

/* What is said of a layer that shows otherwise than it did. While references are broken (references_break) it waits till they
 * all are, and is said only of one that does. */
struct ShownOtherwise {
  uint64_t layer = 0;
  std::string message;
};
static std::vector<ShownOtherwise> *g_said_of = nullptr;

static void otherwise_say(const Layer &layer, const std::string &message)
{
  if (g_said_of) {
    g_said_of->push_back({layer.id, message});
  }
  else {
    report(ReportType::Warning, message);
  }
}

static void played_apart_say(const Layer &layer, const PlayedOffsets &played, const DrawingOffsets &by)
{
  if (played.apart || by.moved_before) {
    otherwise_say(layer, "\"" + layer.name + "\": its points move while an action holds a drawing, which holds still now: "
                         "check the other frames");
  }
}

static void drawings_added_say(const std::string &name, const DrawingOffsets &by)
{
  if (by.added > 0) {
    report(ReportType::Info,
           "\"" + name + "\" has " + std::to_string(by.added) +
               (by.added == 1 ? " drawing more, as its points move while one is shown" :
                                " drawings more, as its points move while one is shown") +
               (by.cycles_to > 0 ? ": its Cycle goes on to frame " + std::to_string(by.cycles_to) + " and stops there" : ""));
  }
}

/* Keys on so many frames more are not worth a word. */
static constexpr size_t EASED_FEW = 3;

static void offsets_say(const Layer &layer, const OffsetSaid &said)
{
  const std::string &name = layer.name;
  if (said.cycles_to > 0 && said.cycles_short_of > said.cycles_to) {
    otherwise_say(layer, "\"" + name + "\": a Cycle of its points goes on to frame " + std::to_string(said.cycles_to) + " of " +
                             std::to_string(said.cycles_short_of) +
                             ", keyed frame by frame, and stops there: more keys would make it slow to edit");
  }
  else if (said.cycles_to > 0) {
    report(ReportType::Info, "\"" + name + "\": a Cycle of its points goes on to frame " + std::to_string(said.cycles_to) +
                                 ", keyed frame by frame, and stops there");
  }
  size_t eased = 0;
  for (const auto &[timeline, frames] : said.eased) {
    eased += frames.size();
  }
  if (eased > EASED_FEW) {
    report(ReportType::Info, "\"" + name + "\" got keys on " + std::to_string(eased) +
                                 " more frames, so its points move as the copy showed");
  }
  if (said.handles_apart) {
    otherwise_say(layer, "\"" + name + "\": a handle moved both by keys and in an action shows differently where both play");
  }
  else if (said.handles_apart_between) {
    otherwise_say(layer, "\"" + name + "\": a handle moved in an action shows differently between the action's frames");
  }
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
static VectorDrawing reference_broken_drawing(const VectorDrawing &original, const Layer &ref, const OffsetPlay &play)
{
  Layer plain = ref;
  plain.reference.points.clear();
  plain.reference.handles.clear();
  VectorDrawing d = reference_built_from(original, plain, false);
  if (!ref.reference.follow_animation) {
    /* Only the original's setup shape showed: none of its animation, on any timeline, nor what it or its actions are at on
     * the frame shown. */
    const auto still = [](auto &ch, auto &setup, bool change) {
      if (!change && !ch.animated()) {
        setup -= ch.from_action_bones;
      }
      ch.keys.clear();
      ch.actions.clear();
      ch.action_setup.clear();
      ch.from_action_bones = {};
      ch.action_bone_live = false;
      ch.action_played = {};
      ch.action_slope = {};
      ch.unkeyed_edit = {};
      ch.last = setup;
    };
    for (MeshPoint &p : d.points) {
      p.transform = {};
      still(p.pos_keys, p.transform, true);
      still(p.radius_keys, p.radius, false);
    }
    for (Curve &curve : d.curves) {
      for (CurvePoint &cp : curve.points) {
        cp.change_in = cp.change_out = {};
        still(cp.curvature_keys, cp.curvature, false);
        still(cp.handle_in_keys, cp.change_in, true);
        still(cp.handle_out_keys, cp.change_out, true);
      }
    }
  }
  const VectorDrawing without = play.whole ? d : VectorDrawing();
  add_handle_offsets(d, ref.reference, play);
  for (MeshPoint &p : d.points) {
    if (const auto it = ref.reference.points.find(p.id); it != ref.reference.points.end()) {
      add_offset(p, it->second, play);
    }
  }
  if (play.whole) {
    whole_joined(d, without, ref.reference, play);
  }
  std::erase_if(d.shapes, [](const Shape &s) { return s.hidden; });
  return d;
}

/* Gives `layer` the Parent Bone of `by`, with its settings. */
static void bone_taken(Layer &layer, const Layer &by)
{
  layer.parent_bone = by.parent_bone;
  layer.parent_bone_points = by.parent_bone_points;
  layer.parent_bone_chain_end = by.parent_bone_chain_end;
  layer.parent_bone_head = by.parent_bone_head;
  layer.parent_bone_tail = by.parent_bone_tail;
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

/* `t` as a layer's own position, rotation, shear and scale, as near as they come to those of `like`: flipped as that is, its X
 * axis tilted as much, and turned as it where `t` has no width or height to say how. */
static FramePlace place_of(const Transform2D &t, const FramePlace &like, int frame)
{
  FramePlace place{frame, t.apply({}), like.shear, like.scale, like.rotation};
  const float wide = length(float2(t.a, t.b)), high = length(float2(t.c, t.d));
  if (wide < 1e-6f || high < 1e-6f) {
    place.scale = {std::copysign(wide, like.scale.x), std::copysign(high, like.scale.y)};
    if (wide > high) {
      place.rotation = std::atan2(t.b, t.a) * 180.0f / PI - like.shear.x + (like.scale.x < 0.0f ? 180.0f : 0.0f);
    }
    else if (high > wide) {
      place.rotation = std::atan2(-t.c, t.d) * 180.0f / PI - like.shear.y + (like.scale.y < 0.0f ? 180.0f : 0.0f);
    }
    return place;
  }
  Layer made;
  made.set_local_transform(t, like.scale.x < 0.0f);
  place.rotation = made.rotation - like.shear.x;
  place.shear.y = made.shear.y + like.shear.x;
  place.scale = made.scale;
  return place;
}

/* Whether something is flat: nothing says how it is turned or sized then. */
static bool flat(const Transform2D &t)
{
  return std::fabs(t.a * t.d - t.b * t.c) < 1e-9f;
}

/* Whether something shows as a point, no width nor height left: nothing says where a copy that shows so is to be. One whose
 * original is flat does, whatever its own size is. */
static bool to_a_point(const Transform2D &t)
{
  return length(float2(t.a, t.b)) < 1e-6f && length(float2(t.c, t.d)) < 1e-6f;
}

/* Whether a reference took over any of its original's transform. */
static bool placed_itself(const Layer &ref)
{
  const std::set<std::string> &own = ref.reference.own_channels;
  return own.count("position") || own.count("rotation") || own.count("scale") || own.count("shear");
}

/* Whether a driver of `layer`'s own moves it. */
static bool placed_by_driver(const Document &doc, uint64_t layer)
{
  return std::any_of(doc.drivers.begin(), doc.drivers.end(), [&](const Driver &d) {
    return d.target.layer == layer && d.error.empty() &&
           (d.target.path == "position" || d.target.path == "rotation" || d.target.path == "scale" || d.target.path == "shear");
  });
}

/* The copied bone layers being broken that have been given their originals' bones, by copy: what is in one goes by them as its
 * original goes by the original's. */
static std::map<uint64_t, uint64_t> g_rigs;

/* The bone layer `id` is one of those copies of, or 0. */
static uint64_t rig_copied(uint64_t id)
{
  const auto it = g_rigs.find(id);
  return it != g_rigs.end() ? it->second : 0;
}

/* Whether the bones of a bone layer are those of another: the same one, or the original it was given them by. */
static bool same_bones(const Layer *rig, const Layer *own)
{
  return rig && own && (rig->id == own->id || rig_copied(own->id) == rig->id);
}

/* Whether a reference can show elsewhere than its original: it, or a referenced group it is in, has a place of its own (a
 * group's, one a driver gives it too) or is in another group. */
static bool reference_aside(const Document &doc, uint64_t id)
{
  const auto parent = [&](const Layer *layer) { return layer_parent(const_cast<Document &>(doc), layer->id); };
  const Layer *at = layer_find(doc, id);
  const Layer *original = at ? layer_find(doc, at->reference_source) : nullptr;
  while (at && original && at != original) {
    if (rig_copied(at->id) == original->id) {
      /* (What is in a copied bone layer has its bones where the original's has them, wherever the copy is.) */
      return false;
    }
    if (at->reference_source != original->id || placed_itself(*at) || (at->id != id && placed_by_driver(doc, at->id))) {
      return true;
    }
    at = parent(at);
    original = parent(original);
  }
  return at != original;
}

/* Whether a layer in a copied group shows elsewhere than its own place, or that of a referenced group it is in there, puts
 * it: it was moved to another group in the copy or has a place of its own, and in a copy the original's place shows. */
static bool elsewhere_in_copy(const Document &doc, const Layer &ref);

/* What each reference was one of as breaking began: those broken first are none by the time the deforms that name them are
 * taken. */
static std::map<uint64_t, uint64_t> g_copies_of;
/* Of those, the ones with Match Original off; the ones being broken now; and the layers about to be deleted. */
static std::set<uint64_t> g_unmatched, g_breaking_now, g_going;
/* And the copied groups that stay at their own place as they are broken, their references put where they showed instead: what
 * isn't one in there would go along, and one a driver puts somewhere can't be put elsewhere. */
static std::set<uint64_t> g_stays;
/* Those a driver of their original's, theirs now, moves elsewhere than they showed. */
static std::vector<uint64_t> g_driven_apart;
/* Those a driver moves elsewhere than they showed, with no bone; and references still, whose group in a copy is one no more. */
static std::vector<uint64_t> g_driven_away, g_left_behind;
static int g_breaking = 0;

/* Around breaking several references that may name each other (a copied group's deforms or bones, the shapes in it): what they
 * were copies of stays known till the last is broken. `going`: layers about to be deleted, whose references are broken. */
struct ReferencesBreaking {
  explicit ReferencesBreaking(const Document &doc, const std::vector<uint64_t> &going = {});
  ~ReferencesBreaking();
  ReferencesBreaking(const ReferencesBreaking &) = delete;
  ReferencesBreaking &operator=(const ReferencesBreaking &) = delete;
};

ReferencesBreaking::ReferencesBreaking(const Document &doc, const std::vector<uint64_t> &going)
{
  g_going.insert(going.begin(), going.end());
  const bool first = g_breaking++ == 0;
  if (!first && going.empty()) {
    return;
  }
  for (const Layer *layer : document_layers_flat(doc)) {
    if (!layer->is_reference()) {
      continue;
    }
    if (first) {
      g_copies_of[layer->id] = layer->reference_source;
      if (!layer->reference.match_original) {
        g_unmatched.insert(layer->id);
      }
      const auto own = [](auto &&self, const Layer &group) -> bool {
        return std::any_of(group.children.begin(), group.children.end(),
                           [&](const Layer &child) { return !child.is_reference() || self(self, child); });
      };
      if (layer->is_group() &&
          (placed_by_driver(doc, layer->id) || placed_by_driver(doc, layer->reference_source) || own(own, *layer)))
      {
        g_stays.insert(layer->id);
      }
    }
    if (g_going.count(layer->reference_source)) {
      g_breaking_now.insert(layer->id);
    }
  }
}

ReferencesBreaking::~ReferencesBreaking()
{
  if (--g_breaking == 0) {
    g_copies_of.clear();
    g_unmatched.clear();
    g_breaking_now.clear();
    g_going.clear();
    g_stays.clear();
    g_driven_apart.clear();
    g_driven_away.clear();
    g_left_behind.clear();
    g_rigs.clear();
  }
}

static bool elsewhere_in_copy(const Document &doc, const Layer &ref)
{
  const auto parent = [&](const Layer &layer) { return layer_parent(const_cast<Document &>(doc), layer.id); };
  const Layer *at = &ref;
  for (const Layer *in = parent(ref); at->is_reference() && in && in->is_reference(); in = parent(*in)) {
    const Layer *source = layer_find(doc, at->reference_source);
    const Layer *beside = source ? parent(*source) : nullptr;
    if (!source || !beside || beside->id != in->reference_source || placed_itself(*at) || placed_by_driver(doc, at->id)) {
      return source != nullptr;
    }
    if (g_breaking_now.count(in->id) && !g_stays.count(in->id)) {
      /* (That group is put where it shows as well.) */
      return false;
    }
    at = in;
  }
  return false;
}

/* The references a copied group's deforms, or a copied bone layer's bones, name in place of their originals: those in it, then those in the groups around
 * it, but not where the original is there too. */
static std::map<uint64_t, uint64_t> copied_links(const Document &doc, const Layer &ref)
{
  std::map<uint64_t, uint64_t> own;
  for (const Layer *around = layer_find(doc, ref.id); around;
       around = layer_parent(const_cast<Document &>(doc), around->id))
  {
    const auto link = [&](auto &&self, const Layer &layer) -> void {
      const auto of = g_copies_of.find(layer.id);
      if (of != g_copies_of.end() && layer_find(doc, of->second) && !layer_inside(doc, of->second, around->id)) {
        own.emplace(of->second, layer.id);
      }
      for (const Layer &child : layer.children) {
        self(self, child);
      }
    };
    link(link, *around);
  }
  return own;
}

/* Gives a copied bone layer its original's bones, with their keys, actions, fixes and drivers: the layers they name are the
 * references in it of those. Whether it did (not where it has bones already). */
static bool rig_taken(Document &doc, Layer &ref)
{
  const Layer *source = layer_find(doc, ref.reference_source);
  if (!source || !source->is_bone_layer() || !ref.is_bone_layer() || !ref.bones.empty() || source->bones.empty()) {
    return false;
  }
  std::map<uint64_t, uint64_t> own = copied_links(doc, ref);
  own[source->id] = ref.id;
  Layer rig;
  rig.type = LayerType::Bone;
  rig.bones = source->bones;
  layer_links_map(rig, [&](uint64_t id) {
    const auto it = own.find(id);
    return it != own.end() ? it->second : id;
  });
  ref.bones = std::move(rig.bones);
  ref.next_bone_id = source->next_bone_id;
  ref.active_bone = source->active_bone;
  ref.bone_collections = source->bone_collections;
  ref.active_collection = source->active_collection;
  ref.all_bones_visible = source->all_bones_visible;
  ref.all_bones_solo = source->all_bones_solo;
  ref.sub_bone_group = source->sub_bone_group;
  ref.color_set = source->color_set;
  ref.custom_colors = source->custom_colors;
  ref.actions = source->actions;
  ref.bone_fixes = source->bone_fixes;
  ref.action_plays = source->action_plays;
  ref.pose_frame = source->pose_frame;
  g_rigs[ref.id] = source->id;
  if (layer_find(doc, ref.id) != &ref) {
    return true;
  }
  const size_t drivers = doc.drivers.size();
  for (size_t i = 0; i < drivers; i++) {
    if (doc.drivers[i].target.layer != source->id || doc.drivers[i].target.path.rfind("bones[", 0) != 0) {
      continue;
    }
    Driver driver = doc.drivers[i];
    const auto copied = [&](DriverRef &at) {
      if (const auto it = own.find(at.layer); it != own.end()) {
        at.layer = it->second;
      }
      /* Worked out again on the copy. */
      at.bone = at.item = at.part = 0;
    };
    copied(driver.target);
    for (DriverVar &var : driver.vars) {
      copied(var.source);
    }
    driver.error.clear();
    doc.drivers.push_back(std::move(driver));
  }
  return true;
}

/* Takes the drawings out of a copy only looked at for where its layers are: a rig's points are most of what working a
 * frame out costs. Not those a driver reads or in `but`, nor those bones go by (kept in a shape, looking with one, following a
 * point of one), with what these show and all that bends any. */
static void drawings_let_go(Document &doc, const std::set<uint64_t> &but = {})
{
  std::set<uint64_t> kept = but;
  for (const Driver &driver : doc.drivers) {
    kept.insert(driver.target.layer);
    for (const DriverVar &var : driver.vars) {
      kept.insert(var.source.layer);
    }
  }
  const std::vector<const Layer *> layers = document_layers_flat(doc);
  bool bones_go_by = false;
  for (const Layer *layer : layers) {
    for (const Bone &bone : layer->bones) {
      for (const BoneConstraint &c : bone.constraints) {
        if (c.type == BoneConstraintType::LimitShape || c.type == BoneConstraintType::LookAt ||
            c.type == BoneConstraintType::FollowPoint)
        {
          kept.insert({c.shape_layer, c.fit_layer, c.follow_layer});
          bones_go_by = true;
        }
      }
    }
  }
  for (const Layer *layer : layers) {
    for (const Modifier &m : layer->modifiers) {
      if (bones_go_by) {
        kept.insert(m.deform_layer);
      }
    }
  }
  for (size_t before = 0; bones_go_by && before != kept.size();) {
    before = kept.size();
    for (const Layer *layer : layers) {
      if (layer->is_reference() && kept.count(layer->id)) {
        kept.insert(layer->reference_source);
      }
    }
  }
  for (const Layer *layer : layers) {
    Layer &l = *layer_find(doc, layer->id);
    if (l.type == LayerType::Vector && !l.is_gradient() && !l.frame_by_frame && !kept.count(l.id)) {
      l.drawing = VectorDrawing();
      l.reference.built = false;
    }
  }
}

/* What makes a reference in a copy of the document broken, following the bone of `by` and carried whole (or in the group
 * `by`, which carries it); and swapped with the layer's, so it can be a reference again. */
static Layer carried_form(const Document &doc, const Layer &ref, const Layer *by)
{
  Layer form;
  form.modifiers = ref.modifiers;
  if (!by || layer_inside(doc, ref.id, by->id)) {
    bone_taken(form, ref);
    return form;
  }
  bone_taken(form, *by);
  form.parent_bone_attach = by->points_follow_bone() ? by->attach_as_whole() : by->parent_bone_attach;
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

static std::atomic<int64_t> g_frames_looked{0};

int64_t reference_frames_looked()
{
  return g_frames_looked;
}

/* Works `frame` out in a copy of the document. */
static void frame_look(Document &doc, int frame)
{
  g_frames_looked++;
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
 * it stands still. `r_driven_apart`: set where a number its original's driver works out, which no key can change, would have to
 * be another. */
static std::vector<FramePlace> places_kept(Document &was, Document *now, const Layer &ref, const Layer *by, int keyed, int last,
                                           bool *r_driven_apart)
{
  /* (The copied group it is in, which goes where it shows when it is broken with it.) */
  const Layer *around = by ? nullptr : layer_parent(was, ref.id);
  const uint64_t with = around && around->is_reference() && g_breaking_now.count(around->id) && !g_stays.count(around->id) ?
                            around->id :
                            0;
  /* What its drivers, its original's among them, will move of it once it is broken. */
  std::vector<std::pair<std::string, int>> theirs;
  for (const Driver &d : was.drivers) {
    if ((d.target.layer == ref.id && d.error.empty()) ||
        (d.target.layer == ref.reference_source && d.error.empty() && !ref.reference.own_channels.count(d.target.path) &&
         !driver_of(was, ref.id, d.target.path.c_str(), std::max(d.target.component, 0))))
    {
      theirs.push_back({d.target.path, std::max(d.target.component, 0)});
    }
  }
  std::vector<FramePlace> places;
  float turned = 0.0f;
  int still = 0;
  Layer form = carried_form(was, ref, by);
  const bool in_group = by && layer_inside(was, ref.id, by->id);
  std::optional<std::pair<Transform2D, Transform2D>> before;
  for (int frame = FRAME_POSE; frame <= last && still < PLACES_STILL; frame++) {
    if (frame == FRAME_POSE && !document_posed(was) && !(now && document_posed(*now))) {
      continue;
    }
    Transform2D world, group_goes;
    FramePlace driven_now{frame, {}, {}, {1.0f, 1.0f}, 0.0f};
    {
      const LayerIndexScope index(was);
      frame_look(was, frame);
      const Layer &there = *layer_find(was, ref.id);
      driven_now = {frame, there.position, there.shear, there.scale, there.rotation};
      world = layer_world_transform(was, ref.id) * reference_match_transform(was, there);
      if (by) {
        /* A bone moving the drawing's points moves them all as it would the layer (but along its curve, near enough). */
        Layer &binder = *layer_find(was, by->id);
        const bool points = binder.parent_bone_points;
        const BoneAttach attach = binder.parent_bone_attach;
        const Transform2D unmoved = layer_world_transform(was, there.reference_source);
        if (binder.points_follow_bone()) {
          binder.parent_bone_attach = binder.attach_as_whole();
        }
        binder.parent_bone_points = false;
        world = world * (unmoved.inverted() * layer_world_transform(was, there.reference_source));
        binder.parent_bone_points = points;
        binder.parent_bone_attach = attach;
      }
      if (with != 0) {
        const Transform2D in = layer_world_transform(was, with);
        group_goes = in * reference_match_transform(was, *layer_find(was, with)) * in.inverted();
      }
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
    Layer *group = in_group ? layer_find(broken, by->id) : nullptr;
    const BoneAttach whole = group && group->points_follow_bone() ? group->attach_as_whole() :
                             group                                ? group->parent_bone_attach :
                                                                    BoneAttach::Body;
    const bool points = group && std::exchange(group->parent_bone_points, false);
    const BoneAttach attach = group ? std::exchange(group->parent_bone_attach, whole) : BoneAttach::Body;
    const Transform2D carried = group_goes * layer_world_transform_with(broken, ref.id, Transform2D(), frame == 0);
    if (group) {
      group->parent_bone_points = points;
      group->parent_bone_attach = attach;
    }
    const FramePlace like = {frame, shown.position, shown.shear, shown.scale, shown.rotation};
    /* (In a group flat then it can be anywhere: where it was.) */
    FramePlace place = flat(carried)      ? (places.empty() ? like : places.back()) :
                       /* (Its own values stay: made as small as it showed, they would be gone.) */
                       to_a_point(world) ? like :
                                           place_of(carried.inverted() * world, like, frame);
    place.frame = frame;
    /* A whole turn more or less is the same place: the way it went on from the frame before. */
    const float turn = place.rotation - shown.rotation;
    turned = turn + 360.0f * std::round((turned - turn) / 360.0f);
    place.rotation = shown.rotation + turned;
    for (const auto &[path, component] : theirs) {
      const auto far = [&](float2 a, float2 b, float off) { return std::fabs(component == 1 ? a.y - b.y : a.x - b.x) > off; };
      *r_driven_apart = *r_driven_apart || (path == "position" && far(place.position, driven_now.position, PLACE_OFF)) ||
                        (path == "scale" && far(place.scale, driven_now.scale, PLACE_OFF)) ||
                        (path == "shear" && far(place.shear, driven_now.shear, PLACE_TURN_OFF)) ||
                        (path == "rotation" && std::fabs(std::remainder(place.rotation - driven_now.rotation, 360.0f)) > PLACE_TURN_OFF);
    }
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
  /* (Its last key is where it comes to rest, not the last frame looked at.) */
  size_t end = places.size() - 1;
  while (end > 0 && places[end - 1].frame > 0 && apart(places[end - 1].*of, places.back().*of) <= off / 20) {
    end--;
  }
  std::set<int> keyed = {0, places[end].frame};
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

/* The bone fixes of a copy only looked at keep their names: left, one is named anew, its keys too. */
static void fixes_keep_names(Document &doc)
{
  for (const Layer *layer : document_layers_flat(doc)) {
    for (BoneFix &fix : layer_find(doc, layer->id)->bone_fixes) {
      fix.auto_name = false;
    }
  }
}

/* The channels that place a layer, and what they are at, taken from it as it is in a copy of the document. */
static void place_channels_take(Layer &to, const Layer &from)
{
  to.position_keys = from.position_keys;
  to.rotation_keys = from.rotation_keys;
  to.shear_keys = from.shear_keys;
  to.scale_keys = from.scale_keys;
  to.position = from.position;
  to.rotation = from.rotation;
  to.shear = from.shear;
  to.scale = from.scale;
}

/* The main timeline (no action) or an action. */
struct Timeline {
  uint64_t owner = 0;
  std::string action;
  bool adds = false;
  /* The copy of that bone layer whose own action this is once broken (0: none). */
  uint64_t copy = 0;

  /* Whose action it is in the document broken. */
  uint64_t owner_now() const { return copy ? copy : owner; }
};

/* Those what moves `layers` is keyed on: the actions played into others first, the main timeline, which any may be played
 * into, last. */
static std::vector<Timeline> timelines_of(Document &doc, const std::set<uint64_t> &layers)
{
  std::set<uint64_t> found;
  std::vector<Timeline> timelines;
  for (const uint64_t id : layers) {
    for (const Layer *owner : action_owners(doc, id)) {
      if (found.insert(owner->id).second) {
        for (const std::string &action : owner->actions) {
          timelines.push_back({owner->id, action, action_adds(*owner, action)});
        }
      }
    }
  }
  std::stable_partition(timelines.begin(), timelines.end(), [](const Timeline &t) { return t.adds; });
  timelines.push_back({});
  return timelines;
}

/* Whether a layer can have keys on a timeline: on the main one, or in an action of a bone layer it is in. */
static bool timeline_takes(const Document &doc, const Timeline &timeline, uint64_t id)
{
  return timeline.action.empty() || layer_inside(doc, id, timeline.owner_now());
}

/* The last key of a timeline open in the document, and whether there is any off frame 0, or a pose on it. */
static std::pair<int, bool> timeline_keyed(const Document &doc, const Timeline &timeline)
{
  int last = 0;
  bool any = false;
  for (const Layer *layer : document_layers_flat(doc)) {
    /* (The layers outside an action's bone layer hold still in it.) */
    if (timeline.owner == 0 || layer_inside(doc, layer->id, timeline.owner)) {
      for (const int frame : layer_key_frames(*layer)) {
        last = std::max(last, frame);
        any = any || frame != 0;
      }
      any = any || layer_posed(*layer);
    }
  }
  return {last, any};
}

/* Puts what has no keys of layer `id` at `at`. Whether anything was. (Not what goes by another layer's keys.) */
static bool rest_put(const Document &doc, Layer &layer, const FramePlace &at)
{
  bool changed = false;
  const auto put = [&](const char *name, int numbers, auto &ch, auto &value, const auto &to) {
    if (!ch.animated() && ch.actions.empty() && !linked_whole(doc, layer.id, name, numbers)) {
      ch.last = value = to;
      changed = true;
    }
  };
  put("position", 2, layer.position_keys, layer.position, at.position);
  put("rotation", 1, layer.rotation_keys, layer.rotation, at.rotation);
  put("shear", 2, layer.shear_keys, layer.shear, at.shear);
  put("scale", 2, layer.scale_keys, layer.scale, at.scale);
  return changed;
}

/* Keys a layer to be at `places` on the timeline being edited, where it isn't. Whether it was. */
static bool places_keyed(const Document &doc, Layer &layer, const std::vector<FramePlace> &places)
{
  const auto free = [&](const char *name, int numbers) { return !linked_whole(doc, layer.id, name, numbers); };
  bool keyed = free("position", 2) && place_key(places, &FramePlace::position, layer.position_keys, layer.position, PLACE_OFF);
  keyed |= free("rotation", 1) && place_key(places, &FramePlace::rotation, layer.rotation_keys, layer.rotation, PLACE_TURN_OFF);
  keyed |= free("shear", 2) && place_key(places, &FramePlace::shear, layer.shear_keys, layer.shear, PLACE_TURN_OFF);
  keyed |= free("scale", 2) && place_key(places, &FramePlace::scale, layer.scale_keys, layer.scale, PLACE_OFF);
  return keyed;
}

/* Keys layer `id` of `now` to be, on every frame of every timeline, where `places` says: called with the copies of the document,
 * `was` as it showed, on that timeline, whether `now` was changed yet, the timeline's last key and the last frame to look at.
 * `setup`: what has no keys is put there as it is first, by its places on frame 0. False where it is there already. */
template<typename F>
static bool placed_on_timelines(const Document &doc, Document &was, Document &now, uint64_t id, bool setup, F &&places)
{
  bool changed = false;
  if (setup && document_set_action(was, 0, "") && document_set_action(now, 0, "")) {
    /* With no keys: those below are for what moves. */
    const std::vector<FramePlace> at_rest = places(Timeline(), false, 0, 0);
    changed = !at_rest.empty() && rest_put(doc, *layer_find(now, id), at_rest.back());
  }
  for (const Timeline &timeline : timelines_of(was, {id})) {
    if (!document_set_action(was, timeline.owner, timeline.action) ||
        !document_set_action(now, timeline.owner, timeline.action))
    {
      continue;
    }
    const auto [keyed_to, any] = timeline_keyed(was, timeline);
    if (!any && !timeline.action.empty()) {
      continue;
    }
    /* (The main timeline, with what plays into it, is looked at to its end.) */
    const int last = std::max({document_play_last(doc), doc.frame_end, keyed_to});
    const std::vector<FramePlace> found = places(timeline, changed, timeline.action.empty() ? last : keyed_to, last);
    if (found.empty()) {
      continue;
    }
    if (places_keyed(doc, *layer_find(now, id), found)) {
      animation_evaluate(now, now.frame_current);
      changed = true;
    }
  }
  return changed;
}

/* Gives a reference being broken the bone its original follows (`by`'s; none where that is the group both are in), still
 * showing where it did on every frame of every timeline. Moved aside from its original it turned with it, about the bone
 * as far aside, and turned over or stretched it turned the way its original does; following that bone itself, it turns
 * about the bone where the bone is, and the way it is turned over. So it is keyed to be where that shows the same, on the
 * timelines and in the channels where it isn't. */
static void bone_taken_in_place(const Document &doc, Layer &ref, const Layer *by)
{
  const bool takes = by && !layer_inside(doc, ref.id, by->id);
  if (by && !reference_aside(doc, ref.id) && !placed_by_driver(doc, ref.id)) {
    if (takes) {
      bone_taken(ref, *by);
    }
    return;
  }
  /* The document with it a reference still, and with it broken. */
  Document was = doc;
  drawings_let_go(was);
  fixes_keep_names(was);
  place_channels_take(*layer_find(was, ref.id), ref);
  const EditedAction edited = edited_action_save(was);
  Document now = was;
  Layer form = carried_form(was, ref, by);
  carried_swap(*layer_find(now, ref.id), form);
  if (takes) {
    bone_taken(ref, *by);
  }
  bool driven_apart = false, unused = false;
  const bool changed = placed_on_timelines(
      doc, was, now, ref.id, !by, [&](const Timeline &timeline, bool begun, int keyed, int last) {
        /* (Its setup: with nothing moved yet.) */
        const bool on_main = timeline.action.empty() && last > 0;
        return places_kept(was, begun ? &now : nullptr, ref, by, keyed, last, on_main ? &driven_apart : &unused);
      });
  if (driven_apart) {
    (by ? g_driven_apart : g_driven_away).push_back(ref.id);
  }
  if (changed) {
    now.frame_current = doc.frame_current;
    animation_evaluate(now, now.frame_current);
    edited_action_restore(now, edited);
    place_channels_take(ref, *layer_find(now, ref.id));
  }
}

static PlayedOffsets offsets_played(const Document &doc, const Layer &ref)
{
  PlayedOffsets played;
  const Layer *source = layer_find(doc, ref.reference_source);
  const Layer *timing = source && source->frame_by_frame && source->has_drawing() ? frames_owner(doc, source->id) : nullptr;
  timing = timing || !source || !source->frame_by_frame ? timing : source;
  const auto moves = [](const auto &e) { return e.second.offset_keys.animated() || !e.second.offset_keys.actions.empty(); };
  if (!timing || (std::none_of(ref.reference.points.begin(), ref.reference.points.end(), moves) &&
                  std::none_of(ref.reference.handles.begin(), ref.reference.handles.end(), moves)))
  {
    return played;
  }
  /* The actions that could: with drawings of the timing's, and a Frame of their own. */
  std::vector<uint64_t> rigs;
  for (const Layer *owner : action_owners(const_cast<Document &>(doc), timing->id)) {
    rigs.push_back(owner->id);
    for (const ActionPlay &a : owner->action_plays) {
      const auto there = timing->frame_keys.actions.find(a.name);
      const std::vector<Key<float>> *keys = timeline_open(doc, *timing) == a.name      ? &timing->frame_keys.keys :
                                            there != timing->frame_keys.actions.end() ? &there->second :
                                                                                        nullptr;
      if (!a.mute && (a.frame > 0.0f || a.frame_keys.animated()) && keys && !keys->empty()) {
        played.starts[a.name] = keys->front().frame;
      }
    }
  }
  if (played.starts.empty()) {
    return played;
  }
  Document was = doc;
  drawings_let_go(was);
  document_set_action(was, 0, "");
  int last = std::max(document_play_last(doc), doc.frame_end);
  for (const Layer *layer : document_layers_flat(was)) {
    for (const int frame : layer_key_frames(*layer)) {
      last = std::max(last, frame);
    }
  }
  /* (By how many frames each is so.) */
  std::map<std::string, std::map<int, std::vector<std::pair<PlayedOffsets::Moved, int>>>> found;
  for (int frame = 0; frame <= last; frame++) {
    const LayerIndexScope index(was);
    frame_look(was, frame);
    const Layer &by = *layer_find(was, timing->id);
    /* The main timeline picks it, or an action does: the last that has one to pick by then. */
    std::pair<std::string, int> on = {"", frame};
    PlayedOffsets::Moved moved;
    const auto pick = [&](const std::vector<Key<float>> &keys, float at, float picked) {
      const Key<float> *held = nullptr, *next = nullptr;
      for (const Key<float> &k : keys) {
        held = float(k.frame) <= at + 1e-4f ? &k : held;
        next = !next && float(k.frame) > at + 1e-4f ? &k : next;
      }
      if (held && held->value != picked) {
        return false;
      }
      moved.from = held ? held->frame : 0;
      moved.until = next ? next->frame : INT32_MAX;
      return held != nullptr;
    };
    if (!by.frame_action_set) {
      pick(by.frame_keys.keys, float(frame), by.frame_value);
    }
    for (const uint64_t rig : by.frame_action_set ? rigs : std::vector<uint64_t>()) {
      for (const auto &[name, at] : action_own_frames_playing(*layer_find(was, rig))) {
        const auto keys = by.frame_keys.actions.find(name);
        if (keys != by.frame_keys.actions.end() && pick(keys->second, at, by.frame_action)) {
          on = {name, int(std::floor(at + 1e-4f))};
        }
      }
    }
    const VectorDrawing *shown = frame_artwork(*source, frame_drawing_now(by));
    if ((by.frame_action_set && on.first.empty()) || !shown) {
      continue;
    }
    const ReferenceSettings &rs = layer_find(was, ref.id)->reference;
    for (const auto &[point, o] : rs.points) {
      if (drawing_point_index(*shown, point) >= 0) {
        moved.points[point] = o.offset;
      }
    }
    for (const auto &[key, o] : rs.handles) {
      if (drawing_point_index(*shown, key.point) >= 0) {
        moved.handles[key] = o.offset;
      }
    }
    auto &places = found[on.first][on.second];
    const auto it = std::find_if(places.begin(), places.end(), [&](const auto &p) { return p.first == moved; });
    if (it != places.end()) {
      it->second++;
    }
    else {
      places.push_back({std::move(moved), 1});
    }
  }
  for (auto &[action, frames] : found) {
    for (auto &[frame, places] : frames) {
      /* The place they are at the longest. */
      const auto most = std::max_element(places.begin(), places.end(),
                                         [](const auto &a, const auto &b) { return a.second < b.second; });
      played.apart = played.apart || places.size() > 1;
      played.on[action][frame] = std::move(most->first);
    }
  }
  return played;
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

/* A bone layer in a group that bends its drawings (Deform: Curve) isn't moved by the group's bone. */
static bool not_moved_by(const Layer &ref, const Layer &by)
{
  return ref.is_bone_layer() && by.id != ref.reference_source && by.points_follow_bone();
}

/* Whether a reference shows its original moved by the bone of `by`: not where that carries whole a group its original is in
 * and it isn't, nor in a copy of that group. Its own place stands for the one the original has in the group
 * (reference_match_transform). */
static bool shows_carried(const Document &doc, const Layer &ref, const Layer &by)
{
  if (by.id == ref.reference_source || by.points_follow_bone()) {
    return true;
  }
  bool top = true;
  for (const Layer *at = &ref; at; at = layer_parent(const_cast<Document &>(doc), at->id)) {
    top = top && at->is_reference();
    /* (In what the outermost of the copies around it is one of; or in a copy of the group, put in another group there.) */
    if (at->is_reference() && (top ? layer_inside(doc, by.id, at->reference_source) : at->reference_source == by.id)) {
      return true;
    }
  }
  return false;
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
  if (by.parent_bone == 0 || !same_bones(rig, own_rig) || layer_binding_group(doc, ref.id) ||
      not_moved_by(ref, by) || !shows_carried(doc, ref, by))
  {
    return nullptr;
  }
  return &by;
}

/* The layer whose Parent Bone moves what a reference shows and goes on moving it broken: bone_shown_by's, or the group it
 * is in with its original where that bends its drawings (Deform: Curve). A reference in one turns as its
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
 * curve or by weights on several bones, it bends from where it is then, not as its original does. (One a driver moves
 * otherwise is found out as it is broken: g_driven_apart.) */
static bool reference_bends_apart(const Document &doc, const Layer &ref)
{
  const Layer *source = layer_find(doc, ref.reference_source);
  if (!source || !ref.reference.match_original || !source->has_drawing() || !layer_bones_bend(doc, *source) ||
      !same_bones(layer_armature(doc, source->id), layer_armature(doc, ref.id)) || !reference_aside(doc, ref.id))
  {
    return false;
  }
  const Layer &by = layer_bone_binder(doc, *source);
  return by.parent_bone != 0 ? layer_bends_along_curve(doc, by) : layer_weighted(*source);
}

void reference_group_as_made(Document &doc, const Layer &source, Layer &ref)
{
  std::map<uint64_t, uint64_t> copies;
  const auto pairs = [&](auto &&self, const Layer &of, const Layer &copy) -> void {
    copies[of.id] = copy.id;
    for (size_t i = 0; i < of.children.size() && i < copy.children.size(); i++) {
      self(self, of.children[i], copy.children[i]);
    }
  };
  pairs(pairs, source, ref);
  const auto copy_of = [&](uint64_t id) {
    const auto it = copies.find(id);
    return it != copies.end() ? it->second : id;
  };
  const auto take = [&](auto &&self, const Layer &of, Layer &copy) -> void {
    for (size_t i = 0; i < of.children.size() && i < copy.children.size(); i++) {
      const Layer &child = of.children[i];
      Layer &mine = copy.children[i];
      mine.render_visible = child.render_visible;
      /* (Without what an action picks on the frame shown, which is worked out for the copy as for any layer.) */
      Layer order;
      order.draw_order_keys = child.draw_order_keys;
      order.draw_order = child.draw_order - child.draw_order_keys.from_action_bones;
      order.draw_order_keys.from_action_bones = 0.0f;
      order.draw_order_keys.action_bone_live = false;
      order.draw_order_keys.action_played = {};
      layer_links_map(order, copy_of);
      order.draw_order_keys.last = order.draw_order;
      mine.draw_order_keys = std::move(order.draw_order_keys);
      mine.draw_order = order.draw_order;
      self(self, child, mine);
    }
  };
  take(take, source, ref);
  /* What drives an eye or Show in Renders in it drives the copy's too, reading the copies where it read what is in the group. */
  const size_t n = doc.drivers.size();
  for (size_t i = 0; i < n; i++) {
    const std::string &path = doc.drivers[i].target.path;
    const uint64_t of = doc.drivers[i].target.layer;
    if ((path != "visible" && path != "props.render_visible") || of == source.id || !copies.count(of)) {
      continue;
    }
    Driver d = doc.drivers[i];
    d.target = {copy_of(of), d.target.path, d.target.component};
    for (DriverVar &v : d.vars) {
      v.source = {copy_of(v.source.layer), v.source.path, v.source.component};
    }
    d.error.clear();
    doc.drivers.push_back(std::move(d));
  }
}

/* Who takes the bone as a reference is broken: it does if it can (Own), or not, the group it is in taking it (Group). */
enum class BoneTaken { Own, Group };

/* A reference of a switch shows its original's picks, which name the original's drawings: its own are found as references
 * of them. Before one of those stops being one, the picks become the switch's own, naming its own drawings. */
void reference_switch_take_picks(Document &doc, Layer &sw)
{
  const Layer *source = layer_find(doc, sw.reference_source);
  if (!sw.is_switch() || !source || !source->is_switch() || sw.switch_link) {
    return;
  }
  if (!sw.switch_keys.animated() && sw.switch_keys.actions.empty() && !switch_child(sw, sw.switch_value)) {
    if (!switch_own_picks(doc, *source, &sw.switch_keys, &sw.switch_value)) {
      sw.switch_keys = source->switch_keys;
      sw.switch_value = source->switch_value;
    }
    /* (Unlinked by hand, it isn't linked again by its name either.) */
    sw.switch_link_off = sw.switch_link_off || source->switch_link_off;
  }
  std::map<uint64_t, uint64_t> own;
  const auto gather = [&](auto &&self, const Layer &layer) -> void {
    for (const Layer &child : layer.children) {
      if (child.is_reference()) {
        own.emplace(child.reference_source, child.id);
      }
      self(self, child);
    }
  };
  gather(gather, sw);
  switch_remap(sw, own);
}

/* Whether a reference shows in another place than its original does. */
static bool placed_apart(const Document &doc, const Layer &ref, const Layer &source)
{
  return !transforms_near(layer_world_transform(doc, ref.id), layer_world_transform(doc, source.id));
}

/* The same on any frame, of any timeline. */
static bool placed_apart_ever(const Document &doc, const Layer &ref, const Layer &source)
{
  if (placed_apart(doc, ref, source)) {
    return true;
  }
  if (!reference_aside(doc, ref.id)) {
    return false;
  }
  Document look = doc;
  drawings_let_go(look);
  std::vector<std::pair<uint64_t, std::string>> timelines = {{0, ""}};
  for (const Layer *owner : action_owners(look, ref.id)) {
    for (const std::string &action : owner->actions) {
      timelines.push_back({owner->id, action});
    }
  }
  for (const auto &[owner, action] : timelines) {
    if (!document_set_action(look, owner, action)) {
      continue;
    }
    int last = action.empty() ? std::max(document_play_last(look), look.frame_end) : 0;
    for (const Layer *layer : document_layers_flat(look)) {
      for (const int frame : layer_key_frames(*layer)) {
        last = std::max(last, frame);
      }
    }
    for (int frame = 0; frame <= last; frame++) {
      const LayerIndexScope index(look);
      frame_look(look, frame);
      if (placed_apart(look, *layer_find(look, ref.id), *layer_find(look, source.id))) {
        return true;
      }
    }
  }
  return false;
}

/* The shape that bends a reference, as its deform names it once it is broken: the copy of it that is with the reference
 * (`own`: copied_links), else the same one. False where it can't be: left with the original, somewhere else, or deleted
 * with it. */
struct ShapeKept {
  const Document &doc;
  const Layer &ref;
  const Layer &source;
  std::map<uint64_t, uint64_t> own;
  std::optional<bool> apart;
  bool left = false, gone = false, bent = false;

  ShapeKept(const Document &doc, const Layer &ref, const Layer &source)
      : doc(doc), ref(ref), source(source), own(copied_links(doc, ref))
  {
  }

  bool keep(Modifier &m)
  {
    if (const auto copy = own.find(m.deform_layer); copy != own.end()) {
      m.deform_layer = copy->second;
      return true;
    }
    if (g_going.count(m.deform_layer)) {
      gone = gone || m.show;
      return false;
    }
    if (!apart) {
      apart = placed_apart_ever(doc, ref, source);
    }
    if (*apart) {
      left = left || m.show;
      return false;
    }
    /* (Read as it is drawn by what is in its group; from outside, as the group's other shapes bend it.) */
    const Layer *shape = layer_find(doc, m.deform_layer);
    bent = bent || (m.show && shape && layer_has_group_deforms(doc, *shape, false));
    return true;
  }

  void say() const
  {
    if (left || gone) {
      otherwise_say(ref, "\"" + ref.name + "\" isn't bent as its original was now: the shape that bends it " +
                             (gone ? "goes with the original" : "stays where the original is"));
    }
    else if (bent) {
      otherwise_say(ref, "\"" + ref.name + "\" may bend otherwise than its original now, bent by several shapes that "
                         "bend each other: check the other frames");
    }
  }
};

/* The deforms of the groups around a reference's original (its own, for a group) that bend what it shows and won't once it
 * is broken: those of no group it is in, nor of one copied around it and broken with it, which has them itself. Moved aside,
 * it can't be bent by a shape left with the original. */
static std::vector<Modifier> group_deforms_shown(const Document &doc, const Layer &ref, const Layer &source, ShapeKept &shapes)
{
  Document &d = const_cast<Document &>(doc);
  std::vector<Modifier> taken;
  if (!ref.is_group() && (!ref.has_drawing() || !ref.reference.match_original || ref.ignore_group_deforms ||
                          source.ignore_group_deforms))
  {
    return taken;
  }
  std::set<uint64_t> copied;
  for (const Layer *around = layer_parent(d, ref.id); around; around = layer_parent(d, around->id)) {
    if (const auto of = g_copies_of.find(around->id); of != g_copies_of.end() && g_breaking_now.count(around->id)) {
      copied.insert(of->second);
    }
  }
  for (const Layer *group = ref.is_group() ? &source : layer_parent(d, source.id);
       group && !copied.count(group->id) && !layer_inside(doc, ref.id, group->id); group = layer_parent(d, group->id))
  {
    for (const Modifier &m : group->modifiers) {
      Modifier mine = m;
      if (modifier_bends(m.type) && m.deform_layer != 0 && m.deform_layer != source.id && shapes.keep(mine)) {
        taken.push_back(std::move(mine));
      }
    }
  }
  return taken;
}

/* What is in a copied group and wasn't bent by the original's (a drawing made in the copy, one with Match Original off, a
 * reference of something else) isn't by the deforms the group takes as it is broken. */
static void group_deforms_not_for(const Document &doc, Layer &in, const Layer &source)
{
  for (Layer &layer : in.children) {
    const auto of = g_copies_of.find(layer.id);
    const bool bent = of != g_copies_of.end() && !g_unmatched.count(layer.id) && layer_inside(doc, of->second, source.id);
    if (!bent && (layer.type == LayerType::Vector || layer.is_bone_layer()) && !layer_has_group_deforms(doc, layer, false)) {
      layer.ignore_group_deforms = true;
    }
    group_deforms_not_for(doc, layer, source);
  }
}

void reference_drivers_take(Document &doc, const Layer &now, uint64_t source, const ReferenceSettings &was)
{
  const Layer *original = layer_find(doc, source);
  if (!original || doc.drivers.empty()) {
    return;
  }
  const ReferencesBreaking breaking(doc);
  const std::map<uint64_t, uint64_t> own = copied_links(doc, now);
  /* The path on the broken one, or "" where it hasn't that of its original's. */
  const auto path_on = [&](const Layer &from, const std::string &path) -> std::string {
    if (path.rfind("modifiers[", 0) == 0) {
      const size_t at = size_t(std::atoi(path.c_str() + 10)), end = path.find(']');
      if (at >= from.modifiers.size() || end == std::string::npos) {
        return "";
      }
      const Modifier &m = from.modifiers[at];
      const auto mine = std::find_if(now.modifiers.begin(), now.modifiers.end(),
                                     [&](const Modifier &o) { return o.type == m.type && o.name == m.name; });
      return mine == now.modifiers.end() ? "" :
                                           "modifiers[" + std::to_string(mine - now.modifiers.begin()) + path.substr(end);
    }
    if (from.id != source) {
      return "";
    }
    const bool channel = path == "position" || path == "rotation" || path == "scale" || path == "shear" || path == "opacity";
    return (channel && !was.own_channels.count(path)) || path.rfind("shapes[", 0) == 0 ? path : "";
  };
  std::set<uint64_t> from = {source};
  for (const Layer *group = layer_parent(doc, source); group && !layer_inside(doc, now.id, group->id);
       group = layer_parent(doc, group->id))
  {
    from.insert(group->id);
  }
  std::vector<Driver> taken;
  for (const Driver &driver : doc.drivers) {
    if (!from.count(driver.target.layer)) {
      continue;
    }
    Driver d = driver;
    d.target = {now.id, path_on(*layer_find(doc, driver.target.layer), driver.target.path), driver.target.component};
    if (d.target.path.empty() || driver_find(doc, d.target)) {
      continue;
    }
    for (DriverVar &v : d.vars) {
      const auto copy = own.find(v.source.layer);
      /* (What it had of its own never drove it.) */
      if (copy != own.end() && !(v.source.layer == source && was.own_channels.count(v.source.path) && !g_going.count(source))) {
        v.source = {copy->second, v.source.path, v.source.component};
      }
    }
    d.error.clear();
    taken.push_back(std::move(d));
  }
  doc.drivers.insert(doc.drivers.end(), taken.begin(), taken.end());
}

static void reference_break_one(Document &doc, Layer &ref, BoneTaken bone)
{
  const ReferencesBreaking breaking(doc);
  if (const Layer *around = layer_parent(doc, ref.id); around && around->is_reference()) {
    reference_switch_take_picks(doc, *layer_find(doc, around->id));
  }
  if (ref.is_switch()) {
    reference_switch_take_picks(doc, ref);
  }
  const Layer *source = layer_find(doc, ref.reference_source);
  const bool elsewhere = layer_find(doc, ref.id) == &ref && !g_stays.count(ref.id) && elsewhere_in_copy(doc, ref);
  if (source) {
    /* The layer channels it followed: their keys come too, in every timeline. */
    const auto follow = [&](const char *name, auto channel, auto value) {
      const int numbers = std::is_same_v<std::decay_t<decltype(ref.*value)>, float2> ? 2 : 1;
      if (ref.reference.own_channels.count(name) || (ref.*channel).animated() || linked_whole(doc, ref.id, name, numbers)) {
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
  ShapeKept shapes(doc, ref, source ? *source : ref);
  const PlayedOffsets played = offsets_played(doc, ref);
  if (source && !ref.is_group() && !source->is_group()) {
    const OffsetPlay play = offset_play(doc, ref);
    VectorDrawing d = reference_broken_drawing(source->drawing, ref, play);
    for (MeshPoint &p : d.points) {
      p.selected = drawing_point_index(ref.drawing, p.id) >= 0 &&
                   ref.drawing.points[drawing_point_index(ref.drawing, p.id)].selected;
    }
    ref.drawing = std::move(d);
    if (!source->frame_by_frame) {
      offsets_say(ref, *play.said);
    }
    /* (Whose keys it takes: with it on for those of one keyed point by point, each would get keys on every frame any has.) */
    ref.key_whole_drawing = source->key_whole_drawing;
    build_text(doc, ref);
    if (source->is_text() && ref.is_text()) {
      ref.text = ref.text_built = reference_broken_text(*source, ref);
    }
    if (source->frame_by_frame && source->has_drawing()) {
      /* Its drawings and their timing (a group's, as the original kept it beside it). */
      ref.frame_by_frame = true;
      ref.frame_drawings = source->frame_drawings;
      ref.frame_next_id = source->frame_next_id;
      ref.frame_step = source->frame_step;
      ref.frame_value = source->frame_value;
      ref.frame_keys = source->frame_keys;
      ref.frame_loaded = source->frame_loaded;
      ref.frame_group = source->frame_group;
      std::set<uint64_t> picked;
      for (const MeshPoint &p : ref.drawing.points) {
        if (p.selected) {
          picked.insert(p.id);
        }
      }
      ref.drawing = source->drawing;
      const ReferenceSettings &rs = ref.reference;
      const auto moves = [](const auto &e) { return e.second.offset_keys.animated() || !e.second.offset_keys.actions.empty(); };
      if (std::any_of(rs.points.begin(), rs.points.end(), moves) || std::any_of(rs.handles.begin(), rs.handles.end(), moves)) {
        /* (A group's other layers have nothing to do with how this one's points move.) */
        frame_timing_own(doc, ref);
      }
      const auto left_out = [&](const auto &e) { return offset_left_out(doc, e.second, ref, ref); };
      const auto lost = std::count_if(rs.points.begin(), rs.points.end(), left_out) +
                        std::count_if(rs.handles.begin(), rs.handles.end(), left_out);
      const DrawingOffsets by = offsets_by_drawing(doc, ref, ref, rs, played);
      Layer held;
      held.reference = rs;
      frame_drawings_change(ref, [&](int id, VectorDrawing &d) {
        offsets_held(by, id, rs, held.reference);
        d = reference_broken_drawing(d, held, play);
      });
      for (MeshPoint &p : ref.drawing.points) {
        p.selected = picked.contains(p.id);
      }
      drawings_added_say(ref.name, by);
      played_apart_say(ref, played, by);
      if (lost > 0) {
        otherwise_say(ref, "\"" + ref.name + "\": its points moved in actions stay at rest as those play, as its drawings have "
                           "no keys");
      }
    }
    if (ref.reference.match_original) {
      std::vector<Modifier> shown = reference_shown_modifiers(*source, ref, layer_armature(doc, ref.id) != nullptr);
      for (Modifier &m : shown) {
        /* (Its own Booleans name what they did.) */
        if (m.type != ModifierType::Boolean && m.deform_layer != 0 && !shapes.keep(m)) {
          m.show = false;
        }
      }
      ref.modifiers = std::move(shown);
      ref.armature_removed = source->armature_removed;
      ref.ignore_group_deforms = ref.ignore_group_deforms || source->ignore_group_deforms;
    }
  }
  if (source) {
    const std::vector<Modifier> bends = group_deforms_shown(doc, ref, *source, shapes);
    if (ref.is_group() && !bends.empty()) {
      group_deforms_not_for(doc, ref, *source);
    }
    ref.modifiers.insert(ref.is_group() ? ref.modifiers.begin() : ref.modifiers.end(), bends.begin(), bends.end());
    shapes.say();
  }
  if (const Layer *by = bone == BoneTaken::Own ? bone_moved_by(doc, ref) : nullptr; by || elsewhere) {
    bone_taken_in_place(doc, ref, by);
  }
  const uint64_t was = std::exchange(ref.reference_source, 0);
  const ReferenceSettings settings = std::exchange(ref.reference, ReferenceSettings());
  if (layer_find(doc, ref.id) == &ref) {
    reference_drivers_take(doc, ref, was, settings);
  }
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

/* Breaks a reference, of those being broken, and first what in it is put in place while it is one still. */
static void break_each(Document &doc, Layer &ref, bool with_group)
{
  const ReferencesBreaking breaking(doc);
  g_breaking_now.insert(ref.id);
  if (rig_taken(doc, ref)) {
    /* (A layer of no document yet: what is in it takes the bones while they are known to be its original's.) */
    for (Layer &child : ref.children) {
      break_tree(doc, child, false, ref.reference_source);
    }
  }
  /* (A layer in the document: a group around it broken first has the bone by now.) */
  bool group = with_group && layer_find(doc, ref.id) != &ref;
  for (const Layer *around = group ? layer_parent(doc, ref.id) : nullptr; around; around = layer_parent(doc, around->id)) {
    g_breaking_now.insert(around->id);
  }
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
  if (ref.is_reference() && ref.is_group() && layer_find(doc, ref.id) == &ref) {
    /* What was moved in it to another group there shows its original's groups' moves, and the bone one of them hangs from, by
     * this group alone: it is put there, or takes the bone, while this is a reference still, what is in it before it. (By id:
     * breaking one may work the frame out again.) */
    std::vector<std::pair<uint64_t, BoneTaken>> first;
    visit_layers(ref.children, [&](Layer &child) {
      if (!child.is_reference() || !g_breaking_now.count(child.id)) {
        return;
      }
      const Layer *by = bone_shown_by(doc, child);
      by = by && by->id != child.reference_source && by->id != ref.reference_source &&
                   layer_inside(doc, by->id, ref.reference_source) ?
               by :
               nullptr;
      for (const Layer *at = &child; by && at && at->id != ref.id; at = layer_parent(doc, at->id)) {
        by = at->reference_source != by->id ? by : nullptr;
      }
      if ((by && !by->points_follow_bone()) || elsewhere_in_copy(doc, child)) {
        first.push_back({child.id, !by && (group || group_takes_bone(doc, ref)) ? BoneTaken::Group : BoneTaken::Own});
      }
    });
    visit_layers(ref.children, [&](const Layer &child) {
      if (child.is_reference() && !g_breaking_now.count(child.id) && elsewhere_in_copy(doc, child)) {
        g_left_behind.push_back(child.id);
      }
    });
    std::reverse(first.begin(), first.end());
    for (const auto &[id, taken] : first) {
      reference_break_one(doc, *layer_find(doc, id), taken);
    }
  }
  reference_break_one(doc, ref, group ? BoneTaken::Group : BoneTaken::Own);
}

/* What shows of a drawing on a frame. */
struct DrawingShown {
  bool there = false;
  /* Which points it has, as one number. */
  uint64_t points = 0;
  /* Its points, then the ends of their handles: where they are stored, and where they show, in document space. */
  std::vector<float2> at, shown;
  /* Its own place then, and what actions add to that. */
  Transform2D local;
  FramePlace own, added;
};
/* Of several drawings, in their order. */
using FrameShows = std::vector<DrawingShown>;

static DrawingShown drawing_shown(const Document &doc, const Layer &layer, int frame)
{
  const VectorDrawing &drawing = layer_drawing(doc, layer);
  std::vector<Transform2D> skins = layer_point_skins(doc, layer);
  skins.resize(drawing.points.size());
  const Transform2D world = layer_world_transform(doc, layer.id);
  DrawingShown d;
  d.there = true;
  const auto add = [&](int point, float2 at) {
    d.points = (d.points ^ drawing.points[size_t(point)].id) * 1099511628211ull;
    d.at.push_back(at);
    d.shown.push_back(world.apply(skins[size_t(point)].apply(at)));
  };
  for (int i = 0; i < int(drawing.points.size()); i++) {
    add(i, drawing.points[size_t(i)].pos);
  }
  for (const Curve &curve : drawing.curves) {
    for (int i = 0; i < int(curve.points.size()); i++) {
      add(curve.points[size_t(i)].point, curve_handle(drawing, curve, i, true));
      add(curve.points[size_t(i)].point, curve_handle(drawing, curve, i, false));
    }
  }
  d.local = layer.local_transform();
  d.own = {frame, layer.position, layer.shear, layer.scale, layer.rotation};
  d.added = {frame, layer.position_keys.from_action_bones, layer.shear_keys.from_action_bones,
             layer.scale_keys.from_action_bones, layer.rotation_keys.from_action_bones};
  return d;
}

/* How far a drawing may show from where it did before it is said: a pixel. */
static constexpr float SHOWN_OFF = 2e-3f;

/* The furthest a point shows from where it did. */
static float shown_off(const DrawingShown &a, const DrawingShown &b)
{
  if (a.there != b.there || a.points != b.points || a.shown.size() != b.shown.size()) {
    return 1e6f;
  }
  float most = 0.0f;
  for (size_t i = 0; i < a.shown.size(); i++) {
    most = std::max(most, length(a.shown[i] - b.shown[i]));
  }
  return most;
}

/* Whether it shows as on the frame before. */
static bool shown_still(const DrawingShown &a, const DrawingShown &before)
{
  return shown_off(a, before) < PLACE_OFF / 20;
}

/* A copy of the document to look at `drawings` in: with those, what they show and what bends them, and no more. */
static Document looked_at(const Document &doc, const std::vector<uint64_t> &drawings)
{
  Document look = doc;
  std::set<uint64_t> kept(drawings.begin(), drawings.end());
  const std::vector<const Layer *> layers = document_layers_flat(doc);
  for (const Layer *layer : layers) {
    for (const Modifier &m : layer->modifiers) {
      kept.insert(m.deform_layer);
    }
  }
  for (size_t before = 0; before != kept.size();) {
    before = kept.size();
    for (const Layer *layer : layers) {
      if (layer->is_reference() && kept.count(layer->id)) {
        kept.insert(layer->reference_source);
      }
    }
  }
  drawings_let_go(look, kept);
  fixes_keep_names(look);
  return look;
}

/* Frames of a copy of the document, on the timeline open in it, worked out in runs side by side: each on a copy of that copy, with
 * springs of its own. */
class FrameRuns {
 public:
  FrameRuns(const Document &open, const std::vector<uint64_t> &drawings) : open_(open), drawings_(drawings) {}

  /* What works `frames` out, for frames_work. `r_shows`: what shows on each, kept where it is till then. */
  void add(const std::vector<int> &frames, std::vector<FrameShows> &r_shows, std::vector<std::function<void()>> &r_work)
  {
    r_shows.assign(frames.size(), {});
    /* (Copying the document costs about as much as a few frames.) */
    const size_t most = std::max(1, parallel_threads() / 2);
    const size_t count = std::clamp<size_t>(frames.size() / 6, 1, most);
    while (runs_.size() < count) {
      runs_.push_back(std::make_unique<Run>());
    }
    for (size_t k = 0; k < count && !frames.empty(); k++) {
      const std::vector<int> run(frames.begin() + std::ptrdiff_t(frames.size() * k / count),
                                 frames.begin() + std::ptrdiff_t(frames.size() * (k + 1) / count));
      r_work.push_back([this, run, to = r_shows.data() + frames.size() * k / count, &r = *runs_[k]] {
        const DynamicsApart::Use springs(r.springs);
        if (!r.doc) {
          r.doc.emplace(open_);
        }
        for (size_t i = 0; i < run.size(); i++) {
          const LayerIndexScope index(*r.doc);
          frame_look(*r.doc, run[i]);
          const Document &doc = *r.doc;
          const LayerTransformScope transforms(doc);
          const ArmaturePoseCacheScope poses;
          for (const uint64_t id : drawings_) {
            const Layer *layer = layer_find(doc, id);
            to[i].push_back(layer ? drawing_shown(doc, *layer, run[i]) : DrawingShown());
          }
        }
      });
    }
  }

 private:
  struct Run {
    std::optional<Document> doc;
    DynamicsApart springs;
  };
  const Document &open_;
  const std::vector<uint64_t> &drawings_;
  std::vector<std::unique_ptr<Run>> runs_;
};

static void frames_work(const std::vector<std::function<void()>> &work)
{
  parallel_for_each(work.size(), [&](size_t i) { work[i](); });
}

/* Whether a key of the timeline open plays keys over from there on: standing still for a while says nothing then. */
static bool timeline_loops(const Document &doc)
{
  const std::vector<const Layer *> layers = document_layers_flat(doc);
  return std::any_of(layers.begin(), layers.end(), [](const Layer *layer) { return layer_keys_loop(*layer); });
}

/* How drawings show in the document as it was, on the frames of every timeline that moves them: each frame worked out once, however
 * often what became of them is held against it. */
class Film {
 public:
  /* `going`: layers about to be deleted, whose actions go with them. `rigs`: the bone layers that copies of them get the bones
   * and actions of, by copy: what is in one is looked at in its own. */
  Film(const Document &before, const std::set<uint64_t> &of, const std::vector<uint64_t> &going = {},
       const std::map<uint64_t, uint64_t> &rigs = {})
      : drawings(of.begin(), of.end()), was(looked_at(before, drawings))
  {
    std::set<uint64_t> movers = of;
    for (const uint64_t id : of) {
      movers.insert(layer_find(was, id)->reference_source);
    }
    movers.erase(0);
    if (!of.empty()) {
      for (Timeline &t : timelines_of(was, movers)) {
        for (const auto &[copy, source] : rigs) {
          if (!t.action.empty() && t.owner == source) {
            timelines.push_back(t);
            timelines.back().copy = copy;
          }
        }
        timelines.push_back(std::move(t));
      }
      std::vector<Timeline> shown;
      std::copy_if(timelines.begin(), timelines.end(), std::back_inserter(shown), [&](const Timeline &t) {
        return std::count(going.begin(), going.end(), t.owner_now()) == 0 &&
               std::any_of(drawings.begin(), drawings.end(), [&](uint64_t id) { return looks_at(t, id); });
      });
      timelines = std::move(shown);
    }
    kept_.resize(timelines.size());
    end_ = std::max(document_play_last(before), before.frame_end);
  }
  Film(const Film &) = delete;
  Film &operator=(const Film &) = delete;

  /* Whether a drawing is looked at on a timeline: in an action of its bone layer's own, where that is a copy given its
   * original's, and not in the original's. */
  bool looks_at(const Timeline &timeline, uint64_t id) const
  {
    if (timeline.copy) {
      return layer_inside(was, id, timeline.copy);
    }
    return std::none_of(timelines.begin(), timelines.end(), [&](const Timeline &t) {
      return t.copy && t.owner == timeline.owner && layer_inside(was, id, t.copy);
    });
  }

  /* Opens a timeline to look at. False where it can't be. */
  bool open(size_t timeline)
  {
    runs_.reset();
    if (!document_set_action(was, timelines[timeline].owner, timelines[timeline].action)) {
      return false;
    }
    at_ = timeline;
    std::tie(keyed_to, any_keys) = timeline_keyed(was, timelines[timeline]);
    last = std::max(end_, keyed_to);
    loops = timeline_loops(was);
    runs_ = std::make_unique<FrameRuns>(was, drawings);
    return true;
  }

  /* Works out `frames` here, those that aren't yet, and in `now`, side by side. */
  std::vector<FrameShows> look(const std::vector<int> &frames, FrameRuns &now)
  {
    std::vector<int> missing;
    for (const int frame : frames) {
      if (!kept_[at_].count(frame)) {
        missing.push_back(frame);
      }
    }
    std::vector<FrameShows> before, shows;
    std::vector<std::function<void()>> work;
    runs_->add(missing, before, work);
    now.add(frames, shows, work);
    frames_work(work);
    for (size_t i = 0; i < missing.size(); i++) {
      for (DrawingShown &d : before[i]) {
        /* (Only where it showed is asked of it.) */
        d.at = {};
        size_ += d.shown.size();
      }
      kept_[at_][missing[i]] = std::move(before[i]);
    }
    return shows;
  }

  const FrameShows &showed(int frame) const { return kept_[at_].at(frame); }

  /* Done with the timeline open: a long one of a big rig isn't kept, but worked out again if it is asked for. */
  void close()
  {
    if (size_ > KEPT_MOST) {
      for (const auto &[frame, shows] : kept_[at_]) {
        for (const DrawingShown &d : shows) {
          size_ -= d.shown.size();
        }
      }
      kept_[at_].clear();
    }
  }

  const std::vector<uint64_t> drawings;
  Document was;
  std::vector<Timeline> timelines;
  /* Of the timeline open: its last key, whether it has any, the last frame to look at and whether any key plays over. */
  int keyed_to = 0, last = 0;
  bool any_keys = false, loops = false;

 private:
  /* Points: some 130 MB. */
  static constexpr size_t KEPT_MOST = size_t(1) << 24;
  size_t at_ = 0, size_ = 0;
  int end_ = 0;
  std::vector<std::map<int, FrameShows>> kept_;
  std::unique_ptr<FrameRuns> runs_;
};

/* How `points` have to be moved, as one piece, to show at `to`. None where they can't be so. */
static std::optional<Transform2D> moved_whole(const std::vector<float2> &points, const std::vector<float2> &to)
{
  if (points.size() != to.size() || points.size() < 3) {
    return std::nullopt;
  }
  float2 from_middle, to_middle;
  for (size_t i = 0; i < points.size(); i++) {
    from_middle = from_middle + points[i] / float(points.size());
    to_middle = to_middle + to[i] / float(points.size());
  }
  float xx = 0, xy = 0, yy = 0;
  float2 by_x, by_y;
  for (size_t i = 0; i < points.size(); i++) {
    const float2 p = points[i] - from_middle, q = to[i] - to_middle;
    xx += p.x * p.x;
    xy += p.x * p.y;
    yy += p.y * p.y;
    by_x = by_x + q * p.x;
    by_y = by_y + q * p.y;
  }
  const float det = xx * yy - xy * xy;
  /* (All on a line: how high they'd be is anyone's guess.) */
  if (det < 1e-4f * (xx + yy) * (xx + yy)) {
    return std::nullopt;
  }
  const float2 x = (by_x * yy - by_y * xy) / det, y = (by_y * xx - by_x * xy) / det;
  Transform2D t{x.x, x.y, y.x, y.y, 0.0f, 0.0f};
  const float2 middle = t.apply(from_middle);
  t.tx = to_middle.x - middle.x;
  t.ty = to_middle.y - middle.y;
  for (size_t i = 0; i < points.size(); i++) {
    if (length(t.apply(points[i]) - to[i]) > SHOWN_OFF / 2) {
      return std::nullopt;
    }
  }
  return t;
}

/* How far a drawing shows from where it did, at the most, and whether it may be put there by moving it as one piece (it can't
 * on a frame of a timeline it can be keyed on where it isn't one). */
struct Apart {
  float off = 0.0f;
  bool whole = true;
};

/* The frames of the timeline open in the film and in `now` to look at first: to its last key, and past it till nothing moves. */
static std::vector<int> frames_first(const Film &film, const Document &now, int last)
{
  std::vector<int> frames;
  if (document_posed(film.was) || document_posed(now)) {
    frames.push_back(FRAME_POSE);
  }
  for (int frame = 0; frame <= std::min(last, film.keyed_to + PLACES_STILL); frame++) {
    frames.push_back(frame);
  }
  return frames;
}

/* And after those, where something goes on moving: a second or two at a time. `some`: past twice as far as the keys go, where what
 * plays over has been round, only some hundred and fifty, evenly apart, the last one of them. */
static std::vector<int> frames_next(const Film &film, const std::vector<int> &looked, int last, bool some)
{
  const int all_to = 2 * std::max(film.keyed_to, PLACES_STILL) + 48, at = looked.back();
  std::vector<int> frames;
  if (!some || at < all_to) {
    for (int frame = at + 1; frame <= std::min({last, at + 48, some ? all_to : last}); frame++) {
      frames.push_back(frame);
    }
    return frames;
  }
  const int step = (last - all_to + 149) / 150;
  for (int frame = at; frame < last && int(frames.size()) < 48;) {
    frame = std::min(frame + step, last);
    frames.push_back(frame);
  }
  return frames;
}

/* How far each of the film's drawings shows from where it did in `after`, at the most on any frame of any timeline: those that
 * do. `any`: only whether some do. */
static std::map<uint64_t, Apart> shown_apart(Film &film, const Document &after, bool any)
{
  std::map<uint64_t, Apart> apart;
  if (film.drawings.empty()) {
    return apart;
  }
  Document now = looked_at(after, film.drawings);
  for (size_t t = 0; t < film.timelines.size() && !(any && !apart.empty()); t++) {
    const Timeline &timeline = film.timelines[t];
    if (!film.open(t) || !document_set_action(now, timeline.owner_now(), timeline.action)) {
      continue;
    }
    {
      /* Recorded as every edit is, which keys what goes together (Key Whole Drawing) and may move it. */
      const ReportsHeld unsaid;
      const LayerIndexScope index(now);
      animation_evaluate(now, 0);
      animation_record(now);
    }
    /* (To what was keyed as it was broken, too.) */
    const int keyed_to = std::max(film.keyed_to, timeline_keyed(now, {timeline.owner_now(), timeline.action}).first);
    const int last = timeline.action.empty() ? std::max(film.last, keyed_to) : keyed_to;
    std::vector<char> can_key, looks_at;
    for (const uint64_t id : film.drawings) {
      can_key.push_back(timeline_takes(film.was, timeline, id));
      looks_at.push_back(film.looks_at(timeline, id));
    }
    FrameRuns runs(now, film.drawings);
    FrameShows before;
    int still = 0, frame_before = 0;
    for (std::vector<int> frames = frames_first(film, now, last); !frames.empty(); frames = frames_next(film, frames, last, true)) {
      std::vector<FrameShows> shows = film.look(frames, runs);
      for (size_t i = 0; i < frames.size(); i++) {
        const FrameShows &showed = film.showed(frames[i]);
        bool stands = frames[i] > keyed_to && !film.loops;
        for (size_t k = 0; k < film.drawings.size(); k++) {
          const DrawingShown &d = shows[i][k], &was = showed[k];
          stands = stands && shown_still(d, before[k]) && shown_still(was, film.showed(frame_before)[k]);
          if (!d.there || !looks_at[k]) {
            continue;
          }
          const auto known = apart.find(film.drawings[k]);
          if (const float off = shown_off(d, was); off > SHOWN_OFF || known != apart.end()) {
            Apart &a = apart[film.drawings[k]];
            a.off = std::max(a.off, off);
            a.whole = a.whole && (!can_key[k] || (moved_whole(d.at, d.shown) && moved_whole(d.at, was.shown)));
          }
        }
        still = stands ? still + 1 : 0;
        before = std::move(shows[i]);
        frame_before = frames[i];
      }
      if (still >= PLACES_STILL || (any && !apart.empty())) {
        break;
      }
    }
    film.close();
  }
  return apart;
}

/* Keys drawings of the film to show where they did, whatever moves them now. False, and nothing done, where none can be, as they
 * don't move as one piece. */
static bool put_where_they_showed(Film &film, Document &doc, const std::vector<uint64_t> &ids)
{
  Document now = looked_at(doc, ids);
  const EditedAction edited = edited_action_save(now);
  struct Putting {
    uint64_t id = 0;
    /* Among the film's. */
    size_t at = 0;
    bool can = true, changed = false;
    /* On the timeline being looked at. */
    std::vector<FramePlace> places;
    std::optional<FramePlace> like;
    float turned = 0.0f;
    int still = 0;
  };
  std::vector<Putting> all;
  for (const uint64_t id : ids) {
    all.push_back({id, size_t(std::lower_bound(film.drawings.begin(), film.drawings.end(), id) - film.drawings.begin())});
  }
  /* The places of those of `putting` on the timeline open in both, up to `last`, past the last key only till they stand still. */
  const auto places_find = [&](const std::vector<Putting *> &putting, int last) {
    std::vector<uint64_t> looked;
    for (Putting *p : putting) {
      looked.push_back(p->id);
      p->places.clear();
      p->like.reset();
      p->turned = 0.0f;
      p->still = 0;
    }
    FrameRuns runs(now, looked);
    FrameShows before(looked.size());
    std::vector<int> frames = frames_first(film, now, last);
    for (bool more = true; more && !frames.empty(); frames = frames_next(film, frames, last, false)) {
      std::vector<FrameShows> shows = film.look(frames, runs);
      more = false;
      for (size_t k = 0; k < putting.size(); k++) {
        Putting &p = *putting[k];
        for (size_t i = 0; i < frames.size() && p.can && p.still < PLACES_STILL; i++) {
          const int frame = frames[i];
          const DrawingShown &d = shows[i][k], &was = film.showed(frame)[p.at];
          const DrawingShown &d_before = i > 0 ? shows[i - 1][k] : before[k];
          p.still = frame > film.keyed_to && !film.loops && shown_still(d, d_before) &&
                            shown_still(was, film.showed(frame - 1)[p.at]) ?
                        p.still + 1 :
                        0;
          const std::optional<Transform2D> goes = moved_whole(d.at, d.shown), went = moved_whole(d.at, was.shown);
          p.can = goes && went;
          if (!p.can || flat(*goes) || flat(d.local) || to_a_point(*went)) {
            continue;
          }
          if (!p.like || (std::fabs(d.own.scale.x) > 1e-6f && std::fabs(d.own.scale.y) > 1e-6f)) {
            p.like = d.own;
          }
          FramePlace place = place_of((*goes * d.local.inverted()).inverted() * *went, *p.like, frame);
          const float turn = place.rotation - d.own.rotation;
          p.turned = turn + 360.0f * std::round((p.turned - turn) / 360.0f);
          place.rotation = d.own.rotation + p.turned - d.added.rotation;
          place.position = place.position - d.added.position;
          place.shear = place.shear - d.added.shear;
          place.scale = place.scale - d.added.scale;
          p.places.push_back(place);
        }
        more = more || (p.can && p.still < PLACES_STILL);
      }
      before = std::move(shows.back());
    }
  };
  /* First what has no keys, by its places on frame 0: those below are for what moves. (The main timeline is the last.) */
  if (film.open(film.timelines.size() - 1) && document_set_action(now, 0, "")) {
    std::vector<Putting *> putting;
    for (Putting &p : all) {
      putting.push_back(&p);
    }
    places_find(putting, 0);
    for (Putting &p : all) {
      p.changed = p.can && !p.places.empty() && rest_put(doc, *layer_find(now, p.id), p.places.back());
    }
    film.close();
  }
  for (size_t t = 0; t < film.timelines.size(); t++) {
    const Timeline &timeline = film.timelines[t];
    const bool on_main = timeline.action.empty();
    std::vector<Putting *> putting;
    for (Putting &p : all) {
      if (p.can && timeline_takes(film.was, timeline, p.id) && film.looks_at(timeline, p.id)) {
        putting.push_back(&p);
      }
    }
    if (putting.empty() || !film.open(t) || !document_set_action(now, timeline.owner_now(), timeline.action) ||
        (!film.any_keys && !on_main))
    {
      continue;
    }
    places_find(putting, film.last);
    bool keyed = false;
    for (Putting *p : putting) {
      if (p->can && !p->places.empty() && places_keyed(doc, *layer_find(now, p->id), p->places)) {
        p->changed = keyed = true;
      }
    }
    if (keyed) {
      animation_evaluate(now, now.frame_current);
    }
    film.close();
  }
  if (std::none_of(all.begin(), all.end(), [](const Putting &p) { return p.can && p.changed; })) {
    return false;
  }
  now.frame_current = doc.frame_current;
  animation_evaluate(now, now.frame_current);
  edited_action_restore(now, edited);
  for (const Putting &p : all) {
    if (p.can && p.changed) {
      place_channels_take(*layer_find(doc, p.id), *layer_find(now, p.id));
    }
  }
  return true;
}

/* References broken one way, and what of it is said. */
struct BrokenWay {
  std::map<uint64_t, Apart> apart;
  std::vector<Report> reports;
  std::vector<ShownOtherwise> said;
  std::vector<uint64_t> bends, driven, behind, boneless;

  float off() const
  {
    float all = 0.0f;
    for (const auto &[id, far] : apart) {
      all += far.off;
    }
    return all;
  }
};

/* Of `ids`, those that show elsewhere, or something in them does. */
static std::vector<std::string> names_apart(const Document &doc, const std::vector<uint64_t> &ids,
                                            const std::map<uint64_t, Apart> &apart, std::set<uint64_t> &r_named)
{
  std::vector<std::string> names;
  for (const uint64_t id : ids) {
    const Layer *layer = layer_find(doc, id);
    bool off = false;
    for (const auto &[drawing, far] : apart) {
      if (layer && (drawing == id || layer_inside(doc, drawing, id))) {
        off = true;
        r_named.insert(drawing);
      }
    }
    if (off && std::find(names.begin(), names.end(), layer->name) == names.end()) {
      names.push_back(layer->name);
    }
  }
  return names;
}

static void broken_say(const Document &doc, const BrokenWay &way)
{
  for (const bool warnings : {false, true}) {
    for (const Report &r : way.reports) {
      if ((r.type == ReportType::Warning || r.type == ReportType::Error) == warnings) {
        report(r.type, r.message);
      }
    }
  }
  std::set<uint64_t> named;
  const auto say = [&](const std::vector<uint64_t> &ids, const auto &message) {
    if (const std::vector<std::string> names = names_apart(doc, ids, way.apart, named); !names.empty()) {
      const bool one = names.size() == 1;
      report(ReportType::Warning, message(one, one ? "\"" + names.front() + "\"" : std::to_string(names.size())) +
                                      ": check the other frames");
    }
  };
  for (const ShownOtherwise &said : way.said) {
    if (!names_apart(doc, {said.layer}, way.apart, named).empty()) {
      report(ReportType::Warning, said.message);
    }
  }
  say(way.boneless, [](bool one, const std::string &which) {
    return which + (one ? " has no bones of its own, so what is in it no longer moves as the original does" :
                          " copied bone layers have no bones of their own, so what is in them no longer moves as the "
                          "originals do");
  });
  say(way.driven, [](bool one, const std::string &which) {
    return which + (one ? " goes where its driver puts it now, no longer where it showed" :
                          " layers go where their drivers put them now, no longer where they showed");
  });
  say(way.behind, [](bool one, const std::string &which) {
    return which + (one ? " goes by its own place now, no longer where it showed" :
                          " layers go by their own place now, no longer where they showed");
  });
  say(way.bends, [](bool one, const std::string &which) {
    return which + (one ? " moves with the bones from where it is now, no longer as the original does" :
                          " drawings move with the bones from where they are now, no longer as the original does");
  });
  std::vector<uint64_t> rest;
  for (const auto &[id, far] : way.apart) {
    if (!named.count(id)) {
      rest.push_back(id);
    }
  }
  say(rest, [](bool one, const std::string &which) {
    return which + (one ? " doesn't show just as it did" : " drawings don't show just as they did");
  });
}

/* What breaking `ids` may change the look of: they, what is in them, and what shows or bends by any of it. */
static std::set<uint64_t> drawings_touched(const Document &doc, const std::vector<uint64_t> &ids,
                                           const std::vector<uint64_t> &going)
{
  std::set<uint64_t> touched(ids.begin(), ids.end());
  const std::vector<const Layer *> layers = document_layers_flat(doc);
  for (size_t before = 0; before != touched.size();) {
    before = touched.size();
    for (const Layer *layer : layers) {
      const Layer *in = layer_parent(const_cast<Document &>(doc), layer->id);
      if ((in && touched.count(in->id)) || touched.count(layer->reference_source) ||
          std::any_of(layer->modifiers.begin(), layer->modifiers.end(),
                      [&](const Modifier &m) { return touched.count(m.deform_layer) != 0; }))
      {
        touched.insert(layer->id);
      }
    }
  }
  std::set<uint64_t> drawings;
  for (const Layer *layer : layers) {
    if (touched.count(layer->id) && layer->has_drawing() && std::find(going.begin(), going.end(), layer->id) == going.end()) {
      drawings.insert(layer->id);
    }
  }
  return drawings;
}

/* The copied bone layer a reference is in, still one, where its original's bones move that: it has none of its own, and what
 * is broken in it stands still. 0: none. (`now`: the document with them broken.) */
static uint64_t bones_left(const Document &doc, const Document &now, uint64_t id)
{
  const Layer *ref = layer_find(doc, id);
  const Layer *source = ref ? layer_find(doc, ref->reference_source) : nullptr;
  const Layer *rig = source ? layer_armature(doc, source->id) : nullptr;
  const Layer *own = source ? layer_armature(doc, id) : nullptr;
  return rig && own && own->is_reference() && own->reference_source == rig->id && own->bones.empty() && !rig->bones.empty() &&
                 layer_find(now, own->id) && layer_find(now, own->id)->bones.empty() ?
             own->id :
             0;
}

void references_break(Document &doc, const std::vector<uint64_t> &ids, const std::vector<uint64_t> &going)
{
  if (ids.empty()) {
    return;
  }
  if (std::any_of(ids.begin(), ids.end(), [&](uint64_t id) { return reference_out_of_action(doc, *layer_find(doc, id)); })) {
    on_main_timeline(doc, [&] { references_break(doc, ids, going); });
    return;
  }
  const std::shared_ptr<const Document> before = document_kept(doc);
  std::map<uint64_t, uint64_t> rigs;
  for (const uint64_t id : ids) {
    const Layer *copy = layer_find(*before, id), *source = layer_find(*before, copy->reference_source);
    if (copy->is_bone_layer() && copy->bones.empty() && source && !source->bones.empty()) {
      rigs[id] = source->id;
    }
  }
  Film film(*before, drawings_touched(doc, ids, going), going, rigs);
  /* `together`: a copied group with what is in it, those in it first; else one after the other. Most copies come out the same
   * both ways, and some only one way: where it was moved about in, or some of it is no reference. */
  const auto broken = [&](bool together) {
    BrokenWay way;
    {
      ReportsHeld reports;
      g_said_of = &way.said;
      const ReferencesBreaking breaking(doc, going);
      g_breaking_now.insert(ids.begin(), ids.end());
      for (const uint64_t id : ids) {
        rig_taken(doc, *layer_find(doc, id));
      }
      for (const uint64_t id : ids) {
        if (reference_bends_apart(doc, *layer_find(doc, id))) {
          way.bends.push_back(id);
        }
      }
      /* (By id: breaking one may work the frame out again, which makes what referenced groups hold anew.) */
      for (const uint64_t id : ids) {
        Layer *layer = layer_find(doc, id);
        if (!layer || !layer->is_reference()) {
          continue;
        }
        bool all = together;
        visit_layers(layer->children,
                     [&](Layer &child) { all = all && (!child.is_reference() || g_breaking_now.count(child.id)); });
        const Layer *in = layer_parent(doc, id);
        if (all && !(in && in->is_reference() && g_breaking_now.count(in->id))) {
          break_tree(doc, *layer, false, 0);
        }
        else {
          break_each(doc, *layer, true);
        }
      }
      way.bends.insert(way.bends.end(), g_driven_apart.begin(), g_driven_apart.end());
      way.driven = g_driven_away;
      way.behind = g_left_behind;
      g_said_of = nullptr;
      way.reports = std::move(reports.held);
    }
    way.apart = shown_apart(film, doc, false);
    return way;
  };
  /* (Copied back over what is there, which stays where it is for who holds a layer.) */
  const bool together = going.empty() || !rigs.empty();
  BrokenWay way = broken(together);
  /* (What is left without bones is so either way.) */
  const auto otherwise = [&] {
    return std::any_of(way.apart.begin(), way.apart.end(), [&](const auto &a) { return bones_left(*before, doc, a.first) == 0; });
  };
  if (ids.size() > 1 && otherwise()) {
    const std::shared_ptr<const Document> first = document_kept(doc);
    document_put_back(doc, *before);
    if (BrokenWay other = broken(!together); other.off() < way.off()) {
      way = std::move(other);
    }
    else {
      document_put_back(doc, *first);
    }
  }
  /* What still shows elsewhere is keyed to be where it did. */
  if (!way.apart.empty()) {
    const std::shared_ptr<const Document> unput = document_kept(doc);
    std::vector<uint64_t> to_put;
    for (const auto &[id, off] : way.apart) {
      const Layer *layer = layer_find(std::as_const(doc), id);
      const Layer *driven = layer;
      while (driven && !placed_by_driver(doc, driven->id)) {
        driven = layer_parent(doc, driven->id);
      }
      if (driven && layer_find(*before, driven->id) && !layer->is_reference()) {
        /* (Which goes on doing so.) */
        way.driven.push_back(driven->id);
      }
      else if (layer && !layer->is_reference() && off.whole) {
        to_put.push_back(id);
      }
    }
    const bool put = !to_put.empty() && put_where_they_showed(film, doc, to_put);
    if (put) {
      std::map<uint64_t, Apart> apart = shown_apart(film, doc, false);
      if (std::all_of(apart.begin(), apart.end(), [&](const auto &a) {
            return way.apart.count(a.first) && a.second.off <= way.apart[a.first].off + SHOWN_OFF;
          }))
      {
        way.apart = std::move(apart);
      }
      else {
        document_put_back(doc, *unput);
      }
    }
  }
  for (const auto &[id, off] : way.apart) {
    if (const uint64_t rig = bones_left(*before, doc, id); rig && !std::count(way.boneless.begin(), way.boneless.end(), rig)) {
      way.boneless.push_back(rig);
    }
  }
  joint_patches_broken(doc, *before);
  broken_say(doc, way);
}

void reference_break(Document &doc, Layer &ref, bool with_group)
{
  if (layer_find(doc, ref.id) == &ref) {
    references_break(doc, {ref.id});
  }
  else {
    break_each(doc, ref, with_group);
  }
}

void reference_break_tree(Document &doc, Layer &layer)
{
  std::vector<uint64_t> ids;
  if (layer.is_reference()) {
    ids.push_back(layer.id);
  }
  visit_layers(layer.children, [&](Layer &child) {
    if (child.is_reference()) {
      ids.push_back(child.id);
    }
  });
  references_break(doc, ids);
}

static int changes_pushed(Document &doc, Layer &ref, ReferenceKind kind, uint64_t which, const std::string &detail)
{
  Layer *source = layer_find(doc, ref.reference_source);
  if (!source) {
    return 0;
  }
  if (reference_out_of_action(doc, ref)) {
    /* (Its keys are the main timeline's: not for the action the original's channels hold.) */
    const uint64_t id = ref.id;
    EditedAction edited = edited_action_save(doc);
    /* (The original's setup is what is pushed now, not what it was.) */
    edited.setup_keys.erase(source->id);
    document_set_action(doc, edited.owner, "");
    const int applied = changes_pushed(doc, *layer_find(doc, id), kind, which, detail);
    edited_action_restore(doc, edited);
    return applied;
  }
  ReferenceSettings &rs = ref.reference;
  int applied = 0;
  const bool all = kind == ReferenceKind::All;
  /* Changes made in actions go to the original's keys in them, where its bone layer has them. */
  const Layer *rig = layer_armature(doc, source->id);
  const ActionTaken takes = [&](const std::string &name) {
    /* ("": the main timeline, while an action is open.) */
    return name.empty() || (rig && std::find(rig->actions.begin(), rig->actions.end(), name) != rig->actions.end());
  };
  /* The original's keys in actions the copy had none in, which go: how many, and of which channels. */
  int went = 0;
  std::vector<std::string> went_of;
  const auto push = [&, open = timeline_open(doc, *source)](const char *name, auto &to, auto &to_value, const auto &from,
                                                            const auto &value) {
    /* The copy didn't show what they do, and they are for the place, turn or size the original had. (Those of the main timeline
     * go too, by "" while an action is open.) */
    const auto moving = [](const auto &keys) {
      return int(std::count_if(keys.begin(), keys.end(), [](const auto &k) { return k.frame != 0; }));
    };
    int own = !open.empty() && moving(from.keys) == 0 ? moving(to.keys) : 0;
    std::vector<std::string> gone;
    for (const auto &[action, keys] : to.actions) {
      if (!from.actions.contains(action)) {
        gone.push_back(action);
        own += action.empty() ? 0 : moving(keys);
      }
    }
    for (const std::string &action : gone) {
      to.actions.erase(action);
      to.action_setup.erase(action);
    }
    if (own > 0) {
      went += own;
      went_of.push_back(name);
    }
    to.keys = from.keys;
    /* What the actions add on the frame shown isn't the channel's own: kept apart where the original has them all, else
     * worked out anew. */
    bool all = true;
    for (const auto &[name, keys] : from.actions) {
      if (takes(name)) {
        to.actions[name] = keys;
      }
      else {
        all = false;
      }
    }
    to_value = all ? value : value - from.from_action_bones;
    to.from_action_bones = all ? from.from_action_bones : std::decay_t<decltype(from.from_action_bones)>{};
    to.last = to_value;
  };
  /* A frame-by-frame original takes them on every drawing that has them, each as it shows on this copy. */
  const bool frames = source->frame_by_frame && source->has_drawing();
  const auto each_drawing = [&](const std::function<void(int, VectorDrawing &)> &change) {
    if (frames) {
      frame_drawings_change(*source, change);
    }
    else {
      change(0, source->drawing);
    }
  };
  /* Points (their handles first): all, one, or the picked ones. */
  if (all || kind == ReferenceKind::Points || kind == ReferenceKind::Point || kind == ReferenceKind::Selected) {
    const bool some = kind == ReferenceKind::Point || kind == ReferenceKind::Selected;
    const std::set<uint64_t> ids = kind == ReferenceKind::Point ? std::set<uint64_t>{which}
                                   : kind == ReferenceKind::Selected ? picked_points(ref)
                                                                     : std::set<uint64_t>{};
    const PlayedOffsets played = offsets_played(doc, ref);
    ReferenceSettings pushed;
    int unfollowed = 0;
    const auto take = [&](auto &from, auto &to, const auto &point_of) {
      const Layer *timing = frames ? frames_owner(doc, source->id) : nullptr;
      const auto moves = [](const ReferencePoint &o) { return o.offset_keys.keys.size() > 1 || !o.offset_keys.actions.empty(); };
      int kept = 0;
      for (auto it = from.begin(); it != from.end();) {
        const bool left_out = timing && offset_left_out(doc, it->second, ref, *timing);
        if ((some && !ids.count(point_of(it->first))) || left_out) {
          kept += left_out;
          ++it;
          continue;
        }
        if (!rs.follow_animation && moves(it->second)) {
          /* (It shows only the original's setup: the keys, once the original's, would show on it no more.) */
          unfollowed++;
          ++it;
          continue;
        }
        to.insert(from.extract(it++));
      }
      return kept;
    };
    const int kept = take(rs.handles, pushed.handles, [](const ReferenceHandleKey &key) { return key.point; }) +
                     take(rs.points, pushed.points, [](uint64_t id) { return id; });
    const DrawingOffsets by = frames ? offsets_by_drawing(doc, *source, ref, pushed, played) : DrawingOffsets();
    if (!pushed.handles.empty() || !pushed.points.empty()) {
      const OffsetPlay play = offset_play(doc, ref, takes);
      each_drawing([&](int id, VectorDrawing &original) {
        ReferenceSettings held;
        if (frames) {
          offsets_held(by, id, pushed, held);
        }
        const ReferenceSettings &offsets = frames ? held : pushed;
        const VectorDrawing without = play.whole ? original : VectorDrawing();
        applied += add_handle_offsets(original, offsets, play);
        for (const auto &[point, o] : offsets.points) {
          if (const int i = drawing_point_index(original, point); i >= 0) {
            add_offset(original.points[i], o, play);
            applied++;
          }
        }
        if (play.whole) {
          whole_joined(original, without, offsets, play);
        }
      });
      offsets_say(*source, *play.said);
    }
    drawings_added_say(source->name, by);
    played_apart_say(*source, played, by);
    if (kept > 0) {
      report(ReportType::Warning, "Points moved in actions stay this copy's own: the drawings of \"" + source->name + "\" have no keys");
    }
    if (unfollowed > 0) {
      report(ReportType::Warning,
             "\"" + ref.name + "\": points moved by keys stay its own, as it doesn't follow the original's animation");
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
        push(name, source->position_keys, source->position, ref.position_keys, ref.position);
      }
      else if (n == "rotation") {
        push(name, source->rotation_keys, source->rotation, ref.rotation_keys, ref.rotation);
      }
      else if (n == "shear") {
        push(name, source->shear_keys, source->shear, ref.shear_keys, ref.shear);
      }
      else if (n == "scale") {
        push(name, source->scale_keys, source->scale, ref.scale_keys, ref.scale);
      }
      else {
        push(name, source->opacity_keys, source->opacity, ref.opacity_keys, ref.opacity);
      }
      reference_sync_channel(ref, n);
      applied++;
    });
    if (went > 0) {
      std::string which;
      for (const std::string &name : went_of) {
        which += (which.empty() ? "" : &name == &went_of.back() ? " and " : ", ") + name;
      }
      report(ReportType::Info, "\"" + source->name + "\" lost " + std::to_string(went) + (went == 1 ? " key" : " keys") +
                                   " of its own in actions (" + which + "), which the copy didn't have");
    }
  }
  const bool swaps = !rs.swaps.empty() && (all || kind == ReferenceKind::Swaps || kind == ReferenceKind::Styles);
  const bool looks = all || kind == ReferenceKind::Looks || kind == ReferenceKind::Look || kind == ReferenceKind::Styles;
  const auto look_goes = [&](uint64_t shape) { return looks && (kind != ReferenceKind::Look || shape == which); };
  const char *settings[] = {"fill", "line", "line_width", "line_align", "brush", "has_fill", "has_outline"};
  /* The copy shows a colour of its own on every frame, so the original's keys for it go, as those of any other channel do for
   * the copy's: how many, and of what. */
  int color_keys = 0;
  std::set<std::string> colors_of;
  const auto color_pushed = [&](Shape &shape, bool fill, Color to) {
    ColorKeys &keys = fill ? shape.fill_color_keys : shape.line_color_keys;
    if (keys.made()) {
      std::set<std::pair<std::string, int>> had;
      for (const Channel<float> &ch : keys) {
        for (const Key<float> &k : ch.keys) {
          had.insert({"", k.frame});
        }
        for (const auto &[action, list] : ch.actions) {
          for (const Key<float> &k : list) {
            had.insert({action.empty() ? "main" : "in " + action, k.frame});
          }
        }
      }
      color_keys += int(std::count_if(had.begin(), had.end(), [](const auto &k) { return k.second != 0; }));
      if (!had.empty()) {
        colors_of.insert(fill ? "Fill Color" : "Line Color");
      }
      keys.clear();
    }
    (fill ? shape.style.fill : shape.style.line) = to;
  };
  if (swaps || looks) {
    each_drawing([&](int, VectorDrawing &original) {
      for (Shape &shape : original.shapes) {
        /* Recolors, worked out on the original's colours as they are, as the reference shows them: not one on another's, nor
         * on a colour of its own just put there. */
        Style recolored = shape_colors_keyed(shape) ? swapped_look(ref, shape) : reference_swapped_style(ref, shape.style);
        const Style own = shape.style;
        const auto look = rs.looks.find(shape.id);
        if (look != rs.looks.end() && kind != ReferenceKind::Swaps) {
          recolored.fill = look->second.fill_set ? look->second.fill : recolored.fill;
          recolored.line = look->second.line_set ? look->second.line : recolored.line;
        }
        /* Looks: all, one shape's, or one setting of it (hiding stays this reference's). */
        if (look != rs.looks.end() && look_goes(shape.id)) {
          ReferenceLook push = look->second;
          push.hidden = false;
          for (const char *s : settings) {
            if (!detail.empty() && detail != s) {
              clear_look_setting(push, s);
            }
          }
          if (!push.empty()) {
            if (push.fill_set) {
              color_pushed(shape, true, push.fill);
            }
            if (push.line_set) {
              color_pushed(shape, false, push.line);
            }
            apply_look(shape, push);
            shape.hidden = false;
            applied++;
          }
        }
        /* Recolors change the original's shapes: all of them, or one. */
        if (swaps) {
          if (!(recolored.fill == own.fill)) {
            color_pushed(shape, true, recolored.fill);
          }
          if (!(recolored.line == own.line)) {
            color_pushed(shape, false, recolored.line);
          }
        }
      }
    });
  }
  for (auto it = rs.looks.begin(); it != rs.looks.end();) {
    if (!look_goes(it->first)) {
      ++it;
      continue;
    }
    for (const char *s : settings) {
      if (detail.empty() || detail == s) {
        clear_look_setting(it->second, s);
      }
    }
    it = it->second.empty() ? rs.looks.erase(it) : std::next(it);
  }
  if (swaps) {
    applied += int(rs.swaps.size());
    rs.swaps.clear();
  }
  else if (kind == ReferenceKind::Swap && which < rs.swaps.size()) {
    const ReferenceSwap sw = rs.swaps[which];
    each_drawing([&](int, VectorDrawing &original) {
      for (Shape &shape : original.shapes) {
        /* (By its setup, where it has keys: swapped_look.) */
        const bool fill = sw.fill && same_color(shape_setup_color(shape, true), sw.from);
        const bool line = sw.line && same_color(shape_setup_color(shape, false), sw.from);
        if (fill) {
          color_pushed(shape, true, sw.to);
        }
        if (line) {
          color_pushed(shape, false, sw.to);
        }
      }
    });
    rs.swaps.erase(rs.swaps.begin() + std::ptrdiff_t(which));
    applied++;
  }
  if (color_keys > 0) {
    report(ReportType::Info, "\"" + source->name + "\" lost " + std::to_string(color_keys) + (color_keys == 1 ? " key" : " keys") +
                                 " of its own (" + (colors_of.size() > 1 ? "Fill Color and Line Color" : *colors_of.begin()) +
                                 "), which the copy didn't have");
  }
  return applied;
}

int reference_apply(Document &doc, Layer &ref, ReferenceKind kind, uint64_t which, const std::string &detail)
{
  const std::string name = ref.name;
  const uint64_t id = ref.id;
  std::set<uint64_t> drawings;
  if (ref.has_drawing()) {
    drawings.insert(ref.id);
  }
  visit_layers(ref.children, [&](const Layer &child) {
    if (child.has_drawing()) {
      drawings.insert(child.id);
    }
  });
  const std::shared_ptr<const Document> before = document_kept(doc);
  std::vector<Report> reports;
  int pushed = 0;
  {
    ReportsHeld held;
    pushed = changes_pushed(doc, ref, kind, which, detail);
    reports = std::move(held.held);
  }
  bool said = false;
  for (const Report &r : reports) {
    report(r.type, r.message);
    said = said || r.type == ReportType::Warning;
  }
  /* What it changed is its original's now, and it goes on showing it: said where it doesn't. */
  if (pushed > 0 && !said) {
    references_build(doc);
    Film film(*before, drawings);
    /* (How opaque it is isn't among what is looked over: one a driver sets on the original is that, whatever was pushed.) */
    const Layer *had = layer_find(std::as_const(*before), id), *has = layer_find(std::as_const(doc), id);
    const bool faded_apart = had && has && had->reference.own_channels.count("opacity") &&
                             !has->reference.own_channels.count("opacity") && driven(doc, has->reference_source, "opacity", 0);
    if (faded_apart || !shown_apart(film, doc, true).empty()) {
      report(ReportType::Warning, "\"" + name + "\" doesn't show just as it did: check the other frames");
    }
  }
  return pushed;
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
  /* A frame-by-frame original's drawings not shown now have theirs too. */
  std::vector<const VectorDrawing *> drawings = {&source->drawing};
  for (const FrameDrawing &d : source->frame_drawings) {
    if (d.vector && d.id != source->frame_loaded) {
      drawings.push_back(d.vector.get());
    }
  }
  /* Whether one of them has both points (0: none needed). */
  const auto has_points = [&](uint64_t a, uint64_t b) {
    return std::any_of(drawings.begin(), drawings.end(), [&](const VectorDrawing *d) {
      return drawing_point_index(*d, a) >= 0 && (b == 0 || drawing_point_index(*d, b) >= 0);
    });
  };
  const auto has_shape = [&](uint64_t shape) {
    return std::any_of(drawings.begin(), drawings.end(),
                       [&](const VectorDrawing *d) { return drawing_shape_index(*d, shape) >= 0; });
  };
  ReferenceSettings &rs = ref.reference;
  size_t gone = std::erase_if(rs.points, [&](const auto &e) { return !has_points(e.first, 0); });
  gone += std::erase_if(rs.weights, [&](const auto &e) { return !has_points(e.first, 0); });
  gone += std::erase_if(rs.handles, [&](const auto &e) { return !has_points(e.first.point, e.first.toward); });
  gone += std::erase_if(rs.looks, [&](const auto &e) { return !has_shape(e.first); });
  gone += std::erase_if(rs.edges, [&](const auto &e) { return !has_points(e.first.first, e.first.second); });
  return int(gone);
}

void reference_sync_channel(Layer &ref, const std::string &name)
{
  ReferenceSettings &rs = ref.reference;
  rs.own_channels.erase(name);
  /* Its keys go, those in actions and what action bone actions add now too: the original's animation shows again (on the
   * next build). */
  const auto let_go = [](auto &ch) {
    ch.keys.clear();
    ch.actions.clear();
    ch.action_setup.clear();
    ch.from_action_bones = {};
    ch.action_bone_live = false;
    ch.action_played = {};
    ch.action_slope = {};
    ch.unkeyed_edit = {};
  };
  if (name == "position") {
    let_go(ref.position_keys);
  }
  else if (name == "rotation") {
    let_go(ref.rotation_keys);
  }
  else if (name == "scale") {
    let_go(ref.scale_keys);
  }
  else if (name == "shear") {
    let_go(ref.shear_keys);
  }
  else if (name == "opacity") {
    let_go(ref.opacity_keys);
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
