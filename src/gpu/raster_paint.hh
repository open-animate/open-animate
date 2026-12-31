#pragma once

/* Painting a raster layer (data/raster.hh) with a brush: a stroke's state (the layer before it, the Traced engine's
 * stamps so far and its stabilizer, Stay Inside Line Art's walls, what Sample All Layers reads), painted by the Traced
 * engine (raster_paint_traced and the rest in raster_traced.cc). Tiles the stroke changes are new ones (the layer's
 * others shared), made from the layer as it was before the stroke. */

#include <cstdint>
#include <functional>
#include <map>
#include <memory>
#include <vector>

#include "data/ink_stroke.hh"
#include "data/raster.hh"
#include "data/traced_stabilizer.hh"
#include "gpu/brush_dabs.hh"

namespace oanim {

struct Document;
struct Layer;
struct VectorDrawing;
struct LineArtWalls;
struct LineArtArea;
struct RasterClip;
struct Style;
struct TimingCurve;

/* A Traced stroke's stamps so far, and those settled into a buffer of their own (raster_traced.cc). */
struct TracedState;

/* Mirror X (Layer::mirror_x): the same stroke on the layer's picture turned over (RasterMirror in raster_paint.cc). */
struct RasterMirror;

struct RasterStroke {
  bool active = false;
  bool erase = false;
  uint64_t layer = 0;
  /* The layer's picture before the stroke. */
  RasterImage before;
  /* Pixels painted again by the last paint (for tests and the profiler). */
  int64_t last_pixels = 0;
  /* A Traced brush's stroke, and its stabilizer with how far the pen's samples have been fed to it. */
  std::shared_ptr<TracedState> traced;
  TracedStabilizer stabilizer;
  StabilizerFeed feed;
  bool stabilizer_begun = false, stabilizer_pen = false;
  /* Stay Inside Line Art (line_art.hh): the Line Art layers' lines as walls, worked out as the stroke begins, and the
   * area they close around its first pixel, once it has one. */
  std::shared_ptr<const LineArtWalls> line_art;
  std::shared_ptr<const LineArtArea> line_art_area;
  bool line_art_started = false;
  /* The raster selection, in the layer's pixels: the stroke changes only what is selected (none: everything). */
  std::shared_ptr<const RasterClip> clip;
  /* Sample All Layers: what a stroke that mixes takes colours up from (raster_stroke_sample), or none (the layer as it
   * was before the stroke). */
  std::shared_ptr<const RasterImage> sample;
  std::shared_ptr<RasterMirror> mirror;
};

/* Whether a layer shows in the viewport through its groups, and its opacity times theirs. */
bool layer_seen(const Document &doc, const Layer &layer, float *r_opacity);

/* Starts a stroke on a raster layer. */
void raster_stroke_begin(RasterStroke &stroke, const Layer &layer, bool erase);
/* After raster_stroke_begin: the document's raster selection, which the stroke stays in. */
void raster_stroke_selection(RasterStroke &stroke, const Document &doc, const Layer &layer);
/* After raster_stroke_begin, with Stay Inside Line Art on (`inside`): the Line Art layers' lines as its walls. */
void raster_stroke_line_art(RasterStroke &stroke, const Document &doc, const Layer &layer, bool inside);
/* After raster_stroke_begin, for a brush that mixes with Sample All Layers: what every shown layer shows, on the layer's
 * pixels over the camera's frame (paint_window), its colours taken up from that (raster_layers_seen). */
void raster_stroke_sample(RasterStroke &stroke, const Document &doc, const Layer &layer, const BrushSettings &brush,
                          bool gpu);
/* After the others above: with the layer's Mirror X on, the stroke is painted mirrored across the layer's vertical axis
 * too (raster_stroke_paint_mirrored). */
void raster_stroke_mirror(RasterStroke &stroke, const Layer &layer);
/* Paints a stroke with `mirror` by `paint` (one call paints it as far as it has come on the layer it is given, as
 * raster_stroke_paint_traced does): as it is on one copy of the layer's picture and again on that picture turned over,
 * which gives the mirror image exactly, tips, scattering and mixing too. The two are put together in `layer`: where both
 * changed a pixel, the one that changed it more, so a stroke crossing the axis builds up no darker there than one stroke
 * does. Returns whether the layer changed. */
bool raster_stroke_paint_mirrored(RasterStroke &stroke, Layer &layer,
                                  const std::function<bool(RasterStroke &, Layer &)> &paint);
/* The pixels looked at for a stroke, a fill or a selection (`to_pixels` from the document): the document's frame and the
 * camera's, a quarter wider each way; at most `most` across and PAINT_WINDOW_MOST in all, first the camera's alone, then
 * no wider than it is, then as many as fit round its middle. False where nothing can be seen. */
struct PaintWindow {
  int64_t x0 = 0, y0 = 0;
  int w = 0, h = 0;
};
constexpr int64_t PAINT_WINDOW_MOST = int64_t(8192) * 4608;
bool paint_window(const Document &doc, const Transform2D &to_pixels, int64_t most, PaintWindow *r_window);

/* What the document's shown layers show, on `painted`'s pixels (its picture `own` in its place) over the camera's frame
 * (paint_window), and `own` beyond it: rendered on the GPU (with `gpu`, when it renders), or else its raster
 * layers laid over each other at their opacities. */
std::shared_ptr<const RasterImage> raster_layers_seen(const Document &doc, const Layer &painted, const RasterImage &own,
                                                      bool gpu);
/* What a Traced line is drawn with: its colour (its alpha the line's opacity), its sub colour and its half width (layer
 * units), the Draw tool's. */
struct TracedLook {
  Color main;
  Color sub = {1.0f, 1.0f, 1.0f, 1.0f};
  float half_width = 0.0f;
  /* How the pen's samples are read: screen pixels a line pixel (the Speed input, Sharpen Corners, the ramps and
   * Post-Smoothing's Match Screen Zoom are judged on the screen); a mouse (its pressure not the hand's: no pressure
   * ramps at its ends, its corners judged more loosely). */
  float view_scale = 1.0f;
  bool mouse = false;
  /* A finger on a touch screen: no pressure (its ends ramped longer than a pen's), its samples timed as a pen's,
   * corners judged as a mouse's are. */
  bool touch = false;
};
/* A brush paints the line through the pen's own samples (layer space, as InkStroke::inputs
 * keeps them), stamped by the Traced engine's rules (raster_traced.cc): the path, spacing, dynamics and random stream;
 * the tip; each stroke built up in a coverage buffer of its own and put down by its Blend Mode in 8-bit values. While
 * drawing (`lifted` false) its end has no end taper yet. False if nothing changed. */
bool raster_stroke_paint_traced(RasterStroke &stroke, const std::vector<InkSample> &samples,
                                const BrushSettings &settings, const TracedLook &look, bool lifted, Layer &layer);
/* Whether a vector line is painted stamp by stamp by the Traced engine's painter: one that has a water edge or a dual
 * tip, or stays inside the line art (never for mixing: vector lines don't mix). Erasers aren't. */
bool brush_paints_by_stamps(const BrushSettings &settings);
/* How many pixels (of `ps`) wide each cell a line `width` wide (in the units of `ps`) is painted in is (its brush's
 * Detail, BrushDetail): 1, 2 or 4. A line painted in cells is painted by the Traced engine's painter too. */
int brush_paint_cells(const BrushSettings &settings, float width, float ps);

/* A Traced stamp as laid (raster pixels): its middle, the tip's half sizes and turn, the cap it builds toward and its
 * amount, its colour, the grain's depth, its image and flips (1 across, 2 up and down). */
struct TracedStamp {
  float x = 0.0f, y = 0.0f, rx = 0.0f, ry = 0.0f, angle = 0.0f;
  float cap = 1.0f, amount = 1.0f;
  float r = 0.0f, g = 0.0f, b = 0.0f;
  /* The white end of a tip screened with the line's colour (BrushTipColor::Screen), a grey 0-1: white, moved by the
   * colour changes that act on the sub colour (color_change). */
  float white = 1.0f;
  float depth = 0.0f;
  int32_t image = 0, flips = 0;
  /* Mixing with what is under it (BrushSettings' raster_*): the share of its own paint, its paint's density and
   * Blend's blur radius (pixels), each after its dynamics. */
  float paint = 1.0f, density = 1.0f, blur = 0.0f;
  /* A ribbon's slice (BrushSettings::ribbon): the stretch of its tip's picture it shows, from `slice0` to `slice1`
   * (0-1) along its own `slice_axis` (0 across the picture, its x, 1 down it, its y; -1: the whole picture). */
  float slice0 = 0.0f, slice1 = 1.0f;
  int32_t slice_axis = -1;
  /* A ribbon's slices make one strip: a slice's far edge runs through (end_x, end_y) square to `end_dir` (the way the
   * line runs there, radians), where the next slice starts, and its stretch of the picture is bent to reach it, so no
   * gap opens round a curve (`end_set` 1; 0: a plain rectangle; 2: the line's last, bent and reaching to the line's
   * end). `slice_turn`: how far `angle` is turned from the way the line runs where the slice starts. */
  float slice_turn = 0.0f, end_x = 0.0f, end_y = 0.0f, end_dir = 0.0f;
  int32_t end_set = 0;
  /* How wide the band is at the slice's far edge, over its width where the slice starts (its half size across): it runs
   * straight from the one to the other. */
  float end_wide = 1.0f;
  /* How far along the line it was laid (pixels; a slice: where it starts) and the way the line ran there (radians),
   * for a grain carried along the line (BrushGrainPlace::Stretched); and a Stretched tip's copies' length over their
   * own, as Fit to Line made them (1 without). */
  float along = 0.0f, line_dir = 0.0f, copy_fit = 1.0f;
  /* A spray particle's place, a number its place's particles share (0: not a spray's). Mixing takes up what is under
   * all of a place's particles at once (coat_update_mixing, PICK_BY_PLACE). */
  uint32_t pick_place = 0;
};
/* Test hook: the last Traced stroke's stamps, and the seed its random stream began with. */
const std::vector<TracedStamp> &raster_traced_last_stamps(uint32_t *r_seed = nullptr);
/* Test hook: the last Traced stroke's dual tip stamps (empty without one), or the last line picture's that had one. */
const std::vector<TracedStamp> &raster_traced_last_dual_stamps();
/* Test hook: the colour and alpha (a share of its cap) each of the last Traced stroke's stamps laid down after mixing
 * with what was under it (Blend's at the pixel nearest its middle); empty when it didn't mix. */
struct TracedMix {
  float r = 0.0f, g = 0.0f, b = 0.0f, alpha = 1.0f;
};
const std::vector<TracedMix> &raster_traced_last_mixes();
/* How a dual tip's coverage `d` combines with the line's own `m` (both 0-1, at the line's opacity) by `mode`
 * (BrushDualMode). */
float brush_dual_combine(int mode, float m, float d, float most = 1.0f);
/* SplitMix64's output function: a 64-bit number mixed so that every bit of it depends on every bit given (Steele, Lea
 * and Flood, "Fast splittable pseudorandom number generators", OOPSLA 2014; the constants as in Vigna's public-domain
 * splitmix64.c, prng.di.unimi.it). */
inline uint64_t traced_mix64(uint64_t z)
{
  z = (z ^ (z >> 30)) * 0xbf58476d1ce4e5b9ULL;
  z = (z ^ (z >> 27)) * 0x94d049bb133111ebULL;
  return z ^ (z >> 31);
}

/* The Traced engine's random stream: SplitMix64 (see traced_mix64), a 64-bit counter stepped by the golden ratio's
 * fraction and mixed, seeded by the line's seed. It passes BigCrush, its state is one number (so a line's place in it
 * is kept and restored by copying), and any state is a good start, so a stream of its own for one part of a stamp is
 * just the mix of where the stamp's stream is and which part it is (fork), drawing nothing from the stamp's stream.
 * next() gives a number from 0 up to 1, from the top 24 bits (as many as a float holds below 1). */
struct TracedStream {
  uint64_t state = 0;
  TracedStream() = default;
  explicit TracedStream(uint64_t seed) : state(seed) {}
  uint64_t next_u64()
  {
    state += 0x9e3779b97f4a7c15ULL;
    return traced_mix64(state);
  }
  float next()
  {
    return float(next_u64() >> 40) * (1.0f / 16777216.0f);
  }
  /* A stream of its own for part `which`, from where this one is, leaving this one where it is. */
  TracedStream fork(uint64_t which) const
  {
    return TracedStream(traced_mix64(state ^ traced_mix64(which + 0x632be59bd9b4e019ULL)));
  }
};

/* All of that as a stroke with `brush` begins, for a brush's paper placed on the document's frame (`inside_line_art`: Stay
 * Inside Line Art). `shown`: the document as it shows on the frame it is drawn for, where that isn't `doc`: its line art
 * and what the brush samples are read there. */
void raster_stroke_start(RasterStroke &stroke, const Document &doc, const Layer &layer, const BrushSettings &brush,
                         bool erase, bool inside_line_art, bool gpu, const Document *shown = nullptr);
/* Paints the stroke so far (`lifted`: all of it, as it ends) on `layer`: the pen's samples through the brush's wobble
 * filter and stabilizer, fed as they come, then raster_stroke_paint_traced. Returns whether anything changed. */
bool raster_stroke_paint(RasterStroke &stroke, const Style &style, const InkStroke &ink, const TimingCurve &pressure_curve,
                         bool lifted, Layer &layer);
/* Done: the layer keeps what was painted, and counts the stroke. */
void raster_stroke_end(RasterStroke &stroke, Layer &layer);

}  // namespace oanim
