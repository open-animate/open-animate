#pragma once

/* The Magic Wand and Grow: what the picture's colours select (data/raster_mask.hh). They read what the layers show on
 * the mask's pixels, over the camera's frame (a quarter wider each way) and the raster layers' paint past it. */

#include <vector>

#include "data/raster_mask.hh"
#include "data/vector_fill.hh"

namespace oanim {

/* What a press on pixel (x, y) selects. `gpu`: whether the layers may be rendered (else raster layers, and Line Art's
 * lines as walls, are laid over each other). */
RasterMaskPtr raster_wand(const Document &doc, const Layer &layer, float pixel_size, int64_t x, int64_t y,
                          const RasterWand &wand, bool gpu);
/* What a Fill Bucket click on pixel (x, y) fills, as coverage: a pixel stops the fill only when near solid (a soft edge
 * is filled behind), Close Gaps shuts the gaps (data/fill_bucket.hh), and read from the Line Art layers the fill runs
 * on two rings under the lines' middles so no pale rim is left. Null when the click is on a wall or off the window. */
RasterMaskPtr raster_bucket(const Document &doc, const Layer &layer, float pixel_size, int64_t x, int64_t y,
                            const RasterBucket &bucket, bool gpu);
/* `mask` grown into the touching colours like those it holds. */
RasterMaskPtr raster_grow(const Document &doc, const Layer &layer, const RasterMaskPtr &mask, const RasterWand &wand,
                          bool gpu);

/* Whether a Fill Bucket click on `layer` (a vector layer) reads the lines' curves (data/vector_fill.hh) rather than
 * pixels: everything `sample` reads is vector line art (not a gradient or a reference). `r_sources`: those drawings,
 * and `r_target` the layer's own index among them, or -1. */
bool bucket_vector_sources(const Document &doc, const Layer &layer, RasterSample sample,
                           std::vector<VectorFillSource> &r_sources, int *r_target);

}  // namespace oanim
