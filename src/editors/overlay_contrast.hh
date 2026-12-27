/* Overlays that pick their colour by what is drawn under them: a vector wire, a point, a motion path's line is its
 * usual colour, and only where that is hard to see against the drawing under it does that piece take a lighter
 * colour (over something darker) or a darker one (over something lighter). The colours are the Preferences'. */

#pragma once

#include <cstdint>
#include <functional>
#include <string>
#include <utility>
#include <vector>

#include "core/math.hh"

namespace oanim {

/* The canvas as the viewport last drew it, read back for the overlays to look under themselves. */
struct CanvasSample {
  /* Bottom row first (as the GPU reads them: no flipping), RGBA 8 bits each, premultiplied. */
  std::vector<uint8_t> rgba;
  int width = 0, height = 0;
  /* Document space to the image's pixels (y up from its bottom row). */
  Transform2D document_to_pixels;
  /* What shows where nothing is drawn. */
  Color background;
  /* Changes whenever the pixels do. */
  uint64_t serial = 0;
  /* The colour shown at `at` (document space): the canvas over the background. False off the image. */
  bool at(float2 at, Color &r) const;
};

/* A fingerprint of a canvas read back: its pixels, size, place and background. The same picture drawn again (a click
 * that only picked something) has the same one, so the overlays' colours aren't worked out again. */
uint64_t canvas_hash(const std::vector<uint8_t> &rgba, int width, int height, const Transform2D &document_to_pixels,
                     const Color &background);

/* Whether the viewport reads its canvas back now (at `now`, seconds): once what it shows has held still since
 * `changed_at`, at most every CANVAS_READ_SETTLE; while it keeps changing, now and then; never while `pressed` (a line
 * being drawn or a drag, even over a scene holding still). Each read copies a picture the size of the view and looks it
 * over, a frame's worth in two pieces, so reading as a line grows made it grow in jumps. The overlays keep the
 * last read meanwhile. */
inline constexpr double CANVAS_READ_SETTLE = 0.15, CANVAS_READ_CHANGING = 1.0;
/* The canvas is read this many times smaller each way (each pixel the average of those it covers): a whole view's
 * pixels took a frame to copy out when the read began and another when it was taken. The overlays' colours, a lighter
 * or darker one where the picture under them is too like them, read as well from it. */
inline constexpr int CANVAS_READ_SHRINK = 2;
bool canvas_read_due(double now, double changed_at, double read_at, bool pressed);
/* What the last canvas read back shows at `at` (document space), as the overlays see it; false with none read yet. */
bool canvas_now_at(float2 at, Color &r);

enum class ContrastPick : uint8_t { Base, Lighter, Darker };

/* Which colour reads over `under`: `base`, unless the two are hard to tell apart; then the lighter one over something
 * darker than `base`, the darker one over something lighter. `previous` (the piece before it along a line) keeps an
 * alternative until the contrast is clearly enough again, so a borderline stretch doesn't speckle. */
ContrastPick contrast_pick(const Color &under, const Color &base, ContrastPick previous = ContrastPick::Base);

/* A piece of a line and the colour it takes. */
struct ContrastPiece {
  float2 a, b;
  ContrastPick pick = ContrastPick::Base;
};
/* The line through `points` in pieces about `piece` long (in the points' units), each picked by what `under` says is
 * at its middle (none: `base`). Appended to `out`. */
void contrast_pieces(const std::vector<float2> &points, float piece,
                     const std::function<bool(float2, Color &)> &under, const Color &base,
                     std::vector<ContrastPiece> &out);

/* 0xRRGGBB as a colour. */
Color color_from_rgb(uint32_t rgb);
/* The colours overlays take (the Preferences'). */
struct ContrastColors {
  Color base, lighter, darker;
  const Color &of(ContrastPick pick) const
  {
    return pick == ContrastPick::Lighter ? lighter : pick == ContrastPick::Darker ? darker : base;
  }
};
ContrastColors wire_colors();
ContrastColors path_colors();
/* For a colour of its own (a path's set colour): itself, a lighter and a darker one. */
ContrastColors contrast_colors_of(const Color &base);

struct Document;
struct Layer;
struct MotionPath;
struct Context;

/* Test hook: what the overlays key a layer's own drawing by (its fingerprint, kept while its revision is, and what
 * is picked in it): a pick that changes it, with or without a new revision, makes the overlays again. */
uint64_t overlay_drawing_identity_test(const Layer &layer);

/* Test hook: what a Select-tool press at document point `at` grabs (zoom: pixels per unit, the view centred on 0), as
 * (layer id, points); with `drag`, picked as dragging it picks, every edited layer's selected points then. */
/* What a left press with the Motion Path tool's Edit brush does, from what is under it: a path handle; the path (a
 * key or dot); on the dot of the frame shown over the bone or point it traces, a drag moves the path and a click picks
 * that; off the paths, a bone or point is picked; else the path selection clears. */
enum class PathPress { Handle, Path, Pick, Deselect };
PathPress motion_path_press_kind(bool on_handle, bool on_path, bool thing_under);
/* Whether a left press on a path's key (`on_key`) or dot is the brush's to take: Edit Path takes the keys, and Alt's
 * presses anywhere on the path (a key, control point or breakdown added); Edit Timing (`timing`) only the dots, never
 * with Alt. One not taken passes to what lies under it (a double click still goes to its frame). */
bool motion_path_press_taken(bool timing, bool on_key, bool alt);
/* Test hook: the Motion Path tool's pick at document point `at` (zoom pixels a unit): whether a bone or point is
 * there, and with `apply` picks it (`extend` adds). */
bool motion_path_pick_test(Context &C, float2 at, float zoom, bool extend, bool apply);
/* The Transform Layer box's drag done (also Edit Layer's in the Motion Path tool): its undo step, keyed there. */
void layer_gizmo_finish(Context &C, const char *name);
/* Test hooks: Transform Layer's box round the layers it is on (its space's turn in degrees, its corners and pivot in
 * that space), and a drag of it, from one document point to another: `mode` G, R, S (a `handle`, 0-3 the corners from
 * bottom left anticlockwise, 4-7 the sides, bottom, right, top, left), K (shear, `handle` 4-7) or P (the pivot). */
struct LayerBoxValues {
  std::vector<uint64_t> layers;
  float turn = 0.0f;
  float2 lo, hi, pivot;
};
LayerBoxValues layer_box_test(Context &C);
bool layer_box_drag_test(Context &C, char mode, int handle, float2 from, float2 to, bool shift, bool alt, bool ctrl);
/* Test hook: the mouse and keys on the Transform tool picked's box, a frame each, in the background (an 800 by 600
 * viewport, the document's origin in its middle, 100 pixels a unit), and what each frame showed: the handles (bottom
 * left, top left, top right, bottom right, left, right, top, bottom), knob and pivot on screen, the handle in Distort's
 * colour (-1), the readout, the cursor, and what a turn stopped on (-1 nothing, else how many places it fits). Nothing
 * with a window. */
struct BoxTestInput {
  float x = 0.0f, y = 0.0f;
  bool down = false, ctrl = false, shift = false, alt = false, escape = false;
  float seconds = 1.0f;
};
struct BoxTestShown {
  bool drawn = false;
  std::vector<float2> handles;
  float2 knob, pivot;
  int distort = -1;
  bool distort_line = false;
  std::string readout, cursor;
  float cursor_degrees = 0.0f;
  int stop = -1;
};
std::vector<BoxTestShown> box_gizmo_test(Context &C, const std::vector<BoxTestInput> &inputs);
/* Test hook: G, R or S (`kind`) on the selected points started with the mouse at the first place, then the mouse at
 * each place a frame (an 800 by 600 viewport, as box_gizmo's), a right click after the last if `cancel`, and what each
 * frame asked of the cursor (wm/cursor.hh: -1 nothing, 0 the four arrows, 1 hidden), the box it wraps in, how many
 * vertices the helpline drew, and whether the modal still runs. */
struct ModalCursorShown {
  int grab = -1;
  float lo_x = 0.0f, lo_y = 0.0f, hi_x = 0.0f, hi_y = 0.0f;
  int drawn = 0;
  bool running = false;
};
std::vector<ModalCursorShown> modal_cursor_test(Context &C, char kind, const std::vector<float2> &places, bool cancel);

/* The Draw tool's cursor (tests) for a brush `half` pixels out, a line being `drawn` or not: whether the mouse's arrow is
 * hidden and how many corners were drawn for the brush's own. */
struct BrushCursorShown {
  bool hidden = false;
  int drawn = 0;
  /* The way (radians, y up) the mouse was taken to move. */
  float way = 0.0f;
};
/* (After the mouse has gone through `moves`, screen pixels.) */
/* The half size (screen pixels) the brush's cursor was last drawn at (tests). */
float brush_cursor_last();
BrushCursorShown brush_cursor_test(Context &C, float half, bool drawn, const std::vector<float2> &moves = {});
/* Test hook: whether a point, shown handle or (outside Points mode) line of the drawings being edited is at `at`. */
bool motion_path_vector_under_test(Context &C, float2 at, float zoom);
/* The motion path dots' hover while things move: `moving` now (returned); after a move the ghost of the hovered
 * dot's frame waits (path_hover_quiet) until the mouse leaves where it ended. */
bool path_hover_quiet_update(bool moving, float2 mouse);
bool path_hover_quiet();
/* Test hooks: what a Select tool press at a document point takes ("HANDLE", "POINT" or ""), and its click there. */
const char *select_press_takes_test(Context &C, float2 at, float zoom);
/* Test hook: where the viewport shows each handle's end of a curve (in, out), layer space as posed. */
std::vector<std::pair<float2, float2>> handle_ends_shown_test(Context &C, const Layer &layer, int curve);
/* Test hook: where the viewport draws each of a layer's points, in layer space as posed. */
std::vector<float2> points_shown_test(Context &C, const Layer &layer);
void select_click_test(Context &C, float2 at, float zoom, bool shift = false, bool ctrl = false);
/* Test hook: the Select tool's press on a bone layer's controller knob (true when it was on one), or the Transform
 * tool's click on its bones (Shift adds), at a document point, on the active bone layer. */
bool bone_press_test(Context &C, float2 at, float zoom, bool transform_tool, bool shift);
bool bone_rotate_drag_begin_test(Context &C, float2 at);
bool bone_rotate_drag_update_test(Context &C, float degrees);
bool bone_rotate_drag_end_test(Context &C, float degrees, bool confirm);
bool bone_drag_begin_test(Context &C, float2 at, float zoom, bool alt);
bool bone_drag_update_test(Context &C, float2 to, bool alt);
bool bone_drag_end_test(Context &C, float2 to, bool confirm);
/* Test hooks: the Bezier Pen's press (false when the active layer can't take it), its new point's drag and release. */
bool pen_press_test(Context &C, float2 at, float zoom, bool alt);
void pen_drag_test(Context &C, float2 to, bool alt);
void pen_release_test(Context &C, bool alt);
/* Properties' Selected Points (properties.cc): what it shows (the Drawing tab's drawings with a bone layer worked in,
 * else the drawings being edited), and a Transform field ("x", "y", "rotation", "scale_x", "scale_y") dragged through
 * `values`, each update shown from the drawings as the drag began, `during` after each but the last, which is let go
 * as one undo step. */
struct PointsPanelValues {
  bool shown = false;
  std::string label;
  float2 median;
  int count = 0;
  int key = 0, width_key = 0;
  float width = -1.0f, opacity = -1.0f;
  bool weights_shown = false;
  std::vector<std::pair<std::string, float>> weights;
};
PointsPanelValues points_panel_values_test(Context &C);
bool points_panel_drag_test(Context &C, const std::string &field, const std::vector<float> &values,
                            const std::function<void()> &during);
/* What the colour eyedropper takes with Alt at a document point (`pixel`: document units a screen pixel): the topmost
 * shape's line (anywhere on its drawn width) or fill as stored, or why there's none (`why`: a raster layer's paint, a
 * gradient, a line of more than one colour). */
struct ColorUnder {
  bool found = false;
  Color color;
  std::string label, why;
};
ColorUnder color_under_point(const Document &doc, float2 at, float pixel, const std::vector<uint64_t> &local_view);
/* The Shape card's `field` set on a layer's shape (by index) as the card sets it, the other picked shapes taking it too,
 * pushed as the card's undo step (or, without `push`, as mid-drag). "fill_eyedropper" and "line_eyedropper" take an
 * eyedropper's pick as the Line and Fill row does. */
bool shape_card_edit_test(Context &C, uint64_t layer_id, int shape_index, const std::string &field,
                          const std::vector<float> &value, bool push);
std::vector<std::pair<uint64_t, std::vector<int>>> select_press_grab_test(Context &C, float2 at, float zoom,
                                                                          bool shift_or_ctrl, bool drag);

/* A piece of a motion path's line (document space) and its colour (ImU32): smooth through the dots; dashed where it
 * overshoots. */
struct PathLinePiece {
  float2 a, b;
  uint32_t color = 0;
  bool dashed = false;
};
/* `p`'s line in pieces about `piece` long, each coloured by what `under` shows under it (viewport.cc). */
std::vector<PathLinePiece> motion_path_line_pieces(const Document &doc, const MotionPath &p, const CanvasSample *under,
                                                   float piece);

/* A motion path handle's line, key (0) to tip (1), in runs of colour: its own white, or with its tip picked (being
 * dragged) orange there fading to white at the key. */
struct PathHandleRun {
  float from = 0.0f, to = 1.0f;
  uint32_t color = 0;
};
/* A motion path handle's line from `key` to `tip` (document space) in runs of colour (0 at the key, 1 at the tip):
 * the Preferences' violet, a lighter or darker shade only where what `under` says is there makes it hard to see (no
 * outline); a picked tip orange, fading to the violet at the key. Pieces about `piece` long. */
/* A click reach given in screen points, in pixels: times the display's scale and Preferences' Click Reach. */
float click_reach_pixels(float points);
/* Whether a path dot at `dot` lies under one of the handle lines (screen space), within `reach`: it is left out, so
 * a handle along the path reads as one bar. */
bool path_dot_under_handles(float2 dot, const std::vector<std::pair<float2, float2>> &handles, float reach);
std::vector<PathHandleRun> path_handle_pieces(float2 key, float2 tip, bool tip_picked, float piece,
                                              const std::function<bool(float2, Color &)> &under);

/* Outside the Motion Path tool a path is only looked at: its dots and keys all in its colour (lighter or darker where
 * hard to see, as its line), keys still diamonds (breakdowns hollow) and a touch lighter; no outlines (0); faded
 * before the scene's Start. */
struct PathQuietMark {
  enum Kind : uint8_t { Dot, Key, Breakdown };
  int frame = 0;
  float2 at;
  Kind kind = Dot;
  uint32_t fill = 0, outline = 0;
  /* Frames held still here (one mark for them all). */
  int held = 1;
};
std::vector<PathQuietMark> motion_path_quiet_marks(const Document &doc, const MotionPath &p,
                                                   const CanvasSample *under);

/* For tests: the wires and points `layer`'s overlay draws (document space, ImU32 colours) over `under`, at `pixel`
 * document units a pixel. */
struct OverlayColorsTest {
  struct Wire {
    float2 a, b;
    uint32_t color = 0;
    float width = 1.0f;
    /* Its colour at `b` (blended from `color`); 0: one colour. */
    uint32_t color_b = 0;
  };
  struct Point {
    float2 at;
    uint32_t color = 0;
    uint32_t outline = 0;
    /* 1 a round dot, 0 a square. */
    float round = 0.0f;
  };
  std::vector<Wire> wires;
  std::vector<Point> points;
};
/* `edges`: as Edges mode draws them (no points, an edge picked whole or not at all). */
OverlayColorsTest overlay_colors_test(const Document &doc, const Layer &layer, const CanvasSample &under, float pixel,
                                      bool handles = false, bool edges = false);

/* The same, as Wireframe draws a layer that isn't being edited (in its random colour with `random`); and what Wireframe
 * shows: the layers it goes through, bottom first, and the Media layers it keeps as pictures. Test hooks. */
OverlayColorsTest wireframe_colors_test(const Document &doc, const Layer &layer, const CanvasSample &under, float pixel,
                                        bool random);
struct WireframeTest {
  std::vector<uint64_t> layers, pictures;
};
WireframeTest wireframe_test(const Document &doc);
/* How far apart (document units) any wire Wireframe draws (its layers not being edited, worked out quickly and side by
 * side) and the same one worked out as an edited layer shows it; 1e9 where they aren't alike. How many points the deforms
 * placed for the first, and how many more the second took. */
float wireframe_poses_differ(const Document &doc, long long *r_points, long long *r_points_more);

struct ViewportOverlays;
struct ToolSettings;
/* Whether the edited layers' wires are drawn (viewport.cc): the Wireframe overlay but in the Draw tool's brushes,
 * erasers and fills, and always in Wireframe shading. */
bool overlay_wires_shown(const ViewportOverlays &ov, const ToolSettings &ts, bool wireframe_shading);

}  // namespace oanim
