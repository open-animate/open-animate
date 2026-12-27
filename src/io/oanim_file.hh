#pragma once

/* .oanim files: a zip archive holding document.json, the whole Document as JSON.
 *
 * A zip leaves room for images, audio and brushes saved beside the JSON in later milestones,
 * and the JSON stays readable and diffable. "version" counts format changes: a file from a
 * newer Open Animate is refused rather than half-read, and older versions are upgraded on load.
 *
 * Paths are UTF-8. */

#include <functional>
#include <map>
#include <string>
#include <vector>

#include "data/document.hh"

namespace oanim {

/* Current format version, written to every file. */
/* 2: bones' position and angle keys hold Transform and Angle (the change from their setup pose; the
 * Transform along the bone's rest axes). 3: points' keys hold their Transform and handles' their
 * Angle and Length, the change from the setup pose. 4: a key's interpolation is for the stretch
 * arriving at it (before, the stretch after it). 5: a Cage Deform's cage_method "ENVELOPE" is the Envelope
 * method (before, it was Outline's old name). 6: a path control point (Key::path_controls) and its handles are stored where
 * they are (before, relative to their stretch's keys, so they rode with them). 7: a Custom key's timing is a curve
 * ("timing": its points; before, "speeds", one a frame, read as the curve they make). 8: an in handle with no length
 * in the setup turns from pointing back (before, from pointing on, as an out handle does). 9: a 2 Axis Controller's
 * knob is keyed as far as any bone's Transform (before, in frames of its actions: those times its Frame Size now), and
 * so are poses kept in the file. 10: a bone bends along its curve only with "bendy" (before, every regular bone did: on
 * opening, those bent or keyed, or carrying a drawing with Deform: Curve, get it). 11: a group's Parent Bone Deform
 * counts (Points and Curve bend every drawing inside; before, a group moved as a whole: on opening, groups are Layer).
 * 12: a shape can be under another (the shape tree: its parent, Operation, Smoothing and eye); older files have none.
 * 13: a shape is a set of connected points (before, shapes could share points: on opening, those become one).
 * 14: a brush has an engine, dynamics on its settings, a blend mode, sub colour, spray, a dual tip and more, a point
 * what the pen did there and its stamps' state, a line its seed and sub colour; older files have none of them, and
 * draw as they did. 16: a point's fixed size leaves out its width, which the line's stamps are sized by as well (before,
 * a line made from the Fitted engine's had its points' widths in their fixed sizes: on opening, they are taken out). 17:
 * a position key's "use_handles" is the stretch's arriving at it (before, the key's, both ways: on opening, a stretch
 * has it where both its keys had). 18: bones move a layer only where it has an Armature modifier, groups too (before,
 * every layer in a bone layer had one, and groups none: on opening, the ones that did nothing go and groups with a
 * Parent Bone get one); one taken off with weights on the points is "armature_removed". */
/* A file with no frame-by-frame layers is written as the format before them, so the versions that read that open it. */
inline constexpr int OANIM_FILE_VERSION = 19;
inline constexpr int OANIM_FILE_VERSION_NO_FRAMES = 18;

/* Writes through a temporary file and renames it into place, so a failed save never damages
 * the existing file. Returns false and sets r_error on failure. */
/* `personal_brushes` off leaves out the pictures of brushes for the person's own use (assets/brush_carry.hh). */
bool oanim_file_write(const Document &doc, const std::string &path, std::string *r_error, bool personal_brushes = true);
/* Writing in two parts: this copies what the file needs (the document, the packed media), and the job it
 * returns makes the file from that alone, so it can run on another thread (autosave does). */
std::function<bool(std::string *r_error)> oanim_file_writer(const Document &doc, const std::string &path,
                                                             bool personal_brushes = true);

/* Reads a file into r_doc, which is left untouched on failure. Damaged parts (a curve
 * pointing at a missing point, a reference to a missing layer) are dropped, not trusted. */
bool oanim_file_read(const std::string &path, Document &r_doc, std::string *r_error);

/* The JSON text of a document, as stored in document.json. */
std::string oanim_document_to_json(const Document &doc);
/* The workspaces as the file has them, for oanim.wm.workspaces(). */
std::string screen_to_text(const Screen &screen);
/* `raster_entries`: raster layers' tiles by entry name (raster/<layer id>/<x>_<y>), as a file has them. */
bool oanim_document_from_json(const std::string &text, Document &r_doc, std::string *r_error,
                              const std::map<std::string, std::string> *raster_entries = nullptr);
/* For the iPad's renderer, which is sent a layer at a time: one layer as the file writes it, without the layers in
 * it (a group's), and the document without its layers or what changes as the PC is used (its frame, view, panels). */
std::string oanim_layer_alone_json(const Layer &layer);
/* Several at once, on every core; with r_cbor, each also as CBOR (what the iPad's engine reads fastest). */
std::vector<std::string> oanim_layers_alone_json(const std::vector<const Layer *> &layers,
                                                  std::vector<std::string> *r_cbor = nullptr);
std::string oanim_document_shell_json(const Document &doc);
/* And read back there: a layer from oanim_layer_alone_json's text (its raster tiles from `raster_entries`), and a
 * document from a shell's text with `layers` (read already) as its layers, settled as a file's are once read. */
bool oanim_layer_from_json(const std::string &text, Layer &r_layer,
                           const std::map<std::string, std::string> *raster_entries = nullptr);
bool oanim_document_from_shell(const std::string &shell, std::vector<Layer> layers, Document &r_doc,
                               std::string *r_error);
/* How many squares of painted pictures (raster tiles) what was read since the last call named that weren't there to read
 * (a damaged file's; a paste's, copied in another window), to say so. */
int raster_tiles_lost_take();
/* Brush settings as the file stores them (JSON text), for brush presets. */
std::string brush_settings_to_json(const BrushSettings &settings);
bool brush_settings_from_json(const std::string &text, BrushSettings *r_settings);
/* A brush's dynamics as the file stores them (JSON text), for scripts and brush.setting_set. */
std::string brush_dynamics_to_json(const BrushDynamicsSet &set);
bool brush_dynamics_from_json(const std::string &text, BrushDynamicsSet *r_set);

/* The newest "engine" a saved brush can say it was made for: one past it comes from a newer Open Animate. */
int brush_engine_newest();
/* The brush presets in a "brush_presets" array as a project's file holds it (JSON): their settings, with the names of
 * the pictures each carries but not the pictures. Empty when it can't be read. */
std::vector<BrushPreset> brush_presets_from_json(const std::string &text);

}  // namespace oanim
