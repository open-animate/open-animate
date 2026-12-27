#pragma once

/* Trim at Line Art: lines cut where they cross the Line Art layers' lines (Layer::line_art), so what is left of them is
 * ordinary points inside the area they were drawn in. Nothing is clipped when they are drawn, and a line cut stays as it
 * was cut when the line art moves.
 *
 * The areas are the regions the line art closes, found on a grid of the document's pixels in the space of the drawing
 * being cut: gaps up to LINE_ART_GAP across count as closed (a ball that wide can't pass them, and the areas either side
 * meet in their middle), and everything outside them all is one area too. A line belongs to the area most of its length
 * is in, the outside only where it began there. */

#include <cstdint>
#include <memory>
#include <optional>
#include <vector>

#include "data/line_cut.hh"
#include "gpu/line_art.hh"

namespace oanim {

/* The widest gap in the line art that counts as closed, in the document's pixels. */
inline constexpr float LINE_ART_GAP = 12.0f;

struct LineArtRegions {
  /* The grid's first pixel, its size, and a pixel's in the drawing's units. */
  int64_t x0 = 0, y0 = 0;
  int w = 0, h = 0;
  float ps = 1.0f;
  /* Which area each pixel is in: 0 a line, 1 outside them all. Past the grid is outside. */
  std::vector<int32_t> area;

  int32_t at(float2 p) const;
};

/* The areas the shown Line Art layers close, in the space of `painted`'s drawing (never by its own lines), as the
 * document shows them now; those last made while the line art is as it was. Null with no line art. */
std::shared_ptr<const LineArtRegions> line_art_regions(const Document &doc, const Layer &painted);

/* The area `path` spends most of its length in (LineArtRegions::area), 0 for none. */
int32_t line_art_region_of(const LineArtRegions &regions, const std::vector<float2> &path);

/* What stays of a line through `path`, up to `half` wide each side: everything in its area, out to the middle of the
 * lines round it. None where the whole of it does. */
std::optional<LineKeep> line_art_keep(const LineArtRegions &regions, const std::vector<float2> &path, float half);

/* Trim at Line Art, and Thin to Fit. */
struct LineArtTrim {
  bool on = false, thin = false;
  bool operator==(const LineArtTrim &) const = default;
};

/* The line just added to `drawing` (its last shape), on `layer` of `doc`, trimmed at the line art as `trim` says: the same
 * for Open Animate and the iPad's page. True when it was filled and, cut open, no longer is. */
bool line_art_trim_added(const Document &doc, const Layer &layer, VectorDrawing &drawing, const LineArtTrim &trim);

/* For a line still being drawn: its points outside its area made faint (MeshPoint::opacity), split where it leaves. */
void line_art_fade_outside(VectorDrawing &drawing, int shape, const LineArtRegions &regions);

}  // namespace oanim
