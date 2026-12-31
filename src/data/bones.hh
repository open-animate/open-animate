#pragma once

/* Skeletons: where each bone of a bone layer is, in the setup pose (frame 0) and now.
 *
 * A bone's frame is its parent's frame (a root's is the bone layer's space) moved by its
 * position, turned by its angle and scaled by its scale. What moves bound artwork is each
 * bone's change from setup to now: skin = pose * setup^-1. */

#include <functional>
#include <map>
#include <string>
#include <vector>

#include "anim/channel.hh"
#include "core/math.hh"

namespace oanim {

struct Bone;
struct BoneOuterAt;
struct BoneCollection;
struct Collection;
struct BoneConstraint;
enum class BoneConstraintType;
enum class BoneAttach : uint8_t;
enum class BoneAttachTurn : uint8_t;
struct Document;
struct Layer;

struct BonePose {
  uint64_t id = 0;
  /* Bone frame -> bone layer space, in the setup pose and now. */
  Transform2D setup;
  Transform2D pose;
  /* Setup to now, in bone layer space: what the bone moves (weights, layers bound to it). A 2 Axis Controller's is its
   * knob's, which moves and turns like a pin inside the box. */
  Transform2D skin;
  /* Setup to now of the bone itself: for a controller the box's, resting on its parent (else the same as `skin`). */
  Transform2D box_skin;
  /* Bone frame -> bone layer space now, at a controller's knob, turned by its angle (else the same as `pose`): what
   * children that follow the knob hang from. */
  Transform2D knob;
  /* What carries an independent knob: its Knob Parent's setup to now (else none). */
  Transform2D knob_parent_skin;
  /* How far a controller's constraints move its knob, in frames against its box (else none). */
  float2 knob_pull;
  /* Where the bone runs in the setup pose and now (bone layer space). */
  float2 setup_head, setup_tail;
  float2 head, tail;
  /* How far it is stretched along its length against its setup (posing; 1 unstretched). */
  float stretch = 1.0f;
  /* What the bone's position is in -> bone layer space: its parent's pose, with Keep End Distance on a stretched one
   * brought back toward its nearer end. */
  Transform2D seat;
  /* What its children's axes hang from: its pose without its stretch, squash or Maintain Volume (its length and its
   * width each brought to its keyed width's scale), so a stretch stays with the bone and what hangs from it is never
   * stretched or skewed by it; its size (its width's scale, evenly) passes down, and so does a flip. The same as `pose` on Setup. */
  Transform2D carry;
  /* The flip in it, in bone layer space (none: the identity): how the bones flipped by the pose, a scale of theirs below 0,
   * would alone leave what hangs from this one, with no bone turned. What a bone not taking its parent's turn takes of
   * a flipped parent. */
  Transform2D flip;
  /* Its IK End's Keep Angle, for what hangs from it in a bone layer of its own: back, in the bone's own frame, to how
   * `carry` was before the chain bent (its children in this bone layer are turned back as they are posed). */
  Transform2D kept;
};

/* Whether bone `b` keeps its distance from a stretched parent's nearer end: Keep End Distance, but not where it takes the
 * parent's stretch whole (InheritScale::Stretch), which spreads its place with it. */
bool bone_keeps_end(const Bone &b);

/* What `child` hangs from where a bone `pb` poses so: its knob, for one that follows a 2 Axis Controller's, else the bone; and
 * what its axes hang from. */
const Transform2D &bone_hung_from(const BonePose &parent, const Bone *pb, const Bone &child);
Transform2D bone_axes_hung_from(const BonePose &parent, const Bone *pb, const Bone &child);
/* What Keep Angle has turned those back by (Bone::outer_kept). */
Transform2D bone_kept_hung_from(const BonePose &parent, const Bone *pb, const Bone &child);

/* A flip (BonePose::flip) as it is through `to`, from one bone layer's space into another's. */
Transform2D flip_seen(const Transform2D &to, const Transform2D &flip);

/* Every bone of a bone layer, in the order of `layer.bones`. `setup_frame`: the document is on
 * frame 0, where moving a bone changes the setup pose itself. Elsewhere an edit not yet keyed
 * is a pose: the setup stays where the bone was before it. */
std::vector<BonePose> armature_pose(const Layer &armature, bool setup_frame = true);
/* armature_pose without a copy: the pose kept by the ArmaturePoseCacheScope in effect (which must outlast its use), else
 * worked out into `r_made`. */
const std::vector<BonePose> &armature_pose_ref(const Layer &armature, bool setup_frame, std::vector<BonePose> &r_made);
/* The way from bone layer space into the axes a bone's angle and scale are in (directions only; see bones.cc). */
Transform2D bone_axes_inverse(const Layer &armature, const Bone &b, const BonePose *parent, bool setup_frame);
/* While one is alive, armature_pose works each bone layer's pose out once and hands back the same
 * one after: for a render, where nothing changes and every layer a rig moves asks for its pose.
 * Scopes nest; the poses are forgotten when the outermost ends. Each thread has its own (copies worked out side by side
 * mustn't see each other's), lent to threads working for it with ArmaturePoseCacheBorrow. */
struct ArmaturePoseCacheScope {
  ArmaturePoseCacheScope();
  ~ArmaturePoseCacheScope();
  ArmaturePoseCacheScope(const ArmaturePoseCacheScope &) = delete;
  ArmaturePoseCacheScope &operator=(const ArmaturePoseCacheScope &) = delete;

 private:
  bool owner_ = false;
};
/* The poses kept by the ArmaturePoseCacheScope in effect on this thread (null outside one), to lend. */
const void *armature_pose_cache_current();
/* While it lasts, this thread keeps poses in `cache` (from armature_pose_cache_current on the thread whose scope
 * outlasts this; null: none kept). */
class ArmaturePoseCacheBorrow {
 public:
  explicit ArmaturePoseCacheBorrow(const void *cache);
  ~ArmaturePoseCacheBorrow();
  ArmaturePoseCacheBorrow(const ArmaturePoseCacheBorrow &) = delete;
  ArmaturePoseCacheBorrow &operator=(const ArmaturePoseCacheBorrow &) = delete;

 private:
  const void *before_ = nullptr;
};
/* The pose `bones` would have in place of the armature's own (an edited copy of them), as armature_pose works it out;
 * never kept. */
std::vector<BonePose> armature_pose_of(const Layer &armature, const std::vector<Bone> &bones, bool setup_frame);
/* The pose without bone dynamics: where the keys (constraints and IK included) put the bones.
 * Editing works from it, so a dynamic bone lands where it is put, the physics swinging after. */
std::vector<BonePose> armature_keyed_pose(const Layer &armature, bool setup_frame);
/* The pose off frame 0 with no springs, those of the bone layers around it too; none where nothing sways it. */
std::vector<BonePose> armature_still_pose(const Layer &armature);
/* What `bones` hang from in the bone layers around them, as with no springs. */
void bones_hang_still(std::vector<Bone> &bones);
/* A root's frame: that of its parent in a bone layer around it, or none. */
Transform2D bone_outer_frame(const Bone &bone, bool setup_frame);
/* How much a frame scales lengths. */
float frame_size(const Transform2D &t);
/* A bone's position keys (changes along its rest axes, in its parent's frame) and the shape of their path taken through `by`. */
void bone_position_keys_map(Bone &bone, const Transform2D &by);
/* What such a change becomes where the bone rests at `angle` under `parent`, having rested at `hung_angle` under `hung` (both in one
 * space), to move it as far the same way: under a frame of another size longer or shorter, under one stretched one way or
 * flipped the other way too. */
Transform2D bone_changes_map(const Bone &bone, const Transform2D &parent, float angle, const Transform2D &hung, float hung_angle);
/* Whether one of two frames is flipped where the other isn't: a turn one way in one is a turn the other way in the other. */
bool frames_turned_over(const Transform2D &a, const Transform2D &b);
/* A bone's frame from where it runs in bone layer space, given its parent's frame. */
void bone_place(Bone &bone, const Transform2D &parent, float2 head, float2 tail);
/* After bone_place, for a bone that is to have `scale` at rest: flipped along its length it runs the other way from the
 * way its angle points, so that is turned round. */
void bone_placed_flip(Bone &bone, float2 scale);
/* The same for a bone that keeps its scale, its length and position keys in `parent`'s sizes: it runs from `head` to
 * `tail` whatever size it or its parent is, or whichever way it is flipped. `hung_size`: the size of the frame it hung
 * from (frame_hung). */
void bone_place_kept(Bone &bone, const Transform2D &parent, float2 head, float2 tail, const Transform2D &hung);
/* The frame a bone hangs from, from its own at rest: without its own turn and scale (where it is, left out). */
Transform2D frame_hung(const Bone &bone, const Transform2D &setup);
/* A bone and those below it, to stay where they rest as what it hangs from changes: made before the change, finish()
 * after (its parent set, an outer one's frame with it). Bones of the bone layers inside that hang from them stay too:
 * the frame they hang from has another size, or runs another way. `setup`: their setup fields too, not only the values the next
 * record takes as the setup. */
class BonesRestKeep {
 public:
  BonesRestKeep(const Layer &armature, uint64_t bone);
  void finish(Layer &armature, bool setup) const;

 private:
  struct Rest {
    uint64_t id;
    /* What it hangs from at rest, and its own frame. */
    Transform2D parent, own;
    float2 head, tail;
  };
  std::vector<Rest> rests_;
};
/* Bone `b` of `inner` hangs from bone `parent` of `outer`, a bone layer around it, staying where it rests (false, and
 * nothing changed, when `outer` isn't around `inner` or either bone isn't there). */
bool bone_outer_parent_set(Document &doc, Layer &inner, Bone &b, Layer &outer, uint64_t parent, bool follow_knob = true);
/* It lets go of a parent in a bone layer around it, staying where it rests. */
void bone_outer_parent_clear(const Layer &inner, Bone &b);
/* Every bone with a parent in a bone layer around its own gets that parent's frame, the outermost bone layers first as
 * those inside hang from them. One whose parent has gone, or whose bone layer has left that one, lets go and stays
 * where it rests. */
void bone_outer_parents_update(Document &doc);
/* `bones` as their keys alone put them on `frame`, with what is played on them as they are now (IK's keyed poses):
 * on 0 at rest, on FRAME_POSE as posed there. A Cycle key's frame as that key has it, or `shown_there`, where the loop begins again. */
std::vector<BonePose> bones_posed_by_keys(const std::vector<Bone> &bones, int frame, bool shown_there = false);
/* Whether a key on `frame` has any of them (or of those they hang from around) play again from there. */
bool bones_play_again_on(const std::vector<Bone> &bones, int frame);
/* What Bone::outer_keyed holds for `b`, hung from bone `pb` posed as `outer`, `to_here` from its bone layer's space to b's. */
BoneOuterAt bone_outer_at(const Transform2D &to_here, const BonePose &outer, const Bone *pb, const Bone &b);
/* For a move of the bones picked in `moving`: marks those a bone moving in another of them carries (Bone::outer_carried).
 * `children_stay` (Move Without Children): a bone that isn't picked stays, so what hangs from it isn't carried. */
void bones_mark_carried(Document &doc, const std::vector<Layer *> &moving, bool children_stay = false);
/* Whether a move of `rig`'s picked bones moves bone `b`: picked, or (without `children_stay`) with one above it that is. */
bool bone_moves_along(const Layer &rig, const Bone *b, bool children_stay);
/* IK points moved by hand. Where bone `i`'s IK End or IK Base puts its point, in `poses`. */
float2 armature_ik_point(const Layer &armature, const std::vector<BonePose> &poses, size_t i, BoneConstraintType type);
/* How a move of an IK point bends its chain: `more` bones longer (or shorter) than up to its base, stretching out of
 * reach, flipped to bend the other way, Soft drawn in near full reach, `free` of Limit Angle. */
struct IKReach {
  int more = 0;
  bool stretch = false, flip = false, soft = true, free = false;
};
/* How many bones a move with `more` bends. */
int armature_ik_chain_size(const Layer &armature, size_t i, BoneConstraintType type, int more);
/* Turns (and with stretch, stretches) bone `i`'s IK chain, as keyed, so its point reaches `goal` (a root's head: the
 * root moves). False when it has none. */
bool armature_ik_reach(Layer &armature, size_t i, BoneConstraintType type, float2 goal, const IKReach &how);
/* After an edit off the setup frame: every pinned IK End and IK Base whose chain the edit left alone (not moved from
 * `original`) back where `original` showed it (an end pinned to a bone where that bone took it), bases first. The
 * point `skip` of `skip_type` is the one being moved. `stretch` (Alt): a chain stretches to hold a point out of reach.
 * `put_back`: the bones armature_keep_children put back, which aren't ones the edit moved. `only`: the bones whose
 * points are held, the others left as they are (all when null). */
void armature_ik_hold(Layer &armature, const std::vector<Bone> &original, size_t skip, BoneConstraintType skip_type,
                      bool stretch = false, const std::vector<bool> &put_back = {},
                      const std::vector<bool> *only = nullptr);
/* While there is one that is `unkeyed`, the moves on this thread are done and make no key (Auto Keying off): what they hold pinned
 * shows where it was once they are taken in, not as an edit still going on does. */
class IKUnkeyedScope {
 public:
  explicit IKUnkeyedScope(bool unkeyed);
  ~IKUnkeyedScope();
  IKUnkeyedScope(const IKUnkeyedScope &) = delete;
  IKUnkeyedScope &operator=(const IKUnkeyedScope &) = delete;

 private:
  bool before_;
};
/* After clearing the pose off the setup frame (Alt G / Alt R / Alt S) from `original`: a pinned IK End whose chain lost
 * its scale (`scale`) reaches back to where it was; the pinned ends and bases left alone hold. */
void armature_ik_clear_hold(Layer &armature, const std::vector<Bone> &original, bool scale,
                            const std::vector<bool> &put_back = {});
/* Why IK End `end` can't be pinned to bone `to` ("" when it can). */
std::string armature_ik_pin_refusal(const Layer &armature, const Bone &end, const Bone &to);
/* The frames bone `i`'s IK End's path runs between (its stretches): the setup frame, its keys and its chain's. */
std::vector<int> armature_ik_frames(const Layer &armature, size_t i);
/* The stretch of bone `i`'s IK End's path `frame` is in: the frames it runs between (false past the last). */
bool armature_ik_stretch_at(const Layer &armature, size_t i, int frame, int &k0, int &k1);
/* Bone `i`'s IK End's point's path (BoneConstraint::path_keys) as its chain's keys have it now: a key on each frame its
 * path runs between (armature_ik_frames), valued where that key's pose puts the point in the pin's space then, each
 * keeping what path_keys has on its frame (one it has none on a corner). Empty without an IK End. */
Channel<float2> armature_ik_path(const Layer &armature, size_t i);
/* What IK does in the pose shown (armature_pose) of the bones' own angles: how far it turns each bone, and each point
 * between two of its chain's keys that it holds on its path. Keyed so turned, every bone stands as it shows. */
struct IKSolvedPose {
  struct Point {
    /* The bone whose IK End or Base it is, the chain it bends, the end's children Keep Angle turns, and the frames its
     * path runs between. And where the path has the point now, which a chain too short doesn't reach. */
    size_t bone = 0;
    BoneConstraintType type{};
    std::vector<size_t> chain, kept;
    std::vector<int> frames;
    float2 goal;
  };
  std::vector<Point> points;
  /* By bone (radians). */
  std::vector<float> turns;
};
IKSolvedPose armature_ik_solved(const Layer &armature);
/* Every IK End's path_keys made so (armature_ik_path) where they aren't: after an edit to the keys. Whether any were
 * changed. */
/* Bone `i`'s IK End unpinned (None, FK): the stretches of its path at `frame` (either side of a key there, else the one
 * it is in) not yet shaped given the handles and timing that trace where the bones' keys take the point, so shaping one
 * starts from what it showed. Whether any was. */
bool armature_ik_fk_fit(Layer &armature, size_t i, int frame);
bool armature_ik_paths_sync(Layer &armature);
/* Whether the keys bone layer `armature` has now are the main timeline's, whose IK Ends' paths it keeps: not while an
 * action of it, or of a bone layer around it, is edited (its paths are left as they are then, and play none of it). */
bool ik_paths_editable(const struct Document &doc, uint64_t armature);
/* Whether an unpinned (None, FK) IK End's path is shaped from key `k0` to key `k1`: Use Handles on either key, control
 * points or a Custom timing on the way. Shaped, the point follows the path there as a pinned one does (the bone layer's
 * space, as Scene's); left alone, the bones' keys take it as they always have. */
bool ik_fk_stretch_shaped(const Channel<float2> &path, int k0, int k1);
/* armature_ik_paths_sync on every bone layer (not one in an action being edited: ik_paths_editable). */
bool document_ik_paths_sync(struct Document &doc);
/* From the space bone `i`'s IK End's path's key on `frame` is in (its pin's then: the bone layer's, or a bone's as the
 * keys pose it) to the bone layer's. */
Transform2D armature_ik_path_space(const Layer &armature, size_t i, int frame);
/* Where bone `i`'s IK End's point is on `frame`, as the bones' keys and its pins have it (the bones alone: no action
 * bones or other layers). */
float2 armature_ik_point_at(const Layer &armature, size_t i, int frame);
/* Bone `i`'s IK End chain back to its setup size. */
bool armature_ik_clear_scale(Layer &armature, size_t i);
/* The way (bone layer space) bone `i` points turned by `turn` from its setup, as a Limit Angle on it measures turns: in
 * its parent's axes, as `poses` have them (under a flipped parent they run the other way round). */
float2 armature_limit_way(const Layer &armature, const std::vector<BonePose> &poses, size_t i, float turn,
                          bool setup_frame);
/* The other way round: the turn from its setup that points bone `i` the way `way`, the nearest to `near`. */
float armature_limit_turn(const Layer &armature, const std::vector<BonePose> &poses, size_t i, float2 way, float near,
                          bool setup_frame);
/* Turn one end (Max, or Min) of Limit Angle `index` on bone `i` to point at `at` (bone layer space) from the bone's
 * head, the nearest way round from where it is; kept 0.05 rad past the other end and within a turn either way. False:
 * nothing changed (no such limit, `at` on the head). */
bool armature_limit_end_toward(Layer &armature, size_t i, size_t index, bool max, float2 at, bool setup_frame);
/* A bone's IK End or IK Base (enabled; null: none). */
const BoneConstraint *bone_ik_end(const Bone &bone);
const BoneConstraint *bone_ik_base(const Bone &bone);
/* The bone whose tail an IK End or IK Base on bone `i` puts its point at: itself, or with Head its parent (-1: a root's
 * head). */
int armature_ik_point_bone(const Layer &armature, size_t i, bool head);
/* The chain the IK End (or IK Base) of bone `i` turns, its point's bone first, up to the nearest IK Base (empty: none). */
std::vector<size_t> armature_ik_chain(const Layer &armature, size_t i, BoneConstraintType type);
/* What bone `i`'s IK End turns to Keep Angle (none with it off): its end bone's children, and those that hang from it in a bone
 * layer of their own, each as its bone layer's id and its place there. */
std::vector<std::pair<uint64_t, size_t>> armature_ik_kept_bones(const Document &doc, const Layer &armature, size_t i);
/* The way bone `j` points in its bone layer by the bones' own values, no pinned chain bent; and how much its own angle turns to
 * point another `way`. */
float bone_own_way(const Layer &armature, size_t j);
float bone_own_turn(const Layer &armature, size_t j, float way);
/* The way it shows pointing where Keep Angle has the end of a pinned chain carry it: its own, or what its constraints make of being
 * turned back. */
float bone_kept_way(const Layer &armature, size_t j);
/* The turn of its own that has it point that way where its constraints let only a part of one show (or none, 0). The angle is left as
 * it was. */
float bone_own_turn_to(Layer &armature, size_t j, float way);
const BonePose *bone_pose_find(const std::vector<BonePose> &poses, uint64_t id);
/* What a layer following bone `bone` (its Parent Bone) is moved by, from the setup pose to `poses` (bone layer space):
 * the bone's skin, or with Attached To at the head or tail of a regular bone, a move that only carries that end and turns
 * as `turn` says about it (with the bone; halfway with the connected bone meeting it there, its parent at the head, its
 * first connected child at the tail; or not), never squashing or skewing. */
Transform2D bone_follow_skin(const Layer &armature, const std::vector<BonePose> &poses, const BonePose &bone,
                             BoneAttach attach, BoneAttachTurn turn);
/* Whether bone `bone` of `armature` takes Attached To (a regular bone). */
bool bone_takes_attach(const Layer &armature, uint64_t bone);
/* Limit to Shape: where a head (bone layer space) is kept, inside the constraint's shape as last worked
 * out (anim/shape_limit.hh); `head` itself when it fits or there is no shape. */
float2 bone_shape_limit(const BoneConstraint &c, float2 head);
/* How many times a Look At's or Limit to Shape's fit was worked out (not taken from the ones kept), since the last
 * clear: oanim.wm.deform_counts()["shape_fits"]. */
long long bone_shape_fits_count();
void bone_shape_fits_count_clear();
/* Affect Transform: a bone just moved (its position differs from what its keys give) past its Limit to
 * Shape edge is put back where the limit holds it, on a posed frame, before the move is recorded. */
void bone_shape_limit_affect(const Layer &armature, Bone &bone);
/* Look At: the way an eye at `eye` looks at `target` standing `target_depth` in front of the face (yaw
 * and pitch, radians, from the camera), the face as it shows in the picture. */
struct LookFace {
  float turn = 0.0f;
  /* Flipped from its setup: turned over up for down, then turned by `turn`. */
  bool flipped = false;
};
float2 bone_look_gaze(const LookFace &face, float2 eye, float2 target, float target_depth);
Bone *bone_find(Layer &armature, uint64_t id);
const Bone *bone_find(const Layer &armature, uint64_t id);
const Bone *bone_find_by_name(const Layer &armature, const std::string &name);
/* Where the bone's name ends in a path ('bones["arm"].angle', the name from its 8th letter on): the last place `closing`
 * is, as a name can hold a quote and a bracket itself; npos with none. */
inline size_t bone_path_name_end(const std::string &path, const char *closing = "\"]")
{
  const size_t end = path.rfind(closing);
  return end == std::string::npos || end < 7 ? std::string::npos : end;
}
/* A bone and everything below it. */
bool bone_is_descendant(const Layer &armature, uint64_t id, uint64_t ancestor);

/* Selects or deselects a whole bone: its body and both ends. */
void bone_select(Bone &bone, bool select);
void armature_deselect_all(Layer &armature);
/* Whether an end is selected, counting the shared joint of connected bones. */
bool bone_head_selected(const Layer &armature, const Bone &bone);
bool bone_tail_selected(const Layer &armature, const Bone &bone);
/* After ends were picked one by one: a bone whose two ends are both selected is selected, and
 * one missing an end is not. */
void armature_flush_selection(Layer &armature);

/* G, R and S on bones, from the bones as they were (`original`) so a drag can be redone every
 * update. `delta` is in the bone layer's space. G moves a bone picked by its body or base, and
 * aims a bone picked by its tip alone (on the setup frame the tip also sets its length); R turns
 * picked bones about their bases; S scales them. Children always come along. */
bool armature_any_picked(const Layer &armature);
/* Alt G, Alt R and Alt S while posing, Clear Location / Rotation / Scale: the picked
 * bones' position, angle or scale go back to the setup pose (frame 0). Returns false when no bone
 * is picked. */
bool armature_clear_pose(Layer &armature, bool position, bool angle, bool scale);
/* A bone's position and angle in the setup pose (frame 0). Posing shows them as the pose
 * transform: Transform and Angle, the change from these, which is what their keys hold. */
float2 bone_setup_position(const Bone &bone);
float bone_setup_angle(const Bone &bone);
/* A move of the bone's base from its setup position, measured along its rest axes (x along the bone
 * as it rests in the setup pose, y across it), and back to a position in its parent's space. */
float2 bone_transform_from_position(const Bone &bone, float2 position);
float2 bone_position_from_transform(const Bone &bone, float2 transform);
/* Transform and Angle (Bone::transform, Bone::turn) from the bone's position and angle, and back. */
void bone_changes_from_values(Bone &bone);
void bone_values_from_changes(Bone &bone);
/* Whether a bone shows its own angle whatever way its parent is posed (Inherit Rotation off, Independent Angle all of
 * it): it hangs from the parent's rest alone. */
bool angle_from_parent_rest(const Bone &b);
/* Frame 0's edits become the setup pose (the bone's changes there are none). */
void bone_take_setup(Bone &bone);
/* The bone's position and angle as its keys have them on `frame` (the setup plus its Transform or
 * Angle there); not animated, as they are now. `without_action_bones`: less what action bone actions add. */
float2 bone_position_at(const Bone &bone, int frame, bool without_action_bones);
float bone_angle_at(const Bone &bone, int frame, bool without_action_bones);
/* The bases of the picked bones (bone layer space), for the pivot shown while turning. */
std::vector<float2> armature_picked_heads(const Layer &armature, bool setup_frame);
/* The setup frame's picked ends (bone layer space), each joint once: a connected child's base is its parent's tip, and
 * a Pin is one point. What Snap works with there, where a base or a tip can be picked alone. */
std::vector<float2> armature_picked_joints(const Layer &armature);
/* The active bone's picked end on the setup frame: its tip when that alone is picked, else its base. False with no
 * active bone. */
bool armature_active_joint(const Layer &armature, float2 &r_at);
/* Snap on the setup frame: each picked end to where `target` sends it (bone layer space), a bone with both ends picked
 * moving whole, by where `target` sends its base (a connected chain of them together, by the top one's base). False
 * when nothing moved. */
bool armature_snap_joints(Layer &armature, const std::function<float2(float2)> &target);
/* `stretch` (Alt, posing): a grabbed tip goes exactly to the mouse, the bone stretching; a connected bone grabbed by
 * its body moves whole, its parent turning and stretching to stay connected; pinned points out of reach stretch their
 * chains to hold. `children_stay` (Move Without Children, posing; here and below): armature_keep_children. */
void armature_grab_selected(Layer &armature, const std::vector<Bone> &original, float2 delta, bool setup_frame,
                            bool stretch = false, bool children_stay = false);
/* Posing, one bone dragged with the Select tool, by its body, its tip or (one not connected) its head: `press` and
 * `mouse` in the bone layer's space; `stretch` is Alt. Children follow unless said.
 * - Tip: the bone turns to point at where the tip was dragged, its length kept. Stretch: the tip goes exactly there,
 *   the bone stretching; its connected children keep their tips (turning and stretching), the others stay put.
 * - Head: the bone moves, with its children. Stretch: the head alone goes there, the bone turning and stretching to
 *   keep its tip; its children stay put.
 * - Body: a root moves; a bone with a parent turns about its base by the angle the mouse went round it. Stretch: a
 *   connected bone moves whole, its parent turning and stretching to reach it (the parent's other connected children
 *   keeping their tips, the rest staying put); any other turns and stretches with the mouse's reach from its base.
 * Pinned ends and bases the drag leaves alone hold. */
enum class BoneDragPart { Body, Tip, Head };
void armature_bone_drag(Layer &armature, const std::vector<Bone> &original, size_t index, BoneDragPart part,
                        float2 press, float2 mouse, bool stretch, bool children_stay = false);
/* The bone (its id, 0 for none) whose children a stretch of bone `index` by `part` leaves where they are. */
uint64_t armature_bone_drag_stays(const Layer &armature, size_t index, BoneDragPart part);
/* R. `r_before_hold` (frame 0): the bones before what isn't picked was put back where it was. */
void armature_rotate_selected(Layer &armature, const std::vector<Bone> &original, float angle,
                              bool setup_frame = false, bool children_stay = false, std::vector<Bone> *r_before_hold = nullptr);
/* S. On the setup frame it resizes the picked bones (their joints spread about the middle of
 * their bases, so bones get longer; their scale stays). Posing, it scales each along its own axes:
 * `axis` 0 both, 1 X (thickness), 2 Y (length); `squash` makes it longer and thinner (or shorter
 * and fatter), keeping its area. `about` (the setup frame; in the bone layer's space) in place of that middle: that of all the
 * bone layers resized together. */
void armature_scale_selected(Layer &armature, const std::vector<Bone> &original, float factor, bool setup_frame,
                             int axis = 0, bool squash = false, bool children_stay = false, const float2 *about = nullptr);
/* X mirror editing: every bone that changed since `original` puts its other side (by _L / _R name)
 * in the mirror image across the bone layer's vertical axis, on any frame. `children_stay` (posing; Move Without Children):
 * what hangs from a bone moved so stays where it showed, as on the side edited. Posing, a bone that only went along with its parent
 * leaves its other side its own pose, going along with its own parent. A pinned chain there that only hangs
 * from what was moved is held on its pin; `stretch` (Alt), stretching to it out of reach. What hangs from the other side of bone
 * `stays_with` stays too (armature_bone_drag_stays). */
void armature_mirror_edits(Layer &armature, const std::vector<Bone> &original, bool setup_frame, bool children_stay = false,
                           bool stretch = false, uint64_t stays_with = 0);

/* The Transform Bones gizmo. The bounds of the picked bones'
 * ends (bone layer space), at least 0.01 across; false when nothing is picked. */
bool armature_picked_bounds(const Layer &armature, bool setup_frame, float2 &lo, float2 &hi);
/* Sends each picked bone's base and tip through `map` (bone layer space), from `original`. Unpicked
 * children of picked bones stay where they are. The setup pose takes new lengths; a pose takes
 * scales instead. */
void armature_map_selected(Layer &armature, const std::vector<Bone> &original, const Transform2D &map,
                           bool setup_frame);
/* The same through any map (a Distort or Warp cage's): each bone's width follows how the map stretches
 * across it at its base. */
void armature_map_selected(Layer &armature, const std::vector<Bone> &original,
                           const std::function<float2(float2)> &map, bool setup_frame);
/* Move Without Children (posing), after a G, R or S from `original`: every unpicked child of a picked bone put
 * back where it showed before (its base and its tip), so only the picked bones move. A connected child's
 * base stays on its parent's tip: it keeps its direction and length instead. The setup pose takes new
 * lengths; a pose takes scales instead. Gives which bones were put back. `placed`: bones the move
 * itself put where they stay, left there. The moves below do it themselves with `children_stay`,
 * before pinned points are held: held first, a pinned arm was bent for a body that its shoulder then didn't follow. */
std::vector<bool> armature_keep_children(Layer &armature, const std::vector<Bone> &original, bool setup_frame,
                                         const std::vector<bool> &placed = {});
/* What a posing move does in the bone layers inside those it moves, whose bones hang from theirs (armature_keep_children and
 * armature_ik_hold see one bone layer): made before the move, put_back() after it, as often as it goes on. Pinned ends and
 * bases there stay where they were, what hangs there from an end with Keep Angle keeps its angle as the end is held, and with `children_stay` what hangs from the bones moved, picked or not what hangs from
 * bone `stays_with` of the first (armature_bone_drag_stays). */
class HungChildrenKeep {
 public:
  HungChildrenKeep() = default;
  HungChildrenKeep(const Document &doc, const std::vector<uint64_t> &moving);
  /* `keyed`: the move is done, to be keyed where it is. */
  void put_back(Document &doc, bool children_stay, bool stretch, bool keyed, uint64_t stays_with = 0);
  /* After it, as a drag goes on that will make no key (in an IKUnkeyedScope): with a pinned IK End or IK Base among them, the
   * bones show as they will once let go of, their values taken in, not as an edit that will be keyed does. */
  void show_let_go(Document &doc);
  /* The same after a move on frame 0, of the rest: a move leaves what hangs from the bones moved where it is, as in their own
   * bone layer, but for what is picked with them. */
  void put_back_setup(Document &doc);
  /* Bone layer `layer`'s own pinned points are held where they are to be (one dragged): not looked at again. */
  void held_already(uint64_t layer);
  /* Where the moves on frame 0 put bone layer `layer`'s bones before they put back what isn't picked (their `r_before_hold`). */
  std::vector<Bone> *before_hold(uint64_t layer);
  /* What put_back() or put_back_setup() did there undone. */
  void take_back(Document &doc);
  /* Each bone layer it has, moved or inside those, and its bones as they were. */
  void each(const std::function<void(uint64_t layer, const std::vector<Bone> &was)> &fn) const;
  /* The bone layers with bones hung from those moved. */
  std::vector<uint64_t> layers() const;

 private:
  struct Kept {
    uint64_t layer = 0;
    std::vector<Bone> bones;
    /* It is one of those moved: each update starts its bones again. */
    bool moving = false;
    /* It has a pinned IK End or IK Base. */
    bool pinned = false;
    /* And its bones hang from those moved. */
    bool pins = false;
    /* Changed by put_back(). */
    bool changed = false;
  };
  /* Which bone layers are moved, and those inside with bones hung from them (from ones hung so), the outer ones first. */
  std::vector<uint64_t> moving_;
  std::vector<Kept> kept_;
  std::map<uint64_t, std::vector<Bone>> before_hold_;
};
/* What hangs from bone `bone` of bone layer `armature`, there and in the bone layers inside it, as it shows on this frame: put_back() has it
 * show so again there after the bone has moved, as Move Without Children does. (A controller's box stays on its parent.) */
class BoneChildrenStay {
 public:
  BoneChildrenStay() = default;
  BoneChildrenStay(const Document &doc, uint64_t armature, uint64_t bone);
  void put_back(Document &doc) const;
  /* Each of them: its bone layer and itself. */
  std::vector<std::pair<uint64_t, uint64_t>> children() const;

 private:
  struct In {
    uint64_t layer = 0;
    std::vector<Bone> bones;
    std::vector<size_t> children;
  };
  std::vector<In> in_;
};
/* Box selection. `inside` tests a point in bone layer space. Joints: on the setup frame the ends
 * inside are picked (a bone with both ends inside is
 * selected); posing, a bone with either end inside is picked whole. Bones: a bone any part of
 * which is inside is picked whole. `extend` keeps the selection; `deselect`
 * removes instead. */
/* `panels` (bone_panels): the collections panels the bones show through; their own alone when null. */
void armature_select_joints_in(Layer &armature, bool setup_frame, const std::function<bool(float2)> &inside,
                               bool extend, bool deselect, const std::vector<const Layer *> *panels = nullptr);
void armature_select_bones_in(Layer &armature, bool setup_frame, const std::function<bool(float2)> &inside,
                              bool extend, bool deselect, const std::vector<const Layer *> *panels = nullptr);
/* Puts bones' ends (setup pose, bone layer space) where `targets` says, by bone id, keeping every
 * other bone where it is (connected heads follow their parent's tail). `world_angles` (optional):
 * which way bones with no length point (bone layer space), as their ends can't say. */
void armature_set_joints(Layer &armature, const std::map<uint64_t, std::pair<float2, float2>> &targets,
                         const std::map<uint64_t, float> *world_angles = nullptr);

/* Symmetry names: "arm_L" <-> "arm_R", "arm.L" <-> "arm.R", "Left arm" <-> "Right arm".
 * Names without a side come back unchanged. */
std::string bone_mirror_name(const std::string &name);
/* Which side a name is for, as bone_mirror_name reads it: 1 left, -1 right, 0 none. */
int bone_name_side(const std::string &name);
/* The other side's name for `action`, an action of bone `bone`: where it has the bone's name, that flips with a Left or
 * Right in the rest ("Pupil_L Left" -> "Pupil_R Right"); otherwise as bone_mirror_name. */
std::string action_mirror_name(const std::string &action, const std::string &bone);
/* The id of the bone on the other side (by name), or `id` itself when there is none. */
uint64_t bone_mirror_id(const Layer &armature, uint64_t id);

/* A bone colour set's shades (display colours): drawn normally, selected, and active. */
struct BoneColors {
  Color regular, select, active;
};
/* The shades of colour set `set` (0 Default Colors, 1-15 the theme sets). */
BoneColors bone_color_set(int set);
/* "Default Colors", "01 - Red" ... "15 - Dark Green", "Custom Color Set". */
const char *bone_color_set_name(int set);
/* "DEFAULT", "THEME01" ... "THEME15", "CUSTOM" (their Python names); -1 for none. */
std::string bone_color_set_identifier(int set);
int bone_color_set_from_identifier(const std::string &identifier);
/* The shades a bone is drawn in. */
BoneColors bone_colors(const Bone &bone);
/* Gives a bone colour set `set`. Going to Custom starts from the shades it had. */
void bone_set_color_set(Bone &bone, int set);
/* The shades a drawing edited with bones is drawn in (Layer::color_set), and giving it a set, as a bone's. */
BoneColors layer_colors(const Layer &layer);
void layer_set_color_set(Layer &layer, int set);

/* --- Collections ---------------------------------------------------------------------------- */

/* The All collection's name: every bone layer's panel has it, holding all its bones (and editable
 * drawings); no collection takes the name. */
inline constexpr const char *BONE_COLLECTION_ALL = "All";
Collection *collection_find(Document &doc, uint64_t id);
const Collection *collection_find(const Document &doc, uint64_t id);
Collection *collection_find_by_name(Document &doc, const std::string &name);
const Collection *collection_find_by_name(const Document &doc, const std::string &name);
/* Its name ("" for none). */
std::string collection_name(const Document &doc, uint64_t id);
/* "Collection", "Collection.001", ... unique among the document's collections (and not All). */
std::string collection_unique_name(const Document &doc, const std::string &name);
/* A new collection, its name made unique. */
Collection &collection_new(Document &doc, const std::string &name);
/* The collection of that name, made if there is none (null for All or nothing). */
Collection *collection_ensure(Document &doc, const std::string &name);
/* Deletes a collection: every bone and layer leaves it, and every bone layer's panel loses it. */
void collection_delete(Document &doc, uint64_t id);
/* Empties a collection: every bone and layer leaves it, and it stays (on the panels it is on). How many left it. */
int collection_unassign_all(Document &doc, uint64_t id);
/* How many of the bone layer's selected bones, and of the drawings Assign takes (collection_drawings), Assign
 * Selected (`assign`) or Unassign Selected would change for collection `id`. */
void collection_selected_change(Document &doc, Layer &armature, uint64_t id, bool assign, int *r_bones,
                                int *r_drawings);
/* "2 bones, 1 drawing", "" for none: what Assign or Unassign Selected would change, as the menu shows it. */
std::string collection_change_text(int bones, int drawings);
/* How many of layer `layer` and the picked layers a Layer tab chip's Assign Selected (`assign`) or Unassign Selected
 * would change for collection `id`, and that as its menu shows it ("2 layers", "" for none). */
int collection_layers_change(Document &doc, uint64_t layer, uint64_t id, bool assign);
std::string collection_layers_change_text(int layers);
/* Ids as names, and names as ids (those not found left out). */
std::vector<std::string> collection_names(const Document &doc, const std::vector<uint64_t> &ids);

/* A bone layer's panel entry for a collection. */
BoneCollection *bone_collection_find(Layer &armature, uint64_t id);
const BoneCollection *bone_collection_find(const Layer &armature, uint64_t id);
BoneCollection *bone_collection_find_by_name(const Document &doc, Layer &armature, const std::string &name);
/* Whether a collection shows: by its eye, or, while any collection is soloed (All included), by its
 * star. */
bool bone_collection_shown(const Layer &armature, const BoneCollection &collection);
/* Whether All shows. */
bool bone_collection_all_shown(const Layer &armature);
/* Whether a bone (or an editable drawing, by its collections) shows: while any
 * collection holding it shows, and always when none on this panel holds it (in no collection). All holds
 * everything, so while it shows, everything does. */
bool bone_collections_show(const Layer &armature, const std::vector<uint64_t> &collections);
bool bone_shown(const Layer &armature, const Bone &bone);
/* The collections panels a bone of `armature` shows through: while a bone layer around it is worked in (active) and it
 * is a sub bone group shown inside that one, the worked-in one's and each sub bone group's on the way down to its own,
 * so a collection hidden on the panel worked in hides the inner groups' bones in it too; else its own alone. */
std::vector<const Layer *> bone_panels(const Document &doc, const Layer &armature);
/* Whether a bone shows through every one of `panels` (from bone_panels). */
bool bone_shown(const std::vector<const Layer *> &panels, const Bone &bone);
/* Whether a drawing is edited along with its bone layer's bones: it is Editable in Bone Group, and
 * shows by its collections. */
bool layer_edited_with_bones(const Document &doc, const Layer &layer);
/* Puts the document's collection `id` on the bone layer's panel after the active one (if it isn't there)
 * and makes it active. */
BoneCollection &bone_collection_add(Layer &armature, uint64_t id);
/* Puts it on the bone layer's panel, last, if it isn't there; the active one stays. */
void bone_collection_ensure(Layer &armature, uint64_t id);
/* Takes a collection off the bone layer's panel; its bones and drawings stay in it. */
void bone_collection_remove(Layer &armature, uint64_t id);
/* The bone layer whose collections M and Shift M (and Assign) work with: the active layer when it is a
 * bone layer, else the one the active drawing is inside; null for neither. */
Layer *collection_armature(Document &doc);
/* The drawings inside `armature` they take, of those Editable in Bone Group: those picked in the Layers
 * editor, the active layer when it is one of them, and those edited along with the bones whose points
 * are selected in the viewport. */
std::vector<Layer *> collection_drawings(Document &doc, const Layer &armature);
/* What the M menu's collections are given to: in the Layers editor (`in_layers`, or with no bone layer active)
 * the picked layers; otherwise the active bone layer's selected bones and the drawings edited with them that
 * are picked. */
void collection_targets(Document &doc, bool in_layers, std::vector<Bone *> &r_bones, std::vector<Layer *> &r_layers);
/* Bones that no longer show are deselected (after hiding or soloing), so moves leave them be. */
void armature_deselect_hidden(Layer &armature);

/* The nearest bone layer the layer sits in, or null. */
const Layer *layer_armature(const Document &doc, uint64_t layer_id);
/* The group (inside that bone layer) above the layer whose Parent Bone moves it, the outermost if
 * several have one, or null. Its bone overrides the layer's own Parent Bone and weights: everything
 * inside moves as a whole with it. */
const Layer *layer_binding_group(const Document &doc, uint64_t layer_id);
/* The layer whose Parent Bone settings move `layer`: the binding group above it, else the layer itself. */
const Layer &layer_bone_binder(const Document &doc, const Layer &layer);
/* Whether a Parent Bone moves the layer as a whole (its own, or a binding group's, with Deform: Layer or attached rigidly
 * to an end), not point by point. */
bool layer_moved_whole(const Document &doc, const Layer &layer);
/* The layer whose Parent Bone moves `layer` as a whole by its transform: the layer itself (followed_bone), or, inside
 * a group bending the drawings inside, that group for what has no points to bend (a picture); null for none. */
const Layer *layer_whole_binder(const Document &doc, const Layer &layer);
/* --- The Armature modifier: bones move a layer only where it has one ----------------------------- */

/* Its place in the stack, or -1; and where a new one goes: above everything but the Resamples at the top, so bevels,
 * joins and deforms work on the drawing as the bones leave it. */
int layer_armature_index(const Layer &layer);
int layer_armature_new_place(const Layer &layer);
/* Gives the layer one if it has none. True when it was added. */
bool layer_armature_add(Layer &layer);
/* Why Add Modifier can't give it one, or null. */
const char *layer_armature_add_refused(const Document &doc, const Layer &layer);
/* The bone its points are weighted to most, else its bone layer's active bone, else the one nearest its points (null
 * where there are no bones). */
const Bone *layer_bone_followed_most(const Document &doc, const Layer &layer);
/* An Armature modifier just added by hand, as it starts: Deform Curve and, for a drawing with no weights, Follow Bone with the
 * bone above (one with weights kept from before goes by them again). */
void layer_armature_start(const Document &doc, Layer &layer);
/* Whether any of its points has a bone to follow (not the empty entry of a point with no weights). */
bool layer_weighted(const Layer &layer);
/* Whether bones bend the layer's points: by its own Armature modifier (weights, or a Parent Bone moving the points), or
 * by that of a group above, whose bone wins over the layer's own. Not when a bone moves it as a whole. */
bool layer_bones_bend(const Document &doc, const Layer &layer);
/* After every operator: a layer inside a bone layer that was bound (a Parent Bone, or weights on its points) gets its
 * Armature modifier, unless it was taken off with the weights kept. True when anything changed. */
bool document_sync_armature_modifiers(Document &doc);
/* Files before format 18: every layer inside a bone layer had an Armature modifier, bound or not, and groups none. The
 * ones that do nothing go, groups with a Parent Bone get one, and drivers naming a modifier by its place follow. */
void document_armature_modifiers_upgrade(Document &doc);

}  // namespace oanim
