#pragma once

/* The Asset Shelf's Drawings, shown in place of its Switches while a frame-by-frame layer is active (anim/frame_by_frame.hh):
 * a tile for each of its drawings, at rest, with its mark and how often it is shown; a click shows it on this frame, a drag
 * puts it on the timeline. In a frame-by-frame group a tile is all its layers together, those not picked faded. */

#include <string>

namespace oanim {

struct Context;

/* What a drawing dragged from the shelf carries: a FrameDrag. */
inline constexpr const char *FRAME_DRAWING_PAYLOAD = "OANIM_FRAME_DRAWING";
struct FrameDrag {
  unsigned long long owner = 0;
  int drawing = 0;
};

/* The tiles, `tile` pixels square, those whose names have `search`. */
void frame_shelf_draw(Context &C, int area, const std::string &search, float tile);

}  // namespace oanim
