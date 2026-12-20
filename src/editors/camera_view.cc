#include "editors/camera_view.hh"

#include <algorithm>
#include <cmath>

#include "data/camera.hh"
#include "data/document.hh"
#include "editors/editors.hh"

namespace oanim {

float camera_fit_zoom(const Document &doc, float2 size)
{
  const float2 half = camera_half_size(doc);
  const float roll = doc.camera.rotation * PI / 180.0f;
  const float c = std::fabs(std::cos(roll)), s = std::fabs(std::sin(roll));
  const float hx = half.x * c + half.y * s, hy = half.x * s + half.y * c;
  return std::clamp(std::min(size.x / (2.0f * hx * 1.15f), size.y / (2.0f * hy * 1.15f)), VIEW_ZOOM_MIN, VIEW_ZOOM_MAX);
}

ViewPlace camera_view_fit(const Document &doc, float2 size)
{
  return {doc.camera.position, camera_fit_zoom(doc, size)};
}

ViewPlace area_view_target(const Area &area, const Document &doc, float2 size)
{
  if (area.camera_view) {
    return camera_view_fit(doc, size);
  }
  return {{area.view_center_x, area.view_center_y}, area.view_zoom};
}

bool area_view_gliding(const Area &area, double now)
{
  return area.glide_start >= 0.0 && now - area.glide_start < VIEW_GLIDE_SECONDS && area.glide_zoom > 0.0f;
}

ViewPlace area_view_shown(Area &area, const Document &doc, float2 size, double now)
{
  const ViewPlace to = area_view_target(area, doc, size);
  if (!area_view_gliding(area, now) || to.zoom <= 0.0f) {
    area.glide_start = -1.0;
    return to;
  }
  /* Eased in and out (a cubic); the zoom in steady ratios, so a big change of zoom doesn't lurch at one end. */
  const float t = float(std::clamp((now - area.glide_start) / VIEW_GLIDE_SECONDS, 0.0, 1.0));
  const float e = t < 0.5f ? 4.0f * t * t * t : 1.0f - std::pow(-2.0f * t + 2.0f, 3.0f) * 0.5f;
  const float2 from(area.glide_x, area.glide_y);
  return {from + (to.center - from) * e, area.glide_zoom * std::pow(to.zoom / area.glide_zoom, e)};
}

/* Starts a glide from what the area shows now: called before its view changes. */
static void glide_begin(Area &area, const Document &doc, float2 size, double now)
{
  const ViewPlace shown = area_view_shown(area, doc, size, now);
  area.glide_x = shown.center.x;
  area.glide_y = shown.center.y;
  area.glide_zoom = shown.zoom;
  area.glide_start = now;
}

void camera_align_to_view(Document &doc, float2 size, ViewPlace view)
{
  const float fit = camera_fit_zoom(doc, size);
  document_camera(doc).position = view.center;
  if (fit > 0.0f && view.zoom > 0.0f) {
    camera_set_zoom(doc, camera_zoom(doc) * view.zoom / fit);
  }
}

const char *area_view_request(Area &area, Document &doc, float2 size, ViewRequest request, double now,
                              const float2 *content)
{
  switch (request) {
    case ViewRequest::None:
      return nullptr;
    case ViewRequest::CameraView:
      /* Off, the view goes back to the free view it had (kept in view_*, untouched while in Camera View). */
      glide_begin(area, doc, size, now);
      area.camera_view = !area.camera_view;
      area.camera_lock = false;
      return nullptr;
    case ViewRequest::CameraLock:
      if (!area.camera_lock && !area.camera_view) {
        glide_begin(area, doc, size, now);
        area.camera_view = true;
      }
      area.camera_lock = !area.camera_lock;
      return nullptr;
    case ViewRequest::AlignCamera:
      camera_align_to_view(doc, size, area_view_shown(area, doc, size, now));
      return "Align Camera to View";
    case ViewRequest::FrameCamera: {
      glide_begin(area, doc, size, now);
      if (!area.camera_view) {
        const ViewPlace fit = camera_view_fit(doc, size);
        area.view_center_x = fit.center.x;
        area.view_center_y = fit.center.y;
        area.view_zoom = fit.zoom;
        /* Framed, it keeps the camera framed as the area changes size, as when a file opens. */
        area.view_navigated = false;
        area.view_fit_width = size.x;
        area.view_fit_height = size.y;
      }
      return nullptr;
    }
    case ViewRequest::FrameAll: {
      glide_begin(area, doc, size, now);
      float2 corners[4];
      camera_frame_corners(doc, corners);
      float2 lo = corners[0], hi = corners[0];
      const auto take = [&](float2 a, float2 b) {
        lo = {std::min(lo.x, a.x), std::min(lo.y, a.y)};
        hi = {std::max(hi.x, b.x), std::max(hi.y, b.y)};
      };
      for (const float2 &c : corners) {
        take(c, c);
      }
      if (content && content[0].x <= content[1].x && content[0].y <= content[1].y) {
        take(content[0], content[1]);
      }
      const float2 extent(std::max(hi.x - lo.x, 1e-6f), std::max(hi.y - lo.y, 1e-6f));
      area.camera_view = false;
      area.camera_lock = false;
      area.view_center_x = (lo.x + hi.x) * 0.5f;
      area.view_center_y = (lo.y + hi.y) * 0.5f;
      area.view_zoom = std::clamp(0.92f * std::min(size.x / extent.x, size.y / extent.y), VIEW_ZOOM_MIN, VIEW_ZOOM_MAX);
      area.view_navigated = true;
      return nullptr;
    }
  }
  return nullptr;
}

ViewPlace area_view_wheel(ViewPlace shown, float2 at, float factor)
{
  ViewPlace to = shown;
  to.zoom = std::clamp(shown.zoom * factor, VIEW_ZOOM_MIN, VIEW_ZOOM_MAX);
  to.center = at - (at - shown.center) * (shown.zoom / to.zoom);
  return to;
}

bool area_view_navigate(Area &area, Document &doc, float2 size, ViewPlace from, ViewPlace to)
{
  area.glide_start = -1.0;
  to.zoom = std::clamp(to.zoom, VIEW_ZOOM_MIN, VIEW_ZOOM_MAX);
  if (area.camera_view && area.camera_lock) {
    /* Lock Camera to View: the camera goes where the view would. */
    Layer &camera = document_camera(doc);
    camera.position = to.center;
    if (from.zoom > 0.0f) {
      camera_set_zoom(doc, camera_zoom(doc) * to.zoom / from.zoom);
    }
    (void)size;
    return true;
  }
  /* Moved with the lock off: Camera View turns off, the view staying where it went. */
  area.camera_view = false;
  area.camera_lock = false;
  area.view_center_x = to.center.x;
  area.view_center_y = to.center.y;
  area.view_zoom = to.zoom;
  area.view_navigated = true;
  return false;
}

}  // namespace oanim
