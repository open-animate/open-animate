/* The Boolean modifier: a layer's shape and other layers' made one outline, each other layer's shapes acting on it as
 * a sub shape does (anim/shape_tree.hh: its own Operation, Smoothing, eye and Use Parent Line), so the result keeps the
 * drawings' curves. The result is ordinary curves, so brushes, masks and line ends work on it; the shapes it takes in
 * from other layers stop drawing there (Shape::merged), so nothing is drawn twice. */

#pragma once

#include <cstdint>
#include <string>
#include <vector>

#include "core/math.hh"
#include "data/layer.hh"

namespace oanim {

struct Document;

/* Shapes of another drawing to merge in: `to_layer` takes its points into the merging layer's space;
 * `shapes` picks them by id (empty: every one that goes all the way round); and how they act, as its
 * MergeTarget says. */
struct MergeSource {
  const VectorDrawing *drawing = nullptr;
  Transform2D to_layer;
  std::vector<uint64_t> shapes;
  ShapeOp op = ShapeOp::Union;
  float smoothing = 0.0f;
  bool use_parent_line = true;
  /* A frame-by-frame layer whose drawing here has no closed shape (or that shows none), with some to give on other frames. */
  bool blank = false;
};

/* An evaluated drawing's shapes the Boolean put in to work its result out: not the drawing's own, never picked or
 * merged again (Shape::parent, a place no shape has). Those drawing their own line along the result still draw. */
inline constexpr uint64_t MERGE_COPY_PARENT = ~uint64_t(0);

/* Merges `own` shapes of an evaluated `drawing` (ids; empty: every closed one) with the sources', which act on the
 * first own shape in order, as its sub shapes: it takes the result as new curves, keeping its look; the other own
 * shapes join it first and are hidden. Returns false (nothing changed) when there are no own shapes to merge or
 * nothing acts on them. */
bool drawing_merge(VectorDrawing &drawing, const std::vector<uint64_t> &own, const std::vector<MergeSource> &sources);

/* Apply: the sources baked into the first own shape of a stored drawing (its setup pose) as sub shapes applied
 * (drawing_shape_apply): its points the result still runs through stay, with their keys and weights. False when
 * nothing changed. */
bool drawing_merge_apply(VectorDrawing &drawing, const std::vector<uint64_t> &own,
                         const std::vector<MergeSource> &sources);

/* Whether a shape of a drawing is one a Boolean picking `ids` takes: picked (or `ids` empty) and
 * going all the way round. */
bool merge_takes_shape(const VectorDrawing &drawing, const Shape &shape, const std::vector<uint64_t> &ids);

/* The Boolean modifier `m` of `layer` run on its drawing as evaluated so far (layer space, posed). */
void merge_modifier_apply(const Document &doc, const Layer &layer, const Modifier &m, VectorDrawing &drawing,
                          bool render);

/* The sources Boolean `m` of `layer` reads: its targets that act (their eye open; a hidden layer only cutting, as a
 * mask shape does), each target's drawing in `r_drawings` (evaluated, or its setup drawing with `setup`). */
std::vector<MergeSource> merge_sources(const Document &doc, const Layer &layer, const Modifier &m, bool render,
                                       bool setup, std::vector<VectorDrawing> &r_drawings);

/* Whether a target of a Boolean acts: its eye open and its layer shown, or hidden but cutting. */
bool merge_target_acts(const Document &doc, const MergeTarget &t);

/* Whether a shown layer's Boolean modifier takes shapes from `layer` (shown too); and marks those
 * shapes of its evaluated drawing as merged (not drawn there). */
bool merge_takes_from(const Document &doc, const Layer &layer, bool render);
void merge_mark_taken(const Document &doc, const Layer &layer, VectorDrawing &drawing, bool render);

/* What the Booleans that act take of `shape` of `layer`'s drawing: whether any uses it, whether they draw its fill and its
 * line, and the layer of the first. */
struct MergeUse {
  bool used = false, fill = false, line = false;
  std::string by;
};
MergeUse merge_shape_use(const Document &doc, const Layer &layer, const Shape &shape);

/* Whether a layer and the groups it is in are all shown. */
bool layer_shown_in_document(const Document &doc, uint64_t id);

}  // namespace oanim
