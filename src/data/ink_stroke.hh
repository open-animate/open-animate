/* SPDX-License-Identifier: MPL-2.0
 *
 * This Source Code Form is subject to the terms of the Mozilla Public License, v. 2.0. If a copy of the MPL was not
 * distributed with this file, You can obtain one at https://mozilla.org/MPL/2.0/.
 *
 * Follows the stroke engine of Ruwa (https://github.com/LuskusDeus/Ruwa, version 0.3.5, MPL-2.0): its stroke stabilizer and stroke
 * host (StrokeStabilizer.h, BrushStrokeHost.cpp), written again for Open Animate. Unlike the rest of Open Animate,
 * which is GPL-3.0-or-later, this file stays under the MPL-2.0. */

#pragma once

/* The Stroke Pen's engine: turns what the pen or mouse sends into a line. Nothing here knows about the
 * window, so it runs the same in a background test.
 *
 * InkStroke takes samples as they come and keeps the line so far, in the way of Ruwa's stroke engine (our own code):
 * pressure smoothed along the line by a critically damped follower, the samples put on a steady clock (a pen's
 * samples come in bursts), one Stabilization amount (two smoothing stages one after the other, lagging the pen by
 * amount^2 seconds, pressure lagging with them), one point for each sample, and with stabilization on the last few
 * points evened out as they come and joined by Catmull-Rom curves. Nothing moves after it is drawn: tail() is what
 * is still being evened out and, stabilized, the line's run on from there to the pen, running on to
 * where the pen lifted, slowing into it as the stabilizer would with the pen held there; finish() adds exactly that,
 * so the line shown while drawing is the line that stays, and it ends at the pen. Held still while down (hold()),
 * the line itself creeps up to the pen the same way.
 *
 * Every draw mode gathers its samples here. A freehand line is the Traced engine's (ops/draw_ops.cc traced_knots, from
 * inputs()), and a Fill Pen's the area that line covers (traced_fill_area); the erasers go by the points, as an area
 * (ink_area), and a fill's edge is fitted to either (ink_fit_ring).
 *
 * Sizes that are about the hand (smoothing, tolerance) are in screen pixels, the same at any zoom. */

#include <array>
#include <utility>
#include <vector>

#include "anim/timing_curve.hh"
#include "core/math.hh"

namespace oanim {

struct FillPiece;
struct BrushSettings;

/* What the Draw tool draws: freehand strokes; with the Bezier Pen, clicking to add points along a curve; with the
 * Fill Pen, filled areas; with the Fill Bucket, the area a click is closed in. And what
 * it takes away: with the Fill Eraser, areas of fills; with the Stroke Eraser, the brushed parts of lines; with the
 * Vector Trimmer, pieces of line out to where they cross. */
enum class DrawMode { Freehand, Pen, FillPen, FillEraser, StrokeEraser, Trimmer, FillBucket };
/* The kinds of pen that take away what they brush. */
inline bool draw_mode_cuts(DrawMode mode)
{
  return mode == DrawMode::FillEraser || mode == DrawMode::StrokeEraser || mode == DrawMode::Trimmer;
}
/* The kinds of pen that brush a width of their own, the others drawing lines. */
inline bool draw_mode_paints(DrawMode mode)
{
  return mode == DrawMode::FillPen || draw_mode_cuts(mode);
}
/* The kinds of pen that draw with a brush: the line's, or only its shape for a fill (fill_pen_brush). */
inline bool draw_mode_brushed(DrawMode mode)
{
  return mode == DrawMode::Freehand || mode == DrawMode::FillPen;
}
/* The pen a stroke draws with: `mode`, or with the pen's other end (`eraser`) its matching eraser, as the viewport's
 * Ctrl does. */
inline DrawMode draw_mode_stroke(DrawMode mode, bool eraser)
{
  return eraser && mode == DrawMode::FillPen    ? DrawMode::FillEraser
         : eraser && mode == DrawMode::Freehand ? DrawMode::StrokeEraser
                                                : mode;
}

/* What a mouse's speed does to its pressure (the Draw tool's Use Pressure dropdown): nothing (it presses fully), or
 * the faster it goes the harder it presses, or the lighter. */
enum class MousePressure { None, FasterHeavier, FasterLighter };

/* An eraser's own settings (the Draw tool's header with an eraser picked; the shelf's Stroke Eraser, Fill Eraser and
 * Vector Trimmer are presets of them): what it takes, lines, fills or both; how much of a line it touches goes (the
 * part it passes over, the whole line, or out to the nearest lines it crosses,
 * those of the line's own drawing or of every drawing shown); and how a line it parts ends: Round, or Eraser Edge,
 * where the line narrows and moves off the side the eraser bit deeper, each point the widest round stamp that fits in
 * what the eraser left (data/line_cut.hh). */
enum class EraseWhat { Lines, Fills, Both };
enum class EraseLine { Touched, Whole, ToCrossings };
enum class EraseEnds { Round, EraserEdge };
struct EraseSettings {
  EraseWhat what = EraseWhat::Lines;
  EraseLine line = EraseLine::Touched;
  bool crossings_all_layers = false;
  EraseEnds ends = EraseEnds::Round;
  /* The Fill Eraser's smoothing, a brush's own Stabilization and Wobble Filter (BrushSettings::stabilize_window,
   * wobble_filter, wobble_expression); 0 and 0, off: it goes where the pen did (eraser_smoothed). */
  int stabilize_window = 0;
  int wobble_filter = 0;
  int wobble_expression = 50;
  bool lines() const { return what != EraseWhat::Fills; }
  bool fills() const { return what != EraseWhat::Lines; }
  bool operator==(const EraseSettings &) const = default;
};

struct InkSettings {
  /* Stabilization, 0-1: the line lags the pen by amount^2 seconds (0.3: 90 ms), smoothing away a hand's wobble; 0
   * keeps the pen's samples as they came, joined by straight lines. */
  float stabilization = 0.25f;
  /* How closely the Bezier points follow the line, 0-1: from 2.5 pixels off and fewest points to 0.25
   * pixels off; 1 keeps every point. */
  float fidelity = 0.5f;
  /* Pressure sets width; how pressure maps to size: a Bezier from (0, 0) to (1, 1) through these two handles. */
  bool use_pressure = true;
  float2 pressure_curve_a = {1.0f / 3.0f, 1.0f / 3.0f};
  float2 pressure_curve_b = {2.0f / 3.0f, 2.0f / 3.0f};
  /* The thinnest the line gets from pressure, speed and tilt, as a fraction of its width. */
  float min_size = 0.15f;
  /* How much pen speed thins the line, and how much a pen held upright does (leaning it widens the line
   * as the side of a pencil), 0-1. */
  float speed_width = 0.0f;
  float tilt_width = 0.0f;
  /* How much pen speed fades the line, and how much leaning the pen does (0-1). Speed's two run from -1
   * to 1: above 0 drawing fast thins or fades the line, below 0 drawing slowly does. */
  float speed_opacity = 0.0f;
  float tilt_opacity = 0.0f;
  /* The brush's stamps turn the way the pen leans, by `pen_amount` (0-1) of it, plus `pen_offset` degrees: each
   * point's InkPoint::turn. */
  bool follow_pen = false;
  float pen_amount = 1.0f;
  float pen_offset = 0.0f;
  /* Start and End Taper, 0-1 of TAPER_WIDTHS times the brush's size: the line's ends grow from a point to its width,
   * in each end's shape. The opacity's own, as long and in the same units: the ends fade in from nothing, evenly.
   * None takes more than a third of the line: on a short one all shorten alike, so its middle stays full. Same Start
   * and End: the end tapers as the start does (its lengths and shape). */
  float taper_start = 0.0f;
  float taper_end = 0.0f;
  float opacity_taper_start = 0.0f;
  float opacity_taper_end = 0.0f;
  bool taper_same = false;
  /* Tapers by time instead: each end 0-1 of TAPER_SECONDS of the pen's own time, so a quick flick
   * tapers far and a slow end little, and a pause (the narrowing all in one place, under the line's width there)
   * leaves a round end. No third-of-the-line limit: a quick short stroke can be all taper. */
  bool taper_time = false;
  /* Each size taper's shape from its tip to the line's width (a BrushFalloff, Smooth to Linear as Hardness's, or
   * Custom: its curve from the tip, x 0, to full, x 1); Inverse Square is the eased point tapers always had. */
  int taper_start_shape = 4;
  int taper_end_shape = 4;
  TimingCurve taper_start_curve;
  TimingCurve taper_end_curve;
  /* Drawn with a pen (one that sends pressure): InkStroke sets it from its samples. */
  bool pen = false;
  /* Drawn with a finger on a touch screen: no pressure, but timed as a pen's samples are (a Traced brush's stabilizer
   * and corners read it). */
  bool touch = false;
  /* Size Unit: View keeps the line one size on screen at any zoom, `view_size` screen pixels across; Scene (off)
   * keeps it one size in the drawing, the width field's document pixels. */
  bool size_view = false;
  float view_size = 6.0f;
  /* A flat nib held at `nib_angle` degrees (from across, anticlockwise), as a calligraphy pen: a line drawn along
   * its edge loses `nib_direction` (0-1) of its width, one drawn across it keeps all of it. */
  float nib_angle = 30.0f;
  float nib_direction = 0.0f;
  /* Pressure sets each point's opacity too, through the same curve, from `min_opacity` (pressing lightly) to
   * solid. */
  bool opacity_pressure = false;
  float min_opacity = 0.1f;
  /* How much a lighter touch lowers the stamps' flow and lets the grain bleed in (BrushSettings::draw_flow_pressure,
   * draw_bleed_pressure): with either, the fit keeps each point's pressure (InkPoint::pressure) close. */
  float flow_pressure = 0.0f;
  float bleed_pressure = 0.0f;
  /* The brush's own dynamics read the pen (its pressure, lean or speed): the fit keeps each point's pressure close too. */
  bool pen_dynamics = false;
  /* The Draw tool's Use Pressure (the toolbar's, over every pen and brush; draw_ink sets these from ToolSettings):
   * off, every sample presses fully. On, a pen's pressure goes through `tool_curve_a`/`b` (a Bezier from (0, 0) to
   * (1, 1), as pressure_curve_a/b) before the pen's or brush's own curve; and a mouse's comes from its speed, as
   * `mouse_pressure` says. */
  bool pressure_off = false;
  float2 tool_curve_a = {1.0f / 3.0f, 1.0f / 3.0f};
  float2 tool_curve_b = {2.0f / 3.0f, 2.0f / 3.0f};
  MousePressure mouse_pressure = MousePressure::None;
  /* An eraser's: what it takes and how (EraseSettings). */
  EraseSettings erase;
  bool operator==(const InkSettings &) const = default;
};

/* How many of the brush's widths a taper of 1 runs over, or by time how many seconds. */
inline constexpr float TAPER_WIDTHS = 20.0f;
inline constexpr float TAPER_SECONDS = 0.5f;

struct InkSample {
  /* Layer space. */
  float2 pos;
  float pressure = 1.0f;
  /* Degrees, across and up. */
  float2 tilt;
  /* Seconds. */
  double time = 0.0;
  /* A stabilized place's: how many more samples the pen sent before it moved on (StabilizerSample::held). */
  int held = 0;
};

/* The sizes a stroke is drawn at: layer units per screen pixel; the line's half width, and a document
 * pixel, in layer units. */
struct InkView {
  float pixel = 1.0f;
  float half_width = 0.0f;
  float document_pixel = 1.0f;
  /* Seconds from the pen going down to the moment the line is seen at, where a taper by time ends (InkStroke::view()
   * sets it); below 0, at the last point. */
  float end_time = -1.0f;
};

/* A place on the smoothed line. */
struct InkPoint {
  /* Layer space. */
  float2 pos;
  /* As MeshPoint::radius: a fraction of the line's width. */
  float radius = 1.0f;
  /* Screen pixels a second. */
  float speed = 0.0f;
  /* As MeshPoint::opacity: 1 unless pressure sets it. */
  float opacity = 1.0f;
  /* As MeshPoint::stamp_turn. */
  float turn = 0.0f;
  /* As MeshPoint::pressure: the pen's pressure through the pressure curve. */
  float pressure = 1.0f;
  /* As MeshPoint::tilt (0 upright, 1 flat) and MeshPoint::taper (0 at a taper's tip, 1 clear of it, ink_taper). */
  float tilt = 0.0f;
  float taper = 1.0f;
  /* Seconds from the pen going down to the line getting here, by the pen's own sample times. */
  float time = 0.0f;
};

class InkStroke {
 public:
  void begin(const InkSettings &settings, const InkView &view);
  /* Takes the next sample. */
  void add(const InkSample &sample);
  /* The pen held down at `now` (seconds, the samples' clock): when no sample has come for longer than they usually
   * take, the pen's last place is taken again, so a stabilized line creeps up to a pen held still. Whether it
   * was (the line may have grown). */
  bool hold(double now);
  bool empty() const { return recent_.empty(); }
  /* The last sample's place, in layer space. */
  float2 last_sample() const;
  /* The line so far: it only grows until finish(). */
  const std::vector<InkPoint> &points() const { return points_; }
  /* What follows points() as the line would end if the pen lifted now: the last few places, still being evened
   * out, and stabilized the run on from them to the pen. */
  std::vector<InkPoint> tail() const;
  /* tail(), and with no stabilization on to `pen` (layer space), where the pen is about to be: only to show, the
   * next samples taking its place. */
  std::vector<InkPoint> tail(float2 pen) const;
  /* The pen lifted: the line runs on to where the pen left, and ends. */
  void finish();

  const InkSettings &settings() const { return settings_; }
  /* How the line is seen, and when: InkView::end_time is the latest the pen was known to be down, once the line has
   * caught up with it (a stabilized line still trailing a moving pen ends where it got to, when the pen was there). */
  InkView view() const;
  /* Everything the line was given, to draw it again: each sample as add() took it, and each hold() as a sample at its
   * moment whose place is not a number (as oanim.wm.ink_stroke takes them); and the view it began with. */
  const std::vector<InkSample> &inputs() const { return inputs_; }
  /* The same, each sample's pressure as Use Pressure took it (InkSettings::pressure_off, tool_curve_a/b,
   * mouse_pressure): what a Traced brush's stabilizer is fed. */
  const std::vector<InkSample> &pressed_inputs() const { return pressed_inputs_; }
  const InkView &begun_view() const { return view_; }

 private:
  struct Raw {
    /* Screen pixels. */
    float2 pos;
    double time = 0.0;
    float pressure = 1.0f;
    float2 tilt;
  };
  /* A place the stabilizer gave (screen pixels), with what it was drawn with there. */
  struct Node {
    float2 pos;
    float pressure = 1.0f;
    float2 tilt;
    float speed = 0.0f;
    /* When it was laid down, by the samples' own clock (not the steady one, which leaves pauses out). */
    double time = 0.0;
  };
  /* Where the points so far got to: the last point's place (screen pixels), and the way the line has been heading
   * there (a unit, smoothed), for the nib. */
  struct Emitted {
    float2 pos;
    float2 heading;
  };
  /* The stabilizer as it goes (screen pixels): what the line's end is made from, copied to run it on to the pen
   * without the stroke's points. */
  struct Follow {
    /* The pen's place after its input smoothing, the two stages (place and pressure), and where it was heading at the
     * last sample. */
    float2 input;
    std::array<float2, 2> stage;
    std::array<float, 2> stage_pressure = {1.0f, 1.0f};
    float2 target;
    float target_pressure = 1.0f;
    /* Places on the line (the last few, for its curves) and the window still being evened out. */
    std::vector<Node> done, window;
    Emitted emitted;
    /* The steady clock, and when the last place was taken. */
    double clock = 0.0, taken_at = 0.0;
    /* Running on to the pen (run_on): the moment the line's end stood for then, how far it was from the pen (0 when
     * not running on) and how fast the pen went at its last samples (screen pixels a second). */
    double run_on_time = 0.0;
    float run_on_distance = 0.0f, run_on_speed = 0.0f;
  };

  float radius(float pressure, float2 tilt, float speed, float nib = 1.0f) const;
  float opacity(float pressure, float2 tilt, float speed) const;
  float turn(float2 tilt) const;
  InkPoint point(const Node &node, float nib) const;
  /* How much of the width the nib leaves for a line heading `heading` (screen pixels; 1 with no nib). */
  float nib(float2 heading) const;
  void emit(std::vector<InkPoint> &out, Emitted &at, const Node &node) const;
  /* The Catmull-Rom curve from `a` to `b` (`before` and `after` their neighbours), in points. */
  void emit_curve(std::vector<InkPoint> &out, Emitted &at, const Node &before, const Node &a, const Node &b,
                  const Node &after) const;
  /* The window's oldest place, done with: on to the line. */
  void commit(std::vector<InkPoint> &out, Emitted &at, std::vector<Node> &done, std::vector<Node> &window) const;
  void even_out(std::vector<Node> &window, const std::vector<Node> &done, int passes) const;
  float follow_pressure(const Raw &raw, float moved, double dt);
  /* A sample's pressure as the Draw tool's Use Pressure takes it (InkSettings::pressure_off, tool_curve_a/b,
   * mouse_pressure); `pen`: it came from a pen. */
  float tool_pressure(const InkSample &sample, bool pen);
  double clock_step(double time);
  /* One place for a sample, from `f`, its finished points onto `out`. */
  void take(Follow &f, std::vector<InkPoint> &out, const Raw &raw, double step, bool held) const;
  /* As if the pen lifted now: the stabilizer going on with the pen held at its last place until the line gets there,
   * then the rest evened out; the points after `out`'s, and `f` left at the line's end. */
  std::vector<InkPoint> ending(Follow &f) const;
  float recent_speed() const;
  /* How zoomed in the view is: screen pixels a document pixel. */
  float zoom() const;

  InkSettings settings_;
  InkView view_;
  std::vector<InkPoint> points_;
  /* The last moments' samples, oldest first. */
  std::vector<Raw> recent_;
  /* The pen's last samples (more than recent_ keeps), for how long it has been still at its last place. */
  std::vector<Raw> path_;
  std::vector<InkSample> inputs_, pressed_inputs_;
  /* The last gaps between samples coming (seconds), for the clock and for how long a pen held still waits. */
  std::vector<double> gaps_;
  /* How far the steady clock (Follow::clock) runs from the samples' own times; whether the last place taken was the
   * pen held still (the next sample resumes). */
  double clock_offset_ = 0.0;
  /* When the pen went down, and the latest it was known to be down (a sample's time, or a hold's). */
  double start_ = 0.0, latest_ = 0.0;
  bool held_ = false;
  /* How late samples reach us after the moment they carry (a tablet's own clock): when each frame with new ones
   * waited, and how long the newest had taken; the newest's moment then. */
  std::vector<std::pair<double, double>> delays_;
  double delay_seen_ = -1.0;
  /* Pressure's follower (its value and rate). */
  float pressure_ = 1.0f, pressure_rate_ = 0.0f;
  /* A mouse's speed for Mouse Pressure (screen pixels a second, smoothed), and its last sample (screen pixels). */
  float mouse_speed_ = 0.0f;
  float2 mouse_pos_;
  double mouse_time_ = 0.0;
  bool mouse_seen_ = false;
  Follow f_;
  /* The way the pen last leaned (radians), for Follow Pen Direction while it is upright. */
  float azimuth_ = 0.0f;
  /* Whether the pen has leaned at all yet (a mouse never does). */
  bool leaned_ = false;
  bool finished_ = false;
  /* InkView::end_time as the pen lifted (the places still being evened out are on the line by then). */
  float finished_end_ = -1.0f;
};

/* Stabilization for settings saved before it was one amount, with about the same lag: the stabilizer (0 Off, 1 Smart,
 * 2 Pulled String, 3 StreamLine), Smart's smoothing, the string's length, and StreamLine's three. */
float ink_stabilization_from_old(int stabilizer, float smoothing, float string_length, float streamline,
                                 float averaging, float motion_filtering);
/* Start or End Taper for one saved as a `fraction` of TAPER_WIDTHS_MAX line widths, as long. */
float ink_taper_from_old(float fraction);

/* How far (screen pixels) the Bezier points may be off for a `fidelity`. */
float ink_tolerance(float fidelity);
/* A pen's pressure (0-1) as the Draw tool's Use Pressure takes it (InkSettings::tool_curve_a/b; with it off, full). */
float ink_tool_pen_pressure(const InkSettings &settings, float pressure);
/* Tapers saved before the opacity had its own (with Thins, what one taper thinned: -1 what pressure set, else 1 the
 * size, 2 the opacity, 3 both): the size's lengths kept where it thinned the size, the opacity's as long where it
 * thinned the opacity, each else none. */
void ink_tapers_from_thins(int thins, bool pressure, bool opacity_pressure, float &start, float &end,
                           float &opacity_start, float &opacity_end);
/* Narrows the line's ends by the settings' size tapers, and fades them by its opacity tapers. */
void ink_taper(std::vector<InkPoint> &points, const InkSettings &settings, const InkView &view);

/* The Drawing settings of `brush` over `tool` (the Draw tool's own: Fidelity, Size Unit and what only erasers use
 * stay). */
InkSettings ink_settings_from_brush(const BrushSettings &brush, const InkSettings &tool);
/* `ink`'s Drawing settings written into `brush`. */
void ink_settings_to_brush(const InkSettings &ink, BrushSettings &brush);

/* A Bezier point of a fill's edge or a quick shape: handles as offsets from it, in line unless it is a corner. */
struct InkKnot {
  float2 pos;
  float radius = 1.0f;
  float2 handle_in, handle_out;
  bool corner = false;
  float opacity = 1.0f;
  /* As MeshPoint's: what the pen did there, for the brush's dynamics. */
  float pressure = 1.0f, tilt = 0.0f, azimuth = 0.0f, speed = 0.0f;
};

/* A closed outline (a fill's edge, a polygon of many short sides in layer space) as Bezier points, at least three,
 * within `tolerance` screen pixels; `pixel`: layer units a screen pixel stands for. Corners are where it turns
 * sharply at a single point, there being no pen to have slowed for them. */
std::vector<InkKnot> ink_fit_ring(const std::vector<float2> &ring, float tolerance, float pixel);
/* A finished line as discs along it, tapered: `radii` in layer units. What an eraser covers. */
struct InkSweep {
  std::vector<float2> centers;
  std::vector<float> radii;
  /* On a drawing scaled unevenly against the one drawn on, where its discs aren't round: the discs stay in the other's
   * space, and this takes a place of the drawing's there. */
  bool apart = false;
  Transform2D to_discs;
};
InkSweep ink_sweep(std::vector<InkPoint> points, const InkSettings &settings, const InkView &view);
/* What a finished line covers, as an area (data/fill_area.hh). */
std::vector<FillPiece> ink_area(const std::vector<InkPoint> &points, const InkSettings &settings, const InkView &view);

}  // namespace oanim
