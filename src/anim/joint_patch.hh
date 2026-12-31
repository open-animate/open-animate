#pragma once

/* Joint Patches (Document::joint_patches): vector layers that overlap (an upper and a lower arm, locks of hair) drawn as
 * one shape, two and two. Each one's line shows only where its middle is outside the others' fills, and a lower one's
 * line is drawn again over the upper one's fill (layer_lines_over), so what is left is the outline of them all together,
 * full width all round. What a front one's line keeps inside are its creases, one from each corner the outlines make. */

#include <cstdint>
#include <functional>
#include <map>
#include <set>
#include <string>
#include <vector>

#include "anim/layer_pick.hh"
#include "core/math.hh"

namespace oanim {

struct Document;
struct JointPatch;
struct JointSettings;
struct Layer;
struct Transform2D;
struct VectorDrawing;
enum class JointCrease : uint8_t;

/* The patch with `id`, or null. */
JointPatch *joint_patch_find(Document &doc, uint64_t id);
/* The patch joining `a` and `b`, whichever way round, or null. */
JointPatch *joint_patch_between(Document &doc, uint64_t a, uint64_t b);
/* One other piece a layer is patched to. A live copy of a group with both pieces in it is patched as its originals are, by
 * their patch as it is now: `around` is that group's copy then, else null. */
struct JointPair {
  const JointPatch *patch = nullptr;
  const Layer *other = nullptr;
  /* The patch's shape, or its copy in the same group; null for none. The original's own for a copied group without it, which
   * goes where the original group's is by it (`shape_across`). */
  const Layer *shape = nullptr;
  bool shape_across = false;
  const Layer *around = nullptr;
};
std::vector<JointPair> joint_pairs(const Document &doc, const Layer &layer);
/* Why `a` and `b` can't be joined, in words; null when they can. */
const char *joint_patch_refused(const Layer &a, const Layer &b);
/* The layer of a patch drawn on top now: the one whose line makes the crease. 0 when a layer of it is gone. */
uint64_t joint_patch_front(const Document &doc, const JointPatch &patch);
/* The same of any two layers. */
uint64_t joint_front(const Document &doc, uint64_t a, uint64_t b);
/* Whether bones carry or bend `layer` (its own parent bone or weights, or a group's in a bone layer): two such pieces
 * bend, others lie over each other. */
bool joint_patch_bends(const Document &doc, const Layer &layer);

/* "WHEN_BENT", "ALWAYS" or "SHAPE". */
const char *joint_crease_identifier(JointCrease crease);

/* The channels' path of a patch's `what` ("length" or "side") on its first layer. */
std::string joint_patch_path(uint64_t patch, const char *what);
/* `layer`'s settings of the patch with that id, or null. */
JointSettings *joint_settings_find(Layer &layer, uint64_t patch);
const JointSettings *joint_settings_find(const Layer &layer, uint64_t patch);
/* `patch`'s, made where it has none yet; null when its first layer is gone. */
JointSettings *joint_settings_of(Document &doc, const JointPatch &patch);
/* A copy of them, as new ones where it has none. */
JointSettings joint_settings(const Document &doc, const JointPatch &patch);
/* A copied layer's settings, and a channel's path, for its copied patches (`patches`: each one's copy by its id). */
void joint_settings_renumber(Layer &layer, const std::map<uint64_t, uint64_t> &patches);
void joint_path_renumber(std::string &path, const std::map<uint64_t, uint64_t> &patches);

/* Patches naming a layer that is gone go, and settings whose patch is gone; one whose shape is gone has its first kind of
 * crease again. */
void joint_patches_tidy(Document &doc);
/* The shapes of the patches with both layers in those of `layers` (each with what is in it), but for the shapes in them already:
 * copied along with them, the copies' patches have their own. */
std::vector<uint64_t> joint_shapes_along(const Document &doc, const std::vector<uint64_t> &layers);
/* Patches with both layers in `remap` (each one's copy by its id) copied for the copies, with the copies of their shapes. */
void joint_patches_copy(Document &doc, const std::map<uint64_t, uint64_t> &remap);

/* After live copies in `before` were broken: those that showed their originals' patches have patches of their own. */
void joint_patches_broken(Document &doc, const Document &before);

/* Whether `a` and `b` overlap on the setup frame. */
bool joint_pieces_meet(const Document &doc, const Layer &a, const Layer &b);
/* The Side a new patch starts with: the middle for corners alike (a head on its neck), else the clearer one's (the gap
 * between two locks of hair, not where one's root sticks out). */
float joint_side_default(const Document &doc, const JointPatch &patch);
/* Whether Side's two ends change places on the image of `patch` that `across`, a reflection of the scene, makes: corners
 * beside each other do, one above the other don't. */
bool joint_side_turns(const Document &doc, const JointPatch &patch, const Transform2D &across);
/* Whether the patch between the two joins them only inside its shape. */
bool joint_patch_shaped(const Document &doc, const Layer &a, const Layer &b);
/* What the name of a patch's shape has after its front piece's. */
constexpr const char *JOINT_SHAPE_NAME = " Patch Shape";
/* Makes `patch`'s shape: a circle over where the two overlap on the setup frame, just above the front one, on the bone they
 * bend at. Its layer's id; 0 where they don't overlap. */
uint64_t joint_shape_add(Document &doc, const JointPatch &patch);

/* What the patches on `layer` do to its line, as the frame shown has it (`render`: patches on in renders). `only`: the
 * layers drawn (Local View's), null for all that show; a piece not among them is joined to nothing. */
LineCutter::Joint joint_line_cuts(const Document &doc, const Layer &layer, bool render,
                                  const std::set<uint64_t> *only = nullptr);
/* The shape `layer`'s line is drawn again in over the piece `over` (JointCrease::Shape); empty for all of that. */
std::vector<LineCutter::Piece> joint_lines_over_in(const Document &doc, const Layer &layer, uint64_t over, bool render);
/* The layers whose lines are drawn again over `layer`: Line: Under's (layer_under_lines), then those of the pieces it is
 * patched over. */
std::vector<uint64_t> layer_lines_over(const Document &doc, const Layer &layer, bool render,
                                       const std::set<uint64_t> *only = nullptr);

/* Whether a patch joins `layer` and `other`. */
bool joint_patch_over(const Document &doc, const Layer &layer, const Layer &other);
/* Whether a patch that is on joins `layer` to another drawn now: its line is one that can be cut then. */
bool joint_patched(const Document &doc, const Layer &layer, bool render);
/* Whether `layer`'s lines let what is under them show (a see-through colour, a brush's grain): drawn twice they are darker. */
bool layer_lines_see_through(const Document &doc, const Layer &layer);
/* A layer's drawing as shown and how it is moved whole besides, worked out already; null for none. */
using JointDrawing = std::function<const VectorDrawing *(const Layer &layer, Transform2D &r_rigid)>;
/* The drawing layers drawn over `under` and below `over`, as the frame shown has them, that may lie on both: a picture, or
 * one whose box meets both of theirs. */
std::vector<uint64_t> joint_layers_between(const Document &doc, const Layer &over, const Layer &under, bool render,
                                           const JointDrawing &drawing_of = {});
/* Whether `group` is, or has inside it, the layer `id`. */
bool layer_holds(const Document &doc, const Layer &group, uint64_t id);
/* Whether `other`, or a group round it that `layer` isn't in, has masks. */
bool joint_masked_apart(const Document &doc, const Layer &layer, const Layer &other);

/* Hands a cutter's joints to a brushed line's cut (gpu/brush_dabs.hh BrushCut), in the line's own space. `cutter`
 * outlives it. */
template<typename Cut> void joint_cut_set(Cut &cut, const LineCutter &cutter, const Transform2D &to_document)
{
  if (!cutter.joint.on) {
    return;
  }
  cut.joint = true;
  cut.clears = [&cutter, to_document](float2 p) { return line_cutter_levels_show(cutter, to_document.apply(p)); };
  cut.width = [&cutter, to_document](float2 p) { return line_cutter_width(cutter, to_document.apply(p)); };
  cut.own_tapers = !cutter.joint.front;
  const Transform2D back = to_document.inverted();
  for (const LineTip &t : cutter.joint.tips) {
    const float2 way = back.apply_vector(t.way);
    cut.tips.push_back({back.apply(t.at), way * (1.0f / (length(way) > 1e-12f ? length(way) : 1.0f)), t.flat});
  }
}

}  // namespace oanim
