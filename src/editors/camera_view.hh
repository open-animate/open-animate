/* Camera View, each viewport's own.
 *
 * A viewport in Camera View (Area::camera_view; 0, its navigation bar's camera button, View > Camera View) shows the
 * camera's frame fitted to it and follows the camera as it moves. The area's own view (Area::view_center_x/y,
 * view_zoom) stays the free view it had, so toggling Camera View off goes back there. A pan or zoom with the lock off
 * leaves Camera View, the view staying where the pan or zoom put it. With Lock Camera to View on (Area::camera_lock,
 * only in Camera View), a pan or zoom moves and zooms the camera instead, one undo step per gesture, keyed by Auto
 * Keying. Selecting the camera no longer looks through it.
 *
 * Going in and out of Camera View, Home and Frame All glide there over VIEW_GLIDE_SECONDS, eased. */

#pragma once

#include <cstdint>

#include "core/math.hh"
#include "data/view_settings.hh"

namespace oanim {

struct Area;
struct Document;

/* Where a view looks: the document point at its middle and pixels per document unit. */
struct ViewPlace {
  float2 center{0.0f, 0.0f};
  float zoom = 0.0f;
};

inline constexpr double VIEW_GLIDE_SECONDS = 0.2;
/* The view's zoom range (screen pixels per document unit): the canvas is infinite. */
inline constexpr float VIEW_ZOOM_MIN = 1e-3f, VIEW_ZOOM_MAX = 1e7f;

/* The zoom that fits the camera's frame (turned with its roll) in a region of `size`, with a margin. */
float camera_fit_zoom(const Document &doc, float2 size);
/* The camera's frame fitted to a region of `size`: what Camera View shows. */
ViewPlace camera_view_fit(const Document &doc, float2 size);

/* Where the area's view is going: Camera View's fit, or its own free view. */
ViewPlace area_view_target(const Area &area, const Document &doc, float2 size);
/* What the area shows at `now`: its target, eased in from where a glide started (a glide over is forgotten). */
ViewPlace area_view_shown(Area &area, const Document &doc, float2 size, double now);
bool area_view_gliding(const Area &area, double now);

/* Carries out `request` on the area. Returns the undo step it needs (Align Camera to View), or null. `content` is
 * where everything is drawn (lo, hi), or null when not known: Frame All then frames the camera. */
const char *area_view_request(Area &area, Document &doc, float2 size, ViewRequest request, double now,
                              const float2 *content);

/* A pan or zoom of the view from `from` (what it showed) to `to`. Free: the view goes there. In Camera View with the
 * lock off, Camera View turns off and the view stays at `to`. Locked: the camera moves and zooms by as much (returns
 * true: the caller ends the gesture with one undo step). */
bool area_view_navigate(Area &area, Document &doc, float2 size, ViewPlace from, ViewPlace to);

/* The view the mouse wheel gives from `shown` (what the area shows), zoomed by `factor` at `at` (the document point under
 * the mouse, which stays there). Then area_view_navigate from `shown`. From what is shown, not the area's free view
 * (kept as it was in Camera View): its zoom threw a locked camera most of the way to the mouse at each click. */
ViewPlace area_view_wheel(ViewPlace shown, float2 at, float factor);

/* The camera placed and zoomed so that Camera View would show what `view` shows (its roll kept). */
void camera_align_to_view(Document &doc, float2 size, ViewPlace view);

}  // namespace oanim
