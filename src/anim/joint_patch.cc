#include "anim/joint_patch.hh"

#include <algorithm>
#include <cmath>
#include <cstdlib>
#include <optional>
#include <set>

#include "anim/deform.hh"
#include "anim/draw_order.hh"
#include "anim/line_align.hh"
#include "anim/symmetrize_keys.hh"
#include "data/bones.hh"
#include "data/document.hh"
#include "data/fill_area.hh"
#include "data/ink_stroke.hh"
#include "data/layer.hh"
#include "data/vector.hh"

namespace oanim {

JointPatch *joint_patch_find(Document &doc, uint64_t id)
{
  for (JointPatch &p : doc.joint_patches) {
    if (p.id == id) {
      return &p;
    }
  }
  return nullptr;
}

JointPatch *joint_patch_between(Document &doc, uint64_t a, uint64_t b)
{
  for (JointPatch &p : doc.joint_patches) {
    if ((p.a == a && p.b == b) || (p.a == b && p.b == a)) {
      return &p;
    }
  }
  return nullptr;
}

/* The layer in `group` that is a live copy of `source`, but for `not_this`. */
static const Layer *copy_within(const Layer &group, uint64_t source, uint64_t not_this)
{
  for (const Layer &l : group.children) {
    if (l.reference_source == source && l.id != not_this) {
      return &l;
    }
    if (const Layer *found = copy_within(l, source, not_this)) {
      return found;
    }
  }
  return nullptr;
}

std::vector<JointPair> joint_pairs(const Document &doc, const Layer &layer)
{
  std::vector<JointPair> pairs;
  for (const JointPatch &p : doc.joint_patches) {
    const Layer *other = p.a == layer.id ? layer_find(doc, p.b) : p.b == layer.id ? layer_find(doc, p.a) : nullptr;
    if (other) {
      pairs.push_back({&p, other, p.shape != 0 ? layer_find(doc, p.shape) : nullptr});
    }
  }
  if (!layer.is_reference()) {
    return pairs;
  }
  const size_t own = pairs.size();
  for (const JointPatch &p : doc.joint_patches) {
    if (p.a != layer.reference_source && p.b != layer.reference_source) {
      continue;
    }
    const uint64_t with = p.a == layer.reference_source ? p.b : p.a;
    /* The nearest copied group round it with the other's copy in it. (Layers copied by themselves are no pair.) */
    const Layer *around = layer_parent(doc, layer.id), *other = nullptr;
    for (; around && around->is_reference(); around = layer_parent(doc, around->id)) {
      if ((other = copy_within(*around, with, layer.id))) {
        break;
      }
    }
    if (!other || std::any_of(pairs.begin(), pairs.begin() + std::ptrdiff_t(own), [&](const JointPair &o) { return o.other == other; })) {
      continue;
    }
    JointPair pair{&p, other, nullptr, false, around};
    for (const Layer *g = around; p.shape != 0 && !pair.shape && g && g->is_reference(); g = layer_parent(doc, g->id)) {
      pair.shape = copy_within(*g, p.shape, 0);
    }
    if (!pair.shape && p.shape != 0) {
      pair.shape = layer_find(doc, p.shape);
      pair.shape_across = pair.shape != nullptr;
    }
    pairs.push_back(pair);
  }
  return pairs;
}

/* Where what goes with a copied group's original is by the copy (`first`: on the setup frame). */
static Transform2D copied_across(const Document &doc, const Layer &around, bool first)
{
  const auto place = [&](uint64_t id) { return first ? layer_first_world_transform(doc, id) : layer_world_transform(doc, id); };
  return place(around.id) * place(around.reference_source).inverted();
}

const char *joint_patch_refused(const Layer &a, const Layer &b)
{
  if (a.id == b.id) {
    return "A Joint Patch takes two layers";
  }
  if (!a.has_shapes() || !b.has_shapes() || a.is_gradient() || b.is_gradient()) {
    return "A Joint Patch joins two vector layers";
  }
  return nullptr;
}

uint64_t joint_patch_front(const Document &doc, const JointPatch &patch)
{
  return joint_front(doc, patch.a, patch.b);
}

uint64_t joint_front(const Document &doc, uint64_t a, uint64_t b)
{
  if (!layer_find(doc, a) || !layer_find(doc, b)) {
    return 0;
  }
  uint64_t front = 0;
  for (const Layer *l : draw_order_layers(doc, [](const Layer &) { return true; })) {
    if (l->id == a || l->id == b) {
      front = l->id;
    }
  }
  return front;
}

bool joint_patch_bends(const Document &doc, const Layer &layer)
{
  return layer_armature(doc, layer.id) != nullptr;
}

const char *joint_crease_identifier(JointCrease crease)
{
  return crease == JointCrease::Always ? "ALWAYS" : crease == JointCrease::Shape ? "SHAPE" : "WHEN_BENT";
}

std::string joint_patch_path(uint64_t patch, const char *what)
{
  return "joint_patches[" + std::to_string(patch) + "]." + what;
}

const JointSettings *joint_settings_find(const Layer &layer, uint64_t patch)
{
  for (const JointSettings &s : layer.joint_settings) {
    if (s.patch == patch) {
      return &s;
    }
  }
  return nullptr;
}

JointSettings *joint_settings_find(Layer &layer, uint64_t patch)
{
  return const_cast<JointSettings *>(joint_settings_find(std::as_const(layer), patch));
}

JointSettings *joint_settings_of(Document &doc, const JointPatch &patch)
{
  Layer *layer = layer_find(doc, patch.a);
  if (!layer) {
    return nullptr;
  }
  if (JointSettings *s = joint_settings_find(*layer, patch.id)) {
    return s;
  }
  layer->joint_settings.push_back({});
  layer->joint_settings.back().patch = patch.id;
  return &layer->joint_settings.back();
}

JointSettings joint_settings(const Document &doc, const JointPatch &patch)
{
  const Layer *layer = layer_find(doc, patch.a);
  const JointSettings *s = layer ? joint_settings_find(*layer, patch.id) : nullptr;
  return s ? *s : JointSettings();
}

void joint_settings_renumber(Layer &layer, const std::map<uint64_t, uint64_t> &patches)
{
  std::erase_if(layer.joint_settings, [&](JointSettings &s) {
    const auto it = patches.find(s.patch);
    s.patch = it != patches.end() ? it->second : 0;
    return s.patch == 0;
  });
}

void joint_path_renumber(std::string &path, const std::map<uint64_t, uint64_t> &patches)
{
  if (path.rfind("joint_patches[", 0) == 0) {
    const auto it = patches.find(std::strtoull(path.c_str() + 14, nullptr, 10));
    if (it != patches.end()) {
      path = "joint_patches[" + std::to_string(it->second) + path.substr(path.find(']'));
    }
  }
}

void joint_patches_tidy(Document &doc)
{
  const Document &now = doc;
  std::erase_if(doc.joint_patches, [&](const JointPatch &p) { return !layer_find(now, p.a) || !layer_find(now, p.b); });
  for (JointPatch &p : doc.joint_patches) {
    if (p.shape != 0 && !layer_find(now, p.shape)) {
      p.shape = 0;
    }
    if (p.crease == JointCrease::Shape && p.shape == 0) {
      p.crease = joint_patch_bends(now, *layer_find(now, p.a)) && joint_patch_bends(now, *layer_find(now, p.b)) ?
                     JointCrease::WhenBent :
                     JointCrease::Always;
    }
  }
  const auto stray = [&](const Layer &l, const JointSettings &s) {
    return std::none_of(doc.joint_patches.begin(), doc.joint_patches.end(),
                        [&](const JointPatch &p) { return p.id == s.patch && p.a == l.id; });
  };
  for (const Layer *l : document_layers_flat(now)) {
    if (std::any_of(l->joint_settings.begin(), l->joint_settings.end(), [&](const JointSettings &s) { return stray(*l, s); })) {
      Layer &layer = *layer_find(doc, l->id);
      std::erase_if(layer.joint_settings, [&](const JointSettings &s) { return stray(layer, s); });
    }
  }
}

std::vector<uint64_t> joint_shapes_along(const Document &doc, const std::vector<uint64_t> &layers)
{
  const auto among = [&](uint64_t id) {
    for (const Layer *l = layer_find(doc, id); l; l = layer_parent(doc, l->id)) {
      if (std::find(layers.begin(), layers.end(), l->id) != layers.end()) {
        return true;
      }
    }
    return false;
  };
  std::vector<uint64_t> shapes;
  for (const JointPatch &p : doc.joint_patches) {
    if (p.shape != 0 && layer_find(doc, p.shape) && among(p.a) && among(p.b) && !among(p.shape)) {
      shapes.push_back(p.shape);
    }
  }
  return shapes;
}

void joint_patches_copy(Document &doc, const std::map<uint64_t, uint64_t> &remap)
{
  const std::vector<JointPatch> now = doc.joint_patches;
  std::map<uint64_t, uint64_t> patches;
  for (JointPatch p : now) {
    const auto a = remap.find(p.a), b = remap.find(p.b), shape = remap.find(p.shape);
    if (a == remap.end() || b == remap.end()) {
      continue;
    }
    patches[p.id] = doc.next_joint_patch;
    p.id = doc.next_joint_patch++;
    p.a = a->second;
    p.b = b->second;
    p.shape = shape != remap.end() ? shape->second : 0;
    doc.joint_patches.push_back(p);
  }
  std::set<uint64_t> copies;
  for (const auto &[was, copy] : remap) {
    copies.insert(copy);
    if (Layer *l = layer_find(doc, copy); l && !l->joint_settings.empty()) {
      joint_settings_renumber(*l, patches);
    }
  }
  const auto follow = [&](DriverRef &ref) {
    if (copies.contains(ref.layer)) {
      joint_path_renumber(ref.path, patches);
    }
  };
  for (Driver &d : doc.drivers) {
    follow(d.target);
    for (DriverVar &v : d.vars) {
      follow(v.source);
    }
  }
}

/* `layer`, with its keys, taken into another parent's space, `into` its own parent's to that one. */
static void layer_moved_into(Layer &layer, const Transform2D &into)
{
  if (into == Transform2D()) {
    return;
  }
  const float turn = layer.rotation;
  const float2 scale = layer.scale, shear = layer.shear;
  layer.set_local_transform(into * layer.local_transform(), scale.x < 0.0f);
  const float way = into.a * into.d - into.b * into.c < 0.0f ? -1.0f : 1.0f;
  const auto by = [](float v, float now, float was) { return std::abs(was) > 1e-9f ? v * now / was : v + now - was; };
  channel_values_map(layer.position_keys, [&](float2 v) { return into.apply(v); });
  channel_values_map(layer.rotation_keys, [&](float v) { return layer.rotation + (v - turn) * way; });
  channel_values_map(layer.scale_keys,
                     [&](float2 v) { return float2(by(v.x, layer.scale.x, scale.x), by(v.y, layer.scale.y, scale.y)); });
  channel_values_map(layer.shear_keys, [&](float2 v) { return layer.shear + (v - shear) * way; });
}

void joint_patches_broken(Document &doc, const Document &before)
{
  if (before.joint_patches.empty()) {
    return;
  }
  struct Shown {
    JointPatch patch;
    JointSettings settings;
    /* The copied group its shape is across to, 0: none. */
    uint64_t across = 0;
  };
  std::vector<Shown> shown;
  for (const Layer *l : document_layers_flat(before)) {
    for (const JointPair &p : l->is_reference() ? joint_pairs(before, *l) : std::vector<JointPair>()) {
      if (p.around && p.patch->a == l->reference_source) {
        JointPatch patch = *p.patch;
        patch.a = l->id;
        patch.b = p.other->id;
        patch.shape = p.shape ? p.shape->id : 0;
        shown.push_back({patch, joint_settings(before, *p.patch), p.shape_across ? p.around->id : 0});
      }
    }
  }
  for (Shown &s : shown) {
    const Layer *a = layer_find(std::as_const(doc), s.patch.a), *b = layer_find(std::as_const(doc), s.patch.b);
    if (!a || !b || joint_patch_over(doc, *a, *b)) {
      continue;
    }
    const Layer *shape = s.patch.shape != 0 ? layer_find(std::as_const(doc), s.patch.shape) : nullptr;
    if (s.across != 0 && shape) {
      /* Its original's shape is outside the group: one of its own, in the group, where that is by the original group. */
      const Layer *parent = layer_parent(before, shape->id);
      const Transform2D into = layer_first_world_transform(before, layer_find(before, s.across)->reference_source).inverted() *
                               (parent ? layer_first_world_transform(before, parent->id) : Transform2D());
      Layer own = layer_copy_with_new_ids(doc, *shape);
      own.name = document_layer_unique_name(doc, own.name);
      own.selected = false;
      own.parent_bone = 0;
      layer_moved_into(own, into);
      shape = nullptr;
      const uint64_t id = own.id;
      if (Layer *group = layer_find(doc, s.across)) {
        group->children.insert(group->children.begin(), std::move(own));
        shape = layer_find(std::as_const(doc), id);
      }
    }
    s.patch.shape = shape ? shape->id : 0;
    s.patch.id = s.settings.patch = doc.next_joint_patch++;
    doc.joint_patches.push_back(s.patch);
    layer_find(doc, s.patch.a)->joint_settings.push_back(s.settings);
  }
}

/* Drawn now: it and every group round it. */
static bool piece_shown(const Document &doc, const Layer &layer, bool render)
{
  for (const Layer *l = &layer; l; l = layer_parent(doc, l->id)) {
    if (l->opacity <= 0.0f || !(render ? l->shown_in_render() && l->render_visible : l->shown())) {
      return false;
    }
  }
  return true;
}

/* Those whose patch is on and that have both pieces drawn. */
static std::vector<JointPair> pairs_shown(const Document &doc, const Layer &layer, bool render,
                                          const std::set<uint64_t> *only)
{
  std::vector<JointPair> pairs = joint_pairs(doc, layer);
  std::erase_if(pairs, [&](const JointPair &p) {
    return (only && !only->contains(p.other->id)) || !(render ? p.patch->render : p.patch->enabled) || joint_patch_refused(layer, *p.other) ||
           !piece_shown(doc, layer, render) || !piece_shown(doc, *p.other, render);
  });
  return pairs;
}

static bool pair_shaped(const JointPair &p)
{
  return p.patch->crease == JointCrease::Shape && p.shape && p.shape->has_shapes();
}

std::vector<uint64_t> layer_lines_over(const Document &doc, const Layer &layer, bool render, const std::set<uint64_t> *only)
{
  std::vector<uint64_t> ids = layer_under_lines(doc, layer, render);
  if (doc.joint_patches.empty()) {
    return ids;
  }
  for (const JointPair &p : pairs_shown(doc, layer, render, only)) {
    if (std::find(ids.begin(), ids.end(), p.other->id) == ids.end() && joint_front(doc, layer.id, p.other->id) == layer.id) {
      ids.push_back(p.other->id);
    }
  }
  return ids;
}

bool joint_patch_over(const Document &doc, const Layer &layer, const Layer &other)
{
  const std::vector<JointPair> pairs = joint_pairs(doc, layer);
  return std::any_of(pairs.begin(), pairs.end(), [&](const JointPair &p) { return p.other->id == other.id; });
}

bool layer_lines_see_through(const Document &doc, const Layer &layer)
{
  if (layer.opacity < 1.0f) {
    return true;
  }
  const VectorDrawing &drawing = layer_drawing(doc, layer);
  const bool faint = std::any_of(drawing.points.begin(), drawing.points.end(),
                                 [](const MeshPoint &p) { return p.opacity < 1.0f; });
  return std::any_of(drawing.shapes.begin(), drawing.shapes.end(), [&](const Shape &s) {
    return !s.hidden && s.has_outline && s.style.line_width > 0.0f &&
           (faint || s.style.line.a < 1.0f || !brush_draws_solid(s.style.brush));
  });
}

/* The drawing layers drawn over `under` and below `over`, as the frame shown has them (none where `over` isn't over it). */
static std::vector<const Layer *> layers_drawn_between(const Document &doc, const Layer &over, const Layer &under, bool render)
{
  const std::vector<const Layer *> all = draw_order_layers(
      doc, [&](const Layer &l) { return render ? l.shown_in_render() && l.render_visible : l.shown(); });
  const auto at = [&](const Layer &layer) {
    return std::find_if(all.begin(), all.end(), [&](const Layer *l) { return l->id == layer.id; });
  };
  const auto from = at(under), to = at(over);
  if (from == all.end() || to == all.end() || from >= to) {
    return {};
  }
  std::vector<const Layer *> between(from + 1, to);
  std::erase_if(between, [](const Layer *l) { return l->patch_shape; });
  return between;
}

std::vector<uint64_t> joint_layers_between(const Document &doc, const Layer &over, const Layer &under, bool render,
                                           const JointDrawing &drawing_of)
{
  struct Box {
    float2 lo{1e30f, 1e30f}, hi{-1e30f, -1e30f};
    bool meets(const Box &o) const { return lo.x < o.hi.x && o.lo.x < hi.x && lo.y < o.hi.y && o.lo.y < hi.y; }
  };
  /* Round its curves' points and handles, and its widest line. */
  const auto box = [&](const Layer &layer) {
    Transform2D rigid;
    std::optional<VectorDrawing> own;
    const VectorDrawing *drawing = drawing_of ? drawing_of(layer, rigid) : nullptr;
    if (!drawing) {
      own = layer_has_modifier_effect(doc, layer, render) ? layer_evaluated_drawing(doc, layer, render) :
                                                            layer_drawing(doc, layer);
      drawing = &*own;
    }
    const Transform2D to_document = layer_world_transform(doc, layer.id) * rigid;
    float radius = 0.0f, line = 0.0f;
    for (const MeshPoint &p : drawing->points) {
      radius = std::max(radius, p.radius);
    }
    Box b;
    for (const Shape &shape : drawing->shapes) {
      if (shape.hidden) {
        continue;
      }
      line = std::max(line, shape.has_outline ? shape.style.line_width : 0.0f);
      for (const ShapeEdge &e : shape.edges) {
        if (e.curve < 0 || e.curve >= int(drawing->curves.size())) {
          continue;
        }
        float2 c[4];
        curve_segment_bezier(*drawing, drawing->curves[size_t(e.curve)], e.segment, c);
        for (const float2 p : c) {
          const float2 q = to_document.apply(p);
          b.lo = {std::min(b.lo.x, q.x), std::min(b.lo.y, q.y)};
          b.hi = {std::max(b.hi.x, q.x), std::max(b.hi.y, q.y)};
        }
      }
    }
    const float2 out(radius * line * to_document.scale(), radius * line * to_document.scale());
    b.lo = b.lo - out;
    b.hi = b.hi + out;
    return b;
  };
  std::vector<uint64_t> ids;
  const std::vector<const Layer *> between = layers_drawn_between(doc, over, under, render);
  if (between.empty()) {
    return ids;
  }
  const Box a = box(over), b = box(under);
  for (const Layer *l : between) {
    const bool drawn = l->type == LayerType::Vector && !l->is_gradient();
    const Box c = drawn ? box(*l) : Box();
    if (!drawn || (c.meets(a) && c.meets(b))) {
      ids.push_back(l->id);
    }
  }
  return ids;
}

bool joint_patched(const Document &doc, const Layer &layer, bool render)
{
  return !doc.joint_patches.empty() && !pairs_shown(doc, layer, render, nullptr).empty();
}

bool layer_holds(const Document &doc, const Layer &group, uint64_t id)
{
  for (const Layer *l = layer_find(doc, id); l; l = layer_parent(doc, l->id)) {
    if (l->id == group.id) {
      return true;
    }
  }
  return false;
}

bool joint_masked_apart(const Document &doc, const Layer &layer, const Layer &other)
{
  for (const Layer *l = &other; l && !layer_holds(doc, *l, layer.id); l = layer_parent(doc, l->id)) {
    const bool masked = std::any_of(l->masks.begin(), l->masks.end(), [](const LayerMask &m) {
      return (m.enabled || m.render) && !m.steps.empty();
    });
    if (masked || l->clip_to_below) {
      return true;
    }
  }
  return false;
}

/* --- Where the lines are cut ----------------------------------------------------------------------------------- */

using Piece = LineCutter::Piece;
using Joint = LineCutter::Joint;
using Cover = LineCutter::Joint::Cover;

/* Places along each segment: a joint's edges cross at shallow angles, so finer than a mask's. */
constexpr int JOINT_STEPS = 32;

/* The way a brush ends its lines, for a crease's end: its longer taper's length (document units; 0: a round end) and
 * shape. */
struct EndTaper {
  float length = 0.0f;
  int shape = 0;
  TimingCurve curve;
};

/* As taper_lengths (gpu/raster_traced.cc) has them, for a line `width` wide and `total` long (its own units). */
static EndTaper end_taper(const BrushSettings &b, float width, float total, float scale)
{
  EndTaper taper;
  if (b.name.empty() || !b.taper_on) {
    return taper;
  }
  float start = b.draw_start_taper * TAPER_WIDTHS * width, end = b.draw_end_taper * TAPER_WIDTHS * width;
  bool same = b.draw_taper_same;
  if (BrushTaperKind(b.taper_kind) == BrushTaperKind::Length) {
    start = b.taper_start_length;
    end = b.taper_end_length;
    same = false;
  }
  else if (BrushTaperKind(b.taper_kind) == BrushTaperKind::Share) {
    start = b.taper_start_share * total;
    end = b.taper_end_share * total;
    same = false;
  }
  start = b.taper_start_on ? start : 0.0f;
  end = same ? start : b.taper_end_on ? end : 0.0f;
  const bool by_end = end > start;
  taper.length = std::max(std::max(start, end), 0.0f) * scale;
  taper.shape = by_end ? b.draw_end_taper_shape : b.draw_start_taper_shape;
  taper.curve = by_end ? b.draw_end_taper_curve : b.draw_start_taper_curve;
  return taper;
}

/* A drawing's runs in document space, as they are drawn; `r_tapers`: how each one's brush ends its lines. */
static std::vector<Piece> drawing_pieces(const Document &doc, VectorDrawing drawing, const Transform2D &to_document,
                                         std::vector<EndTaper> *r_tapers = nullptr)
{
  drawing_lines_align(drawing, line_align_tolerance(doc));
  const float scale = length(to_document.apply_vector({1.0f, 0.0f}));
  std::vector<Piece> pieces;
  for (const Shape &whole : drawing.shapes) {
    const bool gone = whole.hidden || (whole.merged_fill && whole.merged_line);
    const std::vector<Shape> runs = shape_runs(drawing, whole);
    std::vector<std::vector<float2>> loops;
    if (!gone && whole.fill_rule != FillRule::Loops && runs.size() > 1) {
      loops = shape_fill_loops(drawing, whole, JOINT_STEPS);
      for (std::vector<float2> &loop : loops) {
        for (float2 &q : loop) {
          q = to_document.apply(q);
        }
      }
    }
    for (const Shape &shape : runs) {
      /* (One that shows nothing keeps its place, so the runs match the setup frame's one for one.) */
      Piece piece;
      piece.fill_loops = loops;
      piece.fill_rule = whole.fill_rule;
      shape_outline(drawing, shape, JOINT_STEPS, piece.outline, nullptr, &piece.closed, &piece.lined);
      float total = 0.0f;
      for (size_t i = 0; r_tapers && i + 1 < piece.outline.size() + (piece.closed ? 1 : 0); i++) {
        total += distance(piece.outline[i], piece.outline[(i + 1) % piece.outline.size()]);
      }
      for (float2 &p : piece.outline) {
        p = to_document.apply(p);
      }
      piece.area = !gone && !whole.merged_fill && shape.has_fill && piece.closed && piece.outline.size() >= 3;
      piece.line = !gone && !whole.merged_line && shape.has_outline && shape.style.line_width > 0.0f &&
                   piece.outline.size() >= 2;
      piece.half = shape.style.line_width * 0.5f * scale;
      pieces.push_back(std::move(piece));
      if (r_tapers) {
        r_tapers->push_back(end_taper(shape.style.brush, shape.style.line_width, total, scale));
      }
    }
  }
  return pieces;
}

static std::vector<Piece> pieces_now(const Document &doc, const Layer &layer, bool render,
                                     std::vector<EndTaper> *r_tapers = nullptr)
{
  return drawing_pieces(doc,
                        layer_has_modifier_effect(doc, layer, render) ? layer_evaluated_drawing(doc, layer, render)
                                                                      : layer_drawing(doc, layer),
                        layer_world_transform(doc, layer.id), r_tapers);
}

static std::vector<Piece> pieces_at_setup(const Document &doc, const Layer &layer, bool render)
{
  return drawing_pieces(doc, layer_setup_drawing(doc, layer, render), layer_first_world_transform(doc, layer.id));
}

static std::vector<Piece> areas_of(std::vector<Piece> pieces)
{
  std::erase_if(pieces, [](const Piece &piece) { return !piece.area; });
  return pieces;
}

/* A patch's shape: the inside of every outline of its layer, filled or not. */
static std::vector<Piece> zone_of(std::vector<Piece> pieces)
{
  for (Piece &piece : pieces) {
    piece.area = piece.outline.size() >= 3;
    piece.fill_loops.clear();
  }
  return areas_of(std::move(pieces));
}

/* The shape of a patch, from its layer's `pieces`, where this pair has it. */
static std::vector<Piece> pair_zone(const Document &doc, const JointPair &pair, std::vector<Piece> pieces, bool first)
{
  if (pair.shape_across) {
    const Transform2D across = copied_across(doc, *pair.around, first);
    for (Piece &piece : pieces) {
      for (float2 &p : piece.outline) {
        p = across.apply(p);
      }
    }
  }
  return zone_of(std::move(pieces));
}

static bool inside_any(const std::vector<Piece> &pieces, float2 p)
{
  return std::any_of(pieces.begin(), pieces.end(), [&](const Piece &piece) { return line_piece_fills(piece, p); });
}

static float smooth_step(float x)
{
  x = std::clamp(x, 0.0f, 1.0f);
  return x * x * (3.0f - 2.0f * x);
}

/* A line and how far along it its places are. A place is a number of points and the share on to the next; a closed one's
 * go on for ever round it, as lengths along it do. */
struct Outline {
  std::vector<float2> points;
  bool closed = false;
  std::vector<float> to;

  Outline(std::vector<float2> p, bool c) : points(std::move(p)), closed(c)
  {
    to.push_back(0.0f);
    for (int i = 0; i < pieces(); i++) {
      to.push_back(to.back() + distance(at_index(i), at_index(i + 1)));
    }
  }
  int count() const { return int(points.size()); }
  int pieces() const { return closed ? count() : count() - 1; }
  float all() const { return to.back(); }
  float2 at_index(int i) const
  {
    const int n = count();
    return points[size_t(closed ? ((i % n) + n) % n : std::clamp(i, 0, n - 1))];
  }
  float2 at_place(float u) const
  {
    const int i = int(std::floor(u));
    return at_index(i) + (at_index(i + 1) - at_index(i)) * (u - float(i));
  }
  float length_to(float u) const
  {
    const int n = count();
    const int round = closed ? int(std::floor(u / float(n))) : 0;
    const float in = closed ? u - float(round * n) : std::clamp(u, 0.0f, float(n - 1));
    const int i = std::clamp(int(std::floor(in)), 0, pieces() - 1);
    return float(round) * all() + to[size_t(i)] + (to[size_t(i) + 1] - to[size_t(i)]) * std::min(in - float(i), 1.0f);
  }
  float place_at(float t) const
  {
    const int round = closed && all() > 0.0f ? int(std::floor(t / all())) : 0;
    const float in = std::clamp(t - float(round) * all(), 0.0f, all());
    const int i = std::clamp(int(std::upper_bound(to.begin(), to.end(), in) - to.begin()) - 1, 0, pieces() - 1);
    const float step = to[size_t(i) + 1] - to[size_t(i)];
    return float(round * count() + i) + (step > 0.0f ? (in - to[size_t(i)]) / step : 0.0f);
  }
  float2 at(float t) const { return at_place(place_at(t)); }
};

/* A stretch of a line that other pieces cover, by places and by lengths along it; `open`: the line goes on outside it
 * before and after. */
struct Run {
  float place[2] = {0.0f, 0.0f};
  float at[2] = {0.0f, 0.0f};
  bool open[2] = {false, false};
  float across() const { return at[1] - at[0]; }
};

template<typename In> static std::vector<Run> covered_runs(const Outline &line, const In &in)
{
  const int n = line.count();
  std::vector<char> covered(static_cast<size_t>(n));
  int start = -1;
  for (int i = 0; i < n; i++) {
    covered[size_t(i)] = in(line.points[size_t(i)]);
    start = start < 0 && !covered[size_t(i)] ? i : start;
  }
  std::vector<Run> runs;
  const auto add = [&](Run r) {
    r.at[0] = line.length_to(r.place[0]);
    r.at[1] = line.length_to(r.place[1]);
    runs.push_back(r);
  };
  if (start < 0) {
    add({{0.0f, float(line.pieces())}, {}, {false, false}});
    return runs;
  }
  start = line.closed ? start : 0;
  /* Between place `out`, which shows, and `at`, which is covered. */
  const auto crossing = [&](int out, int at) {
    float lo = 0.0f, hi = 1.0f;
    const float2 p = line.at_index(out), q = line.at_index(at);
    for (int step = 0; step < 14; step++) {
      const float mid = (lo + hi) * 0.5f;
      (in(p + (q - p) * mid) ? hi : lo) = mid;
    }
    return float(out) + float(at - out) * hi;
  };
  for (int k = 0; k < n; k++) {
    if (!covered[size_t((start + k) % n)]) {
      continue;
    }
    const int first = start + k;
    while (k + 1 < n && covered[size_t((start + k + 1) % n)]) {
      k++;
    }
    const int last = start + k;
    Run r;
    r.open[0] = line.closed || first > 0;
    r.open[1] = line.closed || last + 1 < n;
    r.place[0] = r.open[0] ? crossing(first - 1, first) : float(first);
    r.place[1] = r.open[1] ? crossing(last + 1, last) : float(last);
    add(r);
  }
  return runs;
}

/* From `from` the way `d`, how far to where `f` first holds, no further than `most`. */
template<typename F> static float until(const Outline &line, float from, float d, float most, float step, const F &f)
{
  for (float gone = 0.0f; gone < most;) {
    const float next = std::min(gone + step, most);
    if (f(line.at(from + d * next))) {
      float lo = gone, hi = next;
      for (int k = 0; k < 14; k++) {
        const float mid = (lo + hi) * 0.5f;
        (f(line.at(from + d * mid)) ? hi : lo) = mid;
      }
      return hi;
    }
    gone = next;
  }
  return most;
}

/* How sharply two outlines turn where a line, at `p` and coming from `back`, goes into `other`: from it to that one's edge
 * leaving `own` (degrees; 0 where one runs straight on into the other). */
static float corner_turn(const std::vector<Piece> &own, const std::vector<Piece> &other, float2 p, float2 back, float by)
{
  float least = 1e30f;
  const Piece *near = nullptr;
  size_t at = 0;
  float2 on(0.0f, 0.0f);
  for (const Piece &piece : other) {
    const size_t n = piece.outline.size();
    for (size_t i = 0; piece.area && i < n; i++) {
      const float2 a = piece.outline[i], go = piece.outline[(i + 1) % n] - a;
      const float2 q = a + go * std::clamp(dot(p - a, go) / std::max(dot(go, go), 1e-20f), 0.0f, 1.0f);
      if (const float d = distance(p, q); d < least) {
        least = d;
        near = &piece;
        at = i;
        on = q;
      }
    }
  }
  if (!near) {
    return 0.0f;
  }
  const auto walk = [&](bool ahead) {
    const size_t n = near->outline.size();
    float2 q = on;
    float left = by;
    size_t i = at;
    for (size_t k = 0; k <= n; k++) {
      const float2 to = near->outline[ahead ? (i + 1) % n : i];
      const float d = distance(q, to);
      if (d >= left && d > 0.0f) {
        return q + (to - q) * (left / d);
      }
      left -= d;
      q = to;
      i = (i + (ahead ? 1 : n - 1)) % n;
    }
    return q;
  };
  float2 out = walk(true);
  if (inside_any(own, out)) {
    out = walk(false);
  }
  const float2 u = back - p, w = out - p;
  const float size = length(u) * length(w);
  return size > 0.0f ? 180.0f - std::acos(std::clamp(dot(u, w) / size, -1.0f, 1.0f)) * 180.0f / PI : 0.0f;
}

/* A crease starts at corners that turn this much (degrees), a whole one from the second: an outline running straight on
 * into the other's has none. */
constexpr float CORNER_LEAST = 8.0f, CORNER_WHOLE = 20.0f;

static float corner_share(float turn)
{
  return smooth_step((turn - CORNER_LEAST) / (CORNER_WHOLE - CORNER_LEAST));
}

/* Which end of a stretch from `p` to `q` is the left one, or the lower where one is above the other. */
static int left_end(float2 p, float2 q)
{
  return (std::abs(p.x - q.x) > std::abs(p.y - q.y) ? p.x > q.x : p.y > q.y) ? 1 : 0;
}

/* Works out what the patches do to the lines of the layers joined, a layer's only when asked for. */
class JointMaker {
 public:
  JointMaker(const Document &doc, bool render, const std::set<uint64_t> *only = nullptr)
      : doc_(doc), render_(render), only_(only)
  {
    int place = 0;
    for (const Layer *l : draw_order_layers(doc, [](const Layer &) { return true; })) {
      order_[l->id] = place++;
    }
  }

  const Joint &joint(const Layer &layer)
  {
    if (const auto it = joints_.find(layer.id); it != joints_.end()) {
      return it->second;
    }
    /* (Only pieces in front are asked for on the way, so this ends.) */
    Joint made = make(layer);
    return joints_[layer.id] = std::move(made);
  }

  /* The way back from where `layer` is now to the setup frame, as its groups and its bone take it; none where they only turn and
   * move it. */
  std::optional<Transform2D> sized_back(const Layer &layer);
  /* A line's covered stretch at one end, for the Side a patch starts with. */
  float side_default(const JointPatch &patch);
  bool side_turns(const JointPatch &patch, const Transform2D &across);

 private:
  /* A piece `layer` is joined to. */
  struct Partner {
    const JointPatch *patch = nullptr;
    const Layer *layer = nullptr;
    /* In a live copy: back to where its original is, whose Side it has. */
    std::optional<Transform2D> back;
    /* It is over this one. */
    bool front = false;
    float length = 1.0f, side = 0.5f;
    Cover now, rest;
  };
  struct Drawn {
    std::vector<Piece> pieces;
    std::vector<EndTaper> tapers;
  };

  const Drawn &drawn(const Layer &layer)
  {
    const auto [it, made] = drawn_.try_emplace(layer.id);
    if (made) {
      it->second.pieces = pieces_now(doc_, layer, render_, &it->second.tapers);
    }
    return it->second;
  }
  const std::vector<Piece> &setup(const Layer &layer)
  {
    const auto [it, made] = setup_.try_emplace(layer.id);
    if (made) {
      it->second = pieces_at_setup(doc_, layer, render_);
    }
    return it->second;
  }

  /* The longest stretch of a patch's front line over the other piece on the setup frame, and both pieces. */
  struct Overlap {
    const std::vector<Piece> *own = nullptr, *other = nullptr;
    const Piece *piece = nullptr;
    Run run;
  };
  Overlap overlap(const JointPatch &patch);

  std::vector<Partner> partners(const Layer &layer);
  Joint make(const Layer &layer);
  /* One line of the piece in front of some of its partners: its creases. */
  void creases(const Layer &layer, const std::vector<Partner> &others, size_t k, Joint &joint);

  const Document &doc_;
  bool render_;
  const std::set<uint64_t> *only_;
  std::map<uint64_t, int> order_;
  std::map<uint64_t, Drawn> drawn_;
  std::map<uint64_t, std::vector<Piece>> setup_;
  std::map<uint64_t, Joint> joints_;
};

static const Bone *layer_main_bone(const Layer &rig, const Layer &layer);

std::optional<Transform2D> JointMaker::sized_back(const Layer &layer)
{
  Transform2D way = layer_world_transform(doc_, layer.id) * layer_first_world_transform(doc_, layer.id).inverted();
  const Layer *rig = layer_armature(doc_, layer.id);
  if (rig && !layer_moved_whole(doc_, layer)) {
    std::vector<BonePose> made;
    const Bone *bone = layer_main_bone(*rig, layer_bone_binder(doc_, layer));
    const BonePose *pose = bone ? bone_pose_find(armature_pose_ref(*rig, doc_.frame_current == 0, made), bone->id) :
                                  nullptr;
    if (pose) {
      const Transform2D world = layer_world_transform(doc_, rig->id);
      way = world * pose->skin * world.inverted() * way;
    }
  }
  /* (To the length of what is one long there.) */
  constexpr float SAME = 1e-3f;
  const float2 x = way.apply_vector({1.0f, 0.0f}), y = way.apply_vector({0.0f, 1.0f});
  if (std::abs(length(x) - 1.0f) <= SAME && std::abs(length(y) - 1.0f) <= SAME && std::abs(dot(x, y)) <= SAME) {
    return std::nullopt;
  }
  /* (Nothing to measure where it is squashed flat.) */
  if (std::abs(x.x * y.y - x.y * y.x) <= 1e-6f) {
    return std::nullopt;
  }
  return way.inverted();
}

std::vector<JointMaker::Partner> JointMaker::partners(const Layer &layer)
{
  std::vector<Partner> out;
  for (const JointPair &pair : pairs_shown(doc_, layer, render_, only_)) {
    const JointPatch &p = *pair.patch;
    const Layer *other = pair.other;
    Partner partner;
    if (pair.around) {
      partner.back = copied_across(doc_, *pair.around, true).inverted();
    }
    partner.patch = &p;
    partner.layer = other;
    partner.front = order_[other->id] > order_[layer.id];
    if (const Layer *first = layer_find(doc_, p.a)) {
      if (const JointSettings *s = joint_settings_find(*first, p.id)) {
        partner.length = std::clamp(s->length, 0.0f, 1.0f);
        partner.side = std::clamp(s->side, 0.0f, 1.0f);
      }
    }
    partner.now.pieces = areas_of(drawn(*other).pieces);
    partner.rest.pieces = areas_of(setup(*other));
    if (pair_shaped(pair)) {
      partner.now.zone = pair_zone(doc_, pair, drawn(*pair.shape).pieces, false);
      partner.rest.zone = pair_zone(doc_, pair, setup(*pair.shape), true);
      partner.now.zoned = partner.rest.zoned = true;
    }
    if (!partner.now.pieces.empty()) {
      out.push_back(std::move(partner));
    }
  }
  return out;
}

void JointMaker::creases(const Layer &layer, const std::vector<Partner> &others, size_t k, Joint &joint)
{
  const std::vector<Piece> &own = drawn(layer).pieces, &own_rest = setup(layer);
  const EndTaper &taper = drawn(layer).tapers[k];
  const Piece &piece = own[k];
  const float half = piece.half, width = half * 2.0f;
  const Outline line(piece.outline, piece.closed);
  const bool has_rest = own_rest.size() == own.size() && own_rest[k].outline.size() == piece.outline.size();
  const Outline rest(has_rest ? own_rest[k].outline : piece.outline, piece.closed);
  if (line.all() <= 1e-7f || half <= 0.0f) {
    return;
  }
  const auto in_front = [&](float2 p) {
    return std::any_of(others.begin(), others.end(), [&](const Partner &o) { return o.front && line_joint_covers(o.now, p); });
  };
  /* The piece under this one that covers `p`, one joined all over first. */
  const auto under = [&](float2 p, bool setup_frame) {
    const Partner *found = nullptr;
    for (const Partner &o : others) {
      if (!o.front && line_joint_covers(setup_frame ? o.rest : o.now, p) && (!found || found->now.zoned)) {
        found = &o;
      }
    }
    return found;
  };
  const std::vector<Run> runs = covered_runs(line, [&](float2 p) {
    return std::any_of(others.begin(), others.end(), [&](const Partner &o) { return line_joint_covers(o.now, p); });
  });
  const std::vector<Run> rest_runs = !has_rest ? std::vector<Run>() : covered_runs(rest, [&](float2 p) {
    return std::any_of(others.begin(), others.end(), [&](const Partner &o) { return line_joint_covers(o.rest, p); });
  });
  const float eps = width * 0.03f, step = std::max(half * 0.5f, line.all() * 1e-4f);
  const bool bent = std::any_of(others.begin(), others.end(),
                                [](const Partner &o) { return !o.front && o.patch->crease != JointCrease::Always; });
  const std::optional<Transform2D> back = bent ? sized_back(layer) : std::nullopt;

  /* One end of a crease: from the corner at `t` the way `d`, `c` long, on a stretch `far` across. `meet`: the width it goes
   * under another piece with. */
  const auto add = [&](const Partner &on, float t, float d, float c, float far, float meet) {
    const bool flat = on.patch->flat, through = c >= far - 1e-6f;
    /* A crease shorter than the brush's taper starts it back in the outline; without one, its end is round. */
    const float round = std::min(half, c);
    const float over = flat                  ? 0.0f :
                       taper.length > 0.0f ? std::min(taper.length, c * (1.0f + 2.0f * std::min(1.0f, c / (4.0f * width)))) :
                                               round;
    const auto wide = [&](float u) {
      if (u >= over) {
        return 1.0f;
      }
      if (u <= 0.0f) {
        return flat ? 1.0f : 0.0f;
      }
      return taper.length > 0.0f ? std::clamp(taper_shape_at(taper.shape, taper.curve, u / over), 0.0f, 1.0f) :
                                   std::sqrt(u * (2.0f * round - u)) / round;
    };
    float first = -std::min(std::max(over - c, eps), std::max(line.all() - far, 0.0f) * 0.5f);
    const float last = std::min(c, far);
    if (!line.closed) {
      first = std::max(first, d > 0.0f ? -t : t - line.all());
    }
    std::vector<float> places{first, 0.0f, last};
    const float p0 = line.place_at(t + d * first), p1 = line.place_at(t + d * last);
    for (int i = int(std::ceil(std::min(p0, p1))); float(i) < std::max(p0, p1); i++) {
      places.push_back((line.length_to(float(i)) - t) * d);
    }
    constexpr int SAMPLES = 24;
    for (int i = 0; over > 0.0f && i <= SAMPLES; i++) {
      /* (Closer together toward the tip, where a round end turns most.) */
      const float share = float(i) / float(SAMPLES);
      places.push_back(c - over * share * share);
    }
    std::erase_if(places, [&](float v) { return v < first || v > last; });
    std::sort(places.begin(), places.end());
    places.erase(std::unique(places.begin(), places.end()), places.end());
    Joint::Crease crease;
    for (const float v : places) {
      crease.from += v < 0.0f ? 1 : 0;
      crease.points.push_back(line.at(t + d * v));
      crease.widths.push_back(std::max(wide(c - v), v >= 0.0f ? meet : 0.0f));
    }
    crease.within = std::max(half * 0.1f, 1e-6f);
    crease.ends = !through && meet <= 0.0f;
    crease.patch = on.patch->id;
    crease.half = half;
    if (crease.points.size() < 2) {
      return;
    }
    if (crease.ends) {
      const float2 tip = crease.points.back(), way = tip - line.at(t + d * (last - std::min(half * 0.1f, last - first)));
      joint.tips.push_back({tip, length(way) > 1e-9f ? way * (1.0f / length(way)) : float2(1.0f, 0.0f), flat});
    }
    joint.creases.push_back(std::move(crease));
  };

  for (const Run &run : runs) {
    /* The stretch on the setup frame it has most in common with; a closed line's places may be a round apart. */
    const Run *was = nullptr;
    float shift = 0.0f, most = 0.0f;
    for (const Run &r : rest_runs) {
      for (int round = piece.closed ? -1 : 0; round <= (piece.closed ? 1 : 0); round++) {
        const float by = float(round * line.count());
        const float common = std::min(r.place[1] + by, run.place[1]) - std::max(r.place[0] + by, run.place[0]);
        if (common > most) {
          most = common;
          was = &r;
          shift = by;
        }
      }
    }
    /* Where a length along the setup frame's line is on this one. */
    const auto now_at = [&](float t) { return line.length_to(rest.place_at(t) + shift); };
    if (!run.open[0] && !run.open[1]) {
      /* Wholly over others, and not on the setup frame: one lying over another shows whole. */
      const Partner *on = under(line.at_index(0), false);
      if (!was && on && !on->now.zoned && on->patch->crease != JointCrease::Always && on->length > 0.0f) {
        Joint::Crease crease;
        crease.within = std::max(half * 0.1f, 1e-6f);
        crease.patch = on->patch->id;
        for (int i = 0; i <= line.pieces(); i++) {
          if (!in_front(line.at_index(i))) {
            crease.points.push_back(line.at_index(i));
            crease.widths.push_back(1.0f);
          }
        }
        if (crease.points.size() > 1) {
          joint.creases.push_back(std::move(crease));
        }
      }
      continue;
    }
    const float2 left[2] = {was ? rest.at(was->at[0]) : line.at(run.at[0]), was ? rest.at(was->at[1]) : line.at(run.at[1])};
    const float far = run.across();
    for (int e = 0; e < 2; e++) {
      const float d = e ? -1.0f : 1.0f, t = run.at[e];
      const float2 inside = line.at(t + d * std::min(eps, far * 0.5f));
      const Partner *on = run.open[e] && !in_front(inside) ? under(inside, false) : nullptr;
      if (!on) {
        continue;
      }
      const int flip = on->back ? left_end(on->back->apply(left[0]), on->back->apply(left[1])) : left_end(left[0], left[1]);
      if (on->now.zoned) {
        /* The shape's edge, where the line, whole outside it, ends; or a corner of the two in the shape, with none. */
        if (inside_any(on->now.pieces, line.at(t - d * eps))) {
          const float room = until(line, t, -d, std::max(line.all() - far, 0.0f), step,
                                   [&](float2 p) { return !inside_any(on->now.pieces, p); });
          /* (As a crease `room` long that ends at `t`.) */
          add(*on, t - d * room, d, room, room + far, 0.0f);
        }
        continue;
      }
      if (on->length <= 0.0f) {
        continue;
      }
      const float share = (e == flip) ? std::min(1.0f, 2.0f * (1.0f - on->side)) : std::min(1.0f, 2.0f * on->side);
      const float end_over = taper.length > 0.0f && !on->patch->flat ? taper.length : width;
      float c = 0.0f;
      if (on->patch->crease != JointCrease::Always) {
        if (!was) {
          /* Nowhere it met on the setup frame: one lying over the other. */
          c = far + end_over * 4.0f;
        }
        else {
          /* Where its overlap ended then; a Length under 100% ends it up to half the piece's width sooner. */
          const float across = distance(rest.at(was->at[0]), rest.at(was->at[1])) * 0.5f;
          const float whole = (now_at(was->at[e]) - t) * d, sooner = (1.0f - on->length) * across;
          if (back && whole > 0.0f) {
            /* Sized since the setup frame: both lengths as they would be at its size there. */
            constexpr int STEPS = 48;
            float to[STEPS + 1] = {0.0f};
            for (int i = 1; i <= STEPS; i++) {
              const float2 go = line.at(t + d * whole * float(i) / STEPS) - line.at(t + d * whole * float(i - 1) / STEPS);
              to[i] = to[i - 1] + length(back->apply_vector(go));
            }
            const float want = (to[STEPS] - sooner) * share;
            const int i = int(std::clamp(std::lower_bound(to, to + STEPS + 1, want) - to, std::ptrdiff_t(1), std::ptrdiff_t(STEPS)));
            c = whole * (float(i - 1) + (want - to[i - 1]) / std::max(to[i] - to[i - 1], 1e-12f)) / STEPS;
          }
          else {
            c = (whole - sooner) * share;
          }
        }
      }
      else {
        /* How far the line goes over that piece from its corner. */
        const auto across = [&](const Outline &l, const Run &r, bool setup_frame) {
          const Cover &cover = setup_frame ? on->rest : on->now;
          return until(l, r.at[e] + d * eps, d, std::max(r.across() - eps, 0.0f), step,
                       [&](float2 p) { return !line_joint_covers(cover, p); }) + eps;
        };
        const float g = on->length * share, over = smooth_step((g - 0.9f) / 0.1f);
        const float2 then = was ? rest.at(was->at[e] + d * std::min(eps, was->across() * 0.5f)) : float2(0.0f, 0.0f);
        const Partner *there = was && was->open[e] ? under(then, true) : nullptr;
        if (there == on) {
          /* The end keeps the place on this piece that it has on the setup frame: only the corner moves. Near the whole
           * way it goes on past the other corner, wherever that is now. */
          const float whole = across(rest, *was, true), from = was->at[e];
          const float tip = (now_at(from + d * whole * g) - t) * d;
          const float reach = std::abs(now_at(from + d * whole) - now_at(from));
          c = (tip + (far - reach + end_over) * over) * std::min(1.0f, g / 0.1f);
        }
        else {
          const float whole = across(line, run, false);
          c = whole * g + (far - whole + end_over) * over;
        }
        c = std::max(c, 0.0f) * corner_share(corner_turn(own, on->now.pieces, line.at(t), line.at(t - d * half), half));
      }
      /* It stops where it goes under a piece in front: at that one's line, as wide as that is there. */
      const float stop = until(line, t + d * eps, d, std::max(far - eps, 0.0f), step, in_front) + eps;
      float meet = 0.0f;
      if (stop < far - eps && c > stop) {
        const float2 at = line.at(t + d * stop), past = line.at(t + d * (stop + eps));
        float least = 1e30f;
        for (const Partner &o : others) {
          if (!o.front || !line_joint_covers(o.now, past)) {
            continue;
          }
          float2 near(0.0f, 0.0f);
          bool any = false;
          for (const Piece &edge : drawn(*o.layer).pieces) {
            const size_t n = edge.outline.size();
            for (size_t i = 0; edge.line && i + (edge.closed ? 0 : 1) < n; i++) {
              const float2 a = edge.outline[i], go = edge.outline[(i + 1) % n] - a;
              const float2 q = a + go * std::clamp(dot(at - a, go) / std::max(dot(go, go), 1e-20f), 0.0f, 1.0f);
              if (distance(at, q) < least) {
                least = distance(at, q);
                near = q;
                any = true;
              }
            }
          }
          if (any) {
            meet = line_joint_width(this->joint(*o.layer), near) * std::min(1.0f, (c - stop) / end_over);
          }
        }
        c = stop;
      }
      if (c > width * 0.04f) {
        add(*on, t, d, c, far, meet);
      }
    }
  }
}

/* Edges lying along each other (an arm held straight, two round ends on one another): the line of the piece below goes on
 * there, a hair inside the other or outside it, so the two never both hide. Not where a third piece covers them. */
static void keep_along(const std::vector<Piece> &own, const std::vector<const Cover *> &others, size_t with, Joint &joint)
{
  /* The sine of the most the two may differ in direction. */
  constexpr float ALONG = 0.15f;
  for (const Piece &piece : own) {
    const size_t n = piece.outline.size();
    const float within = std::max(piece.half * 0.04f, 1e-6f);
    for (size_t i = 0; piece.line && i + (piece.closed ? 0 : 1) < n; i++) {
      const float2 a = piece.outline[i], b = piece.outline[(i + 1) % n], mid = (a + b) * 0.5f;
      const float2 go = b - a;
      if (length(go) <= 1e-7f) {
        continue;
      }
      const auto lies = [&](const Piece &o) {
        const size_t m = o.outline.size();
        for (size_t j = 0; j < m; j++) {
          const float2 c = o.outline[j], d = o.outline[(j + 1) % m];
          if (distance_to_segment(mid, c, d) <= within &&
              std::abs(go.x * (d - c).y - go.y * (d - c).x) <= ALONG * length(go) * length(d - c))
          {
            return true;
          }
        }
        return false;
      };
      const std::vector<Piece> &over = others[with]->pieces;
      if (!std::any_of(over.begin(), over.end(), lies)) {
        continue;
      }
      bool covered = false;
      for (size_t k = 0; k < others.size(); k++) {
        covered |= k != with && line_joint_covers(*others[k], mid);
      }
      if (!covered) {
        joint.creases.push_back({{a, b}, {1.0f, 1.0f}, within});
      }
    }
  }
}

/* How much of its width a line keeps `past` inside another piece's edge that has no line of its own: all of it while the edge
 * is under the line, none a line's width in. */
static float barely_covered(float past, float half)
{
  return 1.0f - smooth_step((past - half) / half);
}

/* Where another piece just covers this one's edge and has no line there itself, neither would draw one, and the two would have
 * a gap in their outline: this one's line stays, thinner the further it is covered. */
static void keep_outline(const std::vector<Piece> &own, const std::vector<const Cover *> &others, Joint &joint)
{
  const auto lined = [](const Piece &piece, size_t i) { return piece.line && (i >= piece.lined.size() || piece.lined[i]); };
  const auto covered = [&](float2 p) {
    return std::any_of(others.begin(), others.end(), [&](const Cover *o) { return line_joint_covers(*o, p); });
  };
  bool any = false;
  for (const Cover *o : others) {
    for (const Piece &piece : o->pieces) {
      for (size_t i = 0; !any && i < piece.outline.size(); i++) {
        any = !lined(piece, i);
      }
    }
  }
  if (!any) {
    return;
  }
  /* The sine of the angle between the two edges, up to which the line is kept whole, and from which not at all: one going in
   * under the other is no outline. */
  constexpr float ALONG = 0.45f, ACROSS = 0.75f;
  for (const Piece &piece : own) {
    const size_t n = piece.outline.size();
    const float half = piece.half, hair = std::max(half * 1e-3f, 1e-6f);
    if (!piece.line || !piece.closed || half <= 0.0f || n < 3) {
      continue;
    }
    /* How much of its width the line keeps at `p`, going the way `go`. */
    const auto kept = [&](float2 p, float2 go) {
      if (!covered(p)) {
        return 1.0f;
      }
      const float size = length(go);
      if (size <= 1e-7f) {
        return 0.0f;
      }
      go = go * (1.0f / size);
      float2 out(-go.y, go.x);
      if (inside_any(own, p + out * hair)) {
        out = out * -1.0f;
        if (inside_any(own, p + out * hair)) {
          return 0.0f;
        }
      }
      /* Straight out from the line, the first edge with nothing past it. */
      float least = half * 2.0f, share = 0.0f;
      for (const Cover *o : others) {
        for (const Piece &edge : o->pieces) {
          const size_t m = edge.outline.size();
          for (size_t i = 0; i < m; i++) {
            const float2 a = edge.outline[i], way = edge.outline[(i + 1) % m] - a;
            const float across = out.x * way.y - out.y * way.x;
            if (std::abs(across) <= 1e-12f) {
              continue;
            }
            const float2 to = a - p;
            const float past = (to.x * way.y - to.y * way.x) / across, on = (to.x * out.y - to.y * out.x) / across;
            if (past < 0.0f || past >= least || on < 0.0f || on > 1.0f || covered(p + out * (past + hair)) ||
                inside_any(own, p + out * (past + hair)))
            {
              continue;
            }
            least = past;
            const float sine = std::abs(go.x * way.y - go.y * way.x) / length(way);
            share = lined(edge, i) ? 0.0f :
                                     barely_covered(past, half) * (1.0f - smooth_step((sine - ALONG) / (ACROSS - ALONG)));
          }
        }
      }
      return share;
    };
    std::vector<float> wide(n);
    for (size_t i = 0; i < n; i++) {
      wide[i] = kept(piece.outline[i], piece.outline[(i + 1) % n] - piece.outline[(i + n - 1) % n]);
    }
    for (size_t i = 0; i < n; i++) {
      const size_t j = (i + 1) % n;
      if (wide[i] <= 0.0f || wide[j] <= 0.0f || !lined(piece, i)) {
        continue;
      }
      const float2 a = piece.outline[i], b = piece.outline[j];
      if (covered(a) || covered(b) || covered((a + b) * 0.5f)) {
        joint.creases.push_back({{a, b}, {wide[i], wide[j]}, std::max(half * 0.04f, 1e-6f)});
      }
    }
  }
}

Joint JointMaker::make(const Layer &layer)
{
  Joint joint;
  const std::vector<Partner> others = partners(layer);
  if (others.empty()) {
    return joint;
  }
  joint.on = true;
  joint.front = std::any_of(others.begin(), others.end(), [](const Partner &o) { return !o.front; });
  std::vector<const Cover *> covers;
  for (const Partner &o : others) {
    covers.push_back(&o.now);
  }
  const std::vector<Piece> &own = drawn(layer).pieces;
  for (size_t k = 0; joint.front && k < own.size(); k++) {
    if (own[k].line) {
      creases(layer, others, k, joint);
    }
  }
  for (size_t k = 0; k < others.size(); k++) {
    if (others[k].front) {
      keep_along(own, covers, k, joint);
    }
  }
  keep_outline(own, covers, joint);
  for (const Partner &o : others) {
    joint.covers.push_back(o.now);
  }
  float half = 1e30f;
  for (const Piece &piece : own) {
    half = piece.line ? std::min(half, piece.half) : half;
  }
  for (const Partner &o : others) {
    if (!o.front || half >= 1e30f) {
      continue;
    }
    for (const Joint::Crease &crease : this->joint(*o.layer).creases) {
      if (crease.patch != o.patch->id || crease.from >= crease.points.size() || crease.widths[crease.from] >= 1.0f) {
        continue;
      }
      Joint::Corner corner;
      corner.at = crease.points[crease.from];
      corner.half = half;
      for (size_t i = 0; i < crease.points.size(); i++) {
        if (i <= crease.from || distance(crease.points[i], corner.at) <= half) {
          corner.points.push_back(crease.points[i]);
          corner.widths.push_back(crease.widths[i] * crease.half);
        }
      }
      if (corner.points.size() > 1) {
        joint.corners.push_back(std::move(corner));
      }
    }
  }
  return joint;
}

LineCutter::Joint joint_line_cuts(const Document &doc, const Layer &layer, bool render, const std::set<uint64_t> *only)
{
  if (joint_pairs(doc, layer).empty()) {
    return {};
  }
  return JointMaker(doc, render, only).joint(layer);
}

bool joint_patch_shaped(const Document &doc, const Layer &a, const Layer &b)
{
  const std::vector<JointPair> pairs = joint_pairs(doc, a);
  return std::any_of(pairs.begin(), pairs.end(), [&](const JointPair &p) { return p.other->id == b.id && pair_shaped(p); });
}

std::vector<LineCutter::Piece> joint_lines_over_in(const Document &doc, const Layer &layer, uint64_t over, bool render)
{
  for (const JointPair &p : joint_pairs(doc, layer)) {
    if (p.other->id == over && pair_shaped(p)) {
      return pair_zone(doc, p, pieces_now(doc, *p.shape, render), false);
    }
  }
  return {};
}

/* --- New patches ----------------------------------------------------------------------------------------------- */

bool joint_pieces_meet(const Document &doc, const Layer &a, const Layer &b)
{
  const std::vector<Piece> p = pieces_at_setup(doc, a, false), q = pieces_at_setup(doc, b, false);
  const auto over = [](const std::vector<Piece> &lines, const std::vector<Piece> &areas) {
    return std::any_of(lines.begin(), lines.end(), [&](const Piece &piece) {
      return (piece.line || piece.area) && std::any_of(piece.outline.begin(), piece.outline.end(), [&](float2 at) {
        return inside_any(areas, at);
      });
    });
  };
  return over(p, q) || over(q, p);
}

JointMaker::Overlap JointMaker::overlap(const JointPatch &patch)
{
  Overlap most;
  const Layer *front = layer_find(doc_, order_[patch.a] > order_[patch.b] ? patch.a : patch.b);
  const Layer *back = layer_find(doc_, front && front->id == patch.a ? patch.b : patch.a);
  if (!front || !back) {
    return most;
  }
  most.own = &setup(*front);
  most.other = &setup(*back);
  for (const Piece &piece : *most.own) {
    if (!piece.line) {
      continue;
    }
    const Outline line(piece.outline, piece.closed);
    if (line.all() <= 1e-7f) {
      continue;
    }
    for (const Run &run : covered_runs(line, [&](float2 p) { return inside_any(*most.other, p); })) {
      if (run.across() > most.run.across()) {
        most.run = run;
        most.piece = &piece;
      }
    }
  }
  return most;
}

float JointMaker::side_default(const JointPatch &patch)
{
  const Overlap most = overlap(patch);
  if (!most.piece) {
    return 0.5f;
  }
  const Piece &piece = *most.piece;
  const Run &run = most.run;
  const Outline line(piece.outline, piece.closed);
  float best[2] = {0.0f, 0.0f};
  const int flip = left_end(line.at(run.at[0]), line.at(run.at[1]));
  for (int e = 0; e < 2; e++) {
    const float d = e ? -1.0f : 1.0f, t = run.at[e];
    const float turn = corner_turn(*most.own, *most.other, line.at(t), line.at(t - d * piece.half), piece.half);
    /* How far the line goes on outside, up to its own first corner: a gap between two locks is long. */
    constexpr float CORNER_TURN = 0.7f;
    const float room = run.open[e] ? (piece.closed ? line.all() - run.across() : e ? line.all() - t : t) : 0.0f;
    const float step = std::max(piece.half, line.all() * 1e-3f);
    float gone = 0.0f;
    while (gone + step < room) {
      const float2 p = line.at(t - d * gone), q = line.at(t - d * (gone + step)), r = line.at(t - d * (gone + step * 2.0f));
      const float size = distance(p, q) * distance(q, r);
      if (size > 0.0f && std::acos(std::clamp(dot(q - p, r - q) / size, -1.0f, 1.0f)) > CORNER_TURN) {
        break;
      }
      gone += step;
    }
    best[e == flip ? 0 : 1] = run.open[e] ? corner_share(turn) * turn * std::max(gone, step) : 0.0f;
  }
  const float high = std::max(best[0], best[1]), low = std::min(best[0], best[1]);
  return high <= 0.0f || low > high * 0.6f ? 0.5f : best[0] > best[1] ? 0.0f : 1.0f;
}

bool JointMaker::side_turns(const JointPatch &patch, const Transform2D &across)
{
  const Overlap most = overlap(patch);
  if (!most.piece) {
    return true;
  }
  const Outline line(most.piece->outline, most.piece->closed);
  const float2 p = line.at(most.run.at[0]), q = line.at(most.run.at[1]);
  return left_end(p, q) != left_end(across.apply(p), across.apply(q));
}

float joint_side_default(const Document &doc, const JointPatch &patch)
{
  return patch.crease == JointCrease::Always ? JointMaker(doc, false).side_default(patch) : 0.5f;
}

bool joint_side_turns(const Document &doc, const JointPatch &patch, const Transform2D &across)
{
  return JointMaker(doc, false).side_turns(patch, across);
}

/* The bone a layer goes with: the one it hangs from, else the one with most of its points' weight. */
static const Bone *layer_main_bone(const Layer &rig, const Layer &layer)
{
  if (layer.parent_bone != 0) {
    return bone_find(rig, layer.parent_bone);
  }
  std::map<uint64_t, float> weights;
  for (const MeshPoint &p : layer.drawing.points) {
    for (const BoneWeight &w : p.weights) {
      weights[w.bone] += w.weight;
    }
  }
  const auto most = std::max_element(weights.begin(), weights.end(),
                                     [](const auto &a, const auto &b) { return a.second < b.second; });
  return most != weights.end() ? bone_find(rig, most->first) : nullptr;
}

uint64_t joint_shape_add(Document &doc, const JointPatch &patch)
{
  const Document &now = doc;
  const uint64_t front_id = joint_patch_front(now, patch);
  const Layer *front = layer_find(now, front_id), *back = layer_find(now, front_id == patch.a ? patch.b : patch.a);
  if (!front || !back) {
    return 0;
  }
  /* The front one's line over the other. */
  const std::vector<Piece> own = pieces_at_setup(now, *front, false), other = areas_of(pieces_at_setup(now, *back, false));
  std::vector<float2> over;
  float half = 0.0f;
  for (const Piece &piece : own) {
    for (const float2 &p : piece.outline) {
      if ((piece.line || piece.area) && inside_any(other, p)) {
        over.push_back(p);
      }
    }
    half = piece.line ? std::max(half, piece.half) : half;
  }
  if (over.empty()) {
    return 0;
  }
  float2 lo = over.front(), hi = over.front();
  for (const float2 &p : over) {
    lo = float2(std::min(lo.x, p.x), std::min(lo.y, p.y));
    hi = float2(std::max(hi.x, p.x), std::max(hi.y, p.y));
  }
  float2 middle = (lo + hi) * 0.5f;
  /* The bone they bend at is the one hanging from the other's (which may be in a bone layer around its own): its head is where
   * they turn. */
  const Layer *front_rig = layer_armature(now, front->id), *back_rig = layer_armature(now, back->id);
  const Bone *a = front_rig ? layer_main_bone(*front_rig, *front) : nullptr;
  const Bone *b = back_rig ? layer_main_bone(*back_rig, *back) : nullptr;
  const auto hangs = [](const Layer &rig, const Bone &bone, const Layer &from_rig, const Bone &from) {
    return rig.id == from_rig.id ? bone.parent == from.id : bone.outer_layer == from_rig.id && bone.outer_bone == from.id;
  };
  const bool front_hangs = a && b && hangs(*front_rig, *a, *back_rig, *b);
  uint64_t on = 0, beside = front_id;
  if (front_hangs || (a && b && hangs(*back_rig, *b, *front_rig, *a))) {
    const Bone *joint = front_hangs ? a : b;
    const Layer *rig = front_hangs ? front_rig : back_rig;
    on = joint->id;
    /* (In that bone's bone layer.) */
    beside = rig == front_rig ? front_id : back->id;
    std::vector<BonePose> made;
    if (const BonePose *pose = bone_pose_find(armature_pose_ref(*rig, true, made), joint->id)) {
      middle = layer_first_world_transform(now, rig->id).apply(pose->setup_head);
    }
  }
  else if (a && front_rig == back_rig) {
    on = a->id;
  }
  float radius = 0.0f;
  for (const float2 &p : over) {
    radius = std::max(radius, distance(p, middle));
  }
  radius = radius * 1.05f + half;

  Layer shape;
  shape.id = doc.next_layer_id++;
  shape.type = LayerType::Vector;
  shape.name = front->name + JOINT_SHAPE_NAME;
  const std::vector<const Layer *> all = document_layers_flat(now);
  if (std::any_of(all.begin(), all.end(), [&](const Layer *l) { return l->name == shape.name; })) {
    shape.name = document_layer_unique_name(doc, shape.name);
  }
  shape.patch_shape = true;
  int index = 0;
  const uint64_t id = shape.id;
  std::vector<Layer> *container = layer_container(doc, beside, &index);
  container->insert(container->begin() + index, std::move(shape));
  Layer &layer = *layer_find(doc, id);
  layer.parent_bone = on;
  const Transform2D back_to = layer_first_world_transform(now, id).inverted();
  const float size = length(back_to.apply_vector({radius, 0.0f}));
  const float2 at = back_to.apply(middle), out(size, size);
  layer.drawing = primitive_drawing(PrimitiveKind::Circle, {at - out, at + out}, Style(), false);
  layer_touch(layer);
  return id;
}

}  // namespace oanim
