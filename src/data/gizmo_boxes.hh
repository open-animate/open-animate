#pragma once

/* How the Transform tools' boxes sit on what is picked: where their pivots are and how far they are turned. Kept in the
 * document so undo and redo bring them back (Document::gizmo_boxes), never saved. */

#include <cstdint>
#include <optional>
#include <vector>

#include "core/math.hh"

namespace oanim {

/* Transform Points' or Transform Bones' box. */
struct GizmoBox {
  /* The selection it is round (document_selection_hash); 0, or another than the one now: a square box, its pivot in the
   * middle. */
  uint64_t selection = 0;
  /* How far it is turned from its layer's axes (radians), and how much of that turning what it holds gave it. */
  float angle = 0.0f, turned = 0.0f;
  /* The pivot from the box's middle, along the box's axes; and where it sat before the box was distorted, with the
   * box's angle then. */
  float2 pivot;
  std::optional<float2> square;
  float square_angle = 0.0f;

  bool operator==(const GizmoBox &) const = default;
};

/* Transform Layer's box. */
struct LayerBox {
  /* The layers it is round (the active one first): for others, as if nothing were set. */
  std::vector<uint64_t> layers;
  /* The pivot once dragged, in the first layer's own space (else its origin; several: the middle of the box). */
  bool pivot_set = false;
  float2 pivot;
  /* Several: how far their turning has turned the box round them (radians). */
  float turned = 0.0f;

  bool operator==(const LayerBox &) const = default;
};

struct GizmoBoxes {
  GizmoBox points, bones;
  LayerBox layers;

  bool operator==(const GizmoBoxes &) const = default;
};

}  // namespace oanim
