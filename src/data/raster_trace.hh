#pragma once

/* Trace to Vector: the boundary of a picture's paint as vector shapes. Each separate painted area is one closed filled
 * shape (its gaps holes), in the colour most of it has; colours that touch aren't told apart. */

#include <cstdint>
#include <vector>

#include "data/vector.hh"

namespace oanim {

struct RasterImage;

/* A picture's pixels: premultiplied RGBA, the bottom row first, its bottom left corner at `origin` and each pixel
 * `pixel` across in the layer's space. */
struct TracePicture {
  int w = 0, h = 0;
  float2 origin, pixel = {1.0f, 1.0f};
  std::vector<uint8_t> rgba;
  bool empty() const { return rgba.empty(); }
};

/* What counts as paint: how solid a pixel is, or (a drawing on paper, where every pixel is solid) how dark. */
enum class TraceBy { Opacity, Darkness };

struct TraceSettings {
  TraceBy by = TraceBy::Opacity;
  /* Percent solid or dark a pixel must be. */
  float threshold = 50.0f;
  /* Percent: how far the curves may be off the edge, for fewer points. */
  float smoothness = 50.0f;
  /* Areas and holes of fewer pixels are left out. */
  int specks = 10;
};

/* The painted part of a raster layer's picture. Empty when there is none, or it is too big to trace (`r_too_big`). */
TracePicture trace_picture(const RasterImage &image, bool *r_too_big);
/* A picture whose every pixel is solid, some of it dark and some light: traced by Darkness unless asked otherwise. */
bool trace_paper(const TracePicture &picture);
/* Adds the traced shapes to `drawing`, the biggest at the back, each looking as `style` but for its fill. Returns how
 * many; `r_specks`: how many outlines were too small (specks). */
int trace_shapes(const TracePicture &picture, const TraceSettings &settings, const Style &style, VectorDrawing &drawing,
                 int *r_left_out = nullptr, int *r_specks = nullptr);

}  // namespace oanim
