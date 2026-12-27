#pragma once

/* An eraser's stroke cutting drawings (the Stroke Eraser, the Fill Eraser and the Vector Trimmer) and the Fill Pen's
 * painting them: what the Draw
 * tool's operator does (ops/draw_ops.cc) and what the iPad's engine does as the eraser goes (src/web), from the same
 * code, with nothing of the app around it. */

#include <cstdint>
#include <set>
#include <vector>

#include "core/math.hh"

namespace oanim {

class InkStroke;
struct Document;
struct EraseSettings;
struct FillPiece;
struct Layer;
struct Style;
struct VectorDrawing;

/* A drawing the stroke may cut, and where it is: its layer's space to the world's (the stroke's own layer's
 * included). */
struct CutDrawing {
  VectorDrawing *drawing = nullptr;
  Transform2D world;
  uint64_t layer = 0;
  /* Not cut (a reference without Edit Points: its points come back from its original); only its place is used (a
   * mirrored stroke's: where its image is). */
  bool locked = false;
};

/* Lines To Crossings may stop at with Crossings' All Layers: a shown drawing's line paths (drawing_line_paths at the
 * stroke's pixel) in the world's space. A drawing's own are left out for it (its own lines are found by the trim). */
struct CutCrossing {
  uint64_t layer = 0;
  std::vector<std::vector<float2>> paths;
};

/* Cuts `drawings` (the first the stroke's own layer's, the stroke's samples in its space) with `ink`, finished, as
 * `erase` says: lines, fills or both; `selected_only`, only what is picked. `frame`: the one they are shown on. True when
 * anything was cut. */
bool stroke_cut_drawings(const InkStroke &ink, const EraseSettings &erase, bool selected_only,
                         const std::vector<CutDrawing> &drawings, const std::vector<CutCrossing> &crossing,
                         int frame = 0);
/* The layers `layers` of `doc` cut so on the frame shown (the first the stroke's own), and with Mirror X the stroke's image
 * too, on each that has it, about that one's own axis or on its other side. `only`: the layers cut, the others' places used
 * alone. */
bool stroke_cut_layers(Document &doc, const std::vector<uint64_t> &layers, const InkStroke &ink,
                       const EraseSettings &erase, bool selected_only, const std::vector<CutCrossing> &crossing,
                       const std::set<uint64_t> *only = nullptr);
/* `layers` and, after them, the other sides Mirror X cuts with them: every layer stroke_cut_layers may change. */
std::vector<uint64_t> stroke_cut_reached(Document &doc, const std::vector<uint64_t> &layers);

/* Paints `area` (`layer`'s space) as the Fill Pen's stroke from `start` does: into the fills of `style`'s fill colour
 * there (`join`: Join Same Colour), or a new shape; with Mirror X its image too. `pixel`: layer units a screen pixel;
 * `fidelity` the pen's (InkSettings). False: nothing to paint. */
bool stroke_fill_paint(Document &doc, Layer &layer, const std::vector<FillPiece> &area, const Style &style, float pixel,
                       float fidelity, float2 start, bool join);

}  // namespace oanim
