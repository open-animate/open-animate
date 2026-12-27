#pragma once

/* A Draw on iPad stroke as it is drawn, and the "live" messages that show it on the iPad (the messages are
 * oanim.ipad's): made by Open Animate (wm/ipad_link.cc) and by the iPad's own engine (web/engine_web.cc) from the same
 * code, so the page shows the same line whichever made it. Nothing here reads the app around it: the Draw tool comes
 * as a StrokeSetup (io/stroke_json.hh). */

#include <cstdint>
#include <memory>
#include <set>
#include <string>
#include <vector>

#include "core/math.hh"
#include "data/annotations.hh"
#include "data/guide_follow.hh"
#include "data/ink_stroke.hh"
#include "gpu/brush_dabs.hh"

namespace oanim {

struct BrushImage;
struct LineArtRegions;
struct StrokeSetup;
struct VectorDrawing;

/* One of the Pencil's samples: canvas pixels, pressure 0-1, tilt in degrees (across, up), seconds. */
struct IpadSample {
  float x = 0.0f, y = 0.0f;
  float pressure = 1.0f;
  float tilt_x = 0.0f, tilt_y = 0.0f;
  double time = 0.0;
};

/* A stroke being drawn on the iPad. */
struct IpadLive {
  bool active = false;
  uint64_t layer = 0;
  DrawMode mode = DrawMode::Freehand;
  InkStroke ink;
  /* Follow Guides: the samples go through it (off with no guides given). */
  GuideFollow guide;
  /* Canvas pixels to the layer's space, and back. */
  Transform2D to_layer, to_canvas;
  /* Layer units a canvas pixel. */
  float canvas_pixel = 1.0f;
  int shapes_before = 0;
  /* The frame it is drawn on (Document::frame_current). */
  int frame = 0;
  /* On a raster layer: painted on it, or with `raster_erase` taking paint away. */
  bool raster = false, raster_erase = false;
  /* Trim at Line Art: the areas a line is trimmed to, so what will go is drawn faint. Null: none. */
  std::shared_ptr<const LineArtRegions> line_art;
  /* What the iPad has been sent of the line: a solid line's points ([x, y, half width, opacity]), or a brushed
   * line's dabs' vertices per image. */
  std::vector<float> sent_line;
  std::vector<std::vector<BrushVertex>> sent_dabs;
  std::vector<uint64_t> sent_images;
  bool sent_brushed = false;
};

/* Begins `s` as the viewport's press does: the setup's pen, or its eraser end (`eraser`). `to_canvas`: the layer's
 * space to the canvas's pixels; `zoom`: the iPad's screen pixels per canvas pixel, so a pen sized on screen is that
 * size on the iPad. `guides`: with Follow Guides on, those it goes along, in canvas pixels. */
void ipad_live_begin(IpadLive &s, const StrokeSetup &setup, bool eraser, const Transform2D &to_canvas, float zoom,
                     uint64_t layer, int shapes_before, const std::vector<DrawingGuide> &guides = {});
/* Adds samples (those not numbers left out). */
void ipad_live_add(IpadLive &s, const std::vector<IpadSample> &samples);
/* The Pencil lifted: samples still waiting for a guide's way to be picked go in as they were drawn. */
void ipad_live_rest(IpadLive &s);
/* The "live" message showing the stroke as it now stands, what changed since the last ("" with nothing drawn yet):
 * an eraser's size, a brushed line's dabs (pictures `images_sent` lacks with them, then counted in it), or a solid
 * line or fill. `lifted`: as it ends, its end tapered. */
std::string ipad_live_message(IpadLive &s, const StrokeSetup &setup, std::set<uint64_t> &images_sent,
                              bool lifted = false);

/* Numbers as the messages carry them: as many decimals as matter for pixels, and no more. */
void ipad_num(std::string &out, double v, int decimals = 2);
void ipad_color_json(std::string &out, const Color &c);
std::string ipad_base64_text(const unsigned char *data, size_t size);
/* A brushed line's dabs: laid out as the renderer lays a line's, by the Traced engine (layer space, its stamps in
 * pixels of `pixel` layer units); `open_end`: a line still being drawn, its end not tapered yet. False: no brush to
 * stamp with. */
bool ipad_line_dabs(uint64_t layer_id, const VectorDrawing &live, float pixel, BrushDabs &r_dabs,
                    const std::vector<BrushImage> **r_images, int *r_own_colors, uint32_t *r_seed = nullptr,
                    bool open_end = false);
/* The body of a "live" message for a brushed line's dabs: what changed since `sent` (each image's vertices kept up
 * to "keep", then "add"ed), the pictures `images_sent` lacks with them. */
std::string ipad_dabs_json(const BrushDabs &dabs, const std::vector<BrushImage> &images, int own_colors,
                           const Transform2D &to_canvas, std::vector<std::vector<BrushVertex>> *sent,
                           std::vector<uint64_t> *sent_ids, std::set<uint64_t> &images_sent);
/* The body of a "live" message for a solid line through `line` (layer space): [x, y, half width, opacity] in canvas
 * pixels, kept up to "keep" numbers of what was sent. */
std::string ipad_line_json(const std::vector<InkPoint> &line, float half_width, const Transform2D &to_canvas,
                           Color color, std::vector<float> *sent);

}  // namespace oanim
