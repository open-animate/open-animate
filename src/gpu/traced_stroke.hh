#pragma once

/* A Stroke Pen stroke made into its line (the Traced engine's: the pen's samples through the brush's stabilizer, its
 * points the path's), with nothing of the app around it: the Draw tool's operators make their lines with it
 * (ops/draw_ops.cc), and so does the iPad's page, built for Safari (src/web), so a line drawn on either is the same
 * line. The pen's pressure curve (Preferences') is given, not read. */

#include <cstdint>
#include <vector>

#include "data/fill_area.hh"
#include "data/ink_stroke.hh"
#include "data/traced_stabilizer.hh"
#include "data/vector.hh"
#include "gpu/traced_line.hh"

namespace oanim {

struct TimingCurve;

/* A Traced brush's stabilizer for a stroke, as its settings say. */
StabilizerSettings traced_stabilizer_settings(const BrushSettings &brush, bool pen);
/* What a Traced line is drawn with: the Draw tool's colours and the stroke's width, its samples read at the screen's
 * `pixel` against the line's pixel `ps`. */
TracedLook traced_look(const Style &style, const InkStroke &ink, float pixel, float ps);
/* A Traced brush as a stroke draws with it: with the Draw tool's Use Pressure off (the stroke's InkSettings), nothing
 * of it follows pressure (no size or opacity from it, and no pressure ramps at the ends). */
BrushSettings traced_stroke_brush(const BrushSettings &style_brush, const InkStroke &ink);
/* What a Traced brush's stabilizer is fed: the stroke's samples, each pressure as Use Pressure took it
 * (InkStroke::pressed_inputs), a pen's each raw reading through `pressure_curve` first (Preferences' pen pressure
 * curve; empty: as it comes). */
std::vector<InkSample> traced_inputs(const InkStroke &ink, const TimingCurve &pressure_curve);
/* The stabilizer's outputs, then (while drawing) the throwaway tail toward the pen, in layer space. */
std::vector<InkSample> traced_samples(const TracedStabilizer &stabilizer, float pixel);
/* A Traced brush's line on a vector layer, as far as the stroke has come (`lifted`: as it ends): the pen's samples
 * through the brush's stabilizer (fed from the start, so the live line and the finished one agree), and the path
 * through them as the line's points, in the document's pixels. */
std::vector<TracedKnot> traced_knots(const Style &style, const InkStroke &ink, bool lifted,
                                     const TimingCurve &pressure_curve);
/* Those of traced_knots its line needs: a slow pen's samples lie much closer together than that, so runs of them become
 * one curve each where the line stays within a small part of a screen pixel. */
std::vector<TracedKnot> traced_knots_kept(const Style &style, const InkStroke &ink, std::vector<TracedKnot> knots);
/* A Traced line's seed, saved with it (Shape::seed): a hash of the stroke's first sample (its time, place, pressure
 * and tilt), the same for the line drawn live and the one it ends as, so they have the same stamps, and different for
 * two strokes drawn one after the other. */
uint64_t traced_seed(const InkStroke &ink);
/* A Traced line's points as a curve on `drawing`, its points the path's; `first` and `last` (unless -1): points already
 * there its ends weld to, which keep their own pen data. */
Curve traced_curve(VectorDrawing &drawing, const std::vector<TracedKnot> &knots, int first = -1, int last = -1);

/* How near (screen pixels) a line's end welds to a point, and how far past its last crossing it may overshoot and be
 * trimmed. */
inline constexpr float LINE_WELD_PIXELS = 8.0f;
inline constexpr float LINE_OVERSHOOT_PIXELS = 30.0f;

/* The Draw tool's options a finished line follows. */
struct TracedLineOptions {
  /* Close and Fill: a stroke ending near its start closes, filled. */
  bool fill = false;
  /* Weld Ends: its ends join points they finish on. */
  bool weld = false;
  /* Trim Overshoots: its ends past the last line they crossed go. */
  bool trim = false;
  bool operator==(const TracedLineOptions &) const = default;
};

/* A Traced brush's stroke as a line on `drawing`, in `style`: closed (and filled) where it ends or the pen lifted near
 * its start, else its ends welded to points they end on and its overshoots past a crossing trimmed, as `options` say.
 * Only its ends change: the rest of its points stay those the path needs (traced_knots_kept). `r_closed`: whether it
 * closed. False: under two points. */
bool traced_line_add(VectorDrawing &drawing, const Style &style, const InkStroke &ink, const TracedLineOptions &options,
                     const TimingCurve &pressure_curve, bool *r_closed = nullptr);

/* A brush's line through `ink`'s samples, as the Draw tool makes it: on `r_drawing`, after `shapes_before` empty
 * shapes, one shape in `style`, as wide as the stroke. `lifted`: as it ends, its end tapered; else as it is still
 * being drawn, to the stabilizer's tail with no end taper yet. False: under two points. */
bool traced_stroke_drawing(const Style &style, const InkStroke &ink, bool lifted, int shapes_before,
                           VectorDrawing &r_drawing, const TimingCurve &pressure_curve);

/* The brush a Fill Pen draws with: only `brush`'s shape, since a fill is one flat colour. Its size and what moves it, its
 * tapers, its nib's thickness and angle and how it steadies the hand stay; its tip's picture, texture, scattering, colour
 * changes, layers and random stamps go, and its stamps lie as close as a smooth edge needs for a nib `pixels` across. */
BrushSettings fill_pen_brush(const BrushSettings &brush, float pixels);
/* An eraser's stroke, finished, smoothed as `erase` says: the pen's samples through the stabilizer a pen's line goes
 * through, ending where the pen lifted. `ink` as it is with both off. */
InkStroke eraser_smoothed(const InkStroke &ink, const EraseSettings &erase);
/* What a Fill Pen's stroke covers (layer space): its line as the Stroke Pen draws it with `style`'s brush, as wide as the
 * stroke, filled in. `lifted` as traced_knots. Empty: nothing drawn yet. */
std::vector<FillPiece> traced_fill_area(const Style &style, const InkStroke &ink, bool lifted,
                                        const TimingCurve &pressure_curve);

}  // namespace oanim
