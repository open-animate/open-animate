#include "anim/drivers.hh"

#include <algorithm>
#include <cctype>
#include <cmath>
#include <cfloat>
#include <cstdlib>
#include <cstring>
#include <functional>
#include <tuple>
#include <map>
#include <optional>
#include <mutex>
#include <set>
#include <type_traits>

#include "anim/animation.hh"
#include "anim/expression.hh"
#include "anim/joint_patch.hh"
#include "anim/reference.hh"
#include "data/bones.hh"
#include "data/document.hh"
#include "data/material.hh"
#include "rna/rna.hh"

namespace oanim {

/* --- The numbers drivers set and read ---------------------------------------------------------- */

namespace {

/* Where a referenced number lives: the value, and for a channel what it last recorded and what action bone
 * actions add, so a driven value never reads as an edit. */
struct Slot {
  float *value = nullptr;
  float *last = nullptr;
  bool *has_last = nullptr;
  float *from_action_bones = nullptr;
};

/* "shapes[12].fill": the shape's id and what of it (".fill", ".line" or ".position"). */
bool parse_shape_path(const std::string &path, uint64_t *r_id, std::string *r_what)
{
  if (path.rfind("shapes[", 0) != 0) {
    return false;
  }
  const size_t close = path.find(']');
  if (close == std::string::npos) {
    return false;
  }
  const std::string rest = path.substr(close + 1);
  if (rest != ".fill" && rest != ".line" && rest != ".position") {
    return false;
  }
  *r_id = std::strtoull(path.c_str() + 7, nullptr, 10);
  *r_what = rest;
  return true;
}

/* The shape a "shapes[<id>]..." path names, in its layer's drawing. */
Shape *shape_find(Document &doc, uint64_t layer_id, const std::string &path, std::string *r_what, Layer **r_layer = nullptr)
{
  uint64_t id = 0;
  if (!parse_shape_path(path, &id, r_what)) {
    return nullptr;
  }
  Layer *layer = layer_find(doc, layer_id);
  if (!layer || !layer->has_drawing()) {
    return nullptr;
  }
  const int s = drawing_shape_index(layer->drawing, id);
  if (s < 0) {
    return nullptr;
  }
  if (r_layer) {
    *r_layer = layer;
  }
  return &layer->drawing.shapes[size_t(s)];
}

Color *shape_color(Document &doc, uint64_t layer_id, const std::string &path)
{
  std::string what;
  Shape *shape = shape_find(doc, layer_id, path, &what);
  if (!shape || what == ".position") {
    return nullptr;
  }
  return what == ".fill" ? &shape->style.fill : &shape->style.line;
}

/* A shape's Position / Transform (the Shape tab's row, see shape_position_value): its layer and
 * points, or false when `path` isn't one. */
bool shape_position(Document &doc, uint64_t layer_id, const std::string &path, Layer **r_layer,
                    std::vector<int> *r_points)
{
  std::string what;
  Shape *shape = shape_find(doc, layer_id, path, &what, r_layer);
  if (!shape || what != ".position") {
    return false;
  }
  *r_points = shape_points((*r_layer)->drawing, *shape);
  return !r_points->empty();
}

/* What the shape's row shows, read from where the points are now (a drag moves them before their
 * keys' values are worked out): on frame 0 (and on a reference) their Position, the middle of them;
 * on any other frame their Transform, how far that has moved from the setup pose. */
float2 shape_position_value(const Document &doc, const Layer &layer, const std::vector<int> &points)
{
  float2 mean;
  drawing_points_mean(layer.drawing, points, &mean);
  if (doc.frame_current == 0 || layer.is_reference()) {
    return mean;
  }
  float2 setup;
  for (const int i : points) {
    setup += point_setup_pos(layer.drawing.points[size_t(i)]);
  }
  return mean - setup / float(points.size());
}

/* Moves a shape's points together so the row's `component` shows `value`, keeping their own motion
 * around it; their keys record it as evaluated, so it is never an edit. */
void shape_position_set(const Document &doc, Layer &layer, const std::vector<int> &points, int component, float value)
{
  VectorDrawing &drawing = layer.drawing;
  const float2 now = shape_position_value(doc, layer, points);
  const float2 delta = component == 0 ? float2(value - now.x, 0.0f) : float2(0.0f, value - now.y);
  if (delta.x == 0.0f && delta.y == 0.0f) {
    return;
  }
  drawing_points_move(drawing, points, delta);
  drawing_changes_from_values(drawing);
  for (const int i : points) {
    MeshPoint &p = drawing.points[size_t(i)];
    p.pos_keys.last = p.transform;
    p.pos_keys.has_last = true;
    p.pos_keys.from_action_bones = float2();
    p.pos_keys.fix_between = float2();
  }
}

/* --- Settings: values that aren't keyed but can still be driven ---------------------------------
 * Any number, checkbox, dropdown or colour of the scene's data can be driven (not text, links to
 * other data, or tool and editor settings). The channels above are the keyable ones; these are the
 * rest of a layer's data (and the document's background). Checkboxes read 0 or 1 and are on from
 * 0.5; whole numbers and dropdowns (by item, from 0) round. */

struct Setting {
  /* How many numbers it holds, and what it is called after its owner ("Mirror: Merge Distance"). */
  int size = 1;
  std::string name;
  std::function<float(int)> get;
  std::function<void(int, float)> set;
};

Setting float_setting(std::string name, float *v, float lo = -FLT_MAX, float hi = FLT_MAX)
{
  return {1, std::move(name), [v](int) { return *v; }, [v, lo, hi](int, float x) { *v = std::clamp(x, lo, hi); }};
}

Setting bool_setting(std::string name, bool *v)
{
  return {1, std::move(name), [v](int) { return *v ? 1.0f : 0.0f; }, [v](int, float x) { *v = x >= 0.5f; }};
}

Setting int_setting(std::string name, int *v, int lo, int hi)
{
  return {1, std::move(name), [v](int) { return float(*v); },
          [v, lo, hi](int, float x) { *v = std::clamp(int(std::lround(x)), lo, hi); }};
}

template<typename E> Setting enum_setting(std::string name, E *v, int count)
{
  return {1, std::move(name), [v](int) { return float(int(*v)); },
          [v, count](int, float x) { *v = E(std::clamp(int(std::lround(x)), 0, count - 1)); }};
}

Setting float2_setting(std::string name, float2 *v)
{
  return {2, std::move(name), [v](int c) { return c == 0 ? v->x : v->y; },
          [v](int c, float x) { (c == 0 ? v->x : v->y) = x; }};
}

Setting color_setting(std::string name, Color *v)
{
  return {4, std::move(name), [v](int c) { return (&v->r)[c]; },
          [v](int c, float x) { (&v->r)[c] = std::clamp(x, 0.0f, 1.0f); }};
}

/* A layer's own setting by its Python name ("props.media_volume"), through its RNA description. */
Setting rna_setting(Layer &layer, const std::string &identifier)
{
  /* Its look and sound (not its name, label colour or what it's editable with: those are names and
   * editing settings, not values to animate). */
  static const char *const DRIVABLE[] = {"render_visible", "locked",       "media_guide",    "media_fit",
                                         "media_greyscale", "media_tint_amount", "media_in_front",
                                         "media_volume",   "media_muted"};
  if (std::find_if(std::begin(DRIVABLE), std::end(DRIVABLE), [&](const char *d) { return identifier == d; }) ==
      std::end(DRIVABLE))
  {
    return {};
  }
  const rna::PropertyRNA *prop = Layer::rna().find(identifier);
  if (!prop || !prop->set || (identifier.rfind("media_", 0) == 0 && layer.type != LayerType::Media)) {
    return {};
  }
  Layer *l = &layer;
  return {1, prop->name,
          [l, prop](int) {
            const rna::Value v = prop->get(l);
            switch (prop->type) {
              case rna::PropType::Bool:
                return std::get<bool>(v) ? 1.0f : 0.0f;
              case rna::PropType::Float:
                return std::get<float>(v);
              default:
                return float(std::get<int>(v));
            }
          },
          [l, prop](int, float x) {
            rna::Value v;
            switch (prop->type) {
              case rna::PropType::Bool:
                v = x >= 0.5f;
                break;
              case rna::PropType::Float:
                v = x;
                break;
              case rna::PropType::Enum:
                v = std::clamp(int(std::lround(x)), 0, int(prop->items.size()) - 1);
                break;
              default:
                v = int(std::lround(x));
                break;
            }
            prop->set(l, rna::clamp(*prop, v));
          }};
}

/* "masks[2]", "modifiers[0]", "constraints[1]": the number in brackets after `prefix`, and the rest
 * of the path after the closing bracket ("invert" from "masks[2].invert"). */
bool parse_index(const std::string &path, const char *prefix, size_t *r_index, std::string *r_rest)
{
  const size_t n = std::strlen(prefix);
  if (path.compare(0, n, prefix) != 0) {
    return false;
  }
  const size_t close = path.find("].", n);
  if (close == std::string::npos) {
    return false;
  }
  *r_index = size_t(std::strtoull(path.c_str() + n, nullptr, 10));
  *r_rest = path.substr(close + 2);
  return true;
}

Setting constraint_setting(BoneConstraint &c, const std::string &rest)
{
  const std::string name = c.name.empty() ? std::string(bone_constraint_name(c.type)) : c.name;
  const auto named = [&](const char *what) { return name + ": " + what; };
  if (rest == "enabled") return bool_setting(named("Enabled"), &c.enabled);
  if (rest == "min_angle") return float_setting(named("Min Angle"), &c.min_angle);
  if (rest == "max_angle") return float_setting(named("Max Angle"), &c.max_angle);
  if (rest == "amount") return float_setting(named("Amount"), &c.amount, 0.0f, 4.0f);
  if (rest == "factor") return float_setting(named("Factor"), &c.factor);
  if (rest == "delay") return int_setting(named("Delay"), &c.delay, 0, 1000);
  if (rest == "power") return float_setting(named("Power"), &c.power, -10.0f, 10.0f);
  if (rest == "head_tail") return float_setting(named("Head/Tail"), &c.head_tail, 0.0f, 1.0f);
  if (rest == "overlap") return float_setting(named("Overlap"), &c.overlap, 0.0f, 1.0f);
  if (rest == "softness") return float_setting(named("Softness"), &c.softness, 0.0f, 1000.0f);
  if (rest == "own_gravity") return bool_setting(named("Own Gravity"), &c.own_gravity);
  if (rest == "own_wind") return bool_setting(named("Own Wind"), &c.own_wind);
  for (const auto &[prefix, label, s] : {std::tuple<const char *, const char *, BoneSpring *>{"angle_spring.", "Angle", &c.angle_spring},
                                         {"position_spring.", "Position", &c.position_spring},
                                         {"scale_spring.", "Squash & Stretch", &c.scale_spring}})
  {
    if (rest == std::string(prefix) + "enabled") return bool_setting(named(label), &s->enabled);
    if (rest == std::string(prefix) + "use_limit") return bool_setting(named(label) + " Limit", &s->use_limit);
    if (s == &c.scale_spring && rest == std::string(prefix) + "use_squash_limit") {
      return bool_setting(named("Max Squash"), &s->use_squash_limit);
    }
  }
  return {};
}

/* A shared material's look ("materials[<id>].fill", ".line", ".line_width"): the material and every
 * shape linked to it at once, so they stay in step (document_sync_materials sees no edit). */
Setting material_setting(Document &doc, uint64_t id, const std::string &rest)
{
  Material *m = material_find(doc, id);
  if (!m || (rest != "fill" && rest != "line" && rest != "line_width")) {
    return {};
  }
  Document *d = &doc;
  const auto field = [rest](Style &style, int c) -> float & {
    return rest == "line_width" ? style.line_width : (&(rest == "fill" ? style.fill : style.line).r)[c];
  };
  const float px = float(doc.height) * 0.5f;
  const bool width = rest == "line_width";
  return {width ? 1 : 4, m->name + ": " + (width ? "Line Width" : rest == "fill" ? "Fill Color" : "Line Color"),
          [m, field, width, px](int c) { return field(m->style, c) * (width ? px : 1.0f); },
          [d, m, field, width, px](int c, float x) {
            /* Line Width in pixels, as shown; colours 0-1. */
            const float v = width ? std::clamp(x, 0.0f, 500.0f) / px : std::clamp(x, 0.0f, 1.0f);
            field(m->style, c) = v;
            const uint64_t mid = m->id;
            document_for_each_shape(*d, [&](Layer &, Shape &shape) {
              if (shape.material == mid) {
                field(shape.style, c) = v;
              }
            }, true);
          }};
}

/* The setting `path` names on `layer_id` (0: the document), or one of size 0. */
Setting setting_find(Document &doc, uint64_t layer_id, const std::string &path)
{
  if (layer_id == 0) {
    size_t id = 0;
    std::string rest;
    if (parse_index(path, "materials[", &id, &rest)) {
      return material_setting(doc, uint64_t(id), rest);
    }
    return path == "background" ? color_setting("Background Color", &doc.background) : Setting{};
  }
  Layer *layer = layer_find(doc, layer_id);
  if (!layer) {
    return {};
  }
  if (path.rfind("props.", 0) == 0) {
    return rna_setting(*layer, path.substr(6));
  }
  if (path == "media.tint" && layer->type == LayerType::Media) {
    return color_setting("Tint Color", &layer->media.tint);
  }
  if (path == "clip_to_below") return bool_setting("Clip to Below", &layer->clip_to_below);
  if (path == "clip_exclude_strokes") return bool_setting("Exclude Strokes", &layer->clip_exclude_strokes);
  size_t i = 0;
  std::string rest;
  if (parse_index(path, "masks[", &i, &rest) && i < layer->masks.size()) {
    LayerMask &card = layer->masks[i];
    const std::string row = "Mask " + std::to_string(i + 1) + ": ";
    if (rest == "start") return bool_setting(row + "Start With Everything", &card.start_shown);
    if (rest == "end_lines") return bool_setting(row + "End Lines at Edge", &card.end_lines);
    if (rest == "ends") return bool_setting(row + "Ends Flat", &card.end_lines_flat);
    if (rest == "cuts") return enum_setting(row + "Affects", &card.cuts, 3);
    /* A step's: "steps[1].invert"; on the card itself, its first step's (as before cards). */
    size_t k = 0;
    std::string step_rest;
    if (parse_index(rest, "steps[", &k, &step_rest)) {
      rest = step_rest;
    }
    if (k >= card.steps.size()) {
      return {};
    }
    MaskStep &m = card.steps[k];
    const std::string step = row + "Step " + std::to_string(k + 1) + " ";
    if (rest == "invert") return bool_setting(step + "Invert", &m.invert);
    if (rest == "mode") return enum_setting(step + "Mode", &m.mode, 2);
    if (rest == "combine") return enum_setting(step + "Combine", &m.combine, 3);
    if (rest == "grow") return float_setting(step + "Grow", &m.grow, -64.0f, 64.0f);
    if (rest == "extend") return enum_setting(step + "Extend", &m.extend, 5);
    if (rest == "filled") return bool_setting(step + "Fill Every Shape", &m.filled);
    if (rest == "inside_stroke") return bool_setting(step + "Inside the Stroke", &m.inside_stroke);
    if (rest == "shape") {
      /* As Drawn (0), Fills Only (1), Strokes Only (2). */
      MaskStep *row_mask = &m;
      return {1, step + "Shape", [row_mask](int) { return row_mask->fills_only ? 1.0f : row_mask->strokes_only ? 2.0f : 0.0f; },
              [row_mask](int, float x) {
                const int k = std::clamp(int(std::lround(x)), 0, 2);
                row_mask->fills_only = k == 1;
                row_mask->strokes_only = k == 2;
              }};
    }
    return {};
  }
  if (parse_index(path, "modifiers[", &i, &rest) && i < layer->modifiers.size()) {
    Modifier &m = layer->modifiers[i];
    const std::string mod = m.name + ": ";
    /* One eye: the old names drive it too. */
    if (rest == "show" || rest == "show_viewport" || rest == "show_render") return bool_setting(mod + "Visible", &m.show);
    if (m.type == ModifierType::Boolean) {
      /* A target's own; the old name, from when there was one Smoothing for all, drives the first target's. */
      size_t j = 0;
      std::string after;
      if (rest == "smoothing" && !m.merge_targets.empty()) {
        return float_setting(mod + "Smoothing", &m.merge_targets.front().smoothing, 0.0f, SHAPE_SMOOTHING_MAX);
      }
      if (parse_index(rest, "targets[", &j, &after) && j < m.merge_targets.size()) {
        MergeTarget &t = m.merge_targets[j];
        if (after == "smoothing") return float_setting(mod + "Smoothing", &t.smoothing, 0.0f, SHAPE_SMOOTHING_MAX);
        if (after == "show") return bool_setting(mod + "Target Visible", &t.show);
        if (after == "use_parent_line") return bool_setting(mod + "Use Parent Line", &t.use_parent_line);
      }
      return {};
    }
    if (m.type == ModifierType::Bevel) {
      if (rest == "amount") return float_setting(mod + "Amount", &m.bevel_amount, 0.0f, 100.0f);
      if (rest == "profile") return float_setting(mod + "Profile", &m.bevel_profile, 0.0f, 1.0f);
      if (rest == "angle") return float_setting(mod + "Angle", &m.bevel_angle, 0.0f, 3.1415927f);
      if (rest == "clamp") return bool_setting(mod + "Clamp Overlap", &m.bevel_clamp);
      return {};
    }
    return {};
  }
  if (path.rfind("bones[\"", 0) == 0) {
    const size_t end = bone_path_name_end(path, "\"].");
    if (end == std::string::npos) {
      return {};
    }
    Bone *bone = const_cast<Bone *>(bone_find_by_name(*layer, path.substr(7, end - 7)));
    if (!bone) {
      return {};
    }
    rest = path.substr(end + 3);
    if (rest == "strength") return float_setting(bone->name + ": Strength", &bone->strength, 0.0f, 100.0f);
    if (rest == "pin_size") return float_setting(bone->name + ": Pin Size", &bone->pin_size, 0.1f, 20.0f);
    if (parse_index(rest, "constraints[", &i, &rest) && i < bone->constraints.size()) {
      Setting s = constraint_setting(bone->constraints[i], rest);
      s.name = bone->name + " › " + s.name;
      return s.get ? s : Setting{};
    }
    return {};
  }
  std::string what;
  Shape *shape = nullptr;
  if (path.rfind("shapes[", 0) == 0 && layer->has_drawing()) {
    const size_t close = path.find("].");
    const int s = close == std::string::npos
                      ? -1
                      : drawing_shape_index(layer->drawing, std::strtoull(path.c_str() + 7, nullptr, 10));
    if (s >= 0) {
      shape = &layer->drawing.shapes[size_t(s)];
      rest = path.substr(close + 2);
      const std::string sn = (shape->name.empty() ? std::string("a shape") : shape->name) + ": ";
      if (rest == "has_fill") return bool_setting(sn + "Fill", &shape->has_fill);
      if (rest == "has_outline") return bool_setting(sn + "Outline", &shape->has_outline);
      if (rest == "line_width") {
        /* In pixels, as its field shows it (stored in document units; the frame is 2 tall). */
        float *width = &shape->style.line_width;
        const float px = float(doc.height) * 0.5f;
        return {1, sn + "Line Width", [width, px](int) { return *width * px; },
                [width, px](int, float x) { *width = std::clamp(x, 0.0f, 500.0f) / px; }};
      }
    }
  }
  return {};
}

/* A channel a driver can be on or read. (Not a sub shape's Smoothing: its path names the shape by its place, which changes.) */
bool driver_channel(Layer &layer, const std::string &path, ChannelRef *r_ch)
{
  return path.rfind("shapes[", 0) != 0 && layer_channel(layer, path, r_ch);
}

bool slot_find(Document &doc, const DriverRef &ref, Slot *r_slot)
{
  if (Color *c = shape_color(doc, ref.layer, ref.path)) {
    if (ref.component < 0 || ref.component > 3) {
      return false;
    }
    r_slot->value = &color_part(*c, size_t(ref.component));
    /* With keys as well, what the driver sets is as evaluated: no edit to key. */
    std::string what;
    if (Shape *shape = shape_find(doc, ref.layer, ref.path, &what)) {
      ColorKeys &keys = what == ".fill" ? shape->fill_color_keys : shape->line_color_keys;
      if (!keys.blank()) {
        Channel<float> &ch = keys[size_t(ref.component)];
        *r_slot = {r_slot->value, &ch.last, &ch.has_last, &ch.from_action_bones};
      }
    }
    return true;
  }
  Layer *layer = layer_find(doc, ref.layer);
  ChannelRef ch;
  if (!layer || !driver_channel(*layer, ref.path, &ch)) {
    return false;
  }
  if (ch.scalar) {
    if (ref.component > 0) {
      return false;
    }
    *r_slot = {ch.scalar_value, &ch.scalar->last, &ch.scalar->has_last, &ch.scalar->from_action_bones};
    return true;
  }
  if (ch.vector && (ref.component == 0 || ref.component == 1)) {
    const bool x = ref.component == 0;
    *r_slot = {x ? &ch.vector_value->x : &ch.vector_value->y, x ? &ch.vector->last.x : &ch.vector->last.y,
               &ch.vector->has_last, x ? &ch.vector->from_action_bones.x : &ch.vector->from_action_bones.y};
    return true;
  }
  return false;
}

}  // namespace

int driver_ref_size(Document &doc, uint64_t layer_id, const std::string &path)
{
  if (shape_color(doc, layer_id, path)) {
    return 4;
  }
  Layer *shape_layer = nullptr;
  std::vector<int> points;
  if (shape_position(doc, layer_id, path, &shape_layer, &points)) {
    return 2;
  }
  Layer *layer = layer_find(doc, layer_id);
  ChannelRef ch;
  if (!layer || !driver_channel(*layer, path, &ch)) {
    const Setting setting = setting_find(doc, layer_id, path);
    return setting.get ? setting.size : 0;
  }
  return ch.vector ? 2 : 1;
}

bool driver_ref_read(Document &doc, const DriverRef &ref, float *r_value)
{
  Layer *shape_layer = nullptr;
  std::vector<int> points;
  if (shape_position(doc, ref.layer, ref.path, &shape_layer, &points)) {
    if (ref.component != 0 && ref.component != 1) {
      return false;
    }
    const float2 mean = shape_position_value(doc, *shape_layer, points);
    *r_value = ref.component == 0 ? mean.x : mean.y;
    return true;
  }
  Slot slot;
  if (!slot_find(doc, ref, &slot)) {
    const Setting setting = setting_find(doc, ref.layer, ref.path);
    if (!setting.get || ref.component >= setting.size || (setting.size > 1 && ref.component < 0)) {
      return false;
    }
    *r_value = setting.get(std::max(ref.component, 0));
    return true;
  }
  *r_value = *slot.value;
  return true;
}

std::string driver_ref_label(Document &doc, const DriverRef &ref)
{
  if (ref.layer == 0) {
    const Setting setting = setting_find(doc, 0, ref.path);
    return std::string(ref.path.rfind("materials[", 0) == 0 ? "Material " : "Document: ") +
           (setting.get ? setting.name : ref.path) +
           (setting.size == 4 && ref.component >= 0 && ref.component < 4 ? std::string(" ") + "RGBA"[ref.component]
                                                                        : std::string());
  }
  Layer *layer = layer_find(doc, ref.layer);
  if (!layer) {
    return "(a layer that's gone)";
  }
  ChannelRef ch;
  if (!layer_channel(*layer, ref.path, &ch)) {
    if (const Setting setting = setting_find(doc, ref.layer, ref.path); setting.get) {
      std::string part;
      if (setting.size == 4 && ref.component >= 0 && ref.component < 4) {
        part = std::string(" ") + "RGBA"[ref.component];
      }
      else if (setting.size == 2 && ref.component >= 0) {
        part = ref.component == 0 ? " X" : " Y";
      }
      return layer->name + ": " + setting.name + part;
    }
  }
  uint64_t id = 0;
  std::string what;
  if (parse_shape_path(ref.path, &id, &what)) {
    const int s = layer->has_drawing() ? drawing_shape_index(layer->drawing, id) : -1;
    const std::string shape = s >= 0 && !layer->drawing.shapes[size_t(s)].name.empty() ? layer->drawing.shapes[size_t(s)].name
                                                                                      : std::string("a shape");
    if (what == ".position") {
      return layer->name + " › " + shape + ": Position" +
             (ref.component == 0 ? " X" : ref.component == 1 ? " Y" : "");
    }
    const char *parts = "RGBA";
    return layer->name + " › " + shape + ": " + (what == ".fill" ? "Fill Color" : "Line Color") +
           (ref.component >= 0 && ref.component < 4 ? std::string(" ") + parts[ref.component] : std::string());
  }
  std::string label = channel_label(*layer, ref.path, true);
  if (driver_ref_size(doc, ref.layer, ref.path) == 2 && ref.component >= 0) {
    label += ref.component == 0 ? " X" : " Y";
  }
  return label;
}

Driver *driver_find(Document &doc, const DriverRef &target)
{
  for (Driver &d : doc.drivers) {
    if (d.target == target) {
      return &d;
    }
  }
  return nullptr;
}

std::vector<DriverRef> driver_field_refs(Document &doc, uint64_t layer, const std::string &path, int component)
{
  const int size = driver_ref_size(doc, layer, path);
  std::vector<DriverRef> refs;
  /* Points and curves are read, not driven (too many values to drive one by one); a part past
   * the field's end names nothing. */
  if (size == 0 || path.rfind("points[", 0) == 0 || path.rfind("curves[", 0) == 0 || component >= size) {
    return refs;
  }
  if (size == 1) {
    refs.push_back({layer, path, -1});
  }
  else if (component >= 0 && component < size) {
    refs.push_back({layer, path, component});
  }
  else {
    for (int c = 0; c < size; c++) {
      refs.push_back({layer, path, c});
    }
  }
  return refs;
}

static std::string shape_path_start(uint64_t shape)
{
  return "shapes[" + std::to_string(shape) + "].";
}

/* `ref`, to a setting of shape `join.from` of one of `layers`, as one to `join.into`'s. */
static std::optional<DriverRef> shape_ref_moved(const DriverRef &ref, const std::set<uint64_t> &layers,
                                                const ShapesJoined::Join &join)
{
  const std::string from = shape_path_start(join.from);
  if (!layers.contains(ref.layer) || !ref.path.starts_with(from)) {
    return std::nullopt;
  }
  DriverRef to = ref;
  to.path = shape_path_start(join.into) + ref.path.substr(from.size());
  return to;
}

bool drivers_shape_split(Document &doc, const std::set<uint64_t> &layers, const ShapesJoined::Join &split)
{
  bool any = false;
  for (size_t i = 0; i < doc.drivers.size(); i++) {
    const std::optional<DriverRef> to = shape_ref_moved(doc.drivers[i].target, layers, split);
    if (!to) {
      continue;
    }
    any = true;
    if (!driver_find(doc, *to)) {
      Driver both = doc.drivers[i];
      both.target = *to;
      doc.drivers.insert(doc.drivers.begin() + std::ptrdiff_t(i) + 1, std::move(both));
    }
  }
  return any;
}

void drivers_shape_joined(Document &doc, const std::set<uint64_t> &layers, const ShapesJoined::Join &join)
{
  /* (Any setting of a shape's, "shapes[<id>].line_width" too, not only those parse_shape_path knows.) */
  const std::string into = shape_path_start(join.into);
  const auto joined = [&](const DriverRef &ref) { return shape_ref_moved(ref, layers, join); };
  /* (Driven alike, as two parts of one shape split are: one does.) */
  std::erase_if(doc.drivers, [&](const Driver &d) {
    const std::optional<DriverRef> to = joined(d.target);
    const Driver *there = to ? driver_find(doc, *to) : nullptr;
    return there && there->same_setup(d);
  });
  for (Driver &d : doc.drivers) {
    if (const std::optional<DriverRef> to = joined(d.target)) {
      const std::string what = to->path.substr(into.size());
      const bool fill = what == "fill" || what == "has_fill";
      const bool line = what == "line" || what == "has_outline" || what == "line_width";
      if (((fill && join.fill) || (line && join.line)) && !driver_find(doc, *to)) {
        d.target = *to;
      }
    }
    for (DriverVar &v : d.vars) {
      v.source = joined(v.source).value_or(v.source);
    }
  }
}

std::string driver_shape_color_path(uint64_t shape_id, bool fill)
{
  return "shapes[" + std::to_string(shape_id) + "]" + (fill ? ".fill" : ".line");
}

std::string driver_shape_position_path(uint64_t shape_id)
{
  return "shapes[" + std::to_string(shape_id) + "].position";
}

void drivers_copy_for_layers(Document &doc, const std::map<uint64_t, uint64_t> &remap,
                             const std::map<uint64_t, uint64_t> *shapes)
{
  const auto copied = [&](DriverRef &ref) {
    const auto it = remap.find(ref.layer);
    if (it != remap.end()) {
      ref.layer = it->second;
    }
    /* Worked out again on the copy. */
    ref.bone = 0;
    ref.item = 0;
    ref.part = 0;
  };
  /* A shape's: the copy's shape in its place, or false where that isn't in the copy. */
  const auto shape_there = [&](DriverRef &ref) {
    uint64_t id = 0;
    std::string what;
    if (!shapes || !remap.contains(ref.layer) || !parse_shape_path(ref.path, &id, &what)) {
      return true;
    }
    const auto it = shapes->find(id);
    if (it == shapes->end()) {
      return false;
    }
    ref.path = "shapes[" + std::to_string(it->second) + "]" + what;
    return true;
  };
  const size_t n = doc.drivers.size();
  for (size_t i = 0; i < n; i++) {
    if (!remap.contains(doc.drivers[i].target.layer)) {
      continue;
    }
    Driver d = doc.drivers[i];
    if (!shape_there(d.target)) {
      continue;
    }
    copied(d.target);
    for (DriverVar &v : d.vars) {
      /* (A shape left behind is still read where it is.) */
      if (shape_there(v.source)) {
        copied(v.source);
      }
    }
    d.error.clear();
    doc.drivers.push_back(std::move(d));
  }
}

std::vector<Driver> &driver_clipboard()
{
  static std::vector<Driver> clipboard;
  return clipboard;
}

CopiedLayers &driver_clipboard_layers()
{
  static CopiedLayers layers;
  return layers;
}

Driver driver_copying(const DriverRef &source)
{
  Driver d;
  d.type = DriverType::Expression;
  d.expression = "var";
  d.vars.push_back({"var", source});
  return d;
}

/* --- Working them out --------------------------------------------------------------------------- */

/* A channel's limits, as its field has them (a driven value is clamped to its field's range): by
 * the path's last name, the same for a constraint's own Gravity as the document's. */
static void channel_range(const std::string &path, float *r_lo, float *r_hi)
{
  const size_t dot = path.rfind('.');
  const std::string name = dot == std::string::npos ? path : path.substr(dot + 1);
  struct Range {
    const char *name;
    float lo, hi;
  };
  static const Range RANGES[] = {
      {"opacity", 0.0f, 1.0f},        {"visible", 0.0f, 1.0f},      {"influence", 0.0f, 1.0f},
      {"wind_catch", 0.0f, 1.0f},     {"bounce", 0.0f, 0.9f},       {"settle_speed", 0.05f, 20.0f},
      {"push_position", -100.0f, 100.0f}, {"push_rotation", -100.0f, 100.0f},
      {"inertia", 0.0f, 2.0f},        {"stretch", 0.0f, 2.0f},      {"limit", 0.0f, FLT_MAX},
      {"weight", 0.0f, FLT_MAX},      {"gravity", -100.0f, 100.0f}, {"wind", -100.0f, 100.0f},
      {"wind_gusts", 0.0f, 2.0f},     {"wind_gust_speed", 0.05f, 10.0f}, {"wind_turbulence", 0.0f, 2.0f},
      {"reach", -2.0f, 2.0f},         {"strength", 0.0f, 1.0f},     {"smoothing", 0.0f, SHAPE_SMOOTHING_MAX},
      {"amount", 0.0f, FLT_MAX},      {"depth", 1e-4f, FLT_MAX},
  };
  if (path.rfind("joint_patches[", 0) == 0) {
    *r_lo = 0.0f;
    *r_hi = 1.0f;
    return;
  }
  *r_lo = -FLT_MAX;
  *r_hi = FLT_MAX;
  for (const Range &r : RANGES) {
    if (name == r.name) {
      *r_lo = r.lo;
      *r_hi = r.hi;
    }
  }
}

/* A bone's pose channel: 1 its position, 2 its angle, 3 its scale; 0 anything else. */
static int bone_pose_part(const std::string &path)
{
  if (path.rfind("bones[\"", 0) != 0) {
    return 0;
  }
  const size_t end = bone_path_name_end(path, "\"].");
  const std::string rest = end == std::string::npos ? std::string() : path.substr(end + 3);
  return rest == "position" ? 1 : rest == "angle" ? 2 : rest == "scale" ? 3 : 0;
}

/* A bone whose size is driven rests at 1, as the setup frame has it, whatever its file or an edit before the driver
 * said: its drawings stretch with it, and what hangs from it keeps its distance, as with a size posed or keyed. */
static void driven_size_rests(Document &doc, const DriverRef &ref)
{
  Layer *layer = layer_find(doc, ref.layer);
  ChannelRef ch;
  if (!layer || !layer_channel(*layer, ref.path, &ch) || !ch.vector) {
    return;
  }
  for (Bone &b : layer->bones) {
    if (ch.vector == &b.scale_keys) {
      (ref.component == 0 ? b.setup_scale.x : b.setup_scale.y) = 1.0f;
      return;
    }
  }
}

/* A shape's points at their setup pose (no change from it), as evaluated: never an edit. */
static void shape_points_rest(Layer &layer, const std::vector<int> &points)
{
  VectorDrawing &drawing = layer.drawing;
  drawing_changes_from_values(drawing);
  for (const int i : points) {
    MeshPoint &p = drawing.points[size_t(i)];
    p.transform = float2();
    p.pos_keys.last = p.transform;
    p.pos_keys.has_last = true;
    p.pos_keys.from_action_bones = float2();
    p.pos_keys.fix_between = float2();
  }
  drawing_values_from_changes(drawing);
}

/* The same for a point's place and a curve point's handles, their change from the setup too: that one's alone, as
 * putting the whole drawing back could leave the others a hair off, keyed as if they had moved. */
static void drawing_value_applied(VectorDrawing &drawing, const std::string &path)
{
  size_t c = 0, i = 0;
  std::string rest, what;
  if (parse_index(path, "points[", &i, &rest) && rest == "pos") {
    if (i < drawing.points.size()) {
      MeshPoint &p = drawing.points[i];
      p.pos = p.setup_pos + p.transform;
    }
    return;
  }
  for (const bool in : {true, false}) {
    if (parse_index(path, "curves[", &c, &rest) && parse_index(rest, "points[", &i, &what) &&
        what == (in ? "handle_in" : "handle_out") && c < drawing.curves.size() && i < drawing.curves[c].points.size())
    {
      CurvePoint &cp = drawing.curves[c].points[i];
      const float2 setup = in ? cp.setup_in : cp.setup_out, change = in ? cp.change_in : cp.change_out;
      (in ? cp.handle_in : cp.handle_out) = handle_from_change(setup, change, in);
    }
  }
}

/* Some channels hold a stand-in for the value itself: Visibility a number for the `visible` flag, a
 * bone's position and angle its change from the setup pose. A driven stand-in goes into the value at
 * once (the next channel lookup works the stand-in out from the value again). */
static void channel_value_applied(Document &doc, const DriverRef &target)
{
  Layer *layer = layer_find(doc, target.layer);
  if (!layer) {
    return;
  }
  if (target.path == "visible") {
    layer->visible = layer->visible_value > 0.5f;
    return;
  }
  if (target.path.rfind("points[", 0) == 0 || target.path.rfind("curves[", 0) == 0) {
    /* (Not on the setup frame, where a change is none: the edit there stays the driven side's, which goes back.) */
    if (doc.frame_current != 0 && layer->has_drawing() && !layer->is_reference()) {
      drawing_value_applied(layer->drawing, target.path);
    }
    return;
  }
  if (target.path.rfind("bones[\"", 0) != 0) {
    return;
  }
  const size_t end = bone_path_name_end(target.path, "\"].");
  if (end == std::string::npos) {
    return;
  }
  const std::string rest = target.path.substr(end + 3);
  if (rest == "position" || rest == "angle") {
    if (Bone *bone = const_cast<Bone *>(bone_find_by_name(*layer, target.path.substr(7, end - 7)))) {
      bone_values_from_changes(*bone);
    }
  }
}

/* Compiled expressions, by their text (a file has a handful; they're kept for good). */
static const Expression *compiled(const std::string &text, std::string *r_error)
{
  struct Entry {
    Expression expression;
    std::string error;
  };
  static std::map<std::string, Entry> cache;
  /* (Copies of the document are worked out side by side: motion paths' places.) */
  static std::mutex mutex;
  const std::lock_guard lock(mutex);
  auto it = cache.find(text);
  if (it == cache.end()) {
    Entry e;
    expression_compile(text, &e.expression, &e.error);
    it = cache.emplace(text, std::move(e)).first;
  }
  *r_error = it->second.error;
  return it->second.error.empty() ? &it->second.expression : nullptr;
}

static bool driver_value(Document &doc, Driver &d, double *r_value)
{
  if (d.two_way && d.vars.size() == 1) {
    /* The change from rest, scaled: each side keeps its own rest. */
    float source = 0.0f;
    if (!driver_ref_read(doc, d.vars.front().source, &source)) {
      d.error = "Variable '" + d.vars.front().name + "' reads something that's gone";
      return false;
    }
    *r_value = double(d.target_rest) + double(d.flip ? -d.factor : d.factor) * double(source - d.source_rest);
    return true;
  }
  std::vector<double> values;
  values.reserve(d.vars.size());
  for (const DriverVar &v : d.vars) {
    float f = 0.0f;
    if (!driver_ref_read(doc, v.source, &f)) {
      d.error = "Variable '" + v.name + "' reads something that's gone";
      return false;
    }
    values.push_back(double(f));
  }
  double result = 0.0;
  if (d.type == DriverType::Expression) {
    std::string error;
    const Expression *e = compiled(d.expression, &error);
    if (!e) {
      d.error = error;
      return false;
    }
    std::vector<double> named;
    named.reserve(e->names.size());
    /* A name is a variable first (the first of that name), then frame and the constants. */
    for (const std::string &name : e->names) {
      const auto it = std::find_if(d.vars.begin(), d.vars.end(), [&](const DriverVar &v) { return v.name == name; });
      if (it != d.vars.end()) {
        named.push_back(values[size_t(it - d.vars.begin())]);
      }
      else if (name == "frame") {
        named.push_back(double(frame_number(doc.frame_current)));
      }
      else if (name == "pi") {
        named.push_back(3.14159265358979323846);
      }
      else if (name == "e") {
        named.push_back(2.71828182845904523536);
      }
      else if (name == "True" || name == "False") {
        named.push_back(name == "True" ? 1.0 : 0.0);
      }
      else {
        d.error = "No variable called '" + name + "'";
        return false;
      }
    }
    result = expression_run(*e, named);
  }
  else {
    if (values.empty()) {
      d.error = "No variables to combine";
      return false;
    }
    double sum = 0.0, lo = values[0], hi = values[0];
    for (const double v : values) {
      sum += v;
      lo = std::min(lo, v);
      hi = std::max(hi, v);
    }
    result = d.type == DriverType::Sum ? sum : d.type == DriverType::Average ? sum / double(values.size())
                                          : d.type == DriverType::Min      ? lo
                                                                            : hi;
  }
  if (d.remap) {
    const double span = double(d.from_max) - double(d.from_min);
    double t = span != 0.0 ? (result - double(d.from_min)) / span : 0.0;
    if (d.clamp) {
      t = std::clamp(t, 0.0, 1.0);
    }
    result = double(d.to_min) + (double(d.to_max) - double(d.to_min)) * t;
  }
  if (!std::isfinite(result)) {
    d.error = "The result isn't a number (a division by zero?)";
    return false;
  }
  if (std::abs(result) > double(FLT_MAX)) {
    d.error = "The result is too big";
    return false;
  }
  *r_value = result;
  return true;
}

/* --- Following what a path means ------------------------------------------------------------------
 * Paths name bones by name and constraints, modifiers and mask rows by their place, which renaming
 * a bone or removing, adding or moving one of those changes. Each reference keeps the bone's id and the item's uid it last meant, and before
 * the drivers run, a path whose bone was renamed or whose item moved is written to match; one whose
 * bone or item is gone is reported (`false`). */

static uint64_t next_uid()
{
  static uint64_t uid = 0;
  return ++uid;
}

/* `list[index]` in "<prefix>[index].rest" at `at`: follows it to where it is now. */
template<typename T>
static bool follow_item(std::vector<T> &list, DriverRef &ref, uint64_t &item, size_t at, const char *prefix, T **r_item = nullptr)
{
  const size_t open = at + std::strlen(prefix);
  const size_t close = ref.path.find(']', open);
  if (close == std::string::npos) {
    return true;
  }
  const size_t index = size_t(std::strtoull(ref.path.c_str() + open, nullptr, 10));
  if (item == 0) {
    /* First time: what the index names now. */
    if (index < list.size()) {
      if (list[index].uid == 0) {
        list[index].uid = next_uid();
      }
      item = list[index].uid;
      if (r_item) {
        *r_item = &list[index];
      }
    }
    return true;
  }
  for (size_t i = 0; i < list.size(); i++) {
    if (list[i].uid == item) {
      if (r_item) {
        *r_item = &list[i];
      }
      if (i != index) {
        ref.path = ref.path.substr(0, open) + std::to_string(i) + ref.path.substr(close);
      }
      return true;
    }
  }
  return false;
}

/* Brings `ref`'s path up to date (see above). False when what it named is gone. */
static bool ref_follow(Document &doc, DriverRef &ref)
{
  if (ref.layer == 0) {
    return true;
  }
  Layer *layer = layer_find(doc, ref.layer);
  if (!layer) {
    return false;
  }
  std::string &path = ref.path;
  if (path.rfind("bones[\"", 0) == 0) {
    const size_t end = bone_path_name_end(path);
    if (end == std::string::npos) {
      return true;
    }
    Bone *bone = nullptr;
    if (ref.bone != 0) {
      bone = bone_find(*layer, ref.bone);
      if (!bone) {
        return false;
      }
      if (bone->name != path.substr(7, end - 7)) {
        path = "bones[\"" + bone->name + path.substr(end);
      }
    }
    else {
      bone = const_cast<Bone *>(bone_find_by_name(*layer, path.substr(7, end - 7)));
      if (!bone) {
        return true;
      }
      ref.bone = bone->id;
    }
    const size_t at = bone_path_name_end(path, "\"].constraints[");
    return at == std::string::npos || follow_item(bone->constraints, ref, ref.item, at + 3, "constraints[");
  }
  if (path.rfind("modifiers[", 0) == 0) {
    Modifier *m = nullptr;
    if (!follow_item(layer->modifiers, ref, ref.item, 0, "modifiers[", &m)) {
      return false;
    }
    /* And the Boolean target it names in there. */
    const size_t at = path.find("].targets[");
    return !m || at == std::string::npos || follow_item(m->merge_targets, ref, ref.part, at + 2, "targets[");
  }
  if (path.rfind("masks[", 0) == 0) {
    LayerMask *card = nullptr;
    if (!follow_item(layer->masks, ref, ref.item, 0, "masks[", &card)) {
      return false;
    }
    /* And the masking area. */
    const size_t at = path.find("].steps[");
    return !card || at == std::string::npos || follow_item(card->steps, ref, ref.part, at + 2, "steps[");
  }
  if (path.rfind("joint_patches[", 0) == 0) {
    return joint_settings_find(*layer, std::strtoull(path.c_str() + 14, nullptr, 10)) != nullptr;
  }
  return true;
}

/* Every driver's paths followed; drivers whose target is gone (its layer, bone or item deleted) go
 * with it; a variable whose source is gone is marked so it
 * reports (rather than reading whatever took its place). */
void drivers_follow(Document &doc)
{
  std::erase_if(doc.drivers, [&](Driver &d) { return !ref_follow(doc, d.target); });
  for (Driver &d : doc.drivers) {
    for (DriverVar &v : d.vars) {
      if (!ref_follow(doc, v.source) && v.source.path.rfind("(gone) ", 0) != 0) {
        v.source.path = "(gone) " + v.source.path;
      }
    }
  }
}

/* The number `ref` is: a shape's look where the shape shares a material is the material's. */
static DriverRef driver_ref_on_material(Document &doc, const DriverRef &ref)
{
  const std::string &path = ref.path;
  const size_t close = path.find("].");
  if (ref.layer == 0 || path.rfind("shapes[", 0) != 0 || close == std::string::npos) {
    return ref;
  }
  const std::string what = path.substr(close + 2);
  if (what != "fill" && what != "line" && what != "line_width") {
    return ref;
  }
  Layer *layer = layer_find(doc, ref.layer);
  const int s = layer && layer->has_drawing()
                    ? drawing_shape_index(layer->drawing, std::strtoull(path.c_str() + 7, nullptr, 10))
                    : -1;
  const uint64_t material = s >= 0 ? layer->drawing.shapes[size_t(s)].material : 0;
  if (material == 0 || !material_find(doc, material)) {
    return ref;
  }
  return DriverRef{0, "materials[" + std::to_string(material) + "]." + what, ref.component};
}

void drivers_follow_afresh(Document &doc)
{
  const auto afresh = [](DriverRef &ref) { ref.bone = ref.item = ref.part = 0; };
  for (Driver &d : doc.drivers) {
    afresh(d.target);
    for (DriverVar &v : d.vars) {
      afresh(v.source);
    }
  }
}

/* A driver on a shape's look whose shape shares a material drives the material instead (the look is
 * the material's, so every shape sharing it shows it driven), unless the material has that driver
 * already. */
static void drivers_onto_materials(Document &doc)
{
  for (Driver &d : doc.drivers) {
    const DriverRef onto = driver_ref_on_material(doc, d.target);
    if (!(onto == d.target) && !driver_find(doc, onto)) {
      d.target = onto;
    }
  }
}


/* --- Two-way links ---------------------------------------------------------------------------------- */

bool driver_two_way_factor(const Driver &d, float *r_factor, std::string *r_why)
{
  if (d.vars.size() != 1) {
    *r_why = "2-Way Linked needs exactly one variable";
    return false;
  }
  if (d.remap) {
    *r_why = "2-Way Linked works without Remap: a factor does it";
    return false;
  }
  if (d.type != DriverType::Expression) {
    /* One variable: its average, sum, smallest or largest is itself. */
    *r_factor = 1.0f;
    return true;
  }
  std::string e;
  for (const char c : d.expression) {
    if (!std::isspace(static_cast<unsigned char>(c))) {
      e += c;
    }
  }
  const std::string &var = d.vars.front().name;
  float sign = 1.0f;
  if (!e.empty() && e[0] == '-') {
    sign = -1.0f;
    e = e.substr(1);
  }
  const auto number = [](const std::string &s, double *r) {
    char *end = nullptr;
    *r = std::strtod(s.c_str(), &end);
    return !s.empty() && end && *end == '\0';
  };
  double k = 1.0;
  bool ok = false;
  if (e == var) {
    ok = true;
  }
  else if (e.rfind(var + "*", 0) == 0) {
    ok = number(e.substr(var.size() + 1), &k);
  }
  else if (e.rfind(var + "/", 0) == 0) {
    ok = number(e.substr(var.size() + 1), &k) && std::fabs(k) > 1e-12;
    k = ok ? 1.0 / k : k;
  }
  else if (e.size() > var.size() + 1 && e.compare(e.size() - var.size() - 1, var.size() + 1, "*" + var) == 0) {
    ok = number(e.substr(0, e.size() - var.size() - 1), &k);
  }
  if (!ok) {
    *r_why = "2-Way Linked needs an expression like " + var + ", -" + var + " or " + var + " * 0.5, which can run backwards";
    return false;
  }
  if (std::fabs(k) < 1e-9) {
    *r_why = "A factor of 0 can't run backwards";
    return false;
  }
  *r_factor = float(k) * sign;
  return true;
}

/* A field's rest: a bone's pose part at rest (no change from the setup pose, a scale of 1), else its
 * value on frame 0. */
float driver_field_rest(Document &doc, const DriverRef &ref)
{
  if (const int pose = bone_pose_part(ref.path)) {
    return pose == 3 ? 1.0f : 0.0f;
  }
  Layer *layer = layer_find(doc, ref.layer);
  ChannelRef ch;
  if (layer && layer_channel(*layer, ref.path, &ch)) {
    if (ch.scalar && ch.scalar->animated()) {
      return ch.scalar->evaluate(0);
    }
    if (ch.vector && ch.vector->animated() && (ref.component == 0 || ref.component == 1)) {
      const float2 v = ch.vector->evaluate(0);
      return ref.component == 0 ? v.x : v.y;
    }
    /* (A live copy shows its original's of the frame it is on.) */
    if (const std::optional<float2> followed = reference_followed_rest(doc, *layer, ref.path)) {
      return ref.component == 1 ? followed->y : followed->x;
    }
  }
  float value = 0.0f;
  driver_ref_read(doc, ref, &value);
  return value;
}

/* The keys of a field (a component of a two-number channel), as frames and values. */
static std::vector<std::pair<int, float>> field_keys(Document &doc, const DriverRef &ref)
{
  std::vector<std::pair<int, float>> keys;
  Layer *layer = layer_find(doc, ref.layer);
  ChannelRef ch;
  if (!layer || !layer_channel(*layer, ref.path, &ch)) {
    return keys;
  }
  if (ch.scalar) {
    for (const Key<float> &k : ch.scalar->keys) {
      keys.push_back({k.frame, k.value});
    }
  }
  else if (ch.vector && (ref.component == 0 || ref.component == 1)) {
    for (const Key<float2> &k : ch.vector->keys) {
      keys.push_back({k.frame, ref.component == 0 ? k.value.x : k.value.y});
    }
  }
  return keys;
}

/* Sets a field's key at `frame` (a two-number channel's other number as it is there). */
static void field_key_set(Document &doc, const DriverRef &ref, int frame, float value)
{
  Layer *layer = layer_find(doc, ref.layer);
  ChannelRef ch;
  if (!layer || !layer_channel(*layer, ref.path, &ch)) {
    return;
  }
  if (ch.scalar) {
    if (!ch.scalar->animated() && frame != 0) {
      ch.scalar->set_key(0, driver_field_rest(doc, ref));
    }
    ch.scalar->set_key(frame, value);
  }
  else if (ch.vector && (ref.component == 0 || ref.component == 1)) {
    float2 v = ch.vector->animated() ? ch.vector->evaluate(frame) : *ch.vector_value;
    (ref.component == 0 ? v.x : v.y) = value;
    if (!ch.vector->animated() && frame != 0) {
      ch.vector->set_key(0, *ch.vector_value);
    }
    ch.vector->set_key(frame, v);
  }
}

/* A key brought along on a link's side driven, put into the property read as `value`: it plays as it did (its interpolation, hold
 * and timing). A key there already of two numbers, whose other isn't linked with the same place, keeps its own. */
static void field_key_brought(Document &doc, const DriverRef &from, const DriverRef &onto, int frame, float value)
{
  Layer *layer = layer_find(doc, onto.layer), *source = layer_find(doc, from.layer);
  ChannelRef there, here;
  const bool found = layer && source && layer_channel(*layer, onto.path, &there) && layer_channel(*source, from.path, &here);
  bool own = false;
  if (found && there.vector && there.vector->key_at(frame)) {
    const Driver *other = driver_find(doc, DriverRef{from.layer, from.path, 1 - from.component});
    own = !other || !other->two_way || other->vars.size() != 1 || other->vars.front().source.layer != onto.layer ||
          other->vars.front().source.path != onto.path;
  }
  field_key_set(doc, onto, frame, value);
  if (!found || own) {
    return;
  }
  const auto plays_as = [&](auto *channel, const auto *key) {
    if (auto *made = channel && key ? channel->key_at(frame) : nullptr) {
      key_settings_apply(*made, key_settings(*key));
      made->timing = key->timing;
    }
  };
  const auto put = [&](const auto *key) {
    plays_as(there.scalar, key);
    plays_as(there.vector, key);
  };
  here.scalar ? put(std::as_const(*here.scalar).key_at(frame)) : put(std::as_const(*here.vector).key_at(frame));
}

/* A layer's timeline being edited: its bone group's open action, or its own (""), as for all outside that group. */
static std::string timeline_open_of(const Document &doc, uint64_t layer)
{
  if (doc.action.empty()) {
    return {};
  }
  for (const Layer *l = layer_find(doc, layer); l; l = layer_parent(const_cast<Document &>(doc), l->id)) {
    if (l->id == doc.action_layer) {
      return doc.action;
    }
  }
  return {};
}

/* The number of `value` a field is. */
static float component_of(float value, int) { return value; }
static float component_of(const float2 &value, int component) { return component == 1 ? value.y : value.x; }
static void component_set(float &value, int, float to) { value = to; }
static void component_set(float2 &value, int component, float to) { (component == 1 ? value.y : value.x) = to; }

/* One timeline's keys of a field put onto another's, each number through `map` and each key playing as it did (its
 * interpolation, hold and timing); a two-number channel's other number stays as it is there, at `plain` where nothing is
 * keyed. */
template<typename S, typename T, typename Map>
static void keys_carry(const std::vector<Key<S>> &from, int from_component, std::vector<Key<T>> &to, int component, const T &plain,
                       const Map &map)
{
  if (from.empty()) {
    return;
  }
  Channel<T> was;
  if constexpr (!std::is_same_v<T, float>) {
    was.keys = to;
  }
  std::vector<Key<T>> made;
  const auto key_new = [&](int frame, T value) {
    Key<T> k;
    k.frame = frame;
    k.value = value;
    return k;
  };
  const auto was_at = [&](int frame) { return was.keys.empty() ? plain : was.evaluate(frame); };
  if (from.front().frame != 0 && was.keys.empty()) {
    made.push_back(key_new(0, plain));
  }
  size_t old = 0;
  const auto own = [&](Key<T> k) {
    /* A key of the other number's between two of these: this one's number on its way there. */
    Channel<S> way;
    way.keys = from;
    component_set(k.value, component, map(component_of(way.evaluate(k.frame), from_component)));
    if (k.posed) {
      component_set(k.rest, component, map(component_of(from.front().posed ? from.front().rest : from.front().value, from_component)));
    }
    made.push_back(std::move(k));
  };
  for (const Key<S> &k : from) {
    while (old < was.keys.size() && was.keys[old].frame < k.frame) {
      own(was.keys[old++]);
    }
    if (old < was.keys.size() && was.keys[old].frame == k.frame) {
      own(was.keys[old++]);
      continue;
    }
    Key<T> mine = key_new(k.frame, was_at(k.frame));
    component_set(mine.value, component, map(component_of(k.value, from_component)));
    key_settings_apply(mine, key_settings(k));
    mine.timing = k.timing;
    mine.color = k.color;
    if (k.posed) {
      mine.posed = true;
      mine.rest = was_at(k.frame);
      component_set(mine.rest, component, map(component_of(k.rest, from_component)));
    }
    made.push_back(std::move(mine));
  }
  while (old < was.keys.size()) {
    own(was.keys[old++]);
  }
  to = std::move(made);
}

/* Which timelines field_keys_carry goes through. */
enum class CarryTo {
  /* Every one. */
  All,
  /* The open one, and of the others those where the field carried to has no keys. */
  OpenAndEmpty,
  /* Of those that aren't open, the ones where it has none. */
  WaitingEmpty,
};

/* The keys of `from` put onto `to` in the timelines `where` says, each number through `map`. `both`: both numbers of `to`
 * come from there, the other through `map_other`, so none of its own keys stay where they go. */
template<typename Map>
static void field_keys_carry(Document &doc, const DriverRef &from, const DriverRef &to, CarryTo where, const Map &map,
                             bool both = false, const std::function<float(float)> &map_other = {})
{
  Layer *fl = layer_find(doc, from.layer), *tl = layer_find(doc, to.layer);
  ChannelRef fc, tc;
  if (!fl || !tl || !layer_channel(*fl, from.path, &fc) || !layer_channel(*tl, to.path, &tc)) {
    return;
  }
  const std::string from_open = timeline_open_of(doc, from.layer), to_open = timeline_open_of(doc, to.layer);
  const float rest = driver_field_rest(doc, to);
  const auto between = [&](const auto &source, auto &target, auto plain) {
    component_set(plain, to.component, rest);
    const auto carry = [&](const auto &keys, auto &onto) {
      if (both) {
        onto.clear();
      }
      keys_carry(keys, from.component, onto, to.component, plain, map);
      if (both) {
        keys_carry(keys, 1 - from.component, onto, 1 - to.component, plain, map_other);
      }
    };
    std::set<std::string> names{from_open, to_open};
    for (const auto &[name, keys] : source.actions) {
      names.insert(name);
    }
    const auto keys_of = [&](const std::string &name) {
      if (name == from_open) {
        return source.keys;
      }
      const auto it = source.actions.find(name);
      return it != source.actions.end() ? it->second : std::decay_t<decltype(source.keys)>();
    };
    for (const std::string &name : names) {
      const auto keys = keys_of(name);
      if (keys.empty()) {
        continue;
      }
      if (name == to_open) {
        if (where != CarryTo::WaitingEmpty) {
          carry(keys, target.keys);
        }
      }
      else if (const auto it = target.actions.find(name);
               where == CarryTo::All || it == target.actions.end() || it->second.empty())
      {
        auto &waiting = target.actions[name];
        carry(keys, waiting);
        /* (One not open keeps no key on frame 0 but a pose of its own: the setup is shared.) */
        if (!name.empty()) {
          std::erase_if(waiting, [](const auto &k) { return k.frame == 0 && !k.posed; });
        }
      }
    }
    channel_keys_changed();
  };
  if (fc.scalar && tc.scalar) {
    between(*fc.scalar, *tc.scalar, 0.0f);
  }
  else if (fc.scalar && tc.vector) {
    between(*fc.scalar, *tc.vector, *tc.vector_value);
  }
  else if (fc.vector && tc.scalar) {
    between(*fc.vector, *tc.scalar, 0.0f);
  }
  else if (fc.vector && tc.vector) {
    between(*fc.vector, *tc.vector, *tc.vector_value);
  }
}

/* Whether one number of a two-number channel is `rest` in all of these keys. */
static bool component_still(const std::vector<Key<float2>> &keys, int component, float rest)
{
  return std::all_of(keys.begin(), keys.end(), [&](const Key<float2> &k) {
    return component_of(k.value, component) == rest && (!k.posed || component_of(k.rest, component) == rest);
  });
}

/* Drops a field's keys: a two-number channel's only when every number of it is two-way linked, or its other number never
 * moves (its keys would go too). */
static int field_keys_clear(Document &doc, const DriverRef &ref, bool waiting = false)
{
  Layer *layer = layer_find(doc, ref.layer);
  ChannelRef ch;
  if (!layer || !layer_channel(*layer, ref.path, &ch)) {
    return 0;
  }
  /* (`waiting`: those of the timelines that aren't open instead.) */
  const auto clear = [waiting](auto &channel) {
    int n = 0;
    if (waiting) {
      for (const auto &[name, keys] : channel.actions) {
        n += int(keys.size());
      }
      if (n > 0) {
        channel.actions.clear();
        channel_keys_changed();
      }
      return n;
    }
    n = int(channel.keys.size());
    channel.keys.clear();
    return n;
  };
  if (ch.scalar) {
    return clear(*ch.scalar);
  }
  if (ch.vector) {
    DriverRef other = ref;
    other.component = ref.component == 0 ? 1 : 0;
    const Driver *od = driver_find(doc, other);
    if (!od || !od->two_way) {
      const float rest = driver_field_rest(doc, other);
      const bool still = component_still(ch.vector->keys, other.component, rest) &&
                         std::all_of(ch.vector->actions.begin(), ch.vector->actions.end(), [&](const auto &waiting) {
                           return component_still(waiting.second, other.component, rest);
                         });
      if (!still) {
        return 0;
      }
    }
    return clear(*ch.vector);
  }
  return 0;
}

static float link_factor(const Driver &d)
{
  return d.flip ? -d.factor : d.factor;
}

int driver_two_way_role(Document &doc, const DriverRef &ref)
{
  for (const Driver &d : doc.drivers) {
    if (!d.two_way || d.vars.size() != 1) {
      continue;
    }
    if (d.target == ref) {
      return 1;
    }
    if (d.vars.front().source == ref) {
      return 2;
    }
  }
  return 0;
}

int driver_two_way_drop_count(Document &doc, const Driver &d, bool keep_target)
{
  if (d.vars.size() != 1) {
    return 0;
  }
  return int(field_keys(doc, keep_target ? d.vars.front().source : d.target).size());
}

/* The action bone action named after the bone a field poses, or "". */
static std::string action_bone_action_of(Document &doc, const DriverRef &ref)
{
  if (!bone_pose_part(ref.path)) {
    return "";
  }
  const Layer *layer = layer_find(doc, ref.layer);
  const size_t end = bone_path_name_end(ref.path, "\"].");
  if (!layer || end == std::string::npos) {
    return "";
  }
  const std::string bone = ref.path.substr(7, end - 7);
  for (const std::string &action : layer->actions) {
    if (action == bone) {
      return action;
    }
  }
  return "";
}

/* Whether action `action` keys field `ref` (its channel holds keys under that name, or those it plays while it is open). */
static bool action_keys_field(Document &doc, const std::string &action, const DriverRef &ref)
{
  Layer *layer = layer_find(doc, ref.layer);
  ChannelRef ch;
  if (action.empty() || !layer || !layer_channel(*layer, ref.path, &ch)) {
    return false;
  }
  if (action == timeline_open_of(doc, ref.layer)) {
    return ch.scalar ? ch.scalar->animated() : ch.vector && ch.vector->animated();
  }
  if (ch.scalar) {
    const auto it = ch.scalar->actions.find(action);
    return it != ch.scalar->actions.end() && !it->second.empty();
  }
  if (ch.vector) {
    const auto it = ch.vector->actions.find(action);
    return it != ch.vector->actions.end() && !it->second.empty();
  }
  return false;
}

bool driver_two_way_link(Document &doc, Driver &d, std::string *r_why)
{
  float factor = 1.0f;
  if (!driver_two_way_factor(d, &factor, r_why)) {
    return false;
  }
  const DriverRef source = d.vars.front().source;
  Slot ts, ss;
  if (!slot_find(doc, d.target, &ts) || !ts.last || !slot_find(doc, source, &ss) || !ss.last) {
    *r_why = "2-Way Linked works between two keyable numbers (a channel), not a shape's colour or a setting";
    return false;
  }
  if (source == d.target) {
    *r_why = "It reads itself";
    return false;
  }
  /* One group each: the side read can't be driven by another link, the driven side can't be read by one. */
  for (const Driver &o : doc.drivers) {
    if (&o == &d || !o.two_way || o.vars.size() != 1) {
      continue;
    }
    if (o.target == source) {
      *r_why = driver_ref_label(doc, source) + " is linked already, to " + driver_ref_label(doc, o.vars.front().source) +
               ": link to that instead";
      return false;
    }
    if (o.vars.front().source == d.target) {
      *r_why = driver_ref_label(doc, d.target) + " is read by another link already: a property is in one group only";
      return false;
    }
  }
  /* A loop through an action bone action: an action bone linked with something its own action moves. (Its own keys in there
   * would be the other side's.) */
  const std::string source_action = action_bone_action_of(doc, source);
  const std::string target_action = action_bone_action_of(doc, d.target);
  if (action_keys_field(doc, source_action, d.target) || action_keys_field(doc, target_action, source) ||
      action_keys_field(doc, target_action, d.target))
  {
    *r_why = "An action bone and something its own action moves would move each other round in a loop";
    return false;
  }
  d.factor = std::fabs(factor);
  d.flip = factor < 0.0f;
  d.expression = d.vars.front().name;
  d.type = DriverType::Expression;
  d.source_rest = driver_field_rest(doc, source);
  /* The driven side's own rest: a bone's pose at rest, its frame-0 key, or else what it was before it
   * was driven (kept when the driver was made: driving overwrites the value itself). */
  Layer *target_layer = layer_find(doc, d.target.layer);
  ChannelRef tch;
  const bool target_keyed = target_layer && layer_channel(*target_layer, d.target.path, &tch) &&
                            ((tch.scalar && tch.scalar->animated()) || (tch.vector && tch.vector->animated()));
  if (bone_pose_part(d.target.path) || target_keyed || !d.rest_captured) {
    d.target_rest = driver_field_rest(doc, d.target);
  }
  d.two_way = true;
  return true;
}

int driver_two_way_keys_join(Document &doc, const std::vector<DriverRef> &linked, bool keep_target)
{
  int dropped = 0;
  std::vector<DriverRef> done;
  for (const DriverRef &target : linked) {
    const Driver *d = driver_find(doc, target);
    if (!d || !d->two_way || std::find(done.begin(), done.end(), target) != done.end()) {
      continue;
    }
    /* The open timeline's keys go over only where they are the ones to keep; in the others, those of the side read stay,
     * and where it has none it takes the driven side's: one side's motion in each, never the two mixed. */
    const bool open = keep_target && !field_keys(doc, target).empty();
    const CarryTo where = open ? CarryTo::OpenAndEmpty : CarryTo::WaitingEmpty;
    const DriverRef source = d->vars.front().source;
    const auto map_of = [](const Driver &link) {
      return [source_rest = link.source_rest, target_rest = link.target_rest, k = link_factor(link)](float value) {
        return source_rest + (value - target_rest) / k;
      };
    };
    /* The other number of a two-number channel, linked with it to the other number of the same one: the two go together. */
    DriverRef other = target;
    other.component = 1 - target.component;
    DriverRef other_source = source;
    other_source.component = 1 - source.component;
    const Driver *o = target.component >= 0 && std::find(linked.begin(), linked.end(), other) != linked.end() ?
                          driver_find(doc, other) :
                          nullptr;
    const bool both = o && o->two_way && source.component >= 0 && o->vars.front().source == other_source;
    dropped += open ? int(field_keys(doc, source).size()) : 0;
    if (Layer *sl = open ? layer_find(doc, source.layer) : nullptr; sl) {
      ChannelRef ch;
      if (layer_channel(*sl, source.path, &ch) && ch.scalar) {
        ch.scalar->keys.clear();
      }
    }
    if (both) {
      field_keys_carry(doc, target, source, where, map_of(*d), true, map_of(*o));
      done.push_back(other);
    }
    else {
      field_keys_carry(doc, target, source, where, map_of(*d));
    }
  }
  for (const DriverRef &target : linked) {
    dropped += field_keys_clear(doc, target);
    field_keys_clear(doc, target, true);
  }
  return dropped;
}

/* One number of a two-number channel, linked alone, in the timelines the side read has no keys in: held where it rests, as
 * it showed. (Its own keys from before the link are in there yet, with the other number's.) */
static void field_rest_where_still(Document &doc, const Driver &d)
{
  const DriverRef &source = d.vars.front().source;
  Layer *sl = layer_find(doc, source.layer), *tl = layer_find(doc, d.target.layer);
  ChannelRef sc, tc;
  if (!sl || !tl || !layer_channel(*sl, source.path, &sc) || !layer_channel(*tl, d.target.path, &tc) || !tc.vector) {
    return;
  }
  /* What the link gives it there: the side read may rest elsewhere than as they were linked. */
  const float held = d.target_rest + link_factor(d) * (driver_field_rest(doc, source) - d.source_rest);
  const std::string source_open = timeline_open_of(doc, source.layer);
  const auto moves = [&](const std::string &name) {
    const auto keyed = [&](const auto &channel) {
      if (name == source_open) {
        return !channel.keys.empty();
      }
      const auto it = channel.actions.find(name);
      return it != channel.actions.end() && !it->second.empty();
    };
    return sc.scalar ? keyed(*sc.scalar) : keyed(*sc.vector);
  };
  const auto rest = [&](const std::string &name, std::vector<Key<float2>> &keys) {
    if (moves(name)) {
      return;
    }
    for (Key<float2> &k : keys) {
      component_set(k.value, d.target.component, held);
      if (k.posed) {
        component_set(k.rest, d.target.component, held);
      }
    }
  };
  rest(timeline_open_of(doc, d.target.layer), tc.vector->keys);
  std::vector<std::string> names;
  for (const auto &[name, keys] : tc.vector->actions) {
    names.push_back(name);
  }
  for (const std::string &name : names) {
    rest(name, tc.vector->actions[name]);
  }
  channel_keys_changed();
}

void driver_two_way_bake(Document &doc, const Driver &d)
{
  if (!d.two_way || d.vars.size() != 1) {
    return;
  }
  const float k = link_factor(d);
  field_rest_where_still(doc, d);
  field_keys_carry(doc, d.vars.front().source, d.target, CarryTo::All,
                   [&](float value) { return d.target_rest + k * (value - d.source_rest); });
}

void driver_target_let_go(Document &doc, const DriverRef &target)
{
  const int pose = bone_pose_part(target.path);
  Layer *layer = pose != 0 && doc.frame_current != 0 ? layer_find(doc, target.layer) : nullptr;
  ChannelRef ch;
  Slot slot;
  if (!layer || !layer_channel(*layer, target.path, &ch) || (ch.scalar ? ch.scalar->animated() : ch.vector->animated()) ||
      !slot_find(doc, target, &slot) || !slot.last)
  {
    return;
  }
  const float rest = pose == 3 ? 1.0f : 0.0f;
  *slot.last = rest;
  *slot.has_last = true;
  if (!doc.auto_key) {
    *slot.value = rest;
    channel_value_applied(doc, target);
  }
}

bool driver_two_way_keys_home(Document &doc, uint64_t &layer, std::string &path)
{
  const int size = driver_ref_size(doc, layer, path);
  if (size != 1 && size != 2) {
    return false;
  }
  const DriverRef *home = nullptr;
  for (int c = 0; c < size; c++) {
    const Driver *d = driver_find(doc, {layer, path, size == 1 ? -1 : c});
    if (!d || !d->two_way || d->vars.size() != 1) {
      return false;
    }
    const DriverRef &source = d->vars.front().source;
    if (home && (home->layer != source.layer || home->path != source.path)) {
      return false;
    }
    home = &source;
  }
  const DriverRef to = *home;
  layer = to.layer;
  path = to.path;
  return true;
}

int fields_key_state(Document &doc, Layer &layer, const std::vector<std::string> &paths)
{
  if (paths.size() == 1 && !doc.drivers.empty()) {
    uint64_t id = layer.id;
    std::string path = paths.front();
    if (driver_two_way_keys_home(doc, id, path)) {
      if (Layer *home = layer_find(doc, id)) {
        return layer_key_state(*home, {path}, doc.frame_current);
      }
    }
  }
  return layer_key_state(layer, paths, doc.frame_current);
}

/* Whether a link's driven property has no keys of its own to play: a two-number one's only where both are linked. */
static bool two_way_keys_elsewhere(Document &doc, const Driver &d)
{
  if (!d.two_way || d.vars.size() != 1) {
    return false;
  }
  if (d.target.component != 0 && d.target.component != 1) {
    return true;
  }
  DriverRef other = d.target;
  other.component = 1 - other.component;
  const Driver *o = driver_find(doc, other);
  return o && o->two_way && o->vars.size() == 1;
}

/* The key on `frame` of the two-number channel one number of which is `ref`. */
static const Key<float2> *half_key(Document &doc, const DriverRef &ref, int frame)
{
  Layer *layer = layer_find(doc, ref.layer);
  ChannelRef ch;
  return layer && layer_channel(*layer, ref.path, &ch) && ch.vector ? ch.vector->key_at(frame) : nullptr;
}

/* Whether `ref` was changed on `frame`, the one shown, with no key made of it: that number, not the channel's other. */
static bool unkeyed_edit_of(Document &doc, const DriverRef &ref, int frame)
{
  Layer *layer = layer_find(doc, ref.layer);
  ChannelRef ch;
  if (!layer || !layer_channel(*layer, ref.path, &ch)) {
    return false;
  }
  if (ch.scalar) {
    const float own = *ch.scalar_value - ch.scalar->from_action_bones - ch.scalar->fix_between;
    return ch.scalar->unkeyed_edit.on && std::fabs(own - ch.scalar->evaluate(frame)) > 1e-6f;
  }
  const float2 off =
      *ch.vector_value - ch.vector->from_action_bones - ch.vector->fix_between - ch.vector->evaluate(frame);
  return ch.vector->unkeyed_edit.on && std::fabs(ref.component == 1 ? off.y : off.x) > 1e-6f;
}

/* A link's side read keyed on the frame shown as its own key button would: what shows, without what the actions add to
 * it. */
static void side_read_key_shown(Document &doc, const DriverRef &source)
{
  Layer *layer = layer_find(doc, source.layer);
  ChannelRef ch;
  if (!layer || !layer_channel(*layer, source.path, &ch)) {
    return;
  }
  if (ch.scalar && !ch.scalar->animated() && bone_pose_part(source.path)) {
    ch.scalar->set_key(0, driver_field_rest(doc, source));
  }
  layer_toggle_keys(*layer, {source.path}, doc.frame_current, 1);
}

std::string driver_two_way_halves_start(Document &doc, uint64_t layer, const std::vector<std::string> *paths)
{
  std::string names;
  if (doc.frame_current == 0) {
    return names;
  }
  for (const Driver &d : doc.drivers) {
    if (!d.two_way || d.vars.size() != 1 || d.target.layer != layer || two_way_keys_elsewhere(doc, d) ||
        (paths && std::find(paths->begin(), paths->end(), d.target.path) == paths->end()) ||
        !half_key(doc, d.target, doc.frame_current))
    {
      continue;
    }
    const DriverRef source = d.vars.front().source;
    Layer *read = layer_find(doc, source.layer);
    ChannelRef ch;
    if (!read || !layer_channel(*read, source.path, &ch) || !layer_keys_editable(doc, source.layer) ||
        (ch.scalar ? ch.scalar->animated() : ch.vector->animated()))
    {
      continue;
    }
    side_read_key_shown(doc, source);
    names += (names.empty() ? "" : ", ") + driver_ref_label(doc, source);
  }
  return names;
}

TwoWayKeys::TwoWayKeys(const Document &doc)
{
  Document &d = const_cast<Document &>(doc);
  action_ = doc.action;
  action_layer_ = doc.action_layer;
  for (const Driver &driver : d.drivers) {
    if (two_way_keys_elsewhere(d, driver) && field_keys(d, driver.target).empty()) {
      unkeyed_.push_back(driver.target);
    }
    else if (driver.two_way && driver.vars.size() == 1 && !doc.auto_key && !two_way_keys_elsewhere(d, driver)) {
      const Key<float2> *key = half_key(d, driver.target, doc.frame_current);
      halves_.push_back({driver.target, key != nullptr, key ? key->value : float2()});
    }
  }
  frame_ = doc.frame_current;
}

void TwoWayKeys::finish(Document &doc) const
{
  if (doc.action != action_ || doc.action_layer != action_layer_) {
    /* Another timeline opened: what the driven side has there (an older file's, from before it was linked) was there
     * already, not keyed now. */
    return;
  }
  std::vector<DriverRef> moved;
  for (const DriverRef &target : unkeyed_) {
    const Driver *d = driver_find(doc, target);
    if (!d || !two_way_keys_elsewhere(doc, *d)) {
      continue;
    }
    const std::vector<std::pair<int, float>> keys = field_keys(doc, target);
    Slot ts, ss;
    const DriverRef source = d->vars.front().source;
    const float k = link_factor(*d);
    if (keys.empty() || std::fabs(k) < 1e-9f || !slot_find(doc, target, &ts) || !slot_find(doc, source, &ss)) {
      continue;
    }
    if (!layer_keys_editable(doc, source.layer)) {
      /* Outside the open action's bone layer: its keys are another timeline's, where this edit isn't. */
      moved.push_back(target);
      continue;
    }
    Layer *driven = layer_find(doc, target.layer);
    ChannelRef own;
    const bool posed = driven && layer_channel(*driven, target.path, &own) &&
                       (own.scalar ? own.scalar->posed() : own.vector->posed());
    for (const auto &[on, value] : keys) {
      /* Frame 0's is the setup's, but keyed in Pose the pose there. */
      const int frame = on == 0 && posed ? FRAME_POSE : on;
      if (frame == 0) {
        continue;
      }
      Layer *layer = layer_find(doc, source.layer);
      ChannelRef ch;
      if (value != *ts.value) {
        /* A value brought along (pasted). */
        field_key_brought(doc, target, source, frame, d->source_rest + (value - d->target_rest) / k);
        continue;
      }
      if (frame == doc.frame_current && layer && layer_channel(*layer, source.path, &ch)) {
        side_read_key_shown(doc, source);
        continue;
      }
      /* On another frame, what the link's keys give. */
      float held = *ss.value;
      if (layer && layer_channel(*layer, source.path, &ch)) {
        if (ch.scalar && ch.scalar->animated()) {
          held = ch.scalar->evaluate(frame);
        }
        else if (ch.vector && ch.vector->animated()) {
          const float2 v = ch.vector->evaluate(frame);
          held = source.component == 0 ? v.x : v.y;
        }
      }
      field_key_set(doc, source, frame, held);
    }
    moved.push_back(target);
  }
  for (const DriverRef &target : moved) {
    field_keys_clear(doc, target);
  }
  /* One number linked alone, just keyed as it shows: its key there plays nothing, so an edit of it not keyed yet goes
   * into the side read's, and would be gone on the next frame otherwise. Nothing edited, nothing to key there. */
  if (doc.frame_current != frame_ || frame_ == 0) {
    return;
  }
  for (const Half &half : halves_) {
    const Driver *d = driver_find(doc, half.target);
    if (!d || !d->two_way || two_way_keys_elsewhere(doc, *d)) {
      continue;
    }
    const Key<float2> *key = half_key(doc, half.target, frame_);
    if (!key || (half.keyed && key->value == half.value)) {
      continue;
    }
    const float keyed = half.target.component == 0 ? key->value.x : key->value.y;
    const DriverRef source = d->vars.front().source;
    Slot ts;
    if (slot_find(doc, half.target, &ts) && std::fabs(keyed - *ts.value) <= 1e-6f &&
        unkeyed_edit_of(doc, source, frame_))
    {
      side_read_key_shown(doc, source);
    }
  }
}

std::string driver_two_way_pasted(Document &doc, const std::vector<PastedChannel> &pasted)
{
  std::string from, onto;
  int links = 0;
  for (const PastedChannel &on : pasted) {
    for (const int part : {-1, 0, 1}) {
      const Driver *d = driver_find(doc, DriverRef{on.layer, on.path, part});
      if ((part >= 0 && (on.by_link >> part & 1)) || !d || !d->two_way || d->vars.size() != 1) {
        continue;
      }
      /* (Linked whole, its keys go there as with any edit, TwoWayKeys: here only so that one worth what shows now goes too.) */
      const bool whole = two_way_keys_elsewhere(doc, *d);
      const DriverRef source = d->vars.front().source;
      Layer *layer = layer_find(doc, on.layer), *read = layer_find(doc, source.layer);
      ChannelRef ch, there;
      const float k = link_factor(*d);
      /* (Timelines of their own: what is pasted in an action isn't put into the keys of a layer outside it.) */
      if (std::fabs(k) < 1e-9f || !layer || !read || !layer_channel(*layer, on.path, &ch) || (!ch.vector && !whole) ||
          !layer_channel(*read, source.path, &there) || timeline_open_of(doc, on.layer) != timeline_open_of(doc, source.layer))
      {
        continue;
      }
      /* The keys pasted onto the property read itself stay as pasted. */
      const auto pasted_there = [&](int frame) {
        if (std::none_of(pasted.begin(), pasted.end(),
                         [&](const PastedChannel &p) { return p.layer == source.layer && p.path == source.path; }))
        {
          return false;
        }
        const auto picked = [&](const auto *channel) {
          const auto *key = channel ? channel->key_at(frame) : nullptr;
          return key && key->selected;
        };
        return picked(there.vector) || picked(there.scalar);
      };
      std::vector<std::pair<int, float>> brought;
      bool older = false;
      const auto gather = [&](const auto &keys) {
        for (const auto &key : keys) {
          if (key.selected && key.frame != 0) {
            brought.push_back({key.frame, component_of(key.value, part)});
          }
          older = older || (!key.selected && key.frame != 0);
        }
      };
      ch.scalar ? gather(ch.scalar->keys) : gather(ch.vector->keys);
      if (whole && older) {
        /* Keys of an older file's, from before it was linked: left as they are. */
        continue;
      }
      bool went = false;
      for (const auto &[frame, shown] : brought) {
        if (pasted_there(frame)) {
          continue;
        }
        const float value = d->source_rest + (shown - d->target_rest) / k;
        field_key_brought(doc, DriverRef{on.layer, on.path, part}, source, frame,
                          source.path == "opacity" ? std::clamp(value, 0.0f, 1.0f) : value);
        went = !whole;
      }
      if (went) {
        links++;
        from = driver_ref_label(doc, d->target);
        onto = driver_ref_label(doc, source);
      }
    }
  }
  return links == 0 ? "" :
         links == 1 ? "What was pasted into " + from + " went to " + onto + ", which it is 2-Way Linked with" :
                      "What was pasted into " + std::to_string(links) + " linked numbers went to what they are 2-Way Linked with";
}

/* An edit made to the driven side of a two-way link (its value no longer what the link last gave it)
 * goes back into the side read, so the link then gives it the edit: either side can be edited, and the
 * keys stay the variable's. Not on the setup frame for a bone's pose (editing there sets the rest). */
static void two_way_edits_back(Document &doc)
{
  const bool setup = doc.frame_current == 0;
  for (Driver &d : doc.drivers) {
    if (!d.two_way || d.vars.size() != 1 || (setup && bone_pose_part(d.target.path))) {
      continue;
    }
    if (Layer *layer = d.target.path == "visible" ? layer_find(doc, d.target.layer) : nullptr;
        layer && layer->visible != (layer->visible_value > 0.5f))
    {
      /* The eye itself was clicked: the number beside it follows. */
      layer->visible_value = layer->visible ? 1.0f : 0.0f;
    }
    Slot ts;
    if (!slot_find(doc, d.target, &ts) || !ts.last || !*ts.has_last || std::fabs(*ts.value - *ts.last) <= 1e-6f) {
      continue;
    }
    const float k = link_factor(d);
    Slot ss;
    if (std::fabs(k) < 1e-9f || !slot_find(doc, d.vars.front().source, &ss)) {
      continue;
    }
    float back = d.source_rest + (*ts.value - d.target_rest) / k;
    if (d.vars.front().source.path == "opacity") {
      /* As far as it goes: past it, what shows would be another once saved and opened. */
      back = std::clamp(back, 0.0f, 1.0f);
    }
    *ss.value = back;
    channel_value_applied(doc, d.vars.front().source);
  }
}

bool drivers_evaluate(Document &doc)
{
  std::vector<Driver> &drivers = doc.drivers;
  if (drivers.empty()) {
    return false;
  }
  drivers_follow(doc);
  if (drivers.empty()) {
    return false;
  }
  drivers_onto_materials(doc);
  two_way_edits_back(doc);
  /* Each after the drivers whose numbers it reads; a loop stops the drivers in it. */
  const size_t n = drivers.size();
  std::vector<int> state(n, 0);
  std::vector<size_t> order;
  order.reserve(n);
  std::vector<bool> looped(n, false);
  const auto visit = [&](auto &&self, size_t i) -> bool {
    if (state[i] == 2) {
      return true;
    }
    if (state[i] == 1) {
      looped[i] = true;
      return false;
    }
    state[i] = 1;
    bool ok = true;
    for (const DriverVar &v : drivers[i].vars) {
      const DriverRef source = driver_ref_on_material(doc, v.source);
      for (size_t j = 0; j < n; j++) {
        if ((drivers[j].target == v.source || drivers[j].target == source) && !self(self, j)) {
          looped[i] = true;
          ok = false;
        }
      }
    }
    state[i] = 2;
    order.push_back(i);
    return ok;
  };
  for (size_t i = 0; i < n; i++) {
    visit(visit, i);
  }
  bool simulation = false;
  bool posed = false;
  for (const size_t i : order) {
    Driver &d = drivers[i];
    d.error.clear();
    if (looped[i]) {
      d.error = "Loop: it depends on its own value";
      continue;
    }
    /* The setup frame (0) is the rig at rest, as constraints leave it: drivers don't pose bones or move
     * shapes there (it would become the setup pose, and every visit add to it again). */
    const bool setup = doc.frame_current == 0;
    Layer *shape_layer = nullptr;
    std::vector<int> points;
    if (shape_position(doc, d.target.layer, d.target.path, &shape_layer, &points)) {
      double value = 0.0;
      if (setup) {
        shape_points_rest(*shape_layer, points);
      }
      else if ((d.target.component == 0 || d.target.component == 1) && driver_value(doc, d, &value)) {
        shape_position_set(doc, *shape_layer, points, d.target.component, float(value));
      }
      continue;
    }
    Slot slot;
    if (!slot_find(doc, d.target, &slot)) {
      const Setting setting = setting_find(doc, d.target.layer, d.target.path);
      const int part = std::max(d.target.component, 0);
      if (!setting.get || part >= setting.size) {
        d.error = "What it drives is gone";
        continue;
      }
      double value = 0.0;
      if (driver_value(doc, d, &value)) {
        setting.set(part, float(value));
      }
      continue;
    }
    const int pose = bone_pose_part(d.target.path);
    if (setup && (pose == 1 || pose == 2) && slot.last && *slot.has_last && std::fabs(*slot.value - *slot.last) > 1e-6f) {
      /* A bone moved or turned at rest: an edit of the setup, taken into it as any bone's is. */
      posed = true;
      continue;
    }
    double value = 0.0;
    if (setup && pose != 0) {
      /* At rest: no change from the setup pose, a scale of 1. */
      value = pose == 3 ? 1.0 : 0.0;
    }
    else if (!driver_value(doc, d, &value)) {
      continue;
    }
    /* (An action's Frame poses what the action moves.) */
    posed = posed || pose != 0 || d.target.path.rfind("actions[", 0) == 0;
    float v = float(value);
    if (shape_color(doc, d.target.layer, d.target.path)) {
      v = std::clamp(v, 0.0f, 1.0f);
    }
    else {
      float lo = 0.0f, hi = 0.0f;
      channel_range(d.target.path, &lo, &hi);
      v = std::clamp(v, lo, hi);
    }
    *slot.value = v;
    if (slot.last) {
      /* Recorded as evaluated, with nothing of action bone actions in it: never an edit, never keyed. */
      *slot.from_action_bones = 0.0f;
      *slot.last = v;
      *slot.has_last = true;
    }
    if (pose == 3) {
      driven_size_rests(doc, d.target);
    }
    channel_value_applied(doc, d.target);
    simulation = simulation || d.target.layer == SIMULATION_LAYER_ID;
  }
  if (simulation) {
    simulation_values_out(doc);
  }
  return posed;
}

}  // namespace oanim
