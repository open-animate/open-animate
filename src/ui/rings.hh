#pragma once

/* Small discs in rings (a gizmo's handles, knob and pivot) drawn with each pixel covered as much as the shape covers
 * it, worked out by many samples a pixel into a texture kept for that shape and where in its pixel it sits. ImGui's
 * own filled circles fade their edges over one pixel, which on rings a pixel or two wide leaves them lumpy. */

#include "imgui.h"

namespace oanim {

/* Discs about `centre` (screen pixels), the first the widest and each drawn over the one before: `radii[i]` in
 * `colours[i]` (opaque colours; a translucent one's alpha is taken as is). Up to 4. */
void ui_rings(ImDrawList *dl, ImVec2 centre, const float *radii, const ImU32 *colours, int count);

}  // namespace oanim
