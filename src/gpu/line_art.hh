#pragma once

/* Line Art: the layers marked Line Art (Layer::line_art) have their lines treated as walls, and a brush with Stay
 * Inside Line Art (BrushSettings::stay_inside_line_art) paints only inside the area they close around where its stroke
 * starts, as a fill would find it.
 *
 * The walls are worked out once a stroke begins, in the pixels of the layer being painted (its own grid), over a window
 * a quarter wider than the camera's frame each way: a raster line art layer's pixels at least half opaque, a vector
 * one's lines at their width (at least a pixel). The area is every pixel reached from the stroke's first one without
 * crossing a wall, grown a pixel into the walls so no gap is left under an anti-aliased line. Where the area reaches
 * the window's edge it is open, and everything past the window is inside it too. */

#include <cstdint>
#include <memory>
#include <vector>

#include "anim/layer_pick.hh"
#include "data/raster.hh"

namespace oanim {

struct Document;
struct Layer;
struct VectorDrawing;

struct LineArtWalls {
  /* The window's first pixel and its size. */
  int64_t x0 = 0, y0 = 0;
  int w = 0, h = 0;
  /* 1 where a line is, row by row from the bottom. */
  std::vector<uint8_t> wall;
};

struct LineArtArea {
  int64_t x0 = 0, y0 = 0;
  int w = 0, h = 0;
  std::vector<uint8_t> in;
  /* Past the window: inside when the area reached its edge. */
  bool open = false;

  /* 1 inside the area at pixel (x, y), else 0. */
  float at(int64_t x, int64_t y) const
  {
    if (x < x0 || y < y0 || x >= x0 + w || y >= y0 + h) {
      return open ? 1.0f : 0.0f;
    }
    return in[size_t(y - y0) * size_t(w) + size_t(x - x0)] ? 1.0f : 0.0f;
  }
};

/* The Line Art layers' lines as walls in `painted`'s pixels (`ps` layer units each), shown layers only; `own` stands for
 * `painted`'s own picture (as it was before the stroke) when it is raster line art itself (a vector layer's own lines
 * never wall in its own). They reach as far as the lines do; where that is too many pixels, those round `middle` (a place
 * in the document). Null when there are none. */
std::shared_ptr<const LineArtWalls> line_art_walls(const Document &doc, const Layer &painted, const RasterImage &own,
                                                   float ps, float2 middle = float2(0.0f, 0.0f));

/* The shown Line Art layers whose lines wall in `painted`'s strokes (a vector layer's own left out of its own). */
std::vector<const Layer *> line_art_sources(const Document &doc, const Layer &painted);

/* A vector Line Art layer's drawing as shown, its lines' walls. */
VectorDrawing line_art_drawing(const Document &doc, const Layer &l);

/* Where Joint Patches hide a vector Line Art layer's line: no wall there, as none shows. `mark`: what it goes by (0: none
 * hides any). */
struct LineArtCuts {
  LineCutter::Joint joint;
  Transform2D to_document;
  uint64_t mark = 0;
};
/* Those of `l`'s patches to others of `sources`: with a piece that is no wall itself its line walls whole, or nothing would
 * close the area there. */
LineArtCuts line_art_cuts(const Document &doc, const Layer &l, const std::vector<const Layer *> &sources);

/* One of those layers' lines as walls in document pixels `ps` across (the Magic Wand's, which has no layer to be in the
 * pixels of), among `sources`. */
void line_art_layer_walls(LineArtWalls &walls, const Document &doc, const Layer &l, float ps,
                          const std::vector<const Layer *> &sources);

/* A picture's or a drawing's (line_art_drawing's) lines as walls, `to_its` taking the window's pixels to the picture's, and
 * the drawing's space to the window's pixels. */
void line_art_picture_walls(LineArtWalls &walls, const RasterImage &picture, const Transform2D &to_its);
void line_art_drawing_walls(LineArtWalls &walls, const VectorDrawing &drawing, const Transform2D &to_its,
                            const LineArtCuts &cuts);

/* The area a stroke starting at pixel (x, y) stays inside. Null when it starts on a line with
 * no open pixel within 3 of it (it paints as it would without). */
std::shared_ptr<const LineArtArea> line_art_area(const LineArtWalls &walls, int64_t x, int64_t y);

}  // namespace oanim
