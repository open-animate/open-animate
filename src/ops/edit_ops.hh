#pragma once

#include <cstdint>
#include <string>
#include <map>
#include <memory>
#include <optional>
#include <set>
#include <vector>

#include "core/math.hh"
#include "data/raster_mask.hh"
#include "gpu/line_art_trim.hh"

/* Operators that edit layers and drawings. */

namespace oanim {

struct BrushSettings;
struct Context;
struct Document;
struct Layer;
struct LayerMask;
struct MaskStep;
struct Shape;
struct VectorDrawing;
class InkStroke;
enum class DrawMode;
struct ToolSettings;

void layer_operators_register();
/* What layers `ids` would lose, put in a new group: taken out of a frame-by-frame group, which can't hold one, that moves,
 * fades or else changes what is inside it. Empty: nothing. */
std::string frames_group_lost(const Document &doc, const std::vector<uint64_t> &ids);
/* layer.copy and layer.paste (ops/layer_clipboard.cc). */
void layer_clipboard_operators_register();
void pose_clipboard_operators_register();
/* What marks clipboard text as a copied pose (Copy Pose, src/ops/pose_clipboard.cc). */
inline constexpr const char *POSE_CLIPBOARD_KEY = "open_animate_pose";
/* The system clipboard's text when it holds copied layers, shapes or a pose (else the last such copy made here, as in
 * background runs, which have none); and setting it. */
std::string clipboard_text();
void clipboard_text_set(const std::string &text);
/* Copy Shapes onto the clipboard (what Shift D would copy of the drawings edited); how many shapes, 0 for none. */
int shapes_copy_to_clipboard(Context &C);
void vector_operators_register();
void asset_operators_register();
void anim_operators_register();
void motion_path_operators_register();
void draw_order_operators_register();
void mask_operators_register();
void material_operators_register();
void driver_operators_register();
void rig_operators_register();
/* sculpt.* (ops/sculpt_ops.cc). */
void sculpt_operators_register();
struct BrushSettings;
/* A Stroke Pen preset's brush as the tool takes it (its shape kept from `current` where the library lacks it). */
struct DrawPreset;
BrushSettings draw_preset_brush(const DrawPreset &p, const BrushSettings &current);
/* draw.* (ops/draw_ops.cc). */
void draw_operators_register();
/* raster.select_* and the rest that work on the raster selection (ops/raster_select_ops.cc). */
void raster_select_operators_register();
/* raster.transform_*: Transform Pixels (ops/raster_transform_ops.cc). */
void raster_transform_operators_register();
/* Run before an operator: Transform Pixels' box goes (applied) for anything else that changes the document, or a save. */
struct OperatorType;
void raster_transform_apply_before(Context &C, const OperatorType &ot);
/* Whether the layer's pixels may change now (frame 0, unlocked, shown), saying why not in a banner. */
struct Layer;
bool raster_pixels_editable(Context &C, const Layer &layer);
/* raster.warp_*: the Sculpt tool's live warp on a raster layer (ops/raster_warp_ops.cc), and its being applied
 * (the field let go of) before anything else that changes the document, or a save. */
void raster_warp_operators_register();
void raster_warp_apply_before(Context &C, const OperatorType &ot);
struct ToolSettings;
enum class RasterSculptBrush;
const char *raster_sculpt_brush_identifier(RasterSculptBrush brush);
/* Reconstruct, Twirl and Pinch work by Rate, over time, while the pen is down. */
bool raster_sculpt_brush_timed(RasterSculptBrush brush);
/* The way picked in the header for the brush: Twirl counterclockwise, Pinch's Bloat. */
bool raster_sculpt_brush_way(const ToolSettings &ts, RasterSculptBrush brush);
/* A document place in the layer's pixels (data/raster_warp.hh's); returns how many of them a document unit is. */
struct Document;
float raster_warp_layer_pixels(const Document &doc, const Layer &layer, float2 at_doc, float2 &r_pixel);
/* A move of the document's pixels (y down) in a layer's space, and back. */
float2 raster_pixels_to_layer(const Document &doc, uint64_t layer, float2 pixels);
float2 raster_layer_to_pixels(const Document &doc, uint64_t layer, float2 v);
/* -1 where a layer is shown mirrored, so a turn in its own space goes the other way on the canvas; otherwise 1. */
float layer_turn_sign(const Document &doc, uint64_t layer);
/* How far the canvas's own across (or up, with `vertical`) is turned in the layer's space, within a quarter turn either way. */
float layer_canvas_axis(const Document &doc, uint64_t layer, bool vertical);
/* A flip across the canvas's axes in the space of a layer whose own (or whose groups') uneven sizes, turned, or shear make
 * it lean there: `r_map` about 0, no plain flip in any direction. False where one along layer_canvas_axis is it. */
bool layer_canvas_flip_leans(const Document &doc, uint64_t layer, bool vertical, Transform2D &r_map);
/* Whether Transform Pixels' box is being dragged (editors/viewport.cc). */
bool viewport_pixel_gizmo_busy();
/* Convert To: Raster, and Vector by tracing (layer_convert_ops.cc). */
void layer_convert_operators_register();
/* Frame-by-frame layers' operators, fbf.* (frame_ops.cc). */
void frame_operators_register();
/* Whether a raster layer's pixels can be changed here, saying why not. */
bool raster_pixels_editable(Context &C, const Layer &layer);
/* A pick's grid (the pixel size of the mask it makes), a place in the document's pixels (from the frame's top left, y
 * down) in that mask's, and a mode's identifier. */
float raster_pick_pixel_size(const Document &doc, RasterMaskMode mode);
float2 raster_pick_point(const Document &doc, float pixel_size, float2 p);
const char *raster_mode_identifier(RasterMaskMode mode);
/* What the last raster.select_box would select with another box (x, y, width, height) or shape. */
RasterMaskPtr raster_box_preview(const Document &doc, const int box[4], bool circle);
/* How many of a raster layer's pixels `pixels` of the document's (y up) are, whole; and the selection moved by as many
 * of the layer's. */
void raster_move_offset(const Document &doc, const Layer &layer, float2 pixels, int &r_dx, int &r_dy);
RasterMaskPtr raster_selection_moved(const Document &doc, const Layer &layer, int dx, int dy);
/* An eraser's settings (what it takes, how lines go and end) for a stroke of `mode`: the tool's when that is the pen
 * picked, else (swapped to by Ctrl or the pen's other end) that eraser's as it was last left. */
struct EraseSettings;
struct ToolSettings;
EraseSettings draw_erase_settings(const ToolSettings &ts, DrawMode mode);
/* Lines an eraser's To Crossings with All Layers may stop at: every shown drawing's, at `pixel`, in world space. */
struct CutCrossing;
std::vector<CutCrossing> draw_cut_crossings(const Document &doc, float pixel);
/* The drawings an eraser's stroke on `layer` cuts: its own, then every other picked one's. */
std::vector<Layer *> draw_cut_layers(Context &C, Layer &layer);
/* The same by id, and after them the other sides Mirror X cuts with them. */
std::vector<uint64_t> draw_cut_reached(Context &C, Layer &layer);
/* The undo step's name for a stroke of `mode`: Draw, Paint Fill, Erase Line, Erase Fill or Trim Line. */
const char *draw_stroke_undo_name(const ToolSettings &ts, DrawMode mode);
/* Ends a stroke of `ink` on `layer` as `mode` makes it (a line, painted fill, or a cut), with no undo step. False:
 * nothing came of it. */
/* A line is trimmed at the line art as `trim` says, as the Draw tool's options do where it isn't given. */
bool draw_stroke_commit(Context &C, Layer &layer, InkStroke &ink, DrawMode mode,
                        const std::optional<LineArtTrim> &trim = std::nullopt);
/* The areas lines drawn on `layer` are trimmed to now, for showing what will go. Null: none (the option is off, or no Line
 * Art layer closes one). */
std::shared_ptr<const LineArtRegions> draw_line_art_regions(const Context &C, const Layer &layer);
/* A brush's line through `ink`'s samples, as the Draw tool makes it (the Traced engine: the samples through the brush's
 * stabilizer, its points the path's): on `r_drawing`, after `shapes_before` empty shapes, one shape in `style`, as wide
 * as the stroke. `lifted`: as it ends, its end tapered; else as it is still being drawn, to the stabilizer's tail with
 * no end taper yet. False: under two points. */
struct Style;
bool traced_stroke_drawing(const Style &style, const InkStroke &ink, bool lifted, int shapes_before,
                           VectorDrawing &r_drawing);
/* A Stroke Pen stroke still being drawn, as the line it will end as, for the viewport to draw with its brush: a drawing
 * of `shapes_before` empty shapes and then the line (the Draw tool's style, the stroke's width) through the stroke's
 * samples (traced_stroke_drawing, not lifted), so the renderer seeds its dabs as the finished line's. False when the
 * style has no brush from the library (a solid line, drawn as it goes by the tool's own preview). */
bool draw_live_line(const ToolSettings &ts, const InkStroke &ink, int shapes_before, VectorDrawing &r_drawing);
/* A line draw_live_line made whose brush mixes (Smudge, Blend, Carry): the layer's shapes as shown put in its placeholders'
 * place, so it is painted over them as the finished line will be (SceneRenderer::set_drawn_from, the index returned:
 * the line's own shape). -1, left as it was, for any other or when the layer's shown shapes aren't as many. */
int draw_live_mixing(const Document &doc, const Layer &layer, VectorDrawing &line);
/* `layer`'s shapes as shown, what a line being drawn on it is laid on (draw_live_mixing's, kept while the layer, frame and
 * drawing are as they were). */
const VectorDrawing &draw_live_under(const Document &doc, const Layer &layer);
/* Whether the Draw tool's line being drawn on a vector layer is shown by the canvas itself, drawn into its layer in a
 * copy of the document (draw_live_line_shown), rather than alone over the canvas: a blend mode that takes from what is
 * there or goes under it (Erase, Behind, Replace Alpha, Compare Density, Erase by Compare), whose outcome nothing laid
 * over the layer as the canvas shows it can make. */
bool draw_live_on_canvas(const ToolSettings &ts);
/* The document with the line `ink` draws so far (draw_live_line's) added to its editable drawing, as draw_stroke_commit
 * adds the finished line, on a copy of C.document: what the viewport draws while such a line is drawn. Null: no line
 * yet. */
std::unique_ptr<Document> draw_live_line_shown(Context &C, const InkStroke &ink, const LineArtRegions *regions = nullptr);
/* Paints a Stroke Pen stroke on a raster layer as far as it has come (`lifted`: as it ends): a Traced brush through
 * the pen's own samples, any other through the line draw_live_line makes. False if nothing changed. */
struct RasterStroke;
bool raster_paint_live(const ToolSettings &ts, const InkStroke &ink, RasterStroke &stroke, Layer &layer, bool lifted);
/* What a cutting stroke (an eraser or the Trimmer) still being drawn has cut so far: `ink`'s samples cut as
 * draw_stroke_commit cuts them, with no report and no undo step, for showing the cut as it goes (the iPad's live
 * erasing). The caller keeps the drawings as they were and puts them back. False: it cut nothing. */
bool draw_stroke_cut_so_far(Context &C, Layer &layer, InkStroke ink, DrawMode mode);
/* The document as a cutting stroke still being drawn has cut it so far (draw_stroke_cut_so_far on a copy of
 * C.document, on its editable drawing, the cut layers given new revisions and the frame worked out again): what the
 * viewport draws while an eraser drags, the document itself left as it was until the pen lifts. Null: it cut
 * nothing. */
std::unique_ptr<Document> draw_stroke_cut_shown(Context &C, const InkStroke &ink, DrawMode mode);
/* The document with what the Fill Pen has painted so far, on a copy, joined to the fills there as it will be: `ink` as if
 * the pen lifted now, so lifting it changes nothing. */
struct FillShown {
  /* Null: nothing painted yet. */
  std::unique_ptr<Document> doc;
  /* The layers painted in it, put back from the document before the next painting rather than copying all of it again
   * (never in Edit Frame 0, whose copy is moved whole). */
  std::vector<uint64_t> painted;
  bool again = false;
};
/* Paints `shown` anew. Whoever keeps it lets go of it when the document changes. */
void draw_fill_shown_update(Context &C, const InkStroke &ink, FillShown &shown);
/* The same for draw.stroke's `samples` (as it reads them, at `pixel`) with the Draw tool's pen as it is, `erase` as
 * its erase=1: what the viewport shows of that stroke just before it lifts. */
std::unique_ptr<Document> draw_stroke_shown(Context &C, const std::string &samples, float pixel, bool erase);
/* What the Draw tool's lines are made from but the pen's samples (its brush synced first), as the iPad's page is sent
 * it (io/stroke_json.hh) and the Stroke Pen's lines are made with. */
struct StrokeSetup;
StrokeSetup draw_stroke_setup(ToolSettings &ts, const Document &doc);
/* Picks pen `p` in `ts`, as draw.preset_load (the pen left keeps its changes for when it is picked again). */
void draw_preset_apply(ToolSettings &ts, const DrawPreset &p);
/* The Draw tool's line brush was drawn with: first in the brush button's Recently Used. */
void draw_brush_used(ToolSettings &ts);
/* Makes `mode` the Draw tool's kind of pen, with the preset it last used. */
void draw_mode_set(ToolSettings &ts, DrawMode mode);
/* The Draw tool as it starts: on the Stroke Pen's first pen with its brush, size and opacity (the tool stays). */
void draw_tool_start(ToolSettings &ts);
/* annotation.* and guide.* (ops/annotation_ops.cc). */
void annotation_operators_register();
/* Where Ctrl puts handle `point` of guide `guide` (an index into the document's guides, or -1 for a
 * guide being made) dragged to `p` (document space): the nearest point of the drawing or another guide's
 * handle within `radius`, else the nearest point on another guide's straight line within it, else (for
 * a two-handle guide) the line's turn in 15 degree steps. `r_snapped`: whether it moved. */
float2 guide_snap(const Document &doc, int guide, int point, float2 p, float radius, bool *r_snapped);

/* A layer named by its id ("12") or its name. */
Layer *layer_by_name_or_id(Document &doc, const std::string &text);
/* "Subtract head", "Add head, Subtract outside neck": a card's steps, for menus and undo steps. */
std::string mask_label(const Document &doc, const LayerMask &mask);
/* Global masking areas, as shared materials: every step with the number. */
struct MaskAreaName {
  uint64_t id = 0;
  std::string name;
};
std::vector<MaskAreaName> mask_areas(const Document &doc);
int mask_area_users(const Document &doc, uint64_t global);
/* The first step of a global area, and how many have it; its shape from `source` to every other step with its number. */
const MaskStep *mask_area_find(const Document &doc, uint64_t global, int *r_users = nullptr);
void mask_area_sync(Document &doc, const MaskStep &source);
/* A layer's mask cards in words, as the Masking tab's header shows them ("Shows: inside head, minus
 * mouth; lines: everything but ear, lines ending at the edge"). */
std::string mask_summary(const Document &doc, const Layer &layer);
/* Each card's part of the summary, one per layer_mask_cards (empty for a card that's off). */
std::vector<std::string> mask_row_phrases(const Document &doc, const Layer &layer);

/* The bone layer rigging works on: the active layer if it is one, else the bone layer it is in. */
Layer *active_armature(Context &C);
/* The outermost bone layer around a bone layer, or itself: Move to Bone Group never takes bones out of it. */
const Layer *armature_root(const Document &doc, const Layer &armature);
/* Carries a drawing by `to`: its points, handles and their keys (a piece moved into another layer). */
struct VectorDrawing;
void piece_transform(VectorDrawing &piece, const Transform2D &to);
/* Adds a bone running from `head` to `tail` (bone layer space, setup pose) under `parent` (0 for
 * a root), selects it and makes it active. */
struct Bone;
Bone *armature_add_bone(Layer &armature, const std::string &name, float2 head, float2 tail, uint64_t parent);

/* The layers keying works on: the active layer and those picked in the Layers editor. */
std::vector<Layer *> keyed_layers(Context &C);
/* What the timeline shows: keyed_layers, plus the animated layers inside a selected bone layer
 * and the document's Simulation settings when keyed. */
std::vector<Layer *> timeline_shown_layers(Context &C);
/* What the timeline edits keys of: those, plus the layers of pinned channels (listed under
 * Pinned whatever is picked). */
std::vector<Layer *> timeline_layers(Context &C);
/* Keys picked in rows a search or filter leaves out of the timeline are let go of: Delete and G would take what doesn't show. */
void timeline_hidden_keys_let_go(Context &C);
/* The interpolation settings an operator's arguments name (interp=, ease=, hold=... as anim.keys_interpolation_set
 * takes them), over `s`: only those given change. False (and a report) for an unknown mode or strength. */
bool interp_args_apply(Context &C, struct KeySettings &s, std::string *r_what);
/* "Time Together: re-timed N channels with it" in the Info editor, when any were. */
void keys_moved_report(int followed);
/* The layers with pinned channels, flat order (kept between frames until the next change). */
const std::vector<uint64_t> &timeline_pinned_layer_ids(Context &C);

/* Gives the selected shapes on every edited layer these brush settings. Returns how many shapes
 * changed (no undo step: the caller pushes one). */
int shapes_set_brush(Context &C, const BrushSettings &brush);
/* The brush of the shape the Material panel shows (the active shape while selected, else the topmost
 * selected). False when no shape is selected. */
bool shown_shape_brush(Context &C, BrushSettings *r_brush);
Shape *shown_shape(Context &C);
/* What changed from `before` to `after` (one field, typically), given to every selected shape;
 * their other settings stay. With `whole_colors` a Layer Color picked is given whole, not by the parts of it that changed.
 * Returns how many changed. */
int shapes_change_brush(Context &C, const BrushSettings &before, const BrushSettings &after, bool whole_colors = false);

/* Whether `layer` is locked, saying so in a warning: what changes its artwork from elsewhere (a paste, a push) stops there. */
bool layer_locked_refused(const Layer &layer);
/* `layer` if it is locked, else the first locked layer inside it: what makes a layer's contents anew stops at either. Null: none. */
const Layer *layer_locked_in(const Layer &layer);
/* "2 locked layers were left as they were", for what changed the others picked. */
std::string layers_locked_left_text(size_t count);
/* The active layer's drawing if it can be edited: a vector layer that is not locked (a reference's
 * looks, and its points with Edit Points on). Null otherwise. */
VectorDrawing *editable_drawing(Context &C, Layer **r_layer = nullptr);

/* The layers point editing works on: the active layer when it is editable, then every other
 * visible editable layer picked in the Layers editor (Ctrl or Shift click). Selecting, G R S E,
 * delete and the other point operators act on all of them at once; drawing tools still draw on
 * the active layer. */
std::vector<Layer *> editable_layers(Context &C);
/* With a bone layer worked in, the drawings edited with its bones that have points or handles picked (Layers editor
 * order). */
std::vector<Layer *> drawings_points_picked(Document &doc);
/* What a bone layer's Bone tab shows as Drawing: those drawings, the one clicked last first (Document::picked_drawing)
 * while it has points picked, bones picked beside them or not; else only while none of its family's bones are picked. */
std::vector<Layer *> bone_tab_drawings(Document &doc);
/* The selected points' mean width (radius) or opacity over `layers` (-1 with none picked), and giving them a new mean:
 * widths scaled by as much (all set to it where the mean is 0), opacities each moved by as much. False when nothing
 * changed. Properties' Selected Points and mesh.points_mean_set. */
float points_mean(const std::vector<Layer *> &layers, bool width);
bool points_mean_set(const std::vector<Layer *> &layers, bool width, float value);
/* What the Layer tab's Bone Group panel edits: the active layer when it is a drawing inside a bone layer (none
 * otherwise: no panel), then every other drawing inside a bone layer picked in the Layers editor. */
std::vector<Layer *> layer_tab_bone_group_drawings(Document &doc);
/* Whether the viewports show motion paths: the document's Motion Paths on, or the Motion Path tool, which shows them
 * while it is the tool and leaves Motion Paths as it was. */
bool motion_paths_shown(const Context &C);
/* The motion paths shown now (anim/motion_path.hh), with the Motion Path tool's Edit Layer: what the tool, its
 * operators and the timeline work on. One, the active path (motion_path_active), unless Show All Paths is on. */
std::vector<struct MotionPathTarget> motion_path_targets(Context &C);
/* Every path traced now, shown or not: what the active path is chosen from. */
std::vector<struct MotionPathTarget> motion_path_targets_all(Context &C);
/* The active path among `all` (motion_path_targets_all): the one chosen while the active layer and bone stay as then,
 * else the active bone's tip (a pin's head), else the active layer's first, else the first. False with none. */
bool motion_path_active(Context &C, const std::vector<struct MotionPathTarget> &all, struct MotionPathTarget &r_active);
/* Makes `target` the active path (remembering the active layer and bone it was chosen with). */
void motion_path_active_choose(Context &C, const struct MotionPathTarget &target);
/* The arguments naming `target` to the motion path operators (layer=, bone=, head=, point=, drawing=, channel=). */
std::map<std::string, std::string> motion_path_target_args(const struct Document &doc, const struct MotionPathTarget &target);
/* The path a timeline row of `layer`'s channel `path` (bones["arm"].angle, points[3].position) traces, when traced
 * now: a bone's position row its head's, its other rows its tip's. */
bool motion_path_of_channel(Context &C, const struct Layer &layer, const std::string &path, struct MotionPathTarget &r_target);
/* Tells Own Motion (motion_path_own_motion) whether the Motion Path tool is on. */
void motion_path_tool_sync(Context &C);
std::vector<struct MotionPathTarget> motion_path_timing_targets(Context &C);
/* What a selected key picks a stretch on: the timing targets, Edit Layer choosing between the layers' own and their
 * bones' and points' (as the key header's stretch at the playhead). */
std::vector<struct MotionPathTarget> motion_path_key_pick_targets(Context &C);
/* The dots picked that are on a path shown (WindowManager::path_channels' aren't): what the viewport works on. */
std::vector<std::pair<struct MotionPathTarget, int>> motion_path_dots_on_paths(const struct WindowManager &wm);
/* The selected stretch with the Motion Path tool (motion_path_picked_stretches of what is picked now), and which of
 * them the Path Timing panel shows: the one last picked on, else the last; -1 with nothing picked. */
struct MotionPathPicks {
  std::vector<struct MotionPathPickedStretch> stretches;
  int spans = 0;
  int shown = -1;
};
MotionPathPicks motion_path_picks(Context &C);
/* Whose paths have something picked with the Motion Path tool (a key, dot or handle of a picked stretch): their layers,
 * their bones (layer and bone id) and the layers whose points' or drawing's are. The timeline's Only Selected shows
 * them as picked. */
struct MotionPathPickedOwners {
  std::set<uint64_t> layers;
  std::set<std::pair<uint64_t, uint64_t>> bones;
  std::set<uint64_t> drawings;
};
MotionPathPickedOwners motion_path_picked_owners(Context &C);
/* Picks what is on `frame` of each of `targets` (its key, else its dot between keys; `extend`: added to what is
 * picked, else instead of it) and goes to that frame. Not an undo step. Whether anything was picked. */
bool motion_path_pick_at(Context &C, const std::vector<struct MotionPathTarget> &targets, int frame, bool extend);
/* The stretch the Path Timing panel shows: the picks' shown one, else (nothing picked) as motion_path_timing_stretch.
 * `r_picks` gets the picks. False when nothing traced moves. */
bool motion_path_timing_shown(Context &C, struct MotionPathTarget &r_target, struct MotionPathStretch &r_stretch,
                              MotionPathPicks *r_picks = nullptr);
std::vector<Layer *> document_editable_layers(Document &doc);
/* While on, document_editable_layers leaves out the drawings of a fix being edited on a frame it blends nothing on
 * (bone_fix_points_locked); off, to ask whether that alone stops an operator. */
void editable_layers_fix_lock(bool on);
/* What the weight tools work on, so only one bone layer's bones are ever in play: the active drawing alone, whatever
 * else is picked; or on an active bone layer, or group with Edit Descendants, the drawings inside it that go by those
 * bones. A bone layer inside has its own, and a Parent Bone moves what has one as a whole, so those stay out, and
 * nothing under a Parent Bone is weighed at all. The weight tools' editable_layers. */
std::vector<Layer *> document_weight_layers(Document &doc);
/* Their ids, for KeyFilter::point_layers: the points whose selection counts now. */
std::shared_ptr<const std::set<uint64_t>> editable_layer_ids(Document &doc);
/* The channels the timeline's Summary shows and acts on: with its filters on, those of the rows they keep; null while
 * they keep every row (all of them). Defined with the timeline (editors/timeline.cc). */
std::shared_ptr<const std::set<const void *>> timeline_summary_channels(
    Context &C, std::shared_ptr<const std::set<uint64_t>> *r_pins_of = nullptr);
/* Whether the timeline lists `bone`'s keys with Only Selected: it is picked, or picked on its path. */
bool timeline_bone_listed(const Layer &layer, const Bone &bone);

/* For an operator flagged OPTYPE_MIRROR while X mirror editing is on: the selected points' mirror
 * images are selected too, in the same layer (across its axis) or in a sided layer's partner (Ear_R
 * for Ear_L, picked for the run so it is edited too), so the operator does the same on both sides.
 * What a partner that isn't being edited still has picked itself is set aside for the run, so only the images are acted
 * on. _end deselects what was added and puts the partners' picking back. */
struct MirrorSelection {
  /* By layer id: the point ids selected only for the run. */
  std::map<uint64_t, std::vector<uint64_t>> added;
  /* By layer id: a partner's own picks. A curve's point by its point's id and which of the places on that point it is
   * (`nth`), as curves have no ids. */
  struct CurvePick {
    uint64_t point = 0;
    int nth = 0;
    bool in = false, out = false, edge_off = false;
  };
  struct OwnPicks {
    std::vector<uint64_t> points;
    std::vector<CurvePick> curve_points;
    uint64_t active_point = 0;
  };
  std::map<uint64_t, OwnPicks> aside;
  std::vector<uint64_t> picked;
};
MirrorSelection mirror_selection_begin(Context &C);
void mirror_selection_end(Context &C, const MirrorSelection &mirror);

/* In Shape mode, selects every point of the shapes that already have a selected point, so each
 * shape moves whole; in Shape Group mode with every shape of its tree. Does nothing in Point and Edge mode. */
void drawing_expand_selection_by_mode(Context &C, VectorDrawing &drawing);

}  // namespace oanim
