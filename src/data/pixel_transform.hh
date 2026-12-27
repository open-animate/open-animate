#pragma once

/* Transform Pixels: the selected pixels of a raster layer (all of it with nothing selected) in a box, which moves,
 * turns, scales, shears, flips, distorts and warps them as Transform Points does points, until it is applied or
 * cancelled. It is the document's (`Document::pixel_transform`), so each change is an undo step that undo takes back
 * and the ViewportActionPanel does again: the operators are raster.transform_* (ops/raster_transform_ops.cc), the box
 * transform_pixels_input in editors/viewport.cc.
 *
 * The pixels are lifted at the first change: what was selected is kept aside, and every change after is worked from
 * those pixels as lifted, through all the changes so far, so they are resampled once however many there are. Their
 * place is the layer's pixels again after each change (the layer is never in two states), and the selection takes
 * the new shape with them. */

#include <memory>
#include <optional>
#include <vector>

#include "core/math.hh"
#include "data/cage_map.hh"
#include "data/raster.hh"
#include "data/raster_mask.hh"

namespace oanim {

struct Document;
struct Layer;

/* One change the pixels have had: a cage over the box as it then stood, in the layer's space turned by `turn`
 * (radians). Moves, turns, scales, shears and flips are a one-cell cage's corners carried along (exactly). */
struct PixelStep {
  CageMap cage;
  float turn = 0.0f;
  /* A Distort's: the box is shown bent on its corners while this is the last change and the box hasn't been turned. */
  bool bent = false;
};

struct PixelTransform {
  uint64_t layer = 0;
  /* The layer's pixels and the selection as they were (Cancel puts them back), and the layer without what is lifted. */
  RasterImage original, under;
  RasterMaskPtr selection;
  /* What is lifted: premultiplied RGBA floats, w * h of the layer's pixels from (x0, y0), the bottom row first. */
  std::shared_ptr<const std::vector<float>> lifted;
  int x0 = 0, y0 = 0, w = 0, h = 0;
  /* The box round it as it was lifted (layer space). */
  float2 lo, hi;
  std::vector<PixelStep> steps;
  /* How far the box is turned from the layer's axes (radians), and how far a distorted box has been turned since it
   * was bent (its own axes). */
  float box_angle = 0.0f;
  float axes = 0.0f;
  /* The pivot (layer space); none: the middle of the box. */
  std::optional<float2> pivot;
  /* Smooth (bilinear) or Nearest. */
  bool smooth = true;
};
using PixelTransformPtr = std::shared_ptr<const PixelTransform>;

/* The box on `layer`'s selected pixels (the whole layer with nothing selected); null with nothing there. */
PixelTransformPtr pixel_transform_begin(const Document &doc, const Layer &layer);

/* A place (layer space) through the changes so far. */
float2 pixel_transform_map(const PixelTransform &t, float2 p);
/* The box round the pixels as they are now, in the layer's space turned by `angle`. */
void pixel_transform_bounds(const PixelTransform &t, float angle, float2 &r_lo, float2 &r_hi);
/* The places on its outline (layer space), for what the knob fits the box to. */
std::vector<float2> pixel_transform_outline(const PixelTransform &t);
/* The pivot (layer space). */
float2 pixel_transform_pivot(const PixelTransform &t);
/* The last change when the box is shown bent on its corners (a Distort's, the box not turned since), else null. */
const PixelStep *pixel_transform_bent(const PixelTransform &t);
/* Whether the box is square with the layer: not turned, not shown bent, no Warp grid kept (what Reset would change). */
bool pixel_transform_box_square(const PixelTransform &t);

/* A move, turn, scale, shear or flip (layer space): a bent box's corners carried along, else the box's. */
void pixel_transform_affine(PixelTransform &t, const Transform2D &map);
/* The cage a Distort (`cells` 1) or Warp drag starts from (box space: the layer's turned by box_angle): the last
 * change's when it is that one still (`r_kept`), else a fresh one on the box. */
CageMap pixel_transform_cage_start(const PixelTransform &t, int cells, bool &r_kept);
/* The cage as dragged: the last change again when it was kept, else a new one. */
void pixel_transform_cage_set(PixelTransform &t, const CageMap &cage, bool kept, bool bent);

/* The layer's pixels and the selection as `t` has them. */
void pixel_transform_show(Document &doc, const PixelTransform &t);

}  // namespace oanim
