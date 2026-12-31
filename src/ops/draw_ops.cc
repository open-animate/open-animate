/* The Draw tool's operators (data/ink_stroke.hh, data/fill_paint.hh, assets/draw_presets.hh): a scripted stroke, picking,
 * saving, putting back and deleting presets, the presets popup, and F / Shift F to size the line. */

#include <algorithm>
#include <cfloat>
#include <cmath>
#include <cstdlib>
#include <limits>
#include <map>
#include <optional>
#include <sstream>
#include <string>
#include <utility>
#include <vector>

#include "anim/deform.hh"
#include "anim/timing_curve.hh"
#include "assets/asset_library.hh"
#include "assets/brushes.hh"
#include "assets/draw_presets.hh"
#include "core/log.hh"
#include "core/profile.hh"
#include "anim/animation.hh"
#include "anim/merge.hh"
#include "data/document.hh"
#include "data/fill_paint.hh"
#include "data/guide_follow.hh"
#include "data/layer_mirror.hh"
#include "data/line_cut.hh"
#include "data/quick_shape.hh"
#include "gpu/brush_dynamics.hh"
#include "gpu/line_art_trim.hh"
#include "gpu/raster_paint.hh"
#include "gpu/traced_line.hh"
#include "gpu/traced_stroke.hh"
#include "data/stroke_cut.hh"
#include "data/wobble_filter.hh"
#include "io/stroke_json.hh"
#include "anim/edit_frame_zero.hh"
#include "ops/edit_ops.hh"
#include "ops/operator.hh"
#include "wm/context.hh"

namespace oanim {

/* Picks a preset, as clicking it on the shelf does: the pen going keeps what it was changed to (for coming back
 * to), and the one coming takes what it was last changed to, else its saved settings. Clicking a pen always
 * makes Draw the tool. */
/* A Stroke Pen's Fidelity and Size Unit are the tool's, not its brush's: picking a pen keeps them. */
static void ink_keep_tool_options(InkSettings &ink, const InkSettings &tool)
{
  ink.fidelity = tool.fidelity;
  ink.size_view = tool.size_view;
  ink.view_size = tool.view_size;
}

static void preset_apply(ToolSettings &ts, const DrawPreset &p)
{
  ts.tool = Tool::Draw;
  const InkSettings tool_ink = ts.ink;
  if (p.mode == DrawMode::Pen) {
    ts.draw_mode = DrawMode::Pen;
    return;
  }
  draw_brush_sync(ts);
  const DrawPreset *going = draw_preset_find(ts.draw_preset);
  const DrawMode going_mode = going ? going->mode : DrawMode::Freehand;
  ts.draw_changes[ts.draw_preset] = {ts.ink, draw_width(ts, going_mode),
                                     going_mode == DrawMode::Freehand ? ts.style.brush :
                                     going_mode == DrawMode::FillPen  ? ts.fill_brush :
                                                                        BrushSettings(),
                                     going_mode == DrawMode::FillPen ? ts.fill_brush_library : ts.brush_preset_library};
  ts.draw_mode = p.mode;
  ts.draw_preset = p.name;
  ts.draw_kind_preset[int(p.mode)] = p.name;
  ts.ink = p.ink;
  if (p.line_width > 0.0f) {
    draw_width(ts, p.mode) = p.line_width;
  }
  if (p.mode == DrawMode::Freehand) {
    ts.style.brush = draw_preset_brush(p, ts.style.brush);
    /* The shelf's pens are the library's brushes. */
    ts.brush_preset_library = true;
  }
  else if (p.mode == DrawMode::FillPen) {
    ts.fill_brush = draw_preset_brush(p, ts.fill_brush);
    ts.fill_brush_library = true;
  }
  if (const auto it = ts.draw_changes.find(p.name); it != ts.draw_changes.end()) {
    ts.ink = it->second.ink;
    draw_width(ts, p.mode) = it->second.line_width;
    if (p.mode == DrawMode::Freehand) {
      ts.style.brush = it->second.brush;
      ts.brush_preset_library = it->second.library;
    }
    else if (p.mode == DrawMode::FillPen) {
      ts.fill_brush = it->second.brush;
      ts.fill_brush_library = it->second.library;
    }
  }
  if (p.mode == DrawMode::Freehand) {
    ink_keep_tool_options(ts.ink, tool_ink);
  }
  draw_brush_sync(ts);
}

void draw_preset_apply(ToolSettings &ts, const DrawPreset &p)
{
  preset_apply(ts, p);
}

BrushSettings draw_preset_brush(const DrawPreset &p, const BrushSettings &current)
{
  BrushSettings b = p.brush;
  if (p.from_brush) {
    b.preset = p.name;
  }
  else if (!p.builtin) {
    b.preset.clear();
  }
  /* A shape the library lacks: the rest of the brush still applies (as loading a brush preset does). */
  if (!b.name.empty() && !brush_find(b.name)) {
    b.name = current.name;
  }
  return b;
}

void draw_mode_set(ToolSettings &ts, DrawMode mode)
{
  if (mode == DrawMode::Pen || mode == DrawMode::FillBucket) {
    /* Neither draws with a pen of the shelf's. */
    ts.tool = Tool::Draw;
    ts.draw_mode = mode;
    return;
  }
  const auto last = ts.draw_kind_preset.find(int(mode));
  const char *first = mode == DrawMode::FillPen        ? "Fill Pen"
                      : mode == DrawMode::FillEraser   ? "Fill Eraser"
                      : mode == DrawMode::StrokeEraser ? "Stroke Eraser"
                      : mode == DrawMode::Trimmer      ? "Vector Trimmer"
                                                       : "Ink";
  const DrawPreset *p = last != ts.draw_kind_preset.end() ? draw_preset_find(last->second) : nullptr;
  /* (The one it was on last may be gone, or be another kind's by now.) */
  if (!p || p->mode != mode) {
    p = draw_preset_find(first);
  }
  /* The kind it is already on keeps its pen. */
  const DrawPreset *now = draw_preset_find(ts.draw_preset);
  if (now && now->mode == mode) {
    p = now;
  }
  if (p) {
    preset_apply(ts, *p);
  }
}

void draw_tool_start(ToolSettings &ts)
{
  const DrawPreset *p = draw_preset_find(ts.draw_preset);
  if (!p || p->mode != DrawMode::Freehand) {
    return;
  }
  const InkSettings tool_ink = ts.ink;
  ts.ink = p->ink;
  ink_keep_tool_options(ts.ink, tool_ink);
  if (p->line_width > 0.0f) {
    ts.style.line_width = p->line_width;
  }
  ts.style.brush = draw_preset_brush(*p, ts.style.brush);
  draw_brush_sync(ts);
}

/* A line through `knots` on `drawing`, `line_width` wide (document units), its ends welded and overshoots trimmed as
 * the Draw tool's options say (unless `closes`). Filled if closed and `fill`. `lifted`: where the pen lifted, if
 * not where the line ends (a stabilized line ends behind it), which welds the end to a point there too. */
static bool line_add(Context &C, VectorDrawing &drawing, const std::vector<InkKnot> &knots, bool closes, bool fill,
                     float line_width, float pixel)
{
  ToolSettings &ts = C.wm->tool_settings;
  if (knots.size() < 2) {
    return false;
  }
  /* Before the stroke's own points are in, so it can't weld to itself. */
  int weld_first = -1, weld_last = -1;
  if (ts.draw_weld && !closes) {
    weld_first = drawing_pick_point(drawing, knots.front().pos, LINE_WELD_PIXELS * pixel);
    weld_last = drawing_pick_point(drawing, knots.back().pos, LINE_WELD_PIXELS * pixel);
    /* A point can't be both ends of an open line. */
    if (weld_last == weld_first) {
      weld_last = -1;
    }
    drawing_pen_end_press(drawing, weld_first);
    drawing_pen_end_press(drawing, weld_last);
  }
  Curve curve;
  for (MeshPoint &p : drawing.points) {
    p.selected = false;
  }
  drawing_deselect_handles(drawing);
  for (size_t i = 0; i < knots.size(); i++) {
    const InkKnot &knot = knots[i];
    int p = i == 0 ? weld_first : i + 1 == knots.size() ? weld_last : -1;
    if (p < 0) {
      p = drawing_add_point(drawing, knot.pos);
      drawing.points[p].radius = knot.radius;
      drawing.points[p].opacity = std::clamp(knot.opacity, 0.0f, 1.0f);
      drawing.points[p].pressure = knot.pressure;
      drawing.points[p].tilt = knot.tilt;
      drawing.points[p].azimuth = knot.azimuth;
      drawing.points[p].speed = knot.speed;
    }
    CurvePoint cp{p};
    cp.curvature = knot.corner ? CURVATURE_PEAKED : CURVATURE_SMOOTH;
    cp.aligned = !knot.corner;
    curve_point_set_handles(cp, knot.handle_in, knot.handle_out);
    curve.points.push_back(cp);
  }
  curve.closed = closes && curve.points.size() >= 3;
  drawing.curves.push_back(curve);
  Shape shape;
  shape.style = ts.style;
  brush_tip_required(shape.style.brush);
  shape.style.line_width = line_width;
  shape.has_fill = curve.closed && fill;
  shape.name = "Stroke " + std::to_string(drawing.shapes.size() + 1);
  for (int s = 0; s < drawing.curves.back().segment_count(); s++) {
    shape.edges.push_back({int(drawing.curves.size()) - 1, s});
  }
  drawing.shapes.push_back(std::move(shape));
  if (ts.draw_trim && !closes) {
    drawing_trim_overshoots(drawing, int(drawing.curves.size()) - 1, LINE_OVERSHOOT_PIXELS * pixel, pixel);
  }
  return true;
}

/* The layer's drawing as shown, for a line still being drawn that mixes with it: worked out once while it is as it was
 * (the same layer, frame and drawing, and no layer said to have changed). */
static const VectorDrawing &live_line_under(const Document &doc, const Layer &layer)
{
  static VectorDrawing shown, source;
  static uint64_t id = 0, revision = 0;
  static int frame = 0;
  static bool made = false;
  if (!made || id != layer.id || frame != doc.frame_current || revision != revision_latest() ||
      !(source == layer.drawing))
  {
    shown = layer_evaluated_drawing(doc, layer, false);
    revision = revision_latest();
    source = layer.drawing;
    id = layer.id;
    frame = doc.frame_current;
    made = true;
  }
  return shown;
}

/* `line` (draw_live_line's: placeholders, then its one shape) laid after `under`'s shapes: its points, curves and edges
 * moved past under's. False when under's shapes aren't as many as the placeholders. */
static bool live_line_over(const VectorDrawing &under, VectorDrawing &line)
{
  if (line.shapes.empty() || under.shapes.size() != line.shapes.size() - 1) {
    return false;
  }
  VectorDrawing out = under;
  const int points_before = int(out.points.size()), curves_before = int(out.curves.size());
  out.points.insert(out.points.end(), line.points.begin(), line.points.end());
  for (Curve curve : line.curves) {
    for (CurvePoint &p : curve.points) {
      p.point += points_before;
    }
    out.curves.push_back(std::move(curve));
  }
  Shape shape = line.shapes.back();
  for (ShapeEdge &e : shape.edges) {
    e.curve += curves_before;
  }
  out.shapes.push_back(std::move(shape));
  line = std::move(out);
  return true;
}

int draw_live_mixing(const Document & /*doc*/, const Layer & /*layer*/, VectorDrawing & /*line*/)
{
  /* Vector lines don't mix (brush_paints_by_stamps), so a line being drawn is laid on nothing it takes up. */
  return -1;
}

const VectorDrawing &draw_live_under(const Document &doc, const Layer &layer)
{
  return live_line_under(doc, layer);
}

bool draw_live_on_canvas(const ToolSettings &ts)
{
  return !brush_blend_lays_over(ts.style.brush.blend);
}

std::unique_ptr<Document> draw_live_line_shown(Context &C, const InkStroke &ink, const LineArtRegions *regions)
{
  auto copy = std::make_unique<Document>(*C.document);
  FrameZeroEdit zero;
  zero.begin(*copy);
  Context shown = C;
  shown.document = copy.get();
  Layer *layer = nullptr;
  editable_drawing(shown, &layer);
  VectorDrawing line;
  if (!layer || !draw_live_line(C.wm->tool_settings, ink, int(layer->drawing.shapes.size()), line) ||
      !live_line_over(layer->drawing, line))
  {
    return nullptr;
  }
  /* Added as draw_stroke_commit adds the finished line, so it is drawn as that one will be. */
  layer->drawing = std::move(line);
  if (regions) {
    line_art_fade_outside(layer->drawing, int(layer->drawing.shapes.size()) - 1, *regions);
  }
  Transform2D image;
  uint64_t other = 0;
  if (const Layer *onto = layer_mirror_shown_onto(*copy, *layer, image)) {
    /* On the other side's layer, as wide there as the finished one. */
    Layer *to = layer_find(*copy, onto->id);
    VectorDrawing mirrored = drawing_shape_mirrored(layer->drawing, int(layer->drawing.shapes.size()) - 1, image,
                                                    int(to->drawing.shapes.size()));
    if (live_line_over(to->drawing, mirrored)) {
      to->drawing = std::move(mirrored);
      other = to->id;
    }
  }
  else if (layer_mirror_shown_line_to(*copy, *layer, image)) {
    drawing_shape_mirror_add(layer->drawing, int(layer->drawing.shapes.size()) - 1, image);
  }
  if (!zero.finish()) {
    return nullptr;
  }
  shown_layer_settle(*copy, *layer);
  if (Layer *to = other ? layer_find(*copy, other) : nullptr) {
    shown_layer_settle(*copy, *to);
  }
  if (copy->evaluated_frame == copy->frame_current) {
    animation_sync(*copy);
  }
  return copy;
}

bool traced_stroke_drawing(const Style &style, const InkStroke &ink, bool lifted, int shapes_before,
                           VectorDrawing &r_drawing)
{
  return traced_stroke_drawing(style, ink, lifted, shapes_before, r_drawing, preferences().pen_pressure_curve);
}

/* A Traced brush's stroke as a line on the active drawing, as the Draw tool's options say (traced_line_add). */
StrokeSetup draw_stroke_setup(ToolSettings &ts, const Document &doc)
{
  draw_brush_sync(ts);
  StrokeSetup setup;
  setup.style = ts.style;
  setup.style.brush = tool_brush(ts);
  setup.ink = draw_ink(ts);
  setup.mode = ts.draw_mode;
  setup.width = draw_width(ts, ts.draw_mode);
  setup.eraser_width = draw_width(ts, draw_mode_stroke(ts.draw_mode, true));
  setup.document_pixel = 2.0f / std::max(float(doc.height), 1.0f);
  setup.options.fill = ts.draw_fill;
  setup.options.weld = ts.draw_weld;
  setup.options.trim = ts.draw_trim;
  setup.pressure_curve = preferences().pen_pressure_curve;
  setup.eraser_erase = draw_erase_settings(ts, draw_mode_stroke(ts.draw_mode, true));
  setup.erase_selected = ts.draw_erase_selected;
  setup.line_art = {ts.draw_stay_inside_line_art, ts.draw_trim_thin};
  setup.join_fills = ts.draw_join_fills;
  return setup;
}

static bool traced_line(Context &C, VectorDrawing &drawing, const InkStroke &ink)
{
  /* The setup the iPad's page is sent (draw_stroke_setup), so a line it makes is this one. */
  const StrokeSetup setup = draw_stroke_setup(C.wm->tool_settings, *C.document);
  bool closed = false;
  const bool made = traced_line_add(drawing, setup.style, ink, setup.options, setup.pressure_curve, &closed);
  C.wm->draw_last_closed = closed;
  return made;
}

bool draw_live_line(const ToolSettings &ts, const InkStroke &ink, int shapes_before, VectorDrawing &r_drawing)
{
  const Brush *brush = brush_find(ts.style.brush.name);
  if (ink.empty() || !brush || brush_tip_images(*brush, ts.style.brush).empty()) {
    return false;
  }
  /* The line as it will be (its points the path's), to the stabilizer's tail. */
  return traced_stroke_drawing(ts.style, ink, false, shapes_before, r_drawing);
}

/* Trim at Line Art for an operator that draws a line: its own arguments, else the Draw tool's options. The panel after it
 * shows them only where there is line art to trim at (`line_art`). */
static LineArtTrim trim_args(Context &C, const Layer &layer)
{
  const ToolSettings &ts = C.wm->tool_settings;
  LineArtTrim trim;
  trim.on = op_arg(C, "trim", ts.draw_stay_inside_line_art ? "1" : "0") == "1";
  trim.thin = op_arg(C, "thin", ts.draw_trim_thin ? "1" : "0") == "1";
  const bool there = op_has_arg(C, "line_art") ? op_arg_bool(C, "line_art") :
                                                 ts.draw_stay_inside_line_art && line_art_regions(*C.document, layer);
  /* As it was done, for running it again. */
  op_arg_used(C, "trim", trim.on ? "1" : "0");
  op_arg_used(C, "thin", trim.thin ? "1" : "0");
  op_arg_used(C, "line_art", there ? "1" : "0");
  return trim;
}

static std::vector<OpProperty> trim_props()
{
  std::vector<OpProperty> props = {
      op_bool_property("trim", "Trim at Line Art", "Cut the line where it crosses the line art", "1"),
      op_bool_property("thin", "Thin to Fit", "Narrow the line where its side pokes out past the line art", "0")};
  const auto given = [](const OpArgs &args, const char *name) {
    const auto it = args.find(name);
    return it != args.end() && it->second == "1";
  };
  props[0].visible = [given](const OpArgs &args) { return given(args, "line_art"); };
  props[1].visible = [given](const OpArgs &args) { return given(args, "line_art") && given(args, "trim"); };
  return props;
}

/* The line just added to `layer` (its last shape) trimmed at the line art. */
static void line_trim(Context &C, Layer &layer, const LineArtTrim &trim)
{
  if (line_art_trim_added(*C.document, layer, layer.drawing, trim)) {
    C.wm->draw_last_closed = false;
  }
}

std::shared_ptr<const LineArtRegions> draw_line_art_regions(const Context &C, const Layer &layer)
{
  return C.wm->tool_settings.draw_stay_inside_line_art && layer.type == LayerType::Vector ?
             line_art_regions(*C.document, layer) :
             nullptr;
}

/* "x,y" as a place; false when it isn't one. */
static bool parse_pair(const std::string &text, float2 *r)
{
  std::stringstream row(text);
  char comma = 0;
  float x = 0.0f, y = 0.0f;
  /* Within what op_arg_float takes: a shape miles across would make an outline of inf and nan. */
  if (!(row >> x >> comma >> y) || comma != ',' || !std::isfinite(x) || !std::isfinite(y) || std::abs(x) > 1e7f ||
      std::abs(y) > 1e7f)
  {
    return false;
  }
  *r = {x, y};
  return true;
}

/* stroke_fill_paint with the Draw tool's colour and options. */
static bool fill_paint(Context &C, Layer &layer, const std::vector<FillPiece> &area, float pixel, float fidelity,
                       float2 start)
{
  const ToolSettings &ts = C.wm->tool_settings;
  return stroke_fill_paint(*C.document, layer, area, ts.style, pixel, fidelity, start, ts.draw_join_fills);
}

/* A Fill Pen's stroke, finished. */
static bool fill_stroke(Context &C, Layer &layer, const InkStroke &ink)
{
  Style style = C.wm->tool_settings.style;
  style.brush = C.wm->tool_settings.fill_brush;
  return fill_paint(C, layer, traced_fill_area(style, ink, true, preferences().pen_pressure_curve), ink.view().pixel,
                    ink.settings().fidelity, ink.points().front().pos);
}

/* Hold to Shape's line or ellipse (data/quick_shape.hh), on the active drawing. */
static OpStatus quick_shape_exec(Context &C)
{
  Document &doc = *C.document;
  ToolSettings &ts = C.wm->tool_settings;
  Layer *layer = document_active_layer(doc);
  std::vector<Layer *> layers = editable_layers(C);
  if (doc.frame_current != 0 || !layer || std::find(layers.begin(), layers.end(), layer) == layers.end()) {
    report(ReportType::Error, "draw.quick_shape draws on the active drawing, on the setup frame in Edit");
    return OpStatus::Cancelled;
  }
  QuickShape shape;
  const std::string kind = op_arg(C, "shape", "LINE");
  bool ok = true;
  if (kind == "ELLIPSE") {
    shape.kind = QuickShape::Kind::Ellipse;
    ok = parse_pair(op_arg(C, "center"), &shape.center) && parse_pair(op_arg(C, "radii"), &shape.radii);
    shape.radii = {std::abs(shape.radii.x), std::abs(shape.radii.y)};
    shape.angle = op_arg_float(C, "angle", 0.0f) * PI / 180.0f;
    shape.circle = op_arg_bool(C, "circle");
    ok = ok && quick_shape_radii(shape).x > 0.0f && quick_shape_radii(shape).y > 0.0f;
  }
  else if (kind == "LINE") {
    ok = parse_pair(op_arg(C, "a"), &shape.a) && parse_pair(op_arg(C, "b"), &shape.b) && shape.a != shape.b;
  }
  else {
    ok = false;
  }
  if (!ok) {
    report(ReportType::Error, "draw.quick_shape takes shape=LINE with a=\"x,y\" b=\"x,y\", or shape=ELLIPSE with "
                              "center=\"x,y\" radii=\"rx,ry\" angle= (degrees) circle=0|1");
    return OpStatus::Cancelled;
  }
  const float pixel = op_arg_float(C, "pixel", 2.0f / std::max(float(doc.height), 1.0f));
  const float width = std::max(op_arg_float(C, "line_width", ts.style.line_width), 0.0f);
  const float radius = std::clamp(op_arg_float(C, "radius", 1.0f), 0.0f, 1.0f);
  const float opacity = std::clamp(op_arg_float(C, "opacity", 1.0f), 0.0f, 1.0f);
  const bool closed = shape.kind == QuickShape::Kind::Ellipse;
  std::vector<InkKnot> knots = quick_shape_knots(shape, radius);
  for (InkKnot &k : knots) {
    k.opacity = opacity;
  }
  if (op_has_arg(C, "fill_pen") ? op_arg_bool(C, "fill_pen") : ts.draw_mode == DrawMode::FillPen) {
    /* The Fill Pen's: painted along it, as wide as it was drawn. */
    op_arg_used(C, "fill_pen", "1");
    VectorDrawing line;
    Curve curve;
    for (const InkKnot &k : knots) {
      CurvePoint cp{drawing_add_point(line, k.pos)};
      line.points.back().radius = k.radius;
      curve_point_set_handles(cp, k.handle_in, k.handle_out);
      curve.points.push_back(cp);
    }
    curve.closed = closed;
    line.curves.push_back(curve);
    Shape along;
    for (int s = 0; s < curve.segment_count(); s++) {
      along.edges.push_back({0, s});
    }
    std::vector<float2> path;
    std::vector<float> radii;
    bool goes_round = false;
    shape_outline(line, along, 48, path, &radii, &goes_round);
    if (goes_round && !path.empty()) {
      path.push_back(path.front());
      radii.push_back(radii.front());
    }
    for (float &r : radii) {
      r *= width * 0.5f;
    }
    if (path.empty() || !fill_paint(C, *layer, fill_sweep(path, radii, pixel * 0.1f), pixel, ts.ink.fidelity, path.front())) {
      return OpStatus::Cancelled;
    }
    op_note(closed ? (shape.circle ? "A circle" : "An ellipse") : "A straight line");
    return OpStatus::Finished;
  }
  /* Drawn again from Adjust Last Operation it stays a line, whichever pen is picked by then. */
  op_arg_used(C, "fill_pen", "0");
  if (op_has_arg(C, "pressure")) {
    /* What the pen did, for the brush to make its width and opacity of, as it does of a line's own points. */
    for (InkKnot &k : knots) {
      k.radius = k.opacity = 1.0f;
      k.pressure = std::clamp(op_arg_float(C, "pressure", 1.0f), 0.0f, 1.0f);
      k.tilt = std::clamp(op_arg_float(C, "tilt", 0.0f), 0.0f, 1.0f);
      k.azimuth = std::clamp(op_arg_float(C, "azimuth", 0.0f), -2.0f * PI, 2.0f * PI);
      k.speed = std::clamp(op_arg_float(C, "speed", 0.0f), 0.0f, 1.0f);
    }
  }
  const LineArtTrim trim = trim_args(C, *layer);
  if (!line_add(C, layer->drawing, knots, closed, ts.draw_fill, width, pixel)) {
    return OpStatus::Cancelled;
  }
  line_trim(C, *layer, trim);
  draw_brush_used(ts);
  op_note(closed ? (shape.circle ? "A circle" : "An ellipse") : "A straight line");
  return OpStatus::Finished;
}

EraseSettings draw_erase_settings(const ToolSettings &ts, DrawMode mode)
{
  if (ts.draw_mode == mode) {
    return ts.ink.erase;
  }
  /* Swapped to by Ctrl or the pen's other end: that eraser as it was last left. */
  if (const auto last = ts.draw_kind_preset.find(int(mode)); last != ts.draw_kind_preset.end()) {
    if (const auto it = ts.draw_changes.find(last->second); it != ts.draw_changes.end()) {
      return it->second.ink.erase;
    }
    if (const DrawPreset *p = draw_preset_find(last->second); p && p->mode == mode) {
      return p->ink.erase;
    }
  }
  return erase_defaults(mode);
}

const char *draw_stroke_undo_name(const ToolSettings &ts, DrawMode mode)
{
  if (!draw_mode_cuts(mode)) {
    return mode == DrawMode::FillPen ? "Paint Fill" : "Draw";
  }
  const EraseSettings erase = draw_erase_settings(ts, mode);
  if (!erase.lines()) {
    return "Erase Fill";
  }
  return erase.line == EraseLine::ToCrossings ? "Trim Line" : "Erase Line";
}

/* What an eraser cuts: the active drawing first, then every other one picked in the Layers editor. */
std::vector<Layer *> draw_cut_layers(Context &C, Layer &layer)
{
  std::vector<Layer *> layers = {&layer};
  for (Layer *other : editable_layers(C)) {
    if (other != &layer && other->has_drawing()) {
      layers.push_back(other);
    }
  }
  return layers;
}

std::vector<uint64_t> draw_cut_reached(Context &C, Layer &layer)
{
  std::vector<uint64_t> ids;
  for (const Layer *l : draw_cut_layers(C, layer)) {
    ids.push_back(l->id);
  }
  return stroke_cut_reached(*C.document, ids);
}

/* An eraser's stroke (`mode` says which, and its settings what it takes): lines, fills or both, on every drawing
 * picked (data/stroke_cut.hh). */
static bool stroke_cut(Context &C, Layer &layer, const InkStroke &drawn, DrawMode mode)
{
  Document &doc = *C.document;
  const ToolSettings &ts = C.wm->tool_settings;
  const EraseSettings erase = draw_erase_settings(ts, mode);
  const InkStroke ink = mode == DrawMode::FillEraser ? eraser_smoothed(drawn, erase) : drawn;
  std::vector<uint64_t> layers;
  for (const Layer *other : draw_cut_layers(C, layer)) {
    layers.push_back(other->id);
  }
  /* To Crossings with All Layers: every other shown drawing's lines, as they were before any was cut, in world
   * space. */
  std::vector<CutCrossing> crossing;
  if (erase.lines() && erase.line == EraseLine::ToCrossings && erase.crossings_all_layers) {
    crossing = draw_cut_crossings(doc, ink.view().pixel);
  }
  return stroke_cut_layers(doc, layers, ink, erase, ts.draw_erase_selected, crossing);
}

std::vector<CutCrossing> draw_cut_crossings(const Document &doc, float pixel)
{
  std::vector<CutCrossing> crossing;
  for (const Layer *l : document_layers_flat(doc)) {
    if (l->has_drawing() && !l->is_gradient() && layer_shown_in_document(doc, l->id)) {
      std::vector<std::vector<float2>> paths = drawing_line_paths(l->drawing, pixel);
      const Transform2D world = layer_world_transform(doc, l->id);
      for (std::vector<float2> &path : paths) {
        for (float2 &q : path) {
          q = world.apply(q);
        }
      }
      crossing.push_back({l->id, std::move(paths)});
    }
  }
  return crossing;
}

/* How many line brushes the brush button's Recently Used keeps. */
static constexpr size_t BRUSH_RECENT_MAX = 8;

void draw_brush_used(ToolSettings &ts)
{
  const BrushSettings used = brush_settings_unnamed(ts.style.brush);
  std::erase_if(ts.brush_recent, [&](const BrushSettings &b) { return brush_settings_unnamed(b) == used; });
  ts.brush_recent.insert(ts.brush_recent.begin(), ts.style.brush);
  if (ts.brush_recent.size() > BRUSH_RECENT_MAX) {
    ts.brush_recent.resize(BRUSH_RECENT_MAX);
  }
}

bool draw_stroke_commit(Context &C, Layer &layer, InkStroke &ink, DrawMode mode, const std::optional<LineArtTrim> &trim)
{
  ToolSettings &ts = C.wm->tool_settings;
  if (ink.empty()) {
    return false;
  }
  ink.finish();
  C.wm->draw_last = ink;
  C.wm->draw_last_closed = false;
  if (!draw_mode_paints(mode)) {
    if (!traced_line(C, layer.drawing, ink)) {
      return false;
    }
    line_trim(C, layer, trim.value_or(LineArtTrim{ts.draw_stay_inside_line_art, ts.draw_trim_thin}));
    draw_brush_used(ts);
    return true;
  }
  if (draw_mode_cuts(mode)) {
    return stroke_cut(C, layer, ink, mode);
  }
  return fill_stroke(C, layer, ink);
}

bool draw_stroke_cut_so_far(Context &C, Layer &layer, InkStroke ink, DrawMode mode)
{
  if (ink.empty() || !draw_mode_cuts(mode)) {
    return false;
  }
  ink.finish();
  return stroke_cut(C, layer, ink, mode);
}

std::unique_ptr<Document> draw_stroke_cut_shown(Context &C, const InkStroke &ink, DrawMode mode)
{
  auto copy = std::make_unique<Document>(*C.document);
  FrameZeroEdit zero;
  zero.begin(*copy);
  Context cut = C;
  cut.document = copy.get();
  Layer *layer = nullptr;
  editable_drawing(cut, &layer);
  if (!layer || !draw_stroke_cut_so_far(cut, *layer, ink, mode)) {
    return nullptr;
  }
  const std::vector<uint64_t> reached = draw_cut_reached(cut, *layer);
  if (!zero.finish()) {
    return nullptr;
  }
  /* Points that follow a cut line's points are worked out with it (as ipad_stroke_cut_canvas). */
  for (const uint64_t id : reached) {
    if (Layer *l = layer_find(*copy, id)) {
      shown_layer_settle(*copy, *l);
    }
  }
  if (copy->evaluated_frame == copy->frame_current) {
    animation_sync(*copy);
  }
  return copy;
}

void draw_fill_shown_update(Context &C, const InkStroke &ink, FillShown &shown)
{
  if (shown.doc && shown.again) {
    for (const uint64_t id : shown.painted) {
      Layer *to = layer_find(*shown.doc, id);
      const Layer *from = layer_find(*C.document, id);
      if (!to || !from) {
        shown.doc.reset();
        break;
      }
      *to = *from;
    }
  }
  else {
    shown.doc.reset();
  }
  shown.painted.clear();
  if (!shown.doc) {
    shown.doc = std::make_unique<Document>(*C.document);
  }
  Document &doc = *shown.doc;
  FrameZeroEdit zero;
  zero.begin(doc);
  shown.again = !zero.on();
  Context on = C;
  on.document = &doc;
  Layer *layer = nullptr;
  editable_drawing(on, &layer);
  InkStroke now = ink;
  now.finish();
  if (!layer || now.empty() || !fill_stroke(on, *layer, now)) {
    shown = {};
    return;
  }
  shown.painted.push_back(layer->id);
  if (const Layer *partner = layer_mirror_partner(doc, layer->id); partner && !partner->locked) {
    shown.painted.push_back(partner->id);
  }
  if (!zero.finish()) {
    shown = {};
    return;
  }
  for (const uint64_t id : shown.painted) {
    if (Layer *l = layer_find(doc, id)) {
      shown_layer_settle(doc, *l);
    }
  }
  if (doc.evaluated_frame == doc.frame_current) {
    animation_sync(doc);
  }
}

bool raster_paint_live(const ToolSettings &ts, const InkStroke &ink, RasterStroke &stroke, Layer &layer, bool lifted)
{
  return raster_stroke_paint(stroke, ts.style, ink, preferences().pen_pressure_curve, lifted, layer);
}

/* "x,y,pressure,seconds;...": the stroke's samples in the active layer's space; "hold,seconds" is a wait with the pen
 * where it is (as each frame's is while drawing), its place not a number. */
static std::vector<InkSample> parse_samples(const std::string &text)
{
  std::vector<InkSample> samples;
  std::stringstream items(text);
  std::string item;
  while (std::getline(items, item, ';')) {
    if (item.rfind("hold,", 0) == 0) {
      const float nan = std::numeric_limits<float>::quiet_NaN();
      samples.push_back({{nan, nan}, 0.0f, {}, std::atof(item.c_str() + 5)});
      continue;
    }
    InkSample s;
    char comma = 0;
    std::stringstream row(item);
    if (row >> s.pos.x >> comma >> s.pos.y >> comma >> s.pressure >> comma >> s.time) {
      /* The pen's tilt, when given. */
      float tx = 0.0f, ty = 0.0f;
      if (row >> comma >> tx >> comma >> ty) {
        s.tilt = {tx, ty};
      }
      samples.push_back(s);
    }
  }
  return samples;
}

/* The Draw tool's pen for draw.stroke: touch=1 draws as a finger on a touch screen does. */
static InkSettings stroke_ink(Context &C, const ToolSettings &ts)
{
  InkSettings ink = draw_ink(ts);
  ink.touch = op_arg_bool(C, "touch");
  return ink;
}

/* Takes draw.stroke's `samples` for a stroke on `layer`, each through `add` (one with no place is a wait): along the drawing
 * guides with follow_guides=1, as the viewport's go with Follow Guides on. */
static void stroke_samples_take(Context &C, const Layer &layer, const std::string &samples, float pixel, InkStroke &ink,
                                const std::function<void()> &taken = {})
{
  GuideFollow guide;
  if (op_arg_bool(C, "follow_guides")) {
    guide.begin(*C.document, layer_world_transform(*C.document, layer.id), pixel);
  }
  for (const InkSample &sample : parse_samples(samples)) {
    if (std::isfinite(sample.pos.x)) {
      for (const InkSample &s : guide.take(sample)) {
        ink.add(s);
      }
    }
    else if (!guide.waiting()) {
      ink.hold(sample.time);
    }
    if (taken) {
      taken();
    }
  }
  for (const InkSample &s : guide.finish()) {
    ink.add(s);
  }
}

/* draw.stroke's line on a vector layer: `samples` taken by the Draw tool's pen as it is, and which pen draws it
 * (`erase`: the matching eraser). */
static void vector_stroke_ink(Context &C, const std::string &samples, float pixel, bool erase, InkStroke &ink,
                              DrawMode &r_mode)
{
  Document &doc = *C.document;
  ToolSettings &ts = C.wm->tool_settings;
  draw_brush_sync(ts);
  ink.begin(stroke_ink(C, ts), {pixel, draw_half_width(ts, ts.draw_mode, pixel), 2.0f / std::max(float(doc.height), 1.0f)});
  if (const Layer *layer = document_active_layer(doc)) {
    stroke_samples_take(C, *layer, samples, pixel, ink);
  }
  r_mode = erase && ts.draw_mode == DrawMode::FillPen    ? DrawMode::FillEraser
           : erase && ts.draw_mode == DrawMode::Freehand ? DrawMode::StrokeEraser
                                                         : ts.draw_mode;
}

static OpStatus stroke_exec(Context &C)
{
  Document &doc = *C.document;
  ToolSettings &ts = C.wm->tool_settings;
  Layer *layer = document_active_layer(doc);
  std::vector<Layer *> layers = editable_layers(C);
  const bool raster = layer && layer->is_raster() && !layer->locked;
  if (doc.frame_current != 0 || !layer || (!raster && std::find(layers.begin(), layers.end(), layer) == layers.end())) {
    report(ReportType::Error, "draw.stroke draws on the active drawing, on the setup frame in Edit");
    return OpStatus::Cancelled;
  }
  const float pixel = op_arg_float(C, "pixel", 2.0f / std::max(float(doc.height), 1.0f));
  InkStroke ink;
  if (layer->is_raster()) {
    /* A raster layer: the line's stamps painted into its pixels (erase=1, or the header's Erase: taken away); with
     * live=1 painted as it grows, sample by sample, as the viewport does. */
    if (ts.draw_mode != DrawMode::Freehand) {
      report(ReportType::Error, "A raster layer paints with the Stroke Pen");
      return OpStatus::Cancelled;
    }
    draw_brush_sync(ts);
    ink.begin(stroke_ink(C, ts), {pixel, draw_half_width(ts, DrawMode::Freehand, pixel), 2.0f / std::max(float(doc.height), 1.0f)});
    RasterStroke stroke;
    /* (What it goes by as it shows on the frame it is drawn for, in Edit Frame 0.) */
    raster_stroke_start(stroke, doc, *layer, ts.style.brush,
                        op_has_arg(C, "erase") ? op_arg_bool(C, "erase") : ts.raster_erase,
                        ts.draw_stay_inside_line_art, !C.wm->background, doc.placed_from ? &*doc.placed_from : nullptr);
    const bool live = op_arg_bool(C, "live");
    stroke_samples_take(C, *layer, op_arg(C, "samples"), pixel, ink, [&]() {
      if (live) {
        raster_paint_live(ts, ink, stroke, *layer, false);
      }
    });
    raster_paint_live(ts, ink, stroke, *layer, true);
    const bool changed = layer->raster.tiles != stroke.before.tiles;
    raster_stroke_end(stroke, *layer);
    C.undo_name = stroke.erase ? "Erase" : "Paint";
    return changed ? OpStatus::Finished : OpStatus::Cancelled;
  }
  if (ts.draw_mode == DrawMode::Pen) {
    report(ReportType::Error, "draw.stroke needs a pen that draws by dragging, not the Bezier Pen");
    return OpStatus::Cancelled;
  }
  DrawMode mode = DrawMode::Freehand;
  vector_stroke_ink(C, op_arg(C, "samples"), pixel, op_arg_bool(C, "erase"), ink, mode);
  /* Named as the viewport's step is (an eraser by what it takes). */
  if (draw_mode_cuts(mode)) {
    C.undo_name = draw_stroke_undo_name(ts, mode);
  }
  LineArtTrim trim;
  if (mode == DrawMode::Freehand) {
    trim = trim_args(C, *layer);
  }
  return draw_stroke_commit(C, *layer, ink, mode, trim) ? OpStatus::Finished : OpStatus::Cancelled;
}

/* The line the viewport's pen drew (WindowManager::draw_finishing), added as an operator so that how it is trimmed can be
 * changed after. */
static OpStatus stroke_finish_exec(Context &C)
{
  Layer *layer = document_active_layer(*C.document);
  std::vector<Layer *> layers = editable_layers(C);
  if (C.document->frame_current != 0 || C.wm->draw_finishing.empty() || !layer ||
      std::find(layers.begin(), layers.end(), layer) == layers.end())
  {
    return OpStatus::Cancelled;
  }
  InkStroke ink = C.wm->draw_finishing;
  return draw_stroke_commit(C, *layer, ink, DrawMode::Freehand, trim_args(C, *layer)) ? OpStatus::Finished :
                                                                                       OpStatus::Cancelled;
}

std::unique_ptr<Document> draw_stroke_shown(Context &C, const std::string &samples, float pixel, bool erase)
{
  InkStroke ink;
  DrawMode mode = DrawMode::Freehand;
  vector_stroke_ink(C, samples, pixel, erase, ink, mode);
  if (mode == DrawMode::FillPen) {
    FillShown shown;
    draw_fill_shown_update(C, ink, shown);
    return std::move(shown.doc);
  }
  return draw_mode_cuts(mode) ? draw_stroke_cut_shown(C, ink, mode) : nullptr;
}

/* The size [ and ] change: the active tool's brush (the Draw tool's pens and erasers
 * in the header's pixels, Sculpt's radius on a vector or a raster layer, Weight Paint's, Annotate's thickness or its
 * eraser's radius), with its limits. None for a tool without a brush (or Annotate's guides). */
struct BrushSize {
  float value = 0.0f, lo = 0.0f, hi = 0.0f;
  std::function<void(float)> set;
};
static std::optional<BrushSize> brush_size_of(Context &C)
{
  ToolSettings &ts = C.wm->tool_settings;
  switch (ts.tool) {
    case Tool::Draw: {
      /* The Pen's line has no brush to size; Fill Bucket's drag sets its gaps. */
      if (ts.draw_mode == DrawMode::Pen || ts.draw_mode == DrawMode::FillBucket || !C.document) {
        return std::nullopt;
      }
      const DrawMode mode = ts.draw_mode;
      if (ts.ink.size_view) {
        return BrushSize{ts.ink.view_size, 0.0f, 500.0f, [&ts](float px) { ts.ink.view_size = px; }};
      }
      /* The header's pixels of the document's height. */
      const float units_to_pixels = float(C.document->height) * 0.5f;
      return BrushSize{draw_width(ts, mode) * units_to_pixels, 0.0f, 500.0f,
                       [&ts, mode, units_to_pixels](float px) { draw_width(ts, mode) = px / units_to_pixels; }};
    }
    case Tool::Sculpt: {
      const Layer *active = C.document ? document_active_layer(*C.document) : nullptr;
      if (active && active->is_raster()) {
        return BrushSize{ts.warp_radius, 1.0f, 2000.0f, [&ts](float r) { ts.warp_radius = r; }};
      }
      return BrushSize{ts.sculpt_radius, 2.0f, 1000.0f, [&ts](float r) { ts.sculpt_radius = r; }};
    }
    case Tool::WeightPaint:
      return BrushSize{ts.weight_radius, 2.0f, 500.0f, [&ts](float r) { ts.weight_radius = r; }};
    case Tool::Annotate:
      if (annotate_mode_is_guide(ts.annotate_mode)) {
        return std::nullopt;
      }
      if (ts.annotate_erase) {
        return BrushSize{ts.annotate_eraser_radius, 2.0f, 200.0f, [&ts](float r) { ts.annotate_eraser_radius = r; }};
      }
      return BrushSize{ts.annotate_thickness, ANNOTATION_THICKNESS_MIN, ANNOTATION_THICKNESS_MAX,
                       [&ts](float t) { ts.annotate_thickness = t; }};
    default:
      return std::nullopt;
  }
}

/* `size` times `scalar`, by a pixel at least (so a small brush still changes), within its limits; never pushed under
 * 1 pixel by a decrease (a smaller one stays as it is). */
static float brush_size_scaled(float size, float scalar, float lo, float hi)
{
  float next = size * scalar;
  if (scalar < 1.0f) {
    next = std::min(next, size - 1.0f);
    next = std::max(next, std::min(size, std::max(lo, 1.0f)));
  }
  else if (scalar > 1.0f) {
    next = std::max(next, size + 1.0f);
  }
  return std::clamp(next, std::min(lo, size), std::max(hi, size));
}

void draw_operators_register()
{
  const auto add = [](const char *idname, const char *name, const char *description, unsigned flag,
                      std::function<bool(Context &)> poll, std::function<OpStatus(Context &)> exec) {
    OperatorType ot;
    ot.idname = idname;
    ot.name = name;
    ot.description = description;
    ot.flag = flag;
    ot.poll = std::move(poll);
    ot.exec = std::move(exec);
    operators().add(std::move(ot));
  };
  const auto draw_tool = [](Context &C) { return C.wm->tool_settings.tool == Tool::Draw; };
  const auto drags = [](Context &C) {
    const ToolSettings &ts = C.wm->tool_settings;
    return ts.tool == Tool::Draw && ts.draw_mode != DrawMode::Pen;
  };
  const auto has_opacity = [](Context &C) {
    const ToolSettings &ts = C.wm->tool_settings;
    return ts.tool == Tool::Draw && ts.draw_mode != DrawMode::Pen && !draw_mode_cuts(ts.draw_mode);
  };

  add("draw.stroke", "Draw",
      "Draw a stroke with the Draw tool's settings",
      OPTYPE_UNDO, [](Context &C) { return C.document != nullptr; }, stroke_exec);
  {
    OperatorType ot;
    ot.idname = "draw.stroke_finish";
    ot.name = "Draw";
    ot.description = "Add the line the pen just drew. Adjusted after, it keeps the brush and colours it was drawn with";
    ot.flag = OPTYPE_UNDO | OPTYPE_DRAWS;
    ot.poll = [](Context &C) { return C.document != nullptr; };
    ot.exec = stroke_finish_exec;
    ot.props = trim_props();
    operators().add(std::move(ot));
  }
  add("draw.preset_load", "Load Draw Preset", "Pick a saved pen", 0, nullptr,
      [](Context &C) {
        const DrawPreset *p = draw_preset_find(op_arg(C, "name"));
        if (!p) {
          report(ReportType::Error, "No pen named \"" + op_arg(C, "name") + "\"");
          return OpStatus::Cancelled;
        }
        preset_apply(C.wm->tool_settings, *p);
        return OpStatus::Finished;
      });
  add("draw.preset_save", "Save Draw Preset",
      "Save the Draw tool's pen and settings to the asset library",
      OPTYPE_REGISTER, nullptr, [](Context &C) {
        ToolSettings &ts = C.wm->tool_settings;
        DrawPreset p;
        p.name = op_arg(C, "name", ts.draw_preset);
        if (op_arg(C, "replace") == "1") {
          /* Its old file goes, so the new one keeps the name. */
          const DrawPreset *old = draw_preset_find(p.name);
          std::string error;
          if (!old || old->builtin || !draw_preset_remove(p.name, &error)) {
            report(ReportType::Error, old ? "\"" + p.name + "\" is built in: save it under a name of its own"
                                          : "No saved pen named \"" + p.name + "\"");
            return OpStatus::Cancelled;
          }
        }
        p.mode = ts.draw_mode == DrawMode::Pen ? DrawMode::Freehand : ts.draw_mode;
        p.ink = draw_ink(ts);
        p.line_width = draw_width(ts, p.mode);
        if (draw_mode_brushed(p.mode)) {
          p.brush = p.mode == DrawMode::FillPen ? ts.fill_brush : ts.style.brush;
          p.brush.preset.clear();
        }
        std::string error;
        const std::string saved = draw_preset_save(p, &error);
        if (saved.empty()) {
          report(ReportType::Error, error);
          return OpStatus::Cancelled;
        }
        ts.draw_preset = saved;
        ts.draw_kind_preset[int(p.mode)] = saved;
        /* Saved as it is: nothing changed from that. */
        ts.draw_changes.erase(saved);
        report(ReportType::Info, "Saved pen \"" + saved + "\"");
        return OpStatus::Finished;
      });
  add("draw.preset_reset", "Put Back Draw Preset", "Reset a pen to its saved settings", 0, nullptr,
      [](Context &C) {
        ToolSettings &ts = C.wm->tool_settings;
        const DrawPreset *p = draw_preset_find(op_arg(C, "name"));
        if (!p) {
          report(ReportType::Error, "No pen named \"" + op_arg(C, "name") + "\"");
          return OpStatus::Cancelled;
        }
        ts.draw_changes.erase(p->name);
        if (ts.draw_preset == p->name) {
          const InkSettings kept = ts.ink;
          ts.ink = p->ink;
          if (p->mode == DrawMode::Freehand) {
            ink_keep_tool_options(ts.ink, kept);
          }
          if (p->line_width > 0.0f) {
            draw_width(ts, p->mode) = p->line_width;
          }
          if (p->mode == DrawMode::Freehand) {
            ts.style.brush = draw_preset_brush(*p, ts.style.brush);
          }
          else if (p->mode == DrawMode::FillPen) {
            ts.fill_brush = draw_preset_brush(*p, ts.fill_brush);
          }
          /* The brush's size is the tool's from here, so a width set next is a change to it. */
          draw_brush_sync(ts);
        }
        return OpStatus::Finished;
      });
  add("draw.preset_remove", "Delete Draw Preset", "Delete a saved pen from the asset library",
      OPTYPE_REGISTER, nullptr, [](Context &C) {
        std::string error;
        if (!draw_preset_remove(op_arg(C, "name"), &error)) {
          report(ReportType::Error, error);
          return OpStatus::Cancelled;
        }
        C.wm->tool_settings.draw_changes.erase(op_arg(C, "name"));
        return OpStatus::Finished;
      });
  {
    OperatorType ot;
    ot.idname = "draw.quick_shape";
    ot.name = "Hold to Shape";
    ot.description = "Draw a straight line or an ellipse on the active drawing. Adjusted after, it keeps the brush and "
                     "colours it was drawn with";
    ot.flag = OPTYPE_REGISTER | OPTYPE_UNDO | OPTYPE_DRAWS;
    ot.poll = [](Context &C) { return C.document != nullptr; };
    ot.exec = quick_shape_exec;
    OpProperty round;
    round.name = "circle";
    round.label = "Shape";
    round.description = "An ellipse as it was drawn, or a circle of their mean radius";
    round.kind = OpProperty::Kind::Enum;
    round.items = {{"0", "Ellipse"}, {"1", "Circle"}};
    round.fallback = "0";
    round.expand = true;
    round.item_descriptions = {"The ellipse that fits the loop drawn", "A circle, the ellipse's two radii made their mean"};
    round.visible = [](const OpArgs &args) {
      const auto it = args.find("shape");
      return it != args.end() && it->second == "ELLIPSE";
    };
    ot.props.push_back(round);
    for (OpProperty &p : trim_props()) {
      ot.props.push_back(std::move(p));
    }
    operators().add(std::move(ot));
  }
  add("brush.recent_pick", "Pick Recent Brush",
      "Draw with a recently used line brush, or give it to the selected shapes", OPTYPE_REGISTER | OPTYPE_UNDO, nullptr,
      [](Context &C) {
        ToolSettings &ts = C.wm->tool_settings;
        const int index = op_arg_int(C, "index", -1);
        if (index < 0 || index >= int(ts.brush_recent.size())) {
          report(ReportType::Error, "No recent brush " + op_arg(C, "index"));
          return OpStatus::Cancelled;
        }
        const BrushSettings brush = ts.brush_recent[size_t(index)];
        if (op_arg(C, "target") == "SHAPES") {
          return shapes_set_brush(C, brush) > 0 ? OpStatus::Finished : OpStatus::Cancelled;
        }
        tool_brush(ts) = brush;
        return OpStatus::Finished;
      });
  add("draw.presets_popup", "Pens", "Show the Draw tool's pens at the mouse (Shift Space)", 0, draw_tool, [](Context &C) {
    C.wm->draw_popup_request = true;
    return OpStatus::Finished;
  });
  /* [ and ]: the active tool's brush a step smaller or larger. scalar= sets the step. */
  for (const bool larger : {false, true}) {
    add(larger ? "brush.size_increase" : "brush.size_decrease", larger ? "Increase Brush Size" : "Decrease Brush Size",
        larger ? "Make the active tool's brush larger (])"
               : "Make the active tool's brush smaller ([)",
        OPTYPE_REGISTER, [](Context &C) { return brush_size_of(C).has_value(); }, [larger](Context &C) {
          std::optional<BrushSize> size = brush_size_of(C);
          if (!size) {
            return OpStatus::Cancelled;
          }
          float scalar = op_arg_float(C, "scalar", larger ? 1.0f / 0.9f : 0.9f);
          if (!(scalar > 0.0f) || !std::isfinite(scalar) || (larger ? scalar <= 1.0f : scalar >= 1.0f)) {
            report(ReportType::Error, larger ? "scalar= must be over 1" : "scalar= must be between 0 and 1");
            return OpStatus::Cancelled;
          }
          const float next = brush_size_scaled(size->value, scalar, size->lo, size->hi);
          if (next == size->value) {
            return OpStatus::Cancelled;
          }
          size->set(next);
          return OpStatus::Finished;
        });
  }
  add("draw.width_adjust", "Adjust Line Width", "Size the line with the mouse (F); click to keep it", 0, drags,
      [](Context &C) {
        C.wm->draw_adjust_request = 'R';
        return OpStatus::Finished;
      });
  add("draw.opacity_adjust", "Adjust Line Opacity", "Set the line's opacity with the mouse (Shift F); click to keep it",
      0, has_opacity, [](Context &C) {
        C.wm->draw_adjust_request = 'S';
        return OpStatus::Finished;
      });
}

}  // namespace oanim
