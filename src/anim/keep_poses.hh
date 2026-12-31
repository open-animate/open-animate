/* Keep Poses: a move on the setup frame (frame 0) that leaves the other frames' keyed poses where
 * they are. Keys hold changes from the setup pose, so moving the setup moves every pose with it; this
 * takes the setup's change back off every key on another frame, in the mainline and every action
 * (an action bone action's keys, offsets added as its bone turns, stay as they are): points' positions,
 * handles' turn and length, bones' position, angle and length. */

#pragma once

#include <cmath>
#include <cstdint>
#include <map>
#include <optional>
#include <set>
#include <string>
#include <utility>
#include <vector>

#include "anim/channel.hh"
#include "core/math.hh"

namespace oanim {

struct Bone;
struct Document;
struct Layer;

/* The setup pose of some layers, as it was before a move. */
struct SetupSnapshot {
  struct BoneSetup {
    float2 position;
    float angle = 0.0f;
    float length = 0.0f;
    /* What `angle` takes on to point where it did as its parent rests now, for a bone that shows its own angle whatever
     * its parent's pose (setup_snapshot_hang). */
    float hung = 0.0f;
  };
  struct LayerSetup {
    uint64_t layer = 0;
    /* Points by id; handles by curve and curve point (a move doesn't change them). */
    std::map<uint64_t, float2> points;
    std::vector<std::vector<std::pair<float2, float2>>> handles;
    std::map<uint64_t, BoneSetup> bones;
  };
  std::vector<LayerSetup> layers;
  /* The bones that show their own angle whatever their parent's pose (angle_from_parent_rest), of these layers and of
   * the bone layers inside them (in `layers` too for it, after the ones asked for): how each one's parent rests. */
  struct OwnAngle {
    uint64_t layer = 0, bone = 0;
    Transform2D parent;
  };
  std::vector<OwnAngle> own_angles;
  bool empty() const { return layers.empty(); }
};

SetupSnapshot setup_snapshot(const Document &doc, const std::vector<uint64_t> &layers);
/* After the move is recorded: `hung` of the bones that show their own angle, by how their parents rest now.
 * (keep_poses does this itself.) */
void setup_snapshot_hang(Document &doc, SetupSnapshot &snapshot);

/* Copy Angle and Copy Position (Follow Move) add the target's turn and move from its setup, so when the targets'
 * setups move (from `was`, by bone id) what they add on every posed frame changes: this is what `bone`'s own posed
 * angle and position (in its parent's space) take on to show the same poses (keep_poses), or its setup to rest as it
 * shows. The targets' setups are their setups now (each target's own copying made up for as keep_poses does), or
 * `now`'s for those in it, before anything is made up for (Apply Pose as Rest, which puts it into their new rests). */
struct BoneCopyShift {
  float2 position{0.0f, 0.0f};
  float angle = 0.0f;
  bool any() const { return std::fabs(angle) > 1e-9f || length(position) > 1e-9f; }
};
BoneCopyShift bone_copy_shift(const Layer &armature, const Bone &bone,
                              const std::map<uint64_t, SetupSnapshot::BoneSetup> &was,
                              const std::map<uint64_t, SetupSnapshot::BoneSetup> *now = nullptr, int depth = 0);

/* After the move is recorded (animation_record): every key on another frame of what moved, worked out
 * again against the new setup so it shows the same pose. Returns how many keys changed. `held`: what has no keys is
 * given one holding its old rest by the caller, so it shows where it did and takes nothing that hangs from it along. */
int keep_poses(Document &doc, const SetupSnapshot &before, bool held = false);

/* Whether Keep Animation puts a channel right on `frame`, shown, or as its Cycle keys are arrived at (`lands`,
 * CyclesLanding). What a Cycle key holds shows only on the way to it: on its own frame, and after it, its channel shows what
 * it starts over from. So does one that is to play over with what it is put right for (`loop`, channel_play_over). */
template<typename T> bool put_right_on(const Channel<T> &ch, int frame, bool lands, const std::optional<PlayedOver> &loop);
/* After its keys are put right: `ch` plays over as `loop` does, where they differ from its start on. */
template<typename T> void channel_play_over(Channel<T> &ch, const PlayedOver &loop);
/* A Cycle of the timeline being edited that something put right on `frames` (those anything it goes by is keyed on) may play
 * over with, and the pairs of frames that tell: where it is alike on both of each, it does. */
struct PlayedOverLooks {
  PlayedOver over;
  std::vector<std::pair<int, int>> alike;
};
std::vector<PlayedOverLooks> played_over_looks(const Document &doc, const std::vector<int> &frames);

/* Keep Animation for a change on the setup frame that changes how the bones bend drawings (weights):
 * where each point of `layers` shows on every keyed frame, before the change. */
struct DrawingsShown {
  struct Layer {
    uint64_t id = 0;
    std::vector<Transform2D> skins;
    std::vector<float2> points;
    /* Each curve point's handles as shown, curve by curve. */
    std::vector<std::pair<float2, float2>> handles;
    /* What the actions playing there added to each point and handle. */
    std::vector<float2> points_added;
    std::vector<std::pair<float2, float2>> handles_added;
    /* Whether its bone moved it as a whole (or a group it is in), and where that put it. */
    bool whole = false;
    Transform2D world;
  };
  std::vector<int> frames;
  /* Per frame, per layer. */
  std::vector<std::vector<Layer>> shown;
  /* Per frame: as its Cycle keys are arrived at (CyclesLanding), not as it shows, for the frames before to stay. */
  std::vector<char> lands;
  /* The layers whose picture plays over from a frame on, and which. */
  std::vector<std::pair<uint64_t, PlayedOver>> loops;
  bool empty() const { return frames.empty(); }
};
/* Whether frame 0 as it plays shows bone layer `armature`'s bones off their rest: posed there, or moved by an action or a fix
 * that plays there with no key on it. */
bool armature_moved_on_first_frame(Document &doc, uint64_t armature);

/* The frames of the current timeline keyed on what poses bone `id` of `rig`: the bone (its curve's handles, and how much its
 * constraints hold, too), the bones above it, in the bone groups around as well, and those its constraints follow. */
void bone_posed_frames(const Document &doc, const Layer &rig, uint64_t id, std::set<int> &r_frames);

/* On the setup frame, before the change: the frames that matter (any keyed on the layers' points, their
 * bone layers' bones, or the transforms placing them) and where the points show on each. */
DrawingsShown drawings_shown_capture(Document &doc, const std::vector<uint64_t> &layers);
/* The same on frames picked by the caller, in the timeline being edited. */
DrawingsShown drawings_shown_capture_frames(Document &doc, const std::vector<uint64_t> &layers,
                                            const std::vector<int> &frames);
/* After it: on each of those frames, the points the change bends differently keyed back where they
 * showed (their handles too). `places` off: a layer that is elsewhere itself is left there, only what bends its points
 * otherwise made up for. Returns how many keys it set. */
int drawings_shown_keep(Document &doc, const DrawingsShown &before, bool places = true);

/* The same for every action the layers play in (the mainline and their bone layers' actions), from
 * whatever frame and action it is done on. */
struct DrawingsShownAll {
  struct Action {
    uint64_t owner = 0;
    std::string name;
    DrawingsShown shown;
  };
  std::vector<Action> actions;
  bool empty() const;
};
/* When the keys of `name` of bone layer `owner` are put right: 0 the actions that play (by a bone, a knob or a Frame of their
 * own), 1 the fixes, which play on top of those, 2 the rest, where both can show as they are edited. */
int action_put_right_turn(const Document &doc, uint64_t owner, const std::string &name);
DrawingsShownAll drawings_shown_capture_all(Document &doc, const std::vector<uint64_t> &layers);

/* Keep Animation for a change in how bones hang from their parents (Relations: Inherit Rotation and
 * Scale): how each of `bones` shows (its angle, and its size along and across it) on every frame keyed
 * on it or a bone above it, in the mainline and every action of its bone layer. */
struct BonesShownAll {
  struct Shown {
    float angle = 0.0f;
    float2 size;
  };
  struct Frame {
    int frame = 0;
    std::vector<Shown> bones;
    /* (DrawingsShown::lands) */
    bool lands = false;
  };
  struct Action {
    std::string name;
    std::vector<Frame> frames;
    /* Bone by bone, whether how it shows on its parent plays over from a frame on. */
    std::vector<std::optional<PlayedOver>> loops;
  };
  /* The mainline's frames on which a fix that follows one of `bones` played whole, and where on its line. */
  struct FixWhole {
    std::string fix;
    int frame = 0, at = 1;
  };
  uint64_t armature = 0;
  std::vector<uint64_t> bones;
  std::vector<Action> actions;
  std::vector<FixWhole> fixes;
};
BonesShownAll bones_shown_capture_all(Document &doc, uint64_t armature, const std::vector<uint64_t> &bones);
/* After the change: on each of those frames each bone's angle and scale keyed back so it shows as it did
 * (parents first, actions before the mainline). Returns how many keys it set. */
int bones_shown_keep_all(Document &doc, const BonesShownAll &before);
/* The actions first, then the fixes, which play on top of them, the mainline last: an action's keys add to it, so it is put
 * right with them already in place (nothing is put right twice). `rest_moved`: the change moved the bones' rest and the
 * layers with it, so in an action that adds, whose keys are changes from the rest, a layer is where it should be though
 * it isn't where it was. Returns how many keys it set. */
int drawings_shown_keep_all(Document &doc, const DrawingsShownAll &before, bool rest_moved = false);

}  // namespace oanim
