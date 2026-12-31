#pragma once

/* The erasers on lines: cutting them where they are brushed, whole, or out to where they cross.
 *
 * A cut splits the curve where the brush's edge meets it (an exact split, the line doesn't move) and takes the
 * pieces between: gone from a line, hidden (Hide Edge) along a fill's edge, so the fill keeps its boundary
 * and only its line goes. Nothing is rebuilt, so keys and weights stay on the points that stay; the new ends get
 * the line's round caps. Brushing reaches a line when its edge is touched, its half width counted, so a line
 * wider than the eraser still parts and its cap ends at the eraser's edge. A piece cut free of all a line's points
 * takes the motion, widths and bone weights the line had there; `frame` is the one the drawing is shown on. */

#include <functional>
#include <optional>
#include <vector>

#include "data/ink_stroke.hh"
#include "data/vector.hh"

namespace oanim {

/* Cuts what `sweep` covers out of the drawing's lines (`selected_only`: of the selected shapes'), or with `whole` takes
 * every line it touches whole. False: it reached none.
 *
 * `edge_ends` (Eraser Edge, the parts passed over only): instead of ending round where the eraser reached the line's
 * edge, a line keeps every place where a round stamp of at least ERASER_EDGE_TIP of its width still fits beside what
 * the eraser swept, and each place it narrows the line moves off the side the eraser bit deeper, as the widest stamp
 * that fits there: so a cut end tapers to a small round tip, slanted along the eraser's edge, and a pass along a
 * line's side thins it there. It is only the points' own places and widths: new points go in where it narrows (its
 * ends, where it is full width again, and a few between), and the line's points there move and thin. */
bool drawing_lines_erase(VectorDrawing &drawing, const InkSweep &sweep, float pixel, bool selected_only,
                         bool whole = false, bool edge_ends = false, int frame = 0);

/* The narrowest an Eraser Edge end gets before it goes, a share of the line's width there. */
inline constexpr float ERASER_EDGE_TIP = 0.15f;

/* The drawing's lines as polylines, to count as crossings in another drawing. */
std::vector<std::vector<float2>> drawing_line_paths(const VectorDrawing &drawing, float pixel);

/* Takes the pieces of line `sweep` touches, each out to its nearest crossings with the drawing's lines or `others`,
 * or to its end. A closed line crossing nothing goes whole. False: it
 * touched none. */
bool drawing_lines_trim(VectorDrawing &drawing, const InkSweep &sweep, const std::vector<std::vector<float2>> &others,
                        float pixel, bool selected_only, int frame = 0);

/* Takes the ends of curve `curve` that overshoot the last line they crossed, those no longer than `reach`. */
void drawing_trim_overshoots(VectorDrawing &drawing, int curve, float reach, float pixel);

/* Where a line may be: `within` is above 0 where its middle may, falling to 0 where it is cut, and `cover` how far a round
 * stamp there may reach before it shows past the far side of what stops the line. Both in the drawing's units, and
 * smooth. */
struct LineKeep {
  std::function<float(float2)> within, cover;
  /* What is read as reaching past by less than this is not past. */
  float slack = 0.0f;
};
/* What stays of a line through `path`, `half` wide each side at most; none leaves it whole. */
using LineKeepFind = std::function<std::optional<LineKeep>(const std::vector<float2> &path, float half)>;

/* Cuts lines to where they may be (Trim at Line Art): those of `curves`, or with none given the selected shapes'. Every
 * part of a line that is within stays, each a line of its own, its ends drawn back until their round caps are covered;
 * with `thin` a line is narrowed where its side reaches past too, as the widest stamp that fits (Eraser Edge's), instead.
 * Along a fill the line is hidden and the fill stays, but with `open_fills` a filled shape cut loses its fill. `bent`: as
 * for drawing_shapes_split. False: nothing was cut. */
bool drawing_lines_keep(VectorDrawing &drawing, const std::vector<int> &curves, const LineKeepFind &find, float pixel,
                        bool thin, bool open_fills, int frame = 0, bool bent = false);

}  // namespace oanim
