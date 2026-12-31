/* End Lines at Edge with Ends: Brush. A line's new round end is placed by how far its middle is from the mask's
 * edge measured every way round it, not along the line, so it sits right however the line meets the edge. */

#pragma once

#include <cmath>

#include "core/math.hh"

namespace oanim {

/* The end of a Joint Patch's crease: where it is, the way the line runs there, and whether it is cut straight. */
struct LineTip {
  float2 at{0.0f, 0.0f}, way{1.0f, 0.0f};
  bool flat = false;
};

/* Whether a round end with its middle at `p` sits right, given `clear` (its radius times 1 - 2 Reach): from 0 up,
 * the disc of that radius round it shows whole, so the end's tip stays that far off the edge (Reach 0: its radius,
 * touching it); below 0, some of the disc of -clear shows, so its middle is within that of what shows and reaches that
 * far past the edge. `shows` says whether a place shows. Tested at the middle, on a ring at the radius and one at half
 * of it: a mask's edge is a drawing's, smooth next to a line's width. */
template<typename Shows> bool line_end_clear(const Shows &shows, float2 p, float clear)
{
  const bool whole = clear >= 0.0f;
  const float radius = std::abs(clear);
  const bool middle = shows(p);
  if (radius <= 0.0f || middle != whole) {
    return middle;
  }
  constexpr int RING = 16;
  for (int ring = 0; ring < 2; ring++) {
    const int count = ring == 0 ? RING : RING / 2;
    const float at = ring == 0 ? radius : radius * 0.5f;
    for (int k = 0; k < count; k++) {
      const float turn = 2.0f * PI * (float(k) + 0.5f * float(ring)) / float(count);
      if (shows(p + float2(std::cos(turn), std::sin(turn)) * at) != whole) {
        return !whole;
      }
    }
  }
  return whole;
}

}  // namespace oanim
