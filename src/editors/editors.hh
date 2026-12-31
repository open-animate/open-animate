#pragma once

#include <array>
#include <map>

/* Editor types and areas. An area is one dockable panel of the window showing one
 * editor: the area is the place, the editor type what it shows. Splitting and joining areas uses ImGui
 * docking: drag an area's tab onto another area. */

#include <cstdint>
#include <functional>
#include <set>
#include <string>
#include <tuple>
#include <utility>
#include <vector>

#include "anim/path_brush.hh"
#include "ui/ui_colors.hh"
#include "data/document.hh"
#include "data/camera_canvas.hh"
#include "anim/sculpt.hh"
#include "editors/tool_shelf.hh"

struct ImDrawList;
struct ImVec2;

namespace oanim {

struct Context;
struct Document;
struct WindowManager;
struct BoneFixKnobLine;
struct TrackpadScroll;
struct Bone;

enum class EditorType { Viewport, Properties, Layers, Timeline, TextEditor, Console, Info, AssetShelf, PathTiming };

inline constexpr EditorType EDITOR_TYPES[] = {EditorType::Viewport,   EditorType::Properties, EditorType::Layers,
                                              EditorType::Timeline,   EditorType::PathTiming, EditorType::AssetShelf,
                                              EditorType::TextEditor, EditorType::Console,    EditorType::Info};

const char *editor_type_label(EditorType type);
/* Name of the editor's keymap, tried before "Window" while the mouse is over it. */
const char *editor_keymap_name(EditorType type);

enum class AreaSplit { None, Vertical, Horizontal };

struct Area {
  int id = 0;
  EditorType type = EditorType::Viewport;
  bool open = true;
  /* Set from the area menu; the app splits the area at the start of the next frame. */
  AreaSplit split_request = AreaSplit::None;
  /* Floating alone: where its window goes as it is next drawn, once (no size: where it is). */
  float place_x = 0.0f, place_y = 0.0f, place_w = 0.0f, place_h = 0.0f;

  /* Timeline view: the frame range visible across the area. */
  float view_start = 0.0f;
  float view_end = 250.0f;
  bool view_initialized = false;
  /* Timeline: how far the channel rows are scrolled, in pixels (which folding rows are open is the
   * project's: Document::ui_open). */
  float channel_scroll = 0.0f;
  /* The names column's width, dragged by its edge (0: the default). */
  float timeline_names_w = 0.0f;

  /* Viewport view: the document point at the centre and pixels per document unit (the project
   * keeps a copy, Document::view, saved with it; `view_serial` is the project's view it took). */
  uint64_t view_serial = 0;
  float view_center_x = 0.0f;
  float view_center_y = 0.0f;
  float view_zoom = 0.0f;
  /* Its Viewport Shading mode, the one before it, and its overlays (the document's are the last used viewport's). */
  ShadingMode shading = ShadingMode::Solid;
  ShadingMode shading_last = ShadingMode::Rendered;
  ViewportOverlays overlays;
  /* Its Local View (WindowManager::local_view, which is the last used viewport's): the layers it shows alone, or empty. In
   * another file than the one it was made in (`local_view_opened`, documents_opened) it is nothing: ids there are other
   * layers'. */
  std::vector<uint64_t> local_view;
  uint64_t local_view_opened = documents_opened();
  const std::vector<uint64_t> &local_view_now() const
  {
    static const std::vector<uint64_t> none;
    return local_view_opened == documents_opened() ? local_view : none;
  }
  /* Until the user zooms or pans, the view keeps the camera framed as the area changes size
   * (the docking layout only settles a frame or two after startup). */
  bool view_navigated = false;
  float view_fit_width = 0.0f;
  float view_fit_height = 0.0f;
  /* Camera View (editors/camera_view.hh): the view is the camera's frame fitted, following it; the view_* above stay
   * the free view it goes back to when toggled off. Lock Camera to View, only in Camera View: a pan or zoom moves the
   * camera. Saved with the workspace. */
  bool camera_view = false;
  bool camera_lock = false;
  /* A glide under way (Camera View in or out, Home, Frame All): the view it started from and when (seconds; < 0: none). */
  float glide_x = 0.0f;
  float glide_y = 0.0f;
  float glide_zoom = 0.0f;
  double glide_start = -1.0;

  /* Properties editor tab. */
  int properties_tab = 0;

  /* Layers editor: the layer being renamed, or 0. */
  uint64_t renaming_layer = 0;
  /* Layers editor: the last Show Active it took (WindowManager::layers_show_active_serial), and the
   * row it scrolled to, flashing since `show_active_time`. */
  uint64_t show_active_seen = 0;
  uint64_t show_active_layer = 0;
  double show_active_time = -10.0;
  /* Frames it still scrolls to that row: groups Show Active opened only make the list taller once drawn, and a scroll
   * can't go past the list's height of the frame before, so it goes on till the list has its full height. */
  int show_active_frames = 0;
  /* That scroll only brings the row into sight (Auto Focus): none when it is already in sight. */
  bool show_active_only_if_hidden = false;
  /* Layers editor, Auto Focus: the picked layers it last folded down to, active first. */
  std::vector<uint64_t> auto_focus_picked;
  /* Layers editor: list the drawing layers in this frame's draw order (top first), to reorder by
   * dragging, instead of the tree. */
  bool layers_draw_order_view = false;
  /* Layers editor, Only Shown Switch Layers: a switch's layers listed only when it shows them on this frame (or they
   * are picked, or hold what is), but in the switches in `layers_switch_all` (Show All Its Layers). */
  bool layers_only_shown_switch = false;
  std::vector<uint64_t> layers_switch_all;
  /* Layers editor, Restriction Toggles: which toggle columns the rows show (LAYERS_RESTRICT_*). */
  int layers_restrict = LAYERS_COLUMNS_DEFAULT;

  /* Viewport: the Sculpt and Draw tools' shelves along the bottom (asset shelves). Sculpt's tabs are 0 All,
   * 1 Move, 2 Shape, 3 Mine. */
  ShelfState sculpt_shelf;
  ShelfState draw_shelf;
  /* The Motion Path tool's brushes: 0 All, 1 Shape, 2 Speed. */
  ShelfState path_shelf;
  /* Viewport: the Tool Settings strip's width last frame (0: the tool has no settings). */
  float tool_settings_width = 0.0f;

  /* Asset Shelf (asset_shelf.cc): the tab (0 Context, 1 All Switches), the rows pinned one by one (switch ids,
   * shown first whatever is selected), the rows that fitted last (kept while nothing fits), the search, the tiles'
   * size and whether hovering previews. */
  int shelf_tab = 0;
  std::vector<uint64_t> shelf_pins;
  std::vector<uint64_t> shelf_last;
  std::string shelf_search;
  float shelf_tile = 72.0f;
  bool shelf_hover_preview = true;
  /* Whether a Switches card's tiles show their layers' names; the cards folded (switch ids). */
  bool shelf_show_switch_name = true;
  std::vector<uint64_t> shelf_folded;
  /* Which of its sections shows: 0 Switches, 1 Poses (the pose library), 2 Actions. The Poses' search, and its rows
   * pinned one by one (collection ids, 0 Unsorted). */
  int shelf_section = 0;
  std::string shelf_pose_search;
  std::vector<uint64_t> shelf_pose_pins;
  /* The Poses' cards folded (collection ids, 0 Unsorted). */
  std::vector<uint64_t> shelf_pose_folded;

  /* Text editor. */
  bool show_line_numbers = true;

  /* Console: the line being typed, the history entry shown, and the scrollback seen. */
  std::string console_input;
  int console_history_pos = -1;
  uint64_t console_seen_version = 0;

  /* ImGui window name: the label shows on the tab; "###area<id>" keeps the window's
   * identity when the editor type changes. */
  std::string window_name() const;
};

/* Draws the area as a dockable window. Returns true while the mouse is over it. */
bool area_draw(Area &area, Context &C);
/* The viewport's own operators (mesh.transform_selected). */
void viewport_operators_register();
/* Straighten and Straighten and Even Speed as menu items, for the stretches picked and those between two selected keys
 * (on every path with `all`, the timeline's; else the paths shown): greyed, saying why, where none would change. */
void motion_path_straighten_items(Context &C, bool all);
/* The Shape panel's fields E reaches (line, fill, width, brush) as last drawn: each its name, place and size in the
 * window, and whether its eyedropper runs (for tests). */
std::vector<std::tuple<std::string, float, float, float, float, bool>> shape_panel_fields_drawn();
/* Properties' Selected Points (viewport.cc): the picked points' average place where they show (the active layer's space)
 * and their count; a move, scale and turn about `pivot` shown with no undo step while a field is dragged; and the
 * same as one undo step (mesh.transform_selected). */
bool points_picked_average(Context &C, float2 &r_average, int &r_count);
void points_transform_preview(Context &C, float2 pivot, float2 move, float2 scale, float degrees);
void points_transform_apply(Context &C, float2 pivot, float2 move, float2 scale, float degrees);
/* P's Move to Layer (viewport.cc), for tests: the menu's list for `search` (ids), and Pick Layer's click on drawing
 * `layer` (true when the selection went there; refused, the eyedropper is let go). */
std::vector<uint64_t> move_menu_rows_test(Context &C, const std::string &search);
bool move_pick_test(Context &C, uint64_t layer, uint64_t bone = 0);
std::vector<uint64_t> move_group_rows_test(Context &C, const std::string &search);
/* The Add menu (Shift A, the header's Add) for the active layer: "DRAWING", "BONES" or "NONE"; why its items are greyed
 * ("" when they aren't); its items' labels. */
std::string add_menu_kind_test(Context &C);
std::string add_menu_why_test(Context &C);
std::vector<std::string> add_menu_labels_test(Context &C);
/* The ViewportActionPanel checkboxes kept for the next moves until the frame or action changes. */
struct MoveOptions {
  bool keep_poses = false;
  bool only_bones = false;
  bool without_children = false;
};
MoveOptions viewport_move_options(const Document &doc);

/* Starts every area header: a grip to drag the area elsewhere (right-click for the area
 * menu), then the editor-type dropdown. */
void area_editor_type_menu(Area &area);
/* Every area's header row starts the line spacing (ItemSpacing.y) below the area's top, as much room as ImGui leaves
 * under it, so the row sits centred in its header: starts it there, with the area's grip and type menu, and ends it. The
 * row slides sideways when it doesn't fit (header_row.hh; header_row_right places what sits at its right). The Viewport,
 * Timeline and Properties, which draw edge to edge, place theirs the same by hand. */
void area_header_begin(Area &area);
void area_header_end();

/* The areas of one kind of editor as they are drawn, this time round and the last. Several of a kind (two viewports) run
 * the same code on the same mouse, each with its own view: a drag is the one's it began in. */
struct AreasDrawn {
  std::vector<int> now, before;
  int ui_frame = -1;
  /* The area with this id is being drawn. */
  void add(int id);
  /* Whether a drag that began in area `owner` is another's than `id`, which leaves it alone then. An owner no longer
   * drawn (its area closed, another workspace shown) can't end it: the one asking takes it over. */
  bool elsewhere(int &owner, int id) const;
  /* Whether `id` is drawn last: what a key asked of the one under the mouse has been offered to them all by then, and is
   * let go of. */
  bool last(int id) const;
};

/* Viewport, in viewport.cc. */
void viewport_draw(Area &area, Context &C);
/* The Sculpt tool's brush shelf (sculpt_shelf.cc): how much of the viewport's height it takes (0 unless
 * Sculpt is the tool), drawn into the strip below the view. */
float sculpt_shelf_height(const Context &C, const Area &area);
void sculpt_shelf_draw(Context &C, Area &area, ImVec2 min, ImVec2 size);
/* The Draw tool's pens in a popup ("##draw_presets", opened by the caller; draw_shelf.cc, its strip under the view
 * taken out 2026-12-09); a line of varying width drawn with the stroke tessellator into an ImGui draw list. */
void draw_presets_popup(Context &C);
/* The Motion Path tool's brush shelf (motion_path_shelf.cc), the same way. */
float path_shelf_height(const Context &C, const Area &area);
void path_shelf_draw(Context &C, Area &area, ImVec2 min, ImVec2 size);
/* A path brush's picture (the shelf's tiles). */
void path_brush_icon(ImDrawList *dl, PathBrush brush, ImVec2 center, float size, unsigned int col);
/* `opacity` (optional, one per point) fades it there, as a line's points' opacity does. */
void ink_line_draw(ImDrawList *dl, const std::vector<float2> &points, const std::vector<float> &half_widths, Color color,
                   const std::vector<float> *opacity = nullptr);
/* Fixes' lines in a knob's box (the viewport's and the Spots panel's), `at` taking frames to the screen: each fainter as
 * less of it plays, the edited one brighter, a dot where it plays. */
/* Whether a 2 Axis Controller's box shows in the viewport (Show Box), `picked` or not. */
bool controller_box_shown(const Document &doc, const Bone &bone, bool picked);
void bone_fix_lines_draw(ImDrawList *dl, const std::vector<BoneFixKnobLine> &lines,
                         const std::function<ImVec2(float2)> &at);
/* A sculpt brush's picture: a line before and after it (the shelf's tiles, the tool bar). */
void sculpt_brush_icon(ImDrawList *dl, SculptBrush brush, ImVec2 center, float size, unsigned int col,
                       unsigned int before);
/* Whether something is being moved in a viewport (G, R, S, W, a Transform tool's box). */
bool viewport_drag_active();
/* Whether layers are being moved by the Transform Layer box. */
bool viewport_layers_dragged();
/* A Transform box (or a box selection by its tool) is being dragged with the mouse, or a line drawn: shortcuts wait, as
 * they do while G, R or S runs (a tool switched to or a step undone in the middle of it would go on under the drag, and a
 * line land on whichever layer and frame came up). */
bool viewport_box_dragged();
/* The playhead is being dragged in the timeline's ruler. */
bool timeline_scrubbing();
/* How the viewport draws (and picks) a bone: "PIN", "CUSTOM" (its Custom shape, a pin's too), "CONTROLLER" or "BONE". */
const char *viewport_bone_drawn_as(const Document &doc, const Bone &bone);
/* Test hook: a pin as a viewport at `zoom` draws it: its oval's half sizes in pixels and the turn of its long way, the way its
 * tick points, and whether a click `from_middle` of it (pixels, Y down) takes it. */
struct PinShown {
  float major, minor, turn;
  float2 points;
  bool hit;
};
PinShown viewport_pin_shown(const Document &doc, const Layer &armature, size_t bone, float zoom, float2 from_middle);
/* What a Collections row's Assign Selected (`assign`) or Unassign Selected would change ("2 bones, 1 drawing", "" for
 * nothing), on the rig its operators work on: `armature`, or the sub bone group being worked in. */
std::string collection_row_change_text(Document &doc, Layer &armature, uint64_t id, bool assign);
/* Whether the edit going on (a point move: G, R, S, Extrude, a handle tweak) says which layers it changes,
 * each update (see Revision); any other edit with the mouse down may change anything. */
bool viewport_precise_edit();
/* Whether a Draw tool line is being drawn on a drawing (not painted into a raster layer's pixels): until the pen lifts
 * it is drawn over the canvas on its own and changes nothing in the document. */
bool viewport_stroke_drawing();
/* Whether this frame's UI may have changed things nobody said which (every layer then gets a new revision, and the
 * view draws the whole scene again): a field being dragged (`item_active`), a modal that doesn't say what it edits
 * (`modal_running` and not `precise`), or the mouse down, except for panning or zooming the view (`navigating`), a
 * precise edit, or a line being drawn (`stroke`, which would otherwise draw the scene again every frame of it). */
bool ui_changes_unknown(bool item_active, bool mouse_down, bool modal_running, bool precise, bool navigating,
                        bool stroke);
/* Whether a viewport is being panned or zoomed with the middle button (the view only, not a camera looked
 * through): it changes nothing in the document. */
bool viewport_navigating();
/* Lock Camera to View's "Move Camera" step held till the gesture is over, as a wheel turn leaves it (test hook: the
 * step's push waits for the viewport, or an undo). */
void viewport_camera_move_held();
/* Whether the navigation bar's Zoom or Pan button is being dragged, moving only the view (not a locked camera). */
bool viewport_nav_bar_navigating();
/* The frame moved on while playing during that drag: what it began from takes the keys just recorded
 * and, where it isn't holding anything, the new frame (animation_follow_playback). `dragged` is the
 * document as the drag had it before the frame changed. */
void viewport_drag_follow_playback(Document &dragged, Document &now);
/* Called every frame no drag is going on: forgets what the last one held. */
/* Whether the drag going on, or just ended, was held while frames went by (its keys recorded). */
bool viewport_drag_followed();
void viewport_drag_follow_forget();
/* For tests: where Ctrl puts a turn of `degrees` of the active bone layer's picked bones (R when `rotate_key`, else
 * the Transform Bones tool's turn), and what it snapped to ("45Â°", "start" or "setup"). */
float viewport_bone_turn_snap(Document &doc, float degrees, bool rotate_key, std::string *r_what);
/* Properties editor, in properties.cc. */
void properties_draw(Area &area, Context &C);
/* The same for the pose a 2 Axis Controller's spot under the mouse shows. */
void controller_spots_preview_check();
/* The Properties editor's tabs for what is active, in order (the labels shown). */
/* A name in one of Properties' lists (actions, fixes, materials) as last drawn: where it starts, how wide all of it is and
 * where it is cut off. For tests. */
struct PropertiesNameDrawn {
  std::string name;
  float x = 0.0f, width = 0.0f, end = 0.0f;
};
const std::vector<PropertiesNameDrawn> &properties_names_drawn();

struct PropertiesTabEntry {
  const char *label;
  int id;
};
std::vector<PropertiesTabEntry> properties_tabs(Document &doc);
/* A Layers editor row's name colour: on the active row's Accent fill, the other picked rows' or none, shown or
 * hidden. In layers_editor.cc. */
UiColor layers_row_text(bool on_accent, bool picked, bool shown);
/* The clip arrow's and mask symbol's colour there, `on` while one masks. */
UiColor layers_symbol_color(bool on_accent, bool on);
/* Text on a list's picked row: the active one's Lists' On Accent, the others' On Picked; greyed, Greyed on Accent and
 * Greyed on Picked. */
UiColor picked_row_text(bool active, bool off);
/* The Properties cards' built-in layout (editors/panel_defaults.cc), where a file hasn't said otherwise: whether the
 * card kept as `key` starts open (`before`, its key before the tabs folded apart, or ""; `default_open` for a card the
 * layout leaves out), and a tab's order ("Properties/Bone"), nullptr for none. */
bool ui_fold_default(const std::string &key, const std::string &before, bool default_open);
const std::vector<std::string> *ui_panel_order_default(const std::string &scope);
/* The order a tab's cards are put in: `doc`'s where one was dragged, else the built-in layout's; nullptr for none (as
 * first drawn). */
const std::vector<std::string> *ui_panel_order_kept(const Document *doc, const std::string &scope);
/* A tab's icon colour (0xRRGGBB). */
unsigned int properties_tab_rgb(const PropertiesTabEntry &tab);
/* Affected By: what moves a field besides its own keys and value, in src/editors/driver_ui.cc: at the top of its right-click menu (and a timeline
 * row's). `kind`: "OWN" first where actions move it (`name` its own value and what it shows), then one row each for
 * "ACTION_BONE", "KNOB", "FIX", "ACTION" (one playing at its own Frame) and "DRIVER": `name` and `detail` as shown
 * ("jaw_open", "Mouth Open · 42%"), `layer`, `bone` and `action` where clicking it goes. */
struct AffectedRow {
  std::string kind, name, detail;
  uint64_t layer = 0;
  std::string bone, action;
};
std::vector<AffectedRow> ui_affected_rows(Document &doc, uint64_t layer, const std::string &path, int component);
/* How a field shows its drivers: 0 plain, 1 driven (purple, a two-way link's driven side too), 2 a driver that doesn't
 * work (red); `r_linked`: either side of a two-way link (the link icon in it). */
int ui_driver_field_look(Document &doc, uint64_t layer, const std::string &path, int component, bool *r_linked);
/* Whether a field has Affected By: every animatable property (a channel), whatever moves it. */
bool ui_affected_available(Document &doc, uint64_t layer, const std::string &path);
/* How many things move it (shown left of Affected By's arrow): its rows but the own value. */
int ui_affected_count(const std::vector<AffectedRow> &rows);
/* The empty submenu's line, naming what the field belongs to: "Nothing else moves this bone". */
std::string ui_affected_empty_text(const std::string &path);
/* "Moved by 2 action bones, 1 fix, 1 driver" (the field's tooltip), "" when nothing does. */
std::string ui_affected_summary(const std::vector<AffectedRow> &rows);
/* Goes where a row says: selects the action bone or knob (a fix's first bone, the fix picked in the Bone Actions tab), a
 * bone layer for an action of its own, or opens the field's Driver window. */
void ui_affected_go(Context &C, uint64_t layer, const std::string &path, int component, const AffectedRow &row);
/* Shows the Bone tab (with `fix`, the Bone Actions tab with that fix picked in its Fix Actions) or, `bone` false, the
 * Armature tab. */
void properties_show_bone(Context &C, uint64_t armature, bool bone, const std::string &fix = "");
/* Layers editor, in layers_editor.cc. */
void layers_draw(Area &area, Context &C);
/* A layer's kind as its icon and colour, centred on `c` at `size` (the Layers editor's rows, Properties' Name). */
void ui_layer_kind_icon(ImDrawList *dl, ImVec2 c, float size, const Layer &layer);
/* Timeline editor, in timeline.cc. */
void timeline_draw(Area &area, Context &C);
/* Asset Shelf, in asset_shelf.cc. */
void asset_shelf_draw(Area &area, Context &C);
/* The mouse is over a shelf with tiles: the arrow keys go through those, and not from frame to frame too. */
bool asset_shelf_takes_arrows();
/* After the areas are drawn: the drawing a tile under the mouse shows is let go of where no shelf is shown any more. */
void asset_shelf_preview_check(Context &C);
/* The Asset Shelf's rows: those pinned one by one first, then those that fit (each once). */
std::vector<uint64_t> shelf_rows_pinned_first(const std::vector<uint64_t> &pins, const std::vector<uint64_t> &fits);
/* Its Switches rows in Context as they would show now (switch ids): `pins` first, then the switches that fit the
 * work, outermost first (none fitting: none, not those that fitted last). */
std::vector<uint64_t> switch_shelf_rows(Document &doc, const std::vector<uint64_t> &pins);
/* A pinned card dragged onto another pinned card: `id` moved before `onto` (after it with `after`) among `pins`. Not
 * both pinned, nothing moves. */
void shelf_pin_move(std::vector<uint64_t> &pins, uint64_t id, uint64_t onto, bool after);
/* The Layers editor, Only Shown Switch Layers (`only_shown`): whether `layer`, in a switch, is left out of the list (the
 * switch neither shows it on this frame, nor it is picked or holds what is, nor the switch is in `all`). */
bool layers_row_hidden(const Document &doc, const Layer &layer, bool only_shown, const std::vector<uint64_t> &all);
/* A move's change as Snap's Points lands it (src/editors/viewport.cc): the grabbed point `base` onto the nearest of
 * `targets` within `reach`, else as it was. `r_point`: onto a point. */
float2 snap_move_delta(float2 base, float2 delta, const std::vector<float2> &targets, float reach,
                       bool *r_point = nullptr);
/* The layers a switch's row counts as left out by that rule. */
std::vector<const Layer *> layers_switch_hidden(const Document &doc, const Layer &sw, bool only_shown,
                                                const std::vector<uint64_t> &all);
/* The Layers editor's rows top first, as it lists them: a group's layers while it is open, by that rule. */
void layers_editor_rows(Document &doc, bool only_shown, const std::vector<uint64_t> &all, std::vector<Layer *> &r_rows);
/* Where the dot of a switch's child was last drawn (window coordinates), false for a layer without one. */
bool layers_switch_dot(uint64_t layer, float2 *r_at);
/* A Layers editor row as drawn: its top, its level (0 the top level) and whether it is an open group. */
struct LayerShownRow {
  uint64_t id = 0;
  int depth = 0;
  float y = 0.0f;
  bool group = false;
  bool open = false;
};
/* The rows as the Layers editor drew them last, and the left edge they start from (window coordinates). */
const std::vector<LayerShownRow> &layers_rows_drawn(float *r_x);
/* Where a layer dragged in the Layers editor lands with the pointer at (`x`, `y`), the rows `h` tall and indented from
 * `x0`: move_layers' `target` and `where` (-1 above, 1 below, 0 into a group at its top), the line or box that shows
 * it, and the words the dragged name carries. Between rows a drop lands at the rows' level around it, except where a
 * group ends: there the pointer's x picks it, the deepest it can be unless the pointer is left of that group's folder.
 * Under an open group's name is into it, at the top. */
struct LayerDropPlan {
  uint64_t target = 0;
  int where = 1;
  /* Into the group of row `box_row` (a box round it), else a line at `line_y` from `line_x`. */
  int box_row = -1;
  float line_x = 0.0f, line_y = 0.0f;
  /* A closed group under the pointer's middle: held there, it opens. */
  uint64_t closed_group = 0;
  /* Not allowed (a group into itself), or where the layers already are. */
  bool valid = true;
  bool stays = false;
  /* Leaving the group it is in. */
  bool leaves = false;
  std::string words;
};
LayerDropPlan layer_drop_plan(Document &doc, const std::vector<LayerShownRow> &rows, uint64_t moving, float x, float y,
                              float x0, float h);
/* The Layers editor's rows as layer_drop_plan reads them, `h` tall from 0, every switch child listed (for tests). */
std::vector<LayerShownRow> layers_shown_rows(Document &doc, float h);
/* Opens the Layers editor's settings menu on the next frame it is drawn (a test hook, to see it). */
void layers_settings_open_request();
/* A drop as planned, the dragged layers moved as the Layers editor moves them (one undo step): whether any moved. */
bool layer_drop_apply(Context &C, uint64_t moving, const LayerDropPlan &plan);
/* Path Timing: the Motion Path tool's timing graph for one stretch, in timeline_path.cc. */
void path_timing_draw(Area &area, Context &C);
/* The timeline's channel rows as a timeline with every row open lists them (for tests). */
struct TimelineRowInfo {
  int depth = 0;
  std::string name;
  /* Pinned, or a picked bone's or the selected points' (red). */
  bool red = false;
  /* A pinned property's row (with its pin). */
  bool pinned = false;
  /* A copy's (reference layer's) channel changed from its original (teal). */
  bool changed = false;
  /* A layer's own row: that layer's id (clicking its name makes it active); else 0. */
  uint64_t layer = 0;
  /* A folding row's key in the project's fold states ("Timeline/<fold>"), "" when it doesn't fold. */
  std::string fold;
  bool open = false;
  bool summary = false;
  /* As shown: "Summary / <name>" for a lone layer's row that is the Summary too, else the name. */
  std::string label;
  /* A group not shown itself, listed dimmed for the shown layers inside it. */
  bool dim = false;
  /* A folding row holding the pick (points or bones): open while it lasts, unless folded since. */
  bool holds_pick = false;
  /* Shaded teal (the selected stretch, first and last frame) on this row: the most specific row shown of a channel
   * moving its dots. (0, 0) when not. */
  std::pair<int, int> teal{0, 0};
  /* Every picked stretch shaded on it: first and last frame, and whether it is the active one (lighter). */
  std::vector<std::tuple<int, int, bool>> teal_spans;
  /* Its bent stretches' waves: first and last key's frame, and how it is coloured ("PLAIN" grey, "KEYS" both keys
   * picked, "STRETCH" on a picked stretch). */
  std::vector<std::tuple<int, int, std::string>> waves;
  /* The frames it shows keys on. */
  std::vector<int> frames;
  /* Keyed as one, a chain where the arrow would be: "DRAWING" (Key Whole Drawing), else "". */
  std::string chain;
  /* The frames drawn hollow: where something inside has keys but nothing picked (bones, points) has its own. */
  std::vector<int> hollow_frames;
  /* Whether an Alt click picks a stretch on it (a chained row or a single channel's). */
  bool stretch_pickable = false;
};
/* A press on the key at `frame` of row `row` (as timeline_rows_list(as_shown=true) lists them) with the timeline's
 * click and drag (`ctrl`, `shift`: held as it is pressed): dragged to `to_frame` (or by the frames `typed`) when it
 * moves the keys, Ctrl held while dragging (`ripple`) or Alt (`alt`). For tests. */
/* The timeline header's key group, in order, whether it edits the selected keys (red) or sets what
 * new keys get (grey), and its colour either way. */
std::vector<std::string> timeline_key_header_parts();
/* For tests: the pictures (scripts/icons/<name>.svg) a timeline header button is drawn with, back to front, each with
 * the colour asked for (0xRRGGBB; white parts in Text, which the theme's Icon is laid on) and whether it is drawn as it
 * is; `button` is onion, path, record, jump_start, key_prev, play_reverse, play, pause, key_next, jump_end or stepped,
 * `on` the button lit (Onion Skins on). Empty for any other. */
struct TimelineIconPart {
  std::string name;
  unsigned int rgb;
  bool as_is;
};
std::vector<TimelineIconPart> timeline_header_icon_parts(const std::string &button, bool on);
/* For tests: the picture (scripts/icons/<name>.svg) a key of interpolation `interp` (an identifier, "LINEAR") is drawn
 * with in the timeline; empty for no such mode. */
std::string timeline_key_picture(const std::string &interp);
/* The wave the timeline draws for a bent stretch (BentStretch) from `x0` to `x1` on a row's middle `y`, for keys `r`
 * pixels from middle to top: its line's points; one small bump where it is too short for a wave. */
void timeline_bent_wave_points(float x0, float x1, float y, float r, std::vector<ImVec2> &r_points);
/* A row's waves (`spans`, each its x0, x1 and how strongly it is drawn: 0 grey, 1 its keys picked, 2 a picked stretch)
 * drawn once where they overlap, as a Summary row gathering the same stretch from several rows has them: the parts of
 * each to draw, as (its index, from x, to x), the strongest over the rest, then the earliest. */
struct WavePiece {
  int index;
  float x0, x1;
};
std::vector<WavePiece> timeline_wave_pieces(const std::vector<std::array<float, 3>> &spans);
/* 0: new keys' (grey), 1: the selected keys' (red), 2: the selected stretch (teal: the one the Motion Path tool's picks
 * are in, else the path's at the playhead), 3: picks in different stretches (grey, editing them all). */
uint32_t key_header_color(int mode, bool hovered);
/* How many keys the timeline's menus say are selected. */
int timeline_selected_key_count(Context &C);
/* What the header's key group edits now: mode as key_header_color's; in the teal mode the stretch (its target's label,
 * first and last frame). */
/* A picked stretch shaded teal: its first and last frame, and whether it is the active one (shown lighter). */
struct KeyFocusSpan {
  int start = 0, end = 0;
  bool active = false;
};
struct KeyHeaderFocus {
  int mode = 0;
  std::string label;
  int start = 0, end = 0;
  /* Teal from picks (not the playhead), and whose stretch it is. */
  bool picked = false;
  std::vector<MotionPathTarget> targets;
};
KeyHeaderFocus timeline_key_header_focus(Context &C);
/* Test hook: the next brushed line drawn as it is being drawn (its settled stamps a picture kept between frames) is
 * rendered again whole, every stamp laid afresh, and the two compared. */
void live_line_check_request();
/* The last such check's: the largest difference in any pixel's channel (0 to 255), how many pixels differ by more
 * than 2 in one, and how many the line covers; false before one is done. */
bool live_line_check_result(int *r_most, int *r_differ, int *r_covered);
/* A viewport's canvas as last drawn (for tests and timing): its plan, the halving shown, where everything is drawn when
 * known, and how many times it has been rendered. */
struct CanvasShown {
  int area = 0;
  /* The viewport whose picture it shows, drawn once for both (0: its own). */
  int from = 0;
  CanvasPlan plan;
  int lod = 0;
  bool content_known = false;
  float2 content[2];
  uint64_t renders = 0;
  /* The last render drew only part of the canvas anew (SceneRenderer::last_partial), and which: x0, y0, x1, y1. */
  bool partial = false;
  int redrawn[4] = {0, 0, 0, 0};
  /* Why it drew all of it (SceneRenderer::last_whole_reason). */
  std::string whole_reason;
  /* What it shows now is playback's frame cache's picture of this frame (not rendered), and the cache's pictures and
   * their bytes. */
  bool cached = false;
  /* It shows the stand-in drawn ahead (CanvasFrame::standing_in), and how many times that has been drawn. */
  bool standing_in = false;
  /* What it shows isn't yet its plan drawn whole (waiting, standing in, held while zooming, or drawn with drawings made
   * for another zoom): drawn again until it is. */
  bool stale = false;
  uint64_t stand_in_renders = 0;
  CanvasPlan stand_in;
  int cache_frames = 0;
  size_t cache_bytes = 0;
  /* Its shading mode, whether it is the viewport last used, and in Wireframe the layers whose wires it drew
   * beside the edited ones' wires, and whether they were gone through anew this frame. */
  ShadingMode mode = ShadingMode::Solid;
  ViewportOverlays overlays;
  bool active = false;
  std::vector<uint64_t> wires;
  bool wires_made = false;
};
std::vector<CanvasShown> viewport_canvases_shown();
/* Test hook: viewports over the same camera canvas show one picture (on unless turned off, to compare). */
bool &viewport_canvas_shared();
/* Every viewport's renderers let go of while the GL context they drew with still lives (App::window_exit), not at
 * exit after what their devices free into. */
void viewport_renderers_free();


/* What a viewport's own shading mode, overlays and Local View took the place of while it draws (area_shading_begin,
 * area_shading_end). */
struct AreaShading {
  bool active = false;
  ShadingMode mode = ShadingMode::Solid, mode_last = ShadingMode::Rendered;
  ViewportOverlays overlays;
  std::vector<uint64_t> local_view;
};
AreaShading area_shading_begin(Document &doc, WindowManager &wm, const Area &area, int ui_frame, bool hovered);
void area_shading_end(Document &doc, WindowManager &wm, Area &area, const AreaShading &was);
/* How long after the view's zoom last changed it still counts as being zoomed (a wheel turning, a pinch), at least:
 * a wheel turned a notch at a time counts as zoomed for VIEWPORT_ZOOM_RHYTHM times the gap between its notches, up
 * to VIEWPORT_ZOOM_SETTLE_MOST (gaps under VIEWPORT_ZOOM_GAP_LEAST are a glide's frames, not notches), so a slow
 * wheel isn't drawn anew between each notch. */
inline constexpr double VIEWPORT_ZOOM_SETTLE = 0.15;
inline constexpr double VIEWPORT_ZOOM_RHYTHM = 2.5;
inline constexpr double VIEWPORT_ZOOM_SETTLE_MOST = 0.5;
inline constexpr double VIEWPORT_ZOOM_GAP_LEAST = 0.05;
/* A full redraw of a view quicker than this (a 60 fps frame, ms) is drawn at each zoom step instead of its last
 * picture being held (viewport_canvas_frame's `quick`, viewport_zoom_held). */
inline constexpr double VIEWPORT_QUICK_MS = 1000.0 / 60.0;
/* A viewport's canvas from frame to frame: its plan, and whether the view is being zoomed. */
struct CanvasFrame {
  CanvasPlan plan;
  /* The view's zoom at the last frame, and when it last changed (seconds). */
  float zoom = 0.0f;
  double zoomed_at = -10.0;
  bool zooming = false;
  /* The gap between the wheel's last two notches (seconds; 0: none lately), VIEWPORT_ZOOM_RHYTHM. */
  double zoom_gap = 0.0;
  /* Where everything is drawn (SceneRenderer::content_bounds), when known: set before each frame's plan. */
  bool content_known = false;
  float2 content[2];
  /* The camera frame's corners at the last frame, and when they last changed (seconds): the camera moving (playing,
   * scrubbing, a locked view's pan). */
  float2 camera_corners[4];
  double camera_moved_at = -10.0;
  bool camera_moving = false;
  /* Its plan was kept last frame while the zoom went on or the camera moved (or it was waiting): the next plan made is
   * a rest's. */
  bool held = false;
  /* Still stale: a rest's new plan is due, but another viewport took this frame's turn (viewport_canvas_frame), so
   * its last picture is shown as it is meanwhile. */
  bool waiting = false;
  /* Zoomed out past its picture while the zoom goes on: the stand-in drawn ahead (viewport_canvas_frame's `warm`) is
   * shown in its place, the plan kept. */
  bool standing_in = false;
  /* Frames a rest's new plan has waited for its images to be made (viewport_canvas_frame's `ready`). */
  int preparing = 0;
};
/* How many frames a rest's new plan waits for its images to be made ahead, one a frame, before it is drawn anyway. */
inline constexpr int CANVAS_PREPARE_MOST = 24;
/* How long a viewport's canvas is left alone (no render) before the stand-in is drawn ahead (seconds). */
inline constexpr double STAND_IN_IDLE = 0.5;
/* The stand-in drawn ahead for a zoom out: a camera canvas some levels coarser than the view's (viewport_canvas_plan's
 * `coarser`), kept as `last` while it still serves. */
CanvasPlan viewport_stand_in_plan(const Document &doc, int width_px, int height_px,
                                  const Transform2D &document_to_pixels, const CanvasPlan &last, const float2 *content);
/* The next frame's: whether the view is being zoomed, by the view's own zoom (Camera detail's picture changes its zoom
 * only at a level, so by the picture's a wheel still turning would count as stopped a moment after each level, and
 * every drawing be made anew for it mid-zoom), and its plan after the last one (viewport_canvas_plan). A camera
 * canvas's is kept while the zoom goes on and it covers the view, and planned anew once the zoom stops; in Solid
 * (`solid`), also while the camera moves (playing, scrubbing) and it covers the view. At such a rest the new plan is
 * taken only with `may_rest` (this frame's turn, one viewport a frame); without it the last plan is kept while it
 * covers the view, `waiting`. Zoomed out past the picture, `warm` (the stand-in drawn ahead, fresh, or null) is shown
 * in its place while it covers the view (`standing_in`); otherwise a stand-in is planned. At its turn a rest's new
 * plan asks `ready` (when given) whether its images are there, made ahead one a frame by the renderer
 * (SceneRenderer::prepare_targets); until they are (CANVAS_PREPARE_MOST frames at most) the last picture, or `warm`
 * where only that covers the view, is shown as it is, `waiting`. `quick`: its last full redraw took under
 * VIEWPORT_QUICK_MS, so nothing is held while it zooms or the camera moves (each step planned and drawn as at a rest;
 * only a slow view shows its last picture meanwhile). Returns whether it took the turn (a rest's new plan, or its
 * images made). */
bool viewport_canvas_frame(const Document &doc, int width_px, int height_px, const Transform2D &document_to_pixels,
                           double now, CanvasFrame &frame, bool solid = false, bool may_rest = true,
                           const CanvasPlan *warm = nullptr,
                           const std::function<bool(const CanvasPlan &)> &ready = {}, bool quick = false);
/* Whether the last render is shown again: nothing it shows has changed (`unchanged`) and the view is where it was in
 * the picture (`same_view`), and it drew everything (`complete`) or, Camera detail's picture while the view is being
 * zoomed, drew what it could with drawings made for another zoom standing in: the zoom moves only the picture, which is
 * made anew once the zoom stops, not every frame meanwhile. */
bool viewport_canvas_kept(bool unchanged, bool same_view, bool complete, const CanvasFrame &frame);
/* Whether the last render is shown moved and scaled to the view instead of a render: nothing it shows has changed
 * (`still`), the view is being zoomed at its own pixels (not the camera's, whose picture viewport_canvas_kept keeps),
 * and the last image (`image_to_document`, its size) covers the view. Each step drawn would stamp every brushed line
 * again at the new size (a long Watery ink line, hundreds of milliseconds); it is drawn once the zoom stops. Not where
 * the view's last full redraw was `quick` (VIEWPORT_QUICK_MS): each step drawn. */
bool viewport_zoom_held(bool still, bool camera_pixels, const CanvasFrame &frame, const Transform2D &image_to_document,
                        int image_width, int image_height, int width_px, int height_px,
                        const Transform2D &document_to_pixels, bool quick = false);
/* Where a brushed line still being drawn is rendered (draw_live_brushed): on the canvas's own pixels, the camera's
 * when the canvas shows them (viewport_detail_image), so it looks as it will once the pen lifts; otherwise the view's.
 * `r_image_to_view` takes its image's pixels to the view's. Returns whether at the camera's pixels. */
bool viewport_live_line_image(const Document &doc, int width_px, int height_px, const Transform2D &document_to_pixels,
                              const Transform2D &layer_to_document, int *r_width, int *r_height,
                              Transform2D *r_layer_to_image, Transform2D *r_image_to_view);
/* Test hook: the picture a viewport lays over its canvas for `line` (draw_live_line's) being drawn on `layer`, as
 * draw_live_brushed renders it (premultiplied RGBA, rows from the bottom), `width` by `height` placed by
 * `layer_to_pixels`, by a renderer of its own. False: nothing rendered. */
struct VectorDrawing;
bool viewport_live_line_pixels(const Document &doc, const Layer &layer, VectorDrawing &&line, int width, int height,
                               const Transform2D &layer_to_pixels, std::vector<uint8_t> &r_rgba);
/* Test hook: runs an operator as the header's buttons do (on what it edits now). */
bool timeline_key_header_call(Context &C, const std::string &idname, const std::map<std::string, std::string> &args);
/* The Motion Path tool's proportional editing (the timeline's Motion Paths popover). */
void motion_path_proportional_settings(Context &C);
/* The Media layers whose clips have a row in the timeline now. */
std::set<uint64_t> timeline_media_layers_shown(Context &C);
/* The shape of `layer`'s drawing under `mouse` (in the layer's space), and its line there with how far along the
 * segment, picked where they show: posed by bones, a reference matching its original, as the wires are drawn. By the
 * drawing's own shapes, curves and segments. -1 and false: none within `radius`. */
int layer_shown_shape_pick(const Document &doc, const Layer &layer, float2 mouse, float radius);
bool layer_shown_segment_pick(const Document &doc, const Layer &layer, float2 mouse, float radius, ShapeEdge *r_edge,
                              float *r_t, float2 r_shown[4] = nullptr);
/* The right-click key menu's top level for timeline row `row` on `frame`: each item's label and whether it opens. */
std::vector<std::pair<std::string, bool>> timeline_key_menu_top(Context &C, int row, int frame);
bool timeline_key_press_simulate(Context &C, int row, int frame, int to_frame, bool ctrl, bool shift,
                                 bool double_click, bool ripple, bool alt, const std::string &typed);
/* The timeline's scroll bar dragged by `frames`: part 0 the bar (pans the view), 1 its left end, 2 its right end
 * (zooming that side, never closer than 10 frames). Returns the new view. */
std::pair<float, float> timeline_scrollbar_drag(float start, float end, int part, float frames);
/* The timeline's rows scrolled by `wheel` notches (two rows each, down for a negative wheel), held between the first
 * row at the top and the last at the bottom: `rows` rows `row_h` tall in a list `rows_h` tall. */
float timeline_rows_scrolled(float scroll, float wheel, float row_h, int rows, float rows_h);
/* Where the timeline drawn last had its last row's bottom and its scroll bar's top (tests). */
std::array<float, 2> timeline_last_row();
/* The timeline's frames shown, `start` to `end` over `width` units, moved by a trackpad's scroll and zoomed by its pinch
 * or a `ctrl` scroll around `at`, the pointer's place across them (0 to 1). */
void timeline_trackpad(float &start, float &end, float at, float width, const TrackpadScroll &scroll, float pinch,
                       bool ctrl, bool invert);
/* How many channels' rows the timeline's filters take away (its red "N hidden"). */
int timeline_hidden_count(Context &C);
/* Folds or opens a timeline row (`key`, its fold) as its arrow does: a row holding the pick is folded only
 * while the pick lasts, the project's fold left as it is; any other row's fold is the project's. */
void timeline_row_fold(const std::string &key, bool fold_default, bool holds_pick, bool open);
/* A toolbar button's tile, as ImGui takes it (viewport.cc): the Accent Color when its tool is in use, Toolbar Tile
 * Hover under the pointer, else Toolbar Tile. */
unsigned int toolbar_tile_fill(bool active, bool hovered);
/* The tool for the active layer's kind, as the viewport's tool bar picks it each frame (viewport.cc). */
void tool_follow_active_layer(Context &C);
/* Ctrl Tab's pie for the active layer: its slots, and the tool used before this one (-1: none), as it opens; while it
 * is open, the slot lit now, and whether a slot's list of tools is. */
struct ToolPieView {
  struct Slot {
    int tool = -1;
    std::string label;
    bool usable = false;
  };
  std::array<Slot, 8> slots;
  int last = -1, lit = -1;
  bool open = false, menu = false;
  float2 centre;
};
ToolPieView tool_pie_view(Context &C);
/* What letting go of a pie's key does: `hold`: it ends then in any case (Ctrl Tab's). `out`: the mouse is out of the
 * middle, `left_middle`: it ever was; `lit`: the item pointed at (-1: none), `lit_empty` a place with nothing in it;
 * `centre_picks`: the middle picks something. */
enum class PieLetGo { Nothing, Pick, PickMiddle, Cancel };
PieLetGo pie_let_go(bool hold, bool out, bool left_middle, int lit, bool lit_empty, bool centre_picks);
/* The same for row `row` as timeline_rows_list(as_shown=true) lists them; false when it doesn't fold. */
bool timeline_row_fold_at(Context &C, int row, bool open);
/* Clicking row `row`'s name for its path (a bone's or point's row shows its path, one shown at a time). */
bool timeline_row_path_show_at(Context &C, int row);
/* Clicks row `row`'s chain (as timeline_rows_list(as_shown=true) lists them): its Key Whole Drawing turned off,
 * an undo step. False when it has none. */
bool timeline_row_chain_at(Context &C, int row);
/* Clear Timeline's question before it deletes: "Delete all N keys on <Mainline or the action>?". */
std::string timeline_clear_question(Document &doc);
/* Paste Timeline's question when the timeline has keys: "Replace all N keys on <it> with the M keys copied from <the
 * copied timeline>?". */
std::string timeline_paste_question(Document &doc);

/* A row of the timeline's action menu, top to bottom (oanim.wm.action_menu_rows). */
struct ActionMenuRow {
  /* -1 Mainline, above the tabs; 0 the Actions tab; 1 the Bone actions tab (action bone actions and fixes). */
  int tab = 0;
  /* The bone layer it belongs to, and its name when it isn't the first one listed (a heading over its rows). */
  uint64_t rig = 0;
  std::string rig_heading;
  /* Its group in the Bone actions tab: the bone's name ("" for none) and what it is: 1 a bone, 2 a 2 Axis Controller,
   * 3 the fixes ("Fixes"). */
  std::string group;
  int group_kind = 0;
  /* The action; "" for a New row (`add`). */
  std::string name;
  bool add = false;
  /* Its arrow, by ControllerSide: a controller's side, or the way a bone's turn goes (Left counterclockwise, Right
   * clockwise); -1 for none. */
  int arrow = -1;
  bool full_turn = false;
  /* A bone's Slide X, Slide Y or Size action: how it plays ("Slides forward"), for the tooltip; "" for others. */
  std::string drive_tip;
  /* A fix's strength now; -1 for anything else. */
  float strength = -1.0f;
};
/* The rows, those whose name (or bone's name) has `filter` in it, any case. */
std::vector<ActionMenuRow> action_menu_rows(Document &doc, const std::string &filter);
/* The tab the menu opens on: the timeline being edited's, on the mainline the one used last. */
int action_menu_tab_opening(Document &doc);
/* An Alt click on `frame` of row `row` (as timeline_rows_list(as_shown=true) lists them), Shift held or not:
 * anim.timeline_stretch_pick on its channels. False when it did nothing. */
bool timeline_row_alt_click(Context &C, int row, int frame, bool shift);
/* Whether a press in a row (between keys) keys its channels there: a double-click, not with Alt held. */
bool timeline_double_click_keys(bool double_click, bool alt);
/* `as_shown`: folded rows as the project keeps them (else every row open). */
std::vector<TimelineRowInfo> timeline_rows_list(Context &C, bool as_shown = false);
/* Text editor, in text_editor.cc. */
void text_editor_draw(Area &area, Context &C);
/* Python console, in console.cc. */
void console_draw(Area &area, Context &C);

/* A header button that opens a popup menu of the same name, styled as a flat header
 * menu. Returns true while the menu is open; then call ImGui::EndPopup(). The menu drops
 * from under its button (never where the mouse was), and while one is open, moving onto another of the same header
 * opens that one instead. */
bool header_menu(const char *label);
/* header_menu's button alone, for a header that draws its menus later (ImGui::BeginPopup(label) there). */
void header_menu_button(const char *label);
/* Where a header menu `size` big opens for a button from `button_min` to `button_max` on a screen from `screen_min`
 * to `screen_max`: under the button, its left edges lined up; above it when there's no room below but there is above;
 * moved left to stay on the screen. */
ImVec2 header_menu_place(ImVec2 button_min, ImVec2 button_max, ImVec2 size, ImVec2 screen_min, ImVec2 screen_max);

}  // namespace oanim
