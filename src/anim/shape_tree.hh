/* The shape tree: shapes under shapes, as boolean groups in vector apps. A sub shape
 * (Shape::parent) has no look of its own: its Operation (Union, Subtract, Intersect, Exclude) acts on what its parent
 * is so far, the lowest sub shape first, and its Smoothing rounds the corners where their outlines cross. The parent's
 * look covers the result.
 *
 * The result keeps the drawing's curves: Clipper2 works out what is left on fine samples of the outlines, each sample
 * tagged with the edge and place along it it came from, and every edge of the result is rebuilt from the original
 * Bezier, split where the outlines cross (found by Newton steps); roundings are cubics fitted in at the crossings. */

#pragma once

#include <cstdint>
#include <vector>

#include "core/math.hh"

namespace oanim {

struct Document;
struct VectorDrawing;

/* The piece of the drawing's a result's segment is, from one of its ends: where that end is along segment `segment` of curve
 * `curve` (-1: along none of them, a rounding), and where the other is. */
struct ShapeTreePiece {
  int curve = -1;
  int segment = 0;
  float t = 0.0f, to = 1.0f;
};

/* One place on a result outline, and the segment from it to the next. */
struct ShapeTreeNode {
  float2 pos;
  /* Its handles, as offsets from it. */
  float2 handle_in, handle_out;
  /* What the segments either side are pieces of. */
  ShapeTreePiece in_from, out_from;
  float radius = 1.0f, opacity = 1.0f;
  /* The drawing's point this is (an original point the outline still runs through), or -1 for a new place (where
   * outlines cross, or along a rounding); and the shape whose outline it is on (-1 along a rounding). */
  int point = -1;
  int shape = -1;
  /* The segment from here to the next node has its line off (the edge it came from had). */
  bool line_off = false;
};

struct ShapeTreeLoop {
  std::vector<ShapeTreeNode> nodes;
  /* Runs the other way round: a hole in the loop round it. */
  bool hole = false;
};

/* What shape `s` and the sub shapes under it leave (`upto`: only its sub shapes up to and including that one, by
 * index; -1 all). `r_empty` (optional) says nothing is left. Works on the drawing as it is (posed or setup). */
std::vector<ShapeTreeLoop> shape_tree_solve(const VectorDrawing &drawing, int s, int upto = -1,
                                            bool *r_empty = nullptr);

/* Works the shape tree out in an evaluated drawing: each shape with sub shapes takes the outline they leave as new
 * curves (its look kept), sub shapes are not drawn (still picked), shapes with their eye closed are hidden, and a
 * shape left with nothing is marked (Shape::tree_empty) and not drawn. Returns true if anything changed. Safe on
 * several threads at once (its cache is each thread's own). */
bool drawing_shape_tree_apply(VectorDrawing &drawing);

/* drawing_shape_tree_apply on `drawing` and on the same drawing at `rest`, for what reads the two sample for sample (the
 * edges Envelope Deform bends lines by): a tree whose outlines cross otherwise in one than in the other, so that its
 * two results don't go round the same places, is left with no edges in `drawing`. */
void drawing_shape_tree_apply_pair(VectorDrawing &drawing, VectorDrawing &rest);

/* drawing_shape_tree_apply for shape `s` alone, leaving its sub shapes as they are (the Boolean modifier's targets put
 * in under it, anim/merge.hh). False when it has no sub shapes that act. */
bool drawing_shape_tree_apply_one(VectorDrawing &drawing, int s);

/* Apply: bakes sub shape `s` and the ones below it into their parent. The parent's points the outline still runs
 * through stay (the same points, with their keys and weights, and their handles' keys on the sides whose segments are
 * there still), new points go in only where it changed, each going on as the outline it is on does there, a hole or an
 * island comes in as a loop of its own, and a line off along an edge stays off. The sub shapes applied go, with their
 * points. Works from the setup pose. Returns false (nothing changed) when `s` is no sub shape. `follow` false: the caller
 * has what is on neither outline go on itself. */
bool drawing_shape_apply(VectorDrawing &drawing, int s, bool follow = true);

/* On every drawing of the document: drawing_open_end_handles_clear, drawing_edge_deselected_mend,
 * drawing_shapes_cover (not gradients or references), then drawing_shape_tree_mend where anything changed or there are sub shapes. */
void document_shape_trees_mend(Document &doc);

}  // namespace oanim
