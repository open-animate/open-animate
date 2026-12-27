#include "web/ipad_live.hh"

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <cstring>

#include <miniz.h>

#include "assets/brushes.hh"
#include "data/vector.hh"
#include "gpu/line_art_trim.hh"
#include "gpu/traced_line.hh"
#include "gpu/traced_stroke.hh"
#include "io/stroke_json.hh"

namespace oanim {

/* Numbers as the messages carry them: as many decimals as matter for pixels, and no more. */
void ipad_num(std::string &out, double v, int decimals)
{
  if (!std::isfinite(v)) {
    v = 0.0;
  }
  char text[40];
  std::snprintf(text, sizeof(text), "%.*f", decimals, v);
  /* "1.50" -> "1.5", "2.00" -> "2". */
  char *end = text + std::strlen(text);
  if (std::strchr(text, '.')) {
    while (end > text && end[-1] == '0') {
      *--end = '\0';
    }
    if (end > text && end[-1] == '.') {
      *--end = '\0';
    }
  }
  if (std::strcmp(text, "-0") == 0) {
    out += '0';
    return;
  }
  out += text;
}

void ipad_color_json(std::string &out, const Color &c)
{
  out += '[';
  ipad_num(out, c.r, 3);
  out += ',';
  ipad_num(out, c.g, 3);
  out += ',';
  ipad_num(out, c.b, 3);
  out += ',';
  ipad_num(out, c.a, 3);
  out += ']';
}

std::string ipad_base64_text(const unsigned char *data, size_t size)
{
  static const char table[] = "ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789+/";
  std::string out;
  out.reserve((size + 2) / 3 * 4);
  for (size_t i = 0; i < size; i += 3) {
    const uint32_t n = (uint32_t(data[i]) << 16) | (i + 1 < size ? uint32_t(data[i + 1]) << 8 : 0) |
                       (i + 2 < size ? uint32_t(data[i + 2]) : 0);
    out += table[(n >> 18) & 63];
    out += table[(n >> 12) & 63];
    out += i + 1 < size ? table[(n >> 6) & 63] : '=';
    out += i + 2 < size ? table[n & 63] : '=';
  }
  return out;
}

static bool same_vertex(const BrushVertex &a, const BrushVertex &b)
{
  return a.x == b.x && a.y == b.y && a.u == b.u && a.v == b.v && a.r == b.r && a.g == b.g && a.b == b.b && a.a == b.a;
}

/* An image as a PNG (straight alpha: the page premultiplies it as it loads it), base64. */
static std::string image_png(const BrushImage &image)
{
  std::vector<uint8_t> straight(image.rgba.size());
  for (size_t i = 0; i + 3 < image.rgba.size(); i += 4) {
    const uint8_t a = image.rgba[i + 3];
    for (int k = 0; k < 3; k++) {
      straight[i + k] = a > 0 ? uint8_t(std::min(255, int(image.rgba[i + k]) * 255 / a)) : 0;
    }
    straight[i + 3] = a;
  }
  size_t size = 0;
  void *png = tdefl_write_image_to_png_file_in_memory_ex(straight.data(), image.width, image.height, 4, &size,
                                                         MZ_DEFAULT_LEVEL, MZ_FALSE);
  if (!png) {
    return {};
  }
  const std::string out = ipad_base64_text(static_cast<const unsigned char *>(png), size);
  mz_free(png);
  return out;
}

bool ipad_line_dabs(uint64_t layer_id, const VectorDrawing &live, float pixel, BrushDabs &r_dabs,
                    const std::vector<BrushImage> **r_images, int *r_own_colors, uint32_t *r_seed, bool open_end)
{
  const Shape &shape = live.shapes.back();
  const Brush *brush = brush_find(shape.style.brush.name);
  if (!brush) {
    return false;
  }
  const std::vector<BrushImage> &images = brush_tip_images(*brush, shape.style.brush);
  if (images.empty()) {
    return false;
  }
  const uint32_t seed = traced_line_seed(shape, layer_id, int(live.shapes.size()) - 1);
  if (!traced_line_dabs(live, shape, nullptr, nullptr, shape.style.brush, shape.style.line, shape.style.sub, pixel, seed,
                        open_end, r_dabs))
  {
    return false;
  }
  if (r_seed) {
    *r_seed = seed;
  }
  *r_images = &images;
  *r_own_colors = brush_tip_colors(shape.style.brush, brush_tip_is_color(*brush, shape.style.brush));
  return true;
}

std::string ipad_dabs_json(const BrushDabs &dabs, const std::vector<BrushImage> &images, int own_colors,
                           const Transform2D &to_canvas, std::vector<std::vector<BrushVertex>> *sent,
                           std::vector<uint64_t> *sent_ids, std::set<uint64_t> &images_sent)
{
  std::string out = "\"kind\":\"dabs\",\"own\":";
  /* The page draws a tip in its own colours or the line's (Multiply and Screen as the line's). */
  out += own_colors == 1 ? "true" : "false";
  /* The ids changed (another brush): everything goes again. */
  std::vector<uint64_t> ids;
  for (size_t i = 0; i < dabs.per_image.size(); i++) {
    ids.push_back(i < images.size() ? images[i].id : 0);
  }
  if (sent && *sent_ids != ids) {
    sent->clear();
    *sent_ids = ids;
  }
  std::string pictures;
  out += ",\"images\":[";
  for (size_t i = 0; i < dabs.per_image.size(); i++) {
    std::vector<BrushVertex> now;
    for (const BrushVertex &v : dabs.per_image[i]) {
      const float2 p = to_canvas.apply({v.x, v.y});
      now.push_back({p.x, p.y, v.u, v.v, v.r, v.g, v.b, v.a});
    }
    size_t keep = 0;
    if (sent) {
      if (sent->size() <= i) {
        sent->resize(i + 1);
      }
      const std::vector<BrushVertex> &before = (*sent)[i];
      while (keep < before.size() && keep < now.size() && same_vertex(before[keep], now[keep])) {
        keep++;
      }
      /* Whole dabs only (two triangles each). */
      keep -= keep % 6;
    }
    if (i > 0) {
      out += ',';
    }
    const uint64_t id = ids[i];
    out += "{\"id\":" + std::to_string(id) + ",\"keep\":" + std::to_string(keep) + ",\"add\":[";
    for (size_t k = keep; k < now.size(); k++) {
      const BrushVertex &v = now[k];
      if (k > keep) {
        out += ',';
      }
      ipad_num(out, v.x);
      out += ',';
      ipad_num(out, v.y);
      out += ',';
      ipad_num(out, v.u, 4);
      out += ',';
      ipad_num(out, v.v, 4);
      out += ',';
      ipad_num(out, v.r, 3);
      out += ',';
      ipad_num(out, v.g, 3);
      out += ',';
      ipad_num(out, v.b, 3);
      out += ',';
      ipad_num(out, v.a, 3);
    }
    out += "]}";
    if (sent) {
      (*sent)[i] = std::move(now);
    }
    if (i < images.size() && !images_sent.count(id)) {
      images_sent.insert(id);
      if (!pictures.empty()) {
        pictures += ',';
      }
      pictures += "\"" + std::to_string(id) + "\":\"" + image_png(images[i]) + "\"";
    }
  }
  out += "],\"pngs\":{" + pictures + "}";
  return out;
}

std::string ipad_line_json(const std::vector<InkPoint> &line, float half_width, const Transform2D &to_canvas,
                           Color color, std::vector<float> *sent)
{
  std::vector<float> now;
  const float scale = to_canvas.scale();
  for (const InkPoint &p : line) {
    const float2 at = to_canvas.apply(p.pos);
    now.push_back(std::round(at.x * 100.0f) / 100.0f);
    now.push_back(std::round(at.y * 100.0f) / 100.0f);
    now.push_back(std::round(std::max(p.radius * half_width * scale, 0.0f) * 100.0f) / 100.0f);
    now.push_back(std::round(std::clamp(p.opacity, 0.0f, 1.0f) * 1000.0f) / 1000.0f);
  }
  size_t keep = 0;
  if (sent) {
    while (keep < sent->size() && keep < now.size() && (*sent)[keep] == now[keep]) {
      keep++;
    }
    keep -= keep % 4;
  }
  std::string out = "\"kind\":\"line\",\"color\":";
  ipad_color_json(out, color);
  out += ",\"keep\":" + std::to_string(keep) + ",\"add\":[";
  for (size_t k = keep; k < now.size(); k++) {
    if (k > keep) {
      out += ',';
    }
    ipad_num(out, now[k], k % 4 == 3 ? 3 : 2);
  }
  out += "]";
  if (sent) {
    *sent = std::move(now);
  }
  return out;
}

static std::vector<InkPoint> line_now(const InkStroke &ink)
{
  std::vector<InkPoint> line = ink.points();
  const std::vector<InkPoint> tail = ink.tail();
  line.insert(line.end(), tail.begin(), tail.end());
  return line;
}


void ipad_live_begin(IpadLive &s, const StrokeSetup &setup, bool eraser, const Transform2D &to_canvas, float zoom,
                     uint64_t layer, int shapes_before, const std::vector<DrawingGuide> &guides)
{
  s = IpadLive();
  s.layer = layer;
  s.to_canvas = to_canvas;
  s.to_layer = to_canvas.inverted();
  s.canvas_pixel = 1.0f / std::max(to_canvas.scale(), 1e-9f);
  s.shapes_before = shapes_before;
  s.mode = draw_mode_stroke(setup.mode, eraser);
  InkSettings settings = setup.ink;
  settings.opacity_pressure = settings.opacity_pressure && s.mode == DrawMode::Freehand;
  /* A screen pixel is the iPad's. */
  const float pixel = s.canvas_pixel / zoom;
  s.ink.begin(settings, {pixel, stroke_setup_half_width(setup, pixel, s.mode), setup.document_pixel});
  if (!guides.empty() && (draw_mode_brushed(s.mode) || draw_mode_cuts(s.mode)) && s.mode != DrawMode::FillEraser) {
    s.guide.begin(guides, to_canvas, 1.0f / zoom);
  }
  s.active = true;
}

void ipad_live_add(IpadLive &s, const std::vector<IpadSample> &samples)
{
  for (const IpadSample &p : samples) {
    if (!std::isfinite(p.x) || !std::isfinite(p.y) || !std::isfinite(p.time)) {
      continue;
    }
    const InkSample sample = {
        s.to_layer.apply({p.x, p.y}), std::clamp(std::isfinite(p.pressure) ? p.pressure : 1.0f, 0.0f, 1.0f),
        {std::isfinite(p.tilt_x) ? p.tilt_x : 0.0f, std::isfinite(p.tilt_y) ? p.tilt_y : 0.0f}, p.time};
    for (const InkSample &put : s.guide.take(sample)) {
      s.ink.add(put);
    }
  }
}

void ipad_live_rest(IpadLive &s)
{
  for (const InkSample &put : s.guide.finish()) {
    s.ink.add(put);
  }
}

std::string ipad_live_message(IpadLive &s, const StrokeSetup &setup, std::set<uint64_t> &images_sent, bool lifted)
{
  if (!s.active || s.ink.empty()) {
    return {};
  }
  /* An eraser or the Trimmer: the page shows the cut itself as it goes, with a circle the eraser's size at the
   * Pencil, so all it needs is that size (canvas pixels). */
  if (draw_mode_cuts(s.mode) || s.raster_erase) {
    std::string out = "{\"t\":\"live\",\"kind\":\"erase\",\"r\":";
    ipad_num(out, s.ink.view().half_width * s.to_canvas.scale());
    return out + "}";
  }
  /* A brushed line stamps as it goes, a solid one and a fill show as the viewport's preview. */
  VectorDrawing live;
  if (draw_mode_brushed(s.mode)) {
    Style style = setup.style;
    if (s.mode == DrawMode::FillPen) {
      /* The Fill Pen's paint, before it is joined to the fills: the line it draws with its brush's shape, in its colour. */
      style.brush = fill_pen_brush(style.brush, s.ink.view().half_width * 2.0f / std::max(s.canvas_pixel, 1e-9f));
      style.line = style.fill;
    }
    /* As draw_live_line: a line's stamps only with a brush the library has. */
    const Brush *brush = brush_find(style.brush.name);
    if (brush && !brush_tip_images(*brush, style.brush).empty()) {
      InkStroke ink = s.ink;
      if (lifted) {
        ink.finish();
      }
      if (traced_stroke_drawing(style, ink, lifted, s.shapes_before, live, setup.pressure_curve)) {
        if (s.line_art) {
          line_art_fade_outside(live, int(live.shapes.size()) - 1, *s.line_art);
        }
        BrushDabs dabs;
        const std::vector<BrushImage> *images = nullptr;
        int own = 0;
        uint32_t seed = 0;
        if (ipad_line_dabs(s.layer, live, s.canvas_pixel, dabs, &images, &own, &seed, !lifted)) {
          s.sent_brushed = true;
          /* With the line's random seed and its last place, so the page's tip goes on with the stamps the line will
           * have there. */
          const float2 last = s.to_canvas.apply(dabs.last_place);
          std::string on = ",\"seed\":" + std::to_string(seed) + ",\"places\":" + std::to_string(dabs.places) +
                           ",\"last\":[";
          ipad_num(on, last.x);
          on += ',';
          ipad_num(on, last.y);
          on += ']';
          return "{\"t\":\"live\"," +
                 ipad_dabs_json(dabs, *images, own, s.to_canvas, &s.sent_dabs, &s.sent_images, images_sent) + on + "}";
        }
      }
    }
  }
  const Color color = s.mode == DrawMode::FillPen ? setup.style.fill : setup.style.line;
  return "{\"t\":\"live\"," +
         ipad_line_json(line_now(s.ink), s.ink.view().half_width, s.to_canvas, color, &s.sent_line) + "}";
}

}  // namespace oanim
