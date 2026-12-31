/* Layer operators, `layer.*` idnames. */

#include "ops/edit_ops.hh"

#include <algorithm>
#include <cstdio>
#include <cmath>
#include <cstdlib>
#include <functional>
#include <limits>
#include <map>
#include <numbers>
#include <optional>
#include <set>
#include <tuple>

#include "anim/draw_order.hh"
#include "anim/joint_patch.hh"
#include "anim/drivers.hh"
#include "anim/layer_pick.hh"
#include "anim/reference.hh"
#include "anim/switch.hh"
#include "anim/bone_curve.hh"
#include "anim/symmetrize_keys.hh"
#include "anim/bone_family.hh"
#include "anim/controller.hh"
#include "anim/animation.hh"
#include "anim/edit_pose.hh"
#include "anim/frame_by_frame.hh"
#include "anim/frame_convert.hh"
#include "core/id_text.hh"
#include "core/log.hh"
#include "data/layer_mirror.hh"
#include "data/bones.hh"
#include "data/document.hh"
#include "data/vector.hh"
#include "ops/operator.hh"
#include "ops/undo.hh"
#include "wm/context.hh"

namespace oanim {

static bool active_layer_poll(Context &C)
{
  return C.document && document_active_layer(*C.document) != nullptr;
}

/* The layer whose keys a switch's picks go into: its group lead's when linked. */
static const Layer &switch_keys_layer(const Document &doc, const Layer &sw)
{
  const SwitchLink *link = switch_link_of(doc, sw);
  const Layer *lead = link ? layer_find(doc, link->lead) : nullptr;
  return lead ? *lead : sw;
}

/* Picks `value` on `sw` (for the whole hold with `hold`). While the active layer was inside one of its
 * children, it moves to the picked child (or the switch, for None or Rig), so the viewport shows the
 * pick rather than the child being edited. */
static void switch_pick(Document &doc, Layer &sw, float value, bool hold)
{
  const uint64_t sw_id = sw.id;
  const bool editing_child = switch_child_holding(doc, sw, doc.active_layer) != nullptr;
  if (doc.frame_current != 0 && !doc.auto_key && !hold) {
    report(ReportType::Info, sw.switch_keys.animated() ? "Auto Keying is off: shown until the frame changes, not keyed (I keys it)"
                                                       : "Auto Keying is off: not keyed, so it shows on every frame (I keys it)");
  }
  if (hold) {
    switch_set_hold(doc, sw, value);
  }
  else {
    switch_set(doc, sw, value);
  }
  Layer &now = *layer_find(doc, sw_id);
  if (editing_child) {
    /* Working in the outgoing child's bones: their counterparts in the incoming child are selected
     * (bone swaps), and it becomes the bone layer worked in. */
    const Layer *was = document_active_layer(doc);
    std::vector<uint64_t> selected;
    const uint64_t was_id = was && was->is_bone_layer() ? was->id : 0;
    if (was_id) {
      for (const Bone &b : was->bones) {
        if (b.selected) {
          selected.push_back(b.id);
        }
      }
    }
    Layer *child = const_cast<Layer *>(switch_child(now, value));
    doc.active_layer = child ? child->id : sw_id;
    if (Layer *to = child && was_id ? switch_child_armature(*child) : nullptr) {
      armature_deselect_all(*to);
      for (const uint64_t id : selected) {
        if (Bone *b = bone_find(*to, bone_counterpart(doc, was_id, id, *to))) {
          bone_select(*b, true);
          to->active_bone = b->id;
        }
      }
      doc.active_layer = to->id;
    }
    switches_resolve(doc, doc.frame_current);
  }
}

static void layer_operator(const char *idname, const char *name, const char *description,
                           std::function<bool(Context &)> poll, std::function<OpStatus(Context &)> exec)
{
  OperatorType ot;
  ot.idname = idname;
  ot.name = name;
  ot.description = description;
  ot.flag = OPTYPE_REGISTER | OPTYPE_UNDO;
  ot.poll = std::move(poll);
  ot.exec = std::move(exec);
  operators().add(std::move(ot));
}

/* Clears the Layers editor's extra selection (Ctrl or Shift click). */
static void layers_deselect(Document &doc)
{
  const auto clear = [](auto &self, std::vector<Layer> &layers) -> void {
    for (Layer &layer : layers) {
      layer.selected = false;
      self(self, layer.children);
    }
  };
  clear(clear, doc.layers);
}

/* --- Layer Symmetrize -------------------------------------------------------------------- */
/* (Deselect All Layers is registered with the other selection operators, below.) */

static uint64_t layer_parent_id(const Document &doc, uint64_t id)
{
  const Layer *p = layer_parent(doc, id);
  return p ? p->id : 0;
}

/* The nearest bone layer that `group` is, or is in (null: none). */
static const Layer *bone_layer_from(const Document &doc, uint64_t group)
{
  const Layer *l = group ? layer_find(doc, group) : nullptr;
  while (l && !l->is_bone_layer()) {
    l = layer_parent(doc, l->id);
  }
  return l;
}

/* The space a layer mirrors in: its bone layer's (across the line bone Symmetrize uses), or the
 * document's. */
static Transform2D symmetrize_axis_in(const Document &doc, uint64_t group)
{
  const Layer *rig = bone_layer_from(doc, group);
  return rig ? layer_setup_world_transform(doc, rig->id) : Transform2D();
}

static Transform2D symmetrize_axis_space(Document &doc, uint64_t id)
{
  return symmetrize_axis_in(doc, layer_parent_id(doc, id));
}

static Transform2D parent_setup_space(Document &doc, uint64_t id)
{
  const uint64_t p = layer_parent_id(doc, id);
  return p ? layer_setup_world_transform(doc, p) : Transform2D();
}

/* Which side of its axis a layer's drawings sit on (the middle of their box, on the setup frame):
 * 1 the + side, -1 the - side, 0 on the axis or nothing drawn. With nothing drawn, its bones' (a bone group with only
 * bones). */
static int symmetrize_side(Document &doc, const Layer &layer)
{
  const Transform2D axis = symmetrize_axis_space(doc, layer.id).inverted();
  float lo = std::numeric_limits<float>::max(), hi = -lo;
  const auto walk = [&](auto &&self, const Layer &l) -> void {
    if (l.has_drawing()) {
      const Transform2D to_axis = axis * layer_setup_world_transform(doc, l.id);
      for (const MeshPoint &p : layer_drawing(doc, l).points) {
        const float x = to_axis.apply(p.pos).x;
        lo = std::min(lo, x);
        hi = std::max(hi, x);
      }
    }
    for (const Layer &child : l.children) {
      self(self, child);
    }
  };
  walk(walk, layer);
  const auto bones = [&](auto &&self, const Layer &l) -> void {
    if (l.is_bone_layer()) {
      const Transform2D to_axis = axis * layer_setup_world_transform(doc, l.id);
      for (const BonePose &p : armature_pose(l, true)) {
        for (const float2 at : {p.setup_head, p.setup_tail}) {
          const float x = to_axis.apply(at).x;
          lo = std::min(lo, x);
          hi = std::max(hi, x);
        }
      }
    }
    for (const Layer &child : l.children) {
      self(self, child);
    }
  };
  if (lo > hi) {
    bones(bones, layer);
  }
  if (lo > hi) {
    return 0;
  }
  const float middle = (lo + hi) * 0.5f;
  return middle > 1e-4f ? 1 : middle < -1e-4f ? -1 : 0;
}

static void clear_transform_keys(Layer &l)
{
  l.position_keys = Channel<float2>::traced_place();
  l.rotation_keys = {};
  l.scale_keys = {};
  l.shear_keys = {};
}

/* Sets a layer's position, rotation and scale from `t` (no shear), its scale's x keeping the sign
 * `negative_x` gives. */
static void layer_set_local_transform(Layer &l, const Transform2D &t, bool negative_x)
{
  l.set_local_transform(t, negative_x);
}

/* The bones of the bone layer `id` is in, each to its other side's (_L to _R), or to itself. In another bone layer (`to`),
 * that one's: of the other side's name, or the same one (0: it has neither). */
static std::map<uint64_t, uint64_t> symmetrize_bone_flip(const Document &doc, uint64_t id, const Layer *to = nullptr)
{
  std::map<uint64_t, uint64_t> flip;
  if (const Layer *armature = layer_armature(doc, id)) {
    if (to && to->id != armature->id) {
      for (const Bone &b : armature->bones) {
        const Bone *o = bone_find_by_name(*to, bone_mirror_name(b.name));
        o = o ? o : bone_find_by_name(*to, b.name);
        flip[b.id] = o ? o->id : 0;
      }
      return flip;
    }
    for (const Bone &b : armature->bones) {
      const Bone *o = bone_find_by_name(*armature, bone_mirror_name(b.name));
      flip[b.id] = o ? o->id : b.id;
    }
  }
  return flip;
}

/* The shape of a pinned IK End's path across with its bones: kept in the bone layer's space, or along the axes of the
 * bone it is pinned to. What arrives at a key (its control points, its handle in) is in the space of the pin on the key
 * before. */
static void symmetrize_ik_path(BoneConstraint &c)
{
  std::vector<Key<float2>> &keys = c.path_keys.keys;
  const auto across = [&](int frame, float2 v) {
    const float pin = c.pin_keys.animated() ? c.pin_keys.evaluate(frame_played(frame)) : c.pin;
    return pin > 0.0f ? float2(v.x, -v.y) : float2(-v.x, v.y);
  };
  for (size_t i = 0; i < keys.size(); i++) {
    Key<float2> &k = keys[i];
    const int before = keys[i > 0 ? i - 1 : 0].frame;
    k.value = across(k.frame, k.value);
    k.rest = across(k.frame, k.rest);
    k.path_out = across(k.frame, k.path_out);
    k.path_in = across(before, k.path_in);
    key_path_controls_mirror(k, [&](float2 v) { return across(before, v); });
  }
}

/* A bone layer copied with a mirrored group: its bones mirrored across its own vertical axis, as its drawings are,
 * from the setup pose (their keys go, as the drawings' do). Each takes its other side's name (arm_L and arm_R
 * swap) but keeps its id, so the weights, Parent Bone, custom shapes and constraints of what is inside still find
 * it, now on the mirrored bone. */
/* `keep`: their keys go across with them (Symmetrize's Animation: Mirror). */
static void symmetrize_bones(Layer &armature, bool keep)
{
  const std::vector<BonePose> was = armature_pose(armature, true);
  const auto reflect = [](float2 p) { return float2(-p.x, p.y); };
  /* Roots come before their children, so each finds its parent mirrored already. */
  for (size_t i = 0; i < armature.bones.size(); i++) {
    if (!keep) {
      /* Its constraints' keys too: a pin's, and the way it takes its foot. */
      bone_strip_keys(armature.bones[i]);
    }
    const BonePose &bp = was[i];
    const std::vector<BonePose> now = armature_pose(armature, true);
    Bone &b = armature.bones[i];
    /* Its length is in its parent's frame, as it was (an outer bone's, carrying the size of the bone layers between). */
    const BonePose *parent_was = b.parent ? bone_pose_find(was, b.parent) : nullptr;
    const Transform2D frame_was = parent_was ? parent_was->setup : bone_outer_frame(b, true);
    /* It rests mirrored in this bone layer: nothing says which of the bones around it would hang from there. */
    b.outer_layer = b.outer_bone = 0;
    const BonePose *parent = b.parent ? bone_pose_find(now, b.parent) : nullptr;
    b.length *= frame_size(frame_was) / std::max(frame_size(parent ? parent->setup : Transform2D()), 1e-12f);
    const float angle_was = b.setup_angle;
    const Transform2D to_parent = (parent ? parent->setup : Transform2D()).inverted();
    const float2 h = to_parent.apply(reflect(bp.setup_head)), t = to_parent.apply(reflect(bp.setup_tail));
    b.position = b.setup_position = h;
    /* (Flipped along its length it runs against its angle.) */
    const float2 along = b.setup_scale.y < 0.0f ? h - t : t - h;
    b.angle = b.setup_angle = std::atan2(along.y, along.x);
    /* Under a frame stretched one way its length isn't the frames' sizes' share alone (bone_place_kept). */
    const float size = std::fabs(b.setup_scale.y), shown = length(t - h);
    if (size > 1e-6f && std::fabs(shown / size - b.length) > 1e-5f * std::max(b.length, 1e-6f)) {
      b.length = shown / size;
    }
    /* Its curve's handles turn the other way, at rest and in what keys are kept: unless what it hung from was turned over
     * and what it hangs from now isn't. */
    const float turn_way = frames_turned_over(frame_was, parent ? parent->setup : Transform2D()) ? 1.0f : -1.0f;
    bone_curve_channels(b, [&](std::string_view name, float &value, Channel<float> &keys) {
      if (bone_curve_channel_is_angle(name)) {
        value *= turn_way;
        channel_values_map(keys, [&](float v) { return v * turn_way; });
      }
    });
    if (keep) {
      /* Keys are changes along the bone's rest axes: along it stays, across it changes side, and a turn goes the
       * other way. A knob's place is in its box, which mirrors Left for Right. */
      if (bone_is_controller(b)) {
        bone_position_keys_map(b, bone_changes_map(b, parent ? parent->setup : Transform2D(), b.angle, frame_was, angle_was));
        channel_values_map(b.position_keys, [](float2 v) { return float2(-v.x, v.y); });
      }
      else {
        /* (As the mirrored bone layer has it, then turned over: under a frame stretched one way that isn't a size alone.) */
        const Transform2D by = bone_changes_map(b, parent ? parent->setup : Transform2D(), b.angle,
                                                Transform2D::scaling({-1.0f, 1.0f}) * frame_was, angle_was);
        channel_values_map(b.position_keys, [&](float2 v) { return by.apply_vector(v); });
      }
      channel_values_map(b.angle_keys, [&](float v) { return v * turn_way; });
      channel_values_map(b.scale_keys, [](float2 v) { return v; });
    }
    /* Mirrored, a turn one way is a turn the other. */
    for (BoneConstraint &c : b.constraints) {
      if (keep && c.type == BoneConstraintType::IKEnd) {
        symmetrize_ik_path(c);
      }
      if (turn_way < 0.0f) {
        c.min_angle = -std::exchange(c.max_angle, -c.min_angle);
      }
      /* A wind of its own blows the other way across. */
      if (c.type == BoneConstraintType::Dynamics) {
        c.wind_direction = std::numbers::pi_v<float> - c.wind_direction;
        channel_values_map(c.wind_direction_keys, [](float v) { return std::numbers::pi_v<float> - v; });
      }
      /* A Follow Point's place on its deform goes across with the drawings, from the setup. */
      if (c.type == BoneConstraintType::FollowPoint) {
        for (int k = 0; k < 3; k++) {
          c.follow_point_at(k).x = -c.follow_point_at(k).x;
          c.follow_rest_at(k).x = -c.follow_rest_at(k).x;
          c.follow_id_at(k) = 0;
          c.follow_shift_at(k) = {};
          c.follow_shift_keys_at(k) = {};
        }
      }
    }
  }
  for (Bone &b : armature.bones) {
    b.name = bone_mirror_name(b.name);
  }
}

/* A picture turned over about its layer's vertical axis, pixel for pixel. */
static void raster_mirror_x(RasterImage &image)
{
  std::map<int64_t, RasterTilePtr> tiles;
  for (const auto &[key, tile] : image.tiles) {
    std::vector<uint16_t> rgba(tile->rgba.size());
    for (size_t p = 0; p < rgba.size() / 4; p++) {
      const size_t row = p / RASTER_TILE, across = row * RASTER_TILE + (RASTER_TILE - 1 - p % RASTER_TILE);
      std::copy_n(tile->rgba.begin() + std::ptrdiff_t(across * 4), 4, rgba.begin() + std::ptrdiff_t(p * 4));
    }
    if (RasterTilePtr turned = raster_tile_from_halves(std::move(rgba))) {
      tiles[raster_tile_key(-1 - raster_tile_x(key), raster_tile_y(key))] = std::move(turned);
    }
  }
  image.tiles = std::move(tiles);
}

/* A picture or video from a file is turned over by its layer's Scale, negative across: the file stays as it is. */
static void media_mirror_x(Layer &l)
{
  l.scale.x = -l.scale.x;
  channel_values_map(l.scale_keys, [](float2 v) { return float2(-v.x, v.y); });
}

/* A text's letters stay the right way round, so it is mirrored by where its lines lie: they run from the other side of its
 * place, Left aligned becoming Right, each line then where its mirror image is. */
static void text_mirror_align(Layer &l)
{
  if (l.text.align != TextAlign::Center && !(l.text.align == TextAlign::Justify && l.text.box_width > 0.0f)) {
    l.text.align = l.text.align == TextAlign::Right ? TextAlign::Left : TextAlign::Right;
  }
}

/* How far, in its parent's space, a mirrored text box moves too: it runs from its place to the right, whatever the
 * alignment. */
static float2 text_box_across(const Layer &l)
{
  return l.is_text() && l.text.box_width > 0.0f ? l.local_transform().apply_vector({-l.text.box_width, 0.0f}) : float2();
}

/* A mask step that Extends Left goes Right in the mirror image, and the other way round, those in it too. Returns whether
 * any did. */
static bool mask_step_mirror_extend(MaskStep &step)
{
  bool turned = step.extend == MaskExtend::Left || step.extend == MaskExtend::Right;
  if (turned) {
    step.extend = step.extend == MaskExtend::Left ? MaskExtend::Right : MaskExtend::Left;
  }
  for (MaskStep &child : step.children) {
    turned |= mask_step_mirror_extend(child);
  }
  return turned;
}

/* The copy's contents mirrored in place: drawings flipped (setup pose, no point keys), weights and
 * Parent Bone moved to the other side's bones, the layers inside flipped about their parent's
 * axis. A bone layer inside has its bones mirrored in place (symmetrize_bones), so what is inside it keeps
 * its bones by id. */
static void symmetrize_contents(Layer &l, const std::map<uint64_t, uint64_t> &bone_flip, bool top, bool keep)
{
  const auto flip_bone = [&](uint64_t id) {
    const auto it = bone_flip.find(id);
    return it != bone_flip.end() ? it->second : id;
  };
  if (l.has_drawing()) {
    const auto flip = [&](VectorDrawing &drawing) {
      if (keep) {
        drawing_mirror_setup_x_keeping_keys(drawing);
      }
      else {
        drawing_mirror_setup_x(drawing);
      }
      for (MeshPoint &p : drawing.points) {
        for (BoneWeight &w : p.weights) {
          w.bone = flip_bone(w.bone);
        }
        std::erase_if(p.weights, [](const BoneWeight &w) { return w.bone == 0; });
      }
    };
    flip(l.drawing);
    frame_drawings_each(l, flip);
  }
  if (l.is_raster()) {
    raster_mirror_x(l.raster);
    frame_pictures_each(l, [](RasterImage &picture) { raster_mirror_x(picture); });
  }
  else if (l.is_text() && !l.is_reference()) {
    text_mirror_align(l);
  }
  for (LayerMask &mask : l.masks) {
    for (MaskStep &step : mask.steps) {
      if (mask_step_mirror_extend(step)) {
        /* A global area is alike everywhere it is used: turned over, it is this mask's own. */
        step.global = 0;
      }
    }
  }
  l.parent_bone = flip_bone(l.parent_bone);
  l.parent_bone_chain_end = l.parent_bone_chain_end ? flip_bone(l.parent_bone_chain_end) : 0;
  /* A reference kept (its original mirrored with it): what it moved, mirrored too; as the drawings, from the
   * setup frame. Its own weights take the other side's bones. */
  if (l.is_reference()) {
    const auto mirrored = [keep](ReferencePoint &rp) {
      rp.offset.x = -rp.offset.x;
      if (keep) {
        channel_values_map(rp.offset_keys, [](float2 v) { return float2(-v.x, v.y); });
      }
      else {
        rp.offset_keys = Channel<float2>::traced_place();
      }
    };
    for (auto &[id, rp] : l.reference.points) {
      mirrored(rp);
    }
    for (auto &[key, rp] : l.reference.handles) {
      mirrored(rp);
    }
    for (auto &[id, weights] : l.reference.weights) {
      for (BoneWeight &w : weights) {
        w.bone = flip_bone(w.bone);
      }
    }
    l.reference.built = false;
  }
  for (Modifier &mod : l.modifiers) {
    /* A Follow Deform's points, each its own place across from where it was: a picked point is on the far side, and
     * as a drawing's, its keys don't come. */
    mod.deform_point.x = -mod.deform_point.x;
    mod.deform_point2.x = -mod.deform_point2.x;
    mod.deform_point_id = mod.deform_point2_id = 0;
    mod.deform_shift = mod.deform_shift2 = {};
    mod.deform_shift_keys = {};
    mod.deform_shift2_keys = {};
  }
  if (!top) {
    l.position.x = -l.position.x;
    l.rotation = -l.rotation;
    /* Mirrored, each axis tilts the other way. */
    l.shear = -l.shear;
    if (keep) {
      channel_values_map(l.position_keys, [](float2 v) { return float2(-v.x, v.y); });
      channel_values_map(l.rotation_keys, [](float v) { return -v; });
      channel_values_map(l.shear_keys, [](float2 v) { return -v; });
    }
    else {
      clear_transform_keys(l);
    }
    const float2 across = text_box_across(l);
    l.position += across;
    channel_values_map(l.position_keys, [&](float2 v) { return v + across; });
    if (l.is_media()) {
      media_mirror_x(l);
    }
  }
  l.selected = false;
  if (l.is_bone_layer()) {
    symmetrize_bones(l, keep);
  }
  const std::map<uint64_t, uint64_t> same;
  for (Layer &child : l.children) {
    symmetrize_contents(child, l.is_bone_layer() ? same : bone_flip, false, keep);
  }
}

/* The references of a layer to mirror that can't stay ones: one does when its original is mirrored with it (it then shows
 * that one's copy) or has a side of its own whose other side is there (Ear_L's reference shows Ear_R). Any other becomes a
 * plain layer showing what it showed, there being nothing mirrored for it to show, with what is in it: that shows by it.
 * `remade`: the layers this one's copy takes the place of; `in_one`: it is in one that can't. */
static void symmetrize_unreferenced(const Document &doc, const Layer &l, const std::set<uint64_t> &inside,
                                    const std::set<uint64_t> &remade, bool in_one, std::vector<uint64_t> &r_ids)
{
  bool breaks = in_one && l.is_reference();
  if (!breaks && l.is_reference() && !inside.count(l.reference_source)) {
    const Layer *source = layer_find(doc, l.reference_source);
    /* Not a layer being remade: it would show itself. */
    breaks = !source || layer_other_side_name(*source) == source->name || !layer_other_side(doc, source->id, remade).partner;
  }
  if (breaks) {
    r_ids.push_back(l.id);
  }
  for (const Layer &child : l.children) {
    symmetrize_unreferenced(doc, child, inside, remade, breaks || in_one, r_ids);
  }
}

/* What a group does to what is inside it ("moves", "fades"), in any timeline: taken out, its layers would lose that. */
static std::vector<std::string> group_carries(const Layer &g)
{
  std::vector<std::string> carries;
  /* (In any action too: those keys would go with it.) */
  const auto keyed = [](const auto &ch) { return ch.animated() || !ch.actions.empty(); };
  if (g.position.x != 0.0f || g.position.y != 0.0f || keyed(g.position_keys)) {
    carries.push_back("moves");
  }
  if (g.rotation != 0.0f || keyed(g.rotation_keys)) {
    carries.push_back("turns");
  }
  if (g.scale.x != 1.0f || g.scale.y != 1.0f || g.shear.x != 0.0f || g.shear.y != 0.0f ||
      keyed(g.scale_keys) || keyed(g.shear_keys))
  {
    carries.push_back("scales");
  }
  if (g.opacity != 1.0f || keyed(g.opacity_keys)) {
    carries.push_back("fades");
  }
  if (!g.visible || keyed(g.visible_keys)) {
    carries.push_back("hides");
  }
  if (g.blend_mode != 0) {
    carries.push_back("blends");
  }
  if (!g.masks.empty()) {
    carries.push_back("masks");
  }
  if (g.clip_to_below) {
    carries.push_back("clips");
  }
  if (g.parent_bone) {
    carries.push_back("moves with a bone");
  }
  bool bends = false;
  for (const Modifier &m : g.modifiers) {
    bends = bends || m.type != ModifierType::Armature;
  }
  if (bends) {
    carries.push_back("bends");
  }
  return carries;
}

/* Whether layer `id` paints a mask's step, or one in it. */
static bool mask_step_names(const MaskStep &step, uint64_t id)
{
  return std::find(step.layers.begin(), step.layers.end(), id) != step.layers.end() ||
         std::any_of(step.children.begin(), step.children.end(), [&](const MaskStep &s) { return mask_step_names(s, id); });
}

/* "moves, fades and masks" */
static std::string words_joined(const std::vector<std::string> &words)
{
  std::string list;
  for (size_t i = 0; i < words.size(); ++i) {
    list += (i == 0 ? "" : i + 1 == words.size() ? " and " : ", ") + words[i];
  }
  return list;
}

/* A frame-by-frame group holds only its own drawings: a group made of some goes above it, and what is put in it out of it. */
std::string frames_group_lost(const Document &doc, const std::vector<uint64_t> &ids)
{
  for (const uint64_t id : ids) {
    const Layer *around = layer_parent(doc, id);
    if (!around || !around->frame_by_frame) {
      continue;
    }
    if (around->is_reference()) {
      return "\"" + around->name + "\" is a live copy and can't hold a group: Break Reference first";
    }
    if (const std::vector<std::string> carries = group_carries(*around); !carries.empty()) {
      return "\"" + around->name + "\" " + words_joined(carries) + " what is inside it and can't hold a group: \"" +
             layer_find(doc, id)->name + "\" would come out of it and lose that";
    }
  }
  return "";
}

static const Layer *layer_named(const Document &doc, const std::string &name)
{
  for (const Layer *l : document_layers_flat(doc)) {
    if (l->name == name) {
      return l;
    }
  }
  return nullptr;
}

/* What Symmetrize did, for the report, and the copies it made (`copies` their top layers,
 * `copy_ids` every layer in them). */
struct SymmetrizeLog {
  std::vector<std::string> made, replaced, centred, skipped, notes;
  /* Why a copy is beside its source. */
  std::vector<std::string> beside;
  /* Locked, they or a layer in them: not made anew. */
  std::vector<uint64_t> locked;
  /* What couldn't be mirrored just as it showed. */
  std::vector<std::string> otherwise;
  std::vector<uint64_t> copies;
  std::set<uint64_t> copy_ids;
  /* Layers made new, each with the one it was made from. */
  std::vector<std::pair<uint64_t, uint64_t>> made_from;
  /* Every layer copied, those inside groups too, with its copy; and the settings of the Joint Patches they have, their keys
   * under the other side's actions. */
  std::map<uint64_t, uint64_t> across;
  /* For each layer of a copy, the layers its links name in their order (symmetrize_links_map): those outside what was copied, 0 for
   * one inside, whose copy is named already. */
  std::map<uint64_t, std::vector<uint64_t>> outside;
  std::map<uint64_t, JointSettings> joints;
  int patches = 0;
};

static void layer_tree_walk(Layer &l, const std::function<void(Layer &)> &fn)
{
  fn(l);
  for (Layer &child : l.children) {
    layer_tree_walk(child, fn);
  }
}

/* The other side of a sided layer, by the groups it is in, or null. */
static const Layer *symmetrize_partner(Document &doc, uint64_t id)
{
  return layer_find(std::as_const(doc), layer_other_side(doc, id).partner);
}

/* The links of `l` (layer_links_map) but for what its bones hang from, which a copy is hung from anew where it goes. */
static void symmetrize_links_map(Layer &l, const std::function<uint64_t(uint64_t)> &map)
{
  std::vector<uint64_t> hung;
  for (Bone &b : l.bones) {
    hung.push_back(std::exchange(b.outer_layer, 0));
  }
  layer_links_map(l, map);
  for (size_t i = 0; i < l.bones.size(); i++) {
    l.bones[i].outer_layer = hung[i];
  }
}

/* Among the bone layers around `group`, the one in the place of `rig`, a bone layer on the other side: null when there is
 * none; `rig` itself around both. */
static const Layer *bone_layer_across(const Document &doc, uint64_t rig, uint64_t group)
{
  for (const uint64_t wanted : {rig, layer_other_side(doc, rig).partner}) {
    for (const Layer *l = bone_layer_from(doc, group); l && wanted; l = bone_layer_from(doc, layer_parent_id(doc, l->id))) {
      if (l->id == wanted) {
        return l;
      }
    }
  }
  return nullptr;
}

/* The copies just made put where Clip to Below holds: a base's above everything clipped to its original (right above the
 * original it would come between, and take them), and a clipped one's on top of its base's other side, where it has one. */
static void symmetrize_clips_place(Document &doc, const std::vector<std::pair<uint64_t, uint64_t>> &copies,
                                   const std::map<uint64_t, uint64_t> &bases)
{
  /* Right above `under` and what is clipped to it, in the same group. */
  const auto place = [&](uint64_t id, uint64_t under) {
    int index = 0, at = 0;
    std::vector<Layer> *list = layer_container(doc, id, &index);
    if (!list || layer_container(doc, under, &at) != list) {
      return;
    }
    Layer moved = std::move((*list)[size_t(index)]);
    list->erase(list->begin() + index);
    layer_container(doc, under, &at);
    while (at > 0 && (*list)[size_t(at - 1)].clip_to_below) {
      at--;
    }
    list->insert(list->begin() + at, std::move(moved));
  };
  std::vector<std::pair<uint64_t, uint64_t>> clipped;
  for (const auto &[source, copy] : copies) {
    const auto base = bases.find(source);
    if (base != bases.end() && base->second != 0) {
      clipped.push_back({copy, base->second});
      continue;
    }
    if (std::any_of(bases.begin(), bases.end(), [&, from = source](const auto &b) { return b.second == from; })) {
      place(copy, source);
    }
  }
  /* The lowest first, each going on top of the one before. */
  const auto depth = [&](uint64_t id) {
    int index = 0;
    layer_container(doc, id, &index);
    return index;
  };
  std::stable_sort(clipped.begin(), clipped.end(), [&](const auto &a, const auto &b) { return depth(a.first) > depth(b.first); });
  for (const auto &[copy, base] : clipped) {
    const auto made = std::find_if(copies.begin(), copies.end(), [&, of = base](const auto &c) { return c.first == of; });
    const Layer *partner = made == copies.end() ? symmetrize_partner(doc, base) : nullptr;
    if (const uint64_t other = made != copies.end()                  ? made->second :
                               partner && !partner->clip_to_below ? partner->id :
                                                                    0; other != 0) {
      place(copy, other);
    }
  }
}

/* A copy's layers, and the bones in them, in the other side's collections (as Symmetrize on bones puts a bone); its bone
 * layers' panels list those, with the eyes and stars theirs had. */
static void symmetrize_collections(const Document &doc, Layer &copy)
{
  layer_tree_walk(copy, [&](Layer &l) {
    l.collections = collections_mirrored(doc, l.collections);
    for (Bone &b : l.bones) {
      b.collections = collections_mirrored(doc, b.collections);
    }
    std::vector<BoneCollection> panel;
    for (BoneCollection c : l.bone_collections) {
      c.id = collections_mirrored(doc, {c.id}).front();
      if (std::none_of(panel.begin(), panel.end(), [&](const BoneCollection &p) { return p.id == c.id; })) {
        panel.push_back(c);
      }
    }
    l.bone_collections = std::move(panel);
    if (l.active_collection) {
      l.active_collection = collections_mirrored(doc, {l.active_collection}).front();
    }
  });
}

/* Makes (or remakes) the other side of the sided layer `id`, from whichever of the pair sits on the
 * `from` side (1 +, -1 -), or from `id` itself (0). `onto`: the layer to remake, whatever its name. */
static void symmetrize_pair(Document &doc, uint64_t id, int from, SymmetrizeAnimation animation, std::set<uint64_t> &done,
                            SymmetrizeLog &log, uint64_t onto = 0)
{
  const Layer *layer = layer_find(doc, id);
  const Layer *partner = onto ? layer_find(doc, onto) : symmetrize_partner(doc, id);
  int index = 0;
  if (done.count(id) || (partner && done.count(partner->id))) {
    return;
  }
  done.insert(id);
  if (partner) {
    done.insert(partner->id);
  }
  const std::string side = from > 0 ? "+" : "-";
  const Layer *source = nullptr, *target = nullptr;
  if (from == 0 || symmetrize_side(doc, *layer) == from) {
    source = layer;
    target = partner;
  }
  else if (partner && symmetrize_side(doc, *partner) == from) {
    source = partner;
    target = layer;
  }
  else {
    log.skipped.push_back(layer->name + (partner ? " (neither it nor " + partner->name + " is on the " + side + " side)"
                                                 : " (not on the " + side + " side)"));
    return;
  }
  if (const Layer *locked = target ? layer_locked_in(*target) : nullptr) {
    log.locked.push_back(locked->id);
    return;
  }
  const uint64_t source_id = source->id, target_id = target ? target->id : 0, source_in = layer_parent_id(doc, source_id);
  const std::string made_name = layer_other_side_name(*source);
  /* The group the copy goes in: the one its source's place is on the other side, where a copy left beside the source
   * goes too. */
  uint64_t goes_in = target_id ? layer_parent_id(doc, target_id) : source_in;
  std::string moved_to;
  if (!onto) {
    const LayerOtherSide place = layer_other_side(doc, source_id);
    if (place.parent != goes_in && place.partner == target_id && (!target_id || place.moves)) {
      const Layer &group = *layer_find(doc, place.parent);
      if (!layer_other_side_fits(doc, place.parent)) {
        log.beside.push_back((target_id ? target->name : made_name) + " is beside " + source->name + ": " + group.name +
                             " can't hold it");
      }
      else {
        goes_in = place.parent;
        moved_to = target_id ? group.name : "";
        if (target_id) {
          int at = 0;
          std::vector<Layer> *from_list = layer_container(doc, target_id, &at);
          Layer moved = std::move((*from_list)[size_t(at)]);
          from_list->erase(from_list->begin() + at);
          at = layer_other_side_index(doc, source_id, goes_in);
          std::vector<Layer> &list = layer_find(doc, goes_in)->children;
          list.insert(list.begin() + at, std::move(moved));
        }
      }
    }
    else if (!target_id && !place.missing.empty()) {
      log.beside.push_back(made_name + " is beside " + source->name + ": there is no " + place.missing);
    }
    source = layer_find(doc, source_id);
    target = target_id ? layer_find(doc, target_id) : nullptr;
  }

  std::set<uint64_t> inside, remade;
  layer_tree_walk(*layer_find(doc, source_id), [&](Layer &l) { inside.insert(l.id); });
  if (target_id) {
    layer_tree_walk(*layer_find(doc, target_id), [&](Layer &l) { remade.insert(l.id); });
  }
  /* The references in it are broken in a copy of the document, as Break Reference does: with the bones, actions and places that
   * show the same there, which is what is mirrored. (They stay references here, and their drivers with them.) */
  std::vector<uint64_t> to_break;
  symmetrize_unreferenced(doc, *source, inside, remade, false, to_break);
  std::optional<Document> with_broken;
  if (!to_break.empty()) {
    with_broken = doc;
    ReportsHeld reports;
    references_break(*with_broken, to_break);
    for (const Report &r : reports.held) {
      if (r.type != ReportType::Info) {
        log.otherwise.push_back(r.message);
      }
    }
    source = layer_find(*with_broken, source_id);
  }
  Document &from_doc = with_broken ? *with_broken : doc;

  /* Where it goes: flipped across the source's axis, in the target's parent's space. */
  const Transform2D flip_x = Transform2D::scaling({-1.0f, 1.0f});
  const Transform2D axis = symmetrize_axis_space(from_doc, source_id), axis_to = symmetrize_axis_in(doc, goes_in);
  const Transform2D target_parent = goes_in ? layer_setup_world_transform(doc, goes_in) : Transform2D();
  const Transform2D local = target_parent.inverted() * axis_to * flip_x * axis.inverted() *
                            parent_setup_space(from_doc, source_id) * source->local_transform() * flip_x;

  const bool keep = animation != SymmetrizeAnimation::None;
  /* Where its actions' keys go across, from the source's rig and the bone layers around it. */
  std::map<uint64_t, const Layer *> rigs_across;
  for (const Layer *rig = bone_layer_from(doc, source_in); rig; rig = bone_layer_from(doc, layer_parent_id(doc, rig->id))) {
    if (const Layer *other = bone_layer_across(doc, rig->id, goes_in); other != rig) {
      rigs_across[rig->id] = other;
    }
  }
  const SymmetrizeNames names = keep ? symmetrize_action_names(from_doc, *source, rigs_across) : SymmetrizeNames();
  for (const JointPatch &p : from_doc.joint_patches) {
    if (log.joints.count(p.id) || !(inside.count(p.a) || inside.count(p.b) || inside.count(p.shape))) {
      continue;
    }
    const JointSettings now = joint_settings(from_doc, p);
    JointSettings &kept = log.joints[p.id];
    kept.length = now.length;
    kept.side = now.side;
    if (keep) {
      Layer holder;
      holder.joint_settings = {now};
      for (const std::string &name : symmetrize_actions_apply(holder, names)) {
        log.notes.push_back("a Joint Patch's keys in " + name + " (no other side's action to go to)");
      }
      kept = holder.joint_settings.front();
    }
  }
  std::map<uint64_t, uint64_t> remap;
  Layer copy = layer_copy_with_new_ids(doc, *source, &remap);
  symmetrize_contents(copy, symmetrize_bone_flip(from_doc, source_id, bone_layer_from(doc, goes_in)), true, keep);
  symmetrize_collections(doc, copy);
  layer_set_local_transform(copy, local, source->scale.x < 0.0f);
  /* Its X axis tilted as the source's is, the other way, and not turned instead: a copy still showing its original's turn
   * as its own (a reference) would lose that. */
  copy.rotation += source->shear.x;
  copy.shear = copy.shear - float2(source->shear.x, source->shear.x);
  copy.position += text_box_across(copy);
  if (copy.is_media()) {
    /* (Its keys go by the setup's, below.) */
    copy.scale.x = -copy.scale.x;
  }
  if (keep) {
    /* Its keys as changes from the setup, through the same reflection as its place. */
    const Transform2D across = target_parent.inverted() * axis_to * flip_x * axis.inverted() * parent_setup_space(from_doc, source_id);
    const float2 was_at = source->position, was_shear = source->shear, was_scale = source->scale;
    const float was_turn = source->rotation;
    channel_values_map(copy.position_keys,
                       [&](float2 v) { return copy.position + across.apply_vector(v - was_at); });
    channel_values_map(copy.rotation_keys, [&](float v) { return copy.rotation - (v - was_turn); });
    channel_values_map(copy.shear_keys, [&](float2 v) { return copy.shear - (v - was_shear); });
    const float2 scale = copy.scale;
    channel_values_map(copy.scale_keys, [&](float2 v) {
      const auto by = [](float v1, float now, float was) { return std::fabs(was) > 1e-9f ? v1 * now / was : v1 + now - was; };
      return float2(by(v.x, scale.x, was_scale.x), by(v.y, scale.y, was_scale.y));
    });
    for (const std::string &name : symmetrize_actions_apply(copy, names)) {
      log.notes.push_back((target ? target->name : made_name) + "'s keys in " + name + " (no other side's action to go to)");
    }
  }
  else {
    clear_transform_keys(copy);
  }

  /* Remaking: the old contents go, and the new layers take the ids of the old ones of the same name,
   * so masks naming those still find them. */
  /* (Several of one name in their order: the first again is the first.) */
  struct OldLayer {
    uint64_t id;
    std::string name;
    /* The groups it is in below the one remade, the numbers added to their names left out. */
    std::string groups;
    bool group;
    bool taken = false;
  };
  std::vector<OldLayer> old_layers;
  /* f(layer, the groups it is in) for every layer in `top`, by `named`. */
  const auto each_inside = [&](Layer &top, const auto &named, const auto &f) {
    const auto walk = [&](auto &&self, Layer &group, const std::string &groups) -> void {
      for (Layer &child : group.children) {
        f(child, groups);
        self(self, child, groups + layer_name_unnumbered(named(child)) + "/");
      }
    };
    walk(walk, top, "");
  };
  std::optional<Layer> old_target;
  if (target_id && animation == SymmetrizeAnimation::KeepPartner) {
    old_target = *layer_find(doc, target_id);
  }
  std::map<uint64_t, std::vector<JointSettings>> patched;
  if (target_id) {
    Layer *t = layer_find(doc, target_id);
    layer_tree_walk(*t, [&](Layer &l) { patched[l.id] = l.joint_settings; });
    each_inside(*t, [](const Layer &l) { return l.name; },
                [&](Layer &l, const std::string &groups) { old_layers.push_back({l.id, l.name, groups, l.is_group()}); });
    t->children.clear();
  }
  /* Told now, while the copies have ids of their own: next they take those of the layers they replace, which the source may
   * name too. */
  std::set<uint64_t> own;
  layer_tree_walk(copy, [&](Layer &l) { own.insert(l.id); });
  std::map<uint64_t, std::vector<uint64_t>> outside;
  layer_tree_walk(copy, [&](Layer &l) {
    std::vector<uint64_t> &named = outside[l.id];
    symmetrize_links_map(l, [&](uint64_t id) {
      named.push_back(own.count(id) ? 0 : id);
      return id;
    });
  });
  std::map<uint64_t, uint64_t> reassign;
  /* The drawings of a switch linked by name keep their names: it is by them that it is. */
  std::set<uint64_t> by_name;
  layer_tree_walk(copy, [&](Layer &l) {
    if (l.is_switch() && l.switch_link) {
      switch_link_named(l, by_name);
    }
  });
  /* Each new layer the old one in its place: of its name in the same groups, else of its name anywhere, else (a name taken
   * had a number added when it was first made: "EyeRig 1" beside "EyeRig") the same leaving that out, and then every number.
   * A drawing never a group's. */
  std::map<uint64_t, OldLayer *> old_of;
  for (int numbers = 0; numbers < LAYER_NAMES_NUMBERS; numbers++) {
    for (const bool same_groups : {true, false}) {
      each_inside(copy, layer_other_side_name, [&](Layer &l, const std::string &groups) {
        const std::string flipped = layer_other_side_name(l);
        for (OldLayer &o : old_layers) {
          if (!old_of.count(l.id) && !o.taken && o.group == l.is_group() && (!same_groups || o.groups == groups) &&
              layer_names_match(o.name, flipped, numbers))
          {
            old_of[l.id] = &o;
            o.taken = true;
          }
        }
      });
    }
  }
  for (Layer &child : copy.children) {
    layer_tree_walk(child, [&](Layer &l) {
      const std::string flipped = layer_other_side_name(l);
      const bool named = by_name.count(l.id) != 0;
      if (const auto it = old_of.find(l.id); it != old_of.end()) {
        reassign[l.id] = it->second->id;
        l.id = it->second->id;
        l.name = named ? flipped : it->second->name;
      }
      else {
        l.name = layer_named(doc, flipped) && !named ? document_layer_unique_name(doc, flipped) : flipped;
      }
    });
  }
  if (!reassign.empty()) {
    for (auto &[from_id, to_id] : remap) {
      if (const auto it = reassign.find(to_id); it != reassign.end()) {
        to_id = it->second;
      }
    }
    const auto reassigned = [&](uint64_t i) {
      const auto it = reassign.find(i);
      return it != reassign.end() ? it->second : i;
    };
    layer_tree_walk(copy, [&](Layer &l) {
      layer_links_map(l, reassigned);
      /* A switch's keys name its children, which took the old ones' ids. */
      switch_remap(l, reassign);
    });
  }

  for (auto &[was_id, named] : outside) {
    const auto it = reassign.find(was_id);
    log.outside[target_id && was_id == copy.id ? target_id : it != reassign.end() ? it->second : was_id] = std::move(named);
  }
  uint64_t placed = 0;
  if (target_id) {
    Layer &t = *layer_find(doc, target_id);
    copy.id = t.id;
    copy.name = t.name;
    copy.expanded = t.expanded;
    remap[source_id] = t.id;
    t = std::move(copy);
    placed = target_id;
    log.replaced.push_back(t.name + (moved_to.empty() ? "" : " (moved to " + moved_to + ")"));
  }
  else {
    copy.name = layer_named(doc, made_name) ? document_layer_unique_name(doc, made_name) : made_name;
    placed = copy.id;
    log.made.push_back(copy.name + (goes_in != source_in ? " in " + layer_find(doc, goes_in)->name : ""));
    log.made_from.push_back({source_id, copy.id});
    if (goes_in != source_in) {
      const int at = layer_other_side_index(doc, source_id, goes_in);
      std::vector<Layer> &list = layer_find(doc, goes_in)->children;
      list.insert(list.begin() + at, std::move(copy));
    }
    else {
      /* Above the source, so a Clip to Below source and its copy clip to the same layer. */
      std::vector<Layer> *container = layer_container(doc, source_id, &index);
      container->insert(container->begin() + index, std::move(copy));
    }
  }
  /* Bones that hung from a bone of a bone layer around them (symmetrize_bones let go of it, keeping where they rest) hang
   * again: from that bone's copy when its bone layer was mirrored with them (the copy keeps its bones' ids), else from
   * the bone on its other side (hips has none: the same one). Outer bone layers first, so each hangs from one placed. */
  /* (As they were with the references broken: one still a reference has no bones of its own.) */
  const auto was_rig = [&](uint64_t id) -> const Layer * {
    return with_broken ? layer_find(std::as_const(*with_broken), id) : layer_find(std::as_const(doc), id);
  };
  std::map<uint64_t, uint64_t> source_of;
  for (const auto &[from_id, to_id] : remap) {
    source_of[to_id] = from_id;
  }
  std::vector<uint64_t> rigs;
  layer_tree_walk(*layer_find(doc, placed), [&](Layer &l) {
    if (l.is_bone_layer()) {
      rigs.push_back(l.id);
    }
  });
  for (const uint64_t rig_id : rigs) {
    const auto src_it = source_of.find(rig_id);
    const Layer *was = src_it != source_of.end() ? was_rig(src_it->second) : nullptr;
    for (size_t i = 0; was && i < was->bones.size(); i++) {
      const Bone sb = was->bones[i];
      if (sb.outer_bone == 0) {
        continue;
      }
      const auto mirrored_with = remap.find(sb.outer_layer);
      Layer *rig = layer_find(doc, rig_id);
      /* (In another bone layer than the source, the one there in its place.) */
      const Layer *across = mirrored_with != remap.end() ? nullptr : bone_layer_across(doc, sb.outer_layer, goes_in);
      Layer *outer = layer_find(doc, mirrored_with != remap.end() ? mirrored_with->second : across ? across->id : 0);
      Bone *b = rig ? bone_find(*rig, sb.id) : nullptr;
      if (b && outer && outer->is_bone_layer()) {
        uint64_t hangs_from = sb.outer_bone;
        if (mirrored_with == remap.end() && outer->id == sb.outer_layer) {
          hangs_from = bone_mirror_id(*outer, sb.outer_bone);
        }
        else if (mirrored_with == remap.end()) {
          const Layer *its = layer_find(std::as_const(doc), sb.outer_layer);
          const Bone *was_from = its ? bone_find(*its, sb.outer_bone) : nullptr;
          const Bone *to = was_from ? bone_find_by_name(*outer, bone_mirror_name(was_from->name)) : nullptr;
          to = to || !was_from ? to : bone_find_by_name(*outer, was_from->name);
          hangs_from = to ? to->id : 0;
        }
        if (hangs_from != 0) {
          bone_outer_parent_set(doc, *rig, *b, *outer, hangs_from, sb.follow_knob);
        }
      }
      was = was_rig(src_it->second);
    }
  }
  /* (Its keys are in the frames its bones hang from: once these hang.) */
  if (old_target) {
    symmetrize_keep_partner(*layer_find(doc, placed), *old_target);
  }
  if (target_id) {
    /* Its own Joint Patches' stay: those the source has too are changed by symmetrize_patches. */
    layer_tree_walk(*layer_find(doc, placed), [&](Layer &l) {
      const auto it = patched.find(l.id);
      l.joint_settings = it != patched.end() ? it->second : std::vector<JointSettings>();
    });
  }
  log.copies.push_back(placed);
  log.copy_ids.insert(placed);
  for (const auto &[from_id, to_id] : remap) {
    log.copy_ids.insert(to_id);
    log.across[from_id] = to_id;
  }
}

/* Whether `layer` is named for a side, or is in a group that is. */
static bool layer_of_a_side(const Document &doc, const Layer &layer)
{
  for (const Layer *l = &layer; l; l = layer_parent(doc, l->id)) {
    if (layer_other_side_name(*l) != l->name) {
      return true;
    }
  }
  return false;
}

/* After the copies are made: the Joint Patches of the layers copied, made (or changed) between their other sides, a layer in
 * the middle patched to both. `shape`: the patch shape run on alone, whose patch goes across, or 0. */
static void symmetrize_patches(Document &doc, SymmetrizeAnimation animation, uint64_t shape, std::set<uint64_t> &done,
                               SymmetrizeLog &log)
{
  const std::map<uint64_t, uint64_t> across = log.across;
  /* A layer's other side: 0 for none. */
  const auto other = [&](uint64_t id) -> uint64_t {
    if (const auto it = across.find(id); it != across.end()) {
      return it->second;
    }
    for (const auto &[from, to] : across) {
      if (to == id) {
        return from;
      }
    }
    const Layer *l = layer_find(std::as_const(doc), id);
    if (!l) {
      return 0;
    }
    if (layer_other_side_name(*l) != l->name) {
      const Layer *partner = symmetrize_partner(doc, id);
      return partner ? partner->id : 0;
    }
    return layer_of_a_side(doc, *l) ? 0 : id;
  };
  const Transform2D flip_x = Transform2D::scaling({-1.0f, 1.0f});
  std::map<uint64_t, uint64_t> shapes_made;
  const std::vector<JointPatch> now = doc.joint_patches;
  for (const JointPatch &p : now) {
    if (!across.count(p.a) && !across.count(p.b) && !(shape && p.shape == shape)) {
      continue;
    }
    const uint64_t a = other(p.a), b = other(p.b);
    if (!a || !b || a == b || (a == p.a && b == p.b) || (a == p.b && b == p.a) ||
        joint_patch_refused(*layer_find(doc, a), *layer_find(doc, b)))
    {
      continue;
    }
    const JointPatch *was = joint_patch_between(doc, a, b);
    const bool had = was != nullptr;
    JointPatch made = had ? *was : JointPatch();
    if (!had) {
      made.id = doc.next_joint_patch++;
      made.a = a;
      made.b = b;
    }
    const uint64_t shape_was = made.shape;
    made.crease = p.crease;
    made.flat = p.flat;
    made.enabled = p.enabled;
    made.render = p.render;
    made.shape = 0;
    if (const auto it = across.find(p.shape); it != across.end()) {
      made.shape = it->second;
    }
    else if (const auto it2 = shapes_made.find(p.shape); it2 != shapes_made.end()) {
      made.shape = it2->second;
    }
    else if (const Layer *from = p.shape ? layer_find(std::as_const(doc), p.shape) : nullptr) {
      uint64_t onto = shape_was != p.shape && layer_find(std::as_const(doc), shape_was) ? shape_was : 0;
      const bool anew = onto == 0;
      if (anew) {
        /* Just above the one in front there, as a new patch's goes. */
        Layer empty;
        empty.type = LayerType::Vector;
        empty.patch_shape = true;
        empty.name = layer_other_side_name(*from);
        if (layer_named(doc, empty.name)) {
          empty.name = document_layer_unique_name(doc, empty.name);
        }
        onto = empty.id = doc.next_layer_id++;
        int index = 0;
        std::vector<Layer> *container = layer_container(doc, joint_patch_front(doc, made), &index);
        container->insert(container->begin() + index, std::move(empty));
      }
      /* (Said as its patch, not as a layer.) */
      const std::vector<std::string> replaced = log.replaced;
      symmetrize_pair(doc, p.shape, 0,
                      anew && animation == SymmetrizeAnimation::KeepPartner ? SymmetrizeAnimation::Mirror : animation, done, log,
                      onto);
      log.replaced = replaced;
      made.shape = shapes_made[p.shape] = onto;
    }
    const auto kept = log.joints.find(p.id);
    JointSettings settings = kept != log.joints.end() ? kept->second : joint_settings(doc, p);
    const Transform2D axis = symmetrize_axis_space(doc, across.count(p.a) || !across.count(p.b) ? p.a : p.b);
    if (joint_side_turns(doc, p, axis * flip_x * axis.inverted())) {
      settings.side = 1.0f - settings.side;
      channel_values_map(settings.side_keys, [](float v) { return 1.0f - v; });
    }
    if (had) {
      *joint_patch_find(doc, made.id) = made;
    }
    else {
      doc.joint_patches.push_back(made);
    }
    JointSettings &to = *joint_settings_of(doc, made);
    settings.patch = made.id;
    if (had && animation == SymmetrizeAnimation::KeepPartner) {
      /* Its own keys, or none: a value it keys stays with them. */
      const auto keep = [](float &value, Channel<float> &keys, float own, const Channel<float> &own_keys) {
        value = own_keys.animated() || !own_keys.actions.empty() ? own : value;
        keys = own_keys;
      };
      keep(settings.length, settings.length_keys, to.length, to.length_keys);
      keep(settings.side, settings.side_keys, to.side, to.side_keys);
    }
    to = settings;
    if (shape_was != made.shape) {
      document_remove_patch_shape(doc, shape_was);
    }
    for (const uint64_t id : {a, b}) {
      layer_touch(*layer_find(doc, id));
    }
    log.patches++;
  }
  joint_patches_tidy(doc);
}

/* After every copy is made: their mask rows and Draw Order naming a layer of a side outside them name that layer's other
 * side instead, when there is one: for one that is a copy too, what it was made from. */
static void symmetrize_flip_links(Document &doc, const SymmetrizeLog &log)
{
  const std::function<uint64_t(uint64_t)> other = [&](uint64_t id) {
    if (log.copy_ids.count(id)) {
      const auto from = std::find_if(log.across.begin(), log.across.end(), [&](const auto &a) { return a.second == id; });
      return from != log.across.end() && layer_find(std::as_const(doc), from->first) ? from->first : id;
    }
    const Layer *l = layer_find(doc, id);
    if (!l || !layer_of_a_side(doc, *l)) {
      return id;
    }
    /* Any but the copies (a reference would show itself), else a copy. */
    uint64_t partner = layer_other_side(doc, id, log.copy_ids).partner;
    partner = partner ? partner : layer_other_side(doc, id).partner;
    return partner ? partner : id;
  };
  for (const uint64_t id : log.copies) {
    if (Layer *copy = layer_find(doc, id)) {
      layer_tree_walk(*copy, [&](Layer &l) {
        const uint64_t showed = l.reference_source;
        const auto it = log.outside.find(l.id);
        size_t at = 0;
        symmetrize_links_map(l, [&](uint64_t link) {
          const uint64_t named = it != log.outside.end() && at < it->second.size() ? it->second[at] : link;
          at++;
          return named == link ? other(link) : link;
        });
        /* References never chain, nor show themselves. */
        const Layer *source = l.is_reference() ? layer_find(doc, l.reference_source) : nullptr;
        if (source && source->is_reference()) {
          l.reference_source = source->reference_source;
        }
        if (showed && l.reference_source == l.id) {
          l.reference_source = showed;
        }
      });
    }
  }
}

void layer_operators_register()
{
  {
    /* Show Active (. or Numpad .). */
    OperatorType ot;
    ot.idname = "layer.show_active";
    ot.name = "Show Active";
    ot.description = "Scroll to the active layer, opening its groups (. or Numpad .)";
    ot.poll = [](Context &C) { return C.document && C.wm && document_active_layer(*C.document); };
    ot.exec = [](Context &C) {
      Document &doc = *C.document;
      const uint64_t id = doc.active_layer;
      bool opened = false;
      for (Layer *p = layer_parent(doc, id); p; p = layer_parent(doc, p->id)) {
        opened |= !p->expanded;
        p->expanded = true;
      }
      if (opened && C.undo) {
        /* Folding is the project's (saved), not an edit to undo. */
        C.undo->mark_changed();
      }
      C.wm->layers_show_active = id;
      C.wm->layers_show_active_serial++;
      return OpStatus::Finished;
    };
    operators().add(std::move(ot));
  }
  {
    OperatorType ot;
    ot.idname = "layer.auto_focus";
    ot.name = "Auto Focus";
    ot.description = "Fold every group except those holding the selected layers";
    ot.poll = [](Context &C) { return C.document && document_active_layer(*C.document); };
    ot.exec = [](Context &C) {
      Document &doc = *C.document;
      std::set<uint64_t> holding, picked;
      for (const Layer *layer : document_layers_flat(doc)) {
        if (layer->selected || layer->id == doc.active_layer) {
          picked.insert(layer->id);
          for (const Layer *p = layer_parent(doc, layer->id); p; p = layer_parent(doc, p->id)) {
            holding.insert(p->id);
          }
        }
      }
      /* Not marked as a change: it follows the selection, so an unsaved mark would add nothing to keep. */
      for (const Layer *flat : document_layers_flat(doc)) {
        if (holding.count(flat->id)) {
          layer_find(doc, flat->id)->expanded = true;
        }
        else if (flat->is_group() && !picked.count(flat->id)) {
          layer_find(doc, flat->id)->expanded = false;
        }
      }
      return OpStatus::Finished;
    };
    operators().add(std::move(ot));
  }
  {
    /* The Select Layer tool and Alt-click: the layer shown at a point. */
    OperatorType ot;
    ot.idname = "layer.select_at";
    ot.name = "Select Layer";
    ot.description = "Select the drawing layer at a point (Shift: toggle, Ctrl: remove)";
    ot.flag = OPTYPE_REGISTER | OPTYPE_UNDO;
    ot.poll = [](Context &C) { return C.document != nullptr; };
    ot.exec = [](Context &C) {
      Document &doc = *C.document;
      uint64_t id = 0;
      if (op_has_arg(C, "layer")) {
        const Layer *l = layer_by_name_or_id(doc, op_arg(C, "layer"));
        id = l ? l->id : 0;
      }
      else {
        LayerPickOptions options;
        options.tolerance = std::max(0.0f, op_arg_float(C, "tolerance", 0.0f));
        options.show_guides = doc.overlays.show && doc.overlays.guides;
        if (C.wm) {
          options.local_view = C.wm->local_view;
        }
        const std::vector<uint64_t> hits =
            layers_at(doc, {op_arg_float(C, "x", 0.0f), op_arg_float(C, "y", 0.0f)}, options);
        id = hits.empty() ? 0 : hits.front();
      }
      if (id != 0 && op_arg_bool(C, "group")) {
        id = layer_pick_group(doc, id);
      }
      if (id == 0) {
        return OpStatus::Cancelled;
      }
      const std::string mode = op_arg(C, "mode", "SET");
      const LayerPickMode pick = mode == "TOGGLE" ? LayerPickMode::Toggle
                                 : mode == "REMOVE" ? LayerPickMode::Remove
                                                    : LayerPickMode::Set;
      if (mode != "SET" && mode != "TOGGLE" && mode != "REMOVE") {
        report(ReportType::Error, "mode is SET, TOGGLE or REMOVE");
        return OpStatus::Cancelled;
      }
      if (!layer_pick_apply(doc, id, pick)) {
        return OpStatus::Cancelled;
      }
      const Layer *picked = layer_find(doc, id);
      C.undo_name = std::string(pick == LayerPickMode::Remove ? "Deselect " : "Select ") + picked->name;
      return OpStatus::Finished;
    };
    operators().add(std::move(ot));
  }
  {
    /* = : up the layer tree, Select Parent. */
    OperatorType ot;
    ot.idname = "layer.select_parent";
    ot.name = "Select Parent";
    ot.description = "Select the group holding the active layer (=)";
    ot.flag = OPTYPE_REGISTER | OPTYPE_UNDO;
    ot.poll = [](Context &C) {
      return C.document && document_active_layer(*C.document) &&
             layer_parent(*C.document, C.document->active_layer) != nullptr;
    };
    ot.exec = [](Context &C) {
      Document &doc = *C.document;
      const Layer *parent = layer_parent(doc, doc.active_layer);
      if (!parent || !layer_pick_apply(doc, parent->id, LayerPickMode::Set)) {
        return OpStatus::Cancelled;
      }
      C.undo_name = "Select " + parent->name;
      if (C.wm) {
        /* The Layers editor scrolls to it. */
        C.wm->layers_show_active = parent->id;
        C.wm->layers_show_active_serial++;
      }
      return OpStatus::Finished;
    };
    operators().add(std::move(ot));
  }
  /* Alt A in the Layers editor, and a click on its empty space: nothing picked, the active layer kept for
   * editing. */
  layer_operator("layer.select_none", "Deselect All Layers",
                 "Deselect every layer (Alt A); the active one stays active",
                 [](Context &C) { return C.document != nullptr; }, [](Context &C) {
                   Document &doc = *C.document;
                   const std::vector<const Layer *> flat = document_layers_flat(doc);
                   if (doc.active_unpicked == doc.active_layer && !doc.camera.selected &&
                       std::none_of(flat.begin(), flat.end(), [](const Layer *l) { return l->selected; }))
                   {
                     return OpStatus::Cancelled;
                   }
                   layers_deselect(doc);
                   doc.camera.selected = false;
                   doc.active_unpicked = doc.active_layer;
                   return OpStatus::Finished;
                 });
  /* With X mirror editing on, inside a sided group (Arm_L) its partner (Arm_R) gets one too. */
  layer_operator("layer.new", "New Layer", "Add a vector layer above the active layer", nullptr, [](Context &C) {
    document_add_layer_mirrored(*C.document, LayerType::Vector);
    return OpStatus::Finished;
  });

  /* The header's X: the active layer and every other one being edited, all as the active one is made; a sided one's
   * other side with it. */
  layer_operator("layer.mirror_x_set", "Mirror X",
                 "Mirror edits and drawing across the layer's vertical axis, and into _L / _R partners",
                 [](Context &C) { return C.document && document_active_layer(*C.document); }, [](Context &C) {
                   Document &doc = *C.document;
                   Layer *active = document_active_layer(doc);
                   if (op_has_arg(C, "layer")) {
                     active = const_cast<Layer *>(layer_by_name_or_id(doc, op_arg(C, "layer")));
                   }
                   if (!active) {
                     return OpStatus::Cancelled;
                   }
                   const bool on = op_has_arg(C, "on") ? op_arg_bool(C, "on") : !active->mirror_x;
                   std::vector<uint64_t> ids = {active->id};
                   if (!op_has_arg(C, "layer")) {
                     for (const Layer *layer : editable_layers(C)) {
                       ids.push_back(layer->id);
                     }
                     for (const Layer *layer : document_layers_flat(doc)) {
                       if (layer->selected) {
                         ids.push_back(layer->id);
                       }
                     }
                   }
                   bool changed = false;
                   for (const uint64_t id : ids) {
                     changed |= layer_mirror_x_set(doc, id, on);
                   }
                   C.undo_name = on ? "Mirror X On" : "Mirror X Off";
                   return changed ? OpStatus::Finished : OpStatus::Cancelled;
                 });

  /* A raster layer starts matched to the camera: one of its pixels on one of the render's. */
  layer_operator("layer.new_raster", "New Raster Layer",
                 "Add a raster layer above the active layer, painted with brushes",
                 nullptr, [](Context &C) {
                   Document &doc = *C.document;
                   Layer &layer = document_add_layer(doc, LayerType::Raster, document_layer_unique_name(doc, "Raster"));
                   layer.raster.pixel_size = raster_pixel_size_for(doc, raster_camera_resolution(doc, layer));
                   return OpStatus::Finished;
                 });
  const auto raster_layer = [](Context &C) -> Layer * {
    Document &doc = *C.document;
    Layer *layer = op_has_arg(C, "layer") ? const_cast<Layer *>(layer_by_name_or_id(doc, op_arg(C, "layer")))
                                          : document_active_layer(doc);
    return layer && layer->is_raster() ? layer : nullptr;
  };
  layer_operator("raster.resolution_set", "Set Resolution",
                 "Set a raster layer's resolution, resampling its picture",
                 [raster_layer](Context &C) { return C.document && raster_layer(C); },
                 [raster_layer](Context &C) {
                   Document &doc = *C.document;
                   Layer &layer = *raster_layer(C);
                   if (!op_has_arg(C, "percent")) {
                     report(ReportType::Error, "raster.resolution_set takes percent=");
                     return OpStatus::Cancelled;
                   }
                   const float size = raster_pixel_size_for(doc, op_arg_float(C, "percent", 100.0f));
                   if (size == layer.raster.pixel_size || layer_locked_refused(layer)) {
                     return OpStatus::Cancelled;
                   }
                   raster_resample(layer.raster, size);
                   frame_pictures_each(layer, [&](RasterImage &picture) { raster_resample(picture, size); });
                   C.undo_name = layer.name + ": Resolution";
                   return OpStatus::Finished;
                 });
  layer_operator("raster.match_camera", "Match Camera",
                 "Match a raster layer's pixels to the render's, resampling its picture",
                 [raster_layer](Context &C) { return C.document && raster_layer(C); },
                 [raster_layer](Context &C) {
                   Document &doc = *C.document;
                   Layer &layer = *raster_layer(C);
                   const float size = raster_pixel_size_for(doc, raster_camera_resolution(doc, layer));
                   if (std::abs(size - layer.raster.pixel_size) <= layer.raster.pixel_size * 1e-4f ||
                       layer_locked_refused(layer))
                   {
                     return OpStatus::Cancelled;
                   }
                   raster_resample(layer.raster, size);
                   frame_pictures_each(layer, [&](RasterImage &picture) { raster_resample(picture, size); });
                   C.undo_name = layer.name + ": Match Camera";
                   return OpStatus::Finished;
                 });

  layer_operator("layer.new_group", "New Group", "Add a group layer above the active layer", nullptr,
                 [](Context &C) {
                   document_add_layer_mirrored(*C.document, LayerType::Group);
                   return OpStatus::Finished;
                 });

  layer_operator("layer.new_switch", "New Switch",
                 "Add a switch layer: a group that shows one of its children",
                 nullptr, [](Context &C) {
                   document_add_layer_mirrored(*C.document, LayerType::Switch);
                   return OpStatus::Finished;
                 });

  layer_operator("layer.switch_set", "Set Switch",
                 "Show one child of a switch (Alt: for the whole hold)",
                 [](Context &C) { return C.document != nullptr; }, [](Context &C) {
                   Document &doc = *C.document;
                   const Layer *named = op_has_arg(C, "layer") ? layer_by_name_or_id(doc, op_arg(C, "layer")) : nullptr;
                   Layer *sw = op_has_arg(C, "layer") ? (named ? switch_of(doc, named->id) : nullptr)
                                                      : switch_of(doc, doc.active_layer);
                   if (!sw) {
                     report(ReportType::Warning, "Not a switch layer, nor inside one");
                     return OpStatus::Cancelled;
                   }
                   float value = 0.0f;
                   if (!switch_value_from_text(*sw, op_arg(C, "child"), &value)) {
                     report(ReportType::Warning, "\"" + sw->name + "\" has no layer named \"" + op_arg(C, "child") + "\"");
                     return OpStatus::Cancelled;
                   }
                   animation_record(doc);
                   /* Off frame 0 in an action of a bone group inside it, the switch holds its setup (its keys are the
                    * mainline's, or a linked group lead's). */
                   if (op_arg_int(C, "default", 0) == 0 && layer_keys_refused(doc, switch_keys_layer(doc, *sw))) {
                     return OpStatus::Cancelled;
                   }
                   if (op_arg_int(C, "default", 0) != 0) {
                     /* Set as Default: frame 0's pick, whatever frame this is. */
                     const int now = doc.frame_current;
                     doc.frame_current = 0;
                     switch_set(doc, *sw, value);
                     doc.frame_current = now;
                     Channel<float> &ch = sw->switch_keys;
                     sw->switch_value = ch.animated() ? ch.evaluate(now) : value;
                     ch.last = sw->switch_value;
                     switches_resolve(doc, now);
                     C.undo_name = sw->name + ": Default " + switch_value_label(*sw, value);
                     return OpStatus::Finished;
                   }
                   switch_pick(doc, *sw, value, op_arg_int(C, "hold", 0) != 0);
                   C.undo_name = sw->name + ": " + switch_value_label(*sw, value);
                   return OpStatus::Finished;
                 });

  for (const auto &[idname, name, step, tip] :
       {std::tuple{"layer.switch_next", "Next in Switch", 1,
                   "Show the switch's next child, keyed at this frame"},
        std::tuple{"layer.switch_previous", "Previous in Switch", -1,
                   "Show the switch's previous child, keyed at this frame"}})
  {
    const int dir = step;
    layer_operator(
        idname, name, tip, [](Context &C) { return C.document && switch_of(*C.document, C.document->active_layer); },
        [dir](Context &C) {
          Document &doc = *C.document;
          Layer *sw = switch_of(doc, doc.active_layer);
          if (!sw || sw->children.empty()) {
            return OpStatus::Cancelled;
          }
          /* From what the viewport shows: the child being edited, else the pick. */
          const Layer *editing = switch_child_holding(doc, *sw, doc.active_layer);
          const uint64_t from = editing ? editing->id : sw->switch_shown;
          const int n = int(sw->children.size());
          int at = -1;
          for (int i = 0; i < n; i++) {
            if (sw->children[size_t(i)].id == from) {
              at = i;
            }
          }
          const int next = at < 0 ? (dir > 0 ? 0 : n - 1) : ((at + dir) % n + n) % n;
          const float value = float(sw->children[size_t(next)].id);
          animation_record(doc);
          /* As Set Switch: off frame 0 in an action of a bone group inside it, the switch holds its setup. */
          if (layer_keys_refused(doc, switch_keys_layer(doc, *sw))) {
            return OpStatus::Cancelled;
          }
          switch_pick(doc, *sw, value, false);
          C.undo_name = sw->name + ": " + switch_value_label(*sw, value);
          return OpStatus::Finished;
        });
  }

  {
    /* Duplicate and Duplicate with Keys, for a switch's children (the asset shelf's right-click menu). */
    OperatorType ot;
    ot.idname = "layer.switch_duplicate";
    ot.name = "Duplicate";
    ot.description = "Copy a switch's child to make another drawing";
    ot.flag = OPTYPE_REGISTER | OPTYPE_UNDO;
    ot.poll = [](Context &C) { return C.document && switch_of(*C.document, C.document->active_layer); };
    ot.props = {
        op_bool_property("keys", "Timeline Keys", "Keep the timeline keys too (Duplicate with Keys)", "0"),
        [] {
          OpProperty p;
          p.name = "start_from";
          p.label = "Start From";
          p.description = "The copy's setup pose: the original's, or how it looks on this frame";
          p.items = {{"SETUP", "Setup"}, {"THIS_FRAME", "This Frame"}};
          p.fallback = "SETUP";
          p.visible = [](const OpArgs &args) {
            const auto it = args.find("keys");
            return it == args.end() || (it->second != "1" && it->second != "True" && it->second != "true");
          };
          return p;
        }(),
        op_bool_property("action_bone_keys", "Action Bone Keys", "Keep the keys its action bone actions hold", "1"),
        op_bool_property("pick", "Pick", "Show the copy on frame 0 too and select it alone", "0"),
    };
    ot.exec = [](Context &C) {
      Document &doc = *C.document;
      Layer *sw = nullptr;
      uint64_t child_id = 0;
      if (op_has_arg(C, "child")) {
        const Layer *named = layer_by_name_or_id(doc, op_arg(C, "child"));
        sw = named ? layer_parent(doc, named->id) : nullptr;
        child_id = named ? named->id : 0;
      }
      else if ((sw = switch_of(doc, doc.active_layer))) {
        const Layer *holding = switch_child_holding(doc, *sw, doc.active_layer);
        child_id = holding ? holding->id : 0;
      }
      if (!sw || !sw->is_switch() || !child_id) {
        report(ReportType::Warning, "Name a child of a switch (child=)");
        return OpStatus::Cancelled;
      }
      const auto truthy = [&](const char *name, const char *fallback) {
        const std::string v = op_arg(C, name, fallback);
        return v == "1" || v == "True" || v == "true";
      };
      const bool keys = truthy("keys", "0");
      const bool from_now = op_arg(C, "start_from", "SETUP") == "THIS_FRAME" && !keys && doc.frame_current != 0;
      const bool action_bone_keys = truthy("action_bone_keys", "1");
      const bool pick = truthy("pick", "0");
      animation_record(doc);
      /* The copy is picked and keyed here: off frame 0 in an action of a bone group inside the switch, it holds its
       * setup. */
      if (const Layer &keyed = switch_keys_layer(doc, *sw); layer_keys_refused(doc, keyed)) {
        return OpStatus::Cancelled;
      }
      const uint64_t sw_id = sw->id;
      int index = 0;
      std::vector<Layer> *container = layer_container(doc, child_id, &index);
      std::map<uint64_t, uint64_t> remap;
      Layer copy = layer_copy_with_new_ids(doc, (*container)[size_t(index)], &remap);
      copy.name = document_layer_unique_name(doc, (*container)[size_t(index)].name);
      copy.selected = false;
      /* Its bones stand in for the original's (or for what those stand in for). */
      const auto swaps = [&](auto &&self, Layer &l) -> void {
        if (l.is_bone_layer()) {
          for (auto &[old_id, new_id] : remap) {
            if (new_id != l.id) {
              continue;
            }
            for (Bone &b : l.bones) {
              if (b.swap_layer == 0) {
                b.swap_layer = old_id;
                b.swap_bone = b.id;
              }
              else if (const auto it = remap.find(b.swap_layer); it != remap.end()) {
                b.swap_layer = it->second;
              }
            }
          }
        }
        layer_masks_remap(l, remap);
        for (Layer &c : l.children) {
          self(self, c);
        }
      };
      swaps(swaps, copy);
      const uint64_t copy_id = copy.id;
      container->insert(container->begin() + index + 1, std::move(copy));
      /* (The shape of a Joint Patch in it that is somewhere else.) */
      for (const uint64_t shape : joint_shapes_along(doc, {child_id})) {
        Layer along = layer_copy_with_new_ids(doc, *layer_find(doc, shape), &remap);
        along.name = document_layer_unique_name(doc, along.name);
        along.selected = false;
        container = layer_container(doc, shape, &index);
        container->insert(container->begin() + index, std::move(along));
      }
      drivers_copy_for_layers(doc, remap);
      joint_patches_copy(doc, remap);
      Layer &placed = *layer_find(doc, copy_id);
      if (!keys) {
        if (from_now) {
          /* Its own bones first take this pose as their rest, bending its drawings to it. */
          std::vector<uint64_t> armatures;
          const auto gather = [&](auto &&self, const Layer &l) -> void {
            if (l.is_bone_layer()) {
              armatures.push_back(l.id);
            }
            for (const Layer &c : l.children) {
              self(self, c);
            }
          };
          gather(gather, placed);
          const uint64_t was_active = doc.active_layer;
          for (const uint64_t id : armatures) {
            doc.active_layer = id;
            operator_call(C, "armature.apply_pose_as_rest", {{"keep_animation", "0"}});
          }
          doc.active_layer = was_active;
        }
        layer_strip_keys(*layer_find(doc, copy_id), from_now, action_bone_keys);
      }
      Layer &now_sw = *layer_find(doc, sw_id);
      const int frame = doc.frame_current;
      if (frame != 0 || pick) {
        switch_set(doc, now_sw, float(copy_id));
      }
      if (pick) {
        layers_deselect(doc);
        doc.camera.selected = false;
        layer_find(doc, copy_id)->selected = true;
      }
      doc.active_layer = copy_id;
      switches_resolve(doc, frame);
      if (C.wm) {
        C.wm->shelf_rename = copy_id;
      }
      C.undo_name = std::string(keys ? "Duplicate with Keys: " : "Duplicate: ") + layer_find(doc, copy_id)->name;
      return OpStatus::Finished;
    };
    operators().add(std::move(ot));
  }

  layer_operator("layer.switch_add_child", "Add to Switch",
                 "Add an empty layer to the switch to draw in",
                 [](Context &C) { return C.document != nullptr; }, [](Context &C) {
                   Document &doc = *C.document;
                   const Layer *named = op_has_arg(C, "layer") ? layer_by_name_or_id(doc, op_arg(C, "layer")) : nullptr;
                   Layer *sw = switch_of(doc, named ? named->id : doc.active_layer);
                   if (!sw) {
                     report(ReportType::Warning, "Not a switch layer, nor inside one");
                     return OpStatus::Cancelled;
                   }
                   const std::string pick_arg = op_arg(C, "pick", "0");
                   const bool pick = pick_arg == "1" || pick_arg == "True" || pick_arg == "true";
                   const LayerType kind = switch_add_kind(doc, *sw);
                   animation_record(doc);
                   /* Shown by a key, which another bone group's action has no place for (as Set Switch). */
                   if ((doc.frame_current != 0 || pick) && layer_keys_refused(doc, switch_keys_layer(doc, *sw))) {
                     return OpStatus::Cancelled;
                   }
                   const uint64_t sw_id = sw->id;
                   doc.active_layer = sw_id;
                   Layer &added = document_add_layer(doc, kind,
                                                     kind == LayerType::Raster ? document_layer_unique_name(doc, "Raster")
                                                                               : std::string());
                   if (kind == LayerType::Raster) {
                     added.raster.pixel_size = raster_pixel_size_for(doc, raster_camera_resolution(doc, added));
                   }
                   const uint64_t id = added.id;
                   /* Added above the switch: into it, last. */
                   added.clip_to_below = false;
                   document_reparent_layer(doc, id, sw_id, int(layer_find(doc, sw_id)->children.size()));
                   if (doc.frame_current != 0 || pick) {
                     switch_set(doc, *layer_find(doc, sw_id), float(id));
                   }
                   if (pick) {
                     layers_deselect(doc);
                     doc.camera.selected = false;
                     layer_find(doc, id)->selected = true;
                   }
                   doc.active_layer = id;
                   switches_resolve(doc, doc.frame_current);
                   C.undo_name = "Add to " + layer_find(doc, sw_id)->name;
                   return OpStatus::Finished;
                 });

  layer_operator("layer.switch_link", "Link Switches",
                 "Link the picked switches by name; only the active one keeps its keys",
                 [](Context &C) { return C.document != nullptr; }, [](Context &C) {
                   Document &doc = *C.document;
                   std::vector<Layer *> members;
                   if (op_has_arg(C, "layers")) {
                     std::string list = op_arg(C, "layers");
                     size_t at = 0;
                     while (at <= list.size()) {
                       const size_t comma = std::min(list.find(',', at), list.size());
                       std::string part = list.substr(at, comma - at);
                       part.erase(0, part.find_first_not_of(' '));
                       part.erase(part.find_last_not_of(' ') + 1);
                       if (Layer *l = part.empty() ? nullptr : layer_by_name_or_id(doc, part); l && l->is_switch()) {
                         members.push_back(l);
                       }
                       at = comma + 1;
                     }
                   }
                   else {
                     for (const Layer *l : document_layers_flat(doc)) {
                       if (l->is_switch() && (l->selected || l->id == doc.active_layer)) {
                         members.push_back(layer_find(doc, l->id));
                       }
                     }
                   }
                   std::erase_if(members, [](const Layer *l) { return l->switch_link != 0; });
                   if (members.size() < 2) {
                     report(ReportType::Warning, "Pick two or more switches that aren't linked yet");
                     return OpStatus::Cancelled;
                   }
                   animation_record(doc);
                   Layer *keep = nullptr;
                   for (Layer *m : members) {
                     keep = m->id == doc.active_layer ? m : keep;
                   }
                   int dropped = 0;
                   switch_link_create(doc, members, keep, &dropped);
                   switches_resolve(doc, doc.frame_current);
                   report(ReportType::Info, "Linked " + std::to_string(members.size()) + " switches by name" +
                                                (dropped > 0 ? " (" + std::to_string(dropped) + " keys of the others went)" : ""));
                   C.undo_name = "Link Switches";
                   return OpStatus::Finished;
                 });

  layer_operator("layer.switch_unlink", "Unlink Switch",
                 "Unlink a switch from its linked switches",
                 [](Context &C) { return C.document != nullptr; }, [](Context &C) {
                   Document &doc = *C.document;
                   const Layer *named = op_has_arg(C, "layer") ? layer_by_name_or_id(doc, op_arg(C, "layer")) : nullptr;
                   Layer *sw = switch_of(doc, named ? named->id : doc.active_layer);
                   while (sw && !sw->switch_link) {
                     Layer *p = layer_parent(doc, sw->id);
                     sw = p ? switch_of(doc, p->id) : nullptr;
                   }
                   animation_record(doc);
                   if (!sw || !switch_unlink(doc, *sw)) {
                     report(ReportType::Warning, "Not a linked switch, nor inside one");
                     return OpStatus::Cancelled;
                   }
                   C.undo_name = "Unlink " + sw->name;
                   return OpStatus::Finished;
                 });

  layer_operator("layer.switch_aliases_set", "Set Aliases",
                 "Other names a drawing answers to in a linked switch",
                 [](Context &C) { return C.document != nullptr; }, [](Context &C) {
                   Document &doc = *C.document;
                   Layer *l = op_has_arg(C, "layer") ? layer_by_name_or_id(doc, op_arg(C, "layer")) : document_active_layer(doc);
                   if (!l) {
                     return OpStatus::Cancelled;
                   }
                   l->switch_aliases.clear();
                   const std::string list = op_arg(C, "aliases");
                   size_t at = 0;
                   while (at <= list.size()) {
                     const size_t comma = std::min(list.find(',', at), list.size());
                     std::string part = list.substr(at, comma - at);
                     part.erase(0, part.find_first_not_of(' '));
                     part.erase(part.find_last_not_of(' ') + 1);
                     if (!part.empty() && part != l->name) {
                       l->switch_aliases.push_back(part);
                     }
                     at = comma + 1;
                   }
                   switches_resolve(doc, doc.frame_current);
                   C.undo_name = l->name + ": Aliases";
                   return OpStatus::Finished;
                 });

  layer_operator("layer.rename_here", "Rename Here Only",
                 "Rename a drawing without renaming its partners in linked switches",
                 [](Context &C) { return C.document != nullptr; }, [](Context &C) {
                   Document &doc = *C.document;
                   Layer *l = op_has_arg(C, "layer") ? layer_by_name_or_id(doc, op_arg(C, "layer")) : document_active_layer(doc);
                   const std::string name = op_arg(C, "name");
                   if (!l || name.empty()) {
                     return OpStatus::Cancelled;
                   }
                   animation_record(doc);
                   l->name = name;
                   switch_rename_here_next();
                   switch_links_update(doc);
                   C.undo_name = "Rename Layer";
                   return OpStatus::Finished;
                 });

  layer_operator("layer.switch_replace_keys", "Replace Keys With",
                 "Point every key showing one child at another instead",
                 [](Context &C) { return C.document != nullptr; }, [](Context &C) {
                   Document &doc = *C.document;
                   const Layer *named = op_has_arg(C, "layer") ? layer_by_name_or_id(doc, op_arg(C, "layer")) : nullptr;
                   Layer *sw = switch_of(doc, named ? named->id : doc.active_layer);
                   if (!sw) {
                     report(ReportType::Warning, "Not a switch layer, nor inside one");
                     return OpStatus::Cancelled;
                   }
                   float from = 0.0f, to = 0.0f;
                   const std::string from_text = op_arg(C, "from");
                   bool by_entry = false;
                   if (const SwitchLink *link = switch_link_of(doc, *sw); link && !switch_value_from_name(*sw, from_text, &from)) {
                     /* Linked: a name of its group it has no drawing for (keys showing "Special"). */
                     for (const SwitchLinkName &n : link->names) {
                       if (n.name == from_text) {
                         from = float(n.id);
                         by_entry = true;
                       }
                     }
                   }
                   const std::optional<uint64_t> only = id_from_text(from_text);
                   if (only) {
                     from = float(*only);
                   }
                   else if (!by_entry && !switch_value_from_name(*sw, from_text, &from)) {
                     char *stop = nullptr;
                     const unsigned long long id = std::strtoull(from_text.c_str(), &stop, 10);
                     if (from_text.empty() || *stop != '\0') {
                       report(ReportType::Warning, "\"" + sw->name + "\" has no layer named \"" + from_text + "\"");
                       return OpStatus::Cancelled;
                     }
                     from = float(id);
                   }
                   if (!switch_value_from_text(*sw, op_arg(C, "child"), &to)) {
                     report(ReportType::Warning, "\"" + sw->name + "\" has no layer named \"" + op_arg(C, "child") + "\"");
                     return OpStatus::Cancelled;
                   }
                   animation_record(doc);
                   const std::string from_label = by_entry ? from_text : switch_value_label(*sw, from);
                   const int count = switch_replace_keys(doc, *sw, from, to, by_entry);
                   if (count == 0) {
                     report(ReportType::Info, "No keys of \"" + sw->name + "\" show " + from_label);
                     return OpStatus::Cancelled;
                   }
                   report(ReportType::Info, std::to_string(count) + (count == 1 ? " key" : " keys") + " of \"" +
                                                sw->name + (count == 1 ? "\" now shows " : "\" now show ") +
                                                switch_value_label(*sw, to) +
                                                " instead of " + from_label);
                   C.undo_name = sw->name + ": Replace Keys";
                   return OpStatus::Finished;
                 });

  layer_operator("layer.move_to_group", "Move to Group",
                 "Move the active layer into a group",
                 active_layer_poll, [](Context &C) {
                   Document &doc = *C.document;
                   /* 0, or none given: out of every group. */
                   const std::string given = op_arg(C, "group");
                   const uint64_t group = uint64_t(std::max(0, op_arg_int(C, "group", 0)));
                   const Layer *target = group ? layer_find(doc, group) : nullptr;
                   if (group ? !target || !target->is_group() : op_has_arg(C, "group") && given != "0") {
                     report(ReportType::Error, "Not a group");
                     return OpStatus::Cancelled;
                   }
                   if (const Layer *active = document_active_layer(doc);
                       active && !action_names_clear_for_move(doc, *active, group))
                   {
                     return OpStatus::Cancelled;
                   }
                   if (const std::string why = target ? frames_group_refuses(doc, *target, *document_active_layer(doc)) : "";
                       !why.empty())
                   {
                     report_banner(ReportType::Warning, why);
                     return OpStatus::Cancelled;
                   }
                   const auto unseen = [&] { return reference_place_unseen(doc, *document_active_layer(doc)); };
                   const bool was_unseen = unseen();
                   const bool moved = on_mainline_while(doc, [&] {
                     return document_reparent_layer(doc, doc.active_layer, group, 0);
                   });
                   if (moved && !was_unseen && unseen()) {
                     report(ReportType::Info, "\"" + document_active_layer(doc)->name + "\" is in a live copy now, which shows it "
                                              "where its original is: its own place counts once the reference is broken");
                   }
                   return moved ? OpStatus::Finished : OpStatus::Cancelled;
                 });

  layer_operator("layer.delete", "Delete Layer",
                 "Delete the active and picked layers and everything in them",
                 active_layer_poll, [](Context &C) {
                   Document &doc = *C.document;
                   /* The active layer and the picked ones; a layer inside one that goes, goes with it. */
                   std::vector<uint64_t> ids{doc.active_layer};
                   for (const Layer *layer : document_layers_flat(doc)) {
                     if (layer->selected && layer->id != doc.active_layer) {
                       ids.push_back(layer->id);
                     }
                   }
                   const auto inside_another = [&](uint64_t id) {
                     for (const Layer *parent = layer_parent(doc, id); parent; parent = layer_parent(doc, parent->id)) {
                       if (std::find(ids.begin(), ids.end(), parent->id) != ids.end()) {
                         return true;
                       }
                     }
                     return false;
                   };
                   std::vector<uint64_t> doomed;
                   for (const uint64_t id : ids) {
                     if (!inside_another(id)) {
                       doomed.push_back(id);
                     }
                   }
                   /* The active one last, so the layer that takes its place is one that stays. */
                   std::stable_partition(doomed.begin(), doomed.end(), [&](uint64_t id) { return id != doc.active_layer; });
                   action_leave_if_going(doc, doomed);
                   /* What was clipped to one that goes is let go, rather than clipped to whatever comes next. */
                   int released = 0;
                   for (const uint64_t id : doomed) {
                     released += layer_clips_release(doc, id);
                   }
                   for (const uint64_t id : doomed) {
                     document_remove_layer(doc, id);
                   }
                   if (released > 0) {
                     report(ReportType::Info, released == 1 ? std::string("A layer clipped to it was released")
                                                            : std::to_string(released) + " layers clipped to it were released");
                   }
                   layers_deselect(doc);
                   return OpStatus::Finished;
                 });

  layer_operator("layer.duplicate", "Duplicate Layer",
                 "Duplicate the active and picked layers, each above its original",
                 active_layer_poll, [](Context &C) {
                   /* Copied on the mainline: a copy of the bone layer whose action is open (outside it) would
                    * keep that action's keys as its mainline's. */
                   return on_mainline_while(*C.document, [&C]() -> OpStatus {
                   Document &doc = *C.document;
                   /* The picked layers, leaving out any inside a picked group (they go with it). */
                   std::vector<uint64_t> picked;
                   for (const Layer *l : document_layers_flat(doc)) {
                     if (l->id != doc.active_layer && !l->selected) {
                       continue;
                     }
                     bool inside = false;
                     for (const uint64_t p : picked) {
                       inside |= p != l->id && layer_inside(doc, l->id, p);
                     }
                     if (!inside) {
                       picked.push_back(l->id);
                     }
                   }
                   /* A Joint Patch's shape goes with its two layers. */
                   for (const uint64_t shape : joint_shapes_along(doc, picked)) {
                     picked.push_back(shape);
                   }
                   /* Copied together, under a group held only meanwhile: links among them (references, masks, Draw
                    * Order, bone shapes, modifiers' layers) name the copies, across picked layers too. */
                   Layer bundle;
                   bundle.type = LayerType::Group;
                   std::erase_if(picked, [&](uint64_t id) { return !layer_find(doc, id); });
                   for (const uint64_t id : picked) {
                     bundle.children.push_back(*layer_find(doc, id));
                   }
                   std::map<uint64_t, uint64_t> remap;
                   Layer copied = layer_copy_with_new_ids(doc, bundle, &remap);
                   std::vector<uint64_t> copies;
                   uint64_t active_copy = 0;
                   for (size_t k = 0; k < picked.size(); k++) {
                     const uint64_t id = picked[k];
                     int index = 0;
                     std::vector<Layer> *container = layer_container(doc, id, &index);
                     if (!container) {
                       continue;
                     }
                     Layer copy = std::move(copied.children[k]);
                     copy.name = document_layer_unique_name(doc, (*container)[index].name);
                     copy.selected = false;
                     if (id == doc.active_layer) {
                       active_copy = copy.id;
                     }
                     copies.push_back(copy.id);
                     container->insert(container->begin() + index, std::move(copy));
                   }
                   /* So do their drivers. */
                   drivers_copy_for_layers(doc, remap);
                   joint_patches_copy(doc, remap);
                   for (const Layer *l : document_layers_flat(doc)) {
                     layer_find(doc, l->id)->selected = false;
                   }
                   for (const uint64_t id : copies) {
                     if (id != active_copy) {
                       layer_find(doc, id)->selected = true;
                     }
                   }
                   doc.active_layer = active_copy ? active_copy : (copies.empty() ? doc.active_layer : copies.front());
                   return OpStatus::Finished;
                   });
                 });

  {
    /* The Layers editor's right-click Symmetrize to Ear_R, or Left to Right and Right to Left for a layer with no side. */
    OperatorType ot;
    ot.idname = "layer.symmetrize";
    ot.name = "Symmetrize Layers";
    ot.description =
        "Make the mirrored other side of the active and picked layers, drawings and pictures turned over";
    ot.flag = OPTYPE_REGISTER | OPTYPE_UNDO;
    ot.poll = active_layer_poll;
    OpProperty direction;
    direction.name = "direction";
    direction.label = "Direction";
    direction.description = "Which side is copied onto the other";
    direction.items = {{"POSITIVE_TO_NEGATIVE", "+ to -"}, {"NEGATIVE_TO_POSITIVE", "- to +"}};
    direction.fallback = "POSITIVE_TO_NEGATIVE";
    /* A layer named for a side is the one copied: no side to pick. */
    direction.visible = [](const OpArgs &args) {
      const auto it = args.find("direction");
      return it == args.end() || it->second != "SIDE";
    };
    OpProperty animation;
    animation.name = "animation";
    animation.label = "Animation";
    animation.description = "What the other side keeps of the keys";
    animation.items = {{"MIRROR", "Mirror Source's"}, {"KEEP_PARTNER", "Keep Partner's"}, {"NONE", "None"}};
    animation.fallback = "MIRROR";
    ot.props = {direction, animation};
    ot.exec = [](Context &C) {
      Document &doc = *C.document;
      const std::string direction = op_arg(C, "direction", "SIDE");
      if (direction != "SIDE" && direction != "POSITIVE_TO_NEGATIVE" && direction != "NEGATIVE_TO_POSITIVE") {
        report(ReportType::Error, "direction is SIDE, POSITIVE_TO_NEGATIVE or NEGATIVE_TO_POSITIVE");
        return OpStatus::Cancelled;
      }
      const std::string kind = op_arg(C, "animation", "MIRROR");
      if (kind != "MIRROR" && kind != "KEEP_PARTNER" && kind != "NONE") {
        report(ReportType::Error, "animation is MIRROR, KEEP_PARTNER or NONE");
        return OpStatus::Cancelled;
      }
      const SymmetrizeAnimation animation = kind == "MIRROR"         ? SymmetrizeAnimation::Mirror :
                                            kind == "KEEP_PARTNER" ? SymmetrizeAnimation::KeepPartner :
                                                                     SymmetrizeAnimation::None;
      if (doc.frame_current != 0) {
        report_banner(ReportType::Warning, setup_only_text(doc, "symmetrize layers"));
        return OpStatus::Cancelled;
      }
      /* Not told which way: from the sided layer it is run on, so the sides as seen don't matter (drawings with no side
       * picked along with it go from the side it is on); with no side either, the right makes the left. */
      const Layer *const source = direction == "SIDE" ? layer_symmetrize_source(doc) : nullptr;
      const uint64_t source_id = source ? source->id : 0;
      const int source_name_side = source ? bone_name_side(source->name) : 0;
      const std::string source_other = source ? bone_mirror_name(source->name) : std::string();
      const int from = direction == "NEGATIVE_TO_POSITIVE" || (source && symmetrize_side(doc, *source) < 0) ? -1 : 1;
      op_arg_used(C, "direction", source ? "SIDE" : from > 0 ? "POSITIVE_TO_NEGATIVE" : "NEGATIVE_TO_POSITIVE");
      /* Edits not yet recorded are the setup's (it works out the frame again at the end). */
      animation_record(doc);
      /* On the mainline while it works: every action's keys then wait in their channels, all moved across alike. */
      const EditedAction edited = edited_action_save(doc);
      if (!edited.name.empty()) {
        document_set_action(doc, edited.owner, "");
      }
      /* The picked layers, leaving out any inside a picked group (they go with it). */
      std::vector<uint64_t> picked;
      for (const Layer *l : document_layers_flat(doc)) {
        if (l->id != doc.active_layer && !l->selected) {
          continue;
        }
        bool inside = false;
        for (const uint64_t p : picked) {
          inside |= p != l->id && layer_inside(doc, l->id, p);
        }
        if (!inside) {
          picked.push_back(l->id);
        }
      }
      /* Sided layers (a group named for a side goes as a whole, a bone group too), and the drawings in the middle. */
      std::vector<uint64_t> sided, centre;
      uint64_t shape = 0;
      const auto gather = [&](auto &&self, const Layer &l) -> void {
        /* The shape of a side's Joint Patch goes with it. */
        if (l.patch_shape && std::any_of(doc.joint_patches.begin(), doc.joint_patches.end(), [&](const JointPatch &p) {
              return p.shape == l.id &&
                     (layer_of_a_side(doc, *layer_find(doc, p.a)) || layer_of_a_side(doc, *layer_find(doc, p.b)));
            }))
        {
          shape = l.id == doc.active_layer ? l.id : shape;
        }
        else if (bone_mirror_name(l.name) != l.name) {
          sided.push_back(l.id);
        }
        else if (l.is_group()) {
          for (const Layer &child : l.children) {
            self(self, child);
          }
        }
        else if (l.has_drawing() && !l.is_reference() && !l.drawing.points.empty()) {
          centre.push_back(l.id);
        }
      };
      for (const uint64_t id : picked) {
        gather(gather, *layer_find(doc, id));
      }
      if (source_id) {
        /* Both of a pair picked: only the one named for the same side as the layer it is run on gives. */
        std::vector<uint64_t> givers;
        for (const uint64_t id : sided) {
          const Layer *partner = symmetrize_partner(doc, id);
          const bool both = partner && std::find(sided.begin(), sided.end(), partner->id) != sided.end();
          if (!both || bone_name_side(layer_find(doc, id)->name) == source_name_side) {
            givers.push_back(id);
          }
        }
        sided = givers;
      }
      /* (The shape of a Joint Patch on one of those is mirrored with it.) */
      std::erase_if(centre, [&](uint64_t id) {
        return std::any_of(doc.joint_patches.begin(), doc.joint_patches.end(), [&](const JointPatch &p) {
          return p.shape == id && std::any_of(sided.begin(), sided.end(), [&](uint64_t s) {
            return layer_inside(doc, p.a, s) || layer_inside(doc, p.b, s);
          });
        });
      });
      SymmetrizeLog log;
      std::set<uint64_t> done;
      const std::map<uint64_t, uint64_t> clip_bases = layer_clip_bases(doc);
      for (const uint64_t id : sided) {
        if (layer_find(doc, id)) {
          symmetrize_pair(doc, id, source_id ? 0 : from, animation, done, log);
        }
      }
      symmetrize_clips_place(doc, log.made_from, clip_bases);
      symmetrize_patches(doc, animation, sided.empty() ? shape : 0, done, log);
      symmetrize_flip_links(doc, log);
      for (const uint64_t id : centre) {
        Layer *layer = layer_find(doc, id);
        if (!layer) {
          continue;
        }
        if (layer->locked) {
          log.locked.push_back(id);
          continue;
        }
        const std::map<uint64_t, uint64_t> bone_flip = symmetrize_bone_flip(doc, id);
        SymmetrizeResult r;
        frame_drawings_each_shown(*layer, [&] {
          std::vector<bool> was;
          for (MeshPoint &p : layer->drawing.points) {
            was.push_back(p.selected);
            p.selected = true;
          }
          const SymmetrizeResult one = drawing_symmetrize(layer->drawing, from > 0, 0.01f, true, &bone_flip);
          for (size_t i = 0; i < was.size(); i++) {
            layer->drawing.points[i].selected = was[i];
          }
          r = r.done && !one.done ? r : one;
        });
        if (r.done) {
          log.centred.push_back(layer->name);
        }
        else {
          log.skipped.push_back(layer->name + " (" + std::to_string(r.right) + " points on the right, " +
                                std::to_string(r.left) + " on the left)");
        }
      }
      std::string message;
      const auto add = [&](const char *what, const std::vector<std::string> &names) {
        for (size_t i = 0; i < names.size(); i++) {
          message += (i == 0 ? std::string(message.empty() ? "" : "; ") + what + " " : std::string(", ")) + names[i];
        }
      };
      add("made", log.made);
      add("remade", log.replaced);
      add("symmetrized", log.centred);
      add("skipped", log.skipped);
      if (log.patches > 0) {
        add("mirrored", {std::to_string(log.patches) + (log.patches == 1 ? " Joint Patch" : " Joint Patches")});
      }
      add("left out", log.notes);
      for (const std::string &said : log.beside) {
        message += "; " + said;
      }
      for (const std::string &said : log.otherwise) {
        message += "; " + said;
      }
      if (!edited.name.empty()) {
        edited_action_restore(doc, edited);
      }
      animation_evaluate(doc, doc.frame_current);
      const bool changed = !log.made.empty() || !log.replaced.empty() || !log.centred.empty() || log.patches > 0;
      if (message.empty() && log.locked.size() == 1) {
        layer_locked_refused(*layer_find(doc, log.locked.front()));
        return OpStatus::Cancelled;
      }
      if (!log.locked.empty()) {
        message += (message.empty() ? "" : "; ") + layers_locked_left_text(log.locked.size());
      }
      if (message.empty()) {
        message = "nothing to do: name layers with _L or _R (or .L, L_, Left...) to make their other side";
      }
      report(changed && log.otherwise.empty() && log.locked.empty() ? ReportType::Info : ReportType::Warning, "Symmetrize: " + message);
      C.undo_name = source_id ? "Symmetrize to " + source_other :
                                std::string("Symmetrize ") + (from > 0 ? "Right to Left" : "Left to Right");
      return changed ? OpStatus::Finished : OpStatus::Cancelled;
    };
    operators().add(std::move(ot));
  }

  layer_operator("layer.make_reference", "Duplicate as Reference",
                 "Add a live copy of the active layer with its own settings",
                 active_layer_poll, [](Context &C) {
                   Document &doc = *C.document;
                   int index = 0;
                   std::vector<Layer> *container = layer_container(doc, doc.active_layer, &index);
                   /* Only drawings are built from their original, a text's letters in a group too: a copy of anything else would
                    * show nothing. */
                   const auto shows = [](const Layer &l) {
                     return !l.is_gradient() && l.type != LayerType::Raster && l.type != LayerType::Media;
                   };
                   if (!shows((*container)[index]) || (*container)[index].is_text()) {
                     report(ReportType::Warning,
                            "Only drawings and groups can have a live copy: use Duplicate for this layer");
                     return OpStatus::Cancelled;
                   }
                   int empty = 0;
                   const auto count = [&](auto &&self, const Layer &l) -> void {
                     for (const Layer &child : l.children) {
                       empty += !shows(child);
                       self(self, child);
                     }
                   };
                   count(count, (*container)[index]);
                   Layer ref = layer_make_reference(doc, (*container)[index]);
                   reference_group_as_made(doc, (*container)[index], ref);
                   const uint64_t id = ref.id;
                   container->insert(container->begin() + index, std::move(ref));
                   doc.active_layer = id;
                   references_build(doc);
                   if (empty > 0) {
                     report(ReportType::Warning,
                            std::to_string(empty) + (empty == 1 ? " layer in it shows" : " layers in it show") +
                                " nothing in the live copy: only drawings and text do (not raster, media or gradient "
                                "layers)");
                   }
                   return OpStatus::Finished;
                 });

  layer_operator(
      "layer.break_reference", "Break Reference", "Turn the active reference layer into an ordinary layer",
      [](Context &C) {
        const Layer *layer = C.document ? document_active_layer(*C.document) : nullptr;
        return layer && layer->is_reference();
      },
      [](Context &C) {
        references_capture(*C.document);
        /* A referenced group's references inside it break too. */
        reference_break_tree(*C.document, *document_active_layer(*C.document));
        return OpStatus::Finished;
      });

  /* --- A reference's own changes ---------------------------------------------------------- */
  const auto active_reference = [](Context &C) -> Layer * {
    Layer *layer = C.document ? document_active_layer(*C.document) : nullptr;
    return layer && layer->is_reference() ? layer : nullptr;
  };
  const auto reference_poll = [active_reference](Context &C) { return active_reference(C) != nullptr; };
  /* What changes a live copy's own points and looks: not a locked one's. */
  const auto unlocked = [active_reference](std::function<OpStatus(Context &)> exec) {
    return [active_reference, exec = std::move(exec)](Context &C) {
      return layer_locked_refused(*active_reference(C)) ? OpStatus::Cancelled : exec(C);
    };
  };
  layer_operator(
      "layer.reference_set", "Reference Settings",
      "Set the active reference's Edit Points, Follow and Match options",
      reference_poll, [active_reference](Context &C) {
        /* Each setting left out or already so, nothing changes: no undo step (capturing alone touches state that
         * isn't saved). */
        {
          const ReferenceSettings &rs = active_reference(C)->reference;
          const auto differs = [&C](const char *name, bool now) {
            return !op_arg(C, name).empty() && op_arg_bool(C, name) != now;
          };
          if (!differs("edit_points", rs.edit_points) && !differs("follow_animation", rs.follow_animation) &&
              !differs("match_original", rs.match_original))
          {
            return OpStatus::Cancelled;
          }
        }
        references_capture(*C.document);
        Layer &ref = *active_reference(C);
        if (const std::string v = op_arg(C, "edit_points"); !v.empty()) {
          ref.reference.edit_points = op_arg_bool(C, "edit_points");
        }
        if (const std::string v = op_arg(C, "follow_animation"); !v.empty()) {
          ref.reference.follow_animation = op_arg_bool(C, "follow_animation");
        }
        if (const std::string v = op_arg(C, "match_original"); !v.empty()) {
          reference_set_match(*C.document, ref, op_arg_bool(C, "match_original"));
        }
        references_build(*C.document);
        return OpStatus::Finished;
      });
  /* kind: ALL, POINTS, LOOKS, SWAPS, WEIGHTS, or one: POINT or LOOK (id: the point's or shape's id)
   * or SWAP (id: its index). */
  const auto kind_of = [](Context &C, ReferenceKind *r_kind, uint64_t *r_which) {
    if (!reference_kind_from_identifier(op_arg(C, "kind", "ALL"), r_kind)) {
      report(ReportType::Error, "Unknown kind '" + op_arg(C, "kind") + "'");
      return false;
    }
    *r_which = std::strtoull(op_arg(C, "id", "0").c_str(), nullptr, 10);
    return true;
  };
  layer_operator("layer.reference_revert", "Reset to Original",
                 "Drop the active reference's changes, following its original again", reference_poll,
                 unlocked([active_reference, kind_of](Context &C) {
                   references_capture(*C.document);
                   ReferenceKind kind;
                   uint64_t which;
                   if (!kind_of(C, &kind, &which)) {
                     return OpStatus::Cancelled;
                   }
                   const int n = reference_revert(*C.document, *active_reference(C), kind, which,
                                                  op_arg(C, "setting", op_arg(C, "path")));
                   references_build(*C.document);
                   return n > 0 ? OpStatus::Finished : OpStatus::Cancelled;
                 }));
  layer_operator("layer.reference_apply", "Push to Original",
                 "Apply the active reference's changes to its original and every reference. The original's own keys in actions "
                 "for what is pushed go, where the copy had none",
                 reference_poll, unlocked([active_reference, kind_of](Context &C) {
        references_capture(*C.document);
                   ReferenceKind kind;
                   uint64_t which;
                   if (!kind_of(C, &kind, &which)) {
                     return OpStatus::Cancelled;
                   }
                   if (const Layer *original = layer_find(*C.document, active_reference(C)->reference_source);
                       original && layer_locked_refused(*original))
                   {
                     return OpStatus::Cancelled;
                   }
                   const int n = reference_apply(*C.document, *active_reference(C), kind, which,
                                                 op_arg(C, "setting", op_arg(C, "path")));
                   references_build(*C.document);
                   return n > 0 ? OpStatus::Finished : OpStatus::Cancelled;
                 }));
  layer_operator(
      "layer.reference_sync", "Reset Channel to Original",
      "Make a layer channel follow the original again",
      [](Context &C) { return C.document != nullptr; },
      [](Context &C) {
        references_capture(*C.document);
        const std::string id = op_arg(C, "layer");
        Layer *ref = id.empty() ? document_active_layer(*C.document)
                                : layer_find(*C.document, std::strtoull(id.c_str(), nullptr, 10));
        if (!ref || !ref->is_reference() || ref->reference.own_channels.empty()) {
          return OpStatus::Cancelled;
        }
        const std::string path = op_arg(C, "path");
        if (!path.empty() && !ref->reference.own_channels.count(path)) {
          return OpStatus::Cancelled;
        }
        for (const std::string &name : std::set<std::string>(ref->reference.own_channels)) {
          if (path.empty() || name == path) {
            reference_sync_channel(*ref, name);
          }
        }
        references_build(*C.document);
        return OpStatus::Finished;
      });
  layer_operator("layer.reference_remove_unused", "Remove Unused Overrides",
                 "Drop changes to points and shapes the original no longer has",
                 reference_poll, unlocked([active_reference](Context &C) {
        references_capture(*C.document);
                   const int n = reference_remove_unused(*C.document, *active_reference(C));
                   report(ReportType::Info, std::to_string(n) + (n == 1 ? " unused override removed" : " unused overrides removed"));
                   return n > 0 ? OpStatus::Finished : OpStatus::Cancelled;
                 }));
  layer_operator("layer.reference_hide_shape", "Hide Shape on Reference",
                 "Hide one of the original's shapes on the active reference",
                 reference_poll, unlocked([active_reference](Context &C) {
        references_capture(*C.document);
                   const uint64_t shape = std::strtoull(op_arg(C, "shape", "0").c_str(), nullptr, 10);
                   reference_hide_shape(*active_reference(C), shape, op_arg(C, "hide", "1") != "0");
                   references_build(*C.document);
                   return OpStatus::Finished;
                 }));
  layer_operator("layer.reference_swap_color", "Swap Colour on Reference",
                 "Swap one colour of the original for another on the active reference",
                 reference_poll, unlocked([active_reference](Context &C) {
        references_capture(*C.document);
                   const auto color = [&](const char *name, Color *r_color) {
                     float c[4] = {0, 0, 0, 1};
                     const std::string text = op_arg(C, name);
                     const char *at = text.c_str();
                     int n = 0;
                     for (; n < 4 && *at; n++) {
                       char *end = nullptr;
                       c[n] = std::strtof(at, &end);
                       if (end == at) {
                         break;
                       }
                       at = *end == ',' ? end + 1 : end;
                     }
                     *r_color = {c[0], c[1], c[2], c[3]};
                     return n >= 3;
                   };
                   Color from, to;
                   if (!color("from", &from) || !color("to", &to)) {
                     report(ReportType::Error, "Colours are given as \"r,g,b\" or \"r,g,b,a\" (0 to 1)");
                     return OpStatus::Cancelled;
                   }
                   reference_swap_color(*active_reference(C), from, to, op_arg(C, "fill", "1") != "0",
                                        op_arg(C, "line", "1") != "0");
                   references_build(*C.document);
                   return OpStatus::Finished;
                 }));

  /* Ctrl L > Copy Masks: the active layer's mask cards (and Clip to Below) replace the other picked
   * layers', as Copy Constraints replaces bones'. A copied step naming the layer it lands on leaves that
   * layer out (nothing masks itself); a step left naming none goes. */
  layer_operator(
      "layer.masks_copy", "Copy Masks",
      "Copy the active layer's masks to the other picked layers (Ctrl L)",
      [](Context &C) {
        if (!C.document || !document_active_layer(*C.document)) {
          return false;
        }
        for (const Layer *l : document_layers_flat(*C.document)) {
          if (l->selected && l->id != C.document->active_layer) {
            return true;
          }
        }
        return false;
      },
      [](Context &C) {
        Document &doc = *C.document;
        const Layer source = *document_active_layer(doc);
        std::vector<uint64_t> targets;
        for (const Layer *l : document_layers_flat(doc)) {
          if (l->selected && l->id != source.id) {
            targets.push_back(l->id);
          }
        }
        for (const uint64_t id : targets) {
          Layer *target = layer_find(doc, id);
          std::vector<LayerMask> masks = source.masks;
          for (LayerMask &card : masks) {
            for (MaskStep &step : card.steps) {
              std::erase(step.layers, id);
              for (MaskStep &child : step.children) {
                std::erase(child.layers, id);
              }
              std::erase_if(step.children, mask_step_empty);
            }
            std::erase_if(card.steps, mask_step_empty);
          }
          /* A raster layer takes no Shape Masks, nor does a Shape Mask mask with one. */
          std::erase_if(masks, [&](const LayerMask &card) { return !layer_mask_fits(doc, *target, card); });
          target->masks = std::move(masks);
          target->clip_to_below = source.clip_to_below;
          target->clip_exclude_strokes = source.clip_exclude_strokes;
          target->clip_show = source.clip_show;
        }
        report(ReportType::Info, "Copied " + std::to_string(source.masks.size()) +
                                     (source.masks.size() == 1 ? " mask to " : " masks to ") +
                                     std::to_string(targets.size()) + (targets.size() == 1 ? " layer" : " layers"));
        return OpStatus::Finished;
      });

  /* A step up or down the stack. Into a clipped stack, it clips with it; out of the one it was in, it is let go, so
   * stepping a layer past one leaves it as it was. */
  static const auto layer_step = [](Document &doc, int direction) {
    const std::map<uint64_t, uint64_t> before = layer_clip_bases(doc);
    if (!document_move_layer(doc, doc.active_layer, direction)) {
      return OpStatus::Cancelled;
    }
    layers_clip_join(doc, {doc.active_layer}, before);
    if (Layer *layer = document_active_layer(doc); layer && layer->clip_to_below) {
      const auto was = before.find(layer->id);
      const Layer *base = layer_clip_base(doc, *layer);
      if (was != before.end() && was->second != 0 && was->second != (base ? base->id : 0)) {
        layer->clip_to_below = false;
        layers_clip_join(doc, {doc.active_layer}, before);
      }
    }
    return OpStatus::Finished;
  };
  layer_operator("layer.move_up", "Raise Layer", "Move the active layer up the stack", active_layer_poll,
                 [](Context &C) { return layer_step(*C.document, -1); });

  layer_operator("layer.move_down", "Lower Layer", "Move the active layer down the stack", active_layer_poll,
                 [](Context &C) { return layer_step(*C.document, 1); });

  for (const auto &[idname, name, type, tip] :
       {std::tuple{"layer.group", "Group With Selection", LayerType::Group,
                   "Put the active and selected layers into a new group where the active one was"},
        std::tuple{"layer.wrap_in_switch", "Wrap in Switch", LayerType::Switch,
                   "Put the active and selected layers into a new switch"},
        std::tuple{"layer.wrap_in_bone_group", "Wrap in Bone Group", LayerType::Bone,
                   "Put the active and selected layers into a new bone group"}})
  {
    const LayerType kind = type;
    layer_operator(idname, name, tip, active_layer_poll, [kind](Context &C) {
      Document &doc = *C.document;
      /* The layers to move, top first; a layer inside another picked group goes with it. */
      std::vector<uint64_t> ids;
      for (const Layer *layer : document_layers_flat(doc)) {
        if (layer->id != doc.active_layer && !layer->selected) {
          continue;
        }
        bool inside_picked = false;
        for (const Layer *p = layer_parent(doc, layer->id); p; p = layer_parent(doc, p->id)) {
          inside_picked = inside_picked || p->id == doc.active_layer || p->selected;
        }
        if (!inside_picked) {
          ids.push_back(layer->id);
        }
      }
      if (const std::string why = frames_group_lost(doc, ids); !why.empty()) {
        report(ReportType::Warning, why);
        return OpStatus::Cancelled;
      }
      const ClipTaken clip = clip_taken_from(doc, ids);
      const uint64_t group_id = document_add_layer(doc, kind, "").id;
      clip_give(doc, group_id, ids, clip);
      /* (With an action open, each layer's channels hold its keys: put away first, or one going in or out of its bone
       * group would swap them with its mainline's.) */
      /* A linked switch's drawings: the group answers to their names. */
      const Layer *sw = layer_parent(doc, group_id);
      std::vector<std::string> names;
      for (const uint64_t id : ids) {
        if (sw && sw->is_switch() && sw->switch_link && layer_parent(doc, id) == sw) {
          names.push_back(layer_find(doc, id)->name);
          const std::vector<std::string> &others = layer_find(doc, id)->switch_aliases;
          names.insert(names.end(), others.begin(), others.end());
        }
      }
      on_mainline_while(doc, [&] {
        for (const uint64_t id : ids) {
          document_reparent_layer(doc, id, group_id, int(layer_find(doc, group_id)->children.size()));
        }
        return true;
      });
      layer_find(doc, group_id)->switch_aliases = names;
      layers_deselect(doc);
      doc.active_layer = group_id;
      return OpStatus::Finished;
    });
  }

  /* Ungroup: a group's layers put where it was, in its place in the order, and the group gone. Only a group that
   * changes nothing about what is inside it: its layers would otherwise move, fade or lose their masks. A bone group's
   * bones go with it, as Convert to Group's do. */
  const auto ungroup_targets = [](Document &doc) {
    std::vector<const Layer *> groups;
    for (const Layer *layer : document_layers_flat(doc)) {
      if (!layer->is_group() || (layer->id != doc.active_layer && !layer->selected)) {
        continue;
      }
      bool inside_picked = false;
      for (const Layer *p = layer_parent(doc, layer->id); p; p = layer_parent(doc, p->id)) {
        inside_picked = inside_picked || p->id == doc.active_layer || p->selected;
      }
      if (!inside_picked) {
        groups.push_back(layer);
      }
    }
    return groups;
  };
  layer_operator("layer.ungroup", "Ungroup",
                 "Ungroup, keeping the layers in place; not for groups that change them. A switch that showed the group shows its "
                 "top layer",
                 [ungroup_targets](Context &C) { return C.document && !ungroup_targets(*C.document).empty(); },
                 [ungroup_targets](Context &C) {
                   Document &doc = *C.document;
                   const std::vector<const Layer *> groups = ungroup_targets(doc);
                   for (const Layer *g : groups) {
                     if (g->is_reference()) {
                       report(ReportType::Warning, "\"" + g->name + "\" is a live copy, which shows what its original holds: "
                                                       "Break Reference first, then ungroup it");
                       return OpStatus::Cancelled;
                     }
                     const std::vector<std::string> carries = group_carries(*g);
                     if (!carries.empty()) {
                       report(ReportType::Warning, "\"" + g->name + "\" " + words_joined(carries) +
                                                       " what is inside it: its layers would lose that. Clear it "
                                                       "first, or move them out one by one");
                       return OpStatus::Cancelled;
                     }
                   }
                   /* Layers clipped to a group would be clipped to its lowest layer alone. */
                   for (const auto &[clipped, base] : layer_clip_bases(doc)) {
                     for (const Layer *g : groups) {
                       if (g->id == base && g->children.size() != 1) {
                         report(ReportType::Warning, "\"" + layer_find(doc, clipped)->name + "\" is clipped to \"" + g->name +
                                                         "\": ungrouped, it would be clipped to one of its layers only. "
                                                         "Turn its Clip to Below off first");
                         return OpStatus::Cancelled;
                       }
                     }
                   }
                   /* Layers masked by a group would be masked by nothing, and gone. */
                   for (const Layer *masked : document_layers_flat(doc)) {
                     for (const LayerMask &mask : masked->masks) {
                       for (const Layer *by : groups) {
                         if (std::any_of(mask.steps.begin(), mask.steps.end(),
                                         [&](const MaskStep &s) { return mask_step_names(s, by->id); })) {
                           report(ReportType::Warning, "\"" + masked->name + "\" is masked by \"" + by->name +
                                                           "\": ungrouped, its mask would lose that. Take \"" + by->name +
                                                           "\" off its mask first");
                           return OpStatus::Cancelled;
                         }
                       }
                     }
                   }
                   const std::string undo_name = groups.size() == 1 ? "Ungroup " + groups.front()->name : "Ungroup";
                   std::vector<uint64_t> group_ids;
                   for (const Layer *g : groups) {
                     group_ids.push_back(g->id);
                   }
                   std::vector<uint64_t> freed;
                   /* Said of each switch that showed one with several drawings. */
                   std::vector<std::string> topped;
                   action_leave_if_going(doc, group_ids);
                   for (const uint64_t id : group_ids) {
                     const Layer *g = layer_find(doc, id);
                     const Layer *parent = layer_parent(doc, id);
                     const uint64_t parent_id = parent ? parent->id : 0;
                     std::vector<uint64_t> kids;
                     for (const Layer &c : g->children) {
                       kids.push_back(c.id);
                     }
                     for (size_t i = 0; i < kids.size(); ++i) {
                       int at = 0;
                       if (!layer_container(doc, id, &at)) {
                         return OpStatus::Cancelled;
                       }
                       /* Each before the group, so they keep their order where it was. */
                       document_reparent_layer(doc, kids[i], parent_id, at);
                     }
                     freed.insert(freed.end(), kids.begin(), kids.end());
                     /* A switch shows one drawing: its picks of the group are the top one's of those that showed. */
                     if (Layer *sw = layer_find(doc, parent_id); sw && sw->is_switch()) {
                       std::erase_if(kids, [&](uint64_t kid) {
                         const Layer *l = layer_find(doc, kid);
                         return !l->visible && !l->visible_keys.animated();
                       });
                       if (!kids.empty() && switch_ungrouped(doc, *sw, id, kids.front()) && kids.size() > 1) {
                         topped.push_back("\"" + sw->name + "\" shows \"" + layer_find(doc, kids.front())->name + "\", the top one, where it showed \"" +
                                          layer_find(doc, id)->name + "\"");
                       }
                     }
                     document_remove_layer(doc, id);
                   }
                   layers_deselect(doc);
                   for (const uint64_t id : freed) {
                     if (Layer *l = layer_find(doc, id)) {
                       l->selected = true;
                     }
                   }
                   if (!freed.empty()) {
                     doc.active_layer = freed.front();
                   }
                   document_sync_armature_modifiers(doc);
                   if (!topped.empty()) {
                     report(ReportType::Info, topped.front() + (topped.size() == 1 ? "" : ", and " + std::to_string(topped.size() - 1) +
                                                                                            (topped.size() == 2 ? " other switch" : " other switches") + " likewise"));
                   }
                   C.undo_name = undo_name;
                   return OpStatus::Finished;
                 });

  /* The active and picked groups become switches where they are, their children its drawings, the top one the
   * default (as a switch reset to its own picks starts). Name, place, masks and everything else stay. */
  const auto groups_to_convert = [](Document &doc) {
    std::vector<Layer *> groups;
    const auto gather = [&](auto &self, std::vector<Layer> &layers) -> void {
      for (Layer &layer : layers) {
        if (layer.type == LayerType::Group && (layer.id == doc.active_layer || layer.selected)) {
          groups.push_back(&layer);
        }
        self(self, layer.children);
      }
    };
    gather(gather, doc.layers);
    return groups;
  };
  /* The frame-by-frame layers and groups picked. */
  const auto frames_to_convert = [](Document &doc) {
    std::vector<uint64_t> ids;
    for (const Layer *layer : document_layers_flat(doc)) {
      if (layer_is_frames(*layer) && (layer->selected || layer->id == doc.active_layer)) {
        ids.push_back(layer->id);
      }
    }
    return ids;
  };
  layer_operator("layer.convert_to_switch", "Convert to Switch",
                 "Turn the active and picked groups into switches, and Frame by Frame layers into switches of their drawings",
                 [groups_to_convert, frames_to_convert](Context &C) {
                   return C.document && (!groups_to_convert(*C.document).empty() || !frames_to_convert(*C.document).empty());
                 },
                 [groups_to_convert, frames_to_convert](Context &C) {
                   Document &doc = *C.document;
                   animation_record(doc);
                   bool any = false;
                   /* (Not a Frame by Frame group: only a switch of its drawings shows the same, or it is refused.) */
                   std::vector<uint64_t> plain;
                   for (const Layer *group : groups_to_convert(doc)) {
                     if (!layer_is_frames(*group)) {
                       plain.push_back(group->id);
                     }
                   }
                   std::vector<uint64_t> locked;
                   for (const uint64_t id : frames_to_convert(doc)) {
                     /* (Gone already with a group converted before it.) */
                     const Layer *layer = layer_find(doc, id);
                     if (const Layer *it = layer ? layer_locked_in(*layer) : nullptr) {
                       locked.push_back(it->id);
                       continue;
                     }
                     if (const std::string why = frames_to_switch(doc, id); !why.empty()) {
                       report_banner(ReportType::Warning, why);
                       continue;
                     }
                     any = true;
                   }
                   for (const uint64_t id : plain) {
                     Layer *layer = layer_find(doc, id);
                     any = true;
                     layer->type = LayerType::Switch;
                     layer->switch_keys.keys.clear();
                     layer->switch_keys.actions.clear();
                     layer->switch_value = layer->children.empty() ? 0.0f : float(layer->children.front().id);
                     layer->switch_keys.last = layer->switch_value;
                     layer->switch_keys.has_last = true;
                     layer_touch(*layer);
                   }
                   if (!any && locked.size() == 1) {
                     layer_locked_refused(*layer_find(doc, locked.front()));
                   }
                   else if (!locked.empty()) {
                     report(ReportType::Warning, layers_locked_left_text(locked.size()));
                   }
                   if (!any) {
                     return OpStatus::Cancelled;
                   }
                   switches_resolve(doc, doc.frame_current);
                   return OpStatus::Finished;
                 });

}

}  // namespace oanim
