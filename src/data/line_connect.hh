#pragma once

/* Connect Lines: strokes whose loose ends are near each other joined into one line, whatever order and way they were
 * drawn in, and closed where they go all the way round. */

#include <cstdint>
#include <vector>

#include "data/vector.hh"

namespace oanim {

/* A gap up to this wide is joined, in the document's units (a frame is 2 high): some 50 pixels on a 1080 high frame, a
 * gap left by hand between strokes meant to meet. */
inline constexpr float CONNECT_GAP_DEFAULT = 0.1f;

struct LineConnect {
  float max_gap = CONNECT_GAP_DEFAULT;
  /* Strokes that cross just before their ends meet at the crossing, their tails past it gone. */
  bool trim = true;
  /* An outline that goes all the way round is filled, in the fill colour it has. */
  bool fill = true;
  /* The shape whose look the result takes (its id; 0: the lowest one's). */
  uint64_t look = 0;
  /* The lines of both sides of a drawing edited mirrored (across x = 0): what is joined on one side is joined on the
   * other, so the result is its own mirror image. `look_image`: the look shape's image, whose look its side takes. */
  bool mirrored = false;
  uint64_t look_image = 0;
  /* The layer's turn and scale: gaps are measured as the layer shows them. */
  Transform2D shown;
  /* X mirror editing: a gap is as wide as the side of the layer that shows it narrower has it (`shown` sheared, or turned
   * and sized unevenly, shows a line and its image differently), so what joins on one side joins on the other. */
  bool either_side = false;
};

struct LineConnected {
  /* How many open lines had a loose end; how many were joined; ends still loose on all of them. */
  int lines = 0, joined = 0, loose = 0;
  /* Joins made; outlines closed. */
  int joins = 0, closed = 0;
  /* The nearest two ends that could have been joined with a wider Max Gap (as shown), negative for none. */
  float nearest = -1.0f;
  /* The ids of the shapes the joined lines are now, and of the points still loose. */
  std::vector<uint64_t> shapes, ends;
};

/* Joins the loose ends of the open lines of `shapes` (ids): the ends of open curves on nothing else, never a place along
 * one. The closest two first, each end once. Ends that nearly touch become one point, as Merge makes them; a wider gap
 * gets a segment that carries on the way both lines were going, the lines staying where they are. A line's own two ends
 * (or those of lines joined so far) join last, when no other line's end is in reach, unless they nearly touch. Shapes
 * joined become one, in `look`'s look, each line keeping its width. Mirrored, an end that could go as well to a line as to
 * that line's image goes to neither. Nothing joined: the drawing is left as it is. */
LineConnected drawing_lines_connect(VectorDrawing &drawing, const std::vector<uint64_t> &shapes, const LineConnect &how);

}  // namespace oanim
