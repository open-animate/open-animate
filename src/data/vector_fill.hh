#pragma once

/* The Fill Bucket on a vector layer filled from vector line art: the area is found from
 * the lines' own curves, not their pixels, and the fill shape is made of copies of those curves, so it lines up with
 * them exactly and poses with them by their bone weights.
 *
 * Close Gaps is measured on the ink: from where an open end's ink stops (half its width past its last point) to the
 * nearest other ink, another end or the side of a line (a T), edge to edge. Within it the two are joined by a bridge: a
 * curve going on in each end's own direction (a T's only from its end), so it carries the line across the gap instead
 * of cutting a chord into it. The fill takes the bridge out to the ink's outer edge (as wide as the ends' ink, blended),
 * so the shape carries on through the gap with no notch. Nothing is drawn along a bridge.
 *
 * The fill shape goes on the target layer with points of its own, never another shape's (no two shapes share
 * points): the lines round the area (whole segments or parts, the target's own or another
 * layer's) and the bridges are copied into one new closed curve a loop, its points taking the weights of the line art
 * where they lie (another layer's only when both are in the same bone layer) and keys that hold the fill on the lines on
 * every frame the lines are keyed on: a corner where two lines cross is where they cross there, a bridge goes from end
 * to end. Points nudged on a line later don't carry the fill; bones do. */

#include <cstdint>
#include <functional>
#include <vector>

#include "core/math.hh"
#include "data/raster_mask.hh"

namespace oanim {

struct Document;
struct Layer;
struct Style;
struct VectorDrawing;

/* A drawing whose lines close the fill, and its space to the document's. */
struct VectorFillSource {
  const VectorDrawing *drawing = nullptr;
  Transform2D to_doc;
  uint64_t layer = 0;
  /* Whether its line shows at a place in the document (none: all of it): what doesn't closes nothing. */
  std::function<bool(float2)> shows;
};

/* A place on one of the sources' lines: segment `segment` of curve `curve` of source `source`, `t` along it. */
struct VectorFillPlace {
  int source = -1, curve = -1, segment = -1;
  float t = 0.0f;
};

/* A bridge over a gap: a cubic in the document's space from a line's open end (`from`) to the ink it reaches (`to`),
 * and the ink's half widths at its two ends. */
struct VectorFillBridge {
  float2 c[4];
  float h0 = 0.0f, h1 = 0.0f;
  VectorFillPlace from, to;
};

/* One stretch of a loop round the fill: along a line (`source` >= 0) or a bridge (`bridge` >= 0), from `t0` to `t1`
 * (either way round). */
struct VectorFillRun {
  int source = -1, curve = -1, segment = -1, bridge = -1;
  float t0 = 0.0f, t1 = 1.0f;
};

struct VectorFillPlan {
  /* The loops round the area, each with the fill on its left: the first its outside, the rest holes in it. */
  std::vector<std::vector<VectorFillRun>> loops;
  /* The same as polylines in the document's space. */
  std::vector<std::vector<float2>> outlines;
  /* Every bridge made, used or not (shown faintly while Close Gaps is dragged). */
  std::vector<VectorFillBridge> bridges;
};

/* The area round `at` (the document's space) closed by the sources' lines and bridges over gaps up to `reach` (ink edge
 * to ink edge, document units); `pixel` is how big a document pixel is. False when nothing closes it. */
bool vector_fill_plan(const std::vector<VectorFillSource> &sources, float2 at, float reach, float pixel,
                      VectorFillPlan &r_plan);

/* What vector_fill_apply made: curve segments copied or made, bridges crossed, holes. */
struct VectorFillMade {
  int copied = 0, bridges = 0, holes = 0;
};

/* The plan's fill as a fill-only shape in `style` (its fill colour) at the back of `target` (a vector layer), on the
 * setup frame. `target_source` is the target's index among `sources`, or -1. */
VectorFillMade vector_fill_apply(Document &doc, Layer &target, int target_source,
                                 const std::vector<VectorFillSource> &sources, const VectorFillPlan &plan,
                                 const Style &style);

/* The plan's area as a mask on the document's grid of `pixel_size`, to show while dragging. */
RasterMaskPtr vector_fill_mask(const VectorFillPlan &plan, float pixel_size);

/* What the last vector_fill_apply made (a test hook). */
VectorFillMade vector_fill_last();

}  // namespace oanim
