#include "anim/dynamics.hh"
#include "anim/controller.hh"

#include <algorithm>
#include <cmath>
#include <functional>
#include <map>
#include <memory>
#include <optional>
#include <set>
#include <vector>

#include "anim/animation.hh"
#include "anim/drivers.hh"
#include "anim/follow_point.hh"
#include "anim/shape_limit.hh"
#include "data/bones.hh"
#include "data/document.hh"
#include "core/profile.hh"

namespace oanim {

namespace {

/* One dynamic bone's motion. The bone hangs from its head like a weight on a stick: when the head
 * moves, the tip lags behind (turning the bone, and stretching or squashing it along its length)
 * before springing back to where the keys put it. The head itself can jiggle around where it
 * should be. */
struct Motion {
  /* Direction (bone layer space) and how fast it turns. */
  float angle = 0.0f, spin = 0.0f;
  /* The head's offset from where it should be, and how fast that changes. */
  float2 offset, drift;
  /* Scale (bone layer space, its parents' included) and how fast it changes. */
  float scale = 1.0f, growth = 0.0f;
  /* Where the strand's head was on the frame before, in document space: how far it has moved
   * since, the bone layer's own movement included. */
  float2 last_head;
  /* Where the bone aimed and how big it was meant to be on the frame before: the swing is damped
   * against the way its aim moves, not against standing still, so a bone moves along with a
   * turning parent rather than dragging behind it. */
  float last_angle = 0.0f, last_scale = 1.0f;
  /* Its Push Bone as it was on the frame before (0: none), against what that hangs from: where it was and how it was
   * turned. */
  uint64_t push_bone = 0;
  float2 last_push;
  float last_push_angle = 0.0f;
};

/* Where the keys put a dynamic bone, aiming from where the bones above it have swung to. */
struct Target {
  float angle = 0.0f;
  float2 head;
  /* The head of the strand it hangs in (the top dynamic bone of a run of them): the strand is
   * thrown off as one piece when that moves, and each bone below then catches up with the one
   * above it (through where it aims), which sends a wave down it. */
  float2 strand_head;
  /* Where its head is in the setup pose: when gusts reach it. Fixed, so a bone moving (or being
   * dragged) doesn't travel through the gusts and speed them up, stall them or run them back. */
  float2 rest_head;
  float scale = 1.0f;
  float length = 1.0f;
  /* The strand's length, from its head to the end of the dynamic bones hanging below. */
  float reach = 1.0f;
  /* Its own scale (the pose's includes its parents'). */
  float local_scale = 1.0f;
  /* Its Push Bone (0: none): where it is and how it is turned in `push_frame`, what it hangs from, so only its own
   * movement counts and not what carries it (a head tilting doesn't push the hair twice); and how many times over its
   * moves and turns are felt. */
  uint64_t push_bone = 0;
  float2 push;
  float push_angle = 0.0f;
  Transform2D push_frame;
  float push_position = 0.0f, push_rotation = 0.0f;
};

struct Simulation {
  /* What it was simulated from; a different one starts again. */
  uint64_t signature = 0;
  int start = 1;
  /* Frame start + k, by bone id. */
  std::vector<std::map<uint64_t, Motion>> frames;
  /* Where each of those had the bones (for the bones of the groups inside that hang from them). */
  std::vector<std::map<uint64_t, BoneDynamicsState>> states;
  /* The frame shown, as last worked out (where live dynamics start from). */
  std::map<uint64_t, Motion> shown;
};

/* Live dynamics: a step of `seconds` instead of a frame (0: a frame), and how long the live
 * simulation has run (so the wind's gusts keep blowing while it does). */
float g_step_seconds = 0.0f;
float g_live_clock = 0.0f;

/* By bone layer id. */
std::map<uint64_t, Simulation> g_simulations;
/* A thread's own, while it works frames out on copies (see DynamicsApart). */
thread_local std::map<uint64_t, Simulation> *t_simulations = nullptr;

std::map<uint64_t, Simulation> &simulations()
{
  return t_simulations ? *t_simulations : g_simulations;
}

/* Something is being dragged (see dynamics_hold_cache). */
bool g_hold_cache = false;

/* (Nothing is in the copies a thread has simulations of its own for.) */
bool cache_held()
{
  return g_hold_cache && !t_simulations;
}

const BoneConstraint *dynamics_of(const Bone &bone)
{
  for (const BoneConstraint &c : bone.constraints) {
    if (c.type == BoneConstraintType::Dynamics && c.enabled &&
        (c.angle_spring.enabled || c.position_spring.enabled || c.scale_spring.enabled))
    {
      return &c;
    }
  }
  return nullptr;
}

bool has_dynamics(const Layer &armature)
{
  for (const Bone &b : armature.bones) {
    if (dynamics_of(b)) {
      return true;
    }
  }
  return false;
}

/* The bone layer and the layers above it, outermost first. */
bool layer_path(const std::vector<Layer> &list, uint64_t id, std::vector<const Layer *> &r_path)
{
  for (const Layer &layer : list) {
    r_path.push_back(&layer);
    if (layer.id == id || layer_path(layer.children, id, r_path)) {
      return true;
    }
    r_path.pop_back();
  }
  return false;
}

/* FNV-1a over what the simulation depends on. */
struct Hash {
  uint64_t h = 1469598103934665603ull;
  void bytes(const void *data, size_t n)
  {
    const auto *p = static_cast<const unsigned char *>(data);
    for (size_t i = 0; i < n; i++) {
      h = (h ^ p[i]) * 1099511628211ull;
    }
  }
  template<typename T> void value(const T &v) { bytes(&v, sizeof(v)); }
  template<typename T> void channel(const Channel<T> &ch, const T &plain)
  {
    keys(ch.keys);
    if (!ch.animated()) {
      const T base = plain - ch.from_action_bones;
      value(base);
    }
    /* Its action bone actions' keys: they move the bones on every frame the action bone turns. */
    for (const auto &[name, timeline] : ch.actions) {
      text(name);
      keys(timeline);
    }
  }
  void text(const std::string &s)
  {
    value(s.size());
    bytes(s.data(), s.size());
  }
  template<typename T> void keys(const std::vector<Key<T>> &list)
  {
    value(list.size());
    for (const Key<T> &k : list) {
      value(k.frame);
      value(k.value);
      value(int(k.interp));
      value(int(k.type));
      value(int(k.ease));
      value(k.hold);
      value(k.interval);
      value(k.overshoot);
      value(k.elastic_amplitude);
      value(k.elastic_period);
      value(k.bezier);
      if (k.interp == Interp::Noisy) {
        value(k.noise_amplitude);
        value(k.noise_frequency);
      }
      if (k.interp == Interp::Cycle) {
        value(k.cycle_back);
        value(k.cycle_absolute);
        value(k.cycle_frame);
      }
      for (const TimingPoint &t : k.timing.points) {
        value(t);
      }
      value(k.use_handles);
      if (k.path_handles != PathHandles::Auto) {
        value(int(k.path_handles));
        value(k.path_in);
        value(k.path_out);
      }
      for (const T &c : k.path_controls) {
        value(c);
      }
      for (const PathControlHandles &c : k.path_control_handles) {
        value(c);
      }
      value(k.path_offset);
      if (k.posed) {
        value(k.rest);
      }
    }
  }
};

/* How many of `path` (the layers from the top down to a bone layer) hold their setup pose: while an action is edited,
 * those outside its bone layer (those above it, and all of them when it isn't on the path). Their keys are the
 * mainline's, which the action doesn't play. */
static size_t path_held(const Document &doc, const std::vector<const Layer *> &path)
{
  if (doc.action.empty()) {
    return 0;
  }
  for (size_t i = 0; i < path.size(); i++) {
    if (path[i]->id == doc.action_layer) {
      return i;
    }
  }
  return path.size();
}

uint64_t signature(const Document &doc, const Layer &armature)
{
  Hash h;
  h.value(doc.gravity);
  h.value(doc.wind);
  h.value(doc.wind_direction);
  h.value(doc.wind_gusts);
  h.value(doc.wind_gust_speed);
  h.value(doc.wind_turbulence);
  h.value(doc.simulation_start);
  for (const CustomChannel &c : doc.simulation.custom_channels) {
    h.channel(c.keys, c.value);
  }
  h.value(doc.fps);
  /* Moving the bone layer (or a layer above it) moves the heads. */
  std::vector<const Layer *> path;
  layer_path(doc.layers, armature.id, path);
  h.value(uint64_t(path_held(doc, path)));
  for (const Layer *l : path) {
    h.channel(l->position_keys, l->position);
    h.channel(l->rotation_keys, l->rotation);
    h.channel(l->scale_keys, l->scale);
    h.channel(l->shear_keys, l->shear);
  }
  /* The bone layers around it its bones hang from: what moves those carries them. */
  std::set<uint64_t> around;
  for (const Bone &b : armature.bones) {
    if (b.outer_bone != 0 && around.insert(b.outer_layer).second) {
      const Layer *outer = layer_find(doc, b.outer_layer);
      h.value(outer && outer != &armature ? signature(doc, *outer) : uint64_t(0));
    }
  }
  /* And those whose actions can move its bones. */
  for (const Layer *l : path) {
    if (l != &armature && l->is_bone_layer() && !l->actions.empty() && around.insert(l->id).second) {
      h.value(signature(doc, *l));
    }
  }
  /* How its actions and fixes play. */
  for (const BoneFix &fix : armature.bone_fixes) {
    h.text(fix.name);
    h.value(int(fix.fade));
    h.value(int(fix.blend));
    h.value(fix.follows.size());
    for (const uint64_t id : fix.follows) {
      h.value(id);
    }
  }
  for (const ActionPlay &play : armature.action_plays) {
    h.text(play.name);
    h.channel(play.frame_keys, play.frame);
    h.value(play.mute);
    h.value(int(play.loop));
  }
  for (const Bone &b : armature.bones) {
    h.text(b.name);
    h.value(int(b.type));
    h.value(b.outer_layer);
    h.value(b.outer_bone);
    h.value(b.connected);
    h.value(b.follow_knob);
    h.value(b.inherit_rotation);
    h.value(int(b.inherit_scale));
    h.value(b.keep_end_distance);
    h.channel(b.depth_keys, b.depth);
    h.value(b.full_turn);
    for (const auto &sides : b.drive_actions) {
      for (const std::string &name : sides) {
        h.text(name);
      }
    }
    h.value(b.slide_loop);
    h.value(b.slide_repeat);
    if (b.type == BoneType::Controller2D) {
      for (const std::string &name : b.controller_actions) {
        h.text(name);
      }
      h.value(b.controller_frame_size);
      h.value(b.controller_box_angle);
      h.value(b.controller_knob_independent);
      h.value(b.controller_knob_parent);
      h.value(b.controller_contain_knob);
    }
    h.value(b.id);
    h.value(b.parent);
    h.value(b.length);
    h.value(b.setup_position);
    h.value(b.setup_angle);
    h.value(b.setup_scale);
    h.channel(b.position_keys, b.position);
    h.channel(b.angle_keys, b.angle);
    h.channel(b.scale_keys, b.scale);
    for (const BoneConstraint &c : b.constraints) {
      h.value(int(c.type));
      h.value(c.enabled);
      h.channel(c.influence_keys, c.influence);
      h.value(c.min_angle);
      h.value(c.max_angle);
      h.value(c.amount);
      h.value(c.target);
      h.value(c.factor);
      h.value(c.delay);
      h.value(int(c.target_space));
      h.value(int(c.owner_space));
      h.value(c.use_x);
      h.value(c.use_y);
      h.value(c.invert_x);
      h.value(c.invert_y);
      h.value(c.invert);
      h.value(c.mix_add);
      h.value(c.use_offset);
      h.value(c.use_add);
      h.value(c.power);
      h.value(c.make_uniform);
      h.value(c.head_tail);
      h.value(c.ik_head);
      h.value(c.keep_angle);
      h.value(c.soft);
      h.channel(c.pin_keys, c.pin);
      h.channel(c.path_keys, float2());
      h.value(c.shape_layer);
      h.value(c.shape_id);
      h.value(int(c.shape_fit));
      h.value(c.fit_layer);
      h.value(c.overlap);
      h.value(c.softness);
      h.value(c.affect_transform);
      h.value(c.child_position);
      h.value(c.child_rotation);
      h.value(c.child_scale);
      h.value(c.follow_layer);
      h.value(c.follow_modifier);
      h.value(c.follow_two);
      h.value(c.follow_three);
      h.value(c.follow_rotation);
      h.value(c.follow_scale);
      h.value(int(c.follow_scale_mode));
      h.value(c.follow_volume);
      for (int i = 0; i < 3; i++) {
        h.value(c.follow_point_at(i));
        h.value(c.follow_rest_at(i));
        h.value(c.follow_id_at(i));
      }
      h.channel(c.follow_shift_keys, c.follow_shift);
      h.channel(c.follow_shift2_keys, c.follow_shift2);
      h.channel(c.follow_shift3_keys, c.follow_shift3);
      h.value(c.own_gravity);
      h.value(c.own_wind);
      h.value(c.weight);
      h.value(c.wind_catch);
      h.value(c.push_position);
      h.value(c.push_rotation);
      h.value(c.gravity);
      h.value(c.wind);
      h.value(c.wind_direction);
      h.value(c.wind_gusts);
      h.value(c.wind_gust_speed);
      h.value(c.wind_turbulence);
      for (const Channel<float> *k : {&c.weight_keys, &c.wind_catch_keys, &c.gravity_keys, &c.wind_keys, &c.wind_direction_keys, &c.wind_gusts_keys,
                                      &c.wind_gust_speed_keys, &c.wind_turbulence_keys, &c.push_position_keys, &c.push_rotation_keys})
      {
        h.channel(*k, 0.0f);
      }
      for (const BoneSpring *s : {&c.angle_spring, &c.position_spring, &c.scale_spring}) {
        h.value(s->enabled);
        h.value(s->settle_speed);
        h.value(s->bounce);
        h.value(s->inertia);
        h.value(s->stretch);
        h.value(s->use_limit);
        h.value(s->limit);
        h.value(s->use_squash_limit);
        h.value(s->squash_limit);
        for (const Channel<float> *k : {&s->settle_speed_keys, &s->bounce_keys, &s->inertia_keys,
                                        &s->stretch_keys, &s->limit_keys, &s->squash_limit_keys})
        {
          h.channel(*k, 0.0f);
        }
      }
    }
  }
  return h.h;
}

float pose_angle(const Transform2D &t);

template<typename T> T at_frame(const Channel<T> &ch, const T &plain, int frame)
{
  return ch.animated() ? ch.evaluate(frame) : plain - ch.from_action_bones;
}

Transform2D layer_world_at(const Document &doc, const Layer &armature, int frame, bool live);
std::map<uint64_t, BoneDynamicsState> states_at(const Document &doc, const Layer &armature, int frame);

/* What `b` holds of the frame shown (`shown`: the bone as it is there), made that of the frame it is posed on: what
 * action bone actions add then, over `keyed`, where its keys alone have it. (Left as on the frame shown, a pinned hand's
 * chain read it as an edit not keyed yet, and the springs went by the frame looked at before.) */
void bone_added_then(Bone &b, const Bone &keyed, const Bone &shown)
{
  const auto take = [](auto &ch, const auto &then, const auto &from, const auto &now) {
    ch.last += then - now;
    ch.from_action_bones = then - from;
  };
  take(b.angle_keys, b.angle, keyed.angle, shown.angle);
  take(b.position_keys, bone_transform_from_position(b, b.position), bone_transform_from_position(b, keyed.position),
       bone_transform_from_position(b, shown.position));
  take(b.scale_keys, b.scale, keyed.scale, shown.scale);
}

/* What action bones and fixes add on `frame` to what lies along `path`, the layers down to a bone layer: to that one's
 * bones (`bones`, as their keys alone have them there, or null) and to where the layers are (`places`, as many, likewise,
 * or null). Those of the bone layers around it and its own, outermost first, as each picks its frame by where those
 * around it have put it. `on_path` off: to a position On Path too, whose keys hold where it is without them. */
void actions_added_at(const Document &doc, const std::vector<const Layer *> &path, int frame, std::vector<Bone> *bones,
                      std::vector<Layer> *places, bool on_path = true)
{
  /* (Outside the open action's bone layer nothing plays.) */
  const size_t held = path_held(doc, path);
  std::vector<std::vector<Bone>> own(path.size());
  const auto bones_of = [&](size_t i) { return bones && i + 1 == path.size() ? bones : &own[i]; };
  for (size_t i = held; i < path.size(); i++) {
    if (!path[i]->is_bone_layer() || bones_of(i) != &own[i]) {
      continue;
    }
    own[i] = path[i]->bones;
    for (Bone &b : own[i]) {
      b.position = bone_position_at(b, frame, true);
      b.angle = bone_angle_at(b, frame, true);
      b.scale = at_frame(b.scale_keys, b.scale, frame);
    }
  }
  for (size_t i = held; i < path.size(); i++) {
    if (!path[i]->is_bone_layer()) {
      continue;
    }
    std::vector<ActionBonesInside> inside;
    for (size_t j = i; j < path.size(); j++) {
      inside.push_back({path[j], j > i && path[j]->is_bone_layer() ? bones_of(j) : nullptr,
                        places ? &(*places)[j] : nullptr});
    }
    /* (What a Replace fix being edited shows between its keys is worked out with them, not one of the actions' moves.) */
    const bool open = on_path && !doc.action.empty() && path[i]->id == doc.action_layer;
    action_bone_actions_add_at(*path[i], frame, *bones_of(i), on_path && doc.action.empty(), inside,
                               open ? doc.action : std::string());
  }
}

std::vector<const Layer *> path_of(const Document &doc, const Layer &layer)
{
  std::vector<const Layer *> path;
  layer_path(doc.layers, layer.id, path);
  return path;
}

/* The bone layer as its keys have it on `frame` (`live`: the frame shown, from the bones as they
 * are now, a drag not yet keyed included). */
Layer keyed_layer(const Document &doc, const Layer &armature, int frame, bool live)
{
  Layer at;
  at.type = armature.type;
  at.pose_frame = frame;
  at.bones = armature.bones;
  if (live) {
    return at;
  }
  for (Bone &b : at.bones) {
    b.position = bone_position_at(b, frame, true);
    b.angle = bone_angle_at(b, frame, true);
    b.scale = at_frame(b.scale_keys, b.scale, frame);
    for (BoneConstraint &c : b.constraints) {
      c.influence = at_frame(c.influence_keys, c.influence, frame);
      c.weight = at_frame(c.weight_keys, c.weight, frame);
      c.wind_catch = at_frame(c.wind_catch_keys, c.wind_catch, frame);
      c.push_position = at_frame(c.push_position_keys, c.push_position, frame);
      c.push_rotation = at_frame(c.push_rotation_keys, c.push_rotation, frame);
      c.gravity = at_frame(c.gravity_keys, c.gravity, frame);
      c.wind = at_frame(c.wind_keys, c.wind, frame);
      c.wind_direction = at_frame(c.wind_direction_keys, c.wind_direction, frame);
      c.wind_gusts = at_frame(c.wind_gusts_keys, c.wind_gusts, frame);
      c.wind_gust_speed = at_frame(c.wind_gust_speed_keys, c.wind_gust_speed, frame);
      c.wind_turbulence = at_frame(c.wind_turbulence_keys, c.wind_turbulence, frame);
      for (BoneSpring *s : {&c.angle_spring, &c.position_spring, &c.scale_spring}) {
        s->settle_speed = at_frame(s->settle_speed_keys, s->settle_speed, frame);
        s->bounce = at_frame(s->bounce_keys, s->bounce, frame);
        s->inertia = at_frame(s->inertia_keys, s->inertia, frame);
        s->stretch = at_frame(s->stretch_keys, s->stretch, frame);
        s->limit = at_frame(s->limit_keys, s->limit, frame);
        s->squash_limit = at_frame(s->squash_limit_keys, s->squash_limit, frame);
      }
    }
  }
  /* And what action bone actions add there, as the frame shown has it (a head turned by an action bone turns
   * the hair hanging from it on every frame it is simulated through). */
  const std::vector<Bone> keyed = at.bones;
  actions_added_at(doc, path_of(doc, armature), frame, &at.bones, nullptr);
  for (size_t i = 0; i < at.bones.size(); i++) {
    bone_added_then(at.bones[i], keyed[i], armature.bones[i]);
  }
  /* The bones hung from one of a bone layer around it: from where that one is on this frame, its own springs too
   * (bone_outer_parents_update's, which is the frame shown's). */
  struct Around {
    std::vector<Bone> bones;
    std::vector<BonePose> poses, still;
    /* An action or a fix has a bone without keys of its own elsewhere than on the frame shown. */
    bool played = false;
  };
  std::map<uint64_t, Around> around;
  /* Their poses by their keys on the frames IK's keyed poses are on (Bone::outer_keyed), where that is so. */
  std::map<std::pair<uint64_t, int>, std::vector<BonePose>> around_keyed;
  Transform2D here;
  for (Bone &b : at.bones) {
    const Layer *outer = b.outer_bone != 0 ? layer_find(doc, b.outer_layer) : nullptr;
    if (!outer || outer == &armature) {
      continue;
    }
    auto it = around.find(outer->id);
    if (it == around.end()) {
      if (around.empty()) {
        here = layer_world_at(doc, armature, frame, false).inverted();
      }
      std::vector<const Layer *> path;
      layer_path(doc.layers, outer->id, path);
      const int then_frame = path_held(doc, path) == path.size() && !path.empty() ? 0 : frame;
      Layer then = keyed_layer(doc, *outer, then_frame, false);
      then.dynamics_now = states_at(doc, *outer, then_frame);
      const std::vector<BonePose> poses = armature_pose(then, false);
      bool played = false;
      for (size_t i = 0; i < then.bones.size() && !played; i++) {
        const Bone &x = then.bones[i], &shown = outer->bones[i];
        played = (!x.angle_keys.animated() && x.angle != shown.angle) || (!x.scale_keys.animated() && x.scale != shown.scale) ||
                 (!x.position_keys.animated() && x.position != shown.position);
      }
      const std::vector<BonePose> still = armature_still_pose(then);
      it = around.emplace(outer->id, Around{std::move(then.bones), poses, still, played}).first;
    }
    const BonePose *parent = bone_pose_find(it->second.poses, b.outer_bone);
    const Bone *pb = bone_find(*outer, b.outer_bone);
    if (!parent || !pb) {
      continue;
    }
    const Transform2D to_here = here * layer_world_at(doc, *outer, frame, false);
    /* (Its rest too, which is held in this bone layer's space as the layers lie now, and what IK's keyed poses hang from.) */
    const Transform2D since_shown = to_here * layer_relative_transform(doc, armature.id, outer->id).inverted();
    for (auto &[k, keyed_at] : b.outer_keyed) {
      if (it->second.played) {
        /* (With what is played on this frame, as the frame shown has them with what is played there.) */
        const std::vector<const Layer *> path = path_of(doc, *outer);
        auto posed = around_keyed.find({outer->id, k});
        if (posed == around_keyed.end()) {
          const int then_frame = path_held(doc, path) == path.size() && !path.empty() ? 0 : frame_played(k);
          posed = around_keyed.emplace(std::pair{outer->id, k}, bones_posed_by_keys(it->second.bones, then_frame)).first;
        }
        if (const BonePose *then = bone_pose_find(posed->second, b.outer_bone)) {
          const bool again = keyed_at.shown.has_value();
          keyed_at = {bone_outer_at(to_here, *then, pb, b), std::nullopt};
          if (again) {
            const std::vector<BonePose> shows = bones_posed_by_keys(it->second.bones, k, true);
            if (const BonePose *there = bone_pose_find(shows, b.outer_bone)) {
              keyed_at.shown = bone_outer_at(to_here, *there, pb, b);
            }
          }
          continue;
        }
      }
      for (BoneOuterAt *outer_at : {static_cast<BoneOuterAt *>(&keyed_at), keyed_at.shown ? &*keyed_at.shown : nullptr}) {
        if (outer_at) {
          outer_at->pose = since_shown * outer_at->pose;
          outer_at->carry = since_shown * outer_at->carry;
          outer_at->flip = flip_seen(since_shown, outer_at->flip);
        }
      }
    }
    b.outer_setup = to_here * parent->setup;
    b.outer_pose = to_here * bone_hung_from(*parent, pb, b);
    b.outer_carry = to_here * bone_axes_hung_from(*parent, pb, b);
    b.outer_kept = bone_kept_hung_from(*parent, pb, b);
    b.outer_flip = flip_seen(to_here, parent->flip);
    b.outer_stretch = bone_is_controller(*pb) ? 1.0f : parent->stretch;
    b.outer_still.reset();
    if (const BonePose *still = bone_pose_find(it->second.still, b.outer_bone)) {
      b.outer_still = bone_outer_at(to_here, *still, pb, b);
    }
  }
  return at;
}

/* Where the bone layer is in the document on `frame`, from its keys and its parent layers'. */
Transform2D layer_world_at(const Document &doc, const Layer &armature, int frame, bool live)
{
  std::vector<const Layer *> path;
  layer_path(doc.layers, armature.id, path);
  const size_t held = path_held(doc, path);
  Transform2D world;
  if (live) {
    for (const Layer *l : path) {
      world = world * l->local_transform();
    }
    return world;
  }
  std::vector<Layer> places(path.size());
  bool played = false;
  for (size_t i = 0; i < path.size(); i++) {
    const Layer *l = path[i];
    const int f = i < held ? 0 : frame;
    Layer &at = places[i];
    at.position = at_frame(l->position_keys, l->position, f);
    at.rotation = at_frame(l->rotation_keys, l->rotation, f);
    at.scale = at_frame(l->scale_keys, l->scale, f);
    at.shear = at_frame(l->shear_keys, l->shear, f);
    played = played || !(l->position_keys.actions.empty() && l->rotation_keys.actions.empty() &&
                         l->scale_keys.actions.empty() && l->shear_keys.actions.empty());
  }
  /* And where action bones and fixes move them, as on the frame shown. */
  if (played) {
    actions_added_at(doc, path, frame, nullptr, &places);
  }
  for (const Layer &at : places) {
    world = world * at.local_transform();
  }
  return world;
}

/* The bone whose Push Bone each bone feels (-1: none): its own, else that of the nearest one above it in its strand, which
 * is thrown off as one piece. */
std::vector<int> pushed_by(const Layer &armature, const std::map<uint64_t, int> &index, const std::vector<int> &level)
{
  const size_t n = armature.bones.size();
  std::vector<int> by(n, -1);
  for (size_t i = 0; i < n; i++) {
    int at = int(i);
    for (int depth = 0; depth < 256 && level[size_t(at)] >= 0; depth++) {
      const uint64_t push = dynamics_of(armature.bones[size_t(at)])->target;
      if (push != 0 && push != armature.bones[size_t(at)].id && index.contains(push)) {
        by[i] = at;
        break;
      }
      const auto up = index.find(armature.bones[size_t(at)].parent);
      if (up == index.end() || up->second == int(i)) {
        break;
      }
      at = up->second;
    }
  }
  return by;
}

/* The order dynamic bones are simulated in (-1: not dynamic), each after the ones above it, so it aims from where those have
 * swung to, and after its Push Bone where that swings too, so it feels the swing. */
std::vector<int> dynamic_levels(const Layer &armature)
{
  const size_t n = armature.bones.size();
  std::map<uint64_t, int> index;
  for (int i = 0; i < int(n); i++) {
    index[armature.bones[i].id] = i;
  }
  std::vector<int> level(n, -1);
  for (size_t i = 0; i < n; i++) {
    if (!dynamics_of(armature.bones[i])) {
      continue;
    }
    int above = 0;
    uint64_t parent = armature.bones[i].parent;
    for (int depth = 0; depth < 256; depth++) {
      const auto it = index.find(parent);
      if (it == index.end() || it->second == int(i)) {
        break;
      }
      above += dynamics_of(armature.bones[it->second]) ? 1 : 0;
      parent = armature.bones[it->second].parent;
    }
    level[i] = above;
  }
  /* What a bone waits for besides the ones above it: the bones whose pushes it feels. Not one that waits for it itself (a
   * push bone hanging from the hair it pushes): that one's swing is left out. */
  const std::vector<int> by = pushed_by(armature, index, level);
  const auto push_of = [&](int i) {
    const int j = by[size_t(i)] < 0 ? -1 : index.at(dynamics_of(armature.bones[size_t(by[size_t(i)])])->target);
    return j >= 0 && j != i && level[size_t(j)] >= 0 ? j : -1;
  };
  const auto parent_of = [&](int i) {
    const auto it = index.find(armature.bones[size_t(i)].parent);
    return it == index.end() || it->second == i ? -1 : it->second;
  };
  std::vector<std::pair<int, int>> waits;
  for (int i = 0; i < int(n); i++) {
    const int push = level[size_t(i)] >= 0 ? push_of(i) : -1;
    if (push < 0) {
      continue;
    }
    std::vector<int> todo{push};
    std::vector<char> seen(n, 0);
    bool round = false;
    while (!todo.empty() && !round) {
      const int at = todo.back();
      todo.pop_back();
      if (at < 0 || seen[size_t(at)]) {
        continue;
      }
      seen[size_t(at)] = 1;
      round = at == i;
      todo.push_back(parent_of(at));
      todo.push_back(level[size_t(at)] >= 0 ? push_of(at) : -1);
    }
    if (!round) {
      waits.push_back({i, push});
    }
  }
  for (bool moved = !waits.empty(); moved;) {
    moved = false;
    const auto after = [&](int i, int j) {
      if (level[size_t(i)] <= level[size_t(j)]) {
        level[size_t(i)] = level[size_t(j)] + 1;
        moved = true;
      }
    };
    for (const auto &[i, j] : waits) {
      after(i, j);
    }
    for (int i = 0; i < int(n); i++) {
      if (level[size_t(i)] < 0) {
        continue;
      }
      int up = parent_of(i);
      for (int depth = 0; depth < 256 && up >= 0 && up != i; depth++) {
        if (level[size_t(up)] >= 0) {
          after(i, up);
          break;
        }
        up = parent_of(up);
      }
    }
  }
  return level;
}

/* Where bone `b`'s Push Bone `push`, posed as `p`, is and how it is turned, into `t`. */
void push_target(const Bone &push, const BonePose &p, const BoneConstraint &c, Target &t)
{
  const bool knob = bone_is_controller(push);
  const Transform2D &frame = knob && push.controller_knob_independent ? p.knob_parent_skin : p.seat;
  const Transform2D own = frame.inverted() * (knob ? p.knob : p.pose);
  const float2 place = own.apply({0.0f, 0.0f});
  const float angle = pose_angle(own);
  if (!std::isfinite(place.x) || !std::isfinite(place.y) || !std::isfinite(angle)) {
    return;
  }
  t.push_bone = push.id;
  t.push = place;
  t.push_angle = angle;
  t.push_frame = frame;
  t.push_position = c.push_position;
  t.push_rotation = c.push_rotation;
}

float pose_angle(const Transform2D &t)
{
  return std::atan2(t.b, t.a);
}

float pose_scale(const Transform2D &t)
{
  return std::sqrt(t.a * t.a + t.b * t.b);
}

float wrap_pi(float a)
{
  return a - 2.0f * PI * std::round(a / (2.0f * PI));
}

/* A channel's limit, 0 when it has none. */
float limit_of(const BoneSpring &k)
{
  return k.use_limit ? std::max(k.limit, 1e-4f) : 0.0f;
}

/* Squash & Stretch's Max Squash, 0 when it has none. */
float squash_limit_of(const BoneSpring &k)
{
  return k.use_squash_limit ? std::clamp(k.squash_limit, 1e-4f, 0.9f) : 0.0f;
}

/* A limit approached softly: the nearer it gets, the slower (0: none). */
float soft(float x, float limit)
{
  return limit > 0.0f ? limit * std::tanh(x / limit) : x;
}

float2 soft(float2 v, float limit)
{
  const float l = length(v);
  return limit > 0.0f && l > 1e-9f ? v * (soft(l, limit) / l) : v;
}

/* A damped spring, in seconds so the motion is the same at any frame rate. Settle Speed is how
 * fast the swinging decays (at 1 it falls to 2% in half a second), Bounce the first overshoot,
 * which gives the damping ratio; the two together give the stiffness. */
struct Spring {
  float stiffness = 0.0f; /* omega squared */
  float damping = 0.0f;   /* 2 zeta omega */
};

Spring spring_of(const BoneSpring &k)
{
  const float decay = 8.0f * std::clamp(k.settle_speed, 0.05f, 20.0f);
  const float bounce = std::clamp(k.bounce, 0.0f, 0.9f);
  float zeta = 1.0f;
  if (bounce > 1e-4f) {
    const float l = std::log(bounce);
    zeta = -l / std::sqrt(PI * PI + l * l);
  }
  const float omega = decay / zeta;
  return {omega * omega, 2.0f * decay};
}

/* How far a gravity or wind of 1 bends a bone of weight 1 (radians), the same however stiff it
 * is: the push is a share of the spring's pull. */
constexpr float BEND = 0.056f;
/* The same for a head jiggling (bone layer units). */
constexpr float DROP = 0.4f * BEND;
/* The same for a bone stretching along its length (a fraction of it). */
constexpr float PULL = 0.02f;

/* Smooth noise between -1 and 1 that never repeats: random values at whole numbers, joined by
 * curves through them (Catmull-Rom), the same every time for the same `x` and `seed`. */
float noise_at(int i, uint32_t seed)
{
  uint32_t h = uint32_t(i) * 0x9E3779B1u ^ seed * 0x85EBCA6Bu;
  h ^= h >> 16;
  h *= 0x7FEB352Du;
  h ^= h >> 15;
  h *= 0x846CA68Bu;
  h ^= h >> 16;
  return float(h) / 2147483647.5f - 1.0f;
}

float noise(float x, uint32_t seed)
{
  const float fl = std::floor(x);
  const int i = int(fl);
  const float t = x - fl;
  const float p0 = noise_at(i - 1, seed), p1 = noise_at(i, seed), p2 = noise_at(i + 1, seed),
              p3 = noise_at(i + 2, seed);
  const float v = 0.5f * (2.0f * p1 + (p2 - p0) * t + (2.0f * p0 - 5.0f * p1 + 4.0f * p2 - p3) * t * t +
                          (3.0f * p1 - p0 - 3.0f * p2 + p3) * t * t * t);
  return std::clamp(v, -1.0f, 1.0f);
}

/* The wind's settings for a bone: the document's, or the bone's own. */
struct WindSettings {
  float strength = 0.0f, direction = 0.0f, gusts = 0.0f, gust_speed = 1.0f, turbulence = 0.0f;
};

/* Gravity and the wind's settings for a bone: the document's, or the bone's own. */
struct Forces {
  float gravity = 0.0f;
  WindSettings wind;
};

/* A keyed setting as the simulation feels it on `frame`: averaged over about a tenth of a second
 * around it, so a key where the setting stops rising (or starts) doesn't jolt the bones into a
 * bounce. Never from before `first`, where the simulation starts: frame 0 is the setup pose, and
 * its value mustn't leak into the first frames. The keys themselves (and the value shown) stay as
 * keyed. */
float eased(const Channel<float> &ch, float plain, int frame, int radius, int first)
{
  if (!ch.animated()) {
    return plain;
  }
  float sum = 0.0f, total = 0.0f;
  for (int d = -radius; d <= radius; d++) {
    const float w = float(radius + 1 - std::abs(d));
    sum += w * ch.evaluate(std::max(frame + d, first));
    total += w;
  }
  return sum / total;
}

Forces forces_at(const Document &doc, const BoneConstraint &c, int frame)
{
  const int radius = std::max(1, int(std::lround(0.1f * doc.fps)));
  const int first = std::max(1, doc.simulation_start);
  const auto at = [&](const char *path, float plain) {
    for (const CustomChannel &ch : doc.simulation.custom_channels) {
      if (ch.path == path) {
        return eased(ch.keys, plain, frame, radius, first);
      }
    }
    return plain;
  };
  const auto own = [&](const Channel<float> &keys, float plain) { return eased(keys, plain, frame, radius, first); };
  Forces f;
  f.gravity = c.own_gravity ? own(c.gravity_keys, c.gravity) : at("gravity", doc.gravity);
  if (c.own_wind) {
    f.wind = {own(c.wind_keys, c.wind), own(c.wind_direction_keys, c.wind_direction),
              own(c.wind_gusts_keys, c.wind_gusts), own(c.wind_gust_speed_keys, c.wind_gust_speed),
              own(c.wind_turbulence_keys, c.wind_turbulence)};
  }
  else {
    f.wind = {at("wind", doc.wind), at("wind_direction", doc.wind_direction), at("wind_gusts", doc.wind_gusts),
              at("wind_gust_speed", doc.wind_gust_speed), at("wind_turbulence", doc.wind_turbulence)};
  }
  return f;
}

/* Between two frames' forces (`u` from 0 to 1), so they change smoothly through a frame rather
 * than a step at each. */
Forces forces_between(const Forces &a, const Forces &b, float u)
{
  const auto mix = [u](float x, float y) { return x + (y - x) * u; };
  return {mix(a.gravity, b.gravity),
          {mix(a.wind.strength, b.wind.strength), mix(a.wind.direction, b.wind.direction),
           mix(a.wind.gusts, b.wind.gusts), mix(a.wind.gust_speed, b.wind.gust_speed),
           mix(a.wind.turbulence, b.wind.turbulence)}};
}

/* How fast a gust sweeps across the drawing (document units a second, at a gust speed of 1). */
constexpr float GUST_TRAVEL = 3.0f;

/* The wind at `seconds` on a bone whose head is at `where` (document space), as GPU Gems'
 * tree wind: a slow layer of gusts that strengthen, weaken and waver it,
 * reaching a bone later the further downwind it is, and a fast, small layer of turbulence along it
 * and across it. Steady when both are 0. */
float2 wind_at(const WindSettings &w, float seconds, float2 where)
{
  const float2 way(std::cos(w.direction), std::sin(w.direction));
  if (w.strength == 0.0f) {
    return {};
  }
  if (w.gusts <= 0.0f && w.turbulence <= 0.0f) {
    return way * w.strength;
  }
  const float speed = std::max(w.gust_speed, 0.01f);
  /* Downwind bones feel a gust later: it sweeps across like a wave through grass. */
  const float time = seconds - dot(where, way) / (GUST_TRAVEL * speed);
  const float slow = time * 0.5f * speed, fast = time * 3.0f * speed;
  const float strength = w.strength * std::max(0.0f, 1.0f + w.gusts * noise(slow, 1u));
  const float angle = w.direction + w.gusts * 0.3f * noise(slow + 37.0f, 2u);
  const float2 along(std::cos(angle), std::sin(angle));
  const float2 across(-along.y, along.x);
  const float flutter = w.turbulence * std::abs(w.strength) * 0.5f;
  return along * (strength + flutter * noise(fast, 3u)) + across * (flutter * 0.7f * noise(fast + 91.0f, 4u));
}

/* A direction in document space, in the bone layer's (keeping its size). */
float2 in_layer(const Transform2D &to_layer, float2 v)
{
  const float l = length(v);
  return l > 1e-9f ? normalize(to_layer.apply_vector(v)) * l : float2();
}

/* Where gravity and the wind as they are on `frame` hold a bone still: the bend, the head's drop
 * and the stretch the springs balance them at. */
struct Balance {
  float angle = 0.0f;
  float2 offset;
  float scale = 1.0f;
};

Balance balance_at(const Document &doc, const BoneConstraint &c, const Target &t, const Transform2D &world,
                   int frame)
{
  Balance b;
  b.angle = t.angle;
  b.scale = t.scale;
  const Transform2D to_layer = world.inverted();
  const Forces forces = forces_at(doc, c, frame);
  const float2 gravity = in_layer(to_layer, {0.0f, -forces.gravity});
  const float2 wind =
      in_layer(to_layer, wind_at(forces.wind, float(frame) / std::max(doc.fps, 1.0f), t.rest_head)) * c.wind_catch;
  if (c.angle_spring.enabled) {
    /* The bend depends on the angle it bends to: home in on it. */
    for (int i = 0; i < 40; i++) {
      const float2 along(std::cos(b.angle), std::sin(b.angle));
      const float push = cross(along, gravity * c.weight + wind) * BEND;
      b.angle += 0.5f * (wrap_pi(t.angle + push - b.angle));
    }
  }
  if (c.position_spring.enabled) {
    b.offset = (gravity * c.weight + wind) * DROP;
  }
  if (c.scale_spring.enabled) {
    const float2 along(std::cos(b.angle), std::sin(b.angle));
    b.scale = t.scale * (1.0f + dot(along, gravity * c.weight + wind) * PULL);
  }
  return b;
}

/* A bone starting to simulate: already bent by gravity and the wind as they are then (where the
 * springs balance them), so it doesn't swing over into that bend on the first frames. When they
 * are already changing (keys under way), it is also already moving with them, as far behind as a
 * spring following them steadily is, so it doesn't fall behind and wobble catching up. */
void start(const Document &doc, const BoneConstraint &c, Motion &m, const Target &t, const Transform2D &world,
           int frame)
{
  m = Motion();
  m.last_head = world.apply(t.strand_head);
  m.last_angle = t.angle;
  m.last_scale = t.scale;
  m.push_bone = t.push_bone;
  m.last_push = t.push;
  m.last_push_angle = t.push_angle;
  const Balance now = balance_at(doc, c, t, world, frame), next = balance_at(doc, c, t, world, frame + 1);
  const float fps = std::max(doc.fps, 1.0f);
  const Spring angle = spring_of(c.angle_spring), position = spring_of(c.position_spring),
               scale = spring_of(c.scale_spring);
  const auto lag = [](const Spring &k) { return k.stiffness > 1e-6f ? k.damping / k.stiffness : 0.0f; };
  m.spin = wrap_pi(next.angle - now.angle) * fps;
  m.angle = now.angle - lag(angle) * m.spin;
  m.drift = (next.offset - now.offset) * fps;
  m.offset = now.offset - m.drift * lag(position);
  m.growth = (next.scale - now.scale) * fps;
  m.scale = now.scale - lag(scale) * m.growth;
}

/* One frame forward, in small steps. The head's movement throws the tip off (by Inertia across
 * the bone, by Stretch along it) and the head off its place (by Position's Inertia); each spring
 * pulls back, gravity pulling by the bone's Weight and the wind pushing by its Wind Catch. */
void step(const Document &doc, const BoneConstraint &c, Motion &m, const Target &t, const Transform2D &world,
          int frame)
{
  const BoneSpring &ka = c.angle_spring, &kp = c.position_spring, &ks = c.scale_spring;
  const Spring angle = spring_of(ka), position = spring_of(kp), scale = spring_of(ks);
  const float la = limit_of(ka), lp = limit_of(kp), ls = limit_of(ks);
  const Transform2D to_layer = world.inverted();
  float2 moved = t.strand_head - to_layer.apply(m.last_head);
  m.last_head = world.apply(t.strand_head);
  /* Its Push Bone's moves and turns, felt as though what the bone hangs from had made them, though it hasn't: it is
   * thrown off, and its aim stays. (One just picked starts from where it is.) */
  float pushed = 0.0f;
  if (t.push_bone != 0 && m.push_bone == t.push_bone) {
    moved += t.push_frame.apply_vector(t.push - m.last_push) * t.push_position;
    const bool flipped = t.push_frame.a * t.push_frame.d - t.push_frame.b * t.push_frame.c < 0.0f;
    pushed = wrap_pi(t.push_angle - m.last_push_angle) * (flipped ? -t.push_rotation : t.push_rotation);
  }
  m.push_bone = t.push_bone;
  m.last_push = t.push;
  m.last_push_angle = t.push_angle;
  /* Gravity pulls down the page, whichever way the bone layer is turned. */
  /* The document's gravity and wind, or the bone's own. The wind changes through the frame. */
  /* Live, the frame doesn't move on: its forces throughout. */
  const Forces forces_now = forces_at(doc, c, frame);
  const Forces forces_before = g_step_seconds > 0.0f ? forces_now : forces_at(doc, c, frame - 1);
  const float2 here = t.rest_head;
  if (!ka.enabled) {
    m.angle = t.angle;
    m.spin = 0.0f;
  }
  if (!kp.enabled) {
    m.offset = m.drift = float2();
  }
  if (!ks.enabled) {
    m.scale = t.scale;
    m.growth = 0.0f;
  }
  /* Enough small steps that even the stiffest spring stays stable. */
  float stiffest = 0.0f;
  for (const auto &[on, k] : {std::pair{ka.enabled, angle}, std::pair{kp.enabled, position}, std::pair{ks.enabled, scale}})
  {
    if (on) {
      stiffest = std::max(stiffest, k.stiffness);
    }
  }
  const float frame_time = g_step_seconds > 0.0f ? g_step_seconds : 1.0f / std::max(doc.fps, 1.0f);
  const int steps = std::clamp(int(std::ceil(std::sqrt(stiffest) * frame_time / 0.3f)), 16, 1024);
  const float dt = frame_time / float(steps);
  const float2 move = moved / float(steps);
  const float rest = std::max(t.length, 1e-4f);
  /* The aim moves smoothly through the frame. */
  const float turn = wrap_pi(t.angle - m.last_angle), grow = t.scale - m.last_scale;
  const float aim_spin = (turn + pushed) / frame_time, aim_growth = grow / frame_time;
  m.last_angle = t.angle;
  m.last_scale = t.scale;
  for (int s = 0; s < steps; s++) {
    const float still = 1.0f - float(s + 1) / float(steps);
    const Forces forces = forces_between(forces_before, forces_now, 1.0f - still);
    const float2 gravity = in_layer(to_layer, {0.0f, -forces.gravity});
    const float2 wind = in_layer(
        to_layer, wind_at(forces.wind, float(frame) / std::max(doc.fps, 1.0f) + g_live_clock - still * frame_time, here)) *
        c.wind_catch;
    const float aim = t.angle - turn * still, size = t.scale - grow * still;
    const float2 along(std::cos(m.angle), std::sin(m.angle));
    const float2 across(-along.y, along.x);
    /* The wind as the bone feels it: drag on how fast the air goes past it (the air's velocity less
     * the bone's own), so a bone moving into the wind is
     * pushed harder and one moving with it hardly at all, and strong wind calms swings across it.
     * Still, it is pushed as before. How much the bone's own speed counts grows with the wind:
     * without wind there is no air drag (settling is Settle Speed's). A wind of 1 is air moving at
     * a document unit a second. */
    const float wind_speed = length(wind);
    const float felt = wind_speed / (wind_speed + 1.0f);
    const float2 head_velocity = move / dt;
    /* How much of its own speed counts, kept low enough for the step to stay stable. */
    const auto drag_share = [&](float coefficient) { return std::min(felt, 0.9f / std::max(coefficient * dt, 1e-6f)); };
    if (ka.enabled) {
      /* The strand's tip stays behind as its head moves across it, and the bone stays behind as
       * its aim turns; what Inertia leaves out it is carried along with. */
      const float reach = std::max(t.reach, 1e-4f);
      const float inertia = std::max(ka.inertia, 0.0f);
      m.angle += ((1.0f - inertia) * turn - inertia * pushed) / float(steps) - inertia * dot(move, across) / reach;
      const float off = wrap_pi(aim - m.angle);
      /* Its tip's velocity: carried by its head, and swinging round it. */
      const float reach_now = rest * (ks.enabled ? m.scale : t.scale);
      const float2 tip_velocity = head_velocity + across * ((m.spin + (1.0f - inertia) * aim_spin) * reach_now);
      const float share = drag_share(angle.stiffness * BEND * reach_now);
      const float push = cross(along, gravity * c.weight + wind - tip_velocity * share) * BEND;
      m.spin += (angle.stiffness * (off + push) - angle.damping * (m.spin - inertia * aim_spin)) * dt;
      m.angle += m.spin * dt;
      /* Never further round than nearly the other way (or than a little past its limit). */
      const float most = la > 0.0f ? std::min(3.0f * la, 3.0f) : 3.0f;
      const float dev = wrap_pi(m.angle - t.angle);
      if (std::abs(dev) > most) {
        m.angle = t.angle + std::copysign(most, dev);
        m.spin = 0.0f;
      }
    }
    if (ks.enabled) {
      /* ... and as it moves along the bone, which stretches or squashes it. As an elastic
       * pendulum's length, it is also pulled out by its own swing (the faster it swings, the
       * more: centrifugal, by Stretch) and by gravity and the wind along it (by Weight and Wind Catch). */
      const float stretch = std::max(ks.stretch, 0.0f);
      m.scale -= stretch * dot(move, along) / rest;
      /* Its own swing (against where it aims, not the body carrying it round), measured against
       * how fast it naturally swings, levelling off so a hard whip stretches it a lot, not
       * without end. */
      const float swing = ka.enabled ? m.spin - std::max(ka.inertia, 0.0f) * aim_spin : 0.0f;
      const float fling = 0.3f * stretch * (1.0f - std::exp(-swing * swing / std::max(angle.stiffness, 1e-3f)));
      /* Along the bone, the air past it less how fast its tip moves that way. */
      const float along_speed = dot(head_velocity, along) + m.growth * rest;
      const float share = drag_share(scale.stiffness * PULL * rest);
      const float pull = (dot(along, gravity * c.weight + wind) - along_speed * share) * PULL;
      m.growth += (scale.stiffness * (size * (1.0f + pull + fling) - m.scale) - scale.damping * (m.growth - aim_growth)) *
                  dt;
      m.scale += m.growth * dt;
      const float ratio = t.scale > 1e-6f ? m.scale / t.scale : 1.0f;
      const float lsq = squash_limit_of(ks);
      const float hi = ls > 0.0f ? 1.0f + 3.0f * ls : 10.0f;
      const float lo = lsq > 0.0f ? std::max(0.1f, 1.0f - 3.0f * lsq) : 0.1f;
      if (ratio > hi || ratio < lo) {
        m.scale = t.scale * std::clamp(ratio, lo, hi);
        m.growth = 0.0f;
      }
    }
    if (kp.enabled) {
      /* The head stays behind as its parent moves. */
      m.offset -= move * std::max(kp.inertia, 0.0f);
      /* The head's velocity: carried by its parent, and jiggling. */
      const float share = drag_share(position.stiffness * DROP);
      const float2 push = (gravity * c.weight + wind - (head_velocity + m.drift) * share) * DROP;
      m.drift += (((push - m.offset) * position.stiffness) - m.drift * position.damping) * dt;
      m.offset += m.drift * dt;
      if (lp > 0.0f && length(m.offset) > 3.0f * lp) {
        m.offset = normalize(m.offset) * (3.0f * lp);
        m.drift = float2();
      }
    }
  }
}

/* Where the springs have the bone, the constraint's influence and limits applied. */
BoneDynamicsState state_of(const BoneConstraint &c, const Motion &m, const Target &t)
{
  const float w = std::clamp(c.influence, 0.0f, 1.0f);
  BoneDynamicsState d;
  d.angle_on = c.angle_spring.enabled;
  d.position_on = c.position_spring.enabled;
  d.scale_on = c.scale_spring.enabled;
  d.angle = t.angle + soft(wrap_pi(m.angle - t.angle), limit_of(c.angle_spring)) * w;
  d.head = t.head + soft(m.offset, limit_of(c.position_spring)) * w;
  const float ratio = t.scale > 1e-6f ? m.scale / t.scale : 1.0f;
  /* Max Stretch and Max Squash each their own way, and never shorter than a tenth. */
  const float change = ratio - 1.0f;
  const float limit = change > 0.0f ? limit_of(c.scale_spring) : squash_limit_of(c.scale_spring);
  d.scale = t.local_scale * std::max(1.0f + soft(change, limit) * w, 0.1f);
  return d;
}

/* How far each dynamic bone's strand reaches: its own length and the longest run of dynamic bones
 * hanging from it. */
std::vector<float> strand_reach(const Layer &armature, const std::vector<int> &level,
                                const std::vector<BonePose> &poses)
{
  const size_t n = armature.bones.size();
  std::vector<float> reach(n, -1.0f);
  const auto of = [&](auto &&self, size_t i, int depth) -> float {
    if (reach[i] >= 0.0f) {
      return reach[i];
    }
    float below = 0.0f;
    for (size_t j = 0; j < n && depth < 256; j++) {
      if (j != i && level[j] >= 0 && armature.bones[j].parent == armature.bones[i].id) {
        below = std::max(below, self(self, j, depth + 1));
      }
    }
    reach[i] = distance(poses[i].head, poses[i].tail) + below;
    return reach[i];
  };
  for (size_t i = 0; i < n; i++) {
    if (level[i] >= 0) {
      of(of, i, 0);
    }
  }
  return reach;
}

/* One frame of the simulation: every dynamic bone stepped on from `before` (or started still
 * where its keys put it when it has no frame before), the ones higher up first so the bones
 * below aim from where they have swung to. `r_states` gets where the frame has them. */
std::map<uint64_t, Motion> advance(const Document &doc, const Layer &armature, int frame, bool live,
                                   const std::map<uint64_t, Motion> *before,
                                   std::map<uint64_t, BoneDynamicsState> &r_states)
{
  std::vector<const Layer *> path;
  layer_path(doc.layers, armature.id, path);
  /* Outside the action being edited, it holds its setup pose on every frame simulated through. */
  Layer at = keyed_layer(doc, armature, path_held(doc, path) == path.size() && !path.empty() ? 0 : frame, live);
  const Transform2D world = layer_world_at(doc, armature, frame, live);
  const std::vector<int> level = dynamic_levels(at);
  const int top = level.empty() ? -1 : *std::max_element(level.begin(), level.end());
  std::map<uint64_t, Motion> now;
  r_states.clear();
  std::vector<float> reach;
  /* Each dynamic bone's strand's top bone, and that bone's head as it is now. */
  std::vector<int> strand(at.bones.size(), -1);
  std::vector<float2> strand_head(at.bones.size());
  std::map<uint64_t, int> index;
  std::vector<int> push_by;
  {
    for (int i = 0; i < int(at.bones.size()); i++) {
      index[at.bones[i].id] = i;
    }
    for (int i = 0; i < int(at.bones.size()); i++) {
      int s = level[i] >= 0 ? i : -1;
      for (int depth = 0; s >= 0 && depth < 256; depth++) {
        const auto it = index.find(at.bones[s].parent);
        if (it == index.end() || level[it->second] < 0 || it->second == i) {
          break;
        }
        s = it->second;
      }
      strand[i] = s;
    }
    push_by = pushed_by(at, index, level);
  }
  for (int l = 0; l <= top; l++) {
    at.dynamics_now = r_states;
    const std::vector<BonePose> poses = armature_pose(at, false);
    if (l == 0) {
      reach = strand_reach(at, level, poses);
    }
    for (size_t i = 0; i < at.bones.size(); i++) {
      if (level[i] != l) {
        continue;
      }
      const Bone &b = at.bones[i];
      const BoneConstraint &c = *dynamics_of(b);
      Target t;
      t.angle = pose_angle(poses[i].pose);
      /* A controller's knob is what moves (its box rests): it lags and springs, and what hangs from it with it. */
      const float2 head = bone_is_controller(at.bones[i]) ? poses[i].knob.apply({0, 0}) : poses[i].head;
      t.head = head;
      t.rest_head = poses[i].setup_head;
      if (strand[i] == int(i)) {
        strand_head[i] = head;
      }
      t.reach = reach[strand[i]];
      t.strand_head = strand_head[strand[i]];
      t.scale = pose_scale(poses[i].pose);
      t.length = b.length;
      t.local_scale = b.scale.y;
      if (push_by[i] >= 0) {
        const BoneConstraint &by = *dynamics_of(at.bones[size_t(push_by[i])]);
        const int push = index.at(by.target);
        push_target(at.bones[size_t(push)], poses[size_t(push)], by, t);
      }
      Motion m;
      const auto it = before ? before->find(b.id) : std::map<uint64_t, Motion>::const_iterator();
      if (!before || it == before->end()) {
        start(doc, c, m, t, world, frame);
      }
      else {
        m = it->second;
        step(doc, c, m, t, world, frame);
      }
      now[b.id] = m;
      r_states[b.id] = state_of(c, m, t);
    }
  }
  return now;
}

/* The simulation kept of `armature`, started again where anything it goes by has changed. */
Simulation &simulation_of(const Document &doc, const Layer &armature)
{
  const int start = std::max(1, doc.simulation_start);
  Simulation &sim = simulations()[armature.id];
  const uint64_t sig = signature(doc, armature);
  /* While a drag goes on, the frames before keep what they were simulated from: each update would
   * otherwise simulate them all again (a bone without keys changes every frame as it is dragged, and
   * while playing, recording keys it on every frame). Frames played on to are added from there. The
   * signature stays the old one, so they are all simulated again once it ends. */
  const bool held = cache_held() && sim.signature != 0 && sim.start == start;
  if ((sim.signature != sig || sim.start != start) && !held) {
    sim = {};
    sim.signature = sig;
    sim.start = start;
  }
  return sim;
}

/* Its first `count` frames simulated, from the keys. */
void simulate_to(const Document &doc, const Layer &armature, Simulation &sim, int count)
{
  while (int(sim.frames.size()) < count) {
    const int f = sim.start + int(sim.frames.size());
    std::map<uint64_t, BoneDynamicsState> states;
    std::map<uint64_t, Motion> next =
        advance(doc, armature, f, false, sim.frames.empty() ? nullptr : &sim.frames.back(), states);
    sim.frames.push_back(std::move(next));
    sim.states.push_back(std::move(states));
  }
}

/* Where the springs of `armature` have its bones on `frame`, from its keys (none before they start). */
std::map<uint64_t, BoneDynamicsState> states_at(const Document &doc, const Layer &armature, int frame)
{
  if (!has_dynamics(armature) || frame < std::max(1, doc.simulation_start)) {
    return {};
  }
  Simulation &sim = simulation_of(doc, armature);
  const int at = std::min(frame, std::max(sim.start, doc.frame_end)) - sim.start;
  simulate_to(doc, armature, sim, at + 1);
  return sim.states[size_t(at)];
}

/* Where the dynamic bones of `armature` are on `frame`: the frames before it from the cache
 * (simulated from the keys), the frame itself from the bones as they are now, so turning a bone
 * shows its effect at once without changing what is cached. */
bool simulate(const Document &doc, const Layer &armature, int frame,
              std::map<uint64_t, BoneDynamicsState> &r_states)
{
  const int start = std::max(1, doc.simulation_start);
  if (frame < start) {
    return false;
  }
  Simulation &sim = simulation_of(doc, armature);
  /* Simulated to the scene's end frame and no further: past it a frame goes on one step from the end, so a far frame
   * (or a key put on frame 1,000,000) costs what the end does, not a simulation of every frame on the way. */
  const int upto = std::min(frame, std::max(start, doc.frame_end));
  simulate_to(doc, armature, sim, upto - start);
  /* The frame shown, live, on from the frame just before (the cache may hold later frames too). */
  const int before = upto - start - 1;
  sim.shown = advance(doc, armature, frame, true, before >= 0 ? &sim.frames[before] : nullptr, r_states);
  return true;
}

/* --- Springs on bones a driver or Follow Point moves -------------------------------------------- */

/* Keys alone don't say where such a bone was on an earlier frame: a driver works from whatever it reads, a Follow Point
 * from a drawing as it was bent then. Those springs are simulated through the frames themselves, each worked out on a
 * copy as it is when shown, with only what these bones are moved by in it. Every other bone layer's go by its keys
 * (keyed_layer), which costs far less. */

/* The layers of a document by id, each with the one it is in. */
struct Tree {
  std::map<uint64_t, std::pair<const Layer *, const Layer *>> layers;
  explicit Tree(const Document &doc) { add(doc.layers, nullptr); }
  void add(const std::vector<Layer> &list, const Layer *in)
  {
    for (const Layer &l : list) {
      layers[l.id] = {&l, in};
      add(l.children, &l);
    }
  }
  const Layer *find(uint64_t id) const
  {
    const auto it = layers.find(id);
    return it == layers.end() ? nullptr : it->second.first;
  }
  const Layer *parent(uint64_t id) const
  {
    const auto it = layers.find(id);
    return it == layers.end() ? nullptr : it->second.second;
  }
};

/* Whether a driver on `path` can move bones: not one on how something looks. */
bool driver_moves_bones(const std::string &path)
{
  for (const char *look : {"opacity", "visible", "draw_order", "switch", "masks[", "joint_patches[", "modifiers[", "shapes[", "points[",
                           "curves[", "media", "clip_", "props.", "gradient"})
  {
    if (path.rfind(look, 0) == 0) {
      return false;
    }
  }
  return !path.ends_with("].strength") && !path.ends_with("].pin_size");
}

bool follows_point(const Bone &b)
{
  return std::any_of(b.constraints.begin(), b.constraints.end(), [](const BoneConstraint &c) {
    return c.type == BoneConstraintType::FollowPoint && c.enabled && c.follow_layer != 0;
  });
}

/* Whether a constraint keeps its bone where a drawing has it on each frame, in a shape or looking with it. */
bool kept_in_shape(const BoneConstraint &c)
{
  return (c.type == BoneConstraintType::LimitShape || c.type == BoneConstraintType::LookAt) && c.enabled &&
         c.shape_layer != 0;
}

/* Whether a spring of `rig` swings from a bone kept in a shape: itself, one it hangs from or one a constraint of those
 * goes by, in the bone layers around it too. (Not any bone of the rig: most with eyes have springs elsewhere.) */
bool springs_from_shape(const Tree &tree, const Layer &rig)
{
  std::set<std::pair<const Layer *, uint64_t>> seen;
  std::vector<std::pair<const Layer *, uint64_t>> todo;
  for (const Bone &b : rig.bones) {
    if (dynamics_of(b)) {
      todo.push_back({&rig, b.id});
    }
  }
  while (!todo.empty()) {
    const auto [layer, id] = todo.back();
    todo.pop_back();
    const Bone *b = layer && id != 0 && seen.insert({layer, id}).second ? bone_find(*layer, id) : nullptr;
    if (!b) {
      continue;
    }
    todo.push_back({layer, b->parent});
    if (b->outer_bone != 0) {
      todo.push_back({tree.find(b->outer_layer), b->outer_bone});
    }
    for (const BoneConstraint &c : b->constraints) {
      if (kept_in_shape(c)) {
        return true;
      }
      todo.push_back({layer, c.target});
    }
  }
  return false;
}

/* Whether bone layer `rig`'s bones are moved by more than keys: one of its own, or of the layers it is in and the bone
 * layers its bones hang from, by a driver or a Follow Point; one its springs swing from kept in a shape; or its gravity
 * and wind by a driver. */
bool moved_by_frame(const Document &doc, const Tree &tree, const Layer &rig)
{
  std::set<const Layer *> seen;
  const auto look = [&](auto &&self, const Layer *l) -> bool {
    for (; l && seen.insert(l).second; l = tree.parent(l->id)) {
      for (const Driver &d : doc.drivers) {
        if (d.target.layer == l->id && driver_moves_bones(d.target.path)) {
          return true;
        }
      }
      for (const Bone &b : l->bones) {
        if (follows_point(b) || (b.outer_bone != 0 && self(self, tree.find(b.outer_layer)))) {
          return true;
        }
      }
    }
    return false;
  };
  return look(look, &rig) || springs_from_shape(tree, rig) || std::any_of(doc.drivers.begin(), doc.drivers.end(), [](const Driver &d) {
           return d.target.layer == SIMULATION_LAYER_ID;
         });
}

/* Every layer that has a say in where the bones of `rigs` are: the layers they are in, the ones their bones hang from
 * and are kept in, the drawings they follow with what bends those, and what the drivers of any of these read (0: the
 * document's own colours). */
std::set<uint64_t> layers_behind(const Document &doc, const Tree &tree, const std::vector<uint64_t> &rigs)
{
  std::set<uint64_t> found;
  std::vector<uint64_t> todo = rigs;
  todo.push_back(SIMULATION_LAYER_ID);
  if (!doc.action.empty()) {
    /* (Which layers hold their setup pose is told from its bone layer.) */
    todo.push_back(doc.action_layer);
  }
  const auto inside = [&](auto &&self, const Layer &l) -> void {
    for (const Layer &child : l.children) {
      todo.push_back(child.id);
      self(self, child);
    }
  };
  while (!todo.empty()) {
    const uint64_t id = todo.back();
    todo.pop_back();
    if (!found.insert(id).second) {
      continue;
    }
    for (const Driver &d : doc.drivers) {
      if (d.target.layer == id) {
        for (const DriverVar &v : d.vars) {
          todo.push_back(v.source.layer);
        }
      }
    }
    const Layer *l = tree.find(id);
    if (!l) {
      continue;
    }
    if (const Layer *in = tree.parent(id)) {
      todo.push_back(in->id);
    }
    if (l->reference_source != 0) {
      todo.push_back(l->reference_source);
      if (const Layer *source = tree.find(l->reference_source)) {
        inside(inside, *source);
      }
      inside(inside, *l);
    }
    for (const Modifier &m : l->modifiers) {
      for (const uint64_t from : {m.deform_layer, m.deform_from_group}) {
        if (from != 0) {
          todo.push_back(from);
        }
      }
      for (const MergeTarget &t : m.merge_targets) {
        todo.push_back(t.layer);
      }
    }
    for (const Bone &b : l->bones) {
      if (b.outer_bone != 0) {
        todo.push_back(b.outer_layer);
      }
      for (const BoneConstraint &c : b.constraints) {
        for (const uint64_t from : {c.shape_layer, c.fit_layer, c.follow_layer}) {
          if (from != 0) {
            todo.push_back(from);
          }
        }
        if (c.type == BoneConstraintType::LimitShape && c.shape_fit == ShapeFit::Whole && c.fit_layer == 0) {
          /* It keeps in every layer that follows the bone. */
          inside(inside, *l);
        }
      }
    }
  }
  return found;
}

/* `doc` with only the `kept` layers in it, and nothing it isn't worked out from. */
Document document_behind(Document &doc, const std::set<uint64_t> &kept)
{
  Document out;
  const auto copy = [&](auto &&self, std::vector<Layer> &from, std::vector<Layer> &to) -> void {
    for (Layer &l : from) {
      if (kept.count(l.id) == 0) {
        continue;
      }
      /* (Copied without what is in it, most of which stays behind.) */
      std::vector<Layer> children = std::move(l.children);
      l.children.clear();
      to.push_back(l);
      l.children = std::move(children);
      self(self, l.children, to.back().children);
    }
  };
  copy(copy, doc.layers, out.layers);
  for (const Driver &d : doc.drivers) {
    if (kept.count(d.target.layer)) {
      out.drivers.push_back(d);
      out.drivers.back().error.clear();
    }
  }
  if (kept.count(0)) {
    out.materials = doc.materials;
    out.background = doc.background;
  }
  out.camera = doc.camera;
  out.simulation = doc.simulation;
  out.gravity = doc.gravity;
  out.wind = doc.wind;
  out.wind_direction = doc.wind_direction;
  out.wind_gusts = doc.wind_gusts;
  out.wind_gust_speed = doc.wind_gust_speed;
  out.wind_turbulence = doc.wind_turbulence;
  out.simulation_start = doc.simulation_start;
  out.fps = doc.fps;
  out.width = doc.width;
  out.height = doc.height;
  out.action = doc.action;
  out.action_layer = doc.action_layer;
  out.switch_links = doc.switch_links;
  out.next_layer_id = doc.next_layer_id;
  out.frame_current = doc.frame_current;
  out.evaluated_frame = doc.evaluated_frame;
  out.action_bones_applied = doc.action_bones_applied;
  return out;
}

/* `doc` (from document_behind) as only what its frames are worked out from: the same whichever frame was shown, and
 * whatever is picked. */
void document_inputs(Document &doc)
{
  /* What a driver sets is no input: each is given the same number. */
  std::vector<Driver> drivers = doc.drivers;
  for (Driver &d : doc.drivers) {
    d.type = DriverType::Expression;
    d.expression = "0";
    d.vars.clear();
    d.remap = d.two_way = false;
  }
  const auto each = [&](auto &&self, std::vector<Layer> &layers, const std::function<void(Layer &)> &f) -> void {
    for (Layer &l : layers) {
      f(l);
      self(self, l.children, f);
    }
  };
  each(each, doc.layers, [](Layer &l) {
    for (Bone &b : l.bones) {
      bone_changes_from_values(b);
    }
    drawing_changes_from_values(l.drawing);
  });
  doc.frame_current = 1;
  drivers_evaluate(doc);
  doc.drivers = std::move(drivers);
  animation_inputs_only(doc);
  for (CustomChannel &c : doc.simulation.custom_channels) {
    c.synced = 0.0f;
  }
  for (const auto &[path, field] :
       {std::pair{"gravity", &Document::gravity}, std::pair{"wind", &Document::wind},
        std::pair{"wind_direction", &Document::wind_direction}, std::pair{"wind_gusts", &Document::wind_gusts},
        std::pair{"wind_gust_speed", &Document::wind_gust_speed},
        std::pair{"wind_turbulence", &Document::wind_turbulence}})
  {
    for (const CustomChannel &c : doc.simulation.custom_channels) {
      if (c.path == path) {
        doc.*field = c.value;
      }
    }
  }
  doc.camera.selected = false;
  each(each, doc.layers, [](Layer &l) {
    l.selected = l.expanded = false;
    l.active_bone = l.active_collection = 0;
    l.switch_missing.clear();
    l.switch_shown = 0;
    l.switch_rig = 0.0f;
    l.switch_rig_set = l.switched_out = l.edit_out = false;
    l.frame_action = 0.0f;
    l.frame_action_set = false;
    for (Bone &b : l.bones) {
      b.selected = b.select_head = b.select_tail = b.outer_carried = false;
      b.outer_setup = b.outer_carry = b.outer_kept = b.outer_flip = Transform2D();
      b.outer_stretch = 1.0f;
      b.outer_still.reset();
      b.outer_length = 0.0f;
      b.outer_keyed.clear();
    }
    if (l.is_reference()) {
      /* (Made again each frame from its original's, with its own changes.) */
      l.drawing = {};
      ReferenceSettings &r = l.reference;
      r.built = false;
      r.built_ids.clear();
      r.built_pos.clear();
      r.built_radius.clear();
      r.built_point_opacity.clear();
      r.built_weights.clear();
      r.built_shapes.clear();
      r.built_curves.clear();
      r.built_position = r.built_scale = r.built_shear = {};
      r.built_rotation = 0.0f;
      r.built_opacity = 1.0f;
    }
    l.drawing.active_point = 0;
    l.drawing.active_group = 0;
    for (MeshPoint &p : l.drawing.points) {
      p.selected = false;
    }
    for (Curve &c : l.drawing.curves) {
      for (CurvePoint &p : c.points) {
        p.select_in = p.select_out = p.edge_deselected = false;
      }
    }
  });
}

/* Whether two such are the same, their picked keys apart. */
bool inputs_same(const Document &a, const Document &b)
{
  if (a == b) {
    return true;
  }
  Document x = a, y = b;
  for (Document *d : {&x, &y}) {
    std::vector<Layer *> all = {&d->simulation, &d->camera};
    for (const Layer *l : document_layers_flat(*d)) {
      all.push_back(const_cast<Layer *>(l));
    }
    layers_deselect_keys(all);
  }
  return x == y;
}

/* The frames such springs were simulated through, with what they were worked out from. */
struct FrameRun {
  /* The documents last found to be the same (never read: where a drag finds its own). */
  std::set<const Document *> docs;
  Document from;
  bool stepped_preview = false;
  std::vector<uint64_t> rigs;
  /* The copy the frames are worked out on. */
  std::unique_ptr<Document> work;
  /* Frame simulation_start + k, by bone layer id, then bone id. */
  std::vector<std::map<uint64_t, std::map<uint64_t, Motion>>> frames;
};
/* The last used first: the document's and a copy's of it (a motion path's, holding some of it still). */
constexpr size_t RUNS_KEPT = 2;
std::vector<FrameRun> g_runs;
thread_local std::vector<FrameRun> *t_runs = nullptr;

std::vector<FrameRun> &runs()
{
  return t_runs ? *t_runs : g_runs;
}

/* The bones of `doc` where the frame has them, for springs to swing from: hung from the bone layers around them,
 * following their points and kept in their shapes, the springs worked out so far included. */
void bones_place(Document &doc)
{
  bone_outer_parents_update(doc);
  follow_points_update(doc);
  shape_limits_update(doc);
  bones_settle(doc);
}

/* `rigs` (each after those it goes by, `behind`) stepped on to `frame`, which `doc` is worked out on. */
std::map<uint64_t, std::map<uint64_t, Motion>> frame_step(
    Document &doc, int frame, const std::vector<uint64_t> &rigs, const std::map<uint64_t, std::set<uint64_t>> &behind,
    const std::map<uint64_t, std::map<uint64_t, Motion>> *before)
{
  std::map<uint64_t, std::map<uint64_t, Motion>> now;
  bones_place(doc);
  std::set<uint64_t> stepped;
  for (const uint64_t id : rigs) {
    Layer *rig = layer_find(doc, id);
    if (!rig) {
      continue;
    }
    const std::set<uint64_t> &under = behind.at(id);
    if (std::any_of(stepped.begin(), stepped.end(), [&](uint64_t s) { return under.count(s) != 0; })) {
      bones_place(doc);
      stepped.clear();
    }
    const std::map<uint64_t, Motion> *was = nullptr;
    if (before) {
      const auto it = before->find(id);
      was = it == before->end() ? nullptr : &it->second;
    }
    std::map<uint64_t, BoneDynamicsState> states;
    now[id] = advance(doc, *rig, frame, true, was, states);
    rig->dynamics_now = std::move(states);
    stepped.insert(id);
  }
  return now;
}

/* The springs of `rigs`, bone layers whose bones more than keys move, on `doc`'s frame. */
void simulate_frames(Document &doc, const Tree &tree, const std::vector<uint64_t> &rigs)
{
  OANIM_PROFILE("dynamics_frames");
  const int frame = doc.frame_current, start = std::max(1, doc.simulation_start);
  if (frame < start) {
    return;
  }
  /* Each after the ones that have a say in where its bones are (one hung from, or following, another's springs). */
  std::map<uint64_t, std::set<uint64_t>> behind;
  for (const uint64_t id : rigs) {
    behind[id] = layers_behind(doc, tree, {id});
  }
  std::vector<uint64_t> order;
  std::set<uint64_t> visited;
  const auto visit = [&](auto &&self, uint64_t id) -> void {
    if (!visited.insert(id).second) {
      return;
    }
    for (const uint64_t other : rigs) {
      if (other != id && behind[id].count(other)) {
        self(self, other);
      }
    }
    order.push_back(id);
  };
  for (const uint64_t id : rigs) {
    visit(visit, id);
  }
  std::set<uint64_t> kept;
  for (const auto &[id, layers] : behind) {
    kept.insert(layers.begin(), layers.end());
  }
  /* What was simulated from the same (dragging, from as it was when the drag began: simulation_of; a copy's made in the
   * drag from the last used). */
  auto run = runs().end();
  if (cache_held()) {
    const auto fits = [&](const FrameRun &r) {
      return r.rigs == order && r.from.simulation_start == doc.simulation_start;
    };
    run = std::find_if(runs().begin(), runs().end(),
                       [&](const FrameRun &r) { return r.docs.count(&doc) != 0 && fits(r); });
    if (run == runs().end()) {
      run = std::find_if(runs().begin(), runs().end(), fits);
    }
  }
  const bool held = run != runs().end();
  if (!held) {
    Document from = document_behind(doc, kept);
    document_inputs(from);
    run = std::find_if(runs().begin(), runs().end(), [&](const FrameRun &r) {
      return r.rigs == order && r.stepped_preview == stepped_preview() && inputs_same(r.from, from);
    });
    if (run == runs().end()) {
      if (runs().size() >= RUNS_KEPT) {
        runs().pop_back();
      }
      FrameRun made;
      made.stepped_preview = stepped_preview();
      made.rigs = order;
      runs().push_back(std::move(made));
      run = runs().end() - 1;
    }
    /* (As it is now, keys picked since and all, so the next look finds it the same at once.) */
    run->from = std::move(from);
    for (FrameRun &r : runs()) {
      r.docs.erase(&doc);
    }
    if (run->docs.size() > 16) {
      run->docs.clear();
    }
    run->docs.insert(&doc);
  }
  std::rotate(runs().begin(), run, run + 1);
  FrameRun &sim = runs().front();
  /* As far as the end frame, as simulate() goes. */
  const int upto = std::min(frame, std::max(start, doc.frame_end));
  if (held && int(sim.frames.size()) < upto - start) {
    /* Frames played on to in a drag are simulated from what it has changed so far. */
    sim.work = nullptr;
  }
  while (int(sim.frames.size()) < upto - start) {
    const int f = start + int(sim.frames.size());
    if (!sim.work) {
      sim.work = std::make_unique<Document>(document_behind(doc, kept));
    }
    Document &work = *sim.work;
    work.frame_current = f;
    {
      const AnimationValuesOnly values;
      animation_evaluate(work, f);
    }
    for (const Layer *flat : document_layers_flat(work)) {
      if (!flat->is_bone_layer()) {
        continue;
      }
      Layer &rig = *const_cast<Layer *>(flat);
      rig.pose_frame = f;
      rig.dynamics_now.clear();
      /* The other springs go by their keys, simulated already. */
      const Layer *shown = tree.find(rig.id);
      if (shown && has_dynamics(*shown) && behind.count(rig.id) == 0) {
        rig.dynamics_now = states_at(doc, *shown, f);
      }
    }
    sim.frames.push_back(frame_step(work, f, order, behind, sim.frames.empty() ? nullptr : &sim.frames.back()));
  }
  const int before = upto - start - 1;
  std::map<uint64_t, std::map<uint64_t, Motion>> shown =
      frame_step(doc, frame, order, behind, before >= 0 ? &sim.frames[size_t(before)] : nullptr);
  for (auto &[id, motion] : shown) {
    /* (Where live dynamics start from.) */
    simulations()[id].shown = std::move(motion);
  }
}

/* --- Live dynamics -------------------------------------------------------------------------- */

/* What the bones aim at right now (their values and the bone layer's place): live dynamics run
 * while it changes. */
uint64_t aim_signature(const Document &doc, const Layer &armature)
{
  Hash h;
  for (const Bone &b : armature.bones) {
    h.value(b.position);
    h.value(b.angle);
    h.value(b.scale);
    h.value(b.outer_pose);
  }
  std::vector<const Layer *> path;
  layer_path(doc.layers, armature.id, path);
  for (const Layer *l : path) {
    h.value(l->position);
    h.value(l->rotation);
    h.value(l->scale);
  }
  return h.h;
}

/* A bone layer's live simulation: started when its aim changes on a frame and run in real time
 * for as long as that frame is shown; scrubbing (or playing) goes back to the frames' own results. */
struct Live {
  int frame = -1;
  uint64_t aim = 0;
  bool running = false;
  float clock = 0.0f;
  std::map<uint64_t, Motion> motion;
};
std::map<uint64_t, Live> g_live;

}  // namespace

float2 bone_actions_move_at(const Document &doc, const Layer &owner, size_t i, int frame)
{
  std::vector<Bone> bones = owner.bones;
  for (Bone &b : bones) {
    b.position = bone_position_at(b, frame, true);
    b.angle = bone_angle_at(b, frame, true);
    b.scale = at_frame(b.scale_keys, b.scale, frame);
  }
  const float2 keyed = bone_transform_from_position(owner.bones[i], bones[i].position);
  actions_added_at(doc, path_of(doc, owner), frame, &bones, nullptr, false);
  return bone_transform_from_position(owner.bones[i], bones[i].position) - keyed;
}

void dynamics_live_tick(Document &doc, double seconds, bool allowed)
{
  OANIM_PROFILE("dynamics_live_tick");
  const int frame = doc.frame_current;
  for (const Layer *flat : document_layers_flat(doc)) {
    if (!flat->is_bone_layer()) {
      continue;
    }
    Layer &armature = *layer_find(doc, flat->id);
    Live &live = g_live[armature.id];
    const uint64_t aim = aim_signature(doc, armature);
    if (!allowed || frame == 0 || armature.dynamics_now.empty() || live.frame != frame) {
      /* A new frame (or none to run on): nothing live, until the aim changes here. */
      live = Live();
      live.frame = frame;
      live.aim = aim;
      if (const auto sim = simulations().find(armature.id); sim != simulations().end() && allowed && frame != 0) {
        live.motion = sim->second.shown;
      }
      continue;
    }
    if (aim != live.aim) {
      /* Starting: from the bones as they were shown just before the change (the frame's result now
       * may already be another, an unkeyed change applying to every frame). */
      if (!live.running && !live.motion.empty()) {
        live.running = true;
      }
      live.aim = aim;
    }
    if (!live.running) {
      /* Quiet: keep what is shown, to start from. */
      if (const auto sim = simulations().find(armature.id); sim != simulations().end()) {
        live.motion = sim->second.shown;
      }
      continue;
    }
    /* In real time, capped so a hitch doesn't throw the bones. */
    const float dt = float(std::clamp(seconds, 0.0, 0.05));
    live.clock += dt;
    std::map<uint64_t, BoneDynamicsState> states;
    g_step_seconds = std::max(dt, 1e-4f);
    g_live_clock = live.clock;
    live.motion = advance(doc, armature, frame, true, &live.motion, states);
    g_step_seconds = 0.0f;
    g_live_clock = 0.0f;
    for (const auto &[id, state] : states) {
      armature.dynamics_now[id] = state;
    }
  }
}

void dynamics_live_quiet(Document &doc, uint64_t armature_id)
{
  Layer *armature = layer_find(doc, armature_id);
  if (!armature) {
    return;
  }
  Live &live = g_live[armature_id];
  live = Live();
  live.frame = doc.frame_current;
  live.aim = aim_signature(doc, *armature);
  if (const auto sim = simulations().find(armature_id); sim != simulations().end()) {
    live.motion = sim->second.shown;
  }
}

bool dynamics_live_running()
{
  for (const auto &[id, live] : g_live) {
    if (live.running) {
      return true;
    }
  }
  return false;
}

void dynamics_use_own_gravity(const Document &doc, BoneConstraint &c, bool on)
{
  if (on && !c.own_gravity_set) {
    c.gravity = doc.gravity;
    c.own_gravity_set = true;
  }
  c.own_gravity = on;
}

void dynamics_use_own_wind(const Document &doc, BoneConstraint &c, bool on)
{
  if (on && !c.own_wind_set) {
    c.wind = doc.wind;
    c.wind_direction = doc.wind_direction;
    c.wind_gusts = doc.wind_gusts;
    c.wind_gust_speed = doc.wind_gust_speed;
    c.wind_turbulence = doc.wind_turbulence;
    c.own_wind_set = true;
  }
  c.own_wind = on;
}

void dynamics_hold_cache(bool hold)
{
  g_hold_cache = hold;
}

void dynamics_clear_cache()
{
  simulations().clear();
  runs().clear();
  g_live.clear();
}

struct DynamicsApart::Kept {
  std::map<uint64_t, Simulation> simulations;
  std::vector<FrameRun> runs;
};

DynamicsApart::DynamicsApart() : kept_(std::make_unique<Kept>()) {}
DynamicsApart::~DynamicsApart() = default;

DynamicsApart::Use::Use(DynamicsApart &apart) : simulations_(t_simulations), runs_(t_runs)
{
  t_simulations = &apart.kept_->simulations;
  t_runs = &apart.kept_->runs;
}

DynamicsApart::Use::~Use()
{
  t_simulations = static_cast<std::map<uint64_t, Simulation> *>(simulations_);
  t_runs = static_cast<std::vector<FrameRun> *>(runs_);
}

bool dynamics_in(const Document &doc)
{
  for (const Layer *flat : document_layers_flat(doc)) {
    if (flat->is_bone_layer() && has_dynamics(*flat)) {
      return true;
    }
  }
  return false;
}

uint64_t bones_placed_from(const Document &doc)
{
  uint64_t h = 0xcbf29ce484222325ull;
  const auto mix = [&](float v) {
    h = (h ^ uint64_t(std::isfinite(v) ? std::llround(double(v) * 1e6) : 0)) * 0x100000001b3ull;
  };
  const auto mix2 = [&](float2 v) {
    mix(v.x);
    mix(v.y);
  };
  const auto mix_t = [&](const Transform2D &t) {
    for (const float v : {t.a, t.b, t.c, t.d, t.tx, t.ty}) {
      mix(v);
    }
  };
  for (const Layer *flat : document_layers_flat(doc)) {
    if (!flat->is_bone_layer()) {
      continue;
    }
    for (const Bone &b : flat->bones) {
      if (b.outer_bone != 0) {
        mix_t(b.outer_pose);
      }
      for (const BoneConstraint &c : b.constraints) {
        for (const float2 p : c.shape_region) {
          mix2(p);
        }
        for (const float2 p : c.shape_footprint) {
          mix2(p);
        }
        mix2(c.look_reach);
        mix2(c.follow_now);
        mix2(c.follow_offset);
        mix(c.follow_turn);
        mix(c.follow_stretch);
        mix_t(c.follow_shape);
      }
    }
  }
  return h;
}

void bones_settle(Document &doc)
{
  if (doc.frame_current == 0) {
    return;
  }
  /* What is measured from the drawings, the bones it is measured for and what the followers read. */
  std::set<uint64_t> measured;
  std::vector<std::pair<uint64_t, uint64_t>> kept;
  std::set<uint64_t> read;
  const std::vector<const Layer *> layers = document_layers_flat(doc);
  for (const Layer *l : layers) {
    for (const Bone &b : l->bones) {
      for (const BoneConstraint &c : b.constraints) {
        if (kept_in_shape(c)) {
          measured.insert(l->id);
          kept.push_back({l->id, b.id});
        }
        else if (c.type == BoneConstraintType::FollowPoint && c.enabled && c.follow_layer != 0) {
          measured.insert(l->id);
          read.insert(c.follow_layer);
        }
      }
    }
  }
  if (measured.empty()) {
    return;
  }
  const bool hung = std::any_of(layers.begin(), layers.end(), [&](const Layer *l) {
    return std::any_of(l->bones.begin(), l->bones.end(),
                       [&](const Bone &b) { return b.outer_bone != 0 && measured.count(b.outer_layer) != 0; });
  });
  /* A point followed on a drawing that a bone kept in a shape moves: read before that one was put in it. (With bones hung
   * from such ones what moves a drawing isn't told from its own bone layer alone.) */
  const bool follows_kept =
      !kept.empty() && (hung ? !read.empty() : std::any_of(read.begin(), read.end(), [&](uint64_t id) {
        const Layer *drawing = layer_find(std::as_const(doc), id);
        return drawing && std::any_of(kept.begin(), kept.end(), [&](const auto &k) {
                 return layer_moved_by_bone(doc, *drawing, k.first, k.second);
               });
      }));
  if (!hung && !follows_kept) {
    return;
  }
  OANIM_PROFILE("bones_settle");
  /* Each round reaches one bone group (or drawing) further; one that goes round in a circle may never settle. */
  constexpr int ROUNDS = 8;
  for (int round = 0; round < ROUNDS; round++) {
    const uint64_t before = bones_placed_from(doc);
    if (hung) {
      bone_outer_parents_update(doc);
      if (!(follows_kept && round == 0) && bones_placed_from(doc) == before) {
        break;
      }
    }
    follow_points_update(doc);
    shape_limits_update(doc);
    if (bones_placed_from(doc) == before) {
      break;
    }
  }
}

void dynamics_update(Document &doc)
{
  OANIM_PROFILE("dynamics_update");
  const int frame = doc.frame_current;
  const std::vector<const Layer *> layers = document_layers_flat(doc);
  /* With no driver, no Follow Point and nothing kept in a shape (most documents) every bone goes by its keys. */
  std::optional<Tree> tree;
  std::vector<uint64_t> by_frame;
  if (!doc.drivers.empty() || std::any_of(layers.begin(), layers.end(), [](const Layer *l) {
        return std::any_of(l->bones.begin(), l->bones.end(), [](const Bone &b) {
          return follows_point(b) || std::any_of(b.constraints.begin(), b.constraints.end(), kept_in_shape);
        });
      }))
  {
    tree.emplace(doc);
  }
  const auto hangs_from = [](const Layer &rig, const std::set<uint64_t> &from) {
    return !from.empty() && std::any_of(rig.bones.begin(), rig.bones.end(), [&](const Bone &b) {
      return b.outer_bone != 0 && from.count(b.outer_layer) != 0;
    });
  };
  /* The bone layers whose springs are elsewhere than what hangs from them was last hung by (they swung on, or stopped,
   * before the frame they start on), with those hung from one, springs of their own or not: a group further in goes by
   * them too. */
  std::set<uint64_t> swung;
  for (const Layer *flat : layers) {
    if (!flat->is_bone_layer()) {
      continue;
    }
    Layer &armature = *layer_find(doc, flat->id);
    armature.pose_frame = frame;
    if (!armature.dynamics_now.empty() || hangs_from(armature, swung)) {
      swung.insert(armature.id);
    }
    armature.dynamics_now.clear();
    /* (None on frame 0, at rest or posed: they start from there.) */
    if (frame_number(frame) == 0 || doc.springs_still || !has_dynamics(armature)) {
      continue;
    }
    if (tree && moved_by_frame(doc, *tree, armature)) {
      by_frame.push_back(armature.id);
      continue;
    }
    /* (Its bones hung, through any groups between, from a springy one: from where that one has just swung to.) */
    if (hangs_from(armature, swung)) {
      bone_outer_parents_update(doc);
      swung.clear();
    }
    std::map<uint64_t, BoneDynamicsState> states;
    if (simulate(doc, armature, frame, states)) {
      armature.dynamics_now = std::move(states);
      swung.insert(armature.id);
    }
  }
  if (!by_frame.empty()) {
    simulate_frames(doc, *tree, by_frame);
    swung.insert(by_frame.begin(), by_frame.end());
  }
  /* What hangs from a bone these swing goes where it has swung to: a bone layer with no springs of its own isn't looked
   * at above, and simulate_frames hangs them from where the bones were before its last springs. */
  if (std::any_of(layers.begin(), layers.end(), [&](const Layer *l) { return hangs_from(*l, swung); })) {
    bone_outer_parents_update(doc);
  }
}

/* `ch`, just keyed from frame `start` on, playing what it did on the frames before (`was`: frames 1 up to it) and not a
 * way into its first key there: waiting for that key, where it stayed put, else with keys on those frames. */
template<typename T> static void frames_before_kept(Channel<T> &ch, int start, const std::vector<T> &was)
{
  const auto off = [&](int f) {
    const T d = ch.evaluate(f) - was[size_t(f - 1)];
    if constexpr (std::is_same_v<T, float2>) {
      return length(d) > 1e-5f;
    }
    else {
      return std::abs(d) > 1e-5f;
    }
  };
  std::vector<int> changed;
  const auto look = [&]() {
    changed.clear();
    for (int f = 1; f < start; f++) {
      if (off(f)) {
        changed.push_back(f);
      }
    }
    return !changed.empty();
  };
  if (!look()) {
    return;
  }
  if (Key<T> *first = ch.key_at(start)) {
    first->interp = Interp::Step;
  }
  /* (Again: a key takes part in the way into the ones beside it.) */
  for (int round = 0; round < start && look(); round++) {
    for (const int f : changed) {
      ch.set_key(f, was[size_t(f - 1)]);
    }
  }
}

/* How many frames `ch` plays over and over past frame `end`, from a Cycle key on it or before; 0 for no loop there. */
template<typename T> static int loop_after(const Channel<T> &ch, int end)
{
  const auto next = std::upper_bound(ch.keys.begin(), ch.keys.end(), end, [](int f, const Key<T> &k) { return f < k.frame; });
  if (next == ch.keys.begin() || std::prev(next)->interp != Interp::Cycle || (next != ch.keys.end() && next->frame == end + 1)) {
    return 0;
  }
  return std::clamp(std::prev(next)->frame - cycle_start(ch, *std::prev(next)), 0, end);
}

/* `ch`, just keyed on each frame up to `end` where it looped, playing its last `round` frames over from there on. The key
 * is on the frame after: a Cycle's own frame shows the one it starts over from, and `end` is to show its own. */
template<typename T> static void loop_goes_on(Channel<T> &ch, int end, int round)
{
  Key<T> &key = ch.set_key(end + 1, ch.evaluate(end + 1 - round));
  key_settings_apply(key, KeySettings());
  key.interp = Interp::Cycle;
  key.cycle_back = round;
}

/* Whether the springs of `rig` have something to swing from in timeline `name` ("": the mainline), one not being edited:
 * keys there on its bones or on what carries it, gravity or wind, or bones moved by more than keys. */
static bool springs_move_in(const Document &doc, const Layer &rig, const std::string &name)
{
  const auto keyed = [&](const auto &...ch) {
    return ((ch.actions.contains(name) &&
             std::any_of(ch.actions.at(name).begin(), ch.actions.at(name).end(), [](const auto &k) { return k.frame > 0; })) ||
            ...);
  };
  /* (The layers carrying them, and the bone layers whose own bones were looked at: one is around the other.) */
  std::set<const Layer *> seen, rigs;
  const auto carried = [&](auto &&self, const Layer *layer) -> bool {
    std::vector<const Layer *> path;
    if (!layer || !rigs.insert(layer).second || !layer_path(doc.layers, layer->id, path)) {
      return false;
    }
    for (const Layer *l : path) {
      if (!seen.insert(l).second) {
        continue;
      }
      if (keyed(l->position_keys, l->rotation_keys, l->scale_keys, l->shear_keys)) {
        return true;
      }
      /* (One around it whose actions can move its bones.) */
      if (l != layer && l->is_bone_layer() && !l->actions.empty() && self(self, l)) {
        return true;
      }
    }
    for (const Bone &b : layer->bones) {
      if (keyed(b.position_keys, b.angle_keys, b.scale_keys) ||
          (b.outer_bone != 0 && self(self, layer_find(doc, b.outer_layer))))
      {
        return true;
      }
    }
    return false;
  };
  if (carried(carried, &rig) || moved_by_frame(doc, Tree(doc), rig)) {
    return true;
  }
  const auto scene = [&](const char *path, float plain) {
    return plain != 0.0f || std::any_of(doc.simulation.custom_channels.begin(), doc.simulation.custom_channels.end(),
                                        [&](const CustomChannel &c) { return c.path == path && c.keys.animated(); });
  };
  return std::any_of(rig.bones.begin(), rig.bones.end(), [&](const Bone &b) {
    const BoneConstraint *c = dynamics_of(b);
    return c && ((c->own_gravity ? c->gravity != 0.0f || c->gravity_keys.animated() : scene("gravity", doc.gravity)) ||
                 (c->own_wind ? c->wind != 0.0f || c->wind_keys.animated() : scene("wind", doc.wind)));
  });
}

/* The timelines other than the one being edited whose springs a bake of `rig` stops. Not an action a bone plays: what it
 * adds is in what the mainline shows, springs and all. */
static void bake_stops_in(Document &doc, const Layer &rig, std::vector<std::string> &r_names)
{
  const auto add = [&](const std::string &name) {
    if (std::find(r_names.begin(), r_names.end(), name) == r_names.end() && springs_move_in(doc, rig, name)) {
      r_names.push_back(name);
    }
  };
  if (!doc.action.empty()) {
    add("");
  }
  for (const Layer *owner : action_owners(doc, rig.id)) {
    for (const std::string &name : owner->actions) {
      if (!(owner->id == doc.action_layer && name == doc.action) && !action_bone_of(*owner, name) &&
          !bone_drive_of_action(*owner, name) && !bone_fix_find(*owner, name))
      {
        add(name);
      }
    }
  }
}

/* The bones a bake leaves their springs, by bone layer and id. */
using BakeKept = std::set<std::pair<uint64_t, uint64_t>>;

/* The chain IK End or Base `c` of bone `i` turns between its keys: pinned, or with a shaped path. Empty with neither. */
static std::vector<size_t> ik_chain_held(const Layer &rig, size_t i, const BoneConstraint &c)
{
  bool holds = c.pin != IK_PIN_NONE || c.pin_keys.animated();
  for (size_t k = 1; k < c.path_keys.keys.size() && !holds; k++) {
    holds = c.type == BoneConstraintType::IKEnd && ik_fk_stretch_shaped(c.path_keys, c.path_keys.keys[k - 1].frame, c.path_keys.keys[k].frame);
  }
  return holds ? armature_ik_chain(rig, i, c.type) : std::vector<size_t>();
}

/* What a bake of `rig` keys besides the bones with springs, by bone layer: a pinned IK End or Base (or one with a shaped path)
 * turns its chain between that's keys, and a spring in it, baked, keys it on every frame. Those would then show by their own
 * values, so the chain's other bones, and those Keep Angle turns back, take what IK gave them. So does a chain keyed on a frame
 * baked that hangs from one with a spring, however far up: its path runs from where its keys and those of what it hangs from
 * have it, and those now have the swing in them. `only`: the one bone layer baked, or null for them all; `start`: from this frame. */
static void bake_chains_in(const Document &doc, const Layer &rig, const Layer *only, int start, const BakeKept &kept,
                           std::map<uint64_t, std::set<size_t>> &r_bones)
{
  const auto baked = [&](const Layer &layer, const Bone &b) {
    return dynamics_of(b) && (!only || layer.id == only->id) && !kept.contains({layer.id, b.id});
  };
  const auto hangs_from_baked = [&](size_t i) {
    const Layer *layer = &rig;
    const Bone *b = &rig.bones[i];
    for (int depth = 0; layer && b && depth < 256; depth++) {
      if (b->parent == 0 && b->outer_bone != 0) {
        layer = layer_find(doc, b->outer_layer);
        b = layer ? bone_find(*layer, b->outer_bone) : nullptr;
      }
      else {
        b = bone_find(*layer, b->parent);
      }
      if (b && baked(*layer, *b)) {
        return true;
      }
    }
    return false;
  };
  for (size_t i = 0; i < rig.bones.size(); i++) {
    for (const BoneConstraint &c : rig.bones[i].constraints) {
      if ((c.type != BoneConstraintType::IKEnd && c.type != BoneConstraintType::IKBase) || !c.enabled) {
        continue;
      }
      const std::vector<size_t> chain = ik_chain_held(rig, i, c);
      const auto keyed_from = [&](const auto &ch) {
        return std::any_of(ch.keys.begin(), ch.keys.end(), [&](const auto &k) { return k.frame >= start; });
      };
      if (std::none_of(chain.begin(), chain.end(), [&](size_t j) { return baked(rig, rig.bones[j]); })) {
        const bool keyed = keyed_from(c.pin_keys) || keyed_from(c.path_keys) || std::any_of(chain.begin(), chain.end(), [&](size_t j) {
          const Bone &b = rig.bones[j];
          return keyed_from(b.angle_keys) || keyed_from(b.position_keys) || keyed_from(b.scale_keys);
        });
        /* (Springs of its own that aren't baked now would swing it once more on top.) */
        if (chain.empty() || !keyed || !hangs_from_baked(chain.back()) ||
            std::any_of(chain.begin(), chain.end(), [&](size_t j) { return dynamics_of(rig.bones[j]); }))
        {
          continue;
        }
      }
      r_bones[rig.id].insert(chain.begin(), chain.end());
      for (const auto &[layer, j] : c.type == BoneConstraintType::IKEnd ? armature_ik_kept_bones(doc, rig, i) :
                                                                          std::vector<std::pair<uint64_t, size_t>>())
      {
        r_bones[layer].insert(j);
      }
    }
  }
}

/* A bake that leaves the bones in `kept` their springs. Into `r_driven` go those baked for nothing: a driver sets what was keyed. */
static int dynamics_bake_but(Document &doc, Layer *only, const BakeKept &kept, DynamicsBakeNotes *r_notes, BakeKept &r_driven)
{
  struct Baked {
    Layer *armature;
    uint64_t bone;
    int frame;
    float angle;
    float2 position;
    float scale;
    bool angle_on, position_on, scale_on;
    /* A controller's: its knob's keys themselves (a position in its box, a turn). */
    bool knob = false;
    /* What the action bone actions add there, which goes on being added. */
    float2 added_move{0.0f, 0.0f};
    float added_turn = 0.0f, added_length = 0.0f;
    /* The way it points and where its head is, in the bone layer. */
    float shown_angle = 0.0f;
    float2 shown_head{0.0f, 0.0f};
    /* The width its own keys give it, which stays (Dynamics stretch the length). */
    float width = 1.0f;
  };
  std::vector<Baked> baked;
  const int keep = doc.frame_current;
  const int start = std::max(1, doc.simulation_start);
  std::map<uint64_t, std::set<size_t>> chained;
  for (const Layer *flat : document_layers_flat(doc)) {
    if (flat->is_bone_layer()) {
      bake_chains_in(doc, *flat, only, start, kept, chained);
    }
  }
  const auto in_chain = [&](const Layer &rig, size_t i) {
    const auto it = chained.find(rig.id);
    return it != chained.end() && it->second.contains(i) && !kept.contains({rig.id, rig.bones[i].id});
  };
  /* Work every frame out first: keys set while baking would change what later frames aim at. (A chain's from the first: the
   * keys on the frames before the springs start have it show by its own values there too.) */
  for (int f = chained.empty() ? start : 1; f <= doc.frame_end; f++) {
    /* The frame from its keys (dynamics work from the bones as shown), and its drivers, which go by the frame shown. */
    doc.frame_current = f;
    animation_evaluate(doc, f);
    for (const Layer *flat : document_layers_flat(doc)) {
      if (!flat->is_bone_layer() || (only && flat->id != only->id && !chained.contains(flat->id))) {
        continue;
      }
      Layer &armature = *layer_find(doc, flat->id);
      const bool springs = f >= start && (!only || flat->id == only->id);
      if ((!springs || armature.dynamics_now.empty()) && !chained.contains(armature.id)) {
        continue;
      }
      Layer at = Layer();
      at.type = armature.type;
      at.pose_frame = f;
      at.bones = armature.bones;
      at.dynamics_now = armature.dynamics_now;
      for (Bone &b : at.bones) {
        b.position = bone_position_at(b, f, true);
        b.angle = bone_angle_at(b, f, true);
        b.scale = at_frame(b.scale_keys, b.scale, f);
      }
      const std::vector<Bone> keyed = at.bones;
      actions_added_at(doc, path_of(doc, armature), f, &at.bones, nullptr);
      for (size_t i = 0; i < at.bones.size(); i++) {
        bone_added_then(at.bones[i], keyed[i], armature.bones[i]);
      }
      /* A driven bone is where its driver has it, not its keys: what hangs from it moves from there. */
      Layer shown = at;
      for (size_t i = 0; i < shown.bones.size() && !doc.drivers.empty(); i++) {
        shown.bones[i].position = armature.bones[i].position;
        shown.bones[i].angle = armature.bones[i].angle;
        shown.bones[i].scale = armature.bones[i].scale;
      }
      const std::vector<BonePose> poses = armature_pose(shown, false);
      for (size_t i = 0; i < at.bones.size(); i++) {
        const Bone &b = at.bones[i];
        const auto it = armature.dynamics_now.find(b.id);
        const bool swings = springs && it != armature.dynamics_now.end() && !kept.contains({armature.id, b.id});
        if (!swings && !in_chain(armature, i)) {
          continue;
        }
        BoneDynamicsState d;
        if (swings) {
          d = it->second;
        }
        d.angle_on = d.angle_on || in_chain(armature, i);
        if (bone_is_controller(b)) {
          /* Its knob is what the springs move, pulled as its constraints pull it, the box staying: its keys take
           * that pull and turn (what the springs add to where its keys and other constraints have it). */
          Layer still = shown;
          still.dynamics_now.erase(b.id);
          const std::vector<BonePose> without = armature_pose(still, false);
          const float2 pull = poses[i].knob_pull - without[i].knob_pull;
          const float turn = wrap_pi(pose_angle(poses[i].knob) - pose_angle(without[i].knob));
          baked.push_back({&armature, b.id, f, b.angle - b.setup_angle + turn,
                           controller_transform_of(b, controller_knob(b) + b.controller_frames_to_keys.apply_vector(pull)),
                           d.scale, d.angle_on,
                           d.position_on, false, true});
          continue;
        }
        const BonePose *parent = bone_pose_find(poses, b.parent);
        const Transform2D local = bone_axes_inverse(shown, b, parent, false) * poses[i].pose;
        /* Flipped along its length it runs the other way from the way its angle points. */
        const float turned = pose_angle(local) + ((d.scale_on ? d.scale : b.scale.y) < 0.0f ? 3.14159265f : 0.0f);
        baked.push_back({&armature, b.id, f, turned, poses[i].seat.inverted().apply(poses[i].head), d.scale, d.angle_on,
                         d.position_on, d.scale_on});
        baked.back().shown_angle = pose_angle(poses[i].pose);
        baked.back().shown_head = poses[i].head;
        baked.back().width = keyed[i].scale.x;
        baked.back().added_turn = b.angle - keyed[i].angle;
        baked.back().added_length = b.scale.y - keyed[i].scale.y;
        baked.back().added_move = bone_transform_from_position(b, b.position) -
                                  bone_transform_from_position(keyed[i], keyed[i].position);
      }
    }
  }
  int count = 0;
  /* What each channel plays on the frames before the start, to hold it to once all is baked. */
  std::vector<std::function<void()>> before;
  /* And the loops among them, to go on after the last frame baked. */
  std::vector<std::function<void()>> after;
  std::set<const void *> looked;
  for (const Baked &k : baked) {
    Bone *bone = bone_find(*k.armature, k.bone);
    if (!bone) {
      continue;
    }
    const bool from_first = in_chain(*k.armature, size_t(bone - k.armature->bones.data()));
    const auto key = [&](auto channel, const auto &value, const auto &plain) {
      auto &ch = bone->*channel;
      if (k.frame == start && start > 1 && !(from_first && std::is_same_v<decltype(channel), Channel<float> Bone::*>)) {
        std::vector<std::decay_t<decltype(ch.evaluate(0))>> was;
        for (int f = 1; f < start; f++) {
          was.push_back(ch.animated() ? ch.evaluate(f) : plain - ch.from_action_bones);
        }
        before.push_back([rig = k.armature, id = k.bone, channel, start, was = std::move(was)]() {
          if (Bone *b = bone_find(*rig, id)) {
            frames_before_kept(b->*channel, start, was);
          }
        });
      }
      if (looked.insert(&ch).second) {
        if (const int round = loop_after(ch, doc.frame_end); round > 0) {
          after.push_back([rig = k.armature, id = k.bone, channel, round, end = doc.frame_end]() {
            if (Bone *b = bone_find(*rig, id)) {
              loop_goes_on(b->*channel, end, round);
            }
          });
        }
      }
      if (!ch.animated()) {
        ch.set_key(0, plain - ch.from_action_bones);
      }
      auto &made = ch.set_key(k.frame, value);
      if (made.interp == Interp::Cycle) {
        /* What shows on a Cycle key's own frame is where it starts over from, not its value. */
        key_settings_apply(made, KeySettings());
      }
      count++;
    };
    if (k.knob) {
      if (k.angle_on) {
        key(&Bone::angle_keys, k.angle, bone->angle - bone->setup_angle);
      }
      if (k.position_on) {
        key(&Bone::position_keys, k.position, bone_transform_from_position(*bone, bone->position));
      }
      continue;
    }
    if (k.angle_on) {
      /* Whole turns are kept: the nearest angle to the keyed one. */
      /* Its keys hold its Angle and Transform: the change from the setup pose. */
      const float near = bone_angle_at(*bone, k.frame, true);
      const float turn = k.angle - k.added_turn;
      key(&Bone::angle_keys, near + wrap_pi(turn - near) - bone->setup_angle, bone->angle - bone->setup_angle);
    }
    if (k.position_on) {
      key(&Bone::position_keys, bone_transform_from_position(*bone, k.position) - k.added_move,
          bone_transform_from_position(*bone, bone->position));
    }
    if (k.scale_on) {
      key(&Bone::scale_keys, float2(k.width, k.scale - k.added_length), bone->scale);
    }
  }
  /* The keys now hold the motion: the springs stop (nothing baked, nothing changes: the bake is refused). In every
   * timeline, the constraint having one switch: which others go without is told. */
  for (const Layer *flat : document_layers_flat(doc)) {
    if (count == 0 || !flat->is_bone_layer() || (only && flat->id != only->id)) {
      continue;
    }
    if (r_notes && has_dynamics(*flat)) {
      bake_stops_in(doc, *flat, r_notes->stopped);
    }
    for (Bone &b : layer_find(doc, flat->id)->bones) {
      for (BoneConstraint &c : b.constraints) {
        if (c.type == BoneConstraintType::Dynamics && !kept.contains({flat->id, b.id})) {
          c.enabled = false;
        }
      }
    }
  }
  dynamics_clear_cache();
  /* Its other constraints go on shaping it, on top of keys that have what they did in them, as does the IK End of the
   * bone it hangs from, turning it back as the chain reaches (Keep Angle): a frame at a time, the keys take off what a
   * bone is out by until it stands where the springs had it. */
  const auto turned_back = [&](const Layer &rig, const Bone &bone) {
    if (bone.outer_bone != 0 && in_chain(rig, size_t(&bone - rig.bones.data()))) {
      return true;
    }
    return bone.parent != 0 && std::any_of(rig.bones.begin(), rig.bones.end(), [&](const Bone &at) {
      return std::any_of(at.constraints.begin(), at.constraints.end(), [&](const BoneConstraint &c) {
        return c.type == BoneConstraintType::IKEnd && c.enabled && c.keep_angle &&
               (c.ik_head ? at.parent : at.id) == bone.parent;
      });
    });
  };
  std::map<int, std::vector<const Baked *>> shaped;
  for (const Baked &k : baked) {
    const Bone *bone = bone_find(*k.armature, k.bone);
    if (bone && !k.knob && (k.angle_on || k.position_on) &&
        (turned_back(*k.armature, *bone) ||
         std::any_of(bone->constraints.begin(), bone->constraints.end(), [](const BoneConstraint &c) { return c.enabled; })))
    {
      shaped[k.frame].push_back(&k);
    }
  }
  std::set<std::string> differ;
  /* (A chain's frames before the start are among them: what it hangs from is to be on those as it was first.) */
  for (size_t i = 0; i < before.size() && !chained.empty(); i++) {
    before[i]();
  }
  for (const auto &[frame, bones] : shaped) {
    struct Was {
      float angle = 0.0f;
      float2 position;
    };
    std::vector<Was> was;
    for (const Baked *k : bones) {
      const Bone &bone = *bone_find(*k->armature, k->bone);
      was.push_back({k->angle_on ? bone.angle_keys.evaluate(frame) : 0.0f,
                     k->position_on ? bone.position_keys.evaluate(frame) : float2()});
    }
    doc.frame_current = frame;
    for (int round = 0;; round++) {
      animation_evaluate(doc, frame);
      const bool last = round == 16;
      bool out = false;
      std::map<const Layer *, std::vector<BonePose>> posed;
      for (size_t n = 0; n < bones.size(); n++) {
        const Baked &k = *bones[n];
        Bone &bone = *bone_find(*k.armature, k.bone);
        if (posed.count(k.armature) == 0) {
          posed[k.armature] = armature_pose(*k.armature, false);
        }
        const std::vector<BonePose> &poses = posed[k.armature];
        const BonePose &pose = *bone_pose_find(poses, k.bone);
        const Transform2D axes = bone_axes_inverse(*k.armature, bone, bone_pose_find(poses, bone.parent), false);
        const auto way = [&](float angle) {
          const float2 v = axes.apply_vector({std::cos(angle), std::sin(angle)});
          return std::atan2(v.y, v.x);
        };
        const float turn = k.angle_on ? wrap_pi(way(k.shown_angle) - way(pose_angle(pose.pose))) : 0.0f;
        const float2 move = k.position_on ? rotate(pose.seat.inverted().apply(k.shown_head) -
                                                       pose.seat.inverted().apply(pose.head),
                                                   -bone.setup_angle) :
                                            float2();
        if (std::abs(turn) < 1e-5f && length(move) < 1e-5f) {
          continue;
        }
        if (last) {
          /* One that has the last word whatever the keys say (a rotation copied whole): the keys as they were baked. */
          if (std::abs(turn) > 1e-3f || length(move) > 1e-3f) {
            differ.insert(bone.name);
            if (k.angle_on) {
              bone.angle_keys.set_key(frame, was[n].angle);
            }
            if (k.position_on) {
              bone.position_keys.set_key(frame, was[n].position);
            }
          }
          continue;
        }
        out = true;
        if (k.angle_on) {
          bone.angle_keys.set_key(frame, bone.angle_keys.evaluate(frame) + turn);
        }
        if (k.position_on) {
          bone.position_keys.set_key(frame, bone.position_keys.evaluate(frame) + move);
        }
      }
      if (!out) {
        break;
      }
    }
  }
  for (const auto &keep_before : before) {
    keep_before();
  }
  for (const auto &go_on : after) {
    go_on();
  }
  /* A driver on what was baked goes over its keys: found by whether the keys are what shows. */
  struct Driven {
    Layer *rig;
    std::string path, bone;
    uint64_t id = 0;
  };
  std::vector<Driven> drivers;
  for (const Driver &d : doc.drivers) {
    Layer *rig = layer_find(doc, d.target.layer);
    ChannelRef ch;
    if (!rig || !rig->is_bone_layer() || !layer_channel(*rig, d.target.path, &ch)) {
      continue;
    }
    for (const Bone &b : rig->bones) {
      const bool angle = ch.scalar == &b.angle_keys, position = ch.vector == &b.position_keys, scale = ch.vector == &b.scale_keys;
      if ((angle || position || scale) && std::any_of(baked.begin(), baked.end(), [&](const Baked &k) {
            return k.armature == rig && k.bone == b.id &&
                   ((angle && k.angle_on) || (position && k.position_on) || (scale && k.scale_on));
          }))
      {
        drivers.push_back({rig, d.target.path, b.name, b.id});
      }
    }
  }
  for (int frame = start; frame <= doc.frame_end && !drivers.empty(); frame++) {
    doc.frame_current = frame;
    animation_evaluate(doc, frame);
    std::erase_if(drivers, [&](const Driven &d) {
      ChannelRef ch;
      if (!layer_channel(*d.rig, d.path, &ch)) {
        return true;
      }
      const float out = ch.scalar ? std::abs(*ch.scalar_value - ch.scalar->evaluate(frame) - ch.scalar->from_action_bones -
                                             ch.scalar->fix_between) :
                                    length(*ch.vector_value - ch.vector->evaluate(frame) - ch.vector->from_action_bones -
                                           ch.vector->fix_between);
      if (out > 1e-3f) {
        differ.erase(d.bone);
        r_driven.insert({d.rig->id, d.id});
      }
      return out > 1e-3f;
    });
  }
  if (r_notes) {
    for (const auto &[id, bones] : chained) {
      const Layer &rig = *layer_find(doc, id);
      for (const size_t j : bones) {
        const bool sprung = std::any_of(rig.bones[j].constraints.begin(), rig.bones[j].constraints.end(),
                                        [](const BoneConstraint &c) { return c.type == BoneConstraintType::Dynamics; });
        if (count > 0 && !sprung) {
          r_notes->chained.push_back(rig.bones[j].name);
        }
      }
    }
    r_notes->differ.assign(differ.begin(), differ.end());
  }
  doc.frame_current = keep;
  animation_evaluate(doc, keep);
  return count;
}

/* Every springing bone of the strand bone `id` is in, down from the first one above it that springs: they are simulated as one, each
 * going by how many hang on, so one of them baked would change how the others swing. */
static std::vector<uint64_t> strand_of(const Layer &rig, uint64_t id)
{
  const auto top_of = [&](uint64_t from) {
    uint64_t top = 0;
    const Bone *b = bone_find(rig, from);
    for (int depth = 0; b && depth < 256; depth++) {
      top = dynamics_of(*b) ? b->id : top;
      b = bone_find(rig, b->parent);
    }
    return top;
  };
  std::vector<uint64_t> out;
  const uint64_t top = top_of(id);
  for (const Bone &b : rig.bones) {
    if (top && dynamics_of(b) && top_of(b.id) == top) {
      out.push_back(b.id);
    }
  }
  return out;
}

/* The bones with springs in the chains IK holds that a bone in `kept` hangs from, their strands with them. Live, its springs go by the
 * chain as IK turns it with no springs in it; baked, by its keys, which have what IK did about them. */
static BakeKept chains_around(const Document &doc, const BakeKept &kept)
{
  BakeKept above;
  for (const auto &[id, bone] : kept) {
    const Layer *layer = layer_find(doc, id);
    const Bone *b = bone_find(*layer, bone);
    for (int depth = 0; layer && b && depth < 256; depth++) {
      above.insert({layer->id, b->id});
      const bool out = b->parent == 0 && b->outer_bone != 0;
      const uint64_t up = out ? b->outer_bone : b->parent;
      layer = out ? layer_find(doc, b->outer_layer) : layer;
      b = layer ? bone_find(*layer, up) : nullptr;
    }
  }
  BakeKept out;
  for (const Layer *rig : document_layers_flat(doc)) {
    for (size_t i = 0; i < rig->bones.size(); i++) {
      for (const BoneConstraint &c : rig->bones[i].constraints) {
        if ((c.type != BoneConstraintType::IKEnd && c.type != BoneConstraintType::IKBase) || !c.enabled) {
          continue;
        }
        const std::vector<size_t> chain = ik_chain_held(*rig, i, c);
        if (std::none_of(chain.begin(), chain.end(), [&](size_t j) { return above.contains({rig->id, rig->bones[j].id}); })) {
          continue;
        }
        for (const size_t j : chain) {
          if (dynamics_of(rig->bones[j]) && !kept.contains({rig->id, rig->bones[j].id})) {
            for (const uint64_t other : strand_of(*rig, rig->bones[j].id)) {
              out.insert({rig->id, other});
            }
          }
        }
      }
    }
  }
  return out;
}

/* The bones with springs, not in `kept`, to leave them where bone `id` of `rig`, which has none, was baked for nothing: a driver sets
 * it, and IK turned it from there to hold a chain that swings. Those in the chain, their strands with them, else those it hangs from. */
static BakeKept chain_springs(const Document &doc, uint64_t rig, uint64_t id, const BakeKept &kept)
{
  BakeKept out;
  const auto keep = [&](const Layer &layer, const Bone &b) {
    if (!dynamics_of(b) || kept.contains({layer.id, b.id})) {
      return;
    }
    for (const uint64_t other : strand_of(layer, b.id)) {
      out.insert({layer.id, other});
    }
  };
  for (const bool above : {false, true}) {
    for (const Layer *flat : document_layers_flat(doc)) {
      for (size_t i = 0; i < flat->bones.size(); i++) {
        for (const BoneConstraint &c : flat->bones[i].constraints) {
          if ((c.type != BoneConstraintType::IKEnd && c.type != BoneConstraintType::IKBase) || !c.enabled) {
            continue;
          }
          const std::vector<size_t> chain = ik_chain_held(*flat, i, c);
          bool in = flat->id == rig && std::any_of(chain.begin(), chain.end(), [&](size_t j) { return flat->bones[j].id == id; });
          for (const auto &[layer, j] : c.type == BoneConstraintType::IKEnd ? armature_ik_kept_bones(doc, *flat, i) :
                                                                              std::vector<std::pair<uint64_t, size_t>>())
          {
            in = in || (!chain.empty() && layer == rig && layer_find(doc, layer)->bones[j].id == id);
          }
          if (!in) {
            continue;
          }
          for (const size_t j : above ? std::vector<size_t>() : chain) {
            keep(*flat, flat->bones[j]);
          }
          const Layer *layer = above ? flat : nullptr;
          const Bone *b = &flat->bones[chain.back()];
          for (int depth = 0; layer && b && depth < 256; depth++) {
            const bool around = b->parent == 0 && b->outer_bone != 0;
            const uint64_t up = around ? b->outer_bone : b->parent;
            layer = around ? layer_find(doc, b->outer_layer) : layer;
            b = layer ? bone_find(*layer, up) : nullptr;
            if (b) {
              keep(*layer, *b);
            }
          }
        }
      }
    }
    if (!out.empty()) {
      break;
    }
  }
  return out;
}

/* Both ends of each bone in `bones` on every frame played. */
static std::vector<std::vector<float2>> bones_played(Document doc, const BakeKept &bones)
{
  std::vector<std::vector<float2>> out(bones.size());
  for (int f = 1; f <= doc.frame_end; f++) {
    doc.frame_current = f;
    animation_evaluate(doc, f);
    std::map<uint64_t, std::vector<BonePose>> poses;
    size_t n = 0;
    for (const auto &[id, bone] : bones) {
      const Layer &layer = *layer_find(doc, id);
      if (!poses.contains(id)) {
        poses[id] = armature_pose(layer, false);
      }
      const BonePose &pose = *bone_pose_find(poses[id], bone);
      out[n].push_back(pose.head);
      out[n++].push_back(pose.tail);
    }
  }
  return out;
}

int dynamics_bake(Document &doc, Layer *armature, DynamicsBakeNotes *r_notes)
{
  const uint64_t only = armature ? armature->id : 0;
  const bool may_be_driven = std::any_of(doc.drivers.begin(), doc.drivers.end(), [&](const Driver &d) {
    const Layer *rig = layer_find(doc, d.target.layer);
    return rig && rig->is_bone_layer();
  });
  const std::optional<Document> before = may_be_driven ? std::optional<Document>(doc) : std::nullopt;
  BakeKept kept, sets, around, chain, turned;
  for (;;) {
    DynamicsBakeNotes notes;
    BakeKept driven;
    const int count = dynamics_bake_but(doc, only ? layer_find(doc, only) : nullptr, kept, &notes, driven);
    /* One without springs of its own, keyed with a chain: the chain is to keep its springs. */
    BakeKept chained;
    std::erase_if(driven, [&](const auto &at) {
      if (before && !strand_of(*layer_find(*before, at.first), at.second).empty()) {
        return false;
      }
      const BakeKept more = before ? chain_springs(*before, at.first, at.second, kept) : BakeKept();
      if (!more.empty()) {
        turned.insert(at);
      }
      chained.insert(more.begin(), more.end());
      return more.empty();
    });
    if (driven.empty()) {
      for (const auto &[layer, id] : kept) {
        (sets.contains({layer, id})   ? notes.driven :
         chain.contains({layer, id})  ? notes.chain :
         around.contains({layer, id}) ? notes.around :
                                        notes.strand)
            .push_back(bone_find(*layer_find(doc, layer), id)->name);
      }
      for (const auto &[layer, id] : turned) {
        notes.chain_driven.push_back(bone_find(*layer_find(doc, layer), id)->name);
      }
      if (count > 0 && !kept.empty()) {
        dynamics_clear_cache();
        const auto was = bones_played(*before, kept);
        dynamics_clear_cache();
        const auto now = bones_played(doc, kept);
        size_t n = 0;
        for (const auto &[layer, id] : kept) {
          bool off = false;
          for (size_t i = 0; i < was[n].size(); i++) {
            off = off || distance(was[n][i], now[n][i]) > 1e-3f;
          }
          if (off) {
            notes.kept_differ.push_back(bone_find(*layer_find(doc, layer), id)->name);
          }
          n++;
        }
        dynamics_clear_cache();
        animation_evaluate(doc, doc.frame_current);
      }
      if (r_notes) {
        *r_notes = std::move(notes);
      }
      return count;
    }
    /* Keys under a driver play nothing: baked again from the start, those bones' strands keeping their springs. */
    kept.insert(chained.begin(), chained.end());
    chain.insert(chained.begin(), chained.end());
    for (const auto &[layer, id] : driven) {
      if (turned.contains({layer, id})) {
        continue;
      }
      sets.insert({layer, id});
      for (const uint64_t other : strand_of(*layer_find(*before, layer), id)) {
        kept.insert({layer, other});
      }
    }
    for (BakeKept more = chains_around(*before, kept); !more.empty(); more = chains_around(*before, kept)) {
      kept.insert(more.begin(), more.end());
      around.insert(more.begin(), more.end());
    }
    doc = *before;
    dynamics_clear_cache();
  }
}

}  // namespace oanim
