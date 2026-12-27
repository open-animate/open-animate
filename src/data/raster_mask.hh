#pragma once

/* The raster selection: a soft mask over the document (how much each of its pixels is selected, 0 to 255), made by the
 * raster layers' Select tools. It belongs to the document, not a layer, so it stays when another layer is picked;
 * painting, Fill, Clear, Copy and Move read it through a RasterClip, in the pixels of the layer they change.
 *
 * Its pixels are the document's output pixels (2 / height document units square), pixel (i, j) covering
 * [i, i + 1) x [j, j + 1) of them from the document's origin, rows running up: the pixels of a raster layer at 100%
 * left where it was made. A mask is a window of them and what is past it (`outside`: an inverted selection goes on
 * without end), and never changes once made, so a document's copies (undo steps) share it. Selected nowhere: none. */

#include <cstdint>
#include <memory>
#include <vector>

#include "core/math.hh"
#include "data/raster.hh"

namespace oanim {

struct Document;
struct Layer;

struct RasterMask {
  /* One pixel's side, in document units. */
  float pixel_size = 2.0f / 1080.0f;
  int x0 = 0, y0 = 0, w = 0, h = 0;
  uint8_t outside = 0;
  /* w * h, the bottom row first. */
  std::vector<uint8_t> px;
  /* Unique for the life of the app (what is drawn of it is kept by it). */
  uint64_t serial = 0;

  uint8_t at(int64_t x, int64_t y) const
  {
    if (x < x0 || y < y0 || x >= int64_t(x0) + w || y >= int64_t(y0) + h) {
      return outside;
    }
    return px[size_t(y - y0) * size_t(w) + size_t(x - x0)];
  }
};
using RasterMaskPtr = std::shared_ptr<const RasterMask>;

/* How a tool's mask joins the selection there is. */
enum class RasterMaskMode : uint8_t { New, Add, Subtract, Invert, Intersect };
/* The Select tool's kinds on a raster layer. */
enum class RasterSelect : uint8_t { Box, Lasso, Wand };
/* What the Magic Wand and Grow read: the active layer alone, everything shown (over the document's background), or the
 * Line Art layers. */
enum class RasterSample : uint8_t { Active, All, LineArt };
/* The Magic Wand's settings (gpu/raster_wand.hh). */
struct RasterWand {
  /* Percent. */
  float tolerance = 20.0f;
  /* Pixels out (or in) past what was found. */
  int expand = 0;
  bool contiguous = true;
  bool antialias = true;
  RasterSample sample = RasterSample::All;
};
/* The Fill Bucket's settings (gpu/raster_wand.hh's raster_bucket): what stops the fill (Tolerance, higher filling
 * more: read from the Line Art layers, how solid a line's pixel must be to stop it; else how far a near-solid pixel's
 * colour may be from the one clicked and still be filled over), the gaps it closes (Close Gaps, in pixels), as the
 * wand's. The two Tolerances are kept apart, each sample's own (one is a share of solid, the other of colour). */
struct RasterBucket {
  /* Percent, read by colour (This Layer, All Layers). */
  float tolerance = 12.0f;
  /* Percent, read from the Line Art layers: a pixel at least this opaque stops the fill. */
  float line_tolerance = 88.0f;
  /* Pixels across. */
  float close_gaps = 0.0f;
  bool contiguous = true;
  bool antialias = true;
  RasterSample sample = RasterSample::Active;
};
/* The most Close Gaps closes, pixels. */
inline constexpr float BUCKET_GAPS_MAX = 40.0f;
/* Read by colour, only a pixel at least this opaque stops the fill: it runs in behind a soft edge, so there is no pale
 * rim between the fill and the paint. */
inline constexpr float BUCKET_SOLID = 0.88f;

/* The Tolerance the bucket's sample uses. */
inline float &bucket_tolerance(RasterBucket &b)
{
  return b.sample == RasterSample::LineArt ? b.line_tolerance : b.tolerance;
}
inline float bucket_tolerance(const RasterBucket &b)
{
  return b.sample == RasterSample::LineArt ? b.line_tolerance : b.tolerance;
}

/* No mask is made of pixels further than this from the origin, either way. */
inline constexpr int RASTER_MASK_REACH = 8192;

/* The mask made, its window cut down to what differs from its outside; null when nothing is selected. */
RasterMaskPtr raster_mask_make(RasterMask &&mask);
RasterMaskPtr raster_mask_all(float pixel_size);
RasterMaskPtr raster_mask_combine(const RasterMaskPtr &base, const RasterMaskPtr &add, RasterMaskMode mode);
RasterMaskPtr raster_mask_inverted(const RasterMaskPtr &mask, float pixel_size);
/* Out by `pixels`, or in when they are negative. */
RasterMaskPtr raster_mask_expanded(const RasterMaskPtr &mask, int pixels);
/* A line `width` pixels wide along the edge; rounder; faded. */
RasterMaskPtr raster_mask_border(const RasterMaskPtr &mask, int width);
RasterMaskPtr raster_mask_smooth(const RasterMaskPtr &mask, int radius);
RasterMaskPtr raster_mask_feather(const RasterMaskPtr &mask, int radius);
RasterMaskPtr raster_mask_shifted(const RasterMaskPtr &mask, int dx, int dy);
/* The box from (x0, y0) to (x1, y1) (mask pixels, either way round) on whole pixels, or the ellipse in it (soft). */
RasterMaskPtr raster_mask_box(float pixel_size, double x0, double y0, double x1, double y1, bool circle);
/* Inside the closed line through `points` (mask pixels), even-odd. */
RasterMaskPtr raster_mask_polygon(float pixel_size, const std::vector<float2> &points, bool antialias);
/* How many pixels of its window are at least half selected. */
int64_t raster_mask_count(const RasterMaskPtr &mask);

/* Its edge (where it is half selected), along the pixels' sides, for Marching Ants: pixels taken 2^level together when
 * zoomed out. A run is `x0, y0` to `x1, y1` (mask pixels), flat or upright. */
struct RasterMaskRun {
  int x0, y0, x1, y1;
};
std::vector<RasterMaskRun> raster_mask_edges(const RasterMask &mask, int level);

/* The mask in a layer's pixels. */
struct RasterClip {
  RasterMaskPtr mask;
  /* The layer's pixels to the mask's. */
  Transform2D to_mask;

  /* How much of the layer's pixel (x, y) is selected, 0 to 1. */
  float at(int64_t x, int64_t y) const;
  /* How selected a whole square of the layer's pixels is, when it is the same all over: 0, 1, or -1 when it isn't
   * known to be. */
  float over(int64_t x, int64_t y, int size) const;
};
/* The document's selection in `layer`'s pixels; null when nothing is selected. */
std::shared_ptr<const RasterClip> raster_clip(const Document &doc, const Layer &layer);
/* The pixel size a new selection takes. */
float raster_mask_pixel_size(const Document &doc);

/* A picture's selected pixels: painted over in a colour (fully, whatever its alpha; a selection without end only within
 * the camera's frame and its window), taken away, and copied. */
void raster_fill(RasterImage &image, const RasterClip &clip, const Document &doc, Color color,
                 bool behind_soft = false);
void raster_clear(RasterImage &image, const RasterClip &clip);
RasterImage raster_copy(const RasterImage &image, const RasterClip &clip);
/* `top`, moved by whole pixels, laid over `under`. */
RasterImage raster_laid(const RasterImage &under, const RasterImage &top, int dx, int dy);

}  // namespace oanim
