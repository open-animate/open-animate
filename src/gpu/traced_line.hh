#pragma once

/* A Traced line on a vector layer (raster_traced.cc): the path the Traced engine draws through the pen's samples, kept
 * as the line's own Bezier points with handles, and its stamps laid again at every redraw by the same rules.
 *
 * The path's pieces are its segments, exactly: a sample's quadratic piece is the same curve as a cubic whose handles
 * are two thirds of the way to its control point, so nothing is refitted. Each point keeps what the pen did there
 * (pressure, tilt, its direction, speed), which runs along each segment as it ran along the piece. The stamps are laid
 * on the line as it is on the setup frame and carried onto the line as shown, each at the same place on the same
 * segment (the same chord, as far along it), turned with it, so bones and keys move them and they hold still from
 * frame to frame. */

#include <algorithm>
#include <cstdint>
#include <memory>
#include <string>
#include <vector>

#include "gpu/brush_dabs.hh"
#include "gpu/raster_paint.hh"

namespace oanim {

struct BrushImage;
struct LineArtWalls;

/* The pixel (layer units) a Traced line's stamps are laid in where it is seen in pixels of `seen` layer units: the
 * document's (`doc_pixel`) at its size or coarser, or within a zoom step (2^(1/8)) of it; finer, the one seen, so a
 * line zoomed in on is drawn again as finely as it shows, not the document's pixels blown up into a blur. A picture
 * tip's too: its picture read at the stamp's size on the screen shows all the detail it has (from a copy of the
 * picture at its own size where the stamp is bigger than the one kept for the document, brush_tip_images' `full`),
 * its tone the same as at the document's size. */
inline float traced_line_pixel(float doc_pixel, float seen)
{
  return seen > 0.0f && seen * 1.0905077f < doc_pixel ? seen : doc_pixel;
}

/* How many of a Traced line's own image's pixels (its engine's) a screen pixel takes, where its stamps are seen
 * `tip_pixel` screen pixels each: seen smaller than them by more than a zoom step, it is painted at them and shrunk
 * (SceneRenderer::draw_dabs). 0: drawn straight on the screen (seen larger, it is stamped again finer,
 * traced_line_pixel). At most 32. */
inline float traced_line_image_scale(float tip_pixel)
{
  if (!(tip_pixel > 0.0f) || tip_pixel * 1.0905077f >= 1.0f) {
    return 0.0f;
  }
  return std::min(1.0f / tip_pixel, 32.0f);
}

/* A painted picture shown `shown` screen pixels a pixel of its own: larger by more than a zoom step, each of its pixels
 * is read whole (one colour), not blended with its neighbours (SceneRenderer::draw_raster_tiles). */
inline bool picture_read_whole(float shown)
{
  return shown > 1.0905077f;
}

/* A Traced line's brush draws the Round tip (an empty name is it too). */
inline bool traced_tip_round(const std::string &name)
{
  return name.empty() || name == BRUSH_ROUND_TIP;
}


/* One point of a Traced line: where it is and its handles (layer space, the handles from the point), whether the path
 * turns sharply there, and what the pen did there. */
struct TracedKnot {
  float2 pos, handle_in, handle_out;
  bool corner = false;
  float pressure = 1.0f, tilt = 0.0f, azimuth = 0.0f, speed = 0.0f;
};

/* The path through `samples` (layer space, the stabilizer's outputs) by the Traced engine's rules, worked out in pixels
 * of `ps` layer units, with what the pen did (its speed, pressure ramps and corners), as a line's points. Lifted, the
 * pen's last samples are ramped down as they end. */
std::vector<TracedKnot> traced_line_knots(const std::vector<InkSample> &samples, const BrushSettings &settings,
                                          const TracedLook &look, float ps, bool lifted);

/* The seed a Traced line's random stream begins with: its own (Shape::seed), else one from where it is. */
uint32_t traced_line_seed(const Shape &shape, uint64_t layer_id, int shape_index);

/* A Traced line's stamps as dabs (layer space) for the brush renderer, its colour's alpha the line's opacity, each
 * stamp's colour premultiplied by its cap times that opacity and its strength its amount, so a glaze (or, for Light
 * Glaze, the stronger of the two) builds the line up as the engine does. Laid on `rest` (the same line on the setup
 * frame; laid on `shown` itself when there is none or its segments differ) in pixels of `ps` layer units and carried
 * onto `shown`, or laid on `shown` each time, as the brush's Animation says (BrushAnimStamps). `open_end`: a line still
 * being drawn (no end taper yet). With `r_stamps`, the stamps as laid (pixels). `boil`: Boil's step (-1: none,
 * brush_boil_step). False when the brush has no tip. */
struct TracedLineMemo;
struct TracedPaintMemo;
bool traced_line_dabs(const VectorDrawing &shown, const Shape &shown_shape, const VectorDrawing *rest,
                      const Shape *rest_shape, const BrushSettings &settings, Color main, Color sub, float ps,
                      uint32_t seed, bool open_end, BrushDabs &r_dabs, std::vector<TracedStamp> *r_stamps = nullptr,
                      const BrushCut *cut = nullptr, TracedLineMemo *memo = nullptr, int boil = -1);

/* A plain Round line's widths (brush_round_plain) where its solid outline stands in for its stamps: for each place of
 * `outline` (shape_outline's, layer space) the radius of the stamp laid nearest it, as a share of half the line's width
 * (what shape_outline's radii are to a line whose points hold its width), less what its anti-aliased edge takes off in
 * the document's pixels, `doc_pixel` across (the edge's fade is centred on it: nothing off). False when it lays no
 * stamps. With `rest` and `rest_shape`, the same line on its setup frame, they are laid there and carried onto the line shown
 * (traced_line_dabs): a taper goes along with the line however long it is now. With `cut` (End Lines at Edge) and `r_keep`: the share of its width each place keeps, the ends the cut makes
 * tapered over the brush's taper lengths, as its stamps are; where it takes the line away, as beside there (the caller
 * ends the line, line_runs). */
bool traced_outline_widths(const VectorDrawing &drawing, const Shape &shape, const std::vector<float2> &outline,
                           float doc_pixel, std::vector<float> &r_radii, const BrushCut *cut = nullptr,
                           std::vector<float> *r_keep = nullptr, const VectorDrawing *rest = nullptr,
                           const Shape *rest_shape = nullptr);

/* What a Traced line's dabs (traced_line_dabs, with no cut) are made from but its brush settings, hashed: the line's
 * pieces as shown and on its setup frame, which edges show, its width, colours, seed, the pixel and the paper's
 * frame. 0 when its edges don't join up. A renderer keeps each line's dabs by it (with the settings), so a drawing
 * that changed makes only its lines that did. */
/* Which picture the paper `name` is now (its loaded image's id), 0 if there is none: in what a line's stamps are kept
 * by, so a paper that arrives or changes makes only its lines again. */
uint64_t traced_grain_id(const std::string &name);

uint64_t traced_line_dabs_key(const VectorDrawing &shown, const Shape &shown_shape, const VectorDrawing *rest,
                              const Shape *rest_shape, Color main, Color sub, float ps, uint32_t seed, bool open_end);

/* A line being drawn, laid again every frame as it grows: with a memo, what it was laid as the last time is kept, and
 * only the pieces from the first that changed are laid again (all of it when its tapers reach back from its end, or
 * anything but its pieces changed). The stamps are the same as laying it whole. */
std::shared_ptr<TracedLineMemo> traced_line_memo_new();

/* Whether a Traced line is painted by traced_line_paint rather than as dabs: one that has a water edge or a dual tip,
 * or stays inside the line art (never to mix: vector lines don't). Erasers are left as dabs. */
bool traced_line_paints(const BrushSettings &settings);

/* A Traced line painted as a raster layer's stroke is, its stamps laid as traced_line_dabs lays them and carried onto
 * `shown`, into `r_line`: its own picture, premultiplied, in pixels of `ps` layer units (tiles keyed as a raster
 * layer's), with its dual tip and water edge (`under` is read only by a raster stroke's mixing: vector lines
 * don't mix). The picture is the line laid as Normal; the renderer lays it on by its blend mode
 * (draw_dabs_step). False when the brush has no tip. */
bool traced_line_paint(const VectorDrawing &shown, const Shape &shown_shape, const VectorDrawing *rest,
                       const Shape *rest_shape, const BrushSettings &settings, Color main, Color sub, float ps,
                       uint32_t seed, bool open_end, const RasterImage &under, RasterImage &r_line,
                       std::shared_ptr<const LineArtWalls> line_art = nullptr, const BrushCut *cut = nullptr,
                       TracedLineMemo *line_memo = nullptr, TracedPaintMemo *paint_memo = nullptr,
                       bool paint_memo_keep = true, int boil = -1);

/* What a Traced line masks by, as the renderer's mask pass has it: its tip's stamps alone (laid as traced_line_dabs lays
 * them, no paper, brush layers or water edge), `grow` layer units bigger all round (or smaller, a stamp shrunk away
 * gone), covering a pixel where any one of them is at least `least` there (0-1, out of the line's own opacity), into
 * `r_mask`: opaque white in pixels of `ps` layer units, or nothing. False when the brush has no tip. */
bool traced_line_mask(const VectorDrawing &shown, const Shape &shown_shape, const VectorDrawing *rest,
                      const Shape *rest_shape, const BrushSettings &brush, float ps, uint32_t seed, float grow,
                      float least, int boil, RasterImage &r_mask);

/* A line being drawn, painted again every frame as it grows (traced_line_paint): with a memo, its stamps laid from the
 * last frame's (`line_memo`), and the painter's coats and the picture kept from the last time (`paint_memo`), so only
 * the tiles its changed stamps reach are painted again and the rest keep their tiles (all of it when anything but its
 * stamps changed). The picture is the same as painting it whole. With `paint_memo_keep` off, a line found there is
 * painted from it, and one that isn't (or was painted from other settings) is painted whole, nothing new kept: the
 * canvas finishing the line the pen just lifted from, from what the live line painted. */
std::shared_ptr<TracedPaintMemo> traced_paint_memo_new();
/* (Test hook: the tiles the last traced_line_paint painted.) */
int traced_line_painted_tiles();
/* How many stamps have been painted into the buffers kept of a line being drawn, over every line so far: each once, but
 * for those that changed after all. */
uint64_t traced_settled_stamps();

/* (With Stay Inside Line Art, `line_art`: the walls in the same pixels, line_art.hh; the line paints only inside the
 * area they close around its first point as shown. With End Lines at Edge, `cut` (layer space, brush_dabs.hh): no
 * stamps where it doesn't show, a Traced line's cut ends tapered over its brush's taper lengths.) */

/* A Traced brush's paper is fixed to the frame, tiled from its top-left corner: `aspect`, the frame's width over its
 * height (the frame 2 layer units tall about the middle), set from the document by whoever paints; `pixel`, the
 * document's pixel (layer units; 0: none known), in a line's key (a line's paper is read in the pixels it is stamped
 * in, traced_line_dabs: zoomed in, the screen's, showing the detail the paper has there). */
void traced_paper_frame_set(float aspect, float pixel = 0.0f);
float traced_paper_frame();
/* On this thread only, traced_paper_frame is `aspect` (0: as set again): a line stamped in the background with the frame
 * it was asked for with. */
void traced_paper_frame_hold(float aspect);
float traced_paper_pixel();

/* Which halving of a paper picture `picture_h` texels tall a Traced brush reads, laid `tile` pixels a picture tall: the
 * smallest still at least a texel a pixel (the picture itself where it is drawn larger), and in `r_step` how many of
 * that halving's texels a pixel spans. */
int traced_paper_level(int picture_h, float tile, float *r_step = nullptr);

/* That halving of `image`'s paper (its alpha; each texel the mean of four, an odd row or column left off), white with
 * the paper in its alpha, and its size. */
std::vector<uint8_t> traced_paper_level_rgba(const BrushImage &image, int level, int &r_w, int &r_h);

/* `over` (premultiplied, the same pixels) laid over `under`. */
void traced_picture_over(RasterImage &under, const RasterImage &over);

/* What a straight line `n` pixels long and `thick` across, ended, takes from its brush's tapers at each pixel along
 * (0-1, at the pixels' middles), however they are given: the brush's Taper bar. The bar is the brush's line at its
 * width: Length and Fade read against the brush's size (traced_taper_bar_unit), Percentage a share of the bar. Tapers
 * by speed are shown full, as a pen slow enough. */
std::vector<float> traced_taper_bar(const BrushSettings &b, int n, float thick);
/* The document units one of the bar's pixels stands for: the brush's width over the bar's `thick` (a brush without a
 * width of its own as 0.01 units wide). */
float traced_taper_bar_unit(const BrushSettings &b, float thick);

/* Counts for tests and the profiler: Traced lines stamped since the start, and those whose stamps were kept. */
struct TracedLineCounts {
  int64_t laid = 0, kept = 0;
  /* Of those laid, the ones laid on from a memo's stamps, and the pieces laid in all. */
  int64_t resumed = 0, pieces = 0;
  /* How much the stamps kept for lines that haven't changed take now, in bytes. */
  int64_t kept_bytes = 0;
};
TracedLineCounts traced_line_counts();
/* A picture is about to be drawn: stamps kept for lines no picture has drawn for a while (a line as it was before each
 * step of a drag) are let go of once they take more than `most` bytes. */
void traced_lines_redraw_begin(int64_t most = 256 << 20);

}  // namespace oanim
