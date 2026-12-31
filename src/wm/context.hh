#pragma once

/* Context: what an operator or panel is working on right now. */

#include <algorithm>
#include <cstdint>
#include <functional>
#include <map>
#include <string>
#include <vector>

#include "anim/path_brush.hh"
#include "anim/sculpt.hh"
#include "anim/timing_curve.hh"
#include "assets/brushes.hh"
#include "core/math.hh"
#include "data/annotations.hh"
#include "data/document.hh"
#include "data/ink_stroke.hh"
#include "data/raster_mask.hh"
#include "data/raster_warp.hh"
#include "data/screen.hh"
#include "data/vector.hh"
#include "wm/pen_input.hh"

namespace oanim {

struct Document;
class UndoStack;

/* Arguments to an operator call by name, like the keyword arguments of a bpy.ops call:
 * oanim.ops.wm.open_mainfile(filepath="walk.oanim"). */
using OpArgs = std::map<std::string, std::string>;

/* Viewport tools, as on the toolbar (but for those used for one go, tool_one_go). */
enum class Tool {
  Select,
  SelectLayer,
  Cursor,
  Annotate,
  Draw,
  Shape,
  Knife,
  WeightSelect,
  WeightPaint,
  TransformBones,
  TransformPoints,
  Sculpt,
  /* Any layer: the box gizmo round it moves, turns and scales the layer itself (Transform Layer). */
  TransformLayer,
  /* A text layer's: typing in it, and where its lines wrap. */
  EditText,
  /* Motion paths (anim/motion_path.hh): click a dot to go to its frame, drag one to key it there. */
  MotionPath
};
/* Tools that only work on the setup frame (0): drawing and rigging. */
bool tool_setup_only(Tool tool);
/* Whether it works on the frame shown (Draw, Shape and the Knife in Edit Frame 0 too). */
bool tool_works_here(Tool tool, const Document &doc);

/* The Annotate tool's variants, picked from its flyout: notes (freehand, a straight line, the eraser) and
 * the drawing guides it makes and edits (data/annotations.hh). */
enum class AnnotateMode { Draw, Line, GuideLine, GuidePerspective, GuideGrid };
inline bool annotate_mode_is_guide(AnnotateMode mode)
{
  return mode == AnnotateMode::GuideLine || mode == AnnotateMode::GuidePerspective || mode == AnnotateMode::GuideGrid;
}

/* The selection modes (1 to 4): points, edges, whole shapes (a shape's own points, its sub shapes staying put) and
 * shape groups (a shape with every sub shape under it). */
enum class SelectMode { Point, Edge, Shape, ShapeGroup };
inline bool select_mode_shapes(SelectMode mode)
{
  return mode == SelectMode::Shape || mode == SelectMode::ShapeGroup;
}

/* The tools used for one go and then left, never kept picked: the Knife (K, the Vector menu) and Select Layer (the
 * Select menu). Neither is on the tool bar or in the tool pie. */
inline bool tool_one_go(Tool tool)
{
  return tool == Tool::Knife || tool == Tool::SelectLayer;
}

/* Settings shared by the viewport tools. */
struct ToolSettings {
  Tool tool = Tool::Select;
  /* The Select Layer tool's Pick: the layer clicked, or its outermost group (Auto-Select
   * Layer / Group). Alt-click picks the same way from any tool. */
  bool layer_pick_group = false;
  /* The Knife (K) and Select Layer are used for one go (tool_one_go): afterwards (or on Esc or right-click) the tool
   * they came from, tool_return, comes back. */
  bool tool_temporary = false;
  /* The tool last used with each kind of active layer (drawings, bone layers, groups, Media, text,
   * none): making that kind of layer active again picks it again. */
  Tool tool_for_layer_kind[7] = {Tool::Select, Tool::Select, Tool::Select, Tool::Select,
                                 Tool::Select, Tool::Select, Tool::Select};
  int tool_layer_kind = -1;
  /* The tools used with each kind of active layer, the last first, and the one now in use (tool_follow_active_layer):
   * Ctrl Tab's pie starts on the last one but the current. */
  std::vector<Tool> tools_recent[7];
  Tool tool_seen = Tool::Select;
  /* Toggle Sculpt: the tool to go back to from Sculpt, so the toggle goes back and forth. */
  Tool tool_before_sculpt = Tool::Select;
  Tool tool_return = Tool::Select;
  SelectMode select_mode = SelectMode::Point;
  /* Snap (the viewport header's magnet, Shift Tab): a moved point (G) snaps while it is on, and Ctrl turns it round
   * for the one move, snapping while it is off and moving freely while it is on (`snapping`). Saved with the file. */
  bool snap = false;
  /* What Snap lands on: other points (a move's grabbed point onto one near it), the only target for now. */
  bool snap_points = true;
  /* Grid spacing for Shift S's Selection and Cursor to Grid. */
  float grid_size = 0.1f;
  /* The Bezier Pen joins a new point to an existing one it is put on: its own, apart from Snap. */
  bool pen_join = true;
  /* Whether a moved point snaps now, Ctrl held or not. */
  bool snapping(bool ctrl) const
  {
    return snap != ctrl;
  }
  /* Style for new shapes and strokes. */
  Style style;
  /* What the Draw and Shape tools draw, picked from their flyouts on the tool bar. */
  DrawMode draw_mode = DrawMode::Freehand;
  /* The Draw button's kind while the Bezier Pen, a button of its own, is in use: what pressing Draw goes back to. */
  DrawMode draw_mode_last = DrawMode::Freehand;
  PrimitiveKind shape = PrimitiveKind::Box;
  /* The toolbar's Weight button: Weight Select or Weight Paint, whichever was used last. */
  Tool weight_tool = Tool::WeightSelect;
  /* The Sculpt tool on a raster layer (data/raster_warp.hh): its brush and header, a liquify brush. Radius in
   * screen pixels, each with a pen pressure switch; Strength (`warp_pressure`: how far Push's middle moves for the pen's
   * way) and Rate (how fast the brushes that work held still go) 0 to 1; the Falloff (Proportional Editing's curves); Twirl's and Pinch's way; Pin Edges; Show
   * Mesh. */
  RasterSculptBrush raster_sculpt_brush = RasterSculptBrush::Push;
  float warp_radius = 60.0f;
  bool warp_radius_pen = false;
  float warp_pressure = 0.5f;
  bool warp_pressure_pen = true;
  ProportionalFalloff warp_falloff = ProportionalFalloff::Smooth;
  float warp_rate = 0.6f;
  bool warp_twirl_ccw = false;
  bool warp_bloat = false;
  bool warp_pin = true;
  bool warp_mesh = false;
  /* The Annotate tool: which variant (Guide Line at first), Annotate Line's end styles, the colour and thickness
   * (screen pixels) new notes take, the header's Draw | Erase switch (Annotate and Annotate Line erase while it is
   * on) and the eraser's radius (screen pixels), and new perspective guides' vanishing points and lines. */
  AnnotateMode annotate_mode = AnnotateMode::GuideLine;
  AnnotationEnd annotate_start = AnnotationEnd::None;
  AnnotationEnd annotate_end = AnnotationEnd::Arrow;
  Color annotate_color = ANNOTATION_COLOR;
  float annotate_thickness = 3.0f;
  bool annotate_erase = false;
  float annotate_eraser_radius = 20.0f;
  int guide_points = 2;
  int guide_lines = 24;
  /* Fill closed freehand strokes and closed shapes ("auto fill"). */
  bool draw_fill = false;
  /* On a raster layer the Draw tool's brush takes paint away instead of laying it down (the header's Paint / Erase;
   * Ctrl or a pen's eraser end swaps it for a stroke). */
  bool raster_erase = false;
  /* The Select tool on a raster layer: its kind, how a pick joins the selection (the header's; Shift, Ctrl and both
   * choose another for one pick), the Box's shape, the Magic Wand's settings (Anti-alias the Lasso's too), and the
   * amounts Expand, Border, Feather and Smooth were last run with. */
  RasterSelect raster_select = RasterSelect::Box;
  RasterMaskMode raster_mode = RasterMaskMode::New;
  bool raster_circle = false;
  RasterWand raster_wand;
  /* The Draw tool's Fill Bucket. */
  RasterBucket fill_bucket;
  int raster_expand = 2, raster_border = 8, raster_feather = 6, raster_smooth = 4;
  /* The Shape tool's Grid: how many cells across and up. */
  int grid_columns = 3;
  int grid_rows = 3;
  /* Transform Layer shows the active layer's own grid across the viewport (Show Grid Lines). */
  bool layer_grid = true;
  /* The Transform Points and Transform Bones box: 0 Transform (move, turn, scale, shear, distort), 1 Warp (a grid of
   * `warp_cells` each way bending what's inside). */
  int gizmo_mode = 0;
  int warp_cells = 3;
  /* How strokes are made, set by picking a pen on the shelf (assets/draw_presets.hh; `draw_preset` names it), then
   * changed in the header. The Stroke Pen takes its Drawing settings from its brush (`style.brush`) instead: read
   * them with draw_ink. */
  InkSettings ink;
  std::string draw_preset = "Ink";
  /* What each pen on the shelf was changed to (by its name), kept while Open Animate runs, as sculpt_changes; a
   * Stroke Pen's brush too. */
  struct DrawPresetChanges {
    InkSettings ink;
    float line_width = 0.008f;
    BrushSettings brush;
    /* Whether that brush is the library's, not one saved in the file. */
    bool library = true;
  };
  std::map<std::string, DrawPresetChanges> draw_changes;
  /* The Stroke Pen's width and opacity as they last agreed with its brush's own (draw_brush_sync). */
  float draw_synced_size = -1.0f;
  float draw_synced_opacity = -1.0f;
  /* The preset each kind of pen last used (by DrawMode), so coming back to it brings it back. */
  std::map<int, std::string> draw_kind_preset;
  /* How wide the Fill Pen and the erasers are, in document units, as Style::line_width is the Stroke Pen's: not
   * the line width that shapes take. */
  float fill_size = 0.03f;
  /* The erasers cut only the selected shapes. They cut every drawing picked in the Layers editor (editable_layers),
   * with no switch for it; what else they do is each eraser's own, InkSettings::erase. */
  bool draw_erase_selected = false;
  /* Lines and erasers go along the drawing guides (data/guide_follow.hh). */
  bool draw_follow_guides = false;
  /* The Fill Pen's own pick of brush, apart from the Stroke Pen's (`style.brush`): only its shape counts
   * (fill_pen_brush). Read the one in use with tool_brush. As brush_preset_library, for it. */
  BrushSettings fill_brush;
  bool fill_brush_library = true;
  /* Join Same Colour: the Fill Pen's paint joins the fills of its colour it touches (drawing_fill_paint). */
  bool draw_join_fills = true;
  /* A stroke's ends join a point they end on. */
  bool draw_weld = false;
  /* A stroke's ends past the last line they crossed go. */
  bool draw_trim = false;
  /* The line's width as a circle round the mouse. */
  bool draw_cursor_circle = true;
  /* Stay Inside Line Art, for every brush: on a raster layer a stroke paints only inside the area the Line Art layers'
   * lines close around where it starts. On a vector layer it is Trim at Line Art: the line is cut there as the pen lifts
   * (gpu/line_art_trim.hh), and with `draw_trim_thin` narrowed where its side pokes out past the line art. */
  bool draw_stay_inside_line_art = false;
  bool draw_trim_thin = false;
  /* Hold to Shape: a freehand line held still at its end snaps to a straight line, or to an ellipse if it
   * came round to its start (draw.quick_shape). */
  bool draw_hold_shape = true;
  /* Use Pressure (the toggle at the right of the Draw tool's header, left of Options), over every pen and brush: off,
   * every stroke presses fully. On, a pen's pressure first goes through this curve (a Bezier from (0, 0) to (1, 1)
   * through its two handles), then the pen's or brush's own; and a mouse's comes from its speed as
   * `draw_mouse_pressure` says. */
  bool draw_pressure = true;
  float2 draw_pressure_curve_a = {1.0f / 3.0f, 1.0f / 3.0f};
  float2 draw_pressure_curve_b = {2.0f / 3.0f, 2.0f / 3.0f};
  MousePressure draw_mouse_pressure = MousePressure::None;
  /* The line brushes drawn with lately, the latest first (the brush button's Recently Used). */
  std::vector<BrushSettings> brush_recent;
  /* Where the Stroke Pen's brush (style.brush, its `preset` naming it) was loaded from or last kept: the asset
   * library (and the shelf's pens) or the project. The header's Size, Opacity and Stabilization are written back
   * there (brush.preset_update). */
  bool brush_preset_library = true;
  /* The saved brush being edited (the Edit Brush window), "" for none: the header's changes wait for its Save, so
   * they aren't written back meanwhile. */
  std::string brush_editing;
  /* The 2D cursor in document space. */
  float2 cursor;
  /* Weight Paint brush: radius in screen pixels, the weight it paints, how hard,
   * and how (0 Draw, 1 Add, 2 Subtract); Ctrl while painting subtracts. */
  /* Proportional editing (O), on points only: G R S drag the points around the
   * selection too, by the falloff, out to the size (document units; the wheel or Page Up and
   * Page Down change it while transforming). Connected Only: only along the curves. */
  bool proportional = false;
  ProportionalFalloff proportional_falloff = ProportionalFalloff::Smooth;
  bool proportional_connected = false;
  float proportional_size = 0.2f;
  float weight_radius = 50.0f;
  float weight_value = 1.0f;
  float weight_strength = 0.5f;
  /* Pen pressure scales Weight Paint's radius, strength and weight (the toggles joined to them). */
  bool weight_pressure_radius = false;
  bool weight_pressure_strength = true;
  bool weight_pressure_weight = false;
  int weight_mode = 0;
  bool weight_normalize = true;
  /* Selection Mask: paint only the selected points. */
  bool weight_mask = false;
  /* Sculpt tool (anim/sculpt.hh): the brush and its
   * settings, set by picking a preset on the shelf (assets/sculpt_presets.hh; `sculpt_preset` names
   * it), then changed in the header. Radius in screen pixels. Pen pressure can scale the radius and
   * the strength; Selected Only is a selection mask. */
  SculptBrush sculpt_brush = SculptBrush::Grab;
  std::string sculpt_preset = "Grab";
  /* What each brush on the shelf was changed to (by its name), kept while Open Animate runs, so a brush
   * keeps its settings: going back to it brings them back rather than its saved ones. */
  struct SculptBrushChanges {
    float radius = 60.0f;
    float strength = 1.0f;
    SculptFalloff falloff = SculptFalloff::Smooth;
  };
  std::map<std::string, SculptBrushChanges> sculpt_changes;
  float sculpt_radius = 60.0f;
  float sculpt_strength = 1.0f;
  SculptFalloff sculpt_falloff = SculptFalloff::Smooth;
  bool sculpt_pressure_radius = false;
  bool sculpt_pressure_strength = true;
  bool sculpt_selected_only = false;
  /* Surface Smooth's Lump Sensitivity, 0-1 (SculptDab::surface_sensitivity). */
  float sculpt_surface_sensitivity = 0.25f;
  /* Dyntopo (at the tool settings' right end): points added as a stroke needs them, on drawings without animation,
   * and with Decimate the ones the line doesn't need taken out after it, to within the Resolution: points per unit of
   * each layer's own space (SculptDab::resolution). */
  bool sculpt_dyntopo = false;
  bool sculpt_decimate = false;
  float sculpt_resolution = 50.0f;
  /* The Select tool's Decimate Curve (mesh.decimate): the Density it was last run with, the most points to keep per 100
   * canvas pixels of line. Below 0, not run yet: half what the selected points have, so a first click does something. */
  float decimate_density = -1.0f;
  /* The Motion Path tool's brush (its shelf), and each brush's own radius in screen pixels and strength (Shift's
   * brush, path_brush_shifted, uses its own). */
  PathBrush path_brush = PathBrush::Edit;
  PathBrushSettings path_brushes[PATH_BRUSH_COUNT];
  PathBrushSettings &path_brush_settings(PathBrush brush) { return path_brushes[int(brush)]; }
  const PathBrushSettings &path_brush_settings(PathBrush brush) const { return path_brushes[int(brush)]; }
  /* Edit's proportional editing of dots (on/off and falloff are the points', O and Shift O): how many frames either
   * side of the dragged dot slide with it. */
  float path_proportional_size = 3.0f;
  /* The Motion Path tool's Edit Layer: the layer itself edited (its origin's path, the Transform Layer box; no bone or
   * point picked, the timeline's teal on its transform rows); off, its bones and points (the teal never on its
   * position). */
  bool path_edit_layer = false;
  /* G R S and Snap work on the active layer as a whole: with the Transform Layer tool, and with the Motion Path tool's
   * Edit Layer (its paths are the layer's own, so its keys' G R S are too). */
  bool transforms_whole_layer() const
  {
    return tool == Tool::TransformLayer || (tool == Tool::MotionPath && path_edit_layer);
  }
  /* The timing chart's and the Path Timing graph's own reach (frames either side of a dragged dot that follow it,
   * proportional editing being always on there; 0 the dot alone), sized with the wheel while dragging. */
  float path_chart_size = 3.0f;
  float path_graph_size = 3.0f;
  /* Shift click's timing blend there (anim.motion_path_timing_blend), kept for the next click. */
  float path_blend_smoothing = 0.5f;
  int path_blend_repeat = 1;
  float path_blend_radius = 3.0f;
  /* The Path Timing graph's mode: Edit (its curve's points and handles) or Sculpt (Grab and Smooth on the curve). */
  bool path_graph_sculpt = false;
  TimingBrush path_timing_brush = TimingBrush::Grab;
  /* Each of its brushes' (Grab, Smooth) radius in frames and strength. */
  float path_timing_radius[2] = {2.0f, 2.0f};
  float path_timing_strength[2] = {1.0f, 0.5f};
  /* Lock X: the brushes move the curve up and down only, never in time. */
  bool path_timing_lock_x = false;
  /* The graph's Dyntopo: the brushes work on a finely sampled curve, made again with as few points as hold every
   * frame. Off, they move the curve's own points and handles. */
  bool path_timing_dyntopo = false;
  /* The graph's Decimate: the Ratio of the curve's points to keep it was last run with (half, the first time). */
  float timing_decimate_ratio = 0.5f;
};

/* A key press during a modal transform, by event name ("E", "RET", "ESC"). */
struct ModalKey {
  std::string type;
  bool ctrl = false;
  bool shift = false;
  bool alt = false;
};

/* The brush the Draw tool's pen draws with, and whether it is from the library: the Fill Pen's own, else the Stroke Pen's
 * (which the Shape tool's lines take too). */
inline bool tool_brush_is_fill(const ToolSettings &ts)
{
  return ts.draw_mode == DrawMode::FillPen && ts.tool != Tool::Shape;
}
inline BrushSettings &tool_brush(ToolSettings &ts)
{
  return tool_brush_is_fill(ts) ? ts.fill_brush : ts.style.brush;
}
inline const BrushSettings &tool_brush(const ToolSettings &ts)
{
  return tool_brush_is_fill(ts) ? ts.fill_brush : ts.style.brush;
}
inline bool &tool_brush_library(ToolSettings &ts)
{
  return tool_brush_is_fill(ts) ? ts.fill_brush_library : ts.brush_preset_library;
}
inline bool tool_brush_library(const ToolSettings &ts)
{
  return tool_brush_is_fill(ts) ? ts.fill_brush_library : ts.brush_preset_library;
}
/* The stabilizer the pen in use has: its brush's, or the Fill Eraser's own. */
struct StrokeSmoothing {
  int *stabilize_window, *wobble_filter, *wobble_expression;
};
inline StrokeSmoothing smoothing_shown(ToolSettings &ts)
{
  if (ts.draw_mode == DrawMode::FillEraser) {
    EraseSettings &e = ts.ink.erase;
    return {&e.stabilize_window, &e.wobble_filter, &e.wobble_expression};
  }
  BrushSettings &b = tool_brush(ts);
  return {&b.stabilize_window, &b.wobble_filter, &b.wobble_expression};
}
/* What it draws in: the tool's colours and width, with that brush (the Fill Pen's line, where one is shown, in its
 * fill's colour). */
inline Style tool_style(const ToolSettings &ts)
{
  Style style = ts.style;
  if (tool_brush_is_fill(ts)) {
    style.brush = ts.fill_brush;
    style.line = ts.style.fill;
    style.line_width = ts.fill_size;
  }
  return style;
}
/* The pen's settings as a stroke takes them: the Stroke Pen's Drawing settings are its brush's, over the tool's own
 * (Fidelity, Size Unit); the other pens' are the tool's. Use Pressure's, the tool's, over either. */
inline InkSettings draw_ink(const ToolSettings &ts)
{
  InkSettings ink = draw_mode_brushed(ts.draw_mode) ? ink_settings_from_brush(tool_brush(ts), ts.ink) : ts.ink;
  ink.pressure_off = !ts.draw_pressure;
  ink.tool_curve_a = ts.draw_pressure_curve_a;
  ink.tool_curve_b = ts.draw_pressure_curve_b;
  ink.mouse_pressure = ts.draw_mouse_pressure;
  return ink;
}
/* Changes them: the Stroke Pen's Drawing settings go to its brush, the rest to the tool (Use Pressure's kept as the
 * tool has them). */
inline void draw_ink_set(ToolSettings &ts, const InkSettings &ink)
{
  if (draw_mode_brushed(ts.draw_mode)) {
    ink_settings_to_brush(ink, tool_brush(ts));
    ts.ink.fidelity = ink.fidelity;
    ts.ink.size_view = ink.size_view;
    ts.ink.view_size = ink.view_size;
  }
  else {
    const InkSettings kept = ts.ink;
    ts.ink = ink;
    ts.ink.pressure_off = kept.pressure_off;
    ts.ink.tool_curve_a = kept.tool_curve_a;
    ts.ink.tool_curve_b = kept.tool_curve_b;
    ts.ink.mouse_pressure = kept.mouse_pressure;
  }
}

/* The Stroke Pen's brush keeps its own width and opacity (BrushSettings::draw_size and draw_opacity), and the tool's
 * (Style::line_width, the line colour's alpha) are them: whichever changed since they last agreed is taken by the
 * other, the brush's first (a brush just picked). A brush with no width of its own takes the tool's, and one with no
 * tip the Round tip. Run before a stroke and as the header is drawn. */
inline void draw_brush_sync(ToolSettings &ts)
{
  /* No new line is clipped as it is drawn: the tool trims it instead (only lines from before then keep this). */
  ts.style.brush.stay_inside_line_art = false;
  ts.fill_brush.stay_inside_line_art = false;
  brush_tip_required(ts.fill_brush);
  if (ts.draw_mode != DrawMode::Freehand) {
    return;
  }
  BrushSettings &b = ts.style.brush;
  brush_tip_required(b);
  if (!(b.draw_size > 0.0f)) {
    b.draw_size = ts.style.line_width;
  }
  if (b.draw_size != ts.draw_synced_size) {
    ts.style.line_width = b.draw_size;
  }
  else if (ts.style.line_width != ts.draw_synced_size) {
    b.draw_size = ts.style.line_width;
  }
  if (b.draw_opacity != ts.draw_synced_opacity) {
    ts.style.line.a = b.draw_opacity;
  }
  else if (ts.style.line.a != ts.draw_synced_opacity) {
    b.draw_opacity = std::clamp(ts.style.line.a, 0.0f, 1.0f);
  }
  ts.draw_synced_size = b.draw_size;
  ts.draw_synced_opacity = b.draw_opacity;
}

/* Window-manager state that operators may change. */
/* How wide a kind of pen draws. */
inline float &draw_width(ToolSettings &ts, DrawMode mode)
{
  return draw_mode_paints(mode) ? ts.fill_size : ts.style.line_width;
}
/* Half what a kind of pen draws across, in layer units where a screen pixel is `pixel` of them: its width, or
 * with Size Unit View its size on screen. */
inline float draw_half_width(ToolSettings &ts, DrawMode mode, float pixel)
{
  return ts.ink.size_view ? ts.ink.view_size * 0.5f * pixel : draw_width(ts, mode) * 0.5f;
}

struct WindowManager {
  bool background = false;
  /* The modifier whose Pieces or Spacing is being dragged (the layer it is on, its place there) and the UI frame it last
   * was: Show Points' dots show for it meanwhile. */
  uint64_t scrub_layer = 0;
  int scrub_modifier = -1;
  int scrub_frame = -1;
  bool quit_requested = false;
  /* Interface scale, 1.0 = 100%: the monitor's own scale times Preferences' Resolution Scale. */
  float ui_scale = 1.0f;
  float display_scale = 1.0f;
  /* The scale of the monitor the window has moved to (or its own, changed), taken up at the next frame; 0 for none. */
  float display_scale_wanted = 0.0f;
  bool ui_scale_changed = true;
  /* Set by render.render; the window renders the frame (it owns the OpenGL context). */
  bool render_requested = false;
  /* A render of the current frame to a PNG (oanim.wm.render_png): through the camera, `width` x
   * `height` (0: the document's), with guide layers too, and a clear background if asked. Done by the
   * window on its next frame. */
  struct RenderFile {
    bool pending = false;
    std::string path;
    int width = 0, height = 0;
    bool guides = false, transparent = false;
  } render_file;
  /* G or S over the timeline: it starts moving or scaling the selected keys. */
  char timeline_transform_request = 0;
  /* Ctrl Alt P over the timeline: a drag there sets the Preview Range. */
  bool timeline_preview_request = false;
  /* B over the timeline: the next drag there selects keys with a box, wherever it starts. */
  bool timeline_box_request = false;

  /* Animation playback, advanced by the main loop in real time. */
  bool playing = false;
  bool play_reverse = false;
  bool play_loop = true;
  /* Frame to return to when playback is cancelled with Esc. */
  int play_start_frame = 1;
  /* Play Path Range (Alt Space): playback loops over these frames instead of the animation's (0: not on). */
  int play_range_first = 0;
  int play_range_last = 0;
  /* Motion paths' Snapshot: their lines as they were, drawn faintly to compare an edit against (not saved). */
  std::vector<std::vector<float2>> path_snapshot;
  /* The frame Tab left for the setup frame (0), to go back to with Tab again. */
  int frame_before_setup = 0;
  uint64_t play_last_ns = 0;
  double play_frames_due = 0.0;

  /* Where the timelines' frames are on screen (set as they draw), so a file dropped on one starts on
   * the frame it lands on. */
  struct TimelineDropArea {
    float x0 = 0, y0 = 0, x1 = 0, y1 = 0;
    float first_frame = 0, frames_per_unit = 1;
    /* A Media layer's clips row: a file dropped on it becomes a clip of that layer (0: none). */
    uint64_t media_layer = 0;
  };
  std::vector<TimelineDropArea> timeline_drop_areas;

  /* Mouse events from oanim.wm.mouse_simulate (checking the UI from scripts), in the window's UI
   * units: one is given to ImGui each frame, so a press and its release land on different frames.
   * `button` -1 only moves the mouse. */
  struct SimulatedMouse {
    float x = 0.0f, y = 0.0f;
    int button = -1;
    bool down = false;
    /* Ctrl held with it (a magnet drag in the timeline, say). */
    bool ctrl = false;
    bool alt = false;
    bool shift = false;
    /* Wheel notches turned there (up positive). */
    float wheel = 0.0f;
    /* A pen's samples arriving with it (oanim.wm.mouse_simulate(pen=...)), in the window as ImGui counts:
     * a left press starts the pen's touch (its eraser end when `pen_eraser`), a release ends it. */
    bool has_pen = false;
    /* The pen's touch starts with this event though no press does: a tablet read through its own messages (WinTab)
     * can be heard after the press its touch made. */
    bool pen_down = false;
    bool pen_eraser = false;
    std::vector<PenSample> pen;
    /* A trackpad's gestures there (wm/trackpad.hh). */
    float scroll_x = 0.0f, scroll_y = 0.0f;
    bool scroll_natural = true;
    float pinch = 0.0f;
    bool double_tap = false;
  };
  std::vector<SimulatedMouse> mouse_simulated;
  /* The mouse is where the last simulated event put it, until the real one moves: it counts as over
   * the window then, though the real one may be outside it. */
  bool mouse_simulating = false;
  /* Where the last simulated event put the mouse, and whether it left a button down: a simulated drag
   * keeps the mouse there each frame, whatever the real one does, and never warps the real cursor. */
  float mouse_simulated_x = 0.0f, mouse_simulated_y = 0.0f;
  bool mouse_simulated_held = false;

  /* Active workspace tab, and how many there are. */
  int workspace_index = 0;
  int workspace_count = 1;
  /* Set by screen.workspace_rename: the app takes the names from `screen`. */
  bool workspace_renamed = false;
  /* Set by screen.workspace_move: from and to, in order; workspace_index is moved already. */
  std::vector<std::pair<int, int>> workspace_moves;
  /* Where each workspace's tab was last drawn (x0, y0, x1, y1), and the one whose name is being typed (-1: none): tests. */
  std::vector<std::array<float, 4>> workspace_tabs;
  int workspace_renaming = -1;

  ToolSettings tool_settings;
  /* Set by transform.* operators; the viewport under the mouse runs the modal transform:
   * 'G' move, 'R' rotate, 'S' scale, 'E' extrude then move. */
  char transform_request = 0;
  /* The move asked for follows Duplicate Bones (Shift D): the drag ends as that operator with the move, so its
   * Keyframes stays adjustable. */
  bool transform_from_duplicate = false;
  /* B over the viewport: the next drag there selects with a box, whatever the tool. */
  bool select_box_request = false;
  /* The workspaces as they are shown (the app keeps it up to date; without a window, as the file had them), and what
   * the app does about them next: put back `screen` (a file that has its own opened) or the default ones (New). */
  Screen screen;
  enum class ScreenLoad { None, File, Default };
  ScreenLoad screen_load = ScreenLoad::None;
  /* The viewport (Area::id) the mouse was last over, whose shading mode and overlays the document holds
   * (viewport_draw), and the UI frame it last drew. */
  int viewport_active = 0;
  int viewport_active_frame = 0;
  /* Set by view.overlays_toggle (Alt Z): the viewport under the mouse shows or hides its
   * overlays. */
  bool overlays_toggle_request = false;
  /* Set by the view.camera_* and view.frame_* operators (View menu, 0, Ctrl Alt 0, Home, Shift Home): what the
   * viewport last used (viewport_active) does next as it draws (area_view_request in editors/camera_view.hh). */
  ViewRequest view_request = ViewRequest::None;
  /* Local View (/ or Numpad /): the layers the viewport last used (viewport_active) shows alone, or
   * empty for all; each viewport has its own (Area::local_view, swapped in while it draws). The view stays where it
   * is. Not undone, as a view; saved with each viewport's workspace (ScreenArea::local_view). */
  std::vector<uint64_t> local_view;
  /* Set by screen.redo_last (F9): the ViewportActionPanel opens, or folds if open. */
  bool action_panel_toggle_request = false;
  /* A Properties tab to show (oanim.wm.properties_tab), taken by the next Properties editor drawn
   * (-1: none): 0 Document, 1 Layer, 2 Drawing or Armature, 3 Modifiers, 4 Bone Constraints, 5 Reference. */
  int properties_tab_request = -1;
  /* A property to show in the Properties editor (picked from a key in the timeline): the panel
   * holding it opens, and its row is scrolled to and flashes blue for a second. `layer` 0: none. */
  struct PropertiesFlash {
    uint64_t layer = 0;
    std::string path;
    /* The panel to open ("" for none). */
    std::string panel;
    /* Since it was found (ImGui time; below 0 until a Properties editor drew it). */
    double start = -1.0;
    int frames = 0;
    bool seen_properties = false;
  } properties_flash;
  /* The item of the timeline's Keyed Here list under the mouse: the viewport outlines its bone or
   * points (`layer` 0: none). Set by the timeline each frame. */
  struct KeyedHover {
    uint64_t layer = 0;
    std::vector<std::string> paths;
    /* Layers to outline whole: a Draw Order bar's layer and the one it's drawn in front of or behind. */
    std::vector<uint64_t> boxes;
  } keyed_hover;
  /* A menu a key asked for, opened at the mouse by the editor under it ("bone_parent_set"). */
  std::string menu_request;
  /* In Front Of... / Behind... (layer.draw_order_pick): waiting for a click on the layer to go in
   * front of (mode 1) or behind (-1); `layers` move. `hover`: the layer under the mouse, shown
   * as the result while pointing. */
  struct DrawOrderPick {
    int mode = 0;
    std::vector<uint64_t> layers;
    uint64_t hover = 0;
    /* The eyedropper is on for it. */
    bool started = false;
  } draw_order_pick;
  /* A mask card's View button, while held: the viewport shows `layer`'s mask after its row `upto`
   * in black and white instead of the drawing (the lines' mask with `lines`, else the fills').
   * `frame` is the UI frame it was last held on (it stops a frame after it's let go). `step`, a masking
   * area's own (MaskStep::order): that card as far as that area. */
  struct MaskPreview {
    uint64_t layer = 0;
    bool lines = false;
    int upto = -1;
    int frame = -10;
    int step = -1;
  } mask_preview;
  /* Envelope's Range slider, while dragged: the viewport tints what `modifier` of `layer` reaches; its Blend slider (or a
   * Points mesh's): where the sides share; Points' Falloff: where the mesh's lines share. `frame` as above. */
  struct DeformRangePreview {
    enum class What { Range, Blend, Falloff };
    uint64_t layer = 0;
    int modifier = -1;
    int frame = -10;
    What what = What::Range;
  } deform_range_preview;
  /* The masking area under the mouse in the Masking tab, for mask.area_delete_hovered (`layer` 0: none). */
  struct MaskAreaHover {
    uint64_t layer = 0;
    int card = 0, step = 0, child = -1;
  } mask_area_hover;
  /* The guide line under the mouse with a guide tool (-1: none), and that X or Delete just took a guide. */
  int guide_hover = -1;
  bool guide_deleted = false;
  /* The active masking area: `step` -1 is the base, `child` >= 0 one inside that group. */
  struct MaskAreaPick {
    uint64_t layer = 0;
    int card = 0, step = -2, child = -1;
  } mask_area_pick;
  /* The picked masking areas of that mask, as the Layers editor's picked layers, each (step << 8) | (child + 1). */
  std::vector<int> mask_area_rows;
  /* The mask card Copy Mask took (none or one), for Paste Mask. */
  std::vector<LayerMask> mask_clipboard;
  CopiedLayers mask_clipboard_layers;
  /* The Masking tab is showing: its keys work. */
  bool mask_tab_shown = false;
  /* Inside... / Outside... (mask.pick): waiting for a click on the layer to mask `layers` with;
   * `index` >= 0 adds it to that mask of theirs instead of a new one. */
  struct MaskPick {
    bool active = false;
    /* The new row's mode (a MaskMode identifier), or empty: Add for a first row, Subtract of the
     * outside after. `verb`, or what it does to the card's shape (a MaskVerb identifier). */
    std::string mode;
    std::string verb;
    /* A new card's kind (SHAPE or ALPHA), or empty for the layer's own default. */
    std::string kind;
    /* Clip to Layers (mask.clip_to_layers) on the layer clicked, instead of a mask of its own. */
    bool clip = false;
    /* A new step goes in this group of the card, not on top. */
    int group = -1;
    /* `index` >= 0: a new step of that card; with `step` >= 0 too, that step's layers. */
    int index = -1;
    int step = -1;
    std::vector<uint64_t> layers;
    bool started = false;
    /* With Shift held several layers are picked: the new card each of `layers` got from the first (layer id, the card's
     * place), which the next ones go into. */
    std::vector<std::pair<uint64_t, int>> made;
  } mask_pick;
  /* P > Pick Layer (mesh.move_to_layer): waiting for a click on the drawing to move the selection into. */
  struct MovePick {
    bool active = false;
    bool started = false;
    /* The drawing under the mouse (viewport or Layers editor) and the UI frame it was, lit up while picking. */
    uint64_t hover = 0;
    int hover_frame = -10;
    std::string hover_name;
    /* Pick Bone (P with bones picked): the bone under the mouse, of bone layer `hover`, and picking bones at all. */
    bool bones = false;
    uint64_t hover_bone = 0;
  } move_pick;
  /* The drawings moved into last (P's list puts them first), the latest first. */
  std::vector<uint64_t> move_to_layer_recent;
  /* The bone groups P moved bones into, last first. */
  std::vector<uint64_t> move_to_group_recent;
  /* A mask chip under the mouse in the Layers editor: its layers are outlined in the viewport. */
  std::vector<uint64_t> mask_hover;
  /* Those layers named alone, not "inside" or "outside": a Collections row's members, not a mask's. */
  bool mask_hover_plain = false;
  /* Layers a mask's field in Properties names, under the mouse: highlighted in the Layers editor.
   * Set with the ImGui frame it was set on, as editors draw in any order (shown for that frame and
   * the next). */
  std::vector<uint64_t> layers_hover;
  int layers_hover_frame = -10;
  /* A material under the mouse in the Shape panel's list: the viewport outlines its shapes (set with
   * the ImGui frame it was set on). */
  uint64_t material_hover = 0;
  int material_hover_frame = -10;
  /* Show Active (. over the Layers editor): the layer whose row the Layers editors scroll to (its
   * row flashes for a moment), and a count of the requests, so each is taken once. */
  /* The asset shelf: the tile whose name opens for typing (a duplicate just made), else 0. */
  uint64_t shelf_rename = 0;
  uint64_t layers_show_active = 0;
  uint64_t layers_show_active_serial = 0;
  /* Mouse position in document space while over a viewport, for operators that act at the
   * mouse (L select linked). */
  float2 mouse_document;
  bool mouse_in_viewport = false;
  /* A viewport is running a modal transform; key presses go to it instead of the keymaps. */
  bool modal_running = false;
  /* What runs is only B's box, in the viewport or the timeline: the document stays as it is till the box is let go. */
  bool box_selecting = false;
  /* Text is being typed on the canvas (editors/text_tool.hh): the keys are its, not shortcuts. */
  bool text_editing = false;
  /* Keys pressed while it runs, in the order they arrived. The transform reads these rather
   * than ImGui's key state: ImGui spreads a click and a key that land in the same frame over
   * two frames, so a quick click then E would end the transform before ImGui showed it the E,
   * while the keymap had already passed the E over because the transform was running. */
  std::vector<ModalKey> modal_keys;
  /* Latest pen pressure, 0-1 (1 for a mouse). */
  float pen_pressure = 1.0f;
  /* The pen is near the tablet, and its eraser end is the one down (or its eraser button held). */
  bool pen_near = false;
  bool pen_eraser = false;
  /* The pen moved the cursor last, not the mouse since. */
  bool pen_last = false;
  /* The mouse's last press or move came from a finger on a touch screen (Windows makes them into mouse input). */
  bool touch_input = false;
  /* F, Shift F or R with the Sculpt tool: the viewport sets the brush's radius ('R'), its strength ('S') or Dyntopo's
   * Resolution ('D') with the mouse until a click. */
  char sculpt_adjust_request = 0;
  /* The same for the Motion Path tool's brushes ('R' radius, 'S' strength). */
  /* The Motion Path tool's Edit: the dots selected between keys (each its target and frame; keys selected are the
   * timeline's), and what its shortcuts ask the viewport to start: Alt S scaling the timing around the selection,
   * G R S on the selected keys ('G', 'R', 'S'). */
  std::vector<std::pair<MotionPathTarget, int>> path_dots;
  /* The timings with a stretch picked in their timeline rows and no path shown: a channel's (MotionPathTarget::channel) or
   * a whole drawing's. Their dots are in `path_dots` too. Each let go of once nothing on it is picked, and all of them once another layer or bone is
   * made active (`path_channels_layer`, `path_channels_bone`) or another path chosen. */
  std::vector<MotionPathTarget> path_channels;
  uint64_t path_channels_layer = 0, path_channels_bone = 0;
  /* The one path shown (Document::path_show_all off): the one chosen ([ ], the header's or popover's list, a timeline
   * row), while the active layer and its active bone stay as they were then (`path_active_layer`, `path_active_bone`);
   * else the active bone's, see motion_path_active. */
  bool path_active_set = false;
  MotionPathTarget path_active;
  uint64_t path_active_layer = 0, path_active_bone = 0;
  /* Paths shown beside the chosen one while they keep picks: stretches Shift Alt clicked in another path's timeline
   * row, so several bones' stretches stay picked together. Let go with the choice (another path chosen, another bone
   * or layer made active) and each once nothing on it is picked. */
  std::vector<MotionPathTarget> path_also_shown;
  /* The path handles and control points picked: handles never with keys, dots or other path things (a pick of one
   * kind drops the others), control points with keys too (L, Shift click); G R S, V and X act on them. The bones and
   * points traced stay picked, as they make the paths show. */
  std::vector<MotionPathHandlePick> path_handle_picks;
  /* The path under the mouse in the hovered viewport, as last drawn (the Motion Path tool's Edit), for L: what it
   * traces and the dot or key's frame, or a control point's stretch's end key (`path_under_end`, else 0). */
  bool path_under = false;
  MotionPathTarget path_under_target;
  int path_under_frame = 0;
  int path_under_end = 0;
  /* With a control point: which of its stretch's (Key::path_controls). */
  int path_under_control = -1;
  /* The dot under the mouse in the viewport or the timeline's timing chart, so the other rings it too: set each frame
   * it is hovered (`path_hover_tick` the ImGui frame it was), stale a frame later. */
  MotionPathTarget path_hover_target;
  int path_hover_frame = 0;
  int path_hover_tick = -10;
  /* The Path Timing panel's stretch: of the last thing a dot or key was picked on, the stretch ending on
   * `path_timing_end` (0: the one the frame shown is in); see motion_path_timing_stretch. */
  MotionPathTarget path_timing_target;
  int path_timing_end = 0;
  /* The frame shown when it was picked or stepped to: once the frame changes the panel follows it again. */
  int path_timing_frame = 0;
  /* Stepped to by the panel's arrows with nothing picked, so shown by itself; a stretch picked on isn't any more once it
   * is let go of, and the panel shows the playhead's, as the key header and the rows do. */
  bool path_timing_stepped = false;
  /* The Path Timing graph: the mouse over it (the timeline clears it each redraw, the graph sets it), so its keys come
   * before the timeline's; its Edit mode's picked curve point (-1: none), of the stretch ending on
   * `path_timing_point_end` of `path_timing_point_target`; F's request to size its Sculpt brush. */
  bool path_graph_hovered = false;
  /* The ImGui frame a Path Timing graph last said so: with two of them open, the second drawn leaves it be. */
  int path_graph_hovered_frame = -10;
  MotionPathTarget path_timing_point_target;
  int path_timing_point_end = 0;
  int path_timing_point = -1;
  /* Its Edit mode's picks on that same stretch, points and handles (`path_timing_point` the active one, the Point row's);
   * the graph under the mouse (its thing and stretch's end, for A and Alt A); G R S's request (0: none). */
  std::vector<TimingPick> path_timing_picks;
  MotionPathTarget path_graph_target;
  int path_graph_end = 0;
  char path_graph_transform_request = 0;
  bool path_graph_resize_request = false;
  bool path_scale_request = false;
  /* Alt S over the timeline: the timing chart scales the timing around the ticks and keys picked. */
  bool path_chart_scale_request = false;
  char path_keys_request = 0;
  /* G with Edit Timing: the viewport slides the dots picked with the mouse. */
  bool path_dots_request = false;
  char path_adjust_request = 0;
  /* The same for the Draw tool: the line's width ('R') or opacity ('S'). */
  char draw_adjust_request = 0;
  /* Shift Space or the header's pen button: the viewport shows the pens at the mouse. */
  bool draw_popup_request = false;
  /* The last stroke, for the Fidelity readout. */
  InkStroke draw_last;
  bool draw_last_closed = false;
  /* The line the pen just drew, for draw.stroke_finish to add, and add again trimmed otherwise. */
  InkStroke draw_finishing;

  /* The .oanim file the document was opened from or saved to; empty for a new document. */
  std::string filepath;
  /* That file's time and size as this window opened or saved it (another window may save over it). */
  std::pair<int64_t, uint64_t> file_stamp;
  /* UndoStack::change_count() when the document was last saved or opened, and autosaved. */
  uint64_t saved_change = 0;
  uint64_t autosaved_change = 0;
  /* An operator that would lose unsaved changes (New, Open, Quit) waits here while the
   * window asks whether to save first; it then runs again with confirmed=1. */
  std::string confirm_operator;
  OpArgs confirm_args;
  /* What goes on once a save that waits there is done (quitting, say). */
  std::function<void()> confirm_then;
};

struct Context {
  Document *document = nullptr;
  UndoStack *undo = nullptr;
  WindowManager *wm = nullptr;
  /* Keymap name of the editor under the mouse, e.g. "Viewport". */
  std::string area_type = "Window";
  /* Keymap name of the editor being drawn right now ("" between editors): where an operator picked
   * from its menus runs, whatever is under the mouse (the menu). */
  std::string drawing_area;
  /* Text shown in the text editors; text.* operators act on it. */
  std::string text_name;
  /* Arguments of the operator running now. */
  const OpArgs *op_args = nullptr;
  /* A script runs the operator, not a key, a click or a menu. */
  bool by_script = false;
  /* Values the running operator chose for options it wasn't given (see op_arg_used). */
  OpArgs *op_args_used = nullptr;
  /* The undo step's name, set by an operator that says what it did ("Hand In Front Of Torso");
   * empty: the operator's name. */
  std::string undo_name;
};

/* An argument of the running operator, or `fallback` when it wasn't given. */
std::string op_arg(const Context &C, const std::string &name, const std::string &fallback = "");
/* Whether the running operator was given `name`. */
bool op_has_arg(const Context &C, const std::string &name);
/* True for "1", "True" and "true". */
bool op_arg_bool(const Context &C, const std::string &name);
/* Number arguments (given as text, "0.5"), or `fallback` when missing or not a number. */
int op_arg_int(const Context &C, const std::string &name, int fallback);
float op_arg_float(const Context &C, const std::string &name, float fallback);

}  // namespace oanim
