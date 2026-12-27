/* The Draw tool's shelf: a strip along the bottom of the viewport while Draw is the tool,
 * showing the brushes, and the same tiles in a popup (Shift Space, or the header's pen button) for anyone
 * who folds it. One tile for each kind of pen (draw_shelf_tools), standing for that kind's pen (draw_shelf_pen,
 * assets/draw_presets.hh), its picture a sample line made by the engine itself from the pen's settings, so a tile
 * shows how the pen really draws. Clicking a tile picks it; right-clicking a changed one puts it back. The Stroke
 * Pen's other brushes are on the header's brush button (brush_tool_popover). */

#define IMGUI_DEFINE_MATH_OPERATORS
#include "imgui.h"

#include <algorithm>
#include <cmath>
#include <map>
#include <string>
#include <vector>

#include "assets/asset_library.hh"
#include "assets/brush_presets.hh"
#include "assets/draw_presets.hh"
#include "data/ink_stroke.hh"
#include "editors/draw_tile.hh"
#include "editors/ui.hh"
#include "editors/editors.hh"
#include "gpu/tessellate.hh"
#include "imgui_stdlib.h"
#include "ops/operator.hh"
#include "wm/context.hh"
#include "ui/theme.hh"
#include "ui/ui_colors.hh"

namespace oanim {

#define COL_INK ui_col(UiColor::ShelfInk)
#define COL_CHANGED ui_col(UiColor::AccentFill)
/* The sample line: this many document pixels across, in this long. */
static constexpr float SAMPLE_PIXELS = 400.0f;
static constexpr float SAMPLE_SECONDS = 0.7f;
/* Its line drawn this much wider than true, and a document this many pixels tall: a tile is small. */
static constexpr float SAMPLE_WIDEN = 3.0f;
static constexpr float SAMPLE_DOCUMENT_HEIGHT = 1080.0f;

/* A line's triangles as ImGui takes them: places and straight (not premultiplied) colours. */
struct InkLineVertex {
  ImVec2 pos;
  ImU32 col;
};
static std::vector<InkLineVertex> ink_line_vertices(const std::vector<float2> &points,
                                                    const std::vector<float> &half_widths, Color color,
                                                    const std::vector<float> *opacity)
{
  std::vector<Vertex> vertices;
  tessellate_stroke(points, half_widths, false, color, 1.0f, vertices, nullptr, opacity);
  std::vector<InkLineVertex> out;
  out.reserve(vertices.size());
  for (const Vertex &v : vertices) {
    const uint32_t a = v.rgba >> 24;
    const auto straight = [a](uint32_t c) { return a > 0 ? std::min<uint32_t>(c * 255 / a, 255) : 0; };
    out.push_back({ImVec2(v.x, v.y),
                   IM_COL32(straight(v.rgba & 0xff), straight(v.rgba >> 8 & 0xff), straight(v.rgba >> 16 & 0xff), a)});
  }
  return out;
}

/* Triangles, a few at a time (a draw list's indices may be 16-bit), moved by `offset`. */
static void ink_line_put(ImDrawList *dl, const std::vector<InkLineVertex> &vertices, ImVec2 offset)
{
  const ImVec2 uv = ImGui::GetFontTexUvWhitePixel();
  static constexpr size_t CHUNK = 3 * 10000;
  for (size_t from = 0; from < vertices.size(); from += CHUNK) {
    const size_t count = std::min(CHUNK, vertices.size() - from);
    dl->PrimReserve(int(count), int(count));
    for (size_t i = 0; i < count; i++) {
      const InkLineVertex &v = vertices[from + i];
      dl->PrimWriteIdx(ImDrawIdx(dl->_VtxCurrentIdx));
      dl->PrimWriteVtx(v.pos + offset, uv, v.col);
    }
  }
}

void ink_line_draw(ImDrawList *dl, const std::vector<float2> &points, const std::vector<float> &half_widths, Color color,
                   const std::vector<float> *opacity)
{
  ink_line_put(dl, ink_line_vertices(points, half_widths, color, opacity), ImVec2(0.0f, 0.0f));
}

/* What a preset's tile shows: its settings as they are now (the active one as the header has them, another
 * as it was last changed to). */
static void preset_now(const ToolSettings &ts, const DrawPreset &p, InkSettings *r_ink, float *r_line_width,
                       BrushSettings *r_brush = nullptr)
{
  const bool brush = draw_mode_brushed(p.mode);
  *r_ink = brush ? ink_settings_from_brush(p.brush, p.ink) : p.ink;
  /* A brush that leaves the width as it is: the width now. */
  *r_line_width = p.line_width > 0.0f ? p.line_width : ts.style.line_width;
  if (r_brush) {
    *r_brush = p.brush;
  }
  if (p.mode == DrawMode::Pen) {
    return;
  }
  if (ts.draw_preset == p.name && ts.draw_mode == p.mode) {
    *r_ink = brush ? draw_ink(ts) : ts.ink;
    *r_line_width = draw_mode_paints(p.mode) ? ts.fill_size : ts.style.line_width;
    if (r_brush) {
      *r_brush = brush_settings_unnamed(p.mode == DrawMode::FillPen ? ts.fill_brush : ts.style.brush);
    }
  }
  else if (const auto it = ts.draw_changes.find(p.name); it != ts.draw_changes.end()) {
    *r_ink = brush ? ink_settings_from_brush(it->second.brush, it->second.ink) : it->second.ink;
    *r_line_width = it->second.line_width;
    if (r_brush) {
      *r_brush = brush_settings_unnamed(it->second.brush);
    }
  }
}

/* Whether a pen is changed from its saved settings (its brush too, for a Stroke Pen). */
static bool preset_changed(const ToolSettings &ts, const DrawPreset &p)
{
  if (p.mode == DrawMode::Pen) {
    return false;
  }
  InkSettings ink;
  float line_width = 0.0f;
  BrushSettings brush;
  preset_now(ts, p, &ink, &line_width, &brush);
  if (p.mode == DrawMode::Freehand) {
    /* Fidelity and Size Unit are the tool's, not the brush's. */
    InkSettings saved = p.ink;
    /* A brush saved with no width or tip of its own takes the tool's width and the Round tip as it is picked. */
    BrushSettings saved_brush = brush_settings_unnamed(p.brush);
    brush_tip_required(saved_brush);
    if (!(saved_brush.draw_size > 0.0f)) {
      saved_brush.draw_size = brush.draw_size;
    }
    /* Layer Colors are the header's Brush Options, for the lines drawn next: not a change to the pen. */
    brush_layer_colors_copy(saved_brush, brush);
    return !(brush == saved_brush) || ink.fidelity != saved.fidelity ||
           ink.size_view != saved.size_view || (p.line_width > 0.0f && line_width != p.line_width);
  }
  return !(ink == p.ink) || line_width != p.line_width ||
         (p.mode == DrawMode::FillPen && !(brush_settings_unnamed(brush) == brush_settings_unnamed(p.brush)));
}

/* The sample line a pen with these settings makes: an S, pressing into its middle, leaning as it goes. Made
 * again only when the settings change. */
struct SampleLine {
  InkSettings ink;
  float line_width = -1.0f;
  std::vector<InkPoint> points;
};

static const std::vector<InkPoint> &sample_line(const std::string &name, const InkSettings &ink, float line_width)
{
  static std::map<std::string, SampleLine> lines;
  SampleLine &line = lines[name];
  if (line.line_width == line_width && line.ink == ink) {
    return line.points;
  }
  line.ink = ink;
  line.line_width = line_width;
  InkStroke stroke;
  stroke.begin(ink, {1.0f, line_width * SAMPLE_DOCUMENT_HEIGHT * 0.25f, 1.0f});
  static constexpr int STEPS = 84;
  for (int i = 0; i <= STEPS; i++) {
    const float u = float(i) / float(STEPS);
    const float y = std::sin(u * 2.0f * PI) * SAMPLE_PIXELS * 0.2f;
    stroke.add({{u * SAMPLE_PIXELS, y}, 0.2f + 0.8f * std::sin(u * PI), {u * 50.0f, 0.0f}, double(u * SAMPLE_SECONDS)});
  }
  stroke.finish();
  const std::vector<InkPoint> &points = stroke.points();
  /* A tile has a few dozen pixels for it. */
  line.points.clear();
  for (const InkPoint &p : points) {
    if (line.points.empty() || distance(p.pos, line.points.back().pos) >= 6.0f) {
      line.points.push_back(p);
    }
  }
  if (distance(points.back().pos, line.points.back().pos) > 0.0f) {
    line.points.push_back(points.back());
  }
  return line.points;
}

/* A curve as a polyline of `steps` pieces, for a tile's picture. */
static std::vector<float2> bezier_points(float2 p0, float2 p1, float2 p2, float2 p3, int steps)
{
  std::vector<float2> out;
  for (int i = 0; i <= steps; i++) {
    const float t = float(i) / float(steps), u = 1.0f - t;
    out.push_back(p0 * (u * u * u) + p1 * (3.0f * u * u * t) + p2 * (3.0f * u * t * t) + p3 * (t * t * t));
  }
  return out;
}

static TileStroke plain_stroke(std::vector<float2> points, float width, Color color)
{
  TileStroke s;
  s.points = std::move(points);
  s.widths.assign(s.points.size(), width * 0.5f);
  s.color = color;
  s.plain = true;
  return s;
}

TilePicture draw_tile_picture(const ToolSettings &ts, const DrawPreset &p, float size)
{
  TilePicture pic;
  const float2 c{size * 0.5f, size * 0.5f};
  const Color ink_col{0x1e / 255.0f, 0x1e / 255.0f, 0x1e / 255.0f, 1.0f};
  if (p.mode == DrawMode::Pen) {
    /* A curve with its points and handles. */
    const float s = size * 0.32f, t = std::max(1.0f, size * 0.03f);
    const float2 p0 = c + float2{-s, s * 0.6f}, p1 = c + float2{s, -s * 0.6f};
    const float2 h0 = c + float2{-s * 0.3f, -s * 0.9f}, h1 = c + float2{s * 0.3f, s * 0.9f};
    pic.strokes.push_back(plain_stroke(bezier_points(p0, h0, h1, p1, 24), t, ink_col));
    const Color grey{0xa8 / 255.0f, 0xa8 / 255.0f, 0xa8 / 255.0f, 1.0f};
    pic.strokes.push_back(plain_stroke({p0, h0}, 1.0f, grey));
    pic.strokes.push_back(plain_stroke({p1, h1}, 1.0f, grey));
    const float r = size * 0.035f;
    const Color blue{0x47 / 255.0f, 0x72 / 255.0f, 0xb3 / 255.0f, 1.0f};
    pic.dots.push_back({h0, r, blue, false});
    pic.dots.push_back({h1, r, blue, false});
    pic.dots.push_back({p0, r, ink_col, true});
    pic.dots.push_back({p1, r, ink_col, true});
    return pic;
  }
  if (p.mode == DrawMode::StrokeEraser || p.mode == DrawMode::Trimmer) {
    const float s = size * 0.36f, t = std::max(1.5f, size * 0.05f);
    const Color gone{0xc8 / 255.0f, 0xc8 / 255.0f, 0xc8 / 255.0f, 1.0f};
    const auto line = [&](float2 a, float2 b, Color col) { pic.strokes.push_back(plain_stroke({a, b}, t, col)); };
    const auto curve = [&](float2 a, float2 b, float2 d, float2 e, Color col, int steps) {
      pic.strokes.push_back(plain_stroke(bezier_points(a, b, d, e, steps), t, col));
    };
    if (p.mode == DrawMode::Trimmer) {
      /* A line crossing two others, the piece between them gone. */
      for (const float x : {-0.5f, 0.5f}) {
        line(c + float2{x * s, -s}, c + float2{x * s, s}, ink_col);
      }
      line(c + float2{-s * 1.1f, 0.0f}, c + float2{-s * 0.5f, 0.0f}, ink_col);
      line(c + float2{s * 0.5f, 0.0f}, c + float2{s * 1.1f, 0.0f}, ink_col);
      line(c + float2{-s * 0.5f, 0.0f}, c + float2{s * 0.5f, 0.0f}, gone);
    }
    else {
      /* A line with a gap in it. */
      curve(c + float2{-s * 1.1f, s * 0.5f}, c + float2{-s * 0.8f, -s * 0.2f}, c + float2{-s * 0.5f, -s * 0.1f},
            c + float2{-s * 0.25f, s * 0.1f}, ink_col, 16);
      curve(c + float2{s * 0.25f, -s * 0.1f}, c + float2{s * 0.5f, s * 0.1f}, c + float2{s * 0.8f, s * 0.2f},
            c + float2{s * 1.1f, -s * 0.5f}, ink_col, 16);
      line(c + float2{-s * 0.25f, s * 0.1f}, c + float2{s * 0.25f, -s * 0.1f}, gone);
    }
    return pic;
  }
  InkSettings ink;
  float line_width = 0.0f;
  preset_now(ts, p, &ink, &line_width);
  const float scale = size * 0.8f / SAMPLE_PIXELS;
  const float half = line_width * SAMPLE_DOCUMENT_HEIGHT * 0.25f * scale * SAMPLE_WIDEN;
  TileStroke stroke;
  for (const InkPoint &point : sample_line(p.name, ink, line_width)) {
    stroke.points.push_back(c + float2{point.pos.x - SAMPLE_PIXELS * 0.5f, -point.pos.y} * scale);
    stroke.widths.push_back(std::min(point.radius * half, size * 0.1f));
    stroke.opacity.push_back(point.opacity);
  }
  if (stroke.points.size() < 2) {
    return pic;
  }
  if (p.mode == DrawMode::FillEraser) {
    /* A patch of fill, with the eraser's path cut out of it. */
    pic.rects.push_back({float2{size * 0.1f, size * 0.2f}, float2{size * 0.9f, size * 0.8f},
                         Color{0xd8 / 255.0f, 0x9a / 255.0f, 0x5c / 255.0f, 1.0f}, 3.0f});
    stroke.color = Color{0.95f, 0.95f, 0.95f, 1.0f};
    stroke.opacity.clear();
  }
  else {
    stroke.color = p.mode == DrawMode::FillPen ? Color{0.85f, 0.6f, 0.36f, 1.0f} : Color{0.12f, 0.12f, 0.12f, 1.0f};
    if (p.mode != DrawMode::Freehand) {
      stroke.opacity.clear();
    }
  }
  pic.strokes.push_back(std::move(stroke));
  return pic;
}

static ImU32 tile_color(Color c)
{
  return ImGui::ColorConvertFloat4ToU32(ImVec4(c.r, c.g, c.b, c.a));
}

static void tile_picture(ImDrawList *dl, const ToolSettings &ts, const DrawPreset &p, ImVec2 a, ImVec2 b)
{
  const TilePicture pic = draw_tile_picture(ts, p, b.x - a.x);
  /* Each tile's line, triangulated in the tile's own place: made again only when its line changes. */
  struct TileLine {
    std::vector<float2> points;
    std::vector<float> widths, opacity;
    Color color;
    std::vector<InkLineVertex> vertices;
  };
  static std::map<std::string, std::vector<TileLine>> lines;
  std::vector<TileLine> &kept = lines[p.name];
  kept.resize(pic.strokes.size());
  const auto at = [&](float2 q) { return ImVec2(a.x + q.x, a.y + q.y); };
  for (const TileRect &r : pic.rects) {
    dl->AddRectFilled(at(r.a), at(r.b), tile_color(r.color), r.rounding);
  }
  for (size_t i = 0; i < pic.strokes.size(); i++) {
    const TileStroke &s = pic.strokes[i];
    if (s.plain) {
      std::vector<ImVec2> points;
      for (const float2 q : s.points) {
        points.push_back(at(q));
      }
      dl->AddPolyline(points.data(), int(points.size()), tile_color(s.color), ImDrawFlags_None, s.widths[0] * 2.0f);
      continue;
    }
    TileLine &line = kept[i];
    if (line.vertices.empty() || line.points != s.points || line.widths != s.widths || line.opacity != s.opacity ||
        !(line.color == s.color))
    {
      line.points = s.points;
      line.widths = s.widths;
      line.opacity = s.opacity;
      line.color = s.color;
      line.vertices = ink_line_vertices(s.points, s.widths, s.color, s.opacity.empty() ? nullptr : &s.opacity);
    }
    ink_line_put(dl, line.vertices, a);
  }
  for (const TileDot &d : pic.dots) {
    if (d.square) {
      dl->AddRectFilled(at(d.c) - ImVec2(d.r, d.r), at(d.c) + ImVec2(d.r, d.r), tile_color(d.color));
    }
    else {
      dl->AddCircleFilled(at(d.c), d.r, tile_color(d.color));
    }
  }
}

const std::vector<DrawShelfTool> &draw_shelf_tools()
{
  static const std::vector<DrawShelfTool> tools = {
      {"Stroke Pen", DrawMode::Freehand}, {"Stroke Eraser", DrawMode::StrokeEraser},
      {"Fill Pen", DrawMode::FillPen},    {"Fill Eraser", DrawMode::FillEraser},
      {"Vector Trimmer", DrawMode::Trimmer}, {"Bezier Pen", DrawMode::Pen},
  };
  return tools;
}

const DrawPreset *draw_shelf_pen(const ToolSettings &ts, DrawMode mode)
{
  if (ts.draw_mode == mode) {
    if (const DrawPreset *now = draw_preset_find(ts.draw_preset); now && now->mode == mode) {
      return now;
    }
  }
  if (const auto last = ts.draw_kind_preset.find(int(mode)); last != ts.draw_kind_preset.end()) {
    if (const DrawPreset *p = draw_preset_find(last->second); p && p->mode == mode) {
      return p;
    }
  }
  for (const DrawPreset &p : draw_presets()) {
    if (p.mode == mode && (mode != DrawMode::Freehand || p.name == "Ink")) {
      return &p;
    }
  }
  return nullptr;
}

static std::string tile_tooltip(const ToolSettings &ts, const DrawShelfTool &tool, const DrawPreset &p)
{
  if (p.mode == DrawMode::Pen) {
    return std::string(tool.name) + "\nClick to add points along a curve, drag to place each";
  }
  if (p.mode == DrawMode::FillEraser) {
    return std::string(tool.name) + "\nCuts the brushed area out of fills; lines stay";
  }
  if (p.mode == DrawMode::StrokeEraser) {
    return std::string(tool.name) + "\nCuts lines where brushed; fills stay";
  }
  if (p.mode == DrawMode::Trimmer) {
    return std::string(tool.name) + "\nErases the touched piece, out to the nearest crossings";
  }
  InkSettings ink;
  BrushSettings brush;
  float line_width = 0.0f;
  preset_now(ts, p, &ink, &line_width, &brush);
  std::string text = tool.name;
  if (p.mode == DrawMode::Freehand) {
    /* The Stroke Pen draws by its brush: its stabilizer window, dynamics and tapers. */
    const BrushDynamics &size = brush.dynamics[BrushDynamic::Size];
    const bool tapered =
        (brush.taper_on &&
         (brush.taper_kind == 0   ? brush.draw_start_taper > 0.0f || brush.draw_end_taper > 0.0f :
          brush.taper_kind == 1   ? brush.taper_start_length > 0.0f || brush.taper_end_length > 0.0f :
                                    brush.taper_start_share > 0.0f || brush.taper_end_share > 0.0f)) ||
        (brush.fade_on && brush.fade_length > 0.0f);
    text += " (" + p.name + ")\n";
    text += brush.stabilize_window > 0 ? "Stabilization " + std::to_string(brush.stabilize_window) :
                                         std::string("No stabilization");
    text += size[BrushInput::Pressure].on ? ", width from pressure" : "";
    text += size[BrushInput::Speed].on ? ", width from speed" : "";
    text += size[BrushInput::Tilt].on ? ", width from tilt" : "";
    text += tapered ? ", tapered" : "";
    text += brush.draw_follow_pen ? ", stamps follow the pen" : "";
    if (preset_changed(ts, p)) {
      text += "\nChanged (right-click to reset)";
    }
    return text;
  }
  text += "\n";
  text += p.mode == DrawMode::FillPen ? "Paints fills, joining those of the same colour. " : "";
  text += ink.stabilization > 0.0f ? "Stabilization " + std::to_string(int(std::lround(ink.stabilization * 100.0f))) + "%" :
                                      std::string("No stabilization");
  text += ink.use_pressure ? ", width from pressure" : "";
  text += ink.speed_width != 0.0f ? ", width from speed" : "";
  text += ink.tilt_width > 0.0f ? ", width from tilt" : "";
  text += ink.taper_start > 0.0f || ink.taper_end > 0.0f || ink.opacity_taper_start > 0.0f ||
                  ink.opacity_taper_end > 0.0f
              ? ", tapered"
              : "";
  text += ink.follow_pen ? ", stamps follow the pen" : "";
  if (preset_changed(ts, p)) {
    text += "\nChanged (right-click to reset)";
  }
  return text;
}

/* The tiles, in rows of `width`. True when one was picked. */
static bool preset_tiles(Context &C, ShelfState &shelf, float width)
{
  ToolSettings &ts = C.wm->tool_settings;
  bool picked = false;
  ImDrawList *dl = ImGui::GetWindowDrawList();
  const float size = shelf_tile_size(shelf), th = shelf_tile_height(shelf), gap = 8.0f;
  const ImVec2 start = ImGui::GetCursorScreenPos() + ImVec2(gap, 6.0f);
  const int per_row = std::max(1, int((width - gap) / (size + gap)));
  const std::vector<DrawShelfTool> &tools = draw_shelf_tools();
  static std::string menu_preset;
  int count = 0;
  for (const DrawShelfTool &tool : tools) {
    const DrawPreset *pen = draw_shelf_pen(ts, tool.mode);
    if (!pen) {
      continue;
    }
    const DrawPreset &p = *pen;
    const int k = count++;
    const ImVec2 at = start + ImVec2(float(k % per_row) * (size + gap), float(k / per_row) * (th + gap));
    ImGui::SetCursorScreenPos(at);
    ImGui::PushID(k);
    const bool clicked = ImGui::InvisibleButton("##tile", ImVec2(size, th));
    const bool hovered = ImGui::IsItemHovered();
    const ImVec2 a = at, b = at + ImVec2(size, size);
    const bool active = ts.draw_mode == tool.mode;
    shelf_tile_box(dl, a, b, active, hovered);
    tile_picture(dl, ts, p, a, b);
    shelf_tile_name(dl, a, b, tool.name, active);
    const bool changed = preset_changed(ts, p);
    if (changed) {
      dl->AddCircleFilled(ImVec2(b.x - size * 0.1f, a.y + size * 0.1f), size * 0.045f, COL_CHANGED);
    }
    if (hovered) {
      ImGui::SetTooltip("%s", tile_tooltip(ts, tool, p).c_str());
    }
    if (clicked) {
      operator_call(C, "draw.preset_load", {{"name", p.name}});
      picked = true;
    }
    if (changed && hovered && ImGui::IsMouseReleased(ImGuiMouseButton_Right)) {
      menu_preset = p.name;
      ImGui::OpenPopup("##tile_menu");
    }
    if (ImGui::BeginPopup("##tile_menu")) {
      if (ImGui::MenuItem(("Put Back \"" + menu_preset + "\"").c_str())) {
        operator_call(C, "draw.preset_reset", {{"name", menu_preset}});
      }
      ImGui::EndPopup();
    }
    ImGui::PopID();
  }
  /* Room for the rows, so the shelf scrolls. */
  const int rows = (count + per_row - 1) / per_row;
  ImGui::SetCursorScreenPos(start + ImVec2(0, float(std::max(rows, 1)) * (th + gap)));
  ImGui::Dummy(ImVec2(1, 1));
  return picked;
}

ShelfTiles shelf_tiles_seen(int count, int per_row, float row_height, float scrolled, float view_height)
{
  ShelfTiles r;
  if (count <= 0 || per_row <= 0 || !(row_height > 0.0f) || !(view_height > 0.0f)) {
    return r;
  }
  /* Every row any part of which is in view: the one the view's top is in, to the one its bottom is in. */
  const int first_row = std::max(0, int(std::floor(scrolled / row_height)));
  const int last_row = std::max(first_row, int(std::floor((scrolled + view_height) / row_height)));
  r.first = std::min(count, first_row * per_row);
  r.end = std::min(count, (last_row + 1) * per_row);
  return r;
}

void draw_presets_popup(Context &C)
{
  static ShelfState popup;
  ImGui::SetNextWindowSize(ImVec2(ImGui::GetFrameHeight() * 24.0f, 0.0f));
  if (!ImGui::BeginPopup("##draw_presets")) {
    return;
  }
  ui_popover_escape();
  const float rows = std::min(3.0f, std::ceil(float(draw_shelf_tools().size()) /
                                              std::max(std::floor(ImGui::GetContentRegionAvail().x /
                                                                  (shelf_tile_size(popup) + 8.0f)),
                                                       1.0f)));
  const float height = rows * (shelf_tile_height(popup) + 8.0f) + 8.0f;
  ImGui::PushStyleColor(ImGuiCol_ChildBg, ui_col(UiColor::ShelfBack));
  if (ImGui::BeginChild("##tiles", ImVec2(0.0f, height), ImGuiChildFlags_None)) {
    if (preset_tiles(C, popup, ImGui::GetContentRegionAvail().x)) {
      ImGui::CloseCurrentPopup();
    }
  }
  ImGui::EndChild();
  ImGui::PopStyleColor();
  ImGui::EndPopup();
}

}  // namespace oanim
