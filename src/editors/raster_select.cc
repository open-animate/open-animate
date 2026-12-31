#define IMGUI_DEFINE_MATH_OPERATORS
#include "editors/raster_select.hh"

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <map>
#include <vector>

#include <SDL3/SDL_opengl.h>
#include <imgui_internal.h>

#include "anim/edit_frame_zero.hh"
#include "core/profile.hh"
#include "data/document.hh"
#include "data/layer.hh"
#include "data/raster_mask.hh"
#include "data/vector.hh"
#include "gpu/raster_wand.hh"
#include "ops/edit_ops.hh"
#include "ops/operator.hh"
#include "ops/undo.hh"
#include "ui/icons.hh"
#include "ui/theme.hh"
#include "ui/ui_colors.hh"

namespace oanim {

/* --- What is under way. Places are the document's pixels, from the frame's top left, y down. --- */

struct RasterDrag {
  enum class Kind { None, Box, BoxEdit, Lasso, Wand };
  Kind kind = Kind::None;
  int area = 0;
  uint64_t layer = 0;
  /* The document as it was pressed on: changed by anything else, the drag is off. */
  uint64_t change_count = 0;
  RasterMaskPtr base;
  RasterMaskMode mode = RasterMaskMode::New;
  float2 start, now;
  /* A box being changed: its side or corner ("n", "se", "move"), and where it was: left, top, right, bottom. */
  std::string handle, held;
  float box0[4] = {};
  /* As it is now: x, y, width, height. */
  int box[4] = {};
  bool moved = false, fresh = false;
  float last_x = 0.0f;
  bool shift0 = false, fine = false;
};
static RasterDrag g_raster_drag;

struct RasterLasso {
  bool open = false;
  int area = 0;
  RasterMaskMode mode = RasterMaskMode::New;
  std::vector<float2> points;
  int corners = 0;
};
static RasterLasso g_raster_lasso;

Layer *raster_select_layer(Context &C)
{
  Layer *layer = C.document ? document_active_layer(*C.document) : nullptr;
  return layer && layer->is_raster() ? layer : nullptr;
}

bool raster_select_busy(int area)
{
  return g_raster_drag.kind != RasterDrag::Kind::None && (area == 0 || g_raster_drag.area == area);
}

bool raster_lasso_open()
{
  return g_raster_lasso.open;
}

static float2 to_pixels(const Document &doc, float2 p)
{
  const float ps = raster_mask_pixel_size(doc);
  return {p.x / ps + float(doc.width) * 0.5f, float(doc.height) * 0.5f - p.y / ps};
}

static float2 from_pixels(const Document &doc, float2 p)
{
  const float ps = raster_mask_pixel_size(doc);
  return {(p.x - float(doc.width) * 0.5f) * ps, (float(doc.height) * 0.5f - p.y) * ps};
}

static std::string number_text(float v)
{
  char text[32];
  std::snprintf(text, sizeof(text), "%.2f", double(v));
  return text;
}

/* --- The box just placed, while it can still be changed. --- */

static const LastOperation *box_editable(Context &C)
{
  const ToolSettings &ts = C.wm->tool_settings;
  const LastOperation *last = operator_last_redo(C);
  return last && last->idname == "raster.select_box" && ts.tool == Tool::Select && ts.raster_select == RasterSelect::Box &&
                 raster_select_layer(C) ?
             last :
             nullptr;
}

static int arg_int(const OpArgs &args, const char *name)
{
  const auto it = args.find(name);
  return it == args.end() ? 0 : int(std::lround(std::atof(it->second.c_str())));
}

static void box_of(const LastOperation &last, int r_box[4])
{
  if (g_raster_drag.kind == RasterDrag::Kind::BoxEdit) {
    std::copy(g_raster_drag.box, g_raster_drag.box + 4, r_box);
    return;
  }
  static const char *const names[] = {"x", "y", "width", "height"};
  for (int i = 0; i < 4; i++) {
    r_box[i] = arg_int(last.args, names[i]);
  }
  r_box[2] = std::max(r_box[2], 1);
  r_box[3] = std::max(r_box[3], 1);
}

/* Its areas, shown only under the mouse: a band along each side, a square at each corner, and what is between them,
 * which moves it. They lie inside the box; round one too small for three in a row they spread past its edges, so each
 * is always at least AREA screen pixels. The document's pixels. */
static constexpr float AREA = 16.0f, AREA_OUT = 7.0f;
/* In shades of the Accent Color. */
#define AREA_LINE ui_col(UiColor::RasterSelectArea)
#define AREA_FILL ui_col(UiColor::RasterSelectArea, 77)

struct BoxFrame {
  float x, y, w, h, a, ox, oy;
  bool spread;
};

static BoxFrame box_frame(const int box[4], float s)
{
  const float a = AREA * s;
  const float i = std::max(0.0f, (3.0f * a - float(box[2])) * 0.5f), j = std::max(0.0f, (3.0f * a - float(box[3])) * 0.5f);
  return {float(box[0]) - i, float(box[1]) - j, float(box[2]) + 2.0f * i, float(box[3]) + 2.0f * j, a,
          std::max(0.0f, AREA_OUT * s - i), std::max(0.0f, AREA_OUT * s - j), i > 0.0f || j > 0.0f};
}

/* The area under `p` ("" none), reaching a little outside a box with room inside too. */
static std::string box_area_at(const BoxFrame &f, float2 p)
{
  if (p.x < f.x - f.ox || p.x > f.x + f.w + f.ox || p.y < f.y - f.oy || p.y > f.y + f.h + f.oy) {
    return "";
  }
  std::string area = p.y < f.y + f.a ? "n" : p.y > f.y + f.h - f.a ? "s" : "";
  area += p.x < f.x + f.a ? "w" : p.x > f.x + f.w - f.a ? "e" : "";
  return area.empty() ? "move" : area;
}

static void box_area_rect(const BoxFrame &f, const std::string &area, float r_rect[4])
{
  const auto has = [&](char k) { return area != "move" && area.find(k) != std::string::npos; };
  r_rect[0] = has('w') ? f.x : has('e') ? f.x + f.w - f.a : f.x + f.a;
  r_rect[2] = has('w') ? f.x + f.a : has('e') ? f.x + f.w : f.x + f.w - f.a;
  r_rect[1] = has('n') ? f.y : has('s') ? f.y + f.h - f.a : f.y + f.a;
  r_rect[3] = has('n') ? f.y + f.a : has('s') ? f.y + f.h : f.y + f.h - f.a;
}

static void box_area_cursor(const std::string &area)
{
  ImGui::SetMouseCursor(area == "move"                 ? ImGuiMouseCursor_ResizeAll
                        : area == "n" || area == "s"   ? ImGuiMouseCursor_ResizeNS
                        : area == "e" || area == "w"   ? ImGuiMouseCursor_ResizeEW
                        : area == "nw" || area == "se" ? ImGuiMouseCursor_ResizeNWSE
                                                       : ImGuiMouseCursor_ResizeNESW);
}

static OpArgs box_args(const int box[4], RasterMaskMode mode, bool circle)
{
  return {{"x", std::to_string(box[0])},      {"y", std::to_string(box[1])},
          {"width", std::to_string(box[2])},  {"height", std::to_string(box[3])},
          {"circle", circle ? "1" : "0"},     {"mode", raster_mode_identifier(mode)}};
}

void raster_box_shape_set(Context &C, bool circle)
{
  ToolSettings &ts = C.wm->tool_settings;
  ts.raster_circle = circle;
  if (const LastOperation *last = box_editable(C)) {
    OpArgs args = last->args;
    args["circle"] = circle ? "1" : "0";
    operator_redo_last(C, args);
  }
}

/* --- Drawing. --- */

/* A line black then dashed white, as the tools' previews. */
static void dashed_line(ImDrawList *dl, const std::vector<ImVec2> &points, bool closed)
{
  if (points.size() < 2) {
    return;
  }
  dl->AddPolyline(points.data(), int(points.size()), ui_col(UiColor::CanvasDashDark), closed ? ImDrawFlags_Closed : 0, 1.2f);
  float along = 0.0f;
  const size_t count = points.size() - (closed ? 0 : 1);
  for (size_t i = 0; i < count; i++) {
    const ImVec2 a = points[i], b = points[(i + 1) % points.size()];
    const float len = std::sqrt(ImLengthSqr(b - a));
    if (len <= 0.0f || len > 1e5f) {
      along += len;
      continue;
    }
    for (float t = -std::fmod(along, 8.0f); t < len; t += 8.0f) {
      const float t0 = std::max(t, 0.0f), t1 = std::min(t + 4.0f, len);
      if (t1 > t0) {
        dl->AddLine(a + (b - a) * (t0 / len), a + (b - a) * (t1 / len), ui_col(UiColor::CanvasDashLight), 1.2f);
      }
    }
    along += len;
  }
}

/* Stripes 4 pixels long, as many as a run across any view needs (ImGui's samplers don't repeat a texture). */
static constexpr int STRIPES = 8192;

static GLuint stripes_texture()
{
  static GLuint texture = 0;
  if (!texture) {
    std::vector<uint8_t> px(STRIPES);
    for (int i = 0; i < STRIPES; i++) {
      px[size_t(i)] = i % 8 < 4 ? 0 : 255;
    }
    glGenTextures(1, &texture);
    glBindTexture(GL_TEXTURE_2D, texture);
    glPixelStorei(GL_UNPACK_ALIGNMENT, 1);
    glTexImage2D(GL_TEXTURE_2D, 0, GL_R8, STRIPES, 1, 0, GL_RED, GL_UNSIGNED_BYTE, px.data());
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_LINEAR);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, GL_LINEAR);
    const GLint swizzle[] = {GL_RED, GL_RED, GL_RED, GL_ONE};
    glTexParameteriv(GL_TEXTURE_2D, GL_TEXTURE_SWIZZLE_RGBA, swizzle);
  }
  return texture;
}

static void draw_ants(const RasterMask &mask, const Document &doc, const RasterToolView &view, ImDrawList *dl)
{
  OANIM_PROFILE("raster_ants");
  /* Zoomed out, pixels are taken together until each is a screen pixel or more. */
  const float px = mask.pixel_size * view.zoom;
  const int level = std::clamp(int(std::ceil(std::log2(1.0f / std::max(px, 1e-6f)))), 0, 8);
  static std::vector<RasterMaskRun> runs;
  static uint64_t kept_serial = 0;
  static int kept_level = -1;
  if (kept_serial != mask.serial || kept_level != level) {
    runs = raster_mask_edges(mask, level);
    kept_serial = mask.serial;
    kept_level = level;
  }
  std::vector<RasterMaskRun> frame;
  if (mask.outside >= 128) {
    /* A selection without end shows its edge at the frame. */
    const int hw = int(std::lround(float(doc.width) / float(std::max(doc.height, 1)) / mask.pixel_size));
    const int hh = int(std::lround(1.0f / mask.pixel_size));
    frame = {{-hw, -hh, hw, -hh}, {-hw, hh, hw, hh}, {-hw, -hh, -hw, hh}, {hw, -hh, hw, hh}};
  }
  const float phase = float(std::fmod(ImGui::GetTime() * 10.0, 8.0));
  const ImVec2 lo = view.origin, hi = view.origin + view.size;
  std::vector<ImVec4> shown;
  const auto take = [&](const RasterMaskRun &run) {
    ImVec2 a = view.to_screen(float2(float(run.x0), float(run.y0)) * mask.pixel_size);
    ImVec2 b = view.to_screen(float2(float(run.x1), float(run.y1)) * mask.pixel_size);
    if (a.x > b.x) {
      std::swap(a.x, b.x);
    }
    if (a.y > b.y) {
      std::swap(a.y, b.y);
    }
    if (b.x < lo.x || a.x > hi.x || b.y < lo.y || a.y > hi.y) {
      return;
    }
    a = ImVec2(std::floor(std::max(a.x, lo.x - 2.0f)), std::floor(std::max(a.y, lo.y - 2.0f)));
    b = ImVec2(std::floor(std::min(b.x, hi.x + 2.0f)), std::floor(std::min(b.y, hi.y + 2.0f)));
    shown.push_back({a.x, a.y, std::max(b.x, a.x + 1.0f), std::max(b.y, a.y + 1.0f)});
  };
  for (const RasterMaskRun &run : runs) {
    take(run);
  }
  for (const RasterMaskRun &run : frame) {
    take(run);
  }
  dl->PushTexture(ImTextureRef(ImTextureID(intptr_t(stripes_texture()))));
  for (size_t i = 0; i < shown.size();) {
    const size_t n = std::min<size_t>(shown.size() - i, 4096);
    dl->PrimReserve(int(n) * 6, int(n) * 4);
    for (size_t k = 0; k < n; k++, i++) {
      const ImVec4 &r = shown[i];
      /* Along the line only: the stripes don't slant across its one pixel. */
      const bool flat = r.z - r.x >= r.w - r.y;
      const float from = std::fmod(r.x + r.y - phase + 80000.0f, 8.0f) + 8.0f;
      const float u0 = from / float(STRIPES), u1 = (from + (flat ? r.z - r.x : r.w - r.y)) / float(STRIPES);
      const ImVec2 a(r.x, r.y), b(r.z, r.y), c(r.z, r.w), d(r.x, r.w);
      dl->PrimQuadUV(a, b, c, d, ImVec2(u0, 0.5f), ImVec2(flat ? u1 : u0, 0.5f), ImVec2(u1, 0.5f),
                     ImVec2(flat ? u0 : u1, 0.5f), IM_COL32_WHITE);
    }
  }
  dl->PopTexture();
}

/* What is left out tinted: its window from a texture (alpha the rest of what is selected), all round it plain. */
static void draw_mask(const RasterMask &mask, const ViewportOverlays &ov, const RasterToolView &view, ImDrawList *dl)
{
  static GLuint texture = 0;
  static uint64_t kept_serial = 0;
  if (mask.w > 0 && kept_serial != mask.serial) {
    kept_serial = mask.serial;
    std::vector<uint8_t> left(mask.px.size());
    for (size_t i = 0; i < left.size(); i++) {
      left[i] = uint8_t(255 - mask.px[i]);
    }
    if (!texture) {
      glGenTextures(1, &texture);
    }
    glBindTexture(GL_TEXTURE_2D, texture);
    glPixelStorei(GL_UNPACK_ALIGNMENT, 1);
    glTexImage2D(GL_TEXTURE_2D, 0, GL_R8, mask.w, mask.h, 0, GL_RED, GL_UNSIGNED_BYTE, left.data());
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_LINEAR);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, GL_LINEAR);
    const GLint swizzle[] = {GL_ONE, GL_ONE, GL_ONE, GL_RED};
    glTexParameteriv(GL_TEXTURE_2D, GL_TEXTURE_SWIZZLE_RGBA, swizzle);
  }
  const ImVec4 tint(ov.raster_mask_color[0], ov.raster_mask_color[1], ov.raster_mask_color[2], ov.raster_mask_opacity);
  const ImVec2 lo = view.origin, hi = view.origin + view.size;
  ImVec2 a = hi, b = hi;
  if (mask.w > 0) {
    a = view.to_screen(float2(float(mask.x0), float(mask.y0) + float(mask.h)) * mask.pixel_size);
    b = view.to_screen(float2(float(mask.x0) + float(mask.w), float(mask.y0)) * mask.pixel_size);
    /* Its pixels' edges meet the rectangles round them, and zoomed in they show as they are. */
    const ImGuiPlatformIO &pio = ImGui::GetPlatformIO();
    const bool sharp = mask.pixel_size * view.zoom >= 1.0f && pio.DrawCallback_SetSamplerNearest;
    if (sharp) {
      dl->AddCallback(pio.DrawCallback_SetSamplerNearest, nullptr);
    }
    dl->AddImage(ImTextureRef(ImTextureID(intptr_t(texture))), a, b, ImVec2(0, 1), ImVec2(1, 0),
                 ImGui::ColorConvertFloat4ToU32(tint));
    if (sharp) {
      dl->AddCallback(pio.DrawCallback_SetSamplerLinear, nullptr);
    }
  }
  if (mask.outside < 255) {
    ImVec4 round = tint;
    round.w *= float(255 - mask.outside) / 255.0f;
    const ImU32 col = ImGui::ColorConvertFloat4ToU32(round);
    const ImVec2 c(std::clamp(a.x, lo.x, hi.x), std::clamp(a.y, lo.y, hi.y));
    const ImVec2 d(std::clamp(b.x, lo.x, hi.x), std::clamp(b.y, lo.y, hi.y));
    /* Anti-aliased rectangles would each shade half a pixel past the next: these meet exactly. */
    const ImDrawListFlags flags = dl->Flags;
    dl->Flags &= ~(ImDrawListFlags_AntiAliasedFill);
    const auto rect = [&](ImVec2 p, ImVec2 q) {
      if (q.x > p.x && q.y > p.y) {
        dl->AddRectFilled(p, q, col);
      }
    };
    rect(lo, ImVec2(hi.x, c.y));
    rect(ImVec2(lo.x, c.y), ImVec2(c.x, d.y));
    rect(ImVec2(d.x, c.y), ImVec2(hi.x, d.y));
    rect(ImVec2(lo.x, d.y), hi);
    dl->Flags = flags;
  }
}

void raster_selection_draw(Context &C, const RasterToolView &view, ImDrawList *dl)
{
  const Document &doc = *C.document;
  const ViewportOverlays &ov = doc.overlays;
  const RasterMaskPtr &mask = doc.raster_selection;
  if (!mask || !ov.show || !ov.raster_selection || !raster_select_layer(C)) {
    return;
  }
  if (ov.raster_mask) {
    draw_mask(*mask, ov, view, dl);
  }
  else {
    draw_ants(*mask, doc, view, dl);
  }
}

/* --- The tools. --- */

/* Back as it was pressed on. */
static void drag_cancel(Context &C)
{
  RasterDrag &d = g_raster_drag;
  Document &doc = *C.document;
  if (d.kind != RasterDrag::Kind::None && C.undo && C.undo->change_count() == d.change_count) {
    doc.raster_selection = d.base;
  }
  d = {};
}

static bool drag_start(Context &C, RasterDrag::Kind kind, int area, float2 at, RasterMaskMode mode)
{
  Layer *layer = raster_select_layer(C);
  if (!layer || !C.undo) {
    return false;
  }
  g_raster_drag = {};
  g_raster_drag.kind = kind;
  g_raster_drag.area = area;
  g_raster_drag.layer = layer->id;
  g_raster_drag.change_count = C.undo->change_count();
  g_raster_drag.base = C.document->raster_selection;
  g_raster_drag.mode = mode;
  g_raster_drag.start = g_raster_drag.now = at;
  return true;
}

void raster_select_check(Context &C)
{
  const ToolSettings &ts = C.wm->tool_settings;
  const Layer *layer = raster_select_layer(C);
  if (g_raster_lasso.open && (!layer || ts.tool != Tool::Select || ts.raster_select != RasterSelect::Lasso)) {
    g_raster_lasso = {};
  }
  const RasterDrag &d = g_raster_drag;
  if (d.kind != RasterDrag::Kind::None &&
      (!layer || layer->id != d.layer || !C.undo || C.undo->change_count() != d.change_count ||
       ts.tool != Tool::Select))
  {
    drag_cancel(C);
  }
}

static RasterMaskMode press_mode(const ToolSettings &ts)
{
  const ImGuiIO &io = ImGui::GetIO();
  return io.KeyShift && io.KeyCtrl ? RasterMaskMode::Invert
         : io.KeyShift             ? RasterMaskMode::Add
         : io.KeyCtrl              ? RasterMaskMode::Subtract
                                   : ts.raster_mode;
}

static void lasso_close(Context &C)
{
  const RasterLasso lasso = std::move(g_raster_lasso);
  g_raster_lasso = {};
  if (g_raster_drag.kind == RasterDrag::Kind::Lasso) {
    g_raster_drag = {};
  }
  if (lasso.points.size() < 3) {
    return;
  }
  std::string points;
  for (const float2 &p : lasso.points) {
    points += (points.empty() ? "" : " ") + number_text(p.x) + "," + number_text(p.y);
  }
  operator_call(C, "raster.select_lasso",
                {{"points", points},
                 {"mode", raster_mode_identifier(lasso.mode)},
                 {"antialias", C.wm->tool_settings.raster_wand.antialias ? "1" : "0"}});
}

static OpArgs wand_args(const ToolSettings &ts, const RasterDrag &d)
{
  const RasterWand &wand = ts.raster_wand;
  static const char *const samples[] = {"ACTIVE", "ALL", "LINE_ART"};
  return {{"x", std::to_string(int(std::floor(d.start.x)))},
          {"y", std::to_string(int(std::floor(d.start.y)))},
          {"tolerance", number_text(wand.tolerance)},
          {"expand", std::to_string(wand.expand)},
          {"contiguous", wand.contiguous ? "1" : "0"},
          {"antialias", wand.antialias ? "1" : "0"},
          {"sample", samples[int(wand.sample)]},
          {"mode", raster_mode_identifier(d.mode)}};
}

static void wand_preview(Context &C)
{
  RasterDrag &d = g_raster_drag;
  Document &doc = *C.document;
  const float ps = raster_pick_pixel_size(doc, d.mode);
  const float2 p = raster_pick_point(doc, ps, {std::floor(d.start.x) + 0.5f, std::floor(d.start.y) + 0.5f});
  doc.raster_selection = raster_mask_combine(d.base,
                                             raster_wand(doc, *raster_select_layer(C), ps, int64_t(std::floor(p.x)),
                                                         int64_t(std::floor(p.y)), C.wm->tool_settings.raster_wand, true),
                                             d.mode);
}

/* The tolerance being dragged, at the view's top. */
static void wand_hud(const RasterToolView &view, const RasterWand &wand, bool fine, ImDrawList *dl)
{
  const float fs = ImGui::GetFontSize(), h = ImGui::GetFrameHeight();
  const float w = std::min(h * 14.0f, view.size.x * 0.8f);
  const ImVec2 at(std::round(view.origin.x + (view.size.x - w) * 0.5f), std::round(view.origin.y + h * 3.6f));
  const ImVec2 end = at + ImVec2(w, fs + 26.0f);
  dl->AddRectFilled(at, end, ui_col(UiColor::CanvasNoteBack), 6.0f);
  char text[48];
  std::snprintf(text, sizeof(text), fine ? "Fine  %.1f%%" : "%.0f%%", double(wand.tolerance));
  const ImU32 ink = ui_col(UiColor::Text);
  dl->AddText(at + ImVec2(12.0f, 7.0f), ink, "Tolerance");
  dl->AddText(ImVec2(end.x - 12.0f - ImGui::CalcTextSize(text).x, at.y + 7.0f), ink, text);
  const ImVec2 track(at.x + 12.0f, end.y - 12.0f);
  const float track_w = w - 24.0f;
  dl->AddRectFilled(track, track + ImVec2(track_w, 5.0f), ui_col(UiColor::SliderTrack), 2.5f);
  dl->AddRectFilled(track, track + ImVec2(track_w * wand.tolerance / 100.0f, 5.0f), ui_col(UiColor::AccentSlidersFill), 2.5f);
}

void raster_select_input(Context &C, const RasterToolView &view, bool hovered, bool pressable, ImDrawList *dl)
{
  Document &doc = *C.document;
  ToolSettings &ts = C.wm->tool_settings;
  const ImGuiIO &io = ImGui::GetIO();
  RasterDrag &d = g_raster_drag;
  /* A screen pixel, in the document's. */
  const float s = 1.0f / std::max(view.zoom * raster_mask_pixel_size(doc), 1e-9f);
  const float2 p = to_pixels(doc, view.to_document(io.MousePos));
  const auto screen = [&](float2 q) { return view.to_screen(from_pixels(doc, q)); };
  if (d.kind != RasterDrag::Kind::None && d.area != view.area) {
    return;
  }
  const bool down = ImGui::IsMouseDown(ImGuiMouseButton_Left);

  if (d.kind != RasterDrag::Kind::None &&
      (ImGui::IsKeyPressed(ImGuiKey_Escape) || ImGui::IsMouseClicked(ImGuiMouseButton_Right)))
  {
    drag_cancel(C);
    g_raster_lasso = {};
  }
  else if (d.kind == RasterDrag::Kind::Box) {
    d.now = p;
    if (!down) {
      const float x0 = std::min(d.start.x, d.now.x), x1 = std::max(d.start.x, d.now.x);
      const float y0 = std::min(d.start.y, d.now.y), y1 = std::max(d.start.y, d.now.y);
      const RasterMaskMode mode = d.mode;
      d = {};
      if ((x1 - x0) / s < 3.0f && (y1 - y0) / s < 3.0f) {
        /* A click: nothing. */
        if (mode == RasterMaskMode::New && doc.raster_selection) {
          operator_call(C, "raster.select_none");
        }
      }
      else {
        const int x = int(std::lround(x0)), y = int(std::lround(y0));
        const int box[4] = {x, y, std::max(int(std::lround(x1)) - x, 1), std::max(int(std::lround(y1)) - y, 1)};
        operator_call(C, "raster.select_box", box_args(box, mode, ts.raster_circle));
      }
    }
    else {
      const ImVec2 a = screen(d.start), b = screen(d.now);
      const ImVec2 lo = ImMin(a, b), hi = ImMax(a, b);
      std::vector<ImVec2> line;
      if (ts.raster_circle) {
        const ImVec2 mid = (lo + hi) * 0.5f, half = (hi - lo) * 0.5f;
        dl->AddEllipseFilled(mid, half, ui_col(UiColor::CanvasSelectFill), 0.0f, 96);
        for (int i = 0; i < 96; i++) {
          const float t = 2.0f * PI * float(i) / 96.0f;
          line.push_back(mid + ImVec2(std::cos(t) * half.x, std::sin(t) * half.y));
        }
      }
      else {
        dl->AddRectFilled(lo, hi, ui_col(UiColor::CanvasSelectFill));
        line = {lo, ImVec2(hi.x, lo.y), hi, ImVec2(lo.x, hi.y)};
      }
      dashed_line(dl, line, true);
    }
  }
  else if (d.kind == RasterDrag::Kind::BoxEdit) {
    const float2 by = p - d.start;
    float x0 = d.box0[0], y0 = d.box0[1], x1 = d.box0[2], y1 = d.box0[3];
    const bool move = d.handle == "move";
    const auto has = [&](char k) { return move || d.handle.find(k) != std::string::npos; };
    x0 += has('w') ? by.x : 0.0f;
    x1 += has('e') ? by.x : 0.0f;
    y0 += has('n') ? by.y : 0.0f;
    y1 += has('s') ? by.y : 0.0f;
    d.held = d.handle;
    if (!move) {
      /* Dragged past the other side it turns over, and the area held is the other side's. */
      for (char &k : d.held) {
        k = x1 < x0 && k == 'e'   ? 'w'
            : x1 < x0 && k == 'w' ? 'e'
            : y1 < y0 && k == 'n' ? 's'
            : y1 < y0 && k == 's' ? 'n'
                                  : k;
      }
    }
    const int x = int(std::lround(std::min(x0, x1))), y = int(std::lround(std::min(y0, y1)));
    /* Moved, its size can't change by a rounding. */
    const int w = move ? int(std::lround(d.box0[2] - d.box0[0])) : int(std::lround(std::max(x0, x1))) - x;
    const int h = move ? int(std::lround(d.box0[3] - d.box0[1])) : int(std::lround(std::max(y0, y1))) - y;
    const int box[4] = {x, y, std::max(w, 1), std::max(h, 1)};
    const LastOperation *last = box_editable(C);
    if (!last) {
      drag_cancel(C);
    }
    else if (!down) {
      const bool changed = !std::equal(box, box + 4, d.box) || d.moved;
      OpArgs args = last->args;
      for (const auto &[name, value] : box_args(box, d.mode, ts.raster_circle)) {
        if (name != "mode" && name != "circle") {
          args[name] = value;
        }
      }
      drag_cancel(C);
      if (changed) {
        operator_redo_last(C, args);
      }
    }
    else if (!std::equal(box, box + 4, d.box)) {
      std::copy(box, box + 4, d.box);
      d.moved = true;
      const auto circle = last->args.find("circle");
      doc.raster_selection = raster_box_preview(doc, d.box, circle != last->args.end() && circle->second == "1");
    }
  }
  else if (d.kind == RasterDrag::Kind::Lasso) {
    RasterLasso &lasso = g_raster_lasso;
    if (!lasso.open) {
      d = {};
    }
    else {
      d.moved |= distance(p, d.start) > 4.0f * s;
      if (d.moved && distance(p, lasso.points.back()) > 1.5f) {
        lasso.points.push_back(p);
      }
      if (!down) {
        const RasterDrag ended = std::move(d);
        d = {};
        if (!ended.moved) {
          /* A click: a straight side to here. */
          if (!ended.fresh) {
            lasso.points.push_back(ended.start);
          }
          lasso.corners++;
        }
        else if (ended.fresh) {
          lasso_close(C);
        }
      }
    }
  }
  else if (d.kind == RasterDrag::Kind::Wand) {
    /* Sideways: right raises the tolerance, left lowers it, two pixels a percent. Shift pressed while dragging makes
     * it ten times slower, as every slider; held from the start it only chose Add, so letting go of it does. */
    d.fine = io.KeyShift != d.shift0;
    const float was = ts.raster_wand.tolerance;
    ts.raster_wand.tolerance = std::clamp(was + (io.MousePos.x - d.last_x) * 0.5f * (d.fine ? 0.1f : 1.0f), 0.0f, 100.0f);
    d.last_x = io.MousePos.x;
    if (!down) {
      const OpArgs args = wand_args(ts, d);
      drag_cancel(C);
      operator_call(C, "raster.select_wand", args);
    }
    else {
      if (ts.raster_wand.tolerance != was) {
        wand_preview(C);
      }
      wand_hud(view, ts.raster_wand, d.fine, dl);
    }
  }
  else if (g_raster_lasso.open && g_raster_lasso.area == view.area && hovered &&
           (ImGui::IsKeyPressed(ImGuiKey_Enter, false) || ImGui::IsKeyPressed(ImGuiKey_KeypadEnter, false)))
  {
    lasso_close(C);
  }
  else if (g_raster_lasso.open && ImGui::IsKeyPressed(ImGuiKey_Escape)) {
    g_raster_lasso = {};
  }
  else if (hovered && pressable && ImGui::IsMouseClicked(ImGuiMouseButton_Left)) {
    const RasterMaskMode mode = press_mode(ts);
    std::string handle;
    int box[4];
    const LastOperation *last = box_editable(C);
    if (last && !io.KeyShift && !io.KeyCtrl) {
      box_of(*last, box);
      handle = box_area_at(box_frame(box, s), p);
    }
    if (!handle.empty()) {
      if (drag_start(C, RasterDrag::Kind::BoxEdit, view.area, p, mode)) {
        d.handle = d.held = handle;
        std::copy(box, box + 4, d.box);
        d.box0[0] = float(box[0]);
        d.box0[1] = float(box[1]);
        d.box0[2] = float(box[0] + box[2]);
        d.box0[3] = float(box[1] + box[3]);
      }
    }
    else {
      if (last) {
        /* Placed for good. */
        operator_last_redo_clear();
      }
      switch (ts.raster_select) {
        case RasterSelect::Box:
          drag_start(C, RasterDrag::Kind::Box, view.area, p, mode);
          break;
        case RasterSelect::Lasso: {
          RasterLasso &lasso = g_raster_lasso;
          if (lasso.open && lasso.area != view.area) {
            lasso = {};
          }
          const bool fresh = !lasso.open;
          if (!fresh && (ImGui::IsMouseDoubleClicked(ImGuiMouseButton_Left) ||
                         (lasso.points.size() > 2 && distance(p, lasso.points[0]) < 10.0f * s)))
          {
            lasso_close(C);
            break;
          }
          if (fresh) {
            lasso.open = true;
            lasso.area = view.area;
            lasso.mode = mode;
            lasso.points = {p};
          }
          if (drag_start(C, RasterDrag::Kind::Lasso, view.area, p, mode)) {
            d.fresh = fresh;
          }
          break;
        }
        case RasterSelect::Wand:
          if (drag_start(C, RasterDrag::Kind::Wand, view.area, p, mode)) {
            d.last_x = io.MousePos.x;
            d.shift0 = io.KeyShift;
            wand_preview(C);
          }
          break;
      }
    }
  }
  else if (hovered && (ImGui::IsKeyPressed(ImGuiKey_Enter, false) || ImGui::IsKeyPressed(ImGuiKey_KeypadEnter, false)) &&
           box_editable(C))
  {
    operator_last_redo_clear();
  }

  /* The box's area under the mouse, or held. */
  if (const LastOperation *last = d.kind == RasterDrag::Kind::Box ? nullptr : box_editable(C)) {
    int box[4];
    box_of(*last, box);
    const BoxFrame frame = box_frame(box, s);
    const std::string area = d.kind == RasterDrag::Kind::BoxEdit                 ? d.held
                             : hovered && pressable && !io.KeyShift && !io.KeyCtrl ? box_area_at(frame, p)
                                                                                   : std::string();
    if (!area.empty()) {
      box_area_cursor(area);
      /* What moves it needs no showing where it is all that is there. */
      if (doc.overlays.show && (area != "move" || frame.spread)) {
        float r[4];
        box_area_rect(frame, area, r);
        const ImVec2 a = screen({r[0], r[1]}), b = screen({r[2], r[3]});
        dl->AddRectFilled(a, b, AREA_FILL);
        dl->AddRect(a, b, ui_col(UiColor::CanvasAreaShadow), 0.0f, 0, 3.0f);
        dl->AddRect(a, b, AREA_LINE, 0.0f, 0, 1.2f);
      }
    }
  }
  if (const RasterLasso &lasso = g_raster_lasso; lasso.open && lasso.area == view.area) {
    std::vector<ImVec2> line;
    for (const float2 &q : lasso.points) {
      line.push_back(screen(q));
    }
    const ImVec2 first = line.front();
    if (hovered && !(d.kind == RasterDrag::Kind::Lasso && d.moved)) {
      line.push_back(io.MousePos);
    }
    dashed_line(dl, line, false);
    if (lasso.corners > 0 || lasso.points.size() > 2) {
      dl->AddCircleFilled(first, 5.0f, ui_col(UiColor::AccentFill));
      dl->AddCircle(first, 5.0f, ui_col(UiColor::CanvasDashLight), 0, 1.2f);
    }
  }
}

/* --- Names, icons and hints. --- */

const char *raster_select_name(RasterSelect kind)
{
  return kind == RasterSelect::Lasso ? "Lasso Select" : kind == RasterSelect::Wand ? "Magic Wand" : "Box Select";
}

void raster_select_icon(ImDrawList *dl, RasterSelect kind, ImVec2 center, float size, bool active, float alpha)
{
  const ImU32 gold = active ? ui_col(UiColor::RasterSelectIconActive, int(255.0f * alpha)) : ui_col(UiColor::RasterSelectIcon, int(255.0f * alpha));
  /* The theme's text colour (dark in a light theme). */
  const ImU32 light = ui_col(UiColor::Text, int(255.0f * alpha));
  const char *shape = kind == RasterSelect::Lasso  ? "select_lasso"
                      : kind == RasterSelect::Wand ? "select_wand_star"
                                                   : "select_box";
  ui_icon_centered(dl, shape, center, size, gold);
  ui_icon_centered(dl, kind == RasterSelect::Wand ? "select_wand" : "select_pointer", center, size, light);
}

/* How many pixels are selected: in the frame, for a selection without end. */
static int64_t selected_count(const Document &doc)
{
  static uint64_t serial = 0;
  static int64_t count = 0;
  const RasterMaskPtr &mask = doc.raster_selection;
  if (!mask) {
    return 0;
  }
  if (serial != mask->serial) {
    serial = mask->serial;
    count = 0;
    if (mask->outside < 128) {
      count = raster_mask_count(mask);
    }
    else {
      for (int y = -doc.height / 2; y < doc.height - doc.height / 2; y++) {
        for (int x = -doc.width / 2; x < doc.width - doc.width / 2; x++) {
          count += mask->at(x, y) >= 128;
        }
      }
    }
  }
  return count;
}

std::vector<StatusHint> raster_select_hint(const Context &C)
{
  const ToolSettings &ts = C.wm->tool_settings;
  std::vector<StatusHint> hints;
  if (C.document->pixel_transform) {
    /* Transform Pixels' box. */
    if (ts.gizmo_mode == 1) {
      return {{"LMBDrag", "Bend (Grid or Inside)"}, {"W", "Transform"}, {"Enter", "Apply"}, {"Esc", "Cancel"},
              {"RMB", "Cancel"}};
    }
    return {{"LMBDrag", "Move (Inside)"}, {"LMBDrag", "Turn (Outside)"}, {"LMBDrag", "Scale (Handles)"},
            {"Ctrl", "Distort"},          {"W", "Warp"},                  {"Arrows", "Nudge"},
            {"Enter", "Apply"},           {"Esc", "Cancel"}};
  }
  {
    const std::vector<StatusHint> modes = {{"Shift", "Add"}, {"Ctrl", "Subtract"}, {"Ctrl Shift", "Invert"}};
    switch (ts.raster_select) {
      case RasterSelect::Box:
        hints = {{"LMBDrag", "Box or Circle"}, {"LMBDrag", "Resize (Its Edges)"}, {"LMBDrag", "Move (Inside)"}};
        break;
      case RasterSelect::Lasso:
        hints = {{"LMBDrag", "Freehand"}, {"LMB", "Straight Side"}, {"Enter", "Close (or Click the First Point)"}};
        break;
      case RasterSelect::Wand:
        hints = {{"LMB", "Pick by Colour"}, {"LMBDrag", "Tolerance (Hold and Drag)"}};
        break;
    }
    hints.insert(hints.end(), modes.begin(), modes.end());
    if (ts.raster_select != RasterSelect::Lasso) {
      hints.push_back({"RMB", "Expand, Feather, Grow..."});
    }
  }
  if (!C.document->raster_selection) {
    hints.push_back({"", "Nothing Selected"});
    return hints;
  }
  std::string n = std::to_string(selected_count(*C.document));
  for (int i = int(n.size()) - 3; i > 0; i -= 3) {
    n.insert(size_t(i), ",");
  }
  hints.push_back({"", "Selected: " + n + " px"});
  return hints;
}

/* ---- The Fill Bucket (the Draw tool's) ---- */

namespace {
struct BucketDrag {
  bool active = false;
  int area = 0;
  /* The press, in the document's pixels, and on the screen. */
  float2 start;
  ImVec2 screen;
  float last_x = 0.0f;
  bool moved = false;
  /* What the fill would be, shown while dragging. */
  RasterMaskPtr preview;
  /* Filling a vector layer from vector line art: the bridges that closed it, shown faintly (they aren't lines). */
  std::vector<VectorFillBridge> bridges;
  /* In Edit Frame 0 on another frame, the lines as they show there, by layer. */
  std::map<uint64_t, VectorDrawing> shown;
  bool stale = true;
};
BucketDrag g_bucket;
}  // namespace

bool fill_bucket_busy(int area)
{
  return g_bucket.active && (area == 0 || g_bucket.area == area);
}

int64_t fill_bucket_shown()
{
  const RasterMaskPtr &shown = g_bucket.preview;
  return g_bucket.active && shown ? std::count_if(shown->px.begin(), shown->px.end(), [](uint8_t v) { return v > 127; }) : 0;
}

static OpArgs bucket_args(const ToolSettings &ts, float2 at)
{
  static const char *const samples[] = {"ACTIVE", "ALL", "LINE_ART"};
  const RasterBucket &b = ts.fill_bucket;
  return {{"x", std::to_string(int(std::floor(at.x)))},
          {"y", std::to_string(int(std::floor(at.y)))},
          {"tolerance", number_text(bucket_tolerance(b))},
          {"close_gaps", number_text(b.close_gaps)},
          {"contiguous", b.contiguous ? "1" : "0"},
          {"antialias", b.antialias ? "1" : "0"},
          {"sample", samples[int(b.sample)]}};
}

/* The fill as it would be, tinted with its colour over the view. */
static void bucket_preview_draw(const RasterMask &mask, Color color, const RasterToolView &view, ImDrawList *dl)
{
  static GLuint texture = 0;
  static uint64_t kept_serial = 0;
  if (mask.w <= 0) {
    return;
  }
  if (kept_serial != mask.serial || !texture) {
    kept_serial = mask.serial;
    if (!texture) {
      glGenTextures(1, &texture);
    }
    glBindTexture(GL_TEXTURE_2D, texture);
    glPixelStorei(GL_UNPACK_ALIGNMENT, 1);
    glTexImage2D(GL_TEXTURE_2D, 0, GL_R8, mask.w, mask.h, 0, GL_RED, GL_UNSIGNED_BYTE, mask.px.data());
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_LINEAR);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, GL_LINEAR);
    const GLint swizzle[] = {GL_ONE, GL_ONE, GL_ONE, GL_RED};
    glTexParameteriv(GL_TEXTURE_2D, GL_TEXTURE_SWIZZLE_RGBA, swizzle);
  }
  const ImVec2 a = view.to_screen(float2(float(mask.x0), float(mask.y0) + float(mask.h)) * mask.pixel_size);
  const ImVec2 b = view.to_screen(float2(float(mask.x0) + float(mask.w), float(mask.y0)) * mask.pixel_size);
  const ImGuiPlatformIO &pio = ImGui::GetPlatformIO();
  const bool sharp = mask.pixel_size * view.zoom >= 1.0f && pio.DrawCallback_SetSamplerNearest;
  if (sharp) {
    dl->AddCallback(pio.DrawCallback_SetSamplerNearest, nullptr);
  }
  dl->AddImage(ImTextureRef(ImTextureID(intptr_t(texture))), a, b, ImVec2(0, 1), ImVec2(1, 0),
               ImGui::ColorConvertFloat4ToU32(ImVec4(color.r, color.g, color.b, 0.9f)));
  if (sharp) {
    dl->AddCallback(pio.DrawCallback_SetSamplerLinear, nullptr);
  }
}

/* The value being dragged, at the view's top (the wand's bar). */
static void bucket_hud(const RasterToolView &view, const char *label, float value, float most, const char *unit,
                       bool fine, ImDrawList *dl)
{
  const float fs = ImGui::GetFontSize(), h = ImGui::GetFrameHeight();
  const float w = std::min(h * 14.0f, view.size.x * 0.8f);
  const ImVec2 at(std::round(view.origin.x + (view.size.x - w) * 0.5f), std::round(view.origin.y + h * 3.6f));
  const ImVec2 end = at + ImVec2(w, fs + 26.0f);
  dl->AddRectFilled(at, end, ui_col(UiColor::CanvasNoteBack), 6.0f);
  char text[48];
  std::snprintf(text, sizeof(text), fine ? "Fine  %.1f%s" : "%.0f%s", double(value), unit);
  const ImU32 ink = ui_col(UiColor::Text);
  dl->AddText(at + ImVec2(12.0f, 7.0f), ink, label);
  dl->AddText(ImVec2(end.x - 12.0f - ImGui::CalcTextSize(text).x, at.y + 7.0f), ink, text);
  const ImVec2 track(at.x + 12.0f, end.y - 12.0f);
  const float track_w = w - 24.0f;
  dl->AddRectFilled(track, track + ImVec2(track_w, 5.0f), ui_col(UiColor::SliderTrack), 2.5f);
  dl->AddRectFilled(track, track + ImVec2(track_w * std::clamp(value / most, 0.0f, 1.0f), 5.0f),
                    ui_col(UiColor::AccentSlidersFill), 2.5f);
}

void fill_bucket_input(Context &C, const RasterToolView &view, bool hovered, bool pressable, ImDrawList *dl)
{
  Document &doc = *C.document;
  ToolSettings &ts = C.wm->tool_settings;
  const ImGuiIO &io = ImGui::GetIO();
  BucketDrag &d = g_bucket;
  if (d.active && d.area != view.area) {
    return;
  }
  Layer *layer = document_active_layer(doc);
  if (!layer || !(layer->is_raster() || layer->type == LayerType::Vector)) {
    d = {};
    return;
  }
  if (d.active && (ImGui::IsKeyPressed(ImGuiKey_Escape) || ImGui::IsMouseClicked(ImGuiMouseButton_Right))) {
    d = {};
    return;
  }
  if (d.active) {
    /* Sideways: right raises, two pixels a step; Shift ten times finer. Plain, Close Gaps; Ctrl, Tolerance (Ctrl can
     * change mid-drag). */
    const bool fine = io.KeyShift, ctrl = io.KeyCtrl;
    d.moved = d.moved || std::fabs(io.MousePos.x - d.screen.x) > 3.0f;
    if (d.moved) {
      const float step = (io.MousePos.x - d.last_x) * 0.5f * (fine ? 0.1f : 1.0f);
      float &v = ctrl ? bucket_tolerance(ts.fill_bucket) : ts.fill_bucket.close_gaps;
      const float was = v;
      v = std::clamp(v + step, 0.0f, ctrl ? 100.0f : BUCKET_GAPS_MAX);
      d.stale = d.stale || v != was;
    }
    d.last_x = io.MousePos.x;
    if (!ImGui::IsMouseDown(ImGuiMouseButton_Left)) {
      const OpArgs args = bucket_args(ts, d.start);
      d = {};
      operator_call(C, "draw.fill_bucket", args);
      return;
    }
    if (d.moved && d.stale) {
      const float ps = raster_mask_pixel_size(doc);
      const float2 q = raster_pick_point(doc, ps, {std::floor(d.start.x) + 0.5f, std::floor(d.start.y) + 0.5f});
      std::vector<VectorFillSource> sources;
      int target = -1;
      if (bucket_vector_sources(doc, *layer, ts.fill_bucket.sample, sources, &target)) {
        if (doc.edit_frame_zero && frame_number(doc.frame_current) != 0) {
          for (VectorFillSource &src : sources) {
            const auto [it, fresh] = d.shown.try_emplace(src.layer);
            if (fresh) {
              it->second = drawing_drawn(doc, *layer_find(doc, src.layer));
              drawing_fits_add(it->second, VectorDrawing(it->second));
            }
            src.drawing = &it->second;
          }
        }
        VectorFillPlan plan;
        d.preview = vector_fill_plan(sources, q * ps, ts.fill_bucket.close_gaps * ps, ps, plan) ?
                        vector_fill_mask(plan, ps) :
                        nullptr;
        d.bridges = plan.bridges;
      }
      else {
        d.preview = raster_bucket(doc, *layer, ps, int64_t(std::floor(q.x)), int64_t(std::floor(q.y)),
                                  ts.fill_bucket, true);
        d.bridges.clear();
      }
      d.stale = false;
    }
    if (d.moved) {
      if (d.preview) {
        bucket_preview_draw(*d.preview, layer->is_raster() ? ts.style.line : ts.style.fill, view, dl);
      }
      for (const VectorFillBridge &br : d.bridges) {
        ImVec2 pts[25];
        for (int i = 0; i <= 24; i++) {
          pts[i] = view.to_screen(bezier_eval(br.c, float(i) / 24.0f));
        }
        dl->AddPolyline(pts, 25, ui_col(UiColor::CanvasBridgeUnder), ImDrawFlags_None, 3.0f);
        dl->AddPolyline(pts, 25, ui_col(UiColor::CanvasBridge), ImDrawFlags_None, 1.5f);
      }
      if (ctrl) {
        bucket_hud(view, "Tolerance", bucket_tolerance(ts.fill_bucket), 100.0f, "%", fine, dl);
      }
      else {
        bucket_hud(view, "Close Gaps", ts.fill_bucket.close_gaps, BUCKET_GAPS_MAX, " px", fine, dl);
      }
    }
    return;
  }
  if (hovered && pressable && ImGui::IsMouseClicked(ImGuiMouseButton_Left)) {
    d = {};
    d.active = true;
    d.area = view.area;
    d.start = to_pixels(doc, view.to_document(io.MousePos));
    d.screen = io.MousePos;
    d.last_x = io.MousePos.x;
  }
}

}  // namespace oanim
