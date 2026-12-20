#pragma once

/* Detail levels (multiresolution shapes) were taken out on 2026-12-08. Files from before kept detail
 * points: points added by the knife above a shape's base level, each sitting on the segment between
 * its coarser neighbours (its parents) at `t` along it, offset across and along it in lengths of it,
 * so it rode that segment as the coarser points moved; its keys held those offsets. A parent's handle
 * facing finer detail was stored as the coarse curve's handle and drawn shortened as the segment split
 * there (de Casteljau).
 *
 * As such a file opens, each detail point becomes an ordinary point where it showed, and its keys
 * ordinary keys: worked out at every frame any point or handle on its curve had a key (on the mainline
 * and in each action), so the drawing looks and moves as it did. The parents' handles take the length
 * they were drawn at. */

#include <vector>

#include "data/vector.hh"

namespace oanim {

struct LegacyDetail {
  int level = 0;
  float t = 0.5f;
  float2 pos, in, out;
  float2 setup_pos, setup_in, setup_out;
};

/* `details` by point index (as many as the drawing's points, or empty: nothing to do). */
void drawing_detail_flatten(VectorDrawing &drawing, const std::vector<LegacyDetail> &details);

}  // namespace oanim
