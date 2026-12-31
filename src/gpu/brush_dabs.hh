#pragma once

/* A brushed line's stamps ("dabs") as the brush renderer draws them (laid by the Traced engine, traced_line.hh), and
 * what lays them: where a mask ends a line, and each line's seed. */

#include <cstdint>
#include <functional>
#include <vector>

#include "core/math.hh"
#include "data/line_end_clear.hh"
#include "data/vector.hh"

namespace oanim {

struct Document;
struct Layer;

struct BrushVertex {
  float x, y;
  float u, v;
  /* Premultiplied. */
  float r, g, b, a;
  /* Where the brush's grain is sampled (in its tiles) and how much of it shows (0: none). */
  float gx = 0.0f, gy = 0.0f, gd = 0.0f;
  /* How much of its colour the stamp lays down (its Opacity Jitter), apart from `a`, the line's opacity there: a
   * glaze builds the line up towards `a`, the stamps' strength only making it build faster or slower. */
  float strength = 1.0f;
  /* Bleed: how much of the stamp's faintest coverage (its tip's and grain's) is left out, 0-1, a lighter touch leaving
   * more (BrushSettings::draw_bleed_pressure). */
  float bleed = 0.0f;
  /* A Traced line's stamp: its half sizes in its engine's pixels, as laid, so the brush shader makes its tip's edge
   * from the stamp's own shape (0: worked out from how fast the picture runs across the screen). A round stamp's
   * corners, rounded to floats far from the layer's middle, make its quad a hair off square on screen, enough to
   * read it as squashed. `tip_ry` is negative on a picture laid a row at a time (turned or flipped, without
   * Anti-aliasing), and with Anti-aliasing the one of them a Stretched line's slice runs along is. */
  float tip_rx = 0.0f, tip_ry = 0.0f;
  /* The white end of a tip screened with the line's colour (TracedStamp::white). */
  float white = 1.0f;
};

struct BrushDabs {
  /* Two triangles per dab, grouped by the brush image they use (one list per image). */
  std::vector<std::vector<BrushVertex>> per_image;
  int count = 0;
  /* Each dab's middle and how much of it shows (faded in or out), in the order laid down. */
  std::vector<float2> centers;
  std::vector<float> alphas;
  /* How many places along the line the dabs were laid at, and where the last one is (layer space): a line still
   * being drawn goes on from there. */
  int places = 0;
  float2 last_place{0.0f, 0.0f};
  /* A Traced line's: the engine's pixel (layer units) its stamps were laid in, for the brush shader's edges. */
  float traced_pixel = 0.0f;
  /* A Traced line's paper: the halving of its picture the dabs' grain places are in (traced_paper_level), -1 none. */
  int grain_level = -1;
  /* And how the shader reads it, in the document's pixels: 0 as placed; 1 each pixel nearest at its corner (a paper
   * drawn smaller than its texels), 2 between texels at its middle. `grain_cell` takes a place in the document's
   * pixels (from the frame's top-left, across and down) to the paper's (gx, gy): a 2x2 matrix, column by column. */
  int grain_snap = 0;
  float grain_cell[4] = {1.0f, 0.0f, 0.0f, 1.0f};
  /* A Fixed grain's place on the paper at a place (x, y) in the line's space: gx = map[0] x + map[1] y + map[2], gy =
   * map[3] x + map[4] y + map[5] (as each stamp's corners carry it; a grain printed once through a line being drawn is
   * worked out from it at each pixel). */
  float grain_map[6] = {1.0f, 0.0f, 0.0f, 0.0f, 1.0f, 0.0f};
};

/* A mask's End Lines at Edge for a brushed line: whether the line shows at a point (layer space),
 * and whether the ends it makes get the brush's taper and fade (Ends: Brush) or none (Flat). */
struct BrushCut {
  std::function<bool(float2)> shows;
  bool taper = true;
  /* With taper (Ends: Brush): how far the line reaches past the edge, in line widths (0: its last
   * dab just touches it; 0.5: centred on it). */
  float reach = 0.0f;
  /* Cut by Joint Patches (joint_cut_set): `shows` holds them too, `clears` the masks' cards alone, whose edges the ends
   * keep off by `reach`. `width`: how much of its width the line has at a place, narrowing to the creases' `tips`;
   * elsewhere it runs whole to the other piece's edge, where that one's own goes on. */
  bool joint = false;
  std::function<bool(float2)> clears;
  std::function<float(float2)> width;
  std::vector<LineTip> tips;
  /* The brush's own tapers on a line that comes round to its start (off: it has only the creases' ends). */
  bool own_tapers = true;
};

/* The seed for one shape's line, from where it is. */
uint32_t brush_seed(uint64_t layer_id, int shape_index);

/* A line made without a pen (Shift A, the Bezier Pen) has no seed: from here on the one it was drawn with (brush_seed), its
 * own. Its stamps fell anew in a copy of its layer, or as a shape under it went. Not a text's letters, made again and again,
 * nor a live copy's lines, which are its original's. */
void layer_line_seeds_keep(Layer &layer);
void document_line_seeds_keep(Document &doc);

}  // namespace oanim
