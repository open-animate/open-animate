#include "data/camera_canvas.hh"

#include <algorithm>
#include <cfloat>
#include <cmath>
#include <cstring>

#include "data/camera.hh"
#include "data/document.hh"
#include "data/view_settings.hh"

namespace oanim {

/* Camera detail's canvas image: at most this many pixels (4096 by 4096), and this many a side. */
static constexpr double CANVAS_MOST_PIXELS = 4096.0 * 4096.0;
static constexpr int CANVAS_MOST_SIDE = 8192;

/* Camera detail for this document's own shading (data/camera.hh: camera_detail_shown, camera_detail_level and
 * camera_detail_grid, which the iPad's engine shares). */
static bool camera_shown(const Document &doc, const Transform2D &document_to_pixels, CameraQuality *r_quality)
{
  return camera_detail_shown(doc, doc.shading, document_to_pixels, r_quality);
}

CameraQuality viewport_camera_quality(const Document &doc, const Transform2D &document_to_pixels)
{
  CameraQuality quality = doc.shading.camera_quality;
  camera_shown(doc, document_to_pixels, &quality);
  return quality;
}

static bool camera_level(const Document &doc, const Transform2D &document_to_pixels, int *r_level)
{
  return camera_detail_level(doc, doc.shading, document_to_pixels, r_level);
}

static Transform2D camera_grid_at(const Document &doc, const Transform2D &document_to_pixels, int level)
{
  return camera_detail_grid(doc, document_to_pixels, level);
}

/* Camera detail's grid for a view (camera_level, camera_grid_at). False in Dynamic. */
static bool camera_grid(const Document &doc, const Transform2D &document_to_pixels, Transform2D *r_document_to_grid,
                        int *r_level)
{
  if (!camera_level(doc, document_to_pixels, r_level)) {
    return false;
  }
  *r_document_to_grid = camera_grid_at(doc, document_to_pixels, *r_level);
  return true;
}

/* How far past the boundary between two levels a view may zoom before its canvas leaves the level it was at, either
 * way: a zoom back and forth over a boundary otherwise made a new canvas at every rest. */
static constexpr float CANVAS_LEVEL_SNAP = 1.2f;

/* Whether a view at camera_level's `level` may keep a canvas at `kept`, the level next to it, as within
 * CANVAS_LEVEL_SNAP of the boundary between them: a finer one while the view's level is no more than that past what it
 * needs, a coarser one (with High Quality's, twice as sharp as the view) while it is no more than that short of it. */
static bool camera_level_kept(const Document &doc, const Transform2D &document_to_pixels, int level, int kept)
{
  if (std::abs(kept - level) != 1 || kept < 0) {
    return false;
  }
  const float camera_density = float(doc.height) / std::max(2.0f * camera_half_size(doc).y, 1e-12f);
  const float view_density = std::hypot(document_to_pixels.a, document_to_pixels.b);
  CameraQuality quality = CameraQuality::Default;
  camera_shown(doc, document_to_pixels, &quality);
  const float needed = view_density * (quality == CameraQuality::High ? 2.0f : 1.0f);
  if (kept < level) {
    return camera_density / float(1 << level) < needed * CANVAS_LEVEL_SNAP;
  }
  return quality == CameraQuality::High && camera_density / float(1 << kept) * CANVAS_LEVEL_SNAP >= needed;
}

/* Whole grid pixels: [x0, x1) by [y0, y1). */
struct GridRect {
  int x0 = 0, y0 = 0, x1 = 0, y1 = 0;
  int width() const { return x1 - x0; }
  int height() const { return y1 - y0; }
  GridRect joined(const GridRect &o) const
  {
    return {std::min(x0, o.x0), std::min(y0, o.y0), std::max(x1, o.x1), std::max(y1, o.y1)};
  }
  GridRect met(const GridRect &o) const
  {
    return {std::max(x0, o.x0), std::max(y0, o.y0), std::min(x1, o.x1), std::min(y1, o.y1)};
  }
  bool empty() const { return x0 >= x1 || y0 >= y1; }
  /* Out to whole steps of `step` pixels (on the grid, so each halving's pixels are the next level's). */
  GridRect stepped(int step) const
  {
    const auto down = [step](int v) { return v >= 0 ? v / step * step : -((-v + step - 1) / step * step); };
    return {down(x0), down(y0), -down(-x1), -down(-y1)};
  }
};

/* The most halved copies a camera canvas keeps (its chain of halvings, a mip chain read while the view is zoomed out
 * past the canvas's own level, the canvas held to the zoom's rest). A canvas is made in whole steps of
 * 1 << CANVAS_HALVINGS pixels (GridRect::stepped), so each halving's pixels are the next level's; viewport_canvas_plan
 * looks this many levels coarser than the view at most; canvas_halvings gives how many times a canvas halves exactly,
 * up to it (viewport_canvas_lod, and the viewport's copies of the canvas picture).
 *
 * Why 6. A wheel turned on and on holds the canvas to the rest however far it goes, so the view may reach its least
 * zoom (VIEW_ZOOM_MIN, 1e-3 pixels a unit: some 19 levels below a 1080-line camera's own pixels) on one canvas. No
 * chain follows that, nor needs to: once the canvas shows a few dozen screen pixels across, no line in it is fine
 * enough to shimmer when its last copy is sampled more sparsely. The canvases in use are the camera frame and a quarter round
 * it at the view's level (2880 x 1620 for a 1920 x 1080 camera at its own pixels, half that a level out) up to
 * CANVAS_MOST_SIDE: six halvings take the common 2880 one down to 45 pixels and even the biggest (8192) to 128. Each
 * halving more doubles the step every canvas is rounded out to: measured over random grid places, the 2880 x 1620
 * canvas grows 3.1 % with 5 halvings, 6.2 % with 6, 12.3 % with 7 and 27 % with 8 (a 1440 x 810 one 6.0, 13.0, 26.6,
 * 54.3 %), memory every image the renderer keeps at the canvas's size pays; 6 is the most that keeps that to about a
 * sixteenth for the canvases most often drawn. */
static constexpr int CANVAS_HALVINGS = 6;
int canvas_halvings(int width, int height)
{
  int n = 0;
  while (n < CANVAS_HALVINGS && width % (2 << n) == 0 && height % (2 << n) == 0) {
    n++;
  }
  return n;
}

/* The grid pixels `n` document places fall in, `spare` more each side. */
static GridRect grid_bounds(const Transform2D &document_to_grid, const float2 *places, int n, int spare)
{
  float2 lo(FLT_MAX, FLT_MAX), hi(-FLT_MAX, -FLT_MAX);
  for (int i = 0; i < n; i++) {
    const float2 p = document_to_grid.apply(places[i]);
    lo = {std::min(lo.x, p.x), std::min(lo.y, p.y)};
    hi = {std::max(hi.x, p.x), std::max(hi.y, p.y)};
  }
  return {int(std::floor(lo.x)) - spare, int(std::floor(lo.y)) - spare, int(std::ceil(hi.x)) + spare,
          int(std::ceil(hi.y)) + spare};
}

/* The view's corners in the document, grown around its middle by `grow`. */
static void view_corners(int width_px, int height_px, const Transform2D &document_to_pixels, float grow,
                         float2 r_corners[4])
{
  const Transform2D to_document = document_to_pixels.inverted();
  const float2 mid(width_px * 0.5f, height_px * 0.5f);
  const float2 corners[4] = {{0.0f, 0.0f}, {float(width_px), 0.0f}, {0.0f, float(height_px)},
                             {float(width_px), float(height_px)}};
  for (int i = 0; i < 4; i++) {
    r_corners[i] = to_document.apply(mid + (corners[i] - mid) * grow);
  }
}

bool viewport_detail_image(const Document &doc, int width_px, int height_px, const Transform2D &document_to_pixels,
                           int *r_width, int *r_height, Transform2D *r_document_to_image, int *r_level)
{
  *r_width = width_px;
  *r_height = height_px;
  *r_document_to_image = document_to_pixels;
  Transform2D grid;
  int level = 0;
  if (r_level) {
    *r_level = 0;
  }
  if (!camera_grid(doc, document_to_pixels, &grid, &level)) {
    return false;
  }
  float2 view[4];
  view_corners(width_px, height_px, document_to_pixels, 1.0f, view);
  const GridRect r = grid_bounds(grid, view, 4, 1);
  *r_width = r.width();
  *r_height = r.height();
  *r_document_to_image = Transform2D::translate({float(-r.x0), float(-r.y0)}) * grid;
  if (r_level) {
    *r_level = level;
  }
  return true;
}

/* Content's corners: lo, hi given, the other two. */
static void content_corners(const float2 *content, float2 r_corners[4])
{
  r_corners[0] = content[0];
  r_corners[1] = content[1];
  r_corners[2] = float2(content[0].x, content[1].y);
  r_corners[3] = float2(content[1].x, content[0].y);
}

/* Canvas pixels to spare round what is drawn (a line's last antialiased pixel, a stamp drawn at least a pixel wide). */
static constexpr int CANVAS_CONTENT_SPARE = 4;

CanvasPlan viewport_canvas_plan(const Document &doc, int width_px, int height_px, const Transform2D &document_to_pixels,
                                const CanvasPlan &last, const float2 *content, int coarser)
{
  Transform2D grid;
  int level = 0;
  if (!camera_grid(doc, document_to_pixels, &grid, &level)) {
    return {false, 0, width_px, height_px, document_to_pixels};
  }
  if (coarser > 0) {
    level += coarser;
    grid = camera_grid_at(doc, document_to_pixels, level);
  }
  float2 view_places[4];
  view_corners(width_px, height_px, document_to_pixels, 1.0f, view_places);
  float2 drawn[4];
  if (content) {
    content_corners(content, drawn);
  }
  /* What the view can show, on the grid at `at` (`g`): all of it, or only where something is drawn. */
  const auto needed = [&](const Transform2D &g) {
    const GridRect view = grid_bounds(g, view_places, 4, 1);
    if (!content) {
      return view;
    }
    if (content[0].x > content[1].x || content[0].y > content[1].y) {
      return GridRect();
    }
    return view.met(grid_bounds(g, drawn, 4, CANVAS_CONTENT_SPARE));
  };
  const auto same = [](float a, float b) { return std::abs(a - b) <= 1e-5f * std::max(std::abs(a), std::abs(b)); };
  /* The plan before as grid pixels at its level, where the grid is still the one it was made on (turned and scaled
   * the same, moved by whole pixels): empty otherwise. */
  const auto last_on_grid = [&](const Transform2D &at) {
    if (!last.camera || !same(last.document_to_image.a, at.a) || !same(last.document_to_image.b, at.b) ||
        !same(last.document_to_image.c, at.c) || !same(last.document_to_image.d, at.d))
    {
      return GridRect();
    }
    /* Where the grid's 0, 0 is in its image: whole pixels if the grid hasn't moved (nor the camera). */
    const float2 origin = last.document_to_image.apply(at.inverted().apply({0.0f, 0.0f}));
    const float ox = std::round(origin.x), oy = std::round(origin.y);
    if (std::abs(origin.x - ox) >= 1e-2f || std::abs(origin.y - oy) >= 1e-2f) {
      return GridRect();
    }
    return GridRect{-int(ox), -int(oy), last.width - int(ox), last.height - int(oy)};
  };
  const auto fits = [](const GridRect &r) {
    return r.width() <= CANVAS_MOST_SIDE && r.height() <= CANVAS_MOST_SIDE &&
           double(r.width()) * double(r.height()) <= CANVAS_MOST_PIXELS;
  };
  /* A new canvas smaller than the last (at its level a step of its halvings each way, at another level holding at
   * least half its pixels, a stand-in a quarter: the view between two levels makes its size vary twice over) keeps its
   * size, grown at the far sides: as the camera moves, its frame's margin lands a
   * pixel wider or narrower each step, and every image the renderer keeps at the canvas's size was made again for it
   * (3812 then 3811 pixels wide, 0.2 to 0.7 seconds a step with the driver moving images out of video memory to make
   * room); a zoom out a level, or the stand-in drawn ahead at each new level, made them all again (30 to 60 ms). */
  const auto kept_size = [&](GridRect r, int at_level) {
    const int slack = 1 << CANVAS_HALVINGS;
    const bool close_by = last.level == at_level ?
                              r.width() + slack >= last.width && r.height() + slack >= last.height :
                                                   (coarser > 0 ? 4.0 : 2.0) * double(r.width()) * double(r.height()) >=
                                                       double(last.width) * double(last.height);
    if (last.camera && r.width() <= last.width && r.height() <= last.height && close_by) {
      r.x1 = r.x0 + last.width;
      r.y1 = r.y0 + last.height;
    }
    return r;
  };
  /* The plan before at the level next to the view's, near the boundary between them (camera_level_kept): shown again
   * while it covers what the view can show, so a zoom back and forth over a boundary draws nothing anew. (Never a new
   * canvas at that level: a finer one zoomed out covers more of the document, up to 1.44 times its pixels.) */
  if (coarser == 0 && last.camera && last.level != level && (!content || last.with_content) &&
      camera_level_kept(doc, document_to_pixels, level, last.level))
  {
    const Transform2D grid_kept = camera_grid_at(doc, document_to_pixels, last.level);
    const GridRect was = last_on_grid(grid_kept);
    const GridRect view = needed(grid_kept);
    if (!was.empty() && (view.empty() || (view.x0 >= was.x0 && view.y0 >= was.y0 && view.x1 <= was.x1 &&
                                          view.y1 <= was.y1)))
    {
      return last;
    }
  }
  /* The camera frame and a quarter of it each side. */
  float2 frame[4];
  camera_frame_corners(doc, frame);
  const float2 middle = (frame[0] + frame[1] + frame[2] + frame[3]) * 0.25f;
  for (float2 &p : frame) {
    p = middle + (p - middle) * 1.5f;
  }
  /* A stand-in (`coarser`) holds what the view shows that many levels further out, and the quarter round it: about
   * one view's worth of its pixels. Only the view's own margin, it covered no more than the canvas it stood in for
   * where everything is drawn isn't known (a media or raster layer), so a zoom out went past it at once. */
  float2 margin_places[4];
  view_corners(width_px, height_px, document_to_pixels, 1.5f * float(1 << std::max(coarser, 0)), margin_places);
  /* At the view's level, or where even the view alone is more than a canvas may be (High Quality's level, twice as
   * sharp as the view, zoomed out to near the next level: some 20 million pixels for one view, each zoom step out made
   * again, 0.4 to 1.7 seconds), the next level up, still as sharp as the view. */
  for (int at_level = level;; at_level++) {
    const Transform2D grid_here = at_level == level ? grid : camera_grid_at(doc, document_to_pixels, at_level);
    const bool last_level = at_level >= level + CANVAS_HALVINGS;
    /* The plan before, on this grid at this level and covering what the view can show: shown again as it is. One
     * finer than the view (made before a zoom out) is made again at the view's level: the camera zoomed in, a canvas
     * at the finest level that fits was some 15 million pixels a view whatever the view's zoom, four views filling an
     * 8 GB card with their pictures, and every frame took 7 to 10 seconds. */
    if (last.camera && (!content || last.with_content) && last.level == at_level) {
      const GridRect was = last_on_grid(grid_here);
      const GridRect view = needed(grid_here);
      if (!was.empty() && (view.empty() || (view.x0 >= was.x0 && view.y0 >= was.y0 && view.x1 <= was.x1 &&
                                            view.y1 <= was.y1)))
      {
        return last;
      }
    }
    /* With everything drawn known: that and the frame's margin at this level (the detail the view shows, no finer), in
     * whole steps of its halvings, so a pan anywhere over it, or a zoom within the level, draws nothing anew. */
    if (content) {
      GridRect r = grid_bounds(grid_here, frame, 4, 0);
      if (content[0].x <= content[1].x && content[0].y <= content[1].y) {
        r = r.joined(grid_bounds(grid_here, drawn, 4, CANVAS_CONTENT_SPARE));
      }
      /* And all the last canvas held at this level: as a drawing moves (playing, scrubbing), what is drawn is only
       * where this frame has it, so the canvas grows to hold where it has been instead of being made at a new size,
       * every picture the renderer keeps made again, at nearly every frame. */
      if (last.with_content && last.level == at_level) {
        const GridRect was = last_on_grid(grid_here);
        if (!was.empty()) {
          r = r.joined(was);
        }
      }
      r = kept_size(r.stepped(1 << CANVAS_HALVINGS), at_level);
      if (fits(r)) {
        return {true, at_level, r.width(), r.height(),
                Transform2D::translate({float(-r.x0), float(-r.y0)}) * grid_here, true};
      }
    }
    /* Otherwise the frame's margin and the view and a quarter of it each side (so a view past the frame's margin can
     * pan on away from it without drawing anew each step); or the view and its quarter alone; or the view alone. */
    const GridRect view = grid_bounds(grid_here, view_places, 4, 1);
    const GridRect view_margin = grid_bounds(grid_here, margin_places, 4, 1);
    GridRect r = grid_bounds(grid_here, frame, 4, 0).joined(view_margin);
    if (!fits(r)) {
      r = view_margin;
      if (!fits(r)) {
        r = view;
      }
    }
    if (fits(r) || last_level) {
      if (fits(kept_size(r, at_level))) {
        r = kept_size(r, at_level);
      }
      return {true, at_level, r.width(), r.height(), Transform2D::translate({float(-r.x0), float(-r.y0)}) * grid_here,
              content != nullptr};
    }
  }
}

int viewport_canvas_lod(const Document &doc, const Transform2D &document_to_pixels, const CanvasPlan &plan)
{
  int level = 0;
  if (!plan.camera || !camera_level(doc, document_to_pixels, &level)) {
    return 0;
  }
  return std::clamp(level - plan.level, 0, canvas_halvings(plan.width, plan.height));
}

bool viewport_canvas_covers_view(const CanvasPlan &plan, int width_px, int height_px,
                                 const Transform2D &document_to_pixels, const float2 *content)
{
  /* What the view shows in the picture's pixels, and of that only where something is drawn when that is known
   * (elsewhere there is nothing to show). */
  const Transform2D view_to_image = plan.document_to_image * document_to_pixels.inverted();
  float2 lo(FLT_MAX, FLT_MAX), hi(-FLT_MAX, -FLT_MAX);
  for (const float2 corner : {float2(0.0f, 0.0f), float2(float(width_px), 0.0f), float2(0.0f, float(height_px)),
                              float2(float(width_px), float(height_px))})
  {
    const float2 p = view_to_image.apply(corner);
    lo = float2(std::min(lo.x, p.x), std::min(lo.y, p.y));
    hi = float2(std::max(hi.x, p.x), std::max(hi.y, p.y));
  }
  if (content) {
    if (content[0].x > content[1].x || content[0].y > content[1].y) {
      return true;
    }
    float2 drawn[4];
    content_corners(content, drawn);
    float2 dlo(FLT_MAX, FLT_MAX), dhi(-FLT_MAX, -FLT_MAX);
    for (const float2 corner : drawn) {
      const float2 p = plan.document_to_image.apply(corner);
      dlo = float2(std::min(dlo.x, p.x), std::min(dlo.y, p.y));
      dhi = float2(std::max(dhi.x, p.x), std::max(dhi.y, p.y));
    }
    const float spare = float(CANVAS_CONTENT_SPARE);
    lo = float2(std::max(lo.x, dlo.x - spare), std::max(lo.y, dlo.y - spare));
    hi = float2(std::min(hi.x, dhi.x + spare), std::min(hi.y, dhi.y + spare));
    if (lo.x >= hi.x || lo.y >= hi.y) {
      return true;
    }
  }
  return lo.x >= -0.5f && lo.y >= -0.5f && hi.x <= float(plan.width) + 0.5f && hi.y <= float(plan.height) + 0.5f;
}

bool viewport_canvas_plan_same(const CanvasPlan &a, const CanvasPlan &b)
{
  return a.camera == b.camera && a.level == b.level && a.width == b.width && a.height == b.height &&
         a.with_content == b.with_content &&
         std::memcmp(&a.document_to_image, &b.document_to_image, sizeof(Transform2D)) == 0;
}

}  // namespace oanim
