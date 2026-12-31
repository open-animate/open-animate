/* Rigging and modifier operators: bones, binding, symmetrize, and the modifier stack.
 *
 * Changing the rig (adding or deleting bones, binding) only happens on the setup
 * frame, 0; posing (moving and turning bones) works on any frame and keys like other edits. */

#include <algorithm>
#include <cmath>
#include <cstdlib>
#include <functional>
#include <limits>
#include <map>
#include <numbers>
#include <set>
#include <tuple>

#include "anim/bone_curve.hh"
#include "anim/switch.hh"
#include "anim/bone_family.hh"
#include "anim/draw_order.hh"
#include "anim/vector_deform.hh"
#include "anim/action_mirror.hh"
#include "anim/animation.hh"
#include "anim/frame_by_frame.hh"
#include "anim/edit_pose.hh"
#include "anim/symmetrize_keys.hh"
#include "anim/controller.hh"
#include "anim/deform.hh"
#include "anim/follow_point.hh"
#include "anim/bevel.hh"
#include "anim/subdivide.hh"
#include "anim/drivers.hh"
#include "anim/dynamics.hh"
#include "anim/keep_poses.hh"
#include "anim/motion_path.hh"
#include "anim/layer_pick.hh"
#include "anim/merge.hh"
#include "core/id_text.hh"
#include "core/log.hh"
#include "data/bones.hh"
#include "data/document.hh"
#include "data/layer_mirror.hh"
#include "io/oanim_file.hh"
#include "ops/edit_ops.hh"
#include "ops/operator.hh"
#include "ops/pose_library.hh"
#include "wm/context.hh"

#include <nlohmann/json.hpp>

namespace oanim {

/* Lets go of the bones hidden now: the bone layer's, and those of the sub bone groups inside it through every panel on
 * the way (bone_panels), so a collection hidden on the panel worked in leaves no hidden inner bone picked. */
static void family_deselect_hidden(Document &doc, Layer &armature)
{
  for (Layer *layer : armature_and_inside(doc, armature.id)) {
    const std::vector<const Layer *> panels = bone_panels(doc, *layer);
    for (Bone &b : layer->bones) {
      if (!bone_shown(panels, b)) {
        b.selected = b.select_head = b.select_tail = false;
      }
    }
  }
}

/* Whether `skins` move points unlike each other. */
static bool skins_uneven(const std::vector<Transform2D> &skins)
{
  return !skins.empty() && std::any_of(skins.begin(), skins.end(), [&a = skins.front()](const Transform2D &b) {
    return std::fabs(a.a - b.a) > 1e-5f || std::fabs(a.b - b.b) > 1e-5f || std::fabs(a.c - b.c) > 1e-5f ||
           std::fabs(a.d - b.d) > 1e-5f || std::fabs(a.tx - b.tx) > 1e-5f || std::fabs(a.ty - b.ty) > 1e-5f;
  });
}

/* How bones moving a layer's points move them now, the same for each: a Parent Bone with Deform: Curve (each is weighted all to
 * it), or weights where every bone they name moves alike. Identity where they don't, or move them unlike each other. */
static Transform2D points_bone_move(const Document &doc, const Layer &layer)
{
  if (!layer.points_follow_bone() && !layer_weighted(layer)) {
    return Transform2D();
  }
  const std::vector<Transform2D> skins = layer_point_skins(doc, layer);
  if (skins.empty() || ((!layer.points_follow_bone() || layer_bends_along_curve(doc, layer)) && skins_uneven(skins))) {
    return Transform2D();
  }
  return skins.front();
}

Layer *active_armature(Context &C)
{
  if (!C.document) {
    return nullptr;
  }
  Document &doc = *C.document;
  Layer *active = document_active_layer(doc);
  if (!active) {
    return nullptr;
  }
  if (active->is_bone_layer()) {
    return armature_worked_on(doc, active->id);
  }
  const Layer *armature = layer_armature(doc, active->id);
  return armature ? layer_find(doc, armature->id) : nullptr;
}

/* Bones just made are all that the move after them takes: what else is picked, in the bone groups around `armature` and
 * inside it and in the drawings edited with their bones, is let go of. */
static void picks_leave_for_new_bones(Document &doc, const Layer &armature)
{
  for (Layer *l : armature_family(doc, armature.id)) {
    armature_deselect_all(*l);
  }
  for (Layer *l : drawings_points_picked(doc)) {
    for (MeshPoint &p : l->drawing.points) {
      p.selected = false;
    }
    drawing_deselect_handles(l->drawing);
  }
}

static bool on_setup_frame(Context &C)
{
  if (C.document->frame_current == 0) {
    return true;
  }
  report_banner(ReportType::Warning, setup_only_text(*C.document, "change the rig"));
  return false;
}

/* `exec`, which changes settings no frame has its own of (what a layer follows), on any frame. Keeping the animation goes
 * through every frame measured from frame 0: done there, then back to the frame shown. */
static std::function<OpStatus(Context &)> on_any_frame(std::function<OpStatus(Context &)> exec)
{
  return [exec = std::move(exec)](Context &C) {
    Document &doc = *C.document;
    const int frame = doc.frame_current;
    if (frame == 0) {
      return exec(C);
    }
    /* What is posed here and not keyed yet is noted, and stays. */
    animation_record(doc);
    if (!op_arg_bool(C, "keep_animation")) {
      return exec(C);
    }
    Document before = doc;
    const bool edit_frame_zero = doc.edit_frame_zero;
    doc.edit_frame_zero = false;
    doc.frame_current = 0;
    animation_sync(doc);
    const OpStatus status = exec(C);
    if (status != OpStatus::Finished) {
      doc = std::move(before);
      return status;
    }
    doc.edit_frame_zero = edit_frame_zero;
    doc.frame_current = frame;
    animation_sync(doc);
    animation_unkeyed_take(doc, before);
    return status;
  };
}

/* The layer on the other side of `id` by the groups it is in (Glove_L / Hand_L for Glove_R / Hand_R), or `id` itself when
 * there is none. */
static uint64_t layer_mirror_id(const Document &doc, uint64_t id)
{
  const uint64_t other = id ? layer_other_side(doc, id).partner : 0;
  return other ? other : id;
}

/* `to` keeps `from`'s keys: every keyed setting of a constraint (its own keys and the actions' on it). */
static void constraint_keys_take(BoneConstraint &to, const BoneConstraint &from)
{
  to.influence_keys = from.influence_keys;
  to.pin_keys = from.pin_keys;
  to.path_keys = from.path_keys;
  for (int i = 0; i < 3; i++) {
    to.follow_shift_keys_at(i) = const_cast<BoneConstraint &>(from).follow_shift_keys_at(i);
  }
  BoneSpring BoneConstraint::*springs[] = {&BoneConstraint::angle_spring, &BoneConstraint::position_spring,
                                           &BoneConstraint::scale_spring};
  for (BoneSpring BoneConstraint::*s : springs) {
    BoneSpring &a = to.*s;
    const BoneSpring &b = from.*s;
    a.settle_speed_keys = b.settle_speed_keys;
    a.bounce_keys = b.bounce_keys;
    a.inertia_keys = b.inertia_keys;
    a.stretch_keys = b.stretch_keys;
    a.limit_keys = b.limit_keys;
    a.squash_limit_keys = b.squash_limit_keys;
  }
  to.weight_keys = from.weight_keys;
  to.wind_catch_keys = from.wind_catch_keys;
  to.push_position_keys = from.push_position_keys;
  to.push_rotation_keys = from.push_rotation_keys;
  to.gravity_keys = from.gravity_keys;
  to.wind_keys = from.wind_keys;
  to.wind_direction_keys = from.wind_direction_keys;
  to.wind_gusts_keys = from.wind_gusts_keys;
  to.wind_gust_speed_keys = from.wind_gust_speed_keys;
  to.wind_turbulence_keys = from.wind_turbulence_keys;
}

/* Bone Symmetrize: `dst`, the other side of `src`, takes every setting `src` has, mirrored, the
 * whole bone copied: what it names (its Knob Parent, its constraints' bones and layers, its shape's layer, its
 * collections) switched to the other side's, the same where there is none, and what has a way flipped left to right
 * (the box's slant, Limit Angle's limits, its own wind). Its place, sides and spots are set by Symmetrize itself; its
 * name, id, keys, bindings, selection and swap stay its own. One step for a bone made and one already there, so a new
 * setting can't be left out of one. */
/* An IK End pinned to a bone, copied: its Pinned To (and every key of it, in every action) names the bone `map` gives
 * for the one it named (0: the bone isn't there, so it is pinned to the scene). */
template<typename F> static void constraint_pin_map(BoneConstraint &c, F &&map)
{
  const auto one = [&](float &pin) {
    if (pin > 0.0f) {
      const uint64_t to = map(uint64_t(pin));
      pin = to ? float(to) : IK_PIN_SCENE;
    }
  };
  one(c.pin);
  for (auto &k : c.pin_keys.keys) {
    one(k.value);
  }
  for (auto &[name, keys] : c.pin_keys.actions.writable()) {
    for (auto &k : keys) {
      one(k.value);
    }
  }
}

/* What bone `from` hangs from in a bone layer around its own, for `to` too. */
static void bone_outer_copy(Bone &to, const Bone &from)
{
  to.outer_layer = from.outer_layer;
  to.outer_bone = from.outer_bone;
  to.outer_setup = from.outer_setup;
  to.outer_pose = from.outer_pose;
  to.outer_carry = from.outer_carry;
  to.outer_kept = from.outer_kept;
  to.outer_flip = from.outer_flip;
  to.outer_stretch = from.outer_stretch;
  to.outer_length = from.outer_length;
  to.outer_still = from.outer_still;
}

/* `copy`, the other side of a bone of `armature` hung from a bone in a bone layer around it, hangs from that one's other
 * side there (or the same one, without a side). */
static void bone_outer_mirror(const Document &doc, const Layer &armature, Bone &copy)
{
  if (copy.outer_bone == 0) {
    return;
  }
  const Layer *outer = layer_find(doc, copy.outer_layer);
  const uint64_t other = outer ? bone_mirror_id(*outer, copy.outer_bone) : 0;
  const std::vector<BonePose> poses = outer ? armature_pose(*outer) : std::vector<BonePose>();
  const BonePose *up = bone_pose_find(poses, other);
  Bone at;
  if (up) {
    at.outer_layer = outer->id;
    at.outer_bone = other;
    at.outer_setup = at.outer_pose = at.outer_carry = layer_setup_relative_transform(doc, armature.id, outer->id) * up->setup;
  }
  bone_outer_copy(copy, at);
}

static void bone_symmetrize_settings(Document &doc, Layer &armature, const Bone &src, Bone &dst)
{
  dst.connected = src.connected && dst.parent != 0;
  dst.strength = src.strength;
  dst.color_set = src.color_set;
  dst.custom_colors = src.custom_colors;
  dst.follow_knob = src.follow_knob;
  dst.inherit_rotation = src.inherit_rotation;
  dst.inherit_scale = src.inherit_scale;
  dst.local_location = src.local_location;
  dst.keep_end_distance = src.keep_end_distance;
  dst.bendy = src.bendy;
  dst.shape = src.shape;
  dst.pin_size = src.pin_size;
  dst.shape_layer = layer_mirror_id(doc, src.shape_layer);
  dst.full_turn = src.full_turn;
  dst.depth = src.depth;
  /* Its curve at rest: the handles turn the other way, leaning as far. */
  std::vector<float> curve;
  bone_curve_channels(src, [&](std::string_view name, float value, const Channel<float> &) {
    curve.push_back(bone_curve_channel_is_angle(name) ? -value : value);
  });
  size_t at = 0;
  bone_curve_channels(dst, [&](std::string_view, float &value, Channel<float> &) { value = curve[at++]; });
  /* A knob already there keeps what its keys play (they are distances: rescaled with its box's new size). */
  const bool was_knob = bone_is_controller(dst);
  dst.type = src.type;
  if (was_knob && bone_is_controller(dst)) {
    const float2 position = dst.position, transform = dst.transform;
    controller_frame_size_set(dst, src.controller_frame_size);
    dst.position = position;
    dst.transform = transform;
  }
  else {
    dst.controller_frame_size = src.controller_frame_size;
  }
  dst.controller_size_auto = src.controller_size_auto;
  dst.controller_box_show = src.controller_box_show;
  dst.controller_contain_knob = src.controller_contain_knob;
  dst.controller_knob_independent = src.controller_knob_independent;
  dst.controller_knob_parent = src.controller_knob_parent ? bone_mirror_id(armature, src.controller_knob_parent) : 0;
  if (dst.controller_knob_parent == dst.id) {
    dst.controller_knob_parent = 0;
  }
  /* Its x axis (Right) mirrored is the other side's Left: the other's Right lies at minus the slant. */
  dst.controller_box_angle = -src.controller_box_angle;
  /* A parent in a bone layer around this one: that layer's bone on the other side. */
  dst.outer_layer = src.outer_layer;
  dst.outer_bone = src.outer_bone;
  if (const Layer *outer = src.outer_layer ? layer_find(doc, src.outer_layer) : nullptr) {
    dst.outer_bone = bone_mirror_id(*outer, src.outer_bone);
  }
  dst.collections = collections_mirrored(doc, src.collections);
  const std::vector<BoneConstraint> own = std::move(dst.constraints);
  dst.constraints = src.constraints;
  for (size_t i = 0; i < dst.constraints.size(); i++) {
    BoneConstraint &c = dst.constraints[i];
    /* Drivers follow a constraint by this: the copy is a constraint of its own. */
    c.uid = 0;
    if (c.target) {
      c.target = bone_mirror_id(armature, c.target);
    }
    constraint_pin_map(c, [&](uint64_t id) { return bone_mirror_id(armature, id); });
    if (c.type == BoneConstraintType::LimitAngle) {
      /* A mirrored bone turns the other way: its limits swap and change sign. */
      const float lo = c.min_angle, hi = c.max_angle;
      c.min_angle = -hi;
      c.max_angle = -lo;
    }
    if (c.type == BoneConstraintType::Dynamics) {
      c.wind_direction = std::numbers::pi_v<float> - c.wind_direction;
      for (auto &key : c.wind_direction_keys.keys) {
        key.value = std::numbers::pi_v<float> - key.value;
        key.rest = key.posed ? std::numbers::pi_v<float> - key.rest : key.rest;
      }
    }
    if (c.shape_layer) {
      const uint64_t layer = layer_mirror_id(doc, c.shape_layer);
      if (layer != c.shape_layer && c.shape_id != 0) {
        /* The other side's shape: the same id where it has it (a copy keeps ids), else the one at the same place. */
        const Layer *from = layer_find(doc, c.shape_layer), *to = layer_find(doc, layer);
        const auto &shapes = from->drawing.shapes;
        const auto found = std::find_if(shapes.begin(), shapes.end(), [&](const Shape &s) { return s.id == c.shape_id; });
        const auto &others = to->drawing.shapes;
        const bool kept = std::any_of(others.begin(), others.end(), [&](const Shape &s) { return s.id == c.shape_id; });
        const size_t index = size_t(found - shapes.begin());
        c.shape_id = kept ? c.shape_id : found != shapes.end() && index < others.size() ? others[index].id : 0;
      }
      c.shape_layer = layer;
    }
    c.fit_layer = layer_mirror_id(doc, c.fit_layer);
    if (c.type == BoneConstraintType::FollowPoint) {
      follow_point_mirror(doc, armature, c);
    }
    /* Keys stay the bone's own: one already there keeps its keys on a constraint where it has one of the same type
     * (Mirror Action Bone Actions puts the actions' across). */
    if (i < own.size() && own[i].type == c.type) {
      constraint_keys_take(c, own[i]);
    }
  }
}

/* Bone Symmetrize's Mirror Action Bone Actions: the action bone actions
 of the bones it made the other side of go
 * there too, each as the action of its bone's partner, replacing what that had, then `sides_later` (knobs' sides whose
 * actions are only now there: knob, side, action), then their fixes. With both sides picked and both actions there,
 * `left_to_right` says which is the source. */
static void mirror_action_bone_actions(Context &C, uint64_t owner_id, const std::vector<uint64_t> &picked,
                                       bool left_to_right,
                                       const std::vector<std::tuple<std::string, int, std::string>> &sides_later,
                                       bool sides_only = false)
{
  /* `sides_only`: just the knobs' sides the other side has no action for yet (Symmetrize makes those even with Mirror
   * Action Bone Actions off, a knob being nothing without them); nothing replaced, no fixes. */
  Document &doc = *C.document;
  const std::string was_action = doc.action;
  const uint64_t was_owner = doc.action_layer;
  document_set_action(doc, 0, "");
  /* A bone just placed on this side takes its place into its setup, before frame 0 is played: a knob rests on its setup
   * there, which is still its other side's. */
  animation_record(doc);
  const Layer &owner = *layer_find(doc, owner_id);
  const auto has = [&](const std::string &name) {
    return std::find(owner.actions.begin(), owner.actions.end(), name) != owner.actions.end();
  };
  const auto picks = [&](const std::string &action) {
    const Bone *bone = action_bone_of(owner, action);
    return bone && std::find(picked.begin(), picked.end(), bone->id) != picked.end();
  };
  std::vector<std::pair<std::string, std::string>> jobs;
  std::vector<std::string> centred;
  for (const std::string &name : owner.actions) {
    if (!action_bone_of(owner, name) || bone_fix_find(owner, name)) {
      continue;
    }
    const Bone *bone = action_bone_of(owner, name);
    std::string other = action_mirror_name(name, bone->name);
    int side = 0;
    if (bone_is_controller(*bone) && controller_of_action(owner, name, &side)) {
      /* A knob's side: into the action its mirrored knob's side takes (named in `sides_later`, where a side can hold it),
       * never over a bone's own action, a fix or another knob's side. */
      const std::string knob_other = bone_mirror_name(bone->name);
      const int side_other = side < 2 ? side ^ 1 : side;
      const auto later = std::find_if(sides_later.begin(), sides_later.end(), [&](const auto &t) {
        return std::get<0>(t) == knob_other && std::get<1>(t) == side_other;
      });
      if (later != sides_later.end()) {
        other = std::get<2>(*later);
      }
      else if (sides_only || (other != name && !controller_side_refusal(owner, knob_other, side_other, other).empty())) {
        continue;
      }
      if (sides_only && has(other)) {
        continue;
      }
    }
    else if (sides_only) {
      continue;
    }
    if (other == name) {
      /* Only the picked bones' (another bone's action is none of this). */
      if (picks(name)) {
        centred.push_back(name);
      }
    }
    else if (action_bone_of(owner, other) == bone) {
      /* Its own bone's other action (a controller's Left for its Right): never mirrored over. */
      continue;
    }
    else if (picks(name) && !(has(other) && picks(other) && (name < other) != left_to_right)) {
      jobs.push_back({name, other});
    }
  }
  /* The fixes following these bones: the other side's follow the other side's bones. With both sides' there and picked,
   * `left_to_right` says which is the source, as for actions. */
  const auto is_picked = [&](uint64_t id) { return std::find(picked.begin(), picked.end(), id) != picked.end(); };
  std::vector<std::string> fixes;
  for (const BoneFix &fix : owner.bone_fixes) {
    if (sides_only || std::none_of(fix.follows.begin(), fix.follows.end(), is_picked)) {
      continue;
    }
    std::vector<uint64_t> other = fix.follows;
    const Bone *sided = nullptr;
    for (uint64_t &id : other) {
      const uint64_t m = bone_mirror_id(owner, id);
      sided = sided ? sided : (m != id ? bone_find(owner, id) : nullptr);
      id = m;
    }
    if (!sided) {
      centred.push_back(fix.name);
      continue;
    }
    std::sort(other.begin(), other.end());
    const bool both = std::any_of(owner.bone_fixes.begin(), owner.bone_fixes.end(), [&](const BoneFix &f) {
      std::vector<uint64_t> mine = f.follows;
      std::sort(mine.begin(), mine.end());
      return mine == other && std::all_of(mine.begin(), mine.end(), is_picked);
    });
    if (!(both && (sided->name < bone_mirror_name(sided->name)) != left_to_right)) {
      fixes.push_back(fix.name);
    }
  }
  std::string text;
  for (const auto &[from, to] : jobs) {
    const bool replaced = has(to);
    const std::vector<std::string> notes = document_action_mirror(doc, owner_id, from, to);
    text += (text.empty() ? "" : "; ") + ("Mirrored " + from + " into " + to) + (replaced ? " (replaced it)" : "");
    for (const std::string &note : notes) {
      text += "; " + note;
    }
  }
  /* The other side's knobs take the sides just made, then the fixes (named for the actions where they end). */
  for (const auto &[bone_name, side, action] : sides_later) {
    const Layer *rig = layer_find(doc, owner_id);
    const Bone *knob = rig ? bone_find_by_name(*rig, bone_name) : nullptr;
    std::string why, note;
    if (knob && bone_is_controller(*knob) && knob->controller_actions[side].empty() &&
        std::find(rig->actions.begin(), rig->actions.end(), action) != rig->actions.end())
    {
      controller_side_set(doc, owner_id, knob->id, side, action, &why);
    }
  }
  for (const std::string &name : fixes) {
    bool replaced = false;
    const std::string to = document_bone_fix_mirror(doc, owner_id, name, &replaced);
    if (!to.empty()) {
      text += (text.empty() ? "" : "; ") + ("Mirrored " + name + " into " + to) + (replaced ? " (replaced the other side's)" : "");
    }
  }
  for (const std::string &name : centred) {
    text += (text.empty() ? "" : "; ") + (name + " has no side, so it has no other action to mirror into");
  }
  if (!was_action.empty()) {
    document_set_action(doc, was_owner, was_action);
  }
  if (text.empty()) {
    if (!sides_only) {
      report(ReportType::Warning, "No action bone actions or fix actions of these bones to mirror");
    }
  }
  else {
    report(ReportType::Info, text);
  }
}

static void rig_operator(const char *idname, const char *name, const char *description,
                         std::function<bool(Context &)> poll, std::function<OpStatus(Context &)> exec,
                         std::vector<OpProperty> props = {})
{
  OperatorType ot;
  ot.idname = idname;
  ot.name = name;
  ot.description = description;
  ot.flag = OPTYPE_REGISTER | OPTYPE_UNDO;
  ot.poll = std::move(poll);
  ot.exec = std::move(exec);
  ot.props = std::move(props);
  operators().add(std::move(ot));
}

/* --- Bendy bones (anim/bone_curve.hh) ------------------------------------------------------------------------- */

static Layer *bone_layer_active(Context &C);

/* The bone a curve operator works on: `bone` by name, else the active one (its index; -1 with a report). */
static int curve_bone_arg(Context &C, Layer &armature)
{
  const std::string name = op_arg(C, "bone");
  for (size_t i = 0; i < armature.bones.size(); i++) {
    const Bone &b = armature.bones[i];
    if (name.empty() ? b.id == armature.active_bone : b.name == name) {
      if (!bone_curve_has(b)) {
        report(ReportType::Warning, b.type == BoneType::Regular
                                        ? b.name + " is straight: turn on its Bendy Bones (in the Bone tab) to curve it"
                                        : b.name + " has no curve: a pin or a 2 Axis Controller stays straight");
        return -1;
      }
      return int(i);
    }
  }
  report(ReportType::Warning, name.empty() ? std::string("No active bone") : "No bone named " + name);
  return -1;
}

/* The bones a curve operator works on: `bone`, else the selected ones (indices). */
static std::vector<size_t> curve_bones_arg(Context &C, Layer &armature)
{
  std::vector<size_t> out;
  if (op_has_arg(C, "bone")) {
    if (const int i = curve_bone_arg(C, armature); i >= 0) {
      out.push_back(size_t(i));
    }
    return out;
  }
  for (size_t i = 0; i < armature.bones.size(); i++) {
    if (armature.bones[i].selected && bone_curve_has(armature.bones[i])) {
      out.push_back(i);
    }
  }
  if (out.empty()) {
    report(ReportType::Warning, "Select bones to change their curves");
  }
  return out;
}

/* Every bone's curve channels' values, to tell whether an operator changed any. */
static std::vector<float> curve_values_of(const Layer &armature)
{
  std::vector<float> out;
  for (const Bone &b : armature.bones) {
    bone_curve_channels(b, [&](std::string_view, const float &v, const Channel<float> &) { out.push_back(v); });
  }
  return out;
}

/* --- IK Ends and IK Bases ------------------------------------------------------------------------------------- */

/* Why bone `b` can't take an IK End or IK Base of `type` ("" when it can). Both are set on frame 0; an IK End needs a
 * bone above its point to turn, and a bone has one or the other. */
static std::string ik_constraint_refusal(const Context &C, const Layer &armature, const Bone &b, BoneConstraintType type)
{
  if (C.document->frame_current != 0) {
    return std::string(bone_constraint_name(type)) + " is added on frame 0";
  }
  if (b.type != BoneType::Regular) {
    return b.name + ": only a regular bone takes an " + bone_constraint_name(type);
  }
  if (type == BoneConstraintType::IKEnd) {
    if (bone_ik_end(b)) {
      return b.name + " already has an IK End";
    }
    if (bone_ik_base(b)) {
      return b.name + " has an IK Base";
    }
    if (!bone_find(armature, b.parent)) {
      return b.name + ": needs a parent";
    }
  }
  else {
    if (bone_ik_base(b)) {
      return b.name + " already has an IK Base";
    }
    if (bone_ik_end(b)) {
      return b.name + " has an IK End";
    }
  }
  return "";
}

/* Adds an IK End or IK Base to bone `b`, as it comes: an IK End's point at the tail, or at the head of a bone under
 * 0.6 of its parent's length (a foot: the ankle); an IK Base at the tail, or a root's head. */
static void ik_constraint_add(Layer &armature, Bone &b, BoneConstraintType type)
{
  BoneConstraint c;
  c.type = type;
  c.name = bone_constraint_name(type);
  const Bone *parent = bone_find(armature, b.parent);
  if (type == BoneConstraintType::IKEnd) {
    c.ik_head = parent && bone_find(armature, parent->parent) && b.length < 0.6f * parent->length;
  }
  else {
    c.ik_head = !parent;
  }
  const auto dynamics = std::find_if(b.constraints.begin(), b.constraints.end(),
                                     [](const auto &x) { return x.type == BoneConstraintType::Dynamics; });
  b.constraints.insert(dynamics, c);
}

static BoneConstraint *ik_constraint_of(Bone &b, BoneConstraintType type)
{
  for (BoneConstraint &c : b.constraints) {
    if (c.type == type) {
      return &c;
    }
  }
  return nullptr;
}

static void register_ik_operators()
{
  const auto bone_arg = [](Context &C, Layer &armature) -> Bone * {
    const std::string name = op_arg(C, "bone");
    Bone *b = name.empty() ? bone_find(armature, armature.active_bone) : const_cast<Bone *>(bone_find_by_name(armature, name));
    if (!b) {
      report(ReportType::Warning, name.empty() ? std::string("No active bone") : "No bone named " + name);
    }
    return b;
  };
  rig_operator("armature.ik_end_add", "Add IK End",
               "Add an IK End to the bone, bending its chain up to the nearest IK Base",
               bone_layer_active, [bone_arg](Context &C) {
                 Layer &armature = *active_armature(C);
                 Bone *b = bone_arg(C, armature);
                 if (!b) {
                   return OpStatus::Cancelled;
                 }
                 if (const std::string why = ik_constraint_refusal(C, armature, *b, BoneConstraintType::IKEnd); !why.empty()) {
                   report(ReportType::Warning, why);
                   return OpStatus::Cancelled;
                 }
                 ik_constraint_add(armature, *b, BoneConstraintType::IKEnd);
                 report(ReportType::Info, b->name + ": IK End added");
                 return OpStatus::Finished;
               });
  rig_operator("armature.ik_base_add", "Add IK Base",
               "Add an IK Base to the bone, where IK chains stop",
               bone_layer_active, [bone_arg](Context &C) {
                 Layer &armature = *active_armature(C);
                 Bone *b = bone_arg(C, armature);
                 if (!b) {
                   return OpStatus::Cancelled;
                 }
                 if (const std::string why = ik_constraint_refusal(C, armature, *b, BoneConstraintType::IKBase); !why.empty()) {
                   report(ReportType::Warning, why);
                   return OpStatus::Cancelled;
                 }
                 ik_constraint_add(armature, *b, BoneConstraintType::IKBase);
                 report(ReportType::Info, b->name + ": IK Base added");
                 return OpStatus::Finished;
               });
  rig_operator("armature.ik_remove", "Remove IK End",
               "Remove the bone's IK End or IK Base",
               bone_layer_active, [bone_arg](Context &C) {
                 Layer &armature = *active_armature(C);
                 Bone *b = bone_arg(C, armature);
                 const BoneConstraintType type = op_arg(C, "type", "IK_END") == "IK_BASE" ? BoneConstraintType::IKBase
                                                                                          : BoneConstraintType::IKEnd;
                 if (!b) {
                   return OpStatus::Cancelled;
                 }
                 if (C.document->frame_current != 0) {
                   report(ReportType::Warning, std::string(bone_constraint_name(type)) + " is removed on frame 0");
                   return OpStatus::Cancelled;
                 }
                 const auto it = std::find_if(b->constraints.begin(), b->constraints.end(),
                                              [&](const BoneConstraint &c) { return c.type == type; });
                 if (it == b->constraints.end()) {
                   report(ReportType::Warning, b->name + " has no " + bone_constraint_name(type));
                   return OpStatus::Cancelled;
                 }
                 b->constraints.erase(it);
                 report(ReportType::Info, b->name + ": " + bone_constraint_name(type) + " removed");
                 return OpStatus::Finished;
               });
  rig_operator("armature.ik_pin_set", "Pin IK End",
               "Pin the bone's IK End or Base to the scene or a bone, or unpin it",
               bone_layer_active, [bone_arg](Context &C) {
                 Layer &armature = *active_armature(C);
                 Bone *b = bone_arg(C, armature);
                 if (!b) {
                   return OpStatus::Cancelled;
                 }
                 const bool base = op_arg(C, "type", "IK_END") == "IK_BASE";
                 BoneConstraint *c = ik_constraint_of(*b, base ? BoneConstraintType::IKBase : BoneConstraintType::IKEnd);
                 if (!c) {
                   report(ReportType::Warning, b->name + (base ? " has no IK Base" : " has no IK End"));
                   return OpStatus::Cancelled;
                 }
                 const std::string to = op_arg(C, "to");
                 float pin = IK_PIN_NONE;
                 if (to == "SCENE") {
                   pin = IK_PIN_SCENE;
                 }
                 else if (!to.empty()) {
                   const Bone *t = bone_find_by_name(armature, to);
                   if (!t || base) {
                     report(ReportType::Warning, base ? std::string("An IK Base is pinned to the scene") : "No bone named " + to);
                     return OpStatus::Cancelled;
                   }
                   if (const std::string why = armature_ik_pin_refusal(armature, *b, *t); !why.empty()) {
                     report(ReportType::Warning, why);
                     return OpStatus::Cancelled;
                   }
                   pin = float(t->id);
                 }
                 if (c->pin == pin) {
                   return OpStatus::Cancelled;
                 }
                 c->pin = pin;
                 return OpStatus::Finished;
               });
  /* Moving an IK point by hand: what the viewport's IK dots and rings do. */
  const auto ik_move = [](Context &C, bool flip_only) {
    Layer &armature = *active_armature(C);
    const std::string name = op_arg(C, "bone");
    Bone *b = name.empty() ? bone_find(armature, armature.active_bone)
                           : const_cast<Bone *>(bone_find_by_name(armature, name));
    const BoneConstraintType type = op_arg(C, "type", "IK_END") == "IK_BASE" ? BoneConstraintType::IKBase
                                                                             : BoneConstraintType::IKEnd;
    if (!b || !(type == BoneConstraintType::IKEnd ? bone_ik_end(*b) : bone_ik_base(*b))) {
      report(ReportType::Warning,
             std::string(b ? b->name + " has no " : "No bone with an ") + bone_constraint_name(type));
      return OpStatus::Cancelled;
    }
    if (C.document->frame_current == 0) {
      report(ReportType::Warning, "IK poses are made in Pose: press `, or go to another frame");
      return OpStatus::Cancelled;
    }
    const size_t i = size_t(b - armature.bones.data());
    const std::vector<Bone> was = armature.bones;
    const float2 now = armature_ik_point(armature, armature_pose(armature, false), i, type);
    const float2 goal = flip_only ? now : float2(op_arg_float(C, "x", now.x), op_arg_float(C, "y", now.y));
    IKReach how;
    how.more = flip_only ? 0 : int(op_arg_float(C, "more", 0.0f));
    how.stretch = !flip_only && op_arg_bool(C, "stretch");
    how.flip = flip_only || op_arg_bool(C, "flip");
    how.soft = !flip_only;
    HungChildrenKeep hung(*C.document, {armature.id});
    hung.held_already(armature.id);
    armature_ik_reach(armature, i, type, goal, how);
    const IKUnkeyedScope unkeyed(!C.document->auto_key || C.document->auto_key_mode == AutoKeyMode::Replace);
    armature_ik_hold(armature, was, i, type);
    hung.put_back(*C.document, false, how.stretch, C.document->auto_key);
    return armature.bones == was ? OpStatus::Cancelled : OpStatus::Finished;
  };
  rig_operator("armature.ik_drag", "Move IK Point",
               "Move the bone's IK End, bending its chain",
               bone_layer_active, [ik_move](Context &C) { return ik_move(C, false); });
  rig_operator("armature.ik_flip", "Flip Bend",
               "Bend the IK chain the other way",
               bone_layer_active, [ik_move](Context &C) { return ik_move(C, true); });
  rig_operator("armature.ik_clear_scale", "Clear Chain Scale",
               "Return the IK chain to its setup size",
               bone_layer_active, [](Context &C) {
                 Layer &armature = *active_armature(C);
                 const std::string name = op_arg(C, "bone");
                 const Bone *b = name.empty() ? bone_find(armature, armature.active_bone) : bone_find_by_name(armature, name);
                 if (!b || !bone_ik_end(*b) || C.document->frame_current == 0) {
                   return OpStatus::Cancelled;
                 }
                 return armature_ik_clear_scale(armature, size_t(b - armature.bones.data())) ? OpStatus::Finished
                                                                                            : OpStatus::Cancelled;
               });
  rig_operator("armature.limit_angle_end_set", "Limit Angle",
               "Set a Limit Angle end by pointing it",
               bone_layer_active, [](Context &C) {
                 Layer &armature = *active_armature(C);
                 const std::string name = op_arg(C, "bone");
                 const Bone *b = name.empty() ? bone_find(armature, armature.active_bone) : bone_find_by_name(armature, name);
                 const int index = op_arg_int(C, "index", 0);
                 if (!b || index < 0) {
                   return OpStatus::Cancelled;
                 }
                 const float2 at(op_arg_float(C, "x", 0.0f), op_arg_float(C, "y", 0.0f));
                 return armature_limit_end_toward(armature, size_t(b - armature.bones.data()), size_t(index),
                                                  op_arg(C, "end", "MIN") == "MAX", at,
                                                  C.document->frame_current == 0)
                            ? OpStatus::Finished
                            : OpStatus::Cancelled;
               });
  rig_operator("armature.ik_pin_toggle", "Pin",
               "Pin or unpin the active bone's IK End or Base (keyed)",
               bone_layer_active, [](Context &C) {
                 Layer &armature = *active_armature(C);
                 Bone *b = bone_find(armature, armature.active_bone);
                 BoneConstraint *c = b ? ik_constraint_of(*b, BoneConstraintType::IKEnd) : nullptr;
                 if (b && !c) {
                   c = ik_constraint_of(*b, BoneConstraintType::IKBase);
                 }
                 if (!c) {
                   report(ReportType::Warning, "Select an IK End or an IK Base to pin");
                   return OpStatus::Cancelled;
                 }
                 c->pin = c->pin == IK_PIN_NONE ? IK_PIN_SCENE : IK_PIN_NONE;
                 report(ReportType::Info, b->name + (c->pin == IK_PIN_NONE ? ": unpinned" : ": pinned"));
                 return OpStatus::Finished;
               });
}

static void register_curve_operators()
{
  rig_operator("armature.curve_handle_set", "Set Curve Handle",
               "Drag a bone's curve handle",
               bone_layer_active, [](Context &C) {
                 Layer &armature = *active_armature(C);
                 const int i = curve_bone_arg(C, armature);
                 const std::string end = op_arg(C, "end", "HEAD");
                 if (i < 0 || (end != "HEAD" && end != "TAIL")) {
                   if (end != "HEAD" && end != "TAIL") {
                     report(ReportType::Error, "end is HEAD or TAIL");
                   }
                   return OpStatus::Cancelled;
                 }
                 const std::vector<float> before = curve_values_of(armature);
                 const std::vector<BonePose> poses = armature_pose(armature, C.document->frame_current == 0);
                 const float2 at(op_arg_float(C, "x", 0.0f), op_arg_float(C, "y", 0.0f));
                 bone_curve_handle_set(armature, poses, size_t(i), end == "HEAD", at, op_arg_bool(C, "alone"));
                 return curve_values_of(armature) != before ? OpStatus::Finished : OpStatus::Cancelled;
               });
  rig_operator("armature.curve_flatten", "Flatten Both to Bone",
               "Straighten the selected bones, keeping their neighbours' curves",
               bone_layer_active, [](Context &C) {
                 Layer &armature = *active_armature(C);
                 const std::vector<float> before = curve_values_of(armature);
                 const std::vector<BonePose> poses = armature_pose(armature, C.document->frame_current == 0);
                 for (const size_t i : curve_bones_arg(C, armature)) {
                   bone_curve_flatten(armature, poses, i);
                 }
                 return curve_values_of(armature) != before ? OpStatus::Finished : OpStatus::Cancelled;
               });
  rig_operator("armature.curve_sharp_corner", "Sharp Corner",
               "Make a sharp corner at the bone's joint",
               bone_layer_active, [](Context &C) {
                 Layer &armature = *active_armature(C);
                 const int i = curve_bone_arg(C, armature);
                 const std::string end = op_arg(C, "end", "HEAD");
                 if (i < 0 || (end != "HEAD" && end != "TAIL")) {
                   if (end != "HEAD" && end != "TAIL") {
                     report(ReportType::Error, "end is HEAD or TAIL");
                   }
                   return OpStatus::Cancelled;
                 }
                 const std::vector<float> before = curve_values_of(armature);
                 bone_curve_sharp_corner(armature, size_t(i), end == "HEAD");
                 return curve_values_of(armature) != before ? OpStatus::Finished : OpStatus::Cancelled;
               });
  rig_operator("armature.curve_reset", "Reset Curve",
               "Reset the selected bones' curves to rest",
               bone_layer_active, [](Context &C) {
                 Layer &armature = *active_armature(C);
                 const std::vector<float> before = curve_values_of(armature);
                 for (const size_t i : curve_bones_arg(C, armature)) {
                   bone_curve_reset(armature, i);
                 }
                 return curve_values_of(armature) != before ? OpStatus::Finished : OpStatus::Cancelled;
               });
  rig_operator("armature.bendy_set", "Bendy Bones",
               "Turn Bendy Bones on or off",
               /* (From a drawing's Armature modifier as well.) */
               [](Context &C) { return active_armature(C) != nullptr; }, [](Context &C) {
                 Layer &armature = *active_armature(C);
                 const bool on = op_arg(C, "bendy", "1") != "0";
                 const std::string name = op_has_arg(C, "bones") ? op_arg(C, "bones") : op_arg(C, "bone");
                 const std::string among = "|" + name + "|";
                 int changed = 0, found = 0;
                 for (Bone &b : armature.bones) {
                   if (name.empty() ? !b.selected : b.name != name && among.find("|" + b.name + "|") == std::string::npos) {
                     continue;
                   }
                   found++;
                   if (b.type != BoneType::Regular || b.bendy == on) {
                     continue;
                   }
                   b.bendy = on;
                   changed++;
                 }
                 if (found == 0) {
                   report(ReportType::Warning, name.empty() ? std::string("Select bones to change") : "No bone named " + name);
                   return OpStatus::Cancelled;
                 }
                 if (changed == 0) {
                   return OpStatus::Cancelled;
                 }
                 animation_evaluate_kept(*C.document);
                 return OpStatus::Finished;
               });
}

/* "|"-separated names or ids of `drawing`'s shapes as ids; false (and a report) for one not there. */
static bool shape_ids_from(const VectorDrawing &drawing, const std::string &list, const std::string &layer_name,
                           std::vector<uint64_t> *r_ids)
{
  r_ids->clear();
  size_t at = 0;
  while (at <= list.size()) {
    const size_t bar = std::min(list.find('|', at), list.size());
    const std::string part = list.substr(at, bar - at);
    at = bar + 1;
    if (part.empty()) {
      continue;
    }
    const std::optional<uint64_t> only = id_from_text(part);
    const auto it = std::find_if(drawing.shapes.begin(), drawing.shapes.end(), [&](const Shape &s) {
      return only ? s.id == *only : s.name == part || std::to_string(s.id) == part;
    });
    if (it == drawing.shapes.end()) {
      report(ReportType::Warning, layer_name + " has no shape \"" + part + "\"");
      return false;
    }
    if (std::find(r_ids->begin(), r_ids->end(), it->id) == r_ids->end()) {
      r_ids->push_back(it->id);
    }
  }
  return true;
}

/* A Boolean modifier's settings from the operator's arguments (see object.modifier_boolean_set). */
static bool merge_settings(Context &C, const Layer &layer, Modifier &m)
{
  Document &doc = *C.document;
  if (op_has_arg(C, "targets")) {
    std::vector<MergeTarget> targets;
    const std::string list = op_arg(C, "targets");
    size_t at = 0;
    while (at <= list.size()) {
      const size_t bar = std::min(list.find('|', at), list.size());
      const std::string part = list.substr(at, bar - at);
      at = bar + 1;
      if (part.empty()) {
        continue;
      }
      const Layer *t = layer_by_name_or_id(doc, part);
      if (!t || t->type != LayerType::Vector || t->id == layer.id) {
        report(ReportType::Warning, t && t->id == layer.id ? "A layer merges its own shapes already: name others"
                                                           : "There's no drawing layer \"" + part + "\" to merge");
        return false;
      }
      if (std::none_of(targets.begin(), targets.end(), [&](const MergeTarget &x) { return x.layer == t->id; })) {
        /* Kept: the shapes it already took from there. */
        const auto old = std::find_if(m.merge_targets.begin(), m.merge_targets.end(),
                                      [&](const MergeTarget &x) { return x.layer == t->id; });
        targets.push_back(old != m.merge_targets.end() ? *old : MergeTarget{t->id, {}});
      }
    }
    m.merge_targets = std::move(targets);
  }
  /* operation=, smoothing=, show= and use_parent_line= go for target= alone, or without it for every target. */
  MergeTarget *only = nullptr;
  uint64_t only_layer = 0;
  if (op_has_arg(C, "target")) {
    const Layer *t = layer_by_name_or_id(doc, op_arg(C, "target"));
    const auto it = t ? std::find_if(m.merge_targets.begin(), m.merge_targets.end(),
                                     [&](const MergeTarget &x) { return x.layer == t->id; })
                      : m.merge_targets.end();
    if (it == m.merge_targets.end()) {
      report(ReportType::Warning, "\"" + op_arg(C, "target") + "\" isn't one of the layers merged");
      return false;
    }
    only = &*it;
    only_layer = t->id;
  }
  const auto each = [&](auto &&f) {
    for (MergeTarget &t : m.merge_targets) {
      if (!only || &t == only) {
        f(t);
      }
    }
  };
  if (op_has_arg(C, "operation")) {
    ShapeOp op;
    if (!shape_op_from_id(op_arg(C, "operation"), &op)) {
      report(ReportType::Error, "operation is UNION, SUBTRACT, INTERSECT or EXCLUDE");
      return false;
    }
    each([&](MergeTarget &t) { t.op = op; });
  }
  if (op_has_arg(C, "smoothing")) {
    const float smoothing = std::clamp(op_arg_float(C, "smoothing", 0.0f), 0.0f, SHAPE_SMOOTHING_MAX);
    each([&](MergeTarget &t) { t.smoothing = smoothing; });
  }
  if (op_has_arg(C, "show")) {
    const bool show = op_arg_bool(C, "show");
    each([&](MergeTarget &t) { t.show = show; });
  }
  if (op_has_arg(C, "use_parent_line")) {
    const bool use = op_arg_bool(C, "use_parent_line");
    each([&](MergeTarget &t) { t.use_parent_line = use; });
  }
  if (op_has_arg(C, "corners_only") && op_arg_bool(C, "corners_only")) {
    report(ReportType::Warning, "Corners Only was taken out: give the fill layer a Boolean of its own as well");
    return false;
  }
  if (op_has_arg(C, "shapes") && !shape_ids_from(layer.drawing, op_arg(C, "shapes"), layer.name, &m.merge_shapes)) {
    return false;
  }
  if (op_has_arg(C, "pick_own")) {
    /* The eyedropper on the layer's own Shapes: the shape clicked joins the picks (taking all, just it). */
    std::vector<uint64_t> shape;
    if (!shape_ids_from(layer.drawing, op_arg(C, "pick_own"), layer.name, &shape) || shape.size() != 1) {
      report(ReportType::Warning, "Name one of the layer's own shapes (pick_own=)");
      return false;
    }
    const auto it = std::find_if(layer.drawing.shapes.begin(), layer.drawing.shapes.end(),
                                 [&](const Shape &s) { return s.id == shape.front(); });
    if (!merge_takes_shape(layer.drawing, *it, {})) {
      report(ReportType::Warning, "\"" + it->name + "\" doesn't go all the way round, so it can't merge");
      return false;
    }
    if (std::find(m.merge_shapes.begin(), m.merge_shapes.end(), shape.front()) == m.merge_shapes.end()) {
      m.merge_shapes.push_back(shape.front());
    }
  }
  if (op_has_arg(C, "pick")) {
    /* The eyedropper's click: a shape and its layer, in place of layer `replace` (or added). The
     * shape joins that layer's picks; a layer taking all its shapes takes just the one clicked. */
    const Layer *t = layer_by_name_or_id(doc, op_arg(C, "pick"));
    if (!t || t->type != LayerType::Vector || t->id == layer.id) {
      report(ReportType::Warning, t && t->id == layer.id ? "That's this layer's own shape: click another layer's"
                                                         : "There's no drawing layer \"" + op_arg(C, "pick") + "\"");
      return false;
    }
    std::vector<uint64_t> shape;
    if (!shape_ids_from(t->drawing, op_arg(C, "pick_shape"), t->name, &shape) || shape.size() != 1) {
      report(ReportType::Warning, "Name the shape picked (pick_shape=)");
      return false;
    }
    const auto it = std::find_if(t->drawing.shapes.begin(), t->drawing.shapes.end(),
                                 [&](const Shape &s) { return s.id == shape.front(); });
    if (!merge_takes_shape(t->drawing, *it, {})) {
      report(ReportType::Warning, "\"" + it->name + "\" doesn't go all the way round, so it can't merge");
      return false;
    }
    const uint64_t replace = op_has_arg(C, "replace") ? std::strtoull(op_arg(C, "replace").c_str(), nullptr, 10) : 0;
    std::vector<MergeTarget> targets;
    for (const MergeTarget &x : m.merge_targets) {
      if (x.layer == t->id && x.layer != replace) {
        /* Already in. */
        continue;
      }
      /* A row given another layer keeps its settings. */
      MergeTarget kept = x;
      if (x.layer == replace) {
        kept.layer = t->id;
        kept.shapes.clear();
      }
      targets.push_back(std::move(kept));
    }
    const auto old = std::find_if(m.merge_targets.begin(), m.merge_targets.end(),
                                  [&](const MergeTarget &x) { return x.layer == t->id && x.layer != replace; });
    const auto replaced = std::find_if(m.merge_targets.begin(), m.merge_targets.end(),
                                       [&](const MergeTarget &x) { return x.layer == replace; });
    MergeTarget picked = replaced != m.merge_targets.end() ? *replaced : MergeTarget{};
    picked.layer = t->id;
    picked.shapes = shape;
    if (old != m.merge_targets.end()) {
      picked = *old;
      picked.shapes = old->shapes.empty() ? shape : old->shapes;
      if (std::find(picked.shapes.begin(), picked.shapes.end(), shape.front()) == picked.shapes.end()) {
        picked.shapes.push_back(shape.front());
      }
    }
    const auto at = std::find_if(targets.begin(), targets.end(), [&](const MergeTarget &x) { return x.layer == t->id; });
    if (at != targets.end()) {
      *at = picked;
    }
    else if (old != m.merge_targets.end()) {
      /* Kept where it was. */
      targets.insert(targets.begin() + (old - m.merge_targets.begin()), picked);
    }
    else {
      targets.push_back(picked);
    }
    m.merge_targets = std::move(targets);
  }
  const auto at = std::find_if(m.merge_targets.begin(), m.merge_targets.end(),
                               [&](const MergeTarget &x) { return only_layer && x.layer == only_layer; });
  if (at != m.merge_targets.end() && op_has_arg(C, "target_shapes")) {
    const Layer *t = layer_find(doc, at->layer);
    if (!shape_ids_from(t->drawing, op_arg(C, "target_shapes"), t->name, &at->shapes)) {
      return false;
    }
  }
  return true;
}

static bool armature_poll(Context &C)
{
  return active_armature(C) != nullptr;
}


std::string armature_unique_bone_name(const Layer &armature, const std::string &base)
{
  /* Taken by another bone, or the name of a knob's side's action (the new bone would take it for its own). */
  const auto taken = [&](const std::string &name) {
    return bone_find_by_name(armature, name) || !controller_side_named(armature, name).empty();
  };
  if (!taken(base)) {
    return base;
  }
  for (int i = 1;; i++) {
    char suffix[16];
    std::snprintf(suffix, sizeof(suffix), ".%03d", i);
    if (!taken(base + suffix)) {
      return base + suffix;
    }
  }
}

Bone *armature_add_bone(Layer &armature, const std::string &name, float2 head, float2 tail, uint64_t parent)
{
  const std::vector<BonePose> poses = armature_pose(armature);
  const BonePose *pp = bone_pose_find(poses, parent);
  Bone bone;
  bone.id = armature.next_bone_id++;
  bone.name = armature_unique_bone_name(armature, name.empty() ? "Bone" : name);
  bone.parent = pp ? parent : 0;
  bone_place(bone, pp ? pp->setup : Transform2D(), head, tail);
  /* A new bone joins the active collection. */
  if (bone_collection_find(armature, armature.active_collection)) {
    bone.collections.push_back(armature.active_collection);
  }
  armature_deselect_all(armature);
  bone_select(bone, true);
  armature.active_bone = bone.id;
  armature.bones.push_back(std::move(bone));
  return &armature.bones.back();
}

/* Every layer inside the bone layer, any depth. */
static void layers_below(Layer &layer, std::vector<Layer *> &r)
{
  for (Layer &child : layer.children) {
    r.push_back(&child);
    layers_below(child, r);
  }
}

/* The layers being edited that weights apply to: drawings inside a bone layer with bones. (Giving
 * one weights takes it off its parent bone.) */
/* Whether bones bend `layer`'s points unlike each other on any frame of `shown`: no transform of the layer does that. */
static bool bent_unevenly(const DrawingsShownAll &shown, uint64_t layer)
{
  for (const DrawingsShownAll::Action &a : shown.actions) {
    for (const std::vector<DrawingsShown::Layer> &per : a.shown.shown) {
      for (const DrawingsShown::Layer &l : per) {
        if (l.id == layer && skins_uneven(l.skins)) {
          return true;
        }
      }
    }
  }
  return false;
}

/* Whether `layer` shows elsewhere on a frame of `now` than it did in `was` (the same layers and frames). */
static bool shows_elsewhere(const DrawingsShownAll &was, const DrawingsShownAll &now, uint64_t layer)
{
  for (size_t a = 0; a < was.actions.size() && a < now.actions.size(); a++) {
    const DrawingsShown &w = was.actions[a].shown, &n = now.actions[a].shown;
    for (size_t f = 0; f < w.shown.size() && f < n.shown.size(); f++) {
      for (size_t l = 0; l < w.shown[f].size() && l < n.shown[f].size(); l++) {
        const DrawingsShown::Layer &wl = w.shown[f][l], &nl = n.shown[f][l];
        for (size_t i = 0; wl.id == layer && nl.id == layer && i < wl.points.size() && i < nl.points.size(); i++) {
          if (length(wl.world.apply(wl.points[i]) - nl.world.apply(nl.points[i])) > 1e-3f) {
            return true;
          }
        }
      }
    }
  }
  return false;
}

static std::vector<Layer *> weight_layers(Context &C)
{
  std::vector<Layer *> r;
  if (!C.document) {
    return r;
  }
  for (Layer *layer : document_weight_layers(*C.document)) {
    const Layer *armature = layer_armature(*C.document, layer->id);
    if (armature && !armature->bones.empty() && !layer_binding_group(*C.document, layer->id)) {
      r.push_back(layer);
    }
  }
  return r;
}

/* Keep Animation (keep_animation=1) around a weight change: the drawings stay where they show on every
 * keyed frame of every action they play in, their points keyed back there (anim/keep_poses.hh). From
 * whatever frame and action it is done on. */
static DrawingsShownAll weight_keep_begin(Context &C)
{
  if (!op_arg_bool(C, "keep_animation")) {
    return {};
  }
  std::vector<uint64_t> ids;
  for (Layer *layer : weight_layers(C)) {
    /* (A frame-by-frame drawing has no keys to hold it.) */
    if (!layer->frame_by_frame) {
      ids.push_back(layer->id);
    }
  }
  return drawings_shown_capture_all(*C.document, ids);
}

static OpStatus weight_keep_end(Context &C, const DrawingsShownAll &kept, bool changed)
{
  if (!changed) {
    return OpStatus::Cancelled;
  }
  drawings_shown_keep_all(*C.document, kept);
  return OpStatus::Finished;
}

/* Layers whose points were just given weights get the Armature modifier that lets the bones move them, saying so once. */
static void weights_armature_add(const std::vector<Layer *> &layers)
{
  std::vector<std::string> added;
  for (Layer *layer : layers) {
    if (layer_armature_add(*layer)) {
      added.push_back(layer->name);
    }
  }
  if (!added.empty()) {
    report(ReportType::Info, "Weights added, with an Armature modifier on " +
                                 (added.size() == 1 ? added.front() : std::to_string(added.size()) + " layers"));
  }
}

static bool weight_poll(Context &C)
{
  return C.document && !weight_layers(C).empty();
}

static bool any_point_selected(const Layer &layer)
{
  return std::any_of(layer.drawing.points.begin(), layer.drawing.points.end(),
                     [](const MeshPoint &p) { return p.selected; });
}

/* The panel entry of the collection an operator names (`collection`, by name), or the active one; null for
 * All (and for none of that name on the panel). */
static BoneCollection *collection_arg(Context &C, Layer &armature)
{
  const std::string name = op_arg(C, "collection");
  return name.empty() ? bone_collection_find(armature, armature.active_collection)
                      : bone_collection_find_by_name(*C.document, armature, name);
}

/* The collection an operator names (on the panel or not), or the panel's active one; 0 for All or none. */
static uint64_t collection_arg_id(Context &C, const Layer &armature)
{
  const std::string name = op_arg(C, "collection");
  if (name.empty()) {
    return bone_collection_find(armature, armature.active_collection) ? armature.active_collection : 0;
  }
  const Collection *c = collection_find_by_name(*C.document, name);
  return c ? c->id : 0;
}

/* Puts `id` in or takes it out of a bone's or layer's collections: 1 when that changed them. */
static int collection_link(std::vector<uint64_t> &ids, uint64_t id, bool on)
{
  const bool has = std::find(ids.begin(), ids.end(), id) != ids.end();
  if (on == has) {
    return 0;
  }
  if (on) {
    ids.push_back(id);
  }
  else {
    std::erase(ids, id);
  }
  return 1;
}

/* A collection given to bones, or to drawings edited with bones, goes on their bone layer's panel too, so its
 * eye and star are there; bones hidden by it are deselected. */
static void collection_panels_ensure(Document &doc, Layer *armature, const std::vector<Layer *> &layers, uint64_t id,
                                     bool on)
{
  std::vector<Layer *> rigs;
  if (armature) {
    rigs.push_back(armature);
  }
  for (const Layer *l : layers) {
    if (l->edit_with_bones && l->type == LayerType::Vector) {
      if (Layer *rig = const_cast<Layer *>(layer_armature(doc, l->id))) {
        rigs.push_back(rig);
      }
    }
  }
  for (Layer *rig : rigs) {
    if (on) {
      bone_collection_ensure(*rig, id);
    }
    family_deselect_hidden(doc, *rig);
  }
}


/* Whether an operator means All: by name, or, named nothing, with All active. */
static bool all_arg(Context &C, const Layer &armature)
{
  const std::string name = op_arg(C, "collection");
  return name == BONE_COLLECTION_ALL || (name.empty() && !bone_collection_find(armature, armature.active_collection));
}

static bool in_collection(const std::vector<uint64_t> &ids, uint64_t id)
{
  return std::find(ids.begin(), ids.end(), id) != ids.end();
}

/* The settings of a constraint of `type` worth keeping in step with another's (Copy Constraints with
 * Drivers): Enabled and Influence, and those its type uses (the bone it aims at can't be driven). */
static std::vector<std::string> bone_constraint_driven_fields(BoneConstraintType type)
{
  std::vector<std::string> fields = {"enabled", "influence"};
  switch (type) {
    case BoneConstraintType::LimitAngle:
      fields.insert(fields.end(), {"min_angle", "max_angle"});
      break;
    case BoneConstraintType::MaintainVolume:
      fields.push_back("amount");
      break;
    case BoneConstraintType::CopyRotation:
      fields.insert(fields.end(), {"factor", "delay"});
      break;
    case BoneConstraintType::CopyLocation:
      fields.insert(fields.end(), {"factor", "delay", "head_tail"});
      break;
    case BoneConstraintType::CopyScale:
      fields.insert(fields.end(), {"power", "delay"});
      break;
    case BoneConstraintType::IKEnd:
      fields.insert(fields.end(), {"keep_angle", "soft"});
      break;
    case BoneConstraintType::IKBase:
    case BoneConstraintType::LimitShape:
      fields.insert(fields.end(), {"overlap", "softness"});
      break;
    case BoneConstraintType::Dynamics:
      fields.insert(fields.end(), {"weight", "wind_catch", "own_gravity", "own_wind", "gravity", "wind",
                                   "wind_direction", "wind_gusts", "wind_gust_speed", "wind_turbulence", "push_position",
                                   "push_rotation"});
      for (const char *spring : {"angle_spring.", "position_spring.", "scale_spring."}) {
        for (const char *f : {"enabled", "use_limit", "settle_speed", "bounce", "inertia", "stretch", "limit"}) {
          fields.push_back(std::string(spring) + f);
        }
      }
      for (const char *f : {"use_squash_limit", "squash_limit"}) {
        fields.push_back(std::string("scale_spring.") + f);
      }
      break;
    case BoneConstraintType::IndependentAngle:
    case BoneConstraintType::TrackTo:
    case BoneConstraintType::StretchTo:
    case BoneConstraintType::LookAt:
    case BoneConstraintType::FollowPoint:
      break;
  }
  return fields;
}

/* Parent Bone's Keep Animation: the frames worth keying when a layer's bone changes, so it shows where
 * it did. Every keyed frame (bar the setup) of what places it: its own and its groups' transforms, the
 * bone layer's and its groups', and every bone of the bone layer (they pose the old and the new bone); and
 * where any of those is keyed, the frames its drawing, or what is inside it, is posed on. */
static std::vector<int> parent_change_frames(Document &doc, const Layer &layer, const Layer &armature)
{
  std::set<int> frames;
  const auto add = [&](const auto &ch) {
    for (const auto &k : ch.keys) {
      if (k.frame != 0 || k.posed) {
        frames.insert(k.frame != 0 ? k.frame : FRAME_POSE);
      }
    }
  };
  for (const uint64_t id : {layer.id, armature.id}) {
    for (const Layer *l = layer_find(doc, id); l; l = layer_parent(doc, l->id)) {
      add(l->position_keys);
      add(l->rotation_keys);
      add(l->scale_keys);
    }
  }
  for (const Bone &b : armature.bones) {
    bone_posed_frames(doc, armature, b.id, frames);
  }
  if (!frames.empty()) {
    /* It moves, so the poses of what it holds are frames to show where they did too, those only its own points are keyed on. */
    const auto add_poses = [&](const auto &self, const Layer &l) -> void {
      for (const MeshPoint &p : l.drawing.points) {
        add(p.pos_keys);
      }
      for (const Curve &curve : l.drawing.curves) {
        for (const CurvePoint &cp : curve.points) {
          add(cp.handle_in_keys);
          add(cp.handle_out_keys);
        }
      }
      for (const Bone &b : l.bones) {
        add(b.position_keys);
        add(b.angle_keys);
        add(b.scale_keys);
      }
      for (const Layer &child : l.children) {
        add(child.position_keys);
        add(child.rotation_keys);
        add(child.scale_keys);
        self(self, child);
      }
    };
    add_poses(add_poses, layer);
  }
  return {frames.begin(), frames.end()};
}

/* A layer's position, rotation (degrees, the turn nearest `near`) and scale from its local transform
 * (translate * rotate * scale; a negative X scale kept as it was). */
static void local_from_transform(const Transform2D &local, float2 old_scale, float near, float2 *r_position,
                                 float *r_rotation, float2 *r_scale)
{
  const float sign = old_scale.x < 0.0f ? -1.0f : 1.0f;
  const float sx = std::sqrt(local.a * local.a + local.b * local.b) * sign;
  *r_position = {local.tx, local.ty};
  float rotation = std::atan2(local.b * sign, local.a * sign) * 180.0f / PI;
  rotation += 360.0f * std::round((near - rotation) / 360.0f);
  *r_rotation = rotation;
  *r_scale = {sx, std::abs(sx) > 1e-9f ? (local.a * local.d - local.b * local.c) / sx : old_scale.y};
}

/* Copy Bones and Paste Bones (Ctrl C and Ctrl V over the viewport on the setup frame): the picked bones themselves,
 * keys and all, to paste into any bone layer, here or in another file. The keys always go on the clipboard; Paste's
 * Keyframes says whether they come along. */
static constexpr const char *BONE_CLIPBOARD_KEY = "open_animate_bones";

/* The bone layer itself active (with a drawing in it active, Ctrl C and Ctrl V are the shapes'). */
static Layer *bone_layer_active(Context &C)
{
  const Layer *active = C.document ? document_active_layer(*C.document) : nullptr;
  return active && active->is_bone_layer() ? active_armature(C) : nullptr;
}

static bool bones_picked(const Layer &armature)
{
  return std::any_of(armature.bones.begin(), armature.bones.end(), [](const Bone &b) { return b.selected; });
}

/* Every layer a bone names by id: its custom shape and what its constraints name. */
template<typename F> static void bone_layers_each(Bone &bone, F &&f)
{
  f(bone.shape_layer);
  for (BoneConstraint &c : bone.constraints) {
    f(c.shape_layer);
    f(c.fit_layer);
    f(c.follow_layer);
  }
}

/* The copied bones on the clipboard: {"open_animate_bones": 1, "bones_document": a bone layer of them alone, each whose
 * parent wasn't copied a root where it rested, "parents": {bone: the parent it had, by name}, "names": {id: name}
 * of every bone in the bone layer copied from (what constraints aimed at)}; null when there are none. */
static nlohmann::ordered_json bones_clipboard(const nlohmann::ordered_json &root)
{
  if (root.is_discarded() || !root.is_object() || !root.contains(BONE_CLIPBOARD_KEY) ||
      !root.contains("bones_document"))
  {
    return nullptr;
  }
  return root;
}

static void bone_clipboard_register()
{
  using json = nlohmann::ordered_json;
  {
    OperatorType ot;
    ot.idname = "armature.copy";
    ot.name = "Copy Bones";
    ot.description = "Copy the selected bones with their keys (Ctrl C on the setup frame)";
    ot.flag = OPTYPE_REGISTER;
    ot.poll = [](Context &C) {
      const Layer *armature = bone_layer_active(C);
      return armature && C.document->frame_current == 0 && bones_picked(*armature);
    };
    ot.exec = [](Context &C) {
      /* Copied as the file keeps them, as Copy Layers does: on the mainline, the open action's keys away under its name,
       * and without what action bones add. */
      const uint64_t rig = active_armature(C)->id;
      Document mainline = *C.document;
      if (!mainline.action.empty()) {
        document_set_action(mainline, 0, "");
      }
      animation_strip_action_bones(mainline);
      Layer &armature = *layer_find(mainline, rig);
      json names = json::object(), parents = json::object();
      std::set<uint64_t> picked;
      for (const Bone &b : armature.bones) {
        names[std::to_string(b.id)] = b.name;
        if (b.selected) {
          picked.insert(b.id);
        }
      }
      /* Those whose parent is left behind (or is in a bone layer around this one): roots where they rest, with what hangs from
       * them, and the name of a parent here to hang from again if there is one. */
      for (Bone &b : armature.bones) {
        if (!b.selected || (b.outer_bone == 0 && (!b.parent || picked.count(b.parent)))) {
          continue;
        }
        if (b.parent) {
          parents[b.name] = names[std::to_string(b.parent)];
        }
        const BonesRestKeep kept(armature, b.id);
        b.parent = 0;
        b.connected = false;
        b.outer_layer = b.outer_bone = 0;
        b.outer_carried = false;
        b.outer_setup = b.outer_pose = b.outer_carry = b.outer_kept = Transform2D();
        kept.finish(armature, true);
      }
      Document mini;
      Layer holder = armature;
      holder.children.clear();
      holder.bones.clear();
      for (const Bone &b : armature.bones) {
        if (!b.selected) {
          continue;
        }
        Bone copy = b;
        bone_action_timing_drop(armature, copy);
        copy.outer_layer = copy.outer_bone = 0;
        copy.outer_carried = false;
        copy.swap_layer = copy.swap_bone = 0;
        holder.bones.push_back(std::move(copy));
      }
      mini.layers.push_back(std::move(holder));
      mini.collections = C.document->collections;
      mini.next_collection_id = C.document->next_collection_id;
      /* With them the points selected, as Copy Shapes copies them (Ctrl V into a drawing pastes those). */
      json root;
      if (shapes_copy_to_clipboard(C) > 0) {
        root = json::parse(clipboard_text(), nullptr, false);
      }
      if (!root.is_object()) {
        root = json::object();
      }
      root[BONE_CLIPBOARD_KEY] = 1;
      root["bones_document"] = json::parse(oanim_document_to_json(mini));
      root["parents"] = std::move(parents);
      root["names"] = std::move(names);
      /* The layers they name (a custom shape, a constraint's): in another file those ids are other layers'. */
      json layers = json::object();
      for (Bone &b : mini.layers.front().bones) {
        bone_layers_each(b, [&](uint64_t &id) {
          if (const Layer *l = id ? layer_find(mainline, id) : nullptr) {
            layers[std::to_string(id)] = l->name;
          }
        });
      }
      root["layers"] = std::move(layers);
      root["from"] = document_stamp();
      /* Their own actions, with the keys everything in the bone layer has in them, for Paste's Actions. */
      const std::vector<std::string> own = bones_own_actions(armature, picked);
      if (!own.empty()) {
        Document with;
        with.layers.push_back(bones_actions_source(mainline, armature, own));
        root["actions_document"] = json::parse(oanim_document_to_json(with));
        root["actions"] = own;
      }
      clipboard_text_set(root.dump());
      const size_t count = picked.size();
      report(ReportType::Info, "Copied " + std::to_string(count) + (count == 1 ? " bone" : " bones"));
      return OpStatus::Finished;
    };
    operators().add(std::move(ot));
  }
  {
    OperatorType ot;
    ot.idname = "armature.paste";
    ot.name = "Paste Bones";
    ot.description = "Paste copied bones into the active bone layer (Ctrl V on the setup frame)";
    ot.flag = OPTYPE_REGISTER | OPTYPE_UNDO;
    ot.poll = [](Context &C) {
      return bone_layer_active(C) && C.document->frame_current == 0 &&
             !bones_clipboard(json::parse(clipboard_text(), nullptr, false)).is_null();
    };
    ot.props = {op_bool_property("keyframes", "Keyframes",
                                 "Paste their keys too; off, they rest in their setup pose",
                                 "0"),
                op_bool_property("actions", "Actions",
                                 "Give them their own copies of the copied bones' actions",
                                 "0")};
    const auto paste = [](Context &C) {
      Document &doc = *C.document;
      const json root = bones_clipboard(json::parse(clipboard_text(), nullptr, false));
      Document mini;
      std::string error;
      if (root.is_null() || !oanim_document_from_json(root["bones_document"].dump(), mini, &error) || mini.layers.empty() ||
          !mini.layers.front().is_bone_layer() || mini.layers.front().bones.empty())
      {
        report(ReportType::Warning, "Copy bones first (Ctrl C over the viewport on the setup frame)");
        return OpStatus::Cancelled;
      }
      const Layer &from = mini.layers.front();
      Layer &armature = *active_armature(C);
      const bool keyframes = op_arg_bool(C, "keyframes");
      std::map<uint64_t, uint64_t> ids;
      for (const Bone &b : from.bones) {
        ids[b.id] = armature.next_bone_id++;
      }
      const json names = root.value("names", json::object());
      const json parents = root.value("parents", json::object());
      /* A bone it named: its copy, else the bone of that name here, else none. */
      const auto here = [&](uint64_t old) -> uint64_t {
        if (const auto it = ids.find(old); it != ids.end()) {
          return it->second;
        }
        const std::string name = names.value(std::to_string(old), std::string());
        const Bone *same = name.empty() ? nullptr : bone_find_by_name(armature, name);
        return same ? same->id : 0;
      };
      /* Copied in another file: the layers they name, by name. */
      const json layer_names = root.value("layers", json::object());
      const bool elsewhere = root.contains("from") && root["from"] != document_stamp();
      const auto layer_here = [&](uint64_t &id) {
        if (!id || !elsewhere) {
          return;
        }
        const std::string name = layer_names.value(std::to_string(id), std::string());
        const Layer *same = layer_find(doc, id);
        if (same && same->name == name) {
          return;
        }
        id = 0;
        for (const Layer *l : document_layers_flat(doc)) {
          if (id == 0 && !name.empty() && l->name == name) {
            id = l->id;
          }
        }
      };
      const std::set<std::string> actions(armature.actions.begin(), armature.actions.end());
      for (Bone &b : armature.bones) {
        bone_select(b, false);
      }
      uint64_t first = 0;
      std::map<uint64_t, uint64_t> hang;
      for (const Bone &b : from.bones) {
        Bone copy = b;
        copy.id = ids[b.id];
        copy.name = armature_unique_bone_name(armature, b.name);
        if (copy.parent) {
          copy.parent = here(copy.parent);
        }
        else if (const std::string name = parents.value(b.name, std::string()); !name.empty()) {
          if (const Bone *parent = bone_find_by_name(armature, name)) {
            hang[copy.id] = parent->id;
          }
        }
        for (BoneConstraint &c : copy.constraints) {
          c.target = c.target ? here(c.target) : 0;
          constraint_pin_map(c, here);
        }
        copy.controller_knob_parent = copy.controller_knob_parent ? here(copy.controller_knob_parent) : 0;
        /* An action has one controller: the copy isn't its sides', nor its rows'. */
        copy.controller_actions = {};
        copy.controller_keys = {};
        copy.drive_actions = {};
        /* Collections by name. */
        std::vector<uint64_t> collections;
        for (const uint64_t id : copy.collections) {
          const Collection *was = collection_find(mini, id);
          if (const Collection *now = was ? collection_find_by_name(doc, was->name) : nullptr) {
            collections.push_back(now->id);
          }
        }
        copy.collections = std::move(collections);
        bone_layers_each(copy, layer_here);
        if (copy.shape_layer && !layer_find(doc, copy.shape_layer)) {
          copy.shape_layer = 0;
        }
        if (!keyframes) {
          bone_strip_keys(copy);
        }
        else {
          /* Only the actions this bone layer has. */
          Layer holder;
          holder.bones.push_back(std::move(copy));
          layer_actions_rename(holder, [&](const std::string &name) -> std::optional<std::string> {
            return actions.count(name) ? std::optional<std::string>(name) : std::nullopt;
          });
          copy = std::move(holder.bones.front());
        }
        bone_select(copy, true);
        first = first ? first : copy.id;
        armature.bones.push_back(std::move(copy));
      }
      /* From their old parents again, staying where they rest with all that hangs from them. */
      for (const auto &[id, parent] : hang) {
        const BonesRestKeep kept(armature, id);
        bone_find(armature, id)->parent = parent;
        kept.finish(armature, true);
      }
      armature.active_bone = first;
      if (op_arg_bool(C, "actions") && root.contains("actions_document")) {
        Document with;
        if (oanim_document_from_json(root["actions_document"].dump(), with, &error) && !with.layers.empty()) {
          std::vector<std::string> own;
          for (const json &name : root.value("actions", json::array())) {
            if (name.is_string()) {
              own.push_back(name.get<std::string>());
            }
          }
          bones_actions_copy(doc, armature, with.layers.front(), ids, own);
        }
      }
      const size_t count = from.bones.size();
      report(ReportType::Info, "Pasted " + std::to_string(count) + (count == 1 ? " bone" : " bones"));
      return OpStatus::Finished;
    };
    /* On the mainline, where the copies' own keys belong. */
    ot.exec = [paste](Context &C) { return on_mainline_while(*C.document, [&] { return paste(C); }); };
    operators().add(std::move(ot));
  }
}

/* --- Move to Bone Group (P with bones picked): bones into another bone layer of the same rig ----------------------- */

const Layer *armature_root(const Document &doc, const Layer &armature)
{
  const Layer *root = &armature;
  while (const Layer *around = layer_armature(doc, root->id)) {
    root = around;
  }
  return root;
}

/* Bone `bone` of bone layer `of` as it rests, in bone layer `in`'s space: an outer parent's frame. */
static Transform2D bone_setup_in(const Document &doc, uint64_t in, uint64_t of, uint64_t bone)
{
  const Layer *outer = layer_find(doc, of);
  if (!outer) {
    return Transform2D();
  }
  const std::vector<BonePose> poses = armature_pose(*outer);
  const BonePose *p = bone_pose_find(poses, bone);
  return p ? layer_setup_relative_transform(doc, in, of) * p->setup : Transform2D();
}

static std::string names_joined(const std::vector<std::string> &names)
{
  std::string text;
  for (const std::string &n : names) {
    text += (text.empty() ? "" : ", ") + n;
  }
  return text;
}

static OpStatus move_to_group(Context &C)
{
  Document &doc = *C.document;
  if (!on_setup_frame(C)) {
    return OpStatus::Cancelled;
  }
  if (!doc.action.empty()) {
    report_banner(ReportType::Warning, "Leave the action to move bones to another bone group");
    return OpStatus::Cancelled;
  }
  Layer *source = active_armature(C);
  if (!source) {
    return OpStatus::Cancelled;
  }
  const uint64_t source_id = source->id;
  /* The picked bones and, unless Selected Only, every bone hanging from them. */
  std::set<uint64_t> moved;
  for (const Bone &b : source->bones) {
    if (b.selected) {
      moved.insert(b.id);
    }
  }
  if (moved.empty()) {
    report(ReportType::Warning, "Select bones to move");
    return OpStatus::Cancelled;
  }
  if (!op_arg_bool(C, "selected_only")) {
    for (bool grew = true; grew;) {
      grew = false;
      for (const Bone &b : source->bones) {
        if (b.parent && moved.count(b.parent) && moved.insert(b.id).second) {
          grew = true;
        }
      }
    }
  }
  const auto name_of = [&](uint64_t id) {
    const Bone *b = bone_find(*source, id);
    return b ? b->name : std::string("?");
  };
  const auto refuse = [](const std::string &why) {
    report(ReportType::Warning, why);
    return OpStatus::Cancelled;
  };

  /* Where they go: a bone layer of the same rig, or (NEW) a new one inside this one. */
  const std::string target_arg = op_arg(C, "target");
  const bool make_new = target_arg == "NEW";
  const Layer *root = armature_root(doc, *source);
  const Layer *target = make_new ? nullptr : layer_by_name_or_id(doc, target_arg);
  if (!make_new) {
    if (!target || !target->is_bone_layer()) {
      return refuse("\"" + target_arg + "\" isn't a bone group");
    }
    if (target->id == source_id) {
      return refuse("The bones are in " + target->name + " already");
    }
    if (armature_root(doc, *target) != root) {
      return refuse("Bones stay inside " + root->name + ": " + target->name + " is outside it");
    }
  }
  const auto inside_target = [&](uint64_t layer) {
    return !make_new && (layer == target->id || layer_inside(doc, layer, target->id));
  };
  /* Below the source: the target, or the new bone layer made there. */
  const bool target_below = make_new || layer_inside(doc, target->id, source_id);

  /* What can't come apart. Their own actions (a knob's sides, turns, fixes) are this bone layer's. */
  if (const std::vector<std::string> own = bones_own_actions(*source, moved); !own.empty()) {
    return refuse("Bones with actions of their own stay in their bone group (" + names_joined(own) + ")");
  }
  for (const Bone &b : source->bones) {
    std::vector<uint64_t> tied;
    for (const BoneConstraint &c : b.constraints) {
      tied.push_back(c.target);
    }
    tied.push_back(b.controller_knob_parent);
    for (const uint64_t other : tied) {
      if (other && bone_find(*source, other) && moved.count(other) != moved.count(b.id)) {
        return refuse(b.name + " is tied to " + name_of(other) + " (a constraint or Knob Parent): move them together");
      }
    }
  }
  /* A bone they hang from in the target, given: it mustn't hang from them itself. */
  uint64_t parent_id = 0;
  if (const std::string parent_arg = op_arg(C, "parent"); !parent_arg.empty() && target) {
    const std::optional<uint64_t> only = id_from_text(parent_arg);
    const Bone *p = only ? bone_find(*target, *only) : bone_find_by_name(*target, parent_arg);
    if (!p && !only) {
      p = bone_find(*target, std::strtoull(parent_arg.c_str(), nullptr, 10));
    }
    if (!p) {
      return refuse("No bone \"" + parent_arg + "\" in " + target->name);
    }
    for (const Bone *up = p; up; up = up->parent ? bone_find(*target, up->parent) : nullptr) {
      if (up->outer_layer == source_id && moved.count(up->outer_bone)) {
        return refuse(p->name + " hangs from " + name_of(up->outer_bone) + ", which is moving");
      }
    }
    parent_id = p->id;
  }
  /* Drawings bound to them (weights, Parent Bone) go along; one bound to bones that stay too can't. */
  std::vector<Layer *> below;
  layers_below(*source, below);
  std::set<uint64_t> uses_moved, uses_kept;
  for (const Layer *l : below) {
    if (layer_armature(doc, l->id) != source) {
      continue;
    }
    /* What moves it: a group's Parent Bone above it moves it with the group; its own Parent Bone wins over its points'
     * weights (old ones left there move nothing, so they tie it to nothing). */
    if (const Layer *group = layer_binding_group(doc, l->id); group && group->id != l->id) {
      continue;
    }
    const auto use = [&](uint64_t bone) {
      if (bone && bone_find(*source, bone)) {
        (moved.count(bone) ? uses_moved : uses_kept).insert(l->id);
      }
    };
    use(l->parent_bone);
    if (l->parent_bone && bone_find(*source, l->parent_bone) && !(l->is_reference() && l->reference.match_original)) {
      continue;
    }
    const auto weights_use = [&](const VectorDrawing &drawing) {
      for (const MeshPoint &p : drawing.points) {
        for (const BoneWeight &w : p.weights) {
          use(w.bone);
        }
      }
    };
    weights_use(l->drawing);
    for (const FrameDrawing &d : l->frame_drawings) {
      if (d.vector && d.id != l->frame_loaded) {
        weights_use(*d.vector);
      }
    }
    for (const auto &[point, weights] : l->reference.weights) {
      for (const BoneWeight &w : weights) {
        use(w.bone);
      }
    }
  }
  /* The outermost of them, each with what is inside it: in a group or switch holding nothing else (nothing that stays,
   * nothing unbound, no bone group), the group, so a switch keeps its drawings and a group its masks. */
  const auto only_moving = [&](const Layer *group) {
    std::vector<Layer *> inside;
    layers_below(*const_cast<Layer *>(group), inside);
    return std::all_of(inside.begin(), inside.end(), [&](const Layer *d) {
      if (d->is_bone_layer() || uses_kept.count(d->id)) {
        return false;
      }
      if (d->is_group() || uses_moved.count(d->id)) {
        return true;
      }
      /* Moved by a group inside that follows them. */
      const Layer *by = layer_binding_group(doc, d->id);
      return by && uses_moved.count(by->id) > 0;
    });
  };
  std::vector<uint64_t> carried;
  std::map<uint64_t, Transform2D> carried_rest, carried_place;
  for (const Layer *bound : below) {
    if (!uses_moved.count(bound->id)) {
      continue;
    }
    const Layer *l = bound;
    for (const Layer *up = layer_parent(doc, l->id); up && up->id != source_id && only_moving(up);
         up = layer_parent(doc, up->id))
    {
      l = up;
    }
    if (std::any_of(carried.begin(), carried.end(),
                    [&](uint64_t c) { return c == l->id || layer_inside(doc, l->id, c); }))
    {
      continue;
    }
    /* Out of a switch on its own, the switch would lose a drawing it switches to. */
    for (const Layer *up = layer_parent(doc, l->id); up && up->id != source_id; up = layer_parent(doc, up->id)) {
      if (up->is_switch()) {
        return refuse(l->name + " is one of " + up->name + "'s drawings, which don't all follow the moving bones: it "
                                "can't leave the switch on its own");
      }
    }
    std::vector<Layer *> inside{const_cast<Layer *>(l)};
    layers_below(*const_cast<Layer *>(l), inside);
    for (const Layer *d : inside) {
      if (d->is_bone_layer()) {
        return refuse(d->name + " (a bone group) follows a bone that's moving");
      }
      if (uses_kept.count(d->id)) {
        return refuse(d == l ? l->name + " is bound to bones that move and bones that stay"
                             : d->name + " is bound to bones that stay, inside " + l->name + ", which goes with the bones");
      }
      if (d->has_drawing() && !d->is_reference()) {
        carried_rest[d->id] = layer_setup_relative_transform(doc, source_id, d->id);
      }
    }
    if (!make_new && (l->id == target->id || layer_inside(doc, target->id, l->id))) {
      return refuse(target->name + " is inside " + l->name + ", which goes with the bones");
    }
    carried_place[l->id] = layer_setup_relative_transform(doc, source_id, l->id);
    carried.push_back(l->id);
  }
  /* Bones elsewhere hanging from them must still reach them. */
  for (const Layer *l : document_layers_flat(doc)) {
    if (!l->is_bone_layer() || l->id == source_id) {
      continue;
    }
    for (const Bone &b : l->bones) {
      if (b.outer_layer == source_id && moved.count(b.outer_bone) && !inside_target(l->id)) {
        return refuse(b.name + " in " + l->name + " hangs from " + name_of(b.outer_bone) + ", which wouldn't be around it");
      }
    }
  }
  /* Keys of actions the target has no part in are left out. */
  std::set<std::string> keep_actions;
  for (const Layer *owner : action_owners(doc, make_new ? source_id : target->id)) {
    keep_actions.insert(owner->actions.begin(), owner->actions.end());
  }

  /* Where everything rests now. */
  const std::vector<BonePose> source_poses = armature_pose(*source);
  /* Where each bone placed rests (target space), and how big its frame is there (its length and keys are in its
   * parent's frame, which carries the scale of the bone layers around it). */
  std::map<uint64_t, std::pair<float2, float2>> rest_at;
  std::map<uint64_t, Transform2D> hung_at;
  if (target) {
    const std::vector<BonePose> target_poses = armature_pose(*target);
    for (const Bone &b : target->bones) {
      if (b.outer_layer == source_id && moved.count(b.outer_bone)) {
        const BonePose *p = bone_pose_find(target_poses, b.id);
        rest_at[b.id] = {p->setup_head, p->setup_tail};
        hung_at[b.id] = frame_hung(b, p->setup);
      }
    }
  }

  /* A new bone layer, inside this one at the top. */
  uint64_t target_id = target ? target->id : 0;
  if (make_new) {
    Layer &added = document_add_layer(doc, LayerType::Bone, "");
    added.clip_to_below = false;
    target_id = added.id;
    document_reparent_layer(doc, target_id, source_id, 0);
  }
  source = layer_find(doc, source_id);
  Layer *into = layer_find(doc, target_id);
  /* Source space to target space, as they rest. */
  const Transform2D to_target = layer_setup_relative_transform(doc, target_id, source_id);
  const float size = frame_size(to_target);
  const float2 x_axis = to_target.apply_vector({1.0f, 0.0f});
  const float turn = std::atan2(x_axis.y, x_axis.x);

  std::map<uint64_t, uint64_t> ids;
  std::map<std::string, std::string> renamed;
  for (const Bone &b : source->bones) {
    if (moved.count(b.id)) {
      ids[b.id] = into->next_bone_id++;
    }
  }
  for (Bone &b : into->bones) {
    bone_select(b, false);
    if (b.outer_layer == source_id && ids.count(b.outer_bone)) {
      /* It hung from one of them across the bone layers: now its parent here. */
      b.parent = ids[b.outer_bone];
      b.outer_layer = b.outer_bone = 0;
      b.outer_setup = b.outer_pose = Transform2D();
      b.connected = false;
    }
  }
  std::set<std::string> dropped;
  std::vector<std::string> let_go;
  uint64_t first = 0;
  for (const Bone &b : source->bones) {
    if (!moved.count(b.id)) {
      continue;
    }
    Bone copy = b;
    copy.id = ids[b.id];
    copy.name = armature_unique_bone_name(*into, b.name);
    renamed[b.name] = copy.name;
    copy.outer_carried = false;
    if (moved.count(b.parent)) {
      copy.parent = ids[b.parent];
    }
    else {
      /* It leaves its parent: under the bone given, else hanging across from where it was, else a root. */
      copy.parent = 0;
      copy.connected = false;
      copy.outer_layer = copy.outer_bone = 0;
      copy.outer_setup = copy.outer_pose = Transform2D();
      if (parent_id) {
        copy.parent = parent_id;
      }
      else if (b.parent && target_below) {
        copy.outer_layer = source_id;
        copy.outer_bone = b.parent;
      }
      else if (!b.parent && b.outer_layer == target_id) {
        copy.parent = b.outer_bone;
      }
      else if (!b.parent && b.outer_layer && layer_inside(doc, target_id, b.outer_layer)) {
        copy.outer_layer = b.outer_layer;
        copy.outer_bone = b.outer_bone;
      }
      if ((b.parent || b.outer_bone) && !copy.parent && !copy.outer_bone) {
        let_go.push_back(copy.name);
      }
    }
    for (BoneConstraint &c : copy.constraints) {
      if (ids.count(c.target)) {
        c.target = ids[c.target];
      }
      constraint_pin_map(c, [&](uint64_t id) { return ids.count(id) ? ids[id] : id; });
    }
    if (ids.count(copy.controller_knob_parent)) {
      copy.controller_knob_parent = ids[copy.controller_knob_parent];
    }
    for (const uint64_t collection : copy.collections) {
      if (collection_find(doc, collection) && !bone_collection_find(*into, collection)) {
        bone_collection_add(*into, collection);
      }
    }
    /* Sizes in the target's units. */
    if (std::fabs(size - 1.0f) > 1e-6f) {
      copy.depth *= size;
      copy.controller_frame_size *= size;
    }
    if (bone_is_controller(copy)) {
      copy.controller_box_angle += turn;
    }
    Layer holder;
    holder.bones.push_back(std::move(copy));
    layer_actions_rename(holder, [&](const std::string &name) -> std::optional<std::string> {
      if (keep_actions.count(name)) {
        return name;
      }
      dropped.insert(name);
      return std::nullopt;
    });
    copy = std::move(holder.bones.front());
    const BonePose *p = bone_pose_find(source_poses, b.id);
    rest_at[copy.id] = {to_target.apply(p->setup_head), to_target.apply(p->setup_tail)};
    hung_at[copy.id] = to_target * frame_hung(b, p->setup);
    bone_select(copy, true);
    if (!first || b.id == source->active_bone) {
      first = copy.id;
    }
    into->bones.push_back(std::move(copy));
  }
  /* Each where it rested, parents first. */
  for (bool placed = true; placed && !rest_at.empty();) {
    placed = false;
    const std::vector<BonePose> poses = armature_pose(*into);
    std::set<uint64_t> now;
    for (Bone &b : into->bones) {
      const auto it = rest_at.find(b.id);
      if (it == rest_at.end() || (b.parent && (rest_at.count(b.parent) || now.count(b.parent)))) {
        continue;
      }
      Transform2D frame;
      if (b.parent) {
        const BonePose *pp = bone_pose_find(poses, b.parent);
        frame = pp ? pp->setup : Transform2D();
      }
      else if (b.outer_bone) {
        frame = bone_setup_in(doc, target_id, b.outer_layer, b.outer_bone);
        b.outer_setup = b.outer_pose = frame;
      }
      bone_place_kept(b, frame, it->second.first, it->second.second, hung_at[b.id]);
      b.setup_position = b.position;
      b.setup_angle = b.angle;
      rest_at.erase(it);
      now.insert(b.id);
      placed = true;
    }
  }
  into->active_bone = first;

  /* Bones left behind under them (Selected Only) hang from the nearest that stays, where they rest. */
  for (Bone &b : source->bones) {
    if (moved.count(b.id) || !moved.count(b.parent)) {
      continue;
    }
    uint64_t parent = b.parent;
    const Bone *top = nullptr;
    while (parent && moved.count(parent)) {
      top = bone_find(*source, parent);
      parent = top ? top->parent : 0;
    }
    Transform2D frame;
    b.outer_layer = b.outer_bone = 0;
    b.outer_setup = b.outer_pose = Transform2D();
    const BonePose *pp = parent ? bone_pose_find(source_poses, parent) : nullptr;
    if (pp) {
      frame = pp->setup;
    }
    if (top) {
      /* (Onto a controller as that one hung from it.) */
      b.follow_knob = top->follow_knob;
    }
    if (!pp && top && top->outer_bone) {
      b.outer_layer = top->outer_layer;
      b.outer_bone = top->outer_bone;
      frame = b.outer_setup = b.outer_pose = bone_setup_in(doc, source_id, b.outer_layer, b.outer_bone);
    }
    const BonePose *self = bone_pose_find(source_poses, b.id);
    bone_place_kept(b, frame, self->setup_head, self->setup_tail, frame_hung(b, self->setup));
    b.setup_position = b.position;
    b.setup_angle = b.angle;
    b.parent = parent;
    b.connected = false;
  }
  std::erase_if(source->bones, [&](const Bone &b) { return moved.count(b.id) > 0; });
  if (moved.count(source->active_bone)) {
    source->active_bone = 0;
  }

  /* What named them elsewhere: swaps, bones hanging from them in bone layers inside the target, drivers. */
  for (const Layer *seen : document_layers_flat(doc)) {
    Layer *l = layer_find(doc, seen->id);
    if (!l->is_bone_layer()) {
      continue;
    }
    for (Bone &b : l->bones) {
      if (b.swap_layer == source_id && ids.count(b.swap_bone)) {
        b.swap_layer = target_id;
        b.swap_bone = ids[b.swap_bone];
      }
      if (l->id != target_id && b.outer_layer == source_id && ids.count(b.outer_bone)) {
        bone_outer_parent_set(doc, *l, b, *layer_find(doc, target_id), ids[b.outer_bone], b.follow_knob);
      }
    }
  }
  const auto driver_ref = [&](DriverRef &r) {
    if (r.layer != source_id) {
      return;
    }
    for (const auto &[was, now] : renamed) {
      const std::string prefix = "bones[\"" + was + "\"]";
      if (r.path.rfind(prefix, 0) == 0) {
        r.layer = target_id;
        r.path = "bones[\"" + now + "\"]" + r.path.substr(prefix.size());
        r.bone = 0;
        return;
      }
    }
  };
  for (Driver &d : doc.drivers) {
    driver_ref(d.target);
    for (DriverVar &v : d.vars) {
      driver_ref(v.source);
    }
  }

  /* The drawings bound only to them, into the target at the top, looking as they did. */
  for (const uint64_t id : carried) {
    int index = 0;
    std::vector<Layer> *container = layer_container(doc, id, &index);
    Layer moving = std::move((*container)[size_t(index)]);
    container->erase(container->begin() + index);
    layer_bones_rebind(moving, ids);
    Layer *t = layer_find(doc, target_id);
    t->children.insert(t->children.begin(), std::move(moving));
  }
  /* Where the new place differs from the old by a turn, an even scale and a move, the layer's own place takes it, keys
   * and all, so it looks as it did on every frame (carried into its points instead, a keyed place of its own went
   * off on its keys' frames, its keys meant in the old place). Any other change goes into its points. */
  for (const uint64_t id : carried) {
    Layer *l = layer_find(doc, id);
    const Transform2D by = to_target * carried_place[id] * layer_setup_relative_transform(doc, target_id, id).inverted();
    const float det = by.a * by.d - by.b * by.c, s = std::sqrt(std::fabs(det));
    /* Turned over (one of the two flipped), it turns and skews the other way; what is in it is turned over below, or where
     * that isn't points its own size is. */
    const float over = det < 0.0f ? -1.0f : 1.0f;
    if (s <= 1e-6f || std::fabs(by.a * over - by.d) > 1e-5f * s || std::fabs(by.b * over + by.c) > 1e-5f * s) {
      continue;
    }
    const float degrees = std::atan2(by.b * over, by.a * over) * 180.0f / float(std::numbers::pi);
    const float2 sizes(over < 0.0f && !carried_rest.count(id) ? -s : s, s);
    const auto each = [](auto &ch, auto &value, auto &&f) {
      value = f(value);
      for (auto &k : ch.keys) {
        k.value = f(k.value);
        if (k.posed) {
          k.rest = f(k.rest);
        }
      }
      for (auto &[name, keys] : ch.actions.writable()) {
        for (auto &k : keys) {
          k.value = f(k.value);
        }
      }
    };
    each(l->position_keys, l->position, [&](float2 p) { return by.apply(p); });
    const auto path_turn = [&](Key<float2> &k) { key_path_shape_map(k, [&](float2 &v) { v = by.apply_vector(v); }); };
    std::for_each(l->position_keys.keys.begin(), l->position_keys.keys.end(), path_turn);
    for (auto &[name, keys] : l->position_keys.actions.writable()) {
      std::for_each(keys.begin(), keys.end(), path_turn);
    }
    each(l->rotation_keys, l->rotation, [&](float r) { return r * over + degrees; });
    each(l->scale_keys, l->scale, [&](float2 v) { return float2(v.x * sizes.x, v.y * sizes.y); });
    if (over < 0.0f) {
      each(l->shear_keys, l->shear, [](float2 v) { return float2(-v.x, -v.y); });
    }
  }
  for (const auto &[id, was] : carried_rest) {
    const Transform2D carry = layer_setup_relative_transform(doc, target_id, id).inverted() * to_target * was;
    if (std::fabs(carry.a - 1.0f) + std::fabs(carry.b) + std::fabs(carry.c) + std::fabs(carry.d - 1.0f) +
            std::fabs(carry.tx) + std::fabs(carry.ty) > 1e-6f)
    {
      Layer *l = layer_find(doc, id);
      frame_drawings_each_shown(*l, [&] { piece_transform(l->drawing, carry); });
    }
  }

  if (C.wm) {
    std::vector<uint64_t> &recent = C.wm->move_to_group_recent;
    std::erase(recent, target_id);
    recent.insert(recent.begin(), target_id);
    if (recent.size() > 8) {
      recent.resize(8);
    }
  }
  Layer *t = layer_find(doc, target_id);
  doc.active_layer = target_id;
  t->selected = false;
  document_sync_armature_modifiers(doc);
  animation_evaluate(doc, doc.frame_current);
  const size_t count = moved.size();
  std::string text = "Moved " + std::to_string(count) + (count == 1 ? " bone" : " bones") + " into " + t->name;
  if (!let_go.empty()) {
    text += "; " + names_joined(let_go) + (let_go.size() == 1 ? " has no parent there (it" : " have no parent there (they") +
            " can only hang from a bone of " + t->name + " or of a bone group around it)";
  }
  if (!dropped.empty()) {
    text += "; their keys in " + names_joined(std::vector<std::string>(dropped.begin(), dropped.end())) +
            " were left out (" + t->name + " has no part in " + (dropped.size() == 1 ? "it)" : "them)");
  }
  report(dropped.empty() ? ReportType::Info : ReportType::Warning, text);
  return OpStatus::Finished;
}

/* Whether the drawing's points are animated, on any timeline: an action's keys as well as the one open. */
static bool layer_points_keyed(const Layer &layer)
{
  const auto keyed = [](const auto &ch) { return ch.animated() || !ch.actions.empty(); };
  for (const MeshPoint &p : layer.drawing.points) {
    if (keyed(p.pos_keys)) {
      return true;
    }
  }
  for (const Curve &curve : layer.drawing.curves) {
    for (const CurvePoint &cp : curve.points) {
      if (keyed(cp.handle_in_keys) || keyed(cp.handle_out_keys)) {
        return true;
      }
    }
  }
  return false;
}

/* Whether the layer itself moves, turns or changes size in the open timeline. */
static bool layer_moves(const Layer &layer)
{
  const auto after_start = [](const auto &ch) { return !ch.keys.empty() && ch.keys.back().frame != 0; };
  return after_start(layer.position_keys) || after_start(layer.rotation_keys) || after_start(layer.scale_keys) ||
         after_start(layer.shear_keys);
}

/* What an applied Boolean took in: a target, its fills and lines; and what was said of applying it. */
struct BooleanTaken {
  MergeTarget target;
  bool fill, line;
  std::vector<std::string> said = {};
};

/* Its own part: the targets as they are. (`own`: the one asked for, not a target's of it.) */
static OpStatus boolean_apply_one(Context &C, Layer &layer, int index, bool own, std::vector<BooleanTaken> &r_taken)
{
  Document &doc = *C.document;
  const Modifier m = layer.modifiers[size_t(index)];
  for (const MergeTarget &t : m.merge_targets) {
    if (const Layer *target = layer_find(doc, t.layer); target && target->frame_by_frame && target->id != layer.id) {
      report(ReportType::Warning, target->name + " is Frame by Frame: a Boolean that changes with its drawings "
                                                 "can't be applied");
      return OpStatus::Cancelled;
    }
  }
  /* The setup drawings, where the layers are. */
  std::vector<VectorDrawing> drawings;
  const std::vector<MergeSource> sources = merge_sources(doc, layer, m, false, true, drawings);
  /* What the others give, as merge_mark_taken has it: a layer of fills takes the fills, one of lines the lines. */
  const auto takes = [&](const VectorDrawing &drawing) {
    const auto look = std::find_if(drawing.shapes.begin(), drawing.shapes.end(), [&](const Shape &s) {
      return !s.hidden && merge_takes_shape(drawing, s, m.merge_shapes);
    });
    return look != drawing.shapes.end() ? std::pair{look->has_fill, look->has_outline} : std::pair{false, false};
  };
  bool takes_fill = false, takes_line = false;
  frame_drawings_each_shown(layer, [&] {
    const auto [fill, line] = takes(layer.drawing);
    takes_fill = takes_fill || fill;
    takes_line = takes_line || line;
  });
  /* Taken in by some of its drawings alone, a target's fill or line would be gone from the frames of the others. */
  if (const Layer *owner = layer.frame_by_frame ? frames_owner(std::as_const(doc), layer.id) : nullptr;
      owner && (takes_fill || takes_line))
  {
    const std::vector<FrameBlock> blocks = frame_blocks(*owner);
    /* (Frames showing none of them too; not frame 0, which is seldom drawn on and never played.) */
    int next = 1;
    const bool gaps = std::any_of(blocks.begin(), blocks.end(), [&](const FrameBlock &block) {
      return block.start > std::exchange(next, block.end);
    });
    if (gaps || next != INT_MAX || std::any_of(blocks.begin(), blocks.end(), [&](const FrameBlock &block) {
          const VectorDrawing *art = frame_artwork(layer, block.drawing);
          return takes(art ? *art : VectorDrawing()) != std::pair{takes_fill, takes_line};
        }))
    {
      report(ReportType::Warning, "The Boolean can't be applied: on some of " + layer.name + "'s frames there is no "
                                  "closed shape with a " + (takes_fill && takes_line ? "fill and a line" :
                                                            takes_fill ? "fill" : "line") +
                                      ", and what it adds would be gone from them");
      return OpStatus::Cancelled;
    }
  }
  bool merged = false;
  const Layer before = layer;
  frame_drawings_each_shown(layer, [&] {
    merged = drawing_merge_apply(layer.drawing, m.merge_shapes, sources) || merged;
  });
  if (!merged) {
    /* (The targets' copies may be in it already.) */
    layer = before;
    const bool any = std::any_of(sources.begin(), sources.end(), [](const MergeSource &source) {
      const std::vector<Shape> &shapes = source.drawing->shapes;
      return std::any_of(shapes.begin(), shapes.end(), [&](const Shape &s) {
        return !s.hidden && s.shown && merge_takes_shape(*source.drawing, s, source.shapes);
      });
    });
    report(ReportType::Warning,
           !takes_fill && !takes_line ? "The layer has no shape going all the way round to merge into" :
           !any ? "None of the Boolean's targets has a shape showing to merge" :
                  "The Boolean leaves nothing of the shape: delete the shape or hide the layer instead");
    return OpStatus::Cancelled;
  }
  /* Targets that drew lines of their own (Use Parent Line off): baked in, their edges take the layer's, as an
   * applied sub shape's do. (A layer without a line leaves the target its own.) */
  std::string own_lines;
  int own_count = 0;
  for (const MergeTarget &t : m.merge_targets) {
    const Layer *target = t.use_parent_line ? nullptr : layer_find(doc, t.layer);
    if (!target || target->type != LayerType::Vector || !merge_target_acts(doc, t)) {
      continue;
    }
    const std::vector<Shape> &shapes = target->drawing.shapes;
    if (std::any_of(shapes.begin(), shapes.end(), [&](const Shape &s) {
          return s.has_outline && merge_takes_shape(target->drawing, s, t.shapes);
        }))
    {
      own_lines += (own_count++ > 0 ? ", " : "") + target->name;
    }
  }
  /* The shapes it took in leave their layers once all is applied (boolean_taken_leave). A hidden target's own Boolean took
   * nothing off the picture: what it uses goes on showing where it is. */
  const size_t taken_before = r_taken.size();
  for (const MergeTarget &t : m.merge_targets) {
    const Layer *target = layer_find(doc, t.layer);
    if (target && target->id != layer.id && target->type == LayerType::Vector && merge_target_acts(doc, t) &&
        (own || layer_shown_in_document(doc, layer.id)))
    {
      r_taken.push_back({t, takes_fill, takes_line});
    }
  }
  layer.modifiers.erase(layer.modifiers.begin() + index);
  bool moves = layer_points_keyed(layer);
  for (const MergeTarget &t : m.merge_targets) {
    const Layer *target = layer_find(doc, t.layer);
    moves = moves || (target && (layer_points_keyed(*target) || layer_moves(*target)));
  }
  std::vector<std::string> said;
  if (moves) {
    said.push_back("Applied as on frame 0: the frames where the layers move may look different now");
  }
  if (own_count > 0) {
    const std::string lines = "Applied: " + own_lines + (own_count == 1 ? "'s own line" : "'s own lines");
    said.push_back(takes_line ? lines + " went, the edges take the parent's line" :
                                lines + (own_count == 1 ? " stays in its layer" : " stay in their layers") +
                                    ": where that is below, the fill covers part of it");
  }
  for (const std::string &text : said) {
    report(ReportType::Warning, text);
  }
  if (r_taken.size() > taken_before) {
    r_taken.back().said = std::move(said);
  }
  C.undo_name = "Apply Boolean";
  return OpStatus::Finished;
}

/* The shapes applied Booleans took in leave their layers (their points and curves stay), but for the fill or line a Boolean
 * didn't take, which goes on showing there. Last of all: one shape can be used by several of the Booleans applied. One that
 * another Boolean still uses stays for it, with the fill and line that one draws in its place (hidden there by it). */
static void boolean_taken_leave(Document &doc, const std::vector<BooleanTaken> &taken)
{
  std::map<std::string, std::string> stays;
  for (const BooleanTaken &t : taken) {
    VectorDrawing &d = layer_find(doc, t.target.layer)->drawing;
    std::set<uint64_t> gone;
    for (Shape &s : d.shapes) {
      if (!merge_takes_shape(d, s, t.target.shapes)) {
        continue;
      }
      const Layer &from = *layer_find(doc, t.target.layer);
      const MergeUse use = merge_shape_use(doc, from, s);
      if (use.used) {
        stays[from.name] = use.by;
      }
      s.has_fill = s.has_fill && (!t.fill || use.fill);
      s.has_outline = s.has_outline && (!t.line || use.line);
      if (!s.has_fill && !s.has_outline && !use.used) {
        /* (Its sub shapes with it.) */
        for (const int member : shape_tree_members(d, int(&s - d.shapes.data()))) {
          gone.insert(d.shapes[size_t(member)].id);
        }
      }
    }
    std::erase_if(d.shapes, [&](const Shape &s) { return gone.count(s.id) > 0; });
  }
  if (stays.empty()) {
    return;
  }
  /* (With the warnings of applying them, which this would take the place of in the status bar.) */
  std::vector<std::string> said;
  for (const BooleanTaken &t : taken) {
    for (const std::string &text : t.said) {
      if (std::find(said.begin(), said.end(), text) == said.end()) {
        said.push_back(text);
      }
    }
  }
  const bool warned = !said.empty();
  if (!warned) {
    said.push_back("Applied");
  }
  for (const auto &[name, by] : stays) {
    said.push_back("\"" + name + "\" stays: the Boolean on \"" + by + "\" uses it too");
  }
  std::string text = said.front();
  for (size_t i = 1; i < said.size(); i++) {
    text += ". " + said[i];
  }
  report_banner(warned ? ReportType::Warning : ReportType::Info, text);
}

/* Apply on a layer's Boolean (`index` in its stack): what it takes in becomes the layer's own shapes, as they show. A target's own
 * Booleans are applied to it first (`within`: the layers that is for), or it went in without what they give it. Refused, nothing
 * is changed. */
static OpStatus boolean_apply(Context &C, uint64_t layer_id, int index, const std::vector<uint64_t> &within = {},
                              std::vector<BooleanTaken> *r_taken = nullptr)
{
  Document &doc = *C.document;
  std::vector<BooleanTaken> own_taken;
  std::vector<BooleanTaken> &taken = r_taken ? *r_taken : own_taken;
  const Modifier m = layer_find(doc, layer_id)->modifiers[size_t(index)];
  std::vector<uint64_t> inside = within;
  inside.push_back(layer_id);
  /* (One with nothing to work on, or nothing to take in, changes nothing: it is no reason to refuse.) */
  const auto works = [&](const Layer &layer, const Modifier &boolean) {
    const auto gives = [](const VectorDrawing &d, const std::vector<uint64_t> &ids) {
      return std::any_of(d.shapes.begin(), d.shapes.end(), [&](const Shape &s) {
        return !s.hidden && s.shown && merge_takes_shape(d, s, ids);
      });
    };
    return boolean.type == ModifierType::Boolean && boolean.show && gives(layer.drawing, boolean.merge_shapes) &&
           std::any_of(boolean.merge_targets.begin(), boolean.merge_targets.end(), [&](const MergeTarget &t) {
             const Layer *from = t.layer != layer.id && merge_target_acts(doc, t) ? layer_find(doc, t.layer) : nullptr;
             return from && from->type == LayerType::Vector && gives(from->drawing, t.shapes);
           });
  };
  const auto next_boolean = [&](uint64_t id) {
    const Layer *target = std::find(inside.begin(), inside.end(), id) == inside.end() ? layer_find(doc, id) : nullptr;
    if (!target || target->type != LayerType::Vector) {
      return -1;
    }
    for (size_t i = 0; i < target->modifiers.size(); i++) {
      if (works(*target, target->modifiers[i])) {
        return int(i);
      }
    }
    return -1;
  };
  /* The shapes it takes in leave their layers. */
  for (const MergeTarget &t : m.merge_targets) {
    const Layer *target = t.layer != layer_id && merge_target_acts(doc, t) ? layer_find(doc, t.layer) : nullptr;
    if (target && target->type == LayerType::Vector && layer_locked_refused(*target)) {
      return OpStatus::Cancelled;
    }
  }
  /* (Put back by copying it: the layers stay where they are in memory for the panel this was clicked in.) */
  std::unique_ptr<Document> was;
  for (const MergeTarget &t : m.merge_targets) {
    for (int i = next_boolean(t.layer); merge_target_acts(doc, t) && i >= 0; i = next_boolean(t.layer)) {
      if (!was) {
        was = std::make_unique<Document>(doc);
      }
      if (boolean_apply(C, t.layer, i, inside, &taken) != OpStatus::Finished) {
        doc = *was;
        return OpStatus::Cancelled;
      }
    }
  }
  const OpStatus done = boolean_apply_one(C, *layer_find(doc, layer_id), index, !r_taken, taken);
  if (done != OpStatus::Finished && was) {
    doc = *was;
  }
  else if (done == OpStatus::Finished && !r_taken) {
    boolean_taken_leave(doc, taken);
  }
  return done;
}

void rig_operators_register()
{
  rig_operator("armature.move_to_group", "Move to Bone Group",
               "Move the selected bones into another bone group (P)",
               [](Context &C) { return bone_layer_active(C) && bones_picked(*active_armature(C)); }, move_to_group,
               {op_bool_property("selected_only", "Selected Only",
                                 "Only the selected bones; the ones hanging from them stay",
                                 "0")});

  rig_operator("layer.new_bone", "New Bone Layer",
               "Add a bone layer: a group whose bones move the layers inside it", nullptr, [](Context &C) {
                 document_add_layer(*C.document, LayerType::Bone, "");
                 return OpStatus::Finished;
               });

  rig_operator("layer.convert_to_bone", "Convert to Bone Group",
               "Turn the active group into a bone group",
               [](Context &C) {
                 const Layer *l = C.document ? document_active_layer(*C.document) : nullptr;
                 return l && l->type == LayerType::Group && !l->frame_by_frame;
               },
               [](Context &C) {
                 Document &doc = *C.document;
                 group_bones_change(doc, doc.active_layer, true);
                 document_active_layer(doc)->edit_descendants = false;
                 return OpStatus::Finished;
               });
  rig_operator("layer.convert_to_group", "Convert to Group",
               "Turn the active bone group into a plain group, removing its bones",
               [](Context &C) {
                 const Layer *l = C.document ? document_active_layer(*C.document) : nullptr;
                 return l && l->is_bone_layer();
               },
               [](Context &C) {
                 Document &doc = *C.document;
                 if (doc.action_layer == doc.active_layer) {
                   /* A plain group has no actions: left open, there would be no way back to it, nor to what is keyed in
                    * it from then on. (An action of a bone group inside stays open.) */
                   document_set_action(doc, 0, "");
                 }
                 group_bones_change(doc, doc.active_layer, false);
                 Layer &layer = *document_active_layer(doc);
                 layer.edit_descendants = true;
                 layer.bones.clear();
                 layer.active_bone = 0;
                 return OpStatus::Finished;
               });

  const auto bone_layer_active = [](Context &C) {
    const Layer *l = C.document ? document_active_layer(*C.document) : nullptr;
    return l && l->is_bone_layer();
  };
  rig_operator("armature.bone_swap_set", "Set Bone Swap",
               "Make a bone stand in for a bone of another drawing in the switch",
               bone_layer_active, [](Context &C) {
                 Document &doc = *C.document;
                 Layer &armature = *active_armature(C);
                 Bone *bone = op_has_arg(C, "bone") ? const_cast<Bone *>(bone_find_by_name(armature, op_arg(C, "bone")))
                                                    : bone_find(armature, armature.active_bone);
                 if (!bone) {
                   report(ReportType::Warning, "No such bone");
                   return OpStatus::Cancelled;
                 }
                 if (op_arg(C, "target").empty()) {
                   bone->swap_layer = bone->swap_bone = 0;
                   C.undo_name = bone->name + ": No Swap";
                   return OpStatus::Finished;
                 }
                 const Layer *other = layer_by_name_or_id(doc, op_arg(C, "layer"));
                 const Bone *target = other && other->is_bone_layer() ? bone_find_by_name(*other, op_arg(C, "target")) : nullptr;
                 if (!target || other->id == armature.id) {
                   report(ReportType::Warning, "Name a bone layer (layer=) and one of its bones (target=)");
                   return OpStatus::Cancelled;
                 }
                 if (bone_swap_root(doc, other->id, target->id) == std::pair<uint64_t, uint64_t>{armature.id, bone->id}) {
                   report(ReportType::Warning, "\"" + other->name + ": " + target->name + "\" already stands in for \"" +
                                                   armature.name + ": " + bone->name + "\": that would go round in a loop");
                   return OpStatus::Cancelled;
                 }
                 bone->swap_layer = other->id;
                 bone->swap_bone = target->id;
                 C.undo_name = bone->name + " Stands In for " + other->name + ": " + target->name;
                 return OpStatus::Finished;
               });
  rig_operator("armature.bone_link_all", "Link All Channels",
               "Link a bone two-way with the bone it stands in for",
               bone_layer_active, [](Context &C) {
                 Document &doc = *C.document;
                 Layer &armature = *active_armature(C);
                 const Bone *bone = op_has_arg(C, "bone") ? bone_find_by_name(armature, op_arg(C, "bone"))
                                                          : bone_find(armature, armature.active_bone);
                 const Layer *other = bone && bone->swap_layer ? layer_find(doc, bone->swap_layer) : nullptr;
                 const Bone *partner = other ? bone_find(*other, bone->swap_bone) : nullptr;
                 if (!partner) {
                   report(ReportType::Warning, "Give the bone a swap first (Stands In For, or Auto-link by Name)");
                   return OpStatus::Cancelled;
                 }
                 animation_record(doc);
                 const std::string own = "bones[\"" + bone->name + "\"].", theirs = "bones[\"" + partner->name + "\"].";
                 const uint64_t own_layer = armature.id, their_layer = other->id;
                 std::vector<DriverRef> linked;
                 for (const auto &[part, component] : {std::pair{"angle", -1}, std::pair{"position", 0}, std::pair{"position", 1},
                                                       std::pair{"scale", 0}, std::pair{"scale", 1}})
                 {
                   const DriverRef target{own_layer, own + part, component};
                   std::erase_if(doc.drivers, [&](const Driver &d) { return d.target == target; });
                   Driver d;
                   d.target = target;
                   d.vars.push_back({"var", DriverRef{their_layer, theirs + part, component}});
                   doc.drivers.push_back(d);
                   std::string why;
                   if (!driver_two_way_link(doc, doc.drivers.back(), &why)) {
                     doc.drivers.pop_back();
                     report(ReportType::Warning, why);
                     continue;
                   }
                   linked.push_back(target);
                 }
                 if (linked.empty()) {
                   return OpStatus::Cancelled;
                 }
                 driver_two_way_keys_join(doc, linked, false);
                 drivers_evaluate(doc);
                 report(ReportType::Info, "\"" + bone->name + "\" shares " + std::to_string(linked.size()) + " channels with \"" +
                                              other->name + ": " + partner->name + "\"");
                 C.undo_name = "Link All Channels";
                 return OpStatus::Finished;
               });
  rig_operator("armature.swaps_auto_link", "Auto-link by Name",
               "Match the switch's bones by name across its drawings",
               nullptr, [](Context &C) {
                 Document &doc = *C.document;
                 const Layer *named = op_has_arg(C, "layer") ? layer_by_name_or_id(doc, op_arg(C, "layer")) : nullptr;
                 Layer *sw = switch_of(doc, named ? named->id : doc.active_layer);
                 if (!sw) {
                   report(ReportType::Warning, "Not a switch layer, nor inside one");
                   return OpStatus::Cancelled;
                 }
                 const int made = switch_swaps_auto_link(doc, *sw);
                 report(ReportType::Info, std::to_string(made) + (made == 1 ? " bone" : " bones") + " of \"" + sw->name +
                                              (made == 1 ? "\" now stands in by name" : "\" now stand in by name"));
                 if (made == 0) {
                   return OpStatus::Cancelled;
                 }
                 C.undo_name = sw->name + ": Auto-link Swaps";
                 return OpStatus::Finished;
               });
  rig_operator("armature.match_pose_previous", "Match Pose from Previous Drawing",
               "Pose the bones as the previous drawing's and key them, so a swap won't pop",
               bone_layer_active, [](Context &C) {
                 Document &doc = *C.document;
                 if (doc.frame_current == 0) {
                   report_banner(ReportType::Warning, "Match Pose keys a pose: press ` for Pose, or go to another frame");
                   return OpStatus::Cancelled;
                 }
                 Layer &armature = *active_armature(C);
                 Layer *sw = switch_of(doc, armature.id);
                 const Layer *child = sw ? switch_child_holding(doc, *sw, armature.id) : nullptr;
                 if (!child) {
                   report(ReportType::Warning, "\"" + armature.name + "\" isn't inside a switch");
                   return OpStatus::Cancelled;
                 }
                 /* The hold this frame is in starts at the switch key at or before it; before it, the
                  * switch's keys showed the previous drawing. */
                 const SwitchLink *link = switch_link_of(doc, *sw);
                 const Layer *keyed = link && layer_find(doc, link->lead) ? layer_find(doc, link->lead) : sw;
                 int start = 0;
                 for (const Key<float> &k : keyed->switch_keys.keys) {
                   if (k.frame <= document_frame(doc)) {
                     start = k.frame;
                   }
                 }
                 Layer *previous = start > 0 ? const_cast<Layer *>(switch_child(*sw, float(switch_child_at(doc, *sw, start - 1))))
                                             : nullptr;
                 const Layer *from = previous ? switch_child_armature(*previous) : nullptr;
                 if (start == 0 || !from || previous->id == child->id) {
                   report(ReportType::Warning, "\"" + sw->name + "\" shows no other drawing with bones before this hold");
                   return OpStatus::Cancelled;
                 }
                 animation_record(doc);
                 const int count = armature_match_pose(doc, armature, *from);
                 if (count == 0) {
                   report(ReportType::Warning, "No bone of \"" + armature.name + "\" stands in for one of \"" + from->name +
                                                   "\" (Bone panel: Stands In For, or Auto-link by Name)");
                   return OpStatus::Cancelled;
                 }
                 /* Keyed whatever Auto Keying says: matching is for this frame. */
                 const bool auto_key = doc.auto_key;
                 doc.auto_key = true;
                 animation_record(doc);
                 doc.auto_key = auto_key;
                 report(ReportType::Info, "Posed " + std::to_string(count) + (count == 1 ? " bone" : " bones") + " of \"" +
                                              armature.name + "\" as \"" + from->name + "\"'s");
                 C.undo_name = "Match Pose from " + from->name;
                 return OpStatus::Finished;
               });
  rig_operator("armature.select_used_bones", "Select Bones This Drawing Uses",
               "Select the bones the active drawing follows",
               [](Context &C) {
                 const Layer *l = C.document ? document_active_layer(*C.document) : nullptr;
                 return l && l->has_drawing() && layer_armature(*C.document, l->id);
               },
               [](Context &C) {
                 Document &doc = *C.document;
                 const Layer &drawing = *document_active_layer(doc);
                 Layer &armature = *layer_find(doc, layer_armature(doc, drawing.id)->id);
                 std::set<uint64_t> used;
                 if (drawing.parent_bone) {
                   used.insert(drawing.parent_bone);
                 }
                 for (const MeshPoint &p : drawing.drawing.points) {
                   for (const BoneWeight &w : p.weights) {
                     if (w.weight > 0.0f) {
                       used.insert(w.bone);
                     }
                   }
                 }
                 int count = 0;
                 for (Bone &b : armature.bones) {
                   const bool on = used.contains(b.id) && bone_shown(armature, b);
                   bone_select(b, on);
                   if (on) {
                     armature.active_bone = count++ == 0 ? b.id : armature.active_bone;
                   }
                 }
                 doc.active_layer = armature.id;
                 report(ReportType::Info, "\"" + drawing.name + "\" uses " + std::to_string(count) +
                                              (count == 1 ? " bone" : " bones") + " of \"" + armature.name + "\"");
                 return OpStatus::Finished;
               });
  /* The curves editable along with the bones are selected and deselected with them. */
  const auto select_editable_points = [](Context &C, bool select) {
    for (Layer *layer : editable_layers(C)) {
      for (MeshPoint &p : layer->drawing.points) {
        p.selected = select;
      }
      if (!select) {
        drawing_deselect_handles(layer->drawing);
      }
    }
  };
  rig_operator("armature.select_all", "Select All Bones",
               "Select every bone and the points edited with them (A)",
               bone_layer_active, [select_editable_points](Context &C) {
                 for (Layer *layer : armature_and_inside(*C.document, C.document->active_layer)) {
                   Layer &armature = *layer;
                   const std::vector<const Layer *> panels = bone_panels(*C.document, armature);
                   for (Bone &b : armature.bones) {
                     bone_select(b, bone_shown(panels, b));
                   }
                   if (!bone_find(armature, armature.active_bone) && !armature.bones.empty()) {
                     armature.active_bone = armature.bones.front().id;
                   }
                 }
                 select_editable_points(C, true);
                 return OpStatus::Finished;
               });
  rig_operator("armature.select_invert", "Invert Bone Selection",
               "Invert the bone and point selection (Ctrl I)",
               bone_layer_active, [](Context &C) {
                 for (Layer *layer : armature_and_inside(*C.document, C.document->active_layer)) {
                   Layer &armature = *layer;
                   const std::vector<const Layer *> panels = bone_panels(*C.document, armature);
                   for (Bone &b : armature.bones) {
                     /* A bone with only one end picked counts as picked, as it shows. */
                     const bool picked = b.selected || b.select_head || b.select_tail;
                     bone_select(b, !picked && bone_shown(panels, b));
                   }
                   const Bone *active = bone_find(armature, armature.active_bone);
                   if (!active || !active->selected) {
                     for (const Bone &b : armature.bones) {
                       if (b.selected) {
                         armature.active_bone = b.id;
                         break;
                       }
                     }
                   }
                 }
                 for (Layer *layer : editable_layers(C)) {
                   for (MeshPoint &p : layer->drawing.points) {
                     p.selected = !p.selected;
                   }
                 }
                 return OpStatus::Finished;
               });
  rig_operator("armature.select_none", "Deselect All Bones",
               "Deselect every bone and the points edited with them (Alt A)", bone_layer_active,
               [select_editable_points](Context &C) {
                 for (Layer *layer : armature_and_inside(*C.document, C.document->active_layer)) {
                   armature_deselect_all(*layer);
                 }
                 select_editable_points(C, false);
                 return OpStatus::Finished;
               });

  rig_operator("armature.bone_add", "Add Bone",
               "Add a bone as a child of the active bone",
               armature_poll, [](Context &C) {
                 if (!on_setup_frame(C)) {
                   return OpStatus::Cancelled;
                 }
                 Layer &armature = *active_armature(C);
                 const float2 head(op_arg_float(C, "head_x", 0.0f), op_arg_float(C, "head_y", 0.0f));
                 const float2 tail(op_arg_float(C, "tail_x", 0.5f), op_arg_float(C, "tail_y", 0.0f));
                 if (distance(head, tail) < 1e-5f) {
                   report(ReportType::Warning, "A bone needs some length");
                   return OpStatus::Cancelled;
                 }
                 const std::string parent_name = op_arg(C, "parent", "\x01");
                 /* By default the new bone hangs from the selected (active) bone, if any. */
                 const Bone *active = bone_find(armature, armature.active_bone);
                 uint64_t parent = active && active->selected ? active->id : 0;
                 if (parent_name != "\x01") {
                   const Bone *p = bone_find_by_name(armature, parent_name);
                   parent = p ? p->id : 0;
                 }
                 armature_add_bone(armature, op_arg(C, "name"), head, tail, parent);
                 return OpStatus::Finished;
               });

  rig_operator("armature.bone_delete", "Delete Bones",
               "Delete the selected bones and their own actions",
               [](Context &C) {
                 /* With no bone picked, X goes on to delete points (of layers marked Editable in Bone
                  * Group). */
                 const Layer *active = C.document ? document_active_layer(*C.document) : nullptr;
                 return active && active->is_bone_layer() && armature_any_picked(*active_armature(C));
               },
               [](Context &C) {
                 /* A rig change, as adding one: on any other frame X (in the Motion Path tool, with nothing on the
                  * paths picked) would take away the bone being animated. */
                 if (!on_setup_frame(C)) {
                   return OpStatus::Cancelled;
                 }
                 Layer &armature = *active_armature(C);
                 std::vector<uint64_t> doomed;
                 /* A bone picked by its body or either ball goes. */
                 for (const Bone &b : armature.bones) {
                   if (b.selected || b.select_head || b.select_tail) {
                     doomed.push_back(b.id);
                   }
                 }
                 if (doomed.empty()) {
                   report(ReportType::Warning, "Select bones to delete");
                   return OpStatus::Cancelled;
                 }
                 if (armature.mirror_x) {
                   for (size_t i = 0, count = doomed.size(); i < count; i++) {
                     const uint64_t other = bone_mirror_id(armature, doomed[i]);
                     if (std::find(doomed.begin(), doomed.end(), other) == doomed.end()) {
                       doomed.push_back(other);
                     }
                   }
                 }
                 /* Posed, the setup pose is where the bones rest, not as they are now. */
                 const std::vector<BonePose> poses = armature_pose(armature, C.document->frame_current == 0);
                 const auto gone = [&](uint64_t id) { return std::find(doomed.begin(), doomed.end(), id) != doomed.end(); };
                 /* The nearest bone left above `id` (0 none), and the last one gone on the way there. */
                 const auto left_above = [&](uint64_t id) {
                   const Bone *last = nullptr;
                   while (id != 0 && gone(id)) {
                     last = bone_find(armature, id);
                     id = last ? last->parent : 0;
                   }
                   return std::pair(id, last);
                 };
                 for (Bone &b : armature.bones) {
                   if (gone(b.id) || !gone(b.parent)) {
                     continue;
                   }
                   /* Keep the child where it is, under the nearest surviving ancestor. */
                   const auto [parent, last] = left_above(b.parent);
                   Layer *outer = parent == 0 && last && last->outer_bone ? layer_find(*C.document, last->outer_layer) : nullptr;
                   if (outer && C.document->frame_current == 0 &&
                       bone_outer_parent_set(*C.document, armature, b, *outer, last->outer_bone, last->follow_knob))
                   {
                     /* (The last one gone hung from a bone of a bone layer around this one: so does the child.) */
                     continue;
                   }
                   if (C.document->frame_current == 0) {
                     const BonesRestKeep kept(armature, b.id);
                     b.parent = parent;
                     kept.finish(armature, false);
                   }
                   else {
                     const BonePose *pp = bone_pose_find(poses, parent);
                     const float length = b.length;
                     /* Posed: where it rests is worked out again under its new parent, and it keeps its own change
                      * from there (its keys, or its value; a controller's knob in its box): placing its pose would key
                      * this frame from the rest. */
                     const float2 change = bone_transform_from_position(b, b.position);
                     const float turn = b.angle - b.setup_angle;
                     /* From its rest under the old parent (a controller's pose has its knob in its "setup" there). */
                     const BonePose *was = bone_pose_find(poses, b.parent);
                     const Transform2D old_rest = was ? was->setup : Transform2D();
                     const float2 head = old_rest.apply(b.setup_position);
                     const float2 along = old_rest.apply_vector(rotate(float2{1.0f, 0.0f}, b.setup_angle));
                     Bone rest = b;
                     bone_place(rest, pp ? pp->setup : Transform2D(), head, head + along);
                     b.setup_position = rest.position;
                     b.setup_angle = rest.angle;
                     b.position = bone_position_from_transform(b, change);
                     b.angle = b.setup_angle + turn;
                     bone_changes_from_values(b);
                     b.length = length;
                   }
                   b.parent = parent;
                   b.connected = false;
                   if (last) {
                     /* (Onto a controller as the one gone hung from it: from its knob, or from its box.) */
                     b.follow_knob = last->follow_knob;
                   }
                 }
                 /* So do the bones of the bone layers inside that hung from one of them: from the nearest left above it. */
                 const auto hand_on = [&](auto &&self, Layer &layer) -> void {
                   for (Bone &b : layer.bones) {
                     if (!b.outer_bone || b.outer_layer != armature.id || !gone(b.outer_bone) || C.document->frame_current != 0) {
                       continue;
                     }
                     const auto [parent, last] = left_above(b.outer_bone);
                     Layer *outer = parent ? &armature : last && last->outer_bone ? layer_find(*C.document, last->outer_layer) : nullptr;
                     if (outer) {
                       bone_outer_parent_set(*C.document, layer, b, *outer, parent ? parent : last->outer_bone, last->follow_knob);
                     }
                   }
                   for (Layer &child : layer.children) {
                     self(self, child);
                   }
                 };
                 for (Layer &child : armature.children) {
                   hand_on(hand_on, child);
                 }
                 /* Their own actions go with them: a knob's sides, the actions named after a bone that turn it, and
                  * the fixes following only bones that go (one following others too follows the rest). */
                 std::vector<std::string> owned;
                 for (const std::string &action :
                      bones_own_actions(armature, std::set<uint64_t>(doomed.begin(), doomed.end())))
                 {
                   const BoneFix *fix = bone_fix_find(armature, action);
                   if (!fix || std::all_of(fix->follows.begin(), fix->follows.end(), gone)) {
                     owned.push_back(action);
                   }
                 }
                 std::erase_if(armature.bones, [&](const Bone &b) { return gone(b.id); });
                 /* Points lose the deleted bones' weights; one that followed only them stays put. */
                 std::vector<Layer *> below;
                 layers_below(armature, below);
                 for (Layer *layer : below) {
                   /* (A bone's id is its bone layer's own: what is in one inside follows that one's.) */
                   if (layer_armature(*C.document, layer->id) != &armature) {
                     continue;
                   }
                   const auto let_go = [&](VectorDrawing &drawing) {
                     for (MeshPoint &p : drawing.points) {
                       const bool had = !p.weights.empty();
                       std::erase_if(p.weights, [&](const BoneWeight &w) { return gone(w.bone); });
                       if (had && p.weights.empty()) {
                         p.weights.push_back({0, 0.0f});
                       }
                     }
                   };
                   let_go(layer->drawing);
                   frame_drawings_each(*layer, let_go);
                   if (gone(layer->parent_bone)) {
                     layer->parent_bone = 0;
                   }
                 }
                 if (gone(armature.active_bone)) {
                   armature.active_bone = 0;
                 }
                 const uint64_t owner_id = armature.id;
                 if (!owned.empty()) {
                   /* The children's new rest is the setup from here on: deleting an action works the frame out again
                    * from what is stored. */
                   animation_record(*C.document);
                 }
                 for (const std::string &action : owned) {
                   document_action_delete(*C.document, owner_id, action);
                 }
                 return OpStatus::Finished;
               });

  rig_operator("armature.bone_parent_set", "Set Parent",
               "Give the bone a new parent, keeping it where it is",
               armature_poll, [](Context &C) {
                 if (!on_setup_frame(C)) {
                   return OpStatus::Cancelled;
                 }
                 Layer &armature = *active_armature(C);
                 const std::string bone_name = op_arg(C, "bone");
                 Bone *bone = bone_name.empty() ? bone_find(armature, armature.active_bone)
                                                : const_cast<Bone *>(bone_find_by_name(armature, bone_name));
                 if (!bone) {
                   report(ReportType::Warning, "No such bone");
                   return OpStatus::Cancelled;
                 }
                 const std::string parent_name = op_arg(C, "parent");
                 if (op_has_arg(C, "parent_layer")) {
                   Layer *outer = layer_find(*C.document, std::strtoull(op_arg(C, "parent_layer").c_str(), nullptr, 10));
                   const Bone *up = outer && outer->is_bone_layer() ? bone_find_by_name(*outer, parent_name) : nullptr;
                   if (!up || !layer_inside(*C.document, armature.id, outer->id)) {
                     report(ReportType::Warning, "A parent in another bone group has to be in one around this bone's");
                     return OpStatus::Cancelled;
                   }
                   return bone_outer_parent_set(*C.document, armature, *bone, *outer, up->id) ? OpStatus::Finished
                                                                                              : OpStatus::Cancelled;
                 }
                 const bool had_outer = bone->outer_bone != 0;
                 const Bone *parent = parent_name.empty() ? nullptr : bone_find_by_name(armature, parent_name);
                 if (!parent_name.empty() && !parent) {
                   report(ReportType::Warning, "No bone named " + parent_name);
                   return OpStatus::Cancelled;
                 }
                 const uint64_t parent_id = parent ? parent->id : 0;
                 if (parent_id != 0 && bone_is_descendant(armature, parent_id, bone->id)) {
                   report_banner(ReportType::Warning, "A bone can't hang from itself or one of its children");
                   return OpStatus::Cancelled;
                 }
                 if (had_outer) {
                   bone_outer_parent_clear(armature, *bone);
                   if (parent_id == 0) {
                     return OpStatus::Finished;
                   }
                 }
                 if (parent_id == bone->parent) {
                   return OpStatus::Cancelled;
                 }
                 /* Keep the bone where it is in the setup pose, now measured from the new parent. */
                 const BonesRestKeep kept(armature, bone->id);
                 bone->parent = parent_id;
                 kept.finish(armature, false);
                 bone->connected = false;
                 bone->follow_knob = true;
                 return OpStatus::Finished;
               });

  /* --- Weights and Parent to Bone ------------------------------------------------------------ */
  const OpProperty keep_animation_property = op_bool_property(
      "keep_animation", "Keep Animation", "Keep the drawings where they were on every keyed frame",
      "0");
  const OpProperty weight_property = op_float_property("weight", "Weight", "The active bone's weight on the selected points",
                                                       "1", 0.0f, 1.0f, 0.01f);
  rig_operator("weight.automatic", "Automatic Weights",
               "Give the points weights from every bone, nearer ones pulling harder",
               weight_poll, [](Context &C) {
                 const DrawingsShownAll kept = weight_keep_begin(C);
                 /* Every bone by default: the weight tools keep the bone being painted selected, so going
                  * by the selection would hand that one bone everything. */
                 const bool selected_bones = op_arg(C, "bones", "ALL") == "SELECTED";
                 const bool all_points = op_arg(C, "points") == "ALL";
                 int changed = 0;
                 std::vector<Layer *> weighed;
                 for (Layer *layer : weight_layers(C)) {
                   const Layer &armature = *layer_armature(*C.document, layer->id);
                   std::vector<uint64_t> bones;
                   for (const Bone &b : armature.bones) {
                     if (selected_bones && (b.selected || b.select_head || b.select_tail)) {
                       bones.push_back(b.id);
                     }
                   }
                   if (armature.mirror_x) {
                     for (size_t i = 0, n = bones.size(); i < n; i++) {
                       const uint64_t other = bone_mirror_id(armature, bones[i]);
                       if (std::find(bones.begin(), bones.end(), other) == bones.end()) {
                         bones.push_back(other);
                       }
                     }
                   }
                   /* None selected isn't all of them. */
                   if (selected_bones && bones.empty()) {
                     report(ReportType::Warning, "Select the bones first: Ctrl-click one, Ctrl+Shift-click to add more");
                     break;
                   }
                   if (const int n = layer_automatic_weights(*C.document, *layer, bones,
                                                             !all_points && any_point_selected(*layer)))
                   {
                     changed += n;
                     weighed.push_back(layer);
                   }
                 }
                 weights_armature_add(weighed);
                 return weight_keep_end(C, kept, changed > 0);
               },
               {keep_animation_property});

  rig_operator("weight.assign", "Assign",
               "Set the active bone's weight on the selected points",
               weight_poll, [](Context &C) {
                 const DrawingsShownAll kept = weight_keep_begin(C);
                 const ToolSettings &ts = C.wm->tool_settings;
                 const float value = std::clamp(op_arg_float(C, "weight", ts.weight_value), 0.0f, 1.0f);
                 /* The panel shows the weight it used (the tool's, when none was given). */
                 op_arg_used(C, "weight", std::to_string(value));
                 int changed = 0;
                 std::vector<Layer *> weighed;
                 for (Layer *layer : weight_layers(C)) {
                   const uint64_t bone = layer_armature(*C.document, layer->id)->active_bone;
                   if (bone == 0 || !any_point_selected(*layer)) {
                     continue;
                   }
                   if (layer->parent_bone != 0) {
                     /* Weighted points follow their weights, not a parent bone. */
                     layer->parent_bone = 0;
                     report(ReportType::Info,
                            "\"" + layer->name + "\" now follows its weights instead of its parent bone");
                   }
                   weighed.push_back(layer);
                   for (MeshPoint &p : layer->drawing.points) {
                     if (!p.selected) {
                       continue;
                     }
                     std::erase_if(p.weights, [](const BoneWeight &w) { return w.bone == 0; });
                     auto it = std::find_if(p.weights.begin(), p.weights.end(),
                                            [&](const BoneWeight &w) { return w.bone == bone; });
                     if (it == p.weights.end()) {
                       p.weights.push_back({bone, 0.0f});
                       it = std::prev(p.weights.end());
                     }
                     it->weight = value;
                     if (ts.weight_normalize) {
                       float others = 0.0f;
                       for (const BoneWeight &w : p.weights) {
                         others += w.bone == bone ? 0.0f : w.weight;
                       }
                       for (BoneWeight &w : p.weights) {
                         if (w.bone != bone) {
                           w.weight = others > 1e-6f ? w.weight / others * (1.0f - value) : 0.0f;
                         }
                       }
                       std::erase_if(p.weights, [&](const BoneWeight &w) { return w.bone != bone && w.weight <= 1e-5f; });
                     }
                     changed++;
                   }
                 }
                 if (changed == 0) {
                   report(ReportType::Warning, "Select points and a bone to assign");
                   return OpStatus::Cancelled;
                 }
                 weights_armature_add(weighed);
                 return weight_keep_end(C, kept, true);
               },
               {weight_property, keep_animation_property});

  rig_operator("weight.point_set", "Set Point Weight",
               "Set how strongly one bone moves one point",
               weight_poll, [](Context &C) {
                 Document &doc = *C.document;
                 const std::vector<Layer *> layers = weight_layers(C);
                 const uint64_t id = std::strtoull(op_arg(C, "layer").c_str(), nullptr, 10);
                 const auto it = std::find_if(layers.begin(), layers.end(), [&](const Layer *l) { return l->id == id; });
                 const int index = int(op_arg_float(C, "point", -1.0f));
                 const uint64_t bone = std::strtoull(op_arg(C, "bone").c_str(), nullptr, 10);
                 const Layer *armature = it == layers.end() ? nullptr : layer_armature(doc, id);
                 if (!armature || index < 0 || index >= int((*it)->drawing.points.size()) || !bone_find(*armature, bone)) {
                   report(ReportType::Error, "layer, point and bone name a point being edited and a bone it can follow");
                   return OpStatus::Cancelled;
                 }
                 const bool remove = op_arg_bool(C, "remove");
                 const float value = op_arg_float(C, "weight", 1.0f);
                 if (!remove && !(value >= 0.0f && value <= 1.0f)) {
                   report(ReportType::Error, "weight is 0 to 1");
                   return OpStatus::Cancelled;
                 }
                 const DrawingsShownAll kept = weight_keep_begin(C);
                 Layer &layer = **it;
                 std::vector<BoneWeight> &weights = layer.drawing.points[size_t(index)].weights;
                 const std::vector<BoneWeight> was = weights;
                 auto w = std::find_if(weights.begin(), weights.end(), [&](const BoneWeight &b) { return b.bone == bone; });
                 if (remove) {
                   if (w != weights.end()) {
                     weights.erase(w);
                   }
                   /* Its last bone taken off: no bones, not weighed again from its neighbours as a new point. */
                   if (weights.empty() && !was.empty()) {
                     weights.push_back({0, 0.0f});
                   }
                 }
                 else if (w == weights.end()) {
                   weights.push_back({bone, value});
                 }
                 else {
                   w->weight = value;
                 }
                 if (weights == was) {
                   return OpStatus::Cancelled;
                 }
                 if (layer.parent_bone != 0) {
                   /* Weighted points follow their weights, not a parent bone. */
                   layer.parent_bone = 0;
                   report(ReportType::Info, "\"" + layer.name + "\" now follows its weights instead of its parent bone");
                 }
                 if (!remove) {
                   weights_armature_add({&layer});
                 }
                 return weight_keep_end(C, kept, true);
               },
               {keep_animation_property});

  rig_operator("weight.remove", "Remove",
               "Take the selected points out of the active bone",
               weight_poll, [](Context &C) {
                 const DrawingsShownAll kept = weight_keep_begin(C);
                 int changed = 0;
                 for (Layer *layer : weight_layers(C)) {
                   const uint64_t bone = layer_armature(*C.document, layer->id)->active_bone;
                   for (MeshPoint &p : layer->drawing.points) {
                     if (!p.selected) {
                       continue;
                     }
                     const size_t before = p.weights.size();
                     std::erase_if(p.weights, [&](const BoneWeight &w) { return w.bone == bone; });
                     if (p.weights.size() != before) {
                       changed++;
                     }
                     if (p.weights.empty()) {
                       p.weights.push_back({0, 0.0f});
                     }
                   }
                 }
                 return weight_keep_end(C, kept, changed > 0);
               },
               {keep_animation_property});

  rig_operator("weight.normalize", "Normalize",
               "Make each selected point's weights add up to 1",
               weight_poll, [](Context &C) {
                 const DrawingsShownAll kept = weight_keep_begin(C);
                 int changed = 0;
                 for (Layer *layer : weight_layers(C)) {
                   const bool selected_only = any_point_selected(*layer);
                   for (MeshPoint &p : layer->drawing.points) {
                     if (selected_only && !p.selected) {
                       continue;
                     }
                     float total = 0.0f;
                     for (const BoneWeight &w : p.weights) {
                       total += w.weight;
                     }
                     if (total > 1e-6f && std::abs(total - 1.0f) > 1e-6f) {
                       for (BoneWeight &w : p.weights) {
                         w.weight /= total;
                       }
                       changed++;
                     }
                   }
                 }
                 return weight_keep_end(C, kept, changed > 0);
               },
               {keep_animation_property});

  rig_operator("weight.remove_all", "Remove All Weights",
               "Take the selected points out of every bone",
               weight_poll,
               [](Context &C) {
                 const DrawingsShownAll kept = weight_keep_begin(C);
                 int changed = 0;
                 bool any = false;
                 for (Layer *layer : weight_layers(C)) {
                   for (MeshPoint &p : layer->drawing.points) {
                     if (!p.selected) {
                       continue;
                     }
                     any = true;
                     changed += std::any_of(p.weights.begin(), p.weights.end(),
                                            [](const BoneWeight &w) { return w.weight > 0.0f; })
                                    ? 1
                                    : 0;
                   }
                 }
                 for (Layer *layer : changed > 0 ? weight_layers(C) : std::vector<Layer *>()) {
                   for (MeshPoint &p : layer->drawing.points) {
                     if (p.selected) {
                       /* An empty entry: weighted to nothing, on purpose. */
                       p.weights = {{0, 0.0f}};
                     }
                   }
                 }
                 if (!any) {
                   report(ReportType::Warning, "Select points first");
                   return OpStatus::Cancelled;
                 }
                 return weight_keep_end(C, kept, changed > 0);
               },
               {keep_animation_property});

  rig_operator("weight.clear", "Clear Weights",
               "Take every point of the active layer out of every bone",
               weight_poll,
               [](Context &C) {
                 const DrawingsShownAll kept = weight_keep_begin(C);
                 int changed = 0;
                 for (Layer *layer : weight_layers(C)) {
                   for (MeshPoint &p : layer->drawing.points) {
                     changed += std::any_of(p.weights.begin(), p.weights.end(),
                                            [](const BoneWeight &w) { return w.bone != 0 && w.weight > 0.0f; })
                                    ? 1
                                    : 0;
                   }
                 }
                 for (Layer *layer : changed > 0 ? weight_layers(C) : std::vector<Layer *>()) {
                   for (MeshPoint &p : layer->drawing.points) {
                     p.weights = {{0, 0.0f}};
                   }
                 }
                 return weight_keep_end(C, kept, changed > 0);
               },
               {keep_animation_property});

  rig_operator("weight.clean", "Clean",
               "Remove bones that barely move the selected points",
               weight_poll,
               [](Context &C) {
                 const DrawingsShownAll kept = weight_keep_begin(C);
                 const float threshold = std::clamp(op_arg_float(C, "threshold", 0.02f), 0.0f, 1.0f);
                 int changed = 0;
                 for (Layer *layer : weight_layers(C)) {
                   const bool selected_only = any_point_selected(*layer);
                   for (MeshPoint &p : layer->drawing.points) {
                     if (selected_only && !p.selected) {
                       continue;
                     }
                     float total = 0.0f, strongest = 0.0f;
                     for (const BoneWeight &w : p.weights) {
                       total += w.weight;
                       strongest = std::max(strongest, w.weight);
                     }
                     const auto weak = [&](const BoneWeight &w) {
                       return w.weight > 0.0f && w.weight < threshold && w.weight < strongest;
                     };
                     if (std::none_of(p.weights.begin(), p.weights.end(), weak)) {
                       continue;
                     }
                     std::erase_if(p.weights, weak);
                     float left = 0.0f;
                     for (const BoneWeight &w : p.weights) {
                       left += w.weight;
                     }
                     if (left > 1e-6f) {
                       for (BoneWeight &w : p.weights) {
                         w.weight *= total / left;
                       }
                     }
                     changed++;
                   }
                 }
                 if (changed > 0) {
                   report(ReportType::Info, "Cleaned " + std::to_string(changed) + (changed == 1 ? " point" : " points"));
                 }
                 return weight_keep_end(C, kept, changed > 0);
               },
               {op_float_property("threshold", "Limit", "Bones moving a point less than this let go of it", "0.02",
                                  0.0f, 1.0f, 0.005f),
                keep_animation_property});

  rig_operator("layer.parent_bone_set", "Parent to Bone",
               "Parent the active and selected layers to a bone, moving as a whole",
               [](Context &C) {
                 const Layer *l = C.document ? document_active_layer(*C.document) : nullptr;
                 return l && !l->is_bone_layer() && layer_armature(*C.document, l->id);
               },
               on_any_frame([](Context &C) {
                 bool set_bone = op_has_arg(C, "bone");
                 std::string name = op_arg(C, "bone");
                 /* Follow: the bone it is weighted to most (else the active bone, or the nearest), or its weights. */
                 if (op_has_arg(C, "follow")) {
                   const Layer &active = *document_active_layer(*C.document);
                   const std::string follow = op_arg(C, "follow");
                   if (follow != "BONE" && follow != "WEIGHTS") {
                     report(ReportType::Error, "follow is BONE or WEIGHTS");
                     return OpStatus::Cancelled;
                   }
                   set_bone = true;
                   name.clear();
                   if (follow == "BONE") {
                     const Bone *bone = layer_bone_followed_most(*C.document, active);
                     if (!bone) {
                       report(ReportType::Warning, "There are no bones to follow");
                       return OpStatus::Cancelled;
                     }
                     if (active.parent_bone != 0) {
                       return OpStatus::Cancelled;
                     }
                     name = bone->name;
                   }
                 }
                 std::string deform = op_arg(C, "deform");
                 /* What scripts from before called them. */
                 deform = deform == "POINTS" ? "CURVE" : deform == "RIGID" ? "LAYER" : deform;
                 if (!deform.empty() && deform != "LAYER" && deform != "CURVE") {
                   report(ReportType::Error, "deform is LAYER or CURVE");
                   return OpStatus::Cancelled;
                 }
                 /* Head and Tail: how much of the bone by each end keeps the drawing's size (Deform: Curve). */
                 const bool set_head = op_has_arg(C, "head"), set_tail = op_has_arg(C, "tail");
                 if (deform == "LAYER" && (set_head || set_tail)) {
                   report(ReportType::Error, "head and tail are for deform CURVE");
                   return OpStatus::Cancelled;
                 }
                 const std::string attach_arg = op_arg(C, "attached_to"), turn_arg = op_arg(C, "turn");
                 if (!attach_arg.empty() && attach_arg != "BODY" && attach_arg != "HEAD" && attach_arg != "TAIL") {
                   report(ReportType::Error, "attached_to is BODY, HEAD or TAIL");
                   return OpStatus::Cancelled;
                 }
                 if (!turn_arg.empty() && turn_arg != "BONE" && turn_arg != "HALF" && turn_arg != "NONE") {
                   report(ReportType::Error, "turn is BONE, HALF or NONE");
                   return OpStatus::Cancelled;
                 }
                 int not_regular = 0, no_ends = 0;
                 bool set_chain = op_has_arg(C, "chain_end");
                 std::string chain_end = op_arg(C, "chain_end");
                 /* Extend To: the active layer's chain carried on, as a drawing's right-click on a bone does. */
                 if (op_has_arg(C, "extend_to")) {
                   const Layer *active = document_active_layer(*C.document);
                   const Layer *rig = layer_armature(*C.document, active->id);
                   const Bone *to = bone_find_by_name(*rig, op_arg(C, "extend_to"));
                   uint64_t top = 0, end = 0;
                   std::string why;
                   if (!to || !layer_curve_chain_extend(*rig, *active, to->id, top, end, nullptr, &why)) {
                     report(ReportType::Warning, to ? why : "No bone named " + op_arg(C, "extend_to"));
                     return OpStatus::Cancelled;
                   }
                   if (top != active->parent_bone) {
                     set_bone = true;
                     name = bone_find(*rig, top)->name;
                   }
                   set_chain = true;
                   chain_end = bone_find(*rig, end)->name;
                 }
                 /* A bone named that a layer's rig hasn't refuses before anything changes (Keep Animation looks
                  * through every action, which a refusal after it left changed with no undo step). */
                 if (!name.empty()) {
                   for (Layer *layer : keyed_layers(C)) {
                     const Layer *armature = layer_armature(*C.document, layer->id);
                     if (armature && !layer->is_bone_layer() &&
                         !(layer->is_reference() && layer->reference.match_original) &&
                         !bone_find_by_name(*armature, name))
                     {
                       report(ReportType::Warning, "No bone named " + name);
                       return OpStatus::Cancelled;
                     }
                   }
                 }
                 /* So does a chain that wouldn't run on from the bone each layer is to have. */
                 if (set_chain && !chain_end.empty()) {
                   for (const Layer *layer : keyed_layers(C)) {
                     const Layer *armature = layer_armature(*C.document, layer->id);
                     if (!armature || layer->is_bone_layer() || (layer->is_reference() && layer->reference.match_original) ||
                         (set_bone && layer_binding_group(*C.document, layer->id)))
                     {
                       continue;
                     }
                     const Bone *to = name.empty() ? nullptr : bone_find_by_name(*armature, name);
                     const uint64_t from = set_bone ? (to ? to->id : 0) : layer->parent_bone;
                     const Bone *end = bone_find_by_name(*armature, chain_end);
                     if (from != 0 && (!end || !bone_curve_chain_reaches(*armature, from, end->id))) {
                       report(ReportType::Warning, chain_end + " isn't connected on from the Parent Bone: a chain runs "
                                                               "through connected bones");
                       return OpStatus::Cancelled;
                     }
                   }
                 }
                 int changed = 0, same_as_original = 0, locked = 0;
                 std::vector<std::string> given;
                 /* Keep Animation: where each layer showed on the frames that matter, before its bone
                  * changes (worked out frame by frame, then the frame put back). */
                 Document &doc = *C.document;
                 const bool keep = op_arg_bool(C, "keep_animation") && set_bone;
                 struct Kept {
                   uint64_t layer = 0;
                   std::vector<int> frames;
                   std::vector<Transform2D> world;
                   /* Where a Cycle ends on one of those: as it is arrived at (CyclesLanding). */
                   std::vector<std::pair<int, Transform2D>> landed;
                   /* The Cycles its transform may come to play over with, and where it showed on the frames that tell. */
                   std::vector<PlayedOverLooks> looks;
                   std::map<int, Transform2D> looked;
                 };
                 /* Every action the layers play in (the mainline and their bone layers' actions), each
                  * with its own keyed frames. */
                 struct ActionKept {
                   uint64_t owner = 0;
                   std::string name;
                   std::vector<Kept> kept;
                 };
                 std::vector<ActionKept> actions;
                 const auto use_action = [&doc](uint64_t owner, const std::string &action) {
                   if (doc.action != action || (!action.empty() && doc.action_layer != owner)) {
                     document_set_action(doc, action.empty() ? 0 : owner, action);
                   }
                 };
                 /* Back in the action being edited at the end (whoever's it is), its frame 0 keys as they were: looking
                  * through the others changes nothing. */
                 EditedAction was;
                 /* (And if nothing is to change in the end, all of it as it was: the frames gone through drop a pose not
                  * keyed, and settle what is worked out from the keys.) */
                 Document untouched;
                 /* A drawing its bones bend unevenly (weights, Deform: Curve), before or after, can't be held by a transform:
                  * its points are keyed instead, as a weight change does, and so are the drawings inside a group. What
                  * has no keys for that is said. */
                 std::vector<uint64_t> bends, inside, loose;
                 std::vector<std::string> not_held;
                 DrawingsShownAll shown, shown_loose;
                 if (keep) {
                   const auto within = [&](auto &&self, const Layer &group, bool bent_group) -> void {
                     for (const Layer &l : group.children) {
                       if (l.is_group()) {
                         self(self, l, bent_group);
                       }
                       else if (l.is_bone_layer() || (l.is_reference() && l.reference.match_original)) {
                         continue;
                       }
                       else if (l.has_drawing() && !l.is_reference()) {
                         (l.frame_by_frame ? loose : inside).push_back(l.id);
                       }
                       else if (bent_group) {
                         not_held.push_back(l.name);
                       }
                     }
                   };
                   for (const Layer *layer : keyed_layers(C)) {
                     if (!layer_armature(doc, layer->id) || layer->is_bone_layer() || layer_binding_group(doc, layer->id) ||
                         (layer->is_reference() && layer->reference.match_original))
                     {
                       continue;
                     }
                     const Layer &armature = *layer_armature(doc, layer->id);
                     const bool moves = !armature.actions.empty() || !parent_change_frames(doc, *layer, armature).empty();
                     const Bone *to = set_bone && !name.empty() ? bone_find_by_name(armature, name) : nullptr;
                     const bool points = deform.empty() ? layer->parent_bone_points : deform == "CURVE";
                     const bool unevenly = layer_weighted(*layer) || layer_bends_along_curve(doc, *layer) || set_chain ||
                                           set_head || set_tail ||
                                           (points && ((to && bone_curve_has(*to)) || layer->parent_bone_head > 0.0f ||
                                                       layer->parent_bone_tail > 0.0f || !attach_arg.empty()));
                     if (layer->is_group()) {
                       within(within, *layer, moves && (layer->points_follow_bone() || (points && (to || !deform.empty()))));
                     }
                     else if (layer->has_drawing() && unevenly) {
                       if (layer->is_reference()) {
                         if (moves) {
                           not_held.push_back(layer->name);
                         }
                       }
                       else {
                         (layer->frame_by_frame ? loose : bends).push_back(layer->id);
                       }
                     }
                   }
                   std::vector<uint64_t> ids = bends;
                   ids.insert(ids.end(), inside.begin(), inside.end());
                   if (!ids.empty()) {
                     shown = drawings_shown_capture_all(doc, ids);
                   }
                   if (!loose.empty()) {
                     shown_loose = drawings_shown_capture_all(doc, loose);
                   }
                 }
                 if (keep) {
                   animation_record(doc);
                   untouched = doc;
                   was = edited_action_save(doc);
                   actions.push_back({0, "", {}});
                   for (Layer *layer : keyed_layers(C)) {
                     if (const Layer *owner = action_owner(doc, layer->id)) {
                       for (const std::string &action : owner->actions) {
                         if (std::none_of(actions.begin(), actions.end(), [&](const ActionKept &a) {
                               return a.owner == owner->id && a.name == action;
                             }))
                         {
                           actions.push_back({owner->id, action, {}});
                         }
                       }
                     }
                   }
                   std::stable_sort(actions.begin() + 1, actions.end(), [&](const ActionKept &a, const ActionKept &b) {
                     return action_put_right_turn(doc, a.owner, a.name) > action_put_right_turn(doc, b.owner, b.name);
                   });
                   std::vector<uint64_t> ids;
                   for (Layer *layer : keyed_layers(C)) {
                     const Layer *armature = layer_armature(doc, layer->id);
                     /* (A group bending the drawings inside, or about to, leaves where it is: they bend instead.) */
                     if (!armature || layer->is_bone_layer() || (layer->points_follow_bone() && !set_bone) ||
                         (layer->is_reference() && layer->reference.match_original) ||
                         layer_binding_group(doc, layer->id) ||
                         (layer->is_group() && (layer->points_follow_bone() || (!deform.empty() && deform != "LAYER"))))
                     {
                       continue;
                     }
                     ids.push_back(layer->id);
                   }
                   for (ActionKept &a : actions) {
                     use_action(a.owner, a.name);
                     for (const uint64_t id : ids) {
                       const Layer *layer = layer_find(doc, id);
                       const uint64_t armature = layer_armature(doc, id)->id;
                       std::vector<int> frames = parent_change_frames(doc, *layer, *layer_armature(doc, id));
                       if (std::find(frames.begin(), frames.end(), FRAME_POSE) == frames.end() &&
                           armature_moved_on_first_frame(doc, armature))
                       {
                         /* (Frame 0 as it plays comes before the others.) */
                         frames.insert(frames.begin(), FRAME_POSE);
                       }
                       a.kept.push_back({id, std::move(frames), {}});
                     }
                     const std::vector<PlayedOver> over = document_played_over(doc);
                     for (Kept &k : a.kept) {
                       const auto shown_at = [&] {
                         return layer_world_transform(doc, k.layer) * points_bone_move(doc, *layer_find(doc, k.layer));
                       };
                       for (const int f : k.frames) {
                         doc.frame_current = f;
                         animation_sync(doc);
                         k.world.push_back(shown_at());
                       }
                       k.looks = played_over_looks(doc, k.frames);
                       for (const PlayedOverLooks &looks : k.looks) {
                         for (const auto &[frame, begins] : looks.alike) {
                           for (const int f : {frame, begins}) {
                             if (!k.looked.contains(f)) {
                               doc.frame_current = f;
                               animation_sync(doc);
                               k.looked[f] = shown_at();
                             }
                           }
                         }
                       }
                       for (const int f : k.frames) {
                         if (std::any_of(over.begin(), over.end(), [&](const PlayedOver &o) { return o.end == f; })) {
                           const CyclesLanding landing(doc, f);
                           k.landed.push_back({f, shown_at()});
                         }
                       }
                     }
                     doc.frame_current = 0;
                     animation_sync(doc);
                   }
                   edited_action_restore(doc, was);
                 }
                 std::vector<Layer *> bendy_layers;
                 for (Layer *layer : keyed_layers(C)) {
                   const Layer *armature = layer_armature(*C.document, layer->id);
                   if (!armature || layer->is_bone_layer()) {
                     continue;
                   }
                   /* A copy posed Same as Original moves with its original's bones. */
                   if (layer->is_reference() && layer->reference.match_original) {
                     same_as_original++;
                     continue;
                   }
                   const Bone *bone = name.empty() ? nullptr : bone_find_by_name(*armature, name);
                   if (!name.empty() && !bone) {
                     report(ReportType::Warning, "No bone named " + name);
                     return OpStatus::Cancelled;
                   }
                   /* A group above decides, and its bone wins: the layer's own stays for when it lets go. */
                   if (set_bone && layer_binding_group(doc, layer->id)) {
                     locked++;
                     continue;
                   }
                   const uint64_t id = bone ? bone->id : 0;
                   if (set_bone && layer->parent_bone != id) {
                     layer->parent_bone = id;
                     /* The modifier that lets it, working. */
                     if (id != 0) {
                       if (layer_armature_add(*layer)) {
                         given.push_back(layer->name);
                       }
                       layer->modifiers[size_t(layer_armature_index(*layer))].show = true;
                     }
                     /* A chain runs from its Parent Bone: a new bone starts it again. */
                     layer->parent_bone_chain_end = 0;
                     changed++;
                   }
                   /* Attached To: only a regular bone has a head and tail apart (a new bone that isn't one lets go). */
                   const bool regular = layer->parent_bone != 0 && bone_takes_attach(*armature, layer->parent_bone);
                   if (!regular && (layer->parent_bone_attach != BoneAttach::Body || layer->parent_bone_head != 0.0f ||
                                    layer->parent_bone_tail != 0.0f))
                   {
                     layer->parent_bone_attach = BoneAttach::Body;
                     layer->parent_bone_head = layer->parent_bone_tail = 0.0f;
                     changed++;
                   }
                   const bool bendable = layer->has_drawing() || layer->is_group();
                   const bool was_curve = bendable && layer->parent_bone_points && !layer->attached_to_end();
                   /* Attached To an end is Layer's, unless Curve is asked for with it. */
                   const bool to_end = regular && (attach_arg == "HEAD" || attach_arg == "TAIL");
                   const bool curve = bendable &&
                                      (deform.empty() ? (was_curve && !to_end) || (regular && (set_head || set_tail)) :
                                                        deform == "CURVE");
                   if (bendable && curve != was_curve && layer->parent_bone != 0) {
                     /* An end it stays at is the same said either way: attached to it, or all of it that end's. */
                     if (curve) {
                       if (layer->attached_to_end()) {
                         layer->parent_bone_head = layer->parent_bone_attach == BoneAttach::Head ? 1.0f : 0.0f;
                         layer->parent_bone_tail = layer->parent_bone_attach == BoneAttach::Tail ? 1.0f : 0.0f;
                         layer->parent_bone_attach = BoneAttach::Body;
                       }
                     }
                     else if (layer->attach_as_whole(1.0f) != BoneAttach::Body) {
                       layer->parent_bone_attach = layer->attach_as_whole(1.0f);
                       layer->parent_bone_head = layer->parent_bone_tail = 0.0f;
                     }
                   }
                   if (!deform.empty() || curve != was_curve) {
                     const bool points = bendable ? curve : deform == "CURVE";
                     changed += curve != was_curve || layer->parent_bone_points != points ? 1 : 0;
                     layer->parent_bone_points = points;
                   }
                   if (!attach_arg.empty()) {
                     const BoneAttach at = attach_arg == "HEAD"   ? BoneAttach::Head
                                           : attach_arg == "TAIL" ? BoneAttach::Tail
                                                                  : BoneAttach::Body;
                     if (at != BoneAttach::Body && !regular) {
                       not_regular++;
                     }
                     else if (curve) {
                       /* (All of it that end's, or the whole bone's.) */
                       const float h = at == BoneAttach::Head ? 1.0f : 0.0f, t = at == BoneAttach::Tail ? 1.0f : 0.0f;
                       if (layer->parent_bone_head != h || layer->parent_bone_tail != t) {
                         layer->parent_bone_head = h;
                         layer->parent_bone_tail = t;
                         changed++;
                       }
                     }
                     else if (layer->parent_bone_attach != at) {
                       layer->parent_bone_attach = at;
                       changed++;
                     }
                   }
                   if ((set_head || set_tail) && layer->parent_bone != 0) {
                     if (!regular || !curve) {
                       no_ends++;
                     }
                     else {
                       float h = set_head ? std::clamp(op_arg_float(C, "head", layer->parent_bone_head), 0.0f, 1.0f) :
                                            layer->parent_bone_head;
                       float t = set_tail ? std::clamp(op_arg_float(C, "tail", layer->parent_bone_tail), 0.0f, 1.0f) :
                                            layer->parent_bone_tail;
                       /* The one set pushes the other back. */
                       (set_head ? t : h) = bone_end_amount_beside(set_head ? h : t, set_head ? t : h);
                       if (layer->parent_bone_head != h || layer->parent_bone_tail != t) {
                         layer->parent_bone_head = h;
                         layer->parent_bone_tail = t;
                         changed++;
                       }
                     }
                   }
                   if (!turn_arg.empty()) {
                     const BoneAttachTurn t = turn_arg == "HALF"   ? BoneAttachTurn::Half
                                              : turn_arg == "NONE" ? BoneAttachTurn::None
                                                                   : BoneAttachTurn::Bone;
                     if (layer->parent_bone_turn != t) {
                       layer->parent_bone_turn = t;
                       changed++;
                     }
                   }
                   /* The chain the points bend along: on from the Parent Bone through connected children to `chain_end`
                    * (bendy bones; it makes Deform Curve). */
                   if (set_chain && layer->parent_bone != 0) {
                     /* (Reached: looked at above, before anything changed.) */
                     const Bone *end = chain_end.empty() ? nullptr : bone_find_by_name(*armature, chain_end);
                     const uint64_t end_id = end && end->id != layer->parent_bone ? end->id : 0;
                     if (layer->parent_bone_chain_end != end_id || (end_id != 0 && !layer->points_follow_bone())) {
                       layer->parent_bone_chain_end = end_id;
                       if (end_id != 0 && layer->attached_to_end()) {
                         layer->parent_bone_head = layer->parent_bone_attach == BoneAttach::Head ? 1.0f : 0.0f;
                         layer->parent_bone_tail = layer->parent_bone_attach == BoneAttach::Tail ? 1.0f : 0.0f;
                         layer->parent_bone_attach = BoneAttach::Body;
                       }
                       if (end_id != 0) {
                         layer->parent_bone_points = true;
                       }
                       changed++;
                     }
                     if (end_id != 0) {
                       bendy_layers.push_back(layer);
                     }
                   }
                 }
                 /* A chain is for bending along: its bones' Bendy Bones are turned on. */
                 int bent = 0;
                 for (const Layer *layer : bendy_layers) {
                   const Layer *armature = layer_armature(doc, layer->id);
                   bent += armature && layer_curve_bones_bendy(*layer_find(doc, armature->id), *layer) ? 1 : 0;
                 }
                 if (keep && changed > 0 && !bends.empty()) {
                   const DrawingsShownAll now = drawings_shown_capture_all(doc, bends);
                   std::erase_if(bends, [&](uint64_t id) { return !bent_unevenly(shown, id) && !bent_unevenly(now, id); });
                 }
                 const auto by_points = [&](uint64_t id) { return std::find(bends.begin(), bends.end(), id) != bends.end(); };
                 /* The actions that play first, then the fixes, the rest, the mainline last (action_put_right_turn): an action bone action's keys add to the mainline, so the
                  * mainline is put right with them already in place. */
                 for (auto action = actions.rbegin(); keep && changed > 0 && action != actions.rend(); ++action) {
                   use_action(action->owner, action->name);
                   /* The new bone's: what places the layer on each frame, before its own transform; the
                    * transform that puts it where it was, keyed there. */
                   struct PlaceKey {
                     uint64_t layer = 0;
                     int frame = 0;
                     Transform2D local;
                     bool lands = false;
                   };
                   std::vector<PlaceKey> keys;
                   std::map<uint64_t, std::optional<PlayedOver>> loops;
                   for (const Kept &k : action->kept) {
                     if (by_points(k.layer)) {
                       continue;
                     }
                     const auto local_for = [&](const Transform2D &shown_then) {
                       const Layer *l = layer_find(doc, k.layer);
                       const Transform2D world = layer_world_transform(doc, k.layer);
                       /* (Its own transform as it is now: the actions' keys just put right may move it here.) */
                       const Transform2D above = world * l->local_transform().inverted();
                       /* Points that follow the bone are moved by it after the layer places them (its
                        * move in document space, the same whatever the layer's own transform): the
                        * layer's transform is what takes them back to where they showed. */
                       const Transform2D bone = world * points_bone_move(doc, *l) * world.inverted();
                       return above.inverted() * bone.inverted() * shown_then;
                     };
                     for (size_t i = 0; i < k.frames.size(); i++) {
                       doc.frame_current = k.frames[i];
                       animation_sync(doc);
                       keys.push_back({k.layer, k.frames[i], local_for(k.world[i])});
                     }
                     for (const auto &[frame, shown_then] : k.landed) {
                       const CyclesLanding landing(doc, frame);
                       keys.push_back({k.layer, frame, local_for(shown_then), true});
                     }
                     /* Where what puts it right is the same again each time a Cycle goes round, its keys play over with that
                      * (keys of its own after it play what they hold). */
                     std::map<int, Transform2D> needed;
                     for (const auto &[frame, shown_then] : k.looked) {
                       doc.frame_current = frame;
                       animation_sync(doc);
                       needed[frame] = local_for(shown_then);
                     }
                     const Layer *l = layer_find(doc, k.layer);
                     for (const PlayedOverLooks &looks : k.looks) {
                       const auto later = [&](const auto &ch) { return !ch.keys.empty() && ch.keys.back().frame > looks.over.end; };
                       if (!later(l->position_keys) && !later(l->rotation_keys) && !later(l->scale_keys) &&
                           std::all_of(looks.alike.begin(), looks.alike.end(), [&](const auto &pair) {
                             const Transform2D &p = needed.at(pair.first), &q = needed.at(pair.second);
                             const auto near = [](float u, float v) { return std::fabs(u - v) <= 1e-4f * std::max(1.0f, std::fabs(u)); };
                             return near(p.a, q.a) && near(p.b, q.b) && near(p.c, q.c) && near(p.d, q.d) && near(p.tx, q.tx) &&
                                    near(p.ty, q.ty);
                           }))
                       {
                         loops[k.layer] = looks.over;
                         break;
                       }
                     }
                   }
                   doc.frame_current = 0;
                   animation_sync(doc);
                   /* The setup first: what the action bones add on the other frames is measured from it. */
                   std::stable_partition(keys.begin(), keys.end(), [](const PlaceKey &k) { return k.frame == 0; });
                   for (const auto &[id, frame, local, lands] : keys) {
                     if (doc.frame_current != frame) {
                       doc.frame_current = frame;
                       animation_sync(doc);
                     }
                     std::optional<CyclesLanding> landing;
                     if (lands) {
                       landing.emplace(doc, frame);
                     }
                     Layer *l = layer_find(doc, id);
                     float2 position, scale;
                     float rotation = 0.0f;
                     local_from_transform(local, l->scale, l->rotation_keys.animated() ? l->rotation_keys.evaluate(frame) : l->rotation,
                                          &position, &rotation, &scale);
                     /* Unkeyed channels get their setup key too, so the other frames stay as they were. */
                     const auto put = [frame = frame, lands = lands, loop = loops[id]](auto &ch, const auto &value, const auto &want) {
                       if (!put_right_on(ch, frame, lands, loop)) {
                         return;
                       }
                       /* Keys hold the value without what action bones add there. */
                       const auto added = ch.from_action_bones;
                       if (!ch.animated()) {
                         ch.set_key(0, value - added);
                       }
                       ch.set_key(frame, want - added);
                     };
                     put(l->position_keys, l->position, position);
                     put(l->rotation_keys, l->rotation, rotation);
                     put(l->scale_keys, l->scale, scale);
                   }
                   bool plays_over = false;
                   for (const auto &[id, loop] : loops) {
                     if (Layer *l = loop ? layer_find(doc, id) : nullptr) {
                       channel_play_over(l->position_keys, *loop);
                       channel_play_over(l->rotation_keys, *loop);
                       channel_play_over(l->scale_keys, *loop);
                       plays_over = true;
                     }
                   }
                   if (plays_over) {
                     /* (The frame shown as the keys now have it: not an edit to record.) */
                     animation_evaluate(doc, doc.frame_current);
                   }
                   doc.frame_current = 0;
                   animation_sync(doc);
                   C.undo_name = "Parent to Bone, Keeping Animation";
                 }
                 if (keep) {
                   edited_action_restore(doc, was);
                 }
                 if (keep && changed > 0) {
                   for (DrawingsShownAll::Action &a : shown.actions) {
                     for (std::vector<DrawingsShown::Layer> &per : a.shown.shown) {
                       std::erase_if(per, [&](const DrawingsShown::Layer &l) {
                         return !by_points(l.id) && std::find(inside.begin(), inside.end(), l.id) == inside.end();
                       });
                     }
                   }
                   drawings_shown_keep_all(doc, shown);
                   if (!loose.empty()) {
                     const DrawingsShownAll now = drawings_shown_capture_all(doc, loose);
                     for (const uint64_t id : loose) {
                       if (shows_elsewhere(shown_loose, now, id)) {
                         not_held.push_back(layer_find(doc, id)->name);
                       }
                     }
                   }
                   if (!not_held.empty()) {
                     std::string names = not_held.front();
                     for (size_t i = 1; i < not_held.size(); i++) {
                       names += (i + 1 < not_held.size() ? ", " : " and ") + not_held[i];
                     }
                     report(ReportType::Warning, "Keep Animation can't hold " + names +
                                                     ": bent by bones, with no keyed points to put back");
                   }
                 }
                 if (!given.empty()) {
                   report(ReportType::Info, (given.size() == 1 ? given.front() : std::to_string(given.size()) + " layers") +
                                                (given.size() == 1 ? " follows " : " follow ") + name +
                                                ", with an Armature modifier");
                 }
                 if (changed == 0 && same_as_original > 0) {
                   report(ReportType::Warning, "Its pose is Same as Original: choose Own Bones in the Reference tab "
                                               "to give it a parent bone");
                 }
                 if (locked > 0) {
                   report(ReportType::Warning, std::to_string(locked) + (locked == 1 ? " layer is" : " layers are") +
                                                   " inside a group with a Parent Bone, which decides for it");
                 }
                 if (not_regular > 0 && changed == 0) {
                   report(ReportType::Warning, "Attached To Head or Tail takes a regular Parent Bone (a pin or a "
                                               "controller has no ends apart)");
                 }
                 if (no_ends > 0 && changed == 0) {
                   report(ReportType::Warning, "Head and Tail take a drawing or a group on a regular Parent Bone");
                 }
                 if (keep && changed == 0) {
                   std::vector<uint64_t> bendy_ids;
                   for (const Layer *layer : bendy_layers) {
                     bendy_ids.push_back(layer->id);
                   }
                   doc = untouched;
                   /* (Only their bones turned bendy.) */
                   for (const uint64_t id : bendy_ids) {
                     const Layer *layer = bent > 0 ? layer_find(doc, id) : nullptr;
                     const Layer *armature = layer ? layer_armature(doc, id) : nullptr;
                     if (armature) {
                       layer_curve_bones_bendy(*layer_find(doc, armature->id), *layer);
                     }
                   }
                 }
                 if (bent > 0 && changed == 0) {
                   animation_evaluate_kept(doc);
                 }
                 return changed > 0 || bent > 0 ? OpStatus::Finished : OpStatus::Cancelled;
               }));

  rig_operator("armature.copy_bone_color_to_selected", "Copy Bone Color to Selected",
               "Give the other selected bones the active bone's colour set",
               [](Context &C) {
                 const Layer *l = C.document ? document_active_layer(*C.document) : nullptr;
                 return l && l->is_bone_layer() && bone_find(*l, l->active_bone);
               },
               [](Context &C) {
                 Layer &armature = *active_armature(C);
                 const Bone from = *bone_find(armature, armature.active_bone);
                 int changed = 0, already = 0;
                 /* One that has it already counts as nothing done: pressed twice, the second press is Cancelled. */
                 const auto give = [&](int &set, std::array<Color, 3> &colors) {
                   if (set == from.color_set && colors == from.custom_colors) {
                     already++;
                     return;
                   }
                   set = from.color_set;
                   colors = from.custom_colors;
                   changed++;
                 };
                 for (Bone &b : armature.bones) {
                   const bool picked = b.selected || b.select_head || b.select_tail;
                   if (!picked || b.id == from.id) {
                     continue;
                   }
                   give(b.color_set, b.custom_colors);
                 }
                 for (Layer *l : drawings_points_picked(*C.document)) {
                   give(l->color_set, l->custom_colors);
                 }
                 if (changed == 0) {
                   if (already == 0) {
                     report(ReportType::Warning, "Select other bones, or points of drawings, to copy this bone's colour to");
                   }
                   return OpStatus::Cancelled;
                 }
                 return OpStatus::Finished;
               });
  rig_operator("layer.copy_color_to_selected", "Copy Color to Selected",
               "Give the selected bones and drawings a drawing's colour set",
               [](Context &C) {
                 const Layer *l = C.document ? document_active_layer(*C.document) : nullptr;
                 return l && l->is_bone_layer();
               },
               [](Context &C) {
                 Document &doc = *C.document;
                 const std::string id = op_arg(C, "layer");
                 const std::vector<Layer *> shown = bone_tab_drawings(doc);
                 const Layer *source = !id.empty() ? layer_find(doc, std::strtoull(id.c_str(), nullptr, 10))
                                       : shown.empty() ? nullptr
                                                       : shown.front();
                 if (!source || source->type != LayerType::Vector) {
                   report(ReportType::Warning, "Pick a point of a drawing to copy its colour from");
                   return OpStatus::Cancelled;
                 }
                 const int set = source->color_set;
                 const std::array<Color, 3> shades = source->custom_colors;
                 int changed = 0, already = 0;
                 /* One that has it already counts as nothing done: pressed twice, the second press is Cancelled. */
                 const auto give = [&](int &to_set, std::array<Color, 3> &colors) {
                   if (to_set == set && colors == shades) {
                     already++;
                     return;
                   }
                   to_set = set;
                   colors = shades;
                   changed++;
                 };
                 for (Bone &b : active_armature(C)->bones) {
                   if (b.selected || b.select_head || b.select_tail) {
                     give(b.color_set, b.custom_colors);
                   }
                 }
                 for (Layer *l : drawings_points_picked(doc)) {
                   if (l->id != source->id) {
                     give(l->color_set, l->custom_colors);
                   }
                 }
                 if (changed == 0) {
                   if (already == 0) {
                     report(ReportType::Warning, "Select bones, or points of other drawings, to copy this colour to");
                   }
                   return OpStatus::Cancelled;
                 }
                 return OpStatus::Finished;
               });

  /* --- Bone constraints ------------------------------------------------------------------- */
  /* The bone named `bone` (default: the active one) of the bone layer worked on. */
  const auto constraint_bone = [](Context &C) -> Bone * {
    const Layer *active = C.document ? document_active_layer(*C.document) : nullptr;
    if (!active || !active->is_bone_layer()) {
      return nullptr;
    }
    Layer *armature = active_armature(C);
    const std::string name = op_arg(C, "bone");
    return name.empty() ? bone_find(*armature, armature->active_bone)
                        : const_cast<Bone *>(bone_find_by_name(*armature, name));
  };
  rig_operator("armature.constraint_add", "Add Bone Constraint",
               "Add a constraint to the bone",
               bone_layer_active, [constraint_bone](Context &C) {
                 Bone *bone = constraint_bone(C);
                 BoneConstraintType type;
                 if (!bone) {
                   report(ReportType::Warning, "Select a bone to add a constraint to");
                   return OpStatus::Cancelled;
                 }
                 if (!bone_constraint_from_identifier(op_arg(C, "type", "LIMIT_ANGLE"), &type)) {
                   report(ReportType::Error, "Unknown constraint type " + op_arg(C, "type"));
                   return OpStatus::Cancelled;
                 }
                 if (bone_is_controller(*bone) && !controller_constraint_works(type)) {
                   report(ReportType::Warning, std::string(bone_constraint_name(type)) +
                                                   " doesn't work on a 2 Axis Controller: its knob takes what places a "
                                                   "bone, its box what turns one");
                   return OpStatus::Cancelled;
                 }
                 if (type == BoneConstraintType::IKEnd || type == BoneConstraintType::IKBase) {
                   if (const std::string why = ik_constraint_refusal(C, *active_armature(C), *bone, type); !why.empty()) {
                     report(ReportType::Warning, why);
                     return OpStatus::Cancelled;
                   }
                   ik_constraint_add(*active_armature(C), *bone, type);
                   return OpStatus::Finished;
                 }
                 BoneConstraint c;
                 c.type = type;
                 c.name = bone_constraint_name(type);
                 /* One point moves the bone; turning it with the shape there is asked for. */
                 if (type == BoneConstraintType::FollowPoint) {
                   c.follow_rotation = false;
                 }
                 /* The old name, for scripts written for it: adding the target's turn as it did. */
                 if (op_arg(C, "type") == "COPY_ANGLE") {
                   bone_constraint_copy_as_old(c, true);
                 }
                 const auto dynamics = std::find_if(bone->constraints.begin(), bone->constraints.end(), [](const auto &x) {
                   return x.type == BoneConstraintType::Dynamics;
                 });
                 if (type == BoneConstraintType::Dynamics) {
                   if (dynamics != bone->constraints.end()) {
                     report(ReportType::Warning, "A bone has one Dynamics constraint");
                     return OpStatus::Cancelled;
                   }
                   c.angle_spring.enabled = true;
                   bone->constraints.push_back(c);
                 }
                 else {
                   /* Dynamics stays last. */
                   bone->constraints.insert(dynamics, c);
                 }
                 return OpStatus::Finished;
               });
  rig_operator("armature.constraints_copy", "Copy Constraints to Selected Bones",
               "Copy the active bone's constraints to the other selected bones (Ctrl L)",
               bone_layer_active, [](Context &C) {
                 const bool drive = op_arg_bool(C, "drivers");
                 Layer &armature = *active_armature(C);
                 const Bone *active = bone_find(armature, armature.active_bone);
                 if (!active) {
                   report(ReportType::Warning, "Click a bone to make it the active one, then select the bones to "
                                               "give its constraints");
                   return OpStatus::Cancelled;
                 }
                 if (active->constraints.empty()) {
                   report(ReportType::Info, "The active bone \"" + active->name + "\" has no constraints");
                   return OpStatus::Cancelled;
                 }
                 const std::vector<BoneConstraint> copied = active->constraints;
                 const uint64_t from = active->id;
                 const std::string from_name = active->name;
                 /* Where each copy went, for its drivers: the bone, the original's place and the copy's. */
                 struct Placed {
                   std::string bone;
                   size_t from_index = 0;
                 };
                 constexpr uint64_t COPY_MARK = uint64_t(1) << 63;
                 std::vector<Placed> placed;
                 int bones = 0;
                 for (Bone &b : armature.bones) {
                   if (b.id == from || !(b.selected || b.select_head || b.select_tail)) {
                     continue;
                   }
                   /* Its own constraints go first, with the drivers on them: the copy is the active bone's
                    * stack, nothing mixed in (Dynamics stays last as it is there). */
                   b.constraints.clear();
                   const std::string own = "bones[\"" + b.name + "\"].constraints[";
                   std::erase_if(C.document->drivers, [&](const Driver &d) {
                     return d.target.layer == armature.id && d.target.path.rfind(own, 0) == 0;
                   });
                   for (size_t j = 0; j < copied.size(); j++) {
                     BoneConstraint c = copied[j];
                     if (c.target == b.id) {
                       continue;
                     }
                     /* A marker for finding the copy once all are in (cleared after). */
                     c.uid = COPY_MARK | uint64_t(placed.size());
                     b.constraints.push_back(c);
                     placed.push_back({b.name, j});
                   }
                   bones++;
                 }
                 if (bones == 0) {
                   report(ReportType::Info, "Select the bones to give the active bone's constraints");
                   return OpStatus::Cancelled;
                 }
                 int driven = 0;
                 if (drive) {
                   /* Each copy's settings read the original's: the copy's place in its stack found again
                    * once every copy is in (a later insert may have moved an earlier one along). */
                   Document &doc = *C.document;
                   for (size_t n = 0; n < placed.size(); n++) {
                     const Placed &p = placed[n];
                     const Bone *to = bone_find_by_name(armature, p.bone);
                     const BoneConstraint &original = copied[p.from_index];
                     int k = -1;
                     for (int i = 0; to && i < int(to->constraints.size()); i++) {
                       if (to->constraints[size_t(i)].uid == (COPY_MARK | uint64_t(n))) {
                         k = i;
                       }
                     }
                     if (k < 0) {
                       continue;
                     }
                     const std::string src = "bones[\"" + from_name + "\"].constraints[" + std::to_string(p.from_index) + "].";
                     const std::string dst = "bones[\"" + p.bone + "\"].constraints[" + std::to_string(k) + "].";
                     for (const std::string &field : bone_constraint_driven_fields(original.type)) {
                       if (driver_ref_size(doc, armature.id, dst + field) == 0) {
                         continue;
                       }
                       Driver d = driver_copying(DriverRef{armature.id, src + field, -1});
                       d.target = DriverRef{armature.id, dst + field, -1};
                       std::erase_if(doc.drivers, [&](const Driver &x) { return x.target == d.target; });
                       doc.drivers.push_back(std::move(d));
                       driven++;
                     }
                   }
                   C.undo_name = "Copy Constraints with Drivers";
                 }
                 for (Bone &b : armature.bones) {
                   for (BoneConstraint &c : b.constraints) {
                     if (c.uid & COPY_MARK) {
                       c.uid = 0;
                     }
                   }
                 }
                 if (drive) {
                   drivers_evaluate(*C.document);
                 }
                 report(ReportType::Info, "Copied " + from_name + "'s constraints to " + std::to_string(bones) +
                                              (bones == 1 ? " bone" : " bones") +
                                              (drive ? ", each setting driven by the original's (" +
                                                           std::to_string(driven) + " drivers)"
                                                     : std::string()));
                 return OpStatus::Finished;
               });
  rig_operator("armature.constraint_remove", "Remove Bone Constraint",
               "Remove a constraint from the bone", bone_layer_active,
               [constraint_bone](Context &C) {
                 Bone *bone = constraint_bone(C);
                 const int index = op_arg_int(C, "index", -1);
                 if (!bone || index < 0 || index >= int(bone->constraints.size())) {
                   return OpStatus::Cancelled;
                 }
                 bone->constraints.erase(bone->constraints.begin() + index);
                 return OpStatus::Finished;
               });
  rig_operator("armature.bone_relations_set", "Bone Relations",
               "Set how the bone hangs from its parent",
               bone_layer_active, [](Context &C) {
                 Document &doc = *C.document;
                 Layer &rig = *active_armature(C);
                 const std::string bone_name = op_arg(C, "bone");
                 Bone *bone = bone_name.empty() ? bone_find(rig, rig.active_bone)
                                                : const_cast<Bone *>(bone_find_by_name(rig, bone_name));
                 if (!bone) {
                   report(ReportType::Warning, "No such bone");
                   return OpStatus::Cancelled;
                 }
                 /* Several settings in one call: all of them, or none where one is refused (refused, there is no undo
                  * step to take the others back). */
                 std::vector<Bone> bones_were;
                 bool changed = false;
                 const auto keep_were = [&] {
                   if (!changed) {
                     bones_were = active_armature(C)->bones;
                     changed = true;
                   }
                 };
                 const auto refused = [&] {
                   if (changed) {
                     active_armature(C)->bones = bones_were;
                     animation_evaluate(doc, doc.frame_current);
                   }
                   return OpStatus::Cancelled;
                 };
                 if (op_has_arg(C, "connected")) {
                   /* A rig change, as in edit mode: on the setup frame. Its head goes onto the
                    * parent's tail; its tail stays. */
                   const bool connect = op_arg_bool(C, "connected");
                   if (connect != bone->connected) {
                     if (!on_setup_frame(C)) {
                       return OpStatus::Cancelled;
                     }
                     if (connect && !bone_find(rig, bone->parent)) {
                       report(ReportType::Warning, "A bone needs a parent to connect to");
                       return OpStatus::Cancelled;
                     }
                     if (connect && bone_is_point(*bone_find(rig, bone->parent))) {
                       report(ReportType::Warning,
                              "Nothing connects to a pin or a controller's knob: its children hang with an offset");
                       return OpStatus::Cancelled;
                     }
                     keep_were();
                     if (connect) {
                       const std::vector<BonePose> poses = armature_pose(rig);
                       const BonePose *self = bone_pose_find(poses, bone->id);
                       const BonePose *up = bone_pose_find(poses, bone->parent);
                       bone->connected = true;
                       armature_set_joints(rig, {{bone->id, {up->tail, self->tail}}});
                       bone = bone_find(rig, self->id);
                     }
                     else {
                       bone->connected = false;
                     }
                   }
                 }
                 if (op_has_arg(C, "knob_independent") || op_has_arg(C, "knob_parent")) {
                   /* A rig change, as Parent: on the setup frame, where the knob rests, so nothing moves there. */
                   if (!bone_is_controller(*bone)) {
                     report(ReportType::Warning, "Only a 2 Axis Controller has a knob");
                     return refused();
                   }
                   if (!on_setup_frame(C)) {
                     return refused();
                   }
                   bool independent = bone->controller_knob_independent;
                   uint64_t knob_parent = bone->controller_knob_parent;
                   if (op_has_arg(C, "knob_independent")) {
                     independent = op_arg_bool(C, "knob_independent");
                   }
                   if (op_has_arg(C, "knob_parent")) {
                     const std::string name = op_arg(C, "knob_parent");
                     const Bone *up = name.empty() ? nullptr : bone_find_by_name(rig, name);
                     if (!name.empty() && !up) {
                       report(ReportType::Warning, "No bone named " + name);
                       return refused();
                     }
                     /* Not itself, nor anything hanging from it: the knob would carry itself. */
                     if (up && (up->id == bone->id || bone_is_descendant(rig, up->id, bone->id))) {
                       report(ReportType::Warning, "The knob can't ride " + name + ": it hangs from this controller");
                       return refused();
                     }
                     knob_parent = up ? up->id : 0;
                     independent = independent || up != nullptr;
                   }
                   if (independent != bone->controller_knob_independent || knob_parent != bone->controller_knob_parent) {
                     keep_were();
                     bone->controller_knob_independent = independent;
                     bone->controller_knob_parent = knob_parent;
                   }
                 }
                 if (op_has_arg(C, "keep_end_distance")) {
                   const bool keep = op_arg_bool(C, "keep_end_distance");
                   if (keep != bone->keep_end_distance) {
                     keep_were();
                     bone->keep_end_distance = keep;
                   }
                 }
                 if (op_has_arg(C, "follow_knob")) {
                   const bool follow = op_arg_bool(C, "follow_knob");
                   if (follow != bone->follow_knob) {
                     keep_were();
                     bone->follow_knob = follow;
                   }
                 }
                 bool inherit_rotation = bone->inherit_rotation, local_location = bone->local_location;
                 InheritScale inherit_scale = bone->inherit_scale;
                 if (op_has_arg(C, "inherit_rotation")) {
                   inherit_rotation = op_arg_bool(C, "inherit_rotation");
                 }
                 if (op_has_arg(C, "local_location")) {
                   local_location = op_arg_bool(C, "local_location");
                 }
                 if (op_has_arg(C, "inherit_scale")) {
                   const std::string s = op_arg(C, "inherit_scale");
                   if (s != "FULL" && s != "STRETCH" && s != "UNIFORM" && s != "NONE") {
                     report(ReportType::Warning, "inherit_scale is FULL, STRETCH, UNIFORM or NONE");
                     return refused();
                   }
                   inherit_scale = s == "STRETCH" ? InheritScale::Stretch : s == "UNIFORM" ? InheritScale::Uniform : s == "NONE" ? InheritScale::None : InheritScale::Full;
                 }
                 const bool inherits = inherit_rotation != bone->inherit_rotation || inherit_scale != bone->inherit_scale;
                 if (!inherits && local_location == bone->local_location) {
                   if (changed) {
                     animation_evaluate(doc, doc.frame_current);
                   }
                   return changed ? OpStatus::Finished : OpStatus::Cancelled;
                 }
                 const uint64_t rig_id = rig.id, bone_id = bone->id;
                 BonesShownAll kept;
                 const bool inherited_rotation = bone->inherit_rotation;
                 if (inherits && op_arg_bool(C, "keep_animation")) {
                   kept = bones_shown_capture_all(doc, rig_id, {bone_id});
                 }
                 bone = bone_find(*layer_find(doc, rig_id), bone_id);
                 bone->inherit_rotation = inherit_rotation;
                 bone->inherit_scale = inherit_scale;
                 bone->local_location = local_location;
                 if (!kept.actions.empty()) {
                   const int keys = bones_shown_keep_all(doc, kept);
                   if (keys > 0) {
                     std::string text = "Kept the animation: " + std::to_string(keys) + (keys == 1 ? " key" : " keys");
                     /* (How much of a fix plays goes by the bone's own turn, which isn't the one it had.) */
                     for (const BoneFix &fix : layer_find(doc, rig_id)->bone_fixes) {
                       if (inherit_rotation != inherited_rotation &&
                           std::find(fix.follows.begin(), fix.follows.end(), bone_id) != fix.follows.end())
                       {
                         text += "; " + fix.name + " blends in by the bone's new turn, so look at the frames it plays in part on";
                         break;
                       }
                     }
                     report(ReportType::Info, text);
                   }
                 }
                 animation_evaluate(doc, doc.frame_current);
                 return OpStatus::Finished;
               });
  rig_operator("armature.limit_angle_set_current", "Set to Current Angle",
               "Set a Limit Angle end to the bone's turn now",
               bone_layer_active, [constraint_bone](Context &C) {
                 Bone *bone = constraint_bone(C);
                 const int index = op_arg_int(C, "index", -1);
                 if (!bone || index < 0 || index >= int(bone->constraints.size()) ||
                     bone->constraints[index].type != BoneConstraintType::LimitAngle)
                 {
                   return OpStatus::Cancelled;
                 }
                 BoneConstraint &c = bone->constraints[index];
                 (op_arg(C, "end", "MIN") == "MAX" ? c.max_angle : c.min_angle) = bone->angle - bone->setup_angle;
                 return OpStatus::Finished;
               });
  rig_operator("armature.constraint_move", "Move Bone Constraint",
               "Move a constraint up or down the stack; Dynamics stays last",
               bone_layer_active, [constraint_bone](Context &C) {
                 Bone *bone = constraint_bone(C);
                 const int index = op_arg_int(C, "index", -1);
                 const int to = index + (op_arg_int(C, "direction", 1) < 0 ? -1 : 1);
                 if (!bone || index < 0 || to < 0 || index >= int(bone->constraints.size()) ||
                     to >= int(bone->constraints.size()) ||
                     bone->constraints[index].type == BoneConstraintType::Dynamics ||
                     bone->constraints[to].type == BoneConstraintType::Dynamics)
                 {
                   return OpStatus::Cancelled;
                 }
                 std::swap(bone->constraints[index], bone->constraints[to]);
                 return OpStatus::Finished;
               });
  rig_operator("armature.constraint_move_to", "Move Bone Constraint",
               "Move a constraint in the stack; Dynamics stays last",
               bone_layer_active, [constraint_bone](Context &C) {
                 Bone *bone = constraint_bone(C);
                 const int index = op_arg_int(C, "index", -1);
                 int to = op_arg_int(C, "to", -1);
                 if (!bone || index < 0 || index >= int(bone->constraints.size()) ||
                     bone->constraints[index].type == BoneConstraintType::Dynamics)
                 {
                   return OpStatus::Cancelled;
                 }
                 /* Nothing goes below Dynamics. */
                 int last = int(bone->constraints.size()) - 1;
                 if (bone->constraints.back().type == BoneConstraintType::Dynamics) {
                   last--;
                 }
                 to = std::clamp(to, 0, last);
                 if (to == index) {
                   return OpStatus::Cancelled;
                 }
                 BoneConstraint moved = std::move(bone->constraints[index]);
                 bone->constraints.erase(bone->constraints.begin() + index);
                 bone->constraints.insert(bone->constraints.begin() + to, std::move(moved));
                 return OpStatus::Finished;
               });
  rig_operator("armature.dynamics_bake", "Bake Dynamics",
               "Bake bone dynamics into keys and switch the Dynamics constraints off. A bone a driver sets keeps its springs, with the strand it is in",
               [](Context &C) { return C.document != nullptr; },
               [](Context &C) {
                 Layer *active = document_active_layer(*C.document);
                 Layer *only = op_arg_bool(C, "all") || !active || !active->is_bone_layer() ? nullptr : active;
                 DynamicsBakeNotes notes;
                 const int keys = dynamics_bake(*C.document, only, &notes);
                 const auto joined = [](const std::vector<std::string> &names) {
                   std::string all;
                   for (const std::string &name : names) {
                     all += (all.empty() ? "" : ", ") + name;
                   }
                   return all;
                 };
                 std::string springs_kept;
                 const auto keep = [](const std::vector<std::string> &names) { return names.size() == 1 ? " keeps its" : " keep their"; };
                 const auto also = [&](const std::string &what) { springs_kept += (springs_kept.empty() ? "" : "; ") + what; };
                 if (!notes.driven.empty()) {
                   also(joined(notes.driven) + keep(notes.driven) + " springs, set by a driver" +
                        (notes.strand.empty() ? "" : ", and so does the rest of the strand (" + joined(notes.strand) + ")"));
                 }
                 if (!notes.chain.empty()) {
                   also(joined(notes.chain) + keep(notes.chain) + " springs, as a driver sets " + joined(notes.chain_driven) +
                        " in the same pinned chain");
                 }
                 if (!notes.around.empty()) {
                   also(joined(notes.around) + keep(notes.around) + " springs too, in the pinned chain " +
                        (notes.driven.size() == 1 && notes.chain.empty() ? notes.driven.front() + " hangs" : "they hang") + " from");
                 }
                 if (!notes.kept_differ.empty()) {
                   also(joined(notes.kept_differ) + (notes.kept_differ.size() == 1 ? " swings" : " swing") +
                        " a little differently on the bones baked");
                 }
                 if (keys == 0) {
                   report(ReportType::Warning, springs_kept.empty() ? "No bone has dynamics to bake" : "Nothing baked: " + springs_kept);
                   return OpStatus::Cancelled;
                 }
                 std::string lost;
                 if (!notes.differ.empty()) {
                   lost += ": " + joined(notes.differ) + (notes.differ.size() == 1 ? " moves" : " move") +
                           " a little differently, held by other constraints";
                 }
                 if (!notes.stopped.empty()) {
                   for (std::string &name : notes.stopped) {
                     name = name.empty() ? std::string("the mainline") : "\"" + name + "\"";
                   }
                   lost += (lost.empty() ? ": " : "; ") + std::string("the springs stop in ") + joined(notes.stopped) +
                           " too, not baked there";
                 }
                 const std::string with =
                     notes.chained.empty() ? std::string() : " (" + joined(notes.chained) + " too, as IK turned them)";
                 report(lost.empty() ? ReportType::Info : ReportType::Warning, "Baked " + std::to_string(keys) + " keys" + with + lost +
                                                                                     (springs_kept.empty() ? "" : "; " + springs_kept));
                 /* Show the frame from its new keys. */
                 animation_evaluate(*C.document, C.document->frame_current);
                 return OpStatus::Finished;
               });
  {
    OperatorType ot;
    ot.idname = "armature.dynamics_clear_cache";
    ot.name = "Clear Dynamics Cache";
    ot.description = "Simulate the bone dynamics again from the start";
    ot.flag = OPTYPE_REGISTER;
    ot.exec = [](Context &C) {
      dynamics_clear_cache();
      animation_evaluate(*C.document, C.document->frame_current);
      return OpStatus::Finished;
    };
    operators().add(std::move(ot));
  }

  /* Shift A's three kinds, each its own undo step, at the 2D cursor; the
   * ViewportActionPanel can change them after. Only with the bone layer itself active: on a drawing inside it, Shift A
   * is the drawing's Add menu. */
  const auto place_props = [](std::vector<OpProperty> more) {
    OpProperty name;
    name.name = "name";
    name.label = "Name";
    name.description = "The new bone's name (made unique with .001 and so on)";
    name.kind = OpProperty::Kind::String;
    std::vector<OpProperty> props = {
        name, op_float_property("x", "Location X", "Where it goes, across (the bone layer's space)", "0", -1e4f, 1e4f,
                                0.01f),
        op_float_property("y", "Y", "Where it goes, up (the bone layer's space)", "0", -1e4f, 1e4f, 0.01f)};
    for (OpProperty &p : more) {
      props.push_back(std::move(p));
    }
    return props;
  };
  const OpProperty length_prop = op_float_property("length", "Length", "How long the bone is", "0.5", 1e-3f, 1e4f, 0.01f);
  const OpProperty angle_prop =
      op_float_property("angle", "Angle", "Which way it points, in degrees (90 is up)", "90", -360.0f, 360.0f, 1.0f);
  const auto bone_kind_add = [](BoneType type) {
    return [type](Context &C) {
      if (!on_setup_frame(C)) {
        return OpStatus::Cancelled;
      }
      Document &doc = *C.document;
      Layer &armature = *document_active_layer(doc);
      /* x and y in the bone layer's space; not given, the 2D cursor's place there. */
      const float2 cursor = layer_world_transform(doc, armature.id).inverted().apply(C.wm->tool_settings.cursor);
      const float2 at(op_has_arg(C, "x") ? op_arg_float(C, "x", cursor.x) : cursor.x,
                      op_has_arg(C, "y") ? op_arg_float(C, "y", cursor.y) : cursor.y);
      if (!std::isfinite(at.x) || !std::isfinite(at.y) || std::abs(at.x) > 1e6f || std::abs(at.y) > 1e6f) {
        return OpStatus::Cancelled;
      }
      const float length = std::clamp(op_arg_float(C, "length", 0.5f), 1e-3f, 1e4f);
      const float degrees = op_arg_float(C, "angle", 90.0f);
      const float turn = (std::isfinite(degrees) ? degrees : 90.0f) * float(std::numbers::pi) / 180.0f;
      const char *base = type == BoneType::Pin ? "Pin" : type == BoneType::Controller2D ? "Controller" : "Bone";
      const std::string asked = op_arg(C, "name");
      Bone *bone = armature_add_bone(armature, asked.empty() ? base : asked, at,
                                     at + float2(std::cos(turn), std::sin(turn)) * length, 0);
      /* Its place is its setup at once (on frame 0 an edit's recording would make it so): a controller's knob would
       * otherwise be worked out from a rest that isn't there yet. */
      bone_take_setup(*bone);
      if (type == BoneType::Controller2D) {
        bone->type = BoneType::Controller2D;
        bone->controller_size_auto = true;
        bone->controller_box_angle = 0.0f;
        controller_fit_size(*bone);
      }
      else if (type == BoneType::Pin) {
        bone->type = BoneType::Pin;
      }
      op_arg_used(C, "name", asked.empty() ? base : asked);
      op_arg_used(C, "x", std::to_string(at.x));
      op_arg_used(C, "y", std::to_string(at.y));
      animation_evaluate(doc, doc.frame_current);
      return OpStatus::Finished;
    };
  };
  rig_operator("armature.bone_primitive_add", "Add Bone",
               "Add a bone at the 2D cursor",
               bone_layer_active, bone_kind_add(BoneType::Regular), place_props({length_prop, angle_prop}));
  rig_operator("armature.controller_add", "Add 2 Axis Controller",
               "Add a 2 Axis Controller at the 2D cursor",
               bone_layer_active, bone_kind_add(BoneType::Controller2D), place_props({}));
  rig_operator("armature.pin_add", "Add Pin",
               "Add a Pin, a single point, at the 2D cursor", bone_layer_active,
               bone_kind_add(BoneType::Pin), place_props({}));
  /* Shift A on the bone layer: its Add menu at the mouse, the kind picked last under it. */
  {
    OperatorType ot;
    ot.idname = "armature.add_menu";
    ot.name = "Add";
    ot.description = "Add a Bone, 2 Axis Controller or Pin (Shift A)";
    ot.flag = OPTYPE_REGISTER;
    ot.poll = [bone_layer_active](Context &C) { return C.wm && bone_layer_active(C); };
    ot.exec = [](Context &C) {
      C.wm->menu_request = "bone_add";
      return OpStatus::Finished;
    };
    operators().add(std::move(ot));
  }

  rig_operator("armature.extrude", "Extrude Bones",
               "Grow a connected bone from each selected tip, then move it (E)",
               bone_layer_active, [](Context &C) {
                 if (!on_setup_frame(C)) {
                   return OpStatus::Cancelled;
                 }
                 Layer &armature = *active_armature(C);
                 const std::vector<BonePose> poses = armature_pose(armature);
                 struct Grow {
                   uint64_t from;
                   bool from_tail;
                   float2 at;
                 };
                 std::vector<Grow> grows;
                 for (size_t i = 0; i < armature.bones.size(); i++) {
                   const Bone &b = armature.bones[i];
                   if (bone_is_point(b)) {
                     /* From a pin, or a controller's knob (at rest here, on the setup frame). */
                     if (b.selected || bone_head_selected(armature, b)) {
                       grows.push_back({b.id, true, poses[i].head});
                     }
                   }
                   else if (bone_tail_selected(armature, b)) {
                     grows.push_back({b.id, true, poses[i].tail});
                   }
                   else if (bone_head_selected(armature, b) && !(b.connected && bone_find(armature, b.parent))) {
                     grows.push_back({b.id, false, poses[i].head});
                   }
                 }
                 if (grows.empty()) {
                   report(ReportType::Warning, "Select a bone or a bone end to extrude from");
                   return OpStatus::Cancelled;
                 }
                 std::vector<uint64_t> grown;
                 for (const Grow &g : grows) {
                   const Bone *from = bone_find(armature, g.from);
                   const uint64_t parent = g.from_tail ? from->id : from->parent;
                   const std::string name = from->name;
                   const BonePose *pp = bone_pose_find(poses, parent);
                   /* It starts with no length; the move that follows gives it one. It points the
                    * parent's way, for a sensible angle if the move is cancelled. */
                   const float2 dir = pp ? normalize(pp->setup_tail - pp->setup_head) : float2(0.0f, 1.0f);
                   Bone *bone = armature_add_bone(armature, name, g.at, g.at + dir * 1e-3f, parent);
                   bone->length = 0.0f;
                   /* Nothing connects to a pin: the new bone hangs from it with an offset. */
                   bone->connected = g.from_tail && !bone_is_point(*bone_find(armature, g.from));
                   grown.push_back(bone->id);
                   /* X mirror: the other side grows a bone too, named to match; the move that
                    * follows mirrors it. */
                   const uint64_t other = bone_mirror_id(armature, g.from);
                   const bool other_grows = std::any_of(grows.begin(), grows.end(),
                                                        [&](const Grow &x) { return x.from == other; });
                   if (armature.mirror_x && other != g.from && !other_grows) {
                     const std::string new_name = bone->name;
                     const bool connected = bone->connected;
                     const Bone *o = bone_find(armature, other);
                     const BonePose *op = bone_pose_find(poses, other);
                     const float2 at = g.from_tail && !bone_is_point(*o) ? op->setup_tail : op->setup_head;
                     const uint64_t o_parent = g.from_tail ? o->id : o->parent;
                     const float2 o_dir = float2(-dir.x, dir.y);
                     Bone *twin = armature_add_bone(armature, bone_mirror_name(new_name), at, at + o_dir * 1e-3f, o_parent);
                     twin->length = 0.0f;
                     twin->connected = connected;
                   }
                 }
                 /* Only the new tips are selected, so the move drags them out. */
                 picks_leave_for_new_bones(*C.document, armature);
                 for (const uint64_t id : grown) {
                   bone_find(armature, id)->select_tail = true;
                 }
                 C.wm->transform_request = 'G';
                 return OpStatus::Finished;
               });

  rig_operator("armature.subdivide", "Subdivide",
               "Split each selected bone into a chain of connected bones",
               bone_layer_active, [](Context &C) {
                 if (!on_setup_frame(C)) {
                   return OpStatus::Cancelled;
                 }
                 Layer &armature = *active_armature(C);
                 const int pieces = std::clamp(op_arg_int(C, "number_cuts", 1), 1, 100) + 1;
                 std::vector<uint64_t> picked;
                 for (const Bone &b : armature.bones) {
                   if ((b.selected || b.select_head || b.select_tail) && !bone_is_pin(b)) {
                     picked.push_back(b.id);
                   }
                 }
                 if (picked.empty()) {
                   report(ReportType::Warning, "Select bones to subdivide (a pin is one point)");
                   return OpStatus::Cancelled;
                 }
                 if (armature.mirror_x) {
                   for (size_t i = 0, count = picked.size(); i < count; i++) {
                     const uint64_t other = bone_mirror_id(armature, picked[i]);
                     if (std::find(picked.begin(), picked.end(), other) == picked.end()) {
                       picked.push_back(other);
                     }
                   }
                 }
                 std::vector<std::string> handed_on;
                 for (const uint64_t id : picked) {
                   Bone &first = *bone_find(armature, id);
                   const float whole = first.length, piece = whole / float(pieces);
                   const std::string name = first.name;
                   first.length = piece;
                   std::vector<uint64_t> children;
                   for (const Bone &child : armature.bones) {
                     if (child.parent == id) {
                       children.push_back(child.id);
                     }
                   }
                   /* The pieces run on along the bone, each connected to the one before. */
                   uint64_t previous = id;
                   std::vector<uint64_t> pieces_made;
                   for (int k = 1; k < pieces; k++) {
                     Bone bone;
                     bone.id = armature.next_bone_id++;
                     pieces_made.push_back(bone.id);
                     bone.name = armature_unique_bone_name(armature, name);
                     bone.parent = previous;
                     bone.connected = true;
                     bone.position = {piece, 0.0f};
                     bone.length = piece;
                     bone.strength = bone_find(armature, id)->strength;
                     bone.color_set = bone_find(armature, id)->color_set;
                     bone.custom_colors = bone_find(armature, id)->custom_colors;
                     bone.collections = bone_find(armature, id)->collections;
                     bone_select(bone, true);
                     previous = bone.id;
                     armature.bones.push_back(std::move(bone));
                   }
                   /* Keyed longer or shorter against its width, every piece is: what hangs from a bone takes only its
                    * width's size, and any flip (BonePose::carry). */
                   const Channel<float2> sizes = bone_find(armature, id)->scale_keys;
                   for (Bone &piece_bone : armature.bones) {
                     if (std::find(pieces_made.begin(), pieces_made.end(), piece_bone.id) == pieces_made.end()) {
                       continue;
                     }
                     piece_bone.scale_keys = sizes;
                     channel_values_map(piece_bone.scale_keys, [](float2 v) {
                       const float across = std::max(std::fabs(v.x), 1e-9f);
                       return float2(1.0f, across > 1e-6f ? std::fabs(v.y) / across : 1.0f);
                     });
                   }
                   /* What follows its tail, or bends along its curve, goes on to the last piece's. */
                   std::vector<Layer *> below;
                   layers_below(armature, below);
                   for (Layer *layer : below) {
                     if (layer_armature(*C.document, layer->id) != &armature) {
                       continue;
                     }
                     if (layer->parent_bone == id && layer->parent_bone_attach == BoneAttach::Tail) {
                       layer->parent_bone = previous;
                     }
                     else if (layer->parent_bone == id && !layer_curve_chain(armature, *layer).empty() &&
                              (layer->parent_bone_chain_end == 0 || layer->parent_bone_chain_end == id))
                     {
                       layer->parent_bone_chain_end = previous;
                     }
                     else if (layer->parent_bone_chain_end == id) {
                       layer->parent_bone_chain_end = previous;
                     }
                   }
                   /* The old bone's children now hang from the last piece, where they were; but one that keeps its
                    * distance from the old bone's base stays on the first, whose base that is: on the last one it would
                    * go out with every piece before it as they stretch. */
                   for (Bone &child : armature.bones) {
                     if (std::find(children.begin(), children.end(), child.id) != children.end()) {
                       if (bone_keeps_end(child) && !child.connected && !bone_is_controller(child) &&
                           child.position.x <= 0.5f * whole)
                       {
                         continue;
                       }
                       child.position.x -= piece * float(pieces - 1);
                       child.parent = previous;
                     }
                   }
                   /* So do the bones of the bone layers inside that hang from it. */
                   const auto hand_on = [&](auto &&self, Layer &layer) -> void {
                     for (Bone &child : layer.bones) {
                       if (child.outer_bone == id && child.outer_layer == armature.id &&
                           !(bone_keeps_end(child) && !bone_is_controller(child) && child.position.x <= 0.5f * whole))
                       {
                         bone_outer_parent_set(*C.document, layer, child, armature, previous, child.follow_knob);
                       }
                     }
                     for (Layer &inside : layer.children) {
                       self(self, inside);
                     }
                   };
                   for (Layer &inside : armature.children) {
                     hand_on(hand_on, inside);
                   }
                   /* What reaches with its tip, a Stretch To or an IK End (not one at the bone's head), is the last piece's: on the
                    * first the pieces after it would hang past the point it reaches. */
                   Bone &from = *bone_find(armature, id), &last = *bone_find(armature, previous);
                   for (size_t k = 0; k < from.constraints.size();) {
                     BoneConstraint &c = from.constraints[k];
                     if (c.type != BoneConstraintType::StretchTo && (c.type != BoneConstraintType::IKEnd || c.ik_head)) {
                       k++;
                       continue;
                     }
                     handed_on.push_back(from.name + "'s " + bone_constraint_name(c.type) + " to " + last.name);
                     /* (With the drivers on its numbers, and those that read them.) */
                     drivers_follow(*C.document);
                     const std::string was = "bones[\"" + from.name + "\"].constraints[" + std::to_string(k) + "].";
                     const std::string now = "bones[\"" + last.name + "\"].constraints[" + std::to_string(last.constraints.size()) + "].";
                     const auto hand_on = [&](DriverRef &ref) {
                       if (ref.layer == armature.id && ref.path.rfind(was, 0) == 0) {
                         ref.path = now + ref.path.substr(was.size());
                         ref.bone = last.id;
                       }
                     };
                     for (Driver &d : C.document->drivers) {
                       hand_on(d.target);
                       for (DriverVar &v : d.vars) {
                         hand_on(v.source);
                       }
                     }
                     last.constraints.push_back(std::move(c));
                     from.constraints.erase(from.constraints.begin() + std::ptrdiff_t(k));
                     drivers_follow(*C.document);
                   }
                   bone_select(from, true);
                 }
                 if (!handed_on.empty()) {
                   report(ReportType::Info, "Moved " + names_joined(handed_on) + (handed_on.size() == 1 ? ", the last piece" : ", the last pieces"));
                 }
                 return OpStatus::Finished;
               });

  register_curve_operators();
  register_ik_operators();
  rig_operator("armature.bone_convert", "Convert Bone",
               "Make the selected bones Regular, 2 Axis Controllers or Pins",
               bone_layer_active, [](Context &C) {
                 if (!on_setup_frame(C)) {
                   return OpStatus::Cancelled;
                 }
                 Document &doc = *C.document;
                 if (!doc.action.empty()) {
                   report_banner(ReportType::Warning, "Go back to the mainline to convert bones");
                   return OpStatus::Cancelled;
                 }
                 const std::string to = op_arg(C, "type", "CONTROLLER_2D");
                 if (to != "REGULAR" && to != "CONTROLLER_2D" && to != "PIN") {
                   report(ReportType::Error, "type is REGULAR, CONTROLLER_2D or PIN");
                   return OpStatus::Cancelled;
                 }
                 Layer &armature = *active_armature(C);
                 std::vector<uint64_t> picked;
                 for (const Bone &b : armature.bones) {
                   if (b.selected || b.select_head || b.select_tail) {
                     picked.push_back(b.id);
                   }
                 }
                 if (picked.empty()) {
                   report(ReportType::Warning, "Select bones to convert");
                   return OpStatus::Cancelled;
                 }
                 const BoneType type = to == "CONTROLLER_2D" ? BoneType::Controller2D
                                       : to == "PIN"           ? BoneType::Pin
                                                               : BoneType::Regular;
                 int converted = 0;
                 for (const uint64_t id : picked) {
                   const Bone *b = bone_find(armature, id);
                   /* Already that type: nothing to do. */
                   if (!b || b->type == type) {
                     continue;
                   }
                   /* A controller made Regular or a Pin turns the actions named after it: never a knob's side. */
                   if (bone_is_controller(*b) && type != BoneType::Controller2D) {
                     if (const std::string why = controller_side_named(armature, b->name, b); !why.empty()) {
                       report(ReportType::Warning, why + ": rename that action first");
                       continue;
                     }
                   }
                   converted++;
                   const std::string note = to == "CONTROLLER_2D" ? bone_convert_to_controller(doc, armature.id, id)
                                            : to == "PIN"           ? bone_convert_to_pin(doc, armature.id, id)
                                                                    : bone_convert_to_regular(doc, armature.id, id);
                   if (!note.empty()) {
                     report(ReportType::Warning, note);
                   }
                 }
                 if (!converted) {
                   if (std::all_of(picked.begin(), picked.end(), [&](uint64_t id) {
                         const Bone *b = bone_find(armature, id);
                         return !b || b->type == type;
                       }))
                   {
                     report(ReportType::Warning, std::string("The selected bones are ") +
                                                     (type == BoneType::Controller2D ? "2 Axis Controllers"
                                                      : type == BoneType::Pin        ? "Pins"
                                                                                     : "Regular") +
                                                     " already");
                   }
                   return OpStatus::Cancelled;
                 }
                 return OpStatus::Finished;
               },
               [] {
                 OpProperty type;
                 type.name = "type";
                 type.label = "Type";
                 type.description = "What the bones become";
                 type.items = {{"REGULAR", "Regular"}, {"CONTROLLER_2D", "2 Axis Controller"}, {"PIN", "Pin"}};
                 type.fallback = "CONTROLLER_2D";
                 return std::vector<OpProperty>{type};
               }());

  /* The active bone when it is a controller; a report when not. */
  const auto active_controller = [](Context &C) -> Bone * {
    Layer *armature = active_armature(C);
    Bone *knob = armature ? bone_find(*armature, armature->active_bone) : nullptr;
    if (!knob || !bone_is_controller(*knob)) {
      report(ReportType::Warning, "The active bone isn't a 2 Axis Controller");
      return nullptr;
    }
    return knob;
  };

  rig_operator("armature.controller_side", "Set Controller Action",
               "Put an action in a side of the 2 Axis Controller",
               bone_layer_active, [active_controller](Context &C) {
                 Bone *knob = active_controller(C);
                 if (!knob) {
                   return OpStatus::Cancelled;
                 }
                 const int side = controller_side_from_id(op_arg(C, "side", "RIGHT"));
                 std::string why;
                 if (!controller_side_set(*C.document, active_armature(C)->id, knob->id, side, op_arg(C, "action"), &why)) {
                   report(ReportType::Warning, why);
                   return OpStatus::Cancelled;
                 }
                 return OpStatus::Finished;
               });

  rig_operator("armature.controller_action_new", "New Controller Action",
               "Make a new action for a side of the 2 Axis Controller and open it",
               bone_layer_active, [active_controller](Context &C) {
                 Bone *knob = active_controller(C);
                 if (!knob) {
                   return OpStatus::Cancelled;
                 }
                 const int side = controller_side_from_id(op_arg(C, "side", "RIGHT"));
                 Document &doc = *C.document;
                 if (side < 0 || !doc.action.empty()) {
                   report(ReportType::Warning, "Go back to the mainline to make a controller's actions");
                   return OpStatus::Cancelled;
                 }
                 const uint64_t owner = active_armature(C)->id, id = knob->id;
                 /* Named after the knob's side, never a bone's name (it would be that bone's own action). */
                 const std::string name = document_action_new(
                     doc, owner, controller_action_name_free(*layer_find(doc, owner), knob->name + " " + controller_side_name(side)));
                 if (name.empty()) {
                   return OpStatus::Cancelled;
                 }
                 bone_find(*layer_find(doc, owner), id)->controller_actions[side] = name;
                 controllers_update(doc);
                 return OpStatus::Finished;
               });

  rig_operator("armature.controller_mirror", "Mirror Controller Side",
               "Make a controller side as the mirror of the side across",
               bone_layer_active, [active_controller](Context &C) {
                 Bone *knob = active_controller(C);
                 if (!knob) {
                   return OpStatus::Cancelled;
                 }
                 const int side = controller_side_from_id(op_arg(C, "side", "LEFT"));
                 Document &doc = *C.document;
                 if (side != CONTROLLER_LEFT && side != CONTROLLER_RIGHT) {
                   report(ReportType::Warning, "Only Left and Right mirror into each other");
                   return OpStatus::Cancelled;
                 }
                 if (!doc.action.empty()) {
                   report(ReportType::Warning, "Go back to the mainline to mirror a controller's actions");
                   return OpStatus::Cancelled;
                 }
                 const std::string from = knob->controller_actions[controller_side_opposite(side)];
                 if (from.empty()) {
                   report(ReportType::Warning, std::string("Pick an action for ") +
                                                   controller_side_name(controller_side_opposite(side)) + " first");
                   return OpStatus::Cancelled;
                 }
                 const uint64_t owner = active_armature(C)->id, id = knob->id;
                 /* Into the mirrored name, unless a side can't hold that (a bone's own action, a fix, another side's):
                  * then a new action named after this side, so nothing is made or replaced to be refused after. */
                 const Layer &rig = *layer_find(doc, owner);
                 std::string to = bone_mirror_name(from);
                 if (to == from || !controller_side_refusal(rig, knob->name, side, to).empty()) {
                   to = controller_action_name_free(rig, knob->name + " " + controller_side_name(side));
                 }
                 std::string text = "Mirrored " + from + " into " + to;
                 for (const std::string &note : document_action_mirror(doc, owner, from, to)) {
                   text += "; " + note;
                 }
                 std::string why;
                 if (!controller_side_set(doc, owner, id, side, to, &why)) {
                   report(ReportType::Warning, why);
                   return OpStatus::Cancelled;
                 }
                 report(ReportType::Info, text);
                 return OpStatus::Finished;
               });

  /* --- A regular or pin bone's action bone actions, in a slot each way (the Bone Actions tab's Actions). --------- */

  /* The active bone when it can turn actions (not a controller); a report when not. */
  const auto active_turner = [](Context &C) -> Bone * {
    Layer *armature = active_armature(C);
    Bone *bone = armature ? bone_find(*armature, armature->active_bone) : nullptr;
    if (!bone || bone_is_controller(*bone)) {
      report(ReportType::Warning, "The active bone isn't a regular or pin bone");
      return nullptr;
    }
    return bone;
  };
  /* A setting's word is one there is (or it isn't given); a report when not. */
  const auto word_known = [](Context &C, const char *arg, std::initializer_list<const char *> words) {
    const std::string given = op_arg(C, arg);
    std::string all;
    for (const char *w : words) {
      if (!op_has_arg(C, arg) || given == w) {
        return true;
      }
      all += (all.empty() ? "" : ", ") + std::string(w);
    }
    report(ReportType::Warning, std::string(arg) + " is one of " + all);
    return false;
  };
  /* direction=CCW (counterclockwise, slot 0) or CW. */
  const auto turn_slot = [](Context &C) {
    return op_arg(C, "direction", "CCW") == "CW" ? 1 : 0;
  };
  /* The bone's turn keys in action `name`, to change: the timeline's while it is open, else those put away. */
  const auto turn_keys_edit = [](Document &doc, Layer &owner, Bone &bone,
                                 const std::string &name) -> std::vector<Key<float>> & {
    if (doc.action == name && doc.action_layer == owner.id) {
      return bone.angle_keys.keys;
    }
    return bone.angle_keys.actions[name];
  };
  /* Keys `frame` to `value`, in frame order. */
  const auto turn_key_put = [](std::vector<Key<float>> &keys, int frame, float value) {
    auto it = std::find_if(keys.begin(), keys.end(), [&](const Key<float> &k) { return k.frame >= frame; });
    if (it != keys.end() && it->frame == frame) {
      it->value = value;
      return;
    }
    Key<float> k;
    k.frame = frame;
    k.value = value;
    keys.insert(it, k);
  };
  /* The turn keys made to end at `reach` (radians, signed): all of them scaled, so the turns between keep their share;
   * with none, keyed there on frame `frame` (and the setup on 0 while it is open). */
  const auto turn_reach_set = [turn_key_put](std::vector<Key<float>> &keys, int frame, float reach, bool open) {
    const float last = keys.empty() ? 0.0f : keys.back().value;
    if (std::fabs(last) < 1e-6f) {
      turn_key_put(keys, keys.empty() || keys.back().frame == 0 ? frame : keys.back().frame, reach);
      if (open) {
        turn_key_put(keys, 0, 0.0f);
      }
    }
    else {
      for (Key<float> &k : keys) {
        k.value *= reach / last;
      }
    }
    channel_keys_changed();
  };
  /* A name of its own for an action let go of a bone (no longer named after it). */
  /* `base`, else numbered: no action's of `owner` nor of a bone layer around or inside it. */
  const auto free_name = [](const Document &doc, const Layer &owner, const std::string &base) {
    std::string name = base;
    for (int i = 1; std::find(owner.actions.begin(), owner.actions.end(), name) != owner.actions.end() ||
                    action_name_nested_owner(doc, owner, name);
         i++)
    {
      name = base + " " + std::to_string(i);
    }
    return name;
  };
  /* The bone's name for a new action of its own: its name, else its name with " 2", not one a bone layer around or
   * inside has an action of (their keys would mix); "" with both taken. */
  const auto own_name = [](const Document &doc, const Layer &owner, const Bone &bone) {
    for (const std::string &name : {bone.name, bone.name + " 2"}) {
      if (std::find(owner.actions.begin(), owner.actions.end(), name) == owner.actions.end() &&
          !action_name_nested_owner(doc, owner, name))
      {
        return name;
      }
    }
    return std::string();
  };

  rig_operator("armature.bone_turn_action_new", "New Turn Action",
               "Make an action bone action turning the bone one way and open it",
               bone_layer_active, [active_turner, turn_slot, turn_key_put, own_name, word_known](Context &C) {
                 Bone *bone = active_turner(C);
                 if (!bone || !word_known(C, "direction", {"CCW", "CW"})) {
                   return OpStatus::Cancelled;
                 }
                 Document &doc = *C.document;
                 Layer &owner = *active_armature(C);
                 const BoneTurnSlots slots = bone_turn_slots(doc, owner, *bone);
                 const int slot = slots.full_turn ? 0 : turn_slot(C);
                 if (!slots.action[size_t(slot)].empty()) {
                   report(ReportType::Warning, "That way has an action: " + slots.action[size_t(slot)]);
                   return OpStatus::Cancelled;
                 }
                 const std::string name = own_name(doc, owner, *bone);
                 if (name.empty()) {
                   report(ReportType::Warning, bone->name + " and " + bone->name + " 2 are taken");
                   return OpStatus::Cancelled;
                 }
                 const uint64_t owner_id = owner.id, bone_id = bone->id;
                 owner.actions.push_back(name);
                 document_set_action(doc, owner_id, name);
                 Bone &b = *bone_find(*layer_find(doc, owner_id), bone_id);
                 std::vector<Key<float>> &keys = b.angle_keys.keys;
                 const int frame = slots.full_turn ? 36 : 10;
                 turn_key_put(keys, 0, 0.0f);
                 turn_key_put(keys, frame, slots.full_turn ? 2.0f * PI : (slot == 0 ? 0.5f : -0.5f) * PI);
                 channel_keys_changed();
                 doc.frame_current = frame;
                 animation_evaluate(doc, frame);
                 return OpStatus::Finished;
               });

  rig_operator("armature.bone_turn_action", "Set Turn Action",
               "Use an action as the bone's turning action one way",
               bone_layer_active,
               [active_turner, turn_slot, turn_keys_edit, turn_reach_set, free_name, own_name, word_known](Context &C) {
                 Bone *bone = active_turner(C);
                 if (!bone || !word_known(C, "direction", {"CCW", "CW"})) {
                   return OpStatus::Cancelled;
                 }
                 Document &doc = *C.document;
                 Layer &owner = *active_armature(C);
                 const uint64_t owner_id = owner.id, bone_id = bone->id;
                 const BoneTurnSlots slots = bone_turn_slots(doc, owner, *bone);
                 const int slot = slots.full_turn ? 0 : turn_slot(C);
                 const std::string now = slots.action[size_t(slot)], action = op_arg(C, "action");
                 if (action == now) {
                   return OpStatus::Cancelled;
                 }
                 if (!action.empty()) {
                   if (std::find(owner.actions.begin(), owner.actions.end(), action) == owner.actions.end()) {
                     report(ReportType::Warning, "No action named " + action);
                     return OpStatus::Cancelled;
                   }
                   if (bone_fix_find(owner, action) || controller_of_action(owner, action) ||
                       controller_dial_of_action(owner, action))
                   {
                     report(ReportType::Warning, action + " is already played by a bone or is a fix");
                     return OpStatus::Cancelled;
                   }
                   /* Keyed turning the bone the other way, it belongs in the other slot. */
                   const std::vector<Key<float>> *keys = bone_turn_keys(doc, owner, *bone, action);
                   const float last = keys && !keys->empty() ? keys->back().value : 0.0f;
                   if (!slots.full_turn && last * (slot == 0 ? 1.0f : -1.0f) < -1e-6f) {
                     report(ReportType::Warning, action + " turns " + bone->name + " the other way");
                     return OpStatus::Cancelled;
                   }
                 }
                 /* What is there now lets go first, so its name is free. */
                 if (!now.empty()) {
                   document_action_rename(doc, owner_id, now, free_name(doc, owner, now + " (unlinked)"));
                 }
                 if (action.empty()) {
                   return OpStatus::Finished;
                 }
                 Layer &o = *layer_find(doc, owner_id);
                 const bool open = doc.action == action && doc.action_layer == owner_id;
                 const int length = int(std::lround(action_length(o, action, open)));
                 const std::string name = own_name(doc, o, *bone_find(o, bone_id));
                 if (name.empty() || !document_action_rename(doc, owner_id, action, name)) {
                   report(ReportType::Warning, "Can't name it after " + bone->name);
                   return OpStatus::Cancelled;
                 }
                 /* Not turning the bone yet: it does now, 90 degrees that way by its last frame (a whole turn with Full
                  * Turn). */
                 Layer &o2 = *layer_find(doc, owner_id);
                 Bone &b = *bone_find(o2, bone_id);
                 std::vector<Key<float>> &keys = turn_keys_edit(doc, o2, b, name);
                 if (keys.empty() || std::fabs(keys.back().value) < 1e-6f) {
                   const float reach = slots.full_turn ? 2.0f * PI : (slot == 0 ? 0.5f : -0.5f) * PI;
                   turn_reach_set(keys, length > 0 ? length : 10, reach, open);
                 }
                 animation_evaluate(doc, doc.frame_current);
                 return OpStatus::Finished;
               });

  rig_operator("armature.bone_turn_mirror", "Mirror Turn Action",
               "Make the bone's action one way as a mirror of the other way",
               bone_layer_active, [active_turner, turn_slot, own_name, word_known](Context &C) {
                 Bone *bone = active_turner(C);
                 if (!bone || !word_known(C, "direction", {"CCW", "CW"})) {
                   return OpStatus::Cancelled;
                 }
                 Document &doc = *C.document;
                 if (!doc.action.empty()) {
                   report(ReportType::Warning, "Go back to the mainline to mirror an action");
                   return OpStatus::Cancelled;
                 }
                 Layer &owner = *active_armature(C);
                 const BoneTurnSlots slots = bone_turn_slots(doc, owner, *bone);
                 const int slot = turn_slot(C);
                 const std::string from = slots.action[size_t(1 - slot)];
                 if (slots.full_turn || from.empty() || !slots.action[size_t(slot)].empty()) {
                   report(ReportType::Warning, "Mirror makes an empty way from an action the other way");
                   return OpStatus::Cancelled;
                 }
                 const std::string to = own_name(doc, owner, *bone);
                 if (to.empty()) {
                   return OpStatus::Cancelled;
                 }
                 const uint64_t owner_id = owner.id, bone_id = bone->id;
                 std::string text = "Mirrored " + from + " into " + to;
                 for (const std::string &note : document_action_mirror(doc, owner_id, from, to)) {
                   text += "; " + note;
                 }
                 /* The bone turns the other way in it, whatever a partner (_L, _R) got. */
                 Bone &b = *bone_find(*layer_find(doc, owner_id), bone_id);
                 std::vector<Key<float>> turned = b.angle_keys.actions[from];
                 for (Key<float> &k : turned) {
                   k.value = -k.value;
                 }
                 b.angle_keys.actions[to] = std::move(turned);
                 channel_keys_changed();
                 animation_evaluate(doc, doc.frame_current);
                 report(ReportType::Info, text);
                 return OpStatus::Finished;
               });

  rig_operator("armature.bone_turns", "Turns",
               "How the bone's actions turn it: Each Way or Looping",
               bone_layer_active, [active_turner, turn_keys_edit, turn_reach_set, word_known](Context &C) {
                 Bone *bone = active_turner(C);
                 if (!bone || !word_known(C, "mode", {"BOTH", "FULL"})) {
                   return OpStatus::Cancelled;
                 }
                 Document &doc = *C.document;
                 Layer &owner = *active_armature(C);
                 const BoneTurnSlots slots = bone_turn_slots(doc, owner, *bone);
                 const bool full = op_arg(C, "mode", "FULL") == "FULL";
                 if (full == slots.full_turn) {
                   return OpStatus::Cancelled;
                 }
                 if (full && !slots.action[0].empty() && !slots.action[1].empty()) {
                   report(ReportType::Warning, "Looping plays one action: delete or let go of one of them first");
                   return OpStatus::Cancelled;
                 }
                 bone->full_turn = full;
                 for (const std::string &name : slots.action) {
                   if (name.empty()) {
                     continue;
                   }
                   std::vector<Key<float>> &keys = turn_keys_edit(doc, owner, *bone, name);
                   const float way = !keys.empty() && keys.back().value < 0.0f ? -1.0f : 1.0f;
                   turn_reach_set(keys, full ? 36 : 10, way * (full ? 2.0f : 0.5f) * PI,
                                  doc.action == name && doc.action_layer == owner.id);
                 }
                 animation_evaluate(doc, doc.frame_current);
                 return OpStatus::Finished;
               });

  /* --- Slide X, Slide Y and Size: a regular or pin bone's actions played by moving or sizing it. ----------------- */

  /* drive=TURN, SLIDE_X, SLIDE_Y or SIZE; side=0 (Forward, Left, Grow; a turn's counterclockwise) or 1. */
  const auto drive_arg = [](Context &C) { return bone_drive_from_id(op_arg(C, "drive", "SLIDE_X")); };
  const auto side_arg = [](Context &C) { return op_arg_int(C, "side", 0) == 1 ? 1 : 0; };
  const auto drive_known = [word_known](Context &C, bool sides) {
    return word_known(C, "drive", {"TURN", "SLIDE_X", "SLIDE_Y", "SIZE"}) && (!sides || word_known(C, "side", {"0", "1"}));
  };
  /* How far a new action takes the bone, along X or Y or in size, by its last key (frame 10): half the bone's length
   * along it, a quarter across, half again as big or half as big. */
  const auto drive_reach = [](const Bone &bone, BoneDrive drive, int side) {
    const float way = side == 0 ? 1.0f : -1.0f;
    switch (drive) {
      case BoneDrive::SlideX:
        return float2{way * 0.5f * std::max(bone.length, 0.1f), 0.0f};
      case BoneDrive::SlideY:
        return float2{0.0f, way * 0.25f * std::max(bone.length, 0.1f)};
      default:
        return bone_setup_scale(bone) * (side == 0 ? 1.5f : 0.5f);
    }
  };
  /* The bone's keys in `name` that say how far it plays: the timeline's while it is open, else those put away. */
  const auto drive_keys_edit = [](Document &doc, Layer &owner, Bone &bone, BoneDrive drive,
                                  const std::string &name) -> std::vector<Key<float2>> & {
    Channel<float2> &ch = drive == BoneDrive::Size ? bone.scale_keys : bone.position_keys;
    return doc.action == name && doc.action_layer == owner.id ? ch.keys : ch.actions[name];
  };
  const auto drive_key_put = [](std::vector<Key<float2>> &keys, int frame, float2 value) {
    auto it = std::find_if(keys.begin(), keys.end(), [&](const Key<float2> &k) { return k.frame >= frame; });
    if (it != keys.end() && it->frame == frame) {
      it->value = value;
      return;
    }
    Key<float2> k;
    k.frame = frame;
    k.value = value;
    keys.insert(it, k);
  };
  /* Whether the bone's keys in an action go anywhere `drive`'s way: its last key off the setup that way. */
  const auto drive_amount_of = [](const Bone &bone, BoneDrive drive, float2 v) {
    return drive == BoneDrive::SlideX ? v.x : drive == BoneDrive::SlideY ? v.y : bone_size_grown(v, bone_setup_scale(bone));
  };
  /* Keys the bone in `name` going `side`'s way by the action's last frame, where it doesn't go that way yet. */
  const auto drive_reach_key = [drive_reach, drive_keys_edit, drive_key_put, drive_amount_of](
                                   Document &doc, Layer &owner, Bone &bone, BoneDrive drive, int side, const std::string &name) {
    const bool open = doc.action == name && doc.action_layer == owner.id;
    const int length = int(std::lround(action_length(owner, name, open)));
    /* Read before the keys change: while the action is open, the bone's setup comes from them. */
    const float2 setup = drive == BoneDrive::Size ? bone_setup_scale(bone) : float2{};
    const float2 reach = drive_reach(bone, drive, side);
    std::vector<Key<float2>> &keys = drive_keys_edit(doc, owner, bone, drive, name);
    if (!keys.empty() && std::fabs(drive_amount_of(bone, drive, keys.back().value)) >= 1e-6f) {
      return;
    }
    if (keys.empty() || keys.back().frame == 0) {
      drive_key_put(keys, length > 0 ? length : 10, reach);
    }
    else if (drive == BoneDrive::Size) {
      keys.back().value = reach;
    }
    else {
      (drive == BoneDrive::SlideY ? keys.back().value.y : keys.back().value.x) = drive == BoneDrive::SlideY ? reach.y : reach.x;
    }
    if (open) {
      drive_key_put(keys, 0, setup);
    }
    channel_keys_changed();
  };

  rig_operator("armature.bone_drive_action_new", "New Bone Action",
               "Make an action the bone plays as it slides or sizes",
               bone_layer_active, [active_turner, drive_arg, side_arg, drive_reach, drive_keys_edit, drive_key_put,
                                   free_name, drive_known](Context &C) {
                 Bone *bone = active_turner(C);
                 if (!bone || !drive_known(C, true)) {
                   return OpStatus::Cancelled;
                 }
                 const BoneDrive drive = drive_arg(C);
                 if (drive == BoneDrive::Turn) {
                   report(ReportType::Warning, "Turn actions are made by New Turn Action");
                   return OpStatus::Cancelled;
                 }
                 Document &doc = *C.document;
                 Layer &owner = *active_armature(C);
                 const bool loop = drive == BoneDrive::SlideX && bone->slide_loop;
                 const int side = loop ? 0 : side_arg(C);
                 std::string &slot = bone->drive_actions[size_t(drive) - 1][size_t(side)];
                 if (!slot.empty()) {
                   report(ReportType::Warning, "That side has an action: " + slot);
                   return OpStatus::Cancelled;
                 }
                 const std::string name =
                     free_name(doc, owner, controller_action_name_free(owner, bone->name + " " +
                                                                           bone_drive_side_name(drive, side)));
                 slot = name;
                 bone->drive_rows = uint8_t(bone->drive_rows | (1u << unsigned(drive)));
                 const uint64_t owner_id = owner.id, bone_id = bone->id;
                 const float2 reach = drive_reach(*bone, drive, side);
                 const float2 setup = drive == BoneDrive::Size ? bone_setup_scale(*bone) : float2{};
                 owner.actions.push_back(name);
                 document_set_action(doc, owner_id, name);
                 Layer &o = *layer_find(doc, owner_id);
                 Bone &b = *bone_find(o, bone_id);
                 const int frame = loop ? 0 : 10;
                 if (!loop) {
                   std::vector<Key<float2>> &keys = drive_keys_edit(doc, o, b, drive, name);
                   drive_key_put(keys, 0, setup);
                   drive_key_put(keys, frame, reach);
                   channel_keys_changed();
                 }
                 doc.frame_current = frame;
                 animation_evaluate(doc, frame);
                 return OpStatus::Finished;
               });

  rig_operator("armature.bone_drive_action", "Set Bone Action",
               "Use an action for the bone's slide or size row",
               bone_layer_active, [active_turner, drive_arg, side_arg, drive_amount_of, drive_reach_key,
                                   drive_known](Context &C) {
                 Bone *bone = active_turner(C);
                 if (!bone || !drive_known(C, true)) {
                   return OpStatus::Cancelled;
                 }
                 const BoneDrive drive = drive_arg(C);
                 if (drive == BoneDrive::Turn) {
                   report(ReportType::Warning, "Turn actions are set by Set Turn Action");
                   return OpStatus::Cancelled;
                 }
                 Document &doc = *C.document;
                 Layer &owner = *active_armature(C);
                 const bool loop = drive == BoneDrive::SlideX && bone->slide_loop;
                 const int side = loop ? 0 : side_arg(C);
                 const std::string now = bone->drive_actions[size_t(drive) - 1][size_t(side)];
                 const std::string action = op_arg(C, "action");
                 if (action == now) {
                   return OpStatus::Cancelled;
                 }
                 if (!action.empty()) {
                   if (std::find(owner.actions.begin(), owner.actions.end(), action) == owner.actions.end()) {
                     report(ReportType::Warning, "No action named " + action);
                     return OpStatus::Cancelled;
                   }
                   if (bone_fix_find(owner, action) || action_bone_of(owner, action)) {
                     report(ReportType::Warning, action + " is already played by a bone or is a fix");
                     return OpStatus::Cancelled;
                   }
                   /* Keyed going the other way, it belongs on the other side. */
                   Channel<float2> &ch = drive == BoneDrive::Size ? bone->scale_keys : bone->position_keys;
                   const bool open = doc.action == action && doc.action_layer == owner.id;
                   const auto it = ch.actions.find(action);
                   const std::vector<Key<float2>> *keys = open ? &ch.keys : it != ch.actions.end() ? &it->second : nullptr;
                   const float last = keys && !keys->empty() ? drive_amount_of(*bone, drive, keys->back().value) : 0.0f;
                   if (!loop && last * (side == 0 ? 1.0f : -1.0f) < -1e-6f) {
                     report(ReportType::Warning, action + " takes " + bone->name + " the other way");
                     return OpStatus::Cancelled;
                   }
                 }
                 bone->drive_actions[size_t(drive) - 1][size_t(side)] = action;
                 if (action.empty()) {
                   animation_evaluate(doc, doc.frame_current);
                   return OpStatus::Finished;
                 }
                 /* Not moving the bone that way yet: it does now, by its last frame. */
                 if (!loop) {
                   drive_reach_key(doc, owner, *bone, drive, side, action);
                 }
                 animation_evaluate(doc, doc.frame_current);
                 return OpStatus::Finished;
               });

  rig_operator("armature.bone_drive_mirror", "Mirror Slide Y Action",
               "Make the empty Slide Y side as a mirror of the other",
               bone_layer_active, [active_turner, side_arg, free_name, word_known](Context &C) {
                 Bone *bone = active_turner(C);
                 if (!bone || !word_known(C, "side", {"0", "1"})) {
                   return OpStatus::Cancelled;
                 }
                 Document &doc = *C.document;
                 if (!doc.action.empty()) {
                   report(ReportType::Warning, "Go back to the mainline to mirror an action");
                   return OpStatus::Cancelled;
                 }
                 const size_t row = size_t(BoneDrive::SlideY) - 1;
                 const int side = side_arg(C);
                 const std::string from = bone->drive_actions[row][size_t(1 - side)];
                 if (from.empty() || !bone->drive_actions[row][size_t(side)].empty()) {
                   report(ReportType::Warning, "Mirror makes an empty side from an action the other way");
                   return OpStatus::Cancelled;
                 }
                 Layer &owner = *active_armature(C);
                 const std::string to = free_name(
                     doc, owner,
                     controller_action_name_free(owner, bone->name + " " + bone_drive_side_name(BoneDrive::SlideY, side)));
                 const uint64_t owner_id = owner.id, bone_id = bone->id;
                 std::string text = "Mirrored " + from + " into " + to;
                 for (const std::string &note : document_action_mirror(doc, owner_id, from, to)) {
                   text += "; " + note;
                 }
                 /* The bone slides the other way across in it, along as it did, whatever a partner (_L, _R) got. */
                 Layer &o = *layer_find(doc, owner_id);
                 Bone &b = *bone_find(o, bone_id);
                 std::vector<Key<float2>> slid = b.position_keys.actions[from];
                 for (Key<float2> &k : slid) {
                   k.value.y = -k.value.y;
                 }
                 b.position_keys.actions[to] = std::move(slid);
                 if (std::find(o.actions.begin(), o.actions.end(), to) == o.actions.end()) {
                   o.actions.push_back(to);
                 }
                 b.drive_actions[row][size_t(side)] = to;
                 channel_keys_changed();
                 animation_evaluate(doc, doc.frame_current);
                 report(ReportType::Info, text);
                 return OpStatus::Finished;
               });

  rig_operator("armature.bone_drive_loop", "Each Way or Looping",
               "How the bone's Turn or Slide X row plays: Each Way or Looping",
               bone_layer_active, [active_turner, drive_arg, drive_known, drive_keys_edit, drive_reach_key](Context &C) {
                 Bone *bone = active_turner(C);
                 if (!bone || !drive_known(C, false)) {
                   return OpStatus::Cancelled;
                 }
                 const BoneDrive drive = drive_arg(C);
                 const std::string mode = op_arg(C, "mode", "LOOP");
                 if (mode != "LOOP" && mode != "EACH") {
                   report(ReportType::Warning, "mode is EACH or LOOP");
                   return OpStatus::Cancelled;
                 }
                 const bool loop = mode == "LOOP";
                 if (drive == BoneDrive::Turn) {
                   return operator_call(C, "armature.bone_turns", {{"mode", loop ? "FULL" : "BOTH"}});
                 }
                 if (drive != BoneDrive::SlideX) {
                   report(ReportType::Warning, std::string(bone_drive_name(drive)) + " doesn't loop");
                   return OpStatus::Cancelled;
                 }
                 if (loop == bone->slide_loop) {
                   return OpStatus::Cancelled;
                 }
                 auto &sides = bone->drive_actions[size_t(drive) - 1];
                 if (loop && !sides[1].empty()) {
                   if (!sides[0].empty()) {
                     report(ReportType::Warning, "Looping plays one action: let go of one of them first");
                     return OpStatus::Cancelled;
                   }
                   std::swap(sides[0], sides[1]);
                 }
                 Document &doc = *C.document;
                 if (!loop && !sides[0].empty()) {
                   /* Each Way, on the side its keys slide the bone; with none (made while Looping), as far forward as a
                    * new action goes, by the last frame it has while Looping. */
                   Layer &owner = *active_armature(C);
                   const std::vector<Key<float2>> &keys = drive_keys_edit(doc, owner, *bone, drive, sides[0]);
                   if (!keys.empty() && keys.back().value.x < -1e-6f) {
                     std::swap(sides[0], sides[1]);
                   }
                   else {
                     drive_reach_key(doc, owner, *bone, drive, 0, std::string(sides[0]));
                   }
                 }
                 bone->slide_loop = loop;
                 animation_evaluate(doc, doc.frame_current);
                 return OpStatus::Finished;
               });

  rig_operator("armature.bone_slide_repeat", "Repeat Every",
               "How far the bone slides for its Looping Slide X action to play once",
               bone_layer_active, [active_turner](Context &C) {
                 Bone *bone = active_turner(C);
                 if (!bone) {
                   return OpStatus::Cancelled;
                 }
                 const float v = op_arg_float(C, "value", bone->slide_repeat);
                 if (!std::isfinite(v) || v <= 0.0f) {
                   report(ReportType::Warning, "Repeat Every must be more than 0");
                   return OpStatus::Cancelled;
                 }
                 const float value = std::clamp(v, 1e-3f, 1e6f);
                 if (value == bone->slide_repeat) {
                   return OpStatus::Cancelled;
                 }
                 bone->slide_repeat = value;
                 Document &doc = *C.document;
                 animation_evaluate(doc, doc.frame_current);
                 return OpStatus::Finished;
               });

  rig_operator("armature.bone_drive_row", "Bone Action Row",
               "Show or remove a drive row in the Bone Actions tab's Actions",
               bone_layer_active, [active_turner, drive_arg, drive_known](Context &C) {
                 Bone *bone = active_turner(C);
                 if (!bone || !drive_known(C, false)) {
                   return OpStatus::Cancelled;
                 }
                 const BoneDrive drive = drive_arg(C);
                 const bool show = op_arg_int(C, "show", 1) != 0;
                 Document &doc = *C.document;
                 Layer &owner = *active_armature(C);
                 const uint8_t bit = uint8_t(1u << unsigned(drive));
                 if (!show) {
                   const uint8_t was = bone->drive_rows;
                   bone->drive_rows = uint8_t(bone->drive_rows & ~bit);
                   if (bone_drive_row_shown(doc, owner, *bone, drive)) {
                     bone->drive_rows = was;
                     report(ReportType::Warning, std::string(bone_drive_name(drive)) +
                                                     " has an action: let go of it first");
                     return OpStatus::Cancelled;
                   }
                   return was == bone->drive_rows ? OpStatus::Cancelled : OpStatus::Finished;
                 }
                 if (bone_drive_row_shown(doc, owner, *bone, drive)) {
                   return OpStatus::Cancelled;
                 }
                 bone->drive_rows = uint8_t(bone->drive_rows | bit);
                 return OpStatus::Finished;
               });

  /* --- Fix actions that follow bones (the Bone Actions tab's Fix Actions section). ------------------------------- */

  /* bones="a,b": those bones of `owner` by name; else the selected ones, the active bone first. */
  const auto fix_bones = [](Context &C, const Layer &owner, std::vector<uint64_t> &r_ids) {
    r_ids.clear();
    if (op_has_arg(C, "bones")) {
      const std::string list = op_arg(C, "bones");
      size_t at = 0;
      while (at <= list.size()) {
        const size_t comma = std::min(list.find(',', at), list.size());
        const std::string part = list.substr(at, comma - at);
        at = comma + 1;
        if (part.empty()) {
          continue;
        }
        const Bone *b = bone_find_by_name(owner, part);
        if (!b) {
          report(ReportType::Warning, "No bone named " + part);
          return false;
        }
        /* Named twice, a bone counts once. */
        if (std::find(r_ids.begin(), r_ids.end(), b->id) == r_ids.end()) {
          r_ids.push_back(b->id);
        }
      }
      return true;
    }
    for (const Bone &b : owner.bones) {
      if (b.selected && b.id == owner.active_bone) {
        r_ids.push_back(b.id);
      }
    }
    for (const Bone &b : owner.bones) {
      if (b.selected && b.id != owner.active_bone) {
        r_ids.push_back(b.id);
      }
    }
    return true;
  };

  rig_operator("armature.bone_fix_new", "Create Fix Action",
               "Make a fix action following the selected bones",
               bone_layer_active, [fix_bones](Context &C) {
                 Document &doc = *C.document;
                 Layer &owner = *active_armature(C);
                 std::vector<uint64_t> ids;
                 if (!fix_bones(C, owner, ids)) {
                   return OpStatus::Cancelled;
                 }
                 int ways = 0;
                 for (const uint64_t id : ids) {
                   ways += bone_fix_ways(*bone_find(owner, id));
                 }
                 if (ways < 2) {
                   report(ReportType::Warning, "Select 2 bones, or a 2 Axis Controller: a fix follows 2 ways or more");
                   return OpStatus::Cancelled;
                 }
                 const std::string name = document_bone_fix_new(doc, owner.id, ids);
                 return name.empty() ? OpStatus::Cancelled : OpStatus::Finished;
               });

  rig_operator("armature.bone_fix_set", "Fix Action Settings",
               "How the fix action plays: on top of the main actions or in place of them, and how it fades",
               bone_layer_active, [](Context &C) {
                 Layer &owner = *active_armature(C);
                 BoneFix *fix = const_cast<BoneFix *>(bone_fix_find(owner, op_arg(C, "name")));
                 if (!fix) {
                   report(ReportType::Warning, "No fix action named " + op_arg(C, "name"));
                   return OpStatus::Cancelled;
                 }
                 BoneFix to = *fix;
                 if (op_has_arg(C, "fade")) {
                   const std::string fade = op_arg(C, "fade");
                   if (fade != "LINEAR" && fade != "SMOOTH") {
                     report(ReportType::Warning, "Fade is LINEAR or SMOOTH");
                     return OpStatus::Cancelled;
                   }
                   to.fade = fade == "SMOOTH" ? BoneFixFade::Smooth : BoneFixFade::Linear;
                 }
                 if (op_has_arg(C, "blend")) {
                   const std::string blend = op_arg(C, "blend");
                   if (blend != "ADD" && blend != "REPLACE") {
                     report(ReportType::Warning, "Blend is ADD or REPLACE");
                     return OpStatus::Cancelled;
                   }
                   to.blend = blend == "REPLACE" ? BoneFixBlend::Replace : BoneFixBlend::Add;
                 }
                 if (to == *fix) {
                   return OpStatus::Cancelled;
                 }
                 /* An edit not keyed yet goes into its key by what shows now. */
                 animation_record(*C.document);
                 *const_cast<BoneFix *>(bone_fix_find(owner, to.name)) = to;
                 animation_evaluate(*C.document, C.document->frame_current);
                 return OpStatus::Finished;
               });

  rig_operator("armature.bone_fix_follow", "Follow Bones",
               "Make the fix action follow the selected bones too, or not",
               bone_layer_active, [fix_bones](Context &C) {
                 Document &doc = *C.document;
                 Layer &owner = *active_armature(C);
                 const std::string name = op_arg(C, "name");
                 const BoneFix *fix = bone_fix_find(owner, name);
                 if (!fix) {
                   report(ReportType::Warning, "No fix action named " + name + " follows bones");
                   return OpStatus::Cancelled;
                 }
                 std::vector<uint64_t> ids;
                 if (!fix_bones(C, owner, ids)) {
                   return OpStatus::Cancelled;
                 }
                 const bool follow = !op_has_arg(C, "follow") || op_arg_bool(C, "follow");
                 if (!follow && fix->follows.size() <= std::set<uint64_t>(ids.begin(), ids.end()).size() &&
                     std::all_of(fix->follows.begin(), fix->follows.end(), [&](uint64_t id) {
                       return std::find(ids.begin(), ids.end(), id) != ids.end();
                     }))
                 {
                   report(ReportType::Warning, "A fix follows one bone at least: delete it instead");
                   return OpStatus::Cancelled;
                 }
                 animation_record(doc);
                 bool any = false;
                 for (const uint64_t id : ids) {
                   any = document_bone_fix_follow(doc, owner.id, name, id, follow) || any;
                 }
                 if (!any) {
                   report(ReportType::Warning, follow ? "It follows those already" : "It doesn't follow those");
                   return OpStatus::Cancelled;
                 }
                 return OpStatus::Finished;
               });

  /* --- Spots: named places for a 2 Axis Controller's knob (the Bone Actions tab's Spots panel). ------------------ */

  /* bone=: that controller of the active bone layer, else the active bone. */
  /* Spots stay in the knob's box (one left outside, by a side's action made shorter, is deleted with the step): one
   * asked for outside it is refused, rather than made and gone at once. */
  const auto spot_outside = [](const Bone &knob, float2 at) {
    float2 lo, hi;
    controller_box(knob, lo, hi);
    constexpr float SLACK = 1e-3f;
    if (at.x >= lo.x - SLACK && at.x <= hi.x + SLACK && at.y >= lo.y - SLACK && at.y <= hi.y + SLACK) {
      return false;
    }
    report(ReportType::Warning, "Outside the knob's range: a spot has to be inside its box");
    return true;
  };
  /* Where the knob is seen: its constraints' pull too (its keys aren't its place then), and past the box where it is let out
   * of it, though its actions play the nearest place inside. */
  const auto knob_seen = [](const Document &doc, const Layer &armature, const Bone &knob) {
    if (doc.frame_current == 0 || knob.controller_knob_editing || knob.controller_contain_knob) {
      return controller_knob_shown(doc, armature, knob);
    }
    return knob.controller_frames_to_keys.inverted().apply(controller_knob(knob)) + knob.controller_knob_pull_now;
  };
  const auto spot_controller = [](Context &C) -> Bone * {
    Layer *armature = active_armature(C);
    Bone *knob = !armature                 ? nullptr
                 : op_has_arg(C, "bone") ? const_cast<Bone *>(bone_find_by_name(*armature, op_arg(C, "bone")))
                                         : bone_find(*armature, armature->active_bone);
    if (!knob || !bone_is_controller(*knob)) {
      report(ReportType::Warning, "That isn't a 2 Axis Controller");
      return nullptr;
    }
    return knob;
  };
  const auto spot_named = [](Bone &knob, Context &C) -> ControllerSpot * {
    ControllerSpot *spot = controller_spot_find(knob, op_arg(C, "name"));
    if (!spot) {
      report(ReportType::Warning, "No spot named " + op_arg(C, "name"));
    }
    return spot;
  };
  /* Moving the knob there, as by hand: not on the setup pose, nor inside an action bone or fix action (it holds them). */
  const auto knob_can_move = [](Context &C, const Layer &armature) {
    const Document &doc = *C.document;
    if (doc.frame_current == 0) {
      report(ReportType::Warning, "Nothing plays on frame 0: go to another frame");
      return false;
    }
    if (!doc.action.empty() && doc.action_layer == armature.id && action_adds(armature, doc.action)) {
      report(ReportType::Warning, "Go back to the mainline (or an ordinary action) to move the knob");
      return false;
    }
    return true;
  };
  /* The knob to a spot. Held: its key there doesn't move on toward the next (Step), keyed even without Auto Keying. */
  const auto knob_go = [](Document &doc, Layer &armature, Bone &knob, float2 at, bool hold) {
    controller_knob_put(knob, at);
    animation_refresh_action_bones(doc);
    if (hold) {
      /* Recorded as Auto Keying would, whether it is on or not. */
      const bool auto_key = doc.auto_key;
      doc.auto_key = true;
      animation_record(doc);
      doc.auto_key = auto_key;
      if (Key<float2> *key = bone_find(armature, knob.id)->position_keys.key_at(document_frame(doc))) {
        key->interp = Interp::Step;
      }
    }
  };

  rig_operator("armature.controller_spot_add", "Add Spot",
               "Save the controller knob's place as a spot (never keyed)",
               bone_layer_active, [spot_controller, spot_outside, knob_seen](Context &C) {
                 Bone *knob = spot_controller(C);
                 if (!knob) {
                   return OpStatus::Cancelled;
                 }
                 float2 at = knob_seen(*C.document, *active_armature(C), *knob);
                 if (op_has_arg(C, "x") || op_has_arg(C, "y")) {
                   /* As every operator's numbers: nan, inf or past ten million is no place (Go to Spot put the knob at nan). */
                   const auto coordinate = [&](const char *axis) {
                     return op_has_arg(C, axis) ? op_arg_float(C, axis, std::numeric_limits<float>::quiet_NaN()) : 0.0f;
                   };
                   at = {coordinate("x"), coordinate("y")};
                   if (!std::isfinite(at.x) || !std::isfinite(at.y)) {
                     report(ReportType::Warning, "A spot's x and y are numbers of frames");
                     return OpStatus::Cancelled;
                   }
                 }
                 if (spot_outside(*knob, at)) {
                   return OpStatus::Cancelled;
                 }
                 std::string name = op_arg(C, "name");
                 if (name.empty()) {
                   int n = int(knob->controller_spots.size()) + 1;
                   while (controller_spot_find(*knob, "Spot " + std::to_string(n))) {
                     n++;
                   }
                   name = "Spot " + std::to_string(n);
                 }
                 knob->controller_spots.push_back({controller_spot_unique_name(*knob, name), at});
                 return OpStatus::Finished;
               });

  rig_operator("armature.controller_spot_remove", "Remove Spot",
               "Remove a controller spot", bone_layer_active,
               [spot_controller](Context &C) {
                 Bone *knob = spot_controller(C);
                 if (!knob) {
                   return OpStatus::Cancelled;
                 }
                 std::vector<ControllerSpot> &spots = knob->controller_spots;
                 const auto it = std::find_if(spots.begin(), spots.end(),
                                              [&](const ControllerSpot &s) { return s.name == op_arg(C, "name"); });
                 if (it == spots.end()) {
                   report(ReportType::Warning, "No spot named " + op_arg(C, "name"));
                   return OpStatus::Cancelled;
                 }
                 spots.erase(it);
                 return OpStatus::Finished;
               });

  rig_operator("armature.controller_spot_rename", "Rename Spot",
               "Rename a controller spot", bone_layer_active,
               [spot_controller, spot_named](Context &C) {
                 Bone *knob = spot_controller(C);
                 ControllerSpot *spot = knob ? spot_named(*knob, C) : nullptr;
                 const std::string to = op_arg(C, "to");
                 if (!spot || to == spot->name) {
                   return OpStatus::Cancelled;
                 }
                 if (to.empty() || controller_spot_find(*knob, to)) {
                   report(ReportType::Warning, to.empty() ? "Give it a name" : "Another spot is named " + to);
                   return OpStatus::Cancelled;
                 }
                 spot->name = to;
                 return OpStatus::Finished;
               });

  rig_operator("armature.controller_spot_order", "Move Spot",
               "Move a controller spot up or down its list",
               bone_layer_active, [spot_controller](Context &C) {
                 Bone *knob = spot_controller(C);
                 if (!knob) {
                   return OpStatus::Cancelled;
                 }
                 std::vector<ControllerSpot> &spots = knob->controller_spots;
                 const auto it = std::find_if(spots.begin(), spots.end(),
                                              [&](const ControllerSpot &s) { return s.name == op_arg(C, "name"); });
                 const bool up = op_arg(C, "direction", "UP") == "UP";
                 if (it == spots.end() || (up ? it == spots.begin() : it + 1 == spots.end())) {
                   return OpStatus::Cancelled;
                 }
                 std::iter_swap(it, up ? it - 1 : it + 1);
                 return OpStatus::Finished;
               });

  rig_operator("armature.controller_spot_go", "Go to Spot",
               "Move the controller knob to a spot, keyed; not on frame 0",
               bone_layer_active, [spot_controller, spot_named, knob_can_move, knob_go](Context &C) {
                 Bone *knob = spot_controller(C);
                 ControllerSpot *spot = knob ? spot_named(*knob, C) : nullptr;
                 Layer &armature = *active_armature(C);
                 if (!spot || !knob_can_move(C, armature)) {
                   return OpStatus::Cancelled;
                 }
                 knob_go(*C.document, armature, *knob, spot->at, op_arg_bool(C, "hold"));
                 return OpStatus::Finished;
               });

  rig_operator("armature.controller_spot_move", "Move Spot Here",
               "Move a controller spot to where the knob is",
               bone_layer_active, [spot_controller, spot_named, spot_outside, knob_seen](Context &C) {
                 Bone *knob = spot_controller(C);
                 ControllerSpot *spot = knob ? spot_named(*knob, C) : nullptr;
                 if (!spot) {
                   return OpStatus::Cancelled;
                 }
                 Layer &armature = *active_armature(C);
                 const float2 at = knob_seen(*C.document, armature, *knob);
                 if (spot_outside(*knob, at)) {
                   return OpStatus::Cancelled;
                 }
                 spot->at = at;
                 return OpStatus::Finished;
               });

  rig_operator("armature.controller_spots_corners", "Add Corners",
               "Add spots at the controller's rest point, sides and corners",
               bone_layer_active, [spot_controller](Context &C) {
                 Bone *knob = spot_controller(C);
                 if (!knob) {
                   return OpStatus::Cancelled;
                 }
                 std::vector<std::pair<std::string, float2>> places = {{"Rest", {0.0f, 0.0f}}};
                 const auto end = [&](int side) {
                   const float frames = controller_side_reach(*knob, side, controller_side_frames(*knob, side)) *
                                        controller_side_sign(side);
                   return controller_side_axis(side) == 0 ? float2(frames, 0.0f) : float2(0.0f, frames);
                 };
                 for (int side = 0; side < CONTROLLER_SIDES; side++) {
                   if (!knob->controller_actions[side].empty()) {
                     places.push_back({knob->controller_actions[side], end(side)});
                   }
                 }
                 for (const int x : {CONTROLLER_RIGHT, CONTROLLER_LEFT}) {
                   for (const int y : {CONTROLLER_UP, CONTROLLER_DOWN}) {
                     if (!knob->controller_actions[x].empty() && !knob->controller_actions[y].empty()) {
                       places.push_back({knob->controller_actions[x] + " + " + knob->controller_actions[y], end(x) + end(y)});
                     }
                   }
                 }
                 int added = 0;
                 for (const auto &[name, at] : places) {
                   const bool taken = std::any_of(knob->controller_spots.begin(), knob->controller_spots.end(),
                                                  [&](const ControllerSpot &s) {
                                                    return std::fabs(s.at.x - at.x) < 0.5f && std::fabs(s.at.y - at.y) < 0.5f;
                                                  });
                   if (!taken) {
                     knob->controller_spots.push_back({controller_spot_unique_name(*knob, name), at});
                     added++;
                   }
                 }
                 if (added == 0) {
                   report(ReportType::Info, "Every corner has a spot already");
                   return OpStatus::Cancelled;
                 }
                 report(ReportType::Info, "Added " + std::to_string(added) + " spot" + (added == 1 ? "" : "s"));
                 return OpStatus::Finished;
               });

  rig_operator("armature.duplicate_move", "Duplicate Bones",
               "Duplicate the selected bones, those picked in bone groups inside too, and move the copies (Shift D)",
               bone_layer_active,
               [](Context &C) {
                 if (!on_setup_frame(C)) {
                   return OpStatus::Cancelled;
                 }
                 Layer &armature = *active_armature(C);
                 const bool keyframes = op_arg_bool(C, "keyframes");
                 /* Those picked in the bone layers inside too, by bone layer. */
                 std::map<uint64_t, std::map<uint64_t, uint64_t>> copied;
                 const std::vector<Layer *> layers = armature_and_inside(*C.document, armature.id);
                 for (Layer *layer : layers) {
                   for (const Bone &b : layer->bones) {
                     if (b.selected && !layer->is_reference()) {
                       copied[layer->id][b.id] = 0;
                     }
                   }
                 }
                 if (copied.empty()) {
                   report(ReportType::Warning, "Select bones to duplicate");
                   return OpStatus::Cancelled;
                 }
                 for (Layer *layer : layers) {
                   if (const auto of = copied.find(layer->id); of != copied.end()) {
                     for (auto &[from, to] : of->second) {
                       to = layer->next_bone_id++;
                     }
                   }
                 }
                 std::map<uint64_t, size_t> counts;
                 for (Layer *layer : layers) {
                   if (!copied.contains(layer->id)) {
                     continue;
                   }
                   const std::map<uint64_t, uint64_t> &copies = copied[layer->id];
                   const size_t count = counts[layer->id] = layer->bones.size();
                   for (size_t i = 0; i < count; i++) {
                     if (!layer->bones[i].selected) {
                       continue;
                     }
                     Bone copy = layer->bones[i];
                     bone_action_timing_drop(*layer, copy);
                     copy.id = copies.at(copy.id);
                     copy.name = armature_unique_bone_name(*layer, copy.name);
                     copy.controller_actions = {};
                     copy.controller_keys = {};
                     copy.drive_actions = {};
                     /* Without Keyframes the copy rests in its setup pose on every timeline. */
                     if (!keyframes) {
                       bone_strip_keys(copy);
                     }
                     /* A copied child hangs from its parent's copy, in the bone layer around as well. */
                     if (auto it = copies.find(copy.parent); it != copies.end()) {
                       copy.parent = it->second;
                     }
                     else {
                       /* One left with the original's parent isn't joined to it: moved, it would take that bone's tip along, and the
                        * original with it. */
                       copy.connected = false;
                     }
                     if (const auto outer = copied.find(copy.outer_layer); outer != copied.end() && copy.outer_bone != 0) {
                       if (const auto it = outer->second.find(copy.outer_bone); it != outer->second.end()) {
                         copy.outer_bone = it->second;
                       }
                     }
                     /* What it follows, copied with it, is the copy too (as pasting bones has it). */
                     const auto here = [&](uint64_t id) {
                       const auto it = copies.find(id);
                       return it != copies.end() ? it->second : id;
                     };
                     for (BoneConstraint &c : copy.constraints) {
                       c.target = here(c.target);
                       constraint_pin_map(c, here);
                     }
                     copy.controller_knob_parent = here(copy.controller_knob_parent);
                     layer->bones.push_back(std::move(copy));
                   }
                 }
                 picks_leave_for_new_bones(*C.document, armature);
                 for (Layer *layer : layers) {
                   const auto of = copied.find(layer->id);
                   if (of == copied.end()) {
                     continue;
                   }
                   for (size_t i = counts[layer->id]; i < layer->bones.size(); i++) {
                     bone_select(layer->bones[i], true);
                   }
                   if (auto it = of->second.find(layer->active_bone); it != of->second.end()) {
                     layer->active_bone = it->second;
                   }
                 }
                 /* With Actions the copies get their own copies of the originals' sides, turn actions and fixes. */
                 if (op_arg_bool(C, "actions")) {
                   for (const auto &[id, copies] : copied) {
                     std::set<uint64_t> from;
                     for (const auto &[bone, copy] : copies) {
                       from.insert(bone);
                     }
                     Layer &owner = *layer_find(*C.document, id);
                     const std::vector<std::string> own = bones_own_actions(owner, from);
                     Layer source = bones_actions_source(*C.document, owner, own);
                     bones_actions_copy(*C.document, owner, source, copies, own, copied);
                   }
                 }
                 /* A move given (the drag ended, or adjusted afterwards): made here, so Duplicate stays the last
                  * operation and its Keyframes can be changed. Else the drag starts. */
                 if (op_has_arg(C, "move_x") || op_has_arg(C, "move_y")) {
                   OpArgs move{{"move_x", op_arg(C, "move_x", "0")}, {"move_y", op_arg(C, "move_y", "0")},
                               {"posing", "0"}};
                   for (const char *pass : {"only_bones", "keep_poses", "without_children", "knob_snap"}) {
                     if (op_has_arg(C, pass)) {
                       move[pass] = op_arg(C, pass);
                     }
                   }
                   operator_call(C, "armature.translate", move);
                 }
                 else {
                   C.wm->transform_request = 'G';
                   C.wm->transform_from_duplicate = true;
                 }
                 return OpStatus::Finished;
               },
               {op_bool_property("keyframes", "Keyframes",
                                 "Give the copies the originals' keys; off, they rest in their setup pose",
                                 "0"),
                op_bool_property("actions", "Actions",
                                 "Give the copies their own copies of the originals' actions",
                                 "0"),
                op_float_property("move_x", "Move X", "How far the copies moved across", "0", -1e6f, 1e6f, 0.01f),
                op_float_property("move_y", "Move Y", "How far the copies moved up", "0", -1e6f, 1e6f, 0.01f)});

  rig_operator("armature.parent_set", "Make Parent",
               "Parent the selected bones to the active bone (Ctrl P)",
               bone_layer_active, [](Context &C) {
                 if (!on_setup_frame(C)) {
                   return OpStatus::Cancelled;
                 }
                 Document &doc = *C.document;
                 Layer &worked_in = *active_armature(C);
                 /* A bone Shift-clicked in a bone layer around the one worked in leaves this one active: it is the
                  * parent, and that's the bone layer to hang them from. */
                 Layer *hub = &worked_in;
                 for (Layer *up = layer_parent(doc, worked_in.id); up && hub == &worked_in; up = layer_parent(doc, up->id)) {
                   const Bone *picked = up->is_bone_layer() ? bone_find(*up, up->active_bone) : nullptr;
                   hub = picked && (picked->selected || picked->select_head || picked->select_tail) ? up : hub;
                 }
                 Layer &armature = *hub;
                 const Bone *parent = bone_find(armature, armature.active_bone);
                 if (!parent) {
                   report(ReportType::Warning, "Make a bone active to parent to");
                   return OpStatus::Cancelled;
                 }
                 bool connect = op_arg(C, "type", "OFFSET") == "CONNECTED";
                 if (connect && bone_is_point(*parent)) {
                   /* Nothing connects to a pin or a knob. */
                   report(ReportType::Info, "Nothing connects to a pin or a controller's knob: parented with the offset kept");
                   connect = false;
                 }
                 const uint64_t parent_id = parent->id;
                 const std::vector<BonePose> poses = armature_pose(armature);
                 const BonePose *pp = bone_pose_find(poses, parent_id);
                 std::map<uint64_t, std::pair<float2, float2>> targets;
                 int across = 0;
                 for (Layer *inner : armature_and_inside(doc, armature.id)) {
                   if (inner == &armature) {
                     continue;
                   }
                   for (Bone &b : inner->bones) {
                     across += b.selected && bone_outer_parent_set(doc, *inner, b, armature, parent_id) ? 1 : 0;
                   }
                 }
                 for (Bone &b : armature.bones) {
                   if (!b.selected || b.id == parent_id) {
                     continue;
                   }
                   if (bone_is_descendant(armature, parent_id, b.id)) {
                     report_banner(ReportType::Warning, "A bone can't hang from one of its children: " + b.name);
                     continue;
                   }
                   if (b.outer_bone != 0) {
                     bone_outer_parent_clear(armature, b);
                   }
                   const BonePose *self = bone_pose_find(poses, b.id);
                   const BonesRestKeep kept(armature, b.id);
                   b.parent = parent_id;
                   kept.finish(armature, false);
                   b.connected = false;
                   /* Onto a controller: hanging from its knob. */
                   b.follow_knob = true;
                   if (connect) {
                     /* The child slides, keeping its direction and length, until its base is on the tip. */
                     const float2 shift = pp->setup_tail - self->setup_head;
                     targets[b.id] = {self->setup_head + shift, self->setup_tail + shift};
                   }
                   else {
                     targets[b.id] = {self->setup_head, self->setup_tail};
                   }
                 }
                 if (targets.empty() && across == 0) {
                   report(ReportType::Warning, "Select the bones to parent, then the parent last");
                   return OpStatus::Cancelled;
                 }
                 if (across > 0 && connect) {
                   report(ReportType::Warning, "Bones in another bone group hang as they are: only those in the same "
                                               "group can connect");
                 }
                 armature_set_joints(armature, targets);
                 if (connect) {
                   for (auto &[id, joints] : targets) {
                     bone_find(armature, id)->connected = true;
                   }
                 }
                 return OpStatus::Finished;
               });

  rig_operator("armature.parent_clear", "Clear Parent",
               "Clear the selected bones' parents, or disconnect them (Alt P)",
               bone_layer_active, [](Context &C) {
                 if (!on_setup_frame(C)) {
                   return OpStatus::Cancelled;
                 }
                 Layer &armature = *active_armature(C);
                 const bool clear = op_arg(C, "type", "CLEAR") == "CLEAR";
                 const std::vector<BonePose> poses = armature_pose(armature);
                 int done = 0;
                 for (Layer *inner : armature_and_inside(*C.document, armature.id)) {
                   for (Bone &b : inner->bones) {
                     if (clear && b.selected && b.outer_bone != 0) {
                       bone_outer_parent_clear(*inner, b);
                       done++;
                     }
                   }
                 }
                 for (Bone &b : armature.bones) {
                   if (!b.selected || (clear ? b.parent == 0 : !b.connected)) {
                     continue;
                   }
                   b.connected = false;
                   if (clear) {
                     const BonesRestKeep kept(armature, b.id);
                     b.parent = 0;
                     kept.finish(armature, false);
                   }
                   done++;
                 }
                 return done ? OpStatus::Finished : OpStatus::Cancelled;
               });

  /* Ctrl P and Alt P open a menu of the choices. */
  for (const auto &[idname, name, menu] :
       {std::tuple{"armature.parent_set_menu", "Make Parent", "bone_parent_set"},
        std::tuple{"armature.parent_clear_menu", "Clear Parent", "bone_parent_clear"}})
  {
    OperatorType ot;
    ot.idname = idname;
    ot.name = name;
    ot.description = "Choose how to change the selected bones' parents";
    ot.flag = OPTYPE_REGISTER;
    ot.poll = bone_layer_active;
    const std::string menu_name = menu;
    ot.exec = [menu_name](Context &C) {
      C.wm->menu_request = menu_name;
      return OpStatus::Finished;
    };
    operators().add(std::move(ot));
  }

  /* Apply Pose as Rest Pose and Apply Selected as Rest Pose (Ctrl A): the bones' pose on
   * the frame shown, in the action shown, becomes the setup pose (frame 0). Their position and angle
   * do (a scale stays a pose: the setup has none); what action bone actions add stays out, as they still
   * add it. The drawings come along (the setup drawing is bent to the new rest),
   * and every keyed pose, in the mainline and every action, shows as it did: the bones' keys are
   * worked out again against the new rest (keep_poses), and with Keep Animation the points the new
   * rest bends differently are keyed back where they showed. An action bone keeps its rest, so its
   * actions play from the same turns; other bones left out keep where they rest. */
  const OpProperty keep_rest_property = op_bool_property(
      "keep_animation", "Keep Animation",
      "Key points back so every action's keyed frames look as they did, and carry the saved poses along", "1");
  for (const auto &[idname, name, selected_only] :
       {std::tuple{"armature.apply_pose_as_rest", "Apply Pose as Rest Pose", false},
        std::tuple{"armature.apply_selected_as_rest", "Apply Selected as Rest Pose", true}})
  {
    const bool only_selected = selected_only;
    rig_operator(
        idname, name,
        only_selected ? "Make the selected bones' pose on this frame their setup pose"
                      : "Make the bones' pose on this frame the setup pose",
        bone_layer_active,
        [only_selected](Context &C) {
          Document &doc = *C.document;
          Layer *armature = document_active_layer(doc);
          if (doc.frame_current == 0 && doc.action.empty()) {
            report(ReportType::Warning, "Frame 0 is the rest pose already: pose the bones on another frame");
            return OpStatus::Cancelled;
          }
          animation_record(doc);
          std::set<uint64_t> action_bones;
          for (const std::string &action : armature->actions) {
            if (const Bone *b = action_bone_of(*armature, action)) {
              action_bones.insert(b->id);
            }
          }
          /* The new rest of the bones applied (in their parents' space): the pose shown, less what action bone
           * actions add. */
          std::map<uint64_t, std::pair<float2, float>> rest;
          int left_action_bones = 0;
          for (const Bone &b : armature->bones) {
            /* A controller's pose is its knob's frames, not a place: its box stays where it rests. */
            if ((only_selected && !b.selected) || bone_is_controller(b)) {
              continue;
            }
            if (action_bones.count(b.id)) {
              left_action_bones++;
              continue;
            }
            const float2 position = b.position - rotate(b.position_keys.from_action_bones, b.setup_angle);
            const float angle = b.angle - b.angle_keys.from_action_bones;
            if (length(position - b.setup_position) > 1e-7f || std::fabs(angle - b.setup_angle) > 1e-7f) {
              rest[b.id] = {position, angle};
            }
          }
          /* What a driver goes on setting stays out too, or it would come on top of a rest that has it already. Not what it
           * set only because of a turn that is in the rest now: it reads turns from the rest, so that goes from its own. */
          std::vector<std::string> driven_bones;
          const auto driven = [&](const Bone &b, const char *path, int component) {
            const Driver *d = driver_find(doc, DriverRef{armature->id, "bones[\"" + b.name + "\"]." + path, component});
            return d && d->error.empty();
          };
          if (doc.frame_current != 0 && !doc.drivers.empty()) {
            Document after = doc;
            Layer &rig = *layer_find(after, armature->id);
            for (Bone &b : rig.bones) {
              if (const auto it = rest.find(b.id); it != rest.end()) {
                b.turn -= it->second.second - b.setup_angle;
                b.transform = b.transform - rotate(it->second.first - b.setup_position, -b.setup_angle);
                bone_values_from_changes(b);
              }
            }
            drivers_evaluate(after);
            for (const Bone &b : armature->bones) {
              const auto it = rest.find(b.id);
              const bool turn = driven(b, "angle", -1), x = driven(b, "position", 0), y = driven(b, "position", 1);
              if (it == rest.end() || (!turn && !x && !y)) {
                continue;
              }
              const Bone &then = *bone_find(rig, b.id);
              const float goes_on = turn ? then.turn - b.angle_keys.from_action_bones : 0.0f;
              const float2 moves_on{x ? then.transform.x - b.position_keys.from_action_bones.x : 0.0f,
                                    y ? then.transform.y - b.position_keys.from_action_bones.y : 0.0f};
              if (std::fabs(goes_on) < 1e-6f && length(moves_on) < 1e-6f) {
                continue;
              }
              driven_bones.push_back(b.name);
              it->second.second -= goes_on;
              /* (One a driver slides keeps its whole rest: it slides along that, so turned it would go another way.) */
              if (length(moves_on) >= 1e-6f ||
                  (length(it->second.first - b.setup_position) <= 1e-6f && std::fabs(it->second.second - b.setup_angle) <= 1e-6f))
              {
                rest.erase(it);
              }
            }
          }
          /* A bone Copy Angle or Copy Position (Follow Move) moves rests as it shows: what they add as their targets'
           * rests move comes into its own rest (bone_copy_shift), its keys staying as they are. */
          {
            std::map<uint64_t, SetupSnapshot::BoneSetup> was_setups, new_setups;
            for (const Bone &b : armature->bones) {
              was_setups[b.id] = {b.setup_position, b.setup_angle, 0.0f};
            }
            for (const auto &[id, r] : rest) {
              new_setups[id] = {r.first, r.second, 0.0f};
            }
            std::map<uint64_t, std::pair<float2, float>> shifted;
            for (const Bone &b : armature->bones) {
              if ((only_selected && !b.selected) || bone_is_controller(b) || action_bones.count(b.id)) {
                continue;
              }
              const BoneCopyShift copied = bone_copy_shift(*armature, b, was_setups, &new_setups);
              if (copied.any()) {
                const auto it = rest.find(b.id);
                const std::pair<float2, float> r = it != rest.end() ? it->second :
                                                                      std::pair{b.setup_position, b.setup_angle};
                shifted[b.id] = {r.first + copied.position, r.second + copied.angle};
              }
            }
            for (const auto &[id, r] : shifted) {
              rest[id] = r;
            }
          }
          /* What the status bar says of it, at the end. */
          std::vector<std::string> said;
          /* The fixes with a line to play along now: one whose pose is the rest after has none. */
          const auto fixes_playing = [&doc](const Layer &rig) {
            std::vector<std::string> names;
            for (const BoneFix &fix : rig.bone_fixes) {
              if (bone_fix_has_line(rig, fix, doc.action == fix.name && doc.action_layer == rig.id)) {
                names.push_back(fix.name);
              }
            }
            return names;
          };
          const std::vector<std::string> fixes_before = fixes_playing(*armature);
          if (left_action_bones > 0) {
            said.push_back(std::to_string(left_action_bones) + (left_action_bones == 1 ? " action bone keeps" : " action bones keep") +
                           " its rest, so its actions play from the same turns");
          }
          if (!driven_bones.empty()) {
            std::string names;
            for (const std::string &name : driven_bones) {
              names += (names.empty() ? "" : ", ") + name;
            }
            said.push_back("What drivers set stays out of " + names + "'s rest");
          }
          if (rest.empty() && !driven_bones.empty()) {
            report(ReportType::Warning, said.back() + ", and nothing else is posed");
            return OpStatus::Cancelled;
          }
          if (rest.empty()) {
            report(ReportType::Warning, only_selected ? "The selected bones are at rest already" : "The bones are at rest already");
            return OpStatus::Cancelled;
          }
          const uint64_t armature_id = armature->id;
          /* Bone layers inside it with bones hung from bones around them: their rest moves with these bones' (as
           * bone_outer_parents_update works it out), and their drawings with it. */
          std::vector<uint64_t> inner_rigs;
          for (const Layer *l : document_layers_flat(doc)) {
            if (l->is_bone_layer() && l->id != armature_id && layer_inside(doc, l->id, armature_id) &&
                std::any_of(l->bones.begin(), l->bones.end(), [](const Bone &b) { return b.outer_bone != 0; }))
            {
              inner_rigs.push_back(l->id);
            }
          }
          std::vector<uint64_t> drawings;
          for (const Layer *l : document_layers_flat(doc)) {
            const Layer *above = layer_armature(doc, l->id);
            if (above && (above->id == armature_id || std::ranges::find(inner_rigs, above->id) != inner_rigs.end()) &&
                !l->is_bone_layer() && !l->is_reference())
            {
              drawings.push_back(l->id);
            }
          }
          /* On unless turned off (the property's default). */
          const std::string keep_arg = op_arg(C, "keep_animation", "1");
          const bool keep = keep_arg == "1" || keep_arg == "True" || keep_arg == "true";
          /* (A frame-by-frame layer's drawings have no keys to be kept with: each is bent with the setup below.) */
          std::vector<uint64_t> keyed = drawings;
          std::erase_if(keyed, [&](uint64_t id) { return layer_find(doc, id)->frame_by_frame; });
          /* (Without what springs add: they swing by the new rest, and points keyed against that would bend.) */
          doc.springs_still = keep;
          const DrawingsShownAll kept = keep ? drawings_shown_capture_all(doc, keyed) : DrawingsShownAll();
          /* The timelines ("" the main one) with a pose on frame 0, whichever of the bone layers around this one and inside
           * those has it: every bone has its place in it, those without keys there too. */
          std::set<std::string> begin_posed;
          uint64_t outermost = armature_id;
          while (const Layer *around = layer_armature(doc, outermost)) {
            outermost = around->id;
          }
          for (const Layer *l : document_layers_flat(doc)) {
            if (!l->is_bone_layer() || (l->id != outermost && !layer_inside(doc, l->id, outermost))) {
              continue;
            }
            /* (An action being edited has its keys in the bone layer it is of and those inside it.) */
            const bool edited = !doc.action.empty() && (l->id == doc.action_layer || layer_inside(doc, l->id, doc.action_layer));
            for (const Bone &b : l->bones) {
              const auto add = [&](const auto &ch) {
                const auto begins = [](const auto &keys) { return !keys.empty() && keys.front().frame == 0 && keys.front().posed; };
                if (begins(ch.keys)) {
                  begin_posed.insert(edited ? doc.action : std::string());
                }
                for (const auto &[action, keys] : ch.actions) {
                  if (!(edited && action == doc.action) && begins(keys)) {
                    begin_posed.insert(action);
                  }
                }
              };
              add(b.position_keys);
              add(b.angle_keys);
              add(b.scale_keys);
            }
          }
          PosesCarried saved_poses(doc, keep ? keyed : std::vector<uint64_t>());
          SetupSnapshot before = setup_snapshot(doc, {armature_id});
          /* Rig changes are made on the setup frame of the mainline. */
          const std::string was_action = doc.action;
          /* Whoever's it is: an action of a bone layer around this one is edited here too. */
          const uint64_t was_owner = was_action.empty() ? 0 : doc.action_layer;
          const int was_frame = doc.frame_current;
          if (!was_action.empty()) {
            document_set_action(doc, 0, "");
          }
          doc.frame_current = 0;
          animation_sync(doc);
          armature = layer_find(doc, armature_id);
          /* IK Ends pinned from the start of a timeline (the main one, or an action): the way of each, for the frames
           * before its chain's first key, where only its pin bends it. */
          struct PinnedWay {
            std::string timeline;
            uint64_t bone = 0;
            int first = 0;
            Channel<float2> path = Channel<float2>::traced_place();
          };
          std::vector<PinnedWay> pinned;
          if (std::any_of(armature->bones.begin(), armature->bones.end(), [](const Bone &b) {
                const BoneConstraint *c = bone_ik_end(b);
                return c && (c->pin != IK_PIN_NONE || c->pin_keys.animated());
              }))
          {
            std::vector<std::string> timelines = {""};
            for (const std::string &action : armature->actions) {
              if (!action_adds_or_plays(doc, *armature, action) && !bone_fix_find(*armature, action)) {
                timelines.push_back(action);
              }
            }
            for (const std::string &timeline : timelines) {
              document_set_action(doc, timeline.empty() ? 0 : armature_id, timeline);
              animation_sync(doc);
              armature = layer_find(doc, armature_id);
              for (size_t i = 0; i < armature->bones.size(); i++) {
                const BoneConstraint *c = bone_ik_end(armature->bones[i]);
                if (!c || (c->pin_keys.animated() ? c->pin_keys.evaluate(0) : c->pin) == IK_PIN_NONE) {
                  continue;
                }
                const std::vector<int> frames = armature_ik_frames(*armature, i);
                const auto first = std::find_if(frames.begin(), frames.end(), [](int f) { return f >= 1; });
                if (frames.empty() || (first != frames.end() && *first == 1)) {
                  continue;
                }
                /* (With nothing keyed before the chain's first key there is no pose there to keep.) */
                const auto keyed_before = [&](const auto &ch) {
                  return std::any_of(ch.keys.begin(), ch.keys.end(),
                                     [&](const auto &k) { return k.frame >= 1 && k.frame < *first; });
                };
                if (first != frames.end() &&
                    std::none_of(armature->bones.begin(), armature->bones.end(), [&](const Bone &b) {
                      return keyed_before(b.position_keys) || keyed_before(b.angle_keys) || keyed_before(b.scale_keys);
                    }))
                {
                  continue;
                }
                pinned.push_back({timeline, armature->bones[i].id, first != frames.end() ? *first : 0,
                                  armature_ik_path(*armature, i)});
              }
            }
            document_set_action(doc, 0, "");
            animation_sync(doc);
            armature = layer_find(doc, armature_id);
          }
          const std::vector<BonePose> old_poses = armature_pose(*armature, false);
          std::map<uint64_t, std::pair<float2, float>> old_rest;
          for (const Bone &b : armature->bones) {
            old_rest[b.id] = {b.setup_position, b.setup_angle};
          }
          std::map<uint64_t, std::vector<BonePose>> inner_old;
          for (const uint64_t id : inner_rigs) {
            inner_old[id] = armature_pose(*layer_find(doc, id), false);
          }
          const auto depth_of = [&](const Bone &b) {
            int depth = 0;
            for (const Bone *p = bone_find(*armature, b.parent); p; p = bone_find(*armature, p->parent)) {
              depth++;
            }
            return depth;
          };
          int deepest = 0;
          for (const Bone &b : armature->bones) {
            deepest = std::max(deepest, depth_of(b));
          }
          /* A chain pinned at its end or base, and what hangs from it: the pin puts it where it shows, not its keys. */
          std::set<uint64_t> held_by_pin;
          for (size_t i = 0; i < armature->bones.size(); i++) {
            for (const BoneConstraint &c : armature->bones[i].constraints) {
              if ((c.type == BoneConstraintType::IKEnd || c.type == BoneConstraintType::IKBase) && c.enabled &&
                  (c.pin != IK_PIN_NONE || c.pin_keys.animated()))
              {
                for (const size_t j : armature_ik_chain(*armature, i, c.type)) {
                  held_by_pin.insert(armature->bones[j].id);
                }
              }
            }
          }
          /* Parents first: an applied bone takes its new rest (one not posed goes with its parent, as it shows); a bone
           * left out (by Selected, or not posed in a pinned chain; not an action bone) whose parent's rest moved keeps
           * where it rests, its rest worked out again in its parent's space. */
          std::set<uint64_t> moved;
          for (int depth = 0; depth <= deepest; depth++) {
            const std::vector<BonePose> now = armature_pose(*armature, false);
            for (Bone &b : armature->bones) {
              if (depth_of(b) != depth) {
                continue;
              }
              if (held_by_pin.count(b.parent)) {
                held_by_pin.insert(b.id);
              }
              const auto it = rest.find(b.id);
              /* Shown at its own angle from its parent's rest, which now is another: pointing the same way is another
               * angle there. */
              const auto rehung = [&](float angle) {
                const float2 way = bone_pose_find(old_poses, b.parent)->setup.apply_vector(rotate(float2{1.0f, 0.0f}, angle));
                const float2 local = bone_pose_find(now, b.parent)->setup.inverted().apply_vector(way);
                return angle + std::remainder(std::atan2(local.y, local.x) - angle, 2.0f * PI);
              };
              const bool own_angle = moved.count(b.parent) && !bone_is_controller(b) && angle_from_parent_rest(b);
              if (it != rest.end()) {
                b.setup_position = it->second.first;
                b.setup_angle = own_angle ? rehung(it->second.second) : it->second.second;
              }
              else if (own_angle && !(only_selected && !b.selected) &&
                       !held_by_pin.count(b.id))
              {
                /* It goes with its parent, pointing as it did. */
                b.setup_angle = rehung(b.setup_angle);
              }
              else if (((only_selected && !b.selected) || held_by_pin.count(b.id)) && moved.count(b.parent) &&
                       !action_bones.count(b.id) && !bone_is_controller(b))
              {
                const Transform2D local = bone_pose_find(now, b.parent)->setup.inverted() *
                                          bone_pose_find(old_poses, b.id)->setup;
                b.setup_position = {local.tx, local.ty};
                b.setup_angle = std::atan2(local.b, local.a);
              }
              else if (moved.count(b.parent) && bone_is_controller(b)) {
                /* A controller keeps its place on its parent: its keys are its knob's frames in its box, which no key
                 * could hold where it was, so its box goes on where its parent shows on every frame (and rests where
                 * its parent now rests). Its box, set in the setup's space, turns and sizes with its rest's change, so
                 * the knob's frames still put it where it showed. */
                const Transform2D change = bone_pose_find(now, b.parent)->setup *
                                           bone_pose_find(old_poses, b.parent)->setup.inverted();
                b.controller_box_angle += std::atan2(change.b, change.a);
                const float size = std::sqrt(std::abs(change.a * change.d - change.b * change.c));
                if (size > 1e-6f) {
                  controller_frame_size_set(b, b.controller_frame_size * size);
                }
              }
              else if (!moved.count(b.parent)) {
                continue;
              }
              moved.insert(b.id);
              /* Limit Angle holds turns from the rest: they keep the same angles in the parent's space. */
              for (BoneConstraint &c : b.constraints) {
                if (c.type == BoneConstraintType::LimitAngle) {
                  c.min_angle += old_rest[b.id].second - b.setup_angle;
                  c.max_angle += old_rest[b.id].second - b.setup_angle;
                }
              }
              b.position = b.setup_position;
              b.angle = b.setup_angle;
              bone_changes_from_values(b);
            }
          }
          /* Each bone's move from its old rest to its new one, to bend the setup drawings with. */
          const auto change_of = [](std::vector<BonePose> change, const std::vector<BonePose> &old) {
            for (BonePose &p : change) {
              const BonePose *was_at = bone_pose_find(old, p.id);
              if (!was_at) {
                p.skin = Transform2D();
                continue;
              }
              const BonePose &was = *was_at;
              p.pose = p.setup;
              p.setup = was.setup;
              p.skin = p.pose * p.setup.inverted();
              /* Where it runs too, for drawings bent along bone curves: from the old rest to the new. */
              p.head = p.setup_head;
              p.tail = p.setup_tail;
              p.setup_head = was.setup_head;
              p.setup_tail = was.setup_tail;
            }
            return change;
          };
          const std::vector<BonePose> own_change = change_of(armature_pose(*armature, false), old_poses);
          /* The bones hung from these bones, at their new rest. Those that show their own angle point as they did, as
           * this bone layer's do (again while one hangs from another: its parent's rest is right the time after). */
          bone_outer_parents_update(doc);
          for (bool turned = true; turned;) {
            turned = false;
            setup_snapshot_hang(doc, before);
            for (const SetupSnapshot::LayerSetup &s : before.layers) {
              if (s.layer == armature_id) {
                continue;
              }
              for (Bone &b : layer_find(doc, s.layer)->bones) {
                const SetupSnapshot::BoneSetup &was = s.bones.at(b.id);
                const float change = was.angle + was.hung - b.setup_angle;
                if (std::fabs(change) < 1e-5f) {
                  continue;
                }
                for (BoneConstraint &c : b.constraints) {
                  if (c.type == BoneConstraintType::LimitAngle) {
                    c.min_angle -= change;
                    c.max_angle -= change;
                  }
                }
                b.setup_angle += change;
                b.angle = b.setup_angle;
                bone_changes_from_values(b);
                turned = true;
              }
            }
          }
          std::map<uint64_t, std::vector<BonePose>> inner_change;
          for (const uint64_t id : inner_rigs) {
            inner_change[id] = change_of(armature_pose(*layer_find(doc, id), false), inner_old[id]);
          }
          for (const uint64_t id : drawings) {
            Layer *layer = layer_find(doc, id);
            /* Bent by the bones of its own bone layer. */
            const uint64_t rig_id = layer_armature(doc, id)->id;
            const Layer &rig = *layer_find(doc, rig_id);
            const std::vector<BonePose> &change = rig_id == armature_id ? own_change : inner_change[rig_id];
            const Transform2D armature_world = layer_world_transform(doc, rig_id);
            if (const Layer *by = layer_whole_binder(doc, *layer)) {
              /* Moved by its bone as a whole: its transform takes the bone's move, on every key. */
              const BonePose *p = bone_pose_find(change, by->parent_bone);
              if (!p) {
                continue;
              }
              const Transform2D above = layer_world_transform(doc, id) * layer->local_transform().inverted();
              const Transform2D skin = bone_follow_skin(rig, change, *p, by->parent_bone_attach, by->parent_bone_turn);
              const Transform2D m = above.inverted() * armature_world * skin * armature_world.inverted() * above;
              const float turn = std::atan2(m.b, m.a) * 180.0f / PI;
              /* Under a stretched bone the move is a skew too, which its scale and shear hold where no key of its turn,
               * scale or shear is in the way. */
              const auto has_keys = [](const auto &ch) { return ch.animated() || !ch.actions.empty(); };
              if (!has_keys(layer->rotation_keys) && !has_keys(layer->scale_keys) && !has_keys(layer->shear_keys)) {
                const float was = layer->rotation;
                const float2 scale = layer->scale, shear = layer->shear;
                const bool rigid = std::abs(m.a * m.a + m.b * m.b - 1.0f) < 1e-4f && std::abs(m.c * m.c + m.d * m.d - 1.0f) < 1e-4f &&
                                   std::abs(m.a * m.c + m.b * m.d) < 1e-4f;
                const float2 at = m.apply(layer->position);
                layer->set_local_transform(m * layer->local_transform(), scale.x < 0.0f);
                layer->position = at;
                if (rigid) {
                  layer->rotation = was + turn;
                  layer->scale = scale;
                  layer->shear = shear;
                }
              }
              else {
                layer->position = m.apply(layer->position);
                layer->rotation += turn;
              }
              const auto each = [](auto &ch, auto &&f) {
                for (auto &k : ch.keys) {
                  f(k.value);
                }
                for (auto &[action, keys] : ch.actions.writable()) {
                  for (auto &k : keys) {
                    f(k.value);
                  }
                }
              };
              each(layer->position_keys, [&](float2 &v) { v = m.apply(v); });
              /* (Its path's control points and handles with them.) */
              const auto map = [&](float2 &v) { v = m.apply(v); };
              for (Key<float2> &k : layer->position_keys.keys) {
                key_path_shape_map(k, map);
              }
              for (auto &[action, keys] : layer->position_keys.actions.writable()) {
                for (Key<float2> &k : keys) {
                  key_path_shape_map(k, map);
                }
              }
              each(layer->rotation_keys, [&](float &v) { v += turn; });
              continue;
            }
            frame_drawings_each_shown(*layer, [&] {
              const std::vector<Transform2D> skins = layer_point_skins_posed(doc, *layer, change);
              VectorDrawing &d = layer->drawing;
              for (size_t i = 0; i < d.points.size() && i < skins.size(); i++) {
                d.points[i].pos = skins[i].apply(d.points[i].pos);
              }
              for (Curve &curve : d.curves) {
                for (CurvePoint &cp : curve.points) {
                  if (cp.handles_set && size_t(cp.point) < skins.size()) {
                    cp.handle_in = skins[size_t(cp.point)].apply_vector(cp.handle_in);
                    cp.handle_out = skins[size_t(cp.point)].apply_vector(cp.handle_out);
                  }
                }
              }
              if (layer->frame_by_frame) {
                /* A frame-by-frame drawing rests as it is, whatever frame shows it. */
                drawing_take_setup(d);
              }
            });
          }
          animation_record(doc);
          setup_snapshot_hang(doc, before);
          keep_poses(doc, before, true); /* (What has no keys is held below.) */
          if (keep) {
            saved_poses.bones(before);
          }
          /* A timeline without keys for a bone shows it at rest: where the rest moved, it gets one key
           * (frame 1 on) holding the old rest, so it shows as it did. */
          const std::map<uint64_t, SetupSnapshot::BoneSetup> &was_setups = before.layers.front().bones;
          /* (Its own actions and those of the bone layers around it, which it is in too. Not one that adds its keys, nor a
           * fix, as their change from the setup: nothing where it has none.) */
          std::vector<std::string> held_actions;
          for (const Layer *owner = armature; owner; owner = layer_armature(doc, owner->id)) {
            for (const std::string &action : owner->actions) {
              if (!action_adds_or_plays(doc, *owner, action) && !bone_fix_find(*owner, action)) {
                held_actions.push_back(action);
              }
            }
          }
          for (Bone &b : armature->bones) {
            /* (A bone whose Copy constraints' targets moved shows differently too, though it rests where it did.) */
            const BoneCopyShift copied = bone_copy_shift(*armature, b, was_setups);
            if ((!moved.count(b.id) && !copied.any()) || bone_is_controller(b)) {
              continue;
            }
            const auto &[was_position, was_angle] = old_rest[b.id];
            const float turn = was_angle + was_setups.at(b.id).hung - b.setup_angle + copied.angle;
            const float2 transform = rotate(was_position + copied.position - b.setup_position, -b.setup_angle);
            /* (The pose on frame 0 alone is one too: keep_poses has it where it was, on every frame after.) */
            const auto posed = [](const auto &keys) {
              return std::any_of(keys.begin(), keys.end(), [](const auto &k) { return k.frame != 0 || k.posed; });
            };
            const auto hold = [&](auto &ch, auto value, bool needed) {
              if (!needed) {
                return;
              }
              const auto begin = [&](auto &keys) {
                if (keys.empty() || keys.front().frame != 0) {
                  keys.emplace(keys.begin());
                }
                if (!keys.front().posed) {
                  keys.front().posed = true;
                  keys.front().value = value;
                  keys.front().rest = {};
                }
              };
              if (!posed(ch.keys)) {
                ch.set_key(0, decltype(value){});
                ch.set_key(1, value);
              }
              if (keep && begin_posed.contains("")) {
                begin(ch.keys);
              }
              for (const std::string &action : held_actions) {
                auto &keys = ch.actions[action];
                if (!posed(keys)) {
                  keys.clear();
                  keys.emplace_back();
                  keys.back().frame = 1;
                  keys.back().value = value;
                }
                if (keep && begin_posed.contains(action)) {
                  begin(keys);
                }
              }
            };
            hold(b.angle_keys, turn, std::fabs(turn) > 1e-7f);
            hold(b.position_keys, transform, length(transform) > 1e-7f);
          }
          /* A held bone in a pinned chain is one more key on the way of the chain's point, which passes where the keys
           * alone put it there: the chain is bent on that frame to have it where the pin did. Its first key after is
           * as it was. */
          const bool auto_key = doc.auto_key, freeze = doc.auto_freeze_keys;
          const AutoKeyMode mode = doc.auto_key_mode;
          for (const PinnedWay &way : pinned) {
            document_set_action(doc, way.timeline.empty() ? 0 : armature_id, way.timeline);
            doc.frame_current = 1;
            animation_sync(doc);
            armature = layer_find(doc, armature_id);
            const auto end = std::find_if(armature->bones.begin(), armature->bones.end(),
                                          [&](const Bone &b) { return b.id == way.bone; });
            const size_t i = size_t(end - armature->bones.begin());
            const std::vector<size_t> chain = armature_ik_chain(*armature, i, BoneConstraintType::IKEnd);
            if (std::none_of(chain.begin(), chain.end(), [&](size_t j) {
                  return armature->bones[j].angle_keys.key_at(1) || armature->bones[j].position_keys.key_at(1);
                }))
            {
              continue;
            }
            /* (Every bone's: the end's children turn with it, to keep their angle.) */
            std::vector<float> later, angles;
            for (const Bone &b : armature->bones) {
              later.push_back(b.angle_keys.animated() ? b.angle_keys.evaluate(way.first) :
                                                        b.turn - b.angle_keys.from_action_bones);
              angles.push_back(b.angle);
            }
            IKReach how;
            how.soft = false;
            armature_ik_reach(*armature, i, BoneConstraintType::IKEnd,
                              armature_ik_path_space(*armature, i, 1).apply(way.path.evaluate(1)), how);
            for (size_t j = 0; j < angles.size(); j++) {
              angles[j] -= armature->bones[j].angle;
            }
            /* Keyed on that frame alone, whatever the settings for keying are. */
            doc.auto_key = true;
            doc.auto_freeze_keys = false;
            doc.auto_key_mode = AutoKeyMode::AddReplace;
            animation_record(doc);
            doc.auto_key = auto_key;
            doc.auto_freeze_keys = freeze;
            doc.auto_key_mode = mode;
            armature = layer_find(doc, armature_id);
            for (size_t j = 0; way.first > 1 && j < angles.size(); j++) {
              Channel<float> &ch = armature->bones[j].angle_keys;
              if (angles[j] != 0.0f && ch.animated() && !ch.key_at(way.first)) {
                ch.set_key(way.first, later[j]);
              }
            }
          }
          if (!pinned.empty()) {
            document_set_action(doc, 0, "");
            doc.frame_current = 0;
          }
          animation_sync(doc);
          if (!was_action.empty() && was_owner) {
            document_set_action(doc, was_owner, was_action);
          }
          doc.frame_current = was_frame;
          animation_sync(doc);
          if (keep) {
            drawings_shown_keep_all(doc, kept, true);
            animation_sync(doc);
            if (const int carried = saved_poses.finish(); carried > 0) {
              said.push_back(std::to_string(carried) + (carried == 1 ? " saved pose goes" : " saved poses go") +
                             " with the new rest, to look the same");
            }
            doc.springs_still = false;
            animation_sync(doc);
          }
          std::vector<std::string> stopped = fixes_before;
          for (const std::string &name : fixes_playing(*layer_find(doc, armature_id))) {
            std::erase(stopped, name);
          }
          if (!stopped.empty()) {
            said.push_back((stopped.size() == 1 ? "The fix " : "The fixes ") + names_joined(stopped) +
                           (stopped.size() == 1 ? " stops playing: its pose is the rest now" : " stop playing: their poses are the rest now"));
          }
          if (!said.empty()) {
            std::string text = said.front();
            for (size_t i = 1; i < said.size(); i++) {
              text += ". " + said[i];
            }
            report(ReportType::Info, text);
          }
          return OpStatus::Finished;
        },
        {keep_rest_property});
  }
  /* Bone Follows Selection (the Armature modifier's menu): on every frame the selected points (all of
   * the layer's when none are) are keyed in the timeline being edited, the layer's parent bone is
   * keyed where the selection shows, with Move Only Bones (the drawings it bends are keyed back where
   * they showed). For a bone that follows a feature through an action bone action, as an eye through a head
   * turn. Keep Offset moves it by the selection's move from frame 0 (off: its head onto the
   * selection's middle); Fit also keys the selection's turn, or its turn and size (a best fit). */
  const OpProperty follow_offset_property = op_bool_property(
      "keep_offset", "Keep Offset", "Move the bone by the selection's move from frame 0",
      "1");
  OpProperty follow_fit_property;
  follow_fit_property.name = "fit";
  follow_fit_property.label = "Fit";
  follow_fit_property.description = "What of the selection's motion the bone takes: move, turn or size";
  follow_fit_property.kind = OpProperty::Kind::Enum;
  follow_fit_property.items = {{"MOVE", "Move"}, {"TURN", "Move & Turn"}, {"SCALE", "Move, Turn & Scale"}};
  follow_fit_property.fallback = "MOVE";
  const OpProperty follow_children_property = op_bool_property(
      "move_children", "Move Children",
      "Bring the bone's children along; off, they're keyed to stay",
      "1");
  rig_operator(
      "layer.bone_follow_selection", "Bone Follows Selection",
      "Key the parent bone to follow the selected points, keeping the drawings",
      [](Context &C) {
        const Layer *l = C.document ? document_active_layer(*C.document) : nullptr;
        return l && (l->has_drawing() || l->is_group()) && !l->is_bone_layer() && layer_armature(*C.document, l->id);
      },
      [](Context &C) {
        Document &doc = *C.document;
        Layer *layer = document_active_layer(doc);
        const uint64_t layer_id = layer->id;
        const Layer *binding = layer_binding_group(doc, layer_id);
        const uint64_t bone_id = binding ? binding->parent_bone : layer->parent_bone;
        Layer *armature = const_cast<Layer *>(layer_armature(doc, layer_id));
        if (!bone_find(*armature, bone_id)) {
          report(ReportType::Warning, std::string("Give the ") + (layer->is_group() ? "group" : "layer") +
                                          " a Parent Bone first");
          return OpStatus::Cancelled;
        }
        if (doc.frame_current == 0 && doc.action.empty()) {
          report(ReportType::Warning, "Frame 0 is the setup pose: use it in an action or on a posed frame");
          return OpStatus::Cancelled;
        }
        animation_record(doc);
        /* The selection: the layer's selected points, or a group's, those of the drawings inside it; all of
         * them when none are selected. */
        std::vector<uint64_t> sources;
        const auto inside = [&](uint64_t id) {
          for (const Layer *up = layer_parent(doc, id); up; up = layer_parent(doc, up->id)) {
            if (up->id == layer_id) {
              return true;
            }
          }
          return false;
        };
        if (layer->is_group()) {
          for (const Layer *l : document_layers_flat(doc)) {
            if (l->has_drawing() && !l->is_reference() && inside(l->id)) {
              sources.push_back(l->id);
            }
          }
        }
        else {
          sources.push_back(layer_id);
        }
        std::vector<std::pair<uint64_t, std::vector<size_t>>> picked;
        bool any_selected = false;
        for (const uint64_t id : sources) {
          const VectorDrawing &d = layer_find(doc, id)->drawing;
          for (const MeshPoint &p : d.points) {
            any_selected = any_selected || p.selected;
          }
        }
        size_t count = 0;
        for (const uint64_t id : sources) {
          const VectorDrawing &d = layer_find(doc, id)->drawing;
          std::vector<size_t> points;
          for (size_t i = 0; i < d.points.size(); i++) {
            if (d.points[i].selected || !any_selected) {
              points.push_back(i);
            }
          }
          if (!points.empty()) {
            count += points.size();
            picked.push_back({id, std::move(points)});
          }
        }
        /* The frames the selection is keyed on here, and how its keys move on from each (a Cycle: from which frame it
         * starts over). */
        struct MovesOn {
          Interp interp = Interp::Smooth;
          int from = 0;
        };
        std::map<int, MovesOn> frames;
        const auto add = [&](const auto &ch) {
          for (const auto &k : ch.keys) {
            if (k.frame != 0 && !frames.count(k.frame)) {
              frames[k.frame] = {k.interp, k.interp == Interp::Cycle ? cycle_start(ch, k) : 0};
            }
          }
        };
        for (const auto &[id, points] : picked) {
          const VectorDrawing &d = layer_find(doc, id)->drawing;
          std::set<int> picked_points;
          for (const size_t i : points) {
            add(d.points[i].pos_keys);
            picked_points.insert(int(i));
          }
          for (const Curve &curve : d.curves) {
            for (const CurvePoint &cp : curve.points) {
              if (picked_points.count(cp.point)) {
                add(cp.handle_in_keys);
                add(cp.handle_out_keys);
              }
            }
          }
        }
        if (frames.empty() || count == 0) {
          report(ReportType::Warning, "The selection has no keys in this timeline");
          return OpStatus::Cancelled;
        }
        /* The selection's own frames: a key added on another frame moves as the selection does there. */
        const std::map<int, MovesOn> selection_frames = frames;
        const std::string fit = op_arg(C, "fit", "MOVE");
        const bool turn = fit == "TURN" || fit == "SCALE", grow = fit == "SCALE";
        /* The bone's own keys here too: it follows the selection from now on, so a key it had on
         * another frame (an Auto-Freeze key from before it moved, say) would pull it away there. */
        {
          const Bone &b = *bone_find(*armature, bone_id);
          add(b.position_keys);
          if (turn) {
            add(b.angle_keys);
          }
          if (grow) {
            add(b.scale_keys);
          }
        }
        const std::string offset_arg = op_arg(C, "keep_offset", "1");
        const bool keep_offset = offset_arg == "1" || offset_arg == "True" || offset_arg == "true";
        const uint64_t armature_id = armature->id;
        /* What the bone moves: drawings it bends point by point, and layers (groups) it moves as a whole. Those of the bone layers
         * inside with bones hung from this one's too. */
        std::vector<uint64_t> rigs = HungChildrenKeep(doc, {armature_id}).layers();
        rigs.push_back(armature_id);
        std::vector<uint64_t> drawings, wholes;
        for (const Layer *l : document_layers_flat(doc)) {
          const Layer *above = layer_armature(doc, l->id);
          if (!above || std::find(rigs.begin(), rigs.end(), above->id) == rigs.end() || l->is_bone_layer() || l->is_reference()) {
            continue;
          }
          drawings.push_back(l->id);
          if (l->followed_bone() != 0 && !layer_binding_group(doc, l->id)) {
            wholes.push_back(l->id);
          }
        }
        const std::string children_arg = op_arg(C, "move_children", "1");
        const bool move_children = children_arg == "1" || children_arg == "True" || children_arg == "true";
        /* A layer moved as a whole that holds the selection (a group the bone follows): the bone takes
         * its motion, so its drawings' points are keyed back where they showed, their keys left with
         * what the bone doesn't do; its own transform is left alone. */
        const auto under = [&](uint64_t id, uint64_t ancestor) {
          for (const Layer *up = layer_find(doc, id); up; up = layer_parent(doc, up->id)) {
            if (up->id == ancestor) {
              return true;
            }
          }
          return false;
        };
        /* Only where the layers between turn and size the same on every frame: the points sit inside
         * their transforms, so under a keyed turn or size the bone's straight move would bend there
         * between keys. Otherwise the layer's transform is keyed back instead, which is exact. */
        const auto steady = [](const auto &ch) {
          return std::all_of(ch.keys.begin(), ch.keys.end(), [&](const auto &k) { return k.value == ch.keys.front().value; });
        };
        const auto rigid_inside = [&](uint64_t w) {
          for (const Layer *l : document_layers_flat(doc)) {
            if ((l->id == w || under(l->id, w)) && (!steady(l->rotation_keys) || !steady(l->scale_keys))) {
              return false;
            }
          }
          return true;
        };
        std::vector<uint64_t> repoint;
        std::erase_if(wholes, [&](uint64_t w) {
          const bool holds = std::any_of(sources.begin(), sources.end(), [&](uint64_t s) { return under(s, w); }) &&
                             rigid_inside(w);
          if (holds) {
            for (const uint64_t id : drawings) {
              if (under(id, w) && layer_find(doc, id)->has_drawing()) {
                repoint.push_back(id);
              }
            }
          }
          return holds;
        });
        /* The frames what it moves is keyed on too: a key there left as it was would pull it away for a
         * frame. */
        std::set<std::pair<uint64_t, uint64_t>> moving{{armature_id, bone_id}};
        for (bool more = move_children; more;) {
          more = false;
          for (const uint64_t rig : rigs) {
            for (const Bone &c : layer_find(doc, rig)->bones) {
              if (moving.count(c.parent != 0 ? std::pair(rig, c.parent) : std::pair(c.outer_layer, c.outer_bone))) {
                more = moving.insert({rig, c.id}).second || more;
              }
            }
          }
        }
        /* Bone `bone` of the bone layer `l` is in moves. */
        const auto moves = [&](const Layer &l, uint64_t bone) {
          const Layer *rig = layer_armature(doc, l.id);
          return rig && moving.count({rig->id, bone}) != 0;
        };
        const auto add_drawing = [&](const Layer &l) {
          for (const MeshPoint &p : l.drawing.points) {
            add(p.pos_keys);
          }
          for (const Curve &curve : l.drawing.curves) {
            for (const CurvePoint &cp : curve.points) {
              add(cp.handle_in_keys);
              add(cp.handle_out_keys);
            }
          }
        };
        for (const uint64_t w : wholes) {
          const Layer *l = layer_find(doc, w);
          if (moves(*l, l->followed_bone())) {
            add(l->position_keys);
            add(l->rotation_keys);
            add(l->scale_keys);
          }
        }
        for (const uint64_t id : repoint) {
          add_drawing(*layer_find(doc, id));
        }
        for (const uint64_t id : drawings) {
          const Layer *l = layer_find(doc, id);
          if (layer_moved_whole(doc, *l)) {
            continue;
          }
          /* A group above with a Parent Bone bends it with its bone, its own weights left out. */
          const Layer &by = layer_bone_binder(doc, *l);
          bool bent = by.points_follow_bone() && moves(by, by.parent_bone);
          const bool weighed = &by == l && layer_bones_bend(doc, *l);
          for (size_t i = 0; i < l->drawing.points.size() && !bent && weighed; i++) {
            for (const BoneWeight &w : l->drawing.points[i].weights) {
              bent = bent || (w.weight > 0.0f && moves(*l, w.bone));
            }
          }
          if (bent) {
            add_drawing(*l);
          }
        }
        std::vector<int> frame_list;
        for (auto &[f, moves_on] : frames) {
          frame_list.push_back(f);
          if (!selection_frames.count(f)) {
            auto at = selection_frames.upper_bound(f);
            moves_on = at == selection_frames.begin() ? at->second : std::prev(at)->second;
            /* (The loop is the Cycle key's own: a key past it is one it plays up to.) */
            if (moves_on.interp == Interp::Cycle) {
              moves_on = {};
            }
          }
        }
        /* `ch`'s key on `f` moving on so. */
        const auto moves_on_as = [](auto &ch, int f, const MovesOn &how) {
          if (auto *k = ch.key_at(f)) {
            k->interp = how.interp;
            if (how.interp == Interp::Cycle) {
              k->cycle_absolute = false;
              k->cycle_back = std::max(f - how.from, 0);
            }
          }
        };
        const int was_frame = doc.frame_current;
        /* Where the selection rests (frame 0) and shows on each frame, in the bone layer's space. */
        std::vector<float2> rest;
        for (const auto &[id, points] : picked) {
          const Transform2D to_armature0 =
              layer_setup_world_transform(doc, armature_id).inverted() * layer_setup_world_transform(doc, id);
          for (const size_t i : points) {
            rest.push_back(to_armature0.apply(point_setup_pos(layer_find(doc, id)->drawing.points[i])));
          }
        }
        const DrawingsShown before = drawings_shown_capture_frames(doc, drawings, frame_list);
        struct Target {
          float2 head;
          float angle = 0.0f, size = 1.0f;
          /* The layers moved as a whole, where they show (document space). */
          std::vector<Transform2D> wholes;
          /* The children kept in place, as they are. */
          BoneChildrenStay children;
          /* The repointed drawings' points and handles as they show (document space). */
          std::vector<std::vector<float2>> points;
          std::vector<std::vector<std::pair<float2, float2>>> handles;
        };
        std::vector<Target> targets;
        float2 rest_middle;
        for (const float2 p : rest) {
          rest_middle += p;
        }
        rest_middle = rest_middle / float(rest.size());
        const BonePose setup = *bone_pose_find(armature_keyed_pose(*armature, false), bone_id);
        for (const int f : frame_list) {
          doc.frame_current = f;
          animation_sync(doc);
          std::vector<float2> now;
          float2 middle;
          for (const auto &[id, points] : picked) {
            const Layer *l = layer_find(doc, id);
            const std::vector<Transform2D> skins = layer_point_skins(doc, *l);
            const Transform2D to_armature =
                layer_world_transform(doc, armature_id).inverted() * layer_world_transform(doc, id);
            for (const size_t i : points) {
              now.push_back(to_armature.apply(skins[i].apply(l->drawing.points[i].pos)));
              middle += now.back();
            }
          }
          middle = middle / float(now.size());
          /* The best turn and size taking the resting selection to this one, about their middles. */
          float dots = 0.0f, crosses = 0.0f, was_spread = 0.0f, now_spread = 0.0f;
          for (size_t k = 0; k < now.size(); k++) {
            const float2 a = rest[k] - rest_middle, b = now[k] - middle;
            dots += dot(a, b);
            crosses += a.x * b.y - a.y * b.x;
            was_spread += dot(a, a);
            now_spread += dot(b, b);
          }
          Target t;
          t.angle = turn && (dots != 0.0f || crosses != 0.0f) ? std::atan2(crosses, dots) : 0.0f;
          t.size = grow && was_spread > 1e-12f ? std::sqrt(now_spread / was_spread) : 1.0f;
          t.head = keep_offset ? middle + rotate(setup.setup_head - rest_middle, t.angle) * t.size : middle;
          for (const uint64_t id : wholes) {
            t.wholes.push_back(layer_world_transform(doc, id));
          }
          if (!move_children) {
            t.children = BoneChildrenStay(doc, armature_id, bone_id);
          }
          for (const uint64_t id : repoint) {
            const Layer *l = layer_find(doc, id);
            const std::vector<Transform2D> skins = layer_point_skins(doc, *l);
            const Transform2D world = layer_world_transform(doc, id);
            std::vector<float2> pts;
            for (size_t i = 0; i < l->drawing.points.size() && i < skins.size(); i++) {
              pts.push_back((world * skins[i]).apply(l->drawing.points[i].pos));
            }
            std::vector<std::pair<float2, float2>> hs;
            for (const Curve &curve : l->drawing.curves) {
              for (const CurvePoint &cp : curve.points) {
                const Transform2D m = world * (size_t(cp.point) < skins.size() ? skins[size_t(cp.point)] : Transform2D());
                hs.push_back({m.apply_vector(cp.handle_in), m.apply_vector(cp.handle_out)});
              }
            }
            t.points.push_back(std::move(pts));
            t.handles.push_back(std::move(hs));
          }
          targets.push_back(std::move(t));
        }
        /* The bone keyed there (its parent as posed on that frame), every key moving on as the
         * selection's do; a layer it moves as a whole keyed back where it showed. */
        const bool auto_key = doc.auto_key, auto_freeze = doc.auto_freeze_keys;
        doc.auto_key = true;
        /* Only this bone is keyed: Auto-Freeze would key every other bone on these frames too. */
        doc.auto_freeze_keys = false;
        const float setup_angle = std::atan2(setup.setup.b, setup.setup.a);
        /* Each channel keyed for the bone and the children kept in place, as it is to be on each frame. */
        std::vector<std::pair<uint64_t, uint64_t>> keyed{{armature_id, bone_id}};
        for (const auto &child : targets.front().children.children()) {
          keyed.push_back(child);
        }
        std::vector<std::vector<std::tuple<float2, float, float2>>> values;
        for (size_t fi = 0; fi < frame_list.size(); fi++) {
          const int f = frame_list[fi];
          const MovesOn moves_on = frames[f];
          doc.frame_current = f;
          animation_sync(doc);
          armature = layer_find(doc, armature_id);
          Bone &b = *bone_find(*armature, bone_id);
          const std::vector<BonePose> posed = armature_keyed_pose(*armature, false);
          const BonePose *parent = bone_pose_find(posed, b.parent);
          /* The axes its angle is in: not its parent's where it doesn't inherit the turn, or the parent is mirrored. */
          const Transform2D to_axes = bone_axes_inverse(*armature, b, parent, false);
          b.position = bone_pose_find(posed, bone_id)->seat.inverted().apply(targets[fi].head);
          if (turn) {
            const float angle = setup_angle + targets[fi].angle;
            const float2 along = to_axes.apply_vector({std::cos(angle), std::sin(angle)});
            b.angle = std::atan2(along.y, along.x);
          }
          if (grow) {
            b.scale = float2{targets[fi].size, targets[fi].size};
          }
          /* Children kept in place: worked out again in the bone's new pose, from how they were before any frame was keyed. */
          targets[fi].children.put_back(doc);
          bone_outer_parents_update(doc);
          animation_record(doc);
          for (const auto &[in, id] : targets[fi].children.children()) {
            Bone &c = *bone_find(*layer_find(doc, in), id);
            moves_on_as(c.position_keys, f, moves_on);
            moves_on_as(c.scale_keys, f, moves_on);
            moves_on_as(c.angle_keys, f, moves_on);
          }
          moves_on_as(b.position_keys, f, moves_on);
          if (turn) {
            moves_on_as(b.angle_keys, f, moves_on);
          }
          if (grow) {
            moves_on_as(b.scale_keys, f, moves_on);
          }
          for (size_t wi = 0; wi < wholes.size(); wi++) {
            Layer *l = layer_find(doc, wholes[wi]);
            const Transform2D above = layer_world_transform(doc, l->id) * l->local_transform().inverted();
            float2 position, scale;
            float rotation = 0.0f;
            local_from_transform(above.inverted() * targets[fi].wholes[wi], l->scale, l->rotation, &position,
                                 &rotation, &scale);
            if (length(position - l->position) < 1e-7f && std::fabs(rotation - l->rotation) < 1e-5f &&
                length(scale - l->scale) < 1e-7f)
            {
              continue;
            }
            /* Unkeyed channels get their setup key too, so the other frames stay as they were. */
            if (!l->position_keys.animated()) {
              l->position_keys.set_key(0, l->position);
            }
            if (!l->rotation_keys.animated()) {
              l->rotation_keys.set_key(0, l->rotation);
            }
            if (!l->scale_keys.animated()) {
              l->scale_keys.set_key(0, l->scale);
            }
            l->position_keys.set_key(f, position);
            l->rotation_keys.set_key(f, rotation);
            l->scale_keys.set_key(f, scale);
            moves_on_as(l->position_keys, f, moves_on);
            moves_on_as(l->rotation_keys, f, moves_on);
            moves_on_as(l->scale_keys, f, moves_on);
            l->position = position;
            l->rotation = rotation;
            l->scale = scale;
          }
          /* The drawings of a group the bone follows, keyed back where they showed. */
          for (size_t ri = 0; ri < repoint.size(); ri++) {
            Layer *l = layer_find(doc, repoint[ri]);
            const std::vector<Transform2D> skins = layer_point_skins(doc, *l);
            const Transform2D world = layer_world_transform(doc, l->id);
            VectorDrawing &d = l->drawing;
            const std::vector<float2> &pts = targets[fi].points[ri];
            for (size_t i = 0; i < d.points.size() && i < skins.size() && i < pts.size(); i++) {
              const float2 at = (world * skins[i]).inverted().apply(pts[i]);
              if (length(at - d.points[i].pos) > 1e-7f) {
                d.points[i].pos = at;
              }
            }
            size_t h = 0;
            for (Curve &curve : d.curves) {
              for (CurvePoint &cp : curve.points) {
                if (cp.handles_set && h < targets[fi].handles[ri].size() && size_t(cp.point) < skins.size()) {
                  const Transform2D undo = (world * skins[size_t(cp.point)]).inverted();
                  cp.handle_in = undo.apply_vector(targets[fi].handles[ri][h].first);
                  cp.handle_out = undo.apply_vector(targets[fi].handles[ri][h].second);
                }
                h++;
              }
            }
          }
          animation_record(doc);
          values.emplace_back();
          for (const auto &[in, id] : keyed) {
            const Bone &c = *bone_find(*layer_find(doc, in), id);
            values.back().emplace_back(bone_transform_from_position(c, c.position) - c.position_keys.from_action_bones,
                                       c.angle - c.setup_angle - c.angle_keys.from_action_bones,
                                       c.scale - c.scale_keys.from_action_bones);
          }
        }
        /* One that hadn't changed on a frame has no key there: those of the other frames would pull it off. */
        for (size_t ki = 0; ki < keyed.size(); ki++) {
          Bone &c = *bone_find(*layer_find(doc, keyed[ki].first), keyed[ki].second);
          const auto hold = [&](auto &ch, size_t fi, const auto &value) {
            if (ch.animated() && !ch.key_at(frame_list[fi])) {
              ch.set_key(frame_list[fi], value);
              moves_on_as(ch, frame_list[fi], frames[frame_list[fi]]);
            }
          };
          for (size_t fi = 0; fi < frame_list.size(); fi++) {
            const auto &[position, angle, scale] = values[fi][ki];
            hold(c.position_keys, fi, position);
            if (turn || ki > 0) {
              hold(c.angle_keys, fi, angle);
            }
            if (grow || ki > 0) {
              hold(c.scale_keys, fi, scale);
            }
          }
        }
        doc.auto_key = auto_key;
        doc.auto_freeze_keys = auto_freeze;
        doc.frame_current = was_frame;
        animation_sync(doc);
        /* Move Only Bones: what the bone bends goes back where it showed. */
        drawings_shown_keep(doc, before);
        return OpStatus::Finished;
      },
      {follow_offset_property, follow_fit_property, follow_children_property});
  /* Ctrl A: the Apply menu, as in pose mode. */
  {
    OperatorType ot;
    ot.idname = "armature.apply_menu";
    ot.name = "Apply";
    ot.description = "Choose what to apply to the bones' rest pose";
    ot.flag = OPTYPE_REGISTER;
    ot.poll = bone_layer_active;
    ot.exec = [](Context &C) {
      C.wm->menu_request = "bone_apply";
      return OpStatus::Finished;
    };
    operators().add(std::move(ot));
  }

  /* --- Collections: the document's tags, and each bone layer's panel of them (bone collections) --- */
  rig_operator("armature.collection_add", "Add Collection to Panel",
               "Add a collection to the bone layer's Collections panel",
               bone_layer_active, [](Context &C) {
                 Document &doc = *C.document;
                 Layer &armature = *document_active_layer(doc);
                 const std::string name = op_arg(C, "collection");
                 if (name == BONE_COLLECTION_ALL) {
                   return OpStatus::Cancelled;
                 }
                 const Collection *c = name.empty() ? nullptr : collection_find_by_name(doc, name);
                 if (c && bone_collection_find(armature, c->id)) {
                   return OpStatus::Cancelled;
                 }
                 const uint64_t id = c ? c->id : collection_new(doc, name.empty() ? op_arg(C, "name") : name).id;
                 bone_collection_add(armature, id);
                 return OpStatus::Finished;
               });
  rig_operator("armature.collection_remove", "Remove Collection from Panel",
               "Take the collection off the panel; its bones and layers stay in it",
               bone_layer_active, [](Context &C) {
                 Layer &armature = *document_active_layer(*C.document);
                 if (all_arg(C, armature)) {
                   report(ReportType::Warning, "All always holds every bone: it can't be removed");
                   return OpStatus::Cancelled;
                 }
                 const BoneCollection *c = collection_arg(C, armature);
                 if (!c) {
                   return OpStatus::Cancelled;
                 }
                 bone_collection_remove(armature, c->id);
                 return OpStatus::Finished;
               });
  rig_operator("armature.collection_delete", "Delete Collection",
               "Delete the collection everywhere",
               [](Context &C) { return C.document != nullptr; }, [](Context &C) {
                 Document &doc = *C.document;
                 const std::string name = op_arg(C, "collection");
                 const Layer *active = document_active_layer(doc);
                 const Collection *c = !name.empty() ? collection_find_by_name(doc, name)
                                       : active && active->is_bone_layer()
                                           ? collection_find(doc, active->active_collection)
                                           : nullptr;
                 if (!c) {
                   return OpStatus::Cancelled;
                 }
                 collection_delete(doc, c->id);
                 return OpStatus::Finished;
               });
  rig_operator("armature.collection_unassign_all", "Unassign Collection",
               "Empty the collection, keeping it on the panels",
               [](Context &C) { return C.document != nullptr; }, [](Context &C) {
                 Document &doc = *C.document;
                 const std::string name = op_arg(C, "collection");
                 const Layer *active = document_active_layer(doc);
                 const Collection *c = !name.empty() ? collection_find_by_name(doc, name)
                                       : active && active->is_bone_layer()
                                           ? collection_find(doc, active->active_collection)
                                           : nullptr;
                 if (!c) {
                   return OpStatus::Cancelled;
                 }
                 if (collection_unassign_all(doc, c->id) == 0) {
                   report(ReportType::Warning, "Nothing is in " + c->name);
                   return OpStatus::Cancelled;
                 }
                 return OpStatus::Finished;
               });
  rig_operator("armature.collection_move", "Move Collection",
               "Move the active collection up or down the panel",
               bone_layer_active, [](Context &C) {
                 Layer &armature = *document_active_layer(*C.document);
                 auto &list = armature.bone_collections;
                 const auto it = std::find_if(list.begin(), list.end(),
                                              [&](const BoneCollection &c) { return c.id == armature.active_collection; });
                 if (it == list.end()) {
                   return OpStatus::Cancelled;
                 }
                 const bool up = op_arg(C, "direction", "UP") == "UP";
                 if ((up && it == list.begin()) || (!up && it + 1 == list.end())) {
                   return OpStatus::Cancelled;
                 }
                 std::iter_swap(it, up ? it - 1 : it + 1);
                 return OpStatus::Finished;
               });
  /* Assign / Remove: the selected bones, and the drawings picked in the Layers editor. */
  for (const bool assign : {true, false}) {
    rig_operator(
        assign ? "armature.collection_assign" : "armature.collection_unassign",
        assign ? "Assign to Collection" : "Remove from Collection",
        assign ? "Put the selected bones and picked drawings in the active collection"
               : "Take the selected bones and picked drawings out of the active collection",
        armature_poll, [assign](Context &C) {
          /* The bone layer worked on: the active one, or the one a drawing being edited is in. */
          Document &doc = *C.document;
          Layer &armature = *active_armature(C);
          if (all_arg(C, armature)) {
            report(ReportType::Warning, "Every bone is in All: assign to (or remove from) another collection");
            return OpStatus::Cancelled;
          }
          const uint64_t id = collection_arg_id(C, armature);
          if (!id) {
            report(ReportType::Warning, "Add a collection first");
            return OpStatus::Cancelled;
          }
          int changed = 0;
          const auto apply = [&](std::vector<uint64_t> &ids) {
            if (assign && !in_collection(ids, id)) {
              ids.push_back(id);
              changed++;
            }
            else if (!assign && in_collection(ids, id)) {
              std::erase(ids, id);
              changed++;
            }
          };
          for (Bone &b : armature.bones) {
            if (b.selected || b.select_head || b.select_tail) {
              apply(b.collections);
            }
          }
          for (Layer *d : collection_drawings(doc, armature)) {
            apply(d->collections);
          }
          if (changed == 0) {
            report(ReportType::Warning, assign ? "Select bones (or pick drawings in the Layers editor) to assign"
                                               : "None of the selected bones or picked drawings is in it");
            return OpStatus::Cancelled;
          }
          if (assign) {
            bone_collection_ensure(armature, id);
          }
          family_deselect_hidden(doc, armature);
          return OpStatus::Finished;
        });
  }
  /* Select / Deselect: every shown bone of the collection, and its drawings' points. */
  for (const bool select : {true, false}) {
    rig_operator(select ? "armature.collection_select" : "armature.collection_deselect",
                 select ? "Select Collection" : "Deselect Collection",
                 select ? "Select the active collection's bones and its drawings' points"
                        : "Deselect the active collection's bones and its drawings' points",
                 bone_layer_active, [select](Context &C) {
                   Document &doc = *C.document;
                   Layer &armature = *document_active_layer(doc);
                   /* All: every shown bone and editable drawing. */
                   const bool all = all_arg(C, armature);
                   const uint64_t id = all ? 0 : collection_arg_id(C, armature);
                   if (!all && !id) {
                     return OpStatus::Cancelled;
                   }
                   int touched = 0;
                   for (Bone &b : armature.bones) {
                     if ((all || in_collection(b.collections, id)) && bone_shown(armature, b)) {
                       bone_select(b, select);
                       touched++;
                     }
                   }
                   for (const Layer *l : document_layers_flat(doc)) {
                     const Layer *owner = layer_armature(doc, l->id);
                     if (owner && owner->id == armature.id && (all || in_collection(l->collections, id)) &&
                         layer_edited_with_bones(doc, *l))
                     {
                       for (MeshPoint &p : layer_find(doc, l->id)->drawing.points) {
                         p.selected = select;
                       }
                       touched++;
                     }
                   }
                   return touched ? OpStatus::Finished : OpStatus::Cancelled;
                 });
  }
  rig_operator("armature.collection_set", "Set Collection",
               "Change a collection's name, eye, star or active state",
               bone_layer_active, [](Context &C) {
                 Document &doc = *C.document;
                 Layer &armature = *document_active_layer(doc);
                 if (all_arg(C, armature)) {
                   /* All: its eye, its star, or made active; it keeps its name. */
                   if (const std::string v = op_arg(C, "visible"); !v.empty()) {
                     armature.all_bones_visible = v == "1";
                   }
                   if (const std::string v = op_arg(C, "solo"); !v.empty()) {
                     armature.all_bones_solo = v == "1";
                   }
                   if (op_arg(C, "active") == "1") {
                     armature.active_collection = 0;
                   }
                   family_deselect_hidden(doc, armature);
                   return OpStatus::Finished;
                 }
                 BoneCollection *c = collection_arg(C, armature);
                 if (!c) {
                   return OpStatus::Cancelled;
                 }
                 Collection *named = collection_find(doc, c->id);
                 if (const std::string name = op_arg(C, "name"); named && !name.empty() && name != named->name) {
                   named->name = collection_unique_name(doc, name);
                 }
                 if (const std::string v = op_arg(C, "visible"); !v.empty()) {
                   c->visible = v == "1";
                 }
                 if (const std::string v = op_arg(C, "solo"); !v.empty()) {
                   c->solo = v == "1";
                 }
                 if (op_arg(C, "active") == "1") {
                   armature.active_collection = c->id;
                 }
                 family_deselect_hidden(doc, armature);
                 return OpStatus::Finished;
               });
  rig_operator("armature.collection_show_all", "Show All Collections", "Turn every collection's eye on",
               bone_layer_active, [](Context &C) {
                 Layer &armature = *document_active_layer(*C.document);
                 armature.all_bones_visible = true;
                 for (BoneCollection &c : armature.bone_collections) {
                   c.visible = true;
                 }
                 return OpStatus::Finished;
               });
  rig_operator("armature.collection_unsolo_all", "Unsolo All Collections", "Turn every collection's star off",
               bone_layer_active, [](Context &C) {
                 Layer &armature = *document_active_layer(*C.document);
                 armature.all_bones_solo = false;
                 for (BoneCollection &c : armature.bone_collections) {
                   c.solo = false;
                 }
                 return OpStatus::Finished;
               });
  rig_operator("armature.collection_remove_unused", "Remove Unused Collections",
               "Take empty collections off this bone layer's panel",
               bone_layer_active, [](Context &C) {
                 Document &doc = *C.document;
                 Layer &armature = *document_active_layer(doc);
                 std::vector<uint64_t> unused;
                 for (const BoneCollection &c : armature.bone_collections) {
                   bool used = std::any_of(armature.bones.begin(), armature.bones.end(),
                                           [&](const Bone &b) { return in_collection(b.collections, c.id); });
                   for (const Layer *l : document_layers_flat(doc)) {
                     const Layer *owner = layer_armature(doc, l->id);
                     used |= owner && owner->id == armature.id && in_collection(l->collections, c.id);
                   }
                   if (!used) {
                     unused.push_back(c.id);
                   }
                 }
                 for (const uint64_t id : unused) {
                   bone_collection_remove(armature, id);
                 }
                 return unused.empty() ? OpStatus::Cancelled : OpStatus::Finished;
               });
  /* Move to Collection (leave the others, join one) and Assign to Collection (join one, keep the
   * others); `new` 1 makes a new collection for it. */
  for (const bool move : {true, false}) {
    rig_operator(move ? "armature.move_to_collection" : "armature.assign_to_collection",
                 move ? "Move to Collection" : "Assign to Collection",
                 move ? "Move the selected bones or picked drawings to one collection only"
                      : "Add the selected bones or picked drawings to a collection",
                 [](Context &C) { return C.document && collection_armature(*C.document); },
                 [move](Context &C) {
                   /* With the bone layer active: its selected bones and the picked drawings. With
                    * a drawing inside it active: that drawing and the other picked ones. */
                   Document &doc = *C.document;
                   Layer &armature = *collection_armature(doc);
                   std::vector<Bone *> bones;
                   for (Bone &b : armature.bones) {
                     if (doc.active_layer == armature.id && (b.selected || b.select_head || b.select_tail)) {
                       bones.push_back(&b);
                     }
                   }
                   const std::vector<Layer *> drawings = collection_drawings(doc, armature);
                   if (bones.empty() && drawings.empty()) {
                     const Layer *active = document_active_layer(doc);
                     report(ReportType::Warning, active && active->type == LayerType::Vector && !active->edit_with_bones
                                                     ? "Turn on Editable in Bone Group (Layer tab) to put this drawing in collections"
                                                     : "Select bones (or pick drawings in the Layers editor) first");
                     return OpStatus::Cancelled;
                   }
                   const uint64_t id = op_arg(C, "new") == "1" ? collection_new(doc, op_arg(C, "name")).id
                                                              : collection_arg_id(C, armature);
                   if (!id) {
                     return OpStatus::Cancelled;
                   }
                   const auto apply = [&](std::vector<uint64_t> &ids) {
                     if (move) {
                       ids.clear();
                     }
                     if (!in_collection(ids, id)) {
                       ids.push_back(id);
                     }
                   };
                   for (Bone *b : bones) {
                     apply(b->collections);
                   }
                   for (Layer *d : drawings) {
                     apply(d->collections);
                   }
                   /* A new one is made the active one. */
                   if (op_arg(C, "new") == "1") {
                     bone_collection_add(armature, id);
                   }
                   else {
                     bone_collection_ensure(armature, id);
                   }
                   family_deselect_hidden(doc, armature);
                   return OpStatus::Finished;
                 });
  }
  /* M (and Shift M): a menu of every collection, ticked where the selection is in it, each toggling it. */
  for (const auto &[idname, name] : {std::pair{"armature.move_to_collection_menu", "Collections"},
                                     std::pair{"armature.assign_to_collection_menu", "Collections"}})
  {
    OperatorType ot;
    ot.idname = idname;
    ot.name = name;
    ot.description = "Put the selection in collections, or take it out";
    ot.flag = OPTYPE_REGISTER;
    ot.poll = [](Context &C) {
      /* In the viewport only for bones: M there on a drawing is left to the drawing's own tools. */
      if (!C.document || !document_active_layer(*C.document)) {
        return false;
      }
      return C.area_type != "Viewport" || document_active_layer(*C.document)->is_bone_layer();
    };
    ot.exec = [](Context &C) {
      C.wm->menu_request = "collection_toggle";
      return OpStatus::Finished;
    };
    operators().add(std::move(ot));
  }
  rig_operator("armature.collection_toggle", "Toggle Collection",
               "Put the selection in a collection, or take it out if all of it is in",
               [](Context &C) { return C.document && document_active_layer(*C.document); }, [](Context &C) {
                 Document &doc = *C.document;
                 std::vector<Bone *> bones;
                 std::vector<Layer *> layers;
                 collection_targets(doc, C.area_type == "Layers" || op_arg(C, "area") == "LAYERS", bones, layers);
                 if (bones.empty() && layers.empty()) {
                   report(ReportType::Warning, "Select bones (or pick layers) first");
                   return OpStatus::Cancelled;
                 }
                 const bool fresh = op_arg(C, "new") == "1";
                 const Collection *c = fresh ? &collection_new(doc, op_arg(C, "name"))
                                             : collection_find_by_name(doc, op_arg(C, "collection"));
                 if (!c) {
                   return OpStatus::Cancelled;
                 }
                 const uint64_t id = c->id;
                 bool all_in = !fresh;
                 for (const Bone *b : bones) {
                   all_in &= in_collection(b->collections, id);
                 }
                 for (const Layer *l : layers) {
                   all_in &= in_collection(l->collections, id);
                 }
                 for (Bone *b : bones) {
                   collection_link(b->collections, id, !all_in);
                 }
                 for (Layer *l : layers) {
                   collection_link(l->collections, id, !all_in);
                 }
                 collection_panels_ensure(doc, bones.empty() ? nullptr : document_active_layer(doc), layers, id,
                                          !all_in);
                 return OpStatus::Finished;
               });
  {
    /* Selection only: no undo step. */
    OperatorType ot;
    ot.idname = "armature.bone_go";
    ot.name = "Go to Bone";
    ot.description = "Make a bone layer active with one bone selected";
    ot.flag = OPTYPE_REGISTER;
    ot.exec = [](Context &C) {
      Document &doc = *C.document;
      Layer *armature = layer_find(doc, std::strtoull(op_arg(C, "layer").c_str(), nullptr, 10));
      if (!armature || !armature->is_bone_layer()) {
        return OpStatus::Cancelled;
      }
      const std::string name = op_arg(C, "bone");
      Bone *bone = name.empty() ? nullptr : const_cast<Bone *>(bone_find_by_name(*armature, name));
      if (!name.empty() && !bone) {
        return OpStatus::Cancelled;
      }
      /* (Nothing else stays picked, a drawing or a bone of another group, for the next G or R to take along.) */
      layer_pick_apply(doc, armature->id, LayerPickMode::Set);
      if (bone) {
        for (Layer *l : armature_family(doc, armature->id)) {
          armature_deselect_all(*l);
        }
        bone_select(*bone, true);
        armature->active_bone = bone->id;
      }
      return OpStatus::Finished;
    };
    operators().add(std::move(ot));
  }

  rig_operator("armature.bone_collection_link", "Bone in Collection",
               "Put a bone in a collection, or take it out",
               bone_layer_active, [](Context &C) {
                 Document &doc = *C.document;
                 const std::string armature_id = op_arg(C, "armature");
                 Layer *found = armature_id.empty()
                                    ? armature_worked_on(doc, doc.active_layer)
                                    : layer_find(doc, std::strtoull(armature_id.c_str(), nullptr, 10));
                 if (!found || !found->is_bone_layer()) {
                   return OpStatus::Cancelled;
                 }
                 Layer &armature = *found;
                 const std::string bone_name = op_arg(C, "bone");
                 Bone *bone = bone_name.empty() ? bone_find(armature, armature.active_bone)
                                                : const_cast<Bone *>(bone_find_by_name(armature, bone_name));
                 std::vector<Bone *> bones;
                 for (Bone &b : armature.bones) {
                   if (&b == bone || (op_arg(C, "all") == "1" && (b.selected || b.select_head || b.select_tail))) {
                     bones.push_back(&b);
                   }
                 }
                 const bool on = op_arg(C, "on", "1") == "1";
                 const std::string name = op_arg(C, "collection");
                 /* (Before a new one is made for the name.) */
                 if (bones.empty()) {
                   return OpStatus::Cancelled;
                 }
                 const Collection *c = on ? collection_ensure(doc, name) : collection_find_by_name(doc, name);
                 if (!c) {
                   return OpStatus::Cancelled;
                 }
                 int changed = 0;
                 for (Bone *b : bones) {
                   changed += collection_link(b->collections, c->id, on);
                 }
                 if (!changed) {
                   return OpStatus::Cancelled;
                 }
                 collection_panels_ensure(doc, &armature, {}, c->id, on);
                 return OpStatus::Finished;
               });
  /* The layers named by `layers` (ids, comma-separated), those that are found. */
  const auto layers_named = [](Document &doc, const std::string &ids) {
    std::vector<Layer *> out;
    size_t at = 0;
    while (at < ids.size()) {
      const size_t comma = std::min(ids.find(',', at), ids.size());
      const uint64_t id = std::strtoull(ids.substr(at, comma - at).c_str(), nullptr, 10);
      if (Layer *l = id ? layer_find(doc, id) : nullptr; l && std::find(out.begin(), out.end(), l) == out.end()) {
        out.push_back(l);
      }
      at = comma + 1;
    }
    return out;
  };
  /* A drawing's colour with its bones (the Bone tab's Drawing). */
  {
    OperatorType ot;
    ot.idname = "layer.color_set";
    ot.name = "Drawing Color";
    ot.description = "Set the colour set of drawings edited with bones";
    ot.flag = OPTYPE_REGISTER | OPTYPE_UNDO;
    ot.poll = [](Context &C) { return C.document != nullptr; };
    ot.exec = [layers_named](Context &C) {
      Document &doc = *C.document;
      const int set = bone_color_set_from_identifier(op_arg(C, "color_set", "DEFAULT"));
      if (set < 0) {
        report(ReportType::Error, "Color is DEFAULT, THEME01 to THEME15 or CUSTOM");
        return OpStatus::Cancelled;
      }
      std::vector<Layer *> layers = layers_named(doc, op_arg(C, "layers"));
      if (op_arg(C, "layers").empty()) {
        layers = bone_tab_drawings(doc);
        if (layers.empty()) {
          if (Layer *active = document_active_layer(doc); active && active->type == LayerType::Vector) {
            layers.push_back(active);
          }
        }
      }
      bool changed = false;
      for (Layer *l : layers) {
        if (l->type == LayerType::Vector && l->color_set != set) {
          layer_set_color_set(*l, set);
          changed = true;
        }
      }
      return changed ? OpStatus::Finished : OpStatus::Cancelled;
    };
    operators().add(std::move(ot));
  }
  /* Editable in Bone Group (the Layer tab's Bone Group panel). */
  {
    OperatorType ot;
    ot.idname = "layer.edit_with_bones_set";
    ot.name = "Editable in Bone Group";
    ot.description = "Turn Editable in Bone Group on or off for drawings";
    ot.flag = OPTYPE_REGISTER | OPTYPE_UNDO;
    ot.poll = [](Context &C) { return C.document != nullptr; };
    ot.exec = [layers_named](Context &C) {
      Document &doc = *C.document;
      const bool on = !op_has_arg(C, "on") || op_arg_bool(C, "on");
      std::vector<Layer *> layers = op_arg(C, "layers").empty() ? layer_tab_bone_group_drawings(doc)
                                                                 : layers_named(doc, op_arg(C, "layers"));
      bool changed = false;
      for (Layer *l : layers) {
        if (l->type == LayerType::Vector && layer_armature(doc, l->id) && l->edit_with_bones != on) {
          l->edit_with_bones = on;
          changed = true;
        }
      }
      return changed ? OpStatus::Finished : OpStatus::Cancelled;
    };
    operators().add(std::move(ot));
  }
  /* A collection renamed from any panel (the Layer and Bone tabs' rows; the Armature tab's panel uses
   * armature.collection_set name=). */
  rig_operator("layer.collection_rename", "Rename Collection",
               "Rename a collection everywhere it is used", [](Context &C) { return C.document != nullptr; },
               [](Context &C) {
                 Document &doc = *C.document;
                 Collection *c = collection_find_by_name(doc, op_arg(C, "collection"));
                 const std::string name = op_arg(C, "name");
                 if (!c || name.find_first_not_of(" \t") == std::string::npos || name == c->name) {
                   return OpStatus::Cancelled;
                 }
                 const std::string was = c->name;
                 c->name = "";
                 c->name = collection_unique_name(doc, name);
                 C.undo_name = "Rename Collection " + was;
                 return OpStatus::Finished;
               });
  {
    /* Select Its Members: the collection's layers picked in the Layers editor (the first active) and its bones
     * selected in every bone layer, in place of what was. A selection, so no undo step, as clicks aren't. */
    OperatorType ot;
    ot.idname = "layer.collection_select";
    ot.name = "Select Collection Members";
    ot.description = "Pick the collection's layers and select its bones";
    ot.flag = OPTYPE_REGISTER;
    ot.poll = [](Context &C) { return C.document != nullptr; };
    ot.exec = [](Context &C) {
      Document &doc = *C.document;
      const Collection *c = collection_find_by_name(doc, op_arg(C, "collection"));
      if (!c) {
        return OpStatus::Cancelled;
      }
      const uint64_t id = c->id;
      const auto has = [id](const std::vector<uint64_t> &ids) {
        return std::find(ids.begin(), ids.end(), id) != ids.end();
      };
      uint64_t first = 0;
      int bones = 0;
      for (const Layer *flat : document_layers_flat(doc)) {
        Layer &l = *layer_find(doc, flat->id);
        l.selected = has(l.collections);
        if (l.selected && !first) {
          first = l.id;
        }
        for (Bone &b : l.bones) {
          const bool in = has(b.collections);
          bone_select(b, in);
          bones += in ? 1 : 0;
        }
      }
      if (!first && !bones) {
        return OpStatus::Cancelled;
      }
      if (first) {
        doc.active_layer = first;
        layer_find(doc, first)->selected = false;
      }
      return OpStatus::Finished;
    };
    operators().add(std::move(ot));
  }
  /* A layer joins or leaves a collection (its Layer tab's Collections panel). */

  for (const char *idname : {"layer.collection_link", "layer.bone_collection_toggle"}) {
    OperatorType ot;
    ot.idname = idname;
    ot.name = "Layer in Collection";
    ot.description = "Put a layer in a collection, or take it out";
    ot.flag = OPTYPE_REGISTER | OPTYPE_UNDO;
    ot.poll = [](Context &C) { return C.document != nullptr; };
    ot.exec = [layers_named](Context &C) {
      Document &doc = *C.document;
      const std::string id = op_arg(C, "layer");
      Layer *layer = id.empty() ? document_active_layer(doc) : layer_find(doc, std::strtoull(id.c_str(), nullptr, 10));
      std::vector<Layer *> layers;
      if (layer) {
        layers.push_back(layer);
      }
      for (Layer *l : layers_named(doc, op_arg(C, "layers"))) {
        if (l != layer) {
          layers.push_back(l);
        }
      }
      if (op_arg(C, "all") == "1") {
        for (const Layer *l : document_layers_flat(doc)) {
          if (l->selected && l != layer) {
            layers.push_back(layer_find(doc, l->id));
          }
        }
      }
      /* No layer to put in it: nothing made (a CANCELLED step changes nothing). */
      if (layers.empty()) {
        return OpStatus::Cancelled;
      }
      const bool on = op_arg(C, "on", "1") == "1";
      const std::string name = op_arg(C, "collection");
      const Collection *c = on ? collection_ensure(doc, name) : collection_find_by_name(doc, name);
      if (!c) {
        return OpStatus::Cancelled;
      }
      int changed = 0;
      for (Layer *l : layers) {
        changed += collection_link(l->collections, c->id, on);
      }
      if (!changed) {
        return OpStatus::Cancelled;
      }
      collection_panels_ensure(doc, nullptr, layers, c->id, on);
      return OpStatus::Finished;
    };
    operators().add(std::move(ot));
  }

  /* Alt G / Alt R / Alt S on bones (armature.clear_location, ...) are with the bone moves in the
   * viewport, sharing their options. */

  rig_operator("armature.symmetrize", "Symmetrize",
               "Make the mirrored other side of the selected bones by _L and _R names",
               armature_poll, [](Context &C) {
                 if (!on_setup_frame(C)) {
                   return OpStatus::Cancelled;
                 }
                 Layer &armature = *active_armature(C);
                 const bool any_selected = std::any_of(armature.bones.begin(), armature.bones.end(),
                                                       [](const Bone &b) { return b.selected; });
                 std::vector<uint64_t> sources;
                 for (const Bone &b : armature.bones) {
                   if ((b.selected || !any_selected) && bone_mirror_name(b.name) != b.name) {
                     sources.push_back(b.id);
                   }
                 }
                 if (sources.empty()) {
                   report(ReportType::Warning, "Name bones with _L or _R (or .L, .R, Left, Right) to symmetrize them");
                   return OpStatus::Cancelled;
                 }
                 const std::vector<uint64_t> picked = sources;
                 /* With both of a pair picked one of them is copied: the one on the active bone's side (or the side
                  * told), else the left. */
                 const auto is_source = [&](uint64_t id) {
                   return std::find(picked.begin(), picked.end(), id) != picked.end();
                 };
                 const auto both_picked = [&](uint64_t id) {
                   const Bone *other = bone_find_by_name(armature, bone_mirror_name(bone_find(armature, id)->name));
                   return other && is_source(other->id);
                 };
                 const std::string direction = op_arg(C, "direction", "SIDE");
                 const bool from_active = any_selected && is_source(armature.active_bone);
                 bool left_to_right = direction != "R_TO_L";
                 if (direction != "L_TO_R" && direction != "R_TO_L" && from_active) {
                   left_to_right = bone_name_side(bone_find(armature, armature.active_bone)->name) > 0;
                 }
                 op_arg_used(C, "direction",
                             from_active || std::none_of(picked.begin(), picked.end(), both_picked) ? "SIDE" : "L_TO_R");
                 sources.erase(std::remove_if(sources.begin(), sources.end(),
                                              [&](uint64_t id) {
                                                return both_picked(id) &&
                                                       (bone_name_side(bone_find(armature, id)->name) > 0) != left_to_right;
                                              }),
                               sources.end());
                 const auto reflect = [](float2 p) { return float2(-p.x, p.y); };
                 /* Both on unless turned off: Mirror Bones off leaves the other side's bones as they are (to
                  * mirror only actions); a bone not there yet is still made, mirrored, its actions needing it. */
                 const auto on = [&](const char *name) {
                   const std::string v = op_arg(C, name, "1");
                   return v == "1" || v == "True" || v == "true";
                 };
                 const bool positions = on("positions");
                 const bool mirror_all = on("action_bone_actions");
                 int made = 0;
                 bool changed = false;
                 /* Controller sides whose other side's action Mirror Action Bone Actions makes (or makes anew, which
                  * takes it off the side): set once it is there. */
                 std::vector<std::tuple<std::string, int, std::string>> sides_later;
                 /* And its rows' (Slide X, Slide Y, Size): the bone, the row, the side and the action. */
                 std::vector<std::tuple<std::string, size_t, size_t, std::string>> rows_later;
                 /* Each bone and the other side it makes (or moves): their settings are mirrored once every bone is
                  * there, so a setting naming a bone made later in this run (an IK target) finds it. */
                 std::vector<std::pair<uint64_t, uint64_t>> settings;
                 /* Parents before children, so a mirrored child finds its mirrored parent. */
                 for (size_t pass = 0; pass < armature.bones.size() && !sources.empty(); pass++) {
                   for (auto it = sources.begin(); it != sources.end();) {
                     const Bone *src = bone_find(armature, *it);
                     const bool parent_pending =
                         src->parent != 0 && std::find(sources.begin(), sources.end(), src->parent) != sources.end();
                     if (parent_pending) {
                       ++it;
                       continue;
                     }
                     const std::vector<BonePose> poses = armature_pose(armature);
                     const BonePose *sp = bone_pose_find(poses, src->id);
                     const std::string other = bone_mirror_name(src->name);
                     const uint64_t parent = src->parent ? bone_mirror_id(armature, src->parent) : 0;
                     const BonePose *pp = bone_pose_find(poses, parent);
                     Bone copy = *src;
                     copy.name = other;
                     copy.parent = parent;
                     bone_outer_mirror(*C.document, armature, copy);
                     const Transform2D parent_setup = pp ? pp->setup : bone_outer_frame(copy, true);
                     bone_select(copy, false);
                     copy.connected = src->connected && parent != 0;
                     copy.position_keys = Channel<float2>::traced_place();
                     copy.angle_keys = {};
                     copy.scale_keys = {};
                     copy.depth_keys = {};
                     bone_curve_channels(copy, [](std::string_view, float &, Channel<float> &keys) { keys = {}; });
                     /* Left and Right swap, reading the other side's actions where they're there. */
                     for (int side = 0; side < CONTROLLER_SIDES; side++) {
                       const std::string from = src->controller_actions[side < 2 ? side ^ 1 : side];
                       std::string name = from.empty() ? from : action_mirror_name(from, src->name);
                       /* Never one of its own sides: an action has one controller. */
                       const bool own = std::find(src->controller_actions.begin(), src->controller_actions.end(), name) !=
                                        src->controller_actions.end();
                       /* Nor what a side can't hold (a bone's own action, a fix, another knob's side): a new action
                        * named after the side instead, which Mirror Action Bone Actions mirrors into. */
                       if (name != from && !own && !controller_side_refusal(armature, other, side, name).empty()) {
                         name = controller_action_name_free(armature, other + " " + controller_side_name(side));
                       }
                       const bool there = std::find(armature.actions.begin(), armature.actions.end(), name) != armature.actions.end();
                       copy.controller_actions[side] = name != from && there && !own ? name : "";
                       if (name != from && !own) {
                         sides_later.emplace_back(other, side, name);
                       }
                     }
                     /* Its rows' actions: the other side's, where they're there (Slide Y's Left and Right swapped, as
                      * the mirror flips across the bone). */
                     copy.drive_actions = {};
                     const Bone *held = bone_find_by_name(armature, other);
                     for (size_t row = 0; row < src->drive_actions.size(); row++) {
                       for (size_t side = 0; side < 2; side++) {
                         const std::string &from = src->drive_actions[row][side];
                         const std::string name = from.empty() ? from : action_mirror_name(from, src->name);
                         const bool there = std::find(armature.actions.begin(), armature.actions.end(), name) !=
                                            armature.actions.end();
                         if (name == from) {
                           continue;
                         }
                         const size_t to = BoneDrive(row + 1) == BoneDrive::SlideY ? 1 - side : side;
                         const Bone *holder = bone_drive_of_action(armature, name);
                         if (there && (!holder || holder == held)) {
                           copy.drive_actions[row][to] = name;
                         }
                         else if (held && !bone_is_controller(*held)) {
                           copy.drive_actions[row][to] = held->drive_actions[row][to];
                         }
                         /* Taken (again) once Mirror Action Bone Actions has made it. */
                         rows_later.emplace_back(other, row, to, name);
                       }
                     }
                     /* Its spots too, Left and Right swapped. */
                     for (ControllerSpot &spot : copy.controller_spots) {
                       spot.name = bone_mirror_name(spot.name);
                       spot.at.x = -spot.at.x;
                     }
                     const float length = src->length;
                     bone_place(copy, parent_setup, reflect(sp->setup_head), reflect(sp->setup_tail));
                     bone_placed_flip(copy, src->scale);
                     copy.length = length;
                     copy.scale = src->scale;
                     if (Bone *existing = const_cast<Bone *>(bone_find_by_name(armature, other)); existing && !positions) {
                       /* Left where it is: only its empty sides take the mirrored ones. */
                       for (int side = 0; bone_is_controller(*existing) && side < CONTROLLER_SIDES; side++) {
                         if (existing->controller_actions[side].empty() && !copy.controller_actions[side].empty()) {
                           existing->controller_actions[side] = copy.controller_actions[side];
                           changed = true;
                         }
                       }
                       for (size_t row = 0; !bone_is_controller(*existing) && row < copy.drive_actions.size(); row++) {
                         for (size_t side = 0; side < 2; side++) {
                           if (existing->drive_actions[row][side].empty() && !copy.drive_actions[row][side].empty() &&
                               !bone_drive_of_action(armature, copy.drive_actions[row][side]))
                           {
                             existing->drive_actions[row][side] = copy.drive_actions[row][side];
                             changed = true;
                           }
                         }
                       }
                     }
                     else if (existing) {
                       /* The other side exists: move it to match, keeping its id and bindings. */
                       changed = true;
                       existing->parent = copy.parent;
                       bone_outer_copy(*existing, copy);
                       existing->position = copy.position;
                       existing->angle = copy.angle;
                       existing->length = copy.length;
                       existing->scale = copy.scale;
                       existing->strength = copy.strength;
                       const bool was_knob = bone_is_controller(*existing);
                       existing->type = copy.type;
                       existing->controller_actions = copy.controller_actions;
                       existing->drive_actions = copy.drive_actions;
                       if (was_knob && bone_is_controller(*existing)) {
                         /* Its keys play the same frames of the box at its new size (its place as set). */
                         const float2 position = existing->position, transform = existing->transform;
                         controller_frame_size_set(*existing, copy.controller_frame_size);
                         existing->position = position;
                         existing->transform = transform;
                       }
                       else {
                         existing->controller_frame_size = copy.controller_frame_size;
                       }
                       existing->controller_size_auto = copy.controller_size_auto;
                       existing->controller_spots = copy.controller_spots;
                       existing->controller_box_show = copy.controller_box_show;
                       settings.emplace_back(src->id, existing->id);
                     }
                     else {
                       changed = true;
                       copy.id = armature.next_bone_id++;
                       /* Its constraints come with its settings, with no keys of its own to keep. */
                       copy.constraints.clear();
                       settings.emplace_back(src->id, copy.id);
                       armature.bones.push_back(copy);
                     }
                     made++;
                     it = sources.erase(it);
                   }
                 }
                 for (const auto &[from, to] : settings) {
                   const Bone source = *bone_find(armature, from);
                   bone_symmetrize_settings(*C.document, armature, source, *bone_find(armature, to));
                 }
                 if (made > 0 && (mirror_all || !sides_later.empty())) {
                   changed = true;
                   const uint64_t armature_id = armature.id;
                   mirror_action_bone_actions(C, armature_id, picked, left_to_right, sides_later, !mirror_all);
                   /* Its rows take the actions just made. */
                   Layer &rig = *layer_find(*C.document, armature_id);
                   for (const auto &[bone_name, row, side, action] : rows_later) {
                     Bone *b = const_cast<Bone *>(bone_find_by_name(rig, bone_name));
                     const bool there = std::find(rig.actions.begin(), rig.actions.end(), action) != rig.actions.end();
                     if (b && !bone_is_controller(*b) && there && b->drive_actions[row][side].empty() &&
                         !bone_fix_find(rig, action) && !action_bone_of(rig, action))
                     {
                       b->drive_actions[row][side] = action;
                     }
                   }
                 }
                 return made > 0 && changed ? OpStatus::Finished : OpStatus::Cancelled;
               },
               [] {
                 OpProperty positions = op_bool_property(
                     "positions", "Mirror Bones",
                     "Make the other side's bones mirror these in every setting",
                     "1");
                 OpProperty action_bone_actions = op_bool_property(
                     "action_bone_actions", "Mirror Action Bone Actions",
                     "Mirror these bones' action bone actions onto the other side",
                     "1");
                 OpProperty direction;
                 direction.name = "direction";
                 direction.label = "Direction";
                 direction.description = "Which side is copied where both are selected";
                 direction.items = {{"L_TO_R", "_L to _R"}, {"R_TO_L", "_R to _L"}};
                 direction.fallback = "L_TO_R";
                 /* One side selected, or the active bone on one, says it. */
                 direction.visible = [](const OpArgs &args) {
                   const auto it = args.find("direction");
                   return it == args.end() || it->second != "SIDE";
                 };
                 return std::vector<OpProperty>{positions, action_bone_actions, direction};
               }());

  /* --- Modifiers ----------------------------------------------------------------------- */
  const auto modifier_layer = [](Context &C) -> Layer * {
    return C.document ? document_active_layer(*C.document) : nullptr;
  };
  rig_operator("object.modifier_add", "Add Modifier",
               "Add a modifier to the active layer",
               [modifier_layer](Context &C) { return modifier_layer(C) != nullptr; },
               [modifier_layer](Context &C) {
                 const std::string type = op_arg(C, "type");
                 const bool deform = type == "CURVE_DEFORM" || type == "CAGE_DEFORM" || type == "MESH_DEFORM" ||
                                     type == "ENVELOPE_DEFORM" || type == "FOLLOW_DEFORM";
                 if (type == "ARMATURE") {
                   Layer &layer = *modifier_layer(C);
                   const char *why = layer_armature_add_refused(*C.document, layer);
                   if (why) {
                     report(ReportType::Warning, std::string("Armature: ") + why);
                     return OpStatus::Cancelled;
                   }
                   layer_armature_add(layer);
                   layer_armature_start(*C.document, layer);
                   return OpStatus::Finished;
                 }
                 if (modifier_layer(C)->is_group() && !deform) {
                   report(ReportType::Warning, "A group takes Curve, Cage and Mesh Deform: pick a drawing layer for the others");
                   return OpStatus::Cancelled;
                 }
                 if (type == "BOOLEAN") {
                   Layer &layer = *modifier_layer(C);
                   if (layer.type != LayerType::Vector) {
                     report(ReportType::Warning, "Boolean joins a drawing's shapes: pick a drawing layer");
                     return OpStatus::Cancelled;
                   }
                   Modifier m;
                   m.type = ModifierType::Boolean;
                   m.name = "Boolean";
                   /* At the bottom, as every new modifier: the stack runs top to bottom. */
                   layer.modifiers.push_back(m);
                   if (!merge_settings(C, layer, layer.modifiers.back())) {
                     layer.modifiers.pop_back();
                     return OpStatus::Cancelled;
                   }
                   return OpStatus::Finished;
                 }
                 /* Resample was called Subdivide: scripts saying SUBDIVIDE still add it. */
                 if (type == "RESAMPLE" || type == "SUBDIVIDE") {
                   Layer &layer = *modifier_layer(C);
                   if (layer.type != LayerType::Vector) {
                     report(ReportType::Warning, "Resample adds points to a drawing's segments: pick a drawing layer");
                     return OpStatus::Cancelled;
                   }
                   Modifier m;
                   m.type = ModifierType::Resample;
                   m.name = "Resample";
                   /* Points per segment to start with: it always adds some, and how many is easy to tell. By Length
                    * when asked (split=LENGTH, spacing=), as the Armature modifier's Add Resample does for a curve bend:
                    * points close enough along a long straight line for it to follow the bone's bend. */
                   m.subdiv_by_length = op_arg(C, "split", "SEGMENT") == "LENGTH";
                   if (op_has_arg(C, "spacing")) {
                     m.subdiv_spacing = std::max(op_arg_float(C, "spacing", m.subdiv_spacing), 0.001f);
                   }
                   /* Above the Armature modifier: the bones then bend the split curve (below it, it would
                    * only split the bent one). */
                   const int armature = layer_armature_index(layer);
                   const int at = armature >= 0                             ? armature
                                  : layer_bones_bend(*C.document, layer) ? layer_armature_new_place(layer)
                                                                          : int(layer.modifiers.size());
                   layer.modifiers.insert(layer.modifiers.begin() + at, m);
                   return OpStatus::Finished;
                 }
                 if (deform) {
                   Layer &layer = *modifier_layer(C);
                   Modifier m;
                   /* Envelope Deform was a modifier of its own: now Curve Deform's and Cage Deform's Envelope
                    * method, the one that takes the shape it is given. */
                   m.type = type == "CURVE_DEFORM" || type == "ENVELOPE_DEFORM" ? ModifierType::CurveDeform
                            : type == "CAGE_DEFORM"                             ? ModifierType::CageDeform
                            : type == "FOLLOW_DEFORM"                           ? ModifierType::FollowDeform
                                                                                : ModifierType::MeshDeform;
                   if (m.type == ModifierType::FollowDeform) {
                     if (layer.type != LayerType::Vector) {
                       report(ReportType::Warning, "Follow Deform moves a drawing: pick a drawing layer");
                       return OpStatus::Cancelled;
                     }
                     /* Its point starts at the middle of the drawing. */
                     m.deform_point = vector_deform_follow_middle(*C.document, layer, m);
                   }
                   if (layer.type != LayerType::Vector && !layer.is_group()) {
                     report(ReportType::Warning, std::string(deform_type_name(m.type)) +
                                                     " bends drawings: pick a drawing layer or a group");
                     return OpStatus::Cancelled;
                   }
                   m.name = deform_type_name(m.type);
                   /* A free name: its Custom point group is named after it. */
                   for (int k = 1; std::any_of(layer.modifiers.begin(), layer.modifiers.end(),
                                               [&](const Modifier &x) { return x.name == m.name; });
                        k++)
                   {
                     char name[48];
                     std::snprintf(name, sizeof(name), "%s.%03d", deform_type_name(m.type), k);
                     m.name = name;
                   }
                   /* Resample Self's pieces: fine enough for a line to follow a bend, however long it is. */
                   m.subdiv_by_length = true;
                   m.subdiv_spacing = 0.009f;
                   /* New Curve and Cage Deforms bend by Envelope; files and Python
                    * that say no method keep Smooth and Mean Value, as they were made with. A Follow Deform goes
                    * where an Outline cage it rides on puts things. */
                   m.deform_curve_method = m.type == ModifierType::FollowDeform ? CurveMethod::Smooth : CurveMethod::Envelope;
                   m.deform_cage_method = m.type == ModifierType::FollowDeform ? CageMethod::Outline : CageMethod::Envelope;
                   m.deform_even_spacing = m.type != ModifierType::FollowDeform;
                   /* At the bottom, below Armature: it measures from the drawing before the bones and shares
                    * each point between them by its weight. */
                   layer.modifiers.push_back(m);
                   return OpStatus::Finished;
                 }
                 if (type == "BEVEL") {
                   Layer &layer = *modifier_layer(C);
                   if (layer.type != LayerType::Vector) {
                     report(ReportType::Warning, "Bevel cuts a drawing's corners: pick a drawing layer");
                     return OpStatus::Cancelled;
                   }
                   Modifier m;
                   m.type = ModifierType::Bevel;
                   m.name = "Bevel";
                   /* At the bottom: drag it above the Armature modifier to bevel the
                    * drawing before the bones bend it. */
                   layer.modifiers.push_back(m);
                   return OpStatus::Finished;
                 }
                 /* (MIRROR was one, taken out 2026-12-07.) */
                 report(ReportType::Error, type.empty() ? "Say which modifier: type=ARMATURE, BEVEL, RESAMPLE, BOOLEAN or a deform"
                                                        : "Unknown modifier type " + type);
                 return OpStatus::Cancelled;
               });
  rig_operator("object.modifier_remove", "Remove Modifier", "Remove a modifier from the active layer",
               [modifier_layer](Context &C) { return modifier_layer(C) != nullptr; },
               [modifier_layer](Context &C) {
                 Layer &layer = *modifier_layer(C);
                 const int index = op_arg_int(C, "index", -1);
                 if (index < 0 || index >= int(layer.modifiers.size())) {
                   return OpStatus::Cancelled;
                 }
                 if (layer.modifiers[index].type == ModifierType::Armature) {
                   /* Bones let go of it: its Parent Bone too, its weights kept for when it is given one again. */
                   layer.modifiers.erase(layer.modifiers.begin() + index);
                   layer.parent_bone = layer.parent_bone_chain_end = 0;
                   layer.armature_removed = layer_weighted(layer);
                   report(ReportType::Info, layer.armature_removed ? "Armature removed. The weights are kept" : "Armature removed");
                   return OpStatus::Finished;
                 }
                 layer.modifiers.erase(layer.modifiers.begin() + index);
                 return OpStatus::Finished;
               });
  rig_operator("object.modifier_move_to", "Move Modifier to Index",
               "Move a modifier in the active layer's stack",
               [modifier_layer](Context &C) { return modifier_layer(C) != nullptr; },
               [modifier_layer](Context &C) {
                 Layer &layer = *modifier_layer(C);
                 const int index = op_arg_int(C, "index", -1);
                 const int to = op_arg_int(C, "to", -1);
                 const int n = int(layer.modifiers.size());
                 if (index < 0 || index >= n || to < 0 || to >= n || to == index) {
                   return OpStatus::Cancelled;
                 }
                 Modifier moving = std::move(layer.modifiers[index]);
                 layer.modifiers.erase(layer.modifiers.begin() + index);
                 layer.modifiers.insert(layer.modifiers.begin() + to, std::move(moving));
                 return OpStatus::Finished;
               });
  rig_operator("object.modifier_boolean_set", "Boolean Settings",
               "Change a Boolean modifier's targets and shapes",
               [modifier_layer](Context &C) { return modifier_layer(C) != nullptr; },
               [modifier_layer](Context &C) {
                 Layer &layer = *modifier_layer(C);
                 const int index = op_arg_int(C, "index", -1);
                 if (index < 0 || index >= int(layer.modifiers.size()) ||
                     layer.modifiers[index].type != ModifierType::Boolean)
                 {
                   report(ReportType::Warning, "No Boolean modifier there");
                   return OpStatus::Cancelled;
                 }
                 Modifier m = layer.modifiers[index];
                 if (!merge_settings(C, layer, m)) {
                   return OpStatus::Cancelled;
                 }
                 layer.modifiers[index] = std::move(m);
                 return OpStatus::Finished;
               });
  rig_operator("object.modifier_apply", "Apply Modifier",
               "Apply the modifier to the drawing (Ctrl A, on frame 0)",
               [modifier_layer](Context &C) { return modifier_layer(C) != nullptr; },
               [modifier_layer](Context &C) {
                 Layer &layer = *modifier_layer(C);
                 const int index = op_arg_int(C, "index", -1);
                 if (index < 0 || index >= int(layer.modifiers.size()) || layer_locked_refused(layer)) {
                   return OpStatus::Cancelled;
                 }
                 if (!modifier_can_apply(layer.modifiers[index])) {
                   report(ReportType::Warning, modifier_is_deform(layer.modifiers[index].type)
                                                   ? "A deform modifier can't be applied: on the setup frame it changes nothing"
                                                   : "The Armature modifier can't be applied: on the setup frame it changes nothing");
                   return OpStatus::Cancelled;
                 }
                 if (!on_setup_frame(C)) {
                   return OpStatus::Cancelled;
                 }
                 Document &doc = *C.document;
                 const Modifier m = layer.modifiers[index];
                 if (m.type == ModifierType::Resample) {
                   /* The new points would have no keys: on an animated drawing they'd stay put while
                    * their neighbours move. */
                   if (layer_points_keyed(layer)) {
                     report(ReportType::Warning, "Resample can't be applied to a drawing whose points are animated");
                     return OpStatus::Cancelled;
                   }
                   frame_drawings_each_shown(layer, [&] {
                     std::vector<int> fresh;
                     layer.drawing = drawing_subdivide(layer.drawing, m, false, &fresh);
                     drawing_ensure_ids(layer.drawing);
                     if (m.subdiv_from_bones && !fresh.empty()) {
                       for (MeshPoint &p : layer.drawing.points) {
                         p.selected = false;
                       }
                       for (const int i : fresh) {
                         layer.drawing.points[size_t(i)].selected = true;
                       }
                       layer_automatic_weights(doc, layer, {}, true);
                       for (const int i : fresh) {
                         layer.drawing.points[size_t(i)].selected = false;
                       }
                     }
                   });
                   layer.modifiers.erase(layer.modifiers.begin() + index);
                   C.undo_name = "Apply Resample";
                   return OpStatus::Finished;
                 }
                 if (m.type == ModifierType::Bevel) {
                   if (layer_points_keyed(layer)) {
                     report(ReportType::Warning, "Applied as on frame 0: the frames where the points move may look different now");
                   }
                   frame_drawings_each_shown(layer, [&] {
                     layer.drawing = drawing_bevel(layer.drawing, m);
                     drawing_ensure_ids(layer.drawing);
                   });
                   layer.modifiers.erase(layer.modifiers.begin() + index);
                   C.undo_name = "Apply Bevel";
                   return OpStatus::Finished;
                 }
                 return boolean_apply(C, layer.id, index);
               });
  rig_operator("object.modifier_duplicate", "Duplicate Modifier",
               "Duplicate a modifier (Shift D)",
               [modifier_layer](Context &C) { return modifier_layer(C) != nullptr; },
               [modifier_layer](Context &C) {
                 Layer &layer = *modifier_layer(C);
                 const int index = op_arg_int(C, "index", -1);
                 if (index < 0 || index >= int(layer.modifiers.size())) {
                   return OpStatus::Cancelled;
                 }
                 if (layer.modifiers[index].type == ModifierType::Armature) {
                   report(ReportType::Warning, "A layer has one Armature modifier");
                   return OpStatus::Cancelled;
                 }
                 Modifier copy = layer.modifiers[index];
                 copy.uid = 0;
                 copy.id = 0;
                 /* Numbered names: "Boolean.001", the next number free. */
                 std::string base = copy.name;
                 if (const size_t dot = base.rfind('.');
                     dot != std::string::npos && dot + 4 == base.size() &&
                     std::all_of(base.begin() + long(dot) + 1, base.end(), [](char ch) { return ch >= '0' && ch <= '9'; }))
                 {
                   base = base.substr(0, dot);
                 }
                 for (int n = 1;; n++) {
                   char name[16];
                   std::snprintf(name, sizeof(name), ".%03d", n);
                   if (std::none_of(layer.modifiers.begin(), layer.modifiers.end(),
                                    [&](const Modifier &x) { return x.name == base + name; }))
                   {
                     copy.name = base + name;
                     break;
                   }
                 }
                 layer.modifiers.insert(layer.modifiers.begin() + index + 1, std::move(copy));
                 return OpStatus::Finished;
               });
  rig_operator("object.modifier_move", "Move Modifier",
               "Move a modifier up or down the stack",
               [modifier_layer](Context &C) { return modifier_layer(C) != nullptr; },
               [modifier_layer](Context &C) {
                 Layer &layer = *modifier_layer(C);
                 const int index = op_arg_int(C, "index", -1);
                 const int to = index + (op_arg_int(C, "direction", 1) < 0 ? -1 : 1);
                 if (index < 0 || index >= int(layer.modifiers.size()) || to < 0 || to >= int(layer.modifiers.size())) {
                   return OpStatus::Cancelled;
                 }
                 std::swap(layer.modifiers[index], layer.modifiers[to]);
                 return OpStatus::Finished;
               });
  bone_clipboard_register();
}

}  // namespace oanim
