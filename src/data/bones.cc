#include "data/bones.hh"

#include <algorithm>
#include <atomic>
#include <functional>
#include <cmath>
#include <cstdlib>
#include <cstring>
#include <limits>
#include <map>
#include <mutex>
#include <numbers>
#include <optional>
#include <set>

#include "anim/bone_curve.hh"
#include "anim/controller.hh"
#include "anim/draw_order.hh"
#include "anim/symmetrize_keys.hh"
#include "core/profile.hh"
#include "data/document.hh"

namespace oanim {

static const char *const CONSTRAINT_IDS[BONE_CONSTRAINT_TYPES] = {
    "LIMIT_ANGLE", "INDEPENDENT_ANGLE", "MAINTAIN_VOLUME", "COPY_ROTATION", "COPY_LOCATION",
    "COPY_SCALE",  "TRACK_TO",          "STRETCH_TO",     "DYNAMICS",   "LIMIT_SHAPE",
    "CHILD_OF",    "LOOK_AT",           "FOLLOW_POINT",   "IK_END",     "IK_BASE"};
static const char *const CONSTRAINT_NAMES[BONE_CONSTRAINT_TYPES] = {
    "Limit Angle", "Independent Angle", "Maintain Volume", "Copy Rotation", "Copy Location",
    "Copy Scale",  "Track To",          "Stretch To",       "Dynamics",   "Limit to Shape",
    "Child Of",    "Look At",           "Follow Point",     "IK End",     "IK Base"};

const char *bone_constraint_identifier(BoneConstraintType type)
{
  return CONSTRAINT_IDS[int(type)];
}

const char *bone_constraint_name(BoneConstraintType type)
{
  return CONSTRAINT_NAMES[int(type)];
}

bool bone_constraint_from_identifier(const std::string &identifier, BoneConstraintType *r_type)
{
  /* Squash & Stretch, before it became Maintain Volume. */
  if (identifier == "SQUASH_STRETCH") {
    *r_type = BoneConstraintType::MaintainVolume;
    return true;
  }
  /* Before they became Copy Rotation and Copy Location (2026-12-08). */
  if (identifier == "COPY_ANGLE") {
    *r_type = BoneConstraintType::CopyRotation;
    return true;
  }
  if (identifier == "COPY_POSITION") {
    *r_type = BoneConstraintType::CopyLocation;
    return true;
  }
  for (int i = 0; i < BONE_CONSTRAINT_TYPES; i++) {
    if (identifier == CONSTRAINT_IDS[i]) {
      *r_type = BoneConstraintType(i);
      return true;
    }
  }
  return false;
}

static const char *const SPACE_IDS[] = {"WORLD", "LOCAL_WITH_PARENT", "LOCAL"};
static const char *const SPACE_NAMES[] = {"World Space", "Local With Parent", "Local Space"};

const char *bone_space_identifier(BoneSpace space)
{
  return SPACE_IDS[std::clamp(int(space), 0, 2)];
}

const char *bone_space_name(BoneSpace space)
{
  return SPACE_NAMES[std::clamp(int(space), 0, 2)];
}

bool bone_space_from_identifier(const std::string &identifier, BoneSpace *r_space)
{
  for (int i = 0; i < 3; i++) {
    if (identifier == SPACE_IDS[i]) {
      *r_space = BoneSpace(i);
      return true;
    }
  }
  return false;
}

void bone_constraint_copy_as_old(BoneConstraint &c, bool its_move)
{
  const float factor = c.factor;
  c.factor = 1.0f;
  if (c.type == BoneConstraintType::CopyLocation && !its_move) {
    /* To Target, Factor the way there: as much Influence. */
    c.target_space = c.owner_space = BoneSpace::World;
    c.use_offset = false;
    const float part = std::clamp(factor, 0.0f, 1.0f);
    c.influence *= part;
    for (Key<float> &k : c.influence_keys.keys) {
      k.value *= part;
      k.rest *= part;
    }
    return;
  }
  c.target_space = c.owner_space = BoneSpace::Local;
  if (c.type == BoneConstraintType::CopyRotation) {
    c.mix_add = true;
    c.invert = factor < 0.0f;
    c.factor = std::abs(factor);
  }
  else if (c.type == BoneConstraintType::CopyLocation) {
    c.use_offset = true;
    c.factor = factor;
  }
  else if (c.type == BoneConstraintType::CopyScale) {
    c.use_offset = true;
    c.power = factor;
  }
}

bool bone_constraint_adds_change(const BoneConstraint &c)
{
  const bool adds = (c.type == BoneConstraintType::CopyRotation && c.mix_add) ||
                    (c.type == BoneConstraintType::CopyLocation && c.use_offset);
  return adds && c.target_space == BoneSpace::Local && c.owner_space == BoneSpace::Local;
}

/* The setup value is the one at frame 0: the frame-0 key when animated, else the value (or,
 * away from frame 0, the value from before an edit not yet keyed). */
template<typename T> static T setup_value(const Channel<T> &ch, const T &value, bool setup_frame)
{
  if (ch.animated()) {
    return ch.evaluate(0);
  }
  /* Unkeyed, the plain value is the setup, less what action bone actions add to it now (they move the
   * bone away from its setup, so its points follow; left in, the setup would move with it). */
  return (!setup_frame && ch.has_last ? ch.last : value) - ch.from_action_bones;
}

float2 bone_setup_position(const Bone &bone)
{
  return bone.setup_position;
}

float bone_setup_angle(const Bone &bone)
{
  return bone.setup_angle;
}

float2 bone_transform_from_position(const Bone &bone, float2 position)
{
  return rotate(position - bone.setup_position, -bone.setup_angle);
}

float2 bone_position_from_transform(const Bone &bone, float2 transform)
{
  return bone.setup_position + rotate(transform, bone.setup_angle);
}

void bone_changes_from_values(Bone &bone)
{
  /* Only what moved since bone_values_from_changes: setup + change - setup isn't always the change
   * to the last bit, and a value that differs from its last recorded one is an edit (a stray key). */
  if (bone.position != bone_position_from_transform(bone, bone.transform)) {
    bone.transform = bone_transform_from_position(bone, bone.position);
  }
  if (bone.angle != bone.setup_angle + bone.turn) {
    bone.turn = bone.angle - bone.setup_angle;
  }
}

void bone_values_from_changes(Bone &bone)
{
  bone.position = bone_position_from_transform(bone, bone.transform);
  bone.angle = bone.setup_angle + bone.turn;
}

void bone_take_setup(Bone &bone)
{
  /* What action bone actions add is a Transform (along the rest axes): off before the setup moves. */
  bone.setup_position = bone.position - rotate(bone.position_keys.from_action_bones, bone.setup_angle);
  bone.setup_angle = bone.angle - bone.angle_keys.from_action_bones;
  bone.setup_scale = bone.scale - bone.scale_keys.from_action_bones;
  bone_changes_from_values(bone);
}

float2 bone_position_at(const Bone &bone, int frame, bool without_action_bones)
{
  if (bone.position_keys.animated()) {
    return bone_position_from_transform(bone, bone.position_keys.evaluate(frame_from_start(frame)));
  }
  return without_action_bones ? bone.position - rotate(bone.position_keys.from_action_bones, bone.setup_angle)
                              : bone.position;
}

float bone_angle_at(const Bone &bone, int frame, bool without_action_bones)
{
  if (bone.angle_keys.animated()) {
    return bone.setup_angle + bone.angle_keys.evaluate(frame_from_start(frame));
  }
  return without_action_bones ? bone.angle - bone.angle_keys.from_action_bones : bone.angle;
}

/* The bone's frame lays it along x: its Y scale (length) goes on x, its X (thickness) on y. */
static Transform2D bone_local(float2 position, float angle, float2 scale)
{
  return Transform2D::translate(position) * Transform2D::rotate(angle) * Transform2D::scaling({scale.y, scale.x});
}

/* Whether bone index `j` sits below the bone `ancestor_id` (or is it). */
static bool bone_is_descendant_in(const std::vector<Bone> &bones, const std::map<uint64_t, int> &index,
                                  uint64_t ancestor_id, int j)
{
  for (int at = j, guard = 0; at >= 0 && guard < 256; guard++) {
    if (bones[at].id == ancestor_id) {
      return true;
    }
    const auto it = index.find(bones[at].parent);
    at = it == index.end() ? -1 : it->second;
  }
  return false;
}

/* --- Limit to Shape ------------------------------------------------------------------------------ */

static bool polygon_inside(const std::vector<float2> &poly, float2 p)
{
  bool in = false;
  for (size_t i = 0, j = poly.size() - 1; i < poly.size(); j = i++) {
    const float2 a = poly[i], b = poly[j];
    if ((a.y > p.y) != (b.y > p.y) && p.x < (b.x - a.x) * (p.y - a.y) / (b.y - a.y) + a.x) {
      in = !in;
    }
  }
  return in;
}

static float2 polygon_nearest(const std::vector<float2> &poly, float2 p)
{
  float2 best = poly.front();
  float best_d = 1e30f;
  for (size_t i = 0, j = poly.size() - 1; i < poly.size(); j = i++) {
    const float2 a = poly[j], ab = poly[i] - a;
    const float len2 = dot(ab, ab);
    const float t = len2 > 1e-20f ? std::clamp(dot(p - a, ab) / len2, 0.0f, 1.0f) : 0.0f;
    const float2 q = a + ab * t;
    const float d = dot(q - p, q - p);
    if (d < best_d) {
      best_d = d;
      best = q;
    }
  }
  return best;
}

/* Where the head can go nearest `head` with every point of the footprint around it inside the shape:
 * pushed back in by the point furthest out, a few times (a collision's way out), then, if that didn't
 * get there, the furthest along the way from the shape's middle that fits. */
static float2 shape_fit_head(const std::vector<float2> &region, const std::vector<float2> &footprint, float2 head)
{
  const auto fits = [&](float2 p) {
    for (const float2 o : footprint) {
      if (!polygon_inside(region, p + o)) {
        return false;
      }
    }
    return true;
  };
  if (fits(head)) {
    return head;
  }
  float2 p = head;
  for (int step = 0; step < 24; step++) {
    float2 push;
    float worst = 0.0f;
    for (const float2 o : footprint) {
      const float2 q = p + o;
      if (!polygon_inside(region, q)) {
        const float2 in = polygon_nearest(region, q) - q;
        if (dot(in, in) > worst) {
          worst = dot(in, in);
          push = in;
        }
      }
    }
    if (worst == 0.0f) {
      return p;
    }
    p += push * 1.001f;
  }
  if (fits(p)) {
    return p;
  }
  float2 middle;
  for (const float2 q : region) {
    middle += q;
  }
  middle = middle / float(region.size());
  if (!fits(middle)) {
    return middle;
  }
  float lo = 0.0f, hi = 1.0f;
  for (int step = 0; step < 24; step++) {
    const float t = (lo + hi) * 0.5f;
    (fits(middle + (head - middle) * t) ? lo : hi) = t;
  }
  return middle + (head - middle) * lo;
}

/* From the face's axes to the picture's, and back. */
static float2 look_shown(const LookFace &face, float2 v)
{
  return rotate(face.flipped ? float2{v.x, -v.y} : v, face.turn);
}

static float2 look_on_face(const LookFace &face, float2 v)
{
  const float2 d = rotate(v, -face.turn);
  return face.flipped ? float2{d.x, -d.y} : d;
}

float2 bone_look_gaze(const LookFace &face, float2 eye, float2 target, float target_depth)
{
  /* Along the face's axes (the bone layer's, turned and flipped as the head has been in the picture), the target
   * stands `target_depth` in front. */
  const float2 d = look_on_face(face, target - eye);
  const float z = std::max(target_depth, 1e-4f);
  return {std::atan2(d.x, z), std::atan2(d.y, std::sqrt(d.x * d.x + z * z))};
}

static std::atomic<long long> g_shape_fits{0};

long long bone_shape_fits_count()
{
  return g_shape_fits;
}

void bone_shape_fits_count_clear()
{
  g_shape_fits = 0;
}

float2 bone_shape_limit(const BoneConstraint &c, float2 head)
{
  if (c.shape_region.size() < 3) {
    return head;
  }
  /* What may go past the edge: the footprint shrunk by Overlap. Softness keeps it that much further in,
   * and lets it run on past there ever slower, never reaching the edge. */
  const float keep = 1.0f - std::clamp(c.overlap, 0.0f, 1.0f);
  const float soft = std::max(c.softness, 0.0f);
  std::vector<float2> footprint;
  for (const float2 o : c.shape_footprint) {
    footprint.push_back(o * keep);
  }
  if (footprint.empty()) {
    footprint.push_back(float2());
  }
  if (soft > 0.0f) {
    const std::vector<float2> base = footprint;
    footprint.clear();
    for (const float2 o : base) {
      for (int k = 0; k < 8; k++) {
        const float a = float(k) * PI / 4.0f;
        footprint.push_back(o + float2{std::cos(a), std::sin(a)} * soft);
      }
    }
  }
  /* One frame poses the rig many times over (each layer it bends asks), with the same shape, footprint and head
   * each time: the fit, up to fifty passes over every footprint point against every edge, done once. Kept by
   * exact inputs, so what it gives is what working it out gives. (A pupil too big for its eye took the slow way
   * every time: seconds a frame.) */
  struct Fit {
    std::vector<float2> region, footprint;
    float2 head, held;
  };
  thread_local std::vector<Fit> fits;
  float2 held;
  bool found = false;
  for (const Fit &f : fits) {
    if (f.head == head && f.footprint == footprint && f.region == c.shape_region) {
      held = f.held;
      found = true;
      break;
    }
  }
  if (!found) {
    g_shape_fits.fetch_add(1, std::memory_order_relaxed);
    held = shape_fit_head(c.shape_region, footprint, head);
    if (fits.size() >= 32) {
      fits.erase(fits.begin());
    }
    fits.push_back({c.shape_region, footprint, head, held});
  }
  if (soft <= 0.0f) {
    return held;
  }
  const float2 past = head - held;
  const float d = length(past);
  return d > 1e-9f ? held + past * (soft * std::tanh(d / soft) / d) : held;
}

void bone_shape_limit_affect(const Layer &armature, Bone &bone)
{
  if (armature.pose_frame == 0 || bone.position == bone_position_from_transform(bone, bone.transform)) {
    return;
  }
  for (const BoneConstraint &c : bone.constraints) {
    const float w = std::clamp(c.influence, 0.0f, 1.0f);
    if (c.type != BoneConstraintType::LimitShape || !c.enabled || !c.affect_transform || w <= 0.0f ||
        c.shape_region.size() < 3)
    {
      continue;
    }
    const std::vector<BonePose> poses = armature_keyed_pose(armature, false);
    const BonePose *own = bone_pose_find(poses, bone.id);
    const Transform2D up = own ? own->seat : bone_outer_frame(bone, false);
    const float2 head = up.apply(bone.position);
    bone.position = up.inverted().apply(head + (bone_shape_limit(c, head) - head) * w);
  }
}

namespace {

/* What a pose takes besides the bones' own values. */
struct PoseExtras {
  /* The frame shown (for constraints' delays). */
  int frame = 0;
  /* Where dynamics put bones (bone layer space), by id. */
  const std::map<uint64_t, BoneDynamicsState> *dynamics = nullptr;
  /* IK's turn (radians) and stretch for each bone, by index. */
  const std::vector<float> *ik_angle = nullptr;
  const std::vector<float> *ik_stretch = nullptr;
};

}  // namespace

static float transform_angle(const Transform2D &t)
{
  return std::atan2(t.b, t.a);
}

/* The key whose value a channel comes to on its Cycle key `i`: its own, but for one that plays earlier frames again right up to it, which
 * comes to the last of those where a round ends there, and else to none (nullptr). */
template<typename T> static const Key<T> *cycle_comes_to(const Channel<T> &ch, size_t i)
{
  for (; i > 0; i--) {
    const Key<T> &before = ch.keys[i - 1];
    if (before.interp != Interp::Cycle) {
      return &ch.keys[i];
    }
    const int length = before.frame - cycle_start(ch, before);
    if (length <= 0 || length > before.frame || (ch.keys[i].frame - before.frame) % length != 0) {
      return nullptr;
    }
  }
  return nullptr;
}

/* `bones` as their keys alone put them on frame `k` (IK's keyed poses: no pins, dynamics or action bone actions), a root
 * hung from a bone of a bone layer around it hanging from that bone as it was then (Bone::outer_keyed). Frame 0 is the pose there,
 * which what comes after goes on from, and not the setup (`rest`: that). */
static std::vector<Bone> bones_keyed_at(const std::vector<Bone> &bones, int k, bool own = true, bool rest = false)
{
  std::vector<Bone> at = bones;
  const int played = rest ? k : frame_played(k);
  for (Bone &b : at) {
    /* A key that plays the ones before it again shows the first of those already on its own frame: here it is the pose keyed (`own`). */
    const auto own_value = [&](auto &ch) {
      if (auto *key = ch.key_at(k); own && key && key->interp == Interp::Cycle) {
        const auto *last = cycle_comes_to(ch, size_t(key - ch.keys.data()));
        key->value = last ? last->value : key->value;
        key->interp = Interp::Smooth;
      }
    };
    own_value(b.angle_keys);
    own_value(b.position_keys);
    own_value(b.scale_keys);
    /* An edit still going on isn't on the other frames: keyed as it ends, what was never keyed stays there as it was last taken
     * in (one that will make no key is taken in as it goes, HungChildrenKeep::show_let_go). */
    const auto taken = [](const auto &ch, const auto &value) { return !ch.animated() && ch.has_last && !(value == ch.last); };
    if (taken(b.angle_keys, b.angle != b.setup_angle + b.turn ? b.angle - b.setup_angle : b.turn)) {
      b.angle = b.setup_angle + b.angle_keys.last;
    }
    if (taken(b.position_keys, b.position != bone_position_from_transform(b, b.transform) ?
                                   bone_transform_from_position(b, b.position) :
                                   b.transform))
    {
      b.position = bone_position_from_transform(b, b.position_keys.last);
    }
    if (taken(b.scale_keys, b.scale)) {
      b.scale = b.scale_keys.last;
    }
    b.position = bone_position_at(b, played, false);
    b.angle = bone_angle_at(b, played, false);
    if (b.scale_keys.animated()) {
      b.scale = b.scale_keys.evaluate(played);
    }
    if (const auto it = b.outer_keyed.find(k); it != b.outer_keyed.end()) {
      const BoneOuterAt &outer = !own && it->second.shown ? *it->second.shown : it->second;
      b.outer_pose = outer.pose;
      b.outer_carry = outer.carry;
      b.outer_kept = outer.kept;
      b.outer_flip = outer.flip;
      b.outer_stretch = outer.stretch;
    }
  }
  return at;
}

static float wrap_pi(float a)
{
  return a - 2.0f * PI * std::round(a / (2.0f * PI));
}

static float direction_angle(float2 v)
{
  return std::atan2(v.y, v.x);
}

/* A value at `frame`: its key there when animated, else the plain value. */
template<typename T> static T value_at(const Channel<T> &ch, const T &value, int frame)
{
  return ch.animated() ? ch.evaluate(frame_from_start(frame)) : value;
}

static Transform2D bone_local_xy(float2 position, float angle, float sx, float sy)
{
  return Transform2D::translate(position) * Transform2D::rotate(angle) * Transform2D::scaling({sx, sy});
}

Transform2D flip_seen(const Transform2D &to, const Transform2D &flip)
{
  const Transform2D way{to.a, to.b, to.c, to.d, 0.0f, 0.0f};
  return way * flip * way.inverted();
}

/* What a bone's axes hang from: its parent's frame now without its stretch (BonePose::carry), and which flip is in it
 * (BonePose::flip). */
struct ParentAxes {
  Transform2D now, flip;
};

static float linear_det(const Transform2D &t)
{
  return t.a * t.d - t.b * t.c;
}

/* The flip what hangs from bone `b` is in (BonePose::flip): its parent's where it takes its parent's size, then its own,
 * where its length's or its width's scale (`along`, `across`, against its setup's) is below 0. `setup`: its frame at rest. */
static Transform2D bone_flip(const Bone &b, const Transform2D &parent_flip, const Transform2D &setup, float along, float across)
{
  const Transform2D from = b.inherit_scale == InheritScale::Full || b.inherit_scale == InheritScale::Stretch ? parent_flip : Transform2D();
  if ((along >= 0.0f && across >= 0.0f) || std::abs(linear_det(setup)) < 1e-12f) {
    return from;
  }
  const Transform2D rest{setup.a, setup.b, setup.c, setup.d, 0.0f, 0.0f};
  return from * rest * Transform2D::scaling({along < 0.0f ? -1.0f : 1.0f, across < 0.0f ? -1.0f : 1.0f}) * rest.inverted();
}

/* Where a bone's own axes hang from its parent (Relations, linear part): the parent's axes now, or, for
 * a bone that doesn't take all of its parent's change from the setup pose (its turn, its size), the
 * parent's setup axes changed by what it takes. The setup frame always hangs from the parent as it is. */
static Transform2D bone_parent_axes(const Bone &b, const ParentAxes &parent, const Transform2D &parent_setup, bool setup_frame)
{
  const Transform2D now{parent.now.a, parent.now.b, parent.now.c, parent.now.d, 0.0f, 0.0f};
  if (setup_frame || (b.inherit_rotation && (b.inherit_scale == InheritScale::Full || b.inherit_scale == InheritScale::Stretch))) {
    return now;
  }
  const Transform2D rest{parent_setup.a, parent_setup.b, parent_setup.c, parent_setup.d, 0.0f, 0.0f};
  const Transform2D change = now * rest.inverted();
  /* A flipped change has no turn of its own to read: what is left with the flip taken out of it, or, where the bones don't
   * say which that is (a layer flipped between two bone layers), how far the way the parent points has gone. */
  const bool stretched = b.inherit_scale == InheritScale::Stretch;
  const bool unflip = linear_det(change) < 0.0f && linear_det(parent.flip) < 0.0f;
  /* (A stretched change turns each way unlike: how far the way the parent runs has gone.) */
  const float turn = stretched ? transform_angle((unflip ? change * parent.flip.inverted() : change) * rest) - transform_angle(rest) :
                     linear_det(change) >= 0.0f     ? transform_angle(change) :
                     linear_det(parent.flip) < 0.0f ? transform_angle(change * parent.flip.inverted()) :
                                                      transform_angle(now) - transform_angle(rest);
  Transform2D taken = change;
  if (b.inherit_scale == InheritScale::Uniform) {
    const float s = std::sqrt(std::abs(change.a * change.d - change.b * change.c));
    taken = Transform2D::rotate(turn) * Transform2D::scaling({s, s});
  }
  else if (b.inherit_scale == InheritScale::None) {
    taken = Transform2D::rotate(turn);
  }
  if (!b.inherit_rotation) {
    taken = Transform2D::rotate(-turn) * taken;
  }
  return taken * rest;
}

/* The angle of a bone running along `along` (its parent's axes): one flipped along its length runs against it. */
static float angle_along(const Bone &bone, float2 along)
{
  return direction_angle(bone.scale.y < 0.0f ? -along : along);
}

/* The axes bone `b` hangs from on its parent as that shows: without the parent's stretch, or with it for one that takes it. */
static const Transform2D &bone_carried_by(const BonePose &parent, const Bone &b)
{
  return b.inherit_scale == InheritScale::Stretch ? parent.pose : parent.carry;
}

/* Whether an Independent Angle constraint holds the bone's angle whole, on every frame. */
static bool angle_independent(const Bone &b)
{
  return std::any_of(b.constraints.begin(), b.constraints.end(), [](const BoneConstraint &c) {
    /* (Keyed with everything else, its influence can still be all of it on every frame.) */
    const auto whole = [](const auto &keys) {
      return std::all_of(keys.begin(), keys.end(), [](const auto &k) { return k.value >= 1.0f; });
    };
    return c.type == BoneConstraintType::IndependentAngle && c.enabled && c.influence >= 1.0f &&
           whole(c.influence_keys.keys) &&
           std::all_of(c.influence_keys.actions.begin(), c.influence_keys.actions.end(),
                       [&](const auto &action) { return whole(action.second); });
  });
}

bool angle_from_parent_rest(const Bone &b)
{
  return !b.inherit_rotation || angle_independent(b);
}

/* How far an angle in `axes` (bone_parent_axes) goes from `angle` for what points that way to turn by `turn` in the bone
 * layer: the other way under a parent flipped, more or less under one sized unlike along and across. */
static float turn_in_axes(const Transform2D &axes, float angle, float turn)
{
  const float size = std::max(std::hypot(axes.a, axes.b), std::hypot(axes.c, axes.d));
  if (std::abs(axes.a - axes.d) <= 1e-6f * size && std::abs(axes.b + axes.c) <= 1e-6f * size) {
    return turn;
  }
  const float det = axes.a * axes.d - axes.b * axes.c;
  const float2 way = axes.apply_vector({std::cos(angle), std::sin(angle)});
  if (std::abs(det) <= 1e-9f * size * size || dot(way, way) <= 0.0f) {
    return turn;
  }
  const float to = direction_angle(axes.inverted().apply_vector(rotate(way, turn))) - angle;
  /* Whole turns are kept. */
  return to + 2.0f * PI * std::round(((det < 0.0f ? -turn : turn) - to) / (2.0f * PI));
}

/* A bone's frame with its length's and its width's scale each brought to `keep` (bone frame: x along, y across): what
 * its children hang from (BonePose::carry). A stretch stays with its bone: what hangs from it rides its tip (Keep End
 * Distance) but is never stretched or skewed by it. A flip (either below 0) isn't one: what hangs from the bone flips with
 * it, as on the setup frame. */
static Transform2D unstretched(const Transform2D &pose, float along, float across, float keep)
{
  along = std::abs(along);
  across = std::abs(across);
  keep = std::abs(keep);
  if (along < 1e-6f || across < 1e-6f || (std::abs(along - keep) < 1e-7f && std::abs(across - keep) < 1e-7f)) {
    return pose;
  }
  return pose * Transform2D::scaling({keep / along, keep / across});
}

/* A bone's length's scale against its width's from its values (posing, against its setup's): what unstretched takes
 * out of a frame worked out from bone values alone (no constraints). */
static float bone_own_stretch(const Bone &b, bool setup_frame)
{
  const float2 rest = b.setup_scale;
  if (setup_frame || std::abs(rest.x) < 1e-6f || std::abs(rest.y) < 1e-6f || std::abs(b.scale.x) < 1e-6f) {
    return 1.0f;
  }
  return (b.scale.y / rest.y) / (b.scale.x / rest.x);
}

/* A frame from bone values without its bone's stretch (bone_own_stretch). */
static Transform2D unstretched(const Transform2D &frame, float stretch)
{
  return unstretched(frame, stretch, 1.0f, 1.0f);
}

bool bone_keeps_end(const Bone &b)
{
  return b.keep_end_distance && b.inherit_scale != InheritScale::Stretch;
}

/* Keep End Distance: on a parent stretched `stretch` times along its length a bone stays as far from the nearer end
 * (where it rests) as its position says, not spread with the stretch. In the parent's space, what its position is taken
 * through (the same all along the bone, so any place in the scene has the one position that gets there). */
static Transform2D bone_keep_end_by(const Bone &b, float parent_length, float stretch)
{
  /* (Flipped along its length, it is the other way in the parent's space already.) */
  stretch = std::abs(stretch);
  if (!bone_keeps_end(b) || bone_is_controller(b) || std::abs(stretch - 1.0f) <= 1e-7f || stretch <= 1e-6f ||
      parent_length <= 1e-9f)
  {
    return Transform2D();
  }
  const float end = b.setup_position.x > 0.5f * parent_length ? parent_length : 0.0f;
  return {1.0f / stretch, 0.0f, 0.0f, 1.0f, end - end / stretch, 0.0f};
}

static Transform2D bone_keep_end(const Bone &b, const Bone &parent, float stretch)
{
  return bone_is_controller(parent) ? Transform2D() : bone_keep_end_by(b, parent.length, stretch);
}

/* The same on a parent in a bone layer around it (a root hung there), as bone_outer_parents_update left it: its
 * stretch is 1 for a controller. */
static Transform2D bone_outer_keep_end(const Bone &b, bool setup_frame)
{
  return setup_frame || b.outer_bone == 0 ? Transform2D() : bone_keep_end_by(b, b.outer_length, b.outer_stretch);
}

/* What a root hung from a bone in a bone layer around it has its axes in: that bone's frame without its stretch. */
static ParentAxes bone_outer_carry(const Bone &b, bool setup_frame)
{
  if (b.outer_bone == 0) {
    return {};
  }
  return setup_frame ? ParentAxes{b.outer_setup, {}} : ParentAxes{b.outer_carry, b.outer_flip};
}

/* The same from bone values alone (posing, against the setup's; BonePose::stretch without constraints). */
static Transform2D bone_keep_end_values(const Bone &b, const Bone &parent, bool setup_frame)
{
  const float rest = parent.setup_scale.y;
  return setup_frame || std::abs(rest) <= 1e-6f ? Transform2D() : bone_keep_end(b, parent, parent.scale.y / rest);
}

/* The bone's frame from its own values (`local`, in its parent's space): its head where the parent takes
 * it (`parent_now`, stretched), its axes as bone_parent_axes hangs them from `parent_carry` (the parent without its
 * stretch: BonePose::carry). */
static Transform2D bone_on_parent(const Bone &b, const Transform2D &parent_now, const Transform2D &parent_setup,
                                  const Transform2D &local, bool setup_frame, const ParentAxes &parent_carry)
{
  const Transform2D axes = bone_parent_axes(b, setup_frame ? ParentAxes{parent_now, {}} : parent_carry, parent_setup,
                                            setup_frame);
  Transform2D out = axes * Transform2D{local.a, local.b, local.c, local.d, 0.0f, 0.0f};
  const float2 head = parent_now.apply({local.tx, local.ty});
  out.tx = head.x;
  out.ty = head.y;
  return out;
}

/* What bone `b`'s axes hang from, from bone values alone (posing): its parent at `parent_frame` in `parent_flip`, or the
 * bone in a bone layer around this one it hangs from (`parent` null). */
static ParentAxes bone_values_carry(const Bone &b, const Bone *parent, const Transform2D &parent_frame,
                                    const Transform2D &parent_flip, bool setup_frame)
{
  const bool whole = b.inherit_scale == InheritScale::Stretch;
  return parent ? ParentAxes{whole ? parent_frame : unstretched(parent_frame, bone_own_stretch(*parent, setup_frame)), parent_flip} :
                  bone_outer_carry(b, setup_frame);
}

/* bone_flip from bone values alone. */
static Transform2D bone_values_flip(const Bone &b, const Bone *parent, const Transform2D &parent_flip, const Transform2D &setup,
                                    bool setup_frame)
{
  if (setup_frame) {
    return Transform2D();
  }
  return bone_flip(b, parent ? parent_flip : bone_outer_carry(b, false).flip, setup, b.scale.y * b.setup_scale.y,
                   b.scale.x * b.setup_scale.x);
}

/* The way from bone layer space into the axes bone `b`'s angle and scale are in (directions only): its parent's as
 * bone_on_parent hangs it, without the parent's stretch; an outer bone's frame for a root. Its position is in the
 * parent's own frame (stretched) instead. */
Transform2D bone_axes_inverse(const Layer &armature, const Bone &b, const BonePose *parent, bool setup_frame)
{
  if (!parent) {
    return bone_parent_axes(b, bone_outer_carry(b, setup_frame), b.outer_setup, setup_frame).inverted();
  }
  const Bone *pb = bone_find(armature, b.parent);
  const bool knob = b.follow_knob && pb && bone_is_controller(*pb);
  const Transform2D now = knob ? parent->knob : setup_frame ? parent->pose : bone_carried_by(*parent, b);
  return bone_parent_axes(b, {now, parent->flip}, parent->setup, setup_frame).inverted();
}

/* Follow Point's change of shape, `w` of the way from none. */
static Transform2D follow_shape_part(const Transform2D &k, float w)
{
  return {1.0f + (k.a - 1.0f) * w, k.b * w, k.c * w, 1.0f + (k.d - 1.0f) * w, 0.0f, 0.0f};
}

/* bones_pose, everything hanging from Bone::outer_carry as it is. */
static std::vector<BonePose> bones_pose_hung(const std::vector<Bone> &bones, bool setup_frame, const PoseExtras &extras)
{
  const size_t n = bones.size();
  std::vector<BonePose> poses(n);
  std::map<uint64_t, int> index;
  for (int i = 0; i < int(n); i++) {
    index[bones[i].id] = i;
  }
  /* 0 not yet, 1 being worked out, 2 done. */
  std::vector<int> state(n, 0);
  const auto find = [&](uint64_t id) {
    const auto it = index.find(id);
    return it == index.end() ? -1 : it->second;
  };
  /* Parents first, whatever order the bones are stored in (a cycle stops at its root). */
  const auto solve = [&](auto &&self, int i, int depth) -> void {
    if (state[i] != 0) {
      return;
    }
    state[i] = 1;
    const Bone &bone = bones[i];
    Transform2D parent_setup, parent_pose;
    const int pi = find(bone.parent);
    if (pi >= 0 && pi != i && depth < 256) {
      self(self, pi, depth + 1);
      parent_setup = poses[pi].setup;
      /* Hanging from a controller's knob (the bone's own pose for any other parent). */
      parent_pose = bone.follow_knob ? poses[pi].knob : poses[pi].pose;
    }
    else if (bone.outer_bone != 0) {
      parent_setup = bone.outer_setup;
      parent_pose = bone_outer_frame(bone, setup_frame);
    }
    /* What its axes hang from: a controller's knob, else the parent without its stretch. */
    const bool own_parent = pi >= 0 && pi != i && depth < 256;
    const ParentAxes parent_carry =
        own_parent ? ParentAxes{bone.follow_knob && bone_is_controller(bones[size_t(pi)]) ? parent_pose :
                                                                                              bone_carried_by(poses[pi], bone),
                                poses[pi].flip} :
                     bone_outer_carry(bone, setup_frame);
    BonePose &p = poses[i];
    p.id = bone.id;
    const float2 setup_position = bone.setup_position;
    const float setup_angle = bone.setup_angle;
    const float2 setup_scale = bone.setup_scale;
    float2 position = bone.position;
    float angle = bone.angle;
    float2 scale = bone.scale;
    float sx = 1.0f, sy = 1.0f;
    /* A controller stays where it rests, on its parent: only its knob moves (its position keys hold frames). */
    const bool rests = !setup_frame && bone_is_controller(bone);
    /* Its knob's own turn, as a pin's. */
    float knob_turn = rests ? bone.angle - setup_angle : 0.0f;
    if (rests) {
      position = setup_position;
      angle = setup_angle;
      scale = setup_scale;
    }
    if (rests && bone.controller_knob_independent) {
      /* Riding its Knob Parent, worked out first (one hanging from this knob can't be: it would carry itself). */
      const int ki = find(bone.controller_knob_parent);
      if (ki >= 0 && ki != i && state[ki] != 1 && !bone_is_descendant_in(bones, index, bone.id, ki)) {
        self(self, ki, depth + 1);
        if (state[ki] == 2) {
          p.knob_parent_skin = poses[ki].skin;
        }
      }
    }
    /* A controller's constraints (never while one of its actions is edited, so that keys a clean pose) work on its
     * knob, standing where it is: what places a bone moves the knob, what turns one turns the box. */
    const bool knob_pulled = rests && !bone.controller_knob_editing && controller_constrained(bone);
    BonePose rest_box;
    float2 knob_base;
    const float knob_size = std::max(bone.controller_frame_size, 1e-6f);
    if (knob_pulled) {
      rest_box.setup = parent_setup * bone_local(setup_position, setup_angle, setup_scale);
      rest_box.pose = bone_on_parent(bone, parent_pose, parent_setup,
                                     bone_local_xy(setup_position, setup_angle, setup_scale.y, setup_scale.x), false,
                                     parent_carry);
      rest_box.skin = rest_box.box_skin = rest_box.pose * rest_box.setup.inverted();
      rest_box.head = rest_box.pose.apply({0, 0});
      rest_box.setup_head = rest_box.setup.apply({0, 0});
      rest_box.knob_parent_skin = p.knob_parent_skin;
      knob_base = controller_knob_place(bone, rest_box);
      position = parent_pose.inverted().apply(controller_box_point(bone, rest_box, knob_base));
    }
    /* Where Look At looks from, and how far the face it is on has turned: a pupil where it is rigged on its parent; a
     * knob riding its Knob Parent where it rests on that, since the eye it moves in rides there, not with the box. */
    float2 look_from = parent_pose.apply(!setup_frame && own_parent ?
                                             bone_keep_end(bone, bones[size_t(pi)], poses[pi].stretch).apply(setup_position) :
                                             bone_outer_keep_end(bone, setup_frame).apply(setup_position));
    LookFace look_face{transform_angle(parent_pose) - transform_angle(parent_setup)};
    if (linear_det(parent_pose) * linear_det(parent_setup) < 0.0f) {
      look_face = {transform_angle(parent_pose) + transform_angle(parent_setup), true};
    }
    if (knob_pulled && bone.controller_knob_independent) {
      look_from = p.knob_parent_skin.apply(rest_box.setup_head);
      look_face = {transform_angle(p.knob_parent_skin), linear_det(p.knob_parent_skin) < 0.0f};
    }
    /* On a parent stretched along its length: as far from its nearer end as it rests, not spread with the stretch.
     * Before the constraints, which put it where they mean it to go. */
    const Transform2D keep_end = !setup_frame && own_parent ? bone_keep_end(bone, bones[size_t(pi)], poses[pi].stretch) :
                                                              bone_outer_keep_end(bone, setup_frame);
    p.seat = parent_pose * keep_end;
    if (!rests) {
      position = keep_end.apply(position);
    }
    if (!setup_frame && (!rests || knob_pulled)) {
      if (extras.ik_angle && !rests) {
        angle += (*extras.ik_angle)[i];
      }
      /* Copy Location, Copy Rotation, Copy Scale: the target's value read in Target Space, combined with
       * the bone's own read in Owner Space, and put back into its Position, Angle or Scale. Scale is x across, y along
       * as the bone's own is. Local and Local With Parent read the target's own values (at `then`, `delay` frames
       * behind), World where the target is posed, so only World waits for the target to be worked out. */
      const Transform2D own_axes = bone_parent_axes(bone, parent_carry, parent_setup, false);
      const auto copy_transform = [&](const BoneConstraint &c, const Bone &t, int ti, int then, float w) {
        struct Value {
          float2 pos{0.0f, 0.0f};
          float angle = 0.0f;
          float2 scale{1.0f, 1.0f};
        };
        const auto lengths = [](const Transform2D &m) {
          /* Across (its y axis), along (its x axis). */
          return float2{std::hypot(m.c, m.d), std::hypot(m.a, m.b)};
        };
        const auto ratio = [](float2 a, float2 b) {
          return float2{std::abs(b.x) > 1e-6f ? a.x / b.x : 1.0f, std::abs(b.y) > 1e-6f ? a.y / b.y : 1.0f};
        };
        const bool location = c.type == BoneConstraintType::CopyLocation;
        const float ht = location ? c.head_tail : 0.0f;
        /* The target's value. */
        Value tv;
        if (c.target_space == BoneSpace::World) {
          if (bone_is_descendant_in(bones, index, bone.id, ti) || state[ti] == 1) {
            return;
          }
          self(self, ti, depth + 1);
          if (state[ti] != 2) {
            return;
          }
          if (c.delay > 0) {
            /* Its own values `delay` frames ago, on its parent as it is now. */
            const int tp = find(t.parent);
            const Transform2D up = tp >= 0 && state[tp] == 2 ? poses[tp].pose : Transform2D();
            const float a = bone_angle_at(t, then, false);
            const float2 sc = value_at(t.scale_keys, t.scale, then);
            const float2 along = up.apply_vector(rotate(float2{ht * t.length * sc.y, 0.0f}, a));
            tv.pos = up.apply(bone_position_at(t, then, false)) + along;
            tv.angle = direction_angle(up.apply_vector(rotate(float2{1.0f, 0.0f}, a)));
            const float2 s = lengths(up);
            tv.scale = {sc.x * s.x, sc.y * s.y};
          }
          else {
            const Transform2D &m = poses[ti].pose;
            tv.pos = m.apply({ht * t.length, 0.0f});
            tv.angle = transform_angle(m);
            tv.scale = lengths(m);
          }
        }
        else {
          if (location && bone_is_controller(t)) {
            /* A controller rests: its position keys are its knob's frames, no place of its own to copy. */
            return;
          }
          const float a = c.delay > 0 ? bone_angle_at(t, then, false) : t.angle;
          const float2 p = c.delay > 0 ? bone_position_at(t, then, false) : t.position;
          const float2 sc = c.delay > 0 ? value_at(t.scale_keys, t.scale, then) : t.scale;
          tv.pos = p + rotate(float2{ht * t.length * sc.y, 0.0f}, a);
          tv.angle = a;
          tv.scale = sc;
          if (c.target_space == BoneSpace::Local) {
            const float2 base = t.setup_scale;
            tv.pos = tv.pos - (t.setup_position + rotate(float2{ht * t.length * base.y, 0.0f}, t.setup_angle));
            tv.angle -= t.setup_angle;
            tv.scale = ratio(tv.scale, base);
          }
        }
        /* The bone's own, in Owner Space. */
        const float2 axes_scale = lengths(own_axes);
        Value ov{position, angle, scale};
        if (c.owner_space == BoneSpace::World) {
          ov.pos = parent_pose.apply(position);
          ov.angle = direction_angle(own_axes.apply_vector(rotate(float2{1.0f, 0.0f}, angle)));
          ov.scale = {scale.x * axes_scale.x, scale.y * axes_scale.y};
        }
        else if (c.owner_space == BoneSpace::Local) {
          ov = {position - setup_position, angle - setup_angle, ratio(scale, setup_scale)};
        }
        Value nv = ov;
        if (location) {
          const float2 tp{c.invert_x ? -tv.pos.x : tv.pos.x, c.invert_y ? -tv.pos.y : tv.pos.y};
          if (c.use_x) {
            nv.pos.x = c.use_offset ? ov.pos.x + tp.x * c.factor : tp.x;
          }
          if (c.use_y) {
            nv.pos.y = c.use_offset ? ov.pos.y + tp.y * c.factor : tp.y;
          }
        }
        else if (c.type == BoneConstraintType::CopyRotation) {
          const float ta = c.invert ? -tv.angle : tv.angle;
          nv.angle = c.mix_add ? ov.angle + ta * c.factor : ta;
        }
        else {
          const auto raised = [&](float v) {
            return std::copysign(std::pow(std::abs(v), c.power), v);
          };
          float2 ts{raised(tv.scale.x), raised(tv.scale.y)};
          if (c.make_uniform) {
            const float u = std::sqrt(std::abs(ts.x * ts.y));
            ts = {u, u};
          }
          const auto put = [&](float o, float v) {
            return !c.use_offset ? v : c.use_add ? o + v - 1.0f : o * v;
          };
          if (c.use_x || c.make_uniform) {
            nv.scale.x = put(ov.scale.x, ts.x);
          }
          if (c.use_y || c.make_uniform) {
            nv.scale.y = put(ov.scale.y, ts.y);
          }
        }
        /* Back into the bone's own values, `w` of the way. */
        if (location) {
          const float2 to = c.owner_space == BoneSpace::World ? parent_pose.inverted().apply(nv.pos) :
                            c.owner_space == BoneSpace::Local ? nv.pos + setup_position :
                                                                nv.pos;
          if (std::isfinite(to.x) && std::isfinite(to.y)) {
            position += (to - position) * w;
          }
        }
        else if (c.type == BoneConstraintType::CopyRotation) {
          const float to = c.owner_space == BoneSpace::World ?
                               direction_angle(own_axes.inverted().apply_vector(rotate(float2{1.0f, 0.0f}, nv.angle))) :
                           c.owner_space == BoneSpace::Local ? nv.angle + setup_angle :
                                                               nv.angle;
          float turn = to - angle;
          /* An angle on screen is only known one way round: the nearer way there, or added, as far as is added. Kept
           * values turn on past it. */
          if (c.mix_add && c.owner_space == BoneSpace::World) {
            turn = turn_in_axes(own_axes, angle, nv.angle - ov.angle);
          }
          else if (!c.mix_add && (c.owner_space == BoneSpace::World || c.target_space == BoneSpace::World)) {
            turn = wrap_pi(turn);
          }
          if (std::isfinite(turn)) {
            angle += turn * w;
          }
        }
        else {
          const float2 to = c.owner_space == BoneSpace::World ?
                                float2{axes_scale.x > 1e-6f ? nv.scale.x / axes_scale.x : scale.x,
                                       axes_scale.y > 1e-6f ? nv.scale.y / axes_scale.y : scale.y} :
                            c.owner_space == BoneSpace::Local ? float2{nv.scale.x * setup_scale.x, nv.scale.y * setup_scale.y} :
                                                                nv.scale;
          if (std::isfinite(to.x) && std::isfinite(to.y)) {
            scale = scale + (to - scale) * w;
          }
        }
      };
      for (const BoneConstraint &c : bone.constraints) {
        const float w = std::clamp(c.influence, 0.0f, 1.0f);
        if (!c.enabled || w <= 0.0f || (rests && !controller_constraint_works(c.type))) {
          continue;
        }
        const int ti = find(c.target);
        const Bone *t = ti >= 0 && ti != i ? &bones[ti] : nullptr;
        const int then = extras.frame - c.delay;
        switch (c.type) {
          case BoneConstraintType::LimitAngle: {
            const float lo = std::min(c.min_angle, c.max_angle), hi = std::max(c.min_angle, c.max_angle);
            const float turn = angle - setup_angle;
            angle += (std::clamp(turn, lo, hi) - turn) * w;
            break;
          }
          case BoneConstraintType::IndependentAngle: {
            /* From where it points to where it would were its parent at rest. */
            const float2 along{std::cos(angle), std::sin(angle)};
            const float2 now = own_axes.apply_vector(along), rest = parent_setup.apply_vector(along);
            if (dot(now, now) > 0.0f && dot(rest, rest) > 0.0f) {
              angle += turn_in_axes(own_axes, angle, wrap_pi(direction_angle(rest) - direction_angle(now)) * w);
            }
            break;
          }
          case BoneConstraintType::CopyRotation:
          case BoneConstraintType::CopyLocation:
          case BoneConstraintType::CopyScale:
            if (t) {
              copy_transform(c, *t, ti, then, w);
            }
            break;
          case BoneConstraintType::FollowPoint: {
            /* On top of what its parent gives it (anim/follow_point.hh). Three points always turn it; one or two as
             * Rotation says (one turns as the shape does there). */
            const float turn = c.follow_rotation || c.follow_three ? c.follow_turn * w : 0.0f;
            const float grow = c.follow_two && !c.follow_three && c.follow_scale &&
                                       c.follow_scale_mode == FollowScaleMode::Uniform ?
                                   1.0f + (c.follow_stretch - 1.0f) * w :
                                   1.0f;
            /* The turn, scale and change of shape go round the first point where it rested, its
             * first pivot: a head away from it swings round it. The bone itself turns and scales round its head (the
             * shape last, below), so the head is carried here. */
            const Transform2D change = follow_shape_part(c.follow_shape, w) * Transform2D::rotate(turn) *
                                       Transform2D{grow, 0.0f, 0.0f, grow, 0.0f, 0.0f};
            const float2 around = parent_pose.apply(position) - c.follow_pivot;
            position += parent_pose.inverted().apply_vector(c.follow_offset * w + change.apply_vector(around) - around);
            angle += turn_in_axes(own_axes, angle, turn);
            scale = scale * grow;
            break;
          }
          case BoneConstraintType::ChildOf:
            if (t && !bone_is_descendant_in(bones, index, bone.id, ti)) {
              /* The target's change from its setup, carrying the bone as a parent would. */
              self(self, ti, depth + 1);
              if (state[ti] == 2) {
                const Transform2D &skin = poses[ti].skin;
                if (c.child_position) {
                  const float2 head = parent_pose.apply(position);
                  position += (parent_pose.inverted().apply(skin.apply(head)) - position) * w;
                }
                if (c.child_rotation) {
                  angle += turn_in_axes(own_axes, angle, transform_angle(skin) * w);
                }
                if (c.child_scale) {
                  const float s = std::sqrt(std::abs(skin.a * skin.d - skin.b * skin.c));
                  scale = scale * (1.0f + (s - 1.0f) * w);
                }
              }
            }
            break;
          case BoneConstraintType::LookAt:
            if (rests && (c.look_reach.x <= 0.0f || c.shape_region.size() < 3)) {
              /* A controller with no Eye Shape: its box is the eye, looking all the way to a side takes the knob to
               * that side's edge. With one, the knob looks as any pupil does (below). */
              if (t && !bone_is_descendant_in(bones, index, bone.id, ti)) {
                self(self, ti, depth + 1);
                if (state[ti] == 2) {
                  const float2 gaze = bone_look_gaze(look_face, look_from, poses[ti].head, t->depth);
                  const float2 rest_gaze = bone_look_gaze({}, parent_setup.apply(setup_position), poses[ti].setup_head,
                                                          setup_value(t->depth_keys, t->depth, setup_frame));
                  const float half_turn = 1.5707964f;
                  const float2 look = gaze - rest_gaze;
                  const float2 turn = {std::clamp(look.x, -half_turn, half_turn), std::clamp(look.y, -half_turn, half_turn)};
                  /* The look in the box's own frame (it turns with the face), out to its edges. */
                  const float2 along = rotate(rest_box.box_skin.inverted().apply_vector(
                                                  look_shown(look_face, {std::sin(turn.x) * std::cos(turn.y),
                                                                         std::sin(turn.y)})),
                                              -bone.controller_box_angle);
                  float2 lo, hi;
                  controller_box(bone, lo, hi);
                  const float2 frames = {along.x * (along.x >= 0.0f ? hi.x : -lo.x), along.y * (along.y >= 0.0f ? hi.y : -lo.y)};
                  position += parent_pose.inverted().apply_vector(
                      rest_box.box_skin.apply_vector(rotate(frames * (knob_size * w), bone.controller_box_angle)));
                }
              }
              break;
            }
            if (t && c.look_reach.x > 0.0f && c.shape_region.size() >= 3 && !bone_is_descendant_in(bones, index, bone.id, ti)) {
              self(self, ti, depth + 1);
              if (state[ti] == 2) {
                /* The eye a (stretched) ball as big as its Eye Shape, turning by how much the look at the
                 * target has turned from its rest (target where it rests, at its setup Depth: the eye looks
                 * as drawn), never past the side of the ball. The pupil a disc on the ball where it points,
                 * seen from the front: slid across, as drawn. */
                /* The pupil where it is rigged, carried by the eye's parent, and its own keys' move on top:
                 * they move the pupil on the ball, not the ball. */
                const float2 rigged = parent_pose.apply(bone.setup_position);
                const float2 keyed = parent_pose.apply_vector(position - bone.setup_position);
                const float2 gaze = bone_look_gaze(look_face, look_from, poses[ti].head, t->depth);
                const float2 rest_gaze = bone_look_gaze({}, parent_setup.apply(bone.setup_position),
                                                        poses[ti].setup_head,
                                                        setup_value(t->depth_keys, t->depth, setup_frame));
                const float half_turn = 1.5707964f;
                const float2 look = gaze - rest_gaze;
                const float2 turn = {std::clamp(look.x, -half_turn, half_turn), std::clamp(look.y, -half_turn, half_turn)};
                const float2 shift = look_shown(look_face, {c.look_reach.x * std::sin(turn.x) * std::cos(turn.y),
                                                            c.look_reach.y * std::sin(turn.y)});
                /* Where the pupil is (its own keys too) stays inside: Center its head, Whole Drawing what it
                 * carries about its head. */
                const float2 tested = rigged + keyed;
                position += parent_pose.inverted().apply_vector(bone_shape_limit(c, tested + shift) - tested) * w;
              }
            }
            break;
          default:
            break;
        }
      }
      /* Dynamics: where the simulation has the bone, in place of where the keys and the constraints
       * above put it. Dynamics is last in the stack, so those shape what it aims at (a Limit Angle
       * limits the aim) but don't hold its swing, which can overshoot them. */
      if (extras.dynamics) {
        if (const auto it = extras.dynamics->find(bone.id); it != extras.dynamics->end()) {
          const BoneDynamicsState &d = it->second;
          /* The way it points, in the axes its angle is in: a parent flipped turns it the other way, and one flipped
           * itself points against its angle. */
          const float2 way = bone_parent_axes(bone, parent_carry, parent_setup, false)
                                 .inverted()
                                 .apply_vector({std::cos(d.angle), std::sin(d.angle)});
          const float swing = !d.angle_on || dot(way, way) < 1e-12f ?
                                  0.0f :
                                  wrap_pi(direction_angle(way) + (scale.y < 0.0f ? 3.14159265f : 0.0f) - angle);
          if (d.angle_on && rests) {
            /* A controller's box rests: the swing turns its knob, as its keys do. */
            knob_turn += swing;
          }
          else if (d.angle_on) {
            angle += swing;
          }
          if (d.position_on) {
            position = parent_pose.inverted().apply(d.head);
          }
          if (d.scale_on) {
            scale.y = d.scale;
          }
        }
      }
      /* Limit to Shape, after Dynamics too: wherever the keys, constraints or a jiggle put the head, it
       * stays inside its shape. */
      for (const BoneConstraint &c : bone.constraints) {
        const float w = std::clamp(c.influence, 0.0f, 1.0f);
        if (c.type != BoneConstraintType::LimitShape || !c.enabled || w <= 0.0f || c.shape_region.size() < 3) {
          continue;
        }
        const float2 head = parent_pose.apply(position);
        position = parent_pose.inverted().apply(head + (bone_shape_limit(c, head) - head) * w);
      }
      if (extras.ik_stretch && !rests) {
        sx *= (*extras.ik_stretch)[i];
      }
      if (knob_pulled) {
        /* Where they have the knob, as frames against the box at rest; the box itself stays (turned, maybe). */
        p.knob_pull = rotate(rest_box.box_skin.inverted().apply_vector(parent_pose.apply(position) - rest_box.head),
                             -bone.controller_box_angle) / knob_size -
                      knob_base;
        position = setup_position;
      }
    }
    p.pose = bone_on_parent(bone, parent_pose, parent_setup, bone_local_xy(position, angle, scale.y * sx, scale.x * sy), setup_frame,
                            parent_carry);
    if (!setup_frame) {
      /* Pointing at another bone: after the rest, from where this bone has ended up. */
      for (const BoneConstraint &c : bone.constraints) {
        const float w = std::clamp(c.influence, 0.0f, 1.0f);
        const bool aims = c.type == BoneConstraintType::TrackTo || c.type == BoneConstraintType::StretchTo;
        const int ti = find(c.target);
        if (!aims || !c.enabled || w <= 0.0f || ti < 0 || ti == i || state[ti] == 1 ||
            (rests && (c.type == BoneConstraintType::StretchTo || bone.controller_knob_editing)) ||
            bone_is_descendant_in(bones, index, bone.id, ti))
        {
          continue;
        }
        self(self, ti, depth + 1);
        const float2 head = p.pose.apply({0, 0});
        const float2 goal = poses[ti].head;
        if (distance(head, goal) < 1e-7f) {
          continue;
        }
        angle += turn_in_axes(bone_parent_axes(bone, parent_carry, parent_setup, false), angle,
                              wrap_pi(direction_angle(goal - head) - transform_angle(p.pose)) * w);
        p.pose = bone_on_parent(bone, parent_pose, parent_setup, bone_local_xy(position, angle, scale.y * sx, scale.x * sy), setup_frame,
                            parent_carry);
        if (c.type == BoneConstraintType::StretchTo) {
          const float reach = distance(p.pose.apply({bone.length, 0}), head);
          if (reach > 1e-7f) {
            sx *= 1.0f + (distance(goal, head) / reach - 1.0f) * w;
            p.pose = bone_on_parent(bone, parent_pose, parent_setup, bone_local_xy(position, angle, scale.y * sx, scale.x * sy), setup_frame,
                            parent_carry);
          }
        }
      }
      /* Maintain Volume, last: the width follows the length however it got there, in place of
       * the bone's own X scale (at full amount), so the bone keeps its area. */
      for (const BoneConstraint &c : bone.constraints) {
        const float w = std::clamp(c.influence, 0.0f, 1.0f);
        if (c.type != BoneConstraintType::MaintainVolume || !c.enabled || w <= 0.0f || rests) {
          continue;
        }
        const float along = std::abs(setup_scale.y) > 1e-6f ? std::abs(scale.y * sx / setup_scale.y) : 1.0f;
        const float across = std::abs(setup_scale.x) > 1e-6f ? std::abs(scale.x / setup_scale.x) : 1.0f;
        if (along > 1e-6f && across > 1e-6f) {
          const float a = std::max(c.amount, 0.0f) * w;
          sy *= std::pow(across, -a) * std::pow(along, -a);
          p.pose = bone_on_parent(bone, parent_pose, parent_setup, bone_local_xy(position, angle, scale.y * sx, scale.x * sy), setup_frame,
                            parent_carry);
        }
      }
    }
    /* Follow Point's change of shape (Along Line's stretch, three points' skew), last, around the head: a bone's own
     * move, turn and scale can't hold it, so what it carries takes it from its pose. */
    if (!setup_frame && !rests) {
      for (const BoneConstraint &c : bone.constraints) {
        const float w = std::clamp(c.influence, 0.0f, 1.0f);
        if (c.type != BoneConstraintType::FollowPoint || !c.enabled || w <= 0.0f || c.follow_shape == Transform2D()) {
          continue;
        }
        const float2 head = p.pose.apply({0, 0});
        p.pose = Transform2D::translate(head) * follow_shape_part(c.follow_shape, w) * Transform2D::translate(-head) *
                 p.pose;
      }
    }
    /* On frame 0 the bones are the setup pose, even mid-drag before the edit is recorded:
     * moving one there rigs, it doesn't move the artwork. */
    p.setup = setup_frame ? p.pose : parent_setup * bone_local(setup_position, setup_angle, setup_scale);
    /* (At rest nothing moves with it, squashed flat on the frame shown or not.) */
    p.skin = setup_frame ? Transform2D() : p.pose * p.setup.inverted();
    p.box_skin = p.skin;
    p.knob = p.pose;
    p.setup_head = p.setup.apply({0, 0});
    p.setup_tail = p.setup.apply({bone.length, 0});
    p.head = p.pose.apply({0, 0});
    p.tail = p.pose.apply({bone.length, 0});
    p.stretch = !setup_frame && !rests && std::abs(setup_scale.y) > 1e-6f ? scale.y * sx / setup_scale.y : 1.0f;
    /* Its length's and width's scale (constraints, IK and Maintain Volume included) each brought to its keyed width's,
     * for what hangs from it. */
    if (setup_frame || rests || std::abs(setup_scale.x) < 1e-6f || std::abs(setup_scale.y) < 1e-6f) {
      p.carry = p.pose;
    }
    else {
      p.carry = unstretched(p.pose, p.stretch, scale.x * sy / setup_scale.x, scale.x / setup_scale.x);
    }
    p.flip = setup_frame ? Transform2D() :
                           bone_flip(bone, parent_carry.flip, p.setup, rests ? 1.0f : scale.y * sx * setup_scale.y,
                                     rests ? 1.0f : scale.x * sy * setup_scale.x);
    if (rests) {
      /* The knob moves and turns what hangs from it, as a pin would: the box stays. */
      float2 frames = bone.controller_knob_editing ? bone.controller_knob_edit_at :
                      bone.controller_contain_knob ? controller_knob_held(bone, p) :
                                                     controller_knob_place(bone, p);
      /* Moved in its side's own action and not yet keyed: where it is going. */
      if (bone.controller_knob_edit_side >= 0 && bone.position_keys.has_last) {
        const float2 now = controller_knob(bone), was = controller_frames_of(bone, bone.position_keys.last);
        if (std::hypot(now.x - was.x, now.y - was.y) > 1e-5f) {
          frames = controller_side_only(bone.controller_knob_edit_side, now);
        }
      }
      const float2 at = controller_box_point(bone, p, frames);
      /* Independent, it doesn't turn with the box either: with its Knob Parent, or as it rests. */
      const Transform2D carried = p.knob_parent_skin * p.setup;
      p.knob = bone.controller_knob_independent ?
                   Transform2D::translate(at - carried.apply({0, 0})) * carried * Transform2D::rotate(knob_turn) :
                   Transform2D::translate(at - p.head) * p.pose * Transform2D::rotate(knob_turn);
      p.skin = p.knob * p.setup.inverted();
    }
    state[i] = 2;
  };
  for (int i = 0; i < int(n); i++) {
    solve(solve, i, 0);
  }
  return poses;
}

/* The axes a chain's base turns in (bone layer space, linear part): its parent's, as bone_on_parent hangs it from
 * them, an outer bone's for a bone group's root. */
static Transform2D ik_axes(const std::vector<Bone> &bones, const std::map<uint64_t, int> &index,
                           const std::vector<BonePose> &poses, int base)
{
  const Bone &b = bones[base];
  if (const auto it = index.find(b.parent); it != index.end() && it->second != base) {
    const BonePose &p = poses[it->second];
    const bool knob = b.follow_knob && bone_is_controller(bones[size_t(it->second)]);
    return bone_parent_axes(b, {knob ? p.knob : bone_carried_by(p, b), p.flip}, p.setup, false);
  }
  if (b.outer_bone != 0) {
    return bone_parent_axes(b, bone_outer_carry(b, false), b.outer_setup, false);
  }
  return Transform2D();
}

/* For each bone of a chain (its last bone first), 1, or -1 where a flipped bone of the chain is between it and what the
 * chain hangs from: its turns go the other way there. */
static std::vector<float> ik_turn_ways(const std::vector<Bone> &bones, const std::map<uint64_t, int> &index,
                                       const std::vector<BonePose> &poses, const std::vector<int> &chain)
{
  std::vector<float> ways;
  const auto flipped = [&](int j) {
    const Transform2D axes = ik_axes(bones, index, poses, j);
    return axes.a * axes.d - axes.b * axes.c < 0.0f;
  };
  for (const int j : chain) {
    ways.push_back(flipped(j) != flipped(chain.back()) ? -1.0f : 1.0f);
  }
  return ways;
}

/* Turns a chain's bones so its last bone's tip reaches `goal`: two bones solved outright, longer chains bent as they
 * rest and then stepped toward it (cyclic coordinate descent). `turn_by(j, radians)` turns
 * bone j and gives back how far it turned (less where a limit holds it); `pose()` works the bones out again; `tip()`
 * and `head(j)` read them. `axes`: what ik_axes gives for the chain's base; `ways`: ik_turn_ways. */
static void ik_solve(const std::vector<int> &chain, float2 goal_at, const Transform2D &axes,
                     const std::vector<float> &ways, const std::function<float(int, float)> &turn_by, const std::function<void()> &pose,
                     const std::function<float2()> &tip_at, const std::function<float2(int)> &head_at)
{
  if (chain.empty()) {
    return;
  }
  /* Worked out in the base's parent's axes, where turning a bone turns it (and what hangs from it) as much: under a
   * parent flipped, or stretched one way, a turn in the layer goes the other way or bends (the chain missed, its
   * joint swung to the other side). */
  Transform2D to_axes;
  if (const float det = axes.a * axes.d - axes.b * axes.c; std::abs(det) > 1e-12f) {
    to_axes = Transform2D{axes.a, axes.b, axes.c, axes.d, 0.0f, 0.0f}.inverted();
  }
  const float2 goal = to_axes.apply(goal_at);
  const auto turn = [&](int j, float d) {
    turn_by(j, d * ways[size_t(std::find(chain.begin(), chain.end(), j) - chain.begin())]);
  };
  const auto tip = [&] { return to_axes.apply(tip_at()); };
  const auto head = [&](int j) { return to_axes.apply(head_at(j)); };
  /* How the chain bends now, from its base to its tip: the turns from each bone to the next, added up (positive to
   * the left). A solve keeps this side, as a knee keeps bending the way it rests. */
  const auto bent_now = [&] {
    float sum = 0.0f;
    for (size_t k = chain.size(); k-- > 0;) {
      const float2 from = head(chain[k]);
      const float2 to = k > 0 ? head(chain[k - 1]) : tip();
      const float2 next = k > 1 ? head(chain[k - 2]) : tip();
      if (k > 0 && distance(to, from) > 1e-7f && distance(next, to) > 1e-7f) {
        sum += wrap_pi(direction_angle(next - to) - direction_angle(to - from));
      }
    }
    return sum;
  };
  const float rest_bend = bent_now();
  if (chain.size() == 2) {
    /* Two bones: the triangle their lengths and the goal make, solved outright, the joint on the side it bends
     * to now (stepping toward the goal one bone at a time ran out of steps on a deep bend, or swung the joint
     * through to the other side). Straight, it has no side: the steps below find one. */
    const int base = chain[1], end = chain[0];
    const float2 h = head(base), j = head(end);
    const float l1 = distance(j, h), l2 = distance(tip(), j);
    const float d = std::clamp(distance(goal, h), std::abs(l1 - l2), l1 + l2);
    if (l1 > 1e-7f && l2 > 1e-7f && d > 1e-7f && std::abs(rest_bend) > 1e-6f) {
      const float at_base = std::acos(std::clamp((l1 * l1 + d * d - l2 * l2) / (2.0f * l1 * d), -1.0f, 1.0f));
      const float want = direction_angle(goal - h) - (rest_bend > 0.0f ? at_base : -at_base);
      turn(base, wrap_pi(want - direction_angle(j - h)));
      pose();
      const float2 j2 = head(end);
      turn(end, wrap_pi(direction_angle(goal - j2) - direction_angle(tip() - j2)));
      pose();
    }
  }
  {
    /* Stepping toward the goal one bone at a time, first on the chain as it stands (its heads and tip, each turn
     * carrying what hangs from the bone rigidly), until it reaches: as many steps as that takes cost little there,
     * where on the bones 24 left a long chain short of a goal in reach. Then the turns go on the bones, and steps on
     * the bones themselves take up what isn't rigid (a bone stretched one way, a limit). */
    if (const size_t n = chain.size(); distance(tip(), goal) > 1e-5f) {
      /* The chain as each bone's way and length (from its head to the next head, the last to the tip), in doubles and
       * worked out from its base each step: rotating points over and over stretched it a hair each time, enough over
       * thousands of steps to miss near full stretch. */
      std::vector<double> way(n), length(n), heads_x(n), heads_y(n);
      const float2 root = head(chain[n - 1]);
      for (size_t k = 0; k < n; k++) {
        const float2 v = (k > 0 ? head(chain[k - 1]) : tip()) - head(chain[k]);
        way[k] = std::atan2(double(v.y), double(v.x));
        length[k] = std::hypot(double(v.x), double(v.y));
      }
      const std::vector<double> way_from = way;
      double end_x = 0.0, end_y = 0.0;
      const auto place = [&] {
        double x = root.x, y = root.y;
        for (size_t k = n; k-- > 0;) {
          heads_x[k] = x;
          heads_y[k] = y;
          x += length[k] * std::cos(way[k]);
          y += length[k] * std::sin(way[k]);
        }
        end_x = x;
        end_y = y;
      };
      place();
      const double gx = goal.x, gy = goal.y;
      /* Three bones or more, resting bent: every joint's turn from the bone before it scaled alike, bent more or
       * straightened the least that reaches, then turned at the base to face the goal. One shape for each reach, so a
       * goal moving smoothly bends the chain smoothly, each joint the way it rests (stepped from the rest each frame,
       * it could flip to its mirror zig-zag between two frames). A goal nearer than that shape folds reaches is
       * stepped toward from it below. */
      std::vector<double> rest(n, 0.0);
      double most = 0.0;
      for (size_t k = 0; k + 1 < n; k++) {
        rest[k] = std::remainder(way[k] - way[k + 1], 2.0 * std::numbers::pi);
        most = std::max(most, std::abs(rest[k]));
      }
      if (n >= 3 && most > 1e-4) {
        const double want = std::hypot(gx - root.x, gy - root.y);
        const auto bend = [&](double s) {
          for (size_t k = n - 1; k-- > 0;) {
            way[k] = way[k + 1] + s * rest[k];
          }
          place();
          return std::hypot(end_x - root.x, end_y - root.y);
        };
        /* Up to half a turn at the joint bent most. */
        const double top = std::numbers::pi / most;
        double lo = 0.0, hi = -1.0, nearest = 0.0, nearest_miss = std::numeric_limits<double>::max();
        if (bend(0.0) > want) {
          for (int i = 1; i <= 256 && hi < 0.0; i++) {
            const double s = top * i / 256.0;
            const double reach = bend(s);
            if (std::abs(reach - want) < nearest_miss) {
              nearest_miss = std::abs(reach - want);
              nearest = s;
            }
            if (reach <= want) {
              hi = s;
            }
            else {
              lo = s;
            }
          }
        }
        double s = 0.0;
        if (hi >= 0.0) {
          for (int i = 0; i < 60; i++) {
            const double mid = 0.5 * (lo + hi);
            (bend(mid) > want ? lo : hi) = mid;
          }
          s = hi;
        }
        else if (bend(0.0) > want) {
          s = nearest;
        }
        bend(s);
        const double face = std::remainder(std::atan2(gy - root.y, gx - root.x) - std::atan2(end_y - root.y, end_x - root.x),
                                           2.0 * std::numbers::pi);
        for (double &w : way) {
          w += face;
        }
        place();
      }
      /* Until it reaches, or a pass gains nothing (out of reach, it points at the goal after a few). */
      double was = std::hypot(end_x - gx, end_y - gy);
      for (int iteration = 0; iteration < 2000 && was > 1e-7; iteration++) {
        for (size_t k = 0; k < n; k++) {
          const double hx = heads_x[k], hy = heads_y[k];
          if (std::hypot(end_x - hx, end_y - hy) < 1e-9 || std::hypot(gx - hx, gy - hy) < 1e-9) {
            continue;
          }
          const double a = std::remainder(std::atan2(gy - hy, gx - hx) - std::atan2(end_y - hy, end_x - hx),
                                          2.0 * std::numbers::pi);
          for (size_t m = 0; m <= k; m++) {
            way[m] += a;
          }
          place();
        }
        const double now = std::hypot(end_x - gx, end_y - gy);
        if (was - now < 1e-12) {
          break;
        }
        was = now;
      }
      /* Each bone turned by how far its way swung, less its parent's. */
      for (size_t k = 0; k < n; k++) {
        const double t = (way[k] - way_from[k]) - (k + 1 < n ? way[k + 1] - way_from[k + 1] : 0.0);
        if (const float d = wrap_pi(float(std::remainder(t, 2.0 * std::numbers::pi))); d != 0.0f) {
          turn(chain[k], d);
        }
      }
      pose();
    }
    for (int iteration = 0; iteration < 24 && distance(tip(), goal) > 1e-5f; iteration++) {
      for (const int j : chain) {
        const float2 h = head(j);
        const float2 e = tip();
        if (distance(e, h) < 1e-7f || distance(goal, h) < 1e-7f) {
          continue;
        }
        turn(j, wrap_pi(direction_angle(goal - h) - direction_angle(e - h)));
        pose();
      }
    }
  }
}

const BoneConstraint *bone_ik_end(const Bone &bone)
{
  for (const BoneConstraint &c : bone.constraints) {
    if (c.type == BoneConstraintType::IKEnd && c.enabled) {
      return &c;
    }
  }
  return nullptr;
}

const BoneConstraint *bone_ik_base(const Bone &bone)
{
  for (const BoneConstraint &c : bone.constraints) {
    if (c.type == BoneConstraintType::IKBase && c.enabled) {
      return &c;
    }
  }
  return nullptr;
}

/* The bone whose tail an IK End or IK Base on bone `i` puts its point at: the bone itself, or with Head its parent
 * (-1: none, a root's head). */
static int ik_point_bone(const std::vector<Bone> &bones, const std::map<uint64_t, int> &index, int i, bool head)
{
  if (!head) {
    return i;
  }
  const auto it = index.find(bones[i].parent);
  return it == index.end() || it->second == i ? -1 : it->second;
}

/* An IK End's or IK Base's chain, its point's bone first: up through the parents to the nearest IK Base (a base at the
 * head of a bone the chain is connected to takes that bone in, so a hip turns with its spine), not past a pin or a
 * controller. */
static std::vector<int> ik_point_chain(const std::vector<Bone> &bones, const std::map<uint64_t, int> &index, int e)
{
  std::vector<int> chain;
  for (int b = e, guard = 0; b >= 0 && guard < 256; guard++) {
    const Bone &bone = bones[b];
    if (bone.type == BoneType::Pin || bone.type == BoneType::Controller2D) {
      break;
    }
    chain.push_back(b);
    const auto it = index.find(bone.parent);
    if (it == index.end() || it->second == b) {
      break;
    }
    const int p = it->second;
    if (const BoneConstraint *base = bone_ik_base(bones[p])) {
      if (base->ik_head && bone.connected && !bone_ik_end(bones[p])) {
        chain.push_back(p);
      }
      break;
    }
    b = p;
  }
  return chain;
}

static std::map<uint64_t, int> bones_index(const std::vector<Bone> &bones)
{
  std::map<uint64_t, int> index;
  for (int i = 0; i < int(bones.size()); i++) {
    index[bones[i].id] = i;
  }
  return index;
}

std::vector<size_t> armature_ik_chain(const Layer &armature, size_t i, BoneConstraintType type)
{
  std::vector<size_t> out;
  if (i >= armature.bones.size()) {
    return out;
  }
  const Bone &b = armature.bones[i];
  const BoneConstraint *c = type == BoneConstraintType::IKEnd ? bone_ik_end(b) : bone_ik_base(b);
  if (!c) {
    return out;
  }
  const std::map<uint64_t, int> index = bones_index(armature.bones);
  const int e = ik_point_bone(armature.bones, index, int(i), c->ik_head);
  if (e < 0) {
    return out;
  }
  for (const int j : ik_point_chain(armature.bones, index, e)) {
    out.push_back(size_t(j));
  }
  return out;
}

int armature_ik_point_bone(const Layer &armature, size_t i, bool head)
{
  if (i >= armature.bones.size()) {
    return -1;
  }
  return ik_point_bone(armature.bones, bones_index(armature.bones), int(i), head);
}

/* What an IK point is pinned to by its key on `frame` (on frame 0 in the pose there). */
static float ik_pin_at(const BoneConstraint &c, int frame)
{
  return c.pin_keys.animated() ? c.pin_keys.evaluate(frame_played(frame)) : c.pin;
}

/* The frames a pinned point's stretches run between: the setup frame, its Pinned To keys and every key of the bones its
 * chain turns (so a point pinned with no keys stays where the setup frame has it). */
static std::vector<int> ik_pin_frames(const std::vector<Bone> &bones, const std::vector<int> &chain,
                                      const BoneConstraint &c)
{
  std::set<int> frames = {0};
  const auto add = [&](const auto &ch) {
    for (const auto &k : ch.keys) {
      frames.insert(k.frame);
    }
  };
  add(c.pin_keys);
  for (const int j : chain) {
    add(bones[j].position_keys);
    add(bones[j].angle_keys);
    add(bones[j].scale_keys);
  }
  return {frames.begin(), frames.end()};
}

/* Whether the keys a chain has now are an action's (being edited: the main timeline's then wait under no name). The
 * path its IK End keeps is the main timeline's, and shapes and times nothing there. */
static bool ik_chain_in_action(const std::vector<Bone> &bones, const std::vector<int> &chain, const BoneConstraint &c)
{
  const auto away = [](const auto &ch) { return ch.actions.contains(""); };
  return away(c.pin_keys) || std::any_of(chain.begin(), chain.end(), [&](int j) {
           const Bone &b = bones[size_t(j)];
           return away(b.position_keys) || away(b.angle_keys) || away(b.scale_keys);
         });
}

/* Keys playing again on some frame: from the Cycle key on frame `key`, back from `start`, what shows is frame `at`'s, `back` frames
 * before. */
struct KeysAgain {
  int key = 0, start = 0, at = 0, back = 0;
};

template<typename T> static std::optional<KeysAgain> keys_again(const Channel<T> &ch, int frame)
{
  const auto after = std::upper_bound(ch.keys.begin(), ch.keys.end(), frame, [](int f, const Key<T> &k) { return f < k.frame; });
  if (after == ch.keys.begin()) {
    return std::nullopt;
  }
  const Key<T> &a = *(after - 1);
  if (a.interp != Interp::Cycle) {
    return std::nullopt;
  }
  /* (As Channel::evaluate has it.) */
  const int start = a.cycle_absolute ? a.cycle_frame : a.cycle_back > 0 ? a.frame - a.cycle_back : ch.keys.front().frame;
  if (start < 0 || start >= a.frame) {
    return std::nullopt;
  }
  const int at = start + (frame - a.frame) % (a.frame - start);
  return KeysAgain{a.frame, start, at, frame - at};
}

/* Every channel that turns or moves a chain's bones, from its end up. */
template<typename F> static void chain_channels(const std::vector<Bone> &bones, const std::vector<int> &chain, F &&f)
{
  for (const int j : chain) {
    const Bone &b = bones[size_t(j)];
    f(b.angle_keys);
    f(b.position_keys);
    f(b.scale_keys);
  }
}

/* Whether its keys all hold the same, so that nothing it does shows whichever of them plays: a bone's size keyed along with its turn.
 * Or each plays the first one again. */
template<typename T> static bool channel_still(const Channel<T> &ch)
{
  if (ch.on_path) {
    return false;
  }
  if (!ch.keys.empty() && std::all_of(ch.keys.begin(), ch.keys.end(), [&](const Key<T> &k) {
        return k.interp == Interp::Cycle && (&k == &ch.keys.front() || cycle_start(ch, k) < k.frame);
      }))
  {
    return true;
  }
  for (const Key<T> &k : ch.keys) {
    if (!(k.value == ch.keys.front().value) || k.interp == Interp::Noisy || !k.path_controls.empty() ||
        !(k.path_in == T{}) || !(k.path_out == T{}))
    {
      return false;
    }
  }
  return true;
}

/* Whether a chain comes to the pose its keys on `frame` hold: not on a Cycle key's when no bone of it does, all of them playing what is
 * before again right up to it. It goes on as the key's own frame shows it then, and that pose, off its pin maybe, never does. */
static bool chain_comes(const std::vector<Bone> &bones, const std::vector<int> &chain, int frame)
{
  bool cycles = false, comes = false, moves = false;
  chain_channels(bones, chain, [&](const auto &ch) {
    const auto *key = ch.key_at(frame);
    if (!key || key->interp != Interp::Cycle) {
      return;
    }
    /* (What it does shows by those that move, if any do.) */
    const bool still = channel_still(ch), own = cycle_comes_to(ch, size_t(key - ch.keys.data())) != nullptr;
    comes = still && moves ? comes : still || moves ? comes || own : own;
    moves = moves || !still;
    cycles = true;
  });
  return !cycles || comes;
}

/* A chain whose keys play again on `frame`: how, by the first that do. `r_together`: all of them do so alike, so the chain is as it
 * was on the frame they play. */
static std::optional<KeysAgain> chain_again(const std::vector<Bone> &bones, const std::vector<int> &chain, const BoneConstraint &c,
                                            int frame, bool &r_together)
{
  std::optional<KeysAgain> out;
  chain_channels(bones, chain, [&](const auto &ch) { out = out || channel_still(ch) ? out : keys_again(ch, frame); });
  const auto since = [&](const auto &ch) {
    return std::any_of(ch.keys.begin(), ch.keys.end(), [&](const auto &k) { return k.frame > out->key && k.frame <= frame; });
  };
  r_together = out && !since(c.pin_keys);
  chain_channels(bones, chain, [&](const auto &ch) {
    if (out && channel_still(ch) && !since(ch)) {
      return;
    }
    const std::optional<KeysAgain> own = out && ch.keys.size() > 1 ? keys_again(ch, frame) : out;
    r_together = r_together && own && own->key == out->key && own->start == out->start;
  });
  return out;
}

/* A key frame of a chain, some of whose keys play again: the frames whose keys it is as the chain comes to it, and as it goes on. */
struct ChainFrame {
  int to = 0, from = 0;
};

/* The key frames of such a chain about `frame`, those that come round again among them, as if written out. */
static std::map<int, ChainFrame> chain_frames_written(const std::vector<Bone> &bones, const std::vector<int> &chain,
                                                      const BoneConstraint &c, int frame)
{
  std::map<int, ChainFrame> out;
  const auto add = [&](const auto &ch) {
    for (size_t i = 0; i < ch.keys.size(); i++) {
      const int at = ch.keys[i].frame;
      const std::optional<KeysAgain> again = channel_still(ch) ? std::nullopt : keys_again(ch, at);
      out.emplace(at, ChainFrame{at, again ? again->start : at});
      if (!again) {
        continue;
      }
      const int length = again->key - again->start;
      const int until = i + 1 < ch.keys.size() ? ch.keys[i + 1].frame : std::numeric_limits<int>::max();
      /* (The time round before this one, for a Smooth stretch's slopes, and the next.) */
      const int first = std::max((frame - at) / length - 1, 0);
      for (int round = first; round < first + 4; round++) {
        for (const auto &k : ch.keys) {
          const int then = at + round * length + k.frame - again->start;
          if (k.frame > again->start && k.frame <= again->key && then > at && then < until) {
            out.emplace(then, ChainFrame{k.frame, k.frame == again->key ? again->start : k.frame});
          }
        }
      }
    }
  };
  chain_channels(bones, chain, add);
  add(c.pin_keys);
  out.emplace(0, ChainFrame());
  return out;
}

/* The poses each key frame's keys give, worked out once a call; whether as the keys hold them, or as they show there (chain_comes). */
using IKKeyedPose = std::function<const std::vector<BonePose> &(int, bool)>;

bool ik_fk_stretch_shaped(const Channel<float2> &path, int k0, int k1)
{
  const Key<float2> *a = path.key_at(k0), *b = k1 >= 0 ? path.key_at(k1) : nullptr;
  if (!a || !b) {
    return false;
  }
  if (!b->path_controls.empty() || b->interp == Interp::Custom) {
    return true;
  }
  /* A handle into the stretch with length (a corner, or a side left with none, keeps it as the bones have it). */
  float2 in, out, unused;
  key_path_handles(path.keys, size_t(a - path.keys.data()), unused, out);
  key_path_handles(path.keys, size_t(b - path.keys.data()), in, unused);
  /* (A stretch with Use Handles off has none: key_path_handles gives its sides no length.) */
  return length(out) > 1e-7f || length(in) > 1e-7f;
}

/* Whether any stretch of an unpinned IK End's path is shaped (ik_fk_stretch_shaped). */
static bool ik_fk_path_shaped(const Channel<float2> &path)
{
  for (size_t i = 1; i < path.keys.size(); i++) {
    if (ik_fk_stretch_shaped(path, path.keys[i - 1].frame, path.keys[i].frame)) {
      return true;
    }
  }
  return false;
}

/* Where pin `pin` puts its space on a frame whose poses are `p`: the bone's pose pinned to a bone (unless the chain
 * moves that bone, when it can't hold it: the scene's then), else the bone layer's own. */
static Transform2D ik_pin_space(const std::vector<Bone> &bones, const std::map<uint64_t, int> &index,
                                const std::vector<int> &chain, float pin, const std::vector<BonePose> &p)
{
  if (pin <= 0.0f) {
    return Transform2D();
  }
  const auto to = index.find(uint64_t(pin));
  if (to == index.end() || size_t(to->second) >= p.size() ||
      std::any_of(chain.begin(), chain.end(),
                  [&](int j) { return bone_is_descendant_in(bones, index, bones[j].id, to->second); }))
  {
    return Transform2D();
  }
  return p[size_t(to->second)].pose;
}

/* An IK End's point's path (BoneConstraint::path_keys) over `frames` (some of ik_pin_frames, in order): a key on each,
 * valued where its keys' pose puts the point, in the space of pin `space_pin` (NaN: each key in its own frame's pin's),
 * the rest of each key (handles, control points, timing) what path_keys has on that frame (but in an action, whose
 * keys it isn't about); one it has none on a corner (unless new keys have handles), timed as the chain's end bone is keyed there. `source`: whose keys' settings a frame has, where not its own. */
static Channel<float2> ik_path_build(const std::vector<Bone> &bones, const std::map<uint64_t, int> &index,
                                     const BoneConstraint &c, int end, const std::vector<int> &chain,
                                     const std::vector<int> &frames, float space_pin, const IKKeyedPose &keyed_pose,
                                     const std::map<int, int> &source = {})
{
  Channel<float2> out = Channel<float2>::traced_place();
  out.keys.reserve(frames.size());
  const bool in_action = ik_chain_in_action(bones, chain, c);
  for (const int k : frames) {
    const std::vector<BonePose> &p = keyed_pose(k, chain_comes(bones, chain, k));
    if (size_t(end) >= p.size()) {
      continue;
    }
    const float pin = std::isnan(space_pin) ? ik_pin_at(c, k) : space_pin;
    const float2 value = ik_pin_space(bones, index, chain, pin, p).inverted().apply(p[size_t(end)].tail);
    const auto other = source.find(k);
    const int set = other != source.end() ? other->second : k;
    Key<float2> key;
    if (const Key<float2> *kept = in_action ? nullptr : c.path_keys.key_at(set)) {
      key = *kept;
    }
    else {
      key.interp = Interp::Smooth;
      bool timed = false;
      const auto take = [&](const auto *bk) {
        if (bk && !timed) {
          key.interp = bk->interp;
          key.hold = bk->hold;
          key.interval = bk->interval;
          timed = true;
        }
      };
      for (const int j : chain) {
        take(bones[size_t(j)].angle_keys.key_at(set));
        take(bones[size_t(j)].position_keys.key_at(set));
        take(bones[size_t(j)].scale_keys.key_at(set));
      }
      key.use_handles = !new_keys_corners();
    }
    key.frame = k;
    key.value = value;
    key.selected = false;
    out.keys.push_back(std::move(key));
  }
  return out;
}

/* The whole pose of some bones: constraints, dynamics and IK targets included. */
/* A bone with an edit not keyed yet on `frame` (an IK point or a bone being dragged, keyed at the drop; or auto-key
 * off): its value differs from what its keys give there, less what the actions add; with no keys, from what was last
 * taken in. */
static bool bone_unkeyed_here(const Bone &b, int frame)
{
  constexpr float EPS = 1e-5f;
  const auto unkeyed_edit = [&](const auto &ch, const auto &now) {
    if constexpr (std::is_same_v<std::decay_t<decltype(now)>, float>) {
      return !ch.animated() && ch.has_last && std::abs(wrap_pi(now - ch.last)) > EPS;
    }
    else {
      return !ch.animated() && ch.has_last && length(now - ch.last) > EPS;
    }
  };
  if (unkeyed_edit(b.angle_keys, wrap_pi(b.angle - b.setup_angle)) ||
      unkeyed_edit(b.position_keys, bone_transform_from_position(b, b.position)) || unkeyed_edit(b.scale_keys, b.scale))
  {
    return true;
  }
  /* (Held where its keys have it by an edit around it: ik_points_hold_unkeyed.) */
  if (b.angle_keys.unkeyed_edit.on) {
    return true;
  }
  if (b.angle_keys.animated() &&
      std::abs(wrap_pi(b.angle - b.angle_keys.from_action_bones - bone_angle_at(b, frame, false))) > EPS)
  {
    return true;
  }
  if (b.position_keys.animated() &&
      length(b.position - rotate(b.position_keys.from_action_bones, b.setup_angle) - bone_position_at(b, frame, false)) >
          EPS)
  {
    return true;
  }
  return b.scale_keys.animated() &&
         length(b.scale - b.scale_keys.from_action_bones - b.scale_keys.evaluate(frame_from_start(frame))) > EPS;
}

/* Whether one of the bone's constraints goes by what its angle is, more than adding to it. */
static bool angle_constrained(const Bone &b)
{
  return std::any_of(b.constraints.begin(), b.constraints.end(), [](const BoneConstraint &c) {
    return c.enabled && c.influence > 0.0f &&
           (c.type == BoneConstraintType::LimitAngle || c.type == BoneConstraintType::IndependentAngle ||
            c.type == BoneConstraintType::CopyRotation || c.type == BoneConstraintType::LookAt);
  });
}

static bool same_way(const Transform2D &p, const Transform2D &q)
{
  return std::abs(p.a - q.a) + std::abs(p.b - q.b) + std::abs(p.c - q.c) + std::abs(p.d - q.d) < 2e-6f;
}

/* As much of a turn as shows, `shows(t)` saying whether `t` of it looks as all of it does: past a limit a chain turned toward a point
 * it can't reach turns on and on. */
template<typename F> static float turn_needed(float turn, F &&shows)
{
  if (shows(0.0f)) {
    return 0.0f;
  }
  if (!shows(turn * 0.999f)) {
    return turn;
  }
  float none = 0.0f, all = 0.999f;
  for (int i = 0; i < 24; i++) {
    const float some = 0.5f * (none + all);
    (shows(turn * some) ? all : none) = some;
  }
  return turn * all;
}

/* Every bone posed from its values. One hung from the end of a pinned arm in a bone layer around it, with Keep Angle, is turned back
 * by its own angle where its constraints go by that, as the arm's own children are (bones_full_pose): from axes turned back, a limit
 * was one from how the arm was before it bent. */
static std::vector<BonePose> bones_pose(const std::vector<Bone> &bones, bool setup_frame, const PoseExtras &extras)
{
  std::vector<size_t> kept;
  for (size_t i = 0; i < bones.size() && !setup_frame; i++) {
    const Bone &b = bones[i];
    if (b.outer_bone != 0 && !(b.outer_kept == Transform2D()) && !bone_is_controller(b) && angle_constrained(b) &&
        std::abs(linear_det(b.outer_kept) * linear_det(b.outer_carry)) > 1e-12f)
    {
      kept.push_back(i);
    }
  }
  if (kept.empty()) {
    return bones_pose_hung(bones, setup_frame, extras);
  }
  /* As they show hung from the arm before it bent, and as it is. */
  std::vector<Bone> now = bones;
  for (const size_t i : kept) {
    const Bone &b = bones[i];
    const Transform2D &k = b.outer_kept;
    Transform2D carry = b.outer_carry * Transform2D{k.a, k.b, k.c, k.d, 0.0f, 0.0f}.inverted();
    carry.tx = b.outer_carry.tx;
    carry.ty = b.outer_carry.ty;
    now[i].outer_carry = carry;
  }
  PoseExtras own = extras;
  own.ik_angle = own.ik_stretch = nullptr;
  const std::vector<BonePose> was = bones_pose_hung(bones, false, own), is = bones_pose_hung(now, false, own);
  std::vector<float> turns = extras.ik_angle ? *extras.ik_angle : std::vector<float>(bones.size(), 0.0f);
  for (const size_t i : kept) {
    const Bone &b = now[i];
    turns[i] += turn_in_axes(bone_parent_axes(b, bone_outer_carry(b, false), b.outer_setup, false), b.angle,
                             wrap_pi(transform_angle(was[i].pose) - transform_angle(is[i].pose)));
  }
  own = extras;
  own.ik_angle = &turns;
  return bones_pose_hung(now, false, own);
}

static std::vector<BonePose> bones_full_pose(const std::vector<Bone> &bones, bool setup_frame, int frame,
                                             const std::map<uint64_t, BoneDynamicsState> *dynamics,
                                             bool with_pins = true, IKSolvedPose *r_solved = nullptr);

void bones_hang_still(std::vector<Bone> &bones)
{
  for (Bone &b : bones) {
    if (b.outer_still) {
      b.outer_pose = b.outer_still->pose;
      b.outer_carry = b.outer_still->carry;
      b.outer_kept = b.outer_still->kept;
      b.outer_flip = b.outer_still->flip;
      b.outer_stretch = b.outer_still->stretch;
      b.outer_still.reset();
    }
  }
}

/* The whole pose with no springs swaying the bones, nor those of a bone layer around them. */
static std::vector<BonePose> bones_still_pose(std::vector<Bone> bones, int frame)
{
  bones_hang_still(bones);
  return bones_full_pose(bones, false, frame, nullptr);
}

static bool bones_swayed(const std::vector<Bone> &bones, const std::map<uint64_t, BoneDynamicsState> *dynamics)
{
  return dynamics && (!dynamics->empty() ||
                      std::any_of(bones.begin(), bones.end(), [](const Bone &b) { return b.outer_still.has_value(); }));
}

static std::vector<BonePose> bones_full_pose(const std::vector<Bone> &bones, bool setup_frame, int frame,
                                             const std::map<uint64_t, BoneDynamicsState> *dynamics, bool with_pins,
                                             IKSolvedPose *r_solved)
{
  struct {
    const std::vector<Bone> &bones;
  } armature{bones};
  PoseExtras extras;
  extras.frame = frame;
  extras.dynamics = dynamics;
  std::vector<BonePose> poses = bones_pose(armature.bones, setup_frame, extras);
  if (setup_frame) {
    return poses;
  }
  (void)frame;
  if (!with_pins) {
    return poses;
  }
  const size_t n = armature.bones.size();
  std::map<uint64_t, int> index;
  for (int i = 0; i < int(n); i++) {
    index[armature.bones[i].id] = i;
  }
  std::vector<float> ik_angle(n, 0.0f), ik_stretch(n, 1.0f);
  bool any = false;
  /* Pinned IK Ends and IK Bases: between keys the point runs along its path (BoneConstraint::path_keys: from where the
   * key before has it to where the key after has it, in the scene or riding the bone it is pinned to, shaped and timed
   * as the path's keys say), the chain turned to reach it each frame; on a key, and unpinned, the keys' pose stands. Bases first (the higher the earlier), then ends, so an end below a base reaches
   * from where the base was put. */
  struct PinnedPoint {
    int bone = 0, end = 0;
    const BoneConstraint *c = nullptr;
    int depth = 0;
  };
  std::vector<PinnedPoint> pinned;
  for (int i = 0; i < int(n); i++) {
    for (const BoneConstraint &c : armature.bones[i].constraints) {
      if ((c.type != BoneConstraintType::IKEnd && c.type != BoneConstraintType::IKBase) || !c.enabled ||
          (!c.pin_keys.animated() && c.pin == IK_PIN_NONE &&
           !(c.type == BoneConstraintType::IKEnd && ik_fk_path_shaped(c.path_keys))))
      {
        continue;
      }
      const int e = ik_point_bone(armature.bones, index, i, c.ik_head);
      if (e < 0) {
        continue;
      }
      int depth = 0;
      for (int at = e; at >= 0 && depth < 256; depth++) {
        const auto it = index.find(armature.bones[at].parent);
        at = it == index.end() || it->second == at ? -1 : it->second;
      }
      pinned.push_back({i, e, &c, (c.type == BoneConstraintType::IKBase ? 0 : 1000) + depth});
    }
  }
  std::stable_sort(pinned.begin(), pinned.end(), [](const auto &a, const auto &b) { return a.depth < b.depth; });
  std::map<std::pair<int, bool>, std::vector<BonePose>> keyed_poses;
  const IKKeyedPose keyed_pose = [&](int k, bool own) -> const std::vector<BonePose> & {
    const auto it = keyed_poses.find({k, own});
    if (it != keyed_poses.end()) {
      return it->second;
    }
    PoseExtras ek;
    ek.frame = k;
    return keyed_poses.emplace(std::pair{k, own}, bones_pose(bones_keyed_at(armature.bones, k, own), false, ek)).first->second;
  };
  /* A bone around that is, a time round later, as it was on the loop's first frame plays again with it. (Not the time round now: on the
   * Cycle key's own frame it is as the last key has it. Where a key cuts the round short it isn't on that frame: by this one and the one
   * before, as those show: a Cycle key's own pose may not.) */
  const auto around_with_it = [](const Bone &b, const KeysAgain &again) {
    const auto same = [&](int f, int g, bool shown = false) {
      const auto pose = [&](const BoneOuterKeyed &at) -> const Transform2D & { return shown && at.shown ? at.shown->pose : at.pose; };
      const auto first = b.outer_keyed.find(f), then = b.outer_keyed.find(g);
      if (first == b.outer_keyed.end() || then == b.outer_keyed.end()) {
        return true;
      }
      const Transform2D &p = pose(first->second), &q = pose(then->second);
      return std::abs(p.a - q.a) + std::abs(p.b - q.b) + std::abs(p.c - q.c) + std::abs(p.d - q.d) < 1e-4f &&
             std::abs(p.tx - q.tx) + std::abs(p.ty - q.ty) < 1e-4f;
    };
    return b.outer_bone == 0 || same(again.start, again.key + again.back) ||
           (again.at > again.start && same(again.at, again.at + again.back, true) &&
            (again.at == again.start + 1 || same(again.at - 1, again.at - 1 + again.back, true)));
  };
  const auto hang_as = [](Bone &b, const Bone &from) {
    b.outer_pose = from.outer_pose;
    b.outer_carry = from.outer_carry;
    b.outer_kept = from.outer_kept;
    b.outer_flip = from.outer_flip;
    b.outer_stretch = from.outer_stretch;
  };
  /* The same as key frame `k` comes round again: what plays again as `again` does has that frame's value, anything else what it has
   * by then. */
  std::map<std::tuple<int, bool, int, int>, std::vector<BonePose>> again_poses;
  const auto keyed_pose_again = [&](int k, bool own_values, const KeysAgain &again) -> const std::vector<BonePose> & {
    const auto with_it = [&](const auto &ch) {
      const auto own = keys_again(ch, frame);
      return ch.keys.size() < 2 || (own && own->key == again.key && own->start == again.start);
    };
    if (std::all_of(bones.begin(), bones.end(), [&](const Bone &b) {
          return with_it(b.angle_keys) && with_it(b.position_keys) && with_it(b.scale_keys) && around_with_it(b, again);
        }))
    {
      return keyed_pose(k, own_values);
    }
    const auto made = again_poses.find({k, own_values, again.key, again.back});
    if (made != again_poses.end()) {
      return made->second;
    }
    std::vector<Bone> at = bones_keyed_at(bones, k, own_values);
    const std::vector<Bone> then = bones_keyed_at(bones, k + again.back);
    for (size_t i = 0; i < n; i++) {
      /* (By its own keys: in the poses the loop's last key plays nothing again.) */
      const Bone &own = bones[i], &later = then[i];
      Bone &b = at[i];
      b.angle = with_it(own.angle_keys) ? b.angle : later.angle;
      b.position = with_it(own.position_keys) ? b.position : later.position;
      b.scale = with_it(own.scale_keys) ? b.scale : later.scale;
      if (!around_with_it(bones[i], again)) {
        hang_as(b, later);
      }
    }
    PoseExtras ek;
    ek.frame = k + again.back;
    return again_poses.emplace(std::tuple{k, own_values, again.key, again.back}, bones_pose(at, false, ek)).first->second;
  };
  /* And on a key frame written out (chain_frames_written). `coming`: as the chain comes to it, where a loop's last key is still to
   * have its say. */
  const auto keyed_pose_written = [&](int k, bool coming, const KeysAgain &again, const std::vector<int> &chain) {
    std::vector<Bone> at = bones_keyed_at(bones, k, false);
    if (coming && chain_comes(bones, chain, k)) {
      const std::vector<Bone> keyed_there = bones_keyed_at(bones, k);
      for (size_t i = 0; i < n; i++) {
        hang_as(at[i], keyed_there[i]);
      }
    }
    /* (A bone around that goes with it, the same.) */
    if (k >= again.key && (k - again.key) % (again.key - again.start) == 0) {
      const std::vector<Bone> then = bones_keyed_at(bones, coming ? again.key : again.start);
      for (size_t i = 0; i < n; i++) {
        if (bones[i].outer_bone != 0 && around_with_it(bones[i], again)) {
          hang_as(at[i], then[i]);
        }
      }
    }
    const auto last = [&](auto Bone::*value, const auto &ch, size_t i) {
      if (const auto own = coming ? keys_again(ch, k) : std::nullopt; own && own->at == own->start) {
        at[i].*value = bones_keyed_at({bones[i]}, own->key, chain_comes(bones, chain, own->key)).front().*value;
      }
    };
    for (size_t i = 0; i < n; i++) {
      last(&Bone::angle, bones[i].angle_keys, i);
      last(&Bone::position, bones[i].position_keys, i);
      last(&Bone::scale, bones[i].scale_keys, i);
    }
    PoseExtras ek;
    ek.frame = k;
    return bones_pose(at, false, ek);
  };
  /* By bone: BonePose::kept. */
  std::map<int, Transform2D> hung;
  const bool swayed = bones_swayed(armature.bones, dynamics);
  std::vector<BonePose> still;
  /* A spring may move bone `i`: its own or one's above it, or one that a constraint of any of those follows. */
  std::vector<char> looked(n, 0);
  const auto may_sway = [&](auto &&self, int i) -> bool {
    for (; i >= 0 && !looked[size_t(i)];) {
      const Bone &b = armature.bones[size_t(i)];
      looked[size_t(i)] = 1;
      if (dynamics->contains(b.id) || b.outer_still) {
        return true;
      }
      for (const BoneConstraint &c : b.constraints) {
        if (!c.enabled || c.target == 0) {
          continue;
        }
        const auto to = index.find(c.target);
        if (to == index.end() || self(self, to->second)) {
          return true;
        }
      }
      const auto it = index.find(b.parent);
      i = it == index.end() || it->second == i ? -1 : it->second;
    }
    return false;
  };
  for (const PinnedPoint &pp : pinned) {
    const BoneConstraint &c = *pp.c;
    const std::vector<int> chain = ik_point_chain(armature.bones, index, pp.end);
    if (chain.empty()) {
      continue;
    }
    std::vector<int> frames = ik_pin_frames(armature.bones, chain, c);
    const std::vector<int> own_frames = frames;
    int k0 = -1, k1 = -1;
    const auto between = [&](int f) {
      k0 = k1 = -1;
      for (const int k : frames) {
        if (k <= f) {
          k0 = k;
        }
        else if (k1 < 0) {
          k1 = k;
        }
      }
    };
    between(frame);
    /* Its keys playing again: along its path as on the frame they play, or where only some do, between the key frames as those come
     * round. */
    bool together = false;
    const std::optional<KeysAgain> again = k0 > 0 ? chain_again(armature.bones, chain, c, frame, together) : std::nullopt;
    const int played = together ? again->at : frame;
    std::map<int, ChainFrame> written;
    if (together) {
      between(played);
    }
    else if (again) {
      written = chain_frames_written(armature.bones, chain, c, frame);
      frames.clear();
      for (const auto &[k, unused] : written) {
        frames.push_back(k);
      }
      between(frame);
    }
    /* Whose keys those are. */
    const int from = written.empty() ? k0 : written.at(k0).from, to = written.empty() || k1 < 0 ? k1 : written.at(k1).to;
    if (k0 < 0) {
      continue;
    }
    /* Edited here and not keyed yet: the pose as put stands, as it will once the edit is keyed (a drag of the IK point
     * shows as it goes, not only at the drop). */
    const bool stands = k0 == played || std::any_of(chain.begin(), chain.end(),
                                                   [&](int j) { return bone_unkeyed_here(armature.bones[j], frame); });
    if (stands && !swayed) {
      continue;
    }
    const bool pinned_since = std::any_of(c.pin_keys.keys.begin(), c.pin_keys.keys.end(),
                                          [&](const auto &k) { return again && k.frame > again->key && k.frame <= k0; });
    const float pin = ik_pin_at(c, pinned_since ? k0 : from);
    if (stands) {
      const auto on = pin > 0.0f ? index.find(uint64_t(pin)) : index.end();
      if (pin == IK_PIN_NONE) {
        continue;
      }
      std::fill(looked.begin(), looked.end(), char(0));
      if (!may_sway(may_sway, pp.end) && (on == index.end() || !may_sway(may_sway, on->second))) {
        continue;
      }
    }
    if (pin == IK_PIN_NONE &&
        !(c.type == BoneConstraintType::IKEnd && ik_fk_stretch_shaped(c.path_keys, from, to) &&
          !ik_chain_in_action(armature.bones, chain, c)))
    {
      continue;
    }
    /* Its path around this stretch (a key either side of it too, for a Smooth one's slopes), in the pin's space on the
     * key before, put where that is now. */
    std::vector<int> near;
    for (size_t f = 0; f < frames.size(); f++) {
      if (frames[f] == k0 || frames[f] == k1 || (f + 1 < frames.size() && frames[f + 1] == k0) ||
          (f > 0 && frames[f - 1] == k1))
      {
        near.push_back(frames[f]);
      }
    }
    float2 goal;
    if (stands) {
      /* Its own pose stands but for a spring's sway: that is no more in where its point is there than it is in the path either
       * side, which runs from where the key has it. */
      if (still.empty()) {
        still = bones_still_pose(armature.bones, frame);
      }
      goal = ik_pin_space(armature.bones, index, chain, pin, poses)
                 .apply(ik_pin_space(armature.bones, index, chain, pin, still).inverted().apply(still[size_t(pp.end)].tail));
    }
    else {
      IKKeyedPose pose_at = keyed_pose;
      std::map<int, int> source;
      std::map<int, std::vector<BonePose>> written_poses;
      if (together) {
        pose_at = [&](int k, bool own) -> const std::vector<BonePose> & { return keyed_pose_again(k, own, *again); };
      }
      else if (again) {
        for (const int k : near) {
          source[k] = k > frame ? written.at(k).to : written.at(k).from;
          written_poses[k] = keyed_pose_written(k, k > frame, *again, chain);
        }
        pose_at = [&](int k, bool) -> const std::vector<BonePose> & { return written_poses.at(k); };
      }
      const Channel<float2> path = ik_path_build(armature.bones, index, c, pp.end, chain, near, pin, pose_at, source);
      goal = ik_pin_space(armature.bones, index, chain, pin, poses).apply(path.evaluate(played));
    }
    if (r_solved && !stands) {
      r_solved->points.push_back({size_t(pp.bone), c.type, {chain.begin(), chain.end()}, {}, own_frames, goal});
    }
    if (distance(goal, poses[pp.end].tail) < 1e-7f) {
      continue;
    }
    if (!any) {
      extras.ik_angle = &ik_angle;
      extras.ik_stretch = &ik_stretch;
      any = true;
    }
    /* Keep Angle: the end bone's children keep their angle in the scene. */
    std::vector<std::pair<int, float>> kept;
    if (c.type == BoneConstraintType::IKEnd && c.keep_angle) {
      for (int j = 0; j < int(n); j++) {
        const auto it = index.find(armature.bones[j].parent);
        if (it != index.end() && it->second == pp.end && j != pp.end) {
          kept.emplace_back(j, transform_angle(poses[j].pose));
          if (r_solved && !stands) {
            r_solved->points.back().kept.push_back(size_t(j));
          }
        }
      }
    }
    const auto pose = [&] { poses = bones_pose(armature.bones, false, extras); };
    const bool keeps = c.type == BoneConstraintType::IKEnd && c.keep_angle;
    const Transform2D carried = poses[pp.end].carry;
    ik_solve(
        chain, goal, ik_axes(armature.bones, index, poses, chain.back()),
        ik_turn_ways(armature.bones, index, poses, chain),
        [&](int j, float d) {
          ik_angle[j] += d;
          return d;
        },
        pose, [&] { return poses[pp.end].tail; }, [&](int j) { return poses[j].head; });
    if (!kept.empty()) {
      for (const auto &[j, was] : kept) {
        ik_angle[j] += turn_in_axes(ik_axes(armature.bones, index, poses, j), armature.bones[j].angle + ik_angle[j],
                                    wrap_pi(was - transform_angle(poses[j].pose)));
      }
      pose();
    }
    /* What hangs from it in a bone layer of its own takes the same from its axes. */
    if (keeps) {
      const Transform2D &now = poses[pp.end].carry;
      const auto it = hung.emplace(pp.end, Transform2D()).first;
      if (std::abs(linear_det(now)) > 1e-12f) {
        const Transform2D back = now.inverted() * carried;
        it->second = back * it->second;
      }
    }
  }
  for (const auto &[j, kept] : hung) {
    poses[size_t(j)].kept = kept;
  }
  if (r_solved) {
    for (size_t j = 0; j < n && any; j++) {
      if (ik_angle[j] != 0.0f && angle_constrained(armature.bones[j])) {
        float &turn = ik_angle[j];
        const Transform2D shown = poses[j].pose;
        turn = turn_needed(turn, [&](float t) {
          turn = t;
          return same_way(bones_pose(armature.bones, false, extras)[j].pose, shown);
        });
      }
    }
    r_solved->turns = ik_angle;
  }
  return poses;
}

IKSolvedPose armature_ik_solved(const Layer &armature)
{
  IKSolvedPose solved;
  bones_full_pose(armature.bones, false, armature.pose_frame, &armature.dynamics_now, true, &solved);
  solved.turns.resize(armature.bones.size(), 0.0f);
  return solved;
}

/* Shared by the threads a render bends its drawings on (SceneRenderer::render, which lends it to them): each pose is
 * worked out outside the lock, since working one out can ask for another's (a constraint's target), and the first one
 * kept wins. */
namespace {
struct PoseCache {
  std::mutex mutex;
  std::map<std::pair<const Layer *, bool>, std::vector<BonePose>> poses;
};
}  // namespace
static thread_local PoseCache *t_pose_cache = nullptr;

ArmaturePoseCacheScope::ArmaturePoseCacheScope()
{
  if (!t_pose_cache) {
    t_pose_cache = new PoseCache();
    owner_ = true;
  }
}

ArmaturePoseCacheScope::~ArmaturePoseCacheScope()
{
  if (owner_) {
    delete t_pose_cache;
    t_pose_cache = nullptr;
  }
}

const void *armature_pose_cache_current()
{
  return t_pose_cache;
}

ArmaturePoseCacheBorrow::ArmaturePoseCacheBorrow(const void *cache) : before_(t_pose_cache)
{
  t_pose_cache = static_cast<PoseCache *>(const_cast<void *>(cache));
}

ArmaturePoseCacheBorrow::~ArmaturePoseCacheBorrow()
{
  t_pose_cache = static_cast<PoseCache *>(const_cast<void *>(before_));
}

const std::vector<BonePose> &armature_pose_ref(const Layer &armature, bool setup_frame, std::vector<BonePose> &r_made)
{
  if (PoseCache *cache = t_pose_cache) {
    const auto key = std::make_pair(&armature, setup_frame);
    {
      const std::lock_guard lock(cache->mutex);
      if (auto it = cache->poses.find(key); it != cache->poses.end()) {
        return it->second;
      }
    }
    std::vector<BonePose> made = bones_full_pose(armature.bones, setup_frame, armature.pose_frame,
                                                 &armature.dynamics_now);
    /* (A pose kept is never changed or moved: the reference holds as others are added.) */
    const std::lock_guard lock(cache->mutex);
    return cache->poses.try_emplace(key, std::move(made)).first->second;
  }
  r_made = bones_full_pose(armature.bones, setup_frame, armature.pose_frame, &armature.dynamics_now);
  return r_made;
}

std::vector<BonePose> armature_pose(const Layer &armature, bool setup_frame)
{
  std::vector<BonePose> made;
  const std::vector<BonePose> &pose = armature_pose_ref(armature, setup_frame, made);
  if (&pose == &made) {
    return made;
  }
  return pose;
}

std::vector<BonePose> armature_pose_of(const Layer &armature, const std::vector<Bone> &bones, bool setup_frame)
{
  return bones_full_pose(bones, setup_frame, armature.pose_frame, &armature.dynamics_now);
}

std::vector<BonePose> armature_still_pose(const Layer &armature)
{
  return bones_swayed(armature.bones, &armature.dynamics_now) ? bones_still_pose(armature.bones, armature.pose_frame) :
                                                                 std::vector<BonePose>();
}

std::vector<BonePose> armature_keyed_pose(const Layer &armature, bool setup_frame)
{
  return bones_full_pose(armature.bones, setup_frame, armature.pose_frame, nullptr);
}


/* --- IK points moved by hand (the viewport's IK dots and rings, armature.ik_drag) ---------------------------------- */

/* A copy's pose without pinned points worked in: the keys' (forward) pose, which moving a point by hand turns. */
static std::vector<BonePose> ik_fk_pose(const Layer &armature)
{
  return bones_full_pose(armature.bones, false, armature.pose_frame, nullptr, false);
}

float2 armature_ik_point(const Layer &armature, const std::vector<BonePose> &poses, size_t i, BoneConstraintType type)
{
  if (i >= armature.bones.size() || i >= poses.size()) {
    return {};
  }
  const Bone &b = armature.bones[i];
  const BoneConstraint *c = type == BoneConstraintType::IKEnd ? bone_ik_end(b) : bone_ik_base(b);
  const int e = c ? armature_ik_point_bone(armature, i, c->ik_head) : int(i);
  return e < 0 ? poses[i].head : poses[size_t(e)].tail;
}

/* The chain a drag bends: the point's own, `more` bones longer up the parents (past its base, not past a pin or a
 * controller) or shorter (one bone at least). */
static std::vector<int> ik_drag_chain(const std::vector<Bone> &bones, const std::map<uint64_t, int> &index, int e,
                                      int more)
{
  std::vector<int> chain = ik_point_chain(bones, index, e);
  if (chain.empty()) {
    return chain;
  }
  for (; more < 0 && chain.size() > 1; more++) {
    chain.pop_back();
  }
  for (; more > 0; more--) {
    const auto it = index.find(bones[chain.back()].parent);
    if (it == index.end() || it->second == chain.back()) {
      break;
    }
    const Bone &p = bones[it->second];
    if (p.type == BoneType::Pin || p.type == BoneType::Controller2D) {
      break;
    }
    chain.push_back(it->second);
  }
  return chain;
}

int armature_ik_chain_size(const Layer &armature, size_t i, BoneConstraintType type, int more)
{
  if (i >= armature.bones.size()) {
    return 0;
  }
  const BoneConstraint *c = type == BoneConstraintType::IKEnd ? bone_ik_end(armature.bones[i]) : bone_ik_base(armature.bones[i]);
  const std::map<uint64_t, int> index = bones_index(armature.bones);
  const int e = c ? ik_point_bone(armature.bones, index, int(i), c->ik_head) : -1;
  return e < 0 ? 0 : int(ik_drag_chain(armature.bones, index, e, more).size());
}

/* Soft IK: a goal nearly out of reach is drawn in, the last tenth of the reach eased, so a leg straightens slowly
 * rather than snapping straight. */
static float2 ik_soft_goal(float2 base, float2 goal, float reach)
{
  const float d = distance(goal, base), soft = 0.1f * reach, start = reach - soft;
  if (soft <= 0.0f || d <= start || d < 1e-9f) {
    return goal;
  }
  const float eased = start + soft * (1.0f - std::exp(-(d - start) / soft));
  return base + (goal - base) * (eased / d);
}

bool armature_ik_reach(Layer &armature, size_t i, BoneConstraintType type, float2 goal, const IKReach &how)
{
  if (i >= armature.bones.size()) {
    return false;
  }
  const BoneConstraint *c = type == BoneConstraintType::IKEnd ? bone_ik_end(armature.bones[i]) : bone_ik_base(armature.bones[i]);
  if (!c) {
    return false;
  }
  const std::map<uint64_t, int> index = bones_index(armature.bones);
  const int e = ik_point_bone(armature.bones, index, int(i), c->ik_head);
  std::vector<BonePose> poses = ik_fk_pose(armature);
  if (e < 0) {
    /* A root's head: the root moves. */
    Bone &root = armature.bones[i];
    root.position += poses[i].seat.inverted().apply_vector(goal - poses[i].head);
    return true;
  }
  const std::vector<int> chain = ik_drag_chain(armature.bones, index, e, how.more);
  if (chain.empty()) {
    return false;
  }
  float reach = 0.0f;
  for (const int j : chain) {
    reach += distance(poses[j].head, poses[j].tail);
  }
  const float2 base = poses[chain.back()].head;
  if (how.soft && c->soft && !how.stretch && type == BoneConstraintType::IKEnd) {
    goal = ik_soft_goal(base, goal, reach);
  }
  /* (Of its own turn: under a constraint that turns it as well, a limit is of both together, and the pose holds it.) */
  const auto clamp_limits = [&](Bone &b) {
    for (const BoneConstraint &l : b.constraints) {
      if (l.enabled && l.influence > 0.0f &&
          (l.type == BoneConstraintType::IndependentAngle || l.type == BoneConstraintType::CopyRotation ||
           l.type == BoneConstraintType::LookAt || l.type == BoneConstraintType::FollowPoint ||
           l.type == BoneConstraintType::ChildOf || (l.type == BoneConstraintType::LimitAngle && l.influence < 1.0f)))
      {
        break;
      }
      if (l.type == BoneConstraintType::LimitAngle && l.enabled && l.influence >= 1.0f) {
        b.angle = b.setup_angle + std::clamp(b.angle - b.setup_angle, std::min(l.min_angle, l.max_angle),
                                             std::max(l.min_angle, l.max_angle));
      }
    }
  };
  const auto pose = [&] { poses = ik_fk_pose(armature); };
  const auto turn = [&](int j, float d) {
    const float was = armature.bones[j].angle;
    armature.bones[j].angle += d;
    if (!how.free) {
      clamp_limits(armature.bones[j]);
    }
    return armature.bones[j].angle - was;
  };
  /* Keep Angle: the end bone's children keep their angle in the scene. */
  std::vector<std::pair<int, float>> kept;
  const bool keeps = type == BoneConstraintType::IKEnd && c->keep_angle;
  const float end_was = transform_angle(poses[e].pose);
  std::vector<float> was_angles;
  for (const int j : chain) {
    was_angles.push_back(armature.bones[size_t(j)].angle);
  }
  if (keeps) {
    for (int j = 0; j < int(armature.bones.size()); j++) {
      const auto it = index.find(armature.bones[j].parent);
      if (it != index.end() && it->second == e && j != e) {
        kept.emplace_back(j, transform_angle(poses[j].pose));
      }
    }
  }
  ik_solve(chain, goal, ik_axes(armature.bones, index, poses, chain.back()),
           ik_turn_ways(armature.bones, index, poses, chain), turn, pose,
           [&] { return poses[e].tail; }, [&](int j) { return poses[j].head; });
  /* (Nor further from the turn each had than shows.) */
  for (size_t k = 0; k < chain.size() && !how.free; k++) {
    Bone &b = armature.bones[size_t(chain[k])];
    if (b.angle != was_angles[k] && angle_constrained(b)) {
      pose();
      const Transform2D shown = poses[size_t(chain[k])].pose;
      b.angle = was_angles[k] + turn_needed(b.angle - was_angles[k], [&](float t) {
        b.angle = was_angles[k] + t;
        pose();
        return same_way(poses[size_t(chain[k])].pose, shown);
      });
      pose();
    }
  }
  /* Alt: out of reach, the chain stretches (on its base bone, the bones above it stretching with it). */
  if (how.stretch) {
    /* Each bone of the chain stretched alike along its own length (a stretch isn't passed down): the chain keeps its
     * shape, what hangs from it its size. */
    for (int pass = 0; pass < 6; pass++) {
      const float now = distance(poses[e].tail, base);
      const float want = distance(goal, base);
      if (now < 1e-6f || want <= now + 1e-6f) {
        break;
      }
      for (const int j : chain) {
        armature.bones[size_t(j)].scale.y *= want / now;
      }
      pose();
    }
  }
  /* Flip: the bend the other way, the chain reflected across the line from its base to its point. */
  if (how.flip && chain.size() >= 2) {
    const float2 to = poses[e].tail - base;
    const float axis = std::atan2(to.y, to.x);
    std::vector<float> want(chain.size());
    for (size_t k = 0; k < chain.size(); k++) {
      const float2 d = poses[chain[k]].tail - poses[chain[k]].head;
      want[k] = 2.0f * axis - std::atan2(d.y, d.x);
    }
    /* From the base down, each bone turned to its reflected way in the axes its angle is in: the other way under a flipped
     * parent. (Trying a turn and keeping it if it came nearer isn't enough: a big one the wrong way can too, going round
     * the back.) */
    for (size_t k = chain.size(); k-- > 0;) {
      Bone &bone = armature.bones[size_t(chain[k])];
      const float2 d = poses[chain[k]].tail - poses[chain[k]].head;
      bone.angle += turn_in_axes(ik_axes(armature.bones, index, poses, chain[k]), bone.angle,
                                 wrap_pi(want[k] - direction_angle(d)));
      pose();
    }
  }
  if (keeps) {
    pose();
    armature.bones[size_t(e)].ik_turned.by += wrap_pi(transform_angle(poses[e].pose) - end_was);
  }
  if (!kept.empty()) {
    for (const auto &[j, was] : kept) {
      armature.bones[j].angle += turn_in_axes(ik_axes(armature.bones, index, poses, j), armature.bones[j].angle,
                                              wrap_pi(was - transform_angle(poses[j].pose)));
    }
  }
  return true;
}

std::vector<std::pair<uint64_t, size_t>> armature_ik_kept_bones(const Document &doc, const Layer &armature, size_t i)
{
  std::vector<std::pair<uint64_t, size_t>> out;
  const std::vector<size_t> chain = armature_ik_chain(armature, i, BoneConstraintType::IKEnd);
  if (chain.empty() || !bone_ik_end(armature.bones[i])->keep_angle) {
    return out;
  }
  const uint64_t end = armature.bones[chain.front()].id;
  const auto look = [&](const auto &self, const std::vector<Layer> &layers) -> void {
    for (const Layer &layer : layers) {
      for (size_t j = 0; j < layer.bones.size(); j++) {
        const Bone &b = layer.bones[j];
        if (layer.id == armature.id ? b.parent == end && j != chain.front() :
                                      b.parent == 0 && b.outer_layer == armature.id && b.outer_bone == end)
        {
          out.emplace_back(layer.id, j);
        }
      }
      self(self, layer.children);
    }
  };
  look(look, doc.layers);
  return out;
}

float bone_own_way(const Layer &armature, size_t j)
{
  return transform_angle(ik_fk_pose(armature)[j].pose);
}

float bone_own_turn(const Layer &armature, size_t j, float way)
{
  const std::vector<BonePose> poses = ik_fk_pose(armature);
  return turn_in_axes(ik_axes(armature.bones, bones_index(armature.bones), poses, int(j)), armature.bones[j].angle,
                      wrap_pi(way - transform_angle(poses[j].pose)));
}

float bone_kept_way(const Layer &armature, size_t j)
{
  const Bone &b = armature.bones[j];
  /* (One hung from a bone around has what that is kept by in its axes already.) */
  return b.outer_bone == 0 && angle_constrained(b) ? transform_angle(armature_keyed_pose(armature, false)[j].pose) :
                                                     bone_own_way(armature, j);
}

float bone_own_turn_to(Layer &armature, size_t j, float way)
{
  float &angle = armature.bones[j].angle;
  const float from = angle;
  float off = bone_own_turn(armature, j, way);
  float best = from, nearest = std::abs(off);
  /* How much of a turn of its own shows. */
  float share = 1.0f;
  for (int pass = 0; pass < 16 && std::abs(off) > 1e-6f; pass++) {
    const float step = off / share;
    angle += step;
    const float left = bone_own_turn(armature, j, way);
    /* (None of it, past a limit: on until it is back within.) */
    share = std::abs(left - off) <= 1e-6f ? 1.0f : std::clamp((off - left) / step, 0.1f, 4.0f);
    off = left;
    if (std::abs(off) < nearest) {
      nearest = std::abs(off);
      best = angle;
    }
  }
  angle = from;
  return best - from;
}

static thread_local bool t_ik_unkeyed = false;

IKUnkeyedScope::IKUnkeyedScope(bool unkeyed) : before_(t_ik_unkeyed)
{
  t_ik_unkeyed = unkeyed;
}

IKUnkeyedScope::~IKUnkeyedScope()
{
  t_ik_unkeyed = before_;
}

/* While a hold works, the bones hang from those around as with no springs: a key it makes has the point where it stands without
 * their sway (bones_full_pose), and they are swayed anew once the edit is done. */
class HangStill {
 public:
  explicit HangStill(Layer &armature) : armature_(armature)
  {
    if (std::any_of(armature.bones.begin(), armature.bones.end(), [](const Bone &b) { return b.outer_still.has_value(); })) {
      swayed_ = armature.bones;
      bones_hang_still(armature.bones);
    }
  }
  ~HangStill()
  {
    for (size_t i = 0; i < swayed_.size() && i < armature_.bones.size(); i++) {
      Bone &b = armature_.bones[i];
      const Bone &from = swayed_[i];
      b.outer_pose = from.outer_pose;
      b.outer_carry = from.outer_carry;
      b.outer_kept = from.outer_kept;
      b.outer_flip = from.outer_flip;
      b.outer_stretch = from.outer_stretch;
      b.outer_still = from.outer_still;
    }
  }
  HangStill(const HangStill &) = delete;
  HangStill &operator=(const HangStill &) = delete;

 private:
  Layer &armature_;
  std::vector<Bone> swayed_;
};

/* `bones` as they are once an edit that makes no key is taken in: a value never keyed is there on every frame. */
static std::vector<Bone> bones_taken_in(std::vector<Bone> bones)
{
  for (Bone &b : bones) {
    bone_changes_from_values(b);
    const auto take = [](auto &ch, const auto &value) {
      if (!ch.animated()) {
        ch.last = value;
        ch.has_last = true;
      }
    };
    take(b.angle_keys, b.turn);
    take(b.position_keys, b.transform);
    take(b.scale_keys, b.scale);
  }
  return bones;
}

/* How many bones at the base end of pinned `chain` (its end first) the move had too: 0 when none, all of them when the point isn't to
 * be held, its chain edited itself. With an IK point moved (`point`), a chain that begins with bones the moved one bends as well, a
 * spine two arms reach through, is held by the rest of it, the arm alone. */
static size_t chain_shared(const std::vector<size_t> &chain, const std::vector<bool> &moved, bool point)
{
  const auto first = std::find_if(chain.begin(), chain.end(), [&](size_t j) { return moved[j]; });
  return first == chain.end() ? 0 : point ? size_t(chain.end() - first) : chain.size();
}

/* ik_points_hold for an edit that makes no key (IKUnkeyedScope). A key would have the chain's own values stand; without one the
 * hand goes on along its path, from where the chain has it on the key before, and a value never keyed is there on that key too:
 * turned to reach the pin here, such an arm was turned on top of what IK does. So it is looked at as it will show, and where the
 * hand is off, what the chain was never keyed on is turned on that key, till it is where it was. `around`: the bones around as
 * they are taken in, for bones that hang from those of another bone layer. */
static void ik_points_hold_unkeyed(Layer &armature, const std::vector<Bone> &swayed, size_t skip, BoneConstraintType skip_type,
                                   bool stretch, const std::vector<bool> &put_back, const std::vector<Bone> &around,
                                   const std::vector<bool> *only = nullptr)
{
  if (armature.pose_frame == 0 || swayed.size() != armature.bones.size()) {
    return;
  }
  const HangStill hang_still(armature);
  std::vector<Bone> original = swayed;
  bones_hang_still(original);
  const size_t n = armature.bones.size();
  const int frame = armature.pose_frame;
  const std::map<uint64_t, int> index = bones_index(armature.bones);
  std::vector<bool> moved(n, false);
  for (size_t j = 0; j < n; j++) {
    const Bone &a = armature.bones[j], &b = original[j];
    moved[j] = (a.position != b.position || a.angle != b.angle || a.scale != b.scale) && !(j < put_back.size() && put_back[j]);
  }
  const auto point_of = [](const IKSolvedPose &solved, size_t i, BoneConstraintType type) {
    const auto it = std::find_if(solved.points.begin(), solved.points.end(),
                                 [&](const IKSolvedPose::Point &p) { return p.bone == i && p.type == type; });
    return it != solved.points.end() ? &*it : nullptr;
  };
  const auto taken_in = [&] {
    Layer now;
    now.type = armature.type;
    now.pose_frame = frame;
    now.bones = bones_taken_in(armature.bones);
    for (size_t j = 0; j < n && around.size() == n; j++) {
      now.bones[j].outer_keyed = around[j].outer_keyed;
    }
    return now;
  };
  IKSolvedPose played;
  const std::vector<BonePose> was = bones_full_pose(original, false, frame, nullptr, true, &played);
  struct Held {
    size_t bone;
    BoneConstraintType type;
    int depth;
    float2 place;
    int on = -1;
    /* The bones at its chain's base that the move had (chain_shared). */
    size_t shared = 0;
  };
  std::vector<Held> held;
  for (size_t i = 0; i < n; i++) {
    for (const BoneConstraint &c : armature.bones[i].constraints) {
      if ((c.type != BoneConstraintType::IKEnd && c.type != BoneConstraintType::IKBase) || !c.enabled || c.pin == IK_PIN_NONE ||
          (i == skip && c.type == skip_type) || (only && !(*only)[i]) ||
          (c.type == BoneConstraintType::IKBase && !bone_find(armature, armature.bones[i].parent)))
      {
        continue;
      }
      const std::vector<size_t> chain = armature_ik_chain(armature, i, c.type);
      const size_t shared = chain_shared(chain, moved, skip < n);
      if (shared == chain.size()) {
        continue;
      }
      int depth = 0;
      for (int at = int(i); at >= 0 && depth < 256; depth++) {
        const auto it = index.find(armature.bones[at].parent);
        at = it == index.end() || it->second == at ? -1 : it->second;
      }
      /* (Out of reach, where its path has it.) */
      const IKSolvedPose::Point *path = point_of(played, i, c.type);
      Held h{i, c.type, (c.type == BoneConstraintType::IKBase ? 0 : 1000) + depth,
             path && shared == 0 ? path->goal : armature_ik_point(armature, was, i, c.type)};
      h.shared = shared;
      if (const auto it = c.pin > 0.0f ? index.find(uint64_t(c.pin)) : index.end(); it != index.end()) {
        h.on = it->second;
        h.place = was[size_t(h.on)].pose.inverted().apply(h.place);
      }
      held.push_back(h);
    }
  }
  std::stable_sort(held.begin(), held.end(), [](const Held &a, const Held &b) { return a.depth < b.depth; });
  constexpr float NEAR = 1e-5f;
  for (const Held &h : held) {
    /* How far what shows is from where it was, its path's place where it has one (`r_path`: the key that runs from). */
    const auto off = [&](int *r_path) {
      const Layer now = taken_in();
      IKSolvedPose solved;
      const std::vector<BonePose> poses = bones_full_pose(now.bones, false, frame, nullptr, true, &solved);
      const float2 goal = h.on >= 0 ? poses[size_t(h.on)].pose.apply(h.place) : h.place;
      const IKSolvedPose::Point *path = point_of(solved, h.bone, h.type);
      if (r_path) {
        *r_path = -1;
        for (size_t k = 0; path && k < path->frames.size() && path->frames[k] <= frame; k++) {
          *r_path = path->frames[k];
        }
      }
      return goal - (path ? path->goal : armature_ik_point(now, poses, h.bone, h.type));
    };
    int from = -1;
    float2 by = off(&from);
    const float start = length(by);
    if (start < NEAR) {
      continue;
    }
    IKReach how;
    how.soft = false;
    how.stretch = stretch;
    how.more = -int(h.shared);
    const std::vector<Bone> kept = armature.bones;
    std::vector<size_t> chain = armature_ik_chain(armature, h.bone, h.type);
    chain.resize(chain.size() - h.shared);
    /* Keep Angle: what the end bone carries goes on pointing as the move leaves it, as with a key made here, not as the chain
     * turned below takes it. */
    std::vector<std::pair<size_t, float>> ways;
    float end_was = 0.0f;
    const bool keeps = h.type == BoneConstraintType::IKEnd && bone_ik_end(armature.bones[h.bone])->keep_angle;
    if (keeps) {
      const std::vector<BonePose> now = ik_fk_pose(armature);
      end_was = transform_angle(now[chain.front()].pose);
      for (size_t j = 0; j < n; j++) {
        if (armature.bones[j].parent == armature.bones[chain.front()].id && j != chain.front()) {
          ways.emplace_back(j, transform_angle(now[j].pose));
        }
      }
    }
    const auto ways_kept = [&] {
      const std::vector<BonePose> now = ik_fk_pose(armature);
      if (keeps) {
        armature.bones[chain.front()].ik_turned.by += wrap_pi(transform_angle(now[chain.front()].pose) - end_was);
      }
      for (const auto &[j, way] : ways) {
        if (const float turn = wrap_pi(way - transform_angle(now[j].pose)); std::abs(turn) > 1e-6f) {
          armature.bones[j].angle += turn_in_axes(ik_axes(armature.bones, index, now, int(j)), armature.bones[j].angle, turn);
        }
      }
    };
    for (int pass = 0; pass < 16 && from >= 0 && length(by) >= NEAR; pass++) {
      Layer key = taken_in();
      key.bones = bones_keyed_at(key.bones, from);
      key.pose_frame = std::max(from, 1);
      const std::vector<Bone> on_key = key.bones;
      armature_ik_reach(key, h.bone, h.type, armature_ik_point(key, ik_fk_pose(key), h.bone, h.type) + by, how);
      bool turned = false;
      for (const size_t j : chain) {
        Bone &b = armature.bones[j];
        if (!b.angle_keys.animated() && key.bones[j].angle != on_key[j].angle) {
          b.angle += key.bones[j].angle - on_key[j].angle;
          turned = true;
        }
        if (!b.scale_keys.animated() && key.bones[j].scale != on_key[j].scale) {
          b.scale += key.bones[j].scale - on_key[j].scale;
          turned = true;
        }
      }
      if (!turned) {
        break;
      }
      by = off(&from);
    }
    ways_kept();
    if (length(by) < 1e-4f) {
      continue;
    }
    /* Keyed all along, or on this frame: its own values stand till the frame is left. */
    const std::vector<Bone> tried = std::exchange(armature.bones, kept);
    const std::vector<BonePose> now = ik_fk_pose(armature);
    armature_ik_reach(armature, h.bone, h.type, h.on >= 0 ? now[size_t(h.on)].pose.apply(h.place) : h.place, how);
    for (const size_t j : chain) {
      armature.bones[j].angle_keys.unkeyed_edit.on = armature.bones[j].angle_keys.animated();
    }
    const float left = length(off(nullptr));
    if (left > length(by)) {
      armature.bones = tried;
    }
    if (std::min(left, length(by)) > start) {
      armature.bones = kept;
    }
  }
}

static std::vector<Bone> ik_turns_taken_in(const Layer &armature, const std::vector<Bone> &original, const std::vector<bool> &moves,
                                           bool always = false);

/* What moved the bone layer: its own bones, or those of one around it that its bones hang from, as a drag goes on or to be keyed. */
enum class HoldAfter { Own, AroundLive, AroundKeyed };

/* After a move around it, a point between its chain's keys stays on its path by itself: only one that doesn't (on one of the
 * keys, on the pose frame) is held, so no keys are made for nothing. `carried`: the bones that hang from one moved there. */
static void ik_points_hold(Layer &armature, const std::vector<Bone> &swayed, size_t skip, BoneConstraintType skip_type,
                           bool stretch, const std::vector<bool> &put_back, HoldAfter after,
                           const std::vector<bool> *only = nullptr, const std::vector<bool> *carried = nullptr)
{
  if (armature.pose_frame == 0 || swayed.size() != armature.bones.size()) {
    return;
  }
  const HangStill hang_still(armature);
  std::vector<Bone> original = swayed;
  bones_hang_still(original);
  const size_t n = armature.bones.size();
  /* What the user moved: bones changed from how the edit began, but for those put back where they showed. */
  std::vector<bool> moved(n, false);
  for (size_t j = 0; j < n; j++) {
    const Bone &a = armature.bones[j], &b = original[j];
    moved[j] = (a.position != b.position || a.angle != b.angle || a.scale != b.scale) && !(j < put_back.size() && put_back[j]);
  }
  if (after == HoldAfter::Own && put_back.empty() && std::none_of(moved.begin(), moved.end(), [](bool m) { return m; })) {
    return;
  }
  IKSolvedPose played;
  const std::vector<BonePose> was = bones_full_pose(original, false, armature.pose_frame, nullptr, true, &played);
  const std::map<uint64_t, int> index = bones_index(armature.bones);
  /* A chain that the move doesn't reach (nor what it is pinned to) is as it was: nothing to hold, and holding it would
   * key it here for nothing. */
  Layer before;
  before.type = armature.type;
  before.pose_frame = armature.pose_frame;
  before.bones = original;
  const std::vector<BonePose> fk_was = ik_fk_pose(before), fk_now = ik_fk_pose(armature);
  const auto reached = [&](size_t j) {
    /* (Stretched there and what is between put back, they are where they were on this frame alone, not on their keys.) */
    if (carried && (*carried)[j]) {
      return true;
    }
    const Transform2D &a = fk_was[j].pose, &b = fk_now[j].pose;
    return a.a != b.a || a.b != b.b || a.c != b.c || a.d != b.d || a.tx != b.tx || a.ty != b.ty;
  };
  struct Held {
    size_t bone;
    BoneConstraintType type;
    int depth;
    float2 place;
    int on = -1;
    float2 local;
    /* A bone of its chain is one put back. */
    bool put_back = false;
    /* What it is on: a stretch between its chain's keys, held on its path. */
    const IKSolvedPose::Point *path = nullptr;
    /* And its chain is too short to reach it there. */
    bool short_of = false;
    /* It is between keys here, one of them past frame 0. */
    bool keyed_elsewhere = false;
    /* The bones at its chain's base that the move had (chain_shared). */
    size_t shared = 0;
  };
  std::vector<Held> held;
  for (size_t i = 0; i < n; i++) {
    for (const BoneConstraint &c : armature.bones[i].constraints) {
      if ((c.type != BoneConstraintType::IKEnd && c.type != BoneConstraintType::IKBase) || !c.enabled ||
          c.pin == IK_PIN_NONE || (i == skip && c.type == skip_type) || (only && !(*only)[i]))
      {
        continue;
      }
      if (c.type == BoneConstraintType::IKBase && !bone_find(armature, armature.bones[i].parent)) {
        continue;
      }
      const std::vector<size_t> chain = armature_ik_chain(armature, i, c.type);
      const size_t shared = chain_shared(chain, moved, skip < n);
      if (shared == chain.size()) {
        continue;
      }
      const auto pinned_to = c.pin > 0.0f ? index.find(uint64_t(c.pin)) : index.end();
      /* (One put back where its own values had it is off its path all the same.) */
      const bool chain_put_back = std::any_of(chain.begin(), chain.end(), [&](size_t j) { return j < put_back.size() && put_back[j]; });
      if (!chain_put_back && std::none_of(chain.begin(), chain.end(), reached) && !reached(i) &&
          (pinned_to == index.end() || !reached(size_t(pinned_to->second))))
      {
        /* (What is above it changed, and came out where it was on this frame alone: the keys made of that change it on a frame the
         * chain is keyed on too, and so its path. Held here then.) */
        bool above = false;
        for (int at = int(chain.back()), depth = 0; at >= 0 && depth < 256 && !above; depth++) {
          const Bone &a = armature.bones[size_t(at)], &b = original[size_t(at)];
          above = a.position != b.position || a.angle != b.angle || a.scale != b.scale;
          const auto it = index.find(a.parent);
          at = it == index.end() || it->second == at ? -1 : it->second;
        }
        const auto on = std::find_if(played.points.begin(), played.points.end(),
                                     [&](const IKSolvedPose::Point &p) { return p.bone == i && p.type == c.type; });
        if (!above || on == played.points.end() || on->frames.back() <= 0) {
          continue;
        }
      }
      int depth = 0;
      for (int at = int(i); at >= 0 && depth < 256; depth++) {
        const auto it = index.find(armature.bones[at].parent);
        at = it == index.end() || it->second == at ? -1 : it->second;
      }
      Held h{i, c.type, (c.type == BoneConstraintType::IKBase ? 0 : 1000) + depth,
             armature_ik_point(armature, was, i, c.type)};
      h.put_back = chain_put_back;
      const auto path = std::find_if(played.points.begin(), played.points.end(),
                                     [&](const IKSolvedPose::Point &p) { return p.bone == i && p.type == c.type; });
      h.shared = shared;
      /* (One whose chain the move is keyed on stands by its own values here, as near its pin as they get.) */
      h.path = path != played.points.end() && !h.put_back && shared == 0 ? &*path : nullptr;
      h.keyed_elsewhere = path != played.points.end() && path->frames.back() > 0;
      if (h.path && distance(h.path->goal, h.place) > 1e-4f) {
        h.short_of = true;
        h.place = h.path->goal;
      }
      if (c.pin > 0.0f) {
        if (const auto it = index.find(uint64_t(c.pin)); it != index.end()) {
          h.on = it->second;
          h.local = was[size_t(h.on)].pose.inverted().apply(h.place);
        }
      }
      held.push_back(h);
    }
  }
  std::stable_sort(held.begin(), held.end(), [](const Held &a, const Held &b) { return a.depth < b.depth; });
  /* Whether its path holds it where it was with the bones as they are now. */
  const auto stays_by_itself = [&](const Held &h, float2 goal) {
    if (!h.path) {
      return false;
    }
    Layer now;
    now.type = armature.type;
    now.pose_frame = armature.pose_frame;
    now.bones = armature.bones;
    if (after == HoldAfter::AroundKeyed) {
      if (h.path->frames.back() > 0) {
        /* The key made around it moves the body on the chain's own keys too, and so the way between them. */
        return false;
      }
      /* Keyed here, the bones around are on frame 0 as they were. */
      for (size_t j = 0; j < n; j++) {
        now.bones[j].outer_keyed = original[j].outer_keyed;
      }
    }
    return distance(armature_ik_point(now, armature_keyed_pose(now, false), h.bone, h.type), goal) < 1e-4f;
  };
  /* A pinned IK Base goes on holding what the chain hangs from on its own path: reached for by the chain's own values, the point is
   * where it would be without that. */
  const bool based = std::any_of(original.begin(), original.end(), [](const Bone &b) {
    const BoneConstraint *c = bone_ik_base(b);
    return c && c->pin != IK_PIN_NONE;
  });
  const auto as_unheld = [&](const Held &h, float2 at) {
    const std::vector<size_t> chain = based ? armature_ik_chain(armature, h.bone, h.type) : std::vector<size_t>();
    const auto up = chain.empty() ? index.end() : index.find(armature.bones[chain.back()].parent);
    if (up == index.end()) {
      return at;
    }
    const Transform2D shown = armature_keyed_pose(armature, false)[size_t(up->second)].pose;
    return std::abs(linear_det(shown)) < 1e-12f ? at :
                                                  ik_fk_pose(armature)[size_t(up->second)].pose.apply(shown.inverted().apply(at));
  };
  std::vector<bool> stood(n);
  for (const Held &h : held) {
    float2 goal = h.place;
    if (h.on >= 0) {
      goal = ik_fk_pose(armature)[size_t(h.on)].pose.apply(h.local);
    }
    const float2 goal_shown = goal;
    goal = as_unheld(h, goal);
    /* There already (a chain put back whole with its hand): left as it is. */
    if (distance(armature_ik_point(armature, ik_fk_pose(armature), h.bone, h.type), goal) < 1e-6f) {
      /* But for a chain keyed on another frame, where the keys made of the move may have it elsewhere, and so its path here: it
       * gets a key of its own to stand on. A channel is keyed where its value changed, so by a hair that doesn't show (and more
       * than unmoved_values_keep takes for none). */
      if (h.keyed_elsewhere) {
        for (const size_t j : armature_ik_chain(armature, h.bone, h.type)) {
          armature.bones[j].angle += 1.5e-5f;
        }
      }
      continue;
    }
    /* Out of reach, its path goes on holding it as near as it gets: keyed there, the hand would be off its pin on this frame's
     * key, and so on every frame up to the next. */
    if (h.short_of && !stretch) {
      continue;
    }
    if (after != HoldAfter::Own && stays_by_itself(h, goal_shown)) {
      continue;
    }
    IKReach how;
    how.soft = false;
    how.stretch = stretch;
    how.more = -int(h.shared);
    std::vector<Bone> keyed = h.path && !stretch ? armature.bones : std::vector<Bone>();
    /* Another arm that shares a bone with it and is too short for its own pin isn't held after it, but stands with that bone keyed:
     * both from where they show. */
    const std::vector<size_t> chain = armature_ik_chain(armature, h.bone, h.type);
    const bool shares = h.path && std::any_of(held.begin(), held.end(), [&](const Held &o) {
      return o.short_of && !stretch && std::any_of(o.path->chain.begin(), o.path->chain.end(), [&](size_t j) {
               return !stood[j] && std::find(chain.begin(), chain.end(), j) != chain.end();
             });
    });
    if (shares) {
      std::vector<bool> its(n);
      for (const size_t j : chain) {
        its[j] = true;
      }
      const std::vector<Bone> taken = ik_turns_taken_in(before, original, its, true);
      for (size_t j = 0; j < n; j++) {
        if (!stood[j] && taken[j].angle != original[j].angle) {
          armature.bones[j].angle += taken[j].angle - original[j].angle;
          armature.bones[j].ik_turned.by += taken[j].ik_turned.by - original[j].ik_turned.by;
          stood[j] = true;
        }
      }
      goal = as_unheld(h, goal_shown);
    }
    armature_ik_reach(armature, h.bone, h.type, goal, how);
    if (!keyed.empty() && distance(armature_ik_point(armature, ik_fk_pose(armature), h.bone, h.type), goal) > 1e-4f) {
      armature.bones = std::move(keyed);
    }
  }
}

void armature_ik_hold(Layer &armature, const std::vector<Bone> &original, size_t skip, BoneConstraintType skip_type,
                      bool stretch, const std::vector<bool> &put_back, const std::vector<bool> *only)
{
  if (t_ik_unkeyed) {
    ik_points_hold_unkeyed(armature, original, skip, skip_type, stretch, put_back, {}, only);
    return;
  }
  ik_points_hold(armature, original, skip, skip_type, stretch, put_back, HoldAfter::Own, only);
}

void armature_ik_clear_hold(Layer &armature, const std::vector<Bone> &original, bool scale, const std::vector<bool> &put_back)
{
  if (armature.pose_frame == 0 || original.size() != armature.bones.size()) {
    return;
  }
  if (scale) {
    const std::vector<BonePose> was = bones_full_pose(original, false, armature.pose_frame, nullptr);
    for (size_t i = 0; i < armature.bones.size(); i++) {
      const BoneConstraint *c = bone_ik_end(armature.bones[i]);
      if (!c || !c->enabled || c->pin == IK_PIN_NONE) {
        continue;
      }
      const std::vector<size_t> chain = armature_ik_chain(armature, i, BoneConstraintType::IKEnd);
      if (std::none_of(chain.begin(), chain.end(),
                       [&](size_t j) { return armature.bones[j].scale != original[j].scale; }))
      {
        continue;
      }
      IKReach how;
      how.soft = false;
      armature_ik_reach(armature, i, BoneConstraintType::IKEnd, armature_ik_point(armature, was, i, BoneConstraintType::IKEnd),
                        how);
    }
  }
  armature_ik_hold(armature, original, armature.bones.size(), BoneConstraintType::IKEnd, false, put_back);
}

/* Why IK End `end` (a bone) can't be pinned to bone `to` ("" when it can): a bone its chain moves would carry its own
 * goal, and one that already follows this end (through other ends pinned to bones) would chase it round. */
std::string armature_ik_pin_refusal(const Layer &armature, const Bone &end, const Bone &to)
{
  const auto index_of = [&](const Bone &b) { return size_t(&b - armature.bones.data()); };
  const auto moved_by = [&](const Bone &e) {
    std::vector<size_t> out;
    const BoneConstraint *c = bone_ik_end(e);
    const std::vector<size_t> chain = armature_ik_chain(armature, index_of(e),
                                                        c ? BoneConstraintType::IKEnd : BoneConstraintType::IKBase);
    if (chain.empty()) {
      return out;
    }
    const uint64_t top = armature.bones[chain.back()].id;
    for (size_t j = 0; j < armature.bones.size(); j++) {
      if (bone_is_descendant(armature, armature.bones[j].id, top)) {
        out.push_back(j);
      }
    }
    return out;
  };
  const auto moves = [&](const Bone &e, const Bone &b) {
    const std::vector<size_t> m = moved_by(e);
    return std::find(m.begin(), m.end(), index_of(b)) != m.end();
  };
  if (moves(end, to)) {
    return to.name + " moves with " + end.name + "'s chain";
  }
  std::set<uint64_t> seen;
  const std::function<bool(const Bone &)> follows = [&](const Bone &x) {
    for (const Bone &e2 : armature.bones) {
      const BoneConstraint *c2 = bone_ik_end(e2);
      if (!c2 || !moves(e2, x)) {
        continue;
      }
      if (&e2 == &end) {
        return true;
      }
      if (c2->pin > 0.0f && seen.insert(e2.id).second) {
        if (const Bone *t = bone_find(armature, uint64_t(c2->pin)); t && follows(*t)) {
          return true;
        }
      }
    }
    return false;
  };
  return follows(to) ? to.name + " already follows " + end.name : std::string();
}

std::vector<int> armature_ik_frames(const Layer &armature, size_t i)
{
  const BoneConstraint *c = i < armature.bones.size() ? bone_ik_end(armature.bones[i]) : nullptr;
  if (!c) {
    return {};
  }
  const std::map<uint64_t, int> index = bones_index(armature.bones);
  const int e = ik_point_bone(armature.bones, index, int(i), c->ik_head);
  if (e < 0) {
    return {};
  }
  return ik_pin_frames(armature.bones, ik_point_chain(armature.bones, index, e), *c);
}

bool armature_ik_stretch_at(const Layer &armature, size_t i, int frame, int &k0, int &k1)
{
  k0 = k1 = -1;
  for (const int k : armature_ik_frames(armature, i)) {
    if (k <= frame) {
      k0 = k;
    }
    else if (k1 < 0) {
      k1 = k;
    }
  }
  return k0 >= 0 && k1 >= 0;
}

/* The bone layer's IK Ends: each bone with one, its point's bone and chain. */
template<typename F> static void ik_end_paths(const std::vector<Bone> &bones, F &&f)
{
  const std::map<uint64_t, int> index = bones_index(bones);
  for (int i = 0; i < int(bones.size()); i++) {
    const BoneConstraint *c = bone_ik_end(bones[size_t(i)]);
    const int e = c ? ik_point_bone(bones, index, i, c->ik_head) : -1;
    if (e < 0) {
      continue;
    }
    const std::vector<int> chain = ik_point_chain(bones, index, e);
    if (!chain.empty()) {
      f(i, *c, e, chain, index);
    }
  }
}

/* The keyed poses of `bones` on each frame asked, kept for the call. */
using IKKeptPoses = std::map<std::pair<int, bool>, std::vector<BonePose>>;
static IKKeyedPose ik_keyed_poses(const std::vector<Bone> &bones, IKKeptPoses &kept)
{
  return [&bones, &kept](int k, bool own) -> const std::vector<BonePose> & {
    const auto it = kept.find({k, own});
    if (it != kept.end()) {
      return it->second;
    }
    /* As bones_full_pose's own keyed poses: the keys alone, no pins (a key's pose stands on its frame). */
    PoseExtras ek;
    ek.frame = k;
    return kept.emplace(std::pair{k, own}, bones_pose(bones_keyed_at(bones, k, own), false, ek)).first->second;
  };
}

Channel<float2> armature_ik_path(const Layer &armature, size_t i)
{
  Channel<float2> out = Channel<float2>::traced_place();
  IKKeptPoses kept;
  const IKKeyedPose keyed = ik_keyed_poses(armature.bones, kept);
  ik_end_paths(armature.bones, [&](int b, const BoneConstraint &c, int e, const std::vector<int> &chain,
                                   const std::map<uint64_t, int> &index) {
    if (size_t(b) == i) {
      out = ik_path_build(armature.bones, index, c, e, chain, ik_pin_frames(armature.bones, chain, c),
                          std::numeric_limits<float>::quiet_NaN(), keyed);
    }
  });
  return out;
}

bool armature_ik_fk_fit(Layer &armature, size_t i, int frame)
{
  if (frame < 0) {
    return false;
  }
  struct Fit {
    int k0, k1;
    std::map<int, float2> want;
  };
  std::vector<Fit> fits;
  IKKeptPoses kept;
  const IKKeyedPose keyed = ik_keyed_poses(armature.bones, kept);
  ik_end_paths(armature.bones, [&](int b, const BoneConstraint &c, int e, const std::vector<int> &chain,
                                   const std::map<uint64_t, int> &) {
    if (size_t(b) != i || ik_chain_in_action(armature.bones, chain, c)) {
      return;
    }
    const std::vector<Key<float2>> &keys = c.path_keys.keys;
    /* On a key the stretches either side (a handle there shapes both), between keys the one it is in. */
    std::vector<std::pair<int, int>> stretches;
    for (size_t k = 1; k < keys.size(); k++) {
      const int k0 = keys[k - 1].frame, k1 = keys[k].frame;
      if ((frame >= k0 && frame <= k1)) {
        stretches.emplace_back(k0, k1);
      }
    }
    for (const auto &[k0, k1] : stretches) {
      const float pin = ik_pin_at(c, k0);
      if (pin != IK_PIN_NONE || ik_fk_stretch_shaped(c.path_keys, k0, k1)) {
        continue;
      }
      /* Where the bones' keys take the point (the bone layer's space, None's as Scene's), frame by frame. */
      Fit fit{k0, k1, {}};
      for (int f = k0; f <= k1; f++) {
        fit.want[f] = keyed(f, chain_comes(armature.bones, chain, f))[size_t(e)].tail;
      }
      fits.push_back(std::move(fit));
    }
  });
  if (fits.empty()) {
    return false;
  }
  for (BoneConstraint &c : armature.bones[i].constraints) {
    if (c.type != BoneConstraintType::IKEnd || !c.enabled) {
      continue;
    }
    std::vector<Key<float2>> &keys = c.path_keys.keys;
    for (const Fit &fit : fits) {
      Key<float2> *a = c.path_keys.key_at(fit.k0), *b = c.path_keys.key_at(fit.k1);
      if (!a || !b) {
        continue;
      }
      /* The stretch fitted alone (handles and Custom timing running it through each frame as it went), so shaping
       * it starts from the arc it showed, not from the straight way between its keys. */
      std::vector<Key<float2>> pair = {*a, *b};
      keys_fit_path(pair, fit.want, false);
      const auto take = [&](Key<float2> &k, bool out, const Key<float2> &from) {
        key_path_handles_freeze(keys, size_t(&k - keys.data()));
        k.path_handles = PathHandles::Broken;
        (out ? k.path_out : k.path_in) = out ? from.path_out : from.path_in;
      };
      take(*a, true, pair[0]);
      take(*b, false, pair[1]);
      /* Its own Use Handles on; the stretches either side keep theirs. */
      b->use_handles = true;
      b->interp = pair[1].interp;
      b->timing = pair[1].timing;
    }
    break;
  }
  return true;
}

bool armature_ik_paths_sync(Layer &armature)
{
  bool changed = false;
  IKKeptPoses kept;
  const IKKeyedPose keyed = ik_keyed_poses(armature.bones, kept);
  std::vector<std::pair<int, Channel<float2>>> made;
  ik_end_paths(armature.bones, [&](int b, const BoneConstraint &c, int e, const std::vector<int> &chain,
                                   const std::map<uint64_t, int> &index) {
    const std::vector<int> frames = ik_pin_frames(armature.bones, chain, c);
    /* Keys moved along (as many as before, on other frames): each keeps what it had, in order. */
    BoneConstraint moved = c;
    if (frames.size() == c.path_keys.keys.size()) {
      for (size_t k = 0; k < frames.size(); k++) {
        moved.path_keys.keys[k].frame = frames[k];
      }
    }
    Channel<float2> path = ik_path_build(armature.bones, index, moved, e, chain, frames,
                                         std::numeric_limits<float>::quiet_NaN(), keyed);
    /* Picked as the path's keys are: a key is picked where the chain's (or Pinned To's) key is, so Use Handles and
     * the handle types reach the shape the path keeps here. */
    for (Key<float2> &k : path.keys) {
      bool picked = false;
      const auto look = [&](const auto &ch) {
        const auto *o = ch.key_at(k.frame);
        picked = picked || (o && o->selected);
      };
      for (const int j : chain) {
        const Bone &cb = armature.bones[size_t(j)];
        look(cb.position_keys);
        look(cb.angle_keys);
        look(cb.scale_keys);
      }
      look(c.pin_keys);
      k.selected = picked;
    }
    made.emplace_back(b, std::move(path));
  });
  for (auto &[b, path] : made) {
    for (BoneConstraint &c : armature.bones[size_t(b)].constraints) {
      if (c.type == BoneConstraintType::IKEnd && c.enabled) {
        if (!(c.path_keys.keys == path.keys)) {
          c.path_keys.keys = std::move(path.keys);
          changed = true;
        }
        break;
      }
    }
  }
  return changed;
}

bool ik_paths_editable(const Document &doc, uint64_t armature)
{
  return doc.action.empty() || !layer_inside(doc, armature, doc.action_layer);
}

bool document_ik_paths_sync(Document &doc)
{
  OANIM_PROFILE("document_ik_paths_sync");
  bool changed = false;
  for (const Layer *l : document_layers_flat(doc)) {
    if (!l->is_bone_layer() || !ik_paths_editable(doc, l->id) ||
        std::none_of(l->bones.begin(), l->bones.end(), [](const Bone &b) { return bone_ik_end(b) != nullptr; }))
    {
      continue;
    }
    changed |= armature_ik_paths_sync(*const_cast<Layer *>(l));
  }
  return changed;
}

Transform2D armature_ik_path_space(const Layer &armature, size_t i, int frame)
{
  Transform2D out;
  IKKeptPoses kept;
  const IKKeyedPose keyed = ik_keyed_poses(armature.bones, kept);
  ik_end_paths(armature.bones, [&](int b, const BoneConstraint &c, int, const std::vector<int> &chain,
                                   const std::map<uint64_t, int> &index) {
    if (size_t(b) == i) {
      const float pin = ik_pin_at(c, frame);
      out = ik_pin_space(armature.bones, index, chain, pin, keyed(frame, true));
    }
  });
  return out;
}

float2 armature_ik_point_at(const Layer &armature, size_t i, int frame)
{
  std::vector<Bone> at = armature.bones;
  for (Bone &b : at) {
    b.position = bone_position_at(b, frame, false);
    b.angle = bone_angle_at(b, frame, false);
    if (b.scale_keys.animated()) {
      b.scale = b.scale_keys.evaluate(frame);
    }
    for (BoneConstraint &c : b.constraints) {
      if (c.pin_keys.animated()) {
        c.pin = c.pin_keys.evaluate(frame);
      }
    }
  }
  Layer copy;
  copy.bones = std::move(at);
  const std::vector<BonePose> poses = bones_full_pose(copy.bones, frame == 0, frame, nullptr);
  return armature_ik_point(copy, poses, i, BoneConstraintType::IKEnd);
}

float2 armature_limit_way(const Layer &armature, const std::vector<BonePose> &poses, size_t i, float turn,
                          bool setup_frame)
{
  const Bone &bone = armature.bones[i];
  const float angle = bone.setup_angle + turn;
  return bone_axes_inverse(armature, bone, bone_pose_find(poses, bone.parent), setup_frame)
      .inverted()
      .apply_vector({std::cos(angle), std::sin(angle)});
}

float armature_limit_turn(const Layer &armature, const std::vector<BonePose> &poses, size_t i, float2 way, float near,
                          bool setup_frame)
{
  const Bone &bone = armature.bones[i];
  const Transform2D to_axes = bone_axes_inverse(armature, bone, bone_pose_find(poses, bone.parent), setup_frame);
  const float2 own = to_axes.apply_vector(way);
  return near + wrap_pi(direction_angle(own) - bone.setup_angle - near);
}

bool armature_limit_end_toward(Layer &armature, size_t i, size_t index, bool max, float2 at, bool setup_frame)
{
  if (i >= armature.bones.size() || index >= armature.bones[i].constraints.size() ||
      armature.bones[i].constraints[index].type != BoneConstraintType::LimitAngle)
  {
    return false;
  }
  const std::vector<BonePose> poses = armature_pose(armature, setup_frame);
  const float2 d = at - poses[i].head;
  if (!(length(d) > 1e-9f)) {
    return false;
  }
  BoneConstraint &c = armature.bones[i].constraints[index];
  float &end = max ? c.max_angle : c.min_angle;
  float v = armature_limit_turn(armature, poses, i, d, end, setup_frame);
  v = max ? std::max(v, c.min_angle + 0.05f) : std::min(v, c.max_angle - 0.05f);
  v = std::clamp(v, -2.0f * PI, 2.0f * PI);
  if (v == end) {
    return false;
  }
  end = v;
  return true;
}

bool armature_ik_clear_scale(Layer &armature, size_t i)
{
  const std::vector<Bone> was = armature.bones;
  for (const size_t j : armature_ik_chain(armature, i, BoneConstraintType::IKEnd)) {
    Bone &x = armature.bones[j];
    x.scale = x.setup_scale + x.scale_keys.from_action_bones;
  }
  armature_ik_hold(armature, was, i, BoneConstraintType::IKEnd);
  return !(armature.bones == was);
}

const BonePose *bone_pose_find(const std::vector<BonePose> &poses, uint64_t id)
{
  for (const BonePose &p : poses) {
    if (p.id == id) {
      return &p;
    }
  }
  return nullptr;
}

bool bone_takes_attach(const Layer &armature, uint64_t bone)
{
  const Bone *b = bone_find(armature, bone);
  return b && b->type == BoneType::Regular;
}

Transform2D bone_follow_skin(const Layer &armature, const std::vector<BonePose> &poses, const BonePose &bone,
                             BoneAttach attach, BoneAttachTurn turn)
{
  const Bone *b = attach == BoneAttach::Body ? nullptr : bone_find(armature, bone.id);
  if (!b || b->type != BoneType::Regular) {
    return bone.skin;
  }
  /* The end in the bone's own frame (its length along x), where it was and where it is. */
  const float2 end_local = attach == BoneAttach::Head ? float2(0.0f, 0.0f) : float2(b->length, 0.0f);
  const float2 was = bone.setup.apply(end_local), now = bone.pose.apply(end_local);
  /* Turned over (its own size, or that of one above it, below 0), as its Body has it: across it, or along it where its length is
   * what is below 0, which has it point the other way without a turn. */
  const auto flipped = [](const BonePose &p) {
    const auto over = [](const Transform2D &t) { return t.a * t.d - t.b * t.c < 0.0f; };
    return over(p.setup) != over(p.pose);
  };
  const bool over = flipped(bone);
  const bool lengthwise = over && b->scale.y * b->setup_scale.y < 0.0f;
  /* A bone's length's way, as it shows (a stretched parent's skew included). */
  const auto way = [](const Transform2D &t, const Bone &of) {
    return t.apply_vector({of.length > 1e-7f ? of.length : 1.0f, 0.0f});
  };
  /* How far a pose turned a bone from its setup. */
  const auto turned = [&](const BonePose &p, const Bone &of) {
    return wrap_pi(direction_angle(way(p.pose, of)) - direction_angle(way(p.setup, of)));
  };
  Transform2D flip;
  if (over) {
    const float along = direction_angle(way(bone.setup, *b));
    flip = Transform2D::rotate(along) * Transform2D::scaling(lengthwise ? float2(-1.0f, 1.0f) : float2(1.0f, -1.0f)) *
           Transform2D::rotate(-along);
  }
  float angle = 0.0f;
  if (turn != BoneAttachTurn::None) {
    angle = turned(bone, *b);
    if (lengthwise) {
      angle = wrap_pi(angle - PI);
    }
    if (turn == BoneAttachTurn::Half) {
      /* The bone meeting it at that end: its parent at a connected head, its first connected child at the tail. */
      const Bone *other = nullptr;
      if (attach == BoneAttach::Head) {
        other = b->connected && b->parent != b->id ? bone_find(armature, b->parent) : nullptr;
      }
      else {
        for (const Bone &c : armature.bones) {
          if (c.parent == b->id && c.id != b->id && c.connected) {
            other = &c;
            break;
          }
        }
      }
      const BonePose *op = other && other->type == BoneType::Regular ? bone_pose_find(poses, other->id) : nullptr;
      if (op) {
        /* (Both turned over: what the one turned past where the other's move takes it.) */
        const float past = over && flipped(*op) ?
                               direction_angle(way(op->pose, *other)) -
                                   direction_angle((Transform2D::rotate(angle) * flip).apply_vector(way(op->setup, *other))) :
                               turned(*op, *other) - angle;
        angle += 0.5f * wrap_pi(past);
      }
    }
  }
  const Transform2D skin = over ? Transform2D::rotate(angle) * flip : Transform2D::rotate(angle);
  return Transform2D::translate(now) * skin * Transform2D::translate(-was);
}

Bone *bone_find(Layer &armature, uint64_t id)
{
  for (Bone &b : armature.bones) {
    if (b.id == id && id != 0) {
      return &b;
    }
  }
  return nullptr;
}

const Bone *bone_find(const Layer &armature, uint64_t id)
{
  return bone_find(const_cast<Layer &>(armature), id);
}

const Bone *bone_find_by_name(const Layer &armature, const std::string &name)
{
  for (const Bone &b : armature.bones) {
    if (b.name == name) {
      return &b;
    }
  }
  return nullptr;
}

bool bone_is_descendant(const Layer &armature, uint64_t id, uint64_t ancestor)
{
  for (int depth = 0; id != 0 && depth < 256; depth++) {
    if (id == ancestor) {
      return true;
    }
    const Bone *b = bone_find(armature, id);
    id = b ? b->parent : 0;
  }
  return false;
}

void bone_select(Bone &bone, bool select)
{
  bone.selected = bone.select_head = bone.select_tail = select;
}

void armature_deselect_all(Layer &armature)
{
  for (Bone &b : armature.bones) {
    bone_select(b, false);
  }
}

/* The joint flags alone, without the body. */
static bool head_joint(const Layer &armature, const Bone &bone)
{
  if (bone.select_head) {
    return true;
  }
  const Bone *parent = bone.connected ? bone_find(armature, bone.parent) : nullptr;
  return parent && parent->select_tail;
}

static bool tail_joint(const Layer &armature, const Bone &bone)
{
  if (bone.select_tail) {
    return true;
  }
  for (const Bone &child : armature.bones) {
    if (child.connected && child.parent == bone.id && child.select_head) {
      return true;
    }
  }
  return false;
}

bool bone_head_selected(const Layer &armature, const Bone &bone)
{
  if (bone.type == BoneType::Pin) {
    /* One point: either end picked is the pin, which moves whole (its hidden tip with it). */
    return bone.selected || head_joint(armature, bone) || tail_joint(armature, bone);
  }
  const Bone *parent = bone.connected ? bone_find(armature, bone.parent) : nullptr;
  return bone.selected || head_joint(armature, bone) || (parent && parent->selected);
}

bool bone_tail_selected(const Layer &armature, const Bone &bone)
{
  if (bone.type == BoneType::Pin) {
    return bone_head_selected(armature, bone);
  }
  if (bone.selected || tail_joint(armature, bone)) {
    return true;
  }
  for (const Bone &child : armature.bones) {
    if (child.connected && child.parent == bone.id && child.selected) {
      return true;
    }
  }
  return false;
}

void armature_flush_selection(Layer &armature)
{
  std::vector<bool> both(armature.bones.size());
  for (size_t i = 0; i < armature.bones.size(); i++) {
    both[i] = head_joint(armature, armature.bones[i]) && tail_joint(armature, armature.bones[i]);
  }
  for (size_t i = 0; i < armature.bones.size(); i++) {
    armature.bones[i].selected = both[i];
  }
}

/* Parents before children (a cycle is cut where it closes). */
static std::vector<int> bones_parents_first(const Layer &armature)
{
  std::vector<int> order;
  std::vector<int> state(armature.bones.size(), 0);
  std::map<uint64_t, int> index;
  for (int i = 0; i < int(armature.bones.size()); i++) {
    index[armature.bones[i].id] = i;
  }
  const auto visit = [&](auto &&self, int i) -> void {
    if (state[i] != 0) {
      return;
    }
    state[i] = 1;
    if (auto it = index.find(armature.bones[i].parent); it != index.end()) {
      self(self, it->second);
    }
    state[i] = 2;
    order.push_back(i);
  };
  for (int i = 0; i < int(armature.bones.size()); i++) {
    visit(visit, i);
  }
  return order;
}

void armature_set_joints(Layer &armature, const std::map<uint64_t, std::pair<float2, float2>> &targets,
                         const std::map<uint64_t, float> *world_angles)
{
  const std::vector<BonePose> poses = armature_pose(armature);
  const size_t n = armature.bones.size();
  std::map<uint64_t, int> index;
  for (int i = 0; i < int(n); i++) {
    index[armature.bones[i].id] = i;
  }
  std::vector<float2> head(n), tail(n);
  std::vector<bool> changed(n, false);
  const std::vector<int> order = bones_parents_first(armature);
  for (const int i : order) {
    const Bone &b = armature.bones[i];
    const auto parent = index.find(b.parent);
    const bool has_parent = parent != index.end() && parent->second != i;
    head[i] = poses[i].head;
    tail[i] = poses[i].tail;
    if (auto it = targets.find(b.id); it != targets.end()) {
      head[i] = it->second.first;
      tail[i] = it->second.second;
      /* Only a bone that has somewhere else to be is rebuilt: one already there keeps its numbers
       * exactly (rebuilding would round them, and mirror editing would take that for a move). */
      const auto w = world_angles ? world_angles->find(b.id) : decltype(world_angles->end()){};
      const bool turns = world_angles && w != world_angles->end() &&
                         std::abs(wrap_pi(w->second - transform_angle(poses[i].pose))) > 1e-6f;
      changed[i] = distance(head[i], poses[i].head) > 1e-7f || distance(tail[i], poses[i].tail) > 1e-7f || turns;
    }
    if (b.connected && has_parent) {
      head[i] = tail[parent->second];
      changed[i] = changed[i] || distance(head[i], poses[i].head) > 1e-9f;
    }
  }
  /* Rebuild parents first: a bone below a changed one is measured again from its parent's new
   * frame, so it stays where it was. */
  std::vector<Transform2D> frame(n);
  std::vector<bool> redo(n, false);
  for (const int i : order) {
    Bone &b = armature.bones[i];
    const auto parent = index.find(b.parent);
    const bool has_parent = parent != index.end() && parent->second != i;
    const Transform2D parent_frame = has_parent ? frame[parent->second] : bone_outer_frame(b, true);
    redo[i] = changed[i] || (has_parent && redo[parent->second]);
    if (redo[i]) {
      const Transform2D to_parent = parent_frame.inverted();
      const float2 h = to_parent.apply(head[i]), t = to_parent.apply(tail[i]);
      b.position = h;
      if (distance(h, t) > 1e-7f) {
        /* Whole turns are kept: the nearest angle to the old one, so keys don't jump a turn. */
        float angle = angle_along(b, t - h);
        angle += 2.0f * PI * std::round((b.angle - angle) / (2.0f * PI));
        b.angle = angle;
      }
      else if (const auto w = world_angles ? world_angles->find(b.id) : decltype(world_angles->end()){};
               world_angles && w != world_angles->end())
      {
        /* In the parent's axes: one flipped has the angle run the other way. */
        float angle = angle_along(b, to_parent.apply_vector({std::cos(w->second), std::sin(w->second)}));
        angle += 2.0f * PI * std::round((b.angle - angle) / (2.0f * PI));
        b.angle = angle;
      }
      b.length = distance(h, t) / std::max(std::abs(b.scale.y), 1e-6f);
    }
    frame[i] = parent_frame * bone_local(b.position, b.angle, b.scale);
  }
}

/* The setup frame edits the rig as an edit mode: only the joints being moved move. After a
 * transform worked the bones out from `original` (carrying children along with their parents),
 * each bone end not in `moves` (head, tail) goes back where it was, and a connected bone's head
 * stays on its parent's tail. */
static void hold_still_joints(Layer &armature, const std::vector<Bone> &original,
                              const std::vector<std::pair<bool, bool>> &moves, const std::vector<BonePose> *moved_to = nullptr)
{
  if (original.size() != armature.bones.size() || moves.size() != original.size()) {
    return;
  }
  const std::vector<BonePose> now = moved_to && moved_to->size() == original.size() ? *moved_to : armature_pose(armature, true);
  std::vector<Bone> moved = std::move(armature.bones);
  armature.bones = original;
  const std::vector<BonePose> was = armature_pose(armature, true);
  std::map<uint64_t, std::pair<float2, float2>> targets;
  std::map<uint64_t, float> angles;
  for (size_t i = 0; i < original.size(); i++) {
    const auto [head, tail] = moves[i];
    targets[original[i].id] = {head ? now[i].head : was[i].head, tail ? now[i].tail : was[i].tail};
    angles[original[i].id] = transform_angle(head || tail ? now[i].pose : was[i].pose);
  }
  armature.bones = std::move(moved);
  armature_set_joints(armature, targets, &angles);
}

/* The picked ends: a selected bone's both, else whichever joint is selected (a connected bone's
 * head is its parent's tail). */
static std::vector<std::pair<bool, bool>> picked_joints(const Layer &armature)
{
  std::vector<std::pair<bool, bool>> moves;
  for (const Bone &b : armature.bones) {
    moves.push_back({b.selected || bone_head_selected(armature, b), b.selected || bone_tail_selected(armature, b)});
  }
  return moves;
}

/* The same where the move is one of places (G, S, the box): each picked end goes from where it rests to where `map` sends it, whatever
 * the bones it hangs from do to follow theirs. (Where they bring it there already it is left at that, its numbers as they are.) */
static void hold_mapped_joints(Layer &armature, const std::vector<Bone> &original, const std::function<float2(float2)> &map)
{
  if (original.size() != armature.bones.size()) {
    return;
  }
  const std::vector<BonePose> brought = armature_pose(armature, true);
  std::vector<Bone> moved = std::move(armature.bones);
  armature.bones = original;
  std::vector<BonePose> to = armature_pose(armature, true);
  armature.bones = std::move(moved);
  for (size_t i = 0; i < to.size(); i++) {
    BonePose &p = to[i];
    if (distance(brought[i].head, map(p.head)) < 1e-5f && distance(brought[i].tail, map(p.tail)) < 1e-5f) {
      p = brought[i];
      continue;
    }
    const float2 base = p.pose.apply({0.0f, 0.0f}), along = map(p.pose.apply({1.0f, 0.0f})) - map(base);
    p.head = map(p.head);
    p.tail = map(p.tail);
    p.pose = Transform2D::rotate(std::atan2(along.y, along.x));
  }
  hold_still_joints(armature, original, picked_joints(armature), &to);
}

/* Whether the bone is picked for G as a whole (its body or its base), or by its tip alone. A
 * connected bone's base is its parent's tip, so picking it aims the parent instead; but posed, a controller's G
 * moves its knob, wherever its box sits. */
static bool grabs_whole(const Bone &b, bool setup_frame)
{
  return (b.selected || b.select_head) && (!b.connected || (!setup_frame && bone_is_controller(b)));
}

static bool grabs_tip(const Layer &armature, const Bone &b, bool setup_frame)
{
  if (grabs_whole(b, setup_frame)) {
    return false;
  }
  if (b.select_tail) {
    return true;
  }
  /* Posing, a connected bone can't leave its parent's tip: G turns it to follow the mouse instead.
   * On the setup frame, grabbing it drags the parent's tip. */
  if (!setup_frame) {
    return b.connected && (b.selected || b.select_head);
  }
  for (const Bone &child : armature.bones) {
    if (child.connected && child.parent == b.id && (child.selected || child.select_head)) {
      return true;
    }
  }
  return false;
}

static bool bone_picked(const Bone &b)
{
  return b.selected || b.select_head || b.select_tail;
}

/* True when an ancestor of the bone passes the test. */
/* What a move moves: what's picked, but for what comes along with a bone in a bone layer around it. */
static bool bone_moves(const Bone &b)
{
  return bone_picked(b) && !b.outer_carried;
}

template<typename F> static bool ancestor_is(const Layer &armature, const Bone &bone, F &&test)
{
  const Bone *p = bone_find(armature, bone.parent);
  for (int depth = 0; p && depth < 256; depth++) {
    if (test(*p)) {
      return true;
    }
    p = bone_find(armature, p->parent);
  }
  return false;
}

/* Whether bone `b` goes along with a bone above it that passes the test. With `children_stay` one between them that isn't
 * picked stays where it is, and what hangs from it with it (but for a controller, whose box goes along). */
template<typename F> static bool goes_along(const Layer &armature, const Bone &b, bool children_stay, F &&test)
{
  if (!children_stay) {
    return ancestor_is(armature, b, test);
  }
  const Bone *p = bone_find(armature, b.parent);
  for (int depth = 0; p && depth < 256 && !test(*p); depth++) {
    p = bone_is_controller(*p) ? bone_find(armature, p->parent) : nullptr;
  }
  return p != nullptr;
}

bool bone_moves_along(const Layer &rig, const Bone *b, bool children_stay)
{
  if (!b || bone_picked(*b)) {
    return b != nullptr;
  }
  return (!children_stay || bone_is_controller(*b)) && goes_along(rig, *b, children_stay, bone_picked);
}

/* A connected child sits on its parent's tip, wherever that is now. */
static void seat_connected_children(Layer &armature)
{
  for (Bone &b : armature.bones) {
    if (const Bone *parent = b.connected ? bone_find(armature, b.parent) : nullptr) {
      b.position = {parent->length, 0.0f};
    }
  }
}

bool armature_clear_pose(Layer &armature, bool position, bool angle, bool scale)
{
  bool any = false;
  /* Back to the setup pose plus what action bone actions add now, so a bone an action bone moves goes back to
   * where that puts it (an action bone's own turn has no action bone part: it goes back to its rest). */
  for (Bone &b : armature.bones) {
    if (!bone_picked(b)) {
      continue;
    }
    if (position) {
      b.position = bone_position_from_transform(b, b.position_keys.from_action_bones);
    }
    if (angle) {
      b.angle = b.setup_angle + b.angle_keys.from_action_bones;
    }
    if (scale) {
      b.scale = b.setup_scale + b.scale_keys.from_action_bones;
    }
    any = true;
  }
  return any;
}

bool armature_any_picked(const Layer &armature)
{
  return std::any_of(armature.bones.begin(), armature.bones.end(), bone_picked);
}

std::vector<float2> armature_picked_heads(const Layer &armature, bool setup_frame)
{
  const std::vector<BonePose> poses = armature_keyed_pose(armature, setup_frame);
  std::vector<float2> heads;
  for (size_t i = 0; i < armature.bones.size(); i++) {
    if (bone_picked(armature.bones[i])) {
      /* A controller's knob is what moves and turns. */
      heads.push_back(poses[i].knob.apply({0, 0}));
    }
  }
  return heads;
}

/* Picked whole for Snap: both ends (a Pin's one point). */
static bool joints_whole(const Layer &armature, const Bone &b)
{
  return bone_head_selected(armature, b) && (b.type == BoneType::Pin || bone_tail_selected(armature, b));
}

std::vector<float2> armature_picked_joints(const Layer &armature)
{
  const std::vector<BonePose> poses = armature_pose(armature);
  std::vector<float2> joints;
  for (size_t i = 0; i < armature.bones.size(); i++) {
    const Bone &b = armature.bones[i];
    /* A connected base is its parent's tip, counted there. */
    const bool shared = b.connected && bone_find(armature, b.parent);
    if (!shared && bone_head_selected(armature, b)) {
      joints.push_back(poses[i].head);
    }
    if (b.type != BoneType::Pin && bone_tail_selected(armature, b)) {
      joints.push_back(poses[i].tail);
    }
  }
  return joints;
}

bool armature_active_joint(const Layer &armature, float2 &r_at)
{
  const Bone *b = bone_find(armature, armature.active_bone);
  if (!b) {
    return false;
  }
  const std::vector<BonePose> poses = armature_pose(armature);
  const BonePose &pose = poses[size_t(b - armature.bones.data())];
  const bool tip = b->type != BoneType::Pin && bone_tail_selected(armature, *b) && !bone_head_selected(armature, *b);
  r_at = tip ? pose.tail : pose.head;
  return true;
}

bool armature_snap_joints(Layer &armature, const std::function<float2(float2)> &target)
{
  const std::vector<BonePose> poses = armature_pose(armature);
  const size_t n = armature.bones.size();
  std::map<uint64_t, size_t> index;
  for (size_t i = 0; i < n; i++) {
    index[armature.bones[i].id] = i;
  }
  const auto parent_of = [&](const Bone &b) -> int {
    const auto it = index.find(b.parent);
    return it == index.end() || &armature.bones[it->second] == &b ? -1 : int(it->second);
  };
  std::vector<bool> whole(n);
  for (size_t i = 0; i < n; i++) {
    whole[i] = joints_whole(armature, armature.bones[i]);
  }
  /* A whole bone moves by its top whole connected ancestor's move, so a chain picked whole keeps its shape. */
  std::vector<float2> move(n);
  for (size_t i = 0; i < n; i++) {
    if (!whole[i]) {
      continue;
    }
    size_t top = i;
    for (int guard = 0; guard < int(n); guard++) {
      const Bone &b = armature.bones[top];
      const int p = b.connected ? parent_of(b) : -1;
      if (p < 0 || !whole[size_t(p)]) {
        break;
      }
      top = size_t(p);
    }
    move[i] = target(poses[top].head) - poses[top].head;
  }
  std::map<uint64_t, std::pair<float2, float2>> targets;
  for (size_t i = 0; i < n; i++) {
    const Bone &b = armature.bones[i];
    const bool head = bone_head_selected(armature, b);
    const bool tail = bone_tail_selected(armature, b);
    if (!head && !tail) {
      continue;
    }
    float2 h = poses[i].head, t = poses[i].tail;
    if (whole[i]) {
      h += move[i];
      t += move[i];
    }
    else {
      if (head) {
        /* A connected base is its parent's tip: where that goes. */
        const int p = b.connected ? parent_of(b) : -1;
        h = p >= 0 && whole[size_t(p)] ? poses[size_t(p)].tail + move[size_t(p)] : target(h);
      }
      if (tail) {
        float2 to = target(t);
        for (size_t k = 0; k < n; k++) {
          const Bone &child = armature.bones[k];
          if (whole[k] && child.connected && child.parent == b.id) {
            to = t + move[k];
            break;
          }
        }
        t = to;
      }
    }
    targets[b.id] = {h, t};
  }
  if (targets.empty()) {
    return false;
  }
  const std::vector<Bone> before = armature.bones;
  armature_set_joints(armature, targets);
  for (size_t i = 0; i < n; i++) {
    const Bone &a = before[i], &b = armature.bones[i];
    if (a.position != b.position || a.angle != b.angle || a.length != b.length) {
      return true;
    }
  }
  return false;
}

/* Posing: where a bone goes is worked out in the scene and brought back into its parent's space, which returns what
 * stayed as it was a little off. Within that it is what it was: a key for it would hold the bone where it only passes,
 * on its way from the key before. */
static void unmoved_values_keep(Bone &bone, const Bone &was)
{
  constexpr float NEAR = 1e-5f;
  if (std::abs(bone.angle - was.angle) < NEAR) {
    bone.angle = was.angle;
  }
  if (distance(bone.position, was.position) < NEAR) {
    bone.position = was.position;
  }
  if (distance(bone.scale, was.scale) < NEAR) {
    bone.scale = was.scale;
  }
}

static void unmoved_values_keep(Layer &armature, const std::vector<Bone> &original)
{
  for (size_t i = 0; i < armature.bones.size() && i < original.size(); i++) {
    unmoved_values_keep(armature.bones[i], original[i]);
  }
}

/* Each bone's angle as the last update of a drag left it (the start's when the bones aren't the
 * same ones): a turn picks its whole turns nearest to that, so dragging round past half a turn
 * from where the drag began keeps turning the same way instead of flipping back. */
static std::vector<float> turned_angles(const Layer &armature, const std::vector<Bone> &original)
{
  std::vector<float> angles(original.size());
  for (size_t i = 0; i < original.size(); i++) {
    const bool same = i < armature.bones.size() && armature.bones[i].id == original[i].id;
    angles[i] = same ? armature.bones[i].angle : original[i].angle;
  }
  return angles;
}

/* Keep Angle: what IK turned the ends of the points `wanted` by, now in the values of `r_bones`, noted for what hangs from those ends in a
 * bone layer of its own, which turns back as much. */
template<typename F>
static void ik_turns_note(std::vector<Bone> &r_bones, const IKSolvedPose &solved, const std::vector<BonePose> &shown, F &&wanted)
{
  for (size_t p = 0; p < solved.points.size(); p++) {
    if (wanted(p) && solved.points[p].type == BoneConstraintType::IKEnd) {
      const size_t end = solved.points[p].chain.front();
      r_bones[end].ik_turned.by += wrap_pi(transform_angle(shown[end].carry) - transform_angle(shown[end].carry * shown[end].kept));
    }
  }
}

/* `original` as a posing move that moves the bones in `moves` starts from it: with what IK turns on this frame taken into the chains it
 * is in. Once edited they stand by their own values, and a hand held by its pin sprang to where those put it. (A chain it isn't in is
 * held.) With no key to be made, only where every bone turned is keyed: a value never keyed goes to every frame. (`always`: there too,
 * the move giving them values of its own.) */
static std::vector<Bone> ik_turns_taken_in(const Layer &armature, const std::vector<Bone> &original, const std::vector<bool> &moves,
                                           bool always)
{
  std::vector<Bone> out = original;
  if (armature.pose_frame == 0 || std::none_of(moves.begin(), moves.end(), [](bool m) { return m; }) ||
      std::none_of(original.begin(), original.end(), [](const Bone &b) { return bone_ik_end(b) || bone_ik_base(b); }))
  {
    return out;
  }
  /* (Without the springs' sway, as a key has it: bones_full_pose.) */
  std::vector<Bone> still = original;
  bones_hang_still(still);
  IKSolvedPose solved;
  const std::vector<BonePose> shown = bones_full_pose(still, false, armature.pose_frame, nullptr, true, &solved);
  /* The chains the move is in, and those sharing a bone turned in one of them. */
  std::vector<bool> joined(solved.points.size()), turned(original.size());
  for (bool more = true; more;) {
    more = false;
    for (size_t p = 0; p < solved.points.size(); p++) {
      const IKSolvedPose::Point &point = solved.points[p];
      if (joined[p] || std::none_of(point.chain.begin(), point.chain.end(), [&](size_t j) { return moves[j] || turned[j]; })) {
        continue;
      }
      joined[p] = more = true;
      for (const std::vector<size_t> *bones : {&point.chain, &point.kept}) {
        for (const size_t j : *bones) {
          turned[j] = turned[j] || std::abs(solved.turns[j]) > 1e-7f;
        }
      }
    }
  }
  for (size_t j = 0; j < out.size(); j++) {
    if (turned[j] && !always && t_ik_unkeyed && !out[j].angle_keys.animated()) {
      return original;
    }
    out[j].angle += turned[j] ? solved.turns[j] : 0.0f;
  }
  ik_turns_note(out, solved, shown, [&](size_t p) { return bool(joined[p]); });
  return out;
}

/* A posing move's end: with `children_stay` what hangs from the bones moved put back first, then the pinned ends and bases the
 * move left alone back where they were. `placed`: the bones the move put where they go itself. */
static void posing_move_end(Layer &armature, const std::vector<Bone> &original, bool stretch, bool children_stay,
                            const std::vector<bool> &placed = {})
{
  std::vector<bool> put_back = children_stay ? armature_keep_children(armature, original, false, placed) : std::vector<bool>();
  put_back.resize(std::max(put_back.size(), placed.size()));
  for (size_t i = 0; i < placed.size(); i++) {
    put_back[i] = put_back[i] || placed[i];
  }
  armature_ik_hold(armature, original, armature.bones.size(), BoneConstraintType::IKEnd, stretch, put_back);
}

void armature_grab_selected(Layer &armature, const std::vector<Bone> &begun, float2 delta, bool setup_frame,
                            bool stretch, bool children_stay)
{
  stretch = stretch && !setup_frame;
  const std::vector<float> was_turned = turned_angles(armature, begun);
  armature.bones = begun;
  const auto moves = [&](const Bone &b) {
    return !b.outer_carried && (grabs_whole(b, setup_frame) || grabs_tip(armature, b, setup_frame));
  };
  std::vector<std::pair<size_t, bool>> todo;
  for (size_t i = 0; i < armature.bones.size(); i++) {
    const Bone &b = armature.bones[i];
    /* Children come along with a parent that moves or turns. */
    if (moves(b) && !goes_along(armature, b, children_stay, moves)) {
      todo.push_back({i, grabs_whole(b, setup_frame)});
    }
  }
  std::vector<bool> moving(armature.bones.size());
  for (const auto &[i, whole] : todo) {
    moving[i] = true;
  }
  const std::vector<Bone> original = setup_frame ? begun : ik_turns_taken_in(armature, begun, moving);
  armature.bones = original;
  const std::vector<BonePose> poses = armature_keyed_pose(armature, setup_frame);
  for (const auto &[i, whole] : todo) {
    Bone &b = armature.bones[i];
    const BonePose *parent = bone_pose_find(poses, b.parent);
    const Transform2D to_parent = poses[i].seat.inverted();
    /* Alt on a connected bone's body: it moves whole, its parent turning and stretching to reach its new base, the
     * bone keeping its angle in the scene. */
    if (stretch && b.connected && (b.selected || b.select_head) && parent && !bone_is_controller(b)) {
      Bone *p = bone_find(armature, b.parent);
      if (p && !p->outer_carried && !bone_is_controller(*p)) {
        const size_t pi = size_t(p - armature.bones.data());
        const Transform2D to_grand = bone_axes_inverse(armature, *p, bone_pose_find(poses, p->parent), false);
        const float2 head = to_grand.apply(poses[pi].head), tail = to_grand.apply(poses[pi].tail);
        const float2 goal = to_grand.apply(poses[i].head + delta);
        const float now = distance(tail, head), want = distance(goal, head);
        if (now > 1e-7f && want > 1e-7f) {
          p->angle += wrap_pi(direction_angle(goal - head) - direction_angle(tail - head));
          p->scale.y *= want / now;
          /* Its way in the scene as it was (the parent's stretch skews what it carries, so tried and corrected). */
          const float way = direction_angle(poses[i].tail - poses[i].head);
          for (int pass = 0; pass < 4; pass++) {
            const std::vector<BonePose> now_poses = armature_keyed_pose(armature, false);
            const float off = wrap_pi(way - direction_angle(now_poses[i].tail - now_poses[i].head));
            if (std::abs(off) < 1e-7f) {
              break;
            }
            b.angle += turn_in_axes(bone_axes_inverse(armature, b, &now_poses[pi], false).inverted(), b.angle, off);
          }
        }
        continue;
      }
    }
    if (whole && bone_is_controller(b) && !setup_frame) {
      controller_knob_move(b, poses[i], delta);
      continue;
    }
    if (whole) {
      b.position += to_parent.apply_vector(delta);
      continue;
    }
    /* The tip follows the mouse: the bone turns about its base, and on the setup frame it also
     * grows or shrinks (length isn't animated, so elsewhere it only turns). */
    const Transform2D to_axes = bone_axes_inverse(armature, b, parent, setup_frame);
    const float2 d = to_axes.apply_vector(poses[i].tail + delta - poses[i].head);
    if (length(d) > 1e-7f) {
      float angle = angle_along(b, d);
      angle += 2.0f * PI * std::round((was_turned[i] - angle) / (2.0f * PI));
      b.angle = angle;
    }
    if (setup_frame) {
      b.length = length(d) / std::max(std::abs(b.scale.y), 1e-6f);
    }
    else if (stretch) {
      /* Alt: the tip goes exactly to the mouse, the bone stretching. */
      const float now = length(to_axes.apply_vector(poses[i].tail - poses[i].head));
      if (now > 1e-7f && length(d) > 1e-7f) {
        b.scale.y *= length(d) / now;
      }
    }
  }
  /* The same whole turns as before the drag. */
  for (size_t i = 0; i < armature.bones.size() && i < was_turned.size(); i++) {
    float &angle = armature.bones[i].angle;
    angle += 2.0f * PI * std::round((was_turned[i] - angle) / (2.0f * PI));
  }
  if (setup_frame) {
    seat_connected_children(armature);
    hold_mapped_joints(armature, original, [&](float2 p) { return p + delta; });
  }
  else {
    posing_move_end(armature, original, stretch, children_stay);
    unmoved_values_keep(armature, original);
  }
}

void armature_bone_drag(Layer &armature, const std::vector<Bone> &begun, size_t index, BoneDragPart part,
                        float2 press, float2 mouse, bool stretch, bool children_stay)
{
  const std::vector<float> was_turned = turned_angles(armature, begun);
  armature.bones = begun;
  const size_t n = armature.bones.size();
  if (index >= n || bone_is_controller(armature.bones[index])) {
    return;
  }
  /* (By its body, stretched, it turns the bone it is on. Else that stays as it is.) */
  const uint64_t turned = stretch && part == BoneDragPart::Body ? armature_bone_drag_stays(armature, index, part) : 0;
  std::vector<bool> moving(n);
  for (size_t i = 0; i < n; i++) {
    moving[i] = i == index || (turned != 0 && armature.bones[i].id == turned);
  }
  const std::vector<Bone> original = ik_turns_taken_in(armature, begun, moving);
  armature.bones = original;
  const std::vector<BonePose> was = armature_keyed_pose(armature, false);
  const float2 move = mouse - press;
  const auto pose_now = [&] { return armature_keyed_pose(armature, false); };
  /* The poses now and the way from the scene into what bone k's position is in. */
  const auto parent_space = [&](size_t k, std::vector<BonePose> &r_now) {
    r_now = pose_now();
    return r_now[k].seat.inverted();
  };
  /* And into the axes its angle and stretch are in (its parent's without the parent's stretch). */
  const auto axes_space = [&](size_t k, std::vector<BonePose> &r_now) {
    r_now = pose_now();
    return bone_axes_inverse(armature, armature.bones[k], bone_pose_find(r_now, armature.bones[k].parent), false);
  };
  /* Bone k turned to point at `goal` (and with `grow`, stretched to reach it), its base where it is. Worked out in its
   * parent's space and tried again, as a stretched parent skews what it carries: without `grow` its length in the scene
   * is what is kept, so a bone turning under a stretched parent doesn't change length with the skew. */
  const auto aim = [&](size_t k, float2 goal, bool grow) {
    Bone &b = armature.bones[k];
    std::vector<BonePose> now = pose_now();
    if (!grow) {
      const float2 way = goal - now[k].head;
      const float len = distance(now[k].tail, now[k].head);
      if (length(way) < 1e-7f || len < 1e-7f) {
        return;
      }
      goal = now[k].head + way / length(way) * len;
    }
    for (int pass = 0; pass < 4; pass++) {
      const Transform2D to_axes = axes_space(k, now);
      const float2 h = to_axes.apply(now[k].head), t = to_axes.apply(now[k].tail), g = to_axes.apply(goal);
      const float have = distance(t, h), want = distance(g, h);
      if (have < 1e-7f || want < 1e-7f) {
        return;
      }
      const float off = wrap_pi(direction_angle(g - h) - direction_angle(t - h));
      /* Left alone when it would barely change, so a plain turn keys no stretch. */
      const float ratio = std::abs(want / have - 1.0f) < 1e-6f ? 1.0f : want / have;
      b.angle += off;
      b.scale.y *= ratio;
      if (std::abs(off) < 1e-6f && std::abs(ratio - 1.0f) < 1e-6f) {
        return;
      }
    }
  };
  /* Bone k with its base and tip at `head` and `tail` in the scene (a connected one's base stays on its parent). */
  const auto place = [&](size_t k, float2 head, float2 tail) {
    Bone &b = armature.bones[k];
    if (!b.connected) {
      std::vector<BonePose> now;
      for (int pass = 0; pass < 4; pass++) {
        const Transform2D to_parent = parent_space(k, now);
        const float2 off = head - now[k].head;
        if (length(off) < 1e-7f) {
          break;
        }
        b.position += to_parent.apply_vector(off);
      }
    }
    aim(k, tail, true);
  };
  const auto children = [&](size_t k) {
    std::vector<size_t> kids;
    const uint64_t id = armature.bones[k].id;
    for (size_t c = 0; c < n; c++) {
      if (armature.bones[c].parent == id && c != k) {
        kids.push_back(c);
      }
    }
    return kids;
  };
  /* Bone c and everything hanging from it. */
  const auto family_of = [&](size_t c) {
    std::vector<size_t> all{c};
    for (size_t at = 0; at < all.size(); at++) {
      for (const size_t k : children(all[at])) {
        if (std::find(all.begin(), all.end(), k) == all.end()) {
          all.push_back(k);
        }
      }
    }
    return all;
  };
  /* Where each bone a stretch would bend ends up in the scene (its base and tip), put there after: a stretched bone
   * carries the rest as one piece, as the mockup has it (otherwise they would stretch and skew with it). */
  std::vector<std::optional<std::pair<float2, float2>>> spot(n);
  const auto stay = [&](size_t c) {
    for (const size_t d : family_of(c)) {
      spot[d] = std::make_pair(was[d].head, was[d].tail);
    }
  };
  const auto shifted = [&](size_t c, float2 by) {
    for (const size_t d : family_of(c)) {
      spot[d] = std::make_pair(was[d].head + by, was[d].tail + by);
    }
  };
  Bone &b = armature.bones[index];
  Bone *parent = b.parent != 0 && b.parent != b.id ? bone_find(armature, b.parent) : nullptr;
  std::vector<BonePose> now;
  switch (part) {
    case BoneDragPart::Tip: {
      const float2 goal = was[index].tail + move;
      aim(index, goal, stretch);
      if (stretch) {
        /* Its connected children keep their tips, their bases riding its tip; the rest stay put. */
        for (const size_t c : children(index)) {
          if (armature.bones[c].connected) {
            spot[c] = std::make_pair(goal, was[c].tail);
            for (const size_t g : children(c)) {
              stay(g);
            }
          }
          else {
            stay(c);
          }
        }
      }
      break;
    }
    case BoneDragPart::Head:
      if (!stretch || b.connected) {
        b.position += parent_space(index, now).apply_vector(move);
      }
      else {
        place(index, was[index].head + move, was[index].tail);
        for (const size_t c : children(index)) {
          stay(c);
        }
      }
      break;
    case BoneDragPart::Body:
      if (stretch && b.connected && parent && !parent->outer_carried && !bone_is_controller(*parent)) {
        const size_t pi = size_t(parent - armature.bones.data());
        aim(pi, was[index].head + move, true);
        /* As it was in the scene, moved: its way and length kept, and all it carries. */
        aim(index, was[index].tail + move, true);
        for (const size_t c : children(index)) {
          shifted(c, move);
        }
        /* The parent's other connected children keep their tips; the rest stay put. */
        for (const size_t s : children(pi)) {
          if (s == index) {
            continue;
          }
          if (armature.bones[s].connected) {
            spot[s] = std::make_pair(was[index].head + move, was[s].tail);
            for (const size_t g : children(s)) {
              stay(g);
            }
          }
          else {
            stay(s);
          }
        }
      }
      else if (!parent && !stretch) {
        b.position += parent_space(index, now).apply_vector(move);
      }
      else {
        /* Turned by the angle the mouse went round its base; stretched by how much further (Alt), from a press not
         * right by the base. */
        const float2 head = was[index].head;
        const float2 from = press - head, to = mouse - head;
        const float reach = distance(was[index].tail, head);
        if (length(from) > 1e-6f && length(to) > 1e-6f) {
          const float turn = wrap_pi(direction_angle(to) - direction_angle(from));
          const float grow = stretch && length(from) > 0.1f * reach ? length(to) / length(from) : 1.0f;
          const float2 tail = head + rotate(was[index].tail - head, turn) * grow;
          /* Its children hang from it unstretched (BonePose::carry), as the mockup carries them. */
          aim(index, tail, stretch);
        }
      }
      break;
  }
  /* What the stretch carries, put where the mockup has it, parents first. */
  std::vector<bool> placed(n);
  for (size_t k = 0; k < n; k++) {
    placed[k] = spot[k].has_value() && !bone_is_controller(armature.bones[k]);
  }
  /* A pinned arm among it is put by its own values: keyed here, those are what stand, and still held it would look there already. */
  const std::vector<Bone> taken = ik_turns_taken_in(armature, original, placed, true);
  for (size_t k = 0; k < n; k++) {
    armature.bones[k].angle += taken[k].angle - original[k].angle;
    armature.bones[k].ik_turned.by += taken[k].ik_turned.by - original[k].ik_turned.by;
  }
  for (const int k : bones_parents_first(armature)) {
    if (placed[size_t(k)]) {
      place(size_t(k), spot[size_t(k)]->first, spot[size_t(k)]->second);
    }
  }
  /* The same whole turns as before the drag. */
  for (size_t i = 0; i < n && i < was_turned.size(); i++) {
    float &angle = armature.bones[i].angle;
    angle += 2.0f * PI * std::round((was_turned[i] - angle) / (2.0f * PI));
  }
  posing_move_end(armature, original, stretch, children_stay, placed);
  unmoved_values_keep(armature, original);
}

uint64_t armature_bone_drag_stays(const Layer &armature, size_t index, BoneDragPart part)
{
  const Bone &b = armature.bones[index];
  switch (part) {
    case BoneDragPart::Tip:
      return b.id;
    case BoneDragPart::Head:
      return b.connected ? 0 : b.id;
    case BoneDragPart::Body:
      break;
  }
  const Bone *parent = b.connected && b.parent != b.id ? bone_find(armature, b.parent) : nullptr;
  return parent && !parent->outer_carried && !bone_is_controller(*parent) ? parent->id : 0;
}

void armature_rotate_selected(Layer &armature, const std::vector<Bone> &begun, float angle, bool setup_frame,
                              bool children_stay, std::vector<Bone> *r_before_hold)
{
  armature.bones = begun;
  /* A picked group turns as one: a child already turns with a picked parent, so it isn't turned
   * again. */
  std::vector<bool> turns(armature.bones.size());
  for (size_t i = 0; i < armature.bones.size(); i++) {
    const Bone &b = armature.bones[i];
    /* A controller turns its knob (keyed, as a pin's angle); on the setup frame, the whole box with it. */
    turns[i] = bone_moves(b) && !goes_along(armature, b, children_stay, bone_moves);
  }
  const std::vector<Bone> original = setup_frame ? begun : ik_turns_taken_in(armature, begun, turns);
  armature.bones = original;
  /* Each by its turn as it shows, in the axes its own angle is in: under a flipped parent the other way. */
  const std::vector<BonePose> poses = armature_keyed_pose(armature, setup_frame);
  for (size_t i = 0; i < armature.bones.size(); i++) {
    if (turns[i]) {
      Bone &b = armature.bones[i];
      const bool controller = bone_is_controller(b);
      /* (A controller's knob turns in its box, or as its Knob Parent carries it.) */
      const Transform2D axes =
          controller && !setup_frame
              ? poses[i].knob * Transform2D::rotate(-b.angle)
              : bone_axes_inverse(armature, b, bone_pose_find(poses, b.parent), setup_frame).inverted();
      const float turn = turn_in_axes(axes, b.angle, angle);
      b.angle += turn;
      if (setup_frame && controller) {
        b.controller_box_angle += turn;
      }
    }
  }
  if (setup_frame) {
    if (r_before_hold) {
      *r_before_hold = armature.bones;
    }
    hold_still_joints(armature, original, picked_joints(armature));
  }
  else {
    posing_move_end(armature, original, false, children_stay);
  }
}

void armature_scale_selected(Layer &armature, const std::vector<Bone> &begun, float factor, bool setup_frame,
                             int axis, bool squash, bool children_stay, const float2 *about)
{
  armature.bones = begun;
  if (setup_frame) {
    /* Frame 0 changes sizes, not scale: the picked joints spread out or close in about the middle
     * of the picked bases, so bones get longer or shorter. */
    float2 sum;
    const std::vector<float2> heads = armature_picked_heads(armature, true);
    for (const float2 &h : heads) {
      sum += h;
    }
    const float2 pivot = about ? *about : sum / float(std::max<size_t>(heads.size(), 1));
    const Transform2D map = Transform2D::translate(pivot) * Transform2D::scaling({factor, factor}) *
                            Transform2D::translate(-pivot);
    armature_map_selected(armature, begun, map, true);
    return;
  }
  /* Posing: each bone along its own axes. A child already grows with a picked parent; scaling
   * it too would grow it twice over. */
  float2 f(axis == 2 ? 1.0f : factor, axis == 1 ? 1.0f : factor);
  if (squash) {
    /* Longer and thinner (or shorter and fatter), keeping its area. */
    f = {1.0f / std::max(std::abs(factor), 1e-4f), factor};
  }
  std::vector<bool> scales(armature.bones.size());
  for (size_t i = 0; i < armature.bones.size(); i++) {
    const Bone &b = armature.bones[i];
    scales[i] = bone_moves(b) && !goes_along(armature, b, children_stay, bone_moves) && !bone_is_controller(b);
  }
  const std::vector<Bone> original = ik_turns_taken_in(armature, begun, scales);
  armature.bones = original;
  for (size_t i = 0; i < armature.bones.size(); i++) {
    if (scales[i]) {
      armature.bones[i].scale = {armature.bones[i].scale.x * f.x, armature.bones[i].scale.y * f.y};
    }
  }
  posing_move_end(armature, original, false, children_stay);
}

bool armature_picked_bounds(const Layer &armature, bool setup_frame, float2 &lo, float2 &hi)
{
  const std::vector<BonePose> poses = armature_keyed_pose(armature, setup_frame);
  bool any = false;
  for (size_t i = 0; i < armature.bones.size(); i++) {
    if (!bone_picked(armature.bones[i])) {
      continue;
    }
    for (const float2 p : {poses[i].head, poses[i].tail}) {
      lo = any ? float2(std::min(lo.x, p.x), std::min(lo.y, p.y)) : p;
      hi = any ? float2(std::max(hi.x, p.x), std::max(hi.y, p.y)) : p;
      any = true;
    }
  }
  if (any) {
    /* A flat selection still gets a box with some size. */
    const float min_size = 0.01f;
    const float2 c = (lo + hi) * 0.5f;
    if (hi.x - lo.x < min_size) {
      lo.x = c.x - min_size * 0.5f;
      hi.x = c.x + min_size * 0.5f;
    }
    if (hi.y - lo.y < min_size) {
      lo.y = c.y - min_size * 0.5f;
      hi.y = c.y + min_size * 0.5f;
    }
  }
  return any;
}

/* `map` sends places, `stretch_along(p, v)` what it does to a short step `v` from `p`. */
static void armature_map_selected_by(Layer &armature, const std::vector<Bone> &original,
                                     const std::function<float2(float2)> &map,
                                     const std::function<float2(float2, float2)> &stretch_along, bool setup_frame);

void armature_map_selected(Layer &armature, const std::vector<Bone> &original, const Transform2D &map,
                           bool setup_frame)
{
  armature_map_selected_by(
      armature, original, [&](float2 p) { return map.apply(p); },
      [&](float2, float2 v) { return map.apply_vector(v); }, setup_frame);
}

/* How much of its parent's turn bone `b` is to be turned back by to go on pointing as it did: with an Independent Angle, which takes
 * the turn out of it already, all of it or its share, only the rest. */
static float turn_back_share(const Bone &b)
{
  float share = 1.0f;
  for (const BoneConstraint &c : b.constraints) {
    if (c.type == BoneConstraintType::IndependentAngle && c.enabled) {
      share *= 1.0f - std::clamp(c.influence, 0.0f, 1.0f);
    }
  }
  return share;
}

/* Bone `i`, whose parent `up` was moved and which wasn't, put back where it shows in `was` (the pose from `original`): its
 * base, direction, length and width, measured from its parent as that shows now, before its own constraints (which act on
 * it afresh). A connected bone's base stays on its parent's tip. The setup pose takes a new length, a pose a scale. */
static void child_put_back(Layer &armature, const std::vector<Bone> &original, const std::vector<BonePose> &was, size_t i,
                           int up, bool setup_frame)
{
  Bone &b = armature.bones[i];
  const Bone &o = original[i];
  const std::vector<BonePose> now = armature_keyed_pose(armature, setup_frame);
  /* The way from the axes its values were in into those they are in now. */
  const Transform2D across_axes =
      bone_axes_inverse(armature, b, up >= 0 ? &now[size_t(up)] : nullptr, setup_frame) *
      bone_axes_inverse(armature, o, up >= 0 ? &was[size_t(up)] : nullptr, setup_frame).inverted();
  const Transform2D local = bone_local({}, o.angle, o.scale);
  const float reach = b.length > 1e-4f ? b.length : 1.0f;
  const float2 along = across_axes.apply_vector(local.apply_vector({reach, 0.0f}));
  if (!b.connected) {
    b.position = now[i].seat.inverted().apply(was[i].seat.apply(o.position));
  }
  if (const float dist = length(along); dist > 1e-9f) {
    const float share = setup_frame ? 1.0f : turn_back_share(o);
    b.angle = o.angle + wrap_pi(angle_along(b, along) - o.angle) * share;
    if (!setup_frame) {
      b.scale.y = std::copysign(dist / reach, b.scale.y);
      b.scale.x = dot(rotate({0.0f, 1.0f}, b.angle), across_axes.apply_vector(local.apply_vector({0.0f, 1.0f})));
    }
    else if (b.length > 1e-4f) {
      b.length = dist / std::max(std::abs(b.scale.y), 1e-6f);
    }
  }
  if (!setup_frame) {
    unmoved_values_keep(b, o);
  }
}

void armature_map_selected(Layer &armature, const std::vector<Bone> &original,
                           const std::function<float2(float2)> &map, bool setup_frame)
{
  armature_map_selected_by(
      armature, original, map,
      [&](float2 p, float2 v) {
        const float e = 1e-3f;
        return (map(p + v * e) - map(p - v * e)) / (2.0f * e);
      },
      setup_frame);
}

/* Posing: bone `i`'s own values so that, with what its constraints then do to them, it shows with its base and tip at `head`
 * and `tip` (`reach` along it), as near as they let it: put straight there it was turned or moved by them a second time. */
static void bone_shown_at(Layer &armature, size_t i, float2 head, float2 tip, float reach)
{
  Bone &b = armature.bones[i];
  std::vector<BonePose> now = armature_keyed_pose(armature, false);
  const auto way_off = [&]() {
    const float2 along = now[i].pose.apply_vector({reach, 0.0f});
    return wrap_pi(direction_angle(tip - head) - direction_angle(along));
  };
  if (distance(tip, head) > 1e-9f) {
    /* How much of a turn of its own shows (a Copy Rotation half on: half of it). */
    float share = 1.0f;
    float off = way_off();
    for (int pass = 0; pass < 6 && std::abs(off) > 1e-6f; pass++) {
      const float was = b.angle;
      const Transform2D axes = bone_axes_inverse(armature, b, bone_pose_find(now, b.parent), false).inverted();
      const float turn = off / share;
      b.angle += turn_in_axes(axes, b.angle, turn);
      now = armature_keyed_pose(armature, false);
      const float left = way_off();
      if (std::abs(left) >= std::abs(off)) {
        b.angle = was;
        now = armature_keyed_pose(armature, false);
        break;
      }
      share = std::clamp((off - left) / turn, 0.01f, 1.0f);
      off = left;
    }
    const float have = length(now[i].pose.apply_vector({reach, 0.0f})), want = distance(tip, head);
    if (have > 1e-9f && std::abs(want / have - 1.0f) > 1e-5f) {
      const float was = b.scale.y;
      b.scale.y *= want / have;
      now = armature_keyed_pose(armature, false);
      if (std::abs(length(now[i].pose.apply_vector({reach, 0.0f})) - want) >= std::abs(have - want)) {
        b.scale.y = was;
        now = armature_keyed_pose(armature, false);
      }
    }
  }
  if (b.connected && bone_find(armature, b.parent)) {
    return;
  }
  for (int pass = 0; pass < 3; pass++) {
    const float2 at = now[i].pose.apply({0, 0}), off = head - at, was = b.position;
    if (length(off) < 1e-6f) {
      return;
    }
    /* Where a step across and one up take it. */
    const float step = std::max(length(off), 1e-3f);
    b.position = was + float2(step, 0.0f);
    const float2 x = (armature_keyed_pose(armature, false)[i].pose.apply({0, 0}) - at) / step;
    b.position = was + float2(0.0f, step);
    const float2 y = (armature_keyed_pose(armature, false)[i].pose.apply({0, 0}) - at) / step;
    b.position = was;
    const Transform2D moves{x.x, x.y, y.x, y.y, 0.0f, 0.0f};
    if (std::abs(linear_det(moves)) < 1e-4f) {
      return;
    }
    b.position = was + moves.inverted().apply_vector(off);
    now = armature_keyed_pose(armature, false);
    if (distance(now[i].pose.apply({0, 0}), head) >= length(off)) {
      b.position = was;
      return;
    }
  }
}

static void armature_map_selected_by(Layer &armature, const std::vector<Bone> &begun,
                                     const std::function<float2(float2)> &map,
                                     const std::function<float2(float2, float2)> &stretch_along, bool setup_frame)
{
  const std::vector<float> was_turned = turned_angles(armature, begun);
  std::vector<bool> moving(begun.size());
  for (size_t i = 0; i < begun.size(); i++) {
    /* (What hangs from one moved is put back where it shows.) */
    moving[i] = bone_moves(begun[i]) || std::any_of(begun.begin(), begun.end(), [&](const Bone &up) {
                  return up.id == begun[i].parent && up.id != begun[i].id && bone_moves(up);
                });
  }
  const std::vector<Bone> original = setup_frame ? begun : ik_turns_taken_in(armature, begun, moving);
  armature.bones = original;
  const std::vector<BonePose> poses = armature_keyed_pose(armature, setup_frame);
  const size_t n = armature.bones.size();
  std::map<uint64_t, int> index;
  for (int i = 0; i < int(n); i++) {
    index[armature.bones[i].id] = i;
  }
  /* The map's average stretch at `p`, for bones with no length to measure. */
  const auto stretch = [&](float2 p) {
    return (length(stretch_along(p, {1, 0})) + length(stretch_along(p, {0, 1}))) * 0.5f;
  };
  /* Each bone's frame now and as it rests: a bone that doesn't take all of its parent's change hangs its
   * axes from the parent's rest (Relations). */
  std::vector<Transform2D> frame(n), rest(n), flip(n);
  std::vector<bool> put_back(n);
  /* The bones that show elsewhere than their own values put them: with constraints, and (below) what hangs from those. (IK is
   * what holds a chain between its keys, not where one that is keyed goes.) */
  std::vector<bool> led(n);
  for (size_t i = 0; i < n && !setup_frame; i++) {
    led[i] = std::any_of(original[i].constraints.begin(), original[i].constraints.end(), [](const BoneConstraint &c) {
      return c.enabled && c.influence > 0.0f && c.type != BoneConstraintType::IKEnd && c.type != BoneConstraintType::IKBase;
    });
  }
  /* With IK (what a held chain carries), and where constraints lead, the bones above don't show where their own values put them: what a
   * bone hangs from is read as it shows, and what the box does to it added to its own values. */
  const bool ik = !setup_frame && std::any_of(original.begin(), original.end(), [](const Bone &b) {
    return bone_ik_end(b) != nullptr || bone_ik_base(b) != nullptr;
  });
  std::vector<BonePose> now = poses;
  bool now_stale = false;
  for (const int i : bones_parents_first(armature)) {
    Bone &b = armature.bones[i];
    const auto parent = index.find(b.parent);
    const bool has_parent = parent != index.end() && parent->second != i;
    const Transform2D parent_frame = has_parent ? frame[parent->second] : bone_outer_frame(b, setup_frame);
    const Transform2D parent_rest = has_parent ? rest[parent->second] : bone_outer_frame(b, true);
    const Bone *up = has_parent ? &armature.bones[size_t(parent->second)] : nullptr;
    const Transform2D parent_flip = has_parent ? flip[parent->second] : Transform2D();
    rest[i] = parent_rest * bone_local(b.setup_position, b.setup_angle, b.setup_scale);
    const Transform2D keep_end = has_parent ? bone_keep_end_values(b, armature.bones[size_t(parent->second)], setup_frame) :
                                              bone_outer_keep_end(b, setup_frame);
    led[size_t(i)] = led[size_t(i)] || (has_parent && led[size_t(parent->second)]);
    const bool picked = bone_moves(original[i]);
    const bool child_of_picked = has_parent && bone_moves(original[parent->second]);
    /* A controller's position holds its knob while posing, and the box rides on its parent: a picked knob goes
     * where the map takes it, as G moves it. */
    if (picked && !setup_frame && bone_is_controller(b)) {
      const float2 at = poses[i].knob.apply({0, 0});
      controller_knob_move(b, poses[i], map(at) - at);
      now_stale = true;
    }
    if (child_of_picked && !picked && !setup_frame && !bone_is_controller(b)) {
      child_put_back(armature, original, poses, size_t(i), parent->second, false);
      put_back[size_t(i)] = now_stale = true;
    }
    else if ((picked || child_of_picked) && (setup_frame || !bone_is_controller(b))) {
      /* Where the base and a point along the bone go: through the map when picked; an unpicked
       * child of a picked bone stays where it was. */
      const float reach = b.length > 1e-4f ? b.length : 1.0f;
      const Transform2D &was = poses[i].pose;
      float2 head = was.apply({0, 0}), tip = was.apply({reach, 0});
      const float2 was_head = head;
      if (picked) {
        head = map(head);
        tip = map(tip);
      }
      const bool as_shown = !setup_frame && (ik || led[size_t(i)]);
      if (as_shown && now_stale) {
        now = armature_keyed_pose(armature, false);
        now_stale = false;
      }
      const Transform2D to_parent = as_shown ? now[size_t(i)].seat.inverted() : (parent_frame * keep_end).inverted();
      const Transform2D to_axes =
          as_shown ? bone_axes_inverse(armature, b, has_parent ? &now[size_t(parent->second)] : nullptr, false) :
                     bone_parent_axes(b, bone_values_carry(b, up, parent_frame, parent_flip, setup_frame), parent_rest, setup_frame)
                         .inverted();
      const float2 h = to_parent.apply(head), t = h + to_axes.apply_vector(tip - head);
      b.position = h;
      float dist = distance(h, t), turned_by = 0.0f;
      if (as_shown) {
        /* (From where it showed, as its own values had it: IK's Keep Angle or a constraint adds the rest again.) */
        const float2 tip_was = was.apply({reach, 0});
        const float2 along = bone_axes_inverse(armature, original[size_t(i)], has_parent ? &poses[size_t(parent->second)] : nullptr,
                                               false).apply_vector(tip_was - was_head);
        b.position = original[size_t(i)].position + h - poses[size_t(i)].seat.inverted().apply(was_head);
        if (length(along) > 1e-9f) {
          turned_by = original[size_t(i)].angle - angle_along(b, along);
          dist *= std::abs(original[size_t(i)].scale.y) * reach / length(along);
        }
      }
      now_stale = true;
      if (dist > 1e-9f) {
        float angle = angle_along(b, t - h) + turned_by;
        angle += 2.0f * PI * std::round((was_turned[i] - angle) / (2.0f * PI));
        b.angle = angle;
      }
      if (b.length > 1e-4f) {
        /* The setup pose takes a new length; a pose (length isn't animated) takes a scale. */
        if (setup_frame) {
          b.length = dist / std::max(std::abs(b.scale.y), 1e-6f);
        }
        else {
          b.scale.y = std::copysign(dist / b.length, b.scale.y);
          if (picked) {
            /* Across the bone: how much the map stretches that way. */
            const float2 across = normalize(was.apply_vector({0.0f, 1.0f}));
            b.scale.x = original[i].scale.x * length(stretch_along(was_head, across));
          }
        }
      }
      else if (!setup_frame) {
        b.scale = picked ? original[i].scale * stretch(was_head) : original[i].scale;
      }
      if (picked && led[size_t(i)]) {
        bone_shown_at(armature, size_t(i), head, tip, reach);
        b.angle += 2.0f * PI * std::round((was_turned[i] - b.angle) / (2.0f * PI));
      }
      if (!setup_frame) {
        unmoved_values_keep(b, original[i]);
      }
    }
    frame[i] = bone_on_parent(b, parent_frame, parent_rest, bone_local(keep_end.apply(b.position), b.angle, b.scale), setup_frame,
                              bone_values_carry(b, up, parent_frame, parent_flip, setup_frame));
    flip[i] = bone_values_flip(b, up, parent_flip, rest[i], setup_frame);
  }
  if (setup_frame) {
    seat_connected_children(armature);
    hold_mapped_joints(armature, original, map);
  }
  else {
    /* (As G, R and S do: a pinned hand below what the box moves stays on its pin, one the box is around goes along.) */
    armature_ik_hold(armature, original, n, BoneConstraintType::IKEnd, false, put_back);
  }
}

std::vector<bool> armature_keep_children(Layer &armature, const std::vector<Bone> &original, bool setup_frame,
                                         const std::vector<bool> &placed)
{
  const size_t n = armature.bones.size();
  std::vector<bool> put_back(n);
  if (original.size() != n) {
    return put_back;
  }
  const std::vector<BonePose> was = bones_full_pose(original, setup_frame, armature.pose_frame, nullptr);
  std::map<uint64_t, int> index;
  for (int i = 0; i < int(n); i++) {
    index[armature.bones[i].id] = i;
  }
  /* Picked to move, by itself or with one it hangs from: a connected bone's base is its parent's tip, so that alone doesn't
   * pick it. */
  const auto moved = [](const Bone &b) { return b.selected || b.select_tail || (b.select_head && !b.connected); };
  for (const int i : bones_parents_first(armature)) {
    const auto parent = index.find(armature.bones[i].parent);
    /* (One joined to its parent's tip keeps its way and length, wherever the move put it.) */
    if (size_t(i) < placed.size() && placed[size_t(i)] && !armature.bones[i].connected) {
      continue;
    }
    /* A controller's box stays on its parent, its position holding its knob. */
    if (parent != index.end() && parent->second != i && !moved(original[i]) && moved(original[parent->second]) &&
        !bone_is_controller(armature.bones[i]))
    {
      child_put_back(armature, original, was, size_t(i), parent->second, setup_frame);
      put_back[size_t(i)] = true;
    }
  }
  return put_back;
}

BoneChildrenStay::BoneChildrenStay(const Document &doc, uint64_t armature, uint64_t bone)
{
  const auto visit = [&](auto &&self, const Layer &layer) -> void {
    In in;
    in.layer = layer.id;
    for (size_t i = 0; i < layer.bones.size(); i++) {
      const Bone &b = layer.bones[i];
      if ((layer.id == armature ? b.parent == bone && b.id != bone : b.outer_layer == armature && b.outer_bone == bone) &&
          !bone_is_controller(b))
      {
        in.children.push_back(i);
      }
    }
    if (!in.children.empty()) {
      in.bones = layer.bones;
      in_.push_back(std::move(in));
    }
    for (const Layer &inside : layer.children) {
      self(self, inside);
    }
  };
  if (const Layer *layer = layer_find(doc, armature)) {
    visit(visit, *layer);
  }
}

void BoneChildrenStay::put_back(Document &doc) const
{
  for (const In &in : in_) {
    Layer *layer = layer_find(doc, in.layer);
    if (!layer || layer->bones.size() != in.bones.size()) {
      continue;
    }
    bone_outer_parents_update(doc);
    const std::vector<BonePose> was = bones_full_pose(in.bones, false, layer->pose_frame, nullptr);
    for (const size_t i : in.children) {
      const Bone *up = bone_find(*layer, layer->bones[i].parent);
      child_put_back(*layer, in.bones, was, i, up ? int(up - layer->bones.data()) : -1, false);
    }
  }
  if (!in_.empty()) {
    bone_outer_parents_update(doc);
  }
}

std::vector<std::pair<uint64_t, uint64_t>> BoneChildrenStay::children() const
{
  std::vector<std::pair<uint64_t, uint64_t>> out;
  for (const In &in : in_) {
    for (const size_t i : in.children) {
      out.emplace_back(in.layer, in.bones[i].id);
    }
  }
  return out;
}

HungChildrenKeep::HungChildrenKeep(const Document &doc, const std::vector<uint64_t> &moving) : moving_(moving)
{
  const auto has = [](const std::vector<uint64_t> &ids, uint64_t id) { return std::find(ids.begin(), ids.end(), id) != ids.end(); };
  /* The bone layers a move of those reaches. */
  std::vector<uint64_t> reached = moving;
  const auto visit = [&](auto &&self, const std::vector<Layer> &list) -> void {
    for (const Layer &layer : list) {
      const bool hung = std::any_of(layer.bones.begin(), layer.bones.end(),
                                    [&](const Bone &b) { return b.outer_bone != 0 && has(reached, b.outer_layer); });
      /* (Those moved too, for how their bones were.) */
      if (hung || has(moving, layer.id)) {
        Kept kept;
        kept.layer = layer.id;
        kept.bones = layer.bones;
        kept.moving = has(moving, layer.id);
        for (const Bone &b : layer.bones) {
          for (const BoneConstraint &c : b.constraints) {
            kept.pinned |= (c.type == BoneConstraintType::IKEnd || c.type == BoneConstraintType::IKBase) && c.enabled &&
                           c.pin != IK_PIN_NONE;
          }
        }
        kept.pins = hung && kept.pinned;
        kept_.push_back(std::move(kept));
        reached.push_back(layer.id);
      }
      self(self, layer.children);
    }
  };
  if (!moving.empty()) {
    visit(visit, doc.layers);
  }
}

/* The last of a move, whatever it was made of (the bones moved, those of the other side with Mirror X, children put back, bones
 * that a constraint has follow any of them): each pinned point that had its place before and can reach it is looked at as it
 * shows, and one off it put back. The holds before this go by what each of those moves reaches; what they reach between them is
 * only there once all are done. `edited`: moved by the user, whose chains go where they were put. `around`: as for
 * ik_points_hold_unkeyed. Whether any was off. */
static bool ik_points_settle(Layer &armature, const std::vector<Bone> &swayed, const std::vector<bool> &edited, bool keyed,
                             const std::vector<Bone> &around)
{
  const size_t n = armature.bones.size();
  if (armature.pose_frame == 0 || swayed.size() != n) {
    return false;
  }
  const HangStill hang_still(armature);
  std::vector<Bone> original = swayed;
  bones_hang_still(original);
  const std::map<uint64_t, int> index = bones_index(armature.bones);
  IKSolvedPose played;
  const std::vector<BonePose> was = bones_full_pose(original, false, armature.pose_frame, nullptr, true, &played);
  bool any = false;
  /* (An end below a base, or pinned to a bone of another chain, may be off only once that is put back.) */
  for (int pass = 0; pass < 3; pass++) {
    Layer now;
    now.type = armature.type;
    now.pose_frame = armature.pose_frame;
    now.bones = t_ik_unkeyed ? bones_taken_in(armature.bones) : armature.bones;
    for (size_t j = 0; j < n && t_ik_unkeyed && around.size() == n; j++) {
      now.bones[j].outer_keyed = around[j].outer_keyed;
    }
    const std::vector<BonePose> shows = armature_keyed_pose(now, false);
    std::vector<bool> only(n), put_back(n);
    bool off = false;
    for (size_t i = 0; i < n; i++) {
      for (const BoneConstraint &c : armature.bones[i].constraints) {
        if ((c.type != BoneConstraintType::IKEnd && c.type != BoneConstraintType::IKBase) || !c.enabled || c.pin == IK_PIN_NONE) {
          continue;
        }
        const std::vector<size_t> chain = armature_ik_chain(armature, i, c.type);
        if (chain.empty() || std::any_of(chain.begin(), chain.end(), [&](size_t j) { return edited[j]; })) {
          continue;
        }
        float2 place = armature_ik_point(armature, was, i, c.type);
        const auto path = std::find_if(played.points.begin(), played.points.end(),
                                       [&](const IKSolvedPose::Point &p) { return p.bone == i && p.type == c.type; });
        if (path != played.points.end() && distance(path->goal, place) > 1e-4f) {
          continue;
        }
        if (const auto on = c.pin > 0.0f ? index.find(uint64_t(c.pin)) : index.end(); on != index.end()) {
          place = shows[size_t(on->second)].pose.apply(was[size_t(on->second)].pose.inverted().apply(place));
        }
        float reach = 0.0f;
        for (const size_t j : chain) {
          reach += distance(shows[j].head, shows[j].tail);
        }
        if (distance(armature_ik_point(armature, shows, i, c.type), place) <= 1e-4f ||
            distance(shows[chain.back()].head, place) > reach)
        {
          continue;
        }
        only[i] = off = true;
        for (const size_t j : chain) {
          put_back[j] = true;
        }
      }
    }
    if (!off) {
      break;
    }
    any = true;
    if (t_ik_unkeyed) {
      ik_points_hold_unkeyed(armature, original, n, BoneConstraintType::IKEnd, false, put_back, around, &only);
    }
    else {
      ik_points_hold(armature, original, n, BoneConstraintType::IKEnd, false, put_back,
                     keyed ? HoldAfter::AroundKeyed : HoldAfter::AroundLive, &only);
    }
  }
  return any;
}

void HungChildrenKeep::put_back(Document &doc, bool children_stay, bool stretch, bool keyed, uint64_t stays_with)
{
  /* Picked to move, or the other side of one that is, with Mirror X. */
  const auto moved = [](const Layer &armature, const Bone &b) {
    const auto picked = [](const Bone &x) { return x.selected || x.select_tail || (x.select_head && !x.connected); };
    const Bone *other = armature.mirror_x ? bone_find(armature, bone_mirror_id(armature, b.id)) : nullptr;
    return picked(b) || (other && picked(*other));
  };
  /* With Mirror X, the bone on the other side stretched as `stays_with` is. */
  const Layer *first = stays_with != 0 && !moving_.empty() ? layer_find(doc, moving_.front()) : nullptr;
  const uint64_t other_stays_with = first && first->mirror_x ? bone_mirror_id(*first, stays_with) : stays_with;
  /* Bone `id` of bone layer `in`, or one it hangs from, was moved. */
  const auto carries = [&](auto &&self, uint64_t in, uint64_t id, int depth) -> bool {
    const auto kept = std::find_if(kept_.begin(), kept_.end(), [&](const Kept &k) { return k.layer == in; });
    const Layer *layer = kept != kept_.end() ? layer_find(doc, in) : nullptr;
    const Bone *b = layer && layer->bones.size() == kept->bones.size() ? bone_find(*layer, id) : nullptr;
    if (!b || depth > 256) {
      return false;
    }
    const Bone &was = kept->bones[size_t(b - layer->bones.data())];
    return b->position != was.position || b->angle != was.angle || b->scale != was.scale ||
           (b->parent != 0 ? self(self, in, b->parent, depth + 1) :
                             b->outer_bone != 0 && self(self, b->outer_layer, b->outer_bone, depth + 1));
  };
  bool any = false;
  /* The bones around on the chain's keys, as the edit there is taken in. */
  const auto around_taken_in = [&](const Layer &layer) {
    Document after = doc;
    for (const auto &ids : {moving_, std::vector<uint64_t>{layer.id}}) {
      for (const uint64_t id : ids) {
        if (Layer *l = layer_find(after, id)) {
          l->bones = bones_taken_in(std::move(l->bones));
        }
      }
    }
    for (const Kept &other : kept_) {
      if (Layer *l = other.changed ? layer_find(after, other.layer) : nullptr) {
        l->bones = bones_taken_in(std::move(l->bones));
      }
    }
    bone_outer_parents_update(after);
    return layer_find(after, layer.id)->bones;
  };
  /* The turns IK gave the ends that bones of `layer` hang from, to hold them (or as one was dragged), taken out of those bones: Keep
   * Angle, as what hangs there in their own bone layer has it. */
  const auto turn_back = [&](Layer &layer, Kept &kept, const std::vector<bool> &stays) {
    bool turned = false;
    for (size_t i = 0; i < layer.bones.size() && !layer.locked; i++) {
      Bone &b = layer.bones[i];
      const auto around = std::find_if(kept_.begin(), kept_.end(), [&](const Kept &k) { return k.layer == b.outer_layer; });
      const Layer *outer = b.outer_bone != 0 && !stays[i] && around != kept_.end() ? layer_find(doc, b.outer_layer) : nullptr;
      const Bone *end = outer && outer->bones.size() == around->bones.size() ? bone_find(*outer, b.outer_bone) : nullptr;
      const size_t at = end ? size_t(end - outer->bones.data()) : 0;
      const float by = end ? end->ik_turned.by - around->bones[at].ik_turned.by : 0.0f;
      if (std::abs(by) <= 1e-6f) {
        continue;
      }
      if (!turned) {
        /* From how they were, as the bones moved are. */
        if (kept.changed && !kept.moving) {
          layer.bones = kept.bones;
        }
        bone_outer_parents_update(doc);
        turned = any = kept.changed = true;
      }
      /* (A bone layer turned over turns its bones the other way.) */
      const auto over = [](const Transform2D &t) { return t.a * t.d - t.b * t.c < 0.0f; };
      const bool other_way = over(b.outer_pose) != over(ik_fk_pose(*outer)[at].pose);
      /* To where it would point had the end not turned: as much of the way as it goes by that one's turn (none of it with Inherit
       * Rotation off, what an Independent Angle or a limit leaves of it). */
      const Transform2D carry = b.outer_carry;
      const Transform2D before = Transform2D::rotate(other_way ? by : -by) * Transform2D{carry.a, carry.b, carry.c, carry.d, 0.0f, 0.0f};
      b.outer_carry = {before.a, before.b, before.c, before.d, carry.tx, carry.ty};
      const float way = bone_own_way(layer, i);
      b.outer_carry = carry;
      b.angle += bone_own_turn(layer, i, way);
    }
    return turned;
  };
  const auto settle = [&](Layer &layer, Kept &kept) {
    if (!kept.pinned) {
      return;
    }
    std::vector<bool> edited(layer.bones.size());
    for (size_t i = 0; i < edited.size(); i++) {
      edited[i] = kept.moving && moved(layer, layer.bones[i]);
    }
    const bool hung = std::any_of(layer.bones.begin(), layer.bones.end(), [](const Bone &b) { return b.outer_bone != 0; });
    if (ik_points_settle(layer, kept.bones, edited, keyed, t_ik_unkeyed && hung ? around_taken_in(layer) : std::vector<Bone>())) {
      any = kept.changed = true;
    }
  };
  for (Kept &kept : kept_) {
    Layer *layer = layer_find(doc, kept.layer);
    if (!layer || layer->bones.size() != kept.bones.size()) {
      continue;
    }
    std::vector<bool> stays(kept.bones.size());
    std::vector<int> stays_on(stays.size(), -1);
    for (size_t i = 0; i < stays.size(); i++) {
      const Bone &b = kept.bones[i];
      if (const Bone *own = children_stay && kept.moving ? bone_find(*layer, b.parent) : nullptr) {
        /* Below a picked one that a bone around carries: only now is that one where it goes. */
        stays[i] = own->outer_carried && bone_picked(*own) && !moved(*layer, b) && !bone_is_controller(b);
        stays_on[i] = int(own - layer->bones.data());
        continue;
      }
      if (b.outer_bone != 0 && b.outer_layer == moving_.front() && (b.outer_bone == stays_with || b.outer_bone == other_stays_with)) {
        stays[i] = !bone_is_controller(b);
        continue;
      }
      if (!children_stay) {
        continue;
      }
      const Layer *outer = b.outer_bone != 0 && std::find(moving_.begin(), moving_.end(), b.outer_layer) != moving_.end() ?
                               layer_find(doc, b.outer_layer) :
                               nullptr;
      const Bone *up = outer ? bone_find(*outer, b.outer_bone) : nullptr;
      /* (A controller's box stays on its parent, as with one in its own bone layer.) */
      stays[i] = up && moved(*outer, *up) && !moved(*layer, b) && !bone_is_controller(b);
    }
    const bool staying = std::find(stays.begin(), stays.end(), true) != stays.end();
    const bool turned = turn_back(*layer, kept, stays);
    if (!staying && !kept.pins && (turned || !kept.changed)) {
      if (any) {
        bone_outer_parents_update(doc);
      }
      settle(*layer, kept);
      continue;
    }
    /* From how they were, as the bones moved are: what the update before put back is worked out again. */
    if (!turned) {
      if (kept.changed && !kept.moving) {
        layer->bones = kept.bones;
      }
      bone_outer_parents_update(doc);
    }
    any = kept.changed = true;
    if (staying) {
      const std::vector<BonePose> was = bones_full_pose(kept.bones, false, layer->pose_frame, nullptr);
      for (const int i : bones_parents_first(*layer)) {
        if (stays[size_t(i)]) {
          child_put_back(*layer, kept.bones, was, size_t(i), stays_on[size_t(i)], false);
        }
      }
    }
    if (kept.pins && t_ik_unkeyed) {
      ik_points_hold_unkeyed(*layer, kept.bones, layer->bones.size(), BoneConstraintType::IKEnd, stretch, stays,
                             around_taken_in(*layer));
    }
    else if (kept.pins) {
      std::vector<bool> carried(layer->bones.size());
      for (const int i : bones_parents_first(*layer)) {
        const Bone &b = layer->bones[size_t(i)];
        const Bone *own = bone_find(*layer, b.parent);
        carried[size_t(i)] = own ? carried[size_t(own - layer->bones.data())] :
                                   b.outer_bone != 0 && carries(carries, b.outer_layer, b.outer_bone, 0);
      }
      ik_points_hold(*layer, kept.bones, layer->bones.size(), BoneConstraintType::IKEnd, stretch, stays,
                     keyed ? HoldAfter::AroundKeyed : HoldAfter::AroundLive, nullptr, &carried);
    }
    settle(*layer, kept);
  }
  if (any) {
    bone_outer_parents_update(doc);
  }
}

void HungChildrenKeep::show_let_go(Document &doc)
{
  if (!t_ik_unkeyed || std::none_of(kept_.begin(), kept_.end(), [](const Kept &k) { return k.pinned; })) {
    return;
  }
  for (const Kept &kept : kept_) {
    if (Layer *layer = kept.moving || kept.changed ? layer_find(doc, kept.layer) : nullptr) {
      layer->bones = bones_taken_in(std::move(layer->bones));
    }
  }
  bone_outer_parents_update(doc);
}

void HungChildrenKeep::held_already(uint64_t layer)
{
  for (Kept &kept : kept_) {
    kept.pinned &= kept.layer != layer;
  }
}

std::vector<Bone> *HungChildrenKeep::before_hold(uint64_t layer)
{
  return &before_hold_[layer];
}

void HungChildrenKeep::put_back_setup(Document &doc)
{
  take_back(doc);
  /* Where the move takes what is picked: in the layers moved, as each has it before it puts its other bones back, what a bone picked
   * around them carries along with that (as in one bone layer). */
  std::map<uint64_t, std::vector<BonePose>> moved_to;
  std::map<uint64_t, std::vector<Bone>> placed;
  const bool carries = std::any_of(before_hold_.begin(), before_hold_.end(), [](const auto &at) { return !at.second.empty(); });
  for (const Kept &kept : kept_) {
    if (Layer *layer = kept.moving ? layer_find(doc, kept.layer) : nullptr) {
      placed[kept.layer] = layer->bones;
      if (const auto it = before_hold_.find(kept.layer); it != before_hold_.end() && it->second.size() == layer->bones.size()) {
        layer->bones = it->second;
      }
    }
  }
  if (carries) {
    bone_outer_parents_update(doc);
  }
  for (auto &[id, bones] : placed) {
    Layer *layer = layer_find(doc, id);
    moved_to[id] = armature_pose(*layer, true);
    layer->bones = std::move(bones);
  }
  for (Kept &kept : kept_) {
    /* (Each time: the layer before this one may have put back what this one hangs from.) */
    bone_outer_parents_update(doc);
    Layer *layer = layer_find(doc, kept.layer);
    if (!layer || layer->bones.size() != kept.bones.size()) {
      continue;
    }
    bool off = false;
    for (size_t i = 0; i < kept.bones.size() && !off; i++) {
      off = kept.moving && layer->bones[i].outer_carried;
    }
    for (size_t i = 0; i < kept.bones.size() && !off; i++) {
      const Transform2D now = bone_outer_frame(layer->bones[i], true), was = bone_outer_frame(kept.bones[i], true);
      off = layer->bones[i].outer_bone != 0 &&
            (distance(now.apply({0.0f, 0.0f}), was.apply({0.0f, 0.0f})) > 1e-6f ||
             distance(now.apply({1.0f, 0.0f}), was.apply({1.0f, 0.0f})) > 1e-6f ||
             distance(now.apply({0.0f, 1.0f}), was.apply({0.0f, 1.0f})) > 1e-6f);
    }
    if (!off) {
      continue;
    }
    if (kept.moving) {
      hold_still_joints(*layer, kept.bones, picked_joints(*layer), &moved_to.at(kept.layer));
      if (layer->mirror_x) {
        armature_mirror_edits(*layer, kept.bones, true);
      }
      continue;
    }
    /* (Picked beside what the box is around, or with Mirror X the other side of one that is, it goes with what it hangs from.) */
    std::vector<std::pair<bool, bool>> moves = picked_joints(*layer);
    const std::vector<std::pair<bool, bool>> picked = moves;
    for (size_t i = 0; i < moves.size() && layer->mirror_x; i++) {
      if (const Bone *other = bone_find(*layer, bone_mirror_id(*layer, layer->bones[i].id))) {
        const auto &[head, tail] = picked[size_t(other - layer->bones.data())];
        moves[i] = {moves[i].first || head, moves[i].second || tail};
      }
    }
    hold_still_joints(*layer, kept.bones, moves);
    kept.changed = true;
  }
  before_hold_.clear();
  bone_outer_parents_update(doc);
}

void HungChildrenKeep::each(const std::function<void(uint64_t layer, const std::vector<Bone> &was)> &fn) const
{
  for (const Kept &kept : kept_) {
    fn(kept.layer, kept.bones);
  }
}

std::vector<uint64_t> HungChildrenKeep::layers() const
{
  std::vector<uint64_t> out;
  for (const Kept &kept : kept_) {
    if (!kept.moving) {
      out.push_back(kept.layer);
    }
  }
  return out;
}

void HungChildrenKeep::take_back(Document &doc)
{
  bool any = false;
  for (Kept &kept : kept_) {
    Layer *layer = kept.changed && !kept.moving ? layer_find(doc, kept.layer) : nullptr;
    if (layer && layer->bones.size() == kept.bones.size()) {
      layer->bones = kept.bones;
      any = true;
    }
    kept.changed = false;
  }
  if (any) {
    bone_outer_parents_update(doc);
  }
}

void armature_select_joints_in(Layer &armature, bool setup_frame, const std::function<bool(float2)> &inside,
                               bool extend, bool deselect, const std::vector<const Layer *> *panels)
{
  const std::vector<const Layer *> own{&armature};
  const std::vector<const Layer *> &through = panels ? *panels : own;
  const std::vector<BonePose> poses = armature_keyed_pose(armature, setup_frame);
  if (!extend && !deselect) {
    armature_deselect_all(armature);
  }
  uint64_t first = 0;
  for (size_t i = 0; i < armature.bones.size(); i++) {
    if (!bone_shown(through, armature.bones[i])) {
      continue;
    }
    Bone &b = armature.bones[i];
    bool h = inside(poses[i].head), t = inside(poses[i].tail);
    /* Posing: a bone either end of which is inside is picked whole. */
    if (!setup_frame && (h || t)) {
      h = t = true;
    }
    if (h) {
      b.select_head = !deselect;
      if (Bone *parent = b.connected && deselect ? bone_find(armature, b.parent) : nullptr) {
        parent->select_tail = false;
      }
    }
    if (t) {
      b.select_tail = !deselect;
      if (deselect) {
        for (Bone &child : armature.bones) {
          if (child.connected && child.parent == b.id) {
            child.select_head = false;
          }
        }
      }
    }
    if ((h || t) && !deselect && first == 0) {
      first = b.id;
    }
  }
  armature_flush_selection(armature);
  const Bone *active = bone_find(armature, armature.active_bone);
  if (first && (!active || !bone_picked(*active))) {
    armature.active_bone = first;
  }
}

void armature_select_bones_in(Layer &armature, bool setup_frame, const std::function<bool(float2)> &inside,
                              bool extend, bool deselect, const std::vector<const Layer *> *panels)
{
  const std::vector<const Layer *> own{&armature};
  const std::vector<const Layer *> &through = panels ? *panels : own;
  const std::vector<BonePose> poses = armature_keyed_pose(armature, setup_frame);
  if (!extend && !deselect) {
    armature_deselect_all(armature);
  }
  uint64_t first = 0;
  for (size_t i = 0; i < armature.bones.size(); i++) {
    if (!bone_shown(through, armature.bones[i])) {
      continue;
    }
    /* Any of eleven points along the bone. */
    bool hit = false;
    for (int j = 0; j <= 10 && !hit; j++) {
      hit = inside(poses[i].head + (poses[i].tail - poses[i].head) * (float(j) / 10.0f));
    }
    if (hit) {
      bone_select(armature.bones[i], !deselect);
      if (!deselect && first == 0) {
        first = armature.bones[i].id;
      }
    }
  }
  const Bone *active = bone_find(armature, armature.active_bone);
  if (first && (!active || !bone_picked(*active))) {
    armature.active_bone = first;
  }
}

void armature_mirror_edits(Layer &armature, const std::vector<Bone> &original, bool setup_frame, bool children_stay, bool stretch,
                           uint64_t stays_with)
{
  /* By the bones' own values, without constraints: each side's act on it afresh, so what they had done to the side edited
   * would be done to the other twice. */
  const auto own_pose = [&](std::vector<Bone> bones) {
    for (Bone &b : bones) {
      b.constraints.clear();
    }
    return bones_full_pose(bones, setup_frame, armature.pose_frame, nullptr);
  };
  const std::vector<BonePose> before = own_pose(original), after = own_pose(armature.bones);
  std::vector<BonePose> shown_before;
  const size_t n = armature.bones.size();
  if (before.size() != n) {
    return;
  }
  std::map<uint64_t, int> index;
  for (int i = 0; i < int(n); i++) {
    index[armature.bones[i].id] = i;
  }
  std::vector<bool> changed(n);
  for (size_t i = 0; i < n; i++) {
    /* Past rounding: a bone that was only rebuilt in place didn't move. */
    changed[i] = distance(before[i].head, after[i].head) > 1e-5f || distance(before[i].tail, after[i].tail) > 1e-5f;
  }
  const auto picked = [&](size_t j) {
    const Bone &b = original[j];
    return b.selected || b.select_tail || (b.select_head && !b.connected);
  };
  bool any_picked = false;
  for (size_t j = 0; j < n; j++) {
    any_picked = any_picked || (changed[j] && picked(j));
  }
  /* Moved itself. (With nothing picked, a script's edit: by the values it changed.) */
  const auto edited = [&](size_t j) {
    const Bone &a = armature.bones[j], &b = original[j];
    return any_picked ? picked(j) : a.position != b.position || a.angle != b.angle || a.scale != b.scale;
  };
  /* Of each pinned point its chain. */
  std::vector<std::pair<size_t, std::vector<size_t>>> pinned;
  for (size_t i = 0; i < n && !setup_frame; i++) {
    for (const BoneConstraint &c : armature.bones[i].constraints) {
      if ((c.type == BoneConstraintType::IKEnd || c.type == BoneConstraintType::IKBase) && c.enabled && c.pin != IK_PIN_NONE) {
        if (std::vector<size_t> chain = armature_ik_chain(armature, i, c.type); !chain.empty()) {
          pinned.emplace_back(i, std::move(chain));
        }
      }
    }
  }
  /* A bone of a pinned arm edited, the arm's own values take in what its pin had it turned by already: one that shows where it did
   * wasn't moved. */
  if (any_picked && !pinned.empty()) {
    shown_before = bones_full_pose(original, false, armature.pose_frame, nullptr);
    const std::vector<BonePose> shown = armature_keyed_pose(armature, false);
    for (const auto &[i, chain] : pinned) {
      for (const size_t j : chain) {
        changed[j] = changed[j] && (edited(j) || distance(shown_before[j].head, shown[j].head) > 1e-4f ||
                                    distance(shown_before[j].tail, shown[j].tail) > 1e-4f);
      }
    }
  }
  const auto below = [&](size_t j, const std::vector<bool> &of) {
    const auto parent = index.find(armature.bones[j].parent);
    return parent != index.end() && parent->second != int(j) && of[size_t(parent->second)];
  };
  /* A bone of the chain's parents that `moves` is moved by. */
  const auto moved_above = [&](size_t i, const std::vector<size_t> &chain, auto &&moves) {
    int at = int(i);
    for (size_t steps = 0; at >= 0 && steps < n; steps++) {
      if (size_t(at) != i && std::find(chain.begin(), chain.end(), size_t(at)) == chain.end() && moves(size_t(at))) {
        return true;
      }
      const auto up = index.find(armature.bones[size_t(at)].parent);
      at = up == index.end() || up->second == at ? -1 : up->second;
    }
    return false;
  };
  /* An arm its pin turned, as the body around it was moved, isn't an edit for the other side to take. */
  std::vector<bool> pin_turned(n);
  for (const auto &[i, chain] : pinned) {
    if (any_picked ? !edited(i) && std::none_of(chain.begin(), chain.end(), edited) : moved_above(i, chain, edited)) {
      for (const size_t j : chain) {
        pin_turned[j] = true;
      }
    }
  }
  for (const int i : bones_parents_first(armature)) {
    pin_turned[size_t(i)] = pin_turned[size_t(i)] || (below(size_t(i), pin_turned) && !(any_picked && edited(size_t(i))));
  }
  /* Each bone that moved drives its other side, unless that side moved too (both picked). */
  std::vector<int> source(n, -1);
  for (size_t i = 0; i < n; i++) {
    if (!changed[i] || pin_turned[i]) {
      continue;
    }
    const auto m = index.find(bone_mirror_id(armature, armature.bones[i].id));
    if (m != index.end() && m->second != int(i) && !changed[m->second]) {
      source[m->second] = int(i);
    }
  }
  /* Posing, a bone that only went along with its parent isn't an edit for the other side to take: that side goes along with its own
   * parent, keeping its own pose, as one in a bone layer inside does. */
  if (!setup_frame) {
    const auto values_changed = [&](size_t j) {
      const Bone &a = armature.bones[j], &b = original[j];
      return distance(a.position, b.position) > 1e-5f || std::fabs(a.angle - b.angle) > 1e-5f || distance(a.scale, b.scale) > 1e-5f;
    };
    std::vector<bool> moves = changed;
    for (const int i : bones_parents_first(armature)) {
      const size_t j = size_t(i);
      if (source[j] >= 0) {
        const size_t from = size_t(source[j]);
        source[j] = below(j, moves) && !values_changed(from) && !(any_picked && edited(from)) ? -1 : source[j];
        moves[j] = true;
      }
    }
  }
  /* A pinned arm on the other side that only hangs from what was moved (or from a bone of the middle moved itself: a hand still on
   * its pin after that reads as not moved) isn't given this side's: it goes along with the body there and is held on its pin, as here. One whose own bones were moved here (its hand, by the point it is pinned at) takes them. */
  std::vector<bool> hangs(n), held_points(n), put_back(n);
  if (!setup_frame) {
    const auto moved_here = [&](size_t j) { return source[j] >= 0 && edited(size_t(source[j])); };
    const auto moves_it = [&](size_t j) { return moved_here(j) || (changed[j] && edited(j)); };
    for (const auto &[i, chain] : pinned) {
      if ((any_picked && (moved_here(i) || std::any_of(chain.begin(), chain.end(), moved_here))) || !moved_above(i, chain, moves_it)) {
        continue;
      }
      held_points[i] = true;
      for (const size_t j : chain) {
        hangs[j] = true;
      }
    }
    /* And what hangs from it, but for what was moved here itself. */
    for (const int i : bones_parents_first(armature)) {
      hangs[size_t(i)] = hangs[size_t(i)] || (below(size_t(i), hangs) && !(any_picked && moved_here(size_t(i))));
    }
  }
  std::vector<Bone> began = original;
  if (!setup_frame) {
    /* An arm there that takes this one's: from where it shows, as the arm moved here began (what IK turns in its values). */
    std::vector<bool> receives(n);
    for (size_t i = 0; i < n; i++) {
      receives[i] = source[i] >= 0 && !hangs[i];
    }
    armature.bones = ik_turns_taken_in(armature, armature.bones, receives);
    began = ik_turns_taken_in(armature, original, receives);
  }
  const auto reflect = [](float2 p) { return float2(-p.x, p.y); };
  std::vector<Transform2D> frame(n), rest(n), flip(n);
  for (const int i : bones_parents_first(armature)) {
    Bone &b = armature.bones[i];
    const auto parent = index.find(b.parent);
    const bool has_parent = parent != index.end() && parent->second != i;
    const Transform2D parent_frame = has_parent ? frame[parent->second] : bone_outer_frame(b, setup_frame);
    const Transform2D parent_rest = has_parent ? rest[parent->second] : bone_outer_frame(b, true);
    const Bone *up = has_parent ? &armature.bones[size_t(parent->second)] : nullptr;
    const Transform2D parent_flip = has_parent ? flip[parent->second] : Transform2D();
    rest[i] = parent_rest * bone_local(b.setup_position, b.setup_angle, b.setup_scale);
    const Transform2D keep_end = has_parent ? bone_keep_end_values(b, armature.bones[size_t(parent->second)], setup_frame) :
                                              bone_outer_keep_end(b, setup_frame);
    if (source[i] >= 0 && !hangs[size_t(i)]) {
      const Bone &src = armature.bones[source[i]];
      const Transform2D to_parent = (parent_frame * keep_end).inverted();
      const Transform2D to_axes =
          bone_parent_axes(b, bone_values_carry(b, up, parent_frame, parent_flip, setup_frame), parent_rest, setup_frame).inverted();
      const float2 h = to_parent.apply(reflect(after[source[i]].head));
      const float2 t = h + to_axes.apply_vector(reflect(after[source[i]].tail) - reflect(after[source[i]].head));
      /* (And what hangs from it in a bone layer of its own turns back as much as here, the other way: Keep Angle.) */
      b.ik_turned.by = original[size_t(i)].ik_turned.by - (src.ik_turned.by - original[size_t(source[i])].ik_turned.by);
      b.position = h;
      b.scale = src.scale;
      if (distance(h, t) > 1e-7f) {
        float angle = angle_along(b, t - h);
        angle += 2.0f * PI * std::round((b.angle - angle) / (2.0f * PI));
        b.angle = angle;
      }
      /* Length isn't animated: only the setup pose takes the other side's. */
      if (setup_frame) {
        b.length = src.length;
      }
      else {
        unmoved_values_keep(b, began[size_t(i)]);
      }
    }
    else if ((children_stay || (stays_with != 0 && up && bone_mirror_id(armature, up->id) == stays_with)) && !setup_frame &&
             has_parent && source[parent->second] >= 0 &&
             !hangs[size_t(parent->second)] && !changed[i] && !bone_is_controller(b))
    {
      /* What hangs from a bone moved for the other side stays, as on this side. */
      if (shown_before.empty()) {
        shown_before = bones_full_pose(original, false, armature.pose_frame, nullptr);
      }
      child_put_back(armature, began, shown_before, size_t(i), size_t(parent->second), false);
      put_back[size_t(i)] = true;
    }
    frame[i] = bone_on_parent(b, parent_frame, parent_rest, bone_local(keep_end.apply(b.position), b.angle, b.scale), setup_frame,
                              bone_values_carry(b, up, parent_frame, parent_flip, setup_frame));
    flip[i] = bone_values_flip(b, up, parent_flip, rest[i], setup_frame);
  }
  if (setup_frame) {
    /* The other side's bones that followed move whole; what hangs from them stays, as on this side. */
    std::vector<std::pair<bool, bool>> moves = picked_joints(armature);
    for (size_t i = 0; i < n; i++) {
      if (source[i] >= 0) {
        moves[i] = {true, true};
      }
    }
    hold_still_joints(armature, original, moves);
  }
  else if (std::find(held_points.begin(), held_points.end(), true) != held_points.end()) {
    armature_ik_hold(armature, original, n, BoneConstraintType::IKEnd, stretch, put_back, &held_points);
  }
}

/* Left and Right anywhere in `name`, the first found swapped. */
static std::string side_words_flipped(const std::string &name)
{
  static const std::pair<const char *, const char *> words[] = {{"Left", "Right"}, {"left", "right"}, {"LEFT", "RIGHT"}};
  for (const auto &[l, r] : words) {
    for (const auto &[from, to] : {std::pair{l, r}, std::pair{r, l}}) {
      if (const size_t at = name.find(from); at != std::string::npos) {
        return name.substr(0, at) + to + name.substr(at + std::string(from).size());
      }
    }
  }
  return name;
}

int bone_name_side(const std::string &name)
{
  /* The two names part at the side's own letter. */
  const std::string other = bone_mirror_name(name);
  for (size_t i = 0; i < name.size() && i < other.size(); i++) {
    if (name[i] != other[i]) {
      return name[i] == 'L' || name[i] == 'l' ? 1 : -1;
    }
  }
  return 0;
}

std::string bone_mirror_name(const std::string &name)
{
  /* A number at the end stays there, after a dot (unique names), a space (a copy's) or
   * an underscore: "arm_L.001" <-> "arm_R.001", "Eye_Lash_L 2" <-> "Eye_Lash_R 2". */
  if (const size_t sep = name.find_last_of(". _"); sep != std::string::npos && sep > 0 && sep + 1 < name.size() &&
                                                    name.find_first_not_of("0123456789", sep + 1) == std::string::npos)
  {
    const std::string base = name.substr(0, sep);
    const std::string flipped = bone_mirror_name(base);
    if (flipped != base) {
      return flipped + name.substr(sep);
    }
  }
  /* Suffixes first (_L, .L, -L, " L", either case), then prefixes (L_, L., L-, "L ", either case), then
   * Left/Right anywhere. */
  static const std::pair<const char *, const char *> suffixes[] = {
      {"_L", "_R"}, {".L", ".R"}, {"-L", "-R"}, {" L", " R"}, {"_l", "_r"}, {".l", ".r"}, {"-l", "-r"}, {" l", " r"}};
  for (const auto &[l, r] : suffixes) {
    for (const auto &[from, to] : {std::pair{l, r}, std::pair{r, l}}) {
      const std::string f = from;
      if (name.size() > f.size() && name.compare(name.size() - f.size(), f.size(), f) == 0) {
        return name.substr(0, name.size() - f.size()) + to;
      }
    }
  }
  static const std::pair<const char *, const char *> prefixes[] = {
      {"L_", "R_"}, {"L.", "R."}, {"L-", "R-"}, {"L ", "R "}, {"l_", "r_"}, {"l.", "r."}, {"l-", "r-"}, {"l ", "r "}};
  for (const auto &[l, r] : prefixes) {
    for (const auto &[from, to] : {std::pair{l, r}, std::pair{r, l}}) {
      const std::string f = from;
      if (name.size() > f.size() && name.compare(0, f.size(), f) == 0) {
        return to + name.substr(f.size());
      }
    }
  }
  return side_words_flipped(name);
}

std::string action_mirror_name(const std::string &action, const std::string &bone)
{
  /* "Pupil_L Left" of bone Pupil_L: the bone's side and the way it goes both flip, "Pupil_R Right". Flipping only the
   * first side found would give "Pupil_L Right", the same bone's other action. */
  const std::string other = bone_mirror_name(bone);
  const size_t at = other != bone && !bone.empty() ? action.find(bone) : std::string::npos;
  if (at == std::string::npos) {
    return bone_mirror_name(action);
  }
  return side_words_flipped(action.substr(0, at)) + other + side_words_flipped(action.substr(at + bone.size()));
}

uint64_t bone_mirror_id(const Layer &armature, uint64_t id)
{
  const Bone *bone = bone_find(armature, id);
  if (!bone) {
    return id;
  }
  const std::string other = bone_mirror_name(bone->name);
  if (other == bone->name) {
    return id;
  }
  const Bone *mirror = bone_find_by_name(armature, other);
  return mirror ? mirror->id : id;
}

static const Layer *armature_in(const std::vector<Layer> &list, const Layer *armature, uint64_t id)
{
  for (const Layer &layer : list) {
    if (layer.id == id) {
      return armature;
    }
    if (const Layer *found = armature_in(layer.children, layer.is_bone_layer() ? &layer : armature, id)) {
      return found;
    }
  }
  return nullptr;
}

static Color hex_color(unsigned rgb)
{
  return {float((rgb >> 16) & 0xff) / 255.0f, float((rgb >> 8) & 0xff) / 255.0f, float(rgb & 0xff) / 255.0f, 1.0f};
}

/* The bone colour sets (`tarm`), and the Default Colors as Open Animate draws bones.
 * Ported from Blender's `release/datafiles/userdef/userdef_default_theme.c` (GPL-2.0-or-later). */
static const struct {
  const char *name;
  unsigned regular, select, active;
} BONE_COLOR_SETS[BONE_COLOR_THEME_SETS + 1] = {
    {"Default Colors", 0x9a9a9a, 0xff8c00, 0xffc050}, {"01 - Red", 0x9a0000, 0xbd1111, 0xf70a0a},
    {"02 - Orange", 0xf74018, 0xf66913, 0xfa9900},    {"03 - Green", 0x1e9109, 0x59b70b, 0x83ef1d},
    {"04 - Blue", 0x0a3694, 0x3667df, 0x5ec1ef},      {"05 - Pink", 0xa9294e, 0xc1416a, 0xf05d91},
    {"06 - Purple", 0x430c78, 0x543aa3, 0x8764d5},    {"07 - Teal", 0x24785a, 0x3c9579, 0x6fb6ab},
    {"08 - Slate", 0x4b707c, 0x6a8691, 0x9bc2cd},     {"09 - Yellow", 0xf4c90c, 0xeec236, 0xf3ff00},
    {"10 - Black", 0x1e2024, 0x484c56, 0xffffff},     {"11 - Magenta", 0x6f2f6a, 0x9845be, 0xd330d6},
    {"12 - Lime", 0x6c8e22, 0x7fb022, 0xbbef5b},      {"13 - Gray", 0x8d8d8d, 0xb0b0b0, 0xdedede},
    {"14 - Brown", 0x834326, 0x8b5811, 0xbd6a11},     {"15 - Dark Green", 0x08310e, 0x1c430b, 0x34622b}};

BoneColors bone_color_set(int set)
{
  const auto &s = BONE_COLOR_SETS[std::clamp(set, 0, BONE_COLOR_THEME_SETS)];
  return {hex_color(s.regular), hex_color(s.select), hex_color(s.active)};
}

const char *bone_color_set_name(int set)
{
  return set == BONE_COLOR_CUSTOM ? "Custom Color Set" : BONE_COLOR_SETS[std::clamp(set, 0, BONE_COLOR_THEME_SETS)].name;
}

std::string bone_color_set_identifier(int set)
{
  if (set == BONE_COLOR_CUSTOM) {
    return "CUSTOM";
  }
  if (set <= 0 || set > BONE_COLOR_THEME_SETS) {
    return "DEFAULT";
  }
  return std::string(set < 10 ? "THEME0" : "THEME") + std::to_string(set);
}

int bone_color_set_from_identifier(const std::string &identifier)
{
  for (int set = 0; set <= BONE_COLOR_CUSTOM; set++) {
    if (bone_color_set_identifier(set) == identifier) {
      return set;
    }
  }
  return -1;
}

BoneColors bone_colors(const Bone &bone)
{
  if (bone.color_set == BONE_COLOR_CUSTOM) {
    return {bone.custom_colors[0], bone.custom_colors[1], bone.custom_colors[2]};
  }
  return bone_color_set(bone.color_set);
}

void bone_set_color_set(Bone &bone, int set)
{
  if (set == BONE_COLOR_CUSTOM && bone.color_set != BONE_COLOR_CUSTOM) {
    const BoneColors from = bone_colors(bone);
    bone.custom_colors = {from.regular, from.select, from.active};
  }
  bone.color_set = std::clamp(set, 0, BONE_COLOR_CUSTOM);
}

BoneColors layer_colors(const Layer &layer)
{
  if (layer.color_set == BONE_COLOR_CUSTOM) {
    return {layer.custom_colors[0], layer.custom_colors[1], layer.custom_colors[2]};
  }
  return bone_color_set(layer.color_set);
}

void layer_set_color_set(Layer &layer, int set)
{
  if (set == BONE_COLOR_CUSTOM && layer.color_set != BONE_COLOR_CUSTOM) {
    const BoneColors from = layer_colors(layer);
    layer.custom_colors = {from.regular, from.select, from.active};
  }
  layer.color_set = std::clamp(set, 0, BONE_COLOR_CUSTOM);
}

Collection *collection_find(Document &doc, uint64_t id)
{
  for (Collection &c : doc.collections) {
    if (c.id == id && id != 0) {
      return &c;
    }
  }
  return nullptr;
}

const Collection *collection_find(const Document &doc, uint64_t id)
{
  return collection_find(const_cast<Document &>(doc), id);
}

Collection *collection_find_by_name(Document &doc, const std::string &name)
{
  for (Collection &c : doc.collections) {
    if (c.name == name) {
      return &c;
    }
  }
  return nullptr;
}

const Collection *collection_find_by_name(const Document &doc, const std::string &name)
{
  return collection_find_by_name(const_cast<Document &>(doc), name);
}

std::string collection_name(const Document &doc, uint64_t id)
{
  const Collection *c = collection_find(doc, id);
  return c ? c->name : std::string();
}

std::string collection_unique_name(const Document &doc, const std::string &name)
{
  const auto taken = [&](const std::string &n) {
    return n == BONE_COLLECTION_ALL || collection_find_by_name(doc, n) != nullptr;
  };
  const std::string base = name.empty() ? "Collection" : name;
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

Collection &collection_new(Document &doc, const std::string &name)
{
  Collection c;
  c.id = doc.next_collection_id++;
  c.name = collection_unique_name(doc, name);
  doc.collections.push_back(std::move(c));
  return doc.collections.back();
}

Collection *collection_ensure(Document &doc, const std::string &name)
{
  if (name.empty() || name == BONE_COLLECTION_ALL) {
    return nullptr;
  }
  Collection *c = collection_find_by_name(doc, name);
  return c ? c : &collection_new(doc, name);
}

static void collection_drop(std::vector<Layer> &list, uint64_t id)
{
  for (Layer &l : list) {
    std::erase(l.collections, id);
    for (Bone &b : l.bones) {
      std::erase(b.collections, id);
    }
    bone_collection_remove(l, id);
    collection_drop(l.children, id);
  }
}

static int collection_empty(std::vector<Layer> &list, uint64_t id)
{
  int left = 0;
  for (Layer &l : list) {
    left += int(std::erase(l.collections, id));
    for (Bone &b : l.bones) {
      left += int(std::erase(b.collections, id));
    }
    left += collection_empty(l.children, id);
  }
  return left;
}

void collection_selected_change(Document &doc, Layer &armature, uint64_t id, bool assign, int *r_bones,
                                int *r_drawings)
{
  /* As armature.collection_assign and _unassign find them: what they would change. */
  const auto changes = [&](const std::vector<uint64_t> &ids) {
    return (std::find(ids.begin(), ids.end(), id) != ids.end()) != assign;
  };
  *r_bones = 0;
  *r_drawings = 0;
  for (const Bone &b : armature.bones) {
    *r_bones += (b.selected || b.select_head || b.select_tail) && changes(b.collections);
  }
  for (const Layer *d : collection_drawings(doc, armature)) {
    *r_drawings += changes(d->collections);
  }
}

std::string collection_change_text(int bones, int drawings)
{
  std::string text;
  if (bones > 0) {
    text = std::to_string(bones) + (bones == 1 ? " bone" : " bones");
  }
  if (drawings > 0) {
    text += (text.empty() ? "" : ", ") + std::to_string(drawings) + (drawings == 1 ? " drawing" : " drawings");
  }
  return text;
}

int collection_layers_change(Document &doc, uint64_t layer, uint64_t id, bool assign)
{
  /* As layer.collection_link with all: the layer and every picked one. */
  int n = 0;
  for (const Layer *l : document_layers_flat(doc)) {
    if ((l->selected || l->id == layer) &&
        (std::find(l->collections.begin(), l->collections.end(), id) != l->collections.end()) != assign)
    {
      n++;
    }
  }
  return n;
}

std::string collection_layers_change_text(int layers)
{
  return layers == 0 ? std::string() : std::to_string(layers) + (layers == 1 ? " layer" : " layers");
}

int collection_unassign_all(Document &doc, uint64_t id)
{
  return collection_empty(doc.layers, id);
}

void collection_delete(Document &doc, uint64_t id)
{
  std::erase_if(doc.collections, [&](const Collection &c) { return c.id == id; });
  collection_drop(doc.layers, id);
}

std::vector<std::string> collection_names(const Document &doc, const std::vector<uint64_t> &ids)
{
  std::vector<std::string> names;
  for (const uint64_t id : ids) {
    if (const Collection *c = collection_find(doc, id)) {
      names.push_back(c->name);
    }
  }
  return names;
}

BoneCollection *bone_collection_find(Layer &armature, uint64_t id)
{
  for (BoneCollection &c : armature.bone_collections) {
    if (c.id == id && id != 0) {
      return &c;
    }
  }
  return nullptr;
}

const BoneCollection *bone_collection_find(const Layer &armature, uint64_t id)
{
  return bone_collection_find(const_cast<Layer &>(armature), id);
}

BoneCollection *bone_collection_find_by_name(const Document &doc, Layer &armature, const std::string &name)
{
  const Collection *c = collection_find_by_name(doc, name);
  return c ? bone_collection_find(armature, c->id) : nullptr;
}

static bool any_solo(const Layer &armature)
{
  return armature.all_bones_solo || std::any_of(armature.bone_collections.begin(), armature.bone_collections.end(),
                                                [](const BoneCollection &c) { return c.solo; });
}

bool bone_collection_all_shown(const Layer &armature)
{
  return any_solo(armature) ? armature.all_bones_solo : armature.all_bones_visible;
}

bool bone_collection_shown(const Layer &armature, const BoneCollection &collection)
{
  return any_solo(armature) ? collection.solo : collection.visible;
}

bool bone_collections_show(const Layer &armature, const std::vector<uint64_t> &collections)
{
  /* Shown while any collection holding it shows; All holds everything. One in none of the panel's
   * collections (in no collection at all, or, seen from a bone layer around its own, in none on this panel) has
   * nothing here to hide it, so it shows even with All hidden. */
  if (bone_collection_all_shown(armature)) {
    return true;
  }
  bool held = false;
  for (const uint64_t id : collections) {
    if (const BoneCollection *c = bone_collection_find(armature, id)) {
      if (bone_collection_shown(armature, *c)) {
        return true;
      }
      held = true;
    }
  }
  return !held;
}

bool bone_shown(const Layer &armature, const Bone &bone)
{
  return bone_collections_show(armature, bone.collections);
}

std::vector<const Layer *> bone_panels(const Document &doc, const Layer &armature)
{
  const Layer *worked = layer_find(doc, doc.active_layer);
  if (!worked || worked == &armature || !worked->is_bone_layer() || !armature.sub_bone_group) {
    return {&armature};
  }
  /* Down from the bone layer worked in through the sub bone groups shown inside it, as editable_layers walks. */
  std::vector<const Layer *> path{worked};
  const auto find = [&](auto &&self, const Layer &parent) -> bool {
    for (const Layer &layer : parent.children) {
      if (!layer.is_bone_layer()) {
        if (self(self, layer)) {
          return true;
        }
      }
      else if (layer.sub_bone_group && layer.shown()) {
        path.push_back(&layer);
        if (&layer == &armature || self(self, layer)) {
          return true;
        }
        path.pop_back();
      }
    }
    return false;
  };
  return find(find, *worked) ? path : std::vector<const Layer *>{&armature};
}

bool bone_shown(const std::vector<const Layer *> &panels, const Bone &bone)
{
  return std::all_of(panels.begin(), panels.end(),
                     [&](const Layer *panel) { return bone_collections_show(*panel, bone.collections); });
}

bool layer_edited_with_bones(const Document &doc, const Layer &layer)
{
  const Layer *armature = layer.edit_with_bones && layer.type == LayerType::Vector ? layer_armature(doc, layer.id)
                                                                                    : nullptr;
  return armature && bone_collections_show(*armature, layer.collections);
}

BoneCollection &bone_collection_add(Layer &armature, uint64_t id)
{
  if (BoneCollection *had = bone_collection_find(armature, id)) {
    armature.active_collection = id;
    return *had;
  }
  BoneCollection c;
  c.id = id;
  /* After the active one (All, first of all, puts it at the top). */
  auto at = bone_collection_find(armature, armature.active_collection) ? armature.bone_collections.end()
                                                                         : armature.bone_collections.begin();
  for (auto it = armature.bone_collections.begin(); it != armature.bone_collections.end(); ++it) {
    if (it->id == armature.active_collection) {
      at = it + 1;
    }
  }
  at = armature.bone_collections.insert(at, std::move(c));
  armature.active_collection = at->id;
  return *at;
}

void bone_collection_ensure(Layer &armature, uint64_t id)
{
  if (id != 0 && !bone_collection_find(armature, id)) {
    BoneCollection c;
    c.id = id;
    armature.bone_collections.push_back(c);
  }
}

void bone_collection_remove(Layer &armature, uint64_t id)
{
  const auto it = std::find_if(armature.bone_collections.begin(), armature.bone_collections.end(),
                               [&](const BoneCollection &c) { return c.id == id; });
  if (it == armature.bone_collections.end()) {
    return;
  }
  const size_t at = size_t(it - armature.bone_collections.begin());
  armature.bone_collections.erase(it);
  if (armature.active_collection == id) {
    /* The one before it (All before the first). */
    armature.active_collection = at == 0 ? 0 : armature.bone_collections[at - 1].id;
  }
}

Layer *collection_armature(Document &doc)
{
  Layer *active = document_active_layer(doc);
  if (!active) {
    return nullptr;
  }
  if (active->is_bone_layer()) {
    return active;
  }
  return active->type == LayerType::Vector ? const_cast<Layer *>(layer_armature(doc, active->id)) : nullptr;
}

std::vector<Layer *> collection_drawings(Document &doc, const Layer &armature)
{
  std::vector<Layer *> drawings;
  for (const Layer *l : document_layers_flat(doc)) {
    /* Picked in the Layers editor, the active layer, or selected in the viewport: a drawing edited
     * along with the bones with some of its points (or handles) selected. */
    const auto points_picked = [&] {
      if (!layer_edited_with_bones(doc, *l)) {
        return false;
      }
      for (const MeshPoint &p : l->drawing.points) {
        if (p.selected) {
          return true;
        }
      }
      for (const Curve &curve : l->drawing.curves) {
        for (const CurvePoint &cp : curve.points) {
          if (cp.select_in || cp.select_out) {
            return true;
          }
        }
      }
      return false;
    };
    if (l->type != LayerType::Vector || !l->edit_with_bones ||
        !(l->selected || l->id == doc.active_layer || points_picked()))
    {
      continue;
    }
    if (const Layer *owner = layer_armature(doc, l->id); owner && owner->id == armature.id) {
      drawings.push_back(layer_find(doc, l->id));
    }
  }
  return drawings;
}

void collection_targets(Document &doc, bool in_layers, std::vector<Bone *> &r_bones, std::vector<Layer *> &r_layers)
{
  Layer *active = document_active_layer(doc);
  if (!in_layers && active && active->is_bone_layer()) {
    for (Bone &b : active->bones) {
      if (b.selected || b.select_head || b.select_tail) {
        r_bones.push_back(&b);
      }
    }
    r_layers = collection_drawings(doc, *active);
    return;
  }
  for (const Layer *l : document_layers_flat(doc)) {
    if (l->selected || l->id == doc.active_layer) {
      r_layers.push_back(layer_find(doc, l->id));
    }
  }
}

void armature_deselect_hidden(Layer &armature)
{
  for (Bone &b : armature.bones) {
    if (!bone_shown(armature, b)) {
      b.selected = b.select_head = b.select_tail = false;
    }
  }
}

const Layer *layer_armature(const Document &doc, uint64_t layer_id)
{
  /* By the index: the nearest bone layer above it. */
  if (layer_index_active(doc)) {
    Document &d = const_cast<Document &>(doc);
    if (!layer_find(d, layer_id)) {
      return nullptr;
    }
    for (const Layer *p = layer_parent(d, layer_id); p; p = layer_parent(d, p->id)) {
      if (p->is_bone_layer()) {
        return p;
      }
    }
    return nullptr;
  }
  return armature_in(doc.layers, nullptr, layer_id);
}

static const Layer *binding_group_in(const std::vector<Layer> &list, const Layer *group, uint64_t id)
{
  for (const Layer &layer : list) {
    if (layer.id == id) {
      return group;
    }
    /* A bone layer starts again: groups above it bind to another skeleton. */
    const Layer *inside = layer.is_bone_layer()                                 ? nullptr
                          : !group && layer.is_group() && layer.bound_bone() != 0 ? &layer
                                                                                 : group;
    if (const Layer *found = binding_group_in(layer.children, inside, id)) {
      return found;
    }
  }
  return nullptr;
}

const Layer *layer_binding_group(const Document &doc, uint64_t layer_id)
{
  /* By the index: the layer's groups, from the top down, as binding_group_in passes them. */
  if (layer_index_active(doc)) {
    std::vector<const Layer *> above;
    for (const Layer *p = layer_parent(const_cast<Document &>(doc), layer_id); p;
         p = layer_parent(const_cast<Document &>(doc), p->id))
    {
      above.push_back(p);
    }
    const Layer *group = nullptr;
    for (auto it = above.rbegin(); it != above.rend(); ++it) {
      const Layer &layer = **it;
      group = layer.is_bone_layer() ? nullptr : !group && layer.is_group() && layer.bound_bone() != 0 ? &layer : group;
    }
    return group;
  }
  return binding_group_in(doc.layers, nullptr, layer_id);
}

const Layer &layer_bone_binder(const Document &doc, const Layer &layer)
{
  const Layer *group = layer_binding_group(doc, layer.id);
  return group ? *group : layer;
}

bool layer_moved_whole(const Document &doc, const Layer &layer)
{
  return layer_bone_binder(doc, layer).followed_bone() != 0;
}

const Layer *layer_whole_binder(const Document &doc, const Layer &layer)
{
  const Layer *group = layer_binding_group(doc, layer.id);
  if (!group || group == &layer) {
    return layer.followed_bone() != 0 ? &layer : nullptr;
  }
  return group->points_follow_bone() && !layer.is_group() && !layer.has_drawing() ? group : nullptr;
}

static bool knob_followed(const Bone *pb, const Bone &child)
{
  return pb && child.follow_knob && bone_is_controller(*pb);
}

const Transform2D &bone_hung_from(const BonePose &parent, const Bone *pb, const Bone &child)
{
  return knob_followed(pb, child) ? parent.knob : parent.pose;
}

Transform2D bone_axes_hung_from(const BonePose &parent, const Bone *pb, const Bone &child)
{
  const Transform2D &kept = parent.kept;
  return knob_followed(pb, child) ? parent.knob : bone_carried_by(parent, child) * Transform2D{kept.a, kept.b, kept.c, kept.d, 0.0f, 0.0f};
}

Transform2D bone_kept_hung_from(const BonePose &parent, const Bone *pb, const Bone &child)
{
  return knob_followed(pb, child) ? Transform2D() : parent.kept;
}

Transform2D bone_outer_frame(const Bone &bone, bool setup_frame)
{
  return bone.outer_bone == 0 ? Transform2D() : setup_frame ? bone.outer_setup : bone.outer_pose;
}

/* How much a frame scales lengths. */
float frame_size(const Transform2D &t)
{
  return std::sqrt(std::fabs(t.a * t.d - t.b * t.c));
}

/* A bone's length and position keys are in its parent's frame: hung from one of another size (a bone layer around it
 * scaled), they are scaled by `by` to stay the same size. */
void bone_position_keys_map(Bone &bone, const Transform2D &by)
{
  if (std::fabs(by.a - 1.0f) <= 1e-6f && std::fabs(by.b) <= 1e-6f && std::fabs(by.c) <= 1e-6f && std::fabs(by.d - 1.0f) <= 1e-6f) {
    return;
  }
  const auto map = [&](Key<float2> &k) {
    k.value = by.apply_vector(k.value);
    key_path_shape_map(k, [&](float2 &v) { v = by.apply_vector(v); });
  };
  for (Key<float2> &k : bone.position_keys.keys) {
    map(k);
  }
  for (auto &[name, keys] : bone.position_keys.actions.writable()) {
    for (Key<float2> &k : keys) {
      map(k);
    }
  }
  for (auto &[name, k] : bone.position_keys.action_setup.writable()) {
    k.path_in = by.apply_vector(k.path_in);
    k.path_out = by.apply_vector(k.path_out);
  }
}

Transform2D bone_changes_map(const Bone &bone, const Transform2D &parent, float angle, const Transform2D &hung, float hung_angle)
{
  const float size = frame_size(hung) / std::max(frame_size(parent), 1e-12f);
  const Transform2D even = Transform2D::scaling({size, size});
  /* A knob's place is in its box. */
  if (bone_is_controller(bone) || frame_size(parent) <= 1e-9f || frame_size(hung) <= 1e-9f) {
    return even;
  }
  Transform2D by = Transform2D::rotate(-angle) * parent.inverted() * hung * Transform2D::rotate(hung_angle);
  by.tx = by.ty = 0.0f;
  const float off = 1e-5f * std::max(size, 1e-6f);
  /* Sizes alone (and turned over), to the last bit. */
  if (std::fabs(by.b) <= off && std::fabs(by.c) <= off && std::fabs(std::fabs(by.a) - size) <= off &&
      std::fabs(std::fabs(by.d) - size) <= off)
  {
    return Transform2D::scaling({std::copysign(size, by.a), std::copysign(size, by.d)});
  }
  return by;
}

/* A bone's frame from where it runs in bone layer space, given its parent's frame. */
void bone_place(Bone &bone, const Transform2D &parent, float2 head, float2 tail)
{
  const Transform2D to_parent = parent.inverted();
  const float2 h = to_parent.apply(head), t = to_parent.apply(tail);
  bone.position = h;
  bone.angle = std::atan2(t.y - h.y, t.x - h.x);
  bone.length = distance(h, t);
  bone.scale = {1.0f, 1.0f};
}

Transform2D frame_hung(const Bone &bone, const Transform2D &setup)
{
  const Transform2D own = bone_local({0.0f, 0.0f}, bone.angle, bone.scale);
  if (std::fabs(bone.scale.x) <= 1e-6f || std::fabs(bone.scale.y) <= 1e-6f) {
    const float size = frame_size(setup);
    return Transform2D::scaling({size, size});
  }
  return setup * own.inverted();
}

void bone_placed_flip(Bone &bone, float2 scale)
{
  if (scale.y < 0.0f && bone.length > 0.0f) {
    bone.angle = std::remainder(bone.angle + PI, 2.0f * PI);
  }
}

/* Hung from a frame flipped where the one before wasn't, or the other way round: a turn one way is a turn the other, the bend
 * at rest, the keys and the limits. (Which way it rests, bone_place works out.) */
static void bone_turns_over(Bone &bone)
{
  const auto over = [](Channel<float> &keys) {
    channel_values_map(keys, [](float v) { return -v; });
    keys.last = -keys.last;
    keys.from_action_bones = -keys.from_action_bones;
  };
  over(bone.angle_keys);
  bone_curve_channels(bone, [&](std::string_view name, float &value, Channel<float> &keys) {
    if (bone_curve_channel_is_angle(name)) {
      value = -value;
      over(keys);
    }
  });
  for (BoneConstraint &c : bone.constraints) {
    c.min_angle = -std::exchange(c.max_angle, -c.min_angle);
  }
}

bool frames_turned_over(const Transform2D &a, const Transform2D &b)
{
  return linear_det(a) * linear_det(b) < 0.0f;
}

void bone_place_kept(Bone &bone, const Transform2D &parent, float2 head, float2 tail, const Transform2D &hung)
{
  const float was = bone.angle;
  const float length = bone.length;
  const float2 scale = bone.scale;
  bone_place(bone, parent, head, tail);
  const float along = std::fabs(scale.y);
  const float shown = bone.length;
  bone_placed_flip(bone, scale);
  bone.length = length * (frame_size(hung) / std::max(frame_size(parent), 1e-12f));
  bone_position_keys_map(bone, bone_changes_map(bone, parent, bone.angle, hung, was));
  if (!bone_is_controller(bone) && frames_turned_over(parent, hung)) {
    bone_turns_over(bone);
  }
  /* Under a frame stretched one way its length isn't its parents' sizes' share alone. */
  if (along > 1e-6f && std::fabs(shown / along - bone.length) > 1e-5f * std::max(bone.length, 1e-6f)) {
    bone.length = shown / along;
  }
  bone.scale = scale;
}

/* A bone's frame at rest from its values as they are now, not yet taken as the setup. */
static Transform2D bone_rest_now(const Layer &armature, const Bone &b, int depth = 0)
{
  const Bone *up = b.parent && b.parent != b.id && depth < 256 ? bone_find(armature, b.parent) : nullptr;
  const Transform2D parent = up ? bone_rest_now(armature, *up, depth + 1) : bone_outer_frame(b, true);
  return parent * bone_local(b.position, b.angle, b.scale);
}

static Transform2D bone_hung_now(const Layer &armature, const Bone &b)
{
  const Bone *up = b.parent && b.parent != b.id ? bone_find(armature, b.parent) : nullptr;
  return up ? bone_rest_now(armature, *up) : bone_outer_frame(b, true);
}

BonesRestKeep::BonesRestKeep(const Layer &armature, uint64_t bone)
{
  std::vector<std::pair<int, const Bone *>> family;
  for (const Bone &b : armature.bones) {
    int depth = 0;
    const Bone *at = &b;
    while (at && at->id != bone && depth < 256) {
      at = bone_find(armature, at->parent);
      depth++;
    }
    if (at && at->id == bone) {
      family.emplace_back(depth, &b);
    }
  }
  std::stable_sort(family.begin(), family.end(), [](const auto &a, const auto &b) { return a.first < b.first; });
  for (const auto &[depth, b] : family) {
    const Transform2D parent = bone_hung_now(armature, *b);
    const Transform2D own = parent * bone_local(b->position, b->angle, b->scale);
    rests_.push_back({b->id, parent, own, own.apply({0.0f, 0.0f}), own.apply({b->length, 0.0f})});
  }
}

/* The bones of the bone layers among `layers`, and inside them, that hang from bone `parent` of bone layer `outer` stay
 * where they rest as that bone's own frame at rest changes by `change`. */
static void hung_inside_keep(std::vector<Layer> &layers, uint64_t outer, uint64_t parent, const Transform2D &change, bool setup)
{
  for (Layer &l : layers) {
    for (Bone &b : l.bones) {
      if (b.outer_layer == outer && b.outer_bone == parent) {
        const BonesRestKeep kept(l, b.id);
        b.outer_setup = b.outer_setup * change;
        kept.finish(l, setup);
      }
    }
    hung_inside_keep(l.children, outer, parent, change, setup);
  }
}

void BonesRestKeep::finish(Layer &armature, bool setup) const
{
  for (const Rest &rest : rests_) {
    Bone *b = bone_find(armature, rest.id);
    if (!b) {
      continue;
    }
    const Transform2D parent = bone_hung_now(armature, *b);
    const float size = std::max(frame_size(rest.parent), 1e-6f);
    const auto off = [&](float a, float c) { return std::fabs(a - c) > 1e-5f * size; };
    if (&rest != &rests_.front() && !off(parent.a, rest.parent.a) && !off(parent.b, rest.parent.b) &&
        !off(parent.c, rest.parent.c) && !off(parent.d, rest.parent.d))
    {
      /* What it hangs from is where it was: so is it, to the last bit. */
      continue;
    }
    bone_place_kept(*b, parent, rest.head, rest.tail, rest.parent);
    if (setup) {
      b->setup_position = b->position;
      b->setup_angle = b->angle;
    }
  }
  for (const Rest &rest : rests_) {
    const Bone *b = bone_find(armature, rest.id);
    if (!b || frame_size(rest.own) <= 1e-9f) {
      continue;
    }
    const Transform2D change = rest.own.inverted() * bone_rest_now(armature, *b);
    if (std::fabs(change.a - 1.0f) > 1e-5f || std::fabs(change.b) > 1e-5f || std::fabs(change.c) > 1e-5f ||
        std::fabs(change.d - 1.0f) > 1e-5f)
    {
      hung_inside_keep(armature.children, armature.id, rest.id, change, setup);
    }
  }
}

/* Bone `b` of `inner` hangs from bone `parent` of `outer`, a bone layer around it, staying where it rests. (Onto a
 * controller, from its knob, unless not `follow_knob`: from its box.) */
bool bone_outer_parent_set(Document &doc, Layer &inner, Bone &b, Layer &outer, uint64_t parent, bool follow_knob)
{
  const std::vector<BonePose> poses = armature_pose(inner);
  const std::vector<BonePose> up = armature_pose(outer);
  const BonePose *self = bone_pose_find(poses, b.id);
  const BonePose *pp = bone_pose_find(up, parent);
  if (!self || !pp || !layer_inside(doc, inner.id, outer.id)) {
    return false;
  }
  const Transform2D frame = layer_setup_relative_transform(doc, inner.id, outer.id) * pp->setup;
  const BonesRestKeep kept(inner, b.id);
  b.parent = 0;
  b.connected = false;
  b.outer_layer = outer.id;
  b.outer_bone = parent;
  b.follow_knob = follow_knob;
  b.outer_setup = b.outer_pose = b.outer_carry = frame;
  b.outer_kept = b.outer_flip = Transform2D();
  b.outer_stretch = 1.0f;
  b.outer_length = 0.0f;
  b.outer_still.reset();
  kept.finish(inner, true);
  return true;
}

/* It lets go of a parent in a bone layer around it, staying where it rests. */
void bone_outer_parent_clear(const Layer &inner, Bone &b)
{
  const BonesRestKeep kept(inner, b.id);
  b.outer_layer = b.outer_bone = 0;
  b.outer_setup = b.outer_pose = b.outer_carry = b.outer_kept = b.outer_flip = Transform2D();
  b.outer_stretch = 1.0f;
  b.outer_length = 0.0f;
  b.outer_still.reset();
  kept.finish(const_cast<Layer &>(inner), true);
}

/* The same where the parent is gone (deleted, or no longer around its bone layer), found on any frame: the poses shown,
 * here and in the bone layers inside, stay as the changes from rest that their keys hold. */
static void bone_outer_parent_lost(Layer &inner, Bone &b, bool setup_frame)
{
  if (setup_frame) {
    bone_outer_parent_clear(inner, b);
    return;
  }
  struct Posed {
    const Layer *armature;
    Bone *bone;
    float2 transform;
    float turn = 0.0f;
    float2 scale;
    Transform2D hung;
    float hung_angle = 0.0f;
  };
  std::vector<Posed> posed;
  const auto gather = [&posed](auto &&self, Layer &layer) -> void {
    for (Bone &x : layer.bones) {
      bone_changes_from_values(x);
      posed.push_back({&layer, &x, x.transform, x.turn, x.scale});
      x.position = x.setup_position;
      x.angle = x.setup_angle;
      x.scale = setup_value(x.scale_keys, x.scale, false);
    }
    for (Layer &child : layer.children) {
      self(self, child);
    }
  };
  gather(gather, inner);
  for (Posed &p : posed) {
    p.hung = bone_hung_now(*p.armature, *p.bone);
    p.hung_angle = p.bone->angle;
  }
  bone_outer_parent_clear(inner, b);
  /* (All measured before any goes back to its pose.) */
  for (Posed &p : posed) {
    if (!bone_is_controller(*p.bone) && frames_turned_over(bone_hung_now(*p.armature, *p.bone), p.hung)) {
      p.turn = -p.turn;
    }
    p.hung = bone_changes_map(*p.bone, bone_hung_now(*p.armature, *p.bone), p.bone->angle, p.hung, p.hung_angle);
  }
  for (const Posed &p : posed) {
    Bone &x = *p.bone;
    x.transform = p.transform;
    x.turn = p.turn;
    x.scale = p.scale;
    if (std::fabs(p.hung.a - 1.0f) > 1e-6f || std::fabs(p.hung.b) > 1e-6f || std::fabs(p.hung.c) > 1e-6f || std::fabs(p.hung.d - 1.0f) > 1e-6f) {
      /* As its keys are (bone_position_keys_map), and still as recorded: not an edit. */
      Channel<float2> &ch = x.position_keys;
      const bool recorded = ch.has_last && ch.last == x.transform;
      x.transform = p.hung.apply_vector(x.transform);
      ch.from_action_bones = p.hung.apply_vector(ch.from_action_bones);
      ch.fix_between = p.hung.apply_vector(ch.fix_between);
      ch.last = recorded ? x.transform : p.hung.apply_vector(ch.last);
    }
    bone_values_from_changes(x);
  }
}

/* Whether bone `b` of `rig` goes along with one moved in another of `moving`, bones that aren't picked staying where they are:
 * the one it hangs from is picked there, or goes along so itself. (Its own bone layer's marked first, from the top down.) */
static bool bone_outer_carries(const Document &doc, const std::vector<Layer *> &moving, const Layer &rig, const Bone &b)
{
  const Layer *at = &rig;
  const Bone *bone = &b;
  for (int guard = 0; guard < 256; guard++) {
    const Bone *up = bone_find(*at, bone->parent);
    if (up == bone) {
      return false;
    }
    if (!up && bone->outer_bone != 0) {
      const uint64_t id = bone->outer_layer;
      at = std::any_of(moving.begin(), moving.end(), [&](const Layer *l) { return l->id == id; }) ? layer_find(doc, id) : nullptr;
      up = at ? bone_find(*at, bone->outer_bone) : nullptr;
    }
    if (!up) {
      return false;
    }
    if (bone_picked(*up)) {
      return at != &rig || up->outer_carried;
    }
    if (!bone_is_controller(*up)) {
      return false;
    }
    bone = up;
  }
  return false;
}

void bones_mark_carried(Document &doc, const std::vector<Layer *> &moving, bool children_stay)
{
  if (children_stay) {
    for (Layer *rig : moving) {
      for (const int i : bones_parents_first(*rig)) {
        rig->bones[size_t(i)].outer_carried = bone_outer_carries(doc, moving, *rig, rig->bones[size_t(i)]);
      }
    }
    return;
  }
  const auto root_of = [](const Layer &rig, const Bone *b) {
    for (int guard = 0; guard < 256; guard++) {
      const Bone *up = bone_find(rig, b->parent);
      if (!up || up == b) {
        break;
      }
      b = up;
    }
    return b;
  };
  for (Layer *rig : moving) {
    for (Bone &b : rig->bones) {
      b.outer_carried = false;
      const Bone *root = root_of(*rig, &b);
      /* Up through the bone layers around it, as far as bones hang there. */
      for (int guard = 0; guard < 64 && root && root->outer_bone != 0 && !b.outer_carried; guard++) {
        const uint64_t id = root->outer_layer;
        /* (Through one with nothing picked too: what moves around that carries them all.) */
        const bool moves = std::any_of(moving.begin(), moving.end(), [&](const Layer *l) { return l->id == id; });
        const Layer *outer = layer_find(doc, id);
        const Bone *parent = outer ? bone_find(*outer, root->outer_bone) : nullptr;
        for (const Bone *at = parent; at && !b.outer_carried; at = at->parent != at->id ? bone_find(*outer, at->parent) : nullptr) {
          b.outer_carried = moves && bone_picked(*at);
        }
        root = parent ? root_of(*outer, parent) : nullptr;
      }
    }
  }
}

/* The frames bone layer `layer`'s IK works keyed poses out on (ik_pin_frames for any chain): none without IK. */
static std::set<int> ik_keyed_frames(const Layer &layer)
{
  std::set<int> frames;
  const auto add = [&](const auto &ch) {
    for (const auto &k : ch.keys) {
      frames.insert(k.frame);
    }
  };
  for (const Bone &b : layer.bones) {
    for (const BoneConstraint &c : b.constraints) {
      if (c.type == BoneConstraintType::IKEnd || c.type == BoneConstraintType::IKBase) {
        frames.insert(0);
        add(c.pin_keys);
      }
    }
  }
  if (frames.empty()) {
    return frames;
  }
  for (const Bone &b : layer.bones) {
    add(b.position_keys);
    add(b.angle_keys);
    add(b.scale_keys);
  }
  /* And each as it comes round again where keys play again now. */
  std::set<int> back, now;
  for (const Bone &b : layer.bones) {
    for (const auto &again : {keys_again(b.angle_keys, layer.pose_frame), keys_again(b.position_keys, layer.pose_frame),
                              keys_again(b.scale_keys, layer.pose_frame)})
    {
      if (again) {
        const int length = again->key - again->start;
        back.insert({again->back - length, again->back, again->back + length});
        now.insert({again->at - 1, again->at, layer.pose_frame - 1, layer.pose_frame});
      }
    }
  }
  const std::set<int> first = back.empty() ? std::set<int>() : frames;
  for (const int by : back) {
    for (const int k : first) {
      frames.insert(k + by);
    }
  }
  /* (And where that is, as it is now and was then: around_with_it.) */
  frames.insert(now.lower_bound(0), now.end());
  return frames;
}

/* The frames IK keys poses on in `layer` and every bone layer inside it: where a bone hung from a bone layer around them
 * is needed as it was (a chain two bone groups in from the bone the middle one hangs from takes that one's keyed poses
 * too). */
static std::set<int> ik_keyed_frames_within(const Layer &layer)
{
  std::set<int> frames = layer.is_bone_layer() ? ik_keyed_frames(layer) : std::set<int>();
  for (const Layer &c : layer.children) {
    const std::set<int> inner = ik_keyed_frames_within(c);
    frames.insert(inner.begin(), inner.end());
  }
  return frames;
}

bool bones_play_again_on(const std::vector<Bone> &bones, int frame)
{
  const auto again = [&](const auto &ch) {
    const auto *key = ch.key_at(frame);
    return key && key->interp == Interp::Cycle;
  };
  return frame > 0 && std::any_of(bones.begin(), bones.end(), [&](const Bone &b) {
           const auto around = b.outer_keyed.find(frame);
           return again(b.angle_keys) || again(b.position_keys) || again(b.scale_keys) ||
                  (around != b.outer_keyed.end() && around->second.shown);
         });
}

std::vector<BonePose> bones_posed_by_keys(const std::vector<Bone> &bones, int frame, bool shown_there)
{
  PoseExtras extras;
  extras.frame = frame_number(frame);
  if (frame != 0 && frame != FRAME_POSE) {
    return bones_pose(bones_keyed_at(bones, frame, !shown_there), false, extras);
  }
  std::vector<BonePose> out = bones_pose(bones_keyed_at(bones, 0, true, true), true, extras);
  const auto posed = [](const Bone &b) { return b.angle_keys.posed() || b.position_keys.posed() || b.scale_keys.posed(); };
  if (frame == 0 || std::none_of(bones.begin(), bones.end(), posed)) {
    return out;
  }
  /* As posed there, but for a bone that constraints move in that pose: it is taken at rest. */
  std::vector<Bone> at = bones_keyed_at(bones, 0);
  const std::vector<BonePose> shown = bones_pose(at, false, extras);
  for (Bone &b : at) {
    b.constraints.clear();
  }
  const std::vector<BonePose> plain = bones_pose(at, false, extras);
  const auto same = [](const Transform2D &p, const Transform2D &q) {
    return std::abs(p.a - q.a) + std::abs(p.b - q.b) + std::abs(p.c - q.c) + std::abs(p.d - q.d) + std::abs(p.tx - q.tx) +
               std::abs(p.ty - q.ty) < 1e-5f;
  };
  for (size_t i = 0; i < out.size(); i++) {
    if (same(plain[i].pose, shown[i].pose) && same(plain[i].knob, shown[i].knob)) {
      out[i] = shown[i];
    }
  }
  return out;
}

BoneOuterAt bone_outer_at(const Transform2D &to_here, const BonePose &outer, const Bone *pb, const Bone &b)
{
  return {to_here * bone_hung_from(outer, pb, b), to_here * bone_axes_hung_from(outer, pb, b), flip_seen(to_here, outer.flip),
          pb && !bone_is_controller(*pb) ? outer.stretch : 1.0f, bone_kept_hung_from(outer, pb, b)};
}

void bone_outer_parents_update(Document &doc)
{
  const bool setup_frame = doc.frame_current == 0;
  /* While an action is edited, a bone layer outside its bone group holds its setup pose: its keys are the mainline's. */
  const auto held = [&](uint64_t layer_id) {
    if (doc.action.empty()) {
      return false;
    }
    for (const Layer *l = layer_find(doc, layer_id); l; l = layer_parent(doc, l->id)) {
      if (l->id == doc.action_layer) {
        return false;
      }
    }
    return true;
  };
  std::map<uint64_t, std::vector<BonePose>> poses, still;
  /* An outer bone layer's keyed poses, by its id and the frame, and as they show there (BoneOuterKeyed). */
  std::map<std::pair<uint64_t, int>, std::vector<BonePose>> keyed, shown;
  std::vector<const Layer *> around;
  const auto visit = [&](auto &&self, std::vector<Layer> &list) -> void {
    for (Layer &layer : list) {
      if (!layer.is_bone_layer()) {
        self(self, layer.children);
        continue;
      }
      const std::set<int> ik_frames = ik_keyed_frames_within(layer);
      for (Bone &b : layer.bones) {
        b.outer_keyed.clear();
        b.outer_still.reset();
        if (b.outer_bone == 0) {
          continue;
        }
        const auto outer = std::find_if(around.begin(), around.end(), [&](const Layer *l) { return l->id == b.outer_layer; });
        const BonePose *parent = nullptr;
        if (outer != around.end()) {
          const auto it = poses.find(b.outer_layer);
          parent = bone_pose_find(it != poses.end() ? it->second : (poses[b.outer_layer] = armature_pose(**outer, setup_frame)),
                                  b.outer_bone);
        }
        if (parent) {
          const Transform2D to_here = layer_relative_transform(doc, layer.id, b.outer_layer);
          b.outer_setup = layer_setup_relative_transform(doc, layer.id, b.outer_layer) * parent->setup;
          const Bone *pb = bone_find(**outer, b.outer_bone);
          b.outer_pose = to_here * bone_hung_from(*parent, pb, b);
          /* Without the parent's stretch, for its axes; and how far it is stretched, for Keep End Distance. */
          b.outer_carry = to_here * bone_axes_hung_from(*parent, pb, b);
          b.outer_kept = bone_kept_hung_from(*parent, pb, b);
          b.outer_flip = flip_seen(to_here, parent->flip);
          b.outer_stretch = pb && !bone_is_controller(*pb) ? parent->stretch : 1.0f;
          b.outer_length = pb ? pb->length : 0.0f;
          if (!setup_frame && !ik_frames.empty() && bones_swayed((*outer)->bones, &(*outer)->dynamics_now)) {
            auto it = still.find(b.outer_layer);
            if (it == still.end()) {
              it = still.emplace(b.outer_layer, bones_still_pose((*outer)->bones, (*outer)->pose_frame)).first;
            }
            if (const BonePose *then = bone_pose_find(it->second, b.outer_bone)) {
              b.outer_still = bone_outer_at(to_here, *then, pb, b);
            }
          }
          /* Where IK's keyed poses need it: as the outer bone layer's keys put that bone on each of their frames (in
           * this bone layer's space as it is now: the bone layers between taken as they are). */
          for (const int k : ik_frames) {
            auto it = keyed.find({b.outer_layer, k});
            if (it == keyed.end()) {
              const int then_frame = held((*outer)->id) ? 0 : frame_played(k);
              it = keyed.emplace(std::pair{b.outer_layer, k}, bones_posed_by_keys((*outer)->bones, then_frame)).first;
            }
            if (const BonePose *then = bone_pose_find(it->second, b.outer_bone)) {
              b.outer_keyed[k] = {bone_outer_at(to_here, *then, pb, b), std::nullopt};
            }
            if (held((*outer)->id) || !bones_play_again_on((*outer)->bones, k)) {
              continue;
            }
            it = shown.find({b.outer_layer, k});
            if (it == shown.end()) {
              it = shown.emplace(std::pair{b.outer_layer, k}, bones_posed_by_keys((*outer)->bones, k, true)).first;
            }
            if (const BonePose *then = bone_pose_find(it->second, b.outer_bone)) {
              b.outer_keyed[k].shown = bone_outer_at(to_here, *then, pb, b);
            }
          }
          continue;
        }
        bone_outer_parent_lost(layer, b, setup_frame);
      }
      around.push_back(&layer);
      self(self, layer.children);
      around.pop_back();
      poses.erase(layer.id);
      still.erase(layer.id);
    }
  };
  visit(visit, doc.layers);
}

int layer_armature_index(const Layer &layer)
{
  for (size_t i = 0; i < layer.modifiers.size(); i++) {
    if (layer.modifiers[i].type == ModifierType::Armature) {
      return int(i);
    }
  }
  return -1;
}

int layer_armature_new_place(const Layer &layer)
{
  /* Above the deforms: one measures from the drawing as it was before the bones, so the shape's movement counts once.
   * Below them the bones moved what the shape had already carried along with them a second time. */
  int at = 0;
  while (at < int(layer.modifiers.size()) && layer.modifiers[size_t(at)].type == ModifierType::Resample) {
    at++;
  }
  return at;
}

bool layer_armature_add(Layer &layer)
{
  layer.armature_removed = false;
  if (layer_armature_index(layer) >= 0) {
    return false;
  }
  Modifier armature;
  armature.type = ModifierType::Armature;
  armature.name = "Armature";
  layer.modifiers.insert(layer.modifiers.begin() + layer_armature_new_place(layer), armature);
  return true;
}

const char *layer_armature_add_refused(const Document &doc, const Layer &layer)
{
  if (layer_armature_index(layer) >= 0) {
    return "It has one already";
  }
  if (!layer_armature(doc, layer.id)) {
    return "Only inside a bone group";
  }
  if (layer.is_bone_layer()) {
    return "A bone group keeps its own bones";
  }
  return layer.is_reference() && layer.reference.match_original ? "It moves with its original's bones" : nullptr;
}

const Bone *layer_bone_followed_most(const Document &doc, const Layer &layer)
{
  const Layer *rig = layer_armature(doc, layer.id);
  if (!rig || rig->bones.empty()) {
    return nullptr;
  }
  std::map<uint64_t, float> sums;
  float2 middle;
  for (const MeshPoint &p : layer.drawing.points) {
    middle = middle + p.pos / float(layer.drawing.points.size());
    for (const BoneWeight &w : p.weights) {
      if (w.weight > 0.0f && bone_find(*rig, w.bone)) {
        sums[w.bone] += w.weight;
      }
    }
  }
  if (!sums.empty()) {
    return bone_find(*rig, std::max_element(sums.begin(), sums.end(), [](const auto &a, const auto &b) {
                             return a.second < b.second;
                           })->first);
  }
  if (const Bone *active = bone_find(*rig, rig->active_bone)) {
    return active;
  }
  const float2 at = layer_relative_transform(doc, rig->id, layer.id).apply(middle);
  const Bone *nearest = nullptr;
  float best = 0.0f;
  for (const BonePose &pose : armature_pose(*rig, true)) {
    const float2 along = pose.setup_tail - pose.setup_head;
    const float length2 = std::max(dot(along, along), 1e-12f);
    const float t = std::clamp(dot(at - pose.setup_head, along) / length2, 0.0f, 1.0f);
    const float d = distance(at, pose.setup_head + along * t);
    const Bone *bone = bone_find(*rig, pose.id);
    if (bone && (!nearest || d < best)) {
      nearest = bone;
      best = d;
    }
  }
  return nearest;
}

void layer_armature_start(const Document &doc, Layer &layer)
{
  layer.parent_bone_points = true;
  layer.parent_bone_attach = BoneAttach::Body;
  layer.parent_bone_head = layer.parent_bone_tail = 0.0f;
  if (layer.parent_bone != 0 || !layer.has_drawing() || layer_weighted(layer)) {
    return;
  }
  if (const Bone *bone = layer_bone_followed_most(doc, layer)) {
    layer.parent_bone = bone->id;
    layer.parent_bone_chain_end = 0;
  }
}

bool layer_weighted(const Layer &layer)
{
  const auto weighted = [](const VectorDrawing &drawing) {
    return std::any_of(drawing.points.begin(), drawing.points.end(), [](const MeshPoint &p) {
      return std::any_of(p.weights.begin(), p.weights.end(),
                         [](const BoneWeight &w) { return w.bone != 0 && w.weight > 0.0f; });
    });
  };
  return weighted(layer.drawing) || std::any_of(layer.frame_drawings.begin(), layer.frame_drawings.end(),
                                                [&](const FrameDrawing &d) { return d.vector && weighted(*d.vector); });
}

bool layer_bones_bend(const Document &doc, const Layer &layer)
{
  if (const Layer *group = layer_binding_group(doc, layer.id)) {
    return group->points_follow_bone();
  }
  if (layer.bound_bone() != 0) {
    return layer.points_follow_bone();
  }
  const Modifier *armature = layer.armature_modifier();
  return armature && armature->show;
}

/* Bound to bones, for its Armature modifier to let move it. A copy posed Same as Original moves by the original's. */
static bool wants_armature(const Layer &layer)
{
  return layer.parent_bone != 0 || (layer.type == LayerType::Vector && !layer.armature_removed &&
                                    !(layer.is_reference() && layer.reference.match_original) && layer_weighted(layer));
}

static bool sync_in(std::vector<Layer> &list, bool inside)
{
  bool changed = false;
  for (Layer &layer : list) {
    /* One is all it has. */
    if (const int first = layer_armature_index(layer); first >= 0) {
      for (size_t i = layer.modifiers.size(); i-- > size_t(first) + 1;) {
        if (layer.modifiers[i].type == ModifierType::Armature) {
          layer.modifiers.erase(layer.modifiers.begin() + long(i));
          changed = true;
        }
      }
    }
    else if (inside && wants_armature(layer)) {
      changed |= layer_armature_add(layer);
    }
    changed |= sync_in(layer.children, inside || layer.is_bone_layer());
  }
  return changed;
}

bool document_sync_armature_modifiers(Document &doc)
{
  return sync_in(doc.layers, false);
}

/* Drivers naming one of `layer`'s modifiers by its place, after one was put in at `index` or taken out there (what named
 * that one names nothing: a driver on it goes). */
static void modifier_drivers_shift(Document &doc, uint64_t layer, int index, bool added)
{
  static constexpr const char *PREFIX = "modifiers[";
  const auto shift = [&](DriverRef &ref) {
    const size_t open = std::strlen(PREFIX), close = ref.path.find(']');
    if (ref.layer != layer || ref.path.rfind(PREFIX, 0) != 0 || close == std::string::npos) {
      return true;
    }
    const int at = std::atoi(ref.path.substr(open, close - open).c_str());
    if (!added && at == index) {
      ref.path.clear();
      return false;
    }
    if (at >= index) {
      ref.path = PREFIX + std::to_string(added ? at + 1 : at - 1) + ref.path.substr(close);
    }
    return true;
  };
  std::erase_if(doc.drivers, [&](Driver &d) { return !shift(d.target); });
  for (Driver &d : doc.drivers) {
    for (DriverVar &v : d.vars) {
      shift(v.source);
    }
  }
}

void document_armature_modifiers_upgrade(Document &doc)
{
  const auto visit = [&](auto &&self, std::vector<Layer> &list, bool inside) -> void {
    for (Layer &layer : list) {
      const int index = layer_armature_index(layer);
      if (layer.is_group()) {
        if (inside && layer.parent_bone != 0 && layer_armature_add(layer)) {
          modifier_drivers_shift(doc, layer.id, layer_armature_index(layer), true);
        }
      }
      else if (index >= 0) {
        Modifier &armature = layer.modifiers[size_t(index)];
        /* Its eye off left a Parent Bone moving the layer as a whole: it still does. */
        const bool whole = !layer.parent_bone_points || !layer.has_drawing() ||
                           layer.attached_to_end();
        if (layer.parent_bone != 0 && whole) {
          armature.show = true;
        }
        /* Bent by a group above at its own place in the stack, where another place would look different. */
        const Layer *group = inside ? layer_binding_group(doc, layer.id) : nullptr;
        Layer without = Layer();
        without.modifiers = layer.modifiers;
        without.modifiers.erase(without.modifiers.begin() + index);
        const bool placed = group && group->points_follow_bone() && layer_armature_new_place(without) != index;
        if (!inside || (!wants_armature(layer) && !placed)) {
          layer.modifiers.erase(layer.modifiers.begin() + index);
          modifier_drivers_shift(doc, layer.id, index, false);
        }
      }
      self(self, layer.children, inside || layer.is_bone_layer());
    }
  };
  visit(visit, doc.layers, false);
}

}  // namespace oanim
