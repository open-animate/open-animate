#pragma once

/* The viewport's side of the raster selection (data/raster_mask.hh): the Select tool on a raster layer (Box, Lasso,
 * Magic Wand), Move Pixels, and how the selection is drawn. */

#include <cstdint>
#include <functional>
#include <string>

#include <imgui.h>

#include "core/math.hh"
#include "editors/ui.hh"
#include "wm/context.hh"

namespace oanim {

struct Layer;

/* The viewport's mapping, document space to the screen and back. */
struct RasterToolView {
  int area = 0;
  ImVec2 origin, size;
  float zoom = 1.0f;
  std::function<ImVec2(float2)> to_screen;
  std::function<float2(ImVec2)> to_document;
};

/* The active layer, when it is a raster one the selection is shown on. */
Layer *raster_select_layer(Context &C);
/* The selection as the overlays show it: Marching Ants, or a Mask over what is left out. */
void raster_selection_draw(Context &C, const RasterToolView &view, ImDrawList *dl);
/* A press, drag or lasso is under way in this area, or anywhere (0). */
bool raster_select_busy(int area = 0);
bool raster_lasso_open();
/* Mouse and keys, each frame the tool has the view: `pressable` when a press is on the picture. What is being dragged
 * is drawn over it. */
void raster_select_input(Context &C, const RasterToolView &view, bool hovered, bool pressable, ImDrawList *dl);
/* The Draw tool's Fill Bucket: a click fills, a press dragged sideways closes gaps (Ctrl: Tolerance) with the fill
 * shown as it would be, filling at the release; Esc cancels. */
void fill_bucket_input(Context &C, const RasterToolView &view, bool hovered, bool pressable, ImDrawList *dl);
bool fill_bucket_busy(int area = 0);
/* What the Fill Bucket's drag shows of the fill it would make: how many of the canvas's pixels (for tests). */
int64_t fill_bucket_shown();
/* Lets go of what is under way when its tool, layer or document is gone; every frame. */
void raster_select_check(Context &C);

/* The Select tool's kinds, for the tool bar and its flyout; the Move Pixels icon. `active`: its button is the blue
 * one. */
const char *raster_select_name(RasterSelect kind);
void raster_select_icon(ImDrawList *dl, RasterSelect kind, ImVec2 center, float size, bool active, float alpha = 1.0f);
/* What the mouse does, with how much is selected. */
std::vector<StatusHint> raster_select_hint(const Context &C);
/* A box just placed, its edges draggable, to run again with the header's shape. */
void raster_box_shape_set(Context &C, bool circle);

}  // namespace oanim
