#pragma once

/* Camera detail's canvas: which picture a view shows the camera's pixels through (its size, level and place on the
 * camera's grid), kept while zooming and panning within it. The PC's viewports and the iPad's engine plan it alike,
 * each for its own shading (Document::shading while planning). */

#include <cstdint>

#include "core/math.hh"

namespace oanim {

struct Document;
enum class CameraQuality : uint8_t;

/* The image just covering a viewport of `width_px` by `height_px` pixels showing `document_to_pixels`: with Camera
 * detail, true, and an image at the camera's pixels per document unit, halved as often as it stays at least as sharp
 * as the view (`r_level` times, as a picture's smaller copies), its grid the render's (the camera frame's corner on a
 * pixel corner), covering the view with a pixel to spare each side; otherwise false, and the view's own size and
 * mapping. */
bool viewport_detail_image(const Document &doc, int width_px, int height_px, const Transform2D &document_to_pixels,
                           int *r_width, int *r_height, Transform2D *r_document_to_image, int *r_level = nullptr);
/* How a viewport of that view shows Camera detail's pixels: the project's Camera quality, or High Quality where a
 * Dynamic view is zoomed out past the camera's pixels and drawn as Camera detail. */
CameraQuality viewport_camera_quality(const Document &doc, const Transform2D &document_to_pixels);
/* What a viewport's canvas renders. Dynamic: the view's own pixels (zoomed out past the camera's, as Camera at High
 * Quality). Camera: viewport_detail_image's density and grid,
 * covering the camera frame and a quarter of it around and the view and a quarter of it, at most
 * CANVAS_MOST_PIXELS (otherwise the view and a quarter of it around, or the view alone); `last`, the plan before, is
 * kept while it still covers the view at the level the view needs, so zooming and panning show the same picture
 * bigger or smaller without drawing it again. */
struct CanvasPlan {
  bool camera = false;
  /* The camera's pixels per unit halved this many times. */
  int level = 0;
  int width = 0, height = 0;
  Transform2D document_to_image;
  /* Made knowing where everything is drawn: one made without (a layer drawn anywhere) is made again once it is known. */
  bool with_content = false;
};
/* Camera detail's canvas after `last`: at the view's level (the camera's pixels, halved as often as
 * the view is zoomed out), the camera frame and a quarter of it each side and everything drawn (`content`, lo and hi in
 * the document, from the renders so far; null when not known), grown to hold where it has been drawn at this level, and
 * kept while the view stays at that level and it covers what the view can show. Too big, or `content` not known, the
 * view and a quarter of it around, as before. `coarser`: that many levels past the view's (a stand-in drawn while
 * zooming). */
CanvasPlan viewport_canvas_plan(const Document &doc, int width_px, int height_px, const Transform2D &document_to_pixels,
                                const CanvasPlan &last, const float2 *content = nullptr, int coarser = 0);
/* How many times the plan's picture is halved to show it in that view (0 zoomed in, or with no exact halves). */
int viewport_canvas_lod(const Document &doc, const Transform2D &document_to_pixels, const CanvasPlan &plan);

/* Whether a canvas plan's picture holds all the view shows (half a pixel to spare): with `content` (where everything
 * is drawn, as viewport_canvas_plan's), only where something is drawn. */
bool viewport_canvas_covers_view(const CanvasPlan &plan, int width_px, int height_px,
                                 const Transform2D &document_to_pixels, const float2 *content = nullptr);

/* Whether two canvas plans are the same picture (size, level and place). */
bool viewport_canvas_plan_same(const CanvasPlan &a, const CanvasPlan &b);
/* How many times a canvas `width` by `height` halves exactly, up to CANVAS_HALVINGS (camera_canvas.cc). */
int canvas_halvings(int width, int height);

}  // namespace oanim
