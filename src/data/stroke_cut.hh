#pragma once

/* An eraser's stroke cutting drawings (the Stroke Eraser, the Fill Eraser and the Vector Trimmer): what the Draw
 * tool's operator does (ops/draw_ops.cc) and what the iPad's engine does as the eraser goes (src/web), from the same
 * code, with nothing of the app around it. */

#include <cstdint>
#include <vector>

#include "core/math.hh"

namespace oanim {

class InkStroke;
struct EraseSettings;
struct VectorDrawing;

/* A drawing the stroke may cut, and where it is: its layer's space to the world's (the stroke's own layer's
 * included). */
struct CutDrawing {
  VectorDrawing *drawing = nullptr;
  Transform2D world;
  uint64_t layer = 0;
  /* Not cut (a reference without Edit Points: its points come back from its original); only its place is used. */
  bool locked = false;
};

/* Lines To Crossings may stop at with Crossings' All Layers: a shown drawing's line paths (drawing_line_paths at the
 * stroke's pixel) in the world's space. A drawing's own are left out for it (its own lines are found by the trim). */
struct CutCrossing {
  uint64_t layer = 0;
  std::vector<std::vector<float2>> paths;
};

/* Cuts `drawings` (the first the stroke's own layer's, the stroke's samples in its space) with `ink`, finished, as
 * `erase` says: lines, fills or both; `selected_only`, only what is picked. True when anything was cut. */
bool stroke_cut_drawings(const InkStroke &ink, const EraseSettings &erase, bool selected_only,
                         const std::vector<CutDrawing> &drawings, const std::vector<CutCrossing> &crossing);

}  // namespace oanim
