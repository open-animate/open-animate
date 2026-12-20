#pragma once

/* The camera: what renders show, a frame on the infinite canvas.
 *
 * It is Document::camera, a layer outside the tree (CAMERA_LAYER_ID, "Camera", as the Simulation
 * settings are), so the timeline and the key tools handle its channels as any layer's: "position"
 * (the frame's centre), "rotation" (its roll, degrees) and "zoom". The zoom channel holds log2 of the
 * zoom, so keys between two zooms change it at a steady rate (zooming from 1 to 4 passes 2 halfway),
 * as a camera's zoom should; camera_zoom() gives the zoom itself.
 *
 * At zoom 1, unrolled, at the origin, the frame is 2 units tall and as wide as the document's
 * aspect (where the page always was): zoom 2 shows half as much. */

#include "core/math.hh"

namespace oanim {

struct Document;
struct Layer;
struct ViewportShading;
enum class CameraQuality : uint8_t;

/* The camera made ready (its id, name and zoom channel), for files and documents from before it. */
Layer &document_camera(Document &doc);
float camera_zoom(const Document &doc);
void camera_set_zoom(Document &doc, float zoom);
/* Document space to the camera's frame space, where the frame is [-aspect, aspect] x [-1, 1]
 * (renders map that space to pixels). */
Transform2D camera_to_frame(const Document &doc);
/* The frame's corners in document space: bottom left, bottom right, top right, top left. */
void camera_frame_corners(const Document &doc, float2 r_corners[4]);
/* The frame's half width and height in document space. */
float2 camera_half_size(const Document &doc);

/* Camera detail, the camera's pixels shown in a view (the PC's viewports and the iPad's, each with its own shading):
 * whether a view at `document_to_pixels` shows them and at which quality. Rendered always, at the shading's quality;
 * Solid (or Wireframe) only zoomed out past the camera's pixels (by more than a zoom step), at High Quality, as Clip
 * Studio shows its canvas zoomed out; otherwise false, the view's own pixels. */
bool camera_detail_shown(const Document &doc, const ViewportShading &shading, const Transform2D &document_to_pixels,
                         CameraQuality *r_quality);
/* Camera detail's level for a view: the camera's pixels per unit halved as often as they stay at least as sharp as the
 * view's, or twice as sharp with High Quality, whose levels are averaged down for the screen. False where the view is
 * drawn in its own pixels. */
bool camera_detail_level(const Document &doc, const ViewportShading &shading, const Transform2D &document_to_pixels,
                         int *r_level);
/* Camera detail's grid at `level`: document to grid pixels, the camera frame's corner at 0, 0, the camera's pixels per
 * unit halved `level` times, turned as the view is. */
Transform2D camera_detail_grid(const Document &doc, const Transform2D &document_to_pixels, int level);

}  // namespace oanim
