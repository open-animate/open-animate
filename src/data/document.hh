#pragma once

/* The document: everything that is saved in a .oanim file.
 *
 * Bones arrive in milestone 4. Keep this a plain copyable value: undo snapshots copy it. */

#include <cstdint>
#include <functional>
#include <map>
#include <string>
#include <vector>

#include "data/annotations.hh"
#include "data/driver.hh"
#include "data/gizmo_boxes.hh"
#include "data/layer.hh"
#include "data/material.hh"
#include "data/raster_mask.hh"
#include "data/screen.hh"
#include "data/view_settings.hh"
#include "rna/rna.hh"

namespace oanim {

struct PixelTransform;
struct RasterWarp;

/* A text block: scripts and notes saved with the document. */
struct Text {
  std::string name;
  std::string body;
  /* File the text was opened from or saved to; empty for a text that only lives in the document. */
  std::string filepath;
  bool operator==(const Text &) const = default;
};

/* How playback keeps time: every frame drawn even if that plays slower than the
 * frame rate, frames skipped to keep the true speed, or kept to the sound (which drops frames the
 * same way until the document has sound). Ordered as the RNA items. */
enum class PlaybackSync { EveryFrame, FrameDropping, Audio };
/* The auto-keying modes: Add & Replace keys whatever changes (adding keys where there are none),
 * Replace only overwrites keys already on the frame. */
enum class AutoKeyMode { AddReplace, Replace };
/* What Render Animation saves: a video with sound, or a PNG per frame. */
enum class RenderFormat { Mp4, Png };
/* Onion skins step back and forward by keys (of the layers being edited) or by frames. */
enum class OnionMode { Keyframes, Frames };
/* Onion skins as faded pictures of the drawings, tinted, behind what is edited, or as wires over it. */
enum class OnionStyle { Faded, Wireframe };
/* What a motion path is drawn relative to: as it is, as the camera sees it, or as a parent layer (or a bone of it)
 * sees it, so that thing stands still. */
enum class PathRelative { World, Camera, Parent };
/* What colours a motion path's dots: how far through its stretch's time each is (only the stretch being worked on,
 * or every stretch), how fast it goes, or the path's own colour. */
enum class PathDotColors { TimingCurrent, TimingAll, Speed, Path };

/* Something a motion path traces (anim/motion_path.hh): a bone's tip (or head) when `bone` is set, a point when
 * `point` is, else the layer's origin. Kept in Document::path_targets once it is pinned or given its own colour
 * or end, so the path is drawn that way whenever it shows. */
struct MotionPathTarget {
  uint64_t layer = 0;
  uint64_t bone = 0;
  uint64_t point = 0;
  bool head = false;
  /* A Key Whole Drawing layer's drawing as a whole: no path, only its timing (the timeline's timing chart and Path
   * Timing graph), on all its points' channels at once. */
  bool drawing = false;
  /* With `bone`: the point of that bone's IK End (BoneConstraint::path_keys), not the bone itself. */
  bool ik = false;
  /* One channel of the layer by its path ("opacity", 'bones["arm"].angle'; `bone` and `point` 0): no path, only its
   * timing (a stretch picked in its timeline row, for the Path Timing graph). */
  std::string channel;
  bool pinned = false;
  bool has_color = false;
  Color color;
  bool operator==(const MotionPathTarget &) const = default;
  bool same(const MotionPathTarget &o) const
  {
    /* A bone's head and its tip are two paths. */
    return layer == o.layer && bone == o.bone && point == o.point && head == o.head && drawing == o.drawing &&
           ik == o.ik && channel == o.channel;
  }
};

/* One handle of a position key on a path (the Motion Path tool's Edit): `out` the one toward the next key; or a
 * control point. */
struct MotionPathHandlePick {
  MotionPathTarget target;
  int frame = 0;
  bool out = false;
  /* A control point instead (>= 0): which of the stretch ending on `frame` (Key::path_controls). */
  int control = -1;
  /* With a control point: 0 the point itself, 1 its in handle (toward the key before), 2 its out handle. */
  int control_handle = 0;
  bool operator==(const MotionPathHandlePick &o) const
  {
    return target.same(o.target) && frame == o.frame && control == o.control &&
           (control >= 0 ? control_handle == o.control_handle : out == o.out);
  }
};

/* Switches linked by name (anim/switch.hh): one set of keys for the group, on its lead member's Switch
 * channel, holding entries of `names` (their ids; 0 none, -1 Rig) rather than layer ids; each member
 * shows its child answering to the entry's name (its name, or one of its aliases). */
struct SwitchLinkName {
  uint64_t id = 0;
  std::string name;
  bool operator==(const SwitchLinkName &) const = default;
};
/* A pose kept in the file (the Asset Shelf's Poses, ops/pose_library.cc): Copy Pose's record of the bones and points
 * selected when it was saved (each value's change from the setup pose, by bone name and point id), under a name and a
 * collection. It shows on the shelf while anything in its collection is selected. */
struct PoseAsset {
  uint64_t id = 0;
  std::string name;
  /* The document's collection it is filed under (0, or one deleted since: none). */
  uint64_t collection = 0;
  /* Copy Pose's JSON, as text. */
  std::string pose;
  /* Frame to Selected: the points its thumbnail is framed on ([layer id, point id]), wherever the pose puts them, so it
   * goes and scales with them; empty: framed on what it moves. */
  std::vector<std::pair<uint64_t, uint64_t>> frame_points;
  bool operator==(const PoseAsset &) const = default;
};

/* What a Joint Patch's crease is: the front piece's line where its overlap on the setup frame ended, growing as the piece
 * turns (WhenBent), running on from the corners between the two (Always), or what of it is outside a shape drawn for it,
 * the two joined only inside that (Shape). */
enum class JointCrease : uint8_t { WhenBent, Always, Shape };

/* Two vector layers drawn as one shape where they overlap (anim/joint_patch.hh). One patch on both: which is in front is
 * by the order they are drawn in. Its Length and Side, which can be keyed, are layer `a`'s (Layer::joint_settings). */
struct JointPatch {
  uint64_t id = 0;
  uint64_t a = 0, b = 0;
  JointCrease crease = JointCrease::WhenBent;
  /* The layer that is its shape (Layer::patch_shape), 0 for none; kept while another crease is picked. */
  uint64_t shape = 0;
  /* Its end cut straight, rather than by the front piece's brush (its taper, or round). */
  bool flat = false;
  /* On in the viewport, and in renders. */
  bool enabled = true;
  bool render = true;
  /* Shown open in the Masking tab. */
  bool show_expanded = true;
  bool operator==(const JointPatch &) const = default;
};

struct SwitchLink {
  uint64_t id = 0;
  /* The member whose Switch channel holds the group's keys. */
  uint64_t lead = 0;
  std::vector<SwitchLinkName> names;
  uint64_t next_name = 1;
  bool operator==(const SwitchLink &) const = default;
};

/* What the timeline's rows show (Document::timeline_show) and the kinds of channel it filters by
 * (Document::timeline_kinds). */
enum TimelineShow : int { TIMELINE_SHOW_ANIMATED = 0, TIMELINE_SHOW_CHANGED = 1, TIMELINE_SHOW_ALL = 2 };
enum TimelineKind : uint32_t {
  TIMELINE_KIND_TRANSFORM = 1 << 0, /* a layer's (or the camera's) position, rotation, scale, shear */
  TIMELINE_KIND_BONES = 1 << 1,
  TIMELINE_KIND_POINTS = 1 << 2, /* a drawing's points (Drawing, Points) */
  TIMELINE_KIND_OPACITY = 1 << 3,
  TIMELINE_KIND_SWITCH = 1 << 4,
  TIMELINE_KIND_MEDIA = 1 << 5, /* a Media layer's clips */
  TIMELINE_KIND_OTHER = 1 << 6, /* visibility, draw order, masks, Simulation, the rest */
  TIMELINE_KIND_ALL = 0x7f,
};

/* The active layer shown for editing though the switches it is in show another child (switches_resolve in
 * anim/switch.hh): since which frame, and whether it still is (going to another frame ends it). Each copy of the
 * document has its own, so frames worked out on copies don't end it here. Not saved, and no change of the document's. */
struct HiddenChildEdited {
  uint64_t layer = 0;
  int frame = 0;
  bool on = false;
  /* The document goes to `to` itself, not the user: shown there as it was. */
  void carry(int to)
  {
    if (on) {
      frame = to;
    }
  }
  bool operator==(const HiddenChildEdited &) const { return true; }
};

struct Document {
  /* The viewports' overlays (kept as they are through undo). */
  ViewportOverlays overlays;
  ViewportShading shading;
  /* The viewport's zoom and pan as last left (kept through undo too), and a number that changes when
   * a file brings its own, so the viewports take it. */
  ViewportView view;
  uint64_t view_serial = 0;
  /* Snap (the viewport header's magnet) as saved with the file: the switch itself is the tool settings', copied in when a
   * file opens and out when it is written. */
  bool snap = false, snap_points = true;
  /* The workspaces, as saved with the file: here only while it is read or written (they are the window manager's,
   * WindowManager::screen). */
  Screen screen;
  /* Which panels and folding rows are open, by "<editor>/<panel>" ("Properties/Transform",
   * "Timeline/<row>"), where one differs from its default: saved with the project, kept through
   * undo (see ui_fold_state). */
  std::map<std::string, bool> ui_open;
  /* The Properties panels' order where one was dragged, by tab ("Properties/Shape": the panels'
   * names, top first; see ui_boxes_begin). Saved with the project, as the folds are. */
  std::map<std::string, std::vector<std::string>> ui_panel_order;
  std::string name = "Untitled";
  int frame_start = 1;
  int frame_end = 250;
  /* Preview Range (the stopwatch before Start and End): a range of its own that playback, looping and the jumps to
   * Start and End keep to while on, leaving the real range for export. 0 and 0 before it is first set (turning it on
   * takes the real range then). Saved with the project. */
  bool use_preview_range = false;
  int frame_preview_start = 0;
  int frame_preview_end = 0;
  /* New documents open on the setup frame. FRAME_POSE: posing on frame 0 (anim/edit_pose.hh), a frame like any other but
   * shown as 0. */
  int frame_current = 0;
  /* Edit Frame 0: edits on another frame change frame 0's artwork (Edit Drawing with a frame-by-frame layer active: the
   * drawing shown). The mode lasts while the frame and the active layer are these, and Edit Drawing is or isn't what the
   * layer starts in (one made frame-by-frame meanwhile). Not saved nor undone. */
  bool edit_frame_zero = false;
  int edit_mode_frame = 0;
  uint64_t edit_mode_layer = 0;
  bool edit_mode_drawing = false;
  /* A copy with frame 0's pose made to be shown while these layers are edited at rest (document_rest_shown): they show
   * as in `rest_from`, the document itself. What reads them (a deform's cage) reads them posed. Null: no such copy. */
  const Document *rest_from = nullptr;
  std::vector<uint64_t> rest_layers;
  bool rests(uint64_t layer) const
  {
    return rest_from && std::find(rest_layers.begin(), rest_layers.end(), layer) != rest_layers.end();
  }
  /* While Edit Frame 0 works on the drawings as they show on another frame (anim/edit_frame_zero.hh): the document there,
   * whose layers' places these have. Null: no such edit under way. */
  const Document *placed_from = nullptr;
  /* Springs swing nothing meanwhile: every bone where its keys put it (what is measured to be put back must not be the
   * swing, which goes by the rest and the keys). */
  bool springs_still = false;
  /* Meanwhile frame-by-frame layers keep the drawing they show, whatever the frame. */
  bool frames_held = false;
  /* The frame the plain values (layer transforms, point positions) were last evaluated at;
   * FRAME_NONE before the first evaluation. Not saved. */
  int evaluated_frame = FRAME_NONE;
  HiddenChildEdited child_edited;
  /* Whether they were as Stepped Preview shows them (stepped_preview in anim/channel.hh). */
  bool evaluated_stepped = false;
  /* Edits at frames other than 0 add keys (the record button, on by default), as `auto_key_mode`
   * says (its dropdown). Auto-Freeze Keys: a channel keyed by an edit first gets a key at its layer's poses
   * either side, holding what it showed there (hold_poses_around in animation.cc). On for new files; a file saved
   * without it opens with it off. */
  bool auto_key = true;
  AutoKeyMode auto_key_mode = AutoKeyMode::AddReplace;
  bool auto_freeze_keys = true;
  /* Time Together (the timeline's chain toggle): changing the timing of keys changes it the same way on the linked
   * channels, those of the selected layers and bones keyed on the same frames at both ends of the stretch edited
   * (time_together_* in anim/animation.hh). */
  bool time_together = false;
  /* The timeline's Only Selected (its arrow, on for new documents): rows for the picked layers, the animated
   * layers inside them and, of a bone layer with bones picked, only those bones; off: every animated layer.
   * Lock (its padlock) keeps the layers shown when it was turned on, `timeline_locked`, whatever is picked. */
  bool timeline_only_selected = true;
  bool timeline_lock = false;
  std::vector<uint64_t> timeline_locked;
  /* The timeline's filters: which channels get rows (Animated: those with keys; Changed: those whose keys don't
   * all hold one value; All: every channel, keys or not), the kinds shown (TIMELINE_KIND_* bits) and a name to
   * look for (fuzzy: its letters in order). */
  int timeline_show = 0;
  uint32_t timeline_kinds = 0x7f;
  std::string timeline_search;
  /* Onion skins (the timeline's toggle beside the record button, and its popover): the drawings being
   * edited as they are on frames before and after this one, in a colour per side, fading with
   * distance. Never rendered. `onion_step` is for Frames: every so many frames. Faded: `onion_tint` is how far a
   * ghost's own colours go to its side's (0-1), `onion_opacity` how strong the nearest ones are. */
  bool onion_skin = false;
  OnionStyle onion_style = OnionStyle::Faded;
  float onion_tint = 0.5f;
  float onion_opacity = 0.5f;
  OnionMode onion_mode = OnionMode::Keyframes;
  int onion_before = 2;
  int onion_after = 0;
  int onion_step = 1;
  bool onion_fade = true;
  bool onion_all_layers = false;
  Color onion_color_before = {0.88f, 0.29f, 0.25f, 1.0f};
  Color onion_color_after = {0.25f, 0.72f, 0.36f, 1.0f};
  /* Motion paths (the onion popover's Motion Paths, anim/motion_path.hh): where the selected bones' tips, points or
   * layers go, a dot per frame from `path_before` keys back to `path_after` keys ahead (or the whole range with
   * `path_all`), a dot every `path_step` frames, red where fast and blue where still. Never rendered. */
  bool motion_paths = false;
  int path_before = 1;
  int path_after = 1;
  bool path_all = false;
  int path_step = 1;
  bool path_lines = true;
  /* Every path traced drawn at once; off (the default), only the active one (motion_path_active). */
  bool path_show_all = false;
  PathDotColors path_dot_colors = PathDotColors::TimingCurrent;
  PathRelative path_relative = PathRelative::World;
  uint64_t path_relative_layer = 0;
  uint64_t path_relative_bone = 0;
  /* Own Motion (the Motion Path tool's header): in the tool, every path is worked out with everything else that moves
   * it (the bones a point hangs from, parent bones, its layer, the groups above, its own constraints) held as on the
   * frame shown, so it shows and edits only its own motion, picked or not. */
  bool path_own_motion = true;
  std::vector<MotionPathTarget> path_targets;
  /* The timeline's Playback popover. The audio ones are kept for when the
   * document has sound: playing it with the animation, and short bits of it while scrubbing. */
  PlaybackSync sync = PlaybackSync::FrameDropping;
  bool play_audio = true;
  bool audio_scrub = false;
  float fps = 24.0f;
  int width = 1920;
  int height = 1080;
  /* Width and height linked (the button between them): changing one changes the other, keeping
   * `resolution_aspect` (width / height when they were linked). */
  bool resolution_linked = false;
  float resolution_aspect = 16.0f / 9.0f;
  Color background = {0.92f, 0.92f, 0.92f, 1.0f};
  /* Renders and exports leave the background out, clear where nothing is drawn. Viewports still show it. */
  bool render_transparent = false;
  RenderFormat render_format = RenderFormat::Mp4;
  bool render_sound = true;
  /* How renders look, kept with the document so it renders the same anywhere. Stroke resolution: how many straight
   * pieces draw each curve segment (lower is faster, higher smoother). Anti-aliasing samples per pixel (1, 2, 4, 8 or
   * 16): more smooth edges better and use more GPU memory. The viewport's are this computer's, in the preferences
   * (Preferences::viewport_quality, viewport_samples). */
  int render_quality = 32;
  int render_samples = 16;
  /* The action being edited. Empty means the mainline. Set it
   * with document_set_action: switching swaps the action's keys in. */
  std::string action;
  /* The bone layer the action being edited belongs to. */
  uint64_t action_layer = 0;
  /* Runtime: some plain value has an action bone action's amount added (see Channel::from_action_bones). */
  bool action_bones_applied = false;
  /* Bone dynamics for the whole document: gravity and wind push every dynamic bone (by
   * its weight; the wind pushes them all the same); simulating starts at `simulation_start`. */
  float gravity = 0.0f;
  float wind = 0.0f;
  /* Radians: the way the wind blows (0: to the right). */
  float wind_direction = 0.0f;
  /* The wind isn't steady: gusts make it stronger and weaker and waver its
   * direction (0: steady, 0.5: between half and one and a half times as strong), coming about
   * every two seconds at a gust speed of 1 and sweeping across the drawing; turbulence is a small,
   * fast flutter on top, along the wind and across it. */
  float wind_gusts = 0.0f;
  float wind_gust_speed = 1.0f;
  float wind_turbulence = 0.0f;
  int simulation_start = 1;
  /* Keys for gravity and the wind: they are animatable, kept as channels on a layer that isn't in
   * the tree (SIMULATION_LAYER_ID, "Simulation"), so the timeline and key tools handle them as
   * any layer's; animation copies them into the fields above for each frame shown. */
  Layer simulation;
  /* The camera (data/camera.hh): a layer outside the tree too (CAMERA_LAYER_ID), for its keys. Its
   * `selected` flag is the camera picked (in the Layers editor, or by its frame in the viewport):
   * the viewport then looks through it, and moving and zooming the view move and zoom it. */
  Layer camera;
  /* How dark the canvas outside the camera's frame is in the viewport, 0 to 1 (the
   * passepartout). */
  float camera_passepartout = 0.6f;
  /* Brush presets made in this project, saved with it (assets/brush_presets.hh). */
  std::vector<BrushPreset> brush_presets;
  /* The project's groups of brush presets, in the brush panel's order: every preset's group, and empty ones made
   * with New group. */
  std::vector<std::string> brush_groups;
  /* Values worked out from other values every frame (data/driver.hh, anim/drivers.hh). */
  std::vector<Driver> drivers;
  /* Switches linked by name (anim/switch.hh): a Mouth in each view of a Heads switch showing the same
   * mouth. */
  std::vector<SwitchLink> switch_links;
  uint64_t next_switch_link = 1;
  /* Layers joined into one shape where they overlap, in the order they were made. */
  std::vector<JointPatch> joint_patches;
  uint64_t next_joint_patch = 1;
  /* Poses saved in this file, in the order the shelf shows them (PoseAsset). */
  std::vector<PoseAsset> poses;
  uint64_t next_pose_id = 1;
  /* Shared looks for shapes (data/material.hh), in the order they were made. */
  std::vector<Material> materials;
  uint64_t next_material_id = 1;
  /* Text blocks for the text editor. Typing in them is not part of the undo history. */
  std::vector<Text> texts;
  /* Notes and drawing guides over the drawing (data/annotations.hh), and the picked guide (-1: none). */
  std::vector<AnnotationStroke> annotations;
  std::vector<DrawingGuide> guides;
  int active_guide = -1;
  GuideSettings guide_settings;

  /* The active shape (the active element): the shape last clicked, in the viewport or the
   * Shape tab's list, by its layer and its id. The Shape and Material panels show it while it's
   * selected (otherwise the topmost selected shape). */
  uint64_t active_shape_layer = 0;
  uint64_t active_shape = 0;
  /* Not saved: the drawing whose point or handle was clicked last, since a bone was (a bone's click clears it): with a
   * bone layer worked in, its Bone tab is Drawing, that drawing's, while it has points picked, bones picked beside them
   * or not (bone_tab_drawings). */
  uint64_t picked_drawing = 0;
  /* Not saved: the raster selection (data/raster_mask.hh), the whole document's; none: nothing selected. */
  RasterMaskPtr raster_selection;
  /* Not saved: Transform Pixels' box while it is up (data/pixel_transform.hh); the layer's pixels are already where it
   * has them, so a save or an apply keeps them so. */
  std::shared_ptr<const PixelTransform> pixel_transform;
  /* Not saved: the Sculpt tool's live warp on a raster layer (data/raster_warp.hh); the layer's pixels already show
   * it, the field kept to work from until it is applied. */
  std::shared_ptr<const RasterWarp> raster_warp;
  /* Not saved: the Transform tools' boxes, their pivots and turns (data/gizmo_boxes.hh). */
  GizmoBoxes gizmo_boxes;
  /* Top-level layers, top of the stack first. */
  std::vector<Layer> layers;
  uint64_t active_layer = 0;
  /* The active layer deselected in the Layers editor (Deselect All Layers, Alt A; a click on its empty space;
   * Ctrl click on the only picked one): it stays active, for editing and keys, but isn't picked, so the
   * timeline's Only Selected shows nothing of it. A click on a layer picks it again. */
  uint64_t active_unpicked = 0;
  uint64_t next_layer_id = 1;
  /* Collections: named tags any bone or layer can carry, shared by the whole document (a bone layer's
   * Collections panel lists those it works with). */
  std::vector<Collection> collections;
  uint64_t next_collection_id = 1;
  /* Changes whenever layers may have been added, removed or moved (see Revision). */
  Revision tree_revision;

  /* Field by field (undo steps share settings that are the same). */
  bool operator==(const Document &) const = default;

  static const rna::StructRNA &rna();
};


/* Revisions (see Revision): a new one, never given before; one for a layer (it may have changed); one for
 * every layer, the Simulation and the camera and the layer tree (anything may have changed). */
uint64_t revision_next();
/* The newest revision given (none given since a look: no layer changed that anyone said). */
uint64_t revision_latest();
void layer_touch(Layer &layer);
void document_touch_all(Document &doc);
/* Puts `before` (a copy taken at the start of a drag or a modal G, R, S) back as `doc`, as its cancel does: the layers
 * changed since then (their revisions differ, or they came or went) get new revisions, so what was drawn of them
 * meanwhile is drawn again. Moved in whole, their old revisions would come back with the global newest unchanged, and
 * a view would go on showing the cancelled change (it redraws when revision_latest moves on). */
void document_restore(Document &doc, Document &&before);

Text *document_text_find(Document &doc, const std::string &name);
/* "Text", then "Text.001", "Text.002", ... so every name is unique. */
std::string document_text_unique_name(const Document &doc, const std::string &base);
/* Adds a text with a unique name based on `name` and returns it. */
Text &document_text_add(Document &doc, const std::string &name, const std::string &body = "");

/* ---------------------------------------------------------------------------------
 * Layers
 */

/* The id of Document::simulation; layer_find finds it too. */
inline constexpr uint64_t SIMULATION_LAYER_ID = ~uint64_t(0) - 1;
/* The id of Document::camera; layer_find finds it too. */
inline constexpr uint64_t CAMERA_LAYER_ID = ~uint64_t(0) - 2;
/* A fingerprint of what is selected: the active layer and bone, selected layers, bones (and their
 * ends), points and handles picked on their own. The app gives a change no undo step recorded one
 * of its own ("Select"), so every selection is in the undo history. */
uint64_t document_selection_hash(const Document &doc);
Layer *layer_find(Document &doc, uint64_t id);
const Layer *layer_find(const Document &doc, uint64_t id);
/* How many documents have been opened or begun: what was copied before the last one names another file's layers. */
uint64_t documents_opened();
void document_opened_add();
/* The document open now, among every one any running copy of the app opens: kept with what goes on the system's
 * clipboard, which another file, or another copy of the app, may paste. */
std::string document_stamp();
/* The layers there were where something was copied, for what it links to by id: in another file an id is another
 * layer's, unless it has the same name too (another version of the file). */
struct CopiedLayers {
  uint64_t opened = 0;
  std::map<uint64_t, std::string> names;
  static CopiedLayers of(const Document &doc);
  /* Whether `id` still names the layer it did (one deleted since in the same file does not). */
  bool holds(const Document &doc, uint64_t id) const;
};
/* While one lives, layer_find in `doc` looks layers up in an index made when it began instead of
 * searching the tree (thousands of layers: thousands of lookups a frame each walking all of them). Only for
 * work that doesn't add, remove or move layers in it meanwhile (drawing the scene, building the timeline's
 * rows); nested ones share the outer index. */
class LayerIndexScope {
 public:
  explicit LayerIndexScope(const Document &doc);
  ~LayerIndexScope();
  LayerIndexScope(const LayerIndexScope &) = delete;
  LayerIndexScope &operator=(const LayerIndexScope &) = delete;

 private:
  bool owner_ = false;
};
/* The index of the LayerIndexScope in effect on this thread (null outside one), to lend to threads working for it
 * meanwhile (LayerIndexBorrow). */
const void *layer_index_current();
/* While it lasts, this thread looks layers up by `index` (from layer_index_current on the thread that owns it, whose
 * scope outlasts this), unless it has an index of its own. The index is only read: the owner's thread mustn't change
 * the layers meanwhile either. */
class LayerIndexBorrow {
 public:
  explicit LayerIndexBorrow(const void *index);
  ~LayerIndexBorrow();
  LayerIndexBorrow(const LayerIndexBorrow &) = delete;
  LayerIndexBorrow &operator=(const LayerIndexBorrow &) = delete;

 private:
  bool set_ = false;
};
/* Within a LayerIndexScope of `doc`: whether no Boolean modifier takes shapes from `layer`, on or off (false outside
 * one: not known). */
bool layer_index_no_boolean_from(const Document &doc, uint64_t layer);
/* Whether a LayerIndexScope of `doc` is in effect. */
bool layer_index_active(const Document &doc);
/* The list holding a layer (the document's or a group's children), and its index there. */
std::vector<Layer> *layer_container(Document &doc, uint64_t id, int *r_index);
/* The group containing a layer, or null at the top level. */
Layer *layer_parent(Document &doc, uint64_t id);
inline const Layer *layer_parent(const Document &doc, uint64_t id)
{
  return layer_parent(const_cast<Document &>(doc), id);
}
/* What a layer with Clip to Below clips to: the first layer below it in its group that isn't clipped
 * itself (null at the bottom). */
const Layer *layer_clip_base(const Document &doc, const Layer &layer);
/* Clip to Below as a mask card (LayerMask::clip), off with its eye (Layer::clip_show): a Shape one hiding what's
 * outside the base, for the stencil, picking and export, or an Alpha one of the base as it shows. False with nothing
 * to clip to. */
bool layer_clip_card(const Document &doc, const Layer &layer, MaskKind kind, LayerMask *r_card);
/* Whether a layer clips to something soft (see-through, a soft brush, pixels, a gradient): its base then has to be
 * drawn and its alpha read, where a hard one is cut by its shapes, the same picture for less work. `stamp_alpha` as
 * layer_draws_hard's. */
bool layer_clip_soft(const Document &doc, const Layer &layer, bool stamp_alpha);
/* Whether a layer draws only fully solid or fully clear pixels (solid fills, plain lines, full opacity, no masks of
 * its own unless `own_masks`). `stamp_alpha`: a brushed line's soft stamps over its own fill count too. `area`: only the
 * parts an Alpha Mask's area takes (its Mask With). */
bool layer_draws_hard(const Layer &layer, bool own_masks, bool stamp_alpha, const MaskStep *area = nullptr);
/* Whether a shape's line lies wholly over its own fill (Inside, plain stamps), covering nothing the fill doesn't. */
bool shape_line_covered(const Shape &s);
/* What each layer with Clip to Below clips to now (0: nothing), by id: taken before layers move. */
std::map<uint64_t, uint64_t> layer_clip_bases(const Document &doc);
/* Clip to Below over several layers, as its menu item shows it. Layers with nothing below in their group don't count,
 * unless they are clipped already (so they can be released). */
struct ClipState {
  bool can = false; /* Some layer can be clipped, or released. */
  bool on = false;  /* All of those are clipped. */
};
ClipState layers_clip_state(const Document &doc, const std::vector<const Layer *> &layers);
/* Clipped layers grouped without what they clip to: the group clips in their place (`clip_taken_from` before it is added; given
 * to it before they go in). With their base, or of others, it clips to nothing, wherever it is put. */
struct ClipTaken {
  bool on = false, fills_only = false, show = true;
};
ClipTaken clip_taken_from(const Document &doc, const std::vector<uint64_t> &ids);
void clip_give(Document &doc, uint64_t group, const std::vector<uint64_t> &ids, const ClipTaken &clip);
/* `ids` (top first) were just put where they are: one between a clipped layer and what it clips to joins them, rather
 * than becoming their base. `before`: layer_clip_bases from before, so a base moved in place stays one. */
void layers_clip_join(Document &doc, const std::vector<uint64_t> &ids, const std::map<uint64_t, uint64_t> &before);
/* The layers clipped to `base` let go (it is about to be deleted); how many. */
int layer_clips_release(Document &doc, uint64_t base);
/* A layer's Shape Masks as they apply: its own, then its Clip to Below as a card hiding what's outside
 * what its base shows (LayerMask::clip). An Alpha Mask stays in its place as a card showing everything, so the
 * cards keep layer.masks' places; what the stencil, picking, End Lines and export read. A group's Grow is worked
 * into its layers (each grown as the group would be: an Add grows, a Subtract shrinks, Inverse turns it round). */
std::vector<LayerMask> layer_mask_cards(const Document &doc, const Layer &layer);
/* A layer's Alpha Masks as they apply, in order, each with its areas worked out as layer_mask_cards works a Shape
 * Mask's (its eyes, hidden layers, groups flattened where they can be); none that are off (`render`: in renders,
 * else in the viewport). */
std::vector<LayerMask> layer_alpha_cards(const Document &doc, const Layer &layer, bool render);
/* Whether a layer can take Shape Masks: not a raster or media layer, which take Alpha Masks only. */
bool layer_takes_shape_masks(const Layer &layer);
/* Whether a layer can mask in a Shape Mask: one with outlines (a vector layer, or a group of them), not a raster or
 * media layer, which mask in Alpha Masks only. */
bool layer_masks_with_shape(const Layer &layer);
/* Where a new card of `kind` goes in `masks`: after the last Shape Mask, or at the bottom. */
size_t layer_masks_place(const std::vector<LayerMask> &masks, MaskKind kind);
/* Whether `card` can be on `layer`: a Shape Mask only on a layer that takes them, naming only layers that mask with
 * shapes (anywhere in it, groups too). An Alpha Mask anywhere. */
bool layer_mask_fits(const Document &doc, const Layer &layer, const LayerMask &card);
/* The first of `ids` that can't mask in a Shape Mask (a raster or media layer), or null. */
const Layer *mask_layers_shapeless(const Document &doc, const std::vector<uint64_t> &ids);
/* While it lives, masks on what is in layer `id` go by the eyes inside it alone: a hidden group that masks is drawn as it
 * looks shown, and its layers' masks with Masks While Hidden off then mask as they do there. */
class MasksShownWithin {
 public:
  /* (Nothing changes for one that shows.) */
  MasksShownWithin(const Document &doc, uint64_t id);
  ~MasksShownWithin();
  MasksShownWithin(const MasksShownWithin &) = delete;
  MasksShownWithin &operator=(const MasksShownWithin &) = delete;

 private:
  bool added_ = false;
};
/* Those hidden groups, one within another's picture: for what is kept of a layer's masks, which go by them. */
const std::vector<uint64_t> &masks_shown_within();
/* Follow Draw Order (LayerMask::follow_order). Whether a card can be followed: it starts from nothing (Hide All), and
 * the areas added to it are all what is inside layers. */
bool mask_card_can_follow(const LayerMask &card);
/* A Clip to Layers card: one that is followed, or was made to be and has no layers left. */
bool mask_card_is_clip(const LayerMask &card);
/* The card whose masking layers `layer` is drawn on piece by piece, or null: its first that is on, asks for it and can. */
const LayerMask *layer_follow_card(const Layer &layer, bool render);
/* The drawings such a card adds, none of them in `layer` itself, each once. */
std::vector<uint64_t> mask_follow_drawings(const Document &doc, const Layer &layer, const LayerMask &card);
/* A layer drawn only on `onto` of its follow card's masking layers. `rest`: on those that aren't drawn themselves (left
 * out by Local View, say), in the layer's own place. */
struct MaskPiece {
  uint64_t layer = 0;
  std::vector<uint64_t> onto;
  bool rest = false;
  bool operator==(const MaskPiece &) const = default;
};
/* While it lives, on this thread, the layers `pieces` name are masked for that piece alone, whoever asks for their cards
 * (besides the pieces already set, or with `alone` instead of them). */
class MaskPiecesScope {
 public:
  explicit MaskPiecesScope(const std::vector<MaskPiece> &pieces, bool alone = false);
  ~MaskPiecesScope();
  MaskPiecesScope(const MaskPiecesScope &) = delete;
  MaskPiecesScope &operator=(const MaskPiecesScope &) = delete;

 private:
  std::vector<MaskPiece> was_;
  bool changed_ = false;
};
/* The piece of `layer` being drawn, or null. */
const MaskPiece *mask_piece_now(uint64_t layer);
/* A layer's cards and those of each kind shown as they apply (layer_mask_cards' Shape Masks and the Alpha Masks
 * there are), in layer.masks' places, with Clip to Below's card after them: for the summary. */
std::vector<LayerMask> layer_mask_cards_both(const Document &doc, const Layer &layer);
/* Shape Masks first, then Alpha Masks, each kind in its own order: as cards are kept. */
void layer_masks_order(std::vector<LayerMask> &masks);
/* Whether a layer's masks need its picture whole (a group drawn as one image): an Alpha Mask that's on, or a Shape
 * Mask's area with Line: Under. */
bool layer_masks_need_picture(const Layer &layer);
/* The layers whose lines Line: Under draws again over `layer` (its Shape Masks that are on, in renders or the
 * viewport, Fills Only areas with Under), each once. */
std::vector<uint64_t> layer_under_lines(const Document &doc, const Layer &layer, bool render);
Layer *document_active_layer(Document &doc);
/* Makes the topmost shape of `layer` running through `point` (or along segment `edge`, when its curve
 * is >= 0) the active shape; nothing changes when no shape does. */
void document_set_active_shape(Document &doc, const Layer &layer, int point, ShapeEdge edge = {-1, 0});
/* Layer to document transform, including every parent group. */
Transform2D layer_world_transform(const Document &doc, uint64_t id);
/* While one is alive, within a LayerIndexScope of `doc` that outlasts it, layer_world_transform works each layer's
 * transform out once: for a render, which asks for them all several times over (its signatures, masks and drawings) and
 * changes nothing. This thread's only. */
class LayerTransformScope {
 public:
  explicit LayerTransformScope(const Document &doc);
  ~LayerTransformScope();
  LayerTransformScope(const LayerTransformScope &) = delete;
  LayerTransformScope &operator=(const LayerTransformScope &) = delete;

 private:
  bool owner_ = false;
};
/* The same with the layer's own transform `local` instead of its values', as on frame 0 (bones at rest) where
 * `setup_frame`: where it would be given other values, without changing it. */
Transform2D layer_world_transform_with(const Document &doc, uint64_t id, const Transform2D &local, bool setup_frame);
/* Layer `to`'s space to layer `from`'s: layer_world_transform(from).inverted() * layer_world_transform(to), but worked
 * out from the groups they share down, so it stays exactly the same while only those groups move (a character's root
 * walked across, its top group scaled). */
Transform2D layer_relative_transform(const Document &doc, uint64_t from, uint64_t to);
/* The same with the bones at rest (layer_setup_world_transform's). */
Transform2D layer_setup_relative_transform(const Document &doc, uint64_t from, uint64_t to);
/* Layer `to` as it is now, in layer `from`'s space as that was at setup: what moved `from` itself doesn't count. */
Transform2D layer_relative_to_setup(const Document &doc, uint64_t from, uint64_t to);
/* The same with the bones at rest (as on the setup frame): where a layer is before any Parent Bone
 * moves it. */
Transform2D layer_setup_world_transform(const Document &doc, uint64_t id);
/* Where a layer is on the setup frame altogether: bones at rest, and it and its groups placed by their frame 0 keys. */
Transform2D layer_first_world_transform(const Document &doc, uint64_t id);
/* The drawing a layer shows: its own, or its reference source's. */
const VectorDrawing &layer_drawing(const Document &doc, const Layer &layer);
/* Every layer in Layers-editor order (top first), depth-first. */
std::vector<const Layer *> document_layers_flat(const Document &doc);
/* Which groups are folded in the Layers editor, by id, and `doc`'s groups folded as that says (one it doesn't name, as
 * it is): the list as it is looked at, which undo leaves alone. */
std::map<uint64_t, bool> document_folds(const Document &doc);
void document_folds_set(Document &doc, const std::map<uint64_t, bool> &open);

/* Adds a layer above the active one (inside its group) and makes it active. */
Layer &document_add_layer(Document &doc, LayerType type, const std::string &name);
/* Whether new vector layers key the whole drawing (Preferences' Animation > Key Whole Drawing): on, as the app comes. */
bool &new_layers_key_whole_drawing();
/* Names like "Layer 3" that no other layer uses. */
std::string document_layer_unique_name(const Document &doc, const std::string &base);
/* A deep copy with fresh ids, for duplicating. */
Layer layer_copy_with_new_ids(Document &doc, const Layer &layer,
                              std::map<uint64_t, uint64_t> *r_remap = nullptr);
/* A reference to `source`: same name, its own id and settings; for a group, references of
 * each child. */
Layer layer_make_reference(Document &doc, const Layer &source);
/* Points `layer`'s masks at the layers `remap` gives for the ones they name (copies of them). */
void layer_masks_remap(Layer &layer, const std::map<uint64_t, uint64_t> &remap);
/* Every link `layer` (only it, not its children) has to other layers by id, put through `map`: its reference's
 * source, its masks' layers, Draw Order (and its keys), its bones' custom shapes and the layers they stand in
 * for, its bone constraints' shape layers, and its modifiers' layers (a deform's shape, a Boolean's targets;
 * shapes are named by id within those layers, so they follow). Copying keeps a group's links relative: what
 * named a layer copied with it names the copy. */
void layer_links_map(Layer &layer, const std::function<uint64_t(uint64_t)> &map);
/* Removes a layer and makes a neighbour active. References to it become ordinary layers. */
bool document_remove_layer(Document &doc, uint64_t id);
/* Removes the layer `id` where it is a Joint Patch's shape that no patch uses any more. */
void document_remove_patch_shape(Document &doc, uint64_t id);
/* Moves a layer up (-1) or down (+1) among its siblings. */
bool document_move_layer(Document &doc, uint64_t id, int direction);
/* Moves a layer into a group (at the top), or out to its parent's level when target is 0. */
bool document_reparent_layer(Document &doc, uint64_t id, uint64_t new_parent, int index);
/* A layer and the drawings inside it bound to other bones: each weight and Parent Bone on a bone of `bones`' keys
 * goes to its value, one on any other bone is let go. */
void layer_bones_rebind(Layer &layer, const std::map<uint64_t, uint64_t> &bones);
/* Turns group `id` into a bone group (`to_bone`) or back into a plain one: what is inside changes bone layer, so it is
 * bound to the bones of the same names there, or to none (a bone group just made has none). */
void group_bones_change(Document &doc, uint64_t id, bool to_bone);
/* Turns a reference into an ordinary layer with a copy of the drawing. */
void layer_break_reference(Document &doc, uint64_t id);

/* The frames that play: the Preview Range while it is on, else Start to End (the last never before the first). */
int document_play_first(const Document &doc);
int document_play_last(const Document &doc);
/* The frame playback goes to `frames` on from `current` (back when `reverse`) within `first`..`last`: wrapped when
 * `loop`, else held at the end it passed with `r_stop` set. */
int playback_frame_step(int current, int frames, bool reverse, bool loop, int first, int last, bool &r_stop);

}  // namespace oanim
