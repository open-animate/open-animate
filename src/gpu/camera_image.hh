#pragma once

/* Camera detail's picture shown in the view: its camera pixels (or a level's) filtered for the screen by the chosen
 * CameraQuality (data/view_settings.hh), by a shader of its own reading the picture texel by texel. */

#include <cstddef>
#include <cstdint>
#include <vector>

#include "core/math.hh"
#include "data/view_settings.hh"

namespace oanim {

/* Draws `texture` (a premultiplied picture `width` by `height`) into the bound framebuffer over its whole viewport,
 * blended over what is there: each pixel shows the picture where `framebuffer_to_image` takes the pixel's middle
 * (framebuffer pixels, y up from its bottom, to the picture's pixels), filtered by `quality`; nothing outside the
 * picture. Sets its own program, blending and vertex array; leaves the scissor as it is. */
struct CameraImageLook {
  /* A colour its own go to, and how far (0-1), its alpha as it was; and how opaque it is laid. */
  float tint[4] = {0.0f, 0.0f, 0.0f, 0.0f};
  float opacity = 1.0f;
};
void camera_image_draw(unsigned int texture, int width, int height, const Transform2D &framebuffer_to_image,
                       CameraQuality quality, int lod = 0, const CameraImageLook &look = {});
/* Pictures of one size laid over each other, the first undermost, each with its look, into a picture of the same size
 * (`r_texture` made or remade as needed, cleared first). */
struct CameraImageLayer {
  unsigned int texture = 0;
  CameraImageLook look;
};
void camera_image_stack(const std::vector<CameraImageLayer> &layers, int width, int height, unsigned int &r_texture);
/* The picture's copies each half the size of the last (a mipmap), for camera_image_draw's `lod`: made in
 * `r_texture` (made or remade as needed) from `texture`, `width` by `height` (multiples of 2^levels for exact halves),
 * `levels` of them below the picture. */
void camera_image_halve(unsigned int texture, int width, int height, int levels, unsigned int &r_texture);
/* camera_image_draw into a picture of its own, `out_width` by `out_height` (premultiplied, its first row the bottom;
 * `r_texture` made or remade as needed, cleared first): the view as shown, kept by playback's frame cache.
 * `image_to_view` takes the picture's pixels to the view's (y up from its bottom). Leaves the framebuffer, viewport and
 * scissor as they were. */
void camera_image_view(unsigned int texture, int width, int height, const Transform2D &image_to_view, int out_width,
                       int out_height, CameraQuality quality, int lod, unsigned int &r_texture);
/* The bytes a picture from camera_image_view takes, and letting one go. */
inline size_t camera_image_view_bytes(int width, int height) { return size_t(width) * size_t(height) * 4; }
void camera_image_free(unsigned int &r_texture);

/* Test hook: `rgba` (a premultiplied picture `width` by `height`, its first row the picture's bottom) shown as
 * camera_image_draw shows it in an image `out_width` by `out_height` (`image_to_view`: the picture's pixels to the
 * image's), read back into `r_rgba` (premultiplied, first row the bottom). False without OpenGL. */
bool camera_image_shown(const std::vector<uint8_t> &rgba, int width, int height, const Transform2D &image_to_view,
                        int out_width, int out_height, CameraQuality quality, std::vector<uint8_t> &r_rgba);

}  // namespace oanim
