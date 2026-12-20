#pragma once

#include <array>
#include <cstdint>

/* How the project is shown: settings saved with the file that aren't part of its artwork. */

namespace oanim {

/* Which curve handles the viewport shows (Overlays > Handles). */
/* Shape: every handle of the shapes being worked on (any of whose points is selected), plus the
 * selected points'. */
enum class HandleDisplay { None, Selected, Shape, All };
/* Which bones the viewport shows: none, those of selected bone layers, or every bone layer's. */
enum class ArmatureDisplay { Off, Selected, On };

/* What the viewports draw over the artwork (the overlays): part of the project,
 * saved with it but not of undo; `show` turns them all off
 * at once. */
/* Point Size and Handle Size's range, in pixels. */
constexpr float OVERLAY_SIZE_MIN = 2.0f;
constexpr float OVERLAY_SIZE_MAX = 24.0f;
/* The raster selection's Mask Opacity. */
constexpr float RASTER_MASK_OPACITY_MIN = 0.05f;
constexpr float RASTER_MASK_OPACITY_MAX = 0.9f;

struct ViewportOverlays {
  bool show = true;
  bool grid = false;
  bool cursor = true;
  bool camera_frame = true;
  /* The canvas outside the camera's frame darkened (the passepartout), in Camera View or not, by the camera's
   * Passepartout (Document::camera_passepartout). */
  bool passepartout = true;
  /* It stays with the overlays off too, alone: no frame or name, the picture as it is framed. */
  bool passepartout_kept = false;
  /* The navigation bar down the view's right side: Zoom, Pan, Camera View and its Lock (editors/camera_view.hh). */
  bool navigation_bar = true;
  /* Camera, frame and layer in the top-left corner. */
  bool info = true;
  /* Curve wires and points of the active layer while editing it. */
  bool wireframe = true;
  bool points = true;
  HandleDisplay handles = HandleDisplay::Shape;
  /* How big points and handles' ends are drawn, in screen pixels across (Vertex Size);
   * clicks reach a little past them. */
  float point_size = 6.0f;
  float handle_size = 6.5f;
  /* The active layer's mask layers outlined, dashed and labelled ("inside head"); off, they only
   * show while a mask's symbol or Layers field is under the mouse. */
  bool mask_outlines = true;
  ArmatureDisplay armature = ArmatureDisplay::On;
  /* Relationship Lines: a dashed line from a bone that isn't connected to its parent's tip. */
  bool relationship_lines = true;
  /* Bones drawn where their keys put them, and pale ghosts where bone dynamics have them (the
   * artwork follows the ghosts); off, bones are drawn where dynamics have them. */
  bool physics_ghosts = true;
  /* Bone dynamics run live while a pose changes on a frame (trailing, swinging and settling in
   * real time); off, the bones show the frame's own result. Live in any viewport of the
   * workspace shown runs it. */
  bool live_physics = true;
  /* Bones with a custom shape (a pin) are drawn as it; off, every bone is drawn as a bone. */
  bool bone_shapes = true;
  /* Guides: layers with Show in Renders off (references, Media layers by default). With them and the
   * overlays off, the viewport shows what renders. */
  bool guides = true;
  /* Notes drawn with the Annotate tool (data/annotations.hh); the drawing guides go with `guides`. */
  bool annotations = true;
  /* The raster selection (data/raster_mask.hh): shown at all, and as Marching Ants or as a Mask (what is left out of it
   * tinted, at an opacity), one at a time. */
  bool raster_selection = true;
  bool raster_mask = false;
  std::array<float, 3> raster_mask_color = {1.0f, 0.231f, 0.188f};
  float raster_mask_opacity = 0.35f;

  bool operator==(const ViewportOverlays &) const = default;
};

/* Whether a viewport darkens the canvas outside the camera's frame. `camera_used`: the camera is picked, or the view is
 * in Camera View, where it shows with the overlays off whatever `passepartout_kept` says. */
inline bool passepartout_shown(const ViewportOverlays &ov, bool camera_used)
{
  return ov.passepartout && (ov.show || ov.passepartout_kept || camera_used);
}

/* How Camera detail shows its camera pixels in the view: Fast, zoomed in each
 * pixel a hard square (some a screen pixel wider than others at a zoom between whole steps) and zoomed out read
 * smoothly from the nearest; Default, each screen pixel the average of the camera pixels under it, so zoomed in every
 * one is as wide as the next, its edges blended into one screen pixel, and zoomed out none is skipped; High Quality,
 * zoomed in blended linearly between the pixels' centres, zoomed out averaged from camera pixels twice as fine again. */
enum class CameraQuality : uint8_t { Fast, Default, High };

/* Viewport Shading's modes, one button each: Wireframe, every shown drawing's wires and nothing filled; Solid and
 * Rendered, see ViewportShading. Each viewport has its own (Area::shading). */
enum class ShadingMode : uint8_t { Wireframe, Solid, Rendered };

/* How the viewports draw (Viewport Shading): saved with the project, not part of undo. Its Performance
 * options change how fast, never what. */
struct ViewportShading {
  /* Layer Caching: only the layers that changed, and those depending on them, drawn anew; the rest from images kept
   * of them, and a pan within a margin drawn around the view showing the same image moved. Off, every change draws
   * every layer. */
  bool layer_caching = true;
  /* Frame Cache: playback's, the view as shown at each frame kept, and shown again when everything
   * that frame is drawn from is the same (viewport.cc). A pan or zoom lets them go. */
  bool frame_cache = true;
  /* Shading, the viewport shading buttons: the mode of the viewport last used (the others keep theirs, and
   * while one draws this is its own: viewport_draw), saved with the file. Wireframe: the wires of every shown drawing
   * over the pictures (Media and raster layers), nothing filled and no mask cutting them. Solid: everything drawn as sharp as the zoom shows it, on
   * the GPU, leaving out what only the CPU paints (lines that mix with what is under them, water edges, dual tips:
   * drawn as plain stamps; the line being drawn keeps them); zoomed out past the camera's pixels, at the camera's
   * pixels at High Quality. Rendered: at the camera's pixels (halved as often as stays sharper than the view,
   * zoomed far out), the frame and a margin around it at once, so a zoom or pan shows the same picture bigger or
   * smaller (viewport_canvas_plan), every line painted as it renders; zoomed in past them, each pixel shown as it
   * will render. Overlays stay sharp either way. Renders to files are always as Rendered. */
  ShadingMode mode = ShadingMode::Solid;
  /* The mode it was in before: what Shift Z comes back to from Wireframe, and Z's pie opens on. Not saved. */
  ShadingMode mode_last = ShadingMode::Rendered;
  bool rendered() const { return mode == ShadingMode::Rendered; }
  bool wireframe() const { return mode == ShadingMode::Wireframe; }
  void mode_set(ShadingMode to)
  {
    if (to != mode) {
      mode_last = mode;
      mode = to;
    }
  }
  /* Wireframe: each layer's wires in a colour of its own (Wire Color: Random). */
  bool random_wire_colors = false;
  /* Solid: lines that stay inside the line art still kept inside it (painted on the CPU, plain). */
  bool solid_line_art = true;
  /* How Rendered shows the camera's pixels. */
  CameraQuality camera_quality = CameraQuality::Default;
  /* The renderer: GPU Geometry (the default; being built, in stages) fills big shapes by stencil-then-cover instead of cutting
   * them into triangles on the CPU, keeps masks in the depth buffer (no limit to how deep they nest) and fades a
   * see-through layer as a whole (its lines don't show its fills through them); Classic triangulates every fill,
   * keeps masks in the stencil (four levels deep) and fades each shape on its own. Renders and the viewport alike;
   * the same but where an outline crosses itself (GPU Geometry fills where it winds round), masks nest deeper or a
   * see-through layer's shapes overlap. */
  bool gpu_geometry = true;

  bool operator==(const ViewportShading &) const = default;
};

/* Camera View (editors/camera_view.hh): what a View menu item or shortcut asks of the viewport last used (WindowManager::view_request). */
enum class ViewRequest : uint8_t {
  None,
  /* Camera View on or off (0). */
  CameraView,
  /* Lock Camera to View on or off; on, it goes into Camera View. */
  CameraLock,
  /* The camera placed and zoomed to frame what the view shows (Ctrl Alt 0). */
  AlignCamera,
  /* Home: the view frames the camera. */
  FrameCamera,
  /* Shift Home: the view frames everything drawn and the camera, leaving Camera View. */
  FrameAll,
};

/* Where the viewport looks: the document point at its middle and pixels per document unit (0: not
 * set, so the viewport frames the camera). Saved with the project; moving the view isn't an edit. */
struct ViewportView {
  float center_x = 0.0f;
  float center_y = 0.0f;
  float zoom = 0.0f;
  bool operator==(const ViewportView &) const = default;
};

}  // namespace oanim
