#pragma once

/* Edit and Pose: what an edit changes. Frame 0 holds the artwork and the rig at rest, and may hold a pose the animation
 * starts from (Key::posed). On frame 0, Edit changes the rest and Pose the pose there; on any other frame, Pose makes
 * keys (animating) and Edit Frame 0 changes frame 0's artwork as seen from there.
 *
 * Pose on frame 0 is `Document::frame_current` at FRAME_POSE: "frame 0" in the code is the setup at rest, and Pose there
 * is a frame like any other. Edit Frame 0 is `Document::edit_frame_zero`.
 *
 * With a frame-by-frame layer active, Edit Frame 0 is Edit Drawing: it changes the drawing shown, and is that layer's own
 * mode off frame 0, as drawing is what the layer is for. Everything else changed in it, the layer's place too, is keyed as
 * in Pose. */

#include <string>

#include "data/document.hh"

namespace oanim {

enum class EditMode { Edit, Pose, EditFrameZero };

/* "EDIT", "POSE", "EDIT_FRAME_0" (what scripts use), "Edit", "Pose", "Edit Frame 0". */
const char *edit_mode_identifier(EditMode mode);
const char *edit_mode_name(EditMode mode);
bool edit_mode_from_identifier(const std::string &identifier, EditMode *r_mode);

/* Whether edits change the setup now, on every frame: in Edit and Edit Frame 0, but not Edit Drawing, which changes one
 * drawing of a frame-by-frame layer. */
bool document_edits_setup(const Document &doc);
/* The mode on now, and what it is called: Edit Frame 0 is "Edit Drawing" with a frame-by-frame layer active, whose drawings
 * rest on the frame they are shown on. */
EditMode document_edit_mode(const Document &doc);
const char *document_edit_mode_name(const Document &doc);
/* Sets it, until the frame or the active layer changes. False for one the frame shown doesn't have (Edit is frame 0's,
 * Edit Frame 0 the others'). */
bool document_edit_mode_set(Document &doc, EditMode mode);
/* Whether the document is in Edit Drawing: only frame-by-frame layers' drawings change, the rest is keyed as in Pose. (By
 * the layer the mode was set for, as edits made before another was picked are its.) */
bool document_edits_drawing(const Document &doc);
/* The mode as it is belongs to the frame and layer shown (Undo and Redo, which go to a step's own). */
void document_edit_mode_keep(Document &doc);
/* Playback begins: the mode goes back to the frame's own as it stops. */
void document_edit_mode_drop(Document &doc);
/* Back to the frame's own (Edit on frame 0; elsewhere Pose, or Edit Drawing on a frame-by-frame layer) once the frame or the active layer isn't the one it was set
 * on. True if it went back. */
bool document_edit_mode_settle(Document &doc);

/* The number of the frame shown (Pose on frame 0 is 0). */
inline int document_frame(const Document &doc)
{
  return frame_number(doc.frame_current);
}
/* Whether artwork can be drawn and changed on the frame shown: at rest, through Edit Frame 0 or Edit
 * Drawing, or where a frame-by-frame layer shows nothing yet. */
bool document_artwork_editable(const Document &doc);
/* Goes to a frame by its number, staying in Pose where it is frame 0 posed on already. */
void document_frame_go(Document &doc, int frame);

/* Whether the layer (not those inside it) or anything in the document has a pose on frame 0 in the timeline shown. */
bool layer_posed(const Layer &layer);
bool document_posed(const Document &doc);
/* layer_posed of the document being edited, kept till the layer changes (asked for every row, every frame). */
bool layer_posed_kept(const Layer &layer);
/* Whether action `name` of `armature` has a pose on frame 0, which an action measured from frame 0 (an action bone's, a
 * fix) adds even at rest. */
bool action_posed(const Document &doc, const Layer &armature, const std::string &name);
/* The frame `frame` is played and rendered as: frame 0 with its pose, where there is one. */
int document_frame_played(const Document &doc, int frame);

/* Edit on frame 0 of `doc` with a pose there: a copy of `base` (the document, or as a stroke so far leaves it) posed, for
 * the viewports to draw, but the layers `resting`, the ones being edited, showing at rest (Document::rest_layers). Kept
 * till the document changes (`changes`: its undo count) or `stamp`, which stands for `base`; `r_stamp` changes with each
 * copy made. Null where nothing is posed. */
const Document *document_rest_shown(const Document &base, const Document &doc, const std::vector<uint64_t> &resting,
                                    uint64_t stamp, uint64_t changes, uint64_t *r_stamp);
void document_rest_shown_drop();
/* `doc` as the viewports last drew it: that copy, or itself. For finding what is under the pointer. */
const Document &document_as_shown(const Document &doc);

/* Why what only works on the setup can't run on the frame shown, and what to press: "Press Tab for frame 0 ... to
 * <does>", and "Setup frame only: press Tab to go to frame 0" with nothing given. `from_here`: Edit Frame 0 does it too, as with
 * drawing (rigging and weights are frame 0's alone). */
std::string setup_only_text(const Document &doc, const std::string &does = "", bool from_here = false);

}  // namespace oanim
