#pragma once

/* The Sculpt tool on a raster layer: liquify brushes that push pixels around, as a live warp.
 *
 * The warp is a field of where each of the layer's pixels reads its picture from (an offset, in the layer's pixels),
 * kept with the picture as it was before any of it (`original`). Every dab works out the field afresh and the pixels
 * under it are read again from the untouched picture through the whole field, so going over a place many times
 * never blurs it, and Reconstruct can take a warp back. As Transform Pixels does, the layer's pixels are the warped
 * picture after each change (the layer is never in two states): Apply only lets go of the field, Restore All puts
 * the picture back. It is the document's (`Document::raster_warp`, undone, not saved), so each stroke is an undo
 * step; it is applied by anything else that changes the document and on leaving the tool, the layer or frame 0. The
 * operators are raster.warp_* (ops/raster_warp_ops.cc), the brush in the view editors/raster_sculpt.cc.
 *
 * Places are the layer's pixels: pixel (x, y) covers x..x+1, y..y+1 of the layer's space over its pixel size, the
 * bottom row first, as RasterImage's tiles. */

#include <cstdint>
#include <map>
#include <memory>
#include <vector>

#include "core/math.hh"
#include "data/raster.hh"
#include "data/raster_mask.hh"
#include "data/vector.hh"

namespace oanim {

struct Document;
struct Layer;
/* The brushes: Push drags pixels along with the brush, Reconstruct brings them back, Smooth evens the warp out, Twirl
 * turns them about the middle, Pinch draws them in (or bloats them out). */
enum class RasterSculptBrush { Push, Reconstruct, Smooth, Twirl, Pinch };

/* Pixels x0..x1, y0..y1 (inclusive) of the layer's. */
struct WarpBox {
  int64_t x0 = 0, y0 = 0, x1 = -1, y1 = -1;
  bool empty() const { return x1 < x0 || y1 < y0; }
};

/* The field's tiles: WARP_TILE square, two floats (x, y) a pixel, rows bottom first. */
inline constexpr int WARP_TILE = 64;
using WarpTilePtr = std::shared_ptr<const std::vector<float>>;

struct RasterWarp {
  uint64_t layer = 0;
  /* The layer's pixels before the warp. */
  RasterImage original;
  /* The field where it isn't zero, by raster_tile_key of WARP_TILE tiles; each kept whole and shared until changed. */
  std::map<int64_t, WarpTilePtr> tiles;
  /* Strokes since the warp began (what Apply, Reconstruct... and Restore All are for). */
  int strokes = 0;
};
using RasterWarpPtr = std::shared_ptr<const RasterWarp>;

/* A brush's settings for one dab. */
struct WarpDab {
  RasterSculptBrush brush;
  /* Where (the layer's pixels) and how wide. */
  float2 center;
  float radius = 30.0f;
  /* Push: how far the middle moves, a share of the pen's way `move` (layer pixels); the others: how much happens, by
   * Rate for the time the dab stands for. */
  float amount = 0.5f;
  float2 move;
  /* How the brush's strength fades from its middle to its edge: Proportional Editing's curves (Random is taken as
   * Smooth: a weight of its own a pixel would tear the picture). */
  ProportionalFalloff falloff = ProportionalFalloff::Smooth;
  /* Twirl counterclockwise, Pinch bloating (the picked way, or Ctrl's other one). */
  bool other_way = false;
  /* Pin Edges: the work area's edges held where they are (raster_warp_area). */
  bool pin = true;
};

/* What Sculpt works in, in document units: the selection's box (within the frame) when part of the document is
 * selected, else the frame. Pin Edges holds its edges and Show Mesh covers it, as Liquify does with a selection. */
struct WarpArea {
  float2 lo, hi;
};
WarpArea raster_warp_area(const Document &doc);

/* The warp's place for `layer`: the one kept when it is that layer's, else a new one on its pixels. */
RasterWarp raster_warp_for(const Document &doc, const Layer &layer);
/* The field at pixel (x, y), and read smoothly between pixels. */
float2 raster_warp_at(const RasterWarp &warp, int64_t x, int64_t y);
float2 raster_warp_sample(const RasterWarp &warp, float2 p);
/* Whether any of the field isn't zero. */
bool raster_warp_any(const RasterWarp &warp);
/* One dab: the field under it worked out again (only where the document's raster selection holds pixels). Returns the
 * pixels whose field changed, empty when none did. */
WarpBox raster_warp_dab(RasterWarp &warp, const Document &doc, const Layer &layer, const WarpDab &dab);
/* Every offset times `amount` (Reconstruct...: 0 takes the warp back, 1 leaves it). */
void raster_warp_scale(RasterWarp &warp, float amount);
/* The layer's pixels from the untouched picture through the field: within `box`, or all of it. */
void raster_warp_show(Document &doc, const RasterWarp &warp, const WarpBox &box);
void raster_warp_show_all(Document &doc, const RasterWarp &warp);
/* A place (the layer's pixels) the picture shows at `p` comes from, for the bent grid of Show Mesh: what is read at
 * `p` - its offset, near enough where the field is smooth. */
float2 raster_warp_shown_at(const RasterWarp &warp, float2 source);

}  // namespace oanim
