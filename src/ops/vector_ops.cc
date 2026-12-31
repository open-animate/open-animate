/* Operators that edit the active vector layer's drawing: selection, delete, shapes, curvature,
 * and the start of modal transforms (G, R, S, E). */

#include "anim/animation.hh"
#include "anim/edit_pose.hh"
#include "anim/drivers.hh"
#include "anim/frame_by_frame.hh"
#include "anim/bone_family.hh"
#include "anim/deform.hh"
#include "anim/draw_order.hh"
#include "anim/reference.hh"
#include "core/id_text.hh"
#include "gpu/line_art_trim.hh"
#include "anim/edit_frame_zero.hh"
#include "ops/edit_ops.hh"
#include "ops/layer_transform.hh"

#include <algorithm>
#include <cmath>
#include <functional>
#include <map>
#include <set>
#include <unordered_set>

#include "core/log.hh"
#include "data/layer_mirror.hh"
#include "data/bones.hh"
#include "data/line_connect.hh"
#include "data/document.hh"
#include "editors/editors.hh"
#include "ops/operator.hh"
#include "ops/undo.hh"
#include "wm/context.hh"

namespace oanim {

bool layer_locked_refused(const Layer &layer)
{
  if (layer.locked) {
    report(ReportType::Warning, "\"" + layer.name + "\" is locked: unlock it in the Layers editor");
  }
  return layer.locked;
}

const Layer *layer_locked_in(const Layer &layer)
{
  if (layer.locked) {
    return &layer;
  }
  for (const Layer &child : layer.children) {
    if (const Layer *locked = layer_locked_in(child)) {
      return locked;
    }
  }
  return nullptr;
}

std::string layers_locked_left_text(size_t count)
{
  return count == 1 ? "1 locked layer was left as it was" : std::to_string(count) + " locked layers were left as they were";
}

VectorDrawing *editable_drawing(Context &C, Layer **r_layer)
{
  Layer *layer = C.document ? document_active_layer(*C.document) : nullptr;
  /* A reference's drawing can be edited too: its looks always, its points with Edit Points on
   * (edits become its overrides; see anim/reference.hh). */
  if (!layer || !layer->has_drawing() || layer->locked) {
    return nullptr;
  }
  if (r_layer) {
    *r_layer = layer;
  }
  return &layer->drawing;
}

std::vector<Layer *> editable_layers(Context &C)
{
  if (!C.document) {
    return {};
  }
  const bool weights = C.wm && (C.wm->tool_settings.tool == Tool::WeightPaint || C.wm->tool_settings.tool == Tool::WeightSelect);
  return weights ? document_weight_layers(*C.document) : document_editable_layers(*C.document);
}

std::vector<Layer *> drawings_points_picked(Document &doc)
{
  std::vector<Layer *> out;
  const Layer *armature = document_active_layer(doc);
  if (!armature || !armature->is_bone_layer()) {
    return out;
  }
  for (Layer *l : document_editable_layers(doc)) {
    if (l == armature || l->type != LayerType::Vector) {
      continue;
    }
    bool picked = std::any_of(l->drawing.points.begin(), l->drawing.points.end(),
                              [](const MeshPoint &p) { return p.selected; });
    for (const Curve &c : l->drawing.curves) {
      for (const CurvePoint &cp : c.points) {
        picked = picked || cp.select_in || cp.select_out;
      }
    }
    if (picked) {
      out.push_back(l);
    }
  }
  return out;
}

std::vector<Layer *> bone_tab_drawings(Document &doc)
{
  std::vector<Layer *> out = drawings_points_picked(doc);
  /* The drawing clicked last, first: the tab is its, bones picked beside it or not. */
  const auto clicked = std::find_if(out.begin(), out.end(), [&](const Layer *l) { return l->id == doc.picked_drawing; });
  if (doc.picked_drawing != 0 && clicked != out.end()) {
    std::rotate(out.begin(), clicked, clicked + 1);
    return out;
  }
  for (const Layer *l : armature_family(doc, doc.active_layer)) {
    for (const Bone &b : l->bones) {
      if (b.selected || b.select_head || b.select_tail) {
        return {};
      }
    }
  }
  return out;
}

float points_mean(const std::vector<Layer *> &layers, bool width)
{
  float sum = 0.0f;
  int count = 0;
  for (const Layer *layer : layers) {
    for (const MeshPoint &p : layer->drawing.points) {
      if (p.selected) {
        sum += width ? p.radius : p.opacity;
        count++;
      }
    }
  }
  return count ? sum / float(count) : -1.0f;
}

bool points_mean_set(const std::vector<Layer *> &layers, bool width, float value)
{
  const float mean = points_mean(layers, width);
  if (mean < 0.0f || std::isnan(value)) {
    return false;
  }
  value = std::clamp(value, 0.0f, width ? POINT_RADIUS_MAX : 1.0f);
  bool changed = false;
  for (Layer *layer : layers) {
    for (MeshPoint &p : layer->drawing.points) {
      if (!p.selected) {
        continue;
      }
      float &v = width ? p.radius : p.opacity;
      const float was = v;
      if (width) {
        v = mean > 1e-6f ? std::clamp(v * value / mean, 0.0f, POINT_RADIUS_MAX) : value;
      }
      else {
        v = std::clamp(v + value - mean, 0.0f, 1.0f);
      }
      changed |= v != was;
    }
  }
  return changed;
}

std::vector<Layer *> layer_tab_bone_group_drawings(Document &doc)
{
  const auto inside_bones = [&](const Layer *l) {
    return l && l->type == LayerType::Vector && layer_armature(doc, l->id) != nullptr;
  };
  Layer *active = document_active_layer(doc);
  if (!inside_bones(active)) {
    return {};
  }
  std::vector<Layer *> out = {active};
  for (const Layer *l : document_layers_flat(doc)) {
    if (l != active && l->selected && inside_bones(l)) {
      out.push_back(layer_find(doc, l->id));
    }
  }
  return out;
}

std::vector<Layer *> document_weight_layers(Document &doc)
{

  std::vector<Layer *> layers;
  Layer *active = document_active_layer(doc);
  if (!active || active->locked) {
    return layers;
  }
  if (active->has_drawing()) {
    layers.push_back(active);
    return layers;
  }
  /* A bone layer's Edit Descendants is off by default, for its bones' sake: a weight tool on it means its drawings. */
  if (!active->is_group() || (!active->edit_descendants && !active->is_bone_layer()) || active->parent_bone != 0 ||
      layer_binding_group(doc, active->id) || (!active->is_bone_layer() && !layer_armature(doc, active->id)))
  {
    return layers;
  }
  const auto take = [&](auto &&self, Layer &group) -> void {
    for (Layer &child : group.children) {
      if (!child.shown() || child.is_bone_layer() || child.parent_bone != 0) {
        continue;
      }
      if (child.type == LayerType::Vector && !child.locked && !(child.is_reference() && child.reference.match_original)) {
        layers.push_back(&child);
      }
      self(self, child);
    }
  };
  take(take, *active);
  return layers;
}

std::shared_ptr<const std::set<uint64_t>> editable_layer_ids(Document &doc)
{
  auto ids = std::make_shared<std::set<uint64_t>>();
  for (const Layer *l : document_editable_layers(doc)) {
    ids->insert(l->id);
  }
  return ids;
}

static bool g_fix_lock = true;
static std::vector<Layer *> document_editable_layers_all(Document &doc);

void editable_layers_fix_lock(bool on)
{
  g_fix_lock = on;
}

std::vector<Layer *> document_editable_layers(Document &doc)
{
  std::vector<Layer *> layers = document_editable_layers_all(doc);
  /* A fix being edited on a frame it blends nothing on: its drawings' points can't be edited (an edit there could never
   * show on the mainline). */
  if (g_fix_lock && !doc.action.empty() && !bone_fix_points_locked(doc).empty()) {
    std::erase_if(layers, [&](const Layer *l) { return layer_inside(doc, l->id, doc.action_layer); });
  }
  return layers;
}

static std::vector<Layer *> document_editable_layers_all(Document &doc)
{
  std::vector<Layer *> layers;
  /* Each once. A set, as a group or bone layer can bring thousands. */
  std::unordered_set<const Layer *> taken;
  const auto add = [&](Layer *layer) {
    if (taken.insert(layer).second) {
      layers.push_back(layer);
    }
  };
  /* The active layer, when its drawing can be edited (a reference's too; see editable_drawing). */
  Layer *active = document_active_layer(doc);
  if (active && (!active->has_drawing() || active->locked)) {
    active = nullptr;
  }
  if (active) {
    add(active);
  }
  for (const Layer *layer : document_layers_flat(doc)) {
    if (layer->selected && layer != active && layer->shown() && layer->has_drawing() && !layer->locked)
    {
      add(layer_find(doc, layer->id));
    }
  }
  /* A group picked or active with Edit Descendants brings every drawing inside it, as if each were
   * picked (a hidden or locked one, or one inside a hidden group, stays out). */
  const auto take_descendants = [&](auto &&self, Layer &group) -> void {
    for (Layer &child : group.children) {
      if (!child.shown()) {
        continue;
      }
      if (child.has_drawing() && !child.locked) {
        add(&child);
      }
      self(self, child);
    }
  };
  for (const Layer *flat : document_layers_flat(doc)) {
    if ((flat->selected || flat->id == doc.active_layer) && flat->is_group() && flat->edit_descendants &&
        flat->shown())
    {
      take_descendants(take_descendants, *layer_find(doc, flat->id));
    }
  }
  /* A bone layer being worked in brings the drawings in its shown bone collections, and those of the sub bone groups
   * shown inside it while every panel on the way shows them: the one worked in and each sub bone group's down to
   * their own, so a collection hidden on the panel worked in hides the inner groups' drawings in it too. A bone layer
   * inside that isn't a sub bone group keeps its own. Walked from the bone layer itself, as asking each layer of the
   * document which bone layer holds it searches the whole tree each time (the toolbar asks every frame). */
  if (Layer *bones = document_active_layer(doc); bones && bones->is_bone_layer()) {
    std::vector<const Layer *> rigs;
    const auto take = [&](auto &&self, Layer &parent) -> void {
      for (Layer &layer : parent.children) {
        if (layer.edit_with_bones && layer.type == LayerType::Vector && layer.shown() && layer.has_drawing() &&
            !layer.locked &&
            std::all_of(rigs.begin(), rigs.end(),
                        [&](const Layer *rig) { return bone_collections_show(*rig, layer.collections); }))
        {
          add(&layer);
        }
        if (!layer.is_bone_layer()) {
          self(self, layer);
        }
        else if (layer.sub_bone_group && layer.shown()) {
          rigs.push_back(&layer);
          self(self, layer);
          rigs.pop_back();
        }
      }
    };
    rigs.push_back(bones);
    take(take, *bones);
  }
  return layers;
}

/* A drawing's own picks taken off it, to be put back by picks_put_back. (Its points have their ids.) */
static MirrorSelection::OwnPicks picks_set_aside(VectorDrawing &drawing)
{
  MirrorSelection::OwnPicks own;
  own.active_point = drawing.active_point;
  for (MeshPoint &p : drawing.points) {
    if (p.selected) {
      own.points.push_back(p.id);
      p.selected = false;
    }
  }
  std::map<uint64_t, int> places;
  for (Curve &curve : drawing.curves) {
    for (CurvePoint &cp : curve.points) {
      const uint64_t id = drawing.points[size_t(cp.point)].id;
      const int nth = places[id]++;
      if (cp.select_in || cp.select_out || cp.edge_deselected) {
        own.curve_points.push_back({id, nth, cp.select_in, cp.select_out, cp.edge_deselected});
        cp.select_in = cp.select_out = cp.edge_deselected = false;
      }
    }
  }
  return own;
}

/* Picked again, where the run left them. */
static void picks_put_back(VectorDrawing &drawing, const MirrorSelection::OwnPicks &own)
{
  const std::set<uint64_t> points(own.points.begin(), own.points.end());
  for (MeshPoint &p : drawing.points) {
    p.selected = p.selected || points.contains(p.id);
    if (p.id == own.active_point) {
      drawing.active_point = own.active_point;
    }
  }
  if (own.curve_points.empty()) {
    return;
  }
  std::map<uint64_t, int> places;
  for (Curve &curve : drawing.curves) {
    for (CurvePoint &cp : curve.points) {
      const uint64_t id = drawing.points[size_t(cp.point)].id;
      const int nth = places[id]++;
      for (const MirrorSelection::CurvePick &pick : own.curve_points) {
        if (pick.point == id && pick.nth == nth) {
          cp.select_in = cp.select_in || pick.in;
          cp.select_out = cp.select_out || pick.out;
          cp.edge_deselected = cp.edge_deselected || pick.edge_off;
        }
      }
    }
  }
}

MirrorSelection mirror_selection_begin(Context &C)
{
  MirrorSelection m;
  if (!C.document || !C.wm) {
    return m;
  }
  Document &doc = *C.document;
  std::vector<uint64_t> ids;
  for (Layer *layer : editable_layers(C)) {
    ids.push_back(layer->id);
  }
  const auto add = [&](Layer &layer, int point) {
    MeshPoint &p = layer.drawing.points[point];
    if (!p.selected) {
      p.selected = true;
      m.added[layer.id].push_back(p.id);
    }
  };
  for (const uint64_t id : ids) {
    Layer *layer = layer_find(doc, id);
    if (!layer || layer->type != LayerType::Vector || !layer->mirror_x) {
      continue;
    }
    drawing_ensure_ids(layer->drawing);
    const std::vector<int> selected = drawing_selected_points(layer->drawing);
    if (selected.empty()) {
      continue;
    }
    Layer *partner = layer_mirror_partner(doc, id);
    if (!partner) {
      for (const int i : selected) {
        const int image = drawing_find_mirror_point(layer->drawing, i, true, false);
        if (image >= 0) {
          add(*layer, image);
        }
      }
      continue;
    }
    if (!partner->shown() || partner->locked || partner->type != LayerType::Vector ||
        (partner->is_reference() && !partner->reference.edit_points))
    {
      continue;
    }
    drawing_ensure_ids(partner->drawing);
    const bool editing = std::find(ids.begin(), ids.end(), partner->id) != ids.end();
    const std::vector<int> images = layer_mirror_images(doc, *layer, *partner, selected);
    /* Not being edited, points still picked on it are no part of this: only the images are. */
    if (!editing && std::any_of(images.begin(), images.end(), [](int image) { return image >= 0; })) {
      m.aside.emplace(partner->id, picks_set_aside(partner->drawing));
    }
    bool any = false;
    for (const int image : images) {
      if (image >= 0) {
        add(*partner, image);
        any = true;
      }
    }
    /* Picked, it is edited along with this one. */
    if (any && !partner->selected && !editing) {
      partner->selected = true;
      m.picked.push_back(partner->id);
    }
  }
  return m;
}

void mirror_selection_end(Context &C, const MirrorSelection &mirror)
{
  if (!C.document) {
    return;
  }
  for (const auto &[id, points] : mirror.added) {
    Layer *layer = layer_find(*C.document, id);
    if (!layer) {
      continue;
    }
    /* Copies (Duplicate) still carrying their original's id get their own first, so they keep their
     * selection. */
    drawing_ensure_ids(layer->drawing);
    for (MeshPoint &p : layer->drawing.points) {
      if (p.selected && std::find(points.begin(), points.end(), p.id) != points.end()) {
        p.selected = false;
      }
    }
  }
  for (const auto &[id, own] : mirror.aside) {
    if (Layer *layer = layer_find(*C.document, id)) {
      picks_put_back(layer->drawing, own);
    }
  }
  for (const uint64_t id : mirror.picked) {
    if (Layer *layer = layer_find(*C.document, id)) {
      layer->selected = false;
    }
  }
}

static bool editable_poll(Context &C)
{
  return !editable_layers(C).empty();
}

/* Selected points, or handles picked on their own (G, R and S move those too). */
static bool has_selection(const VectorDrawing &drawing)
{
  for (const MeshPoint &p : drawing.points) {
    if (p.selected) {
      return true;
    }
  }
  for (const Curve &curve : drawing.curves) {
    for (const CurvePoint &cp : curve.points) {
      if (cp.select_in || cp.select_out) {
        return true;
      }
    }
  }
  return false;
}

/* Shapes are sets of connected points on drawings of their own (not a gradient's stops, not a reference's). */
static bool shapes_follow_points(const Layer &layer)
{
  return !layer.is_gradient() && !layer.is_reference();
}

/* The shape whose look a join on `layer` takes: the one its active point is on (0 for none). */
static uint64_t join_look(const Context &C, const Layer &layer)
{
  const uint64_t active = C.document->active_shape_layer == layer.id ? C.document->active_shape : 0;
  return drawing_active_point_shape(layer.drawing, active);
}

/* After a join: lines whose ends met are filled (with no fill of their own), and shapes on connected points become
 * one in the look of `look`; the active shape is then the one the active point is on. */
static void join_shapes_after(Context &C, Layer &layer, uint64_t look, const std::vector<bool> &closed)
{
  if (!shapes_follow_points(layer)) {
    return;
  }
  drawing_fill_closed_lines(layer.drawing, closed);
  if (drawing_shapes_join(layer.drawing, look, true) > 0) {
    const int active = drawing_active_point(layer.drawing);
    if (active >= 0) {
      document_set_active_shape(*C.document, layer, active);
    }
    else if (look != 0 && drawing_shape_index(layer.drawing, look) >= 0) {
      C.document->active_shape_layer = layer.id;
      C.document->active_shape = look;
    }
  }
}

/* Join Fills left one apart, or had fewer than two others. */
static constexpr const char *JOIN_FILLS_INTERSECT =
    "A shape with an Intersect sub shape stays apart: joined, that would cut the others too (Apply it first)";

/* Whether something bends the layer's drawing besides its points' own keys and weights: a deform, or on a live copy of it
 * (or of one of those) that too, points moved there or weights of its own. */
static bool layer_bent_apart(const Document &doc, const Layer &layer)
{
  if (layer_is_deformed(doc, layer)) {
    return true;
  }
  const std::vector<const Layer *> flat = document_layers_flat(doc);
  std::set<uint64_t> of = {layer.id};
  for (size_t was = 0; was != of.size();) {
    was = of.size();
    for (const Layer *copy : flat) {
      if (!copy->is_reference() || !of.contains(copy->reference_source) || !of.insert(copy->id).second) {
        continue;
      }
      const ReferenceSettings &own = copy->reference;
      if (!own.points.empty() || !own.handles.empty() || !own.weights.empty() || layer_is_deformed(doc, *copy)) {
        return true;
      }
    }
  }
  return false;
}

/* After a delete: a shape broken apart keeps its biggest part, the others becoming copies of it. */
static void split_shapes_after(const Context &C, Layer &layer, const std::map<uint64_t, int> &before)
{
  if (shapes_follow_points(layer)) {
    drawing_shapes_split(layer.drawing, before, layer_bent_apart(*C.document, layer));
  }
}

static bool editable_with_selection_poll(Context &C);

/* With X mirror editing, `run` on each edited layer with what is picked on it, then with that picked's mirror image: joined
 * all together, the two sides would become one. */
static void each_mirror_side(Context &C, const std::function<void(Layer &)> &run)
{
  const MirrorSelection mirrored = mirror_selection_begin(C);
  for (Layer *layer : editable_layers(C)) {
    const auto added = mirrored.added.find(layer->id);
    if (added == mirrored.added.end()) {
      run(*layer);
      continue;
    }
    VectorDrawing &drawing = layer->drawing;
    std::set<uint64_t> own, image(added->second.begin(), added->second.end());
    for (const int p : drawing_selected_points(drawing)) {
      if (const uint64_t id = drawing.points[size_t(p)].id; !image.contains(id)) {
        own.insert(id);
      }
    }
    /* What is its own image (on the axis), or has it picked too, is on both sides. */
    std::set<uint64_t> both;
    for (int p = 0; p < int(drawing.points.size()); p++) {
      if (own.contains(drawing.points[size_t(p)].id)) {
        const int other = drawing_find_mirror_point(drawing, p, true, false);
        if (other < 0 ? std::fabs(point_setup_pos(drawing.points[size_t(p)]).x) < 1e-3f :
                        own.contains(drawing.points[size_t(other)].id))
        {
          both.insert(drawing.points[size_t(p)].id);
        }
      }
    }
    image.insert(both.begin(), both.end());
    const auto pick = [&](const std::set<uint64_t> &ids) {
      for (MeshPoint &p : drawing.points) {
        p.selected = ids.contains(p.id);
      }
    };
    if (!own.empty()) {
      pick(own);
      run(*layer);
    }
    pick(image);
    run(*layer);
    own.insert(image.begin(), image.end());
    pick(own);
  }
  mirror_selection_end(C, mirrored);
}

/* Trim to Line Art: what the Draw tool's Trim at Line Art does to a line as it is drawn, on lines there already. */
static OpStatus trim_to_line_art_exec(Context &C)
{
  const bool thin = op_arg_bool(C, "thin");
  bool changed = false, walled = false;
  Document &doc = *C.document;
  /* Lines bent there by bones or deforms are cut as they show, where the line art is, and what is made goes back through
   * the bends, as artwork changed in Edit Frame 0 does. */
  const auto drawn = [](const Layer &layer) { return !layer.is_reference() && layer.has_drawing(); };
  const std::vector<Layer *> layers = editable_layers(C);
  const bool bent = doc.frame_current != 0 && !doc.edit_frame_zero && std::any_of(layers.begin(), layers.end(), [&](const Layer *l) {
    return drawn(*l) && has_selection(l->drawing) && layer_has_modifier_effect(doc, *l, false);
  });
  if (bent && frame_number(doc.frame_current) == 0) {
    report_banner(ReportType::Warning, "Lines bent by bones or a deform can't be trimmed in frame 0's pose: trim them in Edit, or on another frame");
    return OpStatus::Cancelled;
  }
  struct ShownEdit {
    Document &doc;
    bool on;
    FrameZeroEdit zero;
    ~ShownEdit()
    {
      zero.cancel();
      if (on) {
        doc.edit_frame_zero = false;
      }
    }
  } shown{doc, bent, {}};
  if (bent) {
    doc.edit_frame_zero = true;
    shown.zero.begin(doc);
  }
  for (Layer *layer : editable_layers(C)) {
    if (layer->is_reference() || !layer->has_drawing()) {
      continue;
    }
    VectorDrawing &drawing = layer->drawing;
    /* Lines from when they were clipped as they were drawn, not cut: they are drawn as they are now. */
    const std::vector<bool> selected = drawing_selected_shapes(drawing);
    for (size_t s = 0; s < selected.size(); s++) {
      if (selected[s] && drawing.shapes[s].style.brush.stay_inside_line_art) {
        drawing.shapes[s].style.brush.stay_inside_line_art = false;
        changed = true;
      }
    }
    if (const std::shared_ptr<const LineArtRegions> regions = line_art_regions(*C.document, *layer)) {
      walled = true;
      const RestKnown rest(*C.document, {layer});
      changed |= drawing_lines_keep(
          drawing, {},
          [&](const std::vector<float2> &path, float half) { return line_art_keep(*regions, path, half); }, regions->ps,
          thin, false, 0, layer_bent_apart(*C.document, *layer));
    }
  }
  if (!changed) {
    report(ReportType::Warning, walled ? "The selected lines are inside the line art already" :
                                         "Turn on Line Art for the layer to trim at, in its Layer tab");
    return OpStatus::Cancelled;
  }
  return shown.zero.finish() ? OpStatus::Finished : OpStatus::Cancelled;
}

static bool editable_with_selection_poll(Context &C)
{
  for (const Layer *layer : editable_layers(C)) {
    if (has_selection(layer->drawing)) {
      return true;
    }
  }
  return false;
}

void drawing_expand_selection_by_mode(Context &C, VectorDrawing &drawing)
{
  const SelectMode mode = C.wm->tool_settings.select_mode;
  if (!select_mode_shapes(mode)) {
    return;
  }
  /* Every shape with a point picked is picked whole; in Shape Group mode with its whole tree. */
  const std::vector<bool> touched = drawing_selected_shapes(drawing);
  std::vector<bool> whole(drawing.shapes.size(), false);
  for (int s = 0; s < int(drawing.shapes.size()); s++) {
    if (!touched[size_t(s)]) {
      continue;
    }
    if (mode == SelectMode::Shape) {
      whole[size_t(s)] = true;
      continue;
    }
    for (const int m : shape_tree_members(drawing, shape_tree_root(drawing, s))) {
      whole[size_t(m)] = true;
    }
  }
  for (int s = 0; s < int(drawing.shapes.size()); s++) {
    if (whole[size_t(s)]) {
      for (const int p : shape_points(drawing, drawing.shapes[size_t(s)])) {
        drawing.points[size_t(p)].selected = true;
      }
    }
  }
}

static void vector_operator(const char *idname, const char *name, const char *description, unsigned flag,
                            std::function<bool(Context &)> poll, std::function<OpStatus(Context &)> exec,
                            std::vector<OpProperty> props = {})
{
  OperatorType ot;
  ot.props = std::move(props);
  ot.idname = idname;
  ot.name = name;
  ot.description = description;
  ot.flag = flag;
  ot.poll = std::move(poll);
  ot.exec = std::move(exec);
  operators().add(std::move(ot));
}

static OpStatus lines_connect_exec(Context &C)
{
  Document &doc = *C.document;
  LineConnect how;
  how.max_gap = std::max(op_arg_float(C, "max_gap", CONNECT_GAP_DEFAULT), 0.0f);
  how.trim = !op_has_arg(C, "trim") || op_arg_bool(C, "trim");
  how.fill = !op_has_arg(C, "fill") || op_arg_bool(C, "fill");
  /* With X mirror editing the images are joined among themselves, each side its own shape. */
  const MirrorSelection mirrored = mirror_selection_begin(C);
  LineConnected all;
  int picked_shapes = 0;
  bool references = false;
  for (Layer *layer : editable_layers(C)) {
    if (!shapes_follow_points(*layer)) {
      references |= layer->is_reference();
      continue;
    }
    VectorDrawing &drawing = layer->drawing;
    drawing_ensure_ids(drawing);
    std::set<uint64_t> images;
    if (const auto added = mirrored.added.find(layer->id); added != mirrored.added.end()) {
      images.insert(added->second.begin(), added->second.end());
    }
    /* The shapes picked, then their images: those all of whose points are. */
    std::vector<uint64_t> sides[2];
    for (const Shape &shape : drawing.shapes) {
      bool whole = !shape.edges.empty() && shape.shown && !shape.hidden, own = false, axis = true;
      for (const ShapeEdge &e : shape.edges) {
        int ab[2];
        curve_segment_points(drawing.curves[size_t(e.curve)], e.segment, &ab[0], &ab[1]);
        for (const int p : ab) {
          whole &= drawing.points[size_t(p)].selected;
          /* (A point on the axis is both sides'.) */
          const bool on_axis = !images.empty() && std::fabs(point_setup_pos(drawing.points[size_t(p)]).x) < 1e-3f;
          own |= !on_axis && !images.contains(drawing.points[size_t(p)].id);
          axis &= on_axis;
        }
      }
      own |= axis;
      if (whole) {
        sides[own ? 0 : 1].push_back(shape.id);
      }
    }
    picked_shapes += int(sides[0].size() + sides[1].size());
    how.shown = layer_world_transform(doc, layer->id);
    uint64_t look = join_look(C, *layer);
    if (look == 0 && doc.active_shape_layer == layer->id) {
      look = doc.active_shape;
    }
    /* Picked on both sides (or along the axis, which is on both): joined all together, the same on each. */
    how.mirrored = false;
    how.either_side = layer_mirror_x_self(doc, layer->id);
    if (how.either_side) {
      for (const uint64_t id : sides[0]) {
        bool axis = true;
        for (const int p : shape_points(drawing, drawing.shapes[size_t(drawing_shape_index(drawing, id))])) {
          const int other = drawing_find_mirror_point(drawing, p, true, false);
          how.mirrored |= other >= 0 && drawing.points[size_t(other)].selected &&
                          !images.contains(drawing.points[size_t(other)].id);
          axis &= std::fabs(point_setup_pos(drawing.points[size_t(p)]).x) < 1e-3f;
        }
        how.mirrored |= axis;
      }
    }
    if (how.mirrored) {
      sides[0].insert(sides[0].end(), sides[1].begin(), sides[1].end());
      sides[1].clear();
    }
    /* The image, among `side`'s, of the shape the look is from (0: none). */
    const auto look_image = [&](const std::vector<uint64_t> &side) {
      uint64_t found = 0;
      const int from = drawing_shape_index(drawing, look);
      if (from >= 0 && !drawing.shapes[size_t(from)].edges.empty()) {
        const ShapeEdge e = drawing.shapes[size_t(from)].edges.front();
        int a, b;
        curve_segment_points(drawing.curves[size_t(e.curve)], e.segment, &a, &b);
        const int image = drawing_find_mirror_point(drawing, a, true, false);
        for (const Shape &shape : drawing.shapes) {
          for (const ShapeEdge &other : shape.edges) {
            curve_segment_points(drawing.curves[size_t(other.curve)], other.segment, &a, &b);
            if (image >= 0 && (a == image || b == image) && std::find(side.begin(), side.end(), shape.id) != side.end()) {
              found = shape.id;
            }
          }
        }
      }
      return found;
    };
    std::set<uint64_t> select;
    bool joined = false;
    for (const int side : {0, 1}) {
      how.look = side == 0 ? look : look_image(sides[1]);
      how.look_image = how.mirrored ? look_image(sides[0]) : 0;
      if (sides[side].empty()) {
        continue;
      }
      const LineConnected now = drawing_lines_connect(drawing, sides[side], how);
      all.lines += now.lines;
      all.joined += now.joined;
      all.joins += now.joins;
      all.closed += now.closed;
      all.nearest = all.nearest < 0.0f ? now.nearest : now.nearest < 0.0f ? all.nearest : std::min(all.nearest, now.nearest);
      all.loose += now.loose;
      if (now.joins == 0) {
        if (side == 0) {
          select.insert(now.ends.begin(), now.ends.end());
        }
        continue;
      }
      joined = true;
      if (side == 1) {
        continue;
      }
      select.insert(now.ends.begin(), now.ends.end());
      if (now.ends.empty()) {
        for (const Shape &shape : drawing.shapes) {
          if (std::find(now.shapes.begin(), now.shapes.end(), shape.id) != now.shapes.end()) {
            for (const ShapeEdge &e : shape.edges) {
              int a, b;
              curve_segment_points(drawing.curves[size_t(e.curve)], e.segment, &a, &b);
              select.insert({drawing.points[size_t(a)].id, drawing.points[size_t(b)].id});
            }
          }
        }
      }
      if (doc.active_layer == layer->id || doc.active_shape_layer == layer->id) {
        const bool kept = std::find(now.shapes.begin(), now.shapes.end(), look) != now.shapes.end();
        doc.active_shape_layer = layer->id;
        doc.active_shape = kept ? look : now.shapes.empty() ? 0 : now.shapes.front();
      }
    }
    if (joined) {
      for (MeshPoint &p : drawing.points) {
        p.selected = select.contains(p.id);
      }
    }
  }
  mirror_selection_end(C, mirrored);
  if (all.joins == 0) {
    char near[96];
    std::snprintf(near, sizeof(near), "Nothing to connect: the nearest loose ends are %.3g apart (Max Gap is %.3g)",
                  double(all.nearest), double(how.max_gap));
    report(ReportType::Warning, picked_shapes == 0 && references ? "A reference's lines are connected on its original" :
                                picked_shapes == 0               ? "Select the shapes to connect" :
                                all.lines == 0    ? "Nothing to connect: the selected shapes have no loose ends" :
                                all.nearest < 0.0f ? "Nothing to connect: no loose ends near enough to each other" :
                                                     std::string(near));
    return OpStatus::Cancelled;
  }
  const int gaps = (all.loose + 1) / 2;
  std::string said = all.joined == 1 ? std::string("Closed the line") :
                                       "Connected " + std::to_string(all.joined) + " strokes";
  if (gaps > 0) {
    said += ", " + std::to_string(gaps) + (gaps == 1 ? " gap" : " gaps") + " left open";
  }
  report(ReportType::Info, said);
  return OpStatus::Finished;
}

static constexpr unsigned UNDO = OPTYPE_REGISTER | OPTYPE_UNDO;
/* Done on the selected points' mirror images too while X mirror editing is on. */
static constexpr unsigned MIRRORED = UNDO | OPTYPE_MIRROR;

void vector_operators_register()
{
  /* --- Properties' Selected Points: its key buttons and its Width and Opacity, over every drawing being edited ---- */
  vector_operator(
      "mesh.points_keyframe", "Key Selected Points",
      "Key or unkey the selected points' position or width on this frame",
      UNDO, editable_with_selection_poll, [](Context &C) {
        Document &doc = *C.document;
        const std::string what = op_arg(C, "what", "POSITION"), mode = op_arg(C, "mode", "INSERT");
        if ((what != "POSITION" && what != "WIDTH") || (mode != "INSERT" && mode != "DELETE")) {
          report(ReportType::Error, "what is POSITION or WIDTH; mode is INSERT or DELETE");
          return OpStatus::Cancelled;
        }
        /* Edits not yet recorded belong to the frame they were made at. */
        animation_record(doc);
        int changed = 0;
        for (Layer *layer : editable_layers(C)) {
          if (!layer_keys_editable(doc, layer->id)) {
            continue;
          }
          std::vector<std::string> paths;
          for (int i = 0; i < int(layer->drawing.points.size()); i++) {
            const MeshPoint &p = layer->drawing.points[size_t(i)];
            /* Keyed here already: nothing to put in. */
            const bool keyed = (what == "POSITION" ? p.pos_keys.key_at(doc.frame_current) != nullptr :
                                                     p.radius_keys.key_at(doc.frame_current) != nullptr);
            if (mode == "INSERT" && keyed) {
              continue;
            }
            if (p.selected) {
              paths.push_back("points[" + std::to_string(i) + "]." + (what == "POSITION" ? "pos" : "radius"));
            }
          }
          if (!paths.empty()) {
            changed += std::abs(layer_toggle_keys(*layer, paths, doc.frame_current, mode == "INSERT" ? 1 : -1));
          }
        }
        if (changed == 0) {
          return OpStatus::Cancelled;
        }
        animation_evaluate_kept(doc);
        return OpStatus::Finished;
      });
  vector_operator("mesh.points_mean_set", "Set Selected Points",
                  "Set the selected points' mean width or opacity",
                  UNDO, editable_with_selection_poll, [](Context &C) {
                    const std::string what = op_arg(C, "what", "WIDTH");
                    const float value = op_arg_float(C, "value", -1.0f);
                    if ((what != "WIDTH" && what != "OPACITY") || !(value >= 0.0f)) {
                      report(ReportType::Error, "what is WIDTH or OPACITY; value is 0 or more");
                      return OpStatus::Cancelled;
                    }
                    /* A reference's widths and opacity follow its original unless its Edit Points is on. */
                    std::vector<Layer *> layers = editable_layers(C);
                    std::erase_if(layers, [](const Layer *l) { return l->is_reference() && !l->reference.edit_points; });
                    return points_mean_set(layers, what == "WIDTH", value) ? OpStatus::Finished : OpStatus::Cancelled;
                  });

  /* --- Handles --------------------------------------------------------------- */
  for (const bool align : {true, false}) {
    vector_operator(align ? "mesh.handles_align" : "mesh.handles_unalign", align ? "Align Handles" : "Unalign Handles",
                    align ? "Line up the selected points' handles and keep them in line"
                          : "Let the selected points' handles move separately again",
                    UNDO, editable_with_selection_poll, [align](Context &C) {
                      int changed = 0;
                      std::vector<uint64_t> ids;
                      for (const Layer *layer : editable_layers(C)) {
                        ids.push_back(layer->id);
                      }
                      const PartnerMirror partners = layer_mirror_partners_begin(*C.document, ids);
                      std::vector<std::pair<uint64_t, std::vector<std::tuple<int, int, AlignFollow>>>> aligned;
                      for (Layer *layer : editable_layers(C)) {
                        aligned.emplace_back(layer->id, std::vector<std::tuple<int, int, AlignFollow>>());
                        changed += drawing_align_selected_handles(layer->drawing, align, &aligned.back().second);
                        drawing_mirror_selected_handles(layer->drawing,
                                                        layer_mirror_x_self(*C.document, layer->id));
                      }
                      layer_mirror_partners_end(*C.document, partners);
                      if (align) {
                        /* Kept in line on every frame: keys (an action's too) that turn the two apart would still
                         * turn one by itself. The line made here is recorded first, then the keys agree with it. */
                        animation_record(*C.document);
                        bool rekeyed = false;
                        for (auto &[id, points] : aligned) {
                          Layer *layer = layer_find(*C.document, id);
                          if (!layer || layer->is_reference()) {
                            continue;
                          }
                          VectorDrawing &d = layer->drawing;
                          for (const auto &[c, i, follow] : points) {
                            CurvePoint &cp = d.curves[size_t(c)].points[size_t(i)];
                            rekeyed |= curve_point_align_keys(cp, follow);
                          }
                        }
                        if (rekeyed) {
                          animation_evaluate_kept(*C.document);
                          changed++;
                        }
                      }
                      return changed > 0 ? OpStatus::Finished : OpStatus::Cancelled;
                    });
  }

  /* Away from frame 0, Clear Location (Alt G) and Clear Rotation (Alt R) for points: the
   * selected points, or their handles (or a handle picked on its own), back to where the setup pose
   * and the action bone actions put them, their keys holding no change of their own. Picked bones take the
   * keys first. */
  for (const bool positions : {true, false}) {
    vector_operator(
        positions ? "mesh.clear_location" : "mesh.clear_handles", positions ? "Clear Location" : "Clear Handles",
        positions ? "Return the selected points to their setup pose on this frame (Alt G)"
                  : "Return the selected points' handles to their setup shape on this frame (Alt R)",
        MIRRORED,
        [](Context &C) { return C.document && C.document->frame_current != 0 && editable_with_selection_poll(C); },
        [positions](Context &C) {
          /* Amount: part of the way back; X and Y (Clear Location): only along those. */
          const float amount = std::clamp(op_arg_float(C, "amount", 1.0f), 0.0f, 1.0f);
          const bool along_x = op_arg(C, "x", "1") == "1", along_y = op_arg(C, "y", "1") == "1";
          const auto blend = [&](float2 from, float2 to, bool axes) {
            return float2(!axes || along_x ? from.x + (to.x - from.x) * amount : from.x,
                          !axes || along_y ? from.y + (to.y - from.y) * amount : from.y);
          };
          int changed = 0;
          for (Layer *layer : editable_layers(C)) {
            /* A copy's points are its original's: its own changes go with Reset to Original. */
            if (!layer->is_reference()) {
              const VectorDrawing was = layer->drawing;
              changed += drawing_clear_selected_pose(layer->drawing, positions, !positions);
              VectorDrawing &d = layer->drawing;
              for (size_t i = 0; i < d.points.size() && i < was.points.size(); i++) {
                d.points[i].pos = blend(was.points[i].pos, d.points[i].pos, true);
              }
              for (size_t c = 0; c < d.curves.size() && c < was.curves.size(); c++) {
                for (size_t i = 0; i < d.curves[c].points.size() && i < was.curves[c].points.size(); i++) {
                  CurvePoint &cp = d.curves[c].points[i];
                  const CurvePoint &old = was.curves[c].points[i];
                  /* Part of the way back turned and lengthened, so an aligned point's two stay in line. */
                  cp.handle_in = handle_blend(old.handle_in, cp.handle_in, amount);
                  cp.handle_out = handle_blend(old.handle_out, cp.handle_out, amount);
                  /* One handle of an aligned point cleared by itself: the other turns to stay in line, as a handle
                   * dragged by itself turns it (curve_point_move_handle). */
                  const bool point = d.points[size_t(cp.point)].selected;
                  if (!positions && cp.aligned && !point && cp.select_in != cp.select_out) {
                    const float2 &moved = cp.select_in ? cp.handle_in : cp.handle_out;
                    float2 &other = cp.select_in ? cp.handle_out : cp.handle_in;
                    if (moved != (cp.select_in ? old.handle_in : old.handle_out) && length(moved) > 1e-9f) {
                      other = -normalize(moved) * length(other);
                    }
                  }
                }
              }
            }
          }
          return changed > 0 ? OpStatus::Finished : OpStatus::Cancelled;
        },
        positions ? std::vector<OpProperty>{op_float_property("amount", "Amount",
                                                              "How much of the change from the setup pose goes: 1 all "
                                                              "of it",
                                                              "1", 0.0f, 1.0f, 0.01f),
                                            op_bool_property("x", "X", "Clear across (x)", "1"),
                                            op_bool_property("y", "Y", "Clear up (y)", "1")}
                  : std::vector<OpProperty>{op_float_property("amount", "Amount",
                                                              "How much of the change from the setup shape goes: 1 "
                                                              "all of it",
                                                              "1", 0.0f, 1.0f, 0.01f)});
  }

  /* Symmetrize (right-click on points): one side's points copied onto their partners on the other,
   * across the layer's vertical axis; adjustable in the ViewportActionPanel. */
  {
    OperatorType ot;
    ot.idname = "mesh.symmetrize";
    ot.name = "Symmetrize";
    ot.description = "Mirror the selected points across the layer's vertical axis";
    ot.flag = UNDO;
    ot.poll = editable_with_selection_poll;
    OpProperty direction;
    direction.name = "direction";
    direction.label = "Direction";
    direction.description = "Which side is copied onto the other";
    direction.items = {{"RIGHT_TO_LEFT", "Right to Left"}, {"LEFT_TO_RIGHT", "Left to Right"}};
    direction.fallback = "RIGHT_TO_LEFT";
    /* A layer named for a side is copied onto its partner: no side to pick. */
    direction.visible = [](const OpArgs &args) {
      const auto it = args.find("direction");
      return it == args.end() || it->second != "SIDE";
    };
    OpProperty threshold;
    threshold.name = "threshold";
    threshold.label = "Threshold";
    threshold.description = "How near the axis a point must be to count as on it";
    threshold.kind = OpProperty::Kind::Float;
    threshold.fallback = "0.01";
    threshold.min = 0.0f;
    threshold.max = 10.0f;
    threshold.step = 0.001f;
    OpProperty weights;
    weights.name = "weights";
    weights.label = "Weights";
    weights.description = "Copy the bone weights too, to the other side's bones (_L and _R)";
    weights.kind = OpProperty::Kind::Bool;
    weights.fallback = "0";
    const auto matching = [](const OpArgs &args) {
      const auto it = args.find("match_shape");
      return it != args.end() && (it->second == "1" || it->second == "True" || it->second == "true");
    };
    /* Weights hold on every frame, and a shape matched here has other partners than the setup's. */
    weights.visible = [matching](const OpArgs &args) { return !matching(args); };
    OpProperty match_shape = op_bool_property(
        "match_shape", "Match Current Shape",
        "Mirror the shape as it shows on this frame, through its bones",
        "1");
    match_shape.enabled = [](Context &C) { return C.document->frame_current != 0; };
    match_shape.disabled_why = "On frame 0 the points already pair where they are";
    OpProperty axis;
    axis.name = "axis";
    axis.label = "Axis";
    axis.description = "Mirror across the layer's own axis or the selected points' middle";
    axis.items = {{"LAYER", "Layer Axis"}, {"SELECTION", "Middle of Selection"}};
    axis.fallback = "LAYER";
    axis.visible = matching;
    ot.props = {direction, threshold, weights, match_shape, axis};
    ot.exec = [](Context &C) {
      Document &doc = *C.document;
      const std::string direction = op_arg(C, "direction", "SIDE");
      bool right_to_left = direction != "LEFT_TO_RIGHT";
      const float threshold = op_arg_float(C, "threshold", 0.01f);
      const bool setup = doc.frame_current == 0;
      const bool told = op_has_arg(C, "match_shape");
      /* Weights hold on every frame, so a script asking for them means the setup's pairs. */
      bool match_shape = !setup && (told ? op_arg_bool(C, "match_shape") : !op_arg_bool(C, "weights"));
      bool middle = op_arg(C, "axis", "LAYER") == "SELECTION";
      const auto match_of = [&](const Layer &layer) {
        SymmetrizeMatch match;
        match.skins = layer_point_skins(doc, layer);
        match.middle = middle;
        return match;
      };
      std::vector<Layer *> layers;
      for (Layer *layer : editable_layers(C)) {
        if (!layer->is_reference() && has_selection(layer->drawing)) {
          layers.push_back(layer);
        }
      }
      /* A sided layer (Ear_L) symmetrizes with its partner (Ear_R) across the pair's axis; a pair
       * once, whichever of them is edited. */
      std::map<uint64_t, Layer *> partner_of;
      /* The active layer first: with both of a pair edited, it is the one copied. */
      std::stable_partition(layers.begin(), layers.end(), [&](const Layer *l) { return l->id == doc.active_layer; });
      for (auto it = layers.begin(); it != layers.end();) {
        Layer *partner = layer_mirror_partner(doc, (*it)->id);
        if (partner && partner->type == LayerType::Vector &&
            !(partner->is_reference() && !partner->reference.edit_points))
        {
          if (!partner_of.count(partner->id)) {
            partner_of[(*it)->id] = partner;
          }
          it = layers.erase(it);
          continue;
        }
        ++it;
      }
      /* Not told which way: each sided layer is copied onto its partner, wherever on the page it is, and drawings with
       * no side edited along with it go from the side it is on. Run on one with no side, the right makes the left. */
      const bool by_layer = direction != "LEFT_TO_RIGHT" && direction != "RIGHT_TO_LEFT" &&
                            (layers.empty() || partner_of.count(doc.active_layer) > 0);
      if (by_layer && !layers.empty()) {
        right_to_left = layer_selection_on_right(doc, *layer_find(doc, doc.active_layer));
      }
      const SymmetrizeFrom from = by_layer      ? SymmetrizeFrom::Layer :
                                  right_to_left ? SymmetrizeFrom::Right :
                                                  SymmetrizeFrom::Left;
      op_arg_used(C, "direction", by_layer ? "SIDE" : right_to_left ? "RIGHT_TO_LEFT" : "LEFT_TO_RIGHT");
      /* Whether everything pairs up, by the setup's sides or by the shape (tried on copies). */
      const auto pairs_up = [&](bool matching) {
        for (auto &[id, partner] : partner_of) {
          Layer trial = *layer_find(doc, id), trial_partner = *partner;
          const SymmetrizeMatch match = matching ? match_of(trial) : SymmetrizeMatch();
          const SymmetrizeMatch partner_match = matching ? match_of(trial_partner) : SymmetrizeMatch();
          if (!layer_symmetrize_with_partner(doc, trial, trial_partner, from, threshold, setup, nullptr, nullptr,
                                             matching ? &match : nullptr, matching ? &partner_match : nullptr)
                   .done)
          {
            return false;
          }
        }
        for (Layer *layer : layers) {
          VectorDrawing trial = layer->drawing;
          const SymmetrizeMatch match = matching ? match_of(*layer) : SymmetrizeMatch();
          if (!drawing_symmetrize(trial, right_to_left, threshold, setup, nullptr, matching ? &match : nullptr).done) {
            return false;
          }
        }
        return true;
      };
      /* Not told which way (the menu): points the shape can't pair go by the setup's pairs, else across the middle of
       * the selection, as a run that stops here would open no panel to pick those in. The panel shows what ran. */
      if (!told && match_shape && !pairs_up(true)) {
        if (pairs_up(false)) {
          match_shape = false;
          report(ReportType::Info, "Symmetrize went by the setup's pairs (these points aren't even on this frame)");
        }
        else if (!op_has_arg(C, "axis")) {
          middle = true;
          if (pairs_up(true)) {
            report(ReportType::Info, "Symmetrize went across the middle of the selection (these points aren't even "
                                     "across the layer's axis)");
          }
          else {
            middle = false;
          }
        }
      }
      if (!told) {
        op_arg_used(C, "match_shape", match_shape ? "1" : "0");
        op_arg_used(C, "axis", middle ? "SELECTION" : "LAYER");
      }
      const bool weights = !match_shape && op_arg_bool(C, "weights");
      /* A locked partner is copied from, never onto: a pair that would change it is left out. */
      std::vector<uint64_t> locked_out;
      const Layer *first_locked = nullptr;
      /* Each layer has to pair up before any changes. */
      for (auto &[id, partner] : partner_of) {
        Layer trial = *layer_find(doc, id), trial_partner = *partner;
        std::vector<int> unmatched;
        const SymmetrizeMatch match = match_shape ? match_of(trial) : SymmetrizeMatch();
        const SymmetrizeMatch partner_match = match_shape ? match_of(trial_partner) : SymmetrizeMatch();
        const SymmetrizeResult r = layer_symmetrize_with_partner(doc, trial, trial_partner, from, threshold,
                                                                 setup, nullptr, &unmatched,
                                                                 match_shape ? &match : nullptr,
                                                                 match_shape ? &partner_match : nullptr);
        if (!r.done) {
          Layer *layer = layer_find(doc, id);
          for (MeshPoint &p : layer->drawing.points) {
            p.selected = false;
          }
          for (const int i : unmatched) {
            layer->drawing.points[i].selected = true;
          }
          C.undo->mark_changed();
          report_banner(ReportType::Warning,
                        "Symmetrize: \"" + layer->name + "\" has more selected points than \"" + partner->name +
                            "\" has points to pair them with",
                        "Select as many points as its partner layer has on the other side", "Uneven sides");
          return OpStatus::Cancelled;
        }
        if (partner->locked && !(trial_partner.drawing == partner->drawing)) {
          locked_out.push_back(id);
          first_locked = first_locked ? first_locked : partner;
        }
      }
      for (const uint64_t id : locked_out) {
        partner_of.erase(id);
      }
      if (first_locked && layers.empty() && partner_of.empty()) {
        layer_locked_refused(*first_locked);
        return OpStatus::Cancelled;
      }
      for (Layer *layer : layers) {
        VectorDrawing trial = layer->drawing;
        const SymmetrizeMatch match = match_shape ? match_of(*layer) : SymmetrizeMatch();
        const SymmetrizeResult r = drawing_symmetrize(trial, right_to_left, threshold, setup, nullptr,
                                                      match_shape ? &match : nullptr);
        if (!r.done) {
          for (MeshPoint &p : layer->drawing.points) {
            p.selected = false;
          }
          for (const int i : r.unmatched) {
            layer->drawing.points[i].selected = true;
          }
          C.undo->mark_changed();
          /* Off frame 0 the sides counted may not be the ones on view. */
          const std::string side_counts = std::to_string(r.right) + " on the right, " + std::to_string(r.left) +
                                          " on the left" + (setup ? "" : match_shape ? " on this frame" : " in the setup pose");
          report_banner(ReportType::Warning,
                        "Symmetrize: \"" + layer->name + "\" has " + side_counts +
                            " (off the axis); each point needs a partner on the other side",
                        side_counts + ": select the same number on each side (the ones without a partner are "
                                      "selected now)",
                        "Uneven sides");
          return OpStatus::Cancelled;
        }
      }
      for (Layer *layer : layers) {
        std::map<uint64_t, uint64_t> flip;
        if (weights) {
          if (const Layer *armature = layer_armature(doc, layer->id)) {
            for (const Bone &b : armature->bones) {
              const Bone *other = bone_find_by_name(*armature, bone_mirror_name(b.name));
              flip[b.id] = other ? other->id : b.id;
            }
          }
        }
        const SymmetrizeMatch match = match_shape ? match_of(*layer) : SymmetrizeMatch();
        drawing_symmetrize(layer->drawing, right_to_left, threshold, setup, weights ? &flip : nullptr,
                           match_shape ? &match : nullptr);
      }
      for (auto &[id, partner] : partner_of) {
        Layer *layer = layer_find(doc, id);
        std::map<uint64_t, uint64_t> flip;
        if (weights) {
          if (const Layer *armature = layer_armature(doc, layer->id)) {
            for (const Bone &b : armature->bones) {
              const Bone *other = bone_find_by_name(*armature, bone_mirror_name(b.name));
              flip[b.id] = other ? other->id : b.id;
            }
          }
        }
        const SymmetrizeMatch match = match_shape ? match_of(*layer) : SymmetrizeMatch();
        const SymmetrizeMatch partner_match = match_shape ? match_of(*partner) : SymmetrizeMatch();
        layer_symmetrize_with_partner(doc, *layer, *partner, from, threshold, setup,
                                      weights ? &flip : nullptr, nullptr, match_shape ? &match : nullptr,
                                      match_shape ? &partner_match : nullptr);
      }
      if (first_locked) {
        report(ReportType::Warning, layers_locked_left_text(locked_out.size()));
      }
      return layers.empty() && partner_of.empty() ? OpStatus::Cancelled : OpStatus::Finished;
    };
    operators().add(std::move(ot));
  }

  /* --- Selection ------------------------------------------------------------- */
  vector_operator("mesh.select_all", "Select All", "Select every point in the active layer", UNDO, editable_poll,
                  [](Context &C) {
                    for (Layer *layer : editable_layers(C)) {
                      for (MeshPoint &p : layer->drawing.points) {
                        p.selected = true;
                      }
                      /* Every edge too, those Edges mode left out among them. */
                      drawing_edge_deselected_mend(layer->drawing, true);
                    }
                    return OpStatus::Finished;
                  });
  vector_operator("mesh.select_none", "Deselect All", "Deselect every point in the active layer", UNDO,
                  editable_poll, [](Context &C) {
                    for (Layer *layer : editable_layers(C)) {
                      for (MeshPoint &p : layer->drawing.points) {
                        p.selected = false;
                      }
                      drawing_deselect_handles(layer->drawing);
                    }
                    return OpStatus::Finished;
                  });
  vector_operator("mesh.select_invert", "Invert Selection", "Select the unselected points and deselect the rest",
                  UNDO, editable_poll, [](Context &C) {
                    const bool edges = C.wm->tool_settings.select_mode == SelectMode::Edge;
                    for (Layer *layer : editable_layers(C)) {
                      VectorDrawing &drawing = layer->drawing;
                      if (edges) {
                        /* Edges mode inverts the edges: the others picked, with their points. */
                        std::vector<ShapeEdge> others;
                        for (int c = 0; c < int(drawing.curves.size()); c++) {
                          for (int s = 0; s < drawing.curves[size_t(c)].segment_count(); s++) {
                            if (!drawing_edge_selected(drawing, drawing.curves[size_t(c)], s)) {
                              others.push_back({c, s});
                            }
                          }
                        }
                        drawing_edges_select(drawing, others);
                        continue;
                      }
                      for (MeshPoint &p : drawing.points) {
                        p.selected = !p.selected;
                      }
                    }
                    return OpStatus::Finished;
                  });

  for (const bool deselect : {false, true}) {
    vector_operator(
        deselect ? "mesh.deselect_linked_pick" : "mesh.select_linked_pick",
        deselect ? "Deselect Linked" : "Select Linked",
        deselect ? "Deselect the shape or curve under the mouse" : "Select the whole shape or curve under the mouse",
        UNDO,
        [](Context &C) { return editable_poll(C) && C.wm->mouse_in_viewport; },
        [deselect](Context &C) {
          /* The first editable layer with a shape or curve under the mouse, active one first. */
          for (Layer *layer : editable_layers(C)) {
            VectorDrawing &drawing = layer->drawing;
            const Transform2D to_layer = layer_world_transform(*C.document, layer->id).inverted();
            const float2 mouse = to_layer.apply(C.wm->mouse_document);
            const float radius = 0.03f * to_layer.scale();
            std::vector<int> points;
            if (const int s = layer_shown_shape_pick(*C.document, *layer, mouse, radius); s >= 0) {
              for (const ShapeEdge &e : drawing.shapes[s].edges) {
                int a, b;
                curve_segment_points(drawing.curves[e.curve], e.segment, &a, &b);
                points.push_back(a);
                points.push_back(b);
              }
            }
            else {
              ShapeEdge edge;
              float t;
              if (!layer_shown_segment_pick(*C.document, *layer, mouse, radius, &edge, &t)) {
                continue;
              }
              for (const CurvePoint &cp : drawing.curves[edge.curve].points) {
                points.push_back(cp.point);
              }
            }
            for (int p : points) {
              drawing.points[p].selected = !deselect;
            }
            return OpStatus::Finished;
          }
          return OpStatus::Cancelled;
        });
  }

  const auto select_mode_op = [](const char *idname, const char *name, const char *description, SelectMode mode) {
    OperatorType ot;
    ot.idname = idname;
    ot.name = name;
    ot.description = description;
    ot.exec = [mode](Context &C) {
      C.wm->tool_settings.select_mode = mode;
      for (Layer *layer : editable_layers(C)) {
        /* Outside Edges mode an edge is picked by its points alone. */
        if (mode != SelectMode::Edge) {
          drawing_edge_deselected_mend(layer->drawing, true);
        }
        drawing_expand_selection_by_mode(C, layer->drawing);
      }
      return OpStatus::Finished;
    };
    operators().add(std::move(ot));
  };
  select_mode_op("mesh.select_mode_point", "Point Selection Mode", "Clicking selects points", SelectMode::Point);
  select_mode_op("mesh.select_mode_edge", "Edge Selection Mode", "Clicking selects edges", SelectMode::Edge);
  select_mode_op("mesh.select_mode_shape", "Shape Selection Mode", "Clicking selects shapes", SelectMode::Shape);
  select_mode_op("mesh.select_mode_shape_group", "Shape Group Selection Mode",
                 "Clicking selects shape groups: a shape with its sub shapes", SelectMode::ShapeGroup);

  /* --- Editing ----------------------------------------------------------------- */
  vector_operator("mesh.delete", "Delete Points",
                  "Delete the selected points, or in Edges mode the selected edges",
                  MIRRORED, editable_with_selection_poll, [](Context &C) {
                    const bool edges = C.wm->tool_settings.select_mode == SelectMode::Edge;
                    for (Layer *layer : editable_layers(C)) {
                      VectorDrawing &drawing = layer->drawing;
                      const std::map<uint64_t, int> parts = drawing_point_parts(drawing);
                      if (edges) {
                        drawing_delete_edges(drawing, drawing_selected_edges(drawing));
                        split_shapes_after(C, *layer, parts);
                        continue;
                      }
                      std::vector<bool> remove(drawing.points.size());
                      for (size_t i = 0; i < drawing.points.size(); i++) {
                        remove[i] = drawing.points[i].selected;
                      }
                      drawing_remove_points(drawing, remove);
                      split_shapes_after(C, *layer, parts);
                    }
                    return OpStatus::Finished;
                  });

  /* --- Point groups, on the active layer's drawing --------------------------------------------- */
  const auto group_drawing = [](Context &C) -> VectorDrawing * {
    Layer *layer = nullptr;
    VectorDrawing *drawing = editable_drawing(C, &layer);
    return drawing && layer->type == LayerType::Vector && !layer->is_reference() ? drawing : nullptr;
  };
  const auto has_group = [group_drawing](Context &C) {
    const VectorDrawing *d = group_drawing(C);
    return d && !d->groups.empty();
  };
  /* The group given by index= (a number) or group= (its name), or the active one; -1, saying so, for one not there. */
  const auto group_of = [](Context &C, VectorDrawing &d) -> int {
    if (op_has_arg(C, "index")) {
      const int i = op_arg_int(C, "index", -1);
      if (i >= 0 && i < int(d.groups.size())) {
        return i;
      }
      report(ReportType::Error, "No point group in that place");
      return -1;
    }
    if (op_has_arg(C, "group")) {
      const std::string name = op_arg(C, "group");
      for (int i = 0; i < int(d.groups.size()); i++) {
        if (d.groups[size_t(i)].name == name) {
          return i;
        }
      }
      report(ReportType::Error, "No point group called \"" + name + "\"");
      return -1;
    }
    return d.groups.empty() ? -1 : std::clamp(d.active_group, 0, int(d.groups.size()) - 1);
  };
  vector_operator("mesh.point_group_add", "Add Point Group",
                  "Add a point group to the active layer",
                  UNDO, [group_drawing](Context &C) { return group_drawing(C) != nullptr; },
                  [group_drawing](Context &C) {
                    VectorDrawing &d = *group_drawing(C);
                    PointGroup g;
                    g.name = drawing_group_unique_name(d, op_arg(C, "name", "Group"));
                    d.groups.push_back(std::move(g));
                    d.active_group = int(d.groups.size()) - 1;
                    return OpStatus::Finished;
                  });
  vector_operator("mesh.point_group_remove", "Remove Point Group",
                  "Remove a point group; its points stay",
                  UNDO, has_group, [group_drawing, group_of](Context &C) {
                    VectorDrawing &d = *group_drawing(C);
                    const int i = group_of(C, d);
                    if (i < 0) {
                      return OpStatus::Cancelled;
                    }
                    d.groups.erase(d.groups.begin() + i);
                    d.active_group = std::clamp(d.active_group > i ? d.active_group - 1 : d.active_group, 0,
                                                std::max(0, int(d.groups.size()) - 1));
                    return OpStatus::Finished;
                  });
  vector_operator("mesh.point_group_set", "Point Group Settings",
                  "Rename, activate or lock a point group",
                  UNDO, has_group, [group_drawing, group_of](Context &C) {
                    VectorDrawing &d = *group_drawing(C);
                    const int i = group_of(C, d);
                    if (i < 0) {
                      return OpStatus::Cancelled;
                    }
                    if (op_has_arg(C, "name")) {
                      const std::string name = op_arg(C, "name");
                      if (name.empty()) {
                        report(ReportType::Warning, "A point group needs a name");
                        return OpStatus::Cancelled;
                      }
                      if (const std::string was = d.groups[size_t(i)].name; name != was) {
                        const std::string now = drawing_group_unique_name(d, name);
                        d.groups[size_t(i)].name = now;
                        Layer *layer = nullptr;
                        editable_drawing(C, &layer);
                        /* (The layer's other drawings have it by that name too.) */
                        frame_drawings_each(*layer, [&](VectorDrawing &other) {
                          for (PointGroup &g : other.groups) {
                            if (g.name == was && drawing_group_unique_name(other, now) == now) {
                              g.name = now;
                            }
                          }
                        });
                        /* The modifiers that go by it, those of its live copies too (a copy's copy is one of the original's): they
                         * have its groups. */
                        for (const Layer *l : document_layers_flat(*C.document)) {
                          if (l->id != layer->id && !(l->is_reference() && l->reference_source == layer->id)) {
                            continue;
                          }
                          for (Modifier &m : layer_find(*C.document, l->id)->modifiers) {
                            for (std::string *used : {&m.bevel_group, &m.subdiv_group, &m.follow_limit_group}) {
                              if (*used == was) {
                                *used = now;
                              }
                            }
                          }
                        }
                      }
                    }
                    if (op_arg_bool(C, "active")) {
                      d.active_group = i;
                    }
                    if (op_has_arg(C, "lock")) {
                      d.groups[size_t(i)].locked = op_arg_bool(C, "lock");
                    }
                    return OpStatus::Finished;
                  });
  vector_operator("mesh.point_group_assign", "Assign to Point Group",
                  "Put the selected points in the active point group",
                  MIRRORED, has_group, [group_drawing, group_of](Context &C) {
                    VectorDrawing &d = *group_drawing(C);
                    const int i = group_of(C, d);
                    if (i < 0) {
                      return OpStatus::Cancelled;
                    }
                    if (d.groups[size_t(i)].locked) {
                      report(ReportType::Warning, "\"" + d.groups[size_t(i)].name + "\" is locked");
                      return OpStatus::Cancelled;
                    }
                    drawing_ensure_ids(d);
                    const float w = std::clamp(op_arg_float(C, "weight", 1.0f), 0.0f, 1.0f);
                    int n = 0;
                    for (const MeshPoint &p : d.points) {
                      if (p.selected) {
                        d.groups[size_t(i)].weights[p.id] = w;
                        n++;
                      }
                    }
                    if (n == 0) {
                      report(ReportType::Warning, "Select the points to put in the group");
                      return OpStatus::Cancelled;
                    }
                    return OpStatus::Finished;
                  });
  vector_operator("mesh.point_group_unassign", "Remove from Point Group",
                  "Take the selected points out of the active point group",
                  MIRRORED, has_group, [group_drawing, group_of](Context &C) {
                    VectorDrawing &d = *group_drawing(C);
                    const int i = group_of(C, d);
                    if (i < 0) {
                      return OpStatus::Cancelled;
                    }
                    PointGroup &g = d.groups[size_t(i)];
                    if (g.locked) {
                      report(ReportType::Warning, "\"" + g.name + "\" is locked");
                      return OpStatus::Cancelled;
                    }
                    int n = 0;
                    for (const MeshPoint &p : d.points) {
                      if (p.selected) {
                        n += int(g.weights.erase(p.id));
                      }
                    }
                    return n ? OpStatus::Finished : OpStatus::Cancelled;
                  });
  vector_operator("mesh.point_group_move", "Move Point Group",
                  "Move the active point group up or down the list",
                  UNDO, has_group, [group_drawing, group_of](Context &C) {
                    VectorDrawing &d = *group_drawing(C);
                    const int i = group_of(C, d);
                    const int to = i + (op_arg_int(C, "direction", 1) < 0 ? -1 : 1);
                    if (i < 0 || to < 0 || to >= int(d.groups.size())) {
                      return OpStatus::Cancelled;
                    }
                    std::swap(d.groups[size_t(i)], d.groups[size_t(to)]);
                    d.active_group = to;
                    return OpStatus::Finished;
                  });
  vector_operator("mesh.point_group_copy", "Copy Point Group",
                  "Duplicate the active point group",
                  UNDO, has_group, [group_drawing, group_of](Context &C) {
                    VectorDrawing &d = *group_drawing(C);
                    const int i = group_of(C, d);
                    if (i < 0) {
                      return OpStatus::Cancelled;
                    }
                    PointGroup copy = d.groups[size_t(i)];
                    copy.name = drawing_group_unique_name(d, copy.name + "_copy");
                    copy.locked = false;
                    d.groups.insert(d.groups.begin() + i + 1, std::move(copy));
                    d.active_group = i + 1;
                    return OpStatus::Finished;
                  });
  vector_operator("mesh.point_group_sort", "Sort Point Groups by Name", "Put the point groups in order of their names",
                  UNDO, has_group, [group_drawing](Context &C) {
                    VectorDrawing &d = *group_drawing(C);
                    const std::string active = d.groups[size_t(std::clamp(d.active_group, 0, int(d.groups.size()) - 1))].name;
                    std::stable_sort(d.groups.begin(), d.groups.end(),
                                     [](const PointGroup &a, const PointGroup &b) { return a.name < b.name; });
                    for (int i = 0; i < int(d.groups.size()); i++) {
                      if (d.groups[size_t(i)].name == active) {
                        d.active_group = i;
                      }
                    }
                    return OpStatus::Finished;
                  });
  vector_operator("mesh.point_group_unassign_all", "Remove from All Point Groups",
                  "Take the selected points out of every point group that isn't locked",
                  UNDO, has_group, [group_drawing](Context &C) {
                    VectorDrawing &d = *group_drawing(C);
                    int n = 0;
                    for (PointGroup &g : d.groups) {
                      for (const MeshPoint &p : d.points) {
                        if (p.selected && !g.locked) {
                          n += int(g.weights.erase(p.id));
                        }
                      }
                    }
                    return n ? OpStatus::Finished : OpStatus::Cancelled;
                  });
  vector_operator("mesh.point_group_remove_all", "Delete All Point Groups",
                  "Remove every point group; the points stay",
                  UNDO, has_group, [group_drawing](Context &C) {
                    VectorDrawing &d = *group_drawing(C);
                    const bool unlocked = op_arg_bool(C, "unlocked");
                    std::erase_if(d.groups, [&](const PointGroup &g) { return !unlocked || !g.locked; });
                    d.active_group = 0;
                    return OpStatus::Finished;
                  });
  vector_operator("mesh.point_group_lock_all", "Lock All Point Groups",
                  "Lock or unlock every point group",
                  UNDO, has_group, [group_drawing](Context &C) {
                    VectorDrawing &d = *group_drawing(C);
                    const bool lock = !op_has_arg(C, "lock") || op_arg_bool(C, "lock");
                    for (PointGroup &g : d.groups) {
                      g.locked = lock;
                    }
                    return OpStatus::Finished;
                  });
  for (const bool select : {true, false}) {
    vector_operator(select ? "mesh.point_group_select" : "mesh.point_group_deselect",
                    select ? "Select Point Group" : "Deselect Point Group",
                    select ? "Select the points in the active point group (adding to the selection)"
                           : "Deselect the points in the active point group",
                    UNDO, has_group, [group_drawing, group_of, select](Context &C) {
                      VectorDrawing &d = *group_drawing(C);
                      const int i = group_of(C, d);
                      if (i < 0) {
                        return OpStatus::Cancelled;
                      }
                      const PointGroup &g = d.groups[size_t(i)];
                      for (MeshPoint &p : d.points) {
                        if (g.weights.contains(p.id)) {
                          p.selected = select;
                        }
                      }
                      return OpStatus::Finished;
                    });
  }

  /* What the X menu, the Delete menu, offers: each whatever the selection mode is. */
  vector_operator("mesh.delete_points", "Delete Points", "Delete the selected points and the curves left too short",
                  MIRRORED, editable_with_selection_poll, [](Context &C) {
                    /* A reference keeps its original's points (deleted there, they came back): not its. */
                    bool removed = false;
                    for (Layer *layer : editable_layers(C)) {
                      if (layer->is_reference()) {
                        continue;
                      }
                      const std::map<uint64_t, int> parts = drawing_point_parts(layer->drawing);
                      std::vector<bool> remove(layer->drawing.points.size());
                      for (size_t i = 0; i < layer->drawing.points.size(); i++) {
                        remove[i] = layer->drawing.points[i].selected;
                        removed |= remove[i];
                      }
                      drawing_remove_points(layer->drawing, remove);
                      split_shapes_after(C, *layer, parts);
                    }
                    return removed ? OpStatus::Finished : OpStatus::Cancelled;
                  });
  vector_operator("mesh.make_segment", "Make Segment",
                  "Join the two selected points with a segment, or fill selected loops (F)",
                  UNDO, editable_with_selection_poll, [](Context &C) {
                    int made = 0;
                    const Style style = C.wm ? C.wm->tool_settings.style : Style();
                    each_mirror_side(C, [&](Layer &layer) {
                      const std::vector<int> picked = drawing_selected_points(layer.drawing);
                      std::vector<bool> was_closed;
                      for (const Curve &curve : layer.drawing.curves) {
                        was_closed.push_back(curve.closed);
                      }
                      const uint64_t look = join_look(C, layer);
                      if (picked.size() == 2 && drawing_make_segment(layer.drawing, picked[0], picked[1], C.document->frame_current))
                      {
                        /* The curve it closed, with nothing on it, shows as a shape. Joining two curves (their number
                         * one less) closes none. */
                        std::vector<bool> closed(layer.drawing.curves.size(), false);
                        if (was_closed.size() == closed.size()) {
                          for (size_t c = 0; c < closed.size(); c++) {
                            closed[c] = layer.drawing.curves[c].closed && !was_closed[c];
                          }
                        }
                        drawing_fill_bare_loops(layer.drawing, style, closed);
                        join_shapes_after(C, layer, look, closed);
                        made++;
                      }
                    });
                    if (!made) {
                      /* Whole loops picked: a fill of each that has none, then one fill of them all, as F
                       * fills a loop. */
                      int filled = 0;
                      bool intersects = false;
                      each_mirror_side(C, [&](Layer &layer) {
                        filled += drawing_fill_loops(layer.drawing, style);
                        made += drawing_join_fills(layer.drawing, &intersects) > 0;
                      });
                      if (intersects) {
                        report(ReportType::Warning, JOIN_FILLS_INTERSECT);
                      }
                      if (made || filled) {
                        C.undo_name = made ? "Join Fills" : "Fill Loop";
                        return OpStatus::Finished;
                      }
                      if (!intersects) {
                        report(ReportType::Warning, "Select two points not already joined by a segment, or whole loops to "
                                                    "fill");
                      }
                      return OpStatus::Cancelled;
                    }
                    return OpStatus::Finished;
                  });
  vector_operator("mesh.join_fills", "Join Fills",
                  "Make one shape of the selected loops, inner loops cutting holes",
                  UNDO, editable_with_selection_poll, [](Context &C) {
                    int joined = 0;
                    bool intersects = false;
                    each_mirror_side(C, [&](Layer &layer) {
                      joined += drawing_join_fills(layer.drawing, &intersects) > 0;
                    });
                    if (intersects || !joined) {
                      report(ReportType::Warning, intersects ? JOIN_FILLS_INTERSECT :
                                                               "Select two or more whole loops to fill together");
                    }
                    if (!joined) {
                      return OpStatus::Cancelled;
                    }
                    return OpStatus::Finished;
                  });
  vector_operator("mesh.connect_lines", "Connect Lines",
                  "Join the selected strokes into one shape, end to nearest end, closing it where they go all the way "
                  "round",
                  UNDO, editable_with_selection_poll, lines_connect_exec,
                  {op_float_property("max_gap", "Max Gap", "Ends this near each other are joined", "0.1", 0.0f, 10.0f,
                                     0.005f),
                   op_bool_property("trim", "Trim Overshoot",
                                    "Strokes that cross just before their ends meet where they cross, the tails past it "
                                    "taken off",
                                    "1"),
                   op_bool_property("fill", "Fill", "Fill an outline that goes all the way round", "1")});
  vector_operator("mesh.trim_to_line_art", "Trim to Line Art",
                  "Cut the selected lines where they cross the Line Art layers' lines, each staying in the area most of "
                  "it is in",
                  MIRRORED, editable_with_selection_poll, trim_to_line_art_exec,
                  {op_bool_property("thin", "Thin to Fit",
                                    "Narrow a line where its side pokes out past the line art", "0")});
  vector_operator("mesh.separate_fills", "Separate Fills",
                  "Split each selected shape into a shape per loop",
                  UNDO, editable_with_selection_poll, [](Context &C) {
                    int made = 0;
                    each_mirror_side(C, [&](Layer &layer) {
                      made += drawing_separate_fills(layer.drawing, layer_bent_apart(*C.document, layer));
                    });
                    if (!made) {
                      report(ReportType::Warning, "Select a shape of several loops to separate (an Exclude sub shape that "
                                                  "can lie over them all keeps them one)");
                      return OpStatus::Cancelled;
                    }
                    return OpStatus::Finished;
                  });
  vector_operator("mesh.delete_edges", "Delete Edges",
                  "Delete the segments between selected points, keeping the points",
                  MIRRORED, editable_with_selection_poll, [](Context &C) {
                    int deleted = 0;
                    for (Layer *layer : editable_layers(C)) {
                      if (layer->is_reference()) {
                        continue;
                      }
                      const std::map<uint64_t, int> parts = drawing_point_parts(layer->drawing);
                      deleted += drawing_delete_edges(layer->drawing, drawing_selected_edges(layer->drawing));
                      split_shapes_after(C, *layer, parts);
                    }
                    return deleted ? OpStatus::Finished : OpStatus::Cancelled;
                  });
  vector_operator("mesh.dissolve_points", "Dissolve Points",
                  "Remove the selected points, keeping the lines and shapes whole",
                  MIRRORED, editable_with_selection_poll, [](Context &C) {
                    bool dissolved = false;
                    for (Layer *layer : editable_layers(C)) {
                      if (layer->is_reference()) {
                        continue;
                      }
                      VectorDrawing &drawing = layer->drawing;
                      /* All at once, so a run of neighbouring points is fitted as one span. */
                      std::vector<int> selected;
                      for (int i = 0; i < int(drawing.points.size()); i++) {
                        if (drawing.points[i].selected) {
                          selected.push_back(i);
                        }
                      }
                      dissolved |= !selected.empty();
                      const std::map<uint64_t, int> parts = drawing_point_parts(drawing);
                      drawing_dissolve_points(drawing, selected);
                      split_shapes_after(C, *layer, parts);
                    }
                    return dissolved ? OpStatus::Finished : OpStatus::Cancelled;
                  });
  {
    /* Subdivide (right-click on points): each segment between two selected points cut into
     * number_cuts + 1 pieces, keeping its shape exactly (each cut an exact split, as the knife's). The cuts are
     * spaced evenly along the segment's length, not its Bezier parameter, so they don't bunch up where its
     * handles are long. The new points join the selection. */
    OpProperty cuts;
    cuts.name = "number_cuts";
    cuts.label = "Number of Cuts";
    cuts.description = "How many points each segment between two selected points gets";
    cuts.kind = OpProperty::Kind::Int;
    cuts.fallback = "1";
    cuts.min = 1.0f;
    cuts.max = 100.0f;
    cuts.step = 1.0f;
    vector_operator(
        "mesh.subdivide", "Subdivide",
        "Cut the segments between selected points into even pieces",
        MIRRORED, editable_with_selection_poll,
        [](Context &C) {
          const int number = std::clamp(int(op_arg_float(C, "number_cuts", 1.0f)), 1, 100);
          int made = 0;
          const std::vector<Layer *> layers = editable_layers(C);
          FrameZeroEdit zero;
          if (!std::all_of(layers.begin(), layers.end(), [&](const Layer *layer) {
                return layer->is_reference() || !has_selection(layer->drawing) || splits_as_stored(*C.document, *layer);
              }))
          {
            zero.begin(*C.document);
          }
          for (Layer *layer : layers) {
            if (layer->is_reference()) {
              continue;
            }
            VectorDrawing &drawing = layer->drawing;
            std::vector<int> added;
            /* The line's widths as shown before any cut: each cut works them out again from a curve the cuts before
             * it changed, so every new point takes its width from this (its place, a share of the segment's length). */
            const VectorDrawing shown = drawing;
            for (int c = 0; c < int(drawing.curves.size()); c++) {
              /* From the last segment back, so the ones before keep their places as points go in. */
              for (int s = drawing.curves[size_t(c)].segment_count() - 1; s >= 0; s--) {
                const Curve &curve = drawing.curves[size_t(c)];
                /* Picked as Edges mode shows it: a segment between two picked points that mode left out stays whole. */
                if (!drawing_edge_selected(drawing, curve, s)) {
                  continue;
                }
                /* Where the cuts go along its length, as parameters of the whole segment. */
                float2 ctrl[4];
                curve_segment_bezier(drawing, curve, s, ctrl);
                constexpr int STEPS = 128;
                std::vector<float> along(STEPS + 1, 0.0f);
                float2 prev = ctrl[0];
                for (int k = 1; k <= STEPS; k++) {
                  const float2 now = bezier_eval(ctrl, float(k) / STEPS);
                  along[size_t(k)] = along[size_t(k - 1)] + distance(prev, now);
                  prev = now;
                }
                std::vector<float> ts;
                for (int k = 1; k <= number; k++) {
                  const float want = along[STEPS] * float(k) / float(number + 1);
                  const auto it = std::lower_bound(along.begin(), along.end(), want);
                  const int hi = std::clamp(int(it - along.begin()), 1, STEPS);
                  const float span = along[size_t(hi)] - along[size_t(hi - 1)];
                  const float f = span > 1e-12f ? (want - along[size_t(hi - 1)]) / span : 0.0f;
                  ts.push_back((float(hi - 1) + f) / STEPS);
                }
                /* The last cut first: the part before it is then the segment again, its parameters scaled. */
                float end = 1.0f;
                for (int k = number - 1; k >= 0; k--) {
                  const float t = std::clamp(ts[size_t(k)] / end, 1e-4f, 1.0f - 1e-4f);
                  added.push_back(drawing_split_segment(drawing, {c, s}, t));
                  drawing.points[size_t(added.back())].radius =
                      curve_segment_widths(shown, shown.curves[size_t(c)], s).at(float(k + 1) / float(number + 1));
                  end = ts[size_t(k)];
                  made++;
                }
                /* (Not on a FrameZeroEdit's drawing, posed as another frame shows it: its keys aren't changes from that.) */
                if (!zero.on()) {
                  drawing_splits_follow(drawing, shown, {c, s}, ts, C.document->frame_current, edits_go_into_setup(*C.document));
                }
              }
            }
            drawing_ensure_ids(drawing);
            for (const int p : added) {
              drawing.points[size_t(p)].selected = true;
            }
          }
          if (made == 0) {
            report(ReportType::Warning, "Select two neighbouring points of a curve to subdivide the segment between them");
            return OpStatus::Cancelled;
          }
          return zero.finish() ? OpStatus::Finished : OpStatus::Cancelled;
        },
        {cuts});
  }
  {
    /* X opens the Delete menu at the mouse. */
    OperatorType ot;
    ot.idname = "wm.link_data_menu";
    ot.name = "Link/Transfer Data";
    ot.description = "Link/Transfer Data menu (Ctrl L)";
    ot.flag = OPTYPE_REGISTER;
    ot.poll = [](Context &C) {
      if (!C.document || !C.wm) {
        return false;
      }
      const Layer *active = document_active_layer(*C.document);
      return (active && active->is_bone_layer()) || !editable_layers(C).empty();
    };
    ot.exec = [](Context &C) {
      C.wm->menu_request = "link_data";
      return OpStatus::Finished;
    };
    operators().add(std::move(ot));
  }
  /* M: the Merge menu, for points. */
  {
    OperatorType ot;
    ot.idname = "mesh.merge_menu";
    ot.name = "Merge";
    ot.description = "Merge the selected points: all into one, or those near each other";
    ot.flag = OPTYPE_REGISTER;
    ot.poll = editable_with_selection_poll;
    ot.exec = [](Context &C) {
      C.wm->menu_request = "mesh_merge";
      return OpStatus::Finished;
    };
    operators().add(std::move(ot));
  }
  vector_operator("mesh.merge", "Merge",
                  "Merge the selected points into one at their middle",
                  UNDO, editable_with_selection_poll, [](Context &C) {
                    /* With X mirror editing the images merge among themselves, each side at its own middle: all
                     * together, a line's two ends would meet. */
                    const MirrorSelection mirrored = mirror_selection_begin(C);
                    int merged = 0;
                    for (Layer *layer : editable_layers(C)) {
                      if (layer->is_reference() && !layer->reference.edit_points) {
                        continue;
                      }
                      std::vector<int> picked, images;
                      const auto added = mirrored.added.find(layer->id);
                      for (const int p : drawing_selected_points(layer->drawing)) {
                        const uint64_t id = layer->drawing.points[size_t(p)].id;
                        const bool image = added != mirrored.added.end() &&
                                           std::find(added->second.begin(), added->second.end(), id) != added->second.end();
                        (image ? images : picked).push_back(p);
                      }
                      std::vector<bool> closed;
                      const uint64_t look = join_look(C, *layer);
                      const int now = drawing_merge_points(layer->drawing, {picked, images}, &closed);
                      if (now > 0) {
                        /* Ends merged into a loop with nothing on it: it shows as a shape. */
                        drawing_fill_bare_loops(layer->drawing, C.wm ? C.wm->tool_settings.style : Style(), closed);
                        join_shapes_after(C, *layer, look, closed);
                      }
                      merged += now;
                    }
                    mirror_selection_end(C, mirrored);
                    if (merged == 0) {
                      report(ReportType::Warning, "Select at least two points to merge");
                      return OpStatus::Cancelled;
                    }
                    report(ReportType::Info, "Removed " + std::to_string(merged) + (merged == 1 ? " point" : " points"));
                    return OpStatus::Finished;
                  });
  vector_operator("mesh.merge_by_distance", "Merge by Distance",
                  "Merge the selected points that are near each other",
                  MIRRORED, editable_with_selection_poll, [](Context &C) {
                    const float distance = std::max(op_arg_float(C, "distance", 0.001f), 0.0f);
                    int merged = 0;
                    for (Layer *layer : editable_layers(C)) {
                      if (layer->is_reference() && !layer->reference.edit_points) {
                        continue;
                      }
                      std::vector<bool> closed;
                      const uint64_t look = join_look(C, *layer);
                      const int now = drawing_merge_points(layer->drawing, drawing_points_within(layer->drawing, distance),
                                                           &closed);
                      if (now > 0) {
                        drawing_fill_bare_loops(layer->drawing, C.wm ? C.wm->tool_settings.style : Style(), closed);
                        join_shapes_after(C, *layer, look, closed);
                      }
                      merged += now;
                    }
                    report(ReportType::Info, "Removed " + std::to_string(merged) + (merged == 1 ? " point" : " points"));
                    return OpStatus::Finished;
                  },
                  {op_float_property("distance", "Merge Distance", "Points this close (or closer) become one", "0.001",
                                     0.0f, 10.0f, 0.0005f)});
  {
    OperatorType ot;
    ot.idname = "mesh.delete_menu";
    ot.name = "Delete";
    ot.description = "Delete the selected points or edges, or dissolve the points";
    ot.flag = OPTYPE_REGISTER;
    ot.poll = editable_with_selection_poll;
    ot.exec = [](Context &C) {
      C.wm->menu_request = "mesh_delete";
      return OpStatus::Finished;
    };
    operators().add(std::move(ot));
  }

  vector_operator("mesh.select_point_layers", "Select Layers of Selected Points",
                  "Make the layer of the selected points active",
                  UNDO, editable_with_selection_poll, [](Context &C) {
                    Document &doc = *C.document;
                    std::vector<uint64_t> owners;
                    for (Layer *layer : editable_layers(C)) {
                      if (has_selection(layer->drawing)) {
                        owners.push_back(layer->id);
                      }
                    }
                    if (owners.empty()) {
                      return OpStatus::Cancelled;
                    }
                    for (const Layer *l : document_layers_flat(doc)) {
                      layer_find(doc, l->id)->selected = false;
                    }
                    /* The first in the Layers editor's order is active; the others are picked. */
                    bool first = true;
                    for (const Layer *l : document_layers_flat(doc)) {
                      if (std::find(owners.begin(), owners.end(), l->id) == owners.end()) {
                        continue;
                      }
                      if (first) {
                        doc.active_layer = l->id;
                        first = false;
                      }
                      else {
                        layer_find(doc, l->id)->selected = true;
                      }
                    }
                    return OpStatus::Finished;
                  });

  for (const bool peak : {true, false}) {
    vector_operator(peak ? "mesh.peak" : "mesh.smooth", peak ? "Peak" : "Smooth",
                    peak ? "Make the selected points sharp corners" : "Make the selected points smooth curves", UNDO,
                    editable_with_selection_poll, [peak](Context &C) {
                      /* A reference's handles are its original's unless its Edit Points is on. */
                      bool shaped = false;
                      std::vector<uint64_t> ids;
                      for (const Layer *layer : editable_layers(C)) {
                        ids.push_back(layer->id);
                      }
                      const PartnerMirror partners = layer_mirror_partners_begin(*C.document, ids);
                      for (Layer *layer : editable_layers(C)) {
                        if (layer->is_reference() && !layer->reference.edit_points) {
                          continue;
                        }
                        shaped |= has_selection(layer->drawing);
                        VectorDrawing &drawing = layer->drawing;
                        /* Peak: handles straight toward the neighbours; Smooth: smooth, aligned handles. Once. */
                        drawing_set_selected_handles_shape(drawing, peak);
                        drawing_mirror_selected_handles(drawing,
                                                        layer_mirror_x_self(*C.document, layer->id));
                      }
                      layer_mirror_partners_end(*C.document, partners);
                      return shaped ? OpStatus::Finished : OpStatus::Cancelled;
                    });
  }

  /* P: Separate > Selection. What Duplicate would copy (the runs of selected points and the
   * shapes they fully cover) goes to a new layer above, in the same group, with the layer's settings,
   * bones and keys; the original loses those segments (points other shapes still use stay). The new layer
   * becomes the active one, as Layer Duplicate's copy does. */
  vector_operator(
      "mesh.separate", "Separate",
      "Move the selected points and shapes into a new layer (P)",
      MIRRORED, editable_with_selection_poll, [](Context &C) {
        Document &doc = *C.document;
        std::vector<uint64_t> ids;
        for (Layer *layer : editable_layers(C)) {
          /* (A gradient's stops stay with it: taken, they'd be put back, and the piece a second gradient on it.) */
          if (layer->type == LayerType::Vector && !layer->is_reference() && !layer->is_gradient()) {
            ids.push_back(layer->id);
          }
        }
        std::vector<std::string> made;
        std::vector<uint64_t> copies;
        std::string clipped_said;
        uint64_t active_copy = 0;
        for (const uint64_t id : ids) {
          Layer *layer = layer_find(doc, id);
          VectorDrawing piece = layer->drawing;
          std::map<uint64_t, uint64_t> piece_shapes;
          if (!drawing_duplicate_selected(piece, &piece_shapes)) {
            continue;
          }
          /* Only the copy is selected now: everything else goes. */
          std::vector<bool> others(piece.points.size());
          for (size_t i = 0; i < piece.points.size(); i++) {
            others[i] = !piece.points[i].selected;
          }
          drawing_remove_points(piece, others);
          for (MeshPoint &p : piece.points) {
            p.selected = false;
          }
          drawing_remove_separated(layer->drawing);
          std::map<uint64_t, uint64_t> remap;
          Layer copy = layer_copy_with_new_ids(doc, *layer, &remap);
          copy.drawing = std::move(piece);
          if (copy.frame_by_frame) {
            /* Shown where the drawing it came from is: the others stay behind. In a group they keep their places, empty. */
            for (FrameDrawing &d : copy.frame_drawings) {
              if (d.id != copy.frame_loaded) {
                d.vector = nullptr;
              }
            }
            if (!copy.frame_group) {
              std::erase_if(copy.frame_drawings, [&](const FrameDrawing &d) { return d.id != copy.frame_loaded; });
              frame_keys_mend(copy);
            }
          }
          copy.name = document_layer_unique_name(doc, layer->name);
          copy.selected = false;
          int index = 0;
          std::vector<Layer> *container = layer_container(doc, id, &index);
          if (id == doc.active_layer) {
            active_copy = copy.id;
          }
          if (!layer->clip_to_below && index > 0 && (*container)[size_t(index - 1)].clip_to_below) {
            /* The layers clipped to it stay its: the piece goes above them all. */
            while (index > 0 && (*container)[size_t(index - 1)].clip_to_below) {
              index--;
            }
            clipped_said = ". What is clipped to " + layer->name + " stays with it";
          }
          copies.push_back(copy.id);
          made.push_back(copy.name);
          container->insert(container->begin() + index, std::move(copy));
          /* What drives the layer drives the piece, and what drives a shape that went with it, that shape there. */
          drivers_copy_for_layers(doc, remap, &piece_shapes);
        }
        if (made.empty()) {
          report(ReportType::Warning, "Select points to separate");
          return OpStatus::Cancelled;
        }
        for (const Layer *l : document_layers_flat(doc)) {
          layer_find(doc, l->id)->selected = false;
        }
        for (const uint64_t id : copies) {
          if (id != active_copy) {
            layer_find(doc, id)->selected = true;
          }
        }
        doc.active_layer = active_copy ? active_copy : copies.front();
        report(ReportType::Info, "Separated into " + made.front() +
                                     (made.size() > 1 ? " and " + std::to_string(made.size() - 1) + " more" : "") +
                                     clipped_said);
        return OpStatus::Finished;
      });

  vector_operator("mesh.delete_shape", "Delete Shape", "Delete the fills and outlines that use selected points",
                  MIRRORED, editable_with_selection_poll, [](Context &C) {
                    bool deleted = false;
                    for (Layer *layer : editable_layers(C)) {
                      VectorDrawing &drawing = layer->drawing;
                      const size_t before = drawing.shapes.size();
                      std::erase_if(drawing.shapes, [&](const Shape &shape) {
                        for (const ShapeEdge &e : shape.edges) {
                          if (drawing_edge_selected(drawing, drawing.curves[e.curve], e.segment)) {
                            return true;
                          }
                        }
                        return false;
                      });
                      deleted |= drawing.shapes.size() != before;
                    }
                    return deleted ? OpStatus::Finished : OpStatus::Cancelled;
                  });

  {
    /* Shapes by name (the Shapes list's right-click Delete): only those fills and outlines go; their
     * curves and points stay for the shapes that share them. */
    OperatorType ot;
    ot.idname = "mesh.delete_shapes";
    ot.name = "Delete Shapes";
    ot.description = "Delete shapes by name or id, keeping their curves and points";
    ot.flag = MIRRORED;
    ot.poll = [](Context &C) { return C.document != nullptr; };
    ot.exec = [](Context &C) {
      Document &doc = *C.document;
      Layer *layer = op_has_arg(C, "layer") ? layer_by_name_or_id(doc, op_arg(C, "layer")) : document_active_layer(doc);
      if (!layer || !layer->has_drawing()) {
        report(ReportType::Error, "No layer with a drawing to delete shapes from");
        return OpStatus::Cancelled;
      }
      if (layer->is_reference()) {
        report(ReportType::Warning, "A copy (reference layer) keeps its original's shapes: hide them in the Reference "
                                    "tab, or Break Reference");
        return OpStatus::Cancelled;
      }
      VectorDrawing &drawing = layer->drawing;
      std::vector<bool> doomed(drawing.shapes.size(), false);
      const std::string list = op_arg(C, "shapes");
      for (size_t at = 0; at <= list.size();) {
        const size_t bar = std::min(list.find('|', at), list.size());
        const std::string name = list.substr(at, bar - at);
        at = bar + 1;
        if (name.empty()) {
          continue;
        }
        bool found = false;
        const std::optional<uint64_t> only = id_from_text(name);
        for (size_t s = 0; s < drawing.shapes.size(); s++) {
          if (only ? drawing.shapes[s].id == *only :
                     drawing.shapes[s].name == name || std::to_string(drawing.shapes[s].id) == name)
          {
            doomed[s] = found = true;
          }
        }
        if (!found) {
          report(ReportType::Error, layer->name + " has no shape \"" + name + "\"");
          return OpStatus::Cancelled;
        }
      }
      const auto count = std::count(doomed.begin(), doomed.end(), true);
      if (count == 0) {
        return OpStatus::Cancelled;
      }
      size_t s = 0;
      std::erase_if(drawing.shapes, [&](const Shape &) { return doomed[s++]; });
      C.undo_name = count == 1 ? "Delete Shape" : "Delete Shapes";
      return OpStatus::Finished;
    };
    operators().add(std::move(ot));
  }

  /* --- Modal transforms -----------------------------------------------------------
   * These only ask the viewport to start; it makes the undo step when the move ends. */
  const auto transform_op = [](const char *idname, const char *name, const char *description, char kind) {
    OperatorType ot;
    ot.idname = idname;
    ot.name = name;
    ot.description = description;
    /* Points (and handles) of the edited layers, or the bone layer's selected bones. */
    ot.poll = [kind](Context &C) {
      if (!C.wm->mouse_in_viewport) {
        return false;
      }
      const Layer *active = C.document ? document_active_layer(*C.document) : nullptr;
      /* A Media or text layer moves, turns and scales as a whole, and so does any layer with the
       * Transform Layer tool or the Motion Path tool's Edit Layer. */
      if (active && (active->is_media() || active->is_text() ||
                     (kind != 'E' && C.wm->tool_settings.transforms_whole_layer())))
      {
        return C.wm->tool_settings.transforms_whole_layer() ? !transform_layers(*C.document).empty() :
                                                               !active->locked && !reference_place_unseen(*C.document, *active);
      }
      if (active && active->is_bone_layer()) {
        /* A bone picked by its body or by either ball, here or in a sub bone group inside, or points of
         * its layers marked Editable in Bone Group. */
        for (const Layer *l : armature_and_inside(*C.document, active->id)) {
          if (armature_any_picked(*l)) {
            return true;
          }
        }
        return editable_with_selection_poll(C);
      }
      return editable_with_selection_poll(C);
    };
    ot.exec = [kind](Context &C) {
      C.wm->transform_request = kind;
      return OpStatus::Finished;
    };
    operators().add(std::move(ot));
  };
  /* --- Tools ------------------------------------------------------------------------ */
  const auto tool_op = [](const char *idname, const char *name, Tool tool) {
    OperatorType ot;
    ot.idname = idname;
    ot.name = name;
    ot.description = std::string("Switch to the ") + name;
    ot.exec = [tool](Context &C) {
      if (C.document && !tool_works_here(tool, *C.document)) {
        report_banner(ReportType::Warning, setup_only_text(*C.document));
        return OpStatus::Cancelled;
      }
      C.wm->tool_settings.tool = tool;
      return OpStatus::Finished;
    };
    operators().add(std::move(ot));
  };
  /* The tools used for one go, then back to the tool before (Esc or right-click goes back too): the Knife (K, the
   * Vector menu), splitting a line once (Shift-click keeps it for more), and Select Layer (the Select menu), picking a
   * layer once (Shift-click keeps it for more). Neither is on the tool bar. */
  const auto tool_once_op = [](const char *idname, const char *name, const char *description, Tool tool) {
    OperatorType ot;
    ot.idname = idname;
    ot.name = name;
    ot.description = description;
    ot.poll = [](Context &C) { return C.document != nullptr; };
    ot.exec = [tool](Context &C) {
      /* A setup-only tool: away from frame 0 it says what makes it work. */
      if (!tool_works_here(tool, *C.document)) {
        report_banner(ReportType::Warning, setup_only_text(*C.document));
        return OpStatus::Cancelled;
      }
      ToolSettings &ts = C.wm->tool_settings;
      if (!ts.tool_temporary) {
        ts.tool_return = ts.tool;
      }
      ts.tool = tool;
      ts.tool_temporary = true;
      return OpStatus::Finished;
    };
    operators().add(std::move(ot));
  };
  {
    /* B: the next drag in the viewport selects with a box, whatever the tool, which stays as it is. Not on a raster
     * layer, whose pixels its own tools select. */
    OperatorType ot;
    ot.idname = "view.select_box";
    ot.name = "Box Select";
    ot.description = "Drag a box to select, then go on with the same tool (Shift: add, Ctrl: remove)";
    ot.poll = [](Context &C) {
      const Layer *active = C.document ? document_active_layer(*C.document) : nullptr;
      return active && !active->is_raster() && (active->is_bone_layer() || editable_poll(C));
    };
    ot.exec = [](Context &C) {
      C.wm->select_box_request = true;
      return OpStatus::Finished;
    };
    operators().add(std::move(ot));
  }
  tool_once_op("mesh.knife", "Knife",
               "Click a line to add a point (Shift: keep adding, Ctrl: at the middle)",
               Tool::Knife);
  tool_once_op("wm.tool_select_layer", "Select Layer",
               "Click to select a layer (Shift: add or remove, Ctrl: remove)",
               Tool::SelectLayer);
  {
    /* oanim.ops.wm.tool_select(kind="WAND"): the Select tool, on a raster layer optionally picking its kind. */
    OperatorType ot;
    ot.idname = "wm.tool_select";
    ot.name = "Select Box Tool";
    ot.description = "Switch to the Select tool";
    ot.exec = [](Context &C) {
      ToolSettings &ts = C.wm->tool_settings;
      const Layer *active = C.document ? document_active_layer(*C.document) : nullptr;
      if (active && active->is_raster()) {
        const std::string kind = op_arg(C, "kind");
        if (!kind.empty() && kind != "BOX" && kind != "LASSO" && kind != "WAND") {
          report(ReportType::Error, "Unknown select tool '" + kind + "': use BOX, LASSO or WAND");
          return OpStatus::Cancelled;
        }
        ts.raster_select = kind == "LASSO" ? RasterSelect::Lasso : kind == "WAND" ? RasterSelect::Wand : RasterSelect::Box;
      }
      ts.tool = Tool::Select;
      return OpStatus::Finished;
    };
    operators().add(std::move(ot));
  }
  tool_op("wm.tool_cursor", "Cursor Tool", Tool::Cursor);
  {
    /* oanim.ops.wm.tool_draw(mode="PEN"): the Draw tool, optionally picking freehand or the pen. */
    OperatorType ot;
    ot.idname = "wm.tool_draw";
    ot.name = "Draw Tool";
    ot.description = "Switch to the Draw tool";
    ot.poll = [](Context &C) { return C.document != nullptr; };
    ot.exec = [](Context &C) {
      /* A setup-only tool: away from frame 0 it says what makes it work. */
      if (!document_artwork_editable(*C.document)) {
        report_banner(ReportType::Warning, setup_only_text(*C.document));
        return OpStatus::Cancelled;
      }
      const std::string mode = op_arg(C, "mode");
      if (mode == "PEN") {
        draw_mode_set(C.wm->tool_settings, DrawMode::Pen);
      }
      else if (mode == "FREEHAND") {
        draw_mode_set(C.wm->tool_settings, DrawMode::Freehand);
      }
      else if (mode == "FILL_PEN") {
        draw_mode_set(C.wm->tool_settings, DrawMode::FillPen);
      }
      else if (mode == "FILL_ERASER") {
        draw_mode_set(C.wm->tool_settings, DrawMode::FillEraser);
      }
      else if (mode == "STROKE_ERASER") {
        draw_mode_set(C.wm->tool_settings, DrawMode::StrokeEraser);
      }
      else if (mode == "TRIMMER") {
        draw_mode_set(C.wm->tool_settings, DrawMode::Trimmer);
      }
      else if (mode == "FILL_BUCKET") {
        draw_mode_set(C.wm->tool_settings, DrawMode::FillBucket);
      }
      else if (!mode.empty()) {
        report(ReportType::Error, "Unknown draw mode '" + mode +
                                      "': use FREEHAND, PEN, FILL_PEN, FILL_ERASER, STROKE_ERASER, TRIMMER or FILL_BUCKET");
        return OpStatus::Cancelled;
      }
      C.wm->tool_settings.tool = Tool::Draw;
      return OpStatus::Finished;
    };
    operators().add(std::move(ot));
  }
  tool_op("wm.tool_weight_select", "Weight Select Tool", Tool::WeightSelect);
  tool_op("wm.tool_weight_paint", "Weight Paint Tool", Tool::WeightPaint);
  tool_op("wm.tool_sculpt", "Sculpt Tool", Tool::Sculpt);
  {
    /* Into Sculpt, and back to the tool it came from, a sculpt mode toggle. */
    OperatorType ot;
    ot.idname = "wm.tool_sculpt_toggle";
    ot.name = "Toggle Sculpt";
    ot.description = "Switch to the Sculpt tool, or from it back to the tool used before";
    ot.exec = [](Context &C) {
      ToolSettings &ts = C.wm->tool_settings;
      if (ts.tool == Tool::Sculpt) {
        ts.tool = ts.tool_before_sculpt == Tool::Sculpt ? Tool::Select : ts.tool_before_sculpt;
      }
      else {
        ts.tool_before_sculpt = ts.tool_temporary ? ts.tool_return : ts.tool;
        ts.tool = Tool::Sculpt;
        ts.tool_temporary = false;
      }
      return OpStatus::Finished;
    };
    operators().add(std::move(ot));
  }
  tool_op("wm.tool_transform_bones", "Transform Bones Tool", Tool::TransformBones);
  tool_op("wm.tool_transform_points", "Transform Points Tool", Tool::TransformPoints);
  tool_op("wm.tool_transform_layer", "Transform Layer Tool", Tool::TransformLayer);
  tool_op("wm.tool_edit_text", "Edit Text Tool", Tool::EditText);
  tool_op("wm.tool_motion_path", "Motion Path Tool", Tool::MotionPath);
  {
    /* oanim.ops.wm.tool_shape(shape="CIRCLE"): the Shape tool, optionally picking the shape. */
    OperatorType ot;
    ot.idname = "wm.tool_shape";
    ot.name = "Shape Tool";
    ot.description = "Switch to the Shape tool";
    ot.poll = [](Context &C) { return C.document != nullptr; };
    ot.exec = [](Context &C) {
      /* A setup-only tool: away from frame 0 it says what makes it work. */
      if (!document_artwork_editable(*C.document)) {
        report_banner(ReportType::Warning, setup_only_text(*C.document));
        return OpStatus::Cancelled;
      }
      const std::string shape = op_arg(C, "shape");
      if (!shape.empty() && !primitive_from_identifier(shape, &C.wm->tool_settings.shape)) {
        report(ReportType::Error, "Unknown shape '" + shape + "': use BOX, CIRCLE or GRID");
        return OpStatus::Cancelled;
      }
      if (op_has_arg(C, "columns")) {
        C.wm->tool_settings.grid_columns = std::clamp(op_arg_int(C, "columns", 3), 1, GRID_CELLS_MAX);
      }
      if (op_has_arg(C, "rows")) {
        C.wm->tool_settings.grid_rows = std::clamp(op_arg_int(C, "rows", 3), 1, GRID_CELLS_MAX);
      }
      C.wm->tool_settings.tool = Tool::Shape;
      return OpStatus::Finished;
    };
    operators().add(std::move(ot));
  }
  {
    /* oanim.ops.wm.tool_annotate(mode="GUIDE_LINE"): the Annotate tool, optionally picking its variant. */
    OperatorType ot;
    ot.idname = "wm.tool_annotate";
    ot.name = "Annotate Tool";
    ot.description = "Switch to the Annotate tool: notes and guides over the drawing";
    ot.poll = [](Context &C) { return C.document != nullptr; };
    ot.exec = [](Context &C) {
      static const std::pair<const char *, AnnotateMode> MODES[] = {
          {"DRAW", AnnotateMode::Draw},           {"LINE", AnnotateMode::Line},
          {"ERASER", AnnotateMode::Draw},         {"GUIDE_LINE", AnnotateMode::GuideLine},
          {"GUIDE_PERSPECTIVE", AnnotateMode::GuidePerspective}, {"GUIDE_GRID", AnnotateMode::GuideGrid}};
      const std::string mode = op_arg(C, "mode");
      if (!mode.empty()) {
        const auto it = std::find_if(std::begin(MODES), std::end(MODES), [&](const auto &m) { return mode == m.first; });
        if (it == std::end(MODES)) {
          report(ReportType::Error, "Unknown annotate mode '" + mode +
                                        "': use DRAW, LINE, ERASER, GUIDE_LINE, GUIDE_PERSPECTIVE or GUIDE_GRID");
          return OpStatus::Cancelled;
        }
        C.wm->tool_settings.annotate_mode = it->second;
        if (mode == "ERASER") {
          C.wm->tool_settings.annotate_erase = true;
        }
      }
      C.wm->tool_settings.tool = Tool::Annotate;
      return OpStatus::Finished;
    };
    operators().add(std::move(ot));
  }
  {
    /* Kept for scripts: the pen is now a mode of the Draw tool. */
    OperatorType ot;
    ot.idname = "wm.tool_pen";
    ot.name = "Bezier Pen Tool";
    ot.description = "Switch to the Bezier Pen: click to add points along a curve";
    ot.exec = [](Context &C) {
      C.wm->tool_settings.tool = Tool::Draw;
      C.wm->tool_settings.draw_mode = DrawMode::Pen;
      return OpStatus::Finished;
    };
    operators().add(std::move(ot));
  }

  transform_op("transform.translate", "Move", "Move the selected points with the mouse", 'G');
  transform_op("transform.rotate", "Rotate", "Rotate the selected points with the mouse", 'R');
  transform_op("transform.resize", "Scale", "Scale the selected points with the mouse", 'S');
  transform_op("mesh.extrude", "Extrude", "Add a new point beyond each selected end point and move it", 'E');
  {
    /* Alt S: Shrink/Fatten. */
    OperatorType ot;
    ot.idname = "transform.radius";
    ot.name = "Scale Radius";
    ot.description = "Scale the line's width at the selected points (Alt S); Ctrl snaps";
    ot.poll = [](Context &C) {
      const Layer *active = C.document ? document_active_layer(*C.document) : nullptr;
      return C.wm->mouse_in_viewport && active && !active->is_media() && !active->is_bone_layer() &&
             editable_with_selection_poll(C);
    };
    ot.exec = [](Context &C) {
      C.wm->transform_request = 'W';
      return OpStatus::Finished;
    };
    operators().add(std::move(ot));
  }
  /* Proportional editing: O, Shift O and Alt O. Only for points: they need an
   * editable layer with points. */
  const auto proportional_op = [](const char *idname, const char *name, const char *description,
                                  void (*change)(ToolSettings &ts)) {
    OperatorType ot;
    ot.idname = idname;
    ot.name = name;
    ot.description = description;
    ot.poll = [](Context &C) {
      if (!C.document || !C.wm) {
        return false;
      }
      /* The Motion Path tool's Edit Timing slides path dots proportionally too. */
      if (C.wm->tool_settings.tool == Tool::MotionPath && C.wm->tool_settings.path_brush == PathBrush::EditTiming) {
        return true;
      }
      for (const Layer *layer : editable_layers(C)) {
        if (!layer->drawing.points.empty()) {
          return true;
        }
      }
      return false;
    };
    ot.exec = [change](Context &C) {
      change(C.wm->tool_settings);
      return OpStatus::Finished;
    };
    operators().add(std::move(ot));
  };
  proportional_op("transform.proportional_toggle", "Proportional Editing",
                  "Turn proportional editing on or off (O)",
                  [](ToolSettings &ts) { ts.proportional = !ts.proportional; });
  proportional_op("transform.proportional_falloff_cycle", "Proportional Falloff",
                  "Switch proportional editing to the next falloff (Shift O)", [](ToolSettings &ts) {
                    ts.proportional_falloff =
                        ProportionalFalloff((int(ts.proportional_falloff) + 1) % PROPORTIONAL_FALLOFF_COUNT);
                    report(ReportType::Info,
                           std::string("Proportional falloff: ") + proportional_falloff_name(ts.proportional_falloff));
                  });
  proportional_op("transform.proportional_connected_toggle", "Proportional Connected Only",
                  "Proportional editing only along the curves, or straight across (Alt O)",
                  [](ToolSettings &ts) { ts.proportional_connected = !ts.proportional_connected; });

  /* Arrange (Page Up/Down) for shapes, Raise and Lower Shape. */
  const auto arrange_op = [](const char *idname, const char *name, const char *description, ShapeArrange arrange) {
    vector_operator(idname, name, description, MIRRORED, editable_with_selection_poll, [arrange](Context &C) {
      /* Shapes move within their own layer's stacking order. */
      bool any_selected = false, moved = false;
      for (Layer *layer : editable_layers(C)) {
        const std::vector<bool> selected = drawing_selected_shapes(layer->drawing);
        if (std::find(selected.begin(), selected.end(), true) != selected.end()) {
          any_selected = true;
          moved |= drawing_arrange_shapes(layer->drawing, arrange);
        }
      }
      if (!any_selected) {
        report(ReportType::Warning, "Select a point of a shape to arrange it");
        return OpStatus::Cancelled;
      }
      /* Already at the top or bottom: nothing to undo. */
      return moved ? OpStatus::Finished : OpStatus::Cancelled;
    });
  };
  arrange_op("mesh.shape_raise", "Bring Forward", "Move the selected shapes one step up the stacking order",
             ShapeArrange::Forward);
  arrange_op("mesh.shape_lower", "Send Backward", "Move the selected shapes one step down the stacking order",
             ShapeArrange::Backward);
  arrange_op("mesh.shape_raise_to_front", "Bring to Front", "Move the selected shapes above all others",
             ShapeArrange::ToFront);
  arrange_op("mesh.shape_lower_to_back", "Send to Back", "Move the selected shapes below all others",
             ShapeArrange::ToBack);

  /* Duplicate (Shift D): copy, then move the copy. Cancelling the move leaves the
   * copy where it was made. */
  vector_operator("mesh.duplicate_move", "Duplicate", "Copy the selected points, curves and shapes, then move the copy",
                  MIRRORED, editable_with_selection_poll, [](Context &C) {
                    bool copied = false, gradient = false;
                    for (Layer *layer : editable_layers(C)) {
                      if (has_selection(layer->drawing) && !layer->is_reference()) {
                        /* A gradient's stops are never copied here, nor moved as if they had been. */
                        if (layer->is_gradient()) {
                          gradient = true;
                          continue;
                        }
                        copied |= drawing_duplicate_selected(layer->drawing);
                      }
                    }
                    if (!copied) {
                      report(ReportType::Warning,
                             gradient ? "A gradient's points are its stops: add or remove them in its Gradient tab"
                                      : "Select points to duplicate");
                      return OpStatus::Cancelled;
                    }
                    if (C.wm->mouse_in_viewport) {
                      C.wm->transform_request = 'G';
                      C.wm->transform_from_duplicate = true;
                    }
                    return OpStatus::Finished;
                  });
}

}  // namespace oanim
