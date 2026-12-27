#pragma once

/* Render as SVG: the current frame through the camera, as Render Frame draws it, written as vectors. Fills are
 * their Bezier outlines; a line is the outline of what the renderer draws for it (its width at every point, its
 * joins and ends), so it can be filled as one path; masks are SVG masks painted as the cards paint theirs (Start
 * With, Add and Subtract, Invert, Union, Difference and Intersection, Grow and Shrink, Extend, Fills or Strokes
 * Only, Clip to Below); faded groups and see-through layers are groups with an opacity; media pictures and brushed
 * lines' stamps go in as PNGs (io/vector_export.hh). */

#include <cstdint>
#include <string>
#include <utility>
#include <vector>

namespace oanim {

struct Document;
class VectorSceneCache;

struct SvgExport {
  /* The picture's size in pixels (0: the document's). */
  int width = 0, height = 0;
  /* No background: clear where nothing is drawn. */
  bool transparent = false;
  /* Guides too, as the viewport shows them (VectorSceneOptions::guides). */
  bool guides = false;
  /* Layers drawn as last time taken from it (VectorSceneOptions::cache). */
  VectorSceneCache *cache = nullptr;
  /* Each layer's elements marked data-layer="id" (or its group, where it has one of its own, data-layer-group="id"):
   * the iPad's canvas, where its engine swaps in a layer it cuts as the eraser goes. Each element stays a piece of
   * its own there, so an edit sends only those it changed. */
  bool mark_layers = false;
};

/* What a file holds, for the report. */
struct SvgExportReport {
  int fills = 0;
  int lines = 0;
  int masks = 0;
  /* Brushed lines, as pictures of their stamps. */
  int brushed = 0;
  int pictures = 0;
};

/* The frame's SVG text. */
std::string svg_frame(const Document &doc, const SvgExport &options, SvgExportReport *r_report = nullptr);
/* What draws each of `layers` (inside its group, without masks), as svg_frame writes it: in the frame's order, then
 * those that draw nothing (""). */
std::vector<std::pair<uint64_t, std::string>> svg_layers(const Document &doc, const SvgExport &options,
                                                         const std::vector<uint64_t> &layers);
/* Writes it to `path` (UTF-8). */
bool svg_export_frame(const Document &doc, const std::string &path, const SvgExport &options, std::string *r_error,
                      SvgExportReport *r_report = nullptr);

}  // namespace oanim
