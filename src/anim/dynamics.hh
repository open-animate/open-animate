#pragma once

#include <memory>
#include <string>
#include <vector>
#include <cstdint>

/* Bone dynamics: bones with a Dynamics constraint hang like weighted strands. When what they hang
 * from moves or turns, a strand's tip stays behind (Angle), a head lags behind (Position) and a
 * bone stretches or squashes along its length (Squash & Stretch; Maintain Volume thins it);
 * springs (Settle Speed, Bounce) bring them back to where their keys, action bone actions and constraints put them,
 * and the document's gravity
 * and wind push them (gravity by the bone's Weight, the wind by its Wind Catch). Each bone aims from where the dynamic bones above it have swung
 * to, so a wave runs down a strand. Max Swing, Max Distance and Max Stretch are soft limits.
 *
 * Unlike the rest of the pose, a frame depends on the frames before it, so the motion is
 * simulated forward from Document::simulation_start and cached; going back reads the cache, and
 * any change to the bones (keys, values, constraints) or to gravity and wind starts it again. Bones
 * a driver or a Follow Point moves (their own, or those of what they hang from), or that hang from one
 * kept in a shape, are simulated through the frames as each shows them, worked out on a copy; the rest
 * through their keys. The setup frame (0) never moves. */

namespace oanim {

struct BoneConstraint;
struct Document;
struct Layer;

/* Tick or untick a Dynamics constraint's own gravity, or its own wind. The first time, they start
 * as the document's, so nothing jumps; after that they are kept as they were, unticked or not. */
void dynamics_use_own_gravity(const Document &doc, BoneConstraint &c, bool on);
void dynamics_use_own_wind(const Document &doc, BoneConstraint &c, bool on);

/* Puts where dynamics have every dynamic bone on the shown frame into its bone layer
 * (Layer::dynamics_now), simulating as far as needed. Runs as part of evaluating a frame. */
void dynamics_update(Document &doc);
/* After bones were hung from those of the bone layers around them (bone_outer_parents_update), followed their points
 * (follow_points_update) and were kept in their shapes (shape_limits_update), in that order: the same again where one
 * went by a bone another then moved, until nothing changes, so a frame worked out once is as it settles. Nothing where no
 * bone hangs from a bone layer with such constraints and no point followed is moved by a bone kept in a shape. */
void bones_settle(Document &doc);
/* What the bones placed after their keys go by on the frame shown, as one number: each Limit to Shape's and Look At's
 * shape, each Follow Point's place, each outer parent's pose (to a millionth: rounding may never settle). */
uint64_t bones_placed_from(const Document &doc);
/* Whether any bone of `doc` has dynamics: working its frames out keeps simulations for the whole app (by bone layer),
 * so copies of it are worked out one at a time, or each with a DynamicsApart. */
bool dynamics_in(const Document &doc);
/* Simulations of its own for a copy of the document: while a Use of it lasts, the frames this thread works out go by them and
 * leave the app's alone, so several threads can each work out frames of a copy. (Each simulates from the start as far as the
 * frames it is given: give it a run of them.) */
class DynamicsApart {
 public:
  DynamicsApart();
  ~DynamicsApart();
  DynamicsApart(const DynamicsApart &) = delete;
  DynamicsApart &operator=(const DynamicsApart &) = delete;

  class Use {
   public:
    explicit Use(DynamicsApart &apart);
    ~Use();
    Use(const Use &) = delete;
    Use &operator=(const Use &) = delete;

   private:
    void *simulations_ = nullptr;
    void *runs_ = nullptr;
  };

 private:
  struct Kept;
  std::unique_ptr<Kept> kept_;
};
/* Forgets every simulated frame (they are worked out again when shown). */
void dynamics_clear_cache();
/* While something is being dragged (bones, a value), the frames before the shown one are kept as
 * they were simulated rather than simulated again on every update; the shown frame still follows at
 * once. Once the drag ends they are simulated again from what it changed. */
void dynamics_hold_cache(bool hold);
/* Live dynamics, for the app's main loop each frame (after the frame is worked out): while the
 * bones' aim changes on a frame (a bone dragged or turned), the dynamic bones simulate in real
 * time, `seconds` since the last call, so they trail, swing and settle as you work, and stay as
 * the live simulation has them until the frame changes (scrubbing or playing shows the frames'
 * own results again). Only what is shown: keys and the cache stay as they are, so playback and
 * baking don't change. Off (`allowed` false) while playing. */
void dynamics_live_tick(Document &doc, double seconds, bool allowed);
/* A change to the bones of `armature` made to keep the drawing where it showed (Move Only Bones): the
 * frame's own result is what shows, and the change doesn't start a live simulation (which would swing
 * the drawing away again). */
void dynamics_live_quiet(Document &doc, uint64_t armature);
/* Whether a live simulation is running (the window keeps drawing for it). */
bool dynamics_live_running();
/* What a bake can't keep, for its report. */
struct DynamicsBakeNotes {
  /* The bones another constraint keeps from moving just as the springs had them. */
  std::vector<std::string> differ;
  /* The bones a driver sets where they would be baked, going over the keys: they keep their springs. And the rest of the strands
   * they are in, which keep theirs too (simulated as one). */
  std::vector<std::string> driven, strand;
  /* And those in a chain IK holds that those hang from, which keep theirs for that. */
  std::vector<std::string> around;
  /* And those in (or around) a chain IK holds that has bones a driver sets, without springs: `chain_driven`. */
  std::vector<std::string> chain, chain_driven;
  /* Of all those that keep their springs, the ones that move differently for what was baked around them all the same. */
  std::vector<std::string> kept_differ;
  /* The timelines not baked in which the springs moved those bones too ("" the mainline, else an action's name): the
   * constraints are off in all of them. */
  std::vector<std::string> stopped;
  /* The bones keyed too, without springs of their own: the rest of a chain IK turned around one with. */
  std::vector<std::string> chained;
};
/* Bakes the simulation of `armature` (or every bone layer, when null) into keys of the timeline being edited, from the
 * start frame to the end of the frame range, and turns its Dynamics constraints off (but for the bones a driver sets there). Returns how many keys it set. */
int dynamics_bake(Document &doc, Layer *armature, DynamicsBakeNotes *r_notes = nullptr);

}  // namespace oanim
