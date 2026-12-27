#pragma once

/* Raster layers: a picture of no set size, painted with the brushes, kept as square tiles of pixels where there is
 * paint (an unlimited canvas: a tile is made when a stroke first reaches it and let go when it is wholly clear).
 *
 * Tiles are RASTER_TILE pixels square, premultiplied RGBA in half floats (16 bits a channel, so a glaze or a light
 * Flow built up over many strokes doesn't band as 8 bits do). A tile never changes once made: a stroke makes new tiles
 * for those it touches and shares the others, so a document's copies (undo steps, saves) cost only the tiles that
 * changed (copy on write), and a save compresses only the tiles it hasn't before.
 *
 * The layer's pixels are RasterImage::pixel_size layer units square, pixel (i, j) covering [i, i + 1) x [j, j + 1)
 * pixel sizes from the layer's origin, rows running up (j up is y up). Its Resolution is shown as a share of the
 * document's output pixels: 100% puts one pixel of the layer on one pixel of the render at camera zoom 1 and the
 * layer and its groups unscaled; Match Camera makes it one at the camera's closest zoom and the layer's scale. */

#include <cstdint>
#include <map>
#include <memory>
#include <mutex>
#include <string>
#include <vector>

#include "core/math.hh"

namespace oanim {

struct Document;
struct Layer;

inline constexpr int RASTER_TILE = 256;
/* Resolution's range, as a share of the document's output pixels (percent). */
inline constexpr float RASTER_RESOLUTION_MIN = 5.0f;
inline constexpr float RASTER_RESOLUTION_MAX = 800.0f;

struct RasterTile {
  /* RASTER_TILE * RASTER_TILE pixels, premultiplied RGBA as half floats, the bottom row first. */
  std::vector<uint16_t> rgba;
  /* Unique for the life of the app: the GPU side keeps a texture per tile by it. */
  uint64_t serial = 0;
  /* What a save writes for it (compressed), made the first time it is saved. */
  mutable std::mutex packing;
  mutable std::shared_ptr<const std::string> packed;
  /* The pixels of it that are painted, its box of them (worked out when first asked for; see raster_painted_bounds). */
  mutable std::once_flag painted_once;
  mutable int painted[4] = {0, 0, 0, 0};
};
using RasterTilePtr = std::shared_ptr<const RasterTile>;

struct RasterImage {
  /* One pixel's side, in layer units (2 / 1080: 100% of a 1080 pixel tall document). */
  float pixel_size = 2.0f / 1080.0f;
  /* The viewport outlines its tiles (dashed). */
  bool show_tiles = false;
  /* How many strokes have been painted on it: each stroke's random pattern (its stamps' jitter) is its own. */
  int strokes = 0;
  /* By raster_tile_key; only tiles with paint. */
  std::map<int64_t, RasterTilePtr> tiles;
  /* Tiles compare by which they are (they never change), so comparing copies is cheap. */
  bool operator==(const RasterImage &) const = default;
};

inline int64_t raster_tile_key(int tx, int ty)
{
  return int64_t((uint64_t(uint32_t(tx)) << 32) | uint64_t(uint32_t(ty)));
}
inline int raster_tile_x(int64_t key)
{
  return int(int32_t(uint32_t(uint64_t(key) >> 32)));
}
inline int raster_tile_y(int64_t key)
{
  return int(int32_t(uint32_t(uint64_t(key) & 0xffffffffu)));
}

uint16_t raster_half(float f);
float raster_float(uint16_t h);

/* A new tile from RASTER_TILE * RASTER_TILE premultiplied RGBA floats; null when it is wholly clear. */
RasterTilePtr raster_tile_make(const float *rgba);
/* The same from half floats as stored. */
RasterTilePtr raster_tile_from_halves(std::vector<uint16_t> &&rgba);
/* Its pixels as floats (RASTER_TILE * RASTER_TILE * 4). */
void raster_tile_floats(const RasterTile &tile, float *r_rgba);

/* The colour (premultiplied) of the pixel at `p` (layer space): clear where there is no tile. */
Color raster_pixel(const RasterImage &image, float2 p);

/* Round everything painted (layer space): false with nothing painted. */
bool raster_painted_bounds(const RasterImage &image, float2 &r_lo, float2 &r_hi);

/* How much memory the tiles take (bytes). */
size_t raster_bytes(const RasterImage &image);

/* Resolution as a share of the document's output pixels (percent), and the pixel size it means. */
float raster_resolution(const Document &doc, const RasterImage &image);
float raster_pixel_size_for(const Document &doc, float percent);
/* The resolution that puts one of the layer's pixels on one of the render's: the document's output size, the
 * camera's zoom (its closest, where animated) and the scale of the layer and its groups. */
float raster_camera_resolution(const Document &doc, const Layer &layer);
/* Resamples the picture to pixels `pixel_size` across (bilinear growing, box averaged shrinking), so it stays
 * where it was. */
void raster_resample(RasterImage &image, float pixel_size);

/* A tile still in use somewhere in this run of the app, by its serial (null if none is): layers copied and pasted
 * (as JSON) find their tiles so. `raster_session` tells this run's serials from another's. */
RasterTilePtr raster_tile_by_serial(uint64_t serial);
uint64_t raster_session();
/* Keeps the last copied layers' tiles about (until the next copy), so they paste after their own file is closed. */
void raster_tiles_hold(std::vector<RasterTilePtr> tiles);

/* A tile as saved (compressed, made once a tile), and back (null if the bytes aren't a tile). */
std::shared_ptr<const std::string> raster_tile_pack(const RasterTile &tile);
RasterTilePtr raster_tile_unpack(const std::string &bytes);

}  // namespace oanim
