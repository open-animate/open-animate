#pragma once

/* How hard the user usually presses the pen, learned from their strokes: the Draw tool's cursor shows the size that
 * gives, as a brush whose size follows the pressure is hardly ever drawn with at its full size. */

#include <vector>

#include "core/math.hh"
#include "data/ink_stroke.hh"

namespace oanim {

/* The pressure in the middle of `samples`' path (as much of the line's length is drawn harder as softer), as the pen gave
 * it; negative for a dot, or a line shorter than `least` (the samples' units). */
float pen_stroke_pressure(const std::vector<InkSample> &samples, float least);

/* The usual pressure (0-1): the middle one of the last strokes', so an odd one doesn't move it. */
float pen_usual_pressure();
/* A pen stroke drawn, where a screen pixel is `pixel` of its samples' units. Kept with this version's settings. */
void pen_usual_learn(const std::vector<InkSample> &samples, float pixel);
/* Read again (settings brought over from an older version). */
void pen_usual_reload();

}  // namespace oanim
