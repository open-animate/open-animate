#pragma once

/* Reference layers: a reference shows its original's drawing as it is now, with its own changes
 * kept on top (see ReferenceSettings in data/layer.hh).
 *
 * Its drawing is built from the original whenever the document is evaluated, and edits made to it
 * with the ordinary tools (a colour in the Shape panel, G on its points, Weight Paint) are turned
 * into overrides by comparing it with what was built:
 * a moved point becomes an offset (keyed like any edit: its keys add to the original's motion), a
 * changed look a per-setting override of that shape. What a reference can't keep (added or
 * deleted points, changed curves) is undone with a message: Break Reference makes it an ordinary
 * layer. */

#include <cstdint>
#include <optional>
#include <string>

#include "core/math.hh"
#include "data/vector.hh"

namespace oanim {

struct Document;
struct Layer;
struct ReferenceSettings;

/* The reference's drawing built from its original, in the original's layer space: the original's
 * drawing now (or as on the setup frame: `setup`, or Follow Original's Animation off) with the
 * reference's offsets, looks and colour swaps, and its own weights with Match Original off. */
VectorDrawing reference_build(const Document &doc, const Layer &ref, bool setup);
/* Builds every reference's drawing anew (what was picked stays picked). A reference whose original
 * is gone becomes an ordinary layer, keeping what it showed. */
void references_build(Document &doc);
/* Colours and line widths drivers just gave the shapes of references, taken as the references' own, so that building them again
 * shows them on the frame they are for. */
void references_driven_looks(Document &doc);
/* Turns edits made to references' drawings since they were built into their overrides (undoing,
 * with a message, what can't be kept), then builds them again. A layer channel edited is the reference's own, until the edit
 * is recorded only while it differs: a number dragged and given up follows the original as before. */
void references_capture(Document &doc);
/* A copy's channel that followed its original's until it was keyed: its frame 0 stays what the original's shows there, not
 * what that showed on the frame keyed. After an edit is keyed (one keyed any other way is seen to by the two above). */
void references_first_keys(Document &doc);
/* What a channel the copy `ref` still follows its original's in rests at: the original's on frame 0, whatever the frame shown
 * (a single number as the first of the two). Null for one that is its own, or where a driver works the original's out. */
std::optional<float2> reference_followed_rest(const Document &doc, const Layer &ref, const std::string &name);
/* The edit is recorded: the channels taken over in it are the references' own from now on. */
void references_taken_keep(Document &doc);

/* Break Reference: an ordinary layer with the drawing it showed, its offsets added to its points'
 * keys (so its animation stays as it was), its hidden shapes left out, following the bone its original does. Not what is
 * in a group: a copied group takes its original's Parent Bone and carries that, so broken first, what is in it needs none;
 * a reference in one that is a reference still takes the bone for itself. `with_group`: where `ref` is a copy of a layer in
 * the document, whether the group it is in there is broken as well. */
void reference_break(Document &doc, Layer &ref, bool with_group = true);
/* What drove what a reference showed (its original's channels it hadn't taken over, colours, shapes and modifiers, and those of
 * the groups' deforms it took) drives it now that it is broken, `now`, reading its own where it read its original's. `source`,
 * `was`: what it was a reference of, and how. (reference_break does so for one in the document.) */
void reference_drivers_take(Document &doc, const Layer &now, uint64_t source, const ReferenceSettings &was);
/* A live copy of a switch with no picks of its own shows its original's: those become its own, naming its own drawings (nothing
 * where it has some, or isn't one). */
void reference_switch_take_picks(Document &doc, Layer &sw);
/* Several of the document's at once, which all go on showing where they did on every frame of every timeline: looked over
 * once they are broken, what doesn't is keyed there, and what can't be is said. `going`: layers about to be deleted. */
void references_break(Document &doc, const std::vector<uint64_t> &ids, const std::vector<uint64_t> &going = {});
/* Frames of copies of the document worked out since the app began, to see that nothing broken, left without its original or pushed
 * shows elsewhere: for tests of what looking costs. */
int64_t reference_frames_looked();
/* A layer of the document and every reference in it. */
void reference_break_tree(Document &doc, Layer &layer);

/* Match Original: from the reference's drawing (in the original's layer space) to the reference's
 * own layer space, so it sits where the original does; the top reference's own transform (and
 * everything inside a referenced group) moves it from there. */
Transform2D reference_match_transform(const Document &doc, const Layer &ref);

/* Whether a reference's own place, turn and size show nothing: in a copied group what matches its original is placed by the
 * original's place in the group, and by the copy's own. */
bool reference_place_unseen(const Document &doc, const Layer &ref);
/* What is said of that. */
extern const char *REFERENCE_PLACE_UNSEEN;

/* Turns Match Original on or off. Off, the reference starts with the original's weights where its
 * own bone layer has bones of the same names (or automatic ones). */
void reference_set_match(Document &doc, Layer &ref, bool on);

/* What a change is about: every one, every one of a kind, or one (by point or shape id, or a colour
 * swap's index; a Look's `detail` can name just one of its settings: "fill", "line", "line_width",
 * "brush", "has_fill", "has_outline", "hidden"); Channel is one layer channel it took over (`detail`:
 * "position", "rotation", "scale" or "opacity"); Selected, the points picked on it; Styles, every
 * style change (colours, line widths, brushes, fill and outline, colour swaps; not hidden shapes).
 * Points take their handles along. */
enum class ReferenceKind { All, Points, Looks, Swaps, Weights, Channels, Point, Look, Swap, Channel, Selected, Styles };
bool reference_kind_from_identifier(const std::string &id, ReferenceKind *r_kind);
/* Drops overrides, so those things follow the original again. Returns how many went. */
int reference_revert(Document &doc, Layer &ref, ReferenceKind kind, uint64_t which = 0,
                     const std::string &detail = "");
/* Writes overrides into the original (so every reference and the original get them) and drops
 * them. Offsets add to the original's points (their keys too); looks and colour swaps recolour its
 * shapes. Hiding a shape and own weights stay this reference's. Returns how many went. */
int reference_apply(Document &doc, Layer &ref, ReferenceKind kind, uint64_t which = 0,
                    const std::string &detail = "");
/* How many changes of its own a reference has (its own weights count as one). */
int reference_change_count(const Layer &ref);
/* Drops overrides of points and shapes the original no longer has. Returns how many went. */
int reference_remove_unused(Document &doc, Layer &ref);
/* Sync Channel to Original: a layer channel the reference took over ("position", "rotation",
 * "scale", "opacity") follows the original again (its own keys go). */
void reference_sync_channel(Layer &ref, const std::string &name);
/* `ref`, just made of the group `source` and not in the document yet: each layer in it takes its original's Show in Renders and
 * Draw Order, keys too, naming the copies of what is in the group, and the drivers of its eye and of Show in Renders; its own from
 * then on, as its eye is. */
void reference_group_as_made(Document &doc, const Layer &source, Layer &ref);
/* Hides (or shows again) one of the original's shapes on this reference. */
void reference_hide_shape(Layer &ref, uint64_t shape_id, bool hide);
/* Swaps a colour of the original for another on this reference (`to` == `from` removes it). */
void reference_swap_color(Layer &ref, Color from, Color to, bool fill, bool line);
/* The original's shape look as this reference starts from it: with its colour swaps. */
Style reference_swapped_style(const Layer &ref, const Style &style);

}  // namespace oanim
