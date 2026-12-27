/* Line placement (Style::line_align): a closed shape's line drawn inside its wireframe, over it, or outside it, the
 * fill always reaching the line's middle. Inside and Outside move the shape's outline half the line's width (each
 * point's share of it, as the line is drawn) toward its fill or away from it, so the line's outer or inner edge lies on
 * the wireframe and its fill and line stay together.
 * A shape tree's result with sub shapes' own lines along it (Use Parent Line off) moves each stretch by the line there.
 *
 * The wireframe stays where it is: what is drawn is a copy of the drawing in which each such shape has its own moved
 * curves (new points and curves appended, the shape's edges pointing at them; other shapes sharing its curves keep
 * them as they are). The renderer, the export and the rest that draw shapes make it where they draw; the overlays and
 * picking points read the drawing as it is.
 *
 * Each segment's move is fitted as Bezier pieces, cut evenly until every piece stays within `tolerance` of the true
 * moved line (at most 16 pieces a segment). Corners take a miter, cut off flat past 4 half widths on the outside of a
 * corner and held there on the inside. Where a bend curls tighter toward the moved side than the move, the move is
 * held to most of the bend's radius there, so the moved line never folds back on itself. Open runs have no inside and
 * stay over their wireframe; so do sub shapes (their parent's look covers them), shapes of no width, and lines an
 * Envelope Deform drew as edges of their own. */

#pragma once

#include <vector>

#include "data/vector.hh"

namespace oanim {

struct Document;

/* Where each moved segment is cut (the places inside it, 0 to 1 along it, in order): for each shape (by index), its
 * closed runs' segments in order. */
struct LineAlignCuts {
  std::vector<std::vector<std::vector<float>>> shapes;
  /* From line_align_cuts_pair: the shapes both drawings are cut at exactly these places in, none added as each is moved
   * (so both have the same pieces, in the same order); and for those, the segments (in the same order) whose start is
   * a corner cut off flat in either drawing: the other takes a piece of no length there. */
  std::vector<bool> settled;
  std::vector<std::vector<bool>> flats;
};

/* Whether any shape of `drawing` would be moved. */
bool drawing_has_aligned_lines(const VectorDrawing &drawing);

/* The pieces the move of `drawing`'s lines needs to stay within `tolerance`. */
LineAlignCuts line_align_cuts(const VectorDrawing &drawing, float tolerance);

/* The pieces a line and the same line on the setup frame both need, where the two have the same segments: cut alike, a
 * brushed line's stamps carry from one to the other piece for piece. */
LineAlignCuts line_align_cuts_pair(const VectorDrawing &shown, const VectorDrawing &rest, float tolerance);

/* Moves `drawing`'s Inside and Outside lines (above), cut where it needs and wherever `cuts` cuts too (so two drawings
 * given the same cuts are cut alike). Where a line can't fit beside its wireframe its points' radii are narrowed to the
 * room there; `setup_line`: `drawing` is the setup line a brushed line's stamps are laid out on, moved alike but its
 * radii left whole, since a stamp carried onto the line shown is scaled by the shown line's radius over this one's,
 * which carries the narrowing over (narrowed here too, it would be undone, and blown up where this one's is narrower).
 * Returns whether anything moved. */
bool drawing_lines_align(VectorDrawing &drawing, float tolerance, const LineAlignCuts *cuts = nullptr,
                         bool setup_line = false);

/* A drawing and the same drawing on the setup frame, both moved and cut alike. `rest` may be null. */
void drawing_lines_align_pair(VectorDrawing &shown, VectorDrawing *rest, float tolerance);

/* How closely what reads shapes as they are drawn but has no pixel of its own (picking, masks' line ends, Line Art,
 * export) moves them: a quarter of the document's pixel. */
float line_align_tolerance(const Document &doc);

}  // namespace oanim
