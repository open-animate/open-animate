/* A Stroke Pen stroke made into its line (traced_stroke.hh): moved here from ops/draw_ops.cc so the iPad's page, built
 * for Safari, makes its lines with the same code. */

#include "gpu/traced_stroke.hh"

#include <algorithm>
#include <cmath>
#include <cstring>
#include <string>

#include "anim/timing_curve.hh"
#include "assets/brushes.hh"
#include "core/profile.hh"
#include "data/line_cut.hh"
#include "data/wobble_filter.hh"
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


/* --- Fewer points ------------------------------------------------------------------------------------------------- */

/* A pen drawing slowly sends samples much closer together than its line needs points: runs of the path's pieces become
 * one curve each where the line stays where it was. A run is 16, 8, 4 or 2 pieces starting at a multiple of its length,
 * the longest that holds, so the points already behind the pen stay put while a line is drawn. The curve keeps the
 * run's ends and the ways it leaves and comes in; its handles' lengths are the least squares fit of P. J. Schneider,
 * "An Algorithm for Automatically Fitting Digitized Curves" (Graphics Gems, 1990), with his Newton steps for where each
 * place falls on it. */
static constexpr size_t THIN_RUN_MOST = 16;
/* How far (screen pixels) the curve may be from the path's places, and what the pen did there from what its ends give. */
static constexpr float THIN_AWAY = 0.05f, THIN_PRESSURE = 0.015f, THIN_TILT = 0.02f, THIN_SPEED = 0.04f;
static constexpr int THIN_STEPS = 3;

static float2 cubic_at(const float2 c[4], float t)
{
  const float s = 1.0f - t;
  return c[0] * (s * s * s) + c[1] * (3.0f * s * s * t) + c[2] * (3.0f * s * t * t) + c[3] * (t * t * t);
}

/* Whether the pen did along knots `a` to `b` what a piece between the two gives its stamps: a mix of its ends, by the
 * curve's parameter (`t`, two a piece, as knots_run_fit's places). */
static bool knots_run_pen_even(const std::vector<TracedKnot> &knots, size_t a, size_t b, const std::vector<float> &t)
{
  const TracedKnot &first = knots[a], &last = knots[b];
  for (size_t i = a + 1; i < b; i++) {
    const float f = t[2 * (i - a)];
    const TracedKnot &k = knots[i];
    const auto off = [&](float from, float to, float is) { return std::abs(from + (to - from) * f - is); };
    float turn = 0.0f;
    if (k.tilt > THIN_TILT) {
      const float to = std::remainder(last.azimuth - first.azimuth, 6.2831853f);
      turn = std::abs(std::remainder(k.azimuth - first.azimuth - to * f, 6.2831853f)) * k.tilt;
    }
    if (off(first.pressure, last.pressure, k.pressure) > THIN_PRESSURE || off(first.tilt, last.tilt, k.tilt) > THIN_TILT ||
        off(first.speed, last.speed, k.speed) > THIN_SPEED || turn > THIN_TILT)
    {
      return false;
    }
  }
  return true;
}

/* The one curve for knots `a` to `b`, if there is one: its two handles. */
static bool knots_run_fit(const std::vector<TracedKnot> &knots, size_t a, size_t b, float pixel, float2 &r_out,
                          float2 &r_in)
{
  /* Places on the path, two a piece, with how far along it each is. */
  std::vector<float2> at;
  std::vector<float> along;
  float total = 0.0f;
  at.push_back(knots[a].pos);
  along.push_back(0.0f);
  for (size_t i = a; i < b; i++) {
    const float2 c[4] = {knots[i].pos, knots[i].pos + knots[i].handle_out, knots[i + 1].pos + knots[i + 1].handle_in,
                         knots[i + 1].pos};
    for (const float2 p : {cubic_at(c, 0.5f), c[3]}) {
      total += distance(at.back(), p);
      at.push_back(p);
      along.push_back(total);
    }
  }
  if (!(total > 1e-12f)) {
    return false;
  }
  for (float &d : along) {
    d /= total;
  }
  const TracedKnot &first = knots[a], &last = knots[b];
  const auto way = [](float2 handle, float2 other) {
    const float2 d = length(handle) > 1e-12f ? handle : other;
    const float l = length(d);
    return l > 1e-12f ? d / l : float2(0.0f, 0.0f);
  };
  const float2 u = way(first.handle_out, knots[a + 1].pos - first.pos);
  const float2 v = way(last.handle_in, knots[b - 1].pos - last.pos);
  const float2 p0 = first.pos, p3 = last.pos;
  std::vector<float> t = along;
  for (int step = 0; step < THIN_STEPS; step++) {
    double c00 = 0.0, c01 = 0.0, c11 = 0.0, x0 = 0.0, x1 = 0.0;
    for (size_t i = 1; i + 1 < at.size(); i++) {
      const float s = 1.0f - t[i], b1 = 3.0f * s * s * t[i], b2 = 3.0f * s * t[i] * t[i];
      const float2 rest = at[i] - p0 * (s * s * s + b1) - p3 * (b2 + t[i] * t[i] * t[i]);
      const float2 a0 = u * b1, a1 = v * b2;
      c00 += dot(a0, a0);
      c01 += dot(a0, a1);
      c11 += dot(a1, a1);
      x0 += dot(a0, rest);
      x1 += dot(a1, rest);
    }
    const double det = c00 * c11 - c01 * c01;
    if (!(std::abs(det) > 1e-9 * c00 * c11)) {
      return false;
    }
    const float out = float((x0 * c11 - x1 * c01) / det), in = float((c00 * x1 - c01 * x0) / det);
    /* Handles that point back, or past the run's length, are a loop or a turn: not this run. */
    if (!(out > 0.0f) || !(in > 0.0f) || out > total || in > total) {
      return false;
    }
    r_out = u * out;
    r_in = v * in;
    const float2 c[4] = {p0, p0 + r_out, p3 + r_in, p3};
    float away = 0.0f;
    const std::vector<float> was = t;
    for (size_t i = 1; i + 1 < at.size(); i++) {
      const float s = 1.0f - t[i];
      const float2 d = cubic_at(c, t[i]) - at[i];
      const float2 d1 = ((c[1] - c[0]) * (s * s) + (c[2] - c[1]) * (2.0f * s * t[i]) + (c[3] - c[2]) * (t[i] * t[i])) * 3.0f;
      const float2 d2 = ((c[2] - c[1] * 2.0f + c[0]) * s + (c[3] - c[2] * 2.0f + c[1]) * t[i]) * 6.0f;
      away = std::max(away, length(d));
      const float under = dot(d1, d1) + dot(d, d2);
      if (std::abs(under) > 1e-20f) {
        t[i] = std::clamp(t[i] - dot(d, d1) / under, 0.0f, 1.0f);
      }
    }
    if (away <= THIN_AWAY * pixel) {
      return knots_run_pen_even(knots, a, b, was);
    }
  }
  return false;
}

/* The path's knots with those its line doesn't need left out. Its first and last pieces, where the pen's pressure ramps
 * up and down, and its corners stay. */
static std::vector<TracedKnot> knots_thinned(const std::vector<TracedKnot> &knots, float pixel)
{
  if (knots.size() < 5) {
    return knots;
  }
  std::vector<TracedKnot> out = {knots[0], knots[1]};
  const size_t end = knots.size() - 2;
  for (size_t i = 1; i < end;) {
    size_t run = 1;
    for (size_t n = THIN_RUN_MOST; n > 1 && run == 1; n /= 2) {
      if ((i - 1) % n != 0 || i + n > end) {
        continue;
      }
      bool corner = false;
      for (size_t k = i + 1; k < i + n; k++) {
        corner = corner || knots[k].corner;
      }
      float2 handle_out, handle_in;
      if (!corner && knots_run_fit(knots, i, i + n, pixel, handle_out, handle_in)) {
        out.back().handle_out = handle_out;
        out.push_back(knots[i + n]);
        out.back().handle_in = handle_in;
        run = n;
      }
    }
    if (run == 1) {
      out.push_back(knots[i + 1]);
    }
    i += run;
  }
  out.push_back(knots.back());
  return out;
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
  stabilizer_feed(stabilizer, feed,
                  wobble_filtered(traced_inputs(ink, pressure_curve), brush.wobble_filter, brush.wobble_expression, pixel),
                  pixel);
  if (lifted) {
    stabilizer.lift();
  }
  const float ps = ink.view().document_pixel;
  return traced_line_knots(traced_samples(stabilizer, pixel), brush, traced_look(style, ink, pixel, ps), ps, lifted);
}

std::vector<TracedKnot> traced_knots_kept(const Style &style, const InkStroke &ink, std::vector<TracedKnot> knots)
{
  /* Continuous Spraying lays a stamp for each of the pen's reports: each keeps its point. */
  return style.brush.continuous_spray ? knots : knots_thinned(knots, ink.begun_view().pixel);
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
  /* A tap with a Stretched picture lays none of it (traced_stamps_on): no line nobody can see. */
  if (style.brush.ribbon && !style.brush.name.empty() && style.brush.name != BRUSH_ROUND_TIP &&
      std::all_of(knots.begin(), knots.end(), [&](const TracedKnot &k) { return distance(k.pos, knots[0].pos) < 1e-7f; }))
  {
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
  knots = traced_knots_kept(style, ink, std::move(knots));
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
    drawing_pen_end_press(drawing, weld_first);
    drawing_pen_end_press(drawing, weld_last);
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
  const std::vector<TracedKnot> knots = traced_knots_kept(style, ink, traced_knots(style, ink, lifted, pressure_curve));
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
    in.held = s.held;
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

BrushSettings fill_pen_brush(const BrushSettings &from, float pixels)
{
  BrushSettings b = from;
  b.name.clear();
  brush_tip_required(b);
  b.dual = BrushDual();
  b.ribbon = b.scattering = b.color_dynamics = b.grain = b.wet_paint = b.water_edge = b.continuous_spray = false;
  b.scatter_mode = 0;
  b.count = 1;
  b.jitter = b.size_jitter = b.roundness_jitter = b.opacity_jitter = b.count_jitter = 0.0f;
  b.stay_inside_line_art = b.layer_color_on = b.edge_inside = false;
  b.rendering = b.blend = b.paint_detail = 0;
  b.flow = b.draw_opacity = b.layer_opacity = 1.0f;
  b.layer_hidden = false;
  b.falloff = 0;
  b.anti_alias = b.min_width = 0.0f;
  for (BrushDynamics &d : b.dynamics.of) {
    d[BrushInput::Random].on = false;
  }
  for (const BrushDynamic of : {BrushDynamic::Opacity, BrushDynamic::Flow, BrushDynamic::Spacing}) {
    b.dynamics[of] = BrushDynamics();
  }
  /* The stamps' round edges stand in for a curve: for a bend as tight as the nib, a chord of this share of it is off by
   * a twentieth of a pixel at most (a chord's height is its length squared over 8 radii). */
  const float r = std::max(pixels * 0.5f, 0.5f);
  b.spacing = std::clamp(std::sqrt(0.4f * r) / (2.0f * r), 0.02f, 0.25f);
  b.given_size = 1.0f;
  b.spacing_thin = b.flow_by_spacing = false;
  return b;
}

InkStroke eraser_smoothed(const InkStroke &ink, const EraseSettings &erase)
{
  if ((erase.stabilize_window <= 0 && erase.wobble_filter <= 0) || ink.inputs().size() < 2) {
    return ink;
  }
  BrushSettings brush;
  brush.stabilize_window = erase.stabilize_window;
  const InkSettings &settings = ink.settings();
  TracedStabilizer stabilizer;
  stabilizer.begin(traced_stabilizer_settings(brush, settings.pen || settings.touch));
  StabilizerFeed feed;
  const float pixel = ink.begun_view().pixel;
  /* (Its pressure stays the pen's own: the new stroke takes it as the old one did.) */
  stabilizer_feed(stabilizer, feed, wobble_filtered(ink.inputs(), erase.wobble_filter, erase.wobble_expression, pixel),
                  pixel);
  stabilizer.lift();
  InkSettings plain = settings;
  plain.stabilization = 0.0f;
  InkStroke smoothed;
  smoothed.begin(plain, ink.begun_view());
  for (const InkSample &sample : traced_samples(stabilizer, pixel)) {
    smoothed.add(sample);
  }
  smoothed.finish();
  return smoothed.empty() ? ink : smoothed;
}

std::vector<FillPiece> traced_fill_area(const Style &style, const InkStroke &ink, bool lifted,
                                        const TimingCurve &pressure_curve)
{
  const InkView &view = ink.view();
  OANIM_PROFILE("traced_fill_area");
  const float ps = std::max(std::min(view.document_pixel, view.pixel), 1e-9f);
  Style shape_style = style;
  shape_style.brush = fill_pen_brush(style.brush, view.half_width * 2.0f / ps);
  VectorDrawing line;
  if (!traced_stroke_drawing(shape_style, ink, lifted, 0, line, pressure_curve)) {
    return {};
  }
  const Shape &shape = line.shapes.back();
  BrushDabs dabs;
  std::vector<TracedStamp> stamps;
  if (!traced_line_dabs(line, shape, nullptr, nullptr, traced_stroke_brush(shape_style.brush, ink), style.fill, style.sub,
                        ps, traced_line_seed(shape, 0, 0), !lifted, dabs, &stamps))
  {
    return {};
  }
  std::vector<float2> centers, sizes;
  std::vector<float> angles;
  const auto add = [&](float2 at, float rx, float ry, float angle) {
    centers.push_back(at);
    sizes.push_back({rx * ps, ry * ps});
    angles.push_back(angle);
  };
  /* The line's own points between two stamps, where they lie off the way from one to the other: a sharp turn's tip, and
   * the line's end past its last stamp. */
  const Curve &curve = line.curves.back();
  std::vector<std::pair<float2, float>> knots;
  float along = 0.0f;
  for (int s = 0; s < curve.segment_count(); s++) {
    float2 c[4];
    curve_segment_bezier(line, curve, s, c);
    float2 from = c[0];
    for (int i = 1; i <= 16; i++) {
      const float2 to = cubic_at(c, float(i) / 16.0f);
      along += distance(from, to);
      from = to;
    }
    knots.emplace_back(c[3], along);
  }
  size_t k = 0;
  for (size_t i = 0; i < stamps.size(); i++) {
    const TracedStamp &st = stamps[i];
    const float2 at(st.x * ps, st.y * ps);
    add(at, st.rx, st.ry, st.angle);
    const bool last = i + 1 == stamps.size();
    const TracedStamp &next = last ? st : stamps[i + 1];
    const float2 to = last ? at : float2(next.x * ps, next.y * ps);
    for (; k < knots.size() && (last || knots[k].second < next.along * ps); k++) {
      const float2 p = knots[k].first, d = to - at;
      const float len2 = dot(d, d);
      const float t = len2 > 0.0f ? std::clamp(dot(p - at, d) / len2, 0.0f, 1.0f) : 0.0f;
      if (knots[k].second >= st.along * ps && distance(p, at + d * t) > view.pixel * 0.05f) {
        const float f = std::clamp((knots[k].second - st.along * ps) / std::max((next.along - st.along) * ps, 1e-12f), 0.0f, 1.0f);
        add(p, last ? st.rx : st.rx + (next.rx - st.rx) * f, last ? st.ry : st.ry + (next.ry - st.ry) * f, st.angle);
      }
    }
  }
  return fill_sweep(centers, sizes, angles, view.pixel * 0.1f);
}

}  // namespace oanim
