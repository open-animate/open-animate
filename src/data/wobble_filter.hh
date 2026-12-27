#pragma once

/* The wobble filter (the brush's Wobble Filter, in the Stabilization dropdown): takes a hand's tremble out of the pen's
 * samples before the stabilizer, without the line lagging behind the pen.
 *
 * Each place is read off a parabola fitted to the samples around it in time, as many before it as after (a local quadratic
 * regression, Savitzky and Golay's smoothing on uneven times), so a curve keeps its size where an average would draw it in.
 * The samples it still waits for shorten the stretch, down to the pen's own place at the line's end: the newest part of a
 * line being drawn settles as the pen goes on. A place the fit would move further than a tremble goes was meant, and
 * keeps its movement but for the finest shake: Expression says how far that is. */

#include <cstddef>
#include <vector>

namespace oanim {

struct InkSample;

/* `samples` (InkStroke::inputs: layer space, `pixel` layer units a screen pixel; one with no place is a wait, left as it
 * is) with their wobble taken out by `amount` and `expression` (0-100). `r_settled`: how many from the start stay as they
 * are now whatever comes after them. */
std::vector<InkSample> wobble_filtered(const std::vector<InkSample> &samples, int amount, int expression, float pixel,
                                       size_t *r_settled = nullptr);

}  // namespace oanim
