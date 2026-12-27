#pragma once

/* The outline of a brush's tip as one of its stamps would lie: what the Draw tool's cursor shows round the mouse. */

#include <vector>

#include "assets/brushes.hh"
#include "core/math.hh"
#include "gpu/brush_dynamics.hh"

namespace oanim {

using OutlineLoop = std::vector<float2>;

/* The closed loops round what a tip's picture covers, in the picture's own square: -1 to 1 across it and up it. Specks
 * are left out and a rough picture's loose edge drawn as one, so a grainy tip shows its shape. Kept by the picture. */
const std::vector<OutlineLoop> &brush_picture_loops(const BrushImage &image);

/* The loops of a stamp of `b`, 1 the brush's half size, y up: its first picture or the Round tip, with its thickness, flip
 * and angle, turned to `dir` (radians, the way the line runs) where the stamps follow the line, and to `lean` (the
 * way the pen leans; null: it doesn't) with Follow Pen Direction, its thickness and angle as `pen` (its pressure and tilt)
 * makes them. Empty for a plain circle: a Round tip of full thickness, or a brush that sprays, whose size is its
 * circle's. */
std::vector<OutlineLoop> brush_outline(const BrushSettings &b, float dir, const float *lean, const BrushInputs &pen = {});
/* The share of the brush's size a stamp comes out at with `pen` (its Size dynamics, a random one's middle). */
float brush_outline_size(const BrushSettings &b, const BrushInputs &pen);

}  // namespace oanim
