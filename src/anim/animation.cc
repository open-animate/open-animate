#include "anim/animation.hh"
#include "anim/joint_patch.hh"
#include "anim/edit_pose.hh"
#include "anim/fix_between.hh"
#include "anim/frame_by_frame.hh"

#include "anim/draw_order.hh"
#include "anim/drivers.hh"

#include <algorithm>
#include <atomic>
#include <array>
#include <bit>
#include <chrono>
#include <functional>
#include <list>
#include <string_view>
#include <cstdlib>
#include <cmath>
#include <climits>
#include <memory>
#include <optional>
#include <charconv>
#include <set>
#include <tuple>
#include <type_traits>
#include <typeinfo>
#include <unordered_set>
#include <variant>

#include <nlohmann/json.hpp>

#include "anim/action_mirror.hh"
#include "anim/bone_curve.hh"
#include "anim/controller.hh"
#include "anim/deform.hh"
#include "core/log.hh"
#include "core/parallel.hh"
#include "anim/dynamics.hh"
#include "anim/follow_point.hh"
#include "anim/motion_path.hh"
#include "anim/shape_limit.hh"
#include "anim/reference.hh"
#include "anim/switch.hh"
#include "anim/vector_deform.hh"
#include "data/bones.hh"
#include "data/camera.hh"
#include "data/document.hh"
#include "core/profile.hh"

namespace oanim {

/* Whether a bone's curve channels are among its channels: Bendy Bones on, or keys on them (from when it was on), which
 * go on moving with the rest. A straight bone keys no curve. */
static bool bone_curve_listed(const Bone &bone)
{
  bool listed = bone_curve_has(bone);
  bone_curve_channels(bone, [&](std::string_view, const float &, const Channel<float> &keys) {
    listed = listed || !keys.keys.empty();
  });
  return listed;
}

/* The bone whose size bone_other_channels is at: that is its size, not a change from its setup's, which is beside it. */
static thread_local const Bone *g_size_of = nullptr;

struct ChannelIsSizeOf {
  const Bone *was;
  explicit ChannelIsSizeOf(const Bone &bone) : was(std::exchange(g_size_of, &bone)) {}
  ~ChannelIsSizeOf() { g_size_of = was; }
};

/* A bone's channels besides its Transform and Angle (which are changes from its setup pose, worked out around them). */
template<typename F> static void bone_other_channels(Bone &bone, F &&f)
{
  {
    const ChannelIsSizeOf size(bone);
    f(bone.scale_keys, bone.scale);
  }
  f(bone.depth_keys, bone.depth);
  if (bone_curve_listed(bone)) {
    bone_curve_channels(bone, [&](std::string_view, float &value, Channel<float> &keys) { f(keys, value); });
  }
  for (BoneConstraint &c : bone.constraints) {
    f(c.influence_keys, c.influence);
    f(c.pin_keys, c.pin);
    f(c.follow_shift_keys, c.follow_shift);
    f(c.follow_shift2_keys, c.follow_shift2);
    f(c.follow_shift3_keys, c.follow_shift3);
    f(c.weight_keys, c.weight);
    f(c.wind_catch_keys, c.wind_catch);
    f(c.push_position_keys, c.push_position);
    f(c.push_rotation_keys, c.push_rotation);
    f(c.gravity_keys, c.gravity);
    f(c.wind_keys, c.wind);
    f(c.wind_direction_keys, c.wind_direction);
    f(c.wind_gusts_keys, c.wind_gusts);
    f(c.wind_gust_speed_keys, c.wind_gust_speed);
    f(c.wind_turbulence_keys, c.wind_turbulence);
    for (BoneSpring *s : {&c.angle_spring, &c.position_spring, &c.scale_spring}) {
      f(s->settle_speed_keys, s->settle_speed);
      f(s->bounce_keys, s->bounce);
      f(s->inertia_keys, s->inertia);
      f(s->stretch_keys, s->stretch);
      f(s->limit_keys, s->limit);
      f(s->squash_limit_keys, s->squash_limit);
    }
  }
}

/* Calls f(channel, value) for every channel of a layer (not its children). Without `sync` the
 * values aren't worked out (the points' and bones' changes from their setup): for reading keys only,
 * which the timeline does every frame. */
/* Whether the channel layer_for_each_channel is at holds a change from a setup kept beside it (a bone's place and turn, a
 * point's place, a handle), not the value itself. */
static thread_local bool g_channel_is_change = false;

struct ChannelsAreChanges {
  /* (As it was after: one walk over the channels can run inside another's.) */
  const bool was = std::exchange(g_channel_is_change, true);
  ~ChannelsAreChanges() { g_channel_is_change = was; }
};

/* The same, by the channel's path (layer_channels). */
static bool channel_path_is_change(const std::string &path)
{
  const auto ends = [&](std::string_view tail) {
    return path.size() > tail.size() && path.compare(path.size() - tail.size(), tail.size(), tail) == 0;
  };
  if (path.rfind("bones[", 0) == 0) {
    return ends("].position") || ends("].angle");
  }
  return path.rfind("points[", 0) == 0 ? ends("].pos") :
                                         path.rfind("curves[", 0) == 0 && (ends("].handle_in") || ends("].handle_out"));
}

/* The setup's size where `ch` is the size of the bone bone_other_channels is at, else null. */
template<typename T> static const float2 *size_rest(const Channel<T> &ch)
{
  return g_size_of && static_cast<const void *>(&ch) == &g_size_of->scale_keys ? &g_size_of->setup_scale : nullptr;
}

/* What frame 0's key holds as `ch` is keyed for the first time, on another frame. A change from the setup rests at none, so
 * frame 0 stays as it is, whatever was put there with no key before (Auto Keying off): held there, it would go into the
 * setup once frame 0 is gone to, and be there twice on the frame keyed. A bone's size: its setup's, likewise. Any other
 * value: the one from before an edit not yet keyed, or `base`. */
template<typename T> static T first_setup_key(const Channel<T> &ch, const T &base, bool change)
{
  if (const float2 *rest = size_rest(ch)) {
    if constexpr (std::is_same_v<T, float2>) {
      return *rest;
    }
  }
  return change ? T{} : ch.has_last ? ch.last - ch.from_action_bones : base;
}

/* Calls f(keys, colour) for each colour of the layer's shapes that has keys (ColorKeys). */
template<typename F> static void layer_each_keyed_color(Layer &layer, F &&f)
{
  if (layer.is_reference() || layer.frame_by_frame) {
    return;
  }
  for (Shape &shape : layer.drawing.shapes) {
    shape_each_color(shape, [&](ColorKeys &keys, Color &color, bool /*fill*/) {
      if (!keys.blank()) {
        f(keys, color);
      }
    });
  }
}

/* Puts it in. */
template<typename T> static void first_setup_key_put(Channel<T> &ch, const T &base, bool change)
{
  const T setup = first_setup_key(ch, base, change);
  if (size_rest(ch) && !(setup == base)) {
    /* The actions add to a size by what it is in the setup: from now on that one, not the size put there with no key. */
    ch.from_action_bones = ch.action_played.at_rest;
  }
  ch.set_key(0, setup);
}

template<bool sync = true, typename F> static void layer_for_each_channel(Layer &layer, F &&f)
{
  for (CustomChannel &c : layer.custom_channels) {
    f(c.keys, c.value);
  }
  for (ActionPlay &a : layer.action_plays) {
    f(a.frame_keys, a.frame);
  }
  /* Visibility is a stepped number beside the plain `visible` flag. */
  if constexpr (sync) {
    /* (Only where the flag was changed: hidden by a key and by an action too, the number is under 0, and read back as
     * 0 it looked like an edit.) */
    if (layer.visible != (layer.visible_value > 0.5f)) {
      layer.visible_value = layer.visible ? 1.0f : 0.0f;
    }
  }
  f(layer.visible_keys, layer.visible_value);
  if constexpr (sync) {
    layer.visible = layer.visible_value > 0.5f;
    /* Keys pasted or opened from a file hold too. */
    for (Key<float> &k : layer.visible_keys.keys) {
      k.interp = Interp::Step;
    }
  }
  f(layer.draw_order_keys, layer.draw_order);
  if constexpr (sync) {
    for (Key<float> &k : layer.draw_order_keys.keys) {
      k.interp = Interp::Step;
    }
  }
  if (layer.is_switch()) {
    f(layer.switch_keys, layer.switch_value);
    if constexpr (sync) {
      for (Key<float> &k : layer.switch_keys.keys) {
        k.interp = Interp::Step;
      }
    }
  }
  if (layer.frame_by_frame) {
    f(layer.frame_keys, layer.frame_value);
    if constexpr (sync) {
      for (Key<float> &k : layer.frame_keys.keys) {
        k.interp = Interp::Step;
      }
    }
  }
  f(layer.position_keys, layer.position);
  f(layer.rotation_keys, layer.rotation);
  f(layer.scale_keys, layer.scale);
  f(layer.shear_keys, layer.shear);
  f(layer.opacity_keys, layer.opacity);
  /* Before any bone's channels are touched: taking action bone actions off goes bone by bone, and a limit read halfway
   * would
   * see the bone's parent without what they add, the shape with it. */
  if constexpr (sync) {
    for (Bone &bone : layer.bones) {
      bone_shape_limit_affect(layer, bone);
    }
  }
  for (Bone &bone : layer.bones) {
    /* A bone's keys are its Transform and Angle: the change from its setup pose. */
    if constexpr (sync) {
      bone_changes_from_values(bone);
    }
    {
      const ChannelsAreChanges changes;
      f(bone.position_keys, bone.transform);
      f(bone.angle_keys, bone.turn);
    }
    if constexpr (sync) {
      bone_values_from_changes(bone);
    }
    bone_other_channels(bone, f);
  }
  for (LayerMask &m : layer.masks) {
    f(m.line_reach_keys, m.line_reach);
  }
  for (JointSettings &s : layer.joint_settings) {
    f(s.length_keys, s.length);
    f(s.side_keys, s.side);
  }
  for (Modifier &m : layer.modifiers) {
    if (m.type == ModifierType::Boolean) {
      for (MergeTarget &t : m.merge_targets) {
        f(t.smoothing_keys, t.smoothing);
      }
    }
    if (m.type == ModifierType::Bevel) {
      f(m.bevel_amount_keys, m.bevel_amount);
    }
    if (modifier_is_deform(m.type)) {
      f(m.deform_strength_keys, m.deform_strength);
    }
    if (m.type == ModifierType::FollowDeform) {
      f(m.deform_shift_keys, m.deform_shift);
      f(m.deform_shift2_keys, m.deform_shift2);
    }
  }
  /* A reference's drawing is built from its original's: its own channels are its offsets. */
  for (auto &[id, o] : layer.reference.points) {
    f(o.offset_keys, o.offset);
  }
  for (auto &[key, o] : layer.reference.handles) {
    f(o.offset_keys, o.offset);
  }
  /* (A frame-by-frame layer's drawings have no keys: they change by being swapped.) */
  if (layer.is_reference() || layer.frame_by_frame) {
    return;
  }
  /* A point's keys are its Transform and a handle's its Angle and Length: the change from the setup
   * pose. */
  if constexpr (sync) {
    drawing_changes_from_values(layer.drawing);
  }
  for (MeshPoint &p : layer.drawing.points) {
    {
      const ChannelsAreChanges changes;
      f(p.pos_keys, p.transform);
    }
    f(p.radius_keys, p.radius);
  }
  for (Curve &curve : layer.drawing.curves) {
    for (CurvePoint &cp : curve.points) {
      f(cp.curvature_keys, cp.curvature);
      const ChannelsAreChanges changes;
      f(cp.handle_in_keys, cp.change_in);
      f(cp.handle_out_keys, cp.change_out);
    }
  }
  /* A sub shape's Smoothing (anim/shape_tree.hh). */
  for (Shape &shape : layer.drawing.shapes) {
    f(shape.smoothing_keys, shape.smoothing);
  }
  /* Last, as only colours with keys have channels: one made moves no other's place in the walk. */
  layer_each_keyed_color(layer, [&](ColorKeys &keys, Color &color) {
    for (size_t i = 0; i < COLOR_PARTS; i++) {
      f(keys[i], color_part(color, i));
    }
  });
  if constexpr (sync) {
    drawing_values_from_changes(layer.drawing);
  }
}

bool layer_posed(const Layer &layer)
{
  bool any = false;
  layer_for_each_channel<false>(const_cast<Layer &>(layer), [&](auto &ch, auto & /*value*/) { any = any || ch.posed(); });
  return any;
}

bool action_posed(const Document &doc, const Layer &armature, const std::string &name)
{
  const bool open = doc.action == name && doc.action_layer == armature.id;
  bool any = false;
  const auto look = [&](auto &&self, const Layer &layer) -> void {
    layer_for_each_channel<false>(const_cast<Layer &>(layer), [&](auto &ch, auto & /*value*/) {
      if (open) {
        any = any || ch.posed();
        return;
      }
      if (const auto it = ch.actions.find(name); it != ch.actions.end() && !it->second.empty()) {
        any = any || it->second.front().posed;
      }
    });
    for (const Layer &child : layer.children) {
      if (any) {
        return;
      }
      self(self, child);
    }
  };
  look(look, armature);
  return any;
}

bool layer_frame_data_differs(const Layer &a, const Layer &b)
{
  /* Frame by frame, the drawing shown is another on another frame: its drawings are told by what each holds. */
  if (a.frame_by_frame != b.frame_by_frame || !(a.frame_drawings == b.frame_drawings)) {
    return true;
  }
  static const VectorDrawing nothing;
  const VectorDrawing &da = a.frame_by_frame ? nothing : a.drawing, &db = b.frame_by_frame ? nothing : b.drawing;
  if ((!a.frame_by_frame && !(a.raster == b.raster)) || da.points.size() != db.points.size() || da.curves.size() != db.curves.size() ||
      da.shapes.size() != db.shapes.size() || a.bones.size() != b.bones.size())
  {
    return true;
  }
  for (size_t i = 0; i < da.points.size(); i++) {
    if (da.points[i].id != db.points[i].id || point_setup_pos(da.points[i]) != point_setup_pos(db.points[i])) {
      return true;
    }
  }
  for (size_t c = 0; c < da.curves.size(); c++) {
    const Curve &ca = da.curves[c], &cb = db.curves[c];
    if (ca.points.size() != cb.points.size() || ca.closed != cb.closed) {
      return true;
    }
    for (size_t i = 0; i < ca.points.size(); i++) {
      const CurvePoint &pa = ca.points[i], &pb = cb.points[i];
      if (pa.point != pb.point || handle_setup(pa, true) != handle_setup(pb, true) ||
          handle_setup(pa, false) != handle_setup(pb, false))
      {
        return true;
      }
    }
  }
  for (size_t i = 0; i < a.bones.size(); i++) {
    const Bone &ba = a.bones[i], &bb = b.bones[i];
    if (ba.id != bb.id || ba.setup_position != bb.setup_position || ba.setup_angle != bb.setup_angle ||
        ba.length != bb.length)
    {
      return true;
    }
  }
  /* The channels side by side: their keys but for which are picked, and an unkeyed one's own value. */
  struct Seen {
    const Channel<float> *scalar = nullptr;
    const Channel<float2> *vector = nullptr;
    float2 own;
  };
  const auto see = [](const Layer &layer) {
    std::vector<Seen> out;
    layer_for_each_channel<false>(const_cast<Layer &>(layer), [&](auto &ch, auto &value) {
      Seen s;
      if constexpr (std::is_same_v<std::decay_t<decltype(value)>, float>) {
        s.scalar = &ch;
        s.own = {ch.animated() ? 0.0f : value - ch.from_action_bones, 0.0f};
      }
      else {
        s.vector = &ch;
        s.own = ch.animated() ? float2() : value - ch.from_action_bones;
      }
      out.push_back(s);
    });
    return out;
  };
  const auto keys_same = [](const auto &x, const auto &y) {
    if (x.size() != y.size()) {
      return false;
    }
    for (size_t i = 0; i < x.size(); i++) {
      if (x[i] == y[i]) {
        continue;
      }
      auto k = x[i];
      k.selected = y[i].selected;
      if (!(k == y[i])) {
        return false;
      }
    }
    return true;
  };
  const auto same = [&](const auto &x, const auto &y) {
    if (!keys_same(x.keys, y.keys) || x.actions.size() != y.actions.size() || !(x.action_setup == y.action_setup)) {
      return false;
    }
    auto it = y.actions.begin();
    for (auto i = x.actions.begin(); i != x.actions.end(); ++i, ++it) {
      if (i->first != it->first || !keys_same(i->second, it->second)) {
        return false;
      }
    }
    return true;
  };
  const std::vector<Seen> sa = see(a), sb = see(b);
  if (sa.size() != sb.size()) {
    return true;
  }
  for (size_t i = 0; i < sa.size(); i++) {
    if ((sa[i].scalar != nullptr) != (sb[i].scalar != nullptr) || distance(sa[i].own, sb[i].own) > 1e-6f ||
        !(sa[i].scalar ? same(*sa[i].scalar, *sb[i].scalar) : same(*sa[i].vector, *sb[i].vector)))
    {
      return true;
    }
  }
  return false;
}

template<typename F> static void layers_for_each_channel(std::vector<Layer> &layers, F &&f)
{
  for (Layer &layer : layers) {
    layer_for_each_channel(layer, f);
    layers_for_each_channel(layer.children, f);
  }
}

/* While action bone actions are worked out again (animation_refresh_action_bones), the layers with any action bone
 * action data, found once: the rest are passed over without a look. (Each thread's: copies of the document are worked
 * out side by side, motion paths' places.) */
static thread_local const std::unordered_set<const Layer *> *g_action_bone_layers = nullptr;

/* As layers_for_each_channel, but only on the layers having a channel `wanted` says yes to. Looking costs
 * little; the walk itself turns every drawing's points into their changes from the setup pose and back,
 * which on a big rig is most of what action bone actions cost each time an action bone turns. */
template<typename P, typename F> static void layers_for_each_channel_if(std::vector<Layer> &layers, P &&wanted, F &&f)
{
  for (Layer &layer : layers) {
    if (g_action_bone_layers && !g_action_bone_layers->contains(&layer)) {
      layers_for_each_channel_if(layer.children, wanted, f);
      continue;
    }
    bool any = false;
    layer_for_each_channel<false>(layer, [&](auto &ch, auto & /*value*/) { any = any || wanted(ch); });
    if (any) {
      layer_for_each_channel(layer, f);
    }
    layers_for_each_channel_if(layer.children, wanted, f);
  }
}

/* A channel with something an action bone action added to take off (or marked as played into). */
static constexpr auto action_bones_added = [](const auto &ch) {
  return ch.action_bone_live || ch.action_played.on || ch.action_slope.known ||
         !(ch.from_action_bones == std::decay_t<decltype(ch.from_action_bones)>{}) ||
         !(ch.fix_between == std::decay_t<decltype(ch.fix_between)>{});
};

/* Adds to an unkeyed channel's slope (Channel::ActionSlope) what one action or fix does, `delta_at(setup)` being what it
 * adds from that setup: only where an edit not yet recorded sits on it. (A keyed one's too: Edit Frame 0 moves the
 * setup with its keys.) */
template<typename T, typename F>
static void action_slope_add(Channel<T> &ch, const T &value, const T &setup, const T &delta, F &&delta_at)
{
  if (ch.constant || !ch.has_last || value == ch.last) {
    return;
  }
  if (g_channel_is_change && !ch.animated()) {
    /* What the action adds is the same whatever was put there with no key (action_setup_of). */
    ch.action_slope.known = true;
    return;
  }
  T unit{};
  if constexpr (std::is_same_v<T, float>) {
    unit = 1.0f;
  }
  else {
    unit.x = 1.0f;
  }
  const T step = delta_at(setup + unit) - delta;
  if constexpr (std::is_same_v<T, float>) {
    ch.action_slope.slope += step;
  }
  else {
    ch.action_slope.slope += step.x;
  }
  ch.action_slope.known = true;
}

/* The layers with action bone action data: something added to take off, or keys in an action. An action bone being
 * turned has its actions worked out again every update, and a big rig's thousands of other layers have
 * nothing to do with them. */
static void find_action_bone_layers(std::vector<Layer> &layers, std::unordered_set<const Layer *> &r_found)
{
  for (Layer &layer : layers) {
    bool any = false;
    layer_for_each_channel<false>(layer, [&](auto &ch, auto & /*value*/) {
      any = any || action_bones_added(ch) || !ch.actions.empty();
    });
    if (any) {
      r_found.insert(&layer);
    }
    find_action_bone_layers(layer.children, r_found);
  }
}

static void find_action_bone_layers(Document &doc, std::unordered_set<const Layer *> &r_found)
{
  find_action_bone_layers(doc.layers, r_found);
}

/* While a bone drag runs (animation_action_bone_drag_begin): its document and the layers found as it began. The
 * drag works action bone actions out again itself every update, its layers staying where they are. */
static const Document *g_drag_doc = nullptr;
static std::unordered_set<const Layer *> g_drag_layers;

/* Drawings a switch hides that come out the same on every frame (still): no keys, no action data, nothing action bone
 * actions added, no edit waiting, nothing in them worked out from elsewhere (bones, references, drivers, media,
 * switches). Found after a frame is evaluated, and kept while the edits the app can see coming (its stamp) and the
 * keys stay as they were: a frame change of the main loop's (playing) then neither records nor evaluates them,
 * and one shows on any frame as it is. On the 360 rig most of the document is such drawings. */
struct StillDrawings {
  const Document *doc = nullptr;
  uint64_t stamp = 0;
  bool valid = false;
  std::unordered_set<uint64_t> ids;
};
static StillDrawings g_still;
/* While a frame change of the main loop's is recorded and evaluated: the still drawings to leave as they are. */
static thread_local const std::unordered_set<uint64_t> *g_still_skip = nullptr;

/* A still drawing hidden now (in renders and the viewport alike): left as it is. */
static bool still_skipped(const Layer &layer)
{
  return g_still_skip && layer.switched_out && layer.edit_out && g_still_skip->contains(layer.id);
}

static bool layer_still(const Layer &layer, const std::unordered_set<uint64_t> &driven)
{
  if (layer.is_bone_layer() || layer.is_reference() || layer.is_media() || layer.is_switch() ||
      driven.contains(layer.id))
  {
    return false;
  }
  bool still = true;
  layer_for_each_channel<false>(const_cast<Layer &>(layer), [&](auto &ch, auto &value) {
    still = still && !ch.animated() && ch.actions.empty() && !action_bones_added(ch) && ch.has_last && ch.last == value;
  });
  if (!still) {
    return false;
  }
  return std::all_of(layer.children.begin(), layer.children.end(),
                     [&](const Layer &child) { return layer_still(child, driven); });
}

static void find_still_drawings(const Document &doc, std::unordered_set<uint64_t> &r_ids)
{
  std::unordered_set<uint64_t> driven;
  for (const Driver &d : doc.drivers) {
    driven.insert(d.target.layer);
  }
  const auto walk = [&](auto &&self, const std::vector<Layer> &layers) -> void {
    for (const Layer &layer : layers) {
      if (layer.is_switch()) {
        for (const Layer &child : layer.children) {
          if (layer_still(child, driven)) {
            r_ids.insert(child.id);
          }
        }
      }
      self(self, layer.children);
    }
  };
  walk(walk, doc.layers);
}

/* Whether the stretch from `a` to `b` is shaped on its motion path in a way no key put inside would make: control
 * points, Custom speeds, or path handles of their own at either end (dragged or set by type: Auto ones would take
 * new slopes from a new neighbour). */
template<typename K> static bool stretch_on_path(const K &a, const K &b)
{
  if constexpr (std::is_same_v<K, Key<float2>>) {
    return !b.path_controls.empty() || b.interp == Interp::Custom || stretch_handles_own(a, b);
  }
  else {
    return !b.path_controls.empty() || b.interp == Interp::Custom || a.path_handles != PathHandles::Auto ||
           b.path_handles != PathHandles::Auto;
  }
}

/* `ch`'s key on `frame` holding `base`. A new one inside a position's stretch shaped on its motion path (control
 * points, Custom speeds or path handles, which no key would make) goes in where its dot is first, the stretch keeping its way,
 * control points and timing (key_add_in_place), then takes the value, as a key moved there: so keying a frame
 * doesn't reshape the rest of the stretch. Elsewhere it is a key as any other, its neighbours' Auto handles taking
 * it in. */
template<typename T> static Key<T> &key_put(Channel<T> &ch, int frame, const T &base)
{
  if constexpr (std::is_same_v<T, float2>) {
    if (frame > 0 && ch.keys.size() >= 2 && !ch.key_at(frame)) {
      const auto b = std::find_if(ch.keys.begin(), ch.keys.end(), [&](const auto &k) { return k.frame > frame; });
      if (b != ch.keys.begin() && b != ch.keys.end() && stretch_on_path(*(b - 1), *b)) {
        key_add_in_place(ch, frame);
      }
    }
  }
  else if constexpr (std::is_same_v<T, float>) {
    /* Any other number's stretch has only its timing curve to keep. */
    if (frame > 0 && ch.keys.size() >= 2 && !ch.key_at(frame)) {
      const auto b = std::find_if(ch.keys.begin(), ch.keys.end(), [&](const auto &k) { return k.frame > frame; });
      if (b != ch.keys.begin() && b != ch.keys.end() && b->interp == Interp::Custom) {
        scalar_key_add_in_place(ch, frame);
      }
    }
  }
  return ch.set_key(frame, base);
}

/* The key that has a channel show `value` on `frame`, worked out before anything goes in: without what the actions add
 * there. On Path, past its first or last key, it holds where it is, as they do, with what the actions added there;
 * between them, what they added there as its neighbours had it. */
template<typename T> struct ShownKey {
  T held;
  T offset{};
  ShownKey(const Channel<T> &ch, const T &value, int frame) : held(value - ch.from_action_bones)
  {
    if constexpr (std::is_same_v<T, float2>) {
      if (channel_on_path(ch) && channel_on_path_at(ch, frame)) {
        offset = channel_path_offset_at(ch, frame);
      }
      else if (channel_on_path(ch)) {
        held = value;
        offset = ch.from_action_bones;
      }
    }
  }
  void put(Channel<T> &ch, int frame) const
  {
    ch.unkeyed_edit.on = false;
    /* (Keyed here, what a Replace fix left out is in the key.) */
    ch.fix_between = T{};
    [[maybe_unused]] Key<T> &k = key_put(ch, frame, held);
    if constexpr (std::is_same_v<T, float2>) {
      if (ch.on_path) {
        k.path_offset = offset;
      }
    }
  }
};

/* A key on `frame` (none there yet) holding `held`, put in as the stretch it splits plays: arriving as that stretch
 * did, playing on as the key before did, with what is left of its hold, on its interval, a breakdown inside a span
 * across breakdowns (scalar_key_add_in_place's way; a stretch shaped on the motion path, key_add_in_place's). */
template<typename T> static void hold_key_put(Channel<T> &ch, int frame, const T &held)
{
  const auto b = std::find_if(ch.keys.begin(), ch.keys.end(), [&](const Key<T> &k) { return k.frame > frame; });
  if (b == ch.keys.begin() || b == ch.keys.end()) {
    ch.set_key(frame, held);
    return;
  }
  if constexpr (std::is_same_v<T, float2>) {
    if (stretch_on_path(*(b - 1), *b)) {
      key_add_in_place(ch, frame);
      return;
    }
  }
  const Key<T> &a = *(b - 1);
  const KeySettings arriving = key_settings_arriving(*b);
  const int interval = a.interval;
  const int start = std::min(a.frame + std::max(a.hold, 0), b->frame);
  const bool span = a.type == KeyType::Breakdown || b->type == KeyType::Breakdown;
  const int end = b->frame;
  const TimingCurve timing = b->timing;
  const bool custom = b->interp == Interp::Custom && frame > start && !span;
  Key<T> &k = ch.set_key(frame, held);
  key_settings_apply(k, arriving);
  if (custom) {
    key_timing_share(k, *ch.key_at(end), timing, float(frame - start) / float(end - start));
  }
  k.hold = std::max(start - frame, 0);
  k.interval = interval;
  k.type = span ? KeyType::Breakdown : KeyType::Key;
}

/* Auto-Freeze Keys: before `ch` is keyed on `frame`, a key at its layer's pose either side (`poses`) holding what it
 * shows there, unless it has one, so the edit changes it only between those poses. The frame keyed is a pose from
 * then on, which later edits nearby hold in turn: the poses stay without every channel keyed on every one. What each
 * pose shows is worked out first (hold_plan), before anything on the channel changes, then the nearest held
 * (hold_apply) and, once the key is in, any further out it still reaches (hold_reach). */
class FixMains;
/* While a Replace fix is edited, what it adds to its keys on `frame` between them (Channel::fix_between there), from
 * `mains` (none: nothing). */
template<typename T> static T fix_between_edited(FixMains *mains, const Channel<T> &ch, int frame);
/* For the Replace fix being edited, if one is. */
static std::shared_ptr<FixMains> fix_mains_edited(const Document &doc);

template<typename T> struct HoldPlan {
  int frames[2] = {INT32_MIN, INT32_MIN};
  T held[2] = {};
  /* Every pose but the frame keyed, with what it shows. */
  std::vector<std::pair<int, T>> all;
  /* On Path: what the actions add on the poses past its first and last keys, in `held` there: a key holding one of
   * them takes the actions' part in (Key::path_offset). */
  std::map<int, T> past;
  /* While a Replace fix is edited: what shows is its keys' with this. */
  FixMains *mains = nullptr;
};

/* What `ch` holds on `pose`, as `plan` has it. */
template<typename T> static T hold_now(const Channel<T> &ch, const HoldPlan<T> &plan, int pose)
{
  const T v = ch.evaluate(frame_played(pose)) + fix_between_edited(plan.mains, ch, pose);
  if constexpr (std::is_same_v<T, float2>) {
    if (const auto it = plan.past.find(pose); it != plan.past.end() && !channel_on_path_at(ch, pose)) {
      return v + it->second;
    }
  }
  return v;
}

/* The poses past an On Path channel's ends (`added` gives what the actions add on a frame), put in `plan`. */
template<typename F> static void hold_plan_past(const Channel<float2> &ch, HoldPlan<float2> &plan, F &&added)
{
  const auto part = [&](int pose) {
    const auto it = plan.past.find(pose);
    return it != plan.past.end() ? it->second : plan.past[pose] = added(pose);
  };
  for (int i = 0; i < 2; i++) {
    if (plan.frames[i] != INT32_MIN && !channel_on_path_at(ch, plan.frames[i])) {
      plan.held[i] += part(plan.frames[i]);
    }
  }
  for (auto &[pose, held] : plan.all) {
    if (!channel_on_path_at(ch, pose)) {
      held += part(pose);
    }
  }
}

/* hold_key_put, for a pose of `plan`: On Path, with what the actions added there. */
template<typename T> static void hold_pose_put(Channel<T> &ch, const HoldPlan<T> &plan, int pose, const T &held)
{
  if constexpr (std::is_same_v<T, float2>) {
    if (channel_on_path(ch)) {
      const auto it = plan.past.find(pose);
      const float2 offset = it != plan.past.end() && !channel_on_path_at(ch, pose) ? it->second :
                                                                                    channel_path_offset_at(ch, pose);
      hold_key_put(ch, pose, held);
      if (Key<float2> *k = ch.key_at(pose)) {
        k->path_offset = offset;
      }
      return;
    }
  }
  hold_key_put(ch, pose, held);
  if (Key<T> *k = plan.mains ? ch.key_at(pose) : nullptr) {
    /* (One put in a stretch shaped on its path took what the keys alone give.) */
    k->value = held;
  }
}

static bool hold_same(float a, float b)
{
  return std::abs(a - b) <= 1e-6f * std::max(1.0f, std::abs(a));
}

static bool hold_same(const float2 &a, const float2 &b)
{
  return hold_same(a.x, b.x) && hold_same(a.y, b.y);
}

template<typename T> static HoldPlan<T> hold_plan(const Channel<T> &ch, const std::vector<int> *poses, int frame, FixMains *mains = nullptr)
{
  HoldPlan<T> plan;
  plan.mains = mains;
  if (!poses) {
    return plan;
  }
  frame = frame_number(frame);
  const auto after = std::upper_bound(poses->begin(), poses->end(), frame);
  const auto before = std::lower_bound(poses->begin(), poses->end(), frame);
  plan.frames[0] = before != poses->begin() ? *std::prev(before) : INT32_MIN;
  plan.frames[1] = after != poses->end() ? *after : INT32_MIN;
  for (int i = 0; i < 2; i++) {
    if (plan.frames[i] != INT32_MIN) {
      plan.held[i] = ch.evaluate(frame_played(plan.frames[i])) + fix_between_edited(mains, ch, plan.frames[i]);
    }
  }
  plan.all.reserve(poses->size());
  for (const int pose : *poses) {
    if (pose != frame) {
      plan.all.push_back({pose, ch.evaluate(frame_played(pose)) + fix_between_edited(mains, ch, pose)});
    }
  }
  return plan;
}

template<typename T> static void hold_apply(Channel<T> &ch, const HoldPlan<T> &plan)
{
  for (int i = 0; i < 2; i++) {
    if (plan.frames[i] != INT32_MIN && !ch.key_at(plan.frames[i])) {
      hold_pose_put(ch, plan, plan.frames[i], plan.held[i]);
    }
  }
}

/* A Smooth key leans on its neighbours (key_slope), so the edit's key and the holds bend the stretches past the held
 * poses too: the moved pose nearest the edit on each side is held as well, and so on out until none moves. Linear and Step stretches need none. */
template<typename T> static void hold_reach(Channel<T> &ch, const HoldPlan<T> &plan, int frame)
{
  for (size_t round = 0; round < plan.all.size(); round++) {
    int nearest[2] = {-1, -1};
    for (size_t i = 0; i < plan.all.size(); i++) {
      const auto &[pose, held] = plan.all[i];
      const Key<T> *k = ch.key_at(pose);
      if (k || hold_same(hold_now(ch, plan, pose), held)) {
        continue;
      }
      const int side = pose > frame ? 1 : 0;
      if (nearest[side] < 0 || std::abs(pose - frame) < std::abs(plan.all[size_t(nearest[side])].first - frame)) {
        nearest[side] = int(i);
      }
    }
    if (nearest[0] < 0 && nearest[1] < 0) {
      return;
    }
    for (const int i : nearest) {
      if (i < 0) {
        continue;
      }
      const auto &[pose, held] = plan.all[size_t(i)];
      hold_pose_put(ch, plan, pose, held);
    }
  }
}

/* Whether an animated value was changed off frame 0 with no key made of it (Auto Keying off): it is there on that frame
 * alone, till another is gone to. */
static thread_local bool g_unkeyed_edit = false;

bool animation_unkeyed_edit_take()
{
  return std::exchange(g_unkeyed_edit, false);
}

/* An edit going into the setup of an unkeyed value, which the actions blend from: by as much more as keeps it where it was
 * put (none more where the actions take it whole). */
template<typename T> static void unkeyed_edit_lands(Channel<T> &ch, const T &value)
{
  if (!ch.animated() && ch.action_slope.known && ch.action_played.on) {
    const float keep = 1.0f + ch.action_slope.slope;
    if (keep > 0.05f && keep < 0.999f) {
      ch.from_action_bones += (value - ch.last) * (1.0f - 1.0f / keep);
    }
  }
}

/* Turns a change to `ch` since it was last evaluated into a key at `frame` (auto-key on). Replace
 * (an auto-keying mode) only changes a key already on the frame. `poses()` gives the layer's poses for
 * Auto-Freeze Keys to hold either side (hold_plan), or null; `added_at(f)` what the actions add to a bone's position on
 * frame `f` (bone_actions_move_at). Returns whether it keyed; `r_unkeyed` is set where an
 * animated value was changed and it didn't. */
template<typename T, typename Poses, typename Added>
static bool record_with(Channel<T> &ch, const T &value, int frame, bool auto_key, bool replace, Poses &&poses,
                        Added &&added_at, char *r_unkeyed = nullptr, FixMains *mains = nullptr)
{
  if (!ch.has_last) {
    /* New data (a point just drawn): it is simply there, on every frame. */
    ch.last = value;
    ch.has_last = true;
    return false;
  }
  if (value == ch.last) {
    return false;
  }
  /* An action playing into it on this frame gives it keys already: a change there is a key too, as an opacity's is. Left to
   * the setup, what the action does would take its place. */
  const bool under_action = auto_key && !replace && frame != 0 && !ch.constant && ch.action_played.on;
  if (ch.keyed_by_hand && !ch.animated() && !under_action) {
    /* Not keyed yet: the change is just there; `last` keeps the value from before it, for the
     * setup key if it gets keyed by hand now. */
    return false;
  }
  /* Keys hold the value without what action bone actions add. */
  const T base = value - ch.from_action_bones;
  if (frame == 0) {
    /* The setup frame: the frame-0 key, or the value itself while it isn't animated. */
    if (ch.animated()) {
      ch.set_key(0, base);
    }
  }
  else if (auto_key && (ch.animated() || !ch.keyed_by_hand || under_action) && (!replace || ch.key_at(frame))) {
    const bool first = !ch.animated();
    if (first) {
      ch.set_key(0, ch.last - ch.from_action_bones);
    }
    /* What the poses either side show, before anything goes in. */
    HoldPlan<T> plan = hold_plan(ch, poses(), frame, mains);
    if (first) {
      first_setup_key_put(ch, base, g_channel_is_change);
    }
    const ShownKey<T> put(ch, value, frame);
    if constexpr (std::is_same_v<T, float2>) {
      if (channel_on_path(ch) && !plan.all.empty()) {
        hold_plan_past(ch, plan, [&](int pose) { return added_at(pose); });
      }
    }
    hold_apply(ch, plan);
    put.put(ch, frame);
    if (!plan.all.empty()) {
      hold_reach(ch, plan, frame);
    }
    ch.last = value;
    ch.unkeyed_edit.on = false;
    return true;
  }
  if (r_unkeyed && frame != 0 && ch.animated()) {
    *r_unkeyed = 1;
  }
  ch.unkeyed_edit.on = frame != 0 && ch.animated();
  /* Unkeyed, the edit goes into the setup, which the actions blend from: by as much more as keeps it where it was put
   * (none more where the actions take it whole). */
  /* Held still by one counts as much as moved: it blends from the setup either way. */
  if (frame != 0) {
    unkeyed_edit_lands(ch, value);
  }
  ch.action_slope = {};
  ch.last = value;
  return false;
}

template<typename T> static bool record(Channel<T> &ch, const T &value, int frame, bool auto_key, bool replace = false)
{
  return record_with(ch, value, frame, auto_key, replace, [] { return static_cast<const std::vector<int> *>(nullptr); },
                     [](int) { return float2{0.0f, 0.0f}; });
}

/* A layer's poses: the frames keyed anywhere on it (its own channels, its bones', its drawing's points'), sorted. */
static std::vector<int> layer_pose_frames(Layer &layer)
{
  std::set<int> frames;
  layer_for_each_channel<false>(layer, [&](auto &ch, auto & /*value*/) {
    for (const auto &k : ch.keys) {
      frames.insert(k.frame);
    }
  });
  return {frames.begin(), frames.end()};
}

static bool action_moves_bone(const Bone &bone, const std::string &action);

/* Auto-Freeze Keys' poses for each bone of a layer: the layer's poses, less the frames only a 2 Axis Controller's knob
 * is keyed on whose actions don't move the bone (a head turn's knob keyed on 28 held a pupil the turn holds still
 * there, putting a key in the middle of its own move). Every other bone's keys still hold it, pose to pose. */
struct BonePoses {
  std::vector<int> all;
  std::set<int> base;
  std::vector<std::pair<const Bone *, std::vector<int>>> knobs;
  /* A list: what bone_poses_of hands out stays where it is as more are added. */
  std::list<std::pair<const Bone *, std::vector<int>>> per_bone;
};

static void bone_poses_make(Layer &layer, BonePoses &out)
{
  out.all = layer_pose_frames(layer);
  std::set<const void *> knob_channels;
  for (const Bone &k : layer.bones) {
    if (bone_is_controller(k) && !k.position_keys.keys.empty()) {
      knob_channels.insert(&k.position_keys);
      std::vector<int> frames;
      for (const auto &key : k.position_keys.keys) {
        frames.push_back(key.frame);
      }
      out.knobs.push_back({&k, std::move(frames)});
    }
  }
  if (out.knobs.empty()) {
    return;
  }
  layer_for_each_channel<false>(layer, [&](auto &ch, auto & /*value*/) {
    if (knob_channels.count(&ch)) {
      return;
    }
    for (const auto &k : ch.keys) {
      out.base.insert(k.frame);
    }
  });
}

static const std::vector<int> &bone_poses_of(BonePoses &poses, const Bone &bone)
{
  if (poses.knobs.empty()) {
    return poses.all;
  }
  for (const auto &[b, frames] : poses.per_bone) {
    if (b == &bone) {
      return frames;
    }
  }
  std::set<int> frames = poses.base;
  for (const auto &[knob, knob_frames] : poses.knobs) {
    const bool moves = knob == &bone || std::any_of(knob->controller_actions.begin(), knob->controller_actions.end(),
                                                    [&](const std::string &a) {
                                                      return !a.empty() && action_moves_bone(bone, a);
                                                    });
    if (moves) {
      frames.insert(knob_frames.begin(), knob_frames.end());
    }
  }
  poses.per_bone.push_back({&bone, std::vector<int>(frames.begin(), frames.end())});
  return poses.per_bone.back().second;
}

/* As the recording sees it (bone_changes_from_values): the setup and the change added up and taken apart again differ in
 * the last bit, which isn't an edit, and going from frame to frame would copy the document each time. */
static bool bone_edited(const Bone &b)
{
  const float turn = b.angle != b.setup_angle + b.turn ? b.angle - b.setup_angle : b.turn;
  const float2 moved = b.position != bone_position_from_transform(b, b.transform) ? bone_transform_from_position(b, b.position) :
                                                                                    b.transform;
  return (b.angle_keys.has_last && !(turn == b.angle_keys.last)) ||
         (b.position_keys.has_last && !(moved == b.position_keys.last)) || (b.scale_keys.has_last && !(b.scale == b.scale_keys.last));
}

/* The poses of the bone layers around `layer` that its bones hang from, however far out, where an edit is of a bone that moves them. */
static std::set<int> poses_around(const Document &doc, const Layer &layer)
{
  std::set<int> frames;
  std::set<uint64_t> taken;
  for (const Bone &root : layer.bones) {
    if (root.outer_bone == 0) {
      continue;
    }
    std::vector<uint64_t> through;
    bool moved = false;
    uint64_t in = root.outer_layer, id = root.outer_bone;
    const Layer *outer = layer_find(doc, in);
    for (int depth = 0; outer && depth < 256; depth++) {
      const Bone *b = bone_find(*outer, id);
      if (!b) {
        break;
      }
      if (through.empty() || through.back() != in) {
        through.push_back(in);
      }
      moved = moved || bone_edited(*b);
      if (b->parent == 0 && b->outer_bone != 0) {
        in = b->outer_layer;
        outer = layer_find(doc, in);
      }
      id = b->parent != 0 ? b->parent : b->outer_bone;
      if (id == 0) {
        break;
      }
    }
    for (const uint64_t from : through) {
      if (moved && taken.insert(from).second) {
        BonePoses poses;
        bone_poses_make(*const_cast<Layer *>(layer_find(doc, from)), poses);
        frames.insert(poses.all.begin(), poses.all.end());
      }
    }
  }
  return frames;
}

/* Auto-Freeze Keys on the chains IK holds. A pose keyed on the layer but not on the chain shows the chain as IK turns it
 * there; once an edit's holds key the chain on it, its bones' own angles stand, and the hand came off its pin. So those
 * poses are put back to what they showed before the edit: on each that shows differently the chain is keyed as it showed. One
 * in a bone layer inside hangs from a body with poses of its own, which the edit's key may move on the chain's: there the
 * chain is keyed bent for its hand to stay, or, on one it was keyed on that can't reach from there, the body as it was. Then
 * what Keep Angle has its end carry in bone layers of their own, a hand or its glove: that turns back as the chain does, and
 * stands by its own keys where the chain is keyed. Made before the edit is recorded, `after` once it is.
 *
 * Insert Keyframe and the key buttons do the same to the poses, Auto-Freeze Keys or not: a key put where the chain has none
 * changes nothing that shows. */
static bool has_action_bone_actions(const Document &doc);
class IKPosesKeep {
 public:
  /* `flat`: the layers recorded, `keyed` whether a layer's edits are keyed (with `inserted`, whether keys are about to be put on
   * it on the frame shown). */
  template<typename Flat, typename Keyed>
  IKPosesKeep(const Document &doc, const Flat &flat, Keyed &&keyed, bool inserted = false)
      : inserted_(inserted), freezing_(doc.auto_freeze_keys)
  {
    for (size_t i = 0; i < flat.size(); i++) {
      const Layer &layer = *flat[i];
      if (!layer.is_bone_layer() || !keyed(i)) {
        continue;
      }
      /* The bone layers its bones hang from, however far out; and whether one of them was edited. */
      std::vector<uint64_t> around;
      bool hung = false;
      const auto look = [&](auto &&self, const Layer &from) -> void {
        for (const Bone &b : from.bones) {
          const Layer *outer = b.outer_bone != 0 && std::find(around.begin(), around.end(), b.outer_layer) == around.end() ?
                                   layer_find(doc, b.outer_layer) :
                                   nullptr;
          if (outer) {
            around.push_back(outer->id);
            hung = hung || std::any_of(outer->bones.begin(), outer->bones.end(), bone_edited);
            self(self, *outer);
          }
        }
      };
      look(look, layer);
      for (size_t j = 0; j < layer.bones.size(); j++) {
        for (const BoneConstraint &c : layer.bones[j].constraints) {
          if ((c.type != BoneConstraintType::IKEnd && c.type != BoneConstraintType::IKBase) || !c.enabled ||
              (c.pin == IK_PIN_NONE && !c.pin_keys.animated()))
          {
            continue;
          }
          Held held{layer.id, i, j, c.type, armature_ik_chain(layer, j, c.type)};
          held.bones = held.chain;
          if (c.type == BoneConstraintType::IKEnd && c.keep_angle && !held.chain.empty()) {
            for (size_t k = 0; k < layer.bones.size(); k++) {
              if (layer.bones[k].parent == layer.bones[held.chain.front()].id && k != held.chain.front()) {
                held.bones.push_back(k);
              }
            }
            for (const auto &[hung_in, k] : armature_ik_kept_bones(doc, layer, j)) {
              /* (Outside the bone layer whose action is open it isn't keyed.) */
              if (hung_in != layer.id && (doc.action.empty() || layer_inside(doc, hung_in, doc.action_layer))) {
                held.hands.emplace_back(hung_in, k);
              }
            }
          }
          held.edited = std::any_of(held.chain.begin(), held.chain.end(), [&](size_t k) { return bone_edited(layer.bones[k]); });
          held.keyed = chain_frames(layer, held.chain);
          if (inserted_) {
            /* (With a key of it there already, its own angles are what shows.) */
            held.edited = !held.chain.empty() && !held.keyed.contains(doc.frame_current);
            hung = false;
          }
          /* (Its own edit is to leave it on the body's poses too, where it has none itself.) */
          if (hung || held.edited) {
            held.around = around;
          }
          /* (One not keyed itself its path goes on holding.) */
          if (held.edited || (hung && !held.keyed.empty() && *held.keyed.rbegin() > 0)) {
            held_.push_back(std::move(held));
          }
        }
      }
    }
    if (held_.empty()) {
      return;
    }
    /* Bases first, an end below one reaching from where it is, and what others hang from before those. */
    std::stable_sort(held_.begin(), held_.end(), [](const Held &a, const Held &b) {
      return std::pair(a.order, a.type != BoneConstraintType::IKBase) < std::pair(b.order, b.type != BoneConstraintType::IKBase);
    });
    if (inserted_ && has_action_bone_actions(doc)) {
      for (const Held &held : held_) {
        const Layer &layer = *layer_find(doc, held.layer);
        const std::vector<float> turns = armature_ik_solved(layer).turns;
        for (const size_t j : held.bones) {
          const Bone &b = layer.bones[j];
          if (std::any_of(here_.begin(), here_.end(), [&](const Here &h) { return h.layer == held.layer && h.bone == j; })) {
            continue;
          }
          here_.push_back({held.layer, j, b.turn + turns[j], b.transform, b.scale});
        }
      }
    }
    before_ = std::make_unique<Document>(doc);
    for (const Layer *recorded : flat) {
      if (Layer *layer = recorded->is_bone_layer() ? layer_find(*before_, recorded->id) : nullptr) {
        layer_for_each_channel(*layer, [&](auto &ch, auto &value) {
          if (ch.has_last) {
            value = ch.last;
          }
        });
      }
    }
    for (Held &held : held_) {
      Layer &layer = *layer_find(*before_, held.layer);
      BonePoses poses;
      bone_poses_make(layer, poses);
      for (const size_t j : held.chain) {
        const std::vector<int> &of = bone_poses_of(poses, layer.bones[j]);
        held.poses.insert(of.begin(), of.end());
      }
      for (const uint64_t id : held.around) {
        BonePoses outer;
        bone_poses_make(*layer_find(*before_, id), outer);
        held.poses.insert(outer.all.begin(), outer.all.end());
      }
    }
  }

  /* The chains keyed as they show on the frame shown: a fix that follows a bone IK turned plays by that bone's key from then on,
   * and adds something else to the others, which their keys there make up for. */
  void frame_put_back(Document &doc)
  {
    for (int round = 0; round < 8 && !here_.empty(); round++) {
      Document now = doc;
      animation_evaluate_kept(now);
      bool any = false;
      for (const Here &was : here_) {
        Bone &b = layer_find(doc, was.layer)->bones[was.bone];
        const Bone &shown = layer_find(now, was.layer)->bones[was.bone];
        const auto put = [&](auto &ch, const auto &then, const auto &value) {
          if (auto *k = ch.key_at(frame_number(doc.frame_current)); k && !hold_same(value, then)) {
            k->value += then - value;
            any = true;
          }
        };
        put(b.angle_keys, was.turn, shown.turn);
        put(b.position_keys, was.moved, shown.transform);
        put(b.scale_keys, was.scale, shown.scale);
      }
      if (!any) {
        break;
      }
    }
  }

  void after(Document &doc, int frame)
  {
    mains_ = held_.empty() ? nullptr : fix_mains_edited(doc);
    for (const Held &held : held_) {
      Layer *layer = layer_find(doc, held.layer);
      if (!layer || (inserted_ && !chain_frames(*layer, held.chain).contains(frame))) {
        continue;
      }
      /* From the edit out, on both sides. */
      std::vector<int> sides[2];
      for (const int pose : held.poses) {
        if (pose > 0 && pose != frame) {
          sides[pose > frame].push_back(pose);
        }
      }
      std::reverse(sides[0].begin(), sides[0].end());
      /* A key put on one bends the stretches beside it, on the other side of the edit too: so then over them again. */
      std::set<int> taken_off;
      for (size_t round = 0; round <= held.poses.size(); round++) {
        const bool before = poses_put_back(doc, *layer, held, sides[0], frame, taken_off);
        if (!poses_put_back(doc, *layer, held, sides[1], frame, taken_off) && !before) {
          break;
        }
      }
      /* A chain with no key on the frame edited has its own values between the keys it has now there: left as they were, they
       * would read as an edit not keyed yet, for it to stand by. */
      if (frame > 0 && !chain_frames(*layer, held.chain).contains(frame)) {
        for (const size_t j : held.bones) {
          Bone &b = layer->bones[j];
          const auto play = [&](auto &ch, auto &value) {
            if (ch.animated()) {
              ch.fix_between = fix_between_edited(mains_.get(), ch, frame);
              value = ch.evaluate(frame_played(frame)) + ch.from_action_bones + ch.fix_between;
              ch.last = value;
              ch.has_last = true;
            }
          };
          play(b.angle_keys, b.turn);
          play(b.position_keys, b.transform);
          play(b.scale_keys, b.scale);
          bone_values_from_changes(b);
        }
      }
    }
    for (const Held &held : held_) {
      for (const auto &[layer, bone] : held.hands) {
        hand_put_back(doc, held, layer, bone, frame);
      }
    }
    if (mains_ && frame > 1) {
      for (const Held &held : held_) {
        between_settle(doc, held.layer, frame);
        for (const uint64_t id : held.around) {
          between_settle(doc, id, frame);
        }
        for (const auto &[id, bone] : held.hands) {
          between_settle(doc, id, frame);
        }
      }
    }
    mains_.reset();
  }

 private:
  /* A pinned point of a bone layer whose chain was edited, or that hangs from a bone layer that was. */
  struct Held {
    uint64_t layer = 0;
    /* Its layer's place in the document. */
    size_t order = 0;
    size_t bone = 0;
    BoneConstraintType type{};
    std::vector<size_t> chain;
    /* The chain, and what Keep Angle has its end carry: that turns back as the chain turns, so it is keyed with it. */
    std::vector<size_t> bones;
    /* What its end carries so in other bone layers: the layer, and the bone in it. */
    std::vector<std::pair<uint64_t, size_t>> hands;
    bool edited = false;
    /* The bone layers it hangs from, where it or one of them was edited. */
    std::vector<uint64_t> around;
    /* The poses held for its chain, and the frames that was keyed on. */
    std::set<int> poses, keyed;
  };
  /* What a chain is to show on a pose: the bones as they were there, the pose they are to have, what turns them to it and
   * whether that has its point where it belongs. */
  struct Shown {
    const Layer *was = nullptr;
    std::vector<BonePose> poses;
    IKSolvedPose solved;
    bool reaches = true;
    /* A bone around that it hangs from is elsewhere there now. */
    bool carried = false;
  };
  /* For keys put as things show, not an edit; and whether Auto-Freeze Keys is on. */
  bool inserted_ = false, freezing_ = false;
  /* The chains' bones as they show on the frame shown, turned by IK, where actions or fixes play. */
  struct Here {
    uint64_t layer = 0;
    size_t bone = 0;
    float turn = 0.0f;
    float2 moved, scale;
  };
  std::vector<Here> here_;
  std::unique_ptr<Document> before_, after_;
  /* A chain, or the body, was given or lost a key since `after_` was made. */
  bool rekeyed_ = false;
  std::vector<Held> held_;
  /* The Replace fix being edited, if one is, while the poses are put back. */
  std::shared_ptr<FixMains> mains_;
  /* By frame and layer: how it showed, its bones alone; and the bones as those around carry them now. */
  std::map<std::pair<int, uint64_t>, Layer> shown_;
  std::map<std::pair<int, uint64_t>, std::vector<Bone>> carried_;

  /* What `ch`'s keys show on `frame`, less what the actions add there: a Replace fix has its own way between them. */
  template<typename T> T keys_show(const Channel<T> &ch, int frame) const
  {
    return ch.evaluate(frame_played(frame)) + fix_between_edited(mains_.get(), ch, frame);
  }

  /* In a Replace fix, what the bones of layer `id` show on `frame` beyond their keys, as those are now: one put here to hold what
   * shows has all of it in, and would have it taken off again the next time the actions play. */
  static void between_settle(Document &doc, uint64_t id, int frame)
  {
    Layer *layer = layer_find(doc, id);
    if (!layer) {
      return;
    }
    for (Bone &b : layer->bones) {
      const auto settle = [&](auto &ch, const auto &value) {
        if (ch.animated() && ch.has_last && !ch.unkeyed_edit.on) {
          ch.fix_between = value - ch.from_action_bones - ch.evaluate(frame_played(frame));
        }
      };
      settle(b.angle_keys, b.turn);
      settle(b.position_keys, b.transform);
      settle(b.scale_keys, b.scale);
    }
  }

  static std::set<int> chain_frames(const Layer &layer, const std::vector<size_t> &chain)
  {
    std::set<int> frames;
    for (const size_t j : chain) {
      const Bone &b = layer.bones[j];
      const auto add = [&](const auto &ch) {
        for (const auto &k : ch.keys) {
          frames.insert(k.frame);
        }
      };
      add(b.angle_keys);
      add(b.position_keys);
      add(b.scale_keys);
    }
    return frames;
  }

  const Layer &shown_on(int pose, uint64_t id)
  {
    const auto found = shown_.find({pose, id});
    if (found != shown_.end()) {
      return found->second;
    }
    before_->frame_current = pose;
    animation_evaluate(*before_, pose);
    const auto keep = [&](uint64_t kept) {
      const Layer *layer = layer_find(*before_, kept);
      Layer &bones = shown_[{pose, kept}];
      bones.type = layer->type;
      bones.pose_frame = layer->pose_frame;
      /* (As with no springs: what a key holds, whatever they sway it by there.) */
      bones.bones = layer->bones;
      bones_hang_still(bones.bones);
    };
    for (const Held &held : held_) {
      keep(held.layer);
      std::for_each(held.around.begin(), held.around.end(), keep);
      for (const auto &[layer, bone] : held.hands) {
        keep(layer);
      }
    }
    return shown_[{pose, id}];
  }

  /* The bones of `held`'s layer on `pose`, hung from those around as `doc` has them now. */
  const std::vector<Bone> &carried_on(const Document &doc, int pose, const Held &held)
  {
    if (!after_) {
      after_ = std::make_unique<Document>(doc);
    }
    else if (rekeyed_) {
      const auto take = [&](uint64_t id) { layer_find(*after_, id)->bones = layer_find(doc, id)->bones; };
      for (const Held &other : held_) {
        take(other.layer);
        std::for_each(other.around.begin(), other.around.end(), take);
        for (const auto &[layer, bone] : other.hands) {
          take(layer);
        }
      }
      carried_.clear();
    }
    rekeyed_ = false;
    const auto found = carried_.find({pose, held.layer});
    if (found != carried_.end()) {
      return found->second;
    }
    after_->frame_current = pose;
    animation_evaluate(*after_, pose);
    const auto keep = [&](uint64_t id) {
      std::vector<Bone> &carried = carried_[{pose, id}];
      carried = layer_find(*after_, id)->bones;
      bones_hang_still(carried);
    };
    for (const Held &other : held_) {
      keep(other.layer);
      for (const auto &[layer, bone] : other.hands) {
        keep(layer);
      }
    }
    return carried_[{pose, held.layer}];
  }

  /* `b` hung as `from`, the same bone, is. */
  static void hang_as(Bone &b, const Bone &from)
  {
    b.outer_pose = from.outer_pose;
    b.outer_carry = from.outer_carry;
    b.outer_kept = from.outer_kept;
    b.outer_flip = from.outer_flip;
    b.outer_stretch = from.outer_stretch;
    b.outer_keyed = from.outer_keyed;
    b.outer_still = from.outer_still;
  }

  Shown shown_for(const Document &doc, const Held &held, int pose)
  {
    Shown shown;
    const Layer &was = shown_on(pose, held.layer);
    shown.was = &was;
    shown.solved = armature_ik_solved(was);
    shown.poses = armature_keyed_pose(was, false);
    /* Out of reach, its path's place is where it belongs. */
    float2 goal = armature_ik_point(was, shown.poses, held.bone, held.type);
    for (const IKSolvedPose::Point &p : shown.solved.points) {
      if (p.bone == held.bone && p.type == held.type && distance(p.goal, goal) > 1e-4f) {
        goal = p.goal;
        shown.reaches = false;
      }
    }
    if (held.around.empty()) {
      return shown;
    }
    const std::vector<Bone> &around = carried_on(doc, pose, held);
    const auto apart = [](const Transform2D &a, const Transform2D &b) {
      return distance(a.apply({0.0f, 0.0f}), b.apply({0.0f, 0.0f})) > 1e-5f || distance(a.apply({1.0f, 0.0f}), b.apply({1.0f, 0.0f})) > 1e-5f ||
             distance(a.apply({0.0f, 1.0f}), b.apply({0.0f, 1.0f})) > 1e-5f;
    };
    for (size_t j = 0; j < was.bones.size() && !shown.carried; j++) {
      shown.carried = was.bones[j].outer_bone != 0 &&
                      (apart(was.bones[j].outer_pose, around[j].outer_pose) || apart(was.bones[j].outer_carry, around[j].outer_carry));
    }
    if (!shown.carried) {
      return shown;
    }
    Layer now;
    now.type = was.type;
    now.pose_frame = was.pose_frame;
    now.bones = was.bones;
    for (size_t j = 0; j < now.bones.size(); j++) {
      hang_as(now.bones[j], around[j]);
    }
    for (const size_t j : held.bones) {
      now.bones[j].angle += shown.solved.turns[j];
    }
    const auto posed = [&] {
      Layer own = now;
      for (Bone &b : own.bones) {
        std::erase_if(b.constraints, [](const BoneConstraint &c) {
          return c.type == BoneConstraintType::IKEnd || c.type == BoneConstraintType::IKBase;
        });
      }
      return armature_keyed_pose(own, false);
    };
    /* (Pinned to a bone, its place is on that.) */
    const Bone &point = was.bones[held.bone];
    const BoneConstraint *c = held.type == BoneConstraintType::IKEnd ? bone_ik_end(point) : bone_ik_base(point);
    const BonePose *on = c && c->pin > 0.0f ? bone_pose_find(shown.poses, uint64_t(c->pin)) : nullptr;
    if (on) {
      goal = bone_pose_find(posed(), uint64_t(c->pin))->pose.apply(on->pose.inverted().apply(goal));
    }
    IKReach how;
    how.soft = false;
    armature_ik_reach(now, held.bone, held.type, goal, how);
    for (const size_t j : held.bones) {
      shown.solved.turns[j] = now.bones[j].angle - was.bones[j].angle;
    }
    shown.poses = posed();
    shown.reaches = distance(armature_ik_point(now, shown.poses, held.bone, held.type), goal) <= 1e-4f;
    return shown;
  }

  /* Whether the chain shows on `pose` elsewhere than it is to (`by` more than this), with the keys it has now. */
  bool moved(const Document &doc, const Layer &layer, const Held &held, const Shown &shown, int pose, float by = 1e-5f)
  {
    const Layer &was = *shown.was;
    Layer now;
    now.type = was.type;
    now.pose_frame = was.pose_frame;
    now.bones = was.bones;
    /* (Every bone's: the hand's path leans on where the body has it on the frame edited.) */
    for (size_t j = 0; j < now.bones.size() && j < layer.bones.size(); j++) {
      Bone &b = now.bones[j];
      const auto play = [&](auto &ch, const auto &keys, auto &value) {
        if (keys.animated()) {
          ch.keys = keys.keys;
          value = keys_show(ch, pose) + ch.from_action_bones;
          ch.last = value;
          ch.has_last = true;
        }
      };
      play(b.angle_keys, layer.bones[j].angle_keys, b.turn);
      play(b.position_keys, layer.bones[j].position_keys, b.transform);
      play(b.scale_keys, layer.bones[j].scale_keys, b.scale);
      bone_values_from_changes(b);
    }
    if (!held.around.empty()) {
      const std::vector<Bone> &around = carried_on(doc, pose, held);
      for (size_t j = 0; j < now.bones.size(); j++) {
        hang_as(now.bones[j], around[j]);
      }
    }
    const std::vector<BonePose> &a = shown.poses, b = armature_keyed_pose(now, false);
    const auto off = [&](size_t j, float most) {
      return distance(a[j].head, b[j].head) > most || distance(a[j].tail, b[j].tail) > most;
    };
    /* (What Keep Angle has the end carry is to go on pointing the same way, whichever way the chain is bent to reach.) */
    return std::any_of(held.chain.begin(), held.chain.end(), [&](size_t j) { return off(j, by); }) ||
           std::any_of(held.bones.begin() + std::ptrdiff_t(held.chain.size()), held.bones.end(), [&](size_t j) {
             return off(j, std::min(by, std::max(1e-5f, layer.bones[j].length * 0.003f)));
           });
  }

  /* The bones around `held`'s keyed on `pose` as they were there, where the edit's keys have them elsewhere. */
  bool body_put_back(Document &doc, const Held &held, int pose)
  {
    bool put = false;
    for (const uint64_t id : held.around) {
      const std::vector<Bone> &was = shown_on(pose, id).bones;
      std::vector<Bone> &bones = layer_find(doc, id)->bones;
      for (size_t j = 0; j < bones.size() && j < was.size(); j++) {
        const auto hold = [&](auto &ch, const auto &before, const auto &value) {
          const std::decay_t<decltype(value)> then = value - before.from_action_bones;
          if (ch.animated() && !hold_same(keys_show(ch, pose), then)) {
            hold_key_put(ch, pose, then);
            put = true;
          }
        };
        hold(bones[j].angle_keys, was[j].angle_keys, was[j].turn);
        hold(bones[j].position_keys, was[j].position_keys, was[j].transform);
        hold(bones[j].scale_keys, was[j].scale_keys, was[j].scale);
      }
    }
    return put;
  }

  /* A bone Keep Angle has the end of `held` carry in a bone layer of its own, `bone` of `id`: keyed to point as it did on the
   * poses it points elsewhere on now, its own way on the frame edited held. */
  void hand_put_back(Document &doc, const Held &held, uint64_t id, size_t bone, int frame)
  {
    Layer *layer = layer_find(doc, id);
    const Layer *arm = layer_find(doc, held.layer);
    if (!layer || !arm || bone >= layer->bones.size() ||
        (inserted_ && !chain_frames(*arm, held.chain).contains(frame)))
    {
      return;
    }
    Channel<float> &ch = layer->bones[bone].angle_keys;
    std::set<int> poses = held.poses;
    BonePoses own;
    bone_poses_make(*layer_find(*before_, id), own);
    const std::vector<int> &of = bone_poses_of(own, layer_find(*before_, id)->bones[bone]);
    poses.insert(of.begin(), of.end());
    const std::set<int> keyed = chain_frames(*arm, held.chain);
    const float still = layer->bones[bone].turn - ch.from_action_bones;
    const auto value_on = [&](int pose) { return ch.animated() ? keys_show(ch, pose) : still; };
    /* The bones there as those around have them now, and which way it is to point. */
    struct Way {
      int pose = 0;
      Layer now;
      float way = 0.0f, most = 0.0f;
    };
    std::vector<Way> ways;
    const auto turn_on = [&](Way &w) {
      Bone &b = w.now.bones[bone];
      b.turn = value_on(w.pose) + b.angle_keys.from_action_bones;
      bone_values_from_changes(b);
      return bone_own_turn_to(w.now, bone, w.way);
    };
    for (const bool later : {false, true}) {
      std::vector<int> side;
      for (const int pose : poses) {
        if (pose > 0 && pose != frame && (pose > frame) == later) {
          side.push_back(pose);
        }
      }
      if (!later) {
        std::reverse(side.begin(), side.end());
      }
      /* As far out as the chain was given keys, and until a few in a row point as they did. */
      size_t reach = 0;
      for (size_t n = 0; n < side.size(); n++) {
        if (keyed.contains(side[n]) != held.keyed.contains(side[n])) {
          reach = n + 1;
        }
      }
      int stayed = 0;
      for (size_t n = 0; n < side.size() && (n < reach || stayed < 3); n++) {
        const Layer &was = shown_on(side[n], id);
        Way w{side[n], {}, bone_own_way(was, bone), keyed.contains(side[n]) ? 1e-5f : 0.003f};
        w.now.type = was.type;
        w.now.pose_frame = was.pose_frame;
        carried_on(doc, side[n], held);
        w.now.bones = carried_.at({side[n], id});
        stayed = std::abs(turn_on(w)) > w.most ? 0 : stayed + 1;
        ways.push_back(std::move(w));
      }
    }
    const auto put = [&](int pose, float value) {
      if (!ch.animated()) {
        first_setup_key_put(ch, still, true);
      }
      if (Key<float> *k = ch.key_at(pose)) {
        k->value = value;
      }
      else {
        hold_key_put(ch, pose, value);
      }
      rekeyed_ = true;
    };
    /* A key put on one bends the stretches beside it: over them again until all stay. */
    const float here = value_on(frame);
    bool any = true;
    for (size_t round = 0; any && round <= ways.size() + 1; round++) {
      any = false;
      for (Way &w : ways) {
        if (const float turn = turn_on(w); std::abs(turn) > w.most) {
          put(w.pose, value_on(w.pose) + turn);
          any = true;
        }
      }
      if (frame > 0 && !ch.key_at(frame) && std::abs(value_on(frame) - here) > 1e-6f) {
        put(frame, here);
        any = true;
      }
    }
  }

  /* Those of `poses` (from the edit out) that show differently now keyed as they showed. False with none left. */
  bool poses_put_back(Document &doc, Layer &layer, const Held &held, const std::vector<int> &poses, int frame, std::set<int> &taken_off)
  {
    std::set<int> keyed = chain_frames(layer, held.chain);
    bool any = false;
    /* Where the edit put no key on the chain its path goes on holding the hand, the arm mostly bent a hair another way: keyed
     * for that, one edit would key the arm on every pose the body has. A bend that shows (a hundredth of the chain) is put
     * back, as far out as there are any. */
    float slack = 0.0f;
    for (const size_t j : held.chain) {
      slack += layer.bones[j].length * 0.01f;
    }
    /* Past as many of its own keys, or poses with none, that stayed, nothing bends further out but by a key put there. */
    constexpr int ENOUGH = 3;
    int own = 0, bare = 0;
    for (const int pose : poses) {
      const bool put = taken_off.contains(pose) || (keyed.contains(pose) && !held.keyed.contains(pose));
      const bool exact = put || keyed.contains(pose) || (inserted_ && pose == poses.front());
      int &stayed = exact ? own : bare;
      if (!put && (own >= ENOUGH || stayed >= ENOUGH || (!held.edited && !keyed.contains(pose)))) {
        continue;
      }
      const Shown shown = shown_for(doc, held, pose);
      if (keyed.contains(pose) && !held.keyed.contains(pose) && !taken_off.contains(pose) && !shown.reaches &&
          keys_taken_off(doc, layer, held, shown, pose))
      {
        taken_off.insert(pose);
        keyed.erase(pose);
        any = rekeyed_ = true;
        own = bare = 0;
        continue;
      }
      /* (Without Auto-Freeze Keys the body's own key goes on past its frame, and an arm keyed there with it.) */
      if (shown.carried && inserted_ && !freezing_ && held.keyed.contains(pose)) {
        continue;
      }
      if (shown.carried && !shown.reaches) {
        if (held.keyed.contains(pose) && body_put_back(doc, held, pose)) {
          any = rekeyed_ = true;
          own = bare = 0;
        }
        continue;
      }
      const bool off = moved(doc, layer, held, shown, pose, exact ? 1e-5f : slack);
      const bool done = off && chain_put(layer, held, shown, pose, frame);
      if (done) {
        rekeyed_ = true;
        keyed.insert(pose);
        any = true;
      }
      if (put || done) {
        own = bare = 0;
      }
      else {
        stayed = off ? 0 : stayed + 1;
      }
    }
    return any;
  }

  /* Where the hand couldn't reach its pin, the edit's holds taken off again if the pose shows the same without them: kept,
   * they would have it off its pin there for good, and on the frames beside it that can reach. */
  bool keys_taken_off(const Document &doc, Layer &layer, const Held &held, const Shown &shown, int pose)
  {
    const std::vector<Bone> kept = layer.bones;
    for (const size_t j : held.chain) {
      Bone &b = layer.bones[j];
      const auto off = [&](auto &ch) { std::erase_if(ch.keys, [&](const auto &k) { return k.frame == pose; }); };
      off(b.angle_keys);
      off(b.position_keys);
      off(b.scale_keys);
    }
    /* (Out of reach as the body stands there now, its path has it as near as it gets.) */
    if (!shown.carried && moved(doc, layer, held, shown, pose)) {
      layer.bones = kept;
      return false;
    }
    return true;
  }

  bool chain_put(Layer &layer, const Held &held, const Shown &shown, int pose, int frame) const
  {
    const Layer &was = *shown.was;
    const IKSolvedPose &solved = shown.solved;
    bool put = false;
    /* What it has on the frame edited stays too, where a key of it stands there. (With none its path has it there, as near its pin
     * as it gets: a key of its own values would have it stand by those, bent.) */
    const bool stands = frame > 0 && chain_frames(layer, held.chain).contains(frame);
    /* (Its bones' places and sizes as there too: keyed by the edit, they go through one of the body's poses on their way.) */
    const auto stays = [&](auto &ch, const auto &before, const auto &value) {
      const std::decay_t<decltype(value)> then = value - before.from_action_bones;
      if (!ch.animated() || hold_same(keys_show(ch, pose), then)) {
        return;
      }
      const std::decay_t<decltype(value)> here = keys_show(ch, frame);
      if (auto *k = ch.key_at(pose)) {
        k->value = then;
      }
      else {
        hold_key_put(ch, pose, then);
      }
      if (stands && !ch.key_at(frame) && !hold_same(keys_show(ch, frame), here)) {
        hold_key_put(ch, frame, here);
      }
      put = true;
    };
    for (const size_t j : held.bones) {
      stays(layer.bones[j].position_keys, was.bones[j].position_keys, was.bones[j].transform);
      stays(layer.bones[j].scale_keys, was.bones[j].scale_keys, was.bones[j].scale);
    }
    for (const size_t j : held.bones) {
      Bone &bone = layer.bones[j];
      Channel<float> &ch = bone.angle_keys;
      const Bone &b = was.bones[j];
      const float value = b.turn + solved.turns[j] - b.angle_keys.from_action_bones;
      if (std::abs((ch.animated() ? keys_show(ch, pose) : 0.0f) - value) <= 1e-6f && ch.key_at(pose)) {
        continue;
      }
      if (!ch.animated()) {
        if (std::abs(value) <= 1e-6f) {
          continue;
        }
        ch.set_key(0, 0.0f);
      }
      const float here = keys_show(ch, frame);
      if (Key<float> *k = ch.key_at(pose)) {
        k->value = value;
      }
      else {
        hold_key_put(ch, pose, value);
      }
      if (stands && !ch.key_at(frame) && std::abs(keys_show(ch, frame) - here) > 1e-6f) {
        hold_key_put(ch, frame, here);
      }
      put = true;
    }
    /* (In an action the path kept is the mainline's.) */
    for (const IKSolvedPose::Point &point : solved.points) {
      BoneConstraint *end = point.bone == held.bone && point.type == held.type && point.type == BoneConstraintType::IKEnd ?
                                const_cast<BoneConstraint *>(bone_ik_end(layer.bones[point.bone])) :
                                nullptr;
      if (end && !end->pin_keys.actions.contains("") &&
          std::none_of(point.chain.begin(), point.chain.end(), [&](size_t j) {
            const Bone &b = layer.bones[j];
            return b.angle_keys.actions.contains("") || b.position_keys.actions.contains("") || b.scale_keys.actions.contains("");
          }))
      {
        key_add_in_place(end->path_keys, pose);
      }
    }
    return put;
  }
};

std::shared_ptr<IKPosesKeep> ik_poses_before_keys(const Document &doc, const std::vector<Layer *> &layers)
{
  if (doc.frame_current <= 0 || std::none_of(layers.begin(), layers.end(), [](const Layer *l) { return l->is_bone_layer(); })) {
    return nullptr;
  }
  const std::vector<const Layer *> flat = document_layers_flat(doc);
  return std::make_shared<IKPosesKeep>(
      doc, flat, [&](size_t i) { return std::find(layers.begin(), layers.end(), flat[i]) != layers.end(); }, true);
}

void ik_frame_hold(Document &doc, IKPosesKeep *was)
{
  if (was) {
    was->frame_put_back(doc);
  }
}

void ik_poses_hold(Document &doc, IKPosesKeep *was)
{
  if (was) {
    was->after(doc, doc.frame_current);
  }
}

/* The bone a channel of `layer` belongs to (its keys are a member of it), or null. */
static const Bone *channel_bone(const Layer &layer, const void *ch)
{
  const char *at = static_cast<const char *>(ch);
  for (const Bone &b : layer.bones) {
    if (at >= reinterpret_cast<const char *>(&b) && at < reinterpret_cast<const char *>(&b + 1)) {
      return &b;
    }
  }
  return nullptr;
}

/* first_setup_key_put for a channel found by its path on `layer`. */
template<typename T>
static void first_setup_key_put_on(const Layer &layer, const std::string &path, Channel<T> &ch, const T &base)
{
  const Bone *bone = std::is_same_v<T, float2> ? channel_bone(layer, &ch) : nullptr;
  std::optional<ChannelIsSizeOf> size;
  if (bone) {
    size.emplace(*bone);
  }
  first_setup_key_put(ch, base, channel_path_is_change(path));
}


/* Set by animation_evaluate_kept: edits not keyed yet stay as they are. */
static thread_local bool t_unkeyed_kept = false;

template<typename T> static void evaluate(Channel<T> &ch, T &value, int frame)
{
  const bool kept = t_unkeyed_kept && ch.unkeyed_edit.on;
  ch.unkeyed_edit.on = kept && ch.animated();
  if (ch.animated() && !kept) {
    value = ch.evaluate(frame);
  }
  else {
    /* Unkeyed (or an edit not keyed yet), the plain value is the data: take off what action bone actions added last time.
     * (One keyed by hand, changed and not keyed, waited till now to go into its setup: record_with.) */
    if (ch.keyed_by_hand && ch.has_last && !(value == ch.last)) {
      unkeyed_edit_lands(ch, value);
    }
    value -= ch.from_action_bones + ch.fix_between;
  }
  ch.from_action_bones = T{};
  ch.fix_between = T{};
  ch.action_bone_live = false;
  ch.action_played = {};
  ch.action_slope = {};
  ch.last = value;
  ch.has_last = true;
}

/* The layer's settings from 0 to 1 that are in its setup, not keyed (a colour's numbers, a Joint Patch's Length and Side),
 * are kept in it: an edit made where the actions take nearly all of one may ask for more. */
static void setups_in_range(Layer &layer)
{
  const auto keep = [](Channel<float> &ch, float &value) {
    if (!ch.animated() && (value < 0.0f || value > 1.0f)) {
      value = ch.last = std::clamp(value, 0.0f, 1.0f);
    }
  };
  layer_each_keyed_color(layer, [&](ColorKeys &keys, Color &color) {
    for (size_t i = 0; i < COLOR_PARTS; i++) {
      keep(keys[i], color_part(color, i));
    }
  });
  for (JointSettings &s : layer.joint_settings) {
    keep(s.length_keys, s.length);
    keep(s.side_keys, s.side);
  }
}

/* After the layer's channels are evaluated: a colour's numbers past 0 to 1 (a Back or Elastic curve overshooting) stop
 * there, taken as evaluated so that reads as no edit, and each shape's colours are noted for one keyed later
 * (Shape::ColorsSeen). Not what an action may still add to: what shows stops there, not what its keys give before that
 * (colors_added_stop). */
static void layer_colors_evaluated(Layer &layer)
{
  setups_in_range(layer);
  if (layer.is_reference()) {
    return;
  }
  layer_each_keyed_color(layer, [](ColorKeys &keys, Color &color) {
    for (size_t i = 0; i < COLOR_PARTS; i++) {
      if (float &value = color_part(color, i); keys[i].animated() && keys[i].actions.empty() && value == keys[i].last) {
        value = keys[i].last = std::clamp(value, 0.0f, 1.0f);
      }
      keys.parts().stopped[i] = 0.0f;
    }
  });
  for (Shape &shape : layer.drawing.shapes) {
    shape.colors_seen = {shape.style.fill, shape.style.line, true};
  }
}

/* The same once action bone actions have played: what goes past the end is taken off what they add, and kept beside it
 * (ColorKeys::Parts::stopped). */
static void colors_added_stop(Layer &layer)
{
  layer_each_keyed_color(layer, [](ColorKeys &keys, Color &color) {
    for (size_t i = 0; i < COLOR_PARTS; i++) {
      Channel<float> &ch = keys[i];
      float &value = color_part(color, i);
      const float stays = std::clamp(value, 0.0f, 1.0f), past = value - stays;
      if (past == 0.0f) {
        continue;
      }
      ch.last = value == ch.last ? stays : ch.last - past;
      value = stays;
      if (!ch.actions.empty() || action_bones_added(ch)) {
        ch.from_action_bones -= past;
        keys.parts().stopped[i] = past;
      }
    }
  });
}

/* A colour changed since it was evaluated was changed from what shows, and is to show where it was put: what the actions add
 * is the whole of it again (colors_added_stop). `taken_off`: what they add is about to be taken off. */
static void colors_edited_whole(Layer &layer, bool taken_off = false)
{
  layer_each_keyed_color(layer, [&](ColorKeys &keys, Color &color) {
    for (size_t i = 0; i < COLOR_PARTS; i++) {
      Channel<float> &ch = keys[i];
      float &stopped = keys.parts().stopped[i];
      if (stopped != 0.0f && ch.has_last && color_part(color, i) != ch.last) {
        ch.last += stopped;
        ch.from_action_bones += stopped;
        stopped = 0.0f;
      }
      stopped = taken_off ? 0.0f : stopped;
    }
  });
}

static void colors_edited_whole(std::vector<Layer> &layers) /* (Taken off.) */
{
  for (Layer &layer : layers) {
    colors_edited_whole(layer, true);
    colors_edited_whole(layer.children);
  }
}

/* A colour's four numbers are keyed together: each gets a key where another has one, with its timing, holding what it
 * has there (on `frame`, the one shown, what shows). */
static void color_keys_level(ColorKeys &keys, Color &color, int frame)
{
  std::map<int, Key<float>> all;
  bool alike = true;
  for (size_t i = 0; i < COLOR_PARTS; i++) {
    for (const Key<float> &k : keys[i].keys) {
      auto [it, added] = all.emplace(k.frame, k);
      alike = alike && (i == 0 || !added) && k.posed == it->second.posed;
      if (k.posed && !it->second.posed) {
        it->second = k;
      }
    }
  }
  if (alike && std::all_of(keys.begin(), keys.end(), [&](const Channel<float> &ch) { return ch.keys.size() == all.size(); })) {
    return;
  }
  for (size_t i = 0; i < COLOR_PARTS; i++) {
    Channel<float> &ch = keys[i];
    /* What it has on each frame it has no key on, before one goes in. */
    const float base = color_part(color, i) - ch.from_action_bones;
    const float setup = ch.animated()                 ? ch.evaluate(0) :
                        ch.has_last && frame != 0 ? ch.last - ch.from_action_bones :
                                                    base;
    std::vector<Key<float>> put;
    for (const auto &[at, like] : all) {
      const Key<float> *own = ch.key_at(at);
      if (own && own->posed == like.posed) {
        continue;
      }
      Key<float> k = own ? *own : like;
      k.value = at == frame_number(frame) && frame != 0 ? base :
                at == 0 && !like.posed                  ? setup :
                ch.animated()                           ? ch.evaluate(frame_played(at)) :
                                                          base;
      k.posed = like.posed;
      k.rest = like.posed ? setup : 0.0f;
      put.push_back(k);
    }
    for (const Key<float> &k : put) {
      std::erase_if(ch.keys, [&](const Key<float> &old) { return old.frame == k.frame; });
      ch.keys.insert(std::upper_bound(ch.keys.begin(), ch.keys.end(), k.frame,
                                      [](int at, const Key<float> &old) { return at < old.frame; }),
                     k);
    }
    if (std::any_of(put.begin(), put.end(), [&](const Key<float> &k) { return k.frame == frame_number(frame); })) {
      ch.last = color_part(color, i);
      ch.unkeyed_edit.on = false;
    }
  }
}

static void apply_action_bone_actions(Document &doc, int frame);
static void controllers_rest(Document &doc);

/* --- The document's Simulation settings, animatable --------------------------------------------- */

static const std::pair<const char *, float Document::*> SIMULATION_PROPS[] = {
    {"gravity", &Document::gravity},
    {"wind", &Document::wind},
    {"wind_direction", &Document::wind_direction},
    {"wind_gusts", &Document::wind_gusts},
    {"wind_gust_speed", &Document::wind_gust_speed},
    {"wind_turbulence", &Document::wind_turbulence},
};

Layer &document_simulation(Document &doc)
{
  Layer &sim = doc.simulation;
  sim.id = SIMULATION_LAYER_ID;
  sim.name = "Simulation";
  sim.type = LayerType::Group;
  for (const auto &[path, field] : SIMULATION_PROPS) {
    const auto it = std::find_if(sim.custom_channels.begin(), sim.custom_channels.end(),
                                 [&](const CustomChannel &c) { return c.path == path; });
    if (it == sim.custom_channels.end()) {
      sim.custom_channels.push_back({path, doc.*field, doc.*field, Channel<float>::by_hand()});
    }
  }
  return sim;
}

bool simulation_path(const std::string &path)
{
  for (const auto &[name, field] : SIMULATION_PROPS) {
    if (path == name) {
      return true;
    }
  }
  return false;
}

/* The settings and their channels made to agree: a setting edited since they last did goes into
 * its channel (to be recorded); a channel changed since (its keys removed, say) goes into the
 * setting. */
static void simulation_in(Document &doc)
{
  for (CustomChannel &c : document_simulation(doc).custom_channels) {
    for (const auto &[name, field] : SIMULATION_PROPS) {
      if (c.path != name) {
        continue;
      }
      if (doc.*field != c.synced) {
        c.value = doc.*field;
      }
      else {
        doc.*field = c.value;
      }
      c.synced = c.value;
    }
  }
}

/* The channels' values for the frame into the settings (after evaluating). */
static void simulation_out(Document &doc)
{
  for (CustomChannel &c : doc.simulation.custom_channels) {
    for (const auto &[name, field] : SIMULATION_PROPS) {
      if (c.path == name) {
        doc.*field = c.value;
        c.synced = c.value;
      }
    }
  }
}

void simulation_values_out(Document &doc)
{
  simulation_out(doc);
}

float simulation_value_at(const Document &doc, const char *path, float plain, int frame)
{
  for (const CustomChannel &c : doc.simulation.custom_channels) {
    if (c.path == path && c.keys.animated()) {
      return c.keys.evaluate(frame_from_start(frame));
    }
  }
  return plain;
}

/* The channels of a drawing's shape, with the values recording keys (changes from the setup pose). */
template<typename F> static void drawing_shape_channels(VectorDrawing &drawing, F &&f)
{
  for (MeshPoint &p : drawing.points) {
    {
      const ChannelsAreChanges changes;
      f(p.pos_keys, p.transform);
    }
    f(p.radius_keys, p.radius);
  }
  for (Curve &curve : drawing.curves) {
    for (CurvePoint &cp : curve.points) {
      f(cp.curvature_keys, cp.curvature);
      const ChannelsAreChanges changes;
      f(cp.handle_in_keys, cp.change_in);
      f(cp.handle_out_keys, cp.change_out);
    }
  }
}

/* A key's timing (all but its value, path handles, colour and selection). */
struct KeyTiming {
  Interp interp = Interp::Smooth;
  KeyType type = KeyType::Key;
  int hold = 0, interval = 1;
  Ease ease = Ease::Quad;
  float overshoot = 0.0f, elastic_amplitude = 0.0f, elastic_period = 0.0f, noise_amplitude = 0.0f,
        noise_frequency = 0.0f;
  int cycle_back = 0, cycle_frame = 0;
  bool cycle_absolute = false;
  TimingCurve timing;
  BezierHandles bezier = BEZIER_DEFAULT;
  bool operator==(const KeyTiming &) const = default;
};

template<typename T> static KeyTiming key_timing(const Key<T> &k)
{
  return {k.interp,         k.type,           k.hold,            k.interval,      k.ease,
          k.overshoot,      k.elastic_amplitude, k.elastic_period, k.noise_amplitude, k.noise_frequency,
          k.cycle_back,     k.cycle_frame,    k.cycle_absolute,  k.timing,          k.bezier};
}

template<typename T> static void key_timing_set(Key<T> &k, const KeyTiming &t)
{
  k.interp = t.interp;
  k.type = k.frame == 0 ? KeyType::Key : t.type;
  k.hold = t.hold;
  k.interval = t.interval;
  k.ease = t.ease;
  k.overshoot = t.overshoot;
  k.elastic_amplitude = t.elastic_amplitude;
  k.elastic_period = t.elastic_period;
  k.noise_amplitude = t.noise_amplitude;
  k.noise_frequency = t.noise_frequency;
  k.cycle_back = t.cycle_back;
  k.cycle_frame = t.cycle_frame;
  k.cycle_absolute = t.cycle_absolute;
  k.timing = t.timing;
  k.bezier = t.bezier;
}

/* A key's timing as a number, to tell whether it was changed. */
static uint32_t sig_add(uint32_t h, const void *data, size_t size)
{
  const auto *b = static_cast<const unsigned char *>(data);
  for (size_t i = 0; i < size; i++) {
    h = (h ^ b[i]) * 16777619u;
  }
  return h;
}

template<typename T> static uint32_t key_sig(const Key<T> &k)
{
  uint32_t h = 2166136261u;
  const int ints[] = {int(k.interp), k.hold, k.interval, int(k.ease), k.cycle_back, k.cycle_frame, k.cycle_absolute,
                      int(k.type)};
  const float floats[] = {k.overshoot, k.elastic_amplitude, k.elastic_period, k.noise_amplitude, k.noise_frequency};
  h = sig_add(h, ints, sizeof(ints));
  h = sig_add(h, floats, sizeof(floats));
  h = sig_add(h, k.bezier.data(), sizeof(k.bezier));
  for (const TimingPoint &p : k.timing.points) {
    const float v[] = {p.co.x, p.co.y, p.in.x, p.in.y, p.out.x, p.out.y, p.aligned ? 1.0f : 0.0f};
    h = sig_add(h, v, sizeof(v));
  }
  return h;
}

/* Keys a set of channels as one (Key Whole Drawing: a drawing's shape): every
 * channel keyed on every frame any is, each new key holding what the channel has there and taking the timing most keys
 * on that frame have; with `settle` (as it is turned on), the keys already there take that timing too. A frame keyed
 * last time (`owner`'s frames, in the same action) that a channel there then (Channel::synced) misses now had its
 * key deleted: it goes from them all. Channels gone (a point deleted) and new ones (an eraser's cut ends) say
 * nothing. `visit(f)` calls f(channel, value) for each channel; `changes(true)` turns the
 * values into the changes keys hold, `changes(false)` back. On `shown`, the frame shown, a key added holds what shows
 * there, which its keys needn't give (a point just added between keys, placed on the curve as it shows). With `poses`
 * (Auto-Freeze Keys), the owner's other poses show what they did: one a channel would move is keyed on them all.
 * `r_keys_put`: whether the frame shown, not keyed itself, may have changed by keys added on others (as it is turned on, or as
 * some points' keys are copied, pasted or moved to a frame the others have none on). Returns how many keys
 * already there had their timing changed. */
template<typename Visit, typename Changes>
static int keys_together_sync(Layer &owner, Visit &&visit, Changes &&changes, bool settle, const std::string &action,
                              bool *r_keys_went = nullptr, int shown = INT32_MIN,
                              const std::vector<int> *poses = nullptr, bool *r_keys_put = nullptr,
                              FixMains *mains = nullptr)
{
  /* Each frame keyed anywhere: how many channels have it, and the timings its keys have there (how many of each, in
   * the order first met). */
  struct Frame {
    int count = 0;
    std::vector<std::pair<KeyTiming, int>> votes;
  };
  std::map<int, Frame> frames;
  bool all_alike = true;
  size_t keyed_count = 0, channels = 0;
  /* Frames from another action's channels (or none yet) say nothing about what was deleted here. */
  static const std::set<int> none;
  const std::set<int> &before = settle || owner.key_whole_action != action ? none : owner.key_whole_frames;
  /* A channel's key on `frame` (null: none), found by halves: every frame is looked for in every channel at every edit, which
   * along the list would take seconds with thousands of keys. */
  const auto key_on = [](auto &ch, int frame) {
    const auto k = std::lower_bound(ch.keys.begin(), ch.keys.end(), frame, [](const auto &key, int f) { return key.frame < f; });
    return k != ch.keys.end() && k->frame == frame ? &*k : nullptr;
  };
  std::set<int> deleted_set;
  visit([&](auto &ch, auto & /*value*/) {
    channels++;
    keyed_count += ch.keys.size();
    /* Keyed when they last agreed: each of that time's frames it misses now was deleted (frame 0, the setup, never). */
    if (!before.empty() && ch.synced) {
      for (const int frame : before) {
        if (frame != 0 && !key_on(ch, frame)) {
          deleted_set.insert(frame);
        }
      }
    }
    for (const auto &k : ch.keys) {
      Frame &f = frames[k.frame];
      f.count++;
      const KeyTiming t = key_timing(k);
      auto it = std::find_if(f.votes.begin(), f.votes.end(), [&](const auto &v) { return v.first == t; });
      if (it == f.votes.end()) {
        f.votes.push_back({t, 1});
        all_alike = all_alike && f.votes.size() == 1;
      }
      else {
        it->second++;
      }
    }
  });
  const auto remember = [&] {
    owner.key_whole_action = action;
    owner.key_whole_frames.clear();
    visit([&](auto &ch, auto & /*value*/) {
      for (const auto &k : ch.keys) {
        owner.key_whole_frames.insert(k.frame);
      }
      ch.synced = true;
    });
  };
  /* Nothing keyed, or every channel already keyed on every frame alike: nothing to do (the usual case, kept cheap). */
  if (frames.empty() || (all_alike && keyed_count == frames.size() * channels)) {
    remember();
    return 0;
  }
  const std::vector<int> deleted(deleted_set.begin(), deleted_set.end());
  if (r_keys_went && !deleted.empty()) {
    *r_keys_went = true;
  }
  for (const int frame : deleted) {
    frames.erase(frame);
  }
  std::map<int, const KeyTiming *> most;
  for (const auto &[frame, f] : frames) {
    const auto best = std::max_element(f.votes.begin(), f.votes.end(),
                                       [](const auto &a, const auto &b) { return a.second < b.second; });
    most[frame] = &best->first;
  }
  int settled = 0;
  /* The other poses, what each channel shows on them first (by channel, then pose). */
  std::vector<int> other_poses;
  if (poses) {
    std::copy_if(poses->begin(), poses->end(), std::back_inserter(other_poses),
                 [&](int f) { return f != shown && !frames.contains(f); });
  }
  std::vector<std::vector<float2>> posed(other_poses.empty() ? 0 : channels);
  const auto as_pair = [](const auto &v) {
    if constexpr (std::is_same_v<std::decay_t<decltype(v)>, float2>) {
      return v;
    }
    else {
      return float2(float(v), 0.0f);
    }
  };
  bool put = false;
  changes(true);
  size_t at = 0;
  visit([&](auto &ch, auto &value) {
    for (const int frame : deleted) {
      channel_delete_key(ch, value, frame);
    }
    const bool was_animated = ch.animated();
    if (!other_poses.empty()) {
      for (const int f : other_poses) {
        posed[at].push_back(as_pair(was_animated ? ch.evaluate(f) + fix_between_edited(mains, ch, f) :
                                                 value - ch.from_action_bones));
      }
      at++;
    }
    /* What it has on each frame it isn't keyed on, before a key goes in (which bends the Smooth stretches beside it). */
    std::map<int, std::decay_t<decltype(ch.evaluate(0))>> had;
    if (was_animated) {
      for (const auto &[frame, timing] : most) {
        if (frame != shown && !key_on(ch, frame)) {
          had[frame] = ch.evaluate(frame) + fix_between_edited(mains, ch, frame);
        }
      }
    }
    for (const auto &[frame, timing] : most) {
      if (auto *k = key_on(ch, frame)) {
        if (settle && key_timing(*k) != *timing) {
          key_timing_set(*k, *timing);
          settled++;
        }
        continue;
      }
      /* Inside a stretch shaped on its motion path (Custom timing, control points, path handles: no other key's
       * timing would make it), the key goes in where its dot is, the stretch keeping its way and timing
       * (key_add_in_place), so nothing the channel does changes. */
      using T = std::decay_t<decltype(ch.keys[0].value)>;
      if constexpr (std::is_same_v<T, float2> || std::is_same_v<T, float>) {
        const auto b = std::upper_bound(ch.keys.begin(), ch.keys.end(), frame, [](int f, const auto &k) { return f < k.frame; });
        if (was_animated && b != ch.keys.begin() && b != ch.keys.end() &&
            (b->interp == Interp::Custom || !b->path_controls.empty() ||
             (std::is_same_v<T, float2> && stretch_on_path(*(b - 1), *b))))
        {
          if constexpr (std::is_same_v<T, float2>) {
            key_add_in_place(ch, frame);
          }
          else {
            scalar_key_add_in_place(ch, frame);
          }
          if (auto *k = mains ? ch.key_at(frame) : nullptr) {
            k->value = frame != shown ? had[frame] : value - ch.from_action_bones;
            ch.fix_between = frame == shown ? T{} : ch.fix_between;
          }
          continue;
        }
      }
      /* What it has there now: between its keys, or (not keyed, or on the frame shown) the value it holds. */
      const auto held = was_animated && frame != shown                  ? had[frame] :
                        !was_animated && frame == 0 && g_channel_is_change ? T{} :
                                                                             value - ch.from_action_bones;
      auto &k = ch.set_key(frame, held);
      key_timing_set(k, *timing);
      if (frame == shown) {
        ch.fix_between = {};
      }
      put = true;
    }
  });
  /* A Smooth key leans on its neighbours: the pose nearest the edit on each side that a channel moved is keyed on them
   * all, and so on out until none moves (as hold_reach). */
  for (size_t round = 0; round < other_poses.size(); round++) {
    int nearest[2] = {-1, -1};
    at = 0;
    visit([&](auto &ch, auto & /*value*/) {
      const std::vector<float2> &was = posed[at++];
      for (size_t i = 0; i < other_poses.size() && i < was.size(); i++) {
        const int pose = other_poses[i], side = pose > shown ? 1 : 0;
        if (!ch.animated() || ch.key_at(pose) ||
            hold_same(as_pair(ch.evaluate(pose) + fix_between_edited(mains, ch, pose)), was[i]) ||
            (nearest[side] >= 0 && std::abs(pose - shown) >= std::abs(other_poses[size_t(nearest[side])] - shown)))
        {
          continue;
        }
        nearest[side] = int(i);
      }
    });
    if (nearest[0] < 0 && nearest[1] < 0) {
      break;
    }
    at = 0;
    visit([&](auto &ch, auto & /*value*/) {
      const std::vector<float2> &was = posed[at++];
      for (const int i : nearest) {
        if (i < 0 || size_t(i) >= was.size() || !ch.animated() || ch.key_at(other_poses[size_t(i)])) {
          continue;
        }
        if constexpr (std::is_same_v<std::decay_t<decltype(ch.evaluate(0))>, float2>) {
          hold_key_put(ch, other_poses[size_t(i)], was[size_t(i)]);
        }
        else {
          hold_key_put(ch, other_poses[size_t(i)], std::decay_t<decltype(ch.evaluate(0))>(was[size_t(i)].x));
        }
      }
    });
  }
  changes(false);
  if (r_keys_put) {
    *r_keys_put = put && !frames.contains(shown);
  }
  remember();
  return settled;
}

int drawing_key_whole(Layer &layer, bool settle, const std::string &action, bool *r_keys_went, int shown,
                      const std::vector<int> *poses, bool *r_keys_put, FixMains *mains)
{
  if (!layer.has_drawing() || layer.is_reference()) {
    return 0;
  }
  VectorDrawing &drawing = layer.drawing;
  return keys_together_sync(
      layer,
      [&](auto &&f) { drawing_shape_channels(drawing, f); },
      [&](bool to_changes) {
        if (to_changes) {
          drawing_changes_from_values(drawing);
        }
        else {
          drawing_values_from_changes(drawing);
        }
      },
      settle, action, r_keys_went, shown, poses, r_keys_put, mains);
}

/* Key Whole Drawing turned on, in the timeline being edited (`current`, an action's name or "" for the mainline):
 * the keys of every other timeline the drawing has (put away in each channel's `actions`) are made to agree as well,
 * so going into one later adds no keys with no edit. Each is brought out as going into it would (an action's frame 0
 * the setup pose), keyed as one with its timing settled, and put away again; the values shown stay. Returns how many
 * keys already there had their timing changed. */
static int drawing_key_whole_away(Layer &layer, const std::string &current)
{
  if (!layer.has_drawing() || layer.is_reference()) {
    return 0;
  }
  VectorDrawing &drawing = layer.drawing;
  std::set<std::string> names;
  /* What each channel holds where it has no keys of a timeline: the setup pose (its value, as the sync reads it). */
  std::vector<float2> held2;
  std::vector<float> held1;
  drawing_shape_channels(drawing, [&](auto &ch, auto &value) {
    for (const auto &[name, keys] : ch.actions) {
      if (name != current && !keys.empty()) {
        names.insert(name);
      }
    }
    using T = std::decay_t<decltype(value)>;
    const T setup = ch.animated() ? ch.evaluate(0) : value - ch.from_action_bones;
    if constexpr (std::is_same_v<T, float2>) {
      held2.push_back(setup + ch.from_action_bones);
    }
    else {
      held1.push_back(setup + ch.from_action_bones);
    }
  });
  if (names.empty()) {
    return 0;
  }
  /* The sync remembers the frames it keyed, for the timeline being edited: kept as they were. */
  const std::string was_action = layer.key_whole_action;
  const std::set<int> was_frames = layer.key_whole_frames;
  int settled = 0;
  for (const std::string &name : names) {
    /* The timeline being edited, set aside meanwhile. */
    std::vector<std::vector<Key<float2>>> stash2;
    std::vector<std::vector<Key<float>>> stash1;
    drawing_shape_channels(drawing, [&](auto &ch, auto & /*value*/) {
      using T = std::decay_t<decltype(ch.keys[0].value)>;
      if constexpr (std::is_same_v<T, float2>) {
        stash2.push_back(std::move(ch.keys));
      }
      else {
        stash1.push_back(std::move(ch.keys));
      }
      ch.keys.clear();
      if (auto it = ch.actions.find(name); it != ch.actions.end()) {
        ch.keys = std::move(it->second);
        ch.actions.erase(it);
      }
    });
    /* An action's keys start after frame 0, the setup pose: given it, as going into the action does. */
    if (!name.empty()) {
      size_t i2 = 0, i1 = 0;
      drawing_shape_channels(drawing, [&](auto &ch, auto & /*value*/) {
        using T = std::decay_t<decltype(ch.keys[0].value)>;
        T held;
        if constexpr (std::is_same_v<T, float2>) {
          held = held2[i2++];
        }
        else {
          held = held1[i1++];
        }
        if (ch.keys.empty() || ch.key_at(0)) {
          return;
        }
        Key<T> &k = ch.set_key(0, held - ch.from_action_bones);
        if constexpr (std::is_same_v<T, float2>) {
          if (auto it = ch.action_setup.find(name); it != ch.action_setup.end()) {
            k.path_handles = it->second.path_handles;
            k.path_in = it->second.path_in;
            k.path_out = it->second.path_out;
          }
        }
      });
    }
    settled += keys_together_sync(
        layer,
        [&](auto &&f) {
          size_t i2 = 0, i1 = 0;
          drawing_shape_channels(drawing, [&](auto &ch, auto & /*value*/) {
            using T = std::decay_t<decltype(ch.keys[0].value)>;
            if constexpr (std::is_same_v<T, float2>) {
              f(ch, held2[i2++]);
            }
            else {
              f(ch, held1[i1++]);
            }
          });
        },
        [](bool /*to_changes*/) {}, true, name);
    size_t s2 = 0, s1 = 0;
    drawing_shape_channels(drawing, [&](auto &ch, auto & /*value*/) {
      using T = std::decay_t<decltype(ch.keys[0].value)>;
      auto keys = std::move(ch.keys);
      if constexpr (std::is_same_v<T, float2>) {
        ch.keys = std::move(stash2[s2++]);
      }
      else {
        ch.keys = std::move(stash1[s1++]);
      }
      if (!name.empty()) {
        std::erase_if(keys, [](const auto &k) { return k.frame == 0 && !k.posed; });
      }
      if (!keys.empty()) {
        ch.actions[name] = std::move(keys);
      }
    });
  }
  layer.key_whole_action = was_action;
  layer.key_whole_frames = was_frames;
  return settled;
}

void auto_freeze_hold(Document &doc, Layer &layer, Channel<float> &ch, int frame)
{
  if (!doc.auto_key || !doc.auto_freeze_keys || doc.auto_key_mode == AutoKeyMode::Replace || frame == 0 ||
      ch.key_at(frame))
  {
    return;
  }
  const std::vector<int> poses = layer_pose_frames(layer);
  hold_apply(ch, hold_plan(ch, &poses, frame));
}

template<typename F> static void owner_for_each_channel(Layer &owner, F &&f);

/* An aligned point's two handle keys on one frame play alike (interpolation, hold, interval...): played apart, the
 * handles turn apart between keys and the point bends by itself. `way(in, out)`: 1 for the in handle's key to give
 * its settings to the out handle's, -1 the other way, 0 neither. */
template<typename Way> static void aligned_handle_keys_match(CurvePoint &p, Way &&way)
{
  for (Key<float2> &ki : p.handle_in_keys.keys) {
    Key<float2> *ko = p.handle_out_keys.key_at(ki.frame);
    if (!ko || key_settings(ki) == key_settings(*ko)) {
      continue;
    }
    const int w = way(ki, *ko);
    if (w > 0) {
      key_settings_apply(*ko, key_settings(ki));
    }
    else if (w < 0) {
      key_settings_apply(ki, key_settings(*ko));
    }
  }
}

/* Which way the action bone action being edited ends, by its bone's last key in it: 1 counterclockwise (Forward, Left,
 * grown), -1 the other way, 0 none or not an action a bone plays that way (a knob's side, a fix, a looping slide). */
static int edited_action_way(const Document &doc, const Bone **r_bone = nullptr, BoneDrive *r_drive = nullptr)
{
  const Layer *owner = doc.action.empty() ? nullptr : layer_find(doc, doc.action_layer);
  const Bone *bone = owner && !bone_fix_find(*owner, doc.action) ? action_bone_of(*owner, doc.action) : nullptr;
  if (!bone || bone_is_controller(*bone)) {
    return 0;
  }
  const BoneDrive drive = action_bone_drive(*owner, doc.action);
  if (drive == BoneDrive::SlideX && bone->slide_loop) {
    return 0;
  }
  float last = 0.0f;
  if (drive == BoneDrive::Turn) {
    last = bone->angle_keys.keys.empty() ? 0.0f : bone->angle_keys.keys.back().value;
  }
  else if (drive == BoneDrive::Size) {
    const auto &keys = bone->scale_keys.keys;
    last = keys.empty() ? 0.0f : (keys.back().value.x + keys.back().value.y) * 0.5f - 1.0f;
  }
  else {
    const auto &keys = bone->position_keys.keys;
    last = keys.empty() ? 0.0f : drive == BoneDrive::SlideX ? keys.back().value.x : keys.back().value.y;
  }
  if (r_bone) {
    *r_bone = bone;
  }
  if (r_drive) {
    *r_drive = drive;
  }
  return last > 1e-6f ? 1 : last < -1e-6f ? -1 : 0;
}

/* The edited action, keyed now to end the other way: it plays as its bone goes that way, which may not be the side it
 * was made for. Said, not stopped (a turn past the setup and back is a wind-up, and only where it ends counts). */
static void edited_action_way_report(const Document &doc, int was)
{
  const Bone *bone = nullptr;
  BoneDrive drive = BoneDrive::Turn;
  const int now = edited_action_way(doc, &bone, &drive);
  if (was == 0 || now == 0 || now == was || !bone) {
    return;
  }
  static const char *ends[BONE_DRIVES][2] = {{"turned counterclockwise", "turned clockwise"},
                                             {"slid forward", "slid back"},
                                             {"slid left", "slid right"},
                                             {"grown", "shrunk"}};
  static const char *goes[BONE_DRIVES][2] = {{"turns counterclockwise", "turns clockwise"},
                                             {"slides forward", "slides back"},
                                             {"slides left", "slides right"},
                                             {"grows", "shrinks"}};
  const size_t way = now > 0 ? 0 : 1;
  report(ReportType::Warning, doc.action + " now ends " + ends[size_t(drive)][way] + ", so it plays as " + bone->name +
                                  " " + goes[size_t(drive)][way]);
}

std::string squashed_flat_text(const Document &doc, const std::string &name)
{
  const int frame = frame_number(doc.evaluated_frame != FRAME_NONE ? doc.evaluated_frame : doc.frame_current);
  return name + " is squashed flat there: change it " +
         (doc.edit_frame_zero && frame != 0 ? "on frame 0, or where it lies flatter" : "on another frame");
}

/* Points moved where their layer or bones are squashed flat go back: moved there, they would rest all in one place. True
 * if there were any. `lost`: only those taken there by the way back from what shows, which a flat place has none of (all
 * land on the layer's middle, or out of sight), not those told what they are (a pose pasted). */
static bool flat_edits_put_back(const Document &doc, Layer &layer, bool lost)
{
  if (layer.is_reference() || layer.type != LayerType::Vector) {
    return false;
  }
  VectorDrawing &drawing = layer.drawing;
  const FrameDrawing *own = layer.frame_by_frame ? frame_drawing_find(layer, layer.frame_loaded) : nullptr;
  const VectorDrawing *kept = own ? own->vector.get() : nullptr;
  const auto was = [&](const MeshPoint &p) {
    const size_t i = size_t(&p - drawing.points.data());
    return !layer.frame_by_frame                                                         ? p.setup_pos + p.pos_keys.last :
           kept && i < kept->points.size() && kept->points[i].id == p.id && p.id != 0 ? kept->points[i].pos :
                                                                                          p.pos;
  };
  const auto moved = [&](const MeshPoint &p) {
    return (layer.frame_by_frame || p.pos_keys.has_last) && !(p.pos == was(p));
  };
  /* A handle: what it was, where that is known and it isn't that now. */
  const auto handle_was = [&](size_t c, size_t k, bool in) -> std::optional<float2> {
    const CurvePoint &cp = drawing.curves[c].points[k];
    const Channel<float2> &ch = in ? cp.handle_in_keys : cp.handle_out_keys;
    float2 before;
    if (layer.frame_by_frame) {
      if (!kept || c >= kept->curves.size() || k >= kept->curves[c].points.size() || kept->curves[c].points[k].point != cp.point) {
        return std::nullopt;
      }
      before = in ? kept->curves[c].points[k].handle_in : kept->curves[c].points[k].handle_out;
    }
    else if (!ch.has_last || !cp.handles_set) {
      return std::nullopt;
    }
    else {
      before = handle_from_change(in ? cp.setup_in : cp.setup_out, ch.last, in);
    }
    return (in ? cp.handle_in : cp.handle_out) == before ? std::nullopt : std::optional<float2>(before);
  };
  bool any = std::any_of(drawing.points.begin(), drawing.points.end(), moved);
  for (size_t c = 0; lost && !any && c < drawing.curves.size(); c++) {
    for (size_t k = 0; !any && k < drawing.curves[c].points.size(); k++) {
      const CurvePoint &cp = drawing.curves[c].points[k];
      any = (cp.handle_in == float2() && handle_was(c, k, true)) || (cp.handle_out == float2() && handle_was(c, k, false));
    }
  }
  if (!any) {
    return false;
  }
  const bool flat = squashed_flat(layer_world_transform(doc, layer.id));
  const std::vector<Transform2D> skins = flat ? std::vector<Transform2D>() : layer_point_skins(doc, layer);
  const auto lies_flat = [&](size_t i) { return flat || (i < skins.size() && squashed_flat(skins[i])); };
  bool back = false;
  std::vector<bool> put(drawing.points.size(), false);
  for (size_t i = 0; i < drawing.points.size(); i++) {
    MeshPoint &p = drawing.points[i];
    if (moved(p) && (!lost || p.pos == float2() || length(p.pos - was(p)) > 1e3f) && lies_flat(i)) {
      p.pos = was(p);
      back = put[i] = true;
    }
  }
  /* Their handles with them, and those that alone came to nothing. */
  for (size_t c = 0; c < drawing.curves.size(); c++) {
    for (size_t k = 0; k < drawing.curves[c].points.size(); k++) {
      CurvePoint &cp = drawing.curves[c].points[k];
      for (const bool in : {true, false}) {
        float2 &handle = in ? cp.handle_in : cp.handle_out;
        if (!put[size_t(cp.point)] && !(lost && handle == float2() && lies_flat(size_t(cp.point)))) {
          continue;
        }
        if (const std::optional<float2> before = handle_was(c, k, in)) {
          handle = *before;
          if (!layer.frame_by_frame) {
            (in ? cp.change_in : cp.change_out) = (in ? cp.handle_in_keys : cp.handle_out_keys).last;
          }
          back = true;
        }
      }
    }
  }
  if (back) {
    drawing_changes_from_values(drawing);
  }
  return back;
}

/* Edit Frame 0: what was changed on the frame shown changes frame 0's artwork, and so every frame: a point's or handle's
 * setup takes the change its keys stay a change from, and what is keyed as it is (a layer's place) moves with all its
 * keys, a size or an opacity by as many times, so none goes through 0. True if bones or the like, which aren't artwork, were put back. */
static bool edits_into_frame_zero(Layer &layer)
{
  colors_edited_whole(layer);
  if (!layer.is_reference() && !layer.frame_by_frame) {
    drawing_changes_from_values(layer.drawing);
    for (MeshPoint &p : layer.drawing.points) {
      if (p.pos_keys.has_last && p.transform != p.pos_keys.last) {
        p.setup_pos = p.pos - p.pos_keys.last;
        p.transform = p.pos_keys.last;
      }
    }
    for (Curve &curve : layer.drawing.curves) {
      for (CurvePoint &cp : curve.points) {
        for (const bool in : {true, false}) {
          const Channel<float2> &ch = in ? cp.handle_in_keys : cp.handle_out_keys;
          float2 &change = in ? cp.change_in : cp.change_out;
          if (ch.has_last && change != ch.last) {
            (in ? cp.setup_in : cp.setup_out) = handle_from_change(in ? cp.handle_in : cp.handle_out, float2(-ch.last.x, -ch.last.y), in);
            change = ch.last;
          }
        }
      }
    }
    drawing_values_from_changes(layer.drawing);
  }
  std::set<const void *> held;
  for (Bone &bone : layer.bones) {
    const auto hold = [&](auto &ch, auto & /*value*/) { held.insert(&ch); };
    hold(bone.position_keys, bone.transform);
    hold(bone.angle_keys, bone.turn);
    bone_other_channels(bone, hold);
  }
  held.insert(&layer.switch_keys);
  held.insert(&layer.frame_keys);
  held.insert(&layer.visible_keys);
  held.insert(&layer.draw_order_keys);
  std::set<const void *> by_times = {&layer.scale_keys, &layer.opacity_keys};
  for (const MeshPoint &p : layer.drawing.points) {
    by_times.insert(&p.radius_keys);
  }
  bool put_back = false;
  layer_for_each_channel(layer, [&](auto &ch, auto &value) {
    if (!ch.has_last || value == ch.last || !ch.animated()) {
      /* (Not keyed: it is the setup itself.) */
      if (ch.has_last && !(value == ch.last) && held.contains(&ch) && !layer.bones.empty()) {
        value = ch.last;
        put_back = true;
      }
      return;
    }
    if (held.contains(&ch)) {
      value = ch.last;
      put_back = true;
      return;
    }
    auto by = value - ch.last;
    /* What an action adds is from the setup, which goes along: by as much more as keeps it where it was put. */
    if (const float keep = 1.0f + ch.action_slope.slope;
        ch.action_slope.known && ch.action_played.on && keep > 0.05f && keep < 0.999f)
    {
      ch.from_action_bones += by * (1.0f - 1.0f / keep);
      by = by * (1.0f / keep);
    }
    ch.action_slope = {};
    const auto was = value - ch.from_action_bones - ch.fix_between - by;
    const auto moved_one = [&](float key, float from, float change, bool opacity) {
      const float to = std::fabs(from) > 1e-4f ? key * ((from + change) / from) : key + change;
      return opacity ? std::clamp(to, 0.0f, 1.0f) : to;
    };
    const bool times = by_times.contains(&ch);
    [[maybe_unused]] const bool opacity = static_cast<const void *>(&ch) == &layer.opacity_keys;
    using T = std::decay_t<decltype(value)>;
    const auto moved = [&](const T &key) -> T {
      if (!times) {
        return key + by;
      }
      if constexpr (std::is_same_v<T, float>) {
        return moved_one(key, was, by, opacity);
      }
      else {
        return float2(moved_one(key.x, was.x, by.x, false), moved_one(key.y, was.y, by.y, false));
      }
    };
    for (auto &key : ch.keys) {
      key.value = moved(key.value);
      if (key.posed) {
        key.rest = moved(key.rest);
      }
    }
    ch.last = value;
  });
  return put_back;
}

void animation_record(Document &doc)
{
  OANIM_PROFILE("animation_record");
  const SetupKeysPlain setup_plain(!doc.action.empty());
  const int way_was = edited_action_way(doc);
  joint_patches_tidy(doc);
  /* Switches linked by name: new same-named switches join, renames reach partners. */
  for (const std::string &text : switch_links_update(doc)) {
    report(ReportType::Info, text);
  }
  if (doc.evaluated_frame == FRAME_NONE) {
    /* Nothing evaluated yet: the plain values are where everything starts. */
    animation_evaluate(doc, doc.frame_current);
    return;
  }
  /* A driven value is the driver's: an edit to it isn't kept (nor keyed). Worked out for the frame
   * being recorded, not the one being gone to (frame 0 would otherwise take another frame's pose
   * as the setup). */
  {
    const int now = doc.frame_current;
    doc.frame_current = doc.evaluated_frame;
    drivers_evaluate(doc);
    doc.frame_current = now;
  }
  /* An edit not yet recorded on an unkeyed value the actions move, and no refresh since it: what they do as its setup
   * changes (Channel::ActionSlope) is worked out now, for it to land where it was put. */
  if (doc.evaluated_frame != 0) {
    bool unknown = false;
    const bool keyed_too = doc.edit_frame_zero && !document_edits_drawing(doc) && frame_number(doc.evaluated_frame) != 0;
    layers_for_each_channel_if(doc.layers, action_bones_added, [&](auto &ch, auto &value) {
      unknown = unknown || ((!ch.animated() || keyed_too) && !ch.constant && ch.has_last && ch.action_played.on &&
                            !ch.action_slope.known && !(value == ch.last));
    });
    if (unknown) {
      const int now = doc.frame_current;
      doc.frame_current = doc.evaluated_frame;
      animation_refresh_action_bones(doc);
      doc.frame_current = now;
    }
  }
  const int frame = doc.evaluated_frame;
  /* (In Edit Drawing only drawings rest as they are changed; what moves the layers is keyed as in Pose.) */
  const bool into_setup = doc.edit_frame_zero && !document_edits_drawing(doc) && frame_number(frame) != 0;
  const bool auto_key = doc.auto_key && !into_setup;
  /* New points get their weights, so they follow the bones like their neighbours. */
  document_weight_new_points(doc, false, still_skipped);
  /* Every layer, children too: the passes below work on each on its own, over the CPU's cores (a big document has
   * thousands). */
  std::vector<Layer *> flat;
  const auto gather = [&](auto &&self, std::vector<Layer> &layers) -> void {
    for (Layer &layer : layers) {
      if (still_skipped(layer)) {
        continue;
      }
      flat.push_back(&layer);
      self(self, layer.children);
    }
  };
  gather(gather, doc.layers);
  /* New points get their handles now, from the setup pose, before anything counts as an edit. */
  parallel_for(flat.size(), 16, [&](size_t begin, size_t end) {
    for (size_t i = begin; i < end; i++) {
      if (!flat[i]->is_reference()) {
        drawing_init_handles(flat[i]->drawing);
      }
    }
  });
  /* Every point and shape has its id; edits on references become their overrides (their offsets are
   * then keyed below like any edit). */
  const auto ids = [](auto &&self, std::vector<Layer> &layers) -> void {
    for (Layer &layer : layers) {
      if (still_skipped(layer)) {
        continue;
      }
      if (!layer.is_reference()) {
        drawing_ensure_ids(layer.drawing);
      }
      self(self, layer.children);
    }
  };
  ids(ids, doc.layers);
  references_capture(doc);
  references_taken_keep(doc);
  if (frame != 0 && !doc.frames_held) {
    std::string flat_name;
    for (Layer *layer : flat) {
      const bool any_moved = into_setup || (doc.edit_frame_zero && layer->frame_by_frame);
      if (flat_edits_put_back(doc, *layer, !any_moved)) {
        flat_name = layer->name;
      }
    }
    if (!flat_name.empty()) {
      report_banner(ReportType::Warning, squashed_flat_text(doc, flat_name));
    }
  }
  /* Points added to an animated curve take their neighbours' motion. Frame 0 is the setup pose:
   * bones, points and handles moved there move their setup, and every pose with it. */
  parallel_for(flat.size(), 16, [&](size_t begin, size_t end) {
    for (size_t i = begin; i < end; i++) {
      Layer &layer = *flat[i];
      if (layer.frame_by_frame) {
        /* A drawing rests as it is, whatever frame it is changed on. */
        drawing_take_setup(layer.drawing);
      }
      else if (!layer.is_reference()) {
        drawing_new_points_follow(layer.drawing, frame);
      }
      if (frame == 0) {
        for (Bone &bone : layer.bones) {
          bone_take_setup(bone);
        }
        if (!layer.is_reference()) {
          drawing_take_setup(layer.drawing);
        }
      }
    }
  });
  if (frame != 0 && !doc.edit_frame_zero && !doc.frames_held) {
    std::atomic<bool> held = false;
    parallel_for(flat.size(), 16, [&](size_t begin, size_t end) {
      for (size_t i = begin; i < end; i++) {
        if (flat[i]->frame_by_frame && frames_pose_hold(*flat[i])) {
          /* (Its rest too, taken above from where it was moved to: else it reads as changed.) */
          drawing_take_setup(flat[i]->drawing);
          held = true;
        }
      }
    });
    if (held) {
      report_banner(ReportType::Warning, "Pose moves the layer, not its drawings: switch to Edit (`) to change the drawing");
    }
  }
  if (into_setup) {
    std::atomic<bool> put_back = false;
    parallel_for(flat.size(), 16, [&](size_t begin, size_t end) {
      for (size_t i = begin; i < end; i++) {
        if (edits_into_frame_zero(*flat[i])) {
          put_back = true;
        }
      }
    });
    if (put_back) {
      report_banner(ReportType::Warning, std::string(document_edit_mode_name(doc)) + " changes the artwork: press ` for Pose to move bones");
    }
  }
  const bool replace = doc.auto_key_mode == AutoKeyMode::Replace;
  /* Auto-Freeze Keys: a channel keyed holds at its layer's poses either side first (hold_poses_around). Not in
   * Replace, which adds no keys, nor on the setup frame. */
  const bool freezing = auto_key && doc.auto_freeze_keys && !replace && frame != 0;
  /* A media or text layer with Don't Auto Key on is changed but never auto-keyed. Each layer's channels on their
   * own. */
  /* Which layers this keyed. */
  std::vector<char> keyed_here(flat.size(), 0), unkeyed(flat.size(), 0);
  /* While an action is edited, layers outside its bone layer aren't keyed (their keys are the mainline's), and off the
   * setup frame an edit to one isn't kept either: they hold their setup there (evaluate_layers), and kept unkeyed it
   * would change that setup on every frame. It is put back, and the status bar says why. */
  std::vector<char> keyable(flat.size(), 1);
  std::vector<char> put_back(flat.size(), 0);
  if (!doc.action.empty()) {
    std::set<const Layer *> inside;
    const auto walk = [&](auto &&self, const Layer &l) -> void {
      inside.insert(&l);
      for (const Layer &child : l.children) {
        self(self, child);
      }
    };
    if (const Layer *owner = layer_find(doc, doc.action_layer)) {
      walk(walk, *owner);
    }
    for (size_t i = 0; i < flat.size(); i++) {
      keyable[i] = inside.contains(flat[i]);
    }
  }
  /* In a Replace fix, what shows on the other poses is more than its keys give (Channel::fix_between). */
  const std::shared_ptr<FixMains> mains = auto_key ? fix_mains_edited(doc) : nullptr;
  std::optional<IKPosesKeep> ik_poses;
  /* By layer: the poses of the bone layers around it that its bones hang from, where the edit is of those. What it does to the
   * bones inside (one kept in place as its parent moves) is held at them as at the poses of their own layer. */
  std::vector<std::set<int>> around(flat.size());
  if (freezing) {
    ik_poses.emplace(doc, flat, [&](size_t i) { return keyable[i] != 0; });
    for (size_t i = 0; i < flat.size(); i++) {
      if (!flat[i]->bones.empty() && keyable[i]) {
        around[i] = poses_around(doc, *flat[i]);
      }
    }
  }
  /* On Path in a bone layer inside another: what is held at its poses reads the bones around it, so after those. */
  std::vector<char> later(flat.size(), 0);
  for (size_t i = 0; freezing && i < flat.size(); i++) {
    later[i] = std::any_of(flat[i]->bones.begin(), flat[i]->bones.end(),
                           [](const Bone &b) { return channel_on_path(b.position_keys); });
  }
  const auto record_layers = [&](size_t begin, size_t end, bool after) {
    for (size_t i = begin; i < end; i++) {
      if ((later[i] != 0) != after) {
        continue;
      }
      Layer &layer = *flat[i];
      const bool keys = auto_key && !(layer.is_media() && layer.media.no_auto_key) &&
                        !(layer.is_text() && layer.text.no_auto_key) && keyable[i];
      /* The layer's poses, worked out once something on it is keyed (most layers have no edit). Keys put on the
       * frame meanwhile don't change which poses lie either side of it. */
      BonePoses poses;
      std::vector<int> poses_with_around;
      bool poses_known = false;
      if (keyable[i] || frame == 0) {
        colors_edited_whole(layer);
      }
      layer_for_each_channel(layer, [&](auto &ch, auto &value) {
        if (!keyable[i] && frame != 0 && ch.has_last && !(value == ch.last)) {
          value = ch.last;
          put_back[i] = 1;
        }
        const bool keyed = record_with(ch, value, frame, keys, replace, [&]() -> const std::vector<int> * {
          if (!freezing) {
            return nullptr;
          }
          const Bone *bone = layer.bones.empty() ? nullptr : channel_bone(layer, &ch);
          if (!poses_known) {
            bone_poses_make(layer, poses);
            poses_known = true;
          }
          if (bone && !around[i].empty()) {
            const std::vector<int> &own = bone_poses_of(poses, *bone);
            std::set<int> with = around[i];
            with.insert(own.begin(), own.end());
            poses_with_around.assign(with.begin(), with.end());
            return &poses_with_around;
          }
          return bone ? &bone_poses_of(poses, *bone) : &poses.all;
        }, [&](int f) {
          const Bone *bone = channel_bone(layer, &ch);
          return bone ? bone_actions_move_at(doc, layer, size_t(bone - layer.bones.data()), frame_played(f)) : float2{0.0f, 0.0f};
        }, &unkeyed[i], mains.get());
        keyed_here[i] = keyed_here[i] || keyed;
      });
      layer_each_keyed_color(layer, [&](ColorKeys &colour_keys, Color &color) { color_keys_level(colour_keys, color, frame); });
      for (Shape &shape : layer.drawing.shapes) {
        if (!shape.colors_seen.known || frame == 0) {
          shape.colors_seen = {shape.style.fill, shape.style.line, true};
        }
      }
    }
  };
  parallel_for(flat.size(), 16, [&](size_t begin, size_t end) { record_layers(begin, end, false); });
  record_layers(0, flat.size(), true);
  if (ik_poses) {
    ik_poses->after(doc, frame);
  }
  g_unkeyed_edit = g_unkeyed_edit || std::find(unkeyed.begin(), unkeyed.end(), 1) != unkeyed.end();
  {
    std::string names;
    int count = 0;
    for (size_t i = 0; i < flat.size(); i++) {
      if (put_back[i]) {
        names += (count++ ? ", " : "") + flat[i]->name;
      }
    }
    if (count > 0) {
      action_outside_report(doc, names, count);
    }
  }
  /* A width can't go below 0 in the setup. Unkeyed, an edit off the setup frame goes into the setup the actions add to
   * (record_with), so a point made thinner than they make it there would need a setup width under 0, which frame 0
   * would show and no file keeps: its setup is held at 0, and the status bar says to key it to go thinner there. */
  int floored = 0;
  if (frame != 0) {
    for (Layer *layer : flat) {
      if (layer->type != LayerType::Vector || layer->is_reference()) {
        continue;
      }
      for (MeshPoint &p : layer->drawing.points) {
        Channel<float> &ch = p.radius_keys;
        if (ch.has_last && !ch.animated() && p.radius - ch.from_action_bones < -1e-6f) {
          p.radius = ch.from_action_bones;
          ch.last = p.radius;
          floored++;
        }
      }
    }
    if (floored > 0) {
      report(ReportType::Warning, std::string(floored == 1 ? "A point's width" : "Points' widths") +
                                      " can't go below 0 in the setup: key it to go thinner here");
    }
  }
  /* Key Whole Drawing: a point keyed here keys every point here; turned on, the keys agree from then on (their
   * timing once). */
  std::vector<int> settled(flat.size(), 0);
  /* A frame deleted from one channel and taken from the rest by Key Whole Drawing, or keys it added either side of the frame
   * shown: the frame shown is
   * worked out again at the end, or it would show the keys gone until the playhead moved (and the step store it). */
  std::vector<char> keys_went(flat.size(), 0);
  /* Which action: two bone layers' actions can share a name. */
  const std::string action_key = doc.action.empty() ? std::string() :
                                                      std::to_string(doc.action_layer) + "/" + doc.action;
  parallel_for(flat.size(), 16, [&](size_t begin, size_t end) {
    for (size_t i = begin; i < end; i++) {
      Layer &layer = *flat[i];
      if (layer.frame_by_frame) {
        /* (A script's: its drawings have no keys, and a file opens so.) */
        layer.key_whole_drawing = false;
      }
      if (!layer.key_whole_drawing || layer.type != LayerType::Vector) {
        layer.key_whole_settled = false;
        continue;
      }
      bool went = false, put = false;
      const bool settle = !layer.key_whole_settled;
      BonePoses poses;
      const bool holds = freezing && keyed_here[i] && !settle;
      if (holds) {
        bone_poses_make(layer, poses);
      }
      settled[i] = drawing_key_whole(layer, settle, action_key, &went, frame, holds ? &poses.all : nullptr, &put, mains.get());
      if (settle) {
        settled[i] += drawing_key_whole_away(layer, doc.action);
      }
      /* Not over a pose here with no key of its own (Auto Keying off): a point just put into it is only there as it stands. */
      if (put && !settle) {
        layer_for_each_channel<false>(layer, [&](auto &ch, auto & /*value*/) { put = put && !ch.unkeyed_edit.on; });
      }
      keys_went[i] = went || put;
      layer.key_whole_settled = true;
    }
  });
  /* Keys given another timing change the frame shown between them: it is worked out again at the end too. */
  bool retimed = false;
  for (size_t i = 0; i < flat.size(); i++) {
    if (settled[i] > 0) {
      retimed = true;
      report(ReportType::Info, flat[i]->name + ": Key Whole Drawing gave " + std::to_string(settled[i]) +
                                   " keys the timing most of its points have on their frame");
    }
  }
  frame_drawings_adopt(doc, frame);
  frame_drawings_store(doc);
  frames_groups_mend(doc);
  simulation_in(doc);
  /* The scene's own (gravity and wind, the camera) are outside every bone layer: not keyed while an action is. */
  const bool scene_keys = auto_key && doc.action.empty();
  layer_for_each_channel(doc.simulation, [&](auto &ch, auto &value) { record(ch, value, frame, scene_keys, replace); });
  layer_for_each_channel(document_camera(doc),
                         [&](auto &ch, auto &value) { record(ch, value, frame, scene_keys, replace); });
  references_first_keys(doc);
  const bool keys_put = std::any_of(keyed_here.begin(), keyed_here.end(), [](char w) { return w != 0; });
  const bool keys_gone = std::any_of(keys_went.begin(), keys_went.end(), [](char w) { return w != 0; });
  /* In a fix that follows bones, which starts on frame 1: a channel first keyed later starts from its setup there, a
   * key of it, so what shows while it is edited is what plays. */
  bool starts = false;
  if (keys_put && frame > 1 && !doc.action.empty()) {
    if (Layer *owner = layer_find(doc, doc.action_layer); owner && bone_fix_find(*owner, doc.action)) {
      owner_for_each_channel(*owner, [&](auto &ch, auto & /*value*/) {
        if (!ch.animated() || ch.key_at(1)) {
          return;
        }
        const auto first = std::find_if(ch.keys.begin(), ch.keys.end(), [](const auto &k) { return k.frame >= 1; });
        if (first == ch.keys.end()) {
          return;
        }
        const auto setup = ch.evaluate(0);
        ch.set_key(1, setup);
        starts = true;
      });
    }
  }
  if (keys_gone || starts || retimed || floored > 0) {
    const bool was = std::exchange(t_unkeyed_kept, true);
    animation_evaluate(doc, frame);
    t_unkeyed_kept = was;
  }
  /* IK Ends' paths follow their chains' keys. */
  document_ik_paths_sync(doc);
  edited_action_way_report(doc, way_was);
}

/* The bone layer whose action is being edited, if it is still there (0: the mainline, or its owner gone). */
static uint64_t action_open_owner(const Document &doc)
{
  return doc.action.empty() || !layer_find(doc, doc.action_layer) ? 0 : doc.action_layer;
}

/* Every layer's channels evaluated on `frame`. Just after animation_record (`recorded`: every value is as the
 * edits left it, and recorded), a layer it would change nothing on is left as it is: no keys, nothing an action bone
 * action added, each channel's value its last recorded one. Most of a big rig's layers are like that, and
 * evaluating one turns its drawing's points into their changes from the setup pose and back. Bone layers always,
 * as evaluating also settles their bones. Otherwise every layer: evaluating also drops edits not recorded. */
/* `owner`: the bone layer whose action is being edited (0: the mainline). Layers outside it, around it too, hold their
 * setup pose (frame 0) while it is open, so only what the action moves moves (a bone group
 * beside the edited one played its mainline under it). `inside`: these layers are in it. */
static void evaluate_layers(std::vector<Layer> &layers, int frame, bool recorded,
                            std::unordered_set<const Layer *> *r_action_bones, uint64_t owner = 0,
                            bool inside = true)
{
  for (Layer &layer : layers) {
    const bool in = owner == 0 || inside || layer.id == owner;
    const int layer_frame = in ? frame : 0;
    if (recorded && still_skipped(layer)) {
      continue;
    }
    bool needed = !recorded || layer.is_bone_layer();
    bool actions = false;
    if (!needed || r_action_bones) {
      layer_for_each_channel<false>(layer, [&](auto &ch, auto &value) {
        needed = needed || ch.animated() || action_bones_added(ch) || !ch.has_last || !(ch.last == value);
        actions = actions || !ch.actions.empty();
      });
    }
    if (needed) {
      layer_for_each_channel(layer, [&](auto &ch, auto &value) { evaluate(ch, value, layer_frame); });
    }
    layer_colors_evaluated(layer);
    /* What action bone actions play into, found on the way (evaluating took off what they had added). */
    if (r_action_bones && actions) {
      r_action_bones->insert(&layer);
    }
    evaluate_layers(layer.children, frame, recorded, r_action_bones, owner, in);
  }
}

static void evaluate_frame(Document &doc, int frame, bool recorded);

void animation_evaluate(Document &doc, int frame)
{
  OANIM_PROFILE("animation_evaluate");
  evaluate_frame(doc, frame, false);
}

void animation_evaluate_kept(Document &doc)
{
  t_unkeyed_kept = doc.evaluated_frame == doc.frame_current;
  animation_evaluate(doc, doc.frame_current);
  t_unkeyed_kept = false;
}

void animation_unkeyed_take(Document &doc, const Document &before)
{
  if (doc.frame_current != before.frame_current || doc.action != before.action) {
    return;
  }
  bool any = false;
  for (const Layer *was : document_layers_flat(before)) {
    Layer *layer = layer_find(doc, was->id);
    if (!layer) {
      continue;
    }
    /* (Both walk their channels in the same order while they have the same ones.) */
    std::vector<std::pair<const void *, const void *>> had;
    size_t edits = 0, count = 0;
    layer_for_each_channel<false>(const_cast<Layer &>(*was), [&](auto &ch, auto &value) {
      had.push_back({&ch, &value});
      edits += ch.unkeyed_edit.on;
    });
    if (edits == 0) {
      continue;
    }
    layer_for_each_channel<false>(*layer, [&](auto & /*ch*/, auto & /*value*/) { count++; });
    if (count != had.size()) {
      continue;
    }
    size_t i = 0;
    layer_for_each_channel<false>(*layer, [&](auto &ch, auto &value) {
      const auto &[was_ch, was_value] = had[i++];
      const auto &old = *static_cast<const std::decay_t<decltype(ch)> *>(was_ch);
      if (old.unkeyed_edit.on && old.keys == ch.keys) {
        value = *static_cast<const std::decay_t<decltype(value)> *>(was_value);
        any = true;
      }
    });
    std::for_each(layer->bones.begin(), layer->bones.end(), bone_values_from_changes);
  }
  if (any) {
    animation_record(doc);
    animation_evaluate_kept(doc);
  }
}

/* A bone posed after action bone actions are played (Follow Point, Limit to Shape, Look At, an outer parent): what
 * those actions read may change once it is. */
static bool posed_after_action_bones(const Document &doc)
{
  for (const Layer *flat : document_layers_flat(doc)) {
    if (!flat->is_bone_layer()) {
      continue;
    }
    for (const Bone &b : flat->bones) {
      if (b.outer_bone != 0) {
        return true;
      }
      for (const BoneConstraint &c : b.constraints) {
        if (c.type == BoneConstraintType::FollowPoint || c.type == BoneConstraintType::LimitShape ||
            c.type == BoneConstraintType::LookAt)
        {
          return true;
        }
      }
    }
  }
  return false;
}

static uint64_t action_bone_inputs(const Document &doc);

/* The bones hung from, following or kept in what another moves settled, then action bone actions played again from where
 * the bones posed after them went, until what those read stops changing (see evaluate_frame). */
static void action_bones_settle(Document &doc)
{
  bones_settle(doc);
  if (!doc.action_bones_applied || !posed_after_action_bones(doc)) {
    return;
  }
  for (int round = 0; round < 4; round++) {
    const uint64_t read = bones_placed_from(doc);
    const uint64_t played = doc.drivers.empty() ? 0 : action_bone_inputs(doc);
    animation_refresh_action_bones(doc);
    /* Drivers have the last word on what an action moves too, and may turn a bone that plays one. */
    const bool driven = drivers_evaluate(doc);
    bone_outer_parents_update(doc);
    follow_points_update(doc);
    shape_limits_update(doc);
    bones_settle(doc);
    if (bones_placed_from(doc) == read && (!driven || action_bone_inputs(doc) == played)) {
      break;
    }
  }
}

/* Drivers on top of keys and action bone actions. A driven action bone plays its action bone action, and drivers reading
 * what that moves see it. */
static void drivers_play(Document &doc)
{
  if (drivers_evaluate(doc)) {
    animation_refresh_action_bones(doc);
    drivers_evaluate(doc);
  }
}

/* Drivers that read a live copy, played again now it shows its original as that is (they were played on what it showed on
 * the frame before), and the copies of what those drive made again: until none that is read changes, as one can be read
 * through another. Each round settles one more of them, so there are never more rounds than copies read (in a circle,
 * which never settles, no more either). */
static void drivers_of_references_play(Document &doc)
{
  std::vector<DriverRef> read;
  std::set<uint64_t> copies;
  for (const Driver &d : doc.drivers) {
    for (const DriverVar &v : d.vars) {
      const Layer *layer = v.source.layer != 0 ? layer_find(doc, v.source.layer) : nullptr;
      if (layer && layer->is_reference()) {
        read.push_back(v.source);
        copies.insert(layer->id);
      }
    }
  }
  const auto shown = [&] {
    std::vector<float> values(read.size());
    for (size_t i = 0; i < read.size(); i++) {
      driver_ref_read(doc, read[i], &values[i]);
    }
    return values;
  };
  std::vector<float> was = copies.size() > 1 ? shown() : std::vector<float>();
  for (size_t round = 0; round < copies.size(); round++) {
    drivers_play(doc);
    references_driven_looks(doc);
    references_build(doc);
    if (round + 1 == copies.size()) {
      break;
    }
    std::vector<float> now = shown();
    if (now == was) {
      break;
    }
    was = std::move(now);
  }
}

static thread_local bool t_values_only = false;

AnimationValuesOnly::AnimationValuesOnly() : was(t_values_only)
{
  t_values_only = true;
}

AnimationValuesOnly::~AnimationValuesOnly()
{
  t_values_only = was;
}

static void bone_layers_posed_on(std::vector<Layer> &layers, int frame)
{
  for (Layer &layer : layers) {
    if (layer.is_bone_layer()) {
      layer.pose_frame = frame;
    }
    bone_layers_posed_on(layer.children, frame);
  }
}

static void evaluate_frame(Document &doc, int frame, bool recorded)
{
  /* The frame its bone layers are posed on, before anything below is placed by their bones: a pinned IK End and a Copy
   * constraint's Delay go by it, and a bone group hung from them, a driver or an action bone reads them (it showed them on
   * the frame before, until the next update). */
  bone_layers_posed_on(doc.layers, frame);
  std::unordered_set<const Layer *> action_bone_layers;
  {
    OANIM_PROFILE("eval_layers");
    evaluate_layers(doc.layers, frame, recorded, recorded ? &action_bone_layers : nullptr, action_open_owner(doc),
                    false);
  }
  if (frame == 0) {
    controllers_rest(doc);
  }
  simulation_in(doc);
  layer_for_each_channel(doc.simulation, [&](auto &ch, auto &value) { evaluate(ch, value, frame); });
  simulation_out(doc);
  /* The camera is outside every bone layer: it holds its setup while an action is open, as the layers outside do. */
  const int camera_frame = action_open_owner(doc) != 0 ? 0 : frame;
  layer_for_each_channel(document_camera(doc), [&](auto &ch, auto &value) { evaluate(ch, value, camera_frame); });
  doc.action_bones_applied = false;
  g_action_bone_layers = recorded ? &action_bone_layers : nullptr;
  {
    OANIM_PROFILE("eval_action_bones");
    apply_action_bone_actions(doc, frame);
  }
  g_action_bone_layers = nullptr;
  /* From here on the document is on the frame worked out, which isn't always the one shown (an action opened swaps its
   * keys in on the setup frame): the action bones a driver moves were played for the frame shown, and what they added
   * there went into the setup. */
  const int shown = doc.frame_current;
  doc.frame_current = frame;
  /* Before references copy their originals. */
  drivers_play(doc);
  /* References show their originals as they now are, in the looks drivers give them now. */
  {
    OANIM_PROFILE("eval_references");
    references_driven_looks(doc);
    references_build(doc);
    drivers_of_references_play(doc);
  }
  /* Bone dynamics swing from the pose the keys and action bone actions give (and set each bone layer's
   * shown frame, for constraints' delays). */
  doc.evaluated_stepped = stepped_preview();
  if (t_values_only) {
    doc.frame_current = shown;
    doc.evaluated_frame = frame;
    return;
  }
  OANIM_PROFILE("eval_after");
  bone_outer_parents_update(doc);
  dynamics_update(doc);
  /* Follow Point and Limit to Shape read what's drawn now, dynamics included. */
  follow_points_update(doc);
  shape_limits_update(doc);
  /* What hangs from a bone those moved goes with it, at once: an export works each frame out only this once.
   *
   * Action bone actions played from bones those then move (a rig whose drawing moves the bone that poses it) are
   * worked out again from where the bones went: else the frame showed what they read on the frame shown before. Until
   * what they read stops changing, as a chain needs (a head turn moves the eye a pupil's knob looks inside, and the
   * knob plays the pupil's actions): once more only, the frame would still show some of the frame before. A few
   * rounds at most, for a rig whose drawing moves the very bone that poses it, which may never settle. */
  action_bones_settle(doc);
  doc.frame_current = shown;
  doc.evaluated_frame = frame;
}

bool animation_inputs_only(Document &doc)
{
  bool taken_in = true;
  const auto plain = [](auto &ch, auto &value) {
    using T = std::decay_t<decltype(value)>;
    if (ch.animated()) {
      value = T{};
    }
    else {
      value -= ch.from_action_bones;
    }
    ch.from_action_bones = T{};
    ch.fix_between = T{};
    ch.last = T{};
    ch.has_last = false;
    ch.action_bone_live = false;
    ch.action_played = {};
  };
  const auto one = [&](Layer &l) {
    for (const Bone &b : l.bones) {
      taken_in = taken_in && b.position == bone_position_from_transform(b, b.transform) &&
                 b.angle == b.setup_angle + b.turn;
    }
    for (const MeshPoint &p : l.drawing.points) {
      taken_in = taken_in && p.pos == p.setup_pos + p.transform;
    }
    for (const Curve &c : l.drawing.curves) {
      for (const CurvePoint &cp : c.points) {
        taken_in = taken_in && cp.handle_in == handle_from_change(cp.setup_in, cp.change_in, true) &&
                   cp.handle_out == handle_from_change(cp.setup_out, cp.change_out, false);
      }
    }
    layer_for_each_channel<false>(l, plain);
    if (l.visible_keys.animated()) {
      l.visible = true;
    }
    /* Set for the frame shown whenever one is worked out (dynamics_update). */
    l.pose_frame = 0;
    l.dynamics_now.clear();
    for (Bone &b : l.bones) {
      b.position = {};
      b.angle = 0.0f;
      b.outer_pose = Transform2D();
      b.controller_knob_pull_now = {};
      b.controller_knob_gives = {};
      b.controller_frames_to_keys = Transform2D();
      for (BoneConstraint &c : b.constraints) {
        c.look_reach = {};
        c.shape_region.clear();
        c.shape_footprint.clear();
        c.shape_error.clear();
        c.follow_offset = {};
        c.follow_now = c.follow_now2 = c.follow_now3 = {};
        c.follow_error.clear();
        c.follow_turn = 0.0f;
        c.follow_stretch = 1.0f;
        c.follow_shape = Transform2D();
      }
    }
    for (MeshPoint &p : l.drawing.points) {
      p.pos = {};
    }
    for (Curve &c : l.drawing.curves) {
      for (CurvePoint &cp : c.points) {
        cp.handle_in = cp.handle_out = {};
      }
    }
  };
  const auto all = [&](auto &&self, std::vector<Layer> &layers) -> void {
    for (Layer &l : layers) {
      one(l);
      self(self, l.children);
    }
  };
  all(all, doc.layers);
  one(doc.simulation);
  one(document_camera(doc));
  /* The frame shown is not one: each frame is worked out on its own. */
  doc.frame_current = 0;
  doc.evaluated_frame = FRAME_NONE;
  doc.action_bones_applied = false;
  return taken_in;
}

void layer_actions_rename(Layer &layer, const std::function<std::optional<std::string>(const std::string &)> &rename)
{
  layer_for_each_channel<false>(layer, [&](auto &ch, auto & /*value*/) {
    if (ch.actions.empty() && ch.action_setup.empty()) {
      return;
    }
    std::remove_reference_t<decltype(ch.actions)> actions;
    for (auto &[name, keys] : ch.actions.writable()) {
      if (const std::optional<std::string> to = rename(name)) {
        actions[*to] = std::move(keys);
      }
    }
    ch.actions = std::move(actions);
    std::remove_reference_t<decltype(ch.action_setup)> setup;
    for (auto &[name, key] : ch.action_setup.writable()) {
      if (const std::optional<std::string> to = rename(name)) {
        setup[*to] = std::move(key);
      }
    }
    ch.action_setup = std::move(setup);
  });
}

void layer_strip_keys(Layer &layer, bool from_now, bool keep_actions)
{
  layer_for_each_channel(layer, [&](auto &ch, auto &value) {
    using T = std::decay_t<decltype(value)>;
    value -= ch.from_action_bones;
    if (ch.animated() && !from_now) {
      value = ch.evaluate(0);
    }
    ch.keys.clear();
    if (!keep_actions) {
      ch.actions.clear();
    }
    ch.from_action_bones = T{};
    ch.fix_between = T{};
    ch.action_bone_live = false;
    ch.action_played = {};
    ch.last = value;
    ch.has_last = true;
  });
  for (Shape &shape : layer.drawing.shapes) {
    shape_each_color(shape, [](ColorKeys &keys, Color &color, bool /*fill*/) {
      color = keys.made() ? color_in_range(color) : color;
      for (size_t i = 0; i < COLOR_PARTS && keys.made(); i++) {
        keys[i].last = color_part(color, i);
      }
    });
  }
  if (from_now) {
    /* The pose now becomes the setup: the points' changes from it are 0, and recording must see
     * that as how they were, not as an edit. */
    drawing_take_setup(layer.drawing);
    layer_for_each_channel(layer, [](auto &ch, auto &value) {
      ch.last = value;
      ch.has_last = true;
    });
  }
  for (Layer &child : layer.children) {
    layer_strip_keys(child, from_now, keep_actions);
  }
}

void bone_strip_keys(Bone &bone)
{
  /* As layer_strip_keys: each channel at its setup value (frame 0), with no keys on any timeline. */
  const auto strip = [](auto &ch, auto &value) {
    using T = std::decay_t<decltype(value)>;
    value -= ch.from_action_bones;
    if (ch.animated()) {
      value = ch.evaluate(0);
    }
    ch.keys.clear();
    ch.actions.clear();
    ch.action_setup.clear();
    ch.from_action_bones = T{};
    ch.fix_between = T{};
    ch.action_bone_live = false;
    ch.action_played = {};
    ch.last = value;
    ch.has_last = true;
  };
  bone_changes_from_values(bone);
  strip(bone.position_keys, bone.transform);
  strip(bone.angle_keys, bone.turn);
  bone_values_from_changes(bone);
  bone_other_channels(bone, strip);
}

static void layers_walk_in_range(std::vector<Layer> &layers)
{
  for (Layer &layer : layers) {
    setups_in_range(layer);
    layers_walk_in_range(layer.children);
  }
}

void animation_strip_action_bones(Document &doc)
{
  frame_drawings_store(doc);
  frame_drawings_clear_action(doc.layers);
  colors_edited_whole(doc.layers);
  layers_for_each_channel_if(doc.layers, action_bones_added, [&](auto &ch, auto &value) {
    if (ch.keyed_by_hand && ch.has_last && !(value == ch.last)) {
      unkeyed_edit_lands(ch, value);
    }
    value -= ch.from_action_bones + ch.fix_between;
    ch.last -= ch.from_action_bones + ch.fix_between;
    ch.from_action_bones = {};
    ch.fix_between = {};
    ch.action_bone_live = false;
    ch.action_played = {};
    ch.action_slope = {};
  });
  layers_walk_in_range(doc.layers);
  doc.action_bones_applied = false;
}

static uint64_t g_frame_changes = 0;

/* What action bone actions are worked out from, as one number: the frame, the timeline being edited, each layer as it
 * is (its revision: an edit the app can't follow touches every layer), the action bones' angles and what moves the
 * controllers' knobs. */
static uint64_t action_bone_inputs(const Document &doc)
{
  uint64_t h = 0xcbf29ce484222325ull;
  const auto mix = [&](uint64_t v) { h = (h ^ v) * 0x100000001b3ull; };
  mix(uint64_t(reinterpret_cast<uintptr_t>(&doc)));
  mix(uint64_t(uint32_t(doc.frame_current)));
  mix(std::hash<std::string>()(doc.action));
  mix(doc.action_layer);
  mix(doc.action_bones_applied ? 1 : 2);
  const auto walk = [&](auto &&self, const std::vector<Layer> &layers) -> void {
    for (const Layer &layer : layers) {
      mix(layer.id);
      mix(layer.revision.value);
      if (layer.is_bone_layer()) {
        for (const std::string &name : layer.actions) {
          if (const Bone *b = action_bone_of(layer, name)) {
            for (const float v : {b->angle, b->turn, b->position.x, b->position.y, b->scale.x, b->scale.y}) {
              mix(uint64_t(std::bit_cast<uint32_t>(v)));
            }
          }
        }
        for (const ActionPlay &play : layer.action_plays) {
          mix(uint64_t(std::bit_cast<uint32_t>(play.frame)));
        }
        const auto mix_bone = [&](const Bone &b) {
          for (const float v : {b.position.x, b.position.y, b.angle, b.scale.x, b.scale.y, b.depth}) {
            mix(uint64_t(std::bit_cast<uint32_t>(v)));
          }
        };
        for (const Bone &b : layer.bones) {
          if (bone_is_controller(b)) {
            mix(uint64_t(std::bit_cast<uint32_t>(b.position.x)));
            mix(uint64_t(std::bit_cast<uint32_t>(b.position.y)));
            /* What moves its knob: its constraints' targets and the bones they hang from (a look target moved by
             * the Bone panel's fields moves the knob as surely as a knob dragged). */
            for (const BoneConstraint &c : b.constraints) {
              int guard = 0;
              for (const Bone *t = c.target ? bone_find(layer, c.target) : nullptr; t && guard++ < 64;
                   t = t->parent ? bone_find(layer, t->parent) : nullptr)
              {
                mix_bone(*t);
              }
            }
          }
        }
      }
      self(self, layer.children);
    }
  };
  walk(walk, doc.layers);
  return h;
}

void shown_layer_settle(const Document &copy, Layer &layer)
{
  if (!layer.frame_by_frame) {
    drawing_new_points_follow(layer.drawing, copy.frame_current);
  }
  if (layer.frame_by_frame || copy.frame_current == 0) {
    drawing_take_setup(layer.drawing);
  }
  layer_touch(layer);
}

void animation_sync(Document &doc)
{
  OANIM_PROFILE("animation_sync");
  if (doc.evaluated_frame == doc.frame_current) {
    /* Same frame, but bones may have turned: action bone actions and dynamics follow at once (and a
     * setting whose keys just went shows its value). Not when nothing they are worked out from has
     * changed since: on a big rig that is most of what an idle frame costs. */
    const uint64_t settled = bones_placed_from(doc);
    simulation_in(doc);
    /* (Of the last two documents: the open one, and the copy a stroke is shown on as it is drawn.) */
    static uint64_t refreshed = 0, refreshed_before = 0;
    if (g_drag_doc == &doc) {
      /* A bone drag works them out itself, every update. */
      refreshed = refreshed_before = 0;
    }
    else if (const uint64_t inputs = action_bone_inputs(doc); inputs == refreshed_before) {
      std::swap(refreshed, refreshed_before);
    }
    else if (inputs != refreshed) {
      animation_refresh_action_bones(doc);
      refreshed_before = refreshed;
      refreshed = action_bone_inputs(doc);
    }
    /* Drivers follow what they read at once (a bone turned on this frame), and action bone actions what
     * they pose. */
    drivers_play(doc);
    /* Switches follow children added, removed or picked at once. */
    switches_resolve(doc, doc.frame_current);
    frame_drawings_show(doc);
    /* References follow edits to their originals at once, and edits to them become theirs. */
    references_capture(doc);
    drivers_of_references_play(doc);
    bone_outer_parents_update(doc);
    dynamics_update(doc);
    follow_points_update(doc);
    shape_limits_update(doc);
    /* What hangs from, follows or is kept in what an edit moved, and the springs moved from under it, at once, as a frame
     * gone to is settled. (Where nothing went anywhere else, the frame is as it was settled then.) */
    if (bones_placed_from(doc) != settled) {
      action_bones_settle(doc);
    }
    return;
  }
  const bool recorded = doc.evaluated_frame != FRAME_NONE;
  if (recorded) {
    animation_record(doc);
    g_frame_changes++;
  }
  evaluate_frame(doc, doc.frame_current, recorded);
}

void animation_sync_playing(Document &doc, uint64_t edits)
{
  OANIM_PROFILE("animation_sync_playing");
  if (doc.evaluated_frame == doc.frame_current) {
    animation_sync(doc);
    return;
  }
  const auto stamp_now = [&]() {
    uint64_t h = 0xcbf29ce484222325ull;
    for (const uint64_t v : {uint64_t(reinterpret_cast<uintptr_t>(&doc)), edits, channel_keys_generation()}) {
      h = (h ^ v) * 0x100000001b3ull;
    }
    return h;
  };
  const bool kept = g_still.valid && g_still.doc == &doc && g_still.stamp == stamp_now();
  g_still_skip = kept ? &g_still.ids : nullptr;
  animation_sync(doc);
  g_still_skip = nullptr;
  if (!kept) {
    /* Just evaluated in full: which hidden drawings are still, as of now. */
    g_still.ids.clear();
    find_still_drawings(doc, g_still.ids);
    g_still.doc = &doc;
    g_still.stamp = stamp_now();
    g_still.valid = true;
  }
}

/* --- Recording while playing ------------------------------------------------------------------ */

namespace {

struct FollowedChannel {
  void *channel;
  void *value;
  const std::type_info *type;
};

template<typename Walk> std::vector<FollowedChannel> followed_channels(Walk &&walk)
{
  std::vector<FollowedChannel> refs;
  walk([&](auto &ch, auto &value) { refs.push_back({&ch, &value, &typeid(value)}); });
  return refs;
}

/* See animation_follow_playback. */
template<typename Walk> bool follow_playback(Walk &&start, Walk &&dragged, Walk &&now, std::vector<char> &held)
{
  const std::vector<FollowedChannel> s = followed_channels(start), d = followed_channels(dragged), n = followed_channels(now);
  if (s.size() != d.size() || s.size() != n.size()) {
    return false;
  }
  for (size_t i = 0; i < s.size(); i++) {
    if (*s[i].type != *d[i].type || *s[i].type != *n[i].type) {
      return false;
    }
  }
  if (held.size() != s.size()) {
    held.assign(s.size(), 0);
  }
  size_t i = 0;
  start([&](auto &ch, auto &value) {
    using C = std::remove_reference_t<decltype(ch)>;
    using V = std::remove_reference_t<decltype(value)>;
    const C &d_ch = *static_cast<const C *>(d[i].channel);
    const V &d_value = *static_cast<const V *>(d[i].value);
    const C &n_ch = *static_cast<const C *>(n[i].channel);
    const V &n_value = *static_cast<const V *>(n[i].value);
    /* Held by the drag: changed from what the frame just left had it at, now or before. */
    held[i] = held[i] || !d_ch.has_last || !(d_value == d_ch.last);
    ch = n_ch;
    if (!held[i]) {
      value = n_value;
    }
    i++;
  });
  return true;
}

}  // namespace

bool animation_follow_playback(Document &start, Document &dragged, Document &now, std::vector<char> &held)
{
  const auto walk = [](Document &doc) {
    return [&doc](auto &&f) {
      layers_for_each_channel(doc.layers, f);
      layer_for_each_channel(document_camera(doc), f);
    };
  };
  if (!follow_playback(walk(start), walk(dragged), walk(now), held)) {
    return false;
  }
  /* It is now on the new frame: an edit made from it (the drag confirmed) is that frame's, not the
   * one the drag began on. */
  start.frame_current = now.frame_current;
  start.evaluated_frame = now.evaluated_frame;
  start.action_bones_applied = now.action_bones_applied;
  return true;
}

bool animation_follow_playback(std::vector<Bone> &start, std::vector<Bone> &dragged, std::vector<Bone> &now,
                               std::vector<char> &held)
{
  /* Bone layers to walk, holding the bones for the while. */
  Layer s, d, n;
  s.bones = std::move(start);
  d.bones = std::move(dragged);
  n.bones = std::move(now);
  const auto walk = [](Layer &layer) { return [&layer](auto &&f) { layer_for_each_channel(layer, f); }; };
  const bool done = follow_playback(walk(s), walk(d), walk(n), held);
  start = std::move(s.bones);
  dragged = std::move(d.bones);
  now = std::move(n.bones);
  return done;
}

uint64_t animation_frame_changes()
{
  return g_frame_changes;
}

/* --- Actions ----------------------------------------------------------------------------------- */

Layer *action_owner(Document &doc, uint64_t layer_id)
{
  Layer *layer = layer_find(doc, layer_id);
  if (!layer) {
    return nullptr;
  }
  if (layer->is_bone_layer()) {
    return layer;
  }
  const Layer *armature = layer_armature(doc, layer_id);
  return armature ? layer_find(doc, armature->id) : nullptr;
}

std::vector<Layer *> action_owners(Document &doc, uint64_t layer_id)
{
  std::vector<Layer *> owners;
  for (Layer *owner = action_owner(doc, layer_id); owner;) {
    owners.push_back(owner);
    const Layer *around = layer_armature(doc, owner->id);
    owner = around ? layer_find(doc, around->id) : nullptr;
  }
  return owners;
}

/* Calls f(channel, value) for every channel of a bone layer and everything inside it. */
template<typename F> static void owner_for_each_channel(Layer &owner, F &&f)
{
  layer_for_each_channel(owner, f);
  layers_for_each_channel(owner.children, f);
}

/* As owner_for_each_channel, on the layers with keys in action `action` only (the rest have nothing to play). */
template<typename F> static void owner_for_each_channel_with(Layer &owner, const std::string &action, F &&f)
{
  const auto in_action = [&](const auto &ch) { return ch.actions.find(action) != ch.actions.end(); };
  bool any = false;
  layer_for_each_channel<false>(owner, [&](auto &ch, auto & /*value*/) { any = any || in_action(ch); });
  if (any) {
    layer_for_each_channel(owner, f);
  }
  layers_for_each_channel_if(owner.children, in_action, f);
}

/* Puts the timeline being edited away under `from` and brings out `to` ("" = mainline). */
template<typename T> static void swap_timeline(Channel<T> &ch, T &value, const std::string &from, const std::string &to)
{
  if (from == to) {
    return;
  }
  /* The setup pose as it is now (frame 0 of what's being edited). */
  const T setup = ch.animated() ? ch.evaluate(0) : value;
  std::vector<Key<T>> away = std::move(ch.keys);
  ch.keys.clear();
  const bool mainline_animated = from.empty() && !away.empty();
  if (!from.empty()) {
    /* An action keeps its keys after frame 0; frame 0 belongs to the setup pose, all but its path handles, which are
     * the action's own. */
    ch.action_setup.erase(from);
    if constexpr (std::is_same_v<T, float2>) {
      for (const Key<T> &k : away) {
        if (k.frame == 0 && k.path_handles != PathHandles::Auto) {
          ch.action_setup[from] = k;
        }
      }
    }
    /* A pose on its frame 0 is the action's own, kept (Key::posed). */
    std::erase_if(away, [](const Key<T> &k) { return k.frame == 0 && !k.posed; });
  }
  if (!away.empty()) {
    ch.actions[from] = std::move(away);
  }
  else {
    ch.actions.erase(from);
  }
  if (auto it = ch.actions.find(to); it != ch.actions.end()) {
    ch.keys = std::move(it->second);
    ch.actions.erase(it);
  }
  if (to.empty()) {
    /* Back on the mainline: setup edits made in the action land on its frame 0. */
    if (ch.animated()) {
      ch.set_key(0, setup);
    }
  }
  else if (ch.posed()) {
    ch.set_key(0, setup);
  }
  else if ((ch.animated() || mainline_animated) && !ch.key_at(0)) {
    /* An action starts from the setup pose: frame 0 shows the setup keys of everything animated,
     * as on the mainline. */
    Key<T> &k = channel_setup_key(ch, setup);
    if constexpr (std::is_same_v<T, float2>) {
      if (auto it = ch.action_setup.find(to); it != ch.action_setup.end()) {
        k.path_handles = it->second.path_handles;
        k.path_in = it->second.path_in;
        k.path_out = it->second.path_out;
      }
    }
  }
  if (!to.empty()) {
    ch.action_setup.erase(to);
  }
  value = setup;
}

void channel_timeline_swap(Channel<float> &ch, float &value, const std::string &from, const std::string &to)
{
  swap_timeline(ch, value, from, to);
}

void drawing_timeline_swap(VectorDrawing &drawing, const std::string &from, const std::string &to)
{
  Layer holder;
  holder.type = LayerType::Vector;
  holder.drawing = std::move(drawing);
  layer_for_each_channel(holder, [&](auto &ch, auto &value) { swap_timeline(ch, value, from, to); });
  drawing = std::move(holder.drawing);
}

static std::string bone_fix_unique(const Layer &owner, const std::string &base, const std::string &self = {});

void action_ik_ends_mark(Document &doc)
{
  Layer *owner = doc.action.empty() ? nullptr : layer_find(doc, doc.action_layer);
  if (!owner) {
    return;
  }
  const std::function<void(Layer &)> mark = [&](Layer &layer) {
    for (Bone &bone : layer.bones) {
      for (BoneConstraint &c : bone.constraints) {
        if (c.type == BoneConstraintType::IKEnd && !c.pin_keys.actions.contains("")) {
          c.pin_keys.actions[""] = {};
        }
      }
    }
    for (Layer &child : layer.children) {
      mark(child);
    }
  };
  mark(*owner);
}

bool document_set_action(Document &doc, uint64_t owner_id, const std::string &name)
{
  Layer *owner = name.empty() ? nullptr : layer_find(doc, owner_id);
  if (!name.empty() && (!owner || std::find(owner->actions.begin(), owner->actions.end(), name) == owner->actions.end()))
  {
    return false;
  }
  if (doc.action == name && (name.empty() || doc.action_layer == owner_id)) {
    return true;
  }
  const int frame = doc.frame_current;
  animation_record(doc);
  /* Swap on the setup pose, where action bone actions add nothing. */
  animation_evaluate(doc, 0);
  /* Leave the action being edited (back to the mainline), then go into the new one. */
  if (!doc.action.empty()) {
    if (Layer *from = layer_find(doc, doc.action_layer)) {
      const std::string from_name = doc.action;
      owner_for_each_channel(*from, [&](auto &ch, auto &value) { swap_timeline(ch, value, from_name, ""); });
    }
  }
  const uint64_t left_layer = doc.action_layer;
  const std::string left = doc.action;
  doc.action.clear();
  doc.action_layer = 0;
  /* A fix that follows bones, left: named after the actions playing where it now ends (unless renamed by hand). */
  if (Layer *from = left.empty() ? nullptr : layer_find(doc, left_layer)) {
    if (const BoneFix *fix = bone_fix_find(*from, left); fix && fix->auto_name && left != name) {
      const std::string renamed = bone_fix_unique(*from, bone_fix_name(*from, *fix), left);
      if (renamed != left) {
        document_action_rename(doc, left_layer, left, renamed);
      }
    }
  }
  if (owner) {
    owner_for_each_channel(*owner, [&](auto &ch, auto &value) { swap_timeline(ch, value, "", name); });
    doc.action = name;
    doc.action_layer = owner->id;
    action_ik_ends_mark(doc);
  }
  frames_groups_link(doc);
  animation_evaluate(doc, frame);
  return true;
}

void action_outside_report(const Document &doc, const std::string &names, int count)
{
  const Layer *owner = layer_find(doc, doc.action_layer);
  report_banner(ReportType::Warning,
                names + (count == 1 ? " isn't" : " aren't") + " in the action \"" + doc.action + "\"" +
                    (owner ? " (" + owner->name + "'s)" : std::string()) + ": edits to " + (count == 1 ? "it" : "them") +
                    " there aren't kept",
                "Edit it on the mainline, on frame 0, or in an action of a bone group it is in", "Not in this action");
}

bool layer_keys_refused(const Document &doc, const Layer &layer)
{
  if (doc.frame_current == 0 || layer_keys_editable(doc, layer.id)) {
    return false;
  }
  action_outside_report(doc, layer.name, 1);
  return true;
}

void action_leave_if_going(Document &doc, const std::vector<uint64_t> &going)
{
  if (!doc.action.empty() &&
      std::any_of(going.begin(), going.end(), [&](uint64_t id) { return layer_inside(doc, doc.action_layer, id); }))
  {
    document_set_action(doc, 0, "");
  }
}

bool layer_keys_editable(const Document &doc, uint64_t layer)
{
  return doc.action.empty() || layer_inside(doc, layer, doc.action_layer);
}

bool document_set_action_by_name(Document &doc, const std::string &name)
{
  if (name.empty()) {
    return document_set_action(doc, 0, "");
  }
  for (Layer *owner : action_owners(doc, doc.active_layer)) {
    if (std::find(owner->actions.begin(), owner->actions.end(), name) != owner->actions.end()) {
      return document_set_action(doc, owner->id, name);
    }
  }
  for (const Layer *layer : document_layers_flat(doc)) {
    if (layer->is_bone_layer() && std::find(layer->actions.begin(), layer->actions.end(), name) != layer->actions.end()) {
      return document_set_action(doc, layer->id, name);
    }
  }
  return false;
}

/* Calls f on a layer and every layer inside it. */
template<typename F> static void layer_and_inside(Layer &layer, F &&f)
{
  f(layer);
  for (Layer &child : layer.children) {
    layer_and_inside(child, f);
  }
}

std::shared_ptr<const Document> document_kept(const Document &doc)
{
  return std::make_shared<const Document>(doc);
}

void document_put_back(Document &doc, const Document &kept)
{
  doc = kept;
}

EditedAction edited_action_save(Document &doc)
{
  EditedAction saved;
  saved.name = doc.action;
  saved.owner = doc.action.empty() ? 0 : doc.action_layer;
  if (Layer *owner = saved.name.empty() ? nullptr : layer_find(doc, saved.owner)) {
    layer_and_inside(*owner, [&](Layer &l) {
      std::vector<std::shared_ptr<void>> &keys = saved.setup_keys[l.id];
      saved.kinds[l.id] = {int(l.type), l.frame_by_frame};
      layer_for_each_channel<false>(l, [&](auto &ch, auto & /*value*/) {
        using K = std::remove_cvref_t<decltype(ch.keys.front())>;
        const K *k = ch.key_at(0);
        keys.push_back(k ? std::make_shared<K>(*k) : nullptr);
      });
    });
  }
  return saved;
}

void edited_action_restore(Document &doc, const EditedAction &saved)
{
  if (doc.action != saved.name || (!saved.name.empty() && doc.action_layer != saved.owner)) {
    document_set_action(doc, saved.owner, saved.name);
  }
  Layer *owner = saved.name.empty() || doc.action != saved.name ? nullptr : layer_find(doc, saved.owner);
  if (!owner) {
    return;
  }
  layer_and_inside(*owner, [&](Layer &l) {
    /* Each layer that was inside it then, onto the same channels (nothing on the way adds or takes away its points or
     * bones); one moved in on the way has none kept. */
    const auto it = saved.setup_keys.find(l.id);
    if (it == saved.setup_keys.end() || saved.kinds.at(l.id) != std::pair{int(l.type), l.frame_by_frame}) {
      return;
    }
    size_t count = 0;
    layer_for_each_channel<false>(l, [&](auto & /*ch*/, auto & /*value*/) { count++; });
    if (count != it->second.size()) {
      return;
    }
    size_t i = 0;
    layer_for_each_channel<false>(l, [&](auto &ch, auto & /*value*/) {
      using K = std::remove_cvref_t<decltype(ch.keys.front())>;
      const std::shared_ptr<void> &kept = it->second[i++];
      if (!kept) {
        return;
      }
      const K &was = *static_cast<const K *>(kept.get());
      K *now = ch.key_at(0);
      /* (A pose comes back by itself, as the work left it: Keep Animation may have put another there.) */
      if (now && (now->posed || was.posed)) {
        return;
      }
      if (!now) {
        now = &ch.set_key(0, was.value);
      }
      *now = was;
    });
  });
}

bool document_action_delete(Document &doc, uint64_t owner_id, const std::string &name)
{
  Layer *owner = layer_find(doc, owner_id);
  if (!owner || name.empty() || std::find(owner->actions.begin(), owner->actions.end(), name) == owner->actions.end()) {
    return false;
  }
  if (doc.action == name && doc.action_layer == owner_id) {
    document_set_action(doc, 0, "");
  }
  std::erase(owner->actions, name);
  std::erase_if(owner->bone_fixes, [&](const BoneFix &f) { return f.name == name; });
  std::erase_if(owner->action_plays, [&](const ActionPlay &a) { return a.name == name; });
  for (Bone &bone : owner->bones) {
    for (std::string *held : bone_held_action_names(bone)) {
      *held = *held == name ? std::string() : *held;
    }
  }
  owner_for_each_channel(*owner, [&](auto &ch, auto & /*value*/) {
    ch.actions.erase(name);
    ch.action_setup.erase(name);
  });
  animation_evaluate(doc, doc.frame_current);
  return true;
}

const Layer *action_name_nested_owner(const Document &doc, const Layer &owner, const std::string &name)
{
  const auto has = [&](const Layer &l) {
    return l.id != owner.id && l.is_bone_layer() && std::find(l.actions.begin(), l.actions.end(), name) != l.actions.end();
  };
  for (const Layer *p = layer_parent(const_cast<Document &>(doc), owner.id); p;
       p = layer_parent(const_cast<Document &>(doc), p->id))
  {
    if (has(*p)) {
      return p;
    }
  }
  const auto inside = [&](auto &&self, const Layer &l) -> const Layer * {
    for (const Layer &c : l.children) {
      if (has(c)) {
        return &c;
      }
      if (const Layer *found = self(self, c)) {
        return found;
      }
    }
    return nullptr;
  };
  return inside(inside, owner);
}

bool action_names_clear_for_move(const Document &doc, const Layer &moved, uint64_t parent)
{
  std::vector<const Layer *> around;
  for (const Layer *p = parent ? layer_find(doc, parent) : nullptr; p;
       p = layer_parent(const_cast<Document &>(doc), p->id))
  {
    if (p->is_bone_layer() && !layer_inside(doc, p->id, moved.id)) {
      around.push_back(p);
    }
  }
  const auto check = [&](auto &&self, const Layer &l) -> bool {
    if (l.is_bone_layer()) {
      for (const std::string &name : l.actions) {
        for (const Layer *p : around) {
          if (std::find(p->actions.begin(), p->actions.end(), name) != p->actions.end()) {
            report_banner(ReportType::Warning,
                          l.name + " and " + p->name + " both have an action \"" + name + "\": inside it, their keys would mix",
                          "Rename one of them first", "Same action name");
            return false;
          }
        }
      }
    }
    for (const Layer &c : l.children) {
      if (!self(self, c)) {
        return false;
      }
    }
    return true;
  };
  return check(check, moved);
}

std::string document_action_new(Document &doc, uint64_t owner_id, const std::string &name)
{
  Layer *owner = layer_find(doc, owner_id);
  if (!owner || !owner->is_bone_layer()) {
    return {};
  }
  const std::string base = name.empty() ? "Action" : name;
  std::string unique = base;
  for (int i = 1; std::find(owner->actions.begin(), owner->actions.end(), unique) != owner->actions.end() ||
                  action_name_nested_owner(doc, *owner, unique);
       i++)
  {
    char suffix[16];
    std::snprintf(suffix, sizeof(suffix), ".%03d", i);
    unique = base + suffix;
  }
  owner->actions.push_back(unique);
  document_set_action(doc, owner_id, unique);
  return unique;
}

/* --- Action bone actions ------------------------------------------------------------------------ */

const Bone *bone_drive_of_action(const Layer &owner, const std::string &action, BoneDrive *r_drive, int *r_side)
{
  if (action.empty() || std::any_of(owner.bone_fixes.begin(), owner.bone_fixes.end(),
                                    [&](const BoneFix &f) { return f.name == action; }))
  {
    return nullptr;
  }
  for (const Bone &b : owner.bones) {
    if (bone_is_controller(b)) {
      continue;
    }
    for (size_t row = 0; row < b.drive_actions.size(); row++) {
      for (int side = 0; side < 2; side++) {
        if (b.drive_actions[row][size_t(side)] == action) {
          if (r_drive) {
            *r_drive = BoneDrive(row + 1);
          }
          if (r_side) {
            *r_side = side;
          }
          return &b;
        }
      }
    }
  }
  return nullptr;
}

const Bone *action_bone_of(const Layer &owner, const std::string &action)
{
  /* Held by a row first: a name put there by hand plays that way, whatever bone it is named after. */
  if (const Bone *drive = bone_drive_of_action(owner, action)) {
    return drive;
  }
  if (const Bone *dial = controller_dial_of_action(owner, action)) {
    return dial;
  }
  return controller_of_action(owner, action);
}

BoneDrive action_bone_drive(const Layer &owner, const std::string &action, int *r_side)
{
  BoneDrive drive = BoneDrive::Turn;
  if (!bone_drive_of_action(owner, action, &drive, r_side) && r_side) {
    *r_side = 0;
  }
  return drive;
}

const void *bone_drive_channel(const Bone &bone, BoneDrive drive)
{
  switch (drive) {
    case BoneDrive::SlideX:
    case BoneDrive::SlideY:
      return &bone.position_keys;
    case BoneDrive::Size:
      return &bone.scale_keys;
    default:
      return &bone.angle_keys;
  }
}

const char *bone_drive_name(BoneDrive drive)
{
  switch (drive) {
    case BoneDrive::SlideX:
      return "Slide X";
    case BoneDrive::SlideY:
      return "Slide Y";
    case BoneDrive::Size:
      return "Size";
    default:
      return "Turn";
  }
}

const char *bone_drive_side_name(BoneDrive drive, int side)
{
  static const char *names[BONE_DRIVES][2] = {
      {"Counterclockwise", "Clockwise"}, {"Forward", "Back"}, {"Left", "Right"}, {"Grow", "Shrink"}};
  return names[size_t(drive)][side == 0 ? 0 : 1];
}

const char *bone_drive_id(BoneDrive drive)
{
  switch (drive) {
    case BoneDrive::SlideX:
      return "SLIDE_X";
    case BoneDrive::SlideY:
      return "SLIDE_Y";
    case BoneDrive::Size:
      return "SIZE";
    default:
      return "TURN";
  }
}

BoneDrive bone_drive_from_id(const std::string &id)
{
  for (int d = 0; d < BONE_DRIVES; d++) {
    if (id == bone_drive_id(BoneDrive(d))) {
      return BoneDrive(d);
    }
  }
  return BoneDrive::Turn;
}

bool bone_drive_row_shown(const Document &doc, const Layer &owner, const Bone &bone, BoneDrive drive)
{
  if (bone.drive_rows & (1u << unsigned(drive))) {
    return true;
  }
  if (drive == BoneDrive::Turn) {
    const BoneTurnSlots slots = bone_turn_slots(doc, owner, bone);
    return !slots.action[0].empty() || !slots.action[1].empty();
  }
  const auto &sides = bone.drive_actions[size_t(drive) - 1];
  return !sides[0].empty() || !sides[1].empty();
}

std::vector<std::string *> bone_held_action_names(Bone &bone)
{
  std::vector<std::string *> names;
  for (std::string &a : bone.controller_actions) {
    names.push_back(&a);
  }
  for (auto &row : bone.drive_actions) {
    for (std::string &a : row) {
      names.push_back(&a);
    }
  }
  return names;
}

/* Each channel's setup, as apply_action_bone_actions takes it: its key on frame 0, or (unkeyed) its value less
 * what action bone actions add now. */
template<typename C, typename V> static auto channel_setup(const C &ch, const V &value)
{
  return ch.animated() ? ch.evaluate(0) : (ch.has_last ? ch.last : value) - ch.from_action_bones;
}

/* What the channel layer_for_each_channel is at rests at, for an action to play from. A change from the setup rests at none:
 * what was put there with no key (Auto Keying off) is on its way into the setup, which it is taken into on frame 0, and the
 * action adds as much before as after. (Blended from there, as from a value, it added less until then.) */
template<typename C, typename V> static auto action_setup_of(const C &ch, const V &value)
{
  return g_channel_is_change && !ch.animated() ? std::decay_t<V>{} : channel_setup(ch, value);
}

/* Counts what one action or fix adds to a bone's size at its setup's (Channel::ActionPlayed): `delta` where that is what it
 * plays from, `setup`, else delta_at(the setup's). */
template<typename T, typename F> static void action_at_rest_add(Channel<T> &ch, const T &setup, const T &delta, F &&delta_at)
{
  if constexpr (std::is_same_v<T, float2>) {
    if (const float2 *rest = size_rest(ch)) {
      ch.action_played.at_rest += ch.animated() || setup == *rest ? delta : delta_at(*rest);
    }
  }
}

/* A channel's timeline in action `name` with its setup value at frame 0, sampled at a fractional
 * frame (between the whole frames either side). */
template<typename T>
static T action_bone_sample(const std::vector<Key<T>> &keys, const T &setup, float t, bool constant = false)
{
  const ChannelKeysQuiet scratch;
  Channel<T> c;
  c.keys = keys;
  /* A yes/no channel (visibility, Draw Order) holds each key until the next, between frames too: the
   * bone turning past a key's frame switches it, never a blend of the two. */
  c.constant = constant;
  channel_setup_key(c, setup);
  /* A frame worked out a hair short of a whole one (a knob at its box's edge, through its timing's sums) is that frame:
   * else a Step key there, such as a layer hidden at a blink's end, never comes. */
  if (const float whole = std::round(t); std::abs(t - whole) < 1e-3f) {
    t = whole;
  }
  const int f0 = int(std::floor(t));
  const float frac = t - float(f0);
  const T a = c.evaluate(frame_played(f0));
  if (frac <= 0.0f || constant) {
    return a;
  }
  /* A Step key waits for its frame, between frames too: a bone turning past it jumps, never a blend of the two. */
  if (const Key<T> *next = c.key_at(f0 + 1); next && next->interp == Interp::Step) {
    return a;
  }
  const T b = c.evaluate(f0 + 1);
  return a + (b - a) * frac;
}

/* The action frame where the driving bone's keyed angle reaches `angle`: from frame 0 (its setup
 * angle) along its keys; the last frame past the end; 0 on the other side of the setup. */
/* The same for any one number the bone's keys there give (`at(t)`, its value on action frame t): a turn, a slide along
 * one of its rest axes, its size. */
template<typename At> static float action_bone_frame_by(float last, float setup, At &&at, float value)
{
  /* At rest nothing plays, even where its keys hold it still at the start (it leaves the setup at the hold's end). */
  if (std::abs(value - setup) < 1e-5f) {
    return 0.0f;
  }
  const float step = 0.25f;
  float prev = at(0.0f);
  for (float s = step; s <= last + 1e-4f; s += step) {
    const float now = at(s);
    if ((prev - value) * (now - value) <= 0.0f && now != prev) {
      return s - step + step * (value - prev) / (now - prev);
    }
    prev = now;
  }
  const float end = at(last);
  const bool same_side = (end - setup) * (value - setup) > 0.0f;
  return same_side && std::abs(value - setup) > std::abs(end - setup) ? last : 0.0f;
}

static float action_bone_frame(const std::vector<Key<float>> &keys, float setup, float angle)
{
  if (keys.empty()) {
    return 0.0f;
  }
  return action_bone_frame_by(float(keys.back().frame), setup, [&](float t) { return action_bone_sample(keys, setup, t); },
                              angle);
}

float bone_size_grown(float2 scale, float2 setup)
{
  return (std::abs(scale.x) + std::abs(scale.y) - std::abs(setup.x) - std::abs(setup.y)) * 0.5f;
}

float2 bone_setup_scale(const Bone &bone)
{
  return bone.setup_scale;
}

/* How far a bone has gone by `drive` (not Turn), from its Transform (its position less the setup's, along its rest
 * axes) or its Scale: along X, across (Y), or how much bigger it is than its setup (`setup_scale`). */
static float bone_drive_amount(BoneDrive drive, float2 transform, float2 scale, float2 setup_scale)
{
  switch (drive) {
    case BoneDrive::SlideX:
      return transform.x;
    case BoneDrive::SlideY:
      return transform.y;
    default:
      return bone_size_grown(scale, setup_scale);
  }
}

/* The frame of action `name` its bone picks by `drive` (not Turn): Slide X Looping once every Repeat Every along, through
 * the whole action (`length`); else as far as the bone's own keys in it go, as a turn is. */
static float bone_drive_frame(const Layer &owner, const Bone &bone, const std::string &name, BoneDrive drive,
                              float amount)
{
  if (drive == BoneDrive::SlideX && bone.slide_loop) {
    if (bone.slide_repeat <= 1e-6f) {
      return 0.0f;
    }
    float along = std::fmod(amount / bone.slide_repeat, 1.0f);
    along = along < 0.0f ? along + 1.0f : along;
    return along * action_length(owner, name);
  }
  if (drive == BoneDrive::Size) {
    const auto it = bone.scale_keys.actions.find(name);
    if (it == bone.scale_keys.actions.end() || it->second.empty()) {
      return 0.0f;
    }
    const float2 setup = bone_setup_scale(bone);
    return action_bone_frame_by(float(it->second.back().frame), 0.0f, [&](float t) {
      return bone_drive_amount(drive, {}, action_bone_sample(it->second, setup, t), setup);
    }, amount);
  }
  const auto it = bone.position_keys.actions.find(name);
  if (it == bone.position_keys.actions.end() || it->second.empty()) {
    return 0.0f;
  }
  return action_bone_frame_by(float(it->second.back().frame), 0.0f, [&](float t) {
    return bone_drive_amount(drive, action_bone_sample(it->second, float2{}, t), {}, {});
  }, amount);
}

/* A 360 action bone: an action whose driving bone's last key is exactly one whole turn from its setup
 * angle (either way) goes round and round: the bone's turn counts modulo a whole turn, so turning on past
 * the end starts it over and turning back past the setup plays it from the end (a 360 head turn on a dial).
 * Whole turns are within a tenth of a degree. */
static bool action_bone_keys_full_turn(const std::vector<Key<float>> &keys)
{
  return !keys.empty() && std::fabs(std::fabs(keys.back().value) - 2.0f * PI) < 0.1f * PI / 180.0f;
}

static float action_bone_turn_wrapped(const std::vector<Key<float>> &keys, float turn, bool loops)
{
  if (!loops || keys.empty() || std::fabs(keys.back().value) < 1e-6f) {
    return turn;
  }
  if (!action_bone_keys_full_turn(keys)) {
    /* Looped by hand: turned on past its end it starts over, never 0 (the end pose, not the setup). */
    const float along = turn / keys.back().value;
    return along <= 1.0f ? turn : turn - keys.back().value * std::ceil(along - 1.0f);
  }
  const float full = 2.0f * PI;
  /* Into [0, a turn) for an action keyed the positive way, (-a turn, 0] for one keyed the other. */
  return keys.back().value > 0.0f ? turn - std::floor(turn / full) * full : turn - std::ceil(turn / full) * full;
}

bool action_bone_action_full_turn(const Layer &owner, const std::string &name)
{
  const Bone *driver = action_bone_of(owner, name);
  if (!driver || bone_drive_of_action(owner, name)) {
    return false;
  }
  const auto it = driver->angle_keys.actions.find(name);
  return it != driver->angle_keys.actions.end() && action_bone_keys_full_turn(it->second);
}

const std::vector<Key<float>> *bone_turn_keys(const Document &doc, const Layer &owner, const Bone &bone,
                                              const std::string &name)
{
  if (doc.action == name && doc.action_layer == owner.id) {
    return &bone.angle_keys.keys;
  }
  const auto it = bone.angle_keys.actions.find(name);
  return it != bone.angle_keys.actions.end() ? &it->second : nullptr;
}

BoneTurnSlots bone_turn_slots(const Document &doc, const Layer &owner, const Bone &bone)
{
  BoneTurnSlots slots;
  if (bone_is_controller(bone)) {
    return slots;
  }
  /* Its two names, each with the way its last key turns the bone (0 not keyed). */
  std::array<std::pair<std::string, int>, 2> own;
  int count = 0;
  for (const std::string &name : {bone.name, bone.name + " 2"}) {
    if (std::find(owner.actions.begin(), owner.actions.end(), name) == owner.actions.end() ||
        controller_dial_of_action(owner, name) != &bone)
    {
      continue;
    }
    const std::vector<Key<float>> *keys = bone_turn_keys(doc, owner, bone, name);
    const float last = keys && !keys->empty() ? keys->back().value : 0.0f;
    const int way = last > 1e-6f ? 1 : last < -1e-6f ? -1 : 0;
    if (keys && !keys->empty() && std::fabs(std::fabs(last) - 2.0f * PI) < 0.1f * PI / 180.0f) {
      slots.full_turn = true;
    }
    own[size_t(count++)] = {name, way};
  }
  slots.full_turn = slots.full_turn || bone.full_turn;
  const auto place = [&](const std::string &name, int want) {
    const int slot = slots.action[size_t(want)].empty() ? want : 1 - want;
    if (slots.action[size_t(slot)].empty()) {
      slots.action[size_t(slot)] = name;
    }
  };
  /* Keyed ones first, so one not keyed yet takes what is left. */
  for (int i = 0; i < count; i++) {
    if (own[size_t(i)].second != 0) {
      place(own[size_t(i)].first, own[size_t(i)].second > 0 ? 0 : 1);
    }
  }
  for (int i = 0; i < count; i++) {
    if (own[size_t(i)].second == 0) {
      place(own[size_t(i)].first, own[size_t(i)].first == bone.name ? 0 : 1);
    }
  }
  /* A whole turn plays from the first slot. */
  if (slots.full_turn && slots.action[0].empty()) {
    std::swap(slots.action[0], slots.action[1]);
  }
  return slots;
}

/* What each action bone action's bone picks: its frame for the bone's turn in `turns` (owner's bones, in order), or a
 * controller's for where its knob is in `knobs` (frames). */
static std::vector<std::pair<std::string, float>> action_bone_frames_for(const Layer &owner,
                                                                         const std::vector<float> &turns,
                                                                         const std::vector<float2> &knobs,
                                                                         const std::vector<float2> &slides,
                                                                         const std::vector<float2> &sizes,
                                                                         bool with_muted = false)
{
  std::vector<std::pair<std::string, float>> frames;
  for (const std::string &name : owner.actions) {
    const Bone *driver = action_bone_of(owner, name);
    if (!driver || (!with_muted && action_muted(owner, name))) {
      continue;
    }
    if (bone_is_controller(*driver)) {
      int side = 0;
      controller_of_action(owner, name, &side);
      const float2 knob = knobs[size_t(driver - owner.bones.data())];
      const float along = (controller_side_axis(side) == 0 ? knob.x : knob.y) * controller_side_sign(side);
      /* Through the side's timing: how far out the knob is picks the frame. */
      if (const float t = controller_side_frame(*driver, side, along); t > 0.0f) {
        frames.push_back({name, t});
      }
      continue;
    }
    if (BoneDrive drive = BoneDrive::Turn; bone_drive_of_action(owner, name, &drive)) {
      const size_t i = size_t(driver - owner.bones.data());
      if (const float t = bone_drive_frame(owner, *driver, name, drive,
                                           bone_drive_amount(drive, slides[i], sizes[i], bone_setup_scale(*driver)));
          t > 0.0f)
      {
        frames.push_back({name, t});
      }
      continue;
    }
    const auto it = driver->angle_keys.actions.find(name);
    if (it == driver->angle_keys.actions.end()) {
      continue;
    }
    const float turn = turns[size_t(driver - owner.bones.data())];
    /* The driving bone's keys are its Angle (the turn from its setup pose), so its action starts at
     * 0 and the bone's turn now picks the frame; turning an unkeyed bone plays it at once. */
    const float t = action_bone_frame(it->second, 0.0f,
                                      action_bone_turn_wrapped(it->second, turn, action_loops(owner, name)));
    if (t > 0.0f) {
      frames.push_back({name, t});
    }
  }
  return frames;
}

std::vector<std::pair<std::string, float>> action_bone_actions_playing(const Layer &owner)
{
  std::vector<float> turns;
  std::vector<float2> knobs, slides, sizes;
  for (const Bone &b : owner.bones) {
    turns.push_back(b.angle - b.setup_angle);
    knobs.push_back(controller_knob_played(owner, b));
    slides.push_back(bone_transform_from_position(b, b.position));
    sizes.push_back(b.scale);
  }
  return action_bone_frames_for(owner, turns, knobs, slides, sizes);
}

/* Whether action bone action `by` turns the bone of action bone action `name`. Actions key every bone, most held
 * still. A fix that follows bones is one too: it waits for what moves its bones, and what it moves waits for it. */
static bool action_bone_action_turns(const Layer &owner, const std::string &by, const std::string &name)
{
  /* A fix's keys on the bones it follows are its line: they never move them. */
  const BoneFix *by_fix = bone_fix_find(owner, by);
  const auto traced = [&](const Bone &b) {
    return by_fix && std::find(by_fix->follows.begin(), by_fix->follows.end(), b.id) != by_fix->follows.end();
  };
  if (const BoneFix *fix = bone_fix_find(owner, name)) {
    if (by == name) {
      return false;
    }
    for (const uint64_t id : fix->follows) {
      const Bone *b = bone_find(owner, id);
      if (!b || traced(*b)) {
        continue;
      }
      /* What moves a knob, or turns a bone, moves the bone's actions: asked of them. */
      for (const std::string &action : owner.actions) {
        if (action != by && action_bone_of(owner, action) == b && !bone_fix_find(owner, action) &&
            action_bone_action_turns(owner, by, action))
        {
          return true;
        }
      }
      if (!bone_is_controller(*b)) {
        const auto it = b->angle_keys.actions.find(by);
        if (it != b->angle_keys.actions.end() &&
            std::any_of(it->second.begin(), it->second.end(), [](const Key<float> &k) { return std::abs(k.value) > 1e-6f; }))
        {
          return true;
        }
      }
    }
    return false;
  }
  /* An action played at its own Frame: `by` keys that Frame (one action playing another). */
  if (by != name && action_frame_by(owner, name) == ActionFrameBy::Own) {
    const ActionPlay *a = action_play_find(owner, name);
    if (!a) {
      return false;
    }
    const auto it = a->frame_keys.actions.find(by);
    return it != a->frame_keys.actions.end() &&
           std::any_of(it->second.begin(), it->second.end(), [](const Key<float> &k) { return std::abs(k.value) > 1e-6f; });
  }
  const Bone *bone = action_bone_of(owner, name);
  if (!bone || by == name) {
    return false;
  }
  const auto moves_knob = [&](const Bone &knob) {
    const auto it = knob.position_keys.actions.find(by);
    return !traced(knob) && it != knob.position_keys.actions.end() &&
           std::any_of(it->second.begin(), it->second.end(), [](const Key<float2> &k) {
             return std::abs(k.value.x) > 1e-6f || std::abs(k.value.y) > 1e-6f;
           });
  };
  if (bone_is_controller(*bone)) {
    /* Its own sides' actions key its timing, not a move. */
    if (std::find(bone->controller_actions.begin(), bone->controller_actions.end(), by) == bone->controller_actions.end() &&
        moves_knob(*bone))
    {
      return true;
    }
    /* An independent knob plays where it sits in its box: an action moving the box or its Knob Parent (or what either
     * hangs from) moves it there, so it plays first (a head turn before the eyes riding it). */
    std::vector<const std::string *> movers = {&by};
    const bool replaces = by_fix && by_fix->blend == BoneFixBlend::Replace;
    const auto moves = [&](const Bone &b) {
      return !traced(b) && std::any_of(movers.begin(), movers.end(), [&](const std::string *action) {
        const auto pos = b.position_keys.actions.find(*action);
        const auto ang = b.angle_keys.actions.find(*action);
        /* (One that replaces what the others play moves whatever it has keys on.) */
        if (replaces && (pos != b.position_keys.actions.end() || ang != b.angle_keys.actions.end())) {
          return true;
        }
        return (pos != b.position_keys.actions.end() &&
                std::any_of(pos->second.begin(), pos->second.end(), [](const Key<float2> &k) {
                  return std::abs(k.value.x) > 1e-6f || std::abs(k.value.y) > 1e-6f;
                })) ||
               (ang != b.angle_keys.actions.end() && std::any_of(ang->second.begin(), ang->second.end(), [](const Key<float> &k) {
                  return std::abs(k.value) > 1e-6f;
                }));
      });
    };
    const auto moves_from = [&](uint64_t id) {
      for (int depth = 0; id != 0 && depth < 256; depth++) {
        const Bone *up = bone_find(owner, id);
        if (!up) {
          return false;
        }
        if (moves(*up)) {
          return true;
        }
        id = up->parent;
      }
      return false;
    };
    if (bone->controller_knob_independent && (moves_from(bone->parent) || moves_from(bone->controller_knob_parent))) {
      return true;
    }
    /* Its constraints move it too: an action moving one's target (or what it hangs from) plays first. (Not a spring's
     * Push Bone, which moves only how the knob is shown.) */
    for (const BoneConstraint &c : bone->constraints) {
      if (c.enabled && c.influence > 0.0f && controller_constraint_works(c.type) &&
          c.type != BoneConstraintType::Dynamics && c.target != 0 && moves_from(c.target))
      {
        return true;
      }
    }
    return false;
  }
  /* A bone sliding or sizing to play it: `by` moving it that way. */
  if (BoneDrive drive = BoneDrive::Turn; bone_drive_of_action(owner, name, &drive)) {
    if (traced(*bone)) {
      return false;
    }
    if (drive == BoneDrive::Size) {
      const auto sc = bone->scale_keys.actions.find(by);
      const float2 setup = bone_setup_scale(*bone);
      return sc != bone->scale_keys.actions.end() && std::any_of(sc->second.begin(), sc->second.end(), [&](const Key<float2> &k) {
               return std::abs(k.value.x - setup.x) > 1e-6f || std::abs(k.value.y - setup.y) > 1e-6f;
             });
    }
    const auto pos = bone->position_keys.actions.find(by);
    return pos != bone->position_keys.actions.end() && std::any_of(pos->second.begin(), pos->second.end(), [&](const Key<float2> &k) {
             return std::abs(drive == BoneDrive::SlideX ? k.value.x : k.value.y) > 1e-6f;
           });
  }
  const auto it = bone->angle_keys.actions.find(by);
  return !traced(*bone) && it != bone->angle_keys.actions.end() &&
         std::any_of(it->second.begin(), it->second.end(), [](const Key<float> &k) { return std::abs(k.value) > 1e-6f; });
}

/* Plays the action bone actions `frames_now` says are playing, an action bone action that turns another's bone (a dial
 * made of two
 * head turns) before that one, which then picks its frame by the turn it was given. Actions turning each other play as
 * they are, each once. Returns them all with their frames, as played. */
template<typename Frames, typename Play>
static std::vector<std::pair<std::string, float>> action_bone_actions_in_order(const Layer &owner, Frames &&frames_now,
                                                                               Play &&play)
{
  std::vector<std::pair<std::string, float>> played;
  bool nested = false;
  for (const std::string &a : owner.actions) {
    for (const std::string &b : owner.actions) {
      nested = nested || action_bone_action_turns(owner, a, b);
    }
  }
  const auto done = [&](const std::string &name) {
    return std::any_of(played.begin(), played.end(), [&](const auto &p) { return p.first == name; });
  };
  for (size_t round = 0; round <= owner.actions.size(); round++) {
    std::vector<std::pair<std::string, float>> ready = frames_now();
    std::erase_if(ready, [&](const auto &p) { return done(p.first); });
    std::vector<std::pair<std::string, float>> now;
    for (const auto &candidate : ready) {
      const bool waits = std::any_of(ready.begin(), ready.end(), [&](const auto &other) {
        return action_bone_action_turns(owner, other.first, candidate.first);
      });
      if (!waits) {
        now.push_back(candidate);
      }
    }
    for (const auto &[name, t] : now.empty() ? ready : now) {
      play(name, t);
      played.push_back({name, t});
    }
    if (ready.empty() || !nested) {
      break;
    }
  }
  return played;
}

float action_bone_action_length(const Layer &owner, const std::string &name)
{
  const Bone *driver = action_bone_of(owner, name);
  if (!driver) {
    return 0.0f;
  }
  if (bone_is_controller(*driver)) {
    int side = 0;
    controller_of_action(owner, name, &side);
    return controller_side_frames(*driver, side);
  }
  if (BoneDrive drive = BoneDrive::Turn; bone_drive_of_action(owner, name, &drive)) {
    /* Looping, the whole action plays; else as far as the bone's own keys in it. */
    if (drive == BoneDrive::SlideX && driver->slide_loop) {
      float last = 0.0f;
      owner_for_each_channel(const_cast<Layer &>(owner), [&](auto &ch, auto & /*value*/) {
        if (const auto it = ch.actions.find(name); it != ch.actions.end() && !it->second.empty()) {
          last = std::max(last, float(it->second.back().frame));
        }
      });
      return last;
    }
    const auto keys_last = [&](const auto &ch) {
      if (const auto it = ch.actions.find(name); it != ch.actions.end() && !it->second.empty()) {
        return float(it->second.back().frame);
      }
      return ch.keys.empty() ? 0.0f : float(ch.keys.back().frame);
    };
    return drive == BoneDrive::Size ? keys_last(driver->scale_keys) : keys_last(driver->position_keys);
  }
  if (const auto it = driver->angle_keys.actions.find(name); it != driver->angle_keys.actions.end() && !it->second.empty()) {
    return float(it->second.back().frame);
  }
  /* Being edited: its keys are the bone's own. */
  return driver->angle_keys.keys.empty() ? 0.0f : float(driver->angle_keys.keys.back().frame);
}

/* --- The Actions panel ------------------------------------------------------------------------------------------ */

std::string action_frame_path(const std::string &name)
{
  return "actions[\"" + name + "\"].frame";
}

const ActionPlay *action_play_find(const Layer &owner, const std::string &name)
{
  for (const ActionPlay &a : owner.action_plays) {
    if (a.name == name) {
      return &a;
    }
  }
  return nullptr;
}

ActionPlay *action_play_find(Layer &owner, const std::string &name)
{
  return const_cast<ActionPlay *>(action_play_find(std::as_const(owner), name));
}

ActionPlay &action_play_ensure(Layer &owner, const std::string &name)
{
  if (ActionPlay *a = action_play_find(owner, name)) {
    return *a;
  }
  ActionPlay &a = owner.action_plays.emplace_back();
  a.name = name;
  /* At rest until now: setting its Frame is an edit to record (a key with auto-keying), not new data. */
  a.frame_keys.last = 0.0f;
  a.frame_keys.has_last = true;
  return a;
}

ActionFrameBy action_frame_by(const Layer &owner, const std::string &name, const Bone **r_holder)
{
  const Bone *holder = nullptr;
  ActionFrameBy by = ActionFrameBy::Own;
  if (bone_fix_find(owner, name)) {
    by = ActionFrameBy::Fix;
  }
  else if ((holder = controller_of_action(owner, name))) {
    by = ActionFrameBy::Knob;
  }
  else if ((holder = bone_drive_of_action(owner, name)) || (holder = controller_dial_of_action(owner, name))) {
    by = ActionFrameBy::Bone;
  }
  if (r_holder) {
    *r_holder = holder;
  }
  return by;
}

bool action_muted(const Layer &owner, const std::string &name)
{
  const ActionPlay *a = action_play_find(owner, name);
  return a && a->mute;
}

bool action_loops(const Layer &owner, const std::string &name)
{
  if (BoneDrive drive = BoneDrive::Turn; const Bone *b = bone_drive_of_action(owner, name, &drive)) {
    return drive == BoneDrive::SlideX && b->slide_loop;
  }
  if (const ActionPlay *a = action_play_find(owner, name); a && a->loop != ActionLoop::Auto) {
    return a->loop == ActionLoop::On;
  }
  return action_bone_action_full_turn(owner, name);
}

float action_length(const Layer &owner, const std::string &name, bool edited)
{
  if (const ActionFrameBy by = action_frame_by(owner, name); by == ActionFrameBy::Bone || by == ActionFrameBy::Knob) {
    return action_bone_action_length(owner, name);
  }
  int last = 0;
  owner_for_each_channel(const_cast<Layer &>(owner), [&](auto &ch, auto & /*value*/) {
    if (edited) {
      last = ch.keys.empty() ? last : std::max(last, ch.keys.back().frame);
    }
    else if (const auto it = ch.actions.find(name); it != ch.actions.end() && !it->second.empty()) {
      last = std::max(last, it->second.back().frame);
    }
  });
  return float(last);
}

/* The frame of its action an own Frame plays: past the end the last frame, or looped round (never 0, the end pose). */
static float action_own_frame(float frame, float length, bool loops)
{
  if (frame <= 0.0f || length <= 0.0f) {
    return std::max(frame, 0.0f);
  }
  return !loops ? std::min(frame, length) : frame - length * std::ceil(frame / length - 1.0f);
}

/* The lengths of the actions playing at their own Frame, found in one pass over the bone layer when first asked for
 * (a big rig's channels are many, and the actions are played in rounds). */
struct ActionOwnLengths {
  bool found = false;
  std::map<std::string, float> of;
};

/* The actions playing at their own Frame, as action_bone_frames_for gives action bone actions: `at` a frame to work
 * their Frame out on (dynamics), -1 for the value it has now. */
static void action_own_frames(const Layer &owner, int at, ActionOwnLengths &lengths,
                              std::vector<std::pair<std::string, float>> &r_frames)
{
  for (const ActionPlay &a : owner.action_plays) {
    if (a.mute || action_frame_by(owner, a.name) != ActionFrameBy::Own ||
        std::find(owner.actions.begin(), owner.actions.end(), a.name) == owner.actions.end())
    {
      continue;
    }
    const float frame = (at >= 0 || at == FRAME_POSE) && a.frame_keys.animated() ? a.frame_keys.evaluate(at) : a.frame;
    if (frame <= 0.0f) {
      continue;
    }
    if (!lengths.found) {
      lengths.found = true;
      owner_for_each_channel(const_cast<Layer &>(owner), [&](auto &ch, auto & /*value*/) {
        for (const auto &[name, keys] : ch.actions) {
          if (!keys.empty()) {
            float &last = lengths.of[name];
            last = std::max(last, float(keys.back().frame));
          }
        }
      });
    }
    const auto it = lengths.of.find(a.name);
    r_frames.push_back({a.name, action_own_frame(frame, it == lengths.of.end() ? 0.0f : it->second, action_loops(owner, a.name))});
  }
}

std::vector<std::pair<std::string, float>> action_own_frames_playing(const Layer &owner)
{
  ActionOwnLengths lengths;
  std::vector<std::pair<std::string, float>> frames;
  action_own_frames(owner, FRAME_NONE, lengths, frames);
  return frames;
}

float action_frame_shown(const Layer &owner, const std::string &name)
{
  switch (action_frame_by(owner, name)) {
    case ActionFrameBy::Own: {
      const ActionPlay *a = action_play_find(owner, name);
      return a ? a->frame : 0.0f;
    }
    case ActionFrameBy::Fix:
      return bone_fix_play(owner, *bone_fix_find(owner, name)).strength;
    default: {
      /* Where its bone or knob has it, muted or not. */
      std::vector<float> turns;
      std::vector<float2> knobs, slides, sizes;
      for (const Bone &b : owner.bones) {
        turns.push_back(b.angle - b.setup_angle);
        knobs.push_back(controller_knob_played(owner, b));
        slides.push_back(bone_transform_from_position(b, b.position));
        sizes.push_back(b.scale);
      }
      for (const auto &[n, t] : action_bone_frames_for(owner, turns, knobs, slides, sizes, true)) {
        if (n == name) {
          return t;
        }
      }
      return 0.0f;
    }
  }
}

/* Slides or sizes `bone` to where it is on frame `frame` of `name`, an action it plays by `drive` (not Turn). */
static bool bone_drive_frame_set(const Layer &owner, Bone &bone, const std::string &name, BoneDrive drive, float frame)
{
  if (drive == BoneDrive::Size) {
    const auto it = bone.scale_keys.actions.find(name);
    if (it == bone.scale_keys.actions.end() || it->second.empty()) {
      return false;
    }
    bone.scale = action_bone_sample(it->second, bone_setup_scale(bone),
                                    action_own_frame(frame, float(it->second.back().frame), false));
    return true;
  }
  float2 at = bone_transform_from_position(bone, bone.position);
  if (drive == BoneDrive::SlideX && bone.slide_loop) {
    /* Its last frame is the next time round's start. */
    const float length = action_length(owner, name);
    if (length <= 0.0f) {
      return false;
    }
    at.x = std::fmod(frame, length) / length * bone.slide_repeat;
  }
  else {
    const auto it = bone.position_keys.actions.find(name);
    if (it == bone.position_keys.actions.end() || it->second.empty()) {
      return false;
    }
    const float2 gone = action_bone_sample(it->second, float2{}, action_own_frame(frame, float(it->second.back().frame), false));
    (drive == BoneDrive::SlideX ? at.x : at.y) = drive == BoneDrive::SlideX ? gone.x : gone.y;
  }
  bone.position = bone_position_from_transform(bone, at);
  return true;
}

bool action_frame_set(Layer &owner, const std::string &name, float frame)
{
  frame = std::max(frame, 0.0f);
  const Bone *holder = nullptr;
  switch (action_frame_by(owner, name, &holder)) {
    case ActionFrameBy::Fix:
      return false;
    case ActionFrameBy::Own:
      action_play_ensure(owner, name).frame = frame;
      return true;
    case ActionFrameBy::Knob: {
      /* Along its side, the other axis left where it is (the knob keeps inside its box). */
      Bone &knob = const_cast<Bone &>(*holder);
      int side = 0;
      controller_of_action(owner, name, &side);
      float2 at = controller_knob_seen(knob);
      (controller_side_axis(side) == 0 ? at.x : at.y) = controller_side_reach(knob, side, frame) * controller_side_sign(side);
      controller_knob_put(knob, at);
      return true;
    }
    case ActionFrameBy::Bone: {
      /* The turn (or the slide, or the size) its keys have on that frame. */
      Bone &bone = const_cast<Bone &>(*holder);
      if (BoneDrive drive = BoneDrive::Turn; bone_drive_of_action(owner, name, &drive)) {
        return bone_drive_frame_set(owner, bone, name, drive, frame);
      }
      const auto it = bone.angle_keys.actions.find(name);
      if (it == bone.angle_keys.actions.end() || it->second.empty()) {
        return false;
      }
      const float t = action_own_frame(frame, float(it->second.back().frame), action_loops(owner, name));
      bone.angle = bone.setup_angle + action_bone_sample(it->second, 0.0f, t);
      return true;
    }
  }
  return false;
}

std::string action_frame_text(float frame)
{
  char text[32];
  if (std::fabs(frame - std::round(frame)) < 0.05f) {
    std::snprintf(text, sizeof(text), "%d", int(std::lround(frame)));
  }
  else {
    std::snprintf(text, sizeof(text), "%.1f", frame);
  }
  return text;
}

bool action_adds(const Layer &owner, const std::string &name)
{
  return action_bone_of(owner, name);
}

bool action_adds_or_plays(const Document &doc, const Layer &owner, const std::string &name)
{
  if (action_adds(owner, name)) {
    return true;
  }
  const ActionPlay *play = action_play_find(owner, name);
  if (!play || play->mute || action_frame_by(owner, name) != ActionFrameBy::Own) {
    return false;
  }
  const std::string path = action_frame_path(name);
  return play->frame != 0.0f || play->frame_keys.animated() || std::any_of(doc.drivers.begin(), doc.drivers.end(), [&](const Driver &d) {
           return d.target.layer == owner.id && d.target.path == path;
         });
}

/* Whether action `action`'s keys on `bone` move it (keys hold the change from the setup, its channel's own on frame 0):
 * a head turn's actions key every bone they hold still. */
static bool action_moves_bone(const Bone &bone, const std::string &action)
{
  const auto moves = [&](const auto &ch, const auto value, auto distance) {
    const auto it = ch.actions.find(action);
    if (it == ch.actions.end()) {
      return false;
    }
    const auto setup = channel_setup(ch, value);
    return std::any_of(it->second.begin(), it->second.end(),
                       [&](const auto &k) { return k.frame > 0 && distance(k.value, setup) > 1e-5f; });
  };
  const auto apart2 = [](const float2 a, const float2 b) { return length(a - b); };
  const auto apart1 = [](const float a, const float b) { return std::abs(a - b); };
  return moves(bone.position_keys, bone.transform, apart2) || moves(bone.angle_keys, bone.turn, apart1) ||
         moves(bone.scale_keys, bone.scale, apart2);
}

void bone_fixes_tidy(Document &doc)
{
  /* A fix that follows a bone deleted follows the rest. */
  for (const Layer *flat : document_layers_flat(doc)) {
    if (flat->is_bone_layer() && !flat->bone_fixes.empty()) {
      Layer &owner = *layer_find(doc, flat->id);
      for (BoneFix &fix : owner.bone_fixes) {
        std::erase_if(fix.follows, [&](uint64_t id) { return bone_find(owner, id) == nullptr; });
      }
    }
  }
  /* Fixes named after their bones' actions take their names as they are now: an action or bone deleted (or any edit
   * that changes what the name says) renames them at once, as opening the file would, so saving and opening changes
   * nothing. */
  bone_fix_names_follow(doc);
}

/* --- Fixes keep their poses: a fix's keys are what it adds over the main actions playing under it, so when those change
 * each fix keyframe past its start takes the difference out of its own keys. ------------------------------------------ */

static bool bone_fix_tracing(const Layer &owner, const BoneFix &fix, const void *ch);

/* Calls f(layer id, channel index in its layer, channel) for every channel of `layer` and the layers inside it, keys only
 * (read: nothing worked out). */
template<typename F> static void fix_channels_walk(Layer &layer, F &&f)
{
  int i = 0;
  layer_for_each_channel<false>(layer, [&](auto &ch, auto &value) { f(layer.id, i++, ch, value); });
  for (Layer &child : layer.children) {
    fix_channels_walk(child, f);
  }
}

/* A channel's keys in action `name`, wherever they are kept: out in the timeline while it is edited (its frame 0 is the
 * setup's), else put away. */
template<typename T>
static std::vector<Key<T>> action_keys_kept(const Channel<T> &ch, const std::string &name, bool edited)
{
  std::vector<Key<T>> out;
  if (edited) {
    for (const Key<T> &k : ch.keys) {
      if (k.frame > 0) {
        out.push_back(k);
      }
    }
  }
  else if (const auto it = ch.actions.find(name); it != ch.actions.end()) {
    out = it->second;
  }
  return out;
}

/* Every key in the actions `names` of `owner` and the layers inside it, by layer and channel, to tell whether any
 * changed between two steps. */
struct ActionKeysSeen {
  std::vector<std::pair<uint64_t, int>> at;
  std::vector<std::vector<Key<float>>> floats;
  std::vector<std::vector<Key<float2>>> pairs;
  bool operator==(const ActionKeysSeen &) const = default;
};
/* `line_of`: a fix whose line (the keys of the bones it follows) is left out, as stretched with its knob's sides. */
static ActionKeysSeen action_keys_seen(const Document &doc, const Layer &owner, const std::vector<std::string> &names,
                                       const BoneFix *line_of = nullptr)
{
  ActionKeysSeen seen;
  fix_channels_walk(const_cast<Layer &>(owner), [&](uint64_t id, int i, auto &ch, auto & /*value*/) {
    using T = std::decay_t<decltype(ch.from_action_bones)>;
    if (line_of && bone_fix_tracing(owner, *line_of, &ch)) {
      return;
    }
    if constexpr (std::is_same_v<T, float> || std::is_same_v<T, float2>) {
      for (const std::string &name : names) {
        std::vector<Key<T>> keys = action_keys_kept(ch, name, doc.action == name && doc.action_layer == owner.id);
        if (keys.empty()) {
          continue;
        }
        seen.at.push_back({id, i});
        if constexpr (std::is_same_v<T, float>) {
          seen.floats.push_back(std::move(keys));
        }
        else {
          seen.pairs.push_back(std::move(keys));
        }
      }
    }
  });
  return seen;
}

/* What the actions playing under fix `fix` of bone layer `owner` add on each of `frames` of it, as opening it shows them
 * (worked out on a copy of `doc`): by frame, layer and channel. */
using FixUnder = std::map<int, std::map<uint64_t, std::vector<float2>>>;
static FixUnder fix_under(const Document &doc, uint64_t owner, const std::string &fix, const std::set<int> &frames)
{
  FixUnder under;
  Document copy = doc;
  if (!document_set_action(copy, owner, fix)) {
    return under;
  }
  for (const int frame : frames) {
    animation_evaluate(copy, frame);
    Layer *rig = layer_find(copy, owner);
    if (!rig) {
      break;
    }
    auto &at = under[frame];
    fix_channels_walk(*rig, [&](uint64_t id, int /*i*/, auto &ch, auto & /*value*/) {
      using T = std::decay_t<decltype(ch.from_action_bones)>;
      if constexpr (std::is_same_v<T, float>) {
        at[id].push_back(float2(ch.from_action_bones, 0.0f));
      }
      else if constexpr (std::is_same_v<T, float2>) {
        at[id].push_back(ch.from_action_bones);
      }
      else {
        at[id].push_back(float2(0.0f, 0.0f));
      }
    });
  }
  return under;
}

int bone_fixes_follow_sides(Document &doc, const std::function<const Document &()> &was)
{
  int changed = 0;
  bool updated = false;
  for (const Layer *flat : document_layers_flat(doc)) {
    if (!flat->is_bone_layer() || flat->bone_fixes.empty()) {
      continue;
    }
    const Layer *then = layer_find(was(), flat->id);
    if (!then) {
      continue;
    }
    if (!updated) {
      /* The boxes as the keys have them now (the last step's were kept with it). */
      controllers_update(doc);
      updated = true;
    }
    Layer &owner = *layer_find(doc, flat->id);
    for (Bone &knob : owner.bones) {
      const Bone *old = bone_find(*then, knob.id);
      if (!bone_is_controller(knob) || !old || !bone_is_controller(*old)) {
        continue;
      }
      float2 lo0, hi0, lo1, hi1;
      controller_box(*old, lo0, hi0);
      controller_box(knob, lo1, hi1);
      /* Each side the same action, made longer or shorter: how much. A side given another action, or none, is
       * another pose altogether. */
      const auto stretch = [&](int side, float was_reach, float now_reach) {
        const std::string &action = knob.controller_actions[size_t(side)];
        if (action.empty() || action != old->controller_actions[size_t(side)] || std::abs(was_reach) < 1e-6f ||
            std::abs(now_reach) < 1e-6f)
        {
          return 1.0f;
        }
        return now_reach / was_reach;
      };
      const float right = stretch(CONTROLLER_RIGHT, hi0.x, hi1.x), left = stretch(CONTROLLER_LEFT, lo0.x, lo1.x);
      const float up = stretch(CONTROLLER_UP, hi0.y, hi1.y), down = stretch(CONTROLLER_DOWN, lo0.y, lo1.y);
      if (std::abs(right - 1.0f) < 1e-6f && std::abs(left - 1.0f) < 1e-6f && std::abs(up - 1.0f) < 1e-6f &&
          std::abs(down - 1.0f) < 1e-6f)
      {
        continue;
      }
      /* The knob's keys are its place from rest: each side's part of it stretched by its side's. */
      const auto place = [&](float2 p) {
        return float2(p.x * (p.x >= 0.0f ? right : left), p.y * (p.y >= 0.0f ? up : down));
      };
      const auto stretch_keys = [&](std::vector<Key<float2>> &keys) {
        for (Key<float2> &k : keys) {
          if (k.frame <= 0) {
            continue;
          }
          const float2 was_at = k.value;
          k.value = place(was_at);
          k.path_in = place(was_at + k.path_in) - k.value;
          k.path_out = place(was_at + k.path_out) - k.value;
          for (float2 &c : k.path_controls) {
            c = place(c);
          }
          changed++;
        }
      };
      for (const BoneFix &fix : owner.bone_fixes) {
        if (std::find(fix.follows.begin(), fix.follows.end(), knob.id) == fix.follows.end()) {
          continue;
        }
        /* One made in this same step (a script's edit just before it) was keyed in the box as it is now. */
        if (then->bone_fixes.size() < owner.bone_fixes.size() && !bone_fix_find(*then, fix.name)) {
          continue;
        }
        if (doc.action == fix.name && doc.action_layer == owner.id) {
          stretch_keys(knob.position_keys.keys);
        }
        else if (knob.position_keys.actions.contains(fix.name)) {
          stretch_keys(knob.position_keys.actions[fix.name]);
        }
      }
    }
  }
  return changed;
}

int paths_on_path_end(Document &doc, const std::function<const Document &()> &was)
{
  std::string names;
  int count = 0;
  for (const Layer *flat : document_layers_flat(doc)) {
    Layer *layer = layer_find(doc, flat->id);
    for (Bone &b : layer->bones) {
      Channel<float2> &ch = b.position_keys;
      if (!channel_on_path(ch) || !channel_loops_on(ch)) {
        continue;
      }
      /* (One that looped before this step, as an older file's can, plays as it did.) */
      const Document &before = was();
      const Layer *then = layer_find(before, layer->id);
      const Bone *bone = then ? bone_find(*then, b.id) : nullptr;
      if (!bone || before.action != doc.action || before.action_layer != doc.action_layer ||
          !channel_on_path(bone->position_keys) || channel_loops_on(bone->position_keys))
      {
        continue;
      }
      ch.keys.back().interp = Interp::Smooth;
      names += (names.empty() ? "" : ", ") + b.name;
      count++;
    }
  }
  if (count > 0) {
    animation_sync(doc);
    report(ReportType::Info, "The last key of " + names + (count == 1 ? "'s path" : "' paths") +
                                 " was a Cycle, and is Smooth now: past a path On Path the action moves the bone, so it can't loop");
  }
  return count;
}

int bone_fixes_keep_poses(Document &doc, const std::function<const Document &()> &was)
{
  int changed = 0;
  for (const Layer *flat : document_layers_flat(doc)) {
    if (!flat->is_bone_layer() || flat->bone_fixes.empty()) {
      continue;
    }
    const uint64_t owner_id = flat->id;
    const Document &before = was();
    const Layer *then = layer_find(before, owner_id);
    /* Only the keys of the actions already there: an action made, deleted or renamed, or a fix made, isn't a change
     * of what plays under the fixes to keep them from. */
    if (!then || then->actions != flat->actions || then->bone_fixes.size() != flat->bone_fixes.size()) {
      continue;
    }
    std::vector<std::string> main;
    for (const std::string &name : flat->actions) {
      if (!bone_fix_find(*flat, name)) {
        main.push_back(name);
      }
    }
    if (main.empty() || action_keys_seen(before, *then, main) == action_keys_seen(doc, *flat, main)) {
      continue;
    }
    const std::vector<BoneFix> fixes = flat->bone_fixes;
    for (const BoneFix &fix : fixes) {
      Layer *owner = layer_find(doc, owner_id);
      /* One being edited, or whose own keys changed in this step too, is as it was made. */
      if (!owner || (doc.action == fix.name && doc.action_layer == owner_id) || !bone_fix_find(*then, fix.name) ||
          action_keys_seen(before, *then, {fix.name}, bone_fix_find(*then, fix.name)) !=
              action_keys_seen(doc, *owner, {fix.name}, &fix))
      {
        continue;
      }
      /* Its keyframes, on what it moves, where it adds something: a key at the setup (its start, a point left as the
       * actions have it) is no fix, and shows what the actions do there now. */
      std::set<const void *> leaves;
      for (const std::string &name : owner->actions) {
        if (const Bone *b = action_bone_of(*owner, name)) {
          leaves.insert({&b->position_keys, &b->angle_keys, &b->scale_keys});
        }
      }
      const auto moves = [&](const void *ch) { return !leaves.count(ch) && !bone_fix_tracing(*owner, fix, ch); };
      const auto adds = [](const auto &ch, const auto &value, const auto &k) {
        const auto d = k.value - channel_setup(ch, value);
        if constexpr (std::is_same_v<std::decay_t<decltype(d)>, float>) {
          return std::abs(d) > 1e-6f;
        }
        else {
          return std::abs(d.x) > 1e-6f || std::abs(d.y) > 1e-6f;
        }
      };
      std::set<int> frames;
      fix_channels_walk(*owner, [&](uint64_t, int, auto &ch, auto &value) {
        using T = std::decay_t<decltype(ch.from_action_bones)>;
        if constexpr (std::is_same_v<T, float> || std::is_same_v<T, float2>) {
          const auto it = ch.actions.find(fix.name);
          if (it != ch.actions.end() && moves(&ch) && !ch.constant) {
            for (const auto &k : it->second) {
              if (k.frame > 0 && adds(ch, value, k)) {
                frames.insert(k.frame);
              }
            }
          }
        }
      });
      if (frames.empty()) {
        continue;
      }
      const FixUnder under_then = fix_under(before, owner_id, fix.name, frames);
      const FixUnder under_now = fix_under(doc, owner_id, fix.name, frames);
      owner = layer_find(doc, owner_id);
      std::map<uint64_t, size_t> channels;
      fix_channels_walk(*owner, [&](uint64_t id, int, auto &, auto &) { channels[id]++; });
      fix_channels_walk(*owner, [&](uint64_t id, int i, auto &ch, auto &value) {
        using T = std::decay_t<decltype(ch.from_action_bones)>;
        if constexpr (std::is_same_v<T, float> || std::is_same_v<T, float2>) {
          if (!ch.actions.contains(fix.name) || !moves(&ch) || ch.constant) {
            return;
          }
          for (auto &k : ch.actions[fix.name]) {
            const auto a = under_then.find(k.frame), b = under_now.find(k.frame);
            if (!adds(ch, value, k) || a == under_then.end() || b == under_now.end()) {
              continue;
            }
            const auto la = a->second.find(id), lb = b->second.find(id);
            /* A layer whose channels came or went in this step can't be matched channel by channel. */
            if (la == a->second.end() || lb == b->second.end() || la->second.size() != channels[id] ||
                lb->second.size() != channels[id])
            {
              continue;
            }
            const float2 d = la->second[size_t(i)] - lb->second[size_t(i)];
            if (d.x == 0.0f && d.y == 0.0f) {
              continue;
            }
            if constexpr (std::is_same_v<T, float>) {
              k.value += d.x;
            }
            else {
              k.value += d;
            }
            changed++;
          }
        }
      });
    }
  }
  if (changed > 0) {
    animation_evaluate(doc, doc.frame_current);
  }
  return changed;
}

int controller_spots_tidy(Document &doc)
{
  /* The box as the keys have it now. */
  controllers_update(doc);
  int removed = 0;
  for (const Layer *flat : document_layers_flat(doc)) {
    if (!flat->is_bone_layer()) {
      continue;
    }
    Layer &owner = *layer_find(doc, flat->id);
    for (Bone &knob : owner.bones) {
      if (!bone_is_controller(knob) || knob.controller_spots.empty()) {
        continue;
      }
      float2 lo, hi;
      controller_box(knob, lo, hi);
      /* A little slack: spots are stored as placed, a hair off an edge. */
      constexpr float SLACK = 1e-3f;
      removed += int(std::erase_if(knob.controller_spots, [&](const ControllerSpot &spot) {
        return !(spot.at.x >= lo.x - SLACK && spot.at.x <= hi.x + SLACK && spot.at.y >= lo.y - SLACK &&
                 spot.at.y <= hi.y + SLACK);
      }));
    }
  }
  return removed;
}

bool document_action_rename(Document &doc, uint64_t owner_id, const std::string &from, const std::string &to)
{
  Layer *owner = layer_find(doc, owner_id);
  if (!owner || from.empty() || to.empty() || from == to ||
      std::find(owner->actions.begin(), owner->actions.end(), from) == owner->actions.end() ||
      std::find(owner->actions.begin(), owner->actions.end(), to) != owner->actions.end() ||
      action_name_nested_owner(doc, *owner, to))
  {
    return false;
  }
  std::replace(owner->actions.begin(), owner->actions.end(), from, to);
  for (Bone &bone : owner->bones) {
    for (std::string *held : bone_held_action_names(bone)) {
      *held = *held == from ? to : *held;
    }
  }
  for (ActionPlay &a : owner->action_plays) {
    a.name = a.name == from ? to : a.name;
  }
  for (BoneFix &f : owner->bone_fixes) {
    f.name = f.name == from ? to : f.name;
  }
  owner_for_each_channel(*owner, [&](auto &ch, auto & /*value*/) {
    if (auto it = ch.actions.find(from); it != ch.actions.end()) {
      auto keys = std::move(it->second);
      ch.actions.erase(it);
      ch.actions[to] = std::move(keys);
    }
    if (auto it = ch.action_setup.find(from); it != ch.action_setup.end()) {
      auto key = std::move(it->second);
      ch.action_setup.erase(it);
      ch.action_setup[to] = std::move(key);
    }
  });
  if (doc.action == from && doc.action_layer == owner_id) {
    doc.action = to;
  }
  /* Drivers on its Frame, and those that read it. */
  const std::string frame_was = action_frame_path(from), frame_now = action_frame_path(to);
  const auto follow = [&](DriverRef &ref) {
    if (ref.layer == owner_id && ref.path == frame_was) {
      ref.path = frame_now;
    }
  };
  for (Driver &d : doc.drivers) {
    follow(d.target);
    for (DriverVar &v : d.vars) {
      follow(v.source);
    }
  }
  return true;
}

std::string bone_rename_refusal(const Document &doc, const Layer &owner, const Bone &bone, const std::string &to)
{
  if (std::string why = bone_rename_refusal(owner, bone, to); !why.empty() || to == bone.name) {
    return why;
  }
  /* The names armature_bone_renamed gives: its own actions', and its knob's sides' named after it. */
  std::vector<std::string> given;
  for (const char *other : {"", " 2"}) {
    if (std::find(owner.actions.begin(), owner.actions.end(), bone.name + other) != owner.actions.end()) {
      given.push_back(to + other);
    }
  }
  if (bone_is_controller(bone)) {
    for (const std::string &action : bone.controller_actions) {
      if (action.size() > bone.name.size() && action.compare(0, bone.name.size() + 1, bone.name + " ") == 0) {
        given.push_back(to + action.substr(bone.name.size()));
      }
    }
  }
  for (const std::string &name : given) {
    if (const Layer *other = action_name_nested_owner(doc, owner, name)) {
      return name + " is an action of " + other->name +
             ", a bone group around or inside this one: this bone's action named so would mix their keys";
    }
  }
  return "";
}

/* The Asset Shelf's poses name their bones: a renamed one is still posed by them, and one given its old name isn't. */
static void poses_bone_renamed(Document &doc, uint64_t owner_id, const std::string &from, const std::string &to)
{
  using json = nlohmann::ordered_json;
  for (PoseAsset &pose : doc.poses) {
    json j = json::parse(pose.pose, nullptr, false);
    const auto layers = j.is_object() ? j.find("layers") : j.end();
    if (!j.is_object() || layers == j.end() || !layers->is_array()) {
      continue;
    }
    bool changed = false;
    for (json &lj : *layers) {
      if (!lj.is_object() || !lj.contains("bones") || !lj["bones"].is_array() || !lj.contains("id") ||
          !lj["id"].is_number_unsigned() || lj["id"].get<uint64_t>() != owner_id)
      {
        continue;
      }
      const auto named = [](const json &bj, const std::string &name) {
        const auto it = bj.is_object() ? bj.find("name") : bj.end();
        return bj.is_object() && it != bj.end() && it->is_string() && it->get_ref<const std::string &>() == name;
      };
      json &bones = lj["bones"];
      if (std::none_of(bones.begin(), bones.end(), [&](const json &bj) { return named(bj, from); })) {
        continue;
      }
      /* (One under the new name is left from a bone deleted since.) */
      json kept = json::array();
      for (json &bj : bones) {
        if (!named(bj, to)) {
          kept.push_back(std::move(bj));
        }
      }
      for (json &bj : kept) {
        if (named(bj, from)) {
          bj["name"] = to;
        }
      }
      bones = std::move(kept);
      changed = true;
    }
    if (changed) {
      pose.pose = j.dump();
    }
  }
}

void armature_bone_renamed(Document &doc, uint64_t owner_id, const std::string &from, const std::string &to)
{
  if (from == to) {
    return;
  }
  for (const char *other : {"", " 2"}) {
    document_action_rename(doc, owner_id, from + other, to + other);
  }
  poses_bone_renamed(doc, owner_id, from, to);
  /* A knob's sides named after it ("Jaw Right") take its new name. */
  Layer *owner = layer_find(doc, owner_id);
  const Bone *knob = owner ? bone_find_by_name(*owner, to) : nullptr;
  if (!knob || !bone_is_controller(*knob)) {
    return;
  }
  const std::array<std::string, CONTROLLER_SIDES> sides = knob->controller_actions;
  for (const std::string &action : sides) {
    if (action.size() > from.size() && action.compare(0, from.size() + 1, from + " ") == 0) {
      document_action_rename(doc, owner_id, action, controller_action_name_free(*owner, to + action.substr(from.size())));
    }
  }
}

/* --- Fix actions that follow bones (BoneFix) ------------------------------------------------------------------ */

const BoneFix *bone_fix_find(const Layer &owner, const std::string &name)
{
  for (const BoneFix &f : owner.bone_fixes) {
    if (f.name == name) {
      return &f;
    }
  }
  return nullptr;
}

int bone_fix_ways(const Bone &bone)
{
  return bone_is_controller(bone) ? 2 : 1;
}

/* What traces a followed bone's line: a knob's place (frames), any other bone's turn. */
static bool bone_fix_traces(const Bone &bone, const void *ch)
{
  return bone_is_controller(bone) ? ch == &bone.position_keys : ch == &bone.angle_keys;
}

/* A channel's keys in action `name`: in the channel itself while that is the timeline edited. */
template<typename C> static const auto *bone_fix_keys(const C &ch, const std::string &name, bool edited)
{
  if (edited) {
    return &ch.keys;
  }
  const auto it = ch.actions.find(name);
  return it == ch.actions.end() ? nullptr : &it->second;
}

/* Samples keys (frame 0 the setup) at fractional frames, the channel made once. */
template<typename T> struct BoneFixSampler {
  Channel<T> c;
  BoneFixSampler(const std::vector<Key<T>> *keys, const T &setup)
  {
    const ChannelKeysQuiet scratch;
    if (keys) {
      c.keys = *keys;
    }
    channel_setup_key(c, setup);
  }
  T at(float t) const
  {
    const int f0 = int(std::floor(t));
    const float frac = t - float(f0);
    const T a = c.evaluate(frame_played(f0));
    return frac <= 0.0f ? a : a + (c.evaluate(f0 + 1) - a) * frac;
  }
};

static constexpr float BONE_FIX_STEP = 0.25f;
/* How far off its line a fix whose bones go more than one way along it reaches: it fades to nothing half its length
 * away (each way measured against how far it goes along the line). */
static constexpr float BONE_FIX_REACH = 0.5f;
/* What share of how far out a way is it can change along the line and still count as staying put. */
static constexpr float BONE_FIX_STILL = 0.05f;

/* A share (0 to 1) of a fix as `fade` shapes it. */
static float bone_fix_faded(float share, BoneFixFade fade)
{
  share = std::clamp(share, 0.0f, 1.0f);
  return fade == BoneFixFade::Smooth ? share * share * (3.0f - 2.0f * share) : share;
}

/* `now(i, axis)`: where bone `i` of `owner` is (its turn from its setup; a knob's frames on that axis). */
template<typename NowFn>
static BoneFixPlay bone_fix_play_with(const Layer &owner, const BoneFix &fix, bool edited, NowFn now)
{
  BoneFixPlay play;
  /* One way the bones go: on each sample of the line, where it is now, and what counts as no change. */
  struct Way {
    std::vector<float> line;
    float now = 0.0f, eps = 1e-3f;
  };
  std::vector<Way> ways;
  float end = 1.0f;
  std::vector<size_t> found;
  for (const uint64_t id : fix.follows) {
    for (size_t i = 0; i < owner.bones.size(); i++) {
      const Bone &b = owner.bones[i];
      if (b.id != id) {
        continue;
      }
      if (bone_is_controller(b)) {
        if (const auto *keys = bone_fix_keys(b.position_keys, fix.name, edited); keys && !keys->empty()) {
          end = std::max(end, float(keys->back().frame));
        }
      }
      else if (const auto *keys = bone_fix_keys(b.angle_keys, fix.name, edited); keys && !keys->empty()) {
        end = std::max(end, float(keys->back().frame));
      }
      found.push_back(i);
    }
  }
  play.end = end;
  /* A line of one frame is a pose: it plays as a way held still along a longer line does. */
  if (end < play.start || found.empty()) {
    return play;
  }
  const int samples = int(std::ceil((end - play.start) / BONE_FIX_STEP)) + 1;
  const auto t_of = [&](int s) { return std::min(play.start + float(s) * BONE_FIX_STEP, end); };
  for (const size_t i : found) {
    const Bone &b = owner.bones[i];
    if (bone_is_controller(b)) {
      const BoneFixSampler<float2> line(bone_fix_keys(b.position_keys, fix.name, edited),
                                        channel_setup(b.position_keys, b.transform));
      Way x, y;
      x.eps = y.eps = 1e-2f;
      x.now = now(i, 0);
      y.now = now(i, 1);
      for (int s = 0; s < samples; s++) {
        const float2 at = controller_frames_of(b, line.at(t_of(s)));
        x.line.push_back(at.x);
        y.line.push_back(at.y);
      }
      ways.push_back(std::move(x));
      ways.push_back(std::move(y));
    }
    else {
      const float setup = channel_setup(b.angle_keys, b.turn);
      const BoneFixSampler<float> line(bone_fix_keys(b.angle_keys, fix.name, edited), setup);
      Way w;
      w.now = now(i, 0);
      for (int s = 0; s < samples; s++) {
        w.line.push_back(line.at(t_of(s)) - setup);
      }
      ways.push_back(std::move(w));
    }
  }
  /* What stays put on the line, away from rest, says how much plays; what changes, where on it. */
  play.strength = 1.0f;
  bool away = false;
  std::vector<std::pair<const Way *, float>> moving;
  for (const Way &w : ways) {
    const auto [lo, hi] = std::minmax_element(w.line.begin(), w.line.end());
    /* A way barely changing next to how far it is out (Up held at 20, drifting to 20.3) stays put: measured as a move,
     * against its own small span, the least step off it would take the fix away. */
    const float out = std::max(std::abs(*lo), std::abs(*hi));
    if (*hi - *lo > std::max(w.eps, BONE_FIX_STILL * out)) {
      moving.push_back({&w, *hi - *lo});
    }
    else if (std::abs(w.line.front()) > w.eps) {
      play.strength *= bone_fix_faded(w.now / w.line.front(), fix.fade);
      away = true;
    }
  }
  if (moving.empty()) {
    /* Nothing changing along it and nothing away from rest (one frame made at rest): there is nowhere it plays. */
    play.strength = away ? play.strength : 0.0f;
    play.frame = end;
    return play;
  }
  /* The nearest point of the line, each way measured against how far it goes along it. */
  float best = std::numeric_limits<float>::max();
  for (int s = 0; s + 1 < samples || s == 0; s++) {
    const int n = std::min(s + 1, samples - 1);
    float along = 0.0f, length = 0.0f;
    for (const auto &[w, span] : moving) {
      const float a = w->line[size_t(s)], d = w->line[size_t(n)] - a;
      along += (w->now - a) * d / (span * span);
      length += d * d / (span * span);
    }
    const float u = length > 1e-12f ? std::clamp(along / length, 0.0f, 1.0f) : 0.0f;
    float off = 0.0f;
    for (const auto &[w, span] : moving) {
      const float a = w->line[size_t(s)], d = w->line[size_t(n)] - a;
      const float gap = (w->now - (a + d * u)) / span;
      off += gap * gap;
    }
    if (off < best - 1e-9f) {
      best = off;
      play.frame = t_of(s) + (t_of(n) - t_of(s)) * u;
    }
  }
  /* Going more than one way along it, the bones can leave the line: it fades as they go (a diagonal across a knob's box
   * would otherwise play all of it anywhere in the box). */
  if (moving.size() >= 2) {
    play.strength *= bone_fix_faded(1.0f - std::sqrt(best) / BONE_FIX_REACH, fix.fade);
  }
  return play;
}

std::string bone_fix_points_locked(const Document &doc)
{
  if (doc.action.empty() || doc.frame_current == 0) {
    return {};
  }
  const Layer *owner = layer_find(doc, doc.action_layer);
  const BoneFix *fix = owner ? bone_fix_find(*owner, doc.action) : nullptr;
  if (!fix) {
    return {};
  }
  bool at_rest = true;
  std::string bones;
  for (const uint64_t id : fix->follows) {
    const Bone *b = bone_find(*owner, id);
    if (!b) {
      continue;
    }
    bones += (bones.empty() ? "" : " and ") + b->name;
    if (bone_is_controller(*b)) {
      const float2 k = controller_knob_played(*owner, *b);
      at_rest = at_rest && std::abs(k.x) < 1e-2f && std::abs(k.y) < 1e-2f;
    }
    else {
      at_rest = at_rest && std::abs(b->turn - channel_setup(b->angle_keys, b->turn)) < 1e-3f;
    }
  }
  if (!at_rest && bone_fix_play(*owner, *fix, true).strength > 0.0f) {
    return {};
  }
  return fix->name + " plays nothing at this pose: move " + (bones.empty() ? std::string("its bones") : bones) +
         " to where it blends, or edit the main actions";
}

BoneFixPlay bone_fix_play(const Layer &owner, const BoneFix &fix, bool edited)
{
  return bone_fix_play_with(owner, fix, edited, [&](size_t i, int axis) {
    const Bone &b = owner.bones[i];
    if (bone_is_controller(b)) {
      const float2 at = controller_knob_played(owner, b);
      return axis == 0 ? at.x : at.y;
    }
    return b.turn - channel_setup(b.angle_keys, b.turn);
  });
}

bool bone_fix_has_line(const Layer &owner, const BoneFix &fix, bool edited)
{
  const auto away = [](const auto *keys, const auto &size) {
    return keys && std::any_of(keys->begin(), keys->end(), [&](const auto &k) { return k.frame != 0 && size(k.value) > 1e-4f; });
  };
  return std::any_of(owner.bones.begin(), owner.bones.end(), [&](const Bone &b) {
    if (std::find(fix.follows.begin(), fix.follows.end(), b.id) == fix.follows.end()) {
      return false;
    }
    return bone_is_controller(b) ?
               away(bone_fix_keys(b.position_keys, fix.name, edited), [](float2 v) { return length(v); }) :
               away(bone_fix_keys(b.angle_keys, fix.name, edited), [](float v) { return std::fabs(v); });
  });
}

/* Whether channel `ch` of `owner` moves one of the bones `fix` follows (its place, turn or size: the one tracing its
 * line and the rest), which the fix never moves; keys of theirs in it play only where it is edited. */
static bool bone_fix_tracing(const Layer &owner, const BoneFix &fix, const void *ch)
{
  for (const Bone &b : owner.bones) {
    if (std::find(fix.follows.begin(), fix.follows.end(), b.id) != fix.follows.end() &&
        (ch == &b.position_keys || ch == &b.angle_keys || ch == &b.scale_keys))
    {
      return true;
    }
  }
  return false;
}

bool bone_fix_line_of(const Layer &owner, const std::string &name, const Bone &bone, const void *ch)
{
  const BoneFix *fix = bone_fix_find(owner, name);
  return fix && std::find(fix->follows.begin(), fix->follows.end(), bone.id) != fix->follows.end() &&
         bone_fix_traces(bone, ch);
}

/* What a fix adds to a channel playing `play`: its key there less the setup, times how much plays (a yes/no channel
 * takes it whole once half there). The fix starts on frame 1: a channel first keyed later starts from its setup there,
 * not on frame 0. */
template<typename T>
static bool bone_fix_delta(const std::vector<Key<T>> &keys, const T &setup, const BoneFixPlay &play, bool constant,
                           T &r_delta)
{
  r_delta = setup - setup;
  if (keys.empty() || play.strength <= 0.0f || (constant && play.strength < 0.5f)) {
    return false;
  }
  const auto first = std::find_if(keys.begin(), keys.end(), [](const Key<T> &k) { return k.frame >= 1; });
  T d = setup - setup;
  if (first != keys.end() && first->frame > 1) {
    std::vector<Key<T>> held = keys;
    Key<T> start = *first;
    start.frame = 1;
    start.value = setup;
    held.insert(held.begin() + (first - keys.begin()), start);
    d = action_bone_sample(held, setup, play.frame, constant) - setup;
  }
  else {
    d = action_bone_sample(keys, setup, play.frame, constant) - setup;
  }
  r_delta = constant ? d : d * play.strength;
  return true;
}

static std::vector<std::pair<std::string, float>> bones_drive_frames(const Layer &owner, int frame,
                                                                     const std::vector<Bone> &bones,
                                                                     const std::vector<std::pair<size_t, float2>> &knobs_at);
static void action_play_on_bones(const Layer &owner, const std::string &name, float t, std::vector<Bone> &bones);

/* What the main actions play along a fix's line, for a Replace one (BoneFixBlend) to leave their own way between its
 * keyed poses out: on each frame of the line, the frame every main action is at with the bones it follows there and the
 * rest of the rig at rest, worked out as asked for. */
class FixMains {
 public:
  using Frames = std::vector<std::pair<std::string, float>>;

  /* `edited`: its keys are the timeline's. `shown`: the frame its bones are on now, where they are dragged to included. */
  FixMains(const Layer &owner, const BoneFix &fix, bool edited, int shown = INT32_MIN)
      : owner_(owner), fix_(fix), edited_(edited), shown_(shown)
  {
    for (const std::string &name : owner.actions) {
      if (!bone_fix_find(owner, name) && action_bone_of(owner, name)) {
        names_.insert(name);
      }
    }
  }

  /* Takes the bones as they are now: before anything on several threads asks. */
  void prepare()
  {
    if (prepared_) {
      return;
    }
    prepared_ = true;
    bones_ = owner_.bones;
    for (size_t i = 0; i < bones_.size(); i++) {
      const Bone &b = owner_.bones[i];
      if (std::find(fix_.follows.begin(), fix_.follows.end(), b.id) == fix_.follows.end()) {
        continue;
      }
      Followed f;
      f.bone = i;
      if (bone_is_controller(b)) {
        f.knob = std::make_unique<BoneFixSampler<float2>>(bone_fix_keys(b.position_keys, fix_.name, edited_),
                                                          channel_setup(b.position_keys, b.transform));
        f.knob_now = shown_ != INT32_MIN ? controller_knob_played(owner_, b) : float2();
      }
      else {
        f.turn = std::make_unique<BoneFixSampler<float>>(bone_fix_keys(b.angle_keys, fix_.name, edited_),
                                                         channel_setup(b.angle_keys, b.turn));
        f.turn_now = b.angle - b.setup_angle;
      }
      followed_.push_back(std::move(f));
    }
  }

  /* What `ch` is off its keys in the fix (`keys`) by on frame `t` of its line: nothing on a key, before the first (where
   * the fix starts, on frame 1) or past the last, where the main actions have it as they do. */
  template<typename T>
  T between(const Channel<T> &ch, const std::vector<Key<T>> &keys, const T &setup, float t)
  {
    if (ch.on_key_only || keys.empty() || t <= 1.0f || t >= float(keys.back().frame)) {
      return T{};
    }
    /* The main actions that move it (one keys every bone, most held still). */
    std::vector<std::pair<const std::string *, const std::vector<Key<T>> *>> movers;
    for (const auto &[name, main] : ch.actions) {
      if (names_.count(name) &&
          std::any_of(main.begin(), main.end(), [&](const Key<T> &k) { return k.frame > 0 && !(k.value == setup); }))
      {
        movers.push_back({&name, &main});
      }
    }
    if (movers.empty()) {
      return T{};
    }
    const auto added = [&](float at_frame) {
      T sum{};
      for (const auto &[name, at_t] : at(at_frame)) {
        for (const auto &[by, main] : movers) {
          if (*by == name) {
            sum += action_bone_sample(*main, setup, at_t, ch.constant) - setup;
          }
        }
      }
      return sum;
    };
    /* Its keys as the poses they show, the start (bone_fix_delta's) and the setup before it the main actions' own. */
    std::vector<Key<T>> own, poses;
    const T start = added(1.0f);
    for (const Key<T> &k : keys) {
      if (k.frame >= 1 && (own.empty() || own.back().frame < 1) && k.frame > 1) {
        Key<T> held = k;
        held.frame = 1;
        held.value = setup;
        own.push_back(held);
        held.value += start;
        poses.push_back(held);
      }
      own.push_back(k);
      poses.push_back(k);
      poses.back().value += k.frame <= 1 ? start : added(float(k.frame));
    }
    const T from_setup = setup + start;
    return action_bone_sample(poses, from_setup, t, ch.constant) - action_bone_sample(own, setup, t, ch.constant) -
           added(t);
  }

 private:
  struct Followed {
    size_t bone = 0;
    std::unique_ptr<BoneFixSampler<float2>> knob;
    std::unique_ptr<BoneFixSampler<float>> turn;
    float2 knob_now{0.0f, 0.0f};
    float turn_now = 0.0f;
  };

  const Frames &at(float t)
  {
    const std::lock_guard lock(mutex_);
    const auto [it, made] = frames_.try_emplace(t);
    if (!made) {
      return it->second;
    }
    prepare();
    for (Bone &b : bones_) {
      b.position = b.setup_position;
      b.angle = b.setup_angle;
      b.scale = bone_setup_scale(b);
    }
    Frames &played = it->second;
    std::vector<std::pair<size_t, float2>> knobs;
    /* As action_bone_actions_in_order has them, only as far as one turns or moves what plays another. */
    for (size_t round = 0; round <= names_.size(); round++) {
      knobs.clear();
      for (const Followed &f : followed_) {
        Bone &b = bones_[f.bone];
        const bool now = shown_ != INT32_MIN && t == float(shown_);
        if (f.knob) {
          const float2 frames = now ? f.knob_now : controller_frames_of(b, f.knob->at(t));
          b.position = bone_position_from_transform(b, controller_transform_of(b, frames));
          knobs.push_back({f.bone, frames});
        }
        else {
          b.angle = b.setup_angle + (now ? f.turn_now : f.turn->at(t));
        }
      }
      Frames ready = bones_drive_frames(owner_, owner_.pose_frame, bones_, knobs);
      std::erase_if(ready, [&](const auto &p) {
        return std::any_of(played.begin(), played.end(), [&](const auto &q) { return q.first == p.first; });
      });
      if (std::none_of(ready.begin(), ready.end(), [&](const auto &p) { return turns_another(p.first); })) {
        played.insert(played.end(), ready.begin(), ready.end());
        break;
      }
      Frames first;
      std::copy_if(ready.begin(), ready.end(), std::back_inserter(first), [&](const auto &p) {
        return std::none_of(ready.begin(), ready.end(), [&](const auto &other) {
          return action_bone_action_turns(owner_, other.first, p.first);
        });
      });
      for (const auto &[name, at_t] : first.empty() ? ready : first) {
        action_play_on_bones(owner_, name, at_t, bones_);
        played.push_back({name, at_t});
      }
    }
    return played;
  }

  bool turns_another(const std::string &name)
  {
    const auto [it, made] = turns_.try_emplace(name, false);
    if (made) {
      it->second = std::any_of(names_.begin(), names_.end(),
                               [&](const std::string &other) { return action_bone_action_turns(owner_, name, other); });
    }
    return it->second;
  }

  const Layer &owner_;
  const BoneFix fix_;
  const bool edited_;
  const int shown_;
  bool prepared_ = false;
  std::set<std::string> names_;
  std::vector<Bone> bones_;
  std::vector<Followed> followed_;
  std::mutex mutex_;
  /* (A map: what at() hands out stays where it is as more are added.) */
  std::map<float, Frames> frames_;
  std::map<std::string, bool> turns_;
};

static std::shared_ptr<FixMains> fix_mains_edited(const Document &doc)
{
  const Layer *owner = doc.action.empty() ? nullptr : layer_find(doc, doc.action_layer);
  const BoneFix *fix = owner ? bone_fix_find(*owner, doc.action) : nullptr;
  if (!fix || fix->blend != BoneFixBlend::Replace) {
    return nullptr;
  }
  auto mains = std::make_shared<FixMains>(*owner, *fix, true);
  mains->prepare();
  return mains;
}

template<typename T> static T fix_between_edited(FixMains *mains, const Channel<T> &ch, int frame)
{
  if (!mains || !ch.animated() || frame <= 1 || ch.key_at(frame)) {
    return T{};
  }
  return mains->between(ch, ch.keys, ch.evaluate(0), float(frame));
}

FixBetween::FixBetween(const Document &doc) : mains_(fix_mains_edited(doc)) {}

float FixBetween::at(const Channel<float> &ch, int frame) const
{
  return fix_between_edited(mains_.get(), ch, frame);
}

float2 FixBetween::at(const Channel<float2> &ch, int frame) const
{
  return fix_between_edited(mains_.get(), ch, frame);
}

std::string bone_fix_name(const Layer &owner, const BoneFix &fix, bool edited, int frame)
{
  std::vector<std::string> names;
  std::vector<std::string> bones;
  for (const uint64_t id : fix.follows) {
    const Bone *b = nullptr;
    for (const Bone &o : owner.bones) {
      b = o.id == id ? &o : b;
    }
    if (!b) {
      continue;
    }
    bones.push_back(b->name);
    if (bone_is_controller(*b)) {
      const auto *keys = bone_fix_keys(b->position_keys, fix.name, edited);
      if (!keys || keys->empty()) {
        continue;
      }
      const BoneFixSampler<float2> line(keys, channel_setup(b->position_keys, b->transform));
      const float2 at = controller_frames_of(*b, line.at(float(frame >= 0 ? frame : keys->back().frame)));
      /* Up or Down first, as said aloud ("up and right"). */
      for (const auto &[v, plus, minus] : {std::tuple(at.y, CONTROLLER_UP, CONTROLLER_DOWN),
                                           std::tuple(at.x, CONTROLLER_RIGHT, CONTROLLER_LEFT)})
      {
        const int side = v > 1e-2f ? plus : v < -1e-2f ? minus : -1;
        if (side >= 0 && size_t(side) < b->controller_actions.size() && !b->controller_actions[size_t(side)].empty()) {
          names.push_back(b->controller_actions[size_t(side)]);
        }
      }
    }
    else {
      const auto *keys = bone_fix_keys(b->angle_keys, fix.name, edited);
      if (!keys || keys->empty()) {
        continue;
      }
      const float setup = channel_setup(b->angle_keys, b->turn);
      const BoneFixSampler<float> line(keys, setup);
      const float turn = line.at(float(frame >= 0 ? frame : keys->back().frame)) - setup;
      if (std::abs(turn) > 1e-3f) {
        /* The action turning it that way. */
        for (const std::string &a : owner.actions) {
          if (controller_dial_of_action(owner, a) != b) {
            continue;
          }
          const auto *ak = b->angle_keys.actions.count(a) ? &b->angle_keys.actions.at(a) : nullptr;
          if (ak && !ak->empty() && (ak->back().value - ak->front().value) * turn > 0.0f) {
            names.push_back(a);
            break;
          }
        }
      }
    }
  }
  if (names.empty()) {
    std::string out;
    for (const std::string &n : bones) {
      out += (out.empty() ? "" : " and ") + n;
    }
    return (out.empty() ? std::string("Bone") : out) + " Fix";
  }
  /* "Bone Up and Right": a later name sharing the first's first word drops it. */
  const std::string first_word = names[0].substr(0, names[0].find(' '));
  std::string out = names[0];
  for (size_t k = 1; k < names.size(); k++) {
    std::string n = names[k];
    if (n.size() > first_word.size() + 1 && n.compare(0, first_word.size() + 1, first_word + " ") == 0) {
      n = n.substr(first_word.size() + 1);
    }
    out += " and " + n;
  }
  return out;
}

/* Where followed bone `b` is on `frame` of `fix`: a knob's frames, or {turn from setup, 0}. */
static float2 bone_fix_at(const Bone &b, const BoneFix &fix, bool edited, float frame)
{
  if (bone_is_controller(b)) {
    return controller_frames_of(b, BoneFixSampler<float2>(bone_fix_keys(b.position_keys, fix.name, edited),
                                                          channel_setup(b.position_keys, b.transform))
                                       .at(frame));
  }
  const float setup = channel_setup(b.angle_keys, b.turn);
  return {BoneFixSampler<float>(bone_fix_keys(b.angle_keys, fix.name, edited), setup).at(frame) - setup, 0.0f};
}

std::vector<BoneFixKnobLine> bone_fix_knob_lines(const Document &doc, const Layer &owner, const Bone &knob)
{
  std::vector<BoneFixKnobLine> out;
  if (!bone_is_controller(knob)) {
    return out;
  }
  for (const BoneFix &fix : owner.bone_fixes) {
    if (std::find(fix.follows.begin(), fix.follows.end(), knob.id) == fix.follows.end()) {
      continue;
    }
    BoneFixKnobLine line;
    line.name = fix.name;
    line.edited = owner.id == doc.action_layer && doc.action == fix.name;
    const BoneFixPlay play = bone_fix_play(owner, fix, line.edited);
    for (float t = play.start;; t = std::min(t + BONE_FIX_STEP, play.end)) {
      line.points.push_back(bone_fix_at(knob, fix, line.edited, t));
      if (t >= play.end) {
        break;
      }
    }
    line.now = bone_fix_at(knob, fix, line.edited, play.frame);
    line.strength = action_muted(owner, fix.name) ? 0.0f : play.strength;
    out.push_back(std::move(line));
  }
  return out;
}

std::string bone_fix_pose_label(const Layer &owner, const BoneFix &fix, bool edited, float frame)
{
  std::string out;
  const auto add = [&](const std::string &part) { out += (out.empty() ? "" : " \xC2\xB7 ") + part; };
  for (const uint64_t id : fix.follows) {
    const Bone *b = nullptr;
    for (const Bone &o : owner.bones) {
      b = o.id == id ? &o : b;
    }
    if (!b) {
      continue;
    }
    const std::string who = fix.follows.size() > 1 ? b->name + " " : std::string();
    const float2 at = bone_fix_at(*b, fix, edited, frame);
    if (bone_is_controller(*b)) {
      add(who + (at.y < -1e-2f ? "Down " : "Up ") + std::to_string(int(std::lround(std::abs(at.y)))));
      add(std::string(at.x < -1e-2f ? "Left " : "Right ") + std::to_string(int(std::lround(std::abs(at.x)))));
    }
    else {
      add(who + std::to_string(int(std::lround(at.x * 180.0f / PI))) + "\xC2\xB0");
    }
  }
  return out;
}

std::string bone_fix_bone_ways(const Layer &owner, const BoneFix &fix, uint64_t bone, bool edited)
{
  const Bone *b = nullptr;
  for (const Bone &o : owner.bones) {
    b = o.id == bone ? &o : b;
  }
  if (!b) {
    return {};
  }
  const BoneFixPlay play = bone_fix_play(owner, fix, edited);
  const float2 at = bone_fix_at(*b, fix, edited, play.end);
  std::string out;
  const auto add = [&](const char *part) { out += (out.empty() ? "" : " \xC2\xB7 ") + std::string(part); };
  if (bone_is_controller(*b)) {
    if (std::abs(at.y) > 1e-2f) {
      add(at.y > 0.0f ? "Up" : "Down");
    }
    if (std::abs(at.x) > 1e-2f) {
      add(at.x > 0.0f ? "Right" : "Left");
    }
  }
  else if (std::abs(at.x) > 1e-3f) {
    add(at.x > 0.0f ? "Counterclockwise" : "Clockwise");
  }
  return out;
}

/* `base`, or with " 2", " 3", ... where taken by another action of `owner` (not `self`). */
static std::string bone_fix_unique(const Layer &owner, const std::string &base, const std::string &self)
{
  /* Nor a bone's name, or its name and " 2": those name the bone's own actions (its turns). */
  const auto turn_name = [&](const std::string &n) {
    return bone_find_by_name(owner, n) ||
           (n.size() > 2 && n.compare(n.size() - 2, 2, " 2") == 0 && bone_find_by_name(owner, n.substr(0, n.size() - 2)));
  };
  const auto taken = [&](const std::string &n) {
    return turn_name(n) || (n != self && std::find(owner.actions.begin(), owner.actions.end(), n) != owner.actions.end());
  };
  std::string name = base;
  for (int i = 2; taken(name); i++) {
    name = base + " " + std::to_string(i);
  }
  return name;
}

std::string document_bone_fix_new(Document &doc, uint64_t owner_id, const std::vector<uint64_t> &follows)
{
  Layer *owner = layer_find(doc, owner_id);
  if (!owner || !owner->is_bone_layer()) {
    return {};
  }
  BoneFix fix;
  fix.blend = BoneFixBlend::Replace;
  for (const uint64_t id : follows) {
    if (bone_find(*owner, id) && std::find(fix.follows.begin(), fix.follows.end(), id) == fix.follows.end()) {
      fix.follows.push_back(id);
    }
  }
  if (fix.follows.empty()) {
    return {};
  }
  /* Made from the mainline: back there first, so the bones are where it shows them. */
  document_set_action(doc, 0, "");
  animation_record(doc);
  owner = layer_find(doc, owner_id);
  fix.name = " new fix";
  /* Its line starts where the bones are now: keyed on frame 1, their setup on 0. */
  for (const uint64_t id : fix.follows) {
    Bone &b = *bone_find(*owner, id);
    const auto start = [&](auto &ch, const auto &value) {
      const ChannelKeysQuiet scratch;
      std::decay_t<decltype(ch)> c;
      c.set_key(0, channel_setup(ch, value));
      c.set_key(1, value - ch.from_action_bones);
      ch.actions[fix.name] = c.keys;
    };
    if (bone_is_controller(b)) {
      /* A knob where its actions play: an independent one rides its Knob Parent, as the fix will measure it. */
      const ChannelKeysQuiet scratch;
      Channel<float2> c;
      c.set_key(0, channel_setup(b.position_keys, b.transform));
      c.set_key(1, controller_transform_of(b, controller_knob_played(*owner, b)));
      b.position_keys.actions[fix.name] = c.keys;
    }
    else {
      start(b.angle_keys, b.turn);
    }
  }
  const std::string name = bone_fix_unique(*owner, bone_fix_name(*owner, fix, false, 1));
  owner_for_each_channel(*owner, [&](auto &ch, auto & /*value*/) {
    if (auto it = ch.actions.find(fix.name); it != ch.actions.end()) {
      auto keys = std::move(it->second);
      ch.actions.erase(it);
      ch.actions[name] = std::move(keys);
    }
  });
  fix.name = name;
  owner->actions.push_back(name);
  owner->bone_fixes.push_back(fix);
  document_set_action(doc, owner_id, name);
  doc.frame_current = 1;
  animation_evaluate(doc, doc.frame_current);
  return name;
}

/* The fix that is `fix`'s own mirror image on the other side's bones (`follows`, in its order), empty when none is: with several on the
 * same bones, one named as it is for the other side, else one that ends the mirrored way, else the first none of the others has. */
static std::string bone_fix_partner(const Document &doc, const Layer &owner, const BoneFix &fix, const std::vector<uint64_t> &follows)
{
  const auto as_set = [](std::vector<uint64_t> ids) {
    std::sort(ids.begin(), ids.end());
    return ids;
  };
  const std::vector<uint64_t> own = as_set(fix.follows), other = as_set(follows);
  std::vector<const BoneFix *> mine, theirs;
  for (const BoneFix &f : owner.bone_fixes) {
    if (as_set(f.follows) == own) {
      mine.push_back(&f);
    }
    if (as_set(f.follows) == other) {
      theirs.push_back(&f);
    }
  }
  /* Which way each bone of `fix` goes, on the other side. */
  const auto ways = [&](const BoneFix &f, bool mirrored) {
    const bool edited = doc.action == f.name && doc.action_layer == owner.id;
    const float end = bone_fix_play(owner, f, edited).end;
    std::vector<std::array<int, 2>> out;
    for (const uint64_t id : fix.follows) {
      const Bone *b = bone_find(owner, mirrored ? id : bone_mirror_id(owner, id));
      const float2 at = b ? bone_fix_at(*b, f, edited, end) : float2();
      const float least = b && bone_is_controller(*b) ? 1e-2f : 1e-3f;
      const auto sign = [&](float v) { return v > least ? 1 : v < -least ? -1 : 0; };
      out.push_back({mirrored ? -sign(at.x) : sign(at.x), sign(at.y)});
    }
    return out;
  };
  const auto named_for_it = [&](const BoneFix &m, const BoneFix &t) {
    const Bone *first = bone_find(owner, m.follows.front());
    const std::string to = action_mirror_name(m.name, first ? first->name : std::string());
    return !m.auto_name && to != m.name && t.name == to;
  };
  std::vector<bool> taken(theirs.size());
  std::vector<const BoneFix *> partner(mine.size());
  const auto pair = [&](auto &&fits) {
    for (size_t m = 0; m < mine.size(); m++) {
      for (size_t t = 0; t < theirs.size() && !partner[m]; t++) {
        if (!taken[t] && theirs[t] != mine[m] && fits(*mine[m], *theirs[t])) {
          partner[m] = theirs[t];
          taken[t] = true;
        }
      }
    }
  };
  pair(named_for_it);
  pair([&](const BoneFix &m, const BoneFix &t) { return ways(m, true) == ways(t, false); });
  /* (Following bones of both sides, the others are none of its.) */
  if (own != other) {
    pair([](const BoneFix &, const BoneFix &) { return true; });
  }
  for (size_t m = 0; m < mine.size(); m++) {
    if (mine[m]->name == fix.name) {
      return partner[m] ? partner[m]->name : std::string();
    }
  }
  return {};
}

std::string document_bone_fix_mirror(Document &doc, uint64_t owner_id, const std::string &name, bool *r_replaced)
{
  if (r_replaced) {
    *r_replaced = false;
  }
  Layer *owner = layer_find(doc, owner_id);
  const BoneFix *found = owner ? bone_fix_find(*owner, name) : nullptr;
  if (!found) {
    return {};
  }
  const BoneFix fix = *found;
  BoneFix mirrored = fix;
  bool sided = false;
  for (uint64_t &id : mirrored.follows) {
    const uint64_t other = bone_mirror_id(*owner, id);
    sided = sided || other != id;
    id = other;
  }
  if (!sided) {
    return {};
  }
  /* (In its place among the fixes, which says whose it is where several go the same way.) */
  const std::string was = bone_fix_partner(doc, *owner, fix, mirrored.follows);
  const size_t place = size_t(std::find_if(owner->bone_fixes.begin(), owner->bone_fixes.end(), [&](const BoneFix &f) { return f.name == was; }) -
                              owner->bone_fixes.begin());
  if (!was.empty()) {
    document_action_delete(doc, owner_id, was);
    if (r_replaced) {
      *r_replaced = true;
    }
  }
  const std::string made = bone_fix_unique(*layer_find(doc, owner_id), " mirrored fix");
  document_action_mirror(doc, owner_id, fix.name, made);
  owner = layer_find(doc, owner_id);
  mirrored.name = made;
  const auto put = owner->bone_fixes.insert(owner->bone_fixes.begin() + ptrdiff_t(std::min(place, owner->bone_fixes.size())), mirrored);
  std::string named = bone_fix_name(*owner, *put);
  if (!fix.auto_name) {
    const Bone *first = bone_find(*owner, fix.follows.front());
    named = action_mirror_name(fix.name, first ? first->name : std::string());
    named = named == fix.name ? fix.name + " Mirrored" : named;
  }
  named = bone_fix_unique(*owner, named, made);
  document_action_rename(doc, owner_id, made, named);
  animation_evaluate(doc, doc.frame_current);
  return named;
}

bool document_bone_fix_follow(Document &doc, uint64_t owner_id, const std::string &name, uint64_t bone, bool follow)
{
  Layer *owner = layer_find(doc, owner_id);
  BoneFix *fix = owner ? const_cast<BoneFix *>(bone_fix_find(*owner, name)) : nullptr;
  Bone *b = owner ? bone_find(*owner, bone) : nullptr;
  if (!fix || !b) {
    return false;
  }
  const auto at = std::find(fix->follows.begin(), fix->follows.end(), bone);
  if (follow == (at != fix->follows.end())) {
    return false;
  }
  if (follow) {
    fix->follows.push_back(bone);
    return true;
  }
  fix->follows.erase(at);
  /* Its line's keys would play as the fix. */
  const bool edited = doc.action == name && doc.action_layer == owner_id;
  const auto drop = [&](auto &ch) {
    if (edited) {
      ch.keys.clear();
    }
    else {
      ch.actions.erase(name);
    }
  };
  /* Its keys gone from the timeline shown, it is at its setup: where its line left it, frame 0 would take for that. */
  if (bone_is_controller(*b)) {
    drop(b->position_keys);
    if (edited) {
      b->position = b->setup_position;
      b->transform = {};
      b->position_keys.last = {};
    }
  }
  else {
    drop(b->angle_keys);
    if (edited) {
      b->angle = b->setup_angle;
      b->turn = 0.0f;
      b->angle_keys.last = 0.0f;
    }
  }
  animation_evaluate(doc, doc.frame_current);
  return true;
}

/* The frame each action bone action is at with `owner`'s bones as `bones` has them (own values, posed on `frame`), but the
 * knobs of `knobs_at` (by bone), given where they play. */
static std::vector<std::pair<std::string, float>> bones_drive_frames(const Layer &owner, int frame,
                                                                     const std::vector<Bone> &bones,
                                                                     const std::vector<std::pair<size_t, float2>> &knobs_at)
{
  std::vector<float> turns;
  std::vector<float2> knobs, slides, sizes;
  Layer posed;
  for (size_t i = 0; i < bones.size(); i++) {
    const Bone &b = bones[i];
    turns.push_back(b.angle - owner.bones[i].setup_angle);
    slides.push_back(bone_transform_from_position(owner.bones[i], b.position));
    sizes.push_back(b.scale);
    const auto given = std::find_if(knobs_at.begin(), knobs_at.end(), [&](const auto &k) { return k.first == i; });
    if (given != knobs_at.end()) {
      knobs.push_back(given->second);
    }
    else if (!bone_is_controller(b)) {
      knobs.push_back({});
    }
    else if (!b.controller_knob_independent && b.constraints.empty()) {
      knobs.push_back(controller_knob_clamped(b));
    }
    else {
      /* (Where its constraints have it: all of them posed.) */
      if (posed.bones.empty()) {
        posed.type = owner.type;
        posed.pose_frame = frame;
        posed.bones = bones;
      }
      knobs.push_back(controller_knob_played(posed, b));
    }
  }
  return action_bone_frames_for(owner, turns, knobs, slides, sizes);
}

/* What main action `name` at frame `t` adds to `owner`'s bones, put on `bones` (never on the bone that plays it). */
static void action_play_on_bones(const Layer &owner, const std::string &name, float t, std::vector<Bone> &bones)
{
  const auto setup_of = [](const auto &ch, const auto &value) { return channel_setup(ch, value); };
  const Bone *by = action_bone_of(owner, name);
  const void *driver = by ? bone_drive_channel(*by, action_bone_drive(owner, name)) : nullptr;
  for (size_t j = 0; j < bones.size(); j++) {
    const Bone &src = owner.bones[j];
    Bone &b = bones[j];
    if (const auto it = src.position_keys.actions.find(name);
        it != src.position_keys.actions.end() && &src.position_keys != driver)
    {
      const float2 setup = setup_of(src.position_keys, src.transform);
      b.position += rotate(action_bone_sample(it->second, setup, t) - setup, src.setup_angle);
    }
    if (&src.angle_keys != driver) {
      if (const auto it = src.angle_keys.actions.find(name); it != src.angle_keys.actions.end()) {
        const float setup = setup_of(src.angle_keys, src.turn);
        b.angle += action_bone_sample(it->second, setup, t) - setup;
      }
    }
    if (const auto it = src.scale_keys.actions.find(name);
        it != src.scale_keys.actions.end() && &src.scale_keys != driver)
    {
      const float2 setup = setup_of(src.scale_keys, src.scale);
      b.scale += action_bone_sample(it->second, setup, t) - setup;
    }
  }
}

void action_bone_actions_add_at(const Layer &owner, int frame, std::vector<Bone> &bones, bool on_path,
                                const std::vector<ActionBonesInside> &inside, const std::string &edited)
{
  if (frame == 0 || owner.actions.empty() || bones.size() != owner.bones.size()) {
    return;
  }
  /* Every driving bone's angle on that frame picks its action's frame first, as on the frame shown. */
  ActionOwnLengths lengths;
  const auto playing_now = [&] {
    std::vector<std::pair<std::string, float>> now = bones_drive_frames(owner, frame, bones, {});
    action_own_frames(owner, frame, lengths, now);
    return now;
  };
  /* Each bone the actions can move, its own layer's with its keys, and where it is worked out. */
  std::vector<std::pair<const Bone *, Bone *>> moved;
  for (size_t j = 0; j < bones.size(); j++) {
    moved.emplace_back(&owner.bones[j], &bones[j]);
  }
  for (const ActionBonesInside &in : inside) {
    for (size_t j = 0; in.bones && j < std::min(in.bones->size(), in.layer->bones.size()); j++) {
      moved.emplace_back(&in.layer->bones[j], &(*in.bones)[j]);
    }
  }
  std::vector<float2> keyed;
  for (const auto &[from, to] : moved) {
    keyed.push_back(to->position);
  }
  /* The action bones' own angles: they pick the frames, so nothing else moves them. */
  std::set<const void *> driving, action_bones;
  for (const std::string &name : owner.actions) {
    if (const Bone *b = action_bone_of(owner, name)) {
      driving.insert(bone_drive_channel(*b, action_bone_drive(owner, name)));
      action_bones.insert({&b->position_keys, &b->angle_keys, &b->scale_keys});
    }
  }
  /* A fix never moves an action bone (its keys of one show only while it is edited), nor a bone it follows. */
  const auto fix_leaves = [&](const BoneFix &fix, const void *ch) {
    return action_bones.count(ch) > 0 || bone_fix_tracing(owner, fix, ch);
  };
  /* Adds `change(keys, setup, constant)` to each channel the actions can move: its own bones and those of the layers
   * inside, then the layers moved themselves. */
  const auto move_all = [&](const auto &change) {
    const auto move_bones = [&](const std::vector<Bone> &from, std::vector<Bone> &to) {
      for (size_t j = 0; j < std::min(from.size(), to.size()); j++) {
        const Bone &src = from[j];
        to[j].position += rotate(change(src.position_keys, channel_setup(src.position_keys, src.transform), false),
                                 src.setup_angle);
        to[j].angle += change(src.angle_keys, channel_setup(src.angle_keys, src.turn), false);
        to[j].scale += change(src.scale_keys, channel_setup(src.scale_keys, src.scale), false);
      }
    };
    move_bones(owner.bones, bones);
    for (const ActionBonesInside &in : inside) {
      if (in.bones) {
        move_bones(in.layer->bones, *in.bones);
      }
      if (in.place) {
        const auto move = [&](const auto &ch, const auto &value, auto &r_value) {
          r_value += change(ch, channel_setup(ch, value), ch.constant);
        };
        move(in.layer->position_keys, in.layer->position, in.place->position);
        move(in.layer->rotation_keys, in.layer->rotation, in.place->rotation);
        move(in.layer->scale_keys, in.layer->scale, in.place->scale);
        move(in.layer->shear_keys, in.layer->shear, in.place->shear);
      }
    }
  };
  /* A fix that follows bones, from where they are on that frame by then. */
  const auto play_fix = [&](const BoneFix &fix) {
    const BoneFixPlay at = bone_fix_play_with(owner, fix, false, [&](size_t i, int axis) {
      if (bone_is_controller(owner.bones[i])) {
        const float2 k = controller_frames_of(owner.bones[i], bone_transform_from_position(owner.bones[i], bones[i].position));
        return axis == 0 ? k.x : k.y;
      }
      return bones[i].angle - owner.bones[i].setup_angle;
    });
    if (at.strength <= 0.0f) {
      return;
    }
    FixMains mains(owner, fix, false);
    move_all([&](const auto &ch, const auto &setup, bool constant) {
      auto d = setup - setup;
      const auto it = ch.actions.find(fix.name);
      if (it == ch.actions.end() || fix_leaves(fix, &ch)) {
        return d;
      }
      if (bone_fix_delta(it->second, setup, at, constant, d) && fix.blend == BoneFixBlend::Replace) {
        d += mains.between(ch, it->second, setup, at.frame) * (constant ? 1.0f : at.strength);
      }
      return d;
    });
  };
  const auto playing_and_fixes = [&] {
    std::vector<std::pair<std::string, float>> now = playing_now();
    for (const BoneFix &fix : owner.bone_fixes) {
      if (!action_muted(owner, fix.name)) {
        now.push_back({fix.name, 0.0f});
      }
    }
    return now;
  };
  action_bone_actions_in_order(owner, playing_and_fixes, [&](const std::string &name, float t) {
    if (const BoneFix *fix = bone_fix_find(owner, name)) {
      play_fix(*fix);
      return;
    }
    const Bone *by = action_bone_of(owner, name);
    const void *driver = by ? bone_drive_channel(*by, action_bone_drive(owner, name)) : nullptr;
    move_all([&](const auto &ch, const auto &setup, bool constant) {
      const auto it = ch.actions.find(name);
      if (it == ch.actions.end() || static_cast<const void *>(&ch) == driver) {
        return setup - setup;
      }
      return action_bone_sample(it->second, setup, t, constant) - setup;
    });
  });
  /* A Replace fix being edited: what it shows between its keys, which `bones` were given by. */
  if (const BoneFix *fix = edited.empty() ? nullptr : bone_fix_find(owner, edited);
      fix && fix->blend == BoneFixBlend::Replace)
  {
    FixMains mains(owner, *fix, true);
    move_all([&](const auto &ch, const auto &setup, bool) {
      return fix_leaves(*fix, &ch) ? setup - setup : fix_between_edited(&mains, ch, frame);
    });
  }
  /* On Path: its keys hold where it is, as on the frame shown. */
  for (size_t j = 0; on_path && j < moved.size(); j++) {
    if (channel_on_path_at(moved[j].first->position_keys, frame)) {
      moved[j].second->position = keyed[j];
    }
  }
}

static bool has_action_bone_actions(const Document &doc)
{
  for (const Layer *layer : document_layers_flat(doc)) {
    if (layer->is_bone_layer() && (!layer->action_plays.empty() || !layer->bone_fixes.empty()) &&
        !layer->actions.empty())
    {
      return true;
    }
    for (const std::string &name : layer->actions) {
      if (layer->is_bone_layer() && action_bone_of(*layer, name)) {
        return true;
      }
    }
  }
  return false;
}

void animation_refresh_action_bones(Document &doc)
{
  OANIM_PROFILE("animation_refresh_action_bones");
  if (!doc.action_bones_applied && !has_action_bone_actions(doc)) {
    return;
  }
  /* Take off what was added (from the value and its recorded value alike), then work it out again
   * from the bones as they are now. Always, whatever `action_bones_applied` says: a drag puts the bones
   * back as they were when it began every update, their action bone offsets with them (an action bone
   * turned past its action's end and then back the other way kept the end pose). Only the few layers
   * with action bone action data are looked at: found now, or kept by a bone drag. */
  std::unordered_set<const Layer *> involved;
  if (g_drag_doc == &doc) {
    g_action_bone_layers = &g_drag_layers;
  }
  else {
    find_action_bone_layers(doc, involved);
    g_action_bone_layers = &involved;
  }
  for (const Layer *layer : *g_action_bone_layers) {
    colors_edited_whole(const_cast<Layer &>(*layer), true);
  }
  layers_for_each_channel_if(doc.layers, action_bones_added, [&](auto &ch, auto &value) {
    value -= ch.from_action_bones + ch.fix_between;
    ch.last -= ch.from_action_bones + ch.fix_between;
    ch.from_action_bones = {};
    ch.fix_between = {};
    ch.action_bone_live = false;
    ch.action_played = {};
    ch.action_slope = {};
  });
  doc.action_bones_applied = false;
  apply_action_bone_actions(doc, doc.frame_current);
  g_action_bone_layers = nullptr;
}

void animation_drag_refresh(Document &doc)
{
  animation_refresh_action_bones(doc);
  /* (On top of what the actions add, as on any frame.) */
  if (drivers_evaluate(doc)) {
    animation_refresh_action_bones(doc);
    drivers_evaluate(doc);
  }
  bone_outer_parents_update(doc);
  follow_points_update(doc);
  shape_limits_update(doc);
  /* As a frame shown settles them: else a drag drew what the pose read an update before (a head turn moving the eye a
   * pupil's knob looks in), right only once dropped. */
  action_bones_settle(doc);
}

void animation_action_bone_drag_begin(Document &doc)
{
  g_drag_layers.clear();
  find_action_bone_layers(doc, g_drag_layers);
  g_drag_doc = &doc;
}

std::unordered_set<uint64_t> animation_action_bone_drag_layers()
{
  std::unordered_set<uint64_t> ids;
  for (const Layer *l : g_drag_layers) {
    ids.insert(l->id);
  }
  return ids;
}

void animation_action_bone_drag_end()
{
  g_drag_doc = nullptr;
  g_drag_layers.clear();
}

static void apply_action_bone_actions_playing(Document &doc, int frame);

static void switches_clear_rig(std::vector<Layer> &layers)
{
  for (Layer &layer : layers) {
    layer.switch_rig_set = false;
    switches_clear_rig(layer.children);
  }
}

/* Action bone actions, then who wins on every switch (anim/switch.hh): a switch's pick is never added. */
static void apply_action_bone_actions(Document &doc, int frame)
{
  /* Each action plays into the layers with action bone action data only, found once for them all. */
  std::unordered_set<const Layer *> involved;
  const bool own = g_action_bone_layers == nullptr;
  if (own) {
    find_action_bone_layers(doc, involved);
    g_action_bone_layers = &involved;
  }
  /* Keys can't change while a bone is dragged. */
  if (g_drag_doc != &doc) {
    controllers_update(doc);
  }
  switches_clear_rig(doc.layers);
  frame_drawings_clear_action(doc.layers);
  apply_action_bone_actions_playing(doc, frame);
  for (const Layer *layer : *g_action_bone_layers) {
    colors_added_stop(const_cast<Layer &>(*layer));
  }
  if (own) {
    g_action_bone_layers = nullptr;
  }
  switches_resolve(doc, frame);
  frame_drawings_show(doc);
}

static void apply_action_bone_actions_playing(Document &doc, int frame)
{
  /* The setup frame (0) is the rig at rest: turning an action bone there sets its rest angle and plays
   * nothing (and bones don't bend the drawing there either). `frame`: the one evaluated
   * (switching timelines evaluates frame 0 while another is shown). */
  if (frame == 0) {
    return;
  }
  /* While an action is edited, a bone layer outside its owner holds its setup pose (evaluate_layers), where nothing
   * plays: its actions neither move it nor what they key inside the owner. */
  const uint64_t open = action_open_owner(doc);
  /* Editing an action bone action, the others play under it, for it to key their bones. */
  for (const Layer *flat : document_layers_flat(doc)) {
    if (!flat->is_bone_layer() || flat->actions.empty()) {
      continue;
    }
    if (open != 0 && !layer_inside(doc, flat->id, open)) {
      continue;
    }
    Layer &owner = *layer_find(doc, flat->id);
    /* Every driving bone's angle picks its frame first, before any action moves bones (but those that
     * turn it: see action_bone_actions_in_order). */
    std::vector<std::pair<std::string, float>> frames;
    ActionOwnLengths lengths;
    const auto playing_now = [&] {
      std::vector<std::pair<std::string, float>> now;
      std::vector<std::pair<std::string, float>> all = action_bone_actions_playing(owner);
      action_own_frames(owner, FRAME_NONE, lengths, all);
      for (const auto &[name, t] : all) {
        if (!(name == doc.action && owner.id == doc.action_layer)) {
          now.push_back({name, t});
        }
      }
      return now;
    };
    /* The action bones' own angles: they pick the frames, so nothing else moves them (shown turned only
     * while a fix is edited, its drivers held). */
    std::set<const void *> driving, action_bones;
    for (const std::string &name : owner.actions) {
      if (const Bone *b = action_bone_of(owner, name)) {
        driving.insert(bone_drive_channel(*b, action_bone_drive(owner, name)));
        action_bones.insert({&b->position_keys, &b->angle_keys, &b->scale_keys});
      }
    }
    /* Switches pick rather than add: an action has a say once its bone has turned past one of its
     * switch keys, and the first listed with a say wins. */
    std::map<const void *, Layer *> switches, frames_shown;
    /* A draw order names a layer by its number, so it is picked too: numbers added up would name another layer. */
    std::set<const void *> orders;
    const auto order_pick = [&](Channel<float> &ch, float &value, float setup, float says) {
      /* Its own keys win where they say other than the setup, and the first action with a say over those after it. */
      if (says == setup || value != setup) {
        return;
      }
      const float delta = says - setup;
      value += delta;
      ch.last += delta;
      ch.from_action_bones += delta;
      ch.action_played.on = true;
      ch.action_bone_live = true;
      doc.action_bones_applied = true;
    };
    const auto gather_switches = [&](auto &&self, std::vector<Layer> &layers) -> void {
      for (Layer &l : layers) {
        if (l.is_switch()) {
          switches[&l.switch_keys] = &l;
        }
        if (l.frame_by_frame) {
          frames_shown[&l.frame_keys] = &l;
        }
        if (!l.draw_order_keys.actions.empty()) {
          orders.insert(&l.draw_order_keys);
        }
        self(self, l.children);
      }
    };
    gather_switches(gather_switches, owner.children);
    /* Action `name` at frame `t` has its say on switch `sw` once it has passed one of its switch keys. */
    const auto switch_say = [&](Channel<float> &ch, Layer &sw, const std::string &name, float t) {
      const auto it = ch.actions.find(name);
      if (it == ch.actions.end() || sw.switch_rig_set) {
        return;
      }
      const Key<float> *passed = nullptr;
      for (const Key<float> &k : it->second) {
        if (float(k.frame) > t + 1e-4f) {
          break;
        }
        if (k.frame > 0) {
          passed = &k;
        }
      }
      if (passed && passed->value > SWITCH_RIG + 0.5f) {
        sw.switch_rig = passed->value;
        sw.switch_rig_set = true;
        ch.action_bone_live = true;
      }
    };
    const auto play = [&](const std::string &name, float t, const void *skip, bool skip_driving) {
      /* A side's action keys its own knob's timing (how far out each frame plays): never a move of the knob. */
      const Bone *by_knob = controller_of_action(owner, name, nullptr);
      const void *timing = by_knob ? static_cast<const void *>(&by_knob->position_keys) : nullptr;
      owner_for_each_channel_with(owner, name, [&](auto &ch, auto &value) {
        if (static_cast<const void *>(&ch) == skip || static_cast<const void *>(&ch) == timing ||
            (skip_driving && driving.count(static_cast<const void *>(&ch))))
        {
          return;
        }
        if (const auto sw = switches.find(static_cast<const void *>(&ch)); sw != switches.end()) {
          if constexpr (std::is_same_v<std::decay_t<decltype(ch)>, Channel<float>>) {
            switch_say(ch, *sw->second, name, t);
          }
          return;
        }
        /* Drawings are picked too, by an action played along its own frames: a bone's turn has no holds to give them. */
        if (const auto by_frames = frames_shown.find(static_cast<const void *>(&ch)); by_frames != frames_shown.end()) {
          if constexpr (std::is_same_v<std::decay_t<decltype(ch)>, Channel<float>>) {
            const auto held = ch.actions.find(name);
            if (held != ch.actions.end() && !by_knob && action_frame_by(owner, name) == ActionFrameBy::Own) {
              for (const Key<float> &k : held->second) {
                if (t > 1e-4f && float(k.frame) <= t + 1e-4f) {
                  by_frames->second->frame_action = k.value;
                  by_frames->second->frame_action_set = true;
                }
              }
            }
          }
          return;
        }
        const auto it = ch.actions.find(name);
        if (it == ch.actions.end()) {
          return;
        }
        /* Unkeyed, the setup is the value as last recorded, not as it is now: an edit not yet
         * recorded (a bone being dragged) stays on top instead of being taken into the offset. */
        const auto setup = action_setup_of(ch, value);
        if constexpr (std::is_same_v<std::decay_t<decltype(ch)>, Channel<float>>) {
          if (orders.count(static_cast<const void *>(&ch))) {
            order_pick(ch, value, setup, action_bone_sample(it->second, setup, t, true));
            return;
          }
        }
        const auto delta = action_bone_sample(it->second, setup, t, ch.constant) - setup;
        const auto delta_at = [&](const auto &s) { return action_bone_sample(it->second, s, t, ch.constant) - s; };
        action_slope_add(ch, value, setup, delta, delta_at);
        action_at_rest_add(ch, setup, delta, delta_at);
        /* The value and what it was last recorded as both move, so an edit stays an edit. */
        value += delta;
        ch.last += delta;
        ch.from_action_bones += delta;
        ch.action_played.on = true;
        /* Pink only where the action moves it somewhere: an action keys every bone, most held still. */
        ch.action_bone_live = ch.action_bone_live ||
                              std::any_of(it->second.begin(), it->second.end(), [&](const auto &k) {
          const auto off = k.value - setup;
          if constexpr (std::is_same_v<std::decay_t<decltype(off)>, float>) {
            return std::abs(off) > 1e-6f;
          }
          else {
            return std::abs(off.x) > 1e-6f || std::abs(off.y) > 1e-6f;
          }
        });
        doc.action_bones_applied = true;
      });
    };
    /* The fixes that follow bones, each from where what plays before it has put its bones (a bone another bone's action
     * moves too), and before what they move picks its frames (an independent knob riding a head a fix turns). Not the
     * one edited (its keys are the timeline). */
    const auto play_fix = [&](const BoneFix &fix) {
      const BoneFixPlay at = bone_fix_play(owner, fix);
      if (at.strength <= 0.0f) {
        return;
      }
      FixMains mains(owner, fix, false);
      owner_for_each_channel_with(owner, fix.name, [&](auto &ch, auto &value) {
        const void *key = static_cast<const void *>(&ch);
        /* A switch picks, it can't blend: the fix's pick where it plays, once more than half of it does. */
        if (const auto sw = switches.find(key); sw != switches.end()) {
          if constexpr (std::is_same_v<std::decay_t<decltype(ch)>, Channel<float>>) {
            if (at.strength >= 0.5f) {
              switch_say(ch, *sw->second, fix.name, at.frame);
            }
          }
          return;
        }
        /* Nor an action bone: its keys in a fix show only while the fix is edited; nor drawings. */
        if (action_bones.count(key) || frames_shown.contains(key) || bone_fix_tracing(owner, fix, key)) {
          return;
        }
        const auto it = ch.actions.find(fix.name);
        if (it == ch.actions.end()) {
          return;
        }
        const auto setup = action_setup_of(ch, value);
        auto delta = setup - setup;
        if constexpr (std::is_same_v<std::decay_t<decltype(ch)>, Channel<float>>) {
          if (orders.count(key)) {
            if (bone_fix_delta(it->second, setup, at, true, delta)) {
              order_pick(ch, value, setup, setup + delta);
            }
            return;
          }
        }
        const auto adds = [&](const auto &s, auto &d) {
          if (!bone_fix_delta(it->second, s, at, ch.constant, d)) {
            return false;
          }
          if (fix.blend == BoneFixBlend::Replace) {
            d += mains.between(ch, it->second, s, at.frame) * (ch.constant ? 1.0f : at.strength);
          }
          return true;
        };
        if (!adds(setup, delta)) {
          return;
        }
        const auto delta_at = [&](const auto &s) {
          auto d = s - s;
          adds(s, d);
          return d;
        };
        action_slope_add(ch, value, setup, delta, delta_at);
        action_at_rest_add(ch, setup, delta, delta_at);
        value += delta;
        ch.last += delta;
        ch.from_action_bones += delta;
        ch.action_bone_live = ch.action_bone_live || !(delta == setup - setup);
        ch.action_played.on = true;
        doc.action_bones_applied = true;
      });
    };
    const auto playing_and_fixes = [&] {
      std::vector<std::pair<std::string, float>> now = playing_now();
      for (const BoneFix &fix : owner.bone_fixes) {
        if (!(fix.name == doc.action && owner.id == doc.action_layer) && !action_muted(owner, fix.name)) {
          now.push_back({fix.name, 0.0f});
        }
      }
      return now;
    };
    /* An action bone action never moves its own bone (the bone picks its frame). */
    frames = action_bone_actions_in_order(owner, playing_and_fixes, [&](const std::string &name, float t) {
      const Bone *by = action_bone_of(owner, name);
      if (const BoneFix *fix = bone_fix_find(owner, name)) {
        play_fix(*fix);
      }
      else {
        play(name, t, by ? bone_drive_channel(*by, action_bone_drive(owner, name)) : nullptr, false);
      }
    });
    /* A Replace fix being edited shows between its keys what it plays there: what takes the main actions' own way out is
     * on top of what they add, apart from it (Channel::fix_between). */
    if (const BoneFix *fix = owner.id == doc.action_layer ? bone_fix_find(owner, doc.action) : nullptr;
        fix && fix->blend == BoneFixBlend::Replace && frame > 1)
    {
      FixMains mains(owner, *fix, true, frame);
      const auto show = [&](auto &ch, auto &value) {
        const void *key = static_cast<const void *>(&ch);
        if (!ch.animated() || ch.key_at(frame) || ch.unkeyed_edit.on || switches.count(key) || frames_shown.contains(key) ||
            orders.count(key) || action_bones.count(key) || bone_fix_tracing(owner, *fix, key))
        {
          return;
        }
        const auto between = mains.between(ch, ch.keys, ch.evaluate(0), float(frame));
        if (between == std::decay_t<decltype(between)>{}) {
          return;
        }
        value += between;
        ch.last += between;
        ch.fix_between = between;
        doc.action_bones_applied = true;
      };
      const auto keyed = [](const auto &ch) { return ch.animated() && !ch.actions.empty(); };
      layer_for_each_channel(owner, show);
      layers_for_each_channel_if(owner.children, keyed, show);
    }
    /* A bone's position On Path (Channel::on_path) is where its keys hold from its first to its last: what the
     * actions added is left out there (its value and what it was recorded as alike, so an edit stays an edit), in the
     * bone layers inside, whose bones they move too, as well (not one whose keys are those of an action being edited:
     * channel_on_path). */
    layer_and_inside(owner, [&](Layer &layer) {
      for (Bone &b : layer.bones) {
        Channel<float2> &ch = b.position_keys;
        if (channel_on_path_at(ch, frame) && !(ch.from_action_bones == float2{0.0f, 0.0f})) {
          /* Its position with it, where that was taken from its Transform: else that reads as an edit. */
          const bool derived = b.position == bone_position_from_transform(b, b.transform);
          b.transform -= ch.from_action_bones;
          if (derived) {
            b.position = bone_position_from_transform(b, b.transform);
          }
          ch.last -= ch.from_action_bones;
          ch.from_action_bones = float2{0.0f, 0.0f};
        }
      }
    });
  }
}

/* --- 2 Axis Controllers (anim/controller.hh) ------------------------------------------------------- */

/* A channel's keys go through `map` onto another, whatever else the key says kept, the key at frame 0 left to the
 * setup. Returns how many. */
template<typename From, typename To, typename Map>
static int controller_keys_copy(const std::vector<Key<From>> &keys, Channel<To> &to, Map &&map)
{
  int count = 0;
  for (const Key<From> &k : keys) {
    if (k.frame == 0) {
      continue;
    }
    if (!to.animated()) {
      to.set_key(0, To{});
    }
    to.set_key(k.frame, map(k.frame, k.value));
    if (Key<To> *made = to.key_at(k.frame)) {
      made->interp = k.interp;
      made->hold = k.hold;
      made->interval = k.interval;
      made->ease = k.ease;
      made->overshoot = k.overshoot;
      made->elastic_amplitude = k.elastic_amplitude;
      made->elastic_period = k.elastic_period;
      made->bezier = k.bezier;
    }
    count++;
  }
  return count;
}

void controllers_update(Document &doc)
{
  for (const Layer *flat : document_layers_flat(doc)) {
    if (!flat->is_bone_layer() ||
        std::none_of(flat->bones.begin(), flat->bones.end(), [](const Bone &b) { return bone_is_controller(b); }))
    {
      continue;
    }
    Layer &owner = *layer_find(doc, flat->id);
    std::map<std::string, std::vector<int>> found;
    for (const Bone &knob : owner.bones) {
      for (const std::string &action : knob.controller_actions) {
        if (!action.empty()) {
          found[action];
        }
      }
    }
    /* Being edited, an action's keys are the channels' own. */
    const bool edited = !doc.action.empty() && doc.action_layer == owner.id && found.count(doc.action);
    /* (Layers known to hold no action's keys aren't looked through: a rig's drawings are thousands of channels.) */
    const auto gather = [&](auto &&self, Layer &layer) -> void {
      const bool look = edited || !g_action_bone_layers || g_action_bone_layers->contains(&layer);
      const auto keyed = [&](auto &ch, auto & /*value*/) {
        if (edited) {
          for (const auto &k : ch.keys) {
            found[doc.action].push_back(k.frame);
          }
        }
        if (ch.actions.empty()) {
          return;
        }
        for (auto &[action, frames] : found) {
          if (const auto it = ch.actions.find(action); it != ch.actions.end()) {
            for (const auto &k : it->second) {
              frames.push_back(k.frame);
            }
          }
        }
      };
      if (look) {
        layer_for_each_channel<false>(layer, keyed);
      }
      for (Layer &child : layer.children) {
        self(self, child);
      }
    };
    gather(gather, owner);
    for (Bone &knob : owner.bones) {
      if (!bone_is_controller(knob)) {
        continue;
      }
      for (int side = 0; side < CONTROLLER_SIDES; side++) {
        std::vector<int> &keys = knob.controller_keys[side];
        keys.clear();
        const std::string &action = knob.controller_actions[side];
        if (action.empty()) {
          continue;
        }
        keys = found[action];
        std::erase(keys, 0);
        std::sort(keys.begin(), keys.end());
        keys.erase(std::unique(keys.begin(), keys.end()), keys.end());
      }
      /* Its timing: its own keys in each side's action, how far out each frame plays (being edited, the action's keys
       * are the channel's own). A key at the rest point or going back is held where the one before was. */
      for (int side = 0; side < CONTROLLER_SIDES; side++) {
        std::vector<float2> &timing = knob.controller_timing[side];
        timing.clear();
        const std::string &action = knob.controller_actions[side];
        if (action.empty()) {
          continue;
        }
        const bool own = doc.action == action && doc.action_layer == owner.id;
        const auto it = knob.position_keys.actions.find(action);
        const std::vector<Key<float2>> *keys = own ? &knob.position_keys.keys :
                                               it != knob.position_keys.actions.end() ? &it->second : nullptr;
        float most = 0.0f;
        for (size_t k = 0; keys && k < keys->size(); k++) {
          const Key<float2> &key = (*keys)[k];
          const float2 frames = controller_frames_of(knob, key.value);
          const float along = (controller_side_axis(side) == 0 ? frames.x : frames.y) * controller_side_sign(side);
          if (key.frame <= 0) {
            continue;
          }
          most = std::max(most, along);
          timing.push_back({float(key.frame), most});
        }
        /* Keyed only at rest it has no length: as not keyed. */
        if (most <= 1e-6f) {
          timing.clear();
        }
      }
      /* The box comes from where the knob is keyed in its sides' actions: fitted to their lengths only while no side
       * is keyed, so picking another action never moves an edge the knob was keyed to. */
      const bool sides_keyed = std::any_of(knob.controller_timing.begin(), knob.controller_timing.end(),
                                           [](const std::vector<float2> &t) { return !t.empty(); });
      if (knob.controller_size_auto && !sides_keyed) {
        controller_frame_size_set(knob, controller_fitted_size(knob));
      }
      /* A side not keyed yet is as long as the opposite side is keyed (its own action's length when that isn't), its
       * frames even along it, until its knob is keyed. */
      const std::array<std::vector<float2>, CONTROLLER_SIDES> own_timing = knob.controller_timing;
      for (int side = 0; side < CONTROLLER_SIDES; side++) {
        const std::vector<float2> &across = own_timing[controller_side_opposite(side)];
        if (!knob.controller_actions[side].empty() && own_timing[side].empty() && !across.empty()) {
          knob.controller_timing[side] = {{controller_side_frames(knob, side), across.back().y}};
        }
      }
      /* Editing one of its actions, the knob sits at its frame (what hangs from it with it); in a side's own action
       * it moves along that side, keying its timing. */
      int edit_side = -1;
      for (int side = 0; side < CONTROLLER_SIDES && doc.action_layer == owner.id; side++) {
        if (!doc.action.empty() && knob.controller_actions[side] == doc.action) {
          edit_side = side;
        }
      }
      const bool editing = doc.action_layer == owner.id && edit_side >= 0;
      knob.controller_knob_edit_side = edit_side;
      knob.controller_knob_editing = editing;
      knob.controller_knob_edit_at = editing ? controller_knob_shown(doc, owner, knob) : float2();
      /* Auto keying in a side's own action, the frame a move keys on (see controller_knob_set). */
      knob.controller_knob_edit_frame = edit_side >= 0 && doc.auto_key ? doc.frame_current : 0;
      /* From a place seen in the box to its keys, and its constraints' pull (see controller_knob_put). */
      knob.controller_frames_to_keys = Transform2D();
      knob.controller_knob_pull_now = float2();
      knob.controller_knob_gives = Transform2D();
      if (doc.frame_current != 0 && (knob.controller_knob_independent || controller_constrained(knob))) {
        const std::vector<BonePose> poses = armature_pose(owner, false);
        if (const BonePose *p = bone_pose_find(poses, knob.id)) {
          knob.controller_knob_pull_now = p->knob_pull;
          if (knob.controller_knob_independent) {
            const float size = std::max(knob.controller_frame_size, 1e-6f);
            const auto keyed = [&](float2 to) {
              return rotate(p->knob_parent_skin.inverted().apply(controller_box_point(knob, *p, to)) - p->setup_head,
                            -knob.controller_box_angle) / size;
            };
            const float2 o = keyed({0, 0}), x = keyed({1, 0}), y = keyed({0, 1});
            knob.controller_frames_to_keys = {x.x - o.x, x.y - o.y, y.x - o.x, y.y - o.y, o.x, o.y};
          }
          if (controller_constrained(knob)) {
            controller_knob_gives_find(knob, [&]() {
              const std::vector<BonePose> now = armature_pose(owner, false);
              const BonePose *q = bone_pose_find(now, knob.id);
              return q ? q->knob_pull : float2();
            });
          }
        }
      }
    }
  }
}

/* Frame 0 is the rig at rest: no knob away from its rest point, unkeyed or not. */
static void controllers_rest(Document &doc)
{
  for (const Layer *flat : document_layers_flat(doc)) {
    if (!flat->is_bone_layer()) {
      continue;
    }
    Layer &owner = *layer_find(doc, flat->id);
    for (Bone &knob : owner.bones) {
      if (!bone_is_controller(knob)) {
        continue;
      }
      if (!knob.position_keys.animated()) {
        knob.transform = {};
        knob.position = knob.setup_position;
        knob.position_keys.last = {};
      }
    }
  }
}

float2 controller_knob_shown(const Document &doc, const Layer &owner, const Bone &knob)
{
  /* In another action (an ordinary one, a fix) it is wherever that has it, as on the mainline. */
  const bool own_side = std::find(knob.controller_actions.begin(), knob.controller_actions.end(), doc.action) !=
                        knob.controller_actions.end();
  if (doc.action.empty() || doc.action_layer != owner.id || !own_side) {
    /* Staying in place, where it sits in the box as that has moved. */
    return doc.frame_current != 0 ? controller_knob_played(owner, knob) : controller_knob(knob);
  }
  float2 at;
  const auto put = [&](int side, float frames) {
    (controller_side_axis(side) == 0 ? at.x : at.y) = controller_side_reach(knob, side, frames) * controller_side_sign(side);
  };
  for (int side = 0; side < CONTROLLER_SIDES; side++) {
    /* At rest until its first key there: it moves only where keyed (with none, the mainline still plays frame N N
     * frames out), or evenly out to the opposite side's length when only that is keyed. */
    if (knob.controller_actions[side] == doc.action && !knob.controller_timing[side].empty()) {
      put(side, std::min(float(doc.frame_current), controller_side_frames(knob, side)));
    }
  }
  return at;
}

void armature_knob_snap(const Layer & /*armature*/, Bone &knob)
{
  controller_knob_snap(knob);
}

/* A bone's own action bone actions, the one that turns it the plain way first. */
static std::array<std::string, 2> own_actions(const Layer &owner, const Bone &bone)
{
  std::array<std::string, 2> own;
  const auto has = [&](const std::string &name) {
    return std::find(owner.actions.begin(), owner.actions.end(), name) != owner.actions.end();
  };
  if (has(bone.name)) {
    own[0] = bone.name;
  }
  if (has(bone.name + " 2")) {
    own[1] = bone.name + " 2";
  }
  return own;
}

/* A bone converted: its keys in `ch` in the fixes that follow it, their line, go (as the other type they would move it). */
template<typename C> static void bone_fix_lines_drop(const Layer &owner, const Bone &bone, C &ch)
{
  for (const BoneFix &fix : owner.bone_fixes) {
    if (std::find(fix.follows.begin(), fix.follows.end(), bone.id) != fix.follows.end()) {
      ch.actions.erase(fix.name);
    }
  }
}

std::string bone_convert_to_controller(Document &doc, uint64_t owner_id, uint64_t bone_id)
{
  Layer *owner = layer_find(doc, owner_id);
  Bone *bone = owner ? bone_find(*owner, bone_id) : nullptr;
  if (!bone || bone_is_controller(*bone)) {
    return "";
  }
  std::string note;
  const std::array<std::string, 2> own = own_actions(*owner, *bone);
  /* Actions that turn it have nothing left to turn. */
  for (const auto &[action, keys] : bone->angle_keys.actions) {
    if (action != own[0] && action != own[1] &&
        std::any_of(keys.begin(), keys.end(), [](const Key<float> &k) { return std::abs(k.value) > 1e-6f; }))
    {
      note = action + " turns " + bone->name + ", and it can't turn a controller. Add a new bone for the controller "
             "instead and it goes on working.";
    }
  }
  /* Nothing connects to its knob: children on its tip hang from the knob with an offset, where they are (the knob
   * rests on the setup frame); so does any other child. */
  for (Bone &child : owner->bones) {
    if (child.parent == bone_id) {
      child.connected = false;
      child.follow_knob = true;
    }
  }
  bone = bone_find(*owner, bone_id);
  /* Moves in its own actions would be its sides' timing now: they go (the knob doesn't move in them). Its turns in the
   * fixes that follow it were their line: a knob's is its place. */
  for (const std::string &action : own) {
    if (!action.empty()) {
      bone->position_keys.actions.erase(action);
    }
  }
  bone_fix_lines_drop(*owner, *bone, bone->angle_keys);
  std::vector<Key<float>> angle_keys = std::move(bone->angle_keys.keys);
  bone->angle_keys.keys.clear();
  /* A pin turned controller is a box like any other. */
  bone->type = BoneType::Controller2D;
  bone->controller_actions = {};
  bone->controller_actions[CONTROLLER_RIGHT] = own[0];
  bone->controller_actions[CONTROLLER_LEFT] = own[1];
  bone->controller_size_auto = true;
  bone->controller_box_angle = 0.0f;
  controller_fit_size(*bone);
  if (!own[0].empty() || !own[1].empty()) {
    /* Its turns on the mainline are the knob's now. */
    bone->position_keys.keys.clear();
    const auto frame_of = [&](const std::string &action, float turn) {
      const auto it = bone->angle_keys.actions.find(action);
      return it == bone->angle_keys.actions.end()
                 ? 0.0f
                 : action_bone_frame(it->second, 0.0f,
                                     action_bone_turn_wrapped(it->second, turn, action_bone_keys_full_turn(it->second)));
    };
    controller_keys_copy(angle_keys, bone->position_keys, [&](int, float turn) {
      const float right = frame_of(own[0], turn);
      return controller_transform_of(*bone, float2(right > 0.0f ? right : -frame_of(own[1], turn), 0.0f));
    });
    /* Its moves in other actions are the knob's now, as far. */
  }
  else {
    /* Moves it was keyed with stay, as far (in every action too), and come back the same: its size stays as it is
     * for that. */
    bone->angle_keys.keys = std::move(angle_keys);
    bone->controller_size_auto = bone->position_keys.keys.empty() &&
                                 std::all_of(bone->position_keys.actions.begin(), bone->position_keys.actions.end(),
                                             [](const auto &a) { return a.second.empty(); });
  }
  bone->angle = bone->setup_angle;
  bone->turn = 0.0f;
  bone->angle_keys.last = 0.0f;
  animation_evaluate(doc, doc.frame_current);
  return note;
}

std::string bone_convert_to_regular(Document &doc, uint64_t owner_id, uint64_t bone_id)
{
  Layer *owner = layer_find(doc, owner_id);
  Bone *bone = owner ? bone_find(*owner, bone_id) : nullptr;
  if (bone && bone_is_pin(*bone)) {
    /* Its length was kept: the bone it was. */
    bone->type = BoneType::Regular;
    return "";
  }
  if (!bone || !bone_is_controller(*bone)) {
    return "";
  }
  const std::array<std::string, 2> own = own_actions(*owner, *bone);
  const bool own_right = !own[0].empty() && bone->controller_actions[CONTROLLER_RIGHT] == own[0];
  const bool own_left = !own[1].empty() && bone->controller_actions[CONTROLLER_LEFT] == own[1];
  if (own_right || own_left) {
    /* Back into the turns they came from. */
    const auto turn_at = [&](const std::string &action, float t) {
      const auto it = bone->angle_keys.actions.find(action);
      return it == bone->angle_keys.actions.end() ? 0.0f : action_bone_sample(it->second, 0.0f, t);
    };
    bone->angle_keys.keys.clear();
    controller_keys_copy(bone->position_keys.keys, bone->angle_keys, [&](int, float2 at) {
      /* How far out is a frame through the side's timing. */
      const float x = controller_frames_of(*bone, at).x;
      return x > 0.0f ? turn_at(own[0], controller_side_frame(*bone, CONTROLLER_RIGHT, x)) :
                        turn_at(own[1], controller_side_frame(*bone, CONTROLLER_LEFT, -x));
    });
    bone->position_keys.keys.clear();
  }
  /* Its keys in its sides' actions were their timing, never a move: as a bone they'd move it. So were its keys in the
   * fixes that follow it (their line). */
  for (const std::string &action : bone->controller_actions) {
    if (!action.empty()) {
      bone->position_keys.actions.erase(action);
    }
  }
  bone_fix_lines_drop(*owner, *bone, bone->position_keys);
  /* The knob's keys stay, as moves (they are distances already): the mainline's where it had no sides of its own, every
   * other action's always. */
  bone->type = BoneType::Regular;
  bone->controller_actions = {};
  bone->controller_keys = {};
  bone->controller_timing = {};
  bone->controller_knob_editing = false;
  bone->controller_knob_edit_side = -1;
  bone->controller_knob_edit_frame = 0;
  bone->controller_knob_edit_at = {};
  bone->position = bone->setup_position;
  bone->transform = {};
  bone->position_keys.last = {};
  animation_evaluate(doc, doc.frame_current);
  return "";
}

std::string bone_convert_to_pin(Document &doc, uint64_t owner_id, uint64_t bone_id)
{
  Layer *owner = layer_find(doc, owner_id);
  Bone *bone = owner ? bone_find(*owner, bone_id) : nullptr;
  if (!bone || bone_is_pin(*bone)) {
    return "";
  }
  std::string note;
  if (bone_is_controller(*bone)) {
    note = bone_convert_to_regular(doc, owner_id, bone_id);
    bone = bone_find(*owner, bone_id);
  }
  /* Children on its tip hang with an offset instead, right where they are (the tip is kept, hidden). */
  for (Bone &child : owner->bones) {
    if (child.parent == bone_id && child.connected) {
      child.connected = false;
    }
  }
  bone = bone_find(*owner, bone_id);
  bone->type = BoneType::Pin;
  animation_evaluate(doc, doc.frame_current);
  return note;
}

bool controller_side_set(Document &doc, uint64_t owner_id, uint64_t knob_id, int side, const std::string &action,
                         std::string *r_why)
{
  Layer *owner = layer_find(doc, owner_id);
  Bone *knob = owner ? bone_find(*owner, knob_id) : nullptr;
  if (!knob || !bone_is_controller(*knob) || side < 0 || side >= CONTROLLER_SIDES) {
    *r_why = "That isn't a side of a controller";
    return false;
  }
  if (!doc.action.empty()) {
    *r_why = "Go back to the mainline to pick a controller's actions";
    return false;
  }
  if (knob->controller_actions[side] == action) {
    return true;
  }
  if (!action.empty()) {
    if (std::find(owner->actions.begin(), owner->actions.end(), action) == owner->actions.end()) {
      *r_why = "There is no action \"" + action + "\"";
      return false;
    }
    if (std::string why = controller_side_refusal(*owner, knob->name, side, action); !why.empty()) {
      *r_why = std::move(why);
      return false;
    }
  }
  knob->controller_actions[side] = action;
  /* Fixes following the knob are named after the actions its sides play. */
  bone_fix_names_follow(doc, owner->id);
  controllers_update(doc);
  animation_evaluate(doc, doc.frame_current);
  return true;
}

int controller_links_undo(Document &doc)
{
  const auto linked = [](const Layer &owner) {
    return std::any_of(owner.bones.begin(), owner.bones.end(), [&](const Bone &knob) {
      return bone_is_controller(knob) &&
             std::any_of(knob.controller_actions.begin(), knob.controller_actions.end(), [&](const std::string &a) {
               return !a.empty() && controller_dial_of_action(owner, a);
             });
    });
  };
  const std::vector<const Layer *> flat = document_layers_flat(doc);
  if (std::none_of(flat.begin(), flat.end(), [&](const Layer *l) { return l->is_bone_layer() && linked(*l); })) {
    return 0;
  }
  /* The keys moved are the actions' as stored: an open action goes away while they move, and comes back. */
  const std::string open = doc.action;
  const uint64_t open_layer = doc.action_layer;
  if (!open.empty()) {
    document_set_action(doc, open_layer, "");
  }
  int count = 0;
  for (const Layer *f : document_layers_flat(doc)) {
    if (!f->is_bone_layer()) {
      continue;
    }
    Layer &owner = *layer_find(doc, f->id);
    for (Bone &knob : owner.bones) {
      for (int side = 0; side < CONTROLLER_SIDES && bone_is_controller(knob); side++) {
        const std::string old = knob.controller_actions[side];
        Bone *dial = old.empty() ? nullptr : controller_dial_of_action(owner, old);
        if (!dial) {
          continue;
        }
        /* Never a bone's name either, or the new action would be a bone's own again, and converted on every open. */
        const std::string name = controller_action_name_free(owner, knob.name + " " + controller_side_name(side));
        owner.actions.push_back(name);
        /* The new action turns the dial as its own action did, so the dial goes on playing that by its turn. */
        if (const auto it = dial->angle_keys.actions.find(old); it != dial->angle_keys.actions.end()) {
          std::vector<Key<float>> turns = it->second;
          dial->angle_keys.actions[name] = std::move(turns);
        }
        /* The knob's timing on that side moves with the side. */
        if (const auto it = knob.position_keys.actions.find(old); it != knob.position_keys.actions.end()) {
          std::vector<Key<float2>> timing = std::move(it->second);
          knob.position_keys.actions.erase(it);
          knob.position_keys.actions[name] = std::move(timing);
        }
        knob.controller_actions[side] = name;
        count++;
      }
    }
  }
  if (!open.empty()) {
    document_set_action(doc, open_layer, open);
  }
  controllers_update(doc);
  return count;
}

int bone_fix_names_follow(Document &doc, uint64_t owner_id)
{
  int count = 0;
  for (const Layer *f : document_layers_flat(doc)) {
    if (!f->is_bone_layer() || (owner_id && f->id != owner_id)) {
      continue;
    }
    Layer &owner = *layer_find(doc, f->id);
    /* Each renamed before the next is named: two wanting the same name (a knob's sides gone, both now "JawDown Down")
     * were both given the same free one, the second refused, and it kept its old name until the file was opened. */
    for (size_t i = 0; i < owner.bone_fixes.size(); i++) {
      const BoneFix &fix = owner.bone_fixes[i];
      /* The fix being edited has its keys out in the channels: it is named as it is left. */
      if (!fix.auto_name || (doc.action == fix.name && doc.action_layer == owner.id)) {
        continue;
      }
      const std::string from = fix.name;
      const std::string renamed = bone_fix_unique(owner, bone_fix_name(owner, fix), from);
      if (renamed != from) {
        count += document_action_rename(doc, owner.id, from, renamed) ? 1 : 0;
      }
    }
  }
  return count;
}

/* --- Duplicate's and Paste's Actions: the bones' own actions copied for their copies ---------------------------- */

void bone_action_timing_drop(const Layer &owner, Bone &copy)
{
  for (const std::string &action : copy.controller_actions) {
    if (!action.empty()) {
      copy.position_keys.actions.erase(action);
    }
  }
  /* A slide's or a size's keys in its rows' actions were how far it goes. */
  for (const auto &row : copy.drive_actions) {
    for (const std::string &action : row) {
      if (!action.empty()) {
        copy.position_keys.actions.erase(action);
        copy.scale_keys.actions.erase(action);
      }
    }
  }
  if (!bone_is_controller(copy)) {
    for (const std::string &action : own_actions(owner, copy)) {
      if (const Bone *dial = controller_dial_of_action(owner, action); dial && dial->id == copy.id) {
        copy.angle_keys.actions.erase(action);
      }
    }
    bone_fix_lines_drop(owner, copy, copy.angle_keys);
  }
  else {
    bone_fix_lines_drop(owner, copy, copy.position_keys);
  }
}

std::vector<std::string> bones_own_actions(const Layer &owner, const std::set<uint64_t> &bones)
{
  std::vector<std::string> own;
  for (const std::string &action : owner.actions) {
    bool mine = false;
    for (const Bone &b : owner.bones) {
      if (!bones.count(b.id)) {
        continue;
      }
      if (bone_is_controller(b)) {
        mine = mine || std::find(b.controller_actions.begin(), b.controller_actions.end(), action) !=
                           b.controller_actions.end();
      }
      else if ((action == b.name || action == b.name + " 2") && controller_dial_of_action(owner, action) == &b) {
        mine = true;
      }
      for (const auto &row : b.drive_actions) {
        mine = mine || (!bone_is_controller(b) && (row[0] == action || row[1] == action));
      }
    }
    if (const BoneFix *fix = bone_fix_find(owner, action)) {
      mine = mine || std::any_of(fix->follows.begin(), fix->follows.end(), [&](uint64_t id) { return bones.count(id); });
    }
    if (mine) {
      own.push_back(action);
    }
  }
  return own;
}

Layer bones_actions_source(const Document &doc, const Layer &owner, const std::vector<std::string> &names)
{
  Layer source = owner;
  /* The action being edited has its keys out in the channels: away under its name first, as on leaving it. */
  if (!doc.action.empty() && doc.action_layer == owner.id) {
    owner_for_each_channel(source, [&](auto &ch, auto &value) { swap_timeline(ch, value, doc.action, std::string()); });
  }
  const std::set<std::string> kept(names.begin(), names.end());
  const auto keep = [&](const std::string &name) -> std::optional<std::string> {
    return kept.count(name) ? std::optional<std::string>(name) : std::nullopt;
  };
  const auto tidy = [&](auto &self, Layer &l) -> void {
    layer_actions_rename(l, keep);
    std::erase_if(l.action_plays, [&](const ActionPlay &a) { return !kept.count(a.name); });
    for (Layer &c : l.children) {
      self(self, c);
    }
  };
  tidy(tidy, source);
  std::erase_if(source.actions, [&](const std::string &a) { return !kept.count(a); });
  std::erase_if(source.bone_fixes, [&](const BoneFix &f) { return !kept.count(f.name); });
  return source;
}

using ChannelPtr = std::variant<Channel<float> *, Channel<float2> *>;

static void bone_channel_list(Bone &bone, std::vector<ChannelPtr> &out)
{
  const auto add = [&](auto &ch, auto & /*value*/) { out.push_back(&ch); };
  add(bone.position_keys, bone.transform);
  add(bone.angle_keys, bone.turn);
  bone_other_channels(bone, add);
}

/* A layer's channels besides its bones', in the order layer_for_each_channel walks them. */
static void layer_channel_list(Layer &layer, std::vector<ChannelPtr> &out)
{
  std::set<const void *> of_bones;
  for (Bone &b : layer.bones) {
    std::vector<ChannelPtr> list;
    bone_channel_list(b, list);
    for (const ChannelPtr &c : list) {
      std::visit([&](auto *ch) { of_bones.insert(ch); }, c);
    }
  }
  layer_for_each_channel<false>(layer, [&](auto &ch, auto & /*value*/) {
    if (!of_bones.count(&ch)) {
      out.push_back(&ch);
    }
  });
}

/* Each of `names`' keys (first: the source's name, second: the copy's) from channel i of `from` onto channel i of `to`;
 * nothing unless the two are alike channel for channel. */
static void channels_actions_copy(const std::vector<ChannelPtr> &from, const std::vector<ChannelPtr> &to,
                                  const std::vector<std::pair<std::string, std::string>> &names)
{
  if (from.size() != to.size()) {
    return;
  }
  for (size_t i = 0; i < from.size(); i++) {
    std::visit(
        [&](auto *s) {
          using C = std::remove_pointer_t<decltype(s)>;
          C *const *t = std::get_if<C *>(&to[i]);
          if (!t) {
            return;
          }
          for (const auto &[a, b] : names) {
            if (const auto it = s->actions.find(a); it != s->actions.end()) {
              auto keys = it->second;
              (*t)->actions[b] = std::move(keys);
            }
            if (const auto it = s->action_setup.find(a); it != s->action_setup.end()) {
              auto key = it->second;
              (*t)->action_setup[b] = std::move(key);
            }
          }
        },
        from[i]);
  }
}

static bool bone_keyed_in(Bone &bone, const std::string &action)
{
  std::vector<ChannelPtr> channels;
  bone_channel_list(bone, channels);
  return std::any_of(channels.begin(), channels.end(), [&](const ChannelPtr &ch) {
    return std::visit([&](const auto *c) { return c->actions.find(action) != c->actions.end(); }, ch);
  });
}

static void layer_tree(Layer &layer, std::vector<Layer *> &out)
{
  for (Layer &c : layer.children) {
    out.push_back(&c);
    layer_tree(c, out);
  }
}

/* Two drawings alike point for point (the same layer in another file, or one of its name drawn the same). */
static bool layers_alike(const Layer &a, const Layer &b)
{
  if (a.type != b.type || a.drawing.points.size() != b.drawing.points.size() ||
      a.drawing.curves.size() != b.drawing.curves.size() || a.bones.size() != b.bones.size())
  {
    return false;
  }
  for (size_t i = 0; i < a.drawing.points.size(); i++) {
    if (a.drawing.points[i].id != b.drawing.points[i].id) {
      return false;
    }
  }
  return true;
}

int bones_actions_copy(Document &doc, Layer &target, Layer &source, const std::map<uint64_t, uint64_t> &copies,
                       const std::vector<std::string> &wanted, const std::map<uint64_t, std::map<uint64_t, uint64_t>> &inside)
{
  if (wanted.empty() || copies.empty()) {
    return 0;
  }
  /* Made on the mainline: the action being edited is put away and brought back after. */
  const std::string open = doc.action_layer == target.id ? doc.action : std::string();
  if (!open.empty()) {
    document_set_action(doc, target.id, "");
  }
  std::map<uint64_t, uint64_t> back; /* a copy's id here: the source bone it copies */
  for (const auto &[from, to] : copies) {
    back[to] = from;
  }
  /* The bone here a source bone is: its copy, else (not copied) the bone of its name. */
  const auto here = [&](uint64_t id) -> const Bone * {
    if (const auto it = copies.find(id); it != copies.end()) {
      return bone_find(target, it->second);
    }
    const Bone *was = bone_find(source, id);
    return was ? bone_find_by_name(target, was->name) : nullptr;
  };
  /* Each action's copy, named after the copy of the bone it is named after, else numbered. */
  std::vector<std::pair<std::string, std::string>> names;
  const std::set<std::string> had(target.actions.begin(), target.actions.end());
  for (const std::string &action : wanted) {
    const BoneFix *fix = bone_fix_find(source, action);
    if (fix && std::any_of(fix->follows.begin(), fix->follows.end(), [&](uint64_t id) { return !here(id); })) {
      continue; /* it follows a bone this bone layer hasn't */
    }
    std::string name = action;
    bool turn = false;
    for (const auto &[from, to] : copies) {
      const Bone *b = bone_find(source, from);
      const Bone *c = bone_find(target, to);
      if (!b || !c) {
        continue;
      }
      Bone &held_by = const_cast<Bone &>(*b);
      const std::vector<std::string *> held = bone_held_action_names(held_by);
      const bool side = std::any_of(held.begin(), held.end(), [&](const std::string *h) { return *h == action; });
      turn = !side && !bone_is_controller(*b) && (action == b->name || action == b->name + " 2");
      if (side || turn) {
        if (const size_t at = action.find(b->name); at != std::string::npos) {
          name = action.substr(0, at) + c->name + action.substr(at + b->name.size());
        }
        break;
      }
    }
    const bool taken = std::find(target.actions.begin(), target.actions.end(), name) != target.actions.end();
    if (!turn || taken) {
      name = controller_action_name_free(target, name);
    }
    target.actions.push_back(name);
    names.push_back({action, name});
  }
  /* The keys: a copied bone's onto its copy (the bone copied gets none), every other bone's and layer's onto itself. */
  std::set<uint64_t> copied;
  for (const auto &[from, to] : copies) {
    copied.insert(from);
  }
  /* An action that moves bones copied along with what plays it (a knob's arm) has a copy for those alone: what isn't copied goes on
   * being moved by the original, and by both it would move twice. One that moves nothing copied is a second way to move the same. (A
   * bone's keys in the action it plays itself are its timing.) */
  std::vector<std::pair<std::string, std::string>> shared;
  for (const auto &name : names) {
    const std::string &a = name.first;
    const bool arm = had.contains(a) && std::any_of(source.bones.begin(), source.bones.end(), [&](Bone &b) {
      if (!copied.contains(b.id) || !bone_keyed_in(b, a)) {
        return false;
      }
      const std::vector<std::string> plays = bones_own_actions(source, {b.id});
      return std::find(plays.begin(), plays.end(), a) == plays.end();
    });
    const auto arm_inside = [&](auto &&self, Layer &layer) -> bool {
      const auto ids = inside.find(layer.id);
      return (ids != inside.end() && std::any_of(layer.bones.begin(), layer.bones.end(),
                                                 [&](Bone &b) { return ids->second.contains(b.id) && bone_keyed_in(b, a); })) ||
             std::any_of(layer.children.begin(), layer.children.end(), [&](Layer &c) { return self(self, c); });
    };
    if (!arm && !(had.contains(a) && std::any_of(source.children.begin(), source.children.end(),
                                                 [&](Layer &c) { return arm_inside(arm_inside, c); })))
    {
      shared.push_back(name);
    }
  }
  /* Theirs alone from here on: the originals' would move them as well. */
  const auto let_go = [&](Bone &b) {
    Layer holder;
    holder.bones.push_back(std::move(b));
    layer_actions_rename(holder, [&](const std::string &name) -> std::optional<std::string> {
      const bool own = std::any_of(names.begin(), names.end(), [&](const auto &n) { return n.first == name; });
      return own ? std::nullopt : std::optional<std::string>(name);
    });
    b = std::move(holder.bones.front());
  };
  for (Bone &t : target.bones) {
    const bool copy = back.contains(t.id);
    if (copy) {
      let_go(t);
    }
    Bone *s = nullptr;
    if (const auto it = back.find(t.id); it != back.end()) {
      s = bone_find(source, it->second);
    }
    else {
      for (Bone &b : source.bones) {
        s = !copied.count(b.id) && b.name == t.name ? &b : s;
      }
    }
    if (s) {
      std::vector<ChannelPtr> from, to;
      bone_channel_list(*s, from);
      bone_channel_list(t, to);
      channels_actions_copy(from, to, copy ? names : shared);
    }
  }
  std::vector<std::pair<Layer *, Layer *>> layers = {{&source, &target}};
  {
    std::vector<Layer *> ours, theirs;
    layer_tree(target, ours);
    layer_tree(source, theirs);
    std::set<const Layer *> used;
    for (Layer *t : ours) {
      Layer *match = nullptr;
      for (Layer *s : theirs) {
        match = !match && s->id == t->id ? s : match;
      }
      for (Layer *s : theirs) {
        match = !match && !used.count(s) && s->name == t->name ? s : match;
      }
      if (match && layers_alike(*match, *t)) {
        used.insert(match);
        layers.push_back({match, t});
      }
    }
  }
  for (const auto &[s, t] : layers) {
    std::vector<ChannelPtr> from, to;
    layer_channel_list(*s, from);
    layer_channel_list(*t, to);
    channels_actions_copy(from, to, shared);
    if (s != &source) {
      const auto ids = inside.find(t->id);
      for (Bone &tb : t->bones) {
        uint64_t of = 0;
        if (ids != inside.end()) {
          for (const auto &[from_id, to_id] : ids->second) {
            of = to_id == tb.id ? from_id : of;
          }
        }
        if (of) {
          let_go(tb);
        }
        for (Bone &sb : s->bones) {
          if (of ? sb.id == of : sb.name == tb.name) {
            std::vector<ChannelPtr> bf, bt;
            bone_channel_list(sb, bf);
            bone_channel_list(tb, bt);
            channels_actions_copy(bf, bt, of ? names : shared);
          }
        }
      }
    }
  }
  /* How each plays, the copied knobs' sides and the fixes, following the copies. */
  for (const auto &[a, b] : names) {
    for (const ActionPlay &p : source.action_plays) {
      if (p.name == a) {
        ActionPlay play = p;
        play.name = b;
        target.action_plays.push_back(std::move(play));
      }
    }
    if (const BoneFix *fix = bone_fix_find(source, a)) {
      BoneFix made = *fix;
      made.name = b;
      for (uint64_t &id : made.follows) {
        id = here(id)->id;
      }
      target.bone_fixes.push_back(std::move(made));
    }
  }
  for (const auto &[from, to] : copies) {
    const Bone *b = bone_find(source, from);
    Bone *c = bone_find(target, to);
    if (!b || !c) {
      continue;
    }
    /* A copy slides and sizes to play its rows' copies, as the bone copied did. */
    for (size_t row = 0; row < b->drive_actions.size(); row++) {
      for (size_t side = 0; side < 2; side++) {
        for (const auto &[a, n] : names) {
          if (!a.empty() && b->drive_actions[row][side] == a) {
            c->drive_actions[row][side] = n;
          }
        }
      }
    }
    if (!bone_is_controller(*b)) {
      continue;
    }
    for (int side = 0; side < CONTROLLER_SIDES; side++) {
      for (const auto &[a, n] : names) {
        if (!a.empty() && b->controller_actions[size_t(side)] == a) {
          c->controller_actions[size_t(side)] = n;
        }
      }
    }
  }
  bone_fix_names_follow(doc, target.id);
  controllers_update(doc);
  if (!open.empty()) {
    document_set_action(doc, target.id, open);
  }
  return int(names.size());
}

std::vector<std::pair<Layer *, std::string>> layers_keyed_at(const std::vector<Layer *> &layers,
                                                             const KeyFilter &filter, int frame)
{
  std::vector<std::pair<Layer *, std::string>> keyed;
  for (Layer *layer : layers) {
    for (const ChannelRef &ref : layer_filtered_channels(*layer, filter)) {
      if (ref.scalar ? ref.scalar->key_at(frame) != nullptr : ref.vector->key_at(frame) != nullptr) {
        keyed.push_back({layer, ref.path});
      }
    }
  }
  return keyed;
}

/* Whether bone `name`'s channels ('bones["name"].angle') can be `path`, or be under it where it ends in '.'. */
static bool path_of_bone(const std::string &path, const std::string &name)
{
  constexpr std::string_view START = "bones[\"", END = "\"].";
  return path.size() >= START.size() + name.size() + END.size() && path.compare(START.size(), name.size(), name) == 0 &&
         path.compare(START.size() + name.size(), END.size(), END) == 0;
}

std::vector<ChannelRef> layer_channels(Layer &layer, bool drawing, const std::string &only_path)
{
  std::vector<ChannelRef> refs;
  /* One bone's asked for: the others aren't named (the timeline asks for every bone's in turn, and naming a big rig's
   * thousands of channels for each took most of its time). */
  const bool one_bone = only_path.rfind("bones[\"", 0) == 0;
  const auto add = [&](std::string path, auto &ch, auto &value) {
    ChannelRef ref;
    ref.path = std::move(path);
    if constexpr (std::is_same_v<std::decay_t<decltype(value)>, float>) {
      ref.scalar = &ch;
      ref.scalar_value = &value;
    }
    else {
      ref.vector = &ch;
      ref.vector_value = &value;
    }
    refs.push_back(std::move(ref));
  };
  add("position", layer.position_keys, layer.position);
  add("rotation", layer.rotation_keys, layer.rotation);
  add("scale", layer.scale_keys, layer.scale);
  add("shear", layer.shear_keys, layer.shear);
  add("opacity", layer.opacity_keys, layer.opacity);
  add("visible", layer.visible_keys, layer.visible_value);
  add("draw_order", layer.draw_order_keys, layer.draw_order);
  if (layer.is_switch()) {
    add("switch", layer.switch_keys, layer.switch_value);
  }
  if (layer.frame_by_frame) {
    add("drawing", layer.frame_keys, layer.frame_value);
  }
  for (Bone &bone : layer.bones) {
    if (one_bone && !path_of_bone(only_path, bone.name)) {
      continue;
    }
    const std::string base = "bones[\"" + bone.name + "\"].";
    /* Its keys hold Transform and Angle (see layer_for_each_channel); a change made through them
     * goes back with bone_values_from_changes. */
    bone_changes_from_values(bone);
    add(base + "position", bone.position_keys, bone.transform);
    add(base + "angle", bone.angle_keys, bone.turn);
    add(base + "scale", bone.scale_keys, bone.scale);
    add(base + "depth", bone.depth_keys, bone.depth);
    if (bone_curve_listed(bone)) {
      bone_curve_channels(bone, [&](std::string_view name, float &value, Channel<float> &keys) {
        add(base + std::string(name), keys, value);
      });
    }
    for (size_t i = 0; i < bone.constraints.size(); i++) {
      BoneConstraint &c = bone.constraints[i];
      const std::string cb = base + "constraints[" + std::to_string(i) + "].";
      add(cb + "influence", c.influence_keys, c.influence);
      if (c.type == BoneConstraintType::IKEnd || c.type == BoneConstraintType::IKBase) {
        add(cb + "pin", c.pin_keys, c.pin);
      }
      if (c.type == BoneConstraintType::FollowPoint) {
        add(cb + "follow_shift", c.follow_shift_keys, c.follow_shift);
        add(cb + "follow_shift2", c.follow_shift2_keys, c.follow_shift2);
        add(cb + "follow_shift3", c.follow_shift3_keys, c.follow_shift3);
      }
      add(cb + "weight", c.weight_keys, c.weight);
      add(cb + "wind_catch", c.wind_catch_keys, c.wind_catch);
      add(cb + "push_position", c.push_position_keys, c.push_position);
      add(cb + "push_rotation", c.push_rotation_keys, c.push_rotation);
      add(cb + "gravity", c.gravity_keys, c.gravity);
      add(cb + "wind", c.wind_keys, c.wind);
      add(cb + "wind_direction", c.wind_direction_keys, c.wind_direction);
      add(cb + "wind_gusts", c.wind_gusts_keys, c.wind_gusts);
      add(cb + "wind_gust_speed", c.wind_gust_speed_keys, c.wind_gust_speed);
      add(cb + "wind_turbulence", c.wind_turbulence_keys, c.wind_turbulence);
      for (const auto &[name, s] : {std::pair<const char *, BoneSpring *>{"angle_spring.", &c.angle_spring},
                                    {"position_spring.", &c.position_spring},
                                    {"scale_spring.", &c.scale_spring}})
      {
        add(cb + name + "settle_speed", s->settle_speed_keys, s->settle_speed);
        add(cb + name + "bounce", s->bounce_keys, s->bounce);
        add(cb + name + "inertia", s->inertia_keys, s->inertia);
        add(cb + name + "stretch", s->stretch_keys, s->stretch);
        add(cb + name + "limit", s->limit_keys, s->limit);
        if (s == &c.scale_spring) {
          add(cb + name + "squash_limit", s->squash_limit_keys, s->squash_limit);
        }
      }
    }
  }
  for (CustomChannel &c : layer.custom_channels) {
    add(c.path, c.keys, c.value);
  }
  for (ActionPlay &a : layer.action_plays) {
    add(action_frame_path(a.name), a.frame_keys, a.frame);
  }
  /* A mask row's End Lines at Edge Reach. */
  for (size_t i = 0; i < layer.masks.size(); i++) {
    add("masks[" + std::to_string(i) + "].reach", layer.masks[i].line_reach_keys, layer.masks[i].line_reach);
  }
  /* A Joint Patch's, by its id. */
  for (JointSettings &s : layer.joint_settings) {
    add(joint_patch_path(s.patch, "length"), s.length_keys, s.length);
    add(joint_patch_path(s.patch, "side"), s.side_keys, s.side);
  }
  /* A Boolean modifier's targets' Smoothing. */
  for (size_t i = 0; i < layer.modifiers.size(); i++) {
    if (layer.modifiers[i].type == ModifierType::Boolean) {
      for (size_t j = 0; j < layer.modifiers[i].merge_targets.size(); j++) {
        MergeTarget &t = layer.modifiers[i].merge_targets[j];
        add("modifiers[" + std::to_string(i) + "].targets[" + std::to_string(j) + "].smoothing", t.smoothing_keys,
            t.smoothing);
      }
    }
    if (layer.modifiers[i].type == ModifierType::Bevel) {
      add("modifiers[" + std::to_string(i) + "].amount", layer.modifiers[i].bevel_amount_keys,
          layer.modifiers[i].bevel_amount);
    }
    if (modifier_is_deform(layer.modifiers[i].type)) {
      add("modifiers[" + std::to_string(i) + "].strength", layer.modifiers[i].deform_strength_keys,
          layer.modifiers[i].deform_strength);
    }
    if (layer.modifiers[i].type == ModifierType::FollowDeform) {
      add("modifiers[" + std::to_string(i) + "].shift", layer.modifiers[i].deform_shift_keys, layer.modifiers[i].deform_shift);
      add("modifiers[" + std::to_string(i) + "].shift2", layer.modifiers[i].deform_shift2_keys, layer.modifiers[i].deform_shift2);
    }
  }
  /* The shapes' colours that have keys: few, and the layer's own rows in the timeline, not its points'. */
  if (!layer.is_reference() && !layer.frame_by_frame) {
    for (size_t s = 0; s < layer.drawing.shapes.size(); s++) {
      shape_each_color(layer.drawing.shapes[s], [&](ColorKeys &keys, Color &color, bool fill) {
        for (size_t i = 0; i < COLOR_PARTS && !keys.blank(); i++) {
          add("shapes[" + std::to_string(s) + (fill ? "].fill_color." : "].line_color.") + COLOR_PART_NAMES[i], keys[i],
              color_part(color, i));
        }
      });
    }
  }
  if (!drawing) {
    return refs;
  }
  if (layer.is_reference()) {
    /* A reference's points move by its own offsets (by the point's place in its drawing). */
    for (size_t i = 0; i < layer.drawing.points.size(); i++) {
      if (auto it = layer.reference.points.find(layer.drawing.points[i].id); it != layer.reference.points.end()) {
        add("points[" + std::to_string(i) + "].offset", it->second.offset_keys, it->second.offset);
      }
    }
    /* And its handles' offsets, by the handle's place in its drawing. */
    const VectorDrawing &d = layer.drawing;
    for (size_t c = 0; c < d.curves.size(); c++) {
      const Curve &curve = d.curves[c];
      const int n = int(curve.points.size());
      for (int i = 0; i < n; i++) {
        for (const bool in : {true, false}) {
          const int j = in ? (i > 0 ? i - 1 : (curve.closed ? n - 1 : -1)) : (i + 1 < n ? i + 1 : (curve.closed ? 0 : -1));
          const ReferenceHandleKey key{d.points[curve.points[i].point].id,
                                       j >= 0 && j != i ? d.points[curve.points[j].point].id : 0, in};
          if (auto it = layer.reference.handles.find(key); it != layer.reference.handles.end()) {
            add("curves[" + std::to_string(c) + "].points[" + std::to_string(i) + "]." +
                    (in ? "handle_in_offset" : "handle_out_offset"),
                it->second.offset_keys, it->second.offset);
          }
        }
      }
    }
    return refs;
  }
  /* Their keys hold the Transform and the handles' Angle and Length (see layer_for_each_channel); a
   * change made through them goes back with drawing_values_from_changes. */
  drawing_changes_from_values(layer.drawing);
  for (size_t i = 0; i < layer.drawing.points.size(); i++) {
    MeshPoint &p = layer.drawing.points[i];
    const std::string base = "points[" + std::to_string(i) + "].";
    add(base + "pos", p.pos_keys, p.transform);
    add(base + "radius", p.radius_keys, p.radius);
  }
  for (size_t c = 0; c < layer.drawing.curves.size(); c++) {
    Curve &curve = layer.drawing.curves[c];
    for (size_t i = 0; i < curve.points.size(); i++) {
      CurvePoint &cp = curve.points[i];
      const std::string base = "curves[" + std::to_string(c) + "].points[" + std::to_string(i) + "].";
      add(base + "curvature", cp.curvature_keys, cp.curvature);
      add(base + "handle_in", cp.handle_in_keys, cp.change_in);
      add(base + "handle_out", cp.handle_out_keys, cp.change_out);
    }
  }
  for (size_t s = 0; s < layer.drawing.shapes.size(); s++) {
    Shape &shape = layer.drawing.shapes[s];
    add("shapes[" + std::to_string(s) + "].smoothing", shape.smoothing_keys, shape.smoothing);
  }
  return refs;
}

/* Splits "shapes[2].fill_color.g": the shape's place, whether it is the fill's, and which number (-1: the whole colour). */
static bool color_path_parse(const std::string &path, size_t *r_shape, bool *r_fill, int *r_part)
{
  const size_t close = path.rfind("shapes[", 0) == 0 ? path.find("].") : std::string::npos;
  if (close == std::string::npos || close == 7 || path.find_first_not_of("0123456789", 7) != close) {
    return false;
  }
  const std::string_view rest = std::string_view(path).substr(close + 2);
  const bool fill = rest.rfind("fill_color", 0) == 0;
  if ((!fill && rest.rfind("line_color", 0) != 0) || (rest.size() != 10 && (rest.size() != 12 || rest[10] != '.'))) {
    return false;
  }
  int part = -1;
  if (rest.size() == 12) {
    const auto name = std::find(COLOR_PART_NAMES.begin(), COLOR_PART_NAMES.end(), rest[11]);
    if (name == COLOR_PART_NAMES.end()) {
      return false;
    }
    part = int(name - COLOR_PART_NAMES.begin());
  }
  *r_shape = size_t(std::strtoull(path.c_str() + 7, nullptr, 10));
  *r_fill = fill;
  *r_part = part;
  return true;
}

bool channel_path_is_color(const std::string &path)
{
  size_t shape = 0;
  bool fill = false;
  int part = -1;
  return color_path_parse(path, &shape, &fill, &part);
}

std::string channel_path_whole(const std::string &path)
{
  size_t shape = 0;
  bool fill = false;
  int part = -1;
  return color_path_parse(path, &shape, &fill, &part) && part >= 0 ? path.substr(0, path.size() - 2) : path;
}

std::vector<std::string> channel_path_parts(const std::string &path)
{
  if (!channel_path_is_color(path)) {
    return {path};
  }
  std::vector<std::string> parts;
  for (const char name : COLOR_PART_NAMES) {
    parts.push_back(channel_path_whole(path) + "." + name);
  }
  return parts;
}

/* `paths` with each colour's four channels in its place, once each. */
static std::vector<std::string> channel_paths_parts(const std::vector<std::string> &paths)
{
  std::vector<std::string> parts;
  for (const std::string &path : paths) {
    for (std::string &part : channel_path_parts(path)) {
      if (std::find(parts.begin(), parts.end(), part) == parts.end()) {
        parts.push_back(std::move(part));
      }
    }
  }
  return parts;
}

Shape *layer_color_shape(Layer &layer, const std::string &path, bool *r_fill)
{
  size_t shape = 0;
  bool fill = false;
  int part = -1;
  if (!color_path_parse(path, &shape, &fill, &part) || !layer.has_drawing() || shape >= layer.drawing.shapes.size()) {
    return nullptr;
  }
  if (r_fill) {
    *r_fill = fill;
  }
  return &layer.drawing.shapes[shape];
}

std::string layer_color_keys_refused(Layer &layer, const std::string &path)
{
  const Shape *shape = layer_color_shape(layer, path);
  if (!shape) {
    return "";
  }
  const std::string name = shape->name.empty() ? std::string("This shape") : shape->name;
  if (layer.is_reference()) {
    return "A copy's colors follow its original: key them there";
  }
  if (layer.is_text()) {
    return "Text can't have its colors keyed: turn it into a drawing first";
  }
  if (layer.frame_by_frame) {
    return layer.name + " is frame by frame: its drawings change color by being swapped";
  }
  if (shape->material != 0) {
    return name + "'s colors are its material's: unlink it from the material to key them";
  }
  return "";
}

bool layer_color_keys_make(Layer &layer, const std::string &path)
{
  bool fill = false;
  Shape *shape = layer_color_shape(layer, path, &fill);
  if (!shape || !layer_color_keys_refused(layer, path).empty()) {
    return false;
  }
  const Shape::ColorsSeen &seen = shape->colors_seen;
  if (fill) {
    shape->fill_color_keys.make(seen.known ? seen.fill : shape->style.fill);
  }
  else {
    shape->line_color_keys.make(seen.known ? seen.line : shape->style.line);
  }
  return true;
}

/* layer_channel for the channels drivers name most (the layer's own, a bone's and its constraints',
 * custom ones), found by their path without listing every channel of the layer: a rig with many
 * drivers asks for them many times a frame (their settings, which aren't channels, too). False when
 * it isn't a channel; `r_final` says whether that's the answer (any bone's path: the full list has no
 * other bone channels) or the full list should be looked through. */
static bool layer_channel_direct(Layer &layer, const std::string &path, ChannelRef *r_ref, bool *r_final)
{
  *r_final = true;
  const auto take = [&](auto &ch, auto &value) {
    *r_ref = ChannelRef();
    r_ref->path = path;
    if constexpr (std::is_same_v<std::decay_t<decltype(value)>, float>) {
      r_ref->scalar = &ch;
      r_ref->scalar_value = &value;
    }
    else {
      r_ref->vector = &ch;
      r_ref->vector_value = &value;
    }
    return true;
  };
  if (path == "position") return take(layer.position_keys, layer.position);
  if (path == "rotation") return take(layer.rotation_keys, layer.rotation);
  if (path == "scale") return take(layer.scale_keys, layer.scale);
  if (path == "shear") return take(layer.shear_keys, layer.shear);
  if (path == "opacity") return take(layer.opacity_keys, layer.opacity);
  if (path == "visible") return take(layer.visible_keys, layer.visible_value);
  if (path == "draw_order") return take(layer.draw_order_keys, layer.draw_order);
  if (path == "switch" && layer.is_switch()) return take(layer.switch_keys, layer.switch_value);
  if (path == "drawing" && layer.frame_by_frame) return take(layer.frame_keys, layer.frame_value);
  if (path.rfind("shapes[", 0) == 0 && path.ends_with("].smoothing")) {
    const size_t s = size_t(std::strtoull(path.c_str() + 7, nullptr, 10));
    if (!layer.has_drawing() || s >= layer.drawing.shapes.size()) {
      return false;
    }
    Shape &shape = layer.drawing.shapes[s];
    return take(shape.smoothing_keys, shape.smoothing);
  }
  if (path.rfind("shapes[", 0) == 0) {
    size_t s = 0;
    bool fill = false;
    int part = -1;
    if (!color_path_parse(path, &s, &fill, &part) || part < 0 || layer.is_reference() || layer.frame_by_frame ||
        !layer.has_drawing() || s >= layer.drawing.shapes.size())
    {
      return false;
    }
    Shape &shape = layer.drawing.shapes[s];
    ColorKeys &keys = fill ? shape.fill_color_keys : shape.line_color_keys;
    return keys.made() && take(keys[size_t(part)], color_part(fill ? shape.style.fill : shape.style.line, size_t(part)));
  }
  if (path.rfind("bones[\"", 0) == 0) {
    const size_t end = bone_path_name_end(path, "\"].");
    if (end == std::string::npos) {
      return false;
    }
    const std::string_view name(path.data() + 7, end - 7);
    Bone *bone = nullptr;
    for (Bone &b : layer.bones) {
      if (b.name == name) {
        bone = &b;
        break;
      }
    }
    if (!bone) {
      return false;
    }
    const std::string_view rest(path.data() + end + 3, path.size() - end - 3);
    /* Its keys hold Transform and Angle, as layer_channels has them. */
    bone_changes_from_values(*bone);
    if (rest == "position") return take(bone->position_keys, bone->transform);
    if (rest == "angle") return take(bone->angle_keys, bone->turn);
    if (rest == "scale") return take(bone->scale_keys, bone->scale);
    if (rest == "depth") return take(bone->depth_keys, bone->depth);
    bool curve = false, curve_taken = false;
    bone_curve_channels(*bone, [&](std::string_view name, float &value, Channel<float> &keys) {
      if (!curve && rest == name) {
        curve = true;
        curve_taken = take(keys, value);
      }
    });
    if (curve) {
      return curve_taken;
    }
    constexpr std::string_view prefix = "constraints[";
    if (rest.substr(0, prefix.size()) != prefix) {
      return false;
    }
    const size_t close = rest.find("].");
    if (close == std::string_view::npos) {
      return false;
    }
    const size_t i = size_t(std::strtoull(std::string(rest.substr(prefix.size(), close - prefix.size())).c_str(), nullptr, 10));
    if (i >= bone->constraints.size()) {
      return false;
    }
    BoneConstraint &c = bone->constraints[i];
    const std::string_view field = rest.substr(close + 2);
    if (field == "influence") return take(c.influence_keys, c.influence);
    if (field == "pin") return take(c.pin_keys, c.pin);
    if (field == "follow_shift") return take(c.follow_shift_keys, c.follow_shift);
    if (field == "follow_shift2") return take(c.follow_shift2_keys, c.follow_shift2);
    if (field == "follow_shift3") return take(c.follow_shift3_keys, c.follow_shift3);
    if (field == "weight") return take(c.weight_keys, c.weight);
    if (field == "wind_catch") return take(c.wind_catch_keys, c.wind_catch);
    if (field == "push_position") return take(c.push_position_keys, c.push_position);
    if (field == "push_rotation") return take(c.push_rotation_keys, c.push_rotation);
    if (field == "gravity") return take(c.gravity_keys, c.gravity);
    if (field == "wind") return take(c.wind_keys, c.wind);
    if (field == "wind_direction") return take(c.wind_direction_keys, c.wind_direction);
    if (field == "wind_gusts") return take(c.wind_gusts_keys, c.wind_gusts);
    if (field == "wind_gust_speed") return take(c.wind_gust_speed_keys, c.wind_gust_speed);
    if (field == "wind_turbulence") return take(c.wind_turbulence_keys, c.wind_turbulence);
    for (const auto &[spring_name, spring] : {std::pair<std::string_view, BoneSpring *>{"angle_spring.", &c.angle_spring},
                                              {"position_spring.", &c.position_spring},
                                              {"scale_spring.", &c.scale_spring}})
    {
      if (field.substr(0, spring_name.size()) != spring_name) {
        continue;
      }
      const std::string_view what = field.substr(spring_name.size());
      if (what == "settle_speed") return take(spring->settle_speed_keys, spring->settle_speed);
      if (what == "bounce") return take(spring->bounce_keys, spring->bounce);
      if (what == "inertia") return take(spring->inertia_keys, spring->inertia);
      if (what == "stretch") return take(spring->stretch_keys, spring->stretch);
      if (what == "limit") return take(spring->limit_keys, spring->limit);
      if (what == "squash_limit") return take(spring->squash_limit_keys, spring->squash_limit);
    }
    return false;
  }
  for (CustomChannel &c : layer.custom_channels) {
    if (c.path == path) {
      return take(c.keys, c.value);
    }
  }
  *r_final = false;
  return false;
}

bool layer_channel(Layer &layer, const std::string &path, ChannelRef *r_ref)
{
  bool final = false;
  if (layer_channel_direct(layer, path, r_ref, &final)) {
    return true;
  }
  if (final) {
    return false;
  }
  /* Only a point's or curve's channel needs the drawing's (which works out every point's change). */
  const bool drawing = path.rfind("points[", 0) == 0 || path.rfind("curves[", 0) == 0;
  for (ChannelRef &ref : layer_channels(layer, drawing)) {
    if (ref.path == path) {
      *r_ref = ref;
      return true;
    }
  }
  return false;
}

/* A channel read on its keys only (an IK End's bend) with nothing there: keying everything leaves it unkeyed. */
template<typename T> static bool on_key_only_none(const Channel<T> &ch, const T &value, int frame)
{
  return ch.on_key_only && value == T{} && !ch.key_at(frame);
}

static bool refs_have(const std::vector<ChannelRef> &refs, const void *channel)
{
  return std::any_of(refs.begin(), refs.end(), [&](const ChannelRef &ref) {
    return channel == (ref.scalar ? static_cast<const void *>(ref.scalar) : static_cast<const void *>(ref.vector));
  });
}

int layer_ik_shown_keys(Layer &layer, const Layer &shown, int frame, const std::function<bool(const void *)> &keyed,
                        const KeyType *type)
{
  if (frame <= 0 || !layer.is_bone_layer() || shown.pose_frame != frame || shown.bones.size() != layer.bones.size() ||
      std::none_of(layer.bones.begin(), layer.bones.end(),
                   [](const Bone &b) { return bone_ik_end(b) || bone_ik_base(b); }))
  {
    return 0;
  }
  const IKSolvedPose solved = armature_ik_solved(shown);
  /* The chains a key goes onto, and those sharing a bone that is keyed for one of them. */
  std::vector<char> joined(solved.points.size(), 0);
  std::set<size_t> turned;
  for (bool more = true; more;) {
    more = false;
    for (size_t p = 0; p < solved.points.size(); p++) {
      const IKSolvedPose::Point &point = solved.points[p];
      if (joined[p]) {
        continue;
      }
      bool touched = std::any_of(point.chain.begin(), point.chain.end(), [&](size_t j) {
        const Bone &b = layer.bones[j];
        return turned.contains(j) || keyed(&b.angle_keys) || keyed(&b.position_keys) || keyed(&b.scale_keys);
      });
      for (const BoneConstraint &c : layer.bones[point.bone].constraints) {
        touched = touched || (c.type == point.type && c.enabled && keyed(&c.pin_keys));
      }
      if (!touched) {
        continue;
      }
      joined[p] = 1;
      more = true;
      for (const std::vector<size_t> *bones : {&point.chain, &point.kept}) {
        for (const size_t j : *bones) {
          if (std::abs(solved.turns[j]) > 1e-7f) {
            turned.insert(j);
          }
        }
      }
    }
  }
  for (size_t p = 0; p < solved.points.size(); p++) {
    const IKSolvedPose::Point &point = solved.points[p];
    BoneConstraint *end = joined[p] && point.type == BoneConstraintType::IKEnd ?
                              const_cast<BoneConstraint *>(bone_ik_end(layer.bones[point.bone])) :
                              nullptr;
    /* (In an action the path kept is the mainline's.) */
    if (!end || end->pin_keys.actions.contains("") ||
        std::any_of(point.chain.begin(), point.chain.end(), [&](size_t j) {
          const Bone &b = layer.bones[j];
          return b.angle_keys.actions.contains("") || b.position_keys.actions.contains("") ||
                 b.scale_keys.actions.contains("");
        }))
    {
      continue;
    }
    if (key_add_in_place(end->path_keys, frame) && type) {
      end->path_keys.key_at(frame)->type = *type;
    }
  }
  for (const size_t j : turned) {
    Bone &bone = layer.bones[j];
    Channel<float> &ch = bone.angle_keys;
    const float value = shown.bones[j].turn + solved.turns[j];
    const float base = value - shown.bones[j].angle_keys.from_action_bones;
    const float unturned = base - solved.turns[j];
    std::map<int, float> was;
    for (size_t p = 0; p < solved.points.size(); p++) {
      const IKSolvedPose::Point &point = solved.points[p];
      const auto has = [&](const std::vector<size_t> &bones) {
        return std::find(bones.begin(), bones.end(), j) != bones.end();
      };
      if (joined[p] && (has(point.chain) || has(point.kept))) {
        for (const int k : point.frames) {
          was[k] = ch.animated() ? ch.evaluate(k) : k == 0 ? 0.0f : unturned;
        }
      }
    }
    if (!ch.animated()) {
      first_setup_key_put(ch, unturned, true);
    }
    /* On the chain's other keys its own angles are what shows: it is held there where this key would take it along. */
    const Channel<float> before = ch;
    std::set<int> held;
    for (bool more = true; more;) {
      more = false;
      ch = before;
      for (const int k : held) {
        hold_key_put(ch, k, was[k]);
      }
      if (keyed(&ch)) {
        ch.set_key(frame, base);
      }
      else {
        hold_key_put(ch, frame, base);
      }
      /* (The nearest either side, which may hold those past it too.) */
      const auto off = [&](const std::pair<const int, float> &w) {
        return w.first != frame && !ch.key_at(w.first) && std::abs(ch.evaluate(w.first) - w.second) > 1e-6f;
      };
      const auto next = was.upper_bound(frame);
      if (const auto after = std::find_if(next, was.end(), off); after != was.end()) {
        more = held.insert(after->first).second;
      }
      if (const auto prior = std::find_if(std::make_reverse_iterator(next), was.rend(), off); prior != was.rend()) {
        more = held.insert(prior->first).second || more;
      }
    }
    if (type) {
      ch.key_at(frame)->type = *type;
    }
    ch.unkeyed_edit.on = false;
    if (&layer == &shown) {
      bone.turn = value;
      bone_values_from_changes(bone);
      ch.last = value;
      ch.has_last = true;
    }
  }
  return int(turned.size());
}

int layer_insert_keys(Layer &layer, int frame)
{
  int count = 0;
  layer_ik_shown_keys(layer, layer, frame, [](const void *) { return true; });
  layer_for_each_channel(layer, [&](auto &ch, auto &value) {
    if ((ch.keyed_by_hand && !ch.animated()) || on_key_only_none(ch, value, frame)) {
      return;
    }
    /* Keys hold the value without what action bone actions add. */
    const auto base = value - ch.from_action_bones;
    if (!ch.animated() && frame != 0) {
      first_setup_key_put(ch, base, g_channel_is_change);
    }
    ShownKey(ch, value, frame).put(ch, frame);
    ch.last = value;
    ch.has_last = true;
    count++;
  });
  return count;
}

int layer_insert_filtered_keys(Layer &layer, const KeyFilter &filter, int frame, bool own_angles)
{
  int count = 0;
  const auto key = [&](auto &ch, auto &value, const std::string &path) {
    /* As layer_insert_keys: a setting keyed only by hand (a mask's Reach) waits to be keyed so. */
    if ((ch.keyed_by_hand && !ch.animated()) || on_key_only_none(ch, value, frame)) {
      return;
    }
    const auto base = value - ch.from_action_bones;
    if (!ch.animated() && frame != 0) {
      first_setup_key_put_on(layer, path, ch, base);
    }
    ShownKey(ch, value, frame).put(ch, frame);
    ch.last = value;
    ch.has_last = true;
    count++;
  };
  const std::vector<ChannelRef> refs = layer_filtered_channels(layer, filter);
  if (!own_angles) {
    layer_ik_shown_keys(layer, layer, frame, [&](const void *ch) { return refs_have(refs, ch); });
  }
  for (const ChannelRef &ref : refs) {
    if (ref.scalar) {
      key(*ref.scalar, *ref.scalar_value, ref.path);
    }
    else if (ref.vector) {
      key(*ref.vector, *ref.vector_value, ref.path);
    }
  }
  return count;
}

/* A property with no keys left isn't animated: once only the setup key (frame 0)
 * is left, it goes too, and the value stays what frame 0 had. */
template<typename T> static void drop_lone_setup_key(Channel<T> &ch, T &value)
{
  if (ch.keys.size() == 1 && ch.keys.front().frame == 0 && !ch.posed()) {
    value = ch.keys.front().value + ch.from_action_bones;
    ch.last = value;
    ch.keys.clear();
  }
}

template<typename T> static bool delete_key(Channel<T> &ch, T &value, int frame)
{
  if (frame == 0 && (ch.keys.size() > 1 || ch.posed())) {
    return false;
  }
  const KeyEnds ends = key_ends(ch);
  const bool removed = ch.remove_key(frame);
  /* Only what this took away can leave the setup key alone (one already alone is kept: nothing was deleted). */
  if (removed) {
    ch.unkeyed_edit.on = false;
    keys_ends_release(ch, ends);
    drop_lone_setup_key(ch, value);
  }
  return removed;
}

bool channel_delete_key(Channel<float> &ch, float &value, int frame)
{
  return delete_key(ch, value, frame);
}

bool channel_delete_key(Channel<float2> &ch, float2 &value, int frame)
{
  return delete_key(ch, value, frame);
}

int layer_toggle_keys(Layer &layer, const std::vector<std::string> &paths, int frame, int mode)
{
  std::vector<ChannelRef> refs;
  /* A colour gets its channels as it is first keyed: with none it has no key to take off. */
  const bool making = mode > 0 || (mode == 0 && layer_key_state(layer, paths, frame) != 2);
  for (const std::string &path : channel_paths_parts(paths)) {
    if (making && channel_path_is_color(path)) {
      layer_color_keys_make(layer, path);
    }
    ChannelRef ref;
    if (layer_channel(layer, path, &ref)) {
      refs.push_back(ref);
    }
  }
  bool keyed = false;
  for (const ChannelRef &ref : refs) {
    keyed |= ref.scalar ? ref.scalar->key_at(frame) != nullptr : ref.vector->key_at(frame) != nullptr;
  }
  if (mode != 0) {
    keyed = mode < 0;
  }
  int count = 0;
  if (!keyed) {
    layer_ik_shown_keys(layer, layer, frame, [&](const void *ch) { return refs_have(refs, ch); });
  }
  const auto toggle = [&](auto &ch, auto &value, const std::string &path) {
    if (keyed) {
      count += delete_key(ch, value, frame) ? 1 : 0;
      return;
    }
    const auto base = value - ch.from_action_bones;
    if (!ch.animated() && frame != 0) {
      /* The setup key takes the value from before an edit not yet keyed. */
      first_setup_key_put_on(layer, path, ch, base);
    }
    ShownKey(ch, value, frame).put(ch, frame);
    ch.last = value;
    ch.has_last = true;
    count++;
  };
  for (const ChannelRef &ref : refs) {
    if (ref.scalar) {
      toggle(*ref.scalar, *ref.scalar_value, ref.path);
    }
    else {
      toggle(*ref.vector, *ref.vector_value, ref.path);
    }
  }
  for (Bone &bone : layer.bones) {
    bone_values_from_changes(bone);
  }
  if (!layer.is_reference()) {
    drawing_values_from_changes(layer.drawing);
  }
  return keyed ? -count : count;
}

int layer_action_bone_state(Layer &layer, const std::vector<std::string> &paths)
{
  for (const std::string &path : paths) {
    ChannelRef ref;
    if (layer_channel(layer, path, &ref) &&
        (ref.scalar ? ref.scalar->action_bone_live : ref.vector->action_bone_live))
    {
      return KEY_STATE_ACTION_BONE;
    }
  }
  return 0;
}

std::vector<ChannelSource> layer_channel_sources(Document &doc, Layer &layer, const std::string &path)
{
  std::vector<ChannelSource> sources;
  ChannelRef ref;
  if (!layer_channel(layer, path, &ref) || !(ref.scalar ? ref.scalar->action_bone_live : ref.vector->action_bone_live)) {
    return sources;
  }
  const void *target = ref.scalar ? static_cast<const void *>(ref.scalar) : static_cast<const void *>(ref.vector);
  for (const Layer *flat : document_layers_flat(doc)) {
    if (!flat->is_bone_layer() || flat->actions.empty()) {
      continue;
    }
    Layer &owner = *layer_find(doc, flat->id);
    /* What plays, as apply_action_bone_actions_playing has it. */
    std::vector<std::pair<std::string, float>> playing = action_bone_actions_playing(owner);
    ActionOwnLengths lengths;
    action_own_frames(owner, FRAME_NONE, lengths, playing);
    for (const BoneFix &fix : owner.bone_fixes) {
      if (!action_muted(owner, fix.name)) {
        playing.push_back({fix.name, 0.0f});
      }
    }
    std::set<const void *> action_bones;
    for (const std::string &name : owner.actions) {
      if (const Bone *b = action_bone_of(owner, name)) {
        action_bones.insert({&b->position_keys, &b->angle_keys, &b->scale_keys});
      }
    }
    for (const auto &[name, t] : playing) {
      if (name == doc.action && owner.id == doc.action_layer) {
        continue;
      }
      const BoneFix *fix = bone_fix_find(owner, name);
      const Bone *by = fix ? nullptr : action_bone_of(owner, name);
      const Bone *knob = fix ? nullptr : controller_of_action(owner, name, nullptr);
      ChannelSource source;
      source.owner = owner.id;
      source.action = name;
      if (fix) {
        const BoneFixPlay at = bone_fix_play(owner, *fix);
        if (at.strength <= 0.0f) {
          continue;
        }
        source.kind = ChannelSourceKind::Fix;
        source.amount = at.strength;
        const Bone *first = fix->follows.empty() ? nullptr : bone_find(owner, fix->follows.front());
        source.bone = first ? first->name : std::string();
      }
      else {
        const float length = action_length(owner, name);
        source.amount = length > 0.0f ? std::clamp(t / length, 0.0f, 1.0f) : 0.0f;
        source.kind = by ? (bone_is_controller(*by) ? ChannelSourceKind::Knob : ChannelSourceKind::ActionBone)
                         : ChannelSourceKind::Action;
        source.bone = by ? by->name : std::string();
      }
      bool moves = false;
      owner_for_each_channel_with(owner, name, [&](auto &ch, auto &value) {
        if (static_cast<const void *>(&ch) != target ||
            (by && target == static_cast<const void *>(&by->angle_keys)) ||
            (knob && target == static_cast<const void *>(&knob->position_keys)) ||
            (fix && (action_bones.count(target) || bone_fix_tracing(owner, *fix, target))))
        {
          return;
        }
        const auto it = ch.actions.find(name);
        if (it == ch.actions.end()) {
          return;
        }
        /* An action keys every bone, most held still: only one that takes it somewhere. (A Replace fix, what it has keys on:
         * it is what the rest plays there that it changes.) */
        moves = fix && fix->blend == BoneFixBlend::Replace && it->second.size() > 1;
        const auto setup = action_setup_of(ch, value);
        for (const auto &k : it->second) {
          const auto off = k.value - setup;
          if constexpr (std::is_same_v<std::decay_t<decltype(off)>, float>) {
            moves = moves || std::abs(off) > 1e-6f;
          }
          else {
            moves = moves || std::abs(off.x) > 1e-6f || std::abs(off.y) > 1e-6f;
          }
        }
      });
      if (moves) {
        sources.push_back(std::move(source));
      }
    }
  }
  return sources;
}

bool layer_channel_own_value(Layer &layer, const std::string &path, float2 *r_own, float2 *r_shown, bool *r_vector)
{
  ChannelRef ref;
  if (!layer_channel(layer, path, &ref)) {
    return false;
  }
  *r_vector = ref.vector != nullptr;
  if (ref.scalar) {
    *r_shown = float2{*ref.scalar_value, 0.0f};
    *r_own = float2{*ref.scalar_value - ref.scalar->from_action_bones, 0.0f};
  }
  else {
    *r_shown = *ref.vector_value;
    *r_own = *ref.vector_value - ref.vector->from_action_bones;
  }
  return true;
}

int layer_key_state(Layer &layer, const std::vector<std::string> &paths, int frame)
{
  int state = 0;
  for (const std::string &path : channel_paths_parts(paths)) {
    ChannelRef ref;
    if (!layer_channel(layer, path, &ref)) {
      continue;
    }
    const bool animated = ref.scalar ? ref.scalar->animated() : ref.vector->animated();
    const bool here = ref.scalar ? ref.scalar->key_at(frame) != nullptr : ref.vector->key_at(frame) != nullptr;
    state = std::max(state, here ? 2 : animated ? 1 : 0);
  }
  return state;
}

int layer_delete_keys(Layer &layer, int frame)
{
  int count = 0;
  layer_for_each_channel(layer, [&](auto &ch, auto &value) { count += delete_key(ch, value, frame) ? 1 : 0; });
  return count;
}

std::vector<int> layer_key_frames(const Layer &layer)
{
  std::set<int> frames;
  layer_for_each_channel(const_cast<Layer &>(layer), [&](auto &ch, auto & /*value*/) {
    for (const auto &key : ch.keys) {
      frames.insert(key.frame);
    }
  });
  return {frames.begin(), frames.end()};
}

bool layer_keys_loop(const Layer &layer)
{
  bool loops = false;
  layer_for_each_channel(const_cast<Layer &>(layer), [&](auto &ch, auto & /*value*/) {
    loops = loops || std::any_of(ch.keys.begin(), ch.keys.end(), [](const auto &k) { return k.interp == Interp::Cycle; });
  });
  return loops;
}

/* `f(channel, key)` for every Cycle key of the timeline being edited, always in the same order. */
template<typename F> static void cycle_keys_each(std::vector<Layer> &layers, F &&f)
{
  for (Layer &layer : layers) {
    layer_for_each_channel<false>(layer, [&](auto &ch, auto & /*value*/) {
      for (auto &k : ch.keys) {
        if (k.interp == Interp::Cycle) {
          f(ch, k);
        }
      }
    });
    cycle_keys_each(layer.children, f);
  }
}

std::vector<PlayedOver> document_played_over(const Document &doc)
{
  std::vector<PlayedOver> out;
  cycle_keys_each(const_cast<Document &>(doc).layers, [&](const auto &ch, const auto &k) {
    const PlayedOver over{cycle_start(ch, k), k.frame, &k == &ch.keys.back()};
    if (over.start < over.end && std::find(out.begin(), out.end(), over) == out.end()) {
      out.push_back(over);
    }
  });
  return out;
}

CyclesLanding::CyclesLanding(Document &doc, int frame) : doc_(doc), frame_(frame)
{
  animation_record(doc);
  /* (One that starts over from its own frame plays nothing over: it holds.) */
  cycle_keys_each(doc.layers, [&](const auto & /*ch*/, auto &k) {
    if (k.frame == frame) {
      were_.push_back({k.cycle_absolute, k.cycle_frame});
      k.cycle_absolute = true;
      k.cycle_frame = frame;
    }
  });
  doc.frame_current = frame;
  animation_evaluate(doc, frame);
}

CyclesLanding::~CyclesLanding()
{
  animation_record(doc_);
  size_t i = 0;
  cycle_keys_each(doc_.layers, [&](const auto & /*ch*/, auto &k) {
    if (k.frame == frame_ && i < were_.size()) {
      std::tie(k.cycle_absolute, k.cycle_frame) = were_[i++];
    }
  });
  animation_evaluate(doc_, frame_);
}

/* The last frame at or before `frame` on which what `ch` plays isn't what it played on the frame before, if after `since`; else
 * `since`. */
template<typename T> static int channel_last_moving(const Channel<T> &ch, int frame, int since)
{
  if (ch.keys.empty() || since >= frame) {
    return since;
  }
  const auto at = [&](int f) { return ch.evaluate(frame_played(f)); };
  /* (Between equal keys what is worked out can differ by a rounding: that is no move.) */
  const auto alike = [&](const T &a, const T &b) {
    if constexpr (std::is_same_v<T, float>) {
      return a == b || (!ch.constant && std::fabs(a - b) <= 1e-6f * std::max(1.0f, std::fabs(a)));
    }
    else if constexpr (std::is_same_v<T, float2>) {
      return a == b || (!ch.constant && distance(a, b) <= 1e-6f * std::max(1.0f, length(a)));
    }
    else {
      return a == b;
    }
  };
  /* Whether a path goes out and comes back between two keys. */
  const auto leaves = [](const Key<T> &a, const Key<T> &b) {
    if constexpr (std::is_same_v<T, float2>) {
      return stretch_handles_own(a, b) || !b.path_controls.empty();
    }
    return false;
  };
  /* What each stretch between two keys, or loop past a Cycle key, shows, the last one first. */
  for (size_t i = ch.keys.size(); i-- > 0;) {
    const Key<T> &from = ch.keys[i];
    const Key<T> *next = i + 1 < ch.keys.size() ? &ch.keys[i + 1] : nullptr;
    if (from.frame >= frame) {
      continue;
    }
    if (from.frame <= since && next && next->frame <= since) {
      break;
    }
    const int end = next ? std::min(frame, next->frame) : frame;
    int start = from.frame;
    int f = end;
    if (from.interp == Interp::Cycle) {
      /* (Played over and over up to the next key: the last round tells, and that key's own frame.) */
      const int round = from.frame - cycle_start(ch, from);
      start = std::max(start, end - std::max(round, 0) - 1);
    }
    else if (!next) {
      continue;
    }
    else if (next->interp != Interp::Cycle && !leaves(from, *next) && alike(at(from.frame), at(next->frame))) {
      /* (Both ends alike: nothing between them, or as good as.) */
      continue;
    }
    for (start = std::max(start, since); f > start; f--) {
      if (!alike(at(f), at(f - 1))) {
        return f;
      }
    }
  }
  return since;
}

int brush_boil_step(Document &doc, const Layer &layer, const BrushSettings &brush, int frame)
{
  const BrushBoil mode = BrushBoil(std::clamp(brush.boil_mode, 0, int(BrushBoil::WhileMoving)));
  if (mode == BrushBoil::Off) {
    return -1;
  }
  /* (Frame 0 as it plays, with its pose, is the frame it is: not another step.) */
  frame = frame_number(frame);
  const int every = std::clamp(brush.boil_every, 1, BOIL_EVERY_MOST);
  const auto steps_to = [&](int f) { return f >= 0 ? f / every : -((-f + every - 1) / every); };
  int step = 0;
  if (mode == BrushBoil::EveryFrames) {
    step = steps_to(frame);
  }
  else {
    /* What moves the line: its layer's keys and those of the layers it is inside (a bone layer's bones). */
    std::vector<Layer *> chain;
    const auto add = [&](Layer *l) {
      if (l && chain.size() < 64 && std::find(chain.begin(), chain.end(), l) == chain.end()) {
        chain.push_back(l);
      }
    };
    for (Layer *l = const_cast<Layer *>(&layer); l && chain.size() < 64; l = layer_parent(doc, l->id)) {
      add(l);
    }
    /* And what moves the original of each live copy among them, as it shows here: its keys, and where it shows as bent there,
     * those of the bones and deforms around it. */
    for (size_t i = 0; i < chain.size(); i++) {
      const Layer &copy = *chain[i];
      if (!copy.is_reference() || !copy.reference.follow_animation) {
        continue;
      }
      Layer *source = layer_find(doc, copy.reference_source);
      add(source);
      for (Layer *up = source && copy.reference.match_original ? layer_parent(doc, source->id) : nullptr; up;
           up = layer_parent(doc, up->id))
      {
        add(up->type == LayerType::Bone || !up->modifiers.empty() ? up : nullptr);
      }
    }
    std::set<int> keys;
    for (Layer *l : chain) {
      for (const int f : layer_key_frames(*l)) {
        keys.insert(f);
      }
    }
    if (mode == BrushBoil::OnKeys) {
      step = int(std::distance(keys.begin(), keys.upper_bound(frame)));
    }
    else {
      /* The last frame at or before this one that moves: on a hold the step stays what it was when the hold began. */
      int last_moving = -1;
      for (Layer *l : chain) {
        layer_for_each_channel(*l, [&](auto &ch, auto & /*value*/) {
          last_moving = std::max(last_moving, channel_last_moving(ch, frame, last_moving));
        });
      }
      step = last_moving < 0 ? 0 : steps_to(last_moving);
    }
  }
  if (brush.boil_variants > 0) {
    const int v = std::clamp(brush.boil_variants, 1, BOIL_VARIANTS_MOST);
    step = ((step % v) + v) % v;
  }
  return step;
}

bool layer_has_keys(const Layer &layer)
{
  bool any = false;
  layer_for_each_channel<false>(const_cast<Layer &>(layer), [&](auto &ch, auto & /*value*/) { any |= !ch.keys.empty(); });
  return any;
}

bool layer_channel_pinned(Layer &layer, const std::string &path)
{
  ChannelRef ref;
  return layer_channel(layer, channel_path_parts(path).front(), &ref) && (ref.scalar ? ref.scalar->pinned : ref.vector->pinned);
}

int layer_pin_channels(Layer &layer, const std::vector<std::string> &paths, bool pinned)
{
  int changed = 0;
  for (const std::string &path : channel_paths_parts(paths)) {
    if (pinned && channel_path_is_color(path)) {
      layer_color_keys_make(layer, path);
    }
    ChannelRef ref;
    if (!layer_channel(layer, path, &ref)) {
      continue;
    }
    bool &flag = ref.scalar ? ref.scalar->pinned : ref.vector->pinned;
    changed += flag != pinned ? 1 : 0;
    flag = pinned;
  }
  return changed;
}

int document_clear_pins(Document &doc)
{
  int cleared = 0;
  const auto unpin = [&](Layer &layer) {
    layer_for_each_channel(layer, [&](auto &ch, auto & /*value*/) {
      cleared += ch.pinned ? 1 : 0;
      ch.pinned = false;
    });
  };
  for (const Layer *layer : document_layers_flat(doc)) {
    unpin(*layer_find(doc, layer->id));
  }
  unpin(doc.simulation);
  unpin(doc.camera);
  return cleared;
}

std::string channel_label(Layer &layer, const std::string &path, bool owner)
{
  static const std::pair<const char *, const char *> NAMES[] = {
      {"position", "Position"},
      {"rotation", "Rotation"},
      {"scale", "Scale"},
      {"shear", "Shear"},
      {"depth", "Depth"},
      {"curve_turn", "Curve Joint Turn"},
      {"curve_lined", "Curve Joint Lined Up"},
      {"curve_head_angle", "Curve Head Angle"},
      {"curve_parent_angle", "Curve Parent Angle"},
      {"curve_head_reach", "Curve Head Reach"},
      {"curve_parent_reach", "Curve Parent Reach"},
      {"curve_tail_turn", "Curve Tail Turn"},
      {"curve_tail_lined", "Curve Tail Lined Up"},
      {"curve_tail_angle", "Curve Tail Angle"},
      {"curve_tail_reach", "Curve Tail Reach"},
      {"opacity", "Opacity"},
      {"visible", "Visibility"},
      {"draw_order", "Draw Order"},
      {"switch", "Switch"},
      {"drawing", "Drawings"},
      {"angle", "Angle"},
      {"influence", "Influence"},
      {"gravity", "Gravity"},
      {"wind", "Wind"},
      {"wind_catch", "Wind Catch"},
      {"push_position", "Push Position"},
      {"push_rotation", "Push Rotation"},
      {"wind_direction", "Wind Direction"},
      {"wind_gusts", "Gusts"},
      {"wind_gust_speed", "Gust Speed"},
      {"wind_turbulence", "Turbulence"},
      {"settle_speed", "Settle Speed"},
      {"bounce", "Bounce"},
      {"weight", "Weight"},
      {"inertia", "Inertia"},
      {"stretch", "Stretch"},
      {"zoom", "Zoom"},
  };
  const auto name_of = [](const std::string &id) -> std::string {
    for (const auto &[key, name] : NAMES) {
      if (id == key) {
        return name;
      }
    }
    return id;
  };
  if (path.rfind("masks[", 0) == 0) {
    /* "Mask 1: Reach". */
    const std::string name = "Mask " + std::to_string(std::atoi(path.c_str() + 6) + 1) + ": Reach";
    return owner ? layer.name + ": " + name : name;
  }
  if (path.rfind("joint_patches[", 0) == 0) {
    /* "Joint Patch: Length", numbered where the layer has several. */
    const uint64_t id = std::strtoull(path.c_str() + 14, nullptr, 10);
    std::string name = "Joint Patch";
    for (size_t i = 0; layer.joint_settings.size() > 1 && i < layer.joint_settings.size(); i++) {
      name += layer.joint_settings[i].patch == id ? " " + std::to_string(i + 1) : "";
    }
    name += path.ends_with("].side") ? ": Side" : ": Length";
    return owner ? layer.name + ": " + name : name;
  }
  bool fill = false;
  if (const Shape *shape = layer_color_shape(layer, path, &fill)) {
    /* "Hair: Fill Color", or the shape's place in the drawing where it has no name. */
    const std::string name = (shape->name.empty() ? "Shape " + std::to_string(shape - layer.drawing.shapes.data() + 1) :
                                                    shape->name) + (fill ? ": Fill Color" : ": Line Color");
    return owner ? layer.name + ": " + name : name;
  }
  if (path.rfind("bones[\"", 0) != 0) {
    /* The camera turns about its centre: its Roll. */
    const std::string name = layer.id == CAMERA_LAYER_ID && path == "rotation" ? std::string("Roll") : name_of(path);
    return owner ? layer.name + ": " + name : name;
  }
  const size_t end = bone_path_name_end(path);
  if (end == std::string::npos) {
    return path;
  }
  const std::string bone_name = path.substr(7, end - 7);
  std::string rest = path.substr(std::min(end + 3, path.size()));
  std::string label;
  if (rest.rfind("constraints[", 0) == 0) {
    /* "IK: Influence", "Dynamics: Angle Bounce", "Dynamics: Max Swing". */
    const int i = std::atoi(rest.c_str() + 12);
    const Bone *bone = bone_find_by_name(layer, bone_name);
    const std::string constraint = bone && i >= 0 && i < int(bone->constraints.size()) ? bone->constraints[i].name
                                                                                        : "Constraint";
    rest = rest.substr(std::min(rest.find('.') + 1, rest.size()));
    std::string setting;
    for (const auto &[prefix, channel, limit] :
         {std::tuple{"angle_spring.", "Angle", "Max Swing"}, std::tuple{"position_spring.", "Position", "Max Distance"},
          std::tuple{"scale_spring.", "Squash & Stretch", "Max Stretch"}})
    {
      if (rest.rfind(prefix, 0) == 0) {
        const std::string what = rest.substr(std::string(prefix).size());
        setting = what == "limit"          ? std::string(limit)
                  : what == "squash_limit" ? std::string("Max Squash")
                                           : std::string(channel) + " " + name_of(what);
      }
    }
    label = constraint + ": " + (setting.empty() ? name_of(rest) : setting);
  }
  else {
    /* A bone's position is its Transform, as the Bone panel names it (the change from setup). */
    label = rest == "position" ? std::string("Transform") : name_of(rest);
  }
  return owner ? bone_name + ": " + label : label;
}

KeyKind channel_kind(const std::string &path)
{
  if (simulation_path(path)) {
    return KEY_SIMULATION;
  }
  if (path.rfind("bones[", 0) == 0 && path.find(".constraints[") != std::string::npos) {
    return KEY_CONSTRAINTS;
  }
  if (path.rfind("points[", 0) == 0 || path.rfind("curves[", 0) == 0) {
    return KEY_POINTS;
  }
  if (path.rfind("bones[", 0) == 0) {
    return path.size() > 6 && path.compare(path.size() - 6, 6, ".angle") == 0 ? KEY_BONE_ANGLE : KEY_BONE_TRANSFORM;
  }
  if (path == "rotation") {
    return KEY_LAYER_ANGLE;
  }
  if (path == "opacity") {
    return KEY_OPACITY;
  }
  if (path == "visible") {
    return KEY_VISIBILITY;
  }
  if (path == "switch" || path == "drawing") {
    return KEY_SWITCH;
  }
  if (path == "draw_order") {
    return KEY_DRAW_ORDER;
  }
  if (channel_path_is_color(path)) {
    return KEY_COLOR;
  }
  return KEY_LAYER_TRANSFORM;
}

/* Whether the thing a channel animates is selected: the point (or the curve point's point), or
 * the bone; every channel of the camera while it is picked. Other layer channels have no thing of
 * their own. */
static bool channel_thing_selected(const Layer &layer, const std::string &path, const KeyFilter &filter)
{
  if (layer.id == CAMERA_LAYER_ID) {
    return layer.selected;
  }
  const bool color = channel_path_is_color(path);
  if ((path.rfind("points[", 0) == 0 || path.rfind("curves[", 0) == 0 || color) && filter.point_layers &&
      !filter.point_layers->contains(layer.id))
  {
    return false;
  }
  if (color) {
    /* A shape counts as selected when all its points are. */
    const Shape *shape = layer_color_shape(const_cast<Layer &>(layer), path);
    const std::vector<int> points = shape ? shape_points(layer.drawing, *shape) : std::vector<int>();
    return !points.empty() && std::all_of(points.begin(), points.end(), [&](int p) {
      return layer.drawing.points[size_t(p)].selected;
    });
  }
  const auto number_after = [&](size_t at) { return std::atoi(path.c_str() + at); };
  if (path.rfind("points[", 0) == 0) {
    const int i = number_after(7);
    return i >= 0 && i < int(layer.drawing.points.size()) && layer.drawing.points[i].selected;
  }
  if (path.rfind("curves[", 0) == 0) {
    const int c = number_after(7);
    const size_t at = path.find("points[");
    if (c < 0 || c >= int(layer.drawing.curves.size()) || at == std::string::npos) {
      return false;
    }
    const int k = number_after(at + 7);
    const Curve &curve = layer.drawing.curves[c];
    return k >= 0 && k < int(curve.points.size()) && layer.drawing.points[curve.points[k].point].selected;
  }
  if (path.rfind("bones[\"", 0) == 0) {
    const size_t end = bone_path_name_end(path);
    const Bone *bone = end == std::string::npos ? nullptr : bone_find_by_name(layer, path.substr(7, end - 7));
    return bone && (bone->selected || bone->select_head || bone->select_tail);
  }
  return false;
}

bool key_filter_path_matches(const KeyFilter &filter, const std::string &path)
{
  if (filter.path.empty()) {
    return true;
  }
  if (filter.path.back() == '.') {
    return path.rfind(filter.path, 0) == 0;
  }
  return path == filter.path || (path.rfind("shapes[", 0) == 0 && channel_path_whole(path) == channel_path_whole(filter.path));
}

static std::vector<ChannelRef> layer_filtered_channels_all(Layer &layer, const KeyFilter &filter);

std::vector<ChannelRef> layer_filtered_channels(Layer &layer, const KeyFilter &filter)
{
  std::vector<ChannelRef> refs = layer_filtered_channels_all(layer, filter);
  if (filter.channels) {
    std::erase_if(refs, [&](const ChannelRef &r) {
      return !filter.channels->count(r.scalar ? static_cast<const void *>(r.scalar) : r.vector);
    });
  }
  return refs;
}

static std::vector<ChannelRef> layer_filtered_channels_all(Layer &layer, const KeyFilter &filter)
{
  std::vector<ChannelRef> refs;
  const bool pinned_only = filter.pinned_only || (filter.pins_of && filter.pins_of->contains(layer.id));
  /* Pinned ones are asked of every layer every frame (the timeline's Pinned row): most have none. */
  if (pinned_only) {
    bool any = false;
    layer_for_each_channel<false>(layer, [&](auto &ch, auto & /*value*/) { any |= ch.pinned; });
    if (!any) {
      return refs;
    }
  }
  /* A drawing's points and curves are only needed when their kind is asked for. */
  const bool drawing = (filter.kinds & KEY_POINTS) &&
                       (filter.path.empty() || filter.path.rfind("points[", 0) == 0 ||
                        filter.path.rfind("curves[", 0) == 0);
  const std::vector<ChannelRef> channels = layer_channels(layer, drawing, filter.path);
  const bool picked_bones = filter.picked_bones_only &&
                            (!filter.picked_bones_or_all ||
                             std::any_of(layer.bones.begin(), layer.bones.end(), [](const Bone &b) {
                               return b.selected || b.select_head || b.select_tail;
                             }));
  for (const ChannelRef &ref : channels) {
    const KeyKind kind = channel_kind(ref.path);
    if (!(filter.kinds & kind) || !key_filter_path_matches(filter, ref.path)) {
      continue;
    }
    if (pinned_only && !(ref.scalar ? ref.scalar->pinned : ref.vector->pinned)) {
      continue;
    }
    if (filter.selected_only && !channel_thing_selected(layer, ref.path, filter)) {
      continue;
    }
    if (picked_bones && ref.path.rfind("bones[\"", 0) == 0 && !channel_thing_selected(layer, ref.path, filter) &&
        !((filter.picked_bones_or_all || filter.pins_of) && (ref.scalar ? ref.scalar->pinned : ref.vector->pinned)))
    {
      continue;
    }
    refs.push_back(ref);
  }
  return refs;
}

/* Calls f(channel) for every channel of `layers` that passes the filter. */
template<typename F> static void filtered_for_each(const std::vector<Layer *> &layers, const KeyFilter &filter, F &&f);

bool layers_channel_among(const std::vector<Layer *> &layers, const KeyFilter &filter,
                          const std::set<const void *> &channels)
{
  bool found = false;
  if (!channels.empty()) {
    filtered_for_each(layers, filter, [&](auto &ch) { found = found || channels.count(&ch) > 0; });
  }
  return found;
}

template<typename F>
static void filtered_for_each_all(const std::vector<Layer *> &layers, const KeyFilter &filter, F &&f);

template<typename F> static void filtered_for_each(const std::vector<Layer *> &layers, const KeyFilter &filter, F &&f)
{
  if (!filter.channels) {
    filtered_for_each_all(layers, filter, f);
    return;
  }
  KeyFilter rest = filter;
  rest.channels.reset();
  filtered_for_each_all(layers, rest, [&](auto &ch) {
    if (filter.channels->count(&ch)) {
      f(ch);
    }
  });
}

template<typename F>
static void filtered_for_each_all(const std::vector<Layer *> &layers, const KeyFilter &filter, F &&f)
{
  for (Layer *layer : layers) {
    if (filter.everything()) {
      layer_for_each_channel<false>(*layer, [&](auto &ch, auto & /*value*/) { f(ch); });
      continue;
    }
    /* A drawing's channels are all points' (KEY_POINTS), so without a path they are gone through as they
     * are, not named one by one: the timeline asks this of every row each frame, and a big rig has
     * hundreds of thousands. The layer's own channels (a few) go by name. */
    if (filter.path.empty() && !filter.pinned_only && !(filter.pins_of && filter.pins_of->contains(layer->id)) &&
        !layer->is_reference() && layer->id != CAMERA_LAYER_ID) {
      KeyFilter own = filter;
      own.kinds &= ~uint32_t(KEY_POINTS);
      if (own.kinds != 0) {
        for (const ChannelRef &ref : layer_filtered_channels(*layer, own)) {
          if (ref.scalar) {
            f(*ref.scalar);
          }
          else {
            f(*ref.vector);
          }
        }
      }
      if (!(filter.kinds & KEY_POINTS) ||
          (filter.selected_only && filter.point_layers && !filter.point_layers->contains(layer->id)))
      {
        continue;
      }
      VectorDrawing &drawing = layer->drawing;
      for (MeshPoint &p : drawing.points) {
        if (!filter.selected_only || p.selected) {
          f(p.pos_keys);
          f(p.radius_keys);
        }
      }
      for (Curve &curve : drawing.curves) {
        for (CurvePoint &cp : curve.points) {
          if (!filter.selected_only ||
              (cp.point >= 0 && cp.point < int(drawing.points.size()) && drawing.points[cp.point].selected))
          {
            f(cp.curvature_keys);
            f(cp.handle_in_keys);
            f(cp.handle_out_keys);
          }
        }
      }
      /* A sub shape's Smoothing, with its points (all of them selected, as a shape counts as selected). */
      const std::vector<bool> picked = filter.selected_only ? drawing_selected_shapes(drawing) : std::vector<bool>();
      for (size_t s = 0; s < drawing.shapes.size(); s++) {
        if (!filter.selected_only || (s < picked.size() && picked[s])) {
          f(drawing.shapes[s].smoothing_keys);
        }
      }
      continue;
    }
    for (const ChannelRef &ref : layer_filtered_channels(*layer, filter)) {
      if (ref.scalar) {
        f(*ref.scalar);
      }
      else {
        f(*ref.vector);
      }
    }
  }
}

KeyShape interp_key_shape(Interp interp)
{
  switch (interp) {
    case Interp::Smooth:
      return KEY_SHAPE_SMOOTH;
    case Interp::Linear:
      return KEY_SHAPE_LINEAR;
    case Interp::Step:
      return KEY_SHAPE_STEP;
    case Interp::EaseIn:
    case Interp::EaseOut:
    case Interp::EaseInOut:
    case Interp::Bezier:
      return KEY_SHAPE_EASE;
    case Interp::Back:
    case Interp::Bounce:
    case Interp::Elastic:
      return KEY_SHAPE_BOUNCY;
    case Interp::Noisy:
    case Interp::Cycle:
    case Interp::Pose:
    case Interp::Custom:
      break;
  }
  return KEY_SHAPE_SPECIAL;
}

std::map<int, KeyFrameSummary> layers_key_summary(const std::vector<Layer *> &layers, const KeyFilter &filter)
{
  OANIM_PROFILE("layers_key_summary");
  std::map<int, KeyFrameSummary> summary;
  filtered_for_each(layers, filter, [&](auto &ch) {
    for (const auto &key : ch.keys) {
      KeyFrameSummary &s = summary[key.frame];
      s.keys++;
      s.selected += key.selected ? 1 : 0;
      s.breakdowns += key.type == KeyType::Breakdown ? 1 : 0;
      s.posed += key.posed ? 1 : 0;
      if (!ch.constant) {
        const KeyShape shape = interp_key_shape(key.interp);
        s.shape = s.shape_set && s.shape != shape ? KEY_SHAPE_MIXED : shape;
        s.shape_set = true;
      }
    }
  });
  return summary;
}

/* A traced channel's stretch whose motion path bends between `a` and `b` (path handles of their own at either end, or
 * control points in it): it moves even between keys of one value. Never a Step or Pose stretch, which jumps. */
static bool stretch_bends(const Key<float2> &a, const Key<float2> &b)
{
  return b.interp != Interp::Step && b.interp != Interp::Pose &&
         (!b.path_controls.empty() || stretch_handles_own(a, b));
}

std::vector<BentStretch> layers_bent_stretches(const std::vector<Layer *> &layers, const KeyFilter &filter)
{
  OANIM_PROFILE("layers_bent_stretches");
  std::map<std::pair<int, int>, BentStretch> found;
  filtered_for_each(layers, filter, [&](auto &ch) {
    if constexpr (std::is_same_v<std::decay_t<decltype(ch.keys)>, std::vector<Key<float2>>>) {
      if (!ch.traced) {
        return;
      }
      for (size_t i = 1; i < ch.keys.size(); i++) {
        const Key<float2> &a = ch.keys[i - 1], &b = ch.keys[i];
        if (!stretch_bends(a, b)) {
          continue;
        }
        auto [it, added] = found.try_emplace({a.frame, b.frame});
        BentStretch &s = it->second;
        const int start = std::min(a.frame + std::max(a.hold, 0), b.frame);
        if (added) {
          s.from = a.frame;
          s.start = start;
          s.to = b.frame;
        }
        /* Channels holding for different lengths: the wave from the earliest of them moving. */
        s.start = std::min(s.start, start);
        s.selected = s.selected || (a.selected && b.selected);
      }
    }
  });
  std::vector<BentStretch> out;
  out.reserve(found.size());
  for (const auto &[frames, s] : found) {
    out.push_back(s);
  }
  return out;
}

bool layers_any_key(const std::vector<Layer *> &layers, const KeyFilter &filter)
{
  OANIM_PROFILE("layers_any_key");
  bool any = false;
  filtered_for_each(layers, filter, [&](auto &ch) { any = any || !ch.keys.empty(); });
  return any;
}

/* Whether a key of `ch`, a channel of `layer`'s, counts as one: a colour's four numbers' keys are one key to whoever picks
 * them, counted by the first. */
static bool channel_key_counts(const Layer &layer, const void *ch)
{
  for (const Shape &shape : layer.drawing.shapes) {
    for (const ColorKeys *keys : {&shape.fill_color_keys, &shape.line_color_keys}) {
      for (size_t i = 1; i < COLOR_PARTS && keys->made(); i++) {
        if (&(*keys)[i] == ch) {
          return false;
        }
      }
    }
  }
  return true;
}

SelectedKeys layers_selected_keys(const std::vector<Layer *> &layers)
{
  SelectedKeys r;
  bool any_constant = false;
  KeySettings constant;
  for (Layer *layer : layers) {
    layer_for_each_channel<false>(*layer, [&](auto &ch, auto & /*value*/) {
      for (const auto &key : ch.keys) {
        if (!key.selected) {
          continue;
        }
        if (ch.constant) {
          /* Visibility: always Step; it only speaks when nothing else is selected. */
          any_constant = true;
          constant = key_settings(key);
          continue;
        }
        const KeySettings s = key_settings(key);
        if (r.count == 0) {
          r.first = s;
          r.first_timing = key.interp == Interp::Custom ? key.timing : TimingCurve{};
          /* The stretch arriving at it, after the key before's hold. */
          const size_t i = size_t(&key - ch.keys.data());
          if (i > 0) {
            const auto &before = ch.keys[i - 1];
            r.first_span = std::max(key.frame - std::min(before.frame + std::max(before.hold, 0), key.frame), 0);
          }
        }
        else {
          r.mixed |= s.interp != r.first.interp;
          r.mixed_ease |= s.ease != r.first.ease;
          r.mixed_type |= s.type != r.first.type;
          /* A few of the other curves, for the settings graph to draw behind the first's. */
          const auto curve_same = [&](const KeySettings &o) {
            return o.interp == s.interp && o.ease == s.ease && o.bezier == s.bezier && o.overshoot == s.overshoot;
          };
          if (!curve_same(r.first) && r.others.size() < 6 &&
              std::none_of(r.others.begin(), r.others.end(), curve_same))
          {
            r.others.push_back(s);
          }
        }
        r.count += channel_key_counts(*layer, &ch) ? 1 : 0;
      }
    });
  }
  if (r.count == 0 && any_constant) {
    r.first = constant;
    r.count = 1;
  }
  return r;
}

/* `change` made to `key`, as the timeline changes a key's timing (`custom`: the curve of one left Custom). */
template<typename T>
static void key_settings_changed(Key<T> &key, const std::function<void(KeySettings &)> &change,
                                 const TimingCurve *custom, bool constant)
{
  KeySettings s = key_settings(key);
  change(s);
  s.hold = std::max(0, s.hold);
  s.interval = std::max(1, s.interval);
  s.cycle_back = std::max(0, s.cycle_back);
  s.elastic_period = std::max(0.02f, s.elastic_period);
  if (constant) {
    s.interp = Interp::Step;
  }
  key_settings_apply(key, s);
  if (custom && key.interp == Interp::Custom) {
    key.timing = *custom;
  }
}

/* The keys of each IK End's path in `layer` on the frames its chain's selected keys are on (where only Pinned To is
 * keyed, its selected key's): a pinned point runs along the path in the path's own timing, not in its bones'. */
static void ik_paths_change_selected(Layer &layer, const std::function<void(KeySettings &)> &change,
                                     const TimingCurve *custom)
{
  for (size_t i = 0; i < layer.bones.size(); i++) {
    BoneConstraint *end = const_cast<BoneConstraint *>(bone_ik_end(layer.bones[i]));
    if (!end || end->path_keys.keys.empty()) {
      continue;
    }
    std::set<int> keyed, frames;
    for (const size_t j : armature_ik_chain(layer, i, BoneConstraintType::IKEnd)) {
      const Bone &b = layer.bones[j];
      const auto look = [&](const auto &ch) {
        for (const auto &k : ch.keys) {
          keyed.insert(k.frame);
          if (k.selected) {
            frames.insert(k.frame);
          }
        }
      };
      look(b.position_keys);
      look(b.angle_keys);
      look(b.scale_keys);
    }
    for (const Key<float> &k : end->pin_keys.keys) {
      if (k.selected && !keyed.count(k.frame)) {
        frames.insert(k.frame);
      }
    }
    std::vector<Key<float2>> &path = end->path_keys.keys;
    for (size_t k = 0; k < path.size(); k++) {
      if (!frames.count(path[k].frame)) {
        continue;
      }
      const Key<float2> was = path[k];
      key_settings_changed(path[k], change, custom, false);
      /* Unpinned, a point goes where its bones' keys take it until its path is shaped, and a Custom timing shapes it:
       * those keys have the timing already, and the way stays the bones'. */
      if (k == 0 || path[k].interp != Interp::Custom || was.interp == Interp::Custom) {
        continue;
      }
      const int before = path[k - 1].frame;
      if ((end->pin_keys.animated() ? end->pin_keys.evaluate(frame_played(before)) : end->pin) == IK_PIN_NONE) {
        const Key<float2> changed = std::exchange(path[k], was);
        if (ik_fk_stretch_shaped(end->path_keys, before, was.frame)) {
          path[k] = changed;
        }
      }
    }
  }
}

void selected_cycles_scale(const std::vector<Layer *> &layers, const std::function<int(int)> &frame_to)
{
  for (Layer *layer : layers) {
    layer_for_each_channel(*layer, [&](auto &ch, auto & /*value*/) {
      const auto picked = std::count_if(ch.keys.begin(), ch.keys.end(), [](const auto &k) { return k.selected; });
      for (auto &k : ch.keys) {
        if (k.selected && k.interp == Interp::Cycle && k.cycle_back > 0 && picked > 1) {
          k.cycle_back = std::max(1, std::abs(frame_to(k.frame) - frame_to(k.frame - k.cycle_back)));
        }
      }
    });
  }
}

int layers_change_selected_keys(const Document &doc, const std::vector<Layer *> &layers,
                                const std::function<void(KeySettings &)> &change, const TimingCurve *custom)
{
  int count = 0;
  bool loops = false;
  for (Layer *layer : layers) {
    layer_for_each_channel(*layer, [&](auto &ch, auto & /*value*/) {
      for (auto &key : ch.keys) {
        if (!key.selected) {
          continue;
        }
        if constexpr (std::is_same_v<std::decay_t<decltype(key.value)>, float2>) {
          /* On Path the actions move it past its last key: it can't loop there, and is left as it was. */
          if (channel_on_path(ch) && !channel_loops_on(ch)) {
            const Key<float2> was = key;
            key_settings_changed(key, change, custom, ch.constant);
            if (channel_loops_on(ch)) {
              key = was;
              loops = true;
            }
            else {
              count++;
            }
            continue;
          }
        }
        key_settings_changed(key, change, custom, ch.constant);
        count += channel_key_counts(*layer, &ch) ? 1 : 0;
      }
    });
    if (layer->is_bone_layer() && ik_paths_editable(doc, layer->id)) {
      ik_paths_change_selected(*layer, change, custom);
    }
    /* An aligned point's partner handle key on the frame takes the same, or the two would turn apart. */
    for (Curve &c : layer->drawing.curves) {
      for (CurvePoint &p : c.points) {
        if (p.aligned) {
          aligned_handle_keys_match(p, [](const Key<float2> &ki, const Key<float2> &ko) {
            return ki.selected == ko.selected ? 0 : ki.selected ? 1 : -1;
          });
        }
      }
    }
  }
  if (loops) {
    report(ReportType::Warning, "The last key of a path On Path can't be a Cycle: past it the action moves the bone. "
                                "Turn On Path off to loop its own keys");
  }
  return count;
}

InterpClipboard &interp_clipboard()
{
  static InterpClipboard clipboard;
  return clipboard;
}

std::string interp_clipboard_text()
{
  const InterpClipboard &c = interp_clipboard();
  if (!c.copied) {
    return {};
  }
  const Interp interp = c.settings.interp;
  if (interp == Interp::Custom) {
    return c.timing.points.empty() ? "Custom, even"
                                   : "Custom curve, " + std::to_string(c.timing.points.size()) + " points";
  }
  std::string text = interp_name(interp);
  if (interp == Interp::EaseInOut || interp == Interp::EaseIn || interp == Interp::EaseOut) {
    text += std::string(" (") + ease_name(c.settings.ease) + ")";
  }
  return text;
}

std::vector<bool *> layers_key_selected_flags(const std::vector<Layer *> &layers, int frame, const KeyFilter &filter)
{
  OANIM_PROFILE("key_selected_flags");
  std::vector<bool *> out;
  filtered_for_each(layers, filter, [&](auto &ch) {
    for (auto &key : ch.keys) {
      if (key.frame == frame) {
        out.push_back(&key.selected);
      }
    }
  });
  return out;
}

std::set<int> layers_filtered_key_frames(const std::vector<Layer *> &layers, const KeyFilter &filter)
{
  OANIM_PROFILE("key_frames_filtered");
  std::set<int> out;
  filtered_for_each(layers, filter, [&](auto &ch) {
    for (const auto &key : ch.keys) {
      out.insert(key.frame);
    }
  });
  return out;
}

std::set<const void *> layers_filtered_channel_set(const std::vector<Layer *> &layers, const KeyFilter &filter)
{
  OANIM_PROFILE("channel_set_filtered");
  std::set<const void *> out;
  filtered_for_each(layers, filter, [&](auto &ch) { out.insert(&ch); });
  return out;
}

void layers_select_keys(const std::vector<Layer *> &layers, int first, int last, bool select, const KeyFilter &filter)
{
  filtered_for_each(layers, filter, [&](auto &ch) {
    for (auto &key : ch.keys) {
      if (key.frame >= first && key.frame <= last) {
        key.selected = select;
      }
    }
  });
}


bool layers_key_selected_outside(const std::vector<Layer *> &layers, const std::set<const void *> &channels)
{
  bool any = false;
  for (Layer *layer : layers) {
    layer_for_each_channel<false>(*layer, [&](auto &ch, auto & /*value*/) {
      if (any || ch.constant) {
        return;
      }
      const bool among = channels.count(&ch) > 0;
      for (const auto &key : ch.keys) {
        if (key.selected && (!among || key.frame == 0)) {
          any = true;
          return;
        }
      }
    });
    if (any) {
      break;
    }
  }
  return any;
}

void layers_deselect_keys(const std::vector<Layer *> &layers, const std::set<const void *> *but)
{
  for (Layer *layer : layers) {
    layer_for_each_channel(*layer, [&](auto &ch, auto & /*value*/) {
      if (but && but->count(&ch)) {
        return;
      }
      for (auto &key : ch.keys) {
        key.selected = false;
      }
    });
  }
}

bool layers_any_key_selected(const std::vector<Layer *> &layers)
{
  for (const auto &[frame, s] : layers_key_summary(layers)) {
    if (s.selected > 0) {
      return true;
    }
  }
  return false;
}

void layers_move_selected_keys(const std::vector<Layer *> &layers, const std::function<int(int)> &to, bool ripple)
{
  for (Layer *layer : layers) {
    layer_for_each_channel(*layer, [&](auto &ch, auto & /*value*/) {
      using KeyT = std::decay_t<decltype(ch.keys.front())>;
      /* Ripple: the keys after the last one moved go along by as much, so the rest keeps its timing. */
      int last = -1, shift = 0;
      if (ripple) {
        for (const KeyT &key : ch.keys) {
          if (key.selected && key.frame != 0) {
            last = key.frame;
            shift = std::max(1, to(key.frame)) - key.frame;
          }
        }
      }
      const auto rippled = [&](const KeyT &key) { return last >= 0 && !key.selected && key.frame > last; };
      std::vector<KeyT> moved, kept;
      const auto dest = [&](const KeyT &key) {
        return key.selected && key.frame != 0 ? std::max(1, to(key.frame)) :
               rippled(key)                   ? key.frame + shift :
                                                key.frame;
      };
      for (size_t i = 0; i < ch.keys.size(); i++) {
        const KeyT &key = ch.keys[i];
        if ((key.selected && key.frame != 0) || rippled(key)) {
          KeyT k = key;
          k.frame = dest(key);
          moved.push_back(k);
        }
        else {
          kept.push_back(key);
        }
      }
      if (moved.empty()) {
        return;
      }
      /* Keys moved onto the same frame: the last one wins; then they replace what was there. */
      std::map<int, KeyT> landed;
      for (const KeyT &k : moved) {
        landed[k.frame] = k;
      }
      std::erase_if(kept, [&](const KeyT &other) { return landed.count(other.frame) > 0; });
      for (const auto &[frame, k] : landed) {
        kept.push_back(k);
      }
      std::sort(kept.begin(), kept.end(), [](const KeyT &a, const KeyT &b) { return a.frame < b.frame; });
      ch.keys = std::move(kept);
    });
  }
}

/* --- Time Together ------------------------------------------------------------------------ */

namespace {

/* A channel of either kind. */
struct AnyChannel {
  Channel<float> *s = nullptr;
  Channel<float2> *v = nullptr;
  const void *id() const { return s ? static_cast<const void *>(s) : static_cast<const void *>(v); }
};

template<typename F> void any_visit(const AnyChannel &c, F &&f)
{
  if (c.s) {
    f(*c.s);
  }
  else {
    f(*c.v);
  }
}

template<typename T> void any_add(std::vector<AnyChannel> &out, Channel<T> &ch)
{
  if constexpr (std::is_same_v<T, float>) {
    out.push_back({&ch, nullptr});
  }
  else {
    out.push_back({nullptr, &ch});
  }
}

void layers_walk(std::vector<Layer> &layers, const std::function<void(Layer &)> &f)
{
  for (Layer &l : layers) {
    f(l);
    layers_walk(l.children, f);
  }
}

/* An edited stretch of a channel and how its frames go: from `lo` to `hi` (old frames), through `map` (old frame to
 * new, in order, the ends included); past `hi`, keys move by `after` when `open` (Ripple, or the channel's last key
 * moved). */
struct Stretch {
  int lo = 0, hi = 0;
  std::vector<std::pair<int, int>> map;
  bool open = false;
  int after = 0;
  bool operator==(const Stretch &) const = default;
  float to(int f) const
  {
    if (f > hi) {
      return float(f + (open ? after : 0));
    }
    for (size_t i = 1; i < map.size(); i++) {
      const auto [a, na] = map[i - 1];
      const auto [b, nb] = map[i];
      if (f <= b) {
        return b == a ? float(nb) : float(na) + float(nb - na) * float(f - a) / float(b - a);
      }
    }
    return float(map.back().second);
  }
};

/* The stretches a channel's selected keys edit when they move to `to(frame)`: from the unmoved key before each run of
 * selected keys to the unmoved key after it (or the run's own end key where there is none, or with Ripple on the
 * last run). */
template<typename KeyT>
std::vector<Stretch> edited_stretches(const std::vector<KeyT> &keys, const std::function<int(int)> &to, bool ripple)
{
  std::vector<Stretch> out;
  const auto moves = [&](const KeyT &k) { return k.selected && k.frame != 0; };
  const auto dest = [&](const KeyT &k) { return moves(k) ? std::max(1, to(k.frame)) : k.frame; };
  size_t last_moved = keys.size();
  for (size_t i = 0; i < keys.size(); i++) {
    if (moves(keys[i])) {
      last_moved = i;
    }
  }
  for (size_t i = 0; i < keys.size();) {
    if (!moves(keys[i])) {
      i++;
      continue;
    }
    size_t j = i;
    while (j + 1 < keys.size() && moves(keys[j + 1])) {
      j++;
    }
    Stretch st;
    if (i > 0) {
      st.lo = keys[i - 1].frame;
      st.map.push_back({st.lo, st.lo});
    }
    else {
      st.lo = keys[i].frame;
    }
    for (size_t k = i; k <= j; k++) {
      st.map.push_back({keys[k].frame, dest(keys[k])});
    }
    const bool rippled = ripple && j == last_moved;
    if (j + 1 < keys.size() && !rippled) {
      st.hi = keys[j + 1].frame;
      st.map.push_back({st.hi, st.hi});
    }
    else {
      st.hi = keys[j].frame;
      st.open = true;
      st.after = dest(keys[j]) - keys[j].frame;
    }
    if (st.hi > st.lo) {
      out.push_back(std::move(st));
    }
    i = j + 1;
  }
  return out;
}

/* Whether the channel is keyed on both ends of the stretch: it is timed with it. */
template<typename Ch> bool stretch_linked(const Ch &ch, const Stretch &st)
{
  return ch.keys.size() >= 2 && ch.key_at(st.lo) && ch.key_at(st.hi);
}

/* Moves the channel's keys through the stretches (each key by the first it falls in), to whole frames, keeping each a
 * frame apart from the next (keys still landing together: the later wins). */
template<typename Ch> void stretches_apply(Ch &ch, const std::vector<const Stretch *> &sts)
{
  using KeyT = std::decay_t<decltype(ch.keys.front())>;
  const size_t n = ch.keys.size();
  std::vector<int> to(n);
  std::vector<bool> mapped(n, false);
  for (size_t i = 0; i < n; i++) {
    const int f = ch.keys[i].frame;
    to[i] = f;
    if (f == 0) {
      continue;
    }
    for (const Stretch *st : sts) {
      if (f > st->lo && (f <= st->hi || st->open)) {
        to[i] = std::max(1, int(std::lround(st->to(f))));
        mapped[i] = true;
        break;
      }
    }
  }
  /* Rounding can land two on one frame: forward, then back from the unmoved keys. */
  for (size_t i = 1; i < n; i++) {
    if (mapped[i] && to[i] <= to[i - 1]) {
      to[i] = to[i - 1] + 1;
    }
  }
  for (size_t i = n - 1; i-- > 0;) {
    if (mapped[i] && to[i] >= to[i + 1] && to[i + 1] - 1 > (i > 0 ? to[i - 1] : -1)) {
      to[i] = to[i + 1] - 1;
    }
  }
  std::map<int, KeyT> landed;
  for (size_t i = 0; i < n; i++) {
    KeyT k = ch.keys[i];
    k.frame = to[i];
    landed[k.frame] = std::move(k);
  }
  ch.keys.clear();
  for (auto &[f, k] : landed) {
    ch.keys.push_back(std::move(k));
  }
}

bool any_selected(const AnyChannel &c)
{
  bool sel = false;
  any_visit(c, [&](auto &ch) {
    for (const auto &k : ch.keys) {
      sel = sel || (k.selected && k.frame != 0);
    }
  });
  return sel;
}

/* The channels Time Together can link (see time_together_candidates). */
std::vector<AnyChannel> together_candidates(Document &doc)
{
  std::vector<AnyChannel> out;
  layers_walk(doc.layers, [&](Layer &l) {
    if (!l.selected) {
      return;
    }
    any_add(out, l.position_keys);
    any_add(out, l.rotation_keys);
    any_add(out, l.scale_keys);
    any_add(out, l.shear_keys);
    any_add(out, l.opacity_keys);
    for (Bone &b : l.bones) {
      if (b.selected) {
        any_add(out, b.position_keys);
        any_add(out, b.angle_keys);
        any_add(out, b.scale_keys);
        any_add(out, b.depth_keys);
        bone_curve_channels(b, [&](std::string_view, float &, Channel<float> &keys) { any_add(out, keys); });
      }
    }
    if (l.has_drawing() && !l.is_reference()) {
      drawing_shape_channels(l.drawing, [&](auto &ch, auto & /*value*/) { any_add(out, ch); });
    }
  });
  return out;
}

}  // namespace

std::vector<const void *> time_together_candidates(Document &doc)
{
  std::vector<const void *> ids;
  for (const AnyChannel &c : together_candidates(doc)) {
    ids.push_back(c.id());
  }
  return ids;
}

/* The stretches the selected keys of `layers` edit, moved by `to`. */
static std::vector<Stretch> selected_stretches(const std::vector<Layer *> &layers, const std::function<int(int)> &to,
                                               bool ripple)
{
  std::vector<Stretch> all;
  for (Layer *layer : layers) {
    layer_for_each_channel<false>(*layer, [&](auto &ch, auto & /*value*/) {
      for (Stretch &st : edited_stretches(ch.keys, to, ripple)) {
        if (std::find(all.begin(), all.end(), st) == all.end()) {
          all.push_back(std::move(st));
        }
      }
    });
  }
  return all;
}

std::set<const void *> time_together_linked(Document &doc, const std::vector<Layer *> &layers)
{
  std::set<const void *> out;
  if (!doc.time_together) {
    return out;
  }
  const std::vector<Stretch> sts = selected_stretches(layers, [](int f) { return f; }, false);
  if (sts.empty()) {
    return out;
  }
  for (const AnyChannel &c : together_candidates(doc)) {
    if (any_selected(c)) {
      continue;
    }
    any_visit(c, [&](auto &ch) {
      for (const Stretch &st : sts) {
        if (stretch_linked(ch, st)) {
          out.insert(c.id());
          break;
        }
      }
    });
  }
  return out;
}

/* How far a move must go back the other way for no selected key to land on or before the setup frame: the keys
 * then stop there together, their spacing kept. (Each held at frame 1 on its own, two landed on one frame and one
 * was lost.) `setup`: the setup frame's own selected keys count (copies of them move; the keys themselves never). */
static int keys_lift(const std::vector<Layer *> &layers, const std::function<int(int)> &to, bool setup)
{
  int lift = 0;
  for (Layer *layer : layers) {
    layer_for_each_channel<false>(*layer, [&](auto &ch, auto & /*value*/) {
      for (const auto &k : ch.keys) {
        if (k.selected && (setup || k.frame != 0)) {
          lift = std::max(lift, 1 - to(k.frame));
        }
      }
    });
  }
  return lift;
}

/* How far a move must go back for no selected key to land past the last frame there is (1048574, the playhead's
 * last): the keys stop there together, as at frame 1. */
static int keys_drop(const std::vector<Layer *> &layers, const std::function<int(int)> &to, bool setup,
                     bool ripple = false)
{
  int drop = 0;
  for (Layer *layer : layers) {
    layer_for_each_channel<false>(*layer, [&](auto &ch, auto & /*value*/) {
      for (const auto &k : ch.keys) {
        if (k.selected && (setup || k.frame != 0)) {
          drop = std::max(drop, to(k.frame) - KEY_FRAME_LAST);
          /* Ripple: the keys after go on as far as the last one moved does. */
          if (ripple) {
            drop = std::max(drop, ch.keys.back().frame + to(k.frame) - k.frame - KEY_FRAME_LAST);
          }
        }
      }
    });
  }
  return drop;
}

int keys_duplicate_offset(const std::vector<Layer *> &layers, int offset_asked)
{
  /* An offset past every frame there is would wrap round the int (INT_MAX put the copies on the left). */
  const int offset = std::clamp(offset_asked, -KEY_FRAME_LAST, KEY_FRAME_LAST);
  const int lifted = offset + keys_lift(layers, [offset](int f) { return f + offset; }, true);
  return lifted - keys_drop(layers, [lifted](int f) { return f + lifted; }, true);
}

int keys_move_selected(Document &doc, const std::vector<Layer *> &layers, const std::function<int(int)> &to_asked,
                       bool ripple, bool together)
{
  const int lift = keys_lift(layers, to_asked, false);
  const std::function<int(int)> lifted = lift == 0 ? to_asked : [&to_asked, lift](int f) { return to_asked(f) + lift; };
  const int drop = keys_drop(layers, lifted, false, ripple);
  /* Spread past every frame there is (scaled by a million): they'd pile up on the ends, keys lost. */
  if (drop > 0 && lift > 0) {
    return 0;
  }
  const std::function<int(int)> to = drop == 0 ? lifted : [&lifted, drop](int f) { return lifted(f) - drop; };
  std::vector<Stretch> sts;
  std::vector<AnyChannel> linked;
  if (together && doc.time_together) {
    sts = selected_stretches(layers, to, ripple);
    if (!sts.empty()) {
      for (const AnyChannel &c : together_candidates(doc)) {
        if (!any_selected(c)) {
          linked.push_back(c);
        }
      }
    }
  }
  layers_move_selected_keys(layers, to, ripple);
  int followed = 0;
  for (const AnyChannel &c : linked) {
    any_visit(c, [&](auto &ch) {
      std::vector<const Stretch *> mine;
      for (const Stretch &st : sts) {
        if (stretch_linked(ch, st)) {
          mine.push_back(&st);
        }
      }
      if (!mine.empty()) {
        stretches_apply(ch, mine);
        followed++;
      }
    });
  }
  return followed;
}

std::pair<int, int> keys_span_frames_add(Document &doc, Layer &layer, int frame, int amount, bool together)
{
  if (amount > 0) {
    /* The keys after the stretch go later by as much: never past the last frame there is (they stop there together, as
     * moved keys do). */
    int last = 0;
    const auto latest = [&](auto &ch) {
      for (const auto &k : ch.keys) {
        last = std::max(last, k.frame);
      }
    };
    layer_for_each_channel<false>(layer, [&](auto &ch, auto & /*value*/) { latest(ch); });
    if (together && doc.time_together) {
      for (const AnyChannel &c : together_candidates(doc)) {
        any_visit(c, latest);
      }
    }
    amount = std::min(amount, KEY_FRAME_LAST - last);
  }
  if (amount == 0) {
    return {0, 0};
  }
  std::vector<Stretch> sts;
  std::set<const void *> done;
  int changed = 0;
  layer_for_each_channel<false>(layer, [&](auto &ch, auto & /*value*/) {
    const auto &keys = ch.keys;
    for (size_t i = 0; i + 1 < keys.size(); i++) {
      const int a = keys[i].frame, b = keys[i + 1].frame;
      if (a <= frame && frame < b) {
        if (b - a + amount < 1) {
          return;
        }
        Stretch st;
        st.lo = a;
        st.hi = b;
        st.map = {{a, a}, {b, b + amount}};
        st.open = true;
        st.after = amount;
        stretches_apply(ch, {&st});
        done.insert(static_cast<const void *>(&ch));
        changed++;
        if (std::find(sts.begin(), sts.end(), st) == sts.end()) {
          sts.push_back(std::move(st));
        }
        return;
      }
    }
  });
  int followed = 0;
  if (together && doc.time_together && !sts.empty()) {
    for (const AnyChannel &c : together_candidates(doc)) {
      if (done.count(c.id())) {
        continue;
      }
      any_visit(c, [&](auto &ch) {
        for (const Stretch &st : sts) {
          if (stretch_linked(ch, st)) {
            stretches_apply(ch, {&st});
            followed++;
            return;
          }
        }
      });
    }
  }
  return {changed, followed};
}

std::pair<int, int> keys_match_timing(Document &doc, Layer &source)
{
  std::set<int> frames;
  std::set<const void *> own;
  layer_for_each_channel<false>(source, [&](auto &ch, auto & /*value*/) {
    own.insert(static_cast<const void *>(&ch));
    for (const auto &k : ch.keys) {
      frames.insert(k.frame);
    }
  });
  if (frames.size() < 2) {
    return {0, 0};
  }
  const std::vector<int> from(frames.begin(), frames.end());
  const float f0 = float(from.front()), span = float(from.back() - from.front());
  int matched = 0, merged = 0;
  for (const AnyChannel &c : together_candidates(doc)) {
    if (own.count(c.id())) {
      continue;
    }
    any_visit(c, [&](auto &ch) {
      using KeyT = std::decay_t<decltype(ch.keys.front())>;
      if (ch.keys.size() < 2) {
        return;
      }
      /* The source's frames stretched over this channel's first to last key. */
      const int t0 = ch.keys.front().frame, t1 = ch.keys.back().frame;
      std::vector<int> to;
      for (const int f : from) {
        const int g = int(std::lround(float(t0) + (float(f) - f0) / span * float(t1 - t0)));
        if (to.empty() || g != to.back()) {
          to.push_back(g);
        }
      }
      std::vector<int> now;
      for (const auto &k : ch.keys) {
        now.push_back(k.frame);
      }
      if (now == to) {
        return;
      }
      const auto nearest = [&](int frame) {
        int best = to.front();
        for (const int g : to) {
          if (std::abs(g - frame) < std::abs(best - frame)) {
            best = g;
          }
        }
        return best;
      };
      const auto old = ch;
      if constexpr (std::is_same_v<KeyT, Key<float2>> || std::is_same_v<KeyT, Key<float>>) {
        /* A path that bends, or a timing curve, is cut where it gets a key, each control point, handle and part of the curve
         * left on its own side of it (all left on the last part, it ran back to points it had passed). */
        const bool shaped = std::any_of(ch.keys.begin(), ch.keys.end(), [](const KeyT &k) {
          return k.use_handles || !k.path_controls.empty() || k.interp == Interp::Custom;
        });
        const auto cut = [&](int g) {
          if constexpr (std::is_same_v<KeyT, Key<float2>>) {
            return key_add_in_place(ch, g);
          }
          else {
            return scalar_key_add_in_place(ch, g);
          }
        };
        if (shaped && ch.keys.size() != to.size()) {
          for (const int g : to) {
            if (std::none_of(old.keys.begin(), old.keys.end(), [&](const KeyT &k) { return nearest(k.frame) == g; }) &&
                cut(g))
            {
              /* (What was held there, not what the cuts before have made of it: without a curve to share an ease is one a side.) */
              KeyT &k = *ch.key_at(g);
              k.selected = false;
              k.value = old.evaluate(g);
            }
          }
        }
      }
      std::map<int, KeyT> placed;
      std::map<int, int> distance;
      if (ch.keys.size() == to.size()) {
        /* As many keys as frames: each goes to its frame, pose and timing kept. */
        for (size_t i = 0; i < to.size(); i++) {
          KeyT k = ch.keys[i];
          k.frame = to[i];
          placed[k.frame] = k;
        }
      }
      else {
        /* Each key to the nearest frame (the nearest key wins a frame two reach)... */
        for (const KeyT &k : ch.keys) {
          const int best = nearest(k.frame);
          const int d = std::abs(best - k.frame);
          if (placed.count(best) && distance[best] <= d) {
            merged++;
            continue;
          }
          if (placed.count(best)) {
            merged++;
          }
          KeyT moved = k;
          moved.frame = best;
          placed[best] = moved;
          distance[best] = d;
        }
        /* ...and the frames no key reached keyed with what the channel held there. */
        for (const int g : to) {
          if (!placed.count(g)) {
            KeyT k = ch.keys.front();
            k.frame = g;
            k.value = old.evaluate(g);
            k.selected = false;
            placed[g] = k;
          }
        }
      }
      ch.keys.clear();
      for (auto &[f, k] : placed) {
        ch.keys.push_back(k);
      }
      matched++;
    });
  }
  return {matched, merged};
}

int keys_offset_clamp(const std::vector<Layer *> &layers, int offset, bool ripple)
{
  int lo = INT32_MIN, hi = INT32_MAX;
  for (Layer *layer : layers) {
    layer_for_each_channel<false>(*layer, [&](auto &ch, auto & /*value*/) {
      const auto &keys = ch.keys;
      size_t last = keys.size();
      for (size_t i = 0; i < keys.size(); i++) {
        if (keys[i].selected && keys[i].frame != 0) {
          last = i;
        }
      }
      for (size_t i = 0; i < keys.size(); i++) {
        if (!keys[i].selected || keys[i].frame == 0) {
          continue;
        }
        /* Never onto frame 0 or past the unselected key before; the one after too, unless it goes along. */
        const int before = i > 0 && !keys[i - 1].selected ? keys[i - 1].frame : (i == 0 ? 0 : INT32_MIN);
        if (before != INT32_MIN) {
          lo = std::max(lo, before + 1 - keys[i].frame);
        }
        lo = std::max(lo, 1 - keys[i].frame);
        if (i + 1 < keys.size() && !keys[i + 1].selected && !(ripple && i == last)) {
          hi = std::min(hi, keys[i + 1].frame - 1 - keys[i].frame);
        }
      }
    });
  }
  if (lo > hi) {
    return 0;
  }
  return std::clamp(offset, lo, hi);
}

TimingSnapshot time_together_timing_snapshot(Document &doc)
{
  TimingSnapshot snap;
  layers_walk(doc.layers, [&](Layer &l) {
    layer_for_each_channel<false>(l, [&](auto &ch, auto & /*value*/) {
      if (ch.keys.empty()) {
        return;
      }
      auto &keys = snap.keys[static_cast<const void *>(&ch)];
      for (const auto &k : ch.keys) {
        keys.push_back({k.frame, key_sig(k)});
      }
    });
  });
  return snap;
}

void TimeTogetherEdit::start(Document &doc)
{
  on = doc.time_together;
  if (on) {
    before = time_together_timing_snapshot(doc);
  }
}

int TimeTogetherEdit::finish(Document &doc)
{
  const int followed = on ? time_together_timing_follow(doc, before) : 0;
  if (followed > 0) {
    /* The channels retimed show their new places on the frame shown, not only once the frame changes. */
    animation_evaluate(doc, doc.frame_current);
  }
  on = false;
  before = TimingSnapshot();
  return followed;
}

/* A channel's key whose timing changed since `before`, with the frames of the keys either side (-1: none). */
struct TimingEdit {
  int frame, prev, next;
  AnyChannel from;
};

int time_together_timing_follow(Document &doc, const TimingSnapshot &before)
{
  std::vector<TimingEdit> edits;
  std::set<const void *> edited;
  layers_walk(doc.layers, [&](Layer &l) {
    layer_for_each_channel<false>(l, [&](auto &ch, auto & /*value*/) {
      const auto it = before.keys.find(static_cast<const void *>(&ch));
      if (it == before.keys.end()) {
        return;
      }
      for (size_t i = 0; i < ch.keys.size(); i++) {
        const auto &k = ch.keys[i];
        const auto was = std::find_if(it->second.begin(), it->second.end(),
                                      [&](const auto &p) { return p.first == k.frame; });
        if (was == it->second.end() || was->second == key_sig(k)) {
          continue;
        }
        AnyChannel from;
        if constexpr (std::is_same_v<std::decay_t<decltype(ch)>, Channel<float>>) {
          from.s = &ch;
        }
        else {
          from.v = &ch;
        }
        edits.push_back({k.frame, i > 0 ? ch.keys[i - 1].frame : -1,
                         i + 1 < ch.keys.size() ? ch.keys[i + 1].frame : -1, from});
        edited.insert(static_cast<const void *>(&ch));
      }
    });
  });
  if (edits.empty()) {
    return 0;
  }
  int followed = 0;
  for (const AnyChannel &c : together_candidates(doc)) {
    if (edited.count(c.id())) {
      continue;
    }
    bool changed = false;
    any_visit(c, [&](auto &ch) {
      for (const TimingEdit &e : edits) {
        auto *k = ch.key_at(e.frame);
        /* Keyed on the same frames around it, and nothing between: the same stretches, timed alike. */
        if (!k || (e.prev >= 0 && !ch.key_at(e.prev)) || (e.next >= 0 && !ch.key_at(e.next))) {
          continue;
        }
        const int lo = e.prev >= 0 ? e.prev : e.frame, hi = e.next >= 0 ? e.next : e.frame;
        if (std::any_of(ch.keys.begin(), ch.keys.end(),
                        [&](const auto &o) { return o.frame > lo && o.frame < hi && o.frame != e.frame; }))
        {
          continue;
        }
        KeyTiming t;
        any_visit(e.from, [&](auto &src) { t = key_timing(*src.key_at(e.frame)); });
        if (key_timing(*k) != t) {
          if constexpr (std::is_same_v<std::decay_t<decltype(ch)>, Channel<float2>>) {
            /* A straight stretch keeps its shape as Custom (which runs along Smooth's curve while Auto), as the lead's
             * did when it became Custom (stretch_make_custom): only the timing follows. */
            if (t.interp == Interp::Custom && !interp_path_smooth(k->interp)) {
              const size_t i = size_t(k - ch.keys.data());
              if (i > 0) {
                key_path_handles_freeze(ch.keys, i - 1);
              }
              key_path_handles_freeze(ch.keys, i);
              k = ch.key_at(e.frame);
            }
          }
          key_timing_set(*k, t);
          changed = true;
        }
      }
    });
    followed += changed ? 1 : 0;
  }
  return followed;
}

/* Each channel of the timeline being edited: in an action its bone layer's, on the mainline every layer's, the
 * Simulation's and the camera's. */
template<typename F> static void timeline_for_each_channel(Document &doc, F &&f)
{
  if (!doc.action.empty()) {
    if (Layer *owner = layer_find(doc, doc.action_layer)) {
      owner_for_each_channel(*owner, f);
    }
    return;
  }
  layers_for_each_channel(doc.layers, f);
  layer_for_each_channel(doc.simulation, f);
  layer_for_each_channel(document_camera(doc), f);
}

int timeline_clear(Document &doc, bool count_only)
{
  int count = 0;
  const auto clear = [&](auto &ch, auto &value) {
    const size_t before = ch.keys.size();
    if (count_only) {
      count += int(std::count_if(ch.keys.begin(), ch.keys.end(), [](const auto &k) { return k.frame != 0 || k.posed; }));
      return;
    }
    std::erase_if(ch.keys, [](const auto &key) { return key.frame != 0; });
    const bool posed = ch.remove_key(FRAME_POSE);
    count += int(before - ch.keys.size()) + (posed ? 1 : 0);
    if (ch.keys.size() != before || posed) {
      drop_lone_setup_key(ch, value);
    }
  };
  timeline_for_each_channel(doc, clear);
  return count;
}

int layers_pose_clear(const std::vector<Layer *> &layers)
{
  int count = 0;
  for (Layer *layer : layers) {
    layer_for_each_channel(*layer, [&](auto &ch, auto &value) {
      if (ch.remove_key(FRAME_POSE)) {
        count++;
        drop_lone_setup_key(ch, value);
      }
    });
  }
  return count;
}

std::string timeline_edited_name(const Document &doc)
{
  return doc.action.empty() ? std::string("Mainline") : doc.action;
}

int layers_delete_selected_keys(const std::vector<Layer *> &layers)
{
  int removed = 0;
  for (Layer *layer : layers) {
    layer_for_each_channel(*layer, [&](auto &ch, auto &value) {
      const size_t before = ch.keys.size();
      const KeyEnds ends = key_ends(ch);
      std::erase_if(ch.keys, [](const auto &key) { return key.selected && key.frame != 0; });
      /* Frame 0's key stays, the setup's, but the pose it holds goes. */
      const bool posed = ch.posed() && ch.keys.front().selected && ch.remove_key(FRAME_POSE);
      removed += int(before - ch.keys.size()) + (posed ? 1 : 0);
      if (ch.keys.size() != before || posed) {
        keys_ends_release(ch, ends);
        drop_lone_setup_key(ch, value);
      }
    });
  }
  return removed;
}

/* Calls `f(bone, its IK End, keys)` with the keys of each IK End's path in `layer` on the frames where its chain has a
 * key `wanted` takes: a path's shape and timing go with the keys that make it. (In an action the paths are the
 * mainline's: none.) */
template<typename Wanted, typename F>
static void ik_path_keys_taken(const Document &doc, Layer &layer, Wanted &&wanted, F &&f)
{
  if (!layer.is_bone_layer() || !ik_paths_editable(doc, layer.id)) {
    return;
  }
  for (size_t i = 0; i < layer.bones.size(); i++) {
    const BoneConstraint *end = bone_ik_end(layer.bones[i]);
    if (!end || end->path_keys.keys.empty()) {
      continue;
    }
    std::set<int> frames;
    const auto look = [&](const auto &ch) {
      for (const auto &k : ch.keys) {
        if (wanted(k)) {
          frames.insert(k.frame);
        }
      }
    };
    look(end->pin_keys);
    for (const size_t j : armature_ik_chain(layer, i, BoneConstraintType::IKEnd)) {
      look(layer.bones[j].position_keys);
      look(layer.bones[j].angle_keys);
      look(layer.bones[j].scale_keys);
    }
    std::vector<Key<float2>> taken;
    for (const Key<float2> &k : end->path_keys.keys) {
      if (frames.count(k.frame)) {
        taken.push_back(k);
      }
    }
    if (!taken.empty()) {
      f(layer.bones[i], const_cast<BoneConstraint &>(*end), taken);
    }
  }
}

/* Key `k` put on an IK End's path on `frame`, in place of any there (its value is worked out again from the chain's
 * keys: document_ik_paths_sync). */
static void ik_path_key_put(BoneConstraint &end, Key<float2> k, int frame)
{
  std::vector<Key<float2>> &keys = end.path_keys.keys;
  std::erase_if(keys, [&](const Key<float2> &o) { return o.frame == frame; });
  k.frame = frame;
  keys.insert(std::upper_bound(keys.begin(), keys.end(), frame, [](int f, const Key<float2> &o) { return f < o.frame; }),
              std::move(k));
}

void layers_duplicate_selected_keys(const Document &doc, const std::vector<Layer *> &layers, int offset_asked)
{
  const int offset = keys_duplicate_offset(layers, offset_asked);
  for (Layer *layer : layers) {
    ik_path_keys_taken(doc, *layer, [](const auto &k) { return k.selected; },
                       [&](Bone &, BoneConstraint &end, const std::vector<Key<float2>> &taken) {
                         for (const Key<float2> &k : taken) {
                           ik_path_key_put(end, k, std::max(1, k.frame + offset));
                         }
                       });
    layer_for_each_channel(*layer, [&](auto &ch, auto & /*value*/) {
      using KeyT = std::decay_t<decltype(ch.keys.front())>;
      std::vector<KeyT> copies;
      for (KeyT &key : ch.keys) {
        if (key.selected) {
          KeyT copy = key;
          copy.frame = std::max(1, key.frame + offset);
          copy.posed = false;
          copy.rest = {};
          copies.push_back(copy);
          key.selected = false;
        }
      }
      for (const KeyT &copy : copies) {
        std::erase_if(ch.keys, [&](const KeyT &k) { return k.frame == copy.frame; });
      }
      for (const KeyT &copy : copies) {
        if (!ch.key_at(copy.frame)) {
          ch.keys.push_back(copy);
        }
      }
      std::sort(ch.keys.begin(), ch.keys.end(), [](const KeyT &a, const KeyT &b) { return a.frame < b.frame; });
    });
  }
}

std::vector<std::pair<int, int>> layers_hold_spans(const std::vector<Layer *> &layers, const KeyFilter &filter)
{
  std::vector<int> frames;
  std::map<int, size_t> index;
  for (const auto &[frame, s] : layers_key_summary(layers, filter)) {
    index[frame] = frames.size();
    frames.push_back(frame);
  }
  if (frames.size() < 2) {
    return {};
  }
  /* For each gap between neighbouring keyed frames: whether every channel keyed on either side has the
   * same value on both (`holds`), and whether any does (`any`). Each channel's keys are gone through
   * once (a recording keys every frame, and the timeline asks for every row on every redraw). */
  std::vector<char> holds(frames.size() - 1, 1), any(frames.size() - 1, 0);
  filtered_for_each(layers, filter, [&](auto &ch) {
    const auto &keys = ch.keys;
    for (size_t j = 0; j < keys.size(); j++) {
      const auto it = index.find(keys[j].frame);
      if (it == index.end()) {
        continue;
      }
      const size_t at = it->second;
      /* The gap after it: the channel's next key must be on the next keyed frame, holding the value. */
      if (at + 1 < frames.size()) {
        if (j + 1 < keys.size() && keys[j + 1].frame == frames[at + 1]) {
          bool bends = false;
          if constexpr (std::is_same_v<std::decay_t<decltype(keys)>, std::vector<Key<float2>>>) {
            /* Keys of one value with the path bending between them move: not a hold (its wave shows instead). */
            bends = ch.traced && stretch_bends(keys[j], keys[j + 1]);
          }
          if (keys[j + 1].value == keys[j].value && !bends) {
            any[at] = 1;
          }
          else {
            holds[at] = 0;
          }
        }
        else {
          holds[at] = 0;
        }
      }
      /* The gap before it, unless the key before already spoke for it. */
      if (at > 0 && !(j > 0 && keys[j - 1].frame == frames[at - 1])) {
        holds[at - 1] = 0;
      }
    }
  });
  std::vector<std::pair<int, int>> spans;
  for (size_t i = 0; i + 1 < frames.size(); i++) {
    if (holds[i] && any[i]) {
      spans.push_back({frames[i], frames[i + 1]});
    }
  }
  return spans;
}

/* --- Ignore Bones ------------------------------------------------------------------------------ */

bool layer_bones_move_points(const Document &doc, const Layer &layer)
{
  return layer.has_drawing() && !layer.is_reference() && layer_armature(doc, layer.id) && layer_bones_bend(doc, layer);
}

/* Whether a skin flattens what it carries to a line or to nothing. */
static bool skin_flat(const Transform2D &t)
{
  return std::fabs(t.a * t.d - t.b * t.c) < 1e-8f;
}

/* `layer`'s points (of `doc`, worked out on its frame) stored where they show at `places` (its own space). `skins`:
 * where its bones and deforms put each now. One nothing but bones carries goes there exactly.
 *
 * A deform's skin is right only around where a point is, and on the inside of a sharp bend it squashes that next to
 * nothing, so its inverse would fling the point away: it is settled there from where it is, going at most three times
 * as far as with no squash. */
static void points_place_shown(const Document &doc, Layer &layer, const std::vector<Transform2D> &skins,
                               const std::vector<std::pair<int, float2>> &places)
{
  std::vector<MeshPoint> &points = layer.drawing.points;
  if (!layer_is_deformed(doc, layer)) {
    for (const auto &[i, at] : places) {
      points[size_t(i)].pos = skins[size_t(i)].inverted().apply(at);
    }
    return;
  }
  const auto stretch = [](const Transform2D &t) {
    return std::max(length(t.apply_vector({1.0f, 0.0f})), length(t.apply_vector({0.0f, 1.0f})));
  };
  std::vector<PointTarget> targets;
  for (const auto &[i, at] : places) {
    const Transform2D &skin = skins[size_t(i)];
    const float2 from = points[size_t(i)].pos;
    const float moved = length(at - skin.apply(from));
    targets.push_back({i, at, skin.inverted(), moved, from, true, 3.0f * moved / std::max(stretch(skin), 1e-3f)});
  }
  layer_points_settle(doc, layer, targets);
  /* On a fold of the deform a place next to it shows far off, and so a point's handles would: one settled there goes
   * back toward where it was until its handles show about as long as they did. */
  constexpr int TRIES = 5;
  for (int k = 0; k < TRIES; k++) {
    const std::vector<Transform2D> now = layer_point_skins(doc, layer);
    bool settled = true;
    for (const PointTarget &t : targets) {
      float2 &pos = points[size_t(t.point)].pos;
      if (!(pos == t.from) &&
          stretch(now[size_t(t.point)]) > 3.0f * std::max(stretch(skins[size_t(t.point)]), 1.0f)) {
        pos = k + 1 < TRIES ? (pos + t.from) * 0.5f : t.from;
        settled = false;
      }
    }
    if (settled) {
      break;
    }
  }
}

/* A bent layer as its handles show while it is edited: each bent at its point as the deform bends it there, not by the
 * point's one stretch. Curves with other points than the layer's own (a Resample's) say nothing of its handles. */
static VectorDrawing handles_shown_drawing(const Document &doc, const Layer &layer)
{
  const ResampleLeftOutScope own(layer.id);
  const VectorDeformWireScope wire;
  return layer_evaluated_drawing(doc, layer, false);
}

int keys_ignore_bones(Document &doc, const Document &source, const std::vector<std::pair<uint64_t, uint64_t>> &layers,
                      const std::vector<std::pair<int, int>> &frames)
{
  int changed = 0;
  /* Each frame worked out on a copy (the document keeps the frame it shows). */
  std::map<int, Document> sources, results;
  const auto at = [](std::map<int, Document> &cache, const Document &from, int frame) -> Document & {
    auto it = cache.find(frame);
    if (it == cache.end()) {
      it = cache.emplace(frame, from).first;
      it->second.frame_current = frame;
      animation_evaluate(it->second, frame);
    }
    return it->second;
  };
  for (const auto &[from, to] : frames) {
    if (to <= 0 || from < 0) {
      continue;
    }
    for (const auto &[id, source_id] : layers) {
      Layer *layer = layer_find(doc, id);
      if (!layer || !layer_bones_move_points(doc, *layer)) {
        continue;
      }
      const Document &was = at(sources, source, from);
      Document &now = at(results, doc, to);
      const Layer *before = layer_find(was, source_id);
      Layer *after = layer_find(now, id);
      if (!before || !after || before->is_reference() ||
          before->drawing.points.size() != layer->drawing.points.size() ||
          before->drawing.curves.size() != layer->drawing.curves.size())
      {
        continue;
      }
      std::vector<Transform2D> skins_before = layer_point_skins(was, *before);
      std::vector<Transform2D> skins_after = layer_point_skins(now, *after);
      skins_before.resize(layer->drawing.points.size());
      skins_after.resize(layer->drawing.points.size());
      const bool bent = layer_is_deformed(now, *after);
      /* The points put where they showed on the source frame, but for one the new frame's bones flatten. */
      std::vector<std::pair<int, float2>> places;
      for (size_t i = 0; i < layer->drawing.points.size(); i++) {
        const Key<float2> *key = layer->drawing.points[i].pos_keys.key_at(to);
        if (key && key->selected && (bent || !skin_flat(skins_after[i]))) {
          places.push_back({int(i), skins_before[i].apply(before->drawing.points[i].pos)});
        }
      }
      points_place_shown(now, *after, skins_after, places);
      for (const auto &[i, shows] : places) {
        const MeshPoint &shown = after->drawing.points[size_t(i)];
        layer->drawing.points[size_t(i)].pos_keys.key_at(to)->value = shown.pos - shown.setup_pos -
                                                                      shown.pos_keys.from_action_bones;
        changed++;
      }
      /* And their handles, as long and turned as they showed: through a deform settled there too, each at its point's
       * new place. */
      if (bent) {
        skins_after = layer_point_skins(now, *after);
        skins_after.resize(layer->drawing.points.size());
      }
      struct Placed {
        size_t curve, index;
        bool in;
      };
      std::vector<Placed> handles;
      std::vector<HandleTarget> targets;
      const VectorDrawing seen = bent ? handles_shown_drawing(was, *before) : VectorDrawing();
      for (size_t c = 0; c < layer->drawing.curves.size(); c++) {
        Curve &curve = layer->drawing.curves[c];
        const Curve &curve_before = before->drawing.curves[c];
        Curve &curve_after = after->drawing.curves[c];
        if (curve.points.size() != curve_before.points.size() || curve.points.size() != curve_after.points.size()) {
          continue;
        }
        for (size_t j = 0; j < curve.points.size(); j++) {
          CurvePoint &cp = curve.points[j];
          const size_t point = size_t(cp.point);
          const Transform2D &skin = skins_after[point];
          /* A handle the curve works out for itself follows the points it is worked out from. */
          if (!curve_before.points[j].handles_set || (!bent && skin_flat(skin))) {
            continue;
          }
          for (const bool in : {true, false}) {
            const Key<float2> *key = (in ? cp.handle_in_keys : cp.handle_out_keys).key_at(to);
            if (!key || !key->selected) {
              continue;
            }
            const CurvePoint &was_cp = curve_before.points[j];
            float2 shows = skins_before[point].apply_vector(in ? was_cp.handle_in : was_cp.handle_out);
            if (c < seen.curves.size() && seen.curves[c].points.size() == curve.points.size()) {
              const CurvePoint &cp_seen = seen.curves[c].points[j];
              shows = curve_handle(seen, seen.curves[c], int(j), in) - seen.points[size_t(cp_seen.point)].pos -
                      (in ? cp_seen.wire_fit_in : cp_seen.wire_fit_out);
            }
            float2 &handle = in ? curve_after.points[j].handle_in : curve_after.points[j].handle_out;
            handles.push_back({c, j, in});
            if (bent) {
              targets.push_back({int(c), int(j), in, true, skin.apply(after->drawing.points[point].pos) + shows,
                                 skin.inverted(), length(handle)});
            }
            else {
              handle = skin.inverted().apply_vector(shows);
            }
          }
        }
      }
      layer_handles_settle(now, *after, targets);
      for (const Placed &h : handles) {
        CurvePoint &cp = layer->drawing.curves[h.curve].points[h.index];
        const CurvePoint &shown = after->drawing.curves[h.curve].points[h.index];
        Key<float2> *key = (h.in ? cp.handle_in_keys : cp.handle_out_keys).key_at(to);
        /* A handle's key is its turn and stretch from the setup (data/vector.hh). */
        key->value = handle_change(h.in ? shown.setup_in : shown.setup_out, h.in ? shown.handle_in : shown.handle_out,
                                   key->value.x, h.in) -
                     (h.in ? shown.handle_in_keys.from_action_bones : shown.handle_out_keys.from_action_bones);
        changed++;
      }
    }
  }
  return changed;
}

int keys_keep_place(Document &doc, const Document &before, const std::vector<uint64_t> &layers,
                    const std::vector<std::pair<int, int>> &frames)
{
  int changed = 0;
  std::set<int> done;
  for (const auto &[from, to] : frames) {
    (void)from;
    if (to <= 0 || !done.insert(to).second) {
      continue;
    }
    Document was = before, now = doc;
    was.frame_current = now.frame_current = to;
    animation_evaluate(was, to);
    animation_evaluate(now, to);
    /* The copied points, what shows each now (its layer's space, then the document's). */
    struct Copied {
      Layer *layer;
      size_t point;
      Transform2D skin, world;
    };
    std::vector<Copied> copied;
    float2 centre_was, centre_now;
    for (const uint64_t id : layers) {
      Layer *layer = layer_find(doc, id);
      const Layer *layer_was = layer_find(was, id);
      const Layer *layer_now = layer_find(now, id);
      if (!layer || !layer_was || !layer_now || layer->is_reference() ||
          layer_was->drawing.points.size() != layer->drawing.points.size())
      {
        continue;
      }
      std::vector<Transform2D> skins_was = layer_point_skins(was, *layer_was);
      std::vector<Transform2D> skins_now = layer_point_skins(now, *layer_now);
      skins_was.resize(layer->drawing.points.size());
      skins_now.resize(layer->drawing.points.size());
      const Transform2D world_was = layer_world_transform(was, id), world_now = layer_world_transform(now, id);
      for (size_t i = 0; i < layer->drawing.points.size(); i++) {
        const MeshPoint &p = layer->drawing.points[i];
        const Key<float2> *key = p.pos_keys.key_at(to);
        if (!key || !key->selected) {
          continue;
        }
        centre_was += (world_was * skins_was[i]).apply(layer_was->drawing.points[i].pos);
        centre_now += (world_now * skins_now[i]).apply(layer_now->drawing.points[i].pos);
        copied.push_back({layer, i, skins_now[i], world_now});
      }
    }
    if (copied.empty()) {
      continue;
    }
    const float2 shift = (centre_was - centre_now) / float(copied.size());
    for (size_t first = 0, end = 0; first < copied.size(); first = end) {
      Layer &layer = *copied[first].layer;
      Layer &shown = *layer_find(now, layer.id);
      const bool bent = layer_is_deformed(now, shown);
      std::vector<std::pair<int, float2>> places;
      std::vector<Transform2D> skins(shown.drawing.points.size());
      for (end = first; end < copied.size() && copied[end].layer == &layer; end++) {
        const Copied &c = copied[end];
        /* Flattened to nothing, no place shows it there: it keeps the copied key. */
        if (skin_flat(c.world) || (!bent && skin_flat(c.skin))) {
          continue;
        }
        skins[c.point] = c.skin;
        places.push_back({int(c.point), c.skin.apply(shown.drawing.points[c.point].pos) +
                                            c.world.inverted().apply_vector(shift)});
      }
      points_place_shown(now, shown, skins, places);
      for (const auto &[point, at] : places) {
        const MeshPoint &p = shown.drawing.points[size_t(point)];
        layer.drawing.points[size_t(point)].pos_keys.key_at(to)->value = p.pos - p.setup_pos -
                                                                         p.pos_keys.from_action_bones;
        changed++;
      }
    }
  }
  return changed;
}

/* --- Copy and paste keys ----------------------------------------------------------------------- */

namespace {

/* The number in `path` after `prefix` (which starts it, at `at`), up to a ']'; -1 if there isn't one. */
static int path_index(const std::string &path, const std::string &prefix, size_t at = 0)
{
  if (path.compare(at, prefix.size(), prefix) != 0) {
    return -1;
  }
  int n = -1;
  const char *begin = path.data() + at + prefix.size(), *end = path.data() + path.size();
  const auto [ptr, ec] = std::from_chars(begin, end, n);
  return ec == std::errc() && ptr < end && *ptr == ']' ? n : -1;
}

/* The setup a channel's keys are changes from, as Paste Keys on the setup frame takes them (see clipboard_paste): a
 * point's place, a curve point's handle, a bone's place (and angle, its changes being along it) or angle. */
struct ChangeSetup {
  enum Kind { None, Point, HandleIn, HandleOut, BonePosition, BoneAngle } kind = None;
  float2 place;
  float angle = 0.0f;
};

static ChangeSetup change_setup(const Layer &layer, const std::string &path)
{
  ChangeSetup s;
  const auto ends = [&](std::string_view tail) {
    return path.size() > tail.size() && path.compare(path.size() - tail.size(), tail.size(), tail) == 0;
  };
  const VectorDrawing &d = layer.drawing;
  if (path.rfind("bones[\"", 0) == 0) {
    const size_t close = bone_path_name_end(path);
    const Bone *b = close == std::string::npos ? nullptr : bone_find_by_name(layer, path.substr(7, close - 7));
    if (b && !bone_is_controller(*b) && (ends(".position") || ends(".angle"))) {
      s.kind = ends(".position") ? ChangeSetup::BonePosition : ChangeSetup::BoneAngle;
      s.place = b->setup_position;
      s.angle = b->setup_angle;
    }
  }
  else if (const int curve = path_index(path, "curves["); curve >= 0) {
    const size_t dot = path.find("].points[");
    const int index = dot == std::string::npos ? -1 : path_index(path, "points[", dot + 2);
    if (size_t(curve) < d.curves.size() && index >= 0 && size_t(index) < d.curves[size_t(curve)].points.size()) {
      const CurvePoint &cp = d.curves[size_t(curve)].points[size_t(index)];
      if (ends(".handle_in") || ends(".handle_out")) {
        s.kind = ends(".handle_in") ? ChangeSetup::HandleIn : ChangeSetup::HandleOut;
        s.place = s.kind == ChangeSetup::HandleIn ? cp.setup_in : cp.setup_out;
      }
    }
  }
  else if (const int index = path_index(path, "points["); index >= 0 && size_t(index) < d.points.size() && ends(".pos")) {
    s.kind = ChangeSetup::Point;
    s.place = d.points[size_t(index)].setup_pos;
  }
  return s;
}

/* A change from setup `from` as the change from setup `to` that shows the same. */
static float2 change_rebased(const ChangeSetup &from, const ChangeSetup &to, float2 change)
{
  switch (to.kind) {
    case ChangeSetup::Point:
      return from.place + change - to.place;
    case ChangeSetup::HandleIn:
    case ChangeSetup::HandleOut: {
      const bool in = to.kind == ChangeSetup::HandleIn;
      return handle_change(to.place, handle_from_change(from.place, change, in), change.x, in);
    }
    case ChangeSetup::BonePosition:
      return rotate(from.place + rotate(change, from.angle) - to.place, -to.angle);
    default:
      return change;
  }
}

static float change_rebased(const ChangeSetup &from, const ChangeSetup &to, float change)
{
  return to.kind == ChangeSetup::BoneAngle ? from.angle + change - to.angle : change;
}

struct ClipboardChannel {
  uint64_t layer = 0;
  std::string layer_name;
  std::string path;
  std::vector<Key<float>> scalar;
  std::vector<Key<float2>> vector;
  /* Its setup when copied: pasted on its own layer's setup frame, the pose copied becomes the setup, so a second paste
   * there changes nothing (taken as a change from the setup now, each paste moved it by as much again). */
  ChangeSetup setup;
  /* A point's or curve point's channel: the point's id, and the curve it was on (paths name points by their place,
   * which changes as points are added or deleted). */
  uint64_t point = 0;
  int curve = -1;
  /* A shape's channel: the shape's id. */
  uint64_t shape = 0;
  /* A 2 Axis Controller's knob position copied in one of its sides' own actions: the action. Those keys are the
   * side's timing there (how far out each frame plays), never a move of the knob, so they paste only into that
   * action. Elsewhere they would play the action on top of the
   * pose pasted with them. */
  std::string knob_timing;
  /* Keys that name something by its id (named_by_id): the names of what they do, to find it by where the id is another's. */
  std::map<uint64_t, std::string> names;
  /* PastedChannel::by_link. */
  int by_link = 0;
};

/* What a channel's keys hold ids of: a switch's children, the layers a layer is drawn In Front Of (or Behind, below 0), the
 * bones an IK End is pinned to. */
enum class IdKeys { None, Child, Layer, Bone };

static IdKeys named_by_id(const Layer &layer, const std::string &path)
{
  if (path == "switch") {
    return layer.is_switch() ? IdKeys::Child : IdKeys::None;
  }
  return path == "draw_order"                                     ? IdKeys::Layer :
         path.rfind("bones[", 0) == 0 && path.ends_with("].pin") ? IdKeys::Bone :
                                                                    IdKeys::None;
}

/* The name of what `id` is there, or empty. */
static std::string id_name(const Document &doc, const Layer &layer, IdKeys kind, uint64_t id)
{
  if (kind == IdKeys::Bone) {
    const Bone *bone = bone_find(layer, id);
    return bone ? bone->name : std::string();
  }
  const Layer *named = kind == IdKeys::Child ? switch_child(layer, float(id)) : layer_find(doc, id);
  return named ? named->name : std::string();
}

/* The id of what is called `name` there: `id` itself if that is its name here too, else the first (0: none). */
static uint64_t id_named(const Document &doc, const Layer &layer, IdKeys kind, uint64_t id, const std::string &name)
{
  if (name.empty() || id_name(doc, layer, kind, id) == name) {
    return name.empty() ? 0 : id;
  }
  if (kind == IdKeys::Bone) {
    const Bone *bone = bone_find_by_name(layer, name);
    return bone ? bone->id : 0;
  }
  if (kind == IdKeys::Child) {
    const auto child = std::find_if(layer.children.begin(), layer.children.end(), [&](const Layer &l) { return l.name == name; });
    return child == layer.children.end() ? 0 : child->id;
  }
  const std::vector<const Layer *> all = document_layers_flat(doc);
  const auto found = std::find_if(all.begin(), all.end(), [&](const Layer *l) { return l->name == name; });
  return found == all.end() ? 0 : (*found)->id;
}

/* The point a drawing channel's path names (its id, and the curve for a curve point's), or none. */
static void clipboard_point_of(const Layer &layer, ClipboardChannel &c)
{
  const VectorDrawing &d = layer.drawing;
  if (const int shape = path_index(c.path, "shapes["); shape >= 0 && size_t(shape) < d.shapes.size()) {
    c.shape = d.shapes[size_t(shape)].id;
    return;
  }
  const int curve = path_index(c.path, "curves[");
  const size_t dot = c.path.find("].points[");
  const int index = curve >= 0 && dot != std::string::npos ? path_index(c.path, "points[", dot + 2) :
                                                              path_index(c.path, "points[");
  if (curve >= 0) {
    if (curve >= 0 && size_t(curve) < d.curves.size() && index >= 0 &&
        size_t(index) < d.curves[size_t(curve)].points.size())
    {
      c.point = d.points[d.curves[size_t(curve)].points[size_t(index)].point].id;
      c.curve = curve;
    }
  }
  else if (index >= 0 && size_t(index) < d.points.size()) {
    c.point = d.points[size_t(index)].id;
  }
}

/* `c`'s path on its own layer as that layer is now: by its point's id where the point's place has changed; empty
 * when the point is gone. */
static std::string clipboard_path_now(const Layer &layer, const ClipboardChannel &c)
{
  if (c.shape != 0) {
    const int shape = drawing_shape_index(layer.drawing, c.shape);
    return shape < 0 ? std::string() : "shapes[" + std::to_string(shape) + c.path.substr(c.path.find(']'));
  }
  if (c.point == 0) {
    return c.path;
  }
  const VectorDrawing &d = layer.drawing;
  const std::string rest = c.path.substr(c.path.find(']', c.path.rfind("points[")) + 1);
  if (c.curve < 0) {
    for (size_t i = 0; i < d.points.size(); i++) {
      if (d.points[i].id == c.point) {
        return "points[" + std::to_string(i) + "]" + rest;
      }
    }
    return "";
  }
  /* Its own curve first, then any curve through the point. */
  std::string other;
  for (size_t k = 0; k < d.curves.size(); k++) {
    for (size_t i = 0; i < d.curves[k].points.size(); i++) {
      if (d.points[d.curves[k].points[i].point].id == c.point) {
        const std::string path = "curves[" + std::to_string(k) + "].points[" + std::to_string(i) + "]" + rest;
        if (int(k) == c.curve) {
          return path;
        }
        other = other.empty() ? path : other;
      }
    }
  }
  return other;
}

/* An IK End's path's keys on the frames of its chain's copied ones: the shape and timing between them. */
struct ClipboardPath {
  uint64_t layer = 0;
  std::string layer_name, bone;
  std::vector<Key<float2>> keys;
};

struct KeyClipboard {
  std::vector<ClipboardChannel> channels;
  std::vector<ClipboardPath> paths;
  int first_frame = 0;
  std::shared_ptr<const Document> source;
  /* The document it was copied in (documents_opened). */
  uint64_t opened = 0;
};

}  // namespace

static KeyClipboard &key_clipboard()
{
  static KeyClipboard clipboard;
  return clipboard;
}

bool key_clipboard_empty()
{
  return key_clipboard().channels.empty();
}

void key_clipboard_set_source(const Document &doc)
{
  key_clipboard().source = std::make_shared<const Document>(doc);
}

const Document *key_clipboard_source()
{
  return key_clipboard().source.get();
}

/* The keys of `layers` that `wanted` takes, as a clipboard; `r_count` how many. */
template<typename Wanted>
static KeyClipboard clipboard_take(const Document &doc, const std::vector<Layer *> &layers, Wanted &&wanted, int &r_count)
{
  KeyClipboard copied;
  copied.opened = documents_opened();
  int count = 0;
  int first = INT32_MAX;
  for (Layer *layer : layers) {
    /* In a side's own action, the knob's position keys are its timing there. */
    const Bone *timed = !doc.action.empty() && doc.action_layer == layer->id ? controller_of_action(*layer, doc.action, nullptr)
                                                                             : nullptr;
    for (const ChannelRef &ref : layer_channels(*layer)) {
      ClipboardChannel c{layer->id, layer->name, ref.path, {}, {}};
      if (timed && ref.vector == &timed->position_keys) {
        c.knob_timing = doc.action;
      }
      const auto take = [&](const auto &channel, auto &into) {
        for (const auto &key : channel.keys) {
          if (wanted(key)) {
            into.push_back(key);
            /* A pose on frame 0 is copied as a key holding it. */
            into.back().posed = false;
            into.back().rest = {};
            first = std::min(first, key.frame);
            count += channel_path_parts(ref.path).front() == ref.path ? 1 : 0; /* (A colour's four are one.) */
          }
        }
      };
      if (ref.scalar) {
        take(*ref.scalar, c.scalar);
        if (const IdKeys kind = named_by_id(*layer, ref.path); kind != IdKeys::None) {
          for (const Key<float> &k : c.scalar) {
            if (std::fabs(k.value) > 0.5f) {
              const uint64_t id = uint64_t(std::fabs(k.value));
              c.names[id] = id_name(doc, *layer, kind, id);
            }
          }
        }
      }
      else {
        take(*ref.vector, c.vector);
      }
      if (!c.scalar.empty() || !c.vector.empty()) {
        clipboard_point_of(*layer, c);
        c.setup = change_setup(*layer, ref.path);
        for (const Driver &d : doc.drivers) {
          if (d.two_way && d.target.layer == layer->id && d.target.path == ref.path && d.target.component >= 0) {
            c.by_link |= 1 << d.target.component;
          }
        }
        copied.channels.push_back(std::move(c));
      }
    }
    ik_path_keys_taken(doc, *layer, wanted, [&](const Bone &bone, BoneConstraint &, std::vector<Key<float2>> &taken) {
      copied.paths.push_back({layer->id, layer->name, bone.name, std::move(taken)});
    });
  }
  copied.first_frame = count > 0 ? first : 0;
  r_count = count;
  return copied;
}

int layers_copy_selected_keys(const Document &doc, const std::vector<Layer *> &layers)
{
  int count = 0;
  KeyClipboard copied = clipboard_take(doc, layers, [](const auto &key) { return key.selected; }, count);
  if (count > 0) {
    key_clipboard() = std::move(copied);
  }
  return count;
}

/* Pastes `clipboard` onto `layers`: its first key that pastes on `frame`, or each on its own frame with `same_frames`
 * (see layers_paste_keys). */
static int clipboard_paste(const KeyClipboard &clipboard, const Document &doc, const std::vector<Layer *> &layers,
                           int frame, bool same_frames, std::vector<std::pair<uint64_t, uint64_t>> *r_layers,
                           std::vector<std::pair<int, int>> *r_frames, std::vector<PastedChannel> *r_channels = nullptr)
{
  /* What lands on frame 0 is a pose there: pasted in Pose, or a whole timeline's own. */
  const bool posing = frame == FRAME_POSE || same_frames;
  frame = frame_number(frame);
  if (clipboard.channels.empty() || layers.empty()) {
    return 0;
  }
  std::set<uint64_t> sources;
  for (const ClipboardChannel &c : clipboard.channels) {
    sources.insert(c.layer);
  }
  /* Where a copied channel goes: the same layer, else one with the same name, else (keys copied
   * from a single layer, Copy Keys' only: a timeline pastes onto its own layers) the first layer that has the channel. */
  Layer *found = nullptr;
  /* (A colour's channels are made to paste onto: one not keyed yet has none.) */
  const auto channel_at = [](Layer &layer, const std::string &path, ChannelRef *r_ref) {
    if (channel_path_is_color(path) && !layer_color_keys_make(layer, path)) {
      return false;
    }
    return layer_channel(layer, path, r_ref);
  };
  const auto target = [&](const ClipboardChannel &c, ChannelRef *r_ref) -> bool {
    for (Layer *layer : layers) {
      /* (In another file the id can be any layer's: only one of the same name is it.) */
      if (layer->id == c.layer && (clipboard.opened == documents_opened() || layer->name == c.layer_name)) {
        /* Its own layer: the same point, wherever it is now (none if it was deleted; in another file, where the layer of
         * the same name may be drawn afresh, the one in its place). */
        const std::string path = clipboard_path_now(*layer, c);
        if (path.empty()) {
          if (clipboard.opened == documents_opened()) {
            return false;
          }
          continue;
        }
        if (channel_at(*layer, path, r_ref)) {
          found = layer;
          return true;
        }
      }
    }
    for (Layer *layer : layers) {
      if (layer->name == c.layer_name && channel_at(*layer, c.path, r_ref)) {
        found = layer;
        return true;
      }
    }
    if (sources.size() == 1 && !same_frames) {
      for (Layer *layer : layers) {
        if (channel_at(*layer, c.path, r_ref)) {
          found = layer;
          return true;
        }
      }
    }
    return false;
  };
  /* A knob's timing in a side's own action means nothing anywhere else: on the mainline it would move the knob. The
   * first key that pastes lands on `frame`. */
  const auto pastes = [&](const ClipboardChannel &c) { return c.knob_timing.empty() || c.knob_timing == doc.action; };
  int first_frame = INT32_MAX, last_frame = 0;
  for (const ClipboardChannel &c : clipboard.channels) {
    for (const auto &k : c.scalar) {
      first_frame = pastes(c) ? std::min(first_frame, k.frame) : first_frame;
      last_frame = pastes(c) ? std::max(last_frame, k.frame) : last_frame;
    }
    for (const auto &k : c.vector) {
      first_frame = pastes(c) ? std::min(first_frame, k.frame) : first_frame;
      last_frame = pastes(c) ? std::max(last_frame, k.frame) : last_frame;
    }
  }
  if (first_frame == INT32_MAX) {
    return 0;
  }
  layers_deselect_keys(layers);
  /* Never past the last frame there is: pasted near it, the keys stop there together, as moved keys do. */
  const int offset = same_frames ? 0 : std::min(frame - first_frame, KEY_FRAME_LAST - last_frame);
  int count = 0;
  /* The layers whose points or bones took a pose on the setup frame: their values follow the changes. */
  std::set<Layer *> posed_setup;
  /* Written once every channel is found: finding one works every point's change out from its value
   * again, which would undo a change written before it. */
  std::vector<std::pair<float *, float>> setup_scalars;
  std::vector<std::pair<float2 *, float2>> setup_vectors;
  /* The layer each copied one's bones' keys went to. */
  std::map<uint64_t, Layer *> bones_to;
  for (const ClipboardChannel &c : clipboard.channels) {
    if (!pastes(c)) {
      continue;
    }
    ChannelRef ref;
    if (!target(c, &ref)) {
      continue;
    }
    if (c.path.rfind("bones[", 0) == 0) {
      bones_to.emplace(c.layer, found);
    }
    if (r_layers && std::find(r_layers->begin(), r_layers->end(), std::pair{found->id, c.layer}) == r_layers->end()) {
      r_layers->push_back({found->id, c.layer});
    }
    if (r_channels) {
      r_channels->push_back({found->id, ref.path, c.by_link});
    }
    if (r_frames) {
      const auto note = [&](int from) {
        const std::pair<int, int> p{from, from + offset};
        if (std::find(r_frames->begin(), r_frames->end(), p) == r_frames->end()) {
          r_frames->push_back(p);
        }
      };
      for (const auto &k : c.scalar) {
        note(k.frame);
      }
      for (const auto &k : c.vector) {
        note(k.frame);
      }
    }
    /* A point's, handle's or bone's keys hold the change from the setup pose, so on the setup frame
     * (where the change is nothing) a key pasted is a pose to take: its change goes into the value, as
     * a move there would (animation_record makes it the setup; Keep Poses keeps the other frames). */
    /* A 2 Axis Controller's position holds the knob (in frames): on the setup frame, where controllers rest, it pastes
     * nothing (taken as a pose there, its box jumped by the knob's frames). */
    const auto controller_position = [&] {
      const size_t open = ref.path.find("[\""), close = ref.path.rfind("\"]");
      if (open == std::string::npos || close == std::string::npos || close < open + 2) {
        return false;
      }
      const Bone *b = bone_find_by_name(*found, ref.path.substr(open + 2, close - open - 2));
      return b && bone_is_controller(*b);
    };
    const bool knob = ref.path.rfind("bones[", 0) == 0 && ref.path.size() > 9 &&
                      ref.path.compare(ref.path.size() - 9, 9, ".position") == 0 && controller_position();
    const bool change = ref.path.rfind("bones[", 0) == 0
                            ? (ref.path.size() > 9 && ref.path.compare(ref.path.size() - 9, 9, ".position") == 0 &&
                               !knob) ||
                                  (ref.path.size() > 6 && ref.path.compare(ref.path.size() - 6, 6, ".angle") == 0)
                            : (ref.path.rfind("points[", 0) == 0 && ref.path.size() > 4 &&
                               ref.path.compare(ref.path.size() - 4, 4, ".pos") == 0) ||
                                  (ref.path.rfind("curves[", 0) == 0 && (ref.path.find(".handle_in") != std::string::npos ||
                                                                         ref.path.find(".handle_out") != std::string::npos));
    Layer *owner = nullptr;
    for (Layer *layer : layers) {
      ChannelRef probe;
      if (change && layer_channel(*layer, ref.path, &probe) &&
          (probe.scalar ? (void *)probe.scalar : (void *)probe.vector) == (ref.scalar ? (void *)ref.scalar : (void *)ref.vector))
      {
        owner = layer;
      }
    }
    const int counted = channel_path_parts(ref.path).front() == ref.path ? 1 : 0; /* (A colour's four are one key.) */
    const auto put = [&](auto &channel, const auto &keys, auto *value) {
      /* Pasted as the setup pose: the keys after it hold changes from the setup when copied, taken from the setup now
       * as the setup key is (Keep Poses then carries them on to the new one), so they show as copied, a second paste
       * the same as the first. */
      const ChangeSetup setup_now = change && owner && value && found->id == c.layer ? change_setup(*found, ref.path)
                                                                                     : ChangeSetup{};
      const bool setup_paste = setup_now.kind != ChangeSetup::None && setup_now.kind == c.setup.kind &&
                               !posing && std::any_of(keys.begin(), keys.end(), [&](const auto &k) { return k.frame + offset == 0; });
      for (const auto &key : keys) {
        const int at = key.frame + offset;
        /* A frame-by-frame layer's timing has no pose of its own on frame 0. */
        const bool pose = at == 0 && posing && static_cast<const void *>(&channel) != &found->frame_keys;
        if (at < 0 || (at == 0 && knob && !pose)) {
          continue;
        }
        if (at == 0 && !pose && change && owner && value) {
          const ChangeSetup now = found->id == c.layer ? change_setup(*found, ref.path) : ChangeSetup{};
          const auto setup = now.kind != ChangeSetup::None && now.kind == c.setup.kind ?
                                change_rebased(c.setup, now, key.value) :
                                key.value;
          if constexpr (std::is_same_v<std::decay_t<decltype(*value)>, float>) {
            setup_scalars.push_back({value, setup});
          }
          else {
            setup_vectors.push_back({value, setup});
          }
          posed_setup.insert(owner);
          /* Its frame 0 key (if it has one) is picked, as a pasted key would be. */
          if (auto *k = channel.key_at(0)) {
            k->selected = true;
          }
          count += counted;
          continue;
        }
        /* Not keyed yet, its setup is keyed first, as keying it by hand does: a lone key holds on every frame,
         * frame 0's setup pose too. */
        if (!channel.animated() && (at != 0 || pose) && value) {
          first_setup_key_put_on(*found, ref.path, channel, *value - channel.from_action_bones);
        }
        auto &placed = channel.set_key(pose ? FRAME_POSE : at, key.value);
        /* Frame 0's key keeps its rest and pose apart (Key::posed). */
        const auto held = placed.value, rest = placed.rest;
        const bool posed = placed.posed;
        placed = key;
        placed.value = held;
        placed.rest = rest;
        placed.posed = posed;
        placed.frame = at;
        if (at == 0) {
          /* A breakdown belongs between two poses: frame 0's is a pose itself. */
          placed.type = KeyType::Key;
        }
        placed.selected = true;
        if (setup_paste) {
          placed.value = change_rebased(c.setup, setup_now, key.value);
        }
        count += counted;
      }
    };
    if (ref.scalar && !c.scalar.empty()) {
      /* On another switch, or in another file, an id is something else's: what has the same name there. */
      std::vector<Key<float>> keys = c.scalar;
      const IdKeys kind = named_by_id(*found, ref.path);
      if (const bool same_file = clipboard.opened == documents_opened();
          kind != IdKeys::None && !(same_file && (found->id == c.layer || kind == IdKeys::Layer)))
      {
        std::erase_if(keys, [&](Key<float> &k) {
          if (k.value < 0.0f && kind != IdKeys::Layer) {
            return false;
          }
          const auto name = c.names.find(uint64_t(std::fabs(k.value)));
          if (name == c.names.end()) {
            return false;
          }
          const uint64_t id = id_named(doc, *found, kind, name->first, name->second);
          k.value = std::copysign(float(id), k.value);
          return id == 0;
        });
      }
      put(*ref.scalar, keys, ref.scalar_value);
    }
    else if (ref.vector && !c.vector.empty()) {
      put(*ref.vector, c.vector, ref.vector_value);
    }
  }
  for (const auto &[at, v] : setup_scalars) {
    *at = v;
  }
  for (const auto &[at, v] : setup_vectors) {
    *at = v;
  }
  for (Layer *layer : posed_setup) {
    drawing_values_from_changes(layer->drawing);
    for (Bone &bone : layer->bones) {
      bone_values_from_changes(bone);
    }
  }
  /* The paths of the feet pasted, onto the layers their bones' keys went to. */
  for (const ClipboardPath &path : clipboard.paths) {
    const auto went = bones_to.find(path.layer);
    Layer *to = went != bones_to.end() ? went->second : nullptr;
    if (!to || !to->is_bone_layer() || (!doc.action.empty() && doc.action_layer == to->id)) {
      continue;
    }
    const Bone *bone = bone_find_by_name(*to, path.bone);
    const BoneConstraint *end = bone ? bone_ik_end(*bone) : nullptr;
    if (!end) {
      continue;
    }
    for (const Key<float2> &k : path.keys) {
      if (const int at = k.frame + offset; at > 0 || (at == 0 && same_frames)) {
        ik_path_key_put(const_cast<BoneConstraint &>(*end), k, at);
      }
    }
  }
  return count;
}

int layers_paste_keys(const Document &doc, const std::vector<Layer *> &layers, int frame,
                      std::vector<std::pair<uint64_t, uint64_t>> *r_layers, std::vector<std::pair<int, int>> *r_frames,
                      std::vector<PastedChannel> *r_channels)
{
  return clipboard_paste(key_clipboard(), doc, layers, frame, false, r_layers, r_frames, r_channels);
}

/* What Copy Timeline copied, apart from Copy Keys' clipboard: a whole timeline, pasted on its own frames. */
static struct {
  KeyClipboard keys;
  std::string name;
  int count = 0;
} g_timeline_clipboard;

/* The layers the timeline being edited keys (as Clear Timeline clears): in an action its bone layer and what is inside
 * it; on the mainline every layer, the Simulation and the camera. */
static std::vector<Layer *> timeline_edited_layers(Document &doc)
{
  std::vector<Layer *> out;
  const auto add = [&](auto &self, Layer &l) -> void {
    out.push_back(&l);
    for (Layer &child : l.children) {
      self(self, child);
    }
  };
  if (!doc.action.empty()) {
    if (Layer *owner = layer_find(doc, doc.action_layer)) {
      add(add, *owner);
    }
    return out;
  }
  for (Layer &l : doc.layers) {
    add(add, l);
  }
  out.push_back(&doc.simulation);
  out.push_back(&document_camera(doc));
  return out;
}

int timeline_copy(Document &doc)
{
  int count = 0;
  KeyClipboard copied = clipboard_take(doc, timeline_edited_layers(doc), [](const auto &key) { return key.frame != 0 || key.posed; },
                                       count);
  if (count > 0) {
    g_timeline_clipboard.keys = std::move(copied);
    g_timeline_clipboard.name = timeline_edited_name(doc);
    g_timeline_clipboard.count = count;
  }
  return count;
}

bool timeline_clipboard_empty()
{
  return g_timeline_clipboard.count == 0;
}

std::string timeline_clipboard_name()
{
  return g_timeline_clipboard.name;
}

int timeline_clipboard_count()
{
  return g_timeline_clipboard.count;
}

int timeline_paste(Document &doc)
{
  if (timeline_clipboard_empty()) {
    return 0;
  }
  /* Cleared, but frame 0's keys stay as they are (their interpolation, path handles), so what pastes after them goes on
   * from the same setup key; one left alone goes as Clear Timeline's would, if nothing pastes into its channel. */
  std::set<const void *> lone;
  timeline_for_each_channel(doc, [&](auto &ch, auto & /*value*/) {
    const size_t before = ch.keys.size();
    std::erase_if(ch.keys, [](const auto &key) { return key.frame != 0; });
    const bool posed = ch.remove_key(FRAME_POSE);
    if ((ch.keys.size() != before || posed) && ch.keys.size() == 1) {
      lone.insert(static_cast<const void *>(&ch));
    }
  });
  const int count = clipboard_paste(g_timeline_clipboard.keys, doc, timeline_edited_layers(doc), 0, true, nullptr, nullptr);
  timeline_for_each_channel(doc, [&](auto &ch, auto &value) {
    if (lone.count(static_cast<const void *>(&ch))) {
      drop_lone_setup_key(ch, value);
    }
  });
  return count;
}

}  // namespace oanim
