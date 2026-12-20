/* A Stroke Pen stroke made into its line (traced_stroke.hh): moved here from ops/draw_ops.cc so the iPad's page, built
 * for Safari, makes its lines with the same code. */

#include "gpu/traced_stroke.hh"

#include <algorithm>
#include <cmath>
#include <cstring>
#include <string>

#include "anim/timing_curve.hh"
#include "assets/brushes.hh"
#include "data/line_cut.hh"
#include "gpu/raster_paint.hh"

namespace oanim {

/* A Traced brush's stabilizer for a stroke, as its settings say. */
StabilizerSettings traced_stabilizer_settings(const BrushSettings &brush, bool pen)
{
  StabilizerSettings ss;
  ss.window = brush.stabilize_window;
  ss.settle = brush.stabilize_settle;
  ss.by_speed = brush.stabilize_by_speed;
  ss.pen = pen;
  return ss;
}

std::vector<InkSample> traced_inputs(const InkStroke &ink, const TimingCurve &pressure_curve)
{
  const std::vector<InkSample> &pressed = ink.pressed_inputs();
  const InkSettings &s = ink.settings();
  if (!s.pen || s.pressure_off || pressure_curve.empty()) {
    return pressed;
  }
  /* Preferences' curve is the tablet's own: each raw reading goes through it first, then through the Draw tool's
   * Use Pressure curve, as the rest of the pen's pressure does (InkStroke::tool_pressure), and only then is anything
   * smoothed. */
  const std::vector<InkSample> &raw = ink.inputs();
  std::vector<InkSample> out = pressed;
  for (size_t i = 0; i < out.size() && i < raw.size(); i++) {
    if (std::isfinite(raw[i].pos.x) && std::isfinite(raw[i].pos.y)) {
      const float p = std::clamp(std::isfinite(raw[i].pressure) ? raw[i].pressure : 1.0f, 0.0f, 1.0f);
      out[i].pressure = ink_tool_pen_pressure(s, std::clamp(timing_progress(pressure_curve, p), 0.0f, 1.0f));
    }
  }
  return out;
}

/* What a Traced line is drawn with: the Draw tool's colours and the stroke's width, its samples read at the screen's
 * `pixel` against the line's pixel `ps`. */
TracedLook traced_look(const Style &style, const InkStroke &ink, float pixel, float ps)
{
  TracedLook look;
  look.main = style.line;
  look.sub = style.sub;
  look.half_width = ink.view().half_width;
  look.view_scale = std::max(ps, 1e-9f) / std::max(pixel, 1e-9f);
  look.mouse = !ink.settings().pen && !ink.settings().touch;
  look.touch = ink.settings().touch && !ink.settings().pen;
  return look;
}

/* A Traced brush as a stroke draws with it: with the Draw tool's Use Pressure off (the stroke's InkSettings), nothing
 * of it follows pressure (no size or opacity from it, and no pressure ramps at the ends). */
BrushSettings traced_stroke_brush(const BrushSettings &style_brush, const InkStroke &ink)
{
  BrushSettings brush = style_brush;
  if (ink.settings().pressure_off) {
    for (BrushDynamics &d : brush.dynamics.of) {
      d[BrushInput::Pressure].on = false;
    }
    brush.draw_pressure = false;
    brush.draw_opacity_pressure = false;
    brush.draw_flow_pressure = 0.0f;
    brush.draw_bleed_pressure = 0.0f;
  }
  brush_tip_required(brush);
  return brush;
}


/* A Traced brush's line on a vector layer, as far as the stroke has come (`lifted`: as it ends): the pen's samples
 * through the brush's stabilizer (fed from the start, so the live line and the finished one agree), and the path
 * through them as the line's points, in the document's pixels. */
std::vector<TracedKnot> traced_knots(const Style &style, const InkStroke &ink, bool lifted,
                                     const TimingCurve &pressure_curve)
{
  BrushSettings brush = traced_stroke_brush(style.brush, ink);
  const bool pen = ink.settings().pen;
  TracedStabilizer stabilizer;
  /* A finger's samples are timed as a pen's: its stabilizer moves at the pen's pace and shows the tail. */
  stabilizer.begin(traced_stabilizer_settings(brush, pen || ink.settings().touch));
  StabilizerFeed feed;
  const float pixel = ink.begun_view().pixel;
  stabilizer_feed(stabilizer, feed, traced_inputs(ink, pressure_curve), pixel);
  if (lifted) {
    stabilizer.lift();
  }
  const float ps = ink.view().document_pixel;
  return traced_line_knots(traced_samples(stabilizer, pixel), brush, traced_look(style, ink, pixel, ps), ps, lifted);
}

/* A new Traced line's random seed, saved with the line (Shape::seed; 0 is none). It is asked for again and again for
 * one stroke (traced_stroke_drawing for the line as it is drawn, here, on the iPad's own engine and for the brush pad;
 * traced_line_add for the line it ends as), so it comes from the stroke itself, never from a counter in the running
 * app: its first sample, which never changes once the pen is down, and which every caller has alike. That sample's time
 * is the pen's clock (seconds, from the tablet's or the system's counter), so two strokes drawn the same way one after
 * the other still differ; its place, pressure and tilt go in too. Each part's bits are mixed in with SplitMix64's
 * output function (traced_mix64: Steele, Lea and Flood, "Fast splittable pseudorandom number generators", OOPSLA
 * 2014), whose every output bit depends on every input bit, so samples a moment apart give unrelated seeds. */
uint64_t traced_seed(const InkStroke &ink)
{
  const std::vector<InkSample> &inputs = ink.inputs();
  /* SplitMix64's step (the golden ratio's fraction) as the start, so a stroke of all-zero bits isn't 0. */
  uint64_t h = 0x9e3779b97f4a7c15ULL;
  const auto add = [&h](uint64_t bits) { h = traced_mix64(h ^ bits); };
  if (!inputs.empty()) {
    const InkSample &first = inputs.front();
    uint64_t time_bits = 0;
    std::memcpy(&time_bits, &first.time, sizeof(time_bits));
    add(time_bits);
    const float parts[5] = {first.pos.x, first.pos.y, first.pressure, first.tilt.x, first.tilt.y};
    for (const float f : parts) {
      uint32_t bits = 0;
      std::memcpy(&bits, &f, sizeof(bits));
      add(bits);
    }
  }
  /* Folded to 32 bits, all a line's stamps use (traced_line_seed folds the same way, so it keeps this as it is): a
   * seed that fits a double exactly, as the line's JSON is read on the iPad's page, whose numbers are doubles (53 bits
   * of mantissa). 0 means no seed of its own (traced_line_seed would fall back to brush_seed). */
  const uint64_t folded = uint64_t(uint32_t(h) ^ uint32_t(h >> 32));
  return folded != 0 ? folded : 1;
}

/* A Traced line's points as a curve on `drawing`, its points the path's; `first` and `last` (unless -1): points already
 * there its ends weld to, which keep their own pen data. */
Curve traced_curve(VectorDrawing &drawing, const std::vector<TracedKnot> &knots, int first, int last)
{
  Curve curve;
  for (size_t i = 0; i < knots.size(); i++) {
    const TracedKnot &k = knots[i];
    int p = i == 0 ? first : i + 1 == knots.size() ? last : -1;
    if (p < 0) {
      p = drawing_add_point(drawing, k.pos);
      MeshPoint &mp = drawing.points[size_t(p)];
      mp.pressure = std::clamp(k.pressure, 0.0f, 1.0f);
      mp.tilt = k.tilt;
      mp.azimuth = k.azimuth;
      mp.speed = k.speed;
    }
    CurvePoint cp{p};
    cp.curvature = k.corner ? CURVATURE_PEAKED : CURVATURE_SMOOTH;
    cp.aligned = !k.corner;
    curve_point_set_handles(cp, k.handle_in, k.handle_out);
    curve.points.push_back(cp);
  }
  return curve;
}


bool traced_line_add(VectorDrawing &drawing, const Style &style, const InkStroke &ink, const TracedLineOptions &options,
                     const TimingCurve &pressure_curve, bool *r_closed)
{
  std::vector<TracedKnot> knots = traced_knots(style, ink, true, pressure_curve);
  if (knots.size() < 2) {
    return false;
  }
  const float pixel = ink.view().pixel;
  const auto near_start = [&](float2 at) { return distance(knots.front().pos, at) < pixel * 14.0f; };
  const bool closes = options.fill && knots.size() > 8 &&
                      (near_start(knots.back().pos) || near_start(ink.last_sample()));
  if (r_closed) {
    *r_closed = closes;
  }
  if (closes) {
    /* A ring: no end ramped down where it joins its start, and its last point, there already, left out. */
    knots = traced_knots(style, ink, false, pressure_curve);
    if (knots.size() > 3 && near_start(knots.back().pos)) {
      const float2 into = knots.back().handle_in;
      knots.pop_back();
      knots.front().handle_in = into;
    }
    else {
      knots.back().handle_out = float2(0.0f, 0.0f);
      knots.front().handle_in = float2(0.0f, 0.0f);
    }
  }
  /* Before the stroke's own points are in, so it can't weld to itself. */
  int weld_first = -1, weld_last = -1;
  if (options.weld && !closes) {
    weld_first = drawing_pick_point(drawing, knots.front().pos, LINE_WELD_PIXELS * pixel);
    weld_last = drawing_pick_point(drawing, knots.back().pos, LINE_WELD_PIXELS * pixel);
    if (weld_last < 0) {
      weld_last = drawing_pick_point(drawing, ink.last_sample(), LINE_WELD_PIXELS * pixel);
    }
    if (weld_last == weld_first) {
      weld_last = -1;
    }
  }
  for (MeshPoint &p : drawing.points) {
    p.selected = false;
  }
  drawing_deselect_handles(drawing);
  Curve curve = traced_curve(drawing, knots, weld_first, weld_last);
  curve.closed = closes && curve.points.size() >= 3;
  drawing.curves.push_back(std::move(curve));
  Shape shape;
  shape.style = style;
  brush_tip_required(shape.style.brush);
  shape.style.line_width = ink.view().half_width * 2.0f;
  shape.has_fill = drawing.curves.back().closed;
  shape.seed = traced_seed(ink);
  shape.name = "Stroke " + std::to_string(drawing.shapes.size() + 1);
  for (int s = 0; s < drawing.curves.back().segment_count(); s++) {
    shape.edges.push_back({int(drawing.curves.size()) - 1, s});
  }
  drawing.shapes.push_back(std::move(shape));
  if (options.trim && !closes) {
    drawing_trim_overshoots(drawing, int(drawing.curves.size()) - 1, LINE_OVERSHOOT_PIXELS * pixel, pixel);
    /* A trimmed end keeps no handle past it, here as well as after the PC's operator, so the iPad's engine (which
     * runs no operator) makes the same line. */
    drawing_open_end_handles_clear(drawing);
  }
  return true;
}


bool traced_stroke_drawing(const Style &style, const InkStroke &ink, bool lifted, int shapes_before,
                           VectorDrawing &r_drawing, const TimingCurve &pressure_curve)
{
  const std::vector<TracedKnot> knots = traced_knots(style, ink, lifted, pressure_curve);
  if (knots.size() < 2) {
    return false;
  }
  r_drawing = VectorDrawing();
  /* Placeholders: the seed is the shape's place in its drawing. */
  r_drawing.shapes.resize(size_t(std::max(shapes_before, 0)));
  r_drawing.curves.push_back(traced_curve(r_drawing, knots));
  Shape shape;
  shape.style = style;
  brush_tip_required(shape.style.brush);
  shape.style.line_width = ink.view().half_width * 2.0f;
  shape.has_fill = false;
  shape.seed = traced_seed(ink);
  /* Still being drawn, it keeps its end taper: the Traced engine tapers back from wherever the pen is. */
  for (int s = 0; s < r_drawing.curves.back().segment_count(); s++) {
    shape.edges.push_back({0, s});
  }
  r_drawing.shapes.push_back(std::move(shape));
  return true;
}


std::vector<InkSample> traced_samples(const TracedStabilizer &stabilizer, float pixel)
{
  std::vector<InkSample> samples;
  const auto add = [&](const StabilizerSample &s) {
    InkSample in;
    in.pos = float2(float(s.x), float(s.y)) * pixel;
    in.pressure = std::clamp(float(s.pressure), 0.0f, 1.0f);
    in.tilt = {float(s.tilt_x), float(s.tilt_y)};
    in.time = s.time_ms / 1000.0;
    samples.push_back(in);
  };
  for (const StabilizerSample &s : stabilizer.outputs()) {
    add(s);
  }
  for (const StabilizerSample &s : stabilizer.tail()) {
    add(s);
  }
  return samples;
}

}  // namespace oanim
