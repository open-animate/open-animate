#include "data/camera.hh"

#include <algorithm>
#include <cmath>

#include "data/document.hh"
#include "data/view_settings.hh"

namespace oanim {

static constexpr float ZOOM_MIN = 1e-3f, ZOOM_MAX = 1e4f;

Layer &document_camera(Document &doc)
{
  Layer &camera = doc.camera;
  camera.id = CAMERA_LAYER_ID;
  camera.name = "Camera";
  camera.type = LayerType::Group;
  camera.scale = {1.0f, 1.0f};
  camera.opacity = 1.0f;
  camera.visible = true;
  const auto it = std::find_if(camera.custom_channels.begin(), camera.custom_channels.end(),
                               [](const CustomChannel &c) { return c.path == "zoom"; });
  if (it == camera.custom_channels.end()) {
    /* A pose, not a setting: auto-keying keys it, as it does the position and roll. */
    CustomChannel zoom;
    zoom.path = "zoom";
    zoom.keys = Channel<float>();
    camera.custom_channels.push_back(std::move(zoom));
  }
  return camera;
}

static const CustomChannel *zoom_channel(const Document &doc)
{
  for (const CustomChannel &c : doc.camera.custom_channels) {
    if (c.path == "zoom") {
      return &c;
    }
  }
  return nullptr;
}

float camera_zoom(const Document &doc)
{
  const CustomChannel *c = zoom_channel(doc);
  return c ? std::clamp(std::exp2(c->value), ZOOM_MIN, ZOOM_MAX) : 1.0f;
}

void camera_set_zoom(Document &doc, float zoom)
{
  Layer &camera = document_camera(doc);
  for (CustomChannel &c : camera.custom_channels) {
    if (c.path == "zoom") {
      c.value = std::log2(std::clamp(zoom, ZOOM_MIN, ZOOM_MAX));
    }
  }
}

float2 camera_half_size(const Document &doc)
{
  const float aspect = float(doc.width) / float(std::max(doc.height, 1));
  return float2(aspect, 1.0f) / camera_zoom(doc);
}

Transform2D camera_to_frame(const Document &doc)
{
  const float zoom = camera_zoom(doc);
  return Transform2D::scaling({zoom, zoom}) * Transform2D::rotate(-doc.camera.rotation * PI / 180.0f) *
         Transform2D::translate(-doc.camera.position);
}

void camera_frame_corners(const Document &doc, float2 r_corners[4])
{
  const Transform2D to_document = camera_to_frame(doc).inverted();
  const float aspect = float(doc.width) / float(std::max(doc.height, 1));
  const float2 corners[4] = {{-aspect, -1.0f}, {aspect, -1.0f}, {aspect, 1.0f}, {-aspect, 1.0f}};
  for (int i = 0; i < 4; i++) {
    r_corners[i] = to_document.apply(corners[i]);
  }
}

/* How much smaller than the camera's pixels a view in Solid must show them before it is drawn as Camera detail: a zoom
 * step (2^(1/8)), so a view at 100%, or a step from it, stays the view's own pixels. */
static constexpr float DYNAMIC_ZOOMED_OUT = 1.0905077f;

static float camera_density(const Document &doc)
{
  return float(doc.height) / std::max(2.0f * camera_half_size(doc).y, 1e-12f);
}

bool camera_detail_shown(const Document &doc, const ViewportShading &shading, const Transform2D &document_to_pixels,
                         CameraQuality *r_quality)
{
  const float view_density = std::hypot(document_to_pixels.a, document_to_pixels.b);
  *r_quality = shading.camera_quality;
  if (!(view_density > 0.0f)) {
    return false;
  }
  if (shading.rendered()) {
    return true;
  }
  if (view_density * DYNAMIC_ZOOMED_OUT < camera_density(doc)) {
    *r_quality = CameraQuality::High;
    return true;
  }
  return false;
}

bool camera_detail_level(const Document &doc, const ViewportShading &shading, const Transform2D &document_to_pixels,
                         int *r_level)
{
  const float density = camera_density(doc);
  const float view_density = std::hypot(document_to_pixels.a, document_to_pixels.b);
  CameraQuality quality = CameraQuality::Default;
  if (!camera_detail_shown(doc, shading, document_to_pixels, &quality)) {
    return false;
  }
  const float sharper = quality == CameraQuality::High ? 2.0f : 1.0f;
  int level = 0;
  while (level < 24 && density / float(1 << (level + 1)) >= view_density * sharper * 0.9999f) {
    level++;
  }
  *r_level = level;
  return true;
}

Transform2D camera_detail_grid(const Document &doc, const Transform2D &document_to_pixels, int level)
{
  const float view_density = std::hypot(document_to_pixels.a, document_to_pixels.b);
  const float s = camera_density(doc) / float(1 << level) / view_density;
  Transform2D grid{document_to_pixels.a * s, document_to_pixels.b * s, document_to_pixels.c * s,
                   document_to_pixels.d * s, 0.0f, 0.0f};
  float2 frame[4];
  camera_frame_corners(doc, frame);
  const float2 corner = grid.apply(frame[0]);
  grid.tx = -corner.x;
  grid.ty = -corner.y;
  return grid;
}

}  // namespace oanim
