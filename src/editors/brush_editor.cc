#define IMGUI_DEFINE_MATH_OPERATORS
#include "editors/brush_editor.hh"

#include <algorithm>
#include <chrono>
#include <cmath>
#include <cstring>
#include <limits>
#include <map>
#include <memory>
#include <functional>
#include <optional>
#include <string>
#include <vector>

#include "core/log.hh"
#include "imgui.h"
#include "imgui_internal.h"
#include "imgui_stdlib.h"
#include <SDL3/SDL_opengl.h>

#include "assets/asset_library.hh"
#include "assets/brush_pack.hh"
#include "assets/brush_presets.hh"
#include "assets/brushes.hh"
#include "data/document.hh"
#include "anim/animation.hh"
#include "data/ink_stroke.hh"
#include "editors/brush_pack_window.hh"
#include "editors/brush_pad.hh"
#include "editors/color_picker.hh"
#include "editors/ui.hh"
#include "gpu/brush_dynamics.hh"
#include "gpu/gl.hh"
#include "gpu/scene_renderer.hh"
#include "gpu/traced_line.hh"
#include "ui/icons.hh"
#include "ui/theme.hh"
#include "io/oanim_file.hh"
#include "ops/edit_ops.hh"
#include "ops/operator.hh"
#include "ops/undo.hh"
#include "wm/context.hh"
#include "wm/pen_input.hh"
#include "ui/ui_colors.hh"

namespace oanim {

static constexpr float DEG = 3.14159265f / 180.0f;
static constexpr const char *WINDOW_ID = "###oanim_brush_settings";

/* The panel's colours, in the app's greys: the list and settings on the panel, the preview in a
 * darker well, the picked section lighter. */
#define WELL_BG ui_col(UiColor::CardWell)
#define CARD_BG ui_col(UiColor::Card)
#define CARD_HOVER ui_col(UiColor::CardHover)
#define CARD_PICKED ui_col(UiColor::AccentCard)
#define MISSING_TEXT ui_col(UiColor::BrushSettingsMissing)

/* ------------------------------------------------------------------------------------------------
 * Preview strokes: an S-shaped line painted with the settings, as paint apps preview a
 * brush, drawn as a pen draws it (editors/brush_pad.hh); the window's own preview the scratch pad's
 * stroke. Each has a renderer of its own (the Brushes tab shows many at once) and is drawn again
 * only when what it shows changes. */

/* Reading a library's shapes from disk and drawing a preview with each take a while (a second or more for
 * a few hundred), so the tip grid and the Brushes tab do a few at a time: about this many milliseconds of
 * a frame, the rest on later frames. */
static constexpr double LOAD_MS_PER_FRAME = 8.0;

static bool load_allowed()
{
  static int frame = -1;
  static std::chrono::steady_clock::time_point start;
  const int now_frame = ImGui::GetFrameCount();
  if (now_frame != frame) {
    frame = now_frame;
    start = std::chrono::steady_clock::now();
    return true;
  }
  return std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - start).count() <
         LOAD_MS_PER_FRAME;
}

namespace {

struct Preview {
  std::unique_ptr<SceneRenderer> renderer;
  std::string signature;
  unsigned int texture = 0;
  int used_frame = 0;
};

std::map<std::string, Preview> &previews()
{
  static std::map<std::string, Preview> p;
  return p;
}

}  // namespace

/* A colour as ImGui keeps it (ABGR) as 0xRRGGBB, for a preview painted onto it. */
static unsigned int rgb_of(ImU32 c)
{
  return ((c & 0xffu) << 16) | (c & 0xff00u) | ((c >> 16) & 0xffu);
}

/* Brush Preview as a colour to draw a preview's line in. */
static Color preview_ink()
{
  const uint32_t rgb = ui_rgb(UiColor::BrushSettingsPreview);
  return Color{float((rgb >> 16) & 0xff) / 255.0f, float((rgb >> 8) & 0xff) / 255.0f, float(rgb & 0xff) / 255.0f, 1.0f};
}

/* The style a preview draws with: the drawing colour swapped for Brush Preview, so a brush that follows it shows on
 * the theme's cards whatever colour is being drawn with (the scratch pad keeps the real one). */
static Style preview_style(const Style &style)
{
  Style s = style;
  s.line = preview_ink();
  return s;
}

/* Test hook: the line colour a preview draws a brush that follows the drawing colour in, 0xRRGGBB. */
unsigned int brush_preview_line_rgb()
{
  const Color c = preview_style(Style{}).line;
  return (unsigned(std::lround(c.r * 255.0f)) << 16) | (unsigned(std::lround(c.g * 255.0f)) << 8) |
         unsigned(std::lround(c.b * 255.0f));
}

/* `can_wait`: when this frame has done its share (load_allowed), keep showing what it showed (nothing, the
 * first time) and draw it on a later frame. `pad`: the scratch pad's stroke, if one is drawn on it. */
static unsigned int preview_texture(const std::string &key, const BrushSettings &settings, const Style &style,
                                    int width, int height, unsigned int background_rgb, bool can_wait,
                                    bool pad = false)
{
  Preview &p = previews()[key];
  p.used_frame = ImGui::GetFrameCount();
  const bool own = pad && !brush_pad_samples().empty();
  char extra[160];
  std::snprintf(extra, sizeof(extra), "|%dx%d|%.3f,%.3f,%.3f|%d|%x|%llu", width, height, style.line.r, style.line.g,
                style.line.b, brush_find(settings.name) ? 1 : 0, background_rgb,
                own ? (unsigned long long)brush_pad_revision() : 0ull);
  const std::string signature = brush_settings_to_json(settings) + extra;
  if ((p.texture && p.signature == signature) || (can_wait && !load_allowed())) {
    return p.texture;
  }
  Document doc;
  doc.width = width;
  doc.height = height;
  doc.frame_current = 0;
  Layer &layer = document_add_layer(doc, LayerType::Vector, "Preview");
  /* Nothing to draw (a stroke of a dot too small to see): the well empty. */
  if (!brush_pad_drawing(settings, style, own ? &brush_pad_samples() : nullptr, width, height, layer.drawing))
  {
    layer.drawing = VectorDrawing();
  }
  if (!p.renderer) {
    p.renderer = std::make_unique<SceneRenderer>();
  }
  const float scale = float(height) * 0.5f;
  const Transform2D to_pixels{scale, 0, 0, scale, float(width) * 0.5f, float(height) * 0.5f};
  const Color background{float((background_rgb >> 16) & 0xff) / 255.0f, float((background_rgb >> 8) & 0xff) / 255.0f,
                         float(background_rgb & 0xff) / 255.0f, 1.0f};
  p.texture = p.renderer->render(doc, width, height, to_pixels, 24, 8, &background);
  p.signature = signature;
  return p.texture;
}

/* The taper bar's line, `width` x `height` pixels: straight through the middle and `thick` pixels across, drawn with
 * the brush (its stamps, spacing, grain and the rest) in a light grey, as tapered and faded as taper_bar_widths says. */
static unsigned int taper_line_texture(const BrushSettings &settings, int width, int height, float thick)
{
  Preview &p = previews()["taper_bar"];
  p.used_frame = ImGui::GetFrameCount();
  char extra[64];
  const Color ink = preview_ink();
  const unsigned int back = rgb_of(WELL_BG);
  std::snprintf(extra, sizeof(extra), "|%dx%d|%.2f|%d|%.3f,%.3f,%.3f|%x", width, height, thick,
                brush_find(settings.name) ? 1 : 0, ink.r, ink.g, ink.b, back);
  const std::string signature = brush_settings_to_json(settings) + extra;
  if (p.texture && p.signature == signature) {
    return p.texture;
  }
  std::vector<float> widths, opacities;
  taper_bar_widths(settings, float(width), thick, widths, opacities);
  Document doc;
  doc.width = width;
  doc.height = height;
  doc.frame_current = 0;
  Layer &layer = document_add_layer(doc, LayerType::Vector, "Taper");
  VectorDrawing &drawing = layer.drawing;
  const float scale = float(height) * 0.5f;
  /* A point every other column: the taper's tip as fine as the bar shows it. */
  Curve curve;
  const int n = int(widths.size());
  for (int i = 0; i < n; i += (i + 2 < n ? 2 : 1)) {
    curve.points.push_back({drawing_add_point(drawing, float2((float(i) + 0.5f - float(width) * 0.5f) / scale, 0.0f))});
    drawing.points.back().radius = widths[size_t(i)];
    drawing.points.back().opacity = opacities[size_t(i)];
    if (i + 1 == n) {
      break;
    }
  }
  if (curve.points.size() < 2) {
    return p.texture;
  }
  drawing.curves.push_back(curve);
  Shape shape;
  shape.has_fill = false;
  shape.style.brush = settings;
  brush_tip_required(shape.style.brush);
  shape.style.line = ink;
  shape.style.line_width = thick / scale;
  for (int i = 0; i < curve.segment_count(); i++) {
    shape.edges.push_back({0, i});
  }
  drawing.shapes.push_back(shape);
  if (!p.renderer) {
    p.renderer = std::make_unique<SceneRenderer>();
  }
  const Transform2D to_pixels{scale, 0, 0, scale, float(width) * 0.5f, float(height) * 0.5f};
  const Color background{float((back >> 16) & 0xff) / 255.0f, float((back >> 8) & 0xff) / 255.0f,
                         float(back & 0xff) / 255.0f, 1.0f};
  p.texture = p.renderer->render(doc, width, height, to_pixels, 24, 8, &background);
  p.signature = signature;
  return p.texture;
}

/* A preview drawn into a..b (no item); see preview_texture for `can_wait`. */
static void preview_draw(ImDrawList *dl, const std::string &key, const BrushSettings &settings, const Style &style,
                         ImVec2 a, ImVec2 b, unsigned int background_rgb, float alpha = 1.0f, bool can_wait = false)
{
  const ImVec2 size = b - a;
  /* Painted onto the colour under it (a card's, hovered or picked), so it has no background of its own; one picture
   * kept per colour, so hovering a card doesn't paint it again. */
  char under[16];
  std::snprintf(under, sizeof(under), "#%06x", background_rgb & 0xffffffu);
  const unsigned int texture = preview_texture(key + under, settings, style, std::max(int(size.x), 1),
                                               std::max(int(size.y), 1), background_rgb, can_wait);
  if (texture) {
    /* The render is bottom-up. */
    dl->AddImage(ImTextureRef(ImTextureID(intptr_t(texture))), a, b, ImVec2(0, 1), ImVec2(1, 0),
                 IM_COL32(255, 255, 255, int(alpha * 255.0f)));
  }
}

void brush_sample_draw(ImDrawList *dl, const std::string &key, const BrushSettings &settings, ImVec2 a, ImVec2 b,
                       unsigned int under, float alpha)
{
  preview_draw(dl, "sample:" + key, settings, preview_style(Style{}), a, b, rgb_of(under), alpha, true);
}

/* Previews not drawn for a while give their renderer back. */
static void previews_trim()
{
  const int frame = ImGui::GetFrameCount();
  std::erase_if(previews(), [frame](const auto &item) { return frame - item.second.used_frame > 600; });
}

/* ------------------------------------------------------------------------------------------------
 * Stamps: a shape's first image, for the Brush Tip Shape grid. */

static GLuint thumbnail(const BrushImage &image)
{
  static std::map<uint64_t, GLuint> thumbnails;
  /* Stamps let go (a Custom falloff edited on) take their thumbnails with them. */
  static uint64_t dropped_cursor = 0;
  std::vector<uint64_t> dropped;
  brush_tip_images_dropped(dropped_cursor, dropped);
  for (const uint64_t id : dropped) {
    if (auto it = thumbnails.find(id); it != thumbnails.end()) {
      glDeleteTextures(1, &it->second);
      thumbnails.erase(it);
    }
  }
  if (auto it = thumbnails.find(image.id); it != thumbnails.end()) {
    return it->second;
  }
  GLuint texture = 0;
  glGenTextures(1, &texture);
  glBindTexture(GL_TEXTURE_2D, texture);
  glPixelStorei(GL_UNPACK_ALIGNMENT, 1);
  glTexImage2D(GL_TEXTURE_2D, 0, GL_RGBA8, image.width, image.height, 0, GL_RGBA, GL_UNSIGNED_BYTE,
               image.rgba.data());
  if (gl::GenerateMipmap) {
    gl::GenerateMipmap(GL_TEXTURE_2D);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_LINEAR_MIPMAP_LINEAR);
  }
  else {
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_LINEAR);
  }
  glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, GL_LINEAR);
  thumbnails[image.id] = texture;
  return texture;
}

/* A shape's stamp drawn in the box a..b, in `tint` (white on the dark grid for ink tips;
 * colour brushes in their colours). Nothing yet while its images wait to be read. */
static void stamp_image(ImDrawList *dl, const Brush &brush, const BrushSettings &settings, ImVec2 a, ImVec2 b)
{
  if (!brush.loaded && !brush.round_tip && !load_allowed()) {
    return;
  }
  const std::vector<BrushImage> &images = brush_tip_images(brush, settings);
  if (images.empty()) {
    return;
  }
  const BrushImage &image = images[0];
  const float pad = 4.0f, room_w = b.x - a.x - pad * 2.0f, room_h = b.y - a.y - pad * 2.0f;
  const float f = std::min(room_w, room_h) / float(std::max(image.width, image.height));
  const ImVec2 dim(image.width * f, image.height * f);
  const ImVec2 at(a.x + pad + (room_w - dim.x) * 0.5f, a.y + pad + (room_h - dim.y) * 0.5f);
  dl->AddImage(ImTextureRef(ImTextureID(intptr_t(thumbnail(image)))), at, at + dim, ImVec2(0, 0), ImVec2(1, 1),
               IM_COL32_WHITE);
}

/* One cell of the tip grid: the tip on dark grey, outlined blue when picked. Returns
 * true when clicked. */
static bool stamp_cell(const char *id, const Brush *brush, bool picked, float size, const char *tip)
{
  const ImVec2 a = ImGui::GetCursorScreenPos();
  const ImVec2 b(a.x + size, a.y + size);
  const bool clicked = ImGui::InvisibleButton(id, ImVec2(size, size));
  const bool hovered = ImGui::IsItemHovered();
  ImDrawList *dl = ImGui::GetWindowDrawList();
  dl->AddRectFilled(a, b, hovered ? CARD_HOVER : CARD_BG, 3.0f);
  if (!brush) {
    /* None: a solid line. */
    dl->AddLine(ImVec2(a.x + size * 0.22f, b.y - size * 0.3f), ImVec2(b.x - size * 0.22f, a.y + size * 0.3f),
                ui_col(UiColor::Text), std::max(2.0f, size * 0.07f));
  }
  else {
    /* Only the cells in view read their images. */
    if (ImGui::IsItemVisible()) {
      stamp_image(dl, *brush, brush->defaults, a, b);
    }
    if (brush->files.size() > 1 || brush->data.size() > 1) {
      /* Multi-brushes are marked with dots in the corner. */
      for (int i = 0; i < 3; i++) {
        dl->AddCircleFilled(ImVec2(a.x + 5.0f + float(i) * 4.0f, a.y + 5.0f), 1.4f, ui_col(UiColor::BrushSettingsMultiDots));
      }
    }
  }
  if (picked) {
    dl->AddRect(a, b, ui_col(UiColor::AccentOutline), 3.0f, 0, 2.0f);
  }
  if (hovered) {
    ImGui::SetTooltip("%s", tip);
  }
  return clicked;
}

void brush_preset_icon(ImDrawList *dl, ImVec2 a, ImVec2 b, unsigned int color)
{
  const float s = std::min(b.x - a.x, b.y - a.y);
  const ImVec2 c = (a + b) * 0.5f;
  const float knobs[3] = {0.18f, -0.2f, 0.06f};
  for (int i = 0; i < 3; i++) {
    const float x = std::floor(c.x + s * 0.24f * float(i - 1)) + 0.5f;
    dl->AddLine(ImVec2(x, c.y - s * 0.3f), ImVec2(x, c.y + s * 0.3f), color, 1.0f);
    const float ky = std::floor(c.y + s * knobs[i]);
    dl->AddRectFilled(ImVec2(x - s * 0.09f, ky - s * 0.06f), ImVec2(x + s * 0.09f, ky + s * 0.06f), color, 1.0f);
  }
}

/* ------------------------------------------------------------------------------------------------
 * The hovered preset, shown live on what the brush belongs to and taken back when the hover ends. */

namespace {

struct HoverWanted {
  bool set = false;
  BrushTarget target = BrushTarget::Shapes;
  std::string key;
  BrushPreset preset;
  BrushSettings original;
};

struct HoverShown {
  bool active = false;
  BrushTarget target = BrushTarget::Shapes;
  std::string key;
  /* What it replaced: the shapes' brushes (layer id, shape id), or the tool's. */
  struct Saved {
    uint64_t layer;
    uint64_t shape;
    BrushSettings brush;
  };
  std::vector<Saved> shapes;
  BrushSettings tool;
  /* It is the Fill Pen's. */
  bool fill = false;
  /* The brush the window showed before the hover, for marking its preset. */
  BrushSettings original;
};

HoverWanted g_wanted;
HoverShown g_shown;

}  // namespace

static void hover_restore(Context &C)
{
  if (!g_shown.active) {
    return;
  }
  if (g_shown.target == BrushTarget::Tool) {
    ToolSettings &ts = C.wm->tool_settings;
    (g_shown.fill ? ts.fill_brush : ts.style.brush) = g_shown.tool;
  }
  else if (C.document) {
    for (const HoverShown::Saved &saved : g_shown.shapes) {
      if (Layer *layer = layer_find(*C.document, saved.layer)) {
        const int s = drawing_shape_index(layer->drawing, saved.shape);
        if (s >= 0) {
          layer->drawing.shapes[size_t(s)].style.brush = saved.brush;
        }
      }
    }
  }
  g_shown = {};
}

/* A preset's settings on what has `current`: a missing shape keeps the current one (as loading
 * does). */
static BrushSettings preset_applied(const BrushPreset &preset, const BrushSettings &current)
{
  BrushSettings b = preset.settings;
  b.preset = preset.name;
  if (!b.name.empty() && !brush_find(b.name)) {
    b.name = current.name;
  }
  /* The Draw tool's, kept by each line: never a preset's. */
  b.stay_inside_line_art = current.stay_inside_line_art;
  return b;
}

static void hover_show(Context &C, const HoverWanted &wanted)
{
  HoverShown shown;
  shown.active = true;
  shown.target = wanted.target;
  shown.key = wanted.key;
  shown.original = wanted.original;
  if (wanted.target == BrushTarget::Tool) {
    BrushSettings &brush = tool_brush(C.wm->tool_settings);
    shown.tool = brush;
    shown.fill = tool_brush_is_fill(C.wm->tool_settings);
    brush = preset_applied(wanted.preset, brush);
  }
  else {
    for (Layer *layer : editable_layers(C)) {
      const std::vector<bool> selected = drawing_selected_shapes(layer->drawing);
      for (size_t s = 0; s < selected.size(); s++) {
        if (selected[s]) {
          Shape &shape = layer->drawing.shapes[s];
          shown.shapes.push_back({layer->id, shape.id, shape.style.brush});
          shape.style.brush = preset_applied(wanted.preset, shape.style.brush);
        }
      }
    }
  }
  g_shown = std::move(shown);
}

void brush_hover_take_off(Context &C)
{
  hover_restore(C);
}

void brush_editor_frame_end(Context &C)
{
  if (g_wanted.set) {
    if (!g_shown.active || g_shown.key != g_wanted.key || g_shown.target != g_wanted.target) {
      hover_restore(C);
      hover_show(C, g_wanted);
    }
  }
  else {
    hover_restore(C);
  }
  g_wanted = {};
  previews_trim();
}

/* ------------------------------------------------------------------------------------------------
 * Names. */

static const BrushPreset *preset_named(const Document &doc, const std::string &name)
{
  for (const BrushPreset &p : doc.brush_presets) {
    if (p.name == name) {
      return &p;
    }
  }
  return library_brush_preset_find(name);
}

/* The preset the brush matches (file presets first), or nullptr. */
static const BrushPreset *matching_preset(const Document &doc, const BrushSettings &brush)
{
  const BrushSettings bare = brush_settings_unnamed(brush);
  if (const BrushPreset *named = preset_named(doc, brush.preset); named && named->settings == bare) {
    return named;
  }
  for (const BrushPreset &p : doc.brush_presets) {
    if (p.settings == bare) {
      return &p;
    }
  }
  for (const BrushPreset &p : library_brush_presets()) {
    if (p.settings == bare) {
      return &p;
    }
  }
  return nullptr;
}

std::string brush_shown_name(const Document &doc, const BrushSettings &brush)
{
  if (const BrushPreset *matched = matching_preset(doc, brush)) {
    return matched->name;
  }
  /* A brush matching no preset (one edited since it was loaded, or never one) is Custom. */
  return brush.name.empty() ? std::string("Solid line") : std::string("Custom");
}

/* ------------------------------------------------------------------------------------------------
 * The window's state. */

namespace {

/* The Whole Stroke's sections (the brush's own), then, under the Brush Layers list, the picked brush layer's; Animation,
 * the brush's own, About and Watercolor Edge after them so the numbers Python opens sections by stay (the list shows them
 * in SECTION_ORDER). */
enum Section {
  SMOOTHING,
  BLEND_MODE,
  TAPER,
  FADE,
  WET,
  BLENDING,
  TIP,
  SHAPE_DYNAMICS,
  SCATTERING,
  COLOR_DYNAMICS,
  GRAIN,
  ANIMATION,
  ABOUT,
  WATER,
  SECTIONS
};

/* The list's order down the left. */
static constexpr int SECTION_ORDER[] = {SMOOTHING, BLEND_MODE, TAPER,          FADE,       WET,            WATER,
                                        ANIMATION, BLENDING,   TIP,            SHAPE_DYNAMICS, SCATTERING,
                                        COLOR_DYNAMICS, GRAIN, ABOUT};
static_assert(sizeof(SECTION_ORDER) / sizeof(SECTION_ORDER[0]) == SECTIONS);

/* A picture tip laid Stretched (BrushSettings::ribbon; the Round tip is always stamped). */
static bool tip_stretched(const BrushSettings &b)
{
  return b.ribbon && !b.name.empty() && b.name != BRUSH_ROUND_TIP;
}

/* Sections about the stamps: a solid line (no tip) has none of them. */
static bool section_stamps(int section)
{
  return section == SHAPE_DYNAMICS || section == SCATTERING || section == COLOR_DYNAMICS || section == GRAIN;
}

/* Sections that edit the picked brush layer rather than the whole brush. */
static bool section_per_layer(int section)
{
  return section >= BLENDING && section < ANIMATION;
}

/* Each section's name, what it holds (its rows' names, for the search) and the names it or its rows had before or have
 * elsewhere, so a search for them finds it. */
struct SectionInfo {
  const char *name;
  /* Settings used only as lines are drawn: the pen mark beside its name. */
  bool pen;
  const char *tip;
  std::vector<const char *> terms;
  std::vector<const char *> aliases;
};

static const SectionInfo &section_info(int section)
{
  static const SectionInfo infos[SECTIONS] = {
      {"Smoothing", true, "How the line is smoothed as it is drawn and once the pen lifts",
       {"Stabilization", "Settle", "Wobble Filter", "Expression", "Speed Scaling", "Sharpen Corners", "Post-Smoothing", "Match Screen Zoom",
        "Less When Slow"},
       {"Stroke", "Drawing", "Stabilizer"}},
      {"Blend Mode", false, "How the finished stroke is laid on the strokes and paint under it",
       {"Global Blend Mode"},
       {"Stroke", "Blend"}},
      {"Taper", true, "The line's start and end, thinner or fainter than its middle",
       {"Affects", "Measure In", "Start Taper", "End Taper", "Both Ends", "Start Shape", "End Shape", "Shape",
        "Same Start & End", "Shorter When Drawn Slowly"},
       {"Stroke", "Drawing", "Starting and Ending"}},
      {"Fade Out", true, "The line fades from its start to the tapers' minimum",
       {"Length", "Shape"},
       {"Stroke", "Drawing", "Fade", "Fade Length"}},
      {"Color Mixing", false, "The brush mixes with the paint under the line, on raster layers",
       {"Paint Mode", "Mix Colors In", "Pigment Light", "Color Pickup", "Own Color", "Stretch (Pull)", "Require Paint Under",
        "Blur Radius", "Blur Follows Size", "Smooth Blur", "Sample All Layers"},
       {"Wet Paint", "Raster Layers", "Smudge"}},
      {"Blending", false, "How the picked brush layer combines with the brush layers under it",
       {"Layer Blend Mode", "Affects"},
       {"Dual Tip", "Brush Layers", "Combine"}},
      {"Brush Tip", false, "The picked brush layer's stamp: shape, size, angle, edges, spacing",
       {"Stamp Shape", "Image Sequence", "List", "Image Mode", "Tip Color", "Drawing Size", "Line Opacity",
        "Scale With Brush Size", "Size", "Layer Opacity", "Angle", "Roundness", "Flip", "Hardness", "Anti-aliasing",
        "Minimum Width", "Detail", "Tip Mode", "Spacing", "Continuous Spraying", "Length", "Fit to Line", "Stamp Opacity",
        "Stamp Overlap"},
       {"Brush Tip Shape"}},
      {"Shape Along Stroke", false,
       "How the stamps' angle and size vary along the stroke",
       {"Follow Stroke Direction", "Turn Stamps With Pen Tilt", "Amount", "Angle Offset", "Angle Jitter",
        "Angle Drift", "Size Wave", "Wave Length"},
       {"Shape Dynamics", "Follow Pen Direction"}},
      {"Scattering", false, "The stamps spread off the line",
       {"Mode", "Scatter", "Both Axes", "Count", "Bias", "Fixed Places", "Particle Size",
        "Particle Size In", "Particle Density", "Spray Deviation", "Direction of Particle", "Fixed Pattern"},
       {"Spray", "Spraying Effect", "Particles"}},
      {"Color", false, "How each stamp's colour varies along the stroke",
       {"Layer Color", "Use Layer Color", "Strength", "Color Blend", "Hue Shift", "Saturation Shift",
        "Brightness Shift", "Change Every", "Line Hue Shift",
        "Line Saturation Shift", "Line Brightness Shift", "Line Layer Color"},
       {"Color Along Stroke", "Color Dynamics", "Colour", "Jitter"}},
      {"Grain", false, "The stamps printed through a paper's tooth",
       {"Pattern", "Scale", "Scale With Brush Size", "Rotation", "Randomize Offset Per Stroke", "Depth", "Blend Mode",
        "Placement", "Match Picture", "Apply Per", "Tone Adjustments", "Brightness", "Contrast", "Boost Contrast",
        "Invert Light & Dark"},
       {"Paper", "Texture"}},
      {"Animation", false,
       "How a vector line's stamps follow it as it is animated",
       {"Stamps When Animated", "Method", "New Stamps", "New Copies", "Carried", "Fade In", "Along the Stroke", "Draw Into Gaps", "Follow Points", "From", "Boil", "Every", "Variants", "Amount", "Shift",
        "Seed"},
       {"Stretch", "Stamping", "Stamps", "Animated Lines", "Open Lines", "Closed Shapes", "Grow", "Middle",
        "Fill In"}},
      {"About", false, "Who made the brush, and what others may do with it",
       {"Made By", "Licence"},
       {"Author", "Credit", "License", "Share"}},
      {"Watercolor Edge", false, "Paint gathers at the line's edges, as watercolour drying",
       {"Rim Unit", "Rim Width", "Edge Style", "Rim Opacity", "Rim Darkness", "Rim Blur", "Pool Strength",
        "Pool Vividness", "Gather Only When Pen Lifts", "Edge on Vector Lines"},
       {"Wet Paint", "Water Edge"}},
  };
  return infos[std::clamp(section, 0, SECTIONS - 1)];
}

struct WindowState {
  bool open = false;
  bool raise = false;
  BrushTarget target = BrushTarget::Shapes;
  int section = TIP;
  /* The brush layer the per-layer sections edit: 0 the base (the brush itself), 1 on the layers above it. */
  int layer = 0;
  /* A tab to switch to on the next frame (-1: stay). */
  int tab_request = -1;
  /* The search across the Brush Settings sections, and the section picked before it moved to the first one with a
   * match (-1: it didn't), gone back to when the search is cleared. */
  std::string find;
  int section_before_find = -1;
  /* A project preset being saved to a new category from its right-click menu. */
  std::string save_preset;
  std::string save_category;
  /* The tab shown (0 Brush Settings, 1 Brushes), the one the window is sized for (-1: not opened yet), and each one's
   * size, kept while the other shows. */
  int tab = 0, sized_tab = -1;
  ImVec2 tab_size[2];
};

WindowState g_window;

/* What the Draw tool draws with, to put back. */
struct DrawnWith {
  BrushSettings brush, fill_brush;
  bool fill_library = true;
  float line_width = 0.0f, opacity = 1.0f;
  bool library = true;
  DrawMode mode = DrawMode::Freehand;
  std::string pen;
  /* The Stroke Pen's pen picked last, if any was. */
  std::optional<std::string> freehand_pen;
};

/* A saved brush being edited: the window is its alone, with Save and Cancel, until one of them. The Draw tool draws with
 * it meanwhile, unless it's given another brush; then the edit goes on here alone. */
struct BrushEdit {
  bool on = false;
  /* The brush, where it is, and the name it is to have. */
  std::string from, name, group;
  bool library = false, builtin = false;
  /* The document it began in: a project's brush goes with its project (another's of its name isn't it). */
  uint64_t opened = 0;
  /* Its settings when the edit began, and now. */
  BrushSettings start, brush;
  bool on_tool = true;
  /* The tool brush it is on is the Fill Pen's (tool_brush), not the Stroke Pen's. */
  bool on_fill = false;
  DrawnWith before;
  /* What this session had changed its pen to on the shelf. */
  std::optional<ToolSettings::DrawPresetChanges> pen_changes;
  /* And every pen, by name. */
  std::map<std::string, ToolSettings::DrawPresetChanges> all_changes;
  /* The window as it was, gone back to. */
  bool window_open = false;
  BrushTarget target = BrushTarget::Tool;
  int tab = 0;
  /* Asked to close: at once with nothing changed, else once Save, Don't Save or Cancel is picked, `next` then done. */
  bool leave = false, asking = false;
  std::function<void(Context &)> next;
};

BrushEdit g_edit;

}  // namespace

void brush_window_open(BrushTarget target, bool presets, int section)
{
  if (g_edit.on) {
    g_edit.leave = true;
    g_edit.next = [=](Context &) { brush_window_open(target, presets, section); };
    g_window.raise = true;
    return;
  }
  if (presets) {
    g_window.tab_request = 1;
  }
  else if (section >= 0) {
    g_window.tab_request = 0;
    g_window.section = std::min(section, SECTIONS - 1);
  }
  g_window.open = true;
  g_window.raise = true;
  g_window.target = target;
}

/* Where the window's parts were drawn last, by name (tests). */
static std::map<std::string, ImVec4> g_brush_places;
static void brush_place_add(const std::string &name, ImVec2 min, ImVec2 max)
{
  static int frame = -1;
  if (frame != ImGui::GetFrameCount()) {
    frame = ImGui::GetFrameCount();
    g_brush_places.clear();
  }
  g_brush_places[name] = ImVec4(min.x, min.y, max.x, max.y);
}

const std::map<std::string, ImVec4> &brush_window_places()
{
  return g_brush_places;
}

static const char *target_arg(BrushTarget target)
{
  return target == BrushTarget::Tool ? "TOOL" : "SHAPES";
}

/* ------------------------------------------------------------------------------------------------
 * Fields: a label and a value (label right-aligned in its column). */

struct Edit {
  bool changed = false;
  bool done = false;
};

static void tooltip(const char *tip)
{
  if (tip && ImGui::IsItemHovered(ImGuiHoveredFlags_DelayNormal)) {
    ImGui::SetTooltip("%s", tip);
  }
}

/* ------------------------------------------------------------------------------------------------
 * The search across the sections, for rows: a row is shown while its name, or a name it
 * had, has the text in it, or its section's name does; a row found by its old name says so ("was Rendering"). */

/* Names a setting had before, or that painting apps often use, so a search for them finds it. */
static const std::vector<const char *> *row_aliases(const char *label)
{
  static const std::map<std::string, std::vector<const char *>> aliases = {
      {"Stamp Overlap", {"Paint Buildup", "Rendering"}},
      {"Stamp Opacity", {"Flow", "Opacity Jitter"}},
      {"Tip Color", {"Tip Colour"}},
      {"Image Mode", {"Tip Image Mode", "White"}},
      {"Image Sequence", {"Image Order"}},
      {"Particle Density", {"Density", "Count"}},
      {"Spray Deviation", {"Distribution", "Bias"}},
      {"Fixed Pattern", {"Fixed Places"}},
      {"Particle Size", {"Scatter Size"}},
      {"Direction of Particle", {"Particle Angle", "Particle Direction"}},
      {"Count", {"Density", "Particle Density", "Count Jitter"}},
      {"Bias", {"Distribution", "Spray Deviation"}},
      {"Fixed Places", {"Fixed Pattern"}},
      {"Measure In", {"Specify By"}},
      {"Shorter When Drawn Slowly", {"By Speed"}},
      {"Start Taper", {"Starting"}},
      {"End Taper", {"Ending"}},
      {"Both Ends", {"Ends"}},
      {"Stabilization", {"Amount"}},
      {"Speed Scaling", {"By Speed"}},
      {"Wobble Filter", {"Motion Filtering", "Steady"}},
      {"Post-Smoothing", {"Post Correction"}},
      {"Match Screen Zoom", {"By View"}},
      {"Less When Slow", {"By Speed"}},
      {"Turn Stamps With Pen Tilt", {"Follow Pen", "Turn Stamps", "Tilt"}},
      {"Angle Offset", {"Offset"}},
      {"Follow Stroke Direction", {"Follow the line's direction", "Align"}},
      {"Layer Color", {"Sub Color", "Sub Colour", "Sub Color Mix", "Color From"}},
      {"Color Blend", {"Layer Color Blend"}},
      {"Hue Shift", {"Hue Jitter"}},
      {"Saturation Shift", {"Saturation Jitter"}},
      {"Brightness Shift", {"Brightness Jitter", "Value"}},
      {"Change Every", {"Once Per Line"}},
      {"Layer Blend Mode", {"Dual Mode", "Combine Colour", "Mode"}},
      {"Paint Mode", {"Mode"}},
      {"Mix Colors In", {"Mix In", "Cone", "Mix Space"}},
      {"Pigment Light", {"Light"}},
      {"Rim Width", {"Size"}},
      {"Edge Style", {"Smooth"}},
      {"Rim Opacity", {"Opacity"}},
      {"Rim Darkness", {"Darkness"}},
      {"Rim Blur", {"Blur"}},
      {"Pool Strength", {"Strength"}},
      {"Pool Vividness", {"Vividness"}},
      {"Gather Only When Pen Lifts", {"When Lifted"}},
      {"Stretch (Pull)", {"Pull"}},
      {"Require Paint Under", {"Wetness", "Paint Density"}},
      {"Color Pickup", {"Strength", "Smudge With Pressure"}},
      {"Own Color", {"Paint Amount"}},
      {"Blur Radius", {"Blur"}},
      {"Anti-aliasing", {"Edge Softness", "Edges", "Antialiasing"}},
      {"Detail", {"Quality", "Resolution"}},
      {"Minimum Width", {"Keep 1 px Minimum", "At Least 1 Pixel"}},
      {"Tip Mode", {"Ribbon", "Stretch Along Stroke", "Stretched", "Stamped"}},
      {"Fit to Line", {"Whole Copies"}},
      {"Placement", {"Canvas", "Per Stamp", "Stretched"}},
      {"New Copies", {"Grow"}},
      {"Depth", {"Fill With Pressure", "Grain Pressure"}},
      {"Pattern", {"Picture"}},
      {"Scale With Brush Size", {"Follow Size"}},
      {"Randomize Offset Per Stroke", {"Offset Each Line"}},
      {"Apply Per", {"Each Stamp"}},
      {"Boost Contrast", {"Emphasize"}},
      {"Invert Light & Dark", {"Invert"}},
      {"Drawing Size", {"Size Jitter"}},
      {"Size", {"Size Jitter"}},
      {"Roundness", {"Roundness Jitter", "Thickness"}},
      {"Line Opacity", {"Drawing Opacity"}},
      {"Global Blend Mode", {"Blend Mode"}},
  };
  const auto it = aliases.find(label);
  return it == aliases.end() ? nullptr : &it->second;
}

static bool text_has(const char *text, const std::string &find)
{
  if (find.empty()) {
    return true;
  }
  const std::string t(text);
  return std::search(t.begin(), t.end(), find.begin(), find.end(), [](char a, char b) {
           return std::tolower(uint8_t(a)) == std::tolower(uint8_t(b));
         }) != t.end();
}

static std::string find_text()
{
  std::string f = g_window.find;
  const size_t a = f.find_first_not_of(' '), b = f.find_last_not_of(' ');
  return a == std::string::npos ? std::string() : f.substr(a, b - a + 1);
}

/* The old name the search found a row by, when not its own. */
static const char *alias_hit(const char *label, const std::string &find)
{
  if (find.empty() || !label || !label[0] || text_has(label, find)) {
    return nullptr;
  }
  if (const std::vector<const char *> *names = row_aliases(label)) {
    for (const char *name : *names) {
      if (text_has(name, find)) {
        return name;
      }
    }
  }
  return nullptr;
}

/* The section's own name or one it had has the search's text: every row in it is kept. */
static bool section_name_hit(int section, const std::string &find)
{
  const SectionInfo &info = section_info(section);
  if (find.empty() || text_has(info.name, find)) {
    return true;
  }
  return std::any_of(info.aliases.begin(), info.aliases.end(), [&](const char *a) { return text_has(a, find); });
}

/* How many of the section's rows the search finds (and 1 for its name): its count in the list. */
static int section_matches(int section, const std::string &find, bool layers_above)
{
  if (find.empty()) {
    return 0;
  }
  /* Blending is of brush layers above the base. */
  if (section == BLENDING && !layers_above) {
    return 0;
  }
  const SectionInfo &info = section_info(section);
  int count = section_name_hit(section, find) ? 1 : 0;
  for (const char *term : info.terms) {
    count += text_has(term, find) || alias_hit(term, find) ? 1 : 0;
  }
  return count;
}

/* Whether a row is shown: always without a search; with one, while its label (or `extra`, such as its options' names)
 * or its section's name is found. */
static bool row_kept(const char *label, const char *extra = nullptr)
{
  const std::string find = find_text();
  if (find.empty() || section_name_hit(g_window.section, find)) {
    return true;
  }
  return (label && label[0] && (text_has(label, find) || alias_hit(label, find))) ||
         (extra && extra[0] && (text_has(extra, find) || alias_hit(extra, find)));
}

static bool searching()
{
  return !find_text().empty();
}

/* The search's text in `text` drawn at `at` with its found part on a yellow ground (the mockup's highlight). */
static void text_found(ImDrawList *dl, ImVec2 at, ImU32 col, const char *text)
{
  const std::string find = find_text();
  if (!find.empty()) {
    const std::string t(text);
    const auto it = std::search(t.begin(), t.end(), find.begin(), find.end(), [](char a, char b) {
      return std::tolower(uint8_t(a)) == std::tolower(uint8_t(b));
    });
    if (it != t.end()) {
      const size_t from = size_t(it - t.begin());
      const float x0 = ImGui::CalcTextSize(text, text + from).x;
      const float x1 = ImGui::CalcTextSize(text, text + from + find.size()).x;
      dl->AddRectFilled(ImVec2(at.x + x0 - 1.0f, at.y - 1.0f), ImVec2(at.x + x1 + 1.0f, at.y + ImGui::GetTextLineHeight() + 1.0f),
                        ui_col(UiColor::SearchHit), 2.0f);
    }
  }
  dl->AddText(at, col, text);
}

/* ------------------------------------------------------------------------------------------------
 * Marks beside a row's name: the pen (settings used only as lines are drawn, never changed on lines drawn already),
 * Rendered view (settings a vector line shows only in Rendered view) and raster layers (settings only they have), each
 * the app's own icon with a tooltip. */

enum RowMark { MARK_PEN = 1, MARK_RENDERED = 2, MARK_RASTER = 4 };
static constexpr const char *PEN_TIP =
    "Applies as lines are drawn, not to lines already drawn";
static constexpr const char *RENDERED_TIP =
    "On vector layers, seen only in Rendered view (Z)";
static constexpr const char *RASTER_TIP = "Only on raster layers";
#define PEN_MARK_COLOR ui_col(UiColor::AccentText)
#define RASTER_MARK_COLOR ui_col(UiColor::BrushSettingsRasterMark)
#define RENDERED_MARK_COLOR ui_col(UiColor::BrushSettingsRenderedMark)

/* The marks the next row's name gets, and their tooltip if not the usual one. */
static int g_next_marks = 0;
static const char *g_next_marks_tip = nullptr;

static void marks_next(int marks, const char *tip = nullptr)
{
  g_next_marks = marks;
  g_next_marks_tip = tip;
}

static float mark_size()
{
  return std::round(ui_space(13.0f));
}

/* The marks' width, each with its gap after it. */
static float marks_width(int marks)
{
  const int n = ((marks & MARK_PEN) ? 1 : 0) + ((marks & MARK_RENDERED) ? 1 : 0) + ((marks & MARK_RASTER) ? 1 : 0);
  return float(n) * (mark_size() + std::round(ui_space(4.0f)));
}

/* Draws `marks` from `at` (the top left of a row's height `h`), each hovered showing its tooltip; returns where the
 * text after them goes. */
static float marks_draw(ImDrawList *dl, ImVec2 at, float h, int marks, const char *tip)
{
  const float s = mark_size(), gap = std::round(ui_space(4.0f));
  float x = at.x;
  const auto one = [&](int mark, const char *icon, ImU32 col, const char *usual) {
    if (!(marks & mark)) {
      return;
    }
    const ImVec2 c(std::round(x + s * 0.5f), std::round(at.y + h * 0.5f));
    ui_icon_centered(dl, icon, c, s, col);
    if (ImGui::IsMouseHoveringRect(ImVec2(x, at.y), ImVec2(x + s, at.y + h)) &&
        ImGui::IsWindowHovered(ImGuiHoveredFlags_AllowWhenBlockedByActiveItem | ImGuiHoveredFlags_AllowWhenDisabled))
    {
      ImGui::SetTooltip("%s", tip ? tip : usual);
    }
    x += s + gap;
  };
  one(MARK_PEN, "pen_mark", PEN_MARK_COLOR, PEN_TIP);
  one(MARK_RENDERED, "shading_rendered", RENDERED_MARK_COLOR, RENDERED_TIP);
  one(MARK_RASTER, "tab_raster", RASTER_MARK_COLOR, RASTER_TIP);
  return x;
}

/* ------------------------------------------------------------------------------------------------
 * Advanced (the button after the search): off, a section shows its simple rows, the settings most brushes are made
 * with, and any other row this brush has changed, marked with an orange dot, so a brush never draws in a way the window
 * can't show; on, every row. The search finds every row either way, a hidden one's name greyed. Only the settings
 * tab's sections (g_levels_on); Properties and the header's rows show whole. The button is the window's, saved in
 * Preferences. */

static bool g_levels_on = false;
static void heading_pending_draw();

static bool advanced_shown()
{
  return !g_levels_on || preferences().brush_settings_advanced;
}

/* The rows shown with Advanced off, by section and the name the row is found by (a checkbox's own name). */
static bool row_simple(int section, const char *label)
{
  struct Simple {
    int section;
    const char *label;
  };
  static const Simple rows[] = {
      {SMOOTHING, "Stabilization"},
      {TAPER, "Start Taper"}, {TAPER, "End Taper"}, {TAPER, "Both Ends"}, {TAPER, "Same Start & End"},
      {FADE, "Length"},
      {WET, "Paint Mode"}, {WET, "Color Pickup"},
      {WATER, "Rim Width"}, {WATER, "Edge Style"}, {WATER, "Rim Opacity"}, {WATER, "Pool Strength"},
      {WATER, "Edge on Vector Lines"},
      {BLENDING, "Layer Blend Mode"},
      {TIP, "Stamp Shape"}, {TIP, "Image Sequence"}, {TIP, "List"}, {TIP, "Drawing Size"}, {TIP, "Line Opacity"},
      {TIP, "Size"}, {TIP, "Layer Opacity"}, {TIP, "Angle"}, {TIP, "Hardness"}, {TIP, "Tip Mode"}, {TIP, "Spacing"},
      {SHAPE_DYNAMICS, "Follow Stroke Direction"}, {SHAPE_DYNAMICS, "Angle Jitter"},
      {SCATTERING, "Mode"}, {SCATTERING, "Scatter"}, {SCATTERING, "Count"},
      {COLOR_DYNAMICS, "Use Layer Color"}, {COLOR_DYNAMICS, "Layer Color"}, {COLOR_DYNAMICS, "Strength"},
      {GRAIN, "Pattern"}, {GRAIN, "Scale"}, {GRAIN, "Depth"},
      {ANIMATION, "Method"}, {ANIMATION, "Boil"},
      {ABOUT, "Made By"}, {ABOUT, "Licence"},
  };
  for (const Simple &row : rows) {
    if (row.section == section && std::strcmp(row.label, label) == 0) {
      return true;
    }
  }
  return false;
}

/* A brush as it is made new: what a row's value is held to, to tell whether this brush changed it. */
static const BrushSettings &brush_fresh()
{
  static const BrushSettings fresh;
  return fresh;
}

/* The value the next row edits (row_value) and the name it is found by, read by row_shown; `g_row_forced` a row whose
 * value is worked out (a jitter read from its dynamics) and changed. */
static const void *g_row_value = nullptr;
static size_t g_row_size = 0;
static const char *g_row_key = nullptr;
static bool g_row_forced = false;
/* The brushes the section being drawn edits: the whole brush and the picked brush layer. */
static const BrushSettings *g_row_brushes[2] = {nullptr, nullptr};
/* The next row's state for its label: shown only because this brush changed it (the orange dot), or only because the
 * search found it (greyed). */
static bool g_next_kept = false;
static bool g_next_found = false;
/* Rows Advanced hid in the section drawn, counted for its "more with Advanced" line. */
static int g_rows_hidden = 0;
/* The rows the last drawn section hid and the rows it drew, each "label" or "label*" (shown only because changed) or
 * "label?" (only because the search found it), for tests (_oanim.brush_settings_rows). */
static int g_rows_drawn_hidden = 0;
static std::vector<std::string> g_rows_drawn, g_rows_drawing;

template<typename T> static void row_value(const T &value, const char *key = nullptr)
{
  g_row_value = &value;
  g_row_size = sizeof(T);
  g_row_key = key;
}

/* Whether the value row_value named differs from a new brush's at the same place. */
static bool row_value_changed()
{
  if (!g_row_value) {
    return false;
  }
  const char *at = static_cast<const char *>(g_row_value);
  for (const BrushSettings *b : g_row_brushes) {
    const char *from = reinterpret_cast<const char *>(b);
    if (b && at >= from && at + g_row_size <= from + sizeof(BrushSettings)) {
      return std::memcmp(at, reinterpret_cast<const char *>(&brush_fresh()) + (at - from), g_row_size) != 0;
    }
  }
  return false;
}

/* A row's label column: "was …" when the search found it by an old name, its marks, then its name, right-aligned
 * against its field; then the cursor in the value column, the field as wide as it. */
static void label_cell(const char *label)
{
  const int marks = g_next_marks;
  const char *marks_tip = g_next_marks_tip;
  const bool kept = g_next_kept, found = g_next_found;
  g_next_marks = 0;
  g_next_marks_tip = nullptr;
  g_next_kept = g_next_found = false;
  heading_pending_draw();
  g_rows_drawing.push_back(std::string(label) + (kept ? "*" : found ? "?" : ""));
  ImGui::TableNextRow();
  ImGui::TableSetColumnIndex(0);
  ImGui::AlignTextToFramePadding();
  const std::string find = find_text();
  const char *was = alias_hit(label, find);
  std::string was_text = was ? std::string("was ") + was : std::string();
  const float gap = std::round(ui_space(4.0f));
  const float label_w = ImGui::CalcTextSize(label).x;
  const float was_w = was ? ImGui::CalcTextSize(was_text.c_str()).x + gap : 0.0f;
  const float dot_w = kept ? std::round(ui_space(10.0f)) : 0.0f;
  const float total = was_w + marks_width(marks) + dot_w + label_w;
  const float h = ImGui::GetFrameHeight();
  const ImVec2 cell = ImGui::GetCursorScreenPos();
  const float room = ImGui::GetContentRegionAvail().x;
  ImVec2 at(cell.x + std::max(0.0f, room - total), cell.y);
  ImDrawList *dl = ImGui::GetWindowDrawList();
  const float text_y = std::round(cell.y + (h - ImGui::GetTextLineHeight()) * 0.5f);
  if (was) {
    const ImVec2 was_at(at.x, text_y);
    dl->AddText(was_at, ImGui::GetColorU32(ImGuiCol_TextDisabled), "was ");
    text_found(dl, was_at + ImVec2(ImGui::CalcTextSize("was ").x, 0.0f), ui_col(UiColor::BrushSettingsWasText), was);
    if (ImGui::IsMouseHoveringRect(was_at, was_at + ImVec2(was_w, ImGui::GetTextLineHeight()))) {
      ImGui::SetTooltip("Found by its other name");
    }
    at.x += was_w;
  }
  at.x = marks_draw(dl, at, h, marks, marks_tip);
  if (kept) {
    /* An Advanced setting shown with Advanced off because this brush changed it. */
    dl->AddCircleFilled(ImVec2(std::round(at.x + 3.0f), std::round(at.y + h * 0.5f)), 3.0f,
                        ui_col(UiColor::BrushSettingsChangedDot));
    at.x += dot_w;
  }
  text_found(dl, ImVec2(at.x, text_y),
             found ? ImGui::GetColorU32(ImGuiCol_TextDisabled) : kept ? ui_col(UiColor::BrushSettingsKeptText)
                                                                     : ImGui::GetColorU32(ImGuiCol_Text),
             label);
  if ((kept || found) && ImGui::IsMouseHoveringRect(ImVec2(at.x - dot_w, cell.y), ImVec2(at.x + label_w, cell.y + h))) {
    ImGui::SetTooltip("%s", kept ? "An Advanced setting, shown because this brush changes it"
                                 : "An Advanced setting, shown because the search found it");
  }
  ImGui::Dummy(ImVec2(std::min(total, room), h));
  ImGui::TableSetColumnIndex(1);
  ImGui::SetNextItemWidth(-1);
}

/* row_kept and Advanced (row_simple, row_value_changed), letting go of the marks meant for a row left out. */
static bool row_shown(const char *label, const char *extra = nullptr)
{
  const char *key = g_row_key ? g_row_key : label && label[0] ? label : extra;
  const bool changed = g_row_forced || row_value_changed();
  g_row_value = nullptr;
  g_row_key = nullptr;
  g_row_forced = false;
  if (row_kept(label, extra)) {
    if (advanced_shown() || !key || row_simple(g_window.section, key)) {
      return true;
    }
    if (changed) {
      g_next_kept = true;
      return true;
    }
    if (searching()) {
      g_next_found = true;
      return true;
    }
    g_rows_hidden++;
  }
  g_next_marks = 0;
  g_next_marks_tip = nullptr;
  return false;
}

/* A field shown in other units (degrees, percent). */
static void drag_scaled(Edit &r, const char *label, const char *id, float &value, float factor, float speed, float min,
                        float max, const char *format, const char *tip)
{
  row_value(value);
  if (!row_shown(label)) {
    return;
  }
  label_cell(label);
  float shown = value * factor;
  if (ui_drag_float(id, &shown, speed, min, max, format, ImGuiSliderFlags_AlwaysClamp)) {
    value = shown / factor;
    r.changed = true;
  }
  r.done |= ImGui::IsItemDeactivatedAfterEdit();
  tooltip(tip);
}

static void drag_int(Edit &r, const char *label, const char *id, int &value, int min, int max, const char *format,
                     const char *tip)
{
  row_value(value);
  if (!row_shown(label)) {
    return;
  }
  label_cell(label);
  if (ui_drag_int(id, &value, 0.2f, min, max, format, ImGuiSliderFlags_AlwaysClamp)) {
    r.changed = true;
  }
  r.done |= ImGui::IsItemDeactivatedAfterEdit();
  tooltip(tip);
}

/* The search's find in the last item's text (a checkbox's name after its box), on a yellow ground. */
static void found_over_item(const char *text)
{
  const std::string find = find_text();
  if (find.empty() || !text_has(text, find)) {
    return;
  }
  const std::string t(text);
  const auto it = std::search(t.begin(), t.end(), find.begin(), find.end(), [](char a, char b) {
    return std::tolower(uint8_t(a)) == std::tolower(uint8_t(b));
  });
  const ImVec2 max = ImGui::GetItemRectMax(), min = ImGui::GetItemRectMin();
  const float x = max.x - ImGui::CalcTextSize(text).x, y = std::round((min.y + max.y - ImGui::GetTextLineHeight()) * 0.5f);
  const size_t from = size_t(it - t.begin());
  const float x0 = ImGui::CalcTextSize(text, text + from).x, x1 = ImGui::CalcTextSize(text, text + from + find.size()).x;
  ImGui::GetWindowDrawList()->AddRectFilled(ImVec2(x + x0 - 1.0f, y - 1.0f),
                                            ImVec2(x + x1 + 1.0f, y + ImGui::GetTextLineHeight() + 1.0f),
                                            ui_col(UiColor::SearchHit), 2.0f);
}

/* A checkbox row, its name after the box (`heading`, if any, in the label column); true when it was clicked. */
static bool check(Edit &r, const char *label, bool &value, const char *tip, const char *heading = nullptr)
{
  row_value(value, label);
  if (!row_shown(heading, label)) {
    return false;
  }
  label_cell(heading ? heading : "");
  const bool clicked = ui_checkbox(label, &value);
  if (clicked) {
    r.changed = r.done = true;
  }
  tooltip(tip);
  found_over_item(label);
  return clicked;
}

/* A heading over a group of fields (the mockup's), the group's gap above it unless it is the first, with a hint at
 * its right if any. Left out while searching unless the section's own name was found. */
/* A heading waiting for its first row (Advanced off may hide every row under it): drawn by label_cell. */
static std::string g_heading_pending, g_heading_pending_hint;
static bool g_heading_waits = false;

static void heading_draw(const char *text, const char *hint);

static void heading_pending_draw()
{
  if (g_heading_waits) {
    g_heading_waits = false;
    heading_draw(g_heading_pending.c_str(), g_heading_pending_hint.empty() ? nullptr : g_heading_pending_hint.c_str());
  }
}

static void heading(const char *text, const char *hint = nullptr)
{
  if (searching() && !section_name_hit(g_window.section, find_text())) {
    return;
  }
  if (!advanced_shown()) {
    g_heading_pending = text;
    g_heading_pending_hint = hint ? hint : "";
    g_heading_waits = true;
    return;
  }
  heading_draw(text, hint);
}

/* A heading's words in the heading colour (also over a picker, Stamp Shape and Pattern). */
static void heading_label(const char *text)
{
  ImGui::PushStyleColor(ImGuiCol_Text, ui_col(UiColor::BrushSettingsHeading));
  ImGui::TextUnformatted(text);
  ImGui::PopStyleColor();
}

static void heading_draw(const char *text, const char *hint)
{
  if (ImGui::TableGetRowIndex() >= 0) {
    ui_group_gap();
  }
  ImGui::TableNextRow();
  ImGui::TableSetColumnIndex(0);
  ImGui::AlignTextToFramePadding();
  heading_label(text);
  if (hint) {
    ImGui::TableSetColumnIndex(1);
    ImGui::AlignTextToFramePadding();
    const float w = ImGui::CalcTextSize(hint).x;
    ImGui::SetCursorPosX(ImGui::GetCursorPosX() + std::max(0.0f, ImGui::GetContentRegionAvail().x - w));
    ImGui::TextDisabled("%s", hint);
  }
}

/* A line of help across the value column, grey and wrapped (the mockup's hints). Left out while searching. */
static void hint_row(const char *text)
{
  /* Nor under a heading whose rows Advanced hid. */
  if (searching() || g_heading_waits) {
    return;
  }
  ImGui::TableNextRow();
  ImGui::TableSetColumnIndex(1);
  ImGui::PushStyleColor(ImGuiCol_Text, ImGui::GetStyleColorVec4(ImGuiCol_TextDisabled));
  ImGui::TextWrapped("%s", text);
  ImGui::PopStyleColor();
}

/* A note over a section's rows (outside their table), in the warning orange: editing selected shapes, the rows under
 * it apply only to new lines. */
static void note(const char *text)
{
  ImGui::PushStyleColor(ImGuiCol_Text, ui_col(UiColor::TextNotice));
  ImGui::TextWrapped("%s", text);
  ImGui::PopStyleColor();
  ImGui::Spacing();
}

static bool fields_begin()
{
  g_heading_waits = false;
  if (!ImGui::BeginTable("##fields", 2, ImGuiTableFlags_SizingStretchProp)) {
    return false;
  }
  ImGui::TableSetupColumn("label", ImGuiTableColumnFlags_WidthStretch, 0.42f);
  ImGui::TableSetupColumn("value", ImGuiTableColumnFlags_WidthStretch, 0.58f);
  return true;
}

/* ------------------------------------------------------------------------------------------------
 * Brush Tip Shape. */

/* The angle and roundness widget: the tip's outline, an ellipse turned to the angle; dragging
 * turns it. */
static void tip_widget(Edit &r, BrushSettings &b, float size)
{
  const ImVec2 a = ImGui::GetCursorScreenPos();
  ImGui::InvisibleButton("##tip_widget", ImVec2(size, size));
  const ImVec2 c = a + ImVec2(size, size) * 0.5f;
  const float radius = size * 0.42f;
  if (ImGui::IsItemActive()) {
    const ImVec2 m = ImGui::GetIO().MousePos - c;
    if (m.x * m.x + m.y * m.y > 4.0f) {
      /* Screen y runs down; the angle runs anticlockwise. */
      float angle = std::atan2(-m.y, m.x);
      if (ImGui::GetIO().KeyCtrl) {
        angle = std::round(angle / (15.0f * DEG)) * 15.0f * DEG;
      }
      if (std::abs(angle - b.tip_angle) > 1e-5f) {
        b.tip_angle = angle;
        r.changed = true;
      }
    }
  }
  r.done |= ImGui::IsItemDeactivated();
  ImDrawList *dl = ImGui::GetWindowDrawList();
  const bool hot = ImGui::IsItemHovered() || ImGui::IsItemActive();
  dl->AddRectFilled(a, a + ImVec2(size, size), WELL_BG, 3.0f);
  const unsigned int line = hot ? ui_col(UiColor::BrushSettingsDialLineHot) : ui_col(UiColor::BrushSettingsDialLine);
  dl->AddCircle(c, radius, ui_col(UiColor::BrushSettingsDialRing), 48, 1.0f);
  const float ca = std::cos(b.tip_angle), sa = -std::sin(b.tip_angle);
  /* Above 1 it is stretched along: drawn as long as the well, as narrow as 1 / roundness of that. */
  const float roundness = std::clamp(b.roundness, 0.01f, BRUSH_ROUNDNESS_MOST);
  const float minor = radius * (roundness <= 1.0f ? roundness : 1.0f / roundness);
  ImVec2 pts[48];
  for (int i = 0; i < 48; i++) {
    const float t = float(i) / 48.0f * 2.0f * 3.14159265f;
    const float x = std::cos(t) * radius, y = std::sin(t) * minor;
    pts[i] = c + ImVec2(x * ca - y * sa, x * sa + y * ca);
  }
  dl->AddPolyline(pts, 48, line, ImDrawFlags_Closed, 1.5f);
  /* The arrow along the tip's angle, and the two roundness handles. */
  const ImVec2 tip = c + ImVec2(ca, sa) * (radius + 3.0f);
  dl->AddLine(c - ImVec2(ca, sa) * radius, tip, line, 1.0f);
  dl->AddTriangleFilled(tip + ImVec2(ca, sa) * 5.0f, tip + ImVec2(-sa, ca) * 3.5f, tip - ImVec2(-sa, ca) * 3.5f, line);
  for (const float side : {1.0f, -1.0f}) {
    dl->AddCircleFilled(c + ImVec2(-sa, ca) * minor * side, 3.0f, line);
  }
  if (ImGui::IsItemHovered(ImGuiHoveredFlags_DelayNormal) && !ImGui::IsItemActive()) {
    ImGui::SetTooltip("Drag to turn the tip (Ctrl: 15 degree steps)");
  }
}

/* The tip grid: None (a solid line), Round, the library's shapes, then those only this project's
 * presets carry. Picking one changes the shape alone; the settings stay. */
static void tip_grid(Context &C, Edit &r, BrushSettings &brush, float max_height)
{
  {
    /* As tall as its rows, up to max_height (then it scrolls). */
    const float gap = 4.0f, room = ImGui::GetContentRegionAvail().x - 12.0f;
    const int columns = std::max(4, int((room + gap) / (52.0f + gap)));
    const float cell = std::floor((room - gap * float(columns - 1)) / float(columns));
    int cells = 1 + int(brushes().size());
    for (const BrushPreset &p : C.document->brush_presets) {
      cells += !p.settings.name.empty() && p.settings.name != BRUSH_ROUND_TIP && !brush_find_in_library(p.settings.name);
    }
    const int rows = (cells + columns - 1) / columns;
    max_height = std::min(max_height, float(rows) * (cell + gap) - gap + 12.0f);
  }
  const float height = max_height;
  ImGui::PushStyleColor(ImGuiCol_ChildBg, WELL_BG);
  ImGui::PushStyleVar(ImGuiStyleVar_WindowPadding, ImVec2(6, 6));
  if (ImGui::BeginChild("##tips", ImVec2(0, height), ImGuiChildFlags_AlwaysUseWindowPadding)) {
    const float gap = 4.0f;
    const float room = ImGui::GetContentRegionAvail().x;
    const int columns = std::max(4, int((room + gap) / (52.0f + gap)));
    const float cell = std::floor((room - gap * float(columns - 1)) / float(columns));
    ImGui::PushStyleVar(ImGuiStyleVar_ItemSpacing, ImVec2(gap, gap));
    int column = 0;
    const auto next = [&] {
      if (++column < columns) {
        ImGui::SameLine();
      }
      else {
        column = 0;
      }
    };
    /* A shape is only its images: picking one keeps every setting. */
    const auto pick = [&](const Brush &b) {
      brush.name = b.name;
      r.changed = r.done = true;
    };
    if (const Brush *round = brush_find(BRUSH_ROUND_TIP)) {
      if (stamp_cell("##round", round, brush.name == round->name, cell,
                     "Round (built in): hard or soft by its Hardness")) {
        pick(*round);
      }
      next();
    }
    const std::vector<Brush> &all = brushes();
    for (size_t i = 0; i < all.size(); i++) {
      ImGui::PushID(int(i));
      if (stamp_cell("##stamp", &all[i], brush.name == all[i].name, cell, all[i].name.c_str())) {
        pick(all[i]);
      }
      ImGui::PopID();
      next();
    }
    std::vector<std::string> carried;
    for (const BrushPreset &p : C.document->brush_presets) {
      const std::string &name = p.settings.name;
      if (!name.empty() && name != BRUSH_ROUND_TIP && !brush_find_in_library(name) &&
          std::find(carried.begin(), carried.end(), name) == carried.end())
      {
        carried.push_back(name);
      }
    }
    /* And the one it has, from the file it was drawn in. */
    if (brush_carried(brush.name) && !brush_find_in_library(brush.name) &&
        std::find(carried.begin(), carried.end(), brush.name) == carried.end())
    {
      carried.push_back(brush.name);
    }
    for (size_t i = 0; i < carried.size(); i++) {
      if (const Brush *b = brush_find(carried[i])) {
        ImGui::PushID(int(all.size() + i));
        const std::string tip = b->name + " (carried by this project)";
        if (stamp_cell("##carried", b, brush.name == b->name, cell, tip.c_str())) {
          pick(*b);
        }
        ImGui::PopID();
        next();
      }
    }
    ImGui::PopStyleVar();
    if (column != 0) {
      ImGui::NewLine();
    }
    if (all.empty()) {
      ImGui::TextDisabled(asset_library_ready() ? "More shapes: put PNGs (or folders of them) in the library's Brush Shapes."
                                                : "Set up an asset library for more shapes: Edit > Preferences.");
    }
  }
  ImGui::EndChild();
  ImGui::PopStyleVar();
  ImGui::PopStyleColor();
}

/* ------------------------------------------------------------------------------------------------
 * Hardness: the falloff's dropdown, and Custom's curve. */

/* A falloff's shape mirrored about the stamp's middle, in the square at `min`, `s` across. */
static void falloff_glyph(ImDrawList *dl, ImVec2 min, float s, const BrushSettings &b, ImU32 col)
{
  ImVec2 pts[25];
  const float pad = s * 0.18f;
  for (int i = 0; i < 25; i++) {
    const float x = float(i) / 12.0f - 1.0f;
    const float w = brush_falloff_at(b, std::fabs(x), i * 7 + 3);
    pts[i] = ImVec2(min.x + pad + (x + 1.0f) * 0.5f * (s - 2.0f * pad), min.y + s - pad - w * (s - 2.0f * pad));
  }
  dl->AddPolyline(pts, 25, col, ImDrawFlags_None, 1.2f);
}

static BrushSettings falloff_shown(const BrushSettings &b, BrushFalloff falloff)
{
  BrushSettings shown = b;
  shown.falloff = int(falloff);
  return shown;
}

/* A drag in a curve graph: a point (`part` 0) or one of its handles (-1 in, 1 out), pressed on the right half or the
 * mirrored left one. */
struct FalloffDrag {
  bool active = false, dragging = false, left = false;
  int point = -1, part = 0;
  ImVec2 press;
  float2 was{};
  /* The curve as the drag began, and as it was kept (empty: none of its own, the plain one shown). */
  TimingCurve curve, stored;
};
/* Each graph's drag and picked point (its handles drawn brighter; X takes it out, V sets its handles): Hardness's,
 * then the Start and End Taper's. */
enum { GRAPH_FALLOFF, GRAPH_TAPER_START, GRAPH_TAPER_END, GRAPH_DYNAMICS, GRAPH_FADE, GRAPH_PREFERENCES, GRAPH_COUNT };
static FalloffDrag g_graph_drag[GRAPH_COUNT];
static int g_graph_pick[GRAPH_COUNT] = {-1, -1, -1, -1, -1, -1};
static int g_falloff_hovered_frame = -100;

bool brush_falloff_graph_hovered()
{
  return ImGui::GetFrameCount() - g_falloff_hovered_frame <= 1;
}

/* How a curve graph shows its curve: Hardness's twice, from the stamp's middle down the centre line out to its edge at
 * both sides; a taper's once, from its point to the line's width (`flip`: the other way, as a line's end), its full
 * end fixed at the top. */
struct CurveGraphLook {
  int which = GRAPH_FALLOFF;
  bool mirrored = true, flip = false, full_fixed = false;
  const char *tip = "";
};

/* A Custom curve, as the Path Timing graph's Edit mode. Every point is a Bezier point with its handles shown (the
 * picked one's brighter): drag points and handles (aligned handles turn together; Alt frees one), Ctrl click adds a
 * point, X takes out the picked one (never an end), V sets its handles. The ends stay at x 0 and 1, moving up and down
 * only. */
static void curve_graph(Edit &r, TimingCurve &stored, const TimingCurve &fallback, const CurveGraphLook &look)
{
  const ImGuiIO &io = ImGui::GetIO();
  TimingCurve curve = stored.empty() ? fallback : stored;
  ImGui::PushID(look.which);
  const float w = ImGui::GetContentRegionAvail().x,
              h = std::round(ImGui::GetFrameHeight() * (look.mirrored ? 5.5f : 4.5f));
  const ImVec2 min = ImGui::GetCursorScreenPos(), max = min + ImVec2(w, h);
  ImGui::InvisibleButton("##curve_graph", ImVec2(w, h), ImGuiButtonFlags_MouseButtonLeft);
  const bool hovered = ImGui::IsItemHovered();
  FalloffDrag &g = g_graph_drag[look.which];
  int &pick = g_graph_pick[look.which];
  if (hovered || g.active) {
    g_falloff_hovered_frame = ImGui::GetFrameCount();
  }
  if (pick >= int(curve.points.size())) {
    pick = -1;
  }
  const float pad = 10.0f, cx = std::round((min.x + max.x) * 0.5f);
  const float span = look.mirrored ? w * 0.5f - pad : w - 2.0f * pad;
  const float ox = look.mirrored ? cx : look.flip ? max.x - pad : min.x + pad;
  const float top = min.y + pad, bottom = max.y - pad;
  const auto way = [&](bool left) { return look.mirrored ? (left ? -1.0f : 1.0f) : (look.flip ? -1.0f : 1.0f); };
  const auto screen = [&](float2 p, bool left) {
    return ImVec2(ox + way(left) * p.x * span, bottom - p.y * (bottom - top));
  };
  /* The way along on screen against the way up: what Flat and Aligned keep level and in line as shown. */
  const float aspect = (bottom - top) / std::max(span, 1.0f);
  std::vector<bool> sides = {false};
  if (look.mirrored) {
    sides.push_back(true);
  }

  ImDrawList *dl = ImGui::GetWindowDrawList();
  dl->PushClipRect(min, max, true);
  dl->AddRectFilled(min, max, WELL_BG, 3.0f);
  for (int k = 1; k < 4; k++) {
    const float y = top + (bottom - top) * float(k) / 4.0f;
    dl->AddLine(ImVec2(min.x, y), ImVec2(max.x, y), ui_col(UiColor::GraphGridMinor));
    for (const bool left : sides) {
      const float x = screen({float(k) / 4.0f, 0.0f}, left).x;
      dl->AddLine(ImVec2(x, min.y), ImVec2(x, max.y), ui_col(UiColor::GraphGridMinor));
    }
  }
  for (const float u : {0.0f, 1.0f}) {
    const float y = screen({0.0f, u}, false).y;
    dl->AddLine(ImVec2(min.x, y), ImVec2(max.x, y), ui_col(UiColor::GraphGridMajor));
  }
  if (look.mirrored) {
    /* The stamp's middle. */
    dl->AddLine(ImVec2(cx, min.y), ImVec2(cx, max.y), ui_col(UiColor::GraphGridMiddle));
  }
  const int samples = std::clamp(int(span / 2.0f), 24, 300);
  for (const bool left : sides) {
    ImVec2 prev = screen({0.0f, std::clamp(timing_progress(curve, 0.0f), 0.0f, 1.0f)}, left);
    for (int j = 1; j <= samples; j++) {
      const float x = float(j) / float(samples);
      const ImVec2 p = screen({x, std::clamp(timing_progress(curve, x), 0.0f, 1.0f)}, left);
      dl->AddLine(prev, p, ui_col(UiColor::Text), 1.6f);
      prev = p;
    }
  }
  /* Every point and handle, both sides; the nearest to the mouse is what a press takes. */
  struct Hit {
    int point = -1, part = 0;
    bool left = false;
  };
  Hit hit;
  float best = 8.0f;
  const ImU32 lit = ui_col(UiColor::GraphHandleDotPicked), lit_line = ui_col(UiColor::GraphHandlePicked);
  for (const bool left : sides) {
    for (size_t i = 0; i < curve.points.size(); i++) {
      /* The middle is one point, drawn once; its handle shows on both sides. */
      const TimingPoint &p = curve.points[i];
      const ImVec2 at = screen(p.co, left);
      const bool picked = int(i) == pick || (g.active && g.point == int(i));
      float2 in, out;
      timing_point_handles(curve, i, in, out);
      for (const int part : {-1, 1}) {
        if ((part < 0 && i == 0) || (part > 0 && i + 1 == curve.points.size())) {
          continue;
        }
        const ImVec2 tip = screen(p.co + (part < 0 ? in : out), left);
        dl->AddLine(at, tip, picked ? lit_line : ui_col(UiColor::GraphHandle), 1.0f);
        dl->AddCircleFilled(tip, 3.0f, picked ? lit : ui_col(UiColor::GraphHandleDot));
        const float d = std::hypot(io.MousePos.x - tip.x, io.MousePos.y - tip.y);
        if (hovered && !g.active && d < best) {
          best = d;
          hit = {int(i), part, left};
        }
      }
      if (i == 0 && left) {
        continue;
      }
      dl->AddCircleFilled(at, 4.5f, picked ? ui_col(UiColor::PathTimingPicked) : ui_col(UiColor::GraphPoint));
      dl->AddCircle(at, 4.5f, ui_col(UiColor::GraphDotOutline, 220), 0, 1.2f);
      const float d = std::hypot(io.MousePos.x - at.x, io.MousePos.y - at.y);
      /* A point under the mouse wins over a handle tip just as near. */
      if (hovered && !g.active && d < best + 1.0f) {
        best = d;
        hit = {int(i), 0, left};
      }
    }
  }
  dl->PopClipRect();
  dl->AddRect(min, max, ui_col(UiColor::GraphFrame), 3.0f);

  const auto set = [&](const TimingCurve &c, bool done) {
    stored = c;
    r.changed = true;
    r.done |= done;
  };
  /* A drag going on. */
  if (g.active) {
    if (ui_drag_let_go()) {
      if (g.dragging) {
        set(g.stored, false);
      }
      g = {};
      ImGui::PopID();
      return;
    }
    if (!ImGui::IsMouseDown(ImGuiMouseButton_Left)) {
      r.done |= g.dragging;
      g = {};
      ImGui::PopID();
      return;
    }
    if (!g.dragging && std::hypot(io.MousePos.x - g.press.x, io.MousePos.y - g.press.y) < 3.0f) {
      ImGui::PopID();
      return;
    }
    g.dragging = true;
    const float2 move{(io.MousePos.x - g.press.x) / std::max(span, 1.0f) * way(g.left),
                      -(io.MousePos.y - g.press.y) / std::max(bottom - top, 1.0f)};
    TimingCurve moved = g.curve;
    const size_t i = size_t(g.point);
    if (g.part == 0) {
      if (i + 1 == moved.points.size() && look.full_fixed) {
        /* The line's own width: where the taper meets it. */
      }
      else if (i == 0 || i + 1 == moved.points.size()) {
        moved.points[i].co.y = std::clamp(g.was.y + move.y, 0.0f, 1.0f);
      }
      else {
        timing_point_move(moved, i, g.was + move);
        moved.points[i].co.y = std::clamp(moved.points[i].co.y, 0.0f, 1.0f);
      }
    }
    else {
      timing_handle_set(moved, i, g.part > 0, g.was + move, io.KeyAlt);
    }
    set(moved, false);
    ImGui::PopID();
    return;
  }
  if (hovered && ImGui::IsMouseClicked(ImGuiMouseButton_Left)) {
    if (io.KeyCtrl) {
      /* A point on the curve where it was clicked, at the height clicked. */
      const float t = std::clamp((io.MousePos.x - ox) * (look.mirrored ? (io.MousePos.x < cx ? -1.0f : 1.0f) : way(false)) /
                                     std::max(span, 1.0f),
                                 0.0f, 1.0f);
      const int i = timing_point_insert(curve, t);
      if (i >= 0) {
        timing_point_move(curve, size_t(i), {t, (bottom - io.MousePos.y) / std::max(bottom - top, 1.0f)});
        curve.points[size_t(i)].co.y = std::clamp(curve.points[size_t(i)].co.y, 0.0f, 1.0f);
        pick = i;
        set(curve, true);
      }
      ImGui::PopID();
      return;
    }
    if (hit.point < 0) {
      pick = -1;
      ImGui::PopID();
      return;
    }
    pick = hit.point;
    g = {};
    g.active = true;
    g.point = hit.point;
    g.part = hit.part;
    g.left = hit.left;
    g.press = io.MousePos;
    const TimingPoint &p = curve.points[size_t(hit.point)];
    g.was = hit.part == 0 ? p.co : hit.part < 0 ? p.in : p.out;
    g.curve = curve;
    g.stored = stored;
    ImGui::PopID();
    return;
  }
  /* X: the picked point out; V or a right click on a point: its handles. */
  const bool inner = pick > 0 && pick + 1 < int(curve.points.size());
  if (hovered && inner && (ImGui::IsKeyPressed(ImGuiKey_X, false) || ImGui::IsKeyPressed(ImGuiKey_Delete, false))) {
    timing_point_remove(curve, size_t(pick));
    pick = -1;
    set(curve, true);
    ImGui::PopID();
    return;
  }
  if (hovered && ImGui::IsMouseReleased(ImGuiMouseButton_Right) && hit.point >= 0) {
    pick = hit.point;
  }
  if (hovered && pick >= 0 &&
      (ImGui::IsKeyPressed(ImGuiKey_V, false) || (ImGui::IsMouseReleased(ImGuiMouseButton_Right) && hit.point >= 0)))
  {
    ImGui::OpenPopup("##curve_handles");
  }
  if (ImGui::IsItemHovered(ImGuiHoveredFlags_DelayNormal) && !g.active && hit.point < 0) {
    ImGui::SetTooltip("%s", look.tip);
  }
  if (ui_menu_begin("##curve_handles")) {
    ImGui::TextDisabled("Handles");
    ImGui::Separator();
    for (const auto &[label, type] : {std::pair{"Aligned", TimingHandles::Aligned},
                                      std::pair{"Broken", TimingHandles::Broken}, std::pair{"Flat", TimingHandles::Flat}})
    {
      if (ui_menu_item(label) && pick >= 0 && pick < int(curve.points.size())) {
        timing_handles_type(curve, {pick}, type, 1, aspect);
        set(curve, true);
      }
    }
    ui_menu_end();
  }
  ImGui::PopID();
}

bool ui_curve_graph(TimingCurve &stored, const TimingCurve &fallback, const char *tip, bool *r_done)
{
  Edit r;
  CurveGraphLook look;
  look.which = GRAPH_PREFERENCES;
  look.mirrored = false;
  look.tip = tip;
  curve_graph(r, stored, fallback, look);
  if (r_done) {
    *r_done = r.done;
  }
  return r.changed;
}

/* Custom's curve for Hardness: the stamp's middle down the centre line, its edge at both sides, the curve shown
 * twice. */
static void falloff_graph(Edit &r, BrushSettings &b)
{
  CurveGraphLook look;
  look.tip = "Each stamp's strength from its middle out to its edge.\n"
             "Ctrl click adds a point, X removes one, Alt frees a handle, V sets handles";
  curve_graph(r, b.falloff_curve, brush_falloff_curve(BrushFalloff::Smooth), look);
}

/* Hardness: a dropdown of the falloffs (Constant leaves each stamp as drawn), and for Custom the curve with buttons
 * that set it to one of the shapes. */
static void falloff_rows(Edit &r, BrushSettings &b)
{
  const ImU32 ink = ui_col(UiColor::Text);
  label_cell("Hardness");
  ImGui::SetNextItemWidth(-1);
  const BrushFalloff shown = BrushFalloff(std::clamp(b.falloff, 0, BRUSH_FALLOFF_COUNT - 1));
  static const char *const tips[BRUSH_FALLOFF_COUNT] = {
      "Each stamp as drawn, hard to its edge",
      "Each stamp fading out smoothly from its middle to its edge",
      "Solid most of the way out, rounding off at the edge",
      "Fading fast from the middle, then slowly out to a firm edge",
      "Solid in the middle, fading faster towards the edge",
      "A bright middle fading quickly, a long faint edge",
      "Fading evenly from the middle to the edge",
      "Fading evenly, speckled",
      "Your own curve: drawn below",
      "Solid in the middle, softening to the edge as a quarter of a wave"};
  if (ImGui::BeginCombo("##falloff", nullptr, ImGuiComboFlags_CustomPreview)) {
    const float row_h = ImGui::GetFrameHeight();
    for (int i = 0; i < BRUSH_FALLOFF_COUNT; i++) {
      const BrushFalloff f = BrushFalloff(i);
      const ImVec2 row = ImGui::GetCursorScreenPos();
      ImGui::PushID(i);
      if (ImGui::Selectable("##falloff_item", f == shown, 0, ImVec2(0.0f, row_h)) && f != shown) {
        if (f == BrushFalloff::Custom) {
          /* Custom starts from the shape it had. */
          b.falloff_curve = brush_falloff_curve(shown);
        }
        else {
          b.falloff_curve.points.clear();
        }
        b.falloff = i;
        g_graph_pick[GRAPH_FALLOFF] = -1;
        r.changed = r.done = true;
      }
      tooltip(tips[i]);
      ImGui::PopID();
      ImDrawList *pdl = ImGui::GetWindowDrawList();
      falloff_glyph(pdl, row, row_h, falloff_shown(b, f), ink);
      pdl->AddText(row + ImVec2(row_h + 6.0f, (row_h - ImGui::GetTextLineHeight()) * 0.5f), ink, brush_falloff_name(f));
    }
    ImGui::EndCombo();
  }
  if (ImGui::BeginComboPreview()) {
    const float row_h = ImGui::GetFrameHeight();
    const ImVec2 at = ImGui::GetCursorScreenPos();
    ImDrawList *pdl = ImGui::GetWindowDrawList();
    falloff_glyph(pdl, ImVec2(at.x - ImGui::GetStyle().FramePadding.x, at.y - ImGui::GetStyle().FramePadding.y), row_h,
                  b, ink);
    ImGui::SetCursorScreenPos(at + ImVec2(row_h - ImGui::GetStyle().FramePadding.x + 2.0f, 0.0f));
    ImGui::TextUnformatted(brush_falloff_name(shown));
    ImGui::EndComboPreview();
  }
  tooltip(tips[int(shown)]);
  if (shown != BrushFalloff::Custom) {
    return;
  }
  label_cell("");
  falloff_graph(r, b);
  /* The shapes, as curve presets: each puts the curve back to it. */
  label_cell("");
  static const BrushFalloff presets[] = {BrushFalloff::Smooth, BrushFalloff::Sphere, BrushFalloff::Root,
                                         BrushFalloff::Sharp,  BrushFalloff::Linear, BrushFalloff::Constant};
  constexpr int count = int(std::size(presets));
  const float bw = (ImGui::GetContentRegionAvail().x - UI_JOIN_GAP * float(count - 1)) / float(count);
  const float bh = ImGui::GetFrameHeight();
  for (int i = 0; i < count; i++) {
    if (i > 0) {
      ImGui::SameLine(0.0f, UI_JOIN_GAP);
    }
    ImGui::PushID(i);
    const ImVec2 at = ImGui::GetCursorScreenPos();
    ui_join_in_row(i, count);
    if (ui_button("##falloff_preset", bw, bh)) {
      b.falloff_curve = brush_falloff_curve(presets[i]);
      g_graph_pick[GRAPH_FALLOFF] = -1;
      r.changed = r.done = true;
    }
    ImGui::PopID();
    if (ImGui::IsItemHovered(ImGuiHoveredFlags_DelayNormal)) {
      ImGui::SetTooltip("%s: the curve set to this shape", brush_falloff_name(presets[i]));
    }
    falloff_glyph(ImGui::GetWindowDrawList(), at + ImVec2((bw - bh) * 0.5f, 0.0f), bh, falloff_shown(b, presets[i]),
                  ink);
  }
}

static void choice_row(Edit &r, const char *label, int &value, const char *const *names, const char *const *tips,
                       int count, const int *option_marks = nullptr);
static void percent(Edit &r, const char *label, const char *id, float &value, const char *tip);
static void dynamics_button(Edit &r, BrushSettings &b, BrushDynamic which, const char *name);
static void drag_int_dyn(Edit &r, BrushSettings &b, BrushDynamic which, const char *label, const char *id, int &value,
                         int min, int max, const char *format, const char *tip);
static void drag_dyn(Edit &r, BrushSettings &b, BrushDynamic which, const char *label, const char *id, float &value,
                     float factor, float speed, float min, float max, const char *format, const char *tip,
                     const char *moves = nullptr, bool value_off = false);
static bool combo_row(Edit &r, const char *label, const char *id, int &value, const char *const *names,
                      const char *const *tips, int count, std::initializer_list<int> breaks = {},
                      const char *tip = nullptr);
static void tooltip_disabled(const char *tip);

/* Image Sequence's and Tip Color's rows, for tips that have them: several images, or colours of their own. */
static void tip_images_rows(Edit &r, BrushSettings &b)
{
  const Brush *brush = b.name.empty() ? nullptr : brush_find(b.name);
  /* A tip of one picture has no order, but shows one that lays it only once. */
  const bool each_once = b.tip_order == int(BrushTipOrder::EachOnce) ||
                         b.tip_order == int(BrushTipOrder::EachOnceRandom);
  if (brush && (brush->files.size() > 1 || brush->data.size() > 1 || (each_once && !brush->round_tip))) {
    static const BrushTipOrder orders[] = {BrushTipOrder::InTurn, BrushTipOrder::BackAndForth,
                                           BrushTipOrder::HoldLast, BrushTipOrder::Random,
                                           BrushTipOrder::EachOnce, BrushTipOrder::EachOnceRandom,
                                           BrushTipOrder::List};
    static const char *const names[] = {"In Turn", "Back and Forth", "Hold Last",     "Random",
                                        "Once",    "Once at Random", "List"};
    static const char *const tips[] = {"One after another, looping",
                                       "One after another, then back again",
                                       "One after another, keeping the last",
                                       "At random",
                                       "Each once, then nothing",
                                       "Each once in a random order, then nothing",
                                       "In the order the list gives"};
    const int count = int(std::size(orders));
    int order = 0;
    for (int i = 0; i < count; i++) {
      if (int(orders[i]) == b.tip_order) {
        order = i;
      }
    }
    const int was = order;
    if (combo_row(r, "Image Sequence", "##tip_order", order, names, tips, count) && order != was) {
      brush_tip_order_set(b, int(orders[order]));
    }
    if (b.tip_order == int(BrushTipOrder::List) && row_shown("List")) {
      label_cell("List");
      if (ui_input_text("##tip_list", &b.tip_list)) {
        r.changed = true;
      }
      r.done |= ImGui::IsItemDeactivatedAfterEdit();
      tooltip("The images' numbers (from 1) in the order the stamps use them");
    }
  }
  /* How its pictures are read; a tip read as ink always takes the line's colour. */
  if (brush && !brush->round_tip) {
    static const char *const modes[BRUSH_TIP_IMAGE_MODE_COUNT] = {"Auto", "Ink", "Color"};
    static const char *const mode_tips[BRUSH_TIP_IMAGE_MODE_COUNT] = {
        "A picture with colour in it in its own colours, a grey one as Ink",
        "Dark parts in the line's colour; white parts leave nothing",
        "The picture as it is, its white parts drawn too"};
    combo_row(r, "Image Mode", "##tip_image_mode", b.tip_image_mode, modes, mode_tips, BRUSH_TIP_IMAGE_MODE_COUNT);
  }
  if (brush && brush_tip_is_color(*brush, b)) {
    static const char *const names[BRUSH_TIP_COLOR_COUNT] = {"Keep Original", "Use Line Color", "Tint (Multiply)",
                                                             "Tint (Screen)"};
    static const char *const tips[BRUSH_TIP_COLOR_COUNT] = {
        "The tip's own colours", "The line's colour, in the tip's shape",
        "The tip's colours multiplied by the line's, keeping its shading",
        "Screened with the line's colour: dark parts take it, white stays"};
    combo_row(r, "Tip Color", "##tip_color", b.tip_color, names, tips, BRUSH_TIP_COLOR_COUNT);
  }
}

/* Brush Tip: the picked brush layer's stamp. The base's size and opacity are the brush's Drawing Size and Opacity, the
 * pen's as new lines are drawn; a layer above it has its own, a share of the brush's or in pixels. */
static void tip_section(Context &C, Edit &r, BrushSettings &whole, BrushSettings &b, int layer, bool shapes)
{
  const float units_to_pixels = C.document ? float(C.document->height) * 0.5f : 540.0f;
  const bool tipped = !b.name.empty();
  if (row_shown("Stamp Shape")) {
    if (!searching() || section_name_hit(g_window.section, find_text())) {
      heading_label("Stamp Shape");
    }
    tip_grid(C, r, b, 170.0f);
    ImGui::Spacing();
  }
  if (layer == 0 && shapes && (row_kept("Drawing Size") || row_kept("Line Opacity"))) {
    note("Editing selected shapes: Drawing Size and Line Opacity apply to newly drawn strokes.");
  }
  if (!fields_begin()) {
    return;
  }
  tip_images_rows(r, b);
  heading("Size & Opacity");
  if (layer == 0) {
    /* The pen mark on these two rows, not on the heading: a layer's size under it acts on every line. */
    static constexpr const char *new_lines = "The size and opacity new lines are drawn at";
    ImGui::BeginDisabled(shapes);
    marks_next(MARK_PEN, new_lines);
    drag_dyn(r, b, BrushDynamic::Size, "Drawing Size", "##draw_size", b.draw_size, units_to_pixels, 0.05f, 0.0f, 200.0f,
             "%.1f px", "The line's width, in pixels of the document's height (F)");
    marks_next(MARK_PEN, new_lines);
    drag_dyn(r, b, BrushDynamic::Opacity, "Line Opacity", "##draw_opacity", b.draw_opacity, 100.0f, 0.5f, 0.0f, 100.0f,
             "%.0f%%", "How solid the whole line is (Shift F)");
    ImGui::EndDisabled();
  }
  else {
    /* Switched either way it keeps the size it shows at the brush's size now. */
    bool scales = b.layer_size_scales;
    check(r, "Scale With Brush Size", scales,
          "Size as a share of the brush's, growing and shrinking with it");
    if (scales != b.layer_size_scales) {
      if (scales) {
        b.layer_scale = std::clamp(whole.draw_size > 0.0f ? b.draw_size / whole.draw_size : 0.5f, 0.0f,
                                   BRUSH_LAYER_SCALE_MOST);
      }
      else {
        b.draw_size = b.layer_scale * whole.draw_size;
      }
      b.layer_size_scales = scales;
    }
    if (b.layer_size_scales) {
      drag_dyn(r, b, BrushDynamic::Size, "Size", "##layer_scale", b.layer_scale, 100.0f, 0.5f, 0.0f,
               BRUSH_LAYER_SCALE_MOST * 100.0f, "%.0f%% of brush", "This layer's width as a share of the brush's line");
    }
    else {
      drag_dyn(r, b, BrushDynamic::Size, "Size", "##layer_size", b.draw_size, units_to_pixels, 0.05f, 0.0f, 200.0f,
               "%.1f px", "This layer's width, in pixels of the document's height");
    }
    drag_dyn(r, b, BrushDynamic::Opacity, "Layer Opacity", "##layer_opacity", b.layer_opacity, 100.0f, 0.5f, 0.0f, 100.0f,
             "%.0f%%", "How strongly this layer combines with the ones below");
  }
  if (!tipped) {
    ImGui::EndTable();
    if (!searching()) {
      ImGui::Spacing();
      ImGui::TextDisabled("A solid line: pick a tip above to paint it with stamps.");
    }
    return;
  }
  heading("Transform & Edges");
  /* Angle, Roundness and the flips beside the angle widget. */
  if (row_shown("Angle", "Roundness Flip")) {
    label_cell("Tip");
    const float widget = 84.0f;
    const ImVec2 start = ImGui::GetCursorScreenPos();
    const float fields_w = ImGui::GetContentRegionAvail().x - widget - ImGui::GetStyle().ItemSpacing.x;
    ImGui::BeginGroup();
    const float s = ImGui::GetFrameHeight();
    float deg = b.tip_angle / DEG;
    ImGui::SetNextItemWidth(fields_w - s - UI_JOIN_GAP);
    ui_join_in_row(0, 2);
    if (ui_drag_float("##angle", &deg, 1.0f, -180.0f, 180.0f, "Angle  %.0f deg", ImGuiSliderFlags_AlwaysClamp)) {
      /* Stretched, the picture runs along the line one of four ways up. */
      b.tip_angle = (tip_stretched(b) ? std::round(deg / 90.0f) * 90.0f : deg) * DEG;
      r.changed = true;
    }
    r.done |= ImGui::IsItemDeactivatedAfterEdit();
    tooltip(tip_stretched(b) ? "Which way up the picture runs along the line: quarter turns" : "The tip turned this much");
    ImGui::SameLine(0.0f, UI_JOIN_GAP);
    ui_join_in_row(1, 2);
    dynamics_button(r, b, BrushDynamic::Rotation, "Angle");
    float round_pct = b.roundness * 100.0f;
    ImGui::SetNextItemWidth(fields_w - s - UI_JOIN_GAP);
    ui_join_in_row(0, 2);
    if (ui_drag_float("##roundness", &round_pct, 0.5f, 1.0f, BRUSH_ROUNDNESS_MOST * 100.0f, "Roundness  %.0f%%",
                      ImGuiSliderFlags_AlwaysClamp)) {
      b.roundness = round_pct / 100.0f;
      r.changed = true;
    }
    r.done |= ImGui::IsItemDeactivatedAfterEdit();
    tooltip("100%: the tip as drawn; less squashes it across, more stretches it along");
    ImGui::SameLine(0.0f, UI_JOIN_GAP);
    ui_join_in_row(1, 2);
    dynamics_button(r, b, BrushDynamic::Thickness, "Roundness");
    {
      /* Each axis's flip: never, always, at random or every other stamp. */
      static const char *const names[4] = {"Off", "Always", "Random", "Alternate"};
      static const char *const tips[4] = {"Never mirrored", "Every stamp mirrored", "Each stamp mirrored or not, at random",
                                          "Every other stamp mirrored"};
      const float half = (fields_w - UI_JOIN_GAP) * 0.5f;
      for (int axis = 0; axis < 2; axis++) {
        if (axis > 0) {
          ImGui::SameLine(0.0f, UI_JOIN_GAP);
        }
        const int mode = std::clamp(axis == 0 ? b.flip_x_mode : b.flip_y_mode, 0, 3);
        char preview[32];
        std::snprintf(preview, sizeof(preview), "Flip %s  %s", axis == 0 ? "X" : "Y", names[mode]);
        ImGui::SetNextItemWidth(half);
        ui_join_in_row(axis, 2);
        if (ImGui::BeginCombo(axis == 0 ? "##flip_x" : "##flip_y", preview)) {
          for (int i = 0; i < 4; i++) {
            if (ImGui::Selectable(names[i], i == mode) && i != mode) {
              brush_flip_set(b, axis, i);
              r.changed = r.done = true;
            }
            tooltip(tips[i]);
          }
          ImGui::EndCombo();
        }
        tooltip(axis == 0 ? "Mirroring the stamps across" : "Mirroring the stamps up and down");
      }
    }
    ImGui::EndGroup();
    ImGui::SetCursorScreenPos(ImVec2(start.x + fields_w + ImGui::GetStyle().ItemSpacing.x, start.y));
    tip_widget(r, b, widget);
  }
  if (row_shown("Hardness")) {
    falloff_rows(r, b);
  }
  {
    drag_scaled(r, "Anti-aliasing", "##anti_alias", b.anti_alias, 1.0f, 0.01f, 0.0f, BRUSH_EDGE_MOST, "%.2f px",
                "How many pixels each stamp's edge fades over; 0 is hard (pixel art)");
    drag_scaled(r, "Minimum Width", "##min_width", b.min_width, 1.0f, 0.005f, 0.0f, BRUSH_MIN_WIDTH_MOST, "%.2f px",
                "How thin pressure or tapers may make the line; 1 px keeps it visible");
    /* The whole brush's: its layers are painted in the same cells. */
    if (&b == &whole) {
      static const char *const names[BRUSH_DETAIL_COUNT] = {"Full", "Auto", "Half", "Quarter"};
      static const char *const tips[BRUSH_DETAIL_COUNT] = {
          "Painted at every pixel", "Large, densely stamped lines are painted at half or a quarter of the detail",
          "Painted at half the detail, softer", "Painted at a quarter of the detail, softer still"};
      combo_row(r, "Detail", "##paint_detail", b.paint_detail, names, tips, BRUSH_DETAIL_COUNT, {},
                "How finely the line is painted: less detail makes its grain coarser and its edges softer");
    }
  }
  heading("Placement & Buildup");
  {
    static const char *const names[2] = {"Stamped", "Stretched"};
    static const char *const tips[2] = {
        "The tip stamped along the line, a copy every Spacing",
        "The picture stretched along the line as one strip, a copy every Length"};
    const bool round = b.name == BRUSH_ROUND_TIP;
    int mode = tip_stretched(b) ? 1 : 0;
    ImGui::BeginDisabled(round);
    choice_row(r, "Tip Mode", mode, names, tips, 2);
    ImGui::EndDisabled();
    if (round) {
      tooltip_disabled("The Round tip is always stamped: pick a picture tip to stretch it");
    }
    if (!round) {
      b.ribbon = mode == 1;
    }
  }
  const bool stretched = tip_stretched(b);
  if (!stretched || searching()) {
    drag_dyn(r, b, BrushDynamic::Spacing, "Spacing", "##spacing", b.spacing, 100.0f, 0.5f, 0.1f, 1000.0f, "%.1f%%",
             "Distance between stamps, as a share of the line's radius");
    /* The whole brush's: every brush layer's stamps follow the line. */
    if (&b == &whole) {
      check(r, "Continuous Spraying", b.continuous_spray,
            "Keep painting while the pen is held still (on raster layers)");
    }
  }
  if (stretched || searching()) {
    drag_scaled(r, "Length", "##stretch_length", b.stretch_length, 100.0f, 0.5f, BRUSH_STRETCH_LENGTH_LEAST * 100.0f,
                BRUSH_STRETCH_LENGTH_MOST * 100.0f, "%.0f%%",
                "How long one copy of the picture runs, a share of its own length");
    check(r, "Fit to Line", b.stretch_fit,
          "Fit a whole number of copies on the line, with no cut-off copy");
    check(r, "Thickness Along the Line", b.stretch_along,
          "Thickness and its inputs change how long the copies are, not how wide the strip is");
  }
  if (!stretched || searching()) {
    drag_dyn(r, b, BrushDynamic::Flow, "Stamp Opacity", "##flow", b.flow, 100.0f, 0.5f, 0.0f, 100.0f, "%.0f%%",
             "How solid each stamp is: lower, the line builds up from fainter stamps");
  }
  {
    /* Rendering: how overlapping stamps lay down paint. Older brushes' Merge Alpha shows as Light Glaze. */
    static const char *const names[BRUSH_RENDERING_COUNT] = {"Uniform Blending", "Light Glaze",  "Uniform Glaze",
                                                             "Intense Glaze",    "Heavy Glaze",  "Intense Blending"};
    static const char *const tips[BRUSH_RENDERING_COUNT] = {
        "Overlapping stamps darken the line, more with every stamp",
        "Overlapping stamps don't darken each other",
        "The line built up alone and laid on once, never past its opacity",
        "As Uniform Glaze, the stamps building up faster",
        "As Uniform Glaze, building up faster still",
        "Each stamp laid straight on, stronger than Uniform Blending's"};
    int shown = int(brush_rendering(b));
    if (combo_row(r, "Stamp Overlap", "##rendering", shown, names, tips, BRUSH_RENDERING_COUNT) &&
        shown != int(brush_rendering(b))) {
      b.rendering = shown;
      b.merged_alpha = false;
    }
  }
  ImGui::EndTable();
}

/* Shape Along Stroke: the stamps' angle, size and roundness along the line. Follow Pen
 * Direction is each brush layer's own, so one layer's stamps can lean with the pen while another's don't. */
static void shape_dynamics_section(Edit &r, BrushSettings &b)
{
  if (!fields_begin()) {
    return;
  }
  const bool stretched = tip_stretched(b);
  if (stretched && !searching()) {
    hint_row("Stretched: the strip always follows the line, and each random change comes once per copy");
  }
  if (!stretched || searching()) {
    heading("Orientation");
    check(r, "Follow Stroke Direction", b.align, "Each stamp turns with the line",
          "Direction");
    marks_next(MARK_PEN);
    check(r, "Turn Stamps With Pen Tilt", b.draw_follow_pen,
          "Turn each stamp the way the pen leans (needs a pen with tilt)",
          "Pen Direction");
    if (b.draw_follow_pen || searching()) {
      ImGui::BeginDisabled(!b.draw_follow_pen);
      percent(r, "Amount", "##pen_amount", b.draw_pen_amount, "How much of the pen's turn the stamps take");
      drag_scaled(r, "Angle Offset", "##pen_offset", b.draw_pen_offset, 1.0f, 1.0f, -180.0f, 180.0f, "%.0f deg",
                  "Added to the pen's turn");
      ImGui::EndDisabled();
    }
    drag_scaled(r, "Angle Jitter", "##jitter", b.jitter, 1.0f / DEG, 1.0f, 0.0f, 360.0f, "%.0f deg",
                "Each stamp turned at random by up to this much");
    drag_scaled(r, "Angle Drift", "##drift", b.angle_drift, 1.0f / DEG, 1.0f, 0.0f, 720.0f, "%.0f deg",
                "Smooth wandering of the stamps' turn along the line, in degrees");
  }
  heading("Size Variation");
  drag_scaled(r, "Size Wave", "##amp", b.size_variation_amp, 100.0f, 0.5f, 0.0f, 100.0f, "%.0f%%",
              "The width wanders smoothly along the line by up to this much");
  const bool waves = b.size_variation_amp > 0.0f || (b.angle_drift > 0.0f && !stretched);
  if (waves || searching()) {
    ImGui::BeginDisabled(!waves);
    drag_scaled(r, "Wave Length", "##scale", b.size_variation_scale, 100.0f, 0.5f, 1.0f, 1000.0f, "%.0f%%",
                "How long Size Wave's and Angle Drift's waves are");
    ImGui::EndDisabled();
  }
  ImGui::EndTable();
}

/* The picked brush layer's size in document units: the base's Drawing Size, an upper layer's own or its share of it. */
static float layer_size_units(const BrushSettings &whole, const BrushSettings &b, bool base)
{
  if (base || !b.layer_size_scales) {
    return b.draw_size;
  }
  return whole.draw_size * std::max(b.layer_scale, 0.0f);
}

static void layer_size_units_set(const BrushSettings &whole, BrushSettings &b, bool base, float size)
{
  size = std::clamp(size, 0.0001f, 10.0f);
  if (base || !b.layer_size_scales) {
    b.draw_size = size;
  }
  else if (whole.draw_size > 0.0f) {
    b.layer_scale = size / whole.draw_size;
  }
}

/* Scattering's Mode switched: the other mode set up to draw the line as it was, where both can. To Spray: the particles
 * are the stamps' size now and the brush's size the stamps' reach both ways (twice Scatter of their width), Both Axes
 * on; back: the stamps are the particles' size and Scatter the circle's width over twice it. Count and Bias are
 * Particle Density and Spray Deviation already. */
static void scatter_mode_set(const BrushSettings &whole, BrushSettings &b, bool base, int mode)
{
  if (mode == b.scatter_mode) {
    return;
  }
  const float size = layer_size_units(whole, b, base);
  if (mode == int(BrushScatterMode::Spray)) {
    const float circle = b.scatter > 0.0f ? size * 2.0f * b.scatter : size;
    b.particle_size = b.particle_unit == int(BrushParticleUnit::Pixels) ? size : size / std::max(circle, 0.0001f);
    layer_size_units_set(whole, b, base, circle);
    b.scatter_both = true;
  }
  else {
    const float particle = b.particle_unit == int(BrushParticleUnit::Pixels) ? b.particle_size : b.particle_size * size;
    b.scatter = particle > 0.0f ? std::clamp(size / (2.0f * particle), 0.0f, BRUSH_SCATTER_MOST) : 0.0f;
    layer_size_units_set(whole, b, base, particle);
  }
  b.scatter_mode = mode;
}

/* Spray's Direction of Particle: its angle, and a button opening which way the particles face before it, and Random. */
static void particle_direction_row(Edit &r, BrushSettings &b)
{
  const char *label = "Direction of Particle";
  if (!row_shown(label)) {
    return;
  }
  static const char *const names[BRUSH_PARTICLE_DIRECTION_COUNT] = {"None", "Direction of Line",
                                                                     "Direction of Whole Spray", "Spray Toward Center"};
  static const char *const tips[BRUSH_PARTICLE_DIRECTION_COUNT] = {
      "Each particle as the tip was made, turned by the angle", "Each particle along the line, turned by the angle",
      "Each particle at the tip's Angle, turned by the angle",
      "Each particle facing the circle's middle, turned by the angle"};
  label_cell(label);
  const float h = ImGui::GetFrameHeight();
  const float button_w = std::round(h * 1.2f);
  float deg = b.particle_angle / DEG;
  ImGui::SetNextItemWidth(ImGui::GetContentRegionAvail().x - button_w - UI_JOIN_GAP);
  ui_join_in_row(0, 2);
  if (ui_drag_float("##particle_angle", &deg, 1.0f, -180.0f, 180.0f, "%.0f deg", 0, -3600.0f, 3600.0f)) {
    b.particle_angle = deg * DEG;
    r.changed = true;
  }
  r.done |= ImGui::IsItemDeactivatedAfterEdit();
  {
    char tip[200];
    std::snprintf(tip, sizeof(tip), "Each particle turned this much more, from %s%s",
                  names[std::clamp(b.particle_direction, 0, BRUSH_PARTICLE_DIRECTION_COUNT - 1)],
                  b.particle_angle_random ? " (a random share of it each: Random)" : "");
    tooltip_disabled(tip);
  }
  ImGui::SameLine(0.0f, UI_JOIN_GAP);
  const ImVec2 at = ImGui::GetCursorScreenPos();
  const bool set = b.particle_direction != 0 || b.particle_angle_random;
  if (set) {
    ImGui::PushStyleColor(ImGuiCol_Button, ImGui::GetStyleColorVec4(ImGuiCol_ButtonActive));
  }
  ui_join_in_row(1, 2);
  if (ui_button("##particle_direction", button_w, h)) {
    ui_dropdown_open("##particle_direction_popover");
  }
  if (set) {
    ImGui::PopStyleColor();
  }
  tooltip_disabled("Which way the particles face before the angle, and Random");
  const ImVec2 c = at + ImVec2(button_w * 0.5f, h * 0.5f);
  ImGui::GetWindowDrawList()->AddTriangleFilled(c + ImVec2(-3.5f, -1.5f), c + ImVec2(3.5f, -1.5f),
                                                c + ImVec2(0.0f, 2.5f),
                                                set ? ui_col(UiColor::AccentButtonsOn) :
                                                      ImGui::GetColorU32(ImGuiCol_Text));
  if (ImGui::BeginPopup("##particle_direction_popover")) {
    ImGui::TextDisabled("Particles Face");
    for (int i = 0; i < BRUSH_PARTICLE_DIRECTION_COUNT; i++) {
      if (ImGui::Selectable(names[i], b.particle_direction == i)) {
        b.particle_direction = i;
        r.changed = r.done = true;
      }
      tooltip(tips[i]);
    }
    ImGui::Separator();
    if (ui_checkbox("Random", &b.particle_angle_random)) {
      r.changed = r.done = true;
    }
    tooltip("Each particle turned a random share of the angle");
    ImGui::BeginDisabled(!b.particle_angle_random);
    float pct = b.particle_angle_min * 100.0f;
    ImGui::SetNextItemWidth(h * 7.0f);
    if (ui_drag_float("##particle_angle_min", &pct, 0.5f, 0.0f, 100.0f, "Minimum  %.0f%%",
                      ImGuiSliderFlags_AlwaysClamp))
    {
      b.particle_angle_min = pct / 100.0f;
      r.changed = true;
    }
    r.done |= ImGui::IsItemDeactivatedAfterEdit();
    tooltip_disabled("The least share of the angle a particle is turned by, at random");
    ImGui::EndDisabled();
    ImGui::EndPopup();
  }
}

/* Scattering: two ways of spreading the stamps out. Scattering pushes each stamp off the line by a share of its own
 * width; Spray lands particles of their own size anywhere in the brush's circle. */
/* A jitter with a number and random draws of its own beside its setting's dynamics, which do the same (their Random
 * input): shown only for a brush made with it, which would draw other stamps with its dynamics' instead. Dragged to 0,
 * the row stays until it is let go of. */
static void older_jitter(Edit &r, const char *label, const char *id, float &value, const char *tip)
{
  static std::string dragged;
  if (value <= 0.0f && dragged != id) {
    return;
  }
  drag_scaled(r, label, id, value, 100.0f, 0.5f, 0.0f, 100.0f, "%.0f%%", tip);
  if (ImGui::IsItemActive()) {
    dragged = id;
  }
  else if (dragged == id) {
    dragged.clear();
  }
}

static void scattering_section(Context &C, Edit &r, BrushSettings &whole, BrushSettings &b, bool base)
{
  const float units_to_pixels = C.document ? float(C.document->height) * 0.5f : 540.0f;
  if (!fields_begin()) {
    return;
  }
  {
    static const char *const names[2] = {"Scattering", "Spray"};
    static const char *const tips[2] = {
        "Each stamp pushed off the line by a share of its own width",
        "Particles of their own size anywhere in the brush's circle"};
    int mode = b.scatter_mode;
    choice_row(r, "Mode", mode, names, tips, 2);
    if (mode != b.scatter_mode) {
      scatter_mode_set(whole, b, base, mode);
      r.changed = r.done = true;
    }
  }
  const bool fixed = b.spray_fixed && !b.spray_places.empty();
  if (b.scatter_mode == int(BrushScatterMode::Spray)) {
    {
      char hint[96];
      std::snprintf(hint, sizeof(hint), "Sprayed in the brush size, %.1f px across",
                    layer_size_units(whole, b, base) * units_to_pixels);
      heading("Spraying Effect", hint);
    }
    {
      static const char *const names[2] = {"Pixels", "Percent"};
      static const char *const tips[2] = {
          "Particles keep their own size; the brush sets the area",
          "Particles a share of the brush's size: a bigger brush, bigger particles"};
      int unit = b.particle_unit;
      choice_row(r, "Particle Size In", unit, names, tips, 2);
      if (unit != b.particle_unit) {
        /* The particles keep the size they are at the brush's size now. */
        const float size = std::max(layer_size_units(whole, b, base), 0.0001f);
        b.particle_size = unit == int(BrushParticleUnit::Pixels) ? b.particle_size * size : b.particle_size / size;
        b.particle_unit = unit;
        r.changed = r.done = true;
      }
    }
    if (b.particle_unit == int(BrushParticleUnit::Pixels)) {
      drag_dyn(r, b, BrushDynamic::ParticleSize, "Particle Size", "##particle_size", b.particle_size, units_to_pixels,
               0.05f, 0.1f, 200.0f, "%.1f px",
               "Each particle's width, which Spacing goes by");
    }
    else {
      drag_dyn(r, b, BrushDynamic::ParticleSize, "Particle Size", "##particle_size", b.particle_size, 100.0f, 0.2f,
               0.1f, 100.0f, "%.1f%%",
               "Each particle's width, a share of the brush's size");
    }
    ImGui::BeginDisabled(fixed);
    drag_int_dyn(r, b, BrushDynamic::Count, "Particle Density", "##count", b.count, 1, BRUSH_COUNT_MOST, "%d",
                 "Particles at each place, at least one");
    drag_scaled(r, "Spray Deviation", "##spray_bias", b.spray_bias, 100.0f, 0.5f, -100.0f, 100.0f, "%.0f",
                "Above 0 particles gather toward the middle, below 0 toward the rim");
    ImGui::EndDisabled();
    particle_direction_row(r, b);
    if (!b.spray_places.empty()) {
      check(r, "Fixed Pattern", b.spray_fixed,
            "Place particles by the brush's own pattern, not at random");
    }
    ImGui::EndTable();
    return;
  }
  heading("Place", "Pushed off the line by a share of the stamp's width");
  drag_dyn(r, b, BrushDynamic::Scatter, "Scatter", "##scatter", b.scatter, 100.0f, 1.0f, 0.0f,
           BRUSH_SCATTER_MOST * 100.0f, "%.0f%%",
           "Each stamp pushed off the line by up to this much of its width");
  check(r, "Both Axes", b.scatter_both, "Pushed anywhere around the place, not just across the line");
  heading("Stamps at Each Place");
  ImGui::BeginDisabled(fixed);
  drag_int_dyn(r, b, BrushDynamic::Count, "Count", "##count", b.count, 1, BRUSH_COUNT_MOST, "%d",
               "Stamps at each place");
  older_jitter(r, "Count Jitter", "##count_jitter", b.count_jitter,
               "Fewer stamps at random places, by up to this much. New brushes: Count's button, Random");
  drag_scaled(r, "Bias", "##spray_bias", b.spray_bias, 100.0f, 0.5f, -100.0f, 100.0f, "%.0f%%",
              "Where pushed stamps fall: -100% far out, 0 evenly, 100% near the line");
  ImGui::EndDisabled();
  if (!b.spray_places.empty()) {
    check(r, "Fixed Places", b.spray_fixed,
          "Place stamps by the brush's own list, not at random");
  }
  ImGui::EndTable();
}

/* Color: each stamp's colour and opacity along the stroke. The mixing space is Wet
 * Paint's, the whole brush's: named here, set there. */
/* Layer Color: this brush layer's own colour, laid on the drawing colour by its blend and mixed in by its strength. A
 * line keeps its own (set for new lines in the header's Options); what is set here is the brush's default. */
static void layer_color_rows(Edit &r, BrushSettings &b)
{
  heading("Layer Color", "The brush's default; Options in the header");
  check(r, "Use Layer Color", b.layer_color_on,
        "This layer's stamps take a colour of their own");
  if (!b.layer_color_on && !searching()) {
    return;
  }
  ImGui::BeginDisabled(!b.layer_color_on);
  if (row_shown("Layer Color")) {
    label_cell("Layer Color");
    float rgba[4] = {b.layer_color_r, b.layer_color_g, b.layer_color_b, 1.0f};
    bool finished = false;
    if (ui_color_edit("##layer_color", rgba, false, &finished, 0.0f, 0.0f, false)) {
      b.layer_color_r = rgba[0];
      b.layer_color_g = rgba[1];
      b.layer_color_b = rgba[2];
      r.changed = true;
    }
    r.done |= finished;
    tooltip("The colour this layer's stamps take by default");
  }
  drag_dyn(r, b, BrushDynamic::SubColor, "Strength", "##layer_color_strength", b.layer_color_strength, 100.0f, 0.5f,
           0.0f, 100.0f, "%.0f%%",
           "How much of the layer colour the stamps take");
  {
    static const char *const names[BRUSH_LAYER_COLOR_BLEND_COUNT] = {"Normal", "Multiply", "Screen", "Overlay",
                                                                     "Hue",    "Saturation", "Color"};
    static const char *const tips[BRUSH_LAYER_COLOR_BLEND_COUNT] = {
        "The layer colour itself",
        "Darker: the drawing colour times the layer colour",
        "Lighter: the drawing colour lit by the layer colour",
        "Darks darker and lights lighter, by the layer colour",
        "The layer colour's hue, the drawing colour's saturation and brightness",
        "The layer colour's saturation, the drawing colour's hue and brightness",
        "The layer colour's hue and saturation, the drawing colour's brightness"};
    combo_row(r, "Color Blend", "##layer_color_blend", b.layer_color_blend, names, tips,
              BRUSH_LAYER_COLOR_BLEND_COUNT, {int(BrushLayerColorBlend::Multiply), int(BrushLayerColorBlend::Hue)},
              "How the layer colour is laid on the drawing colour");
  }
  ImGui::EndDisabled();
}

static void color_section(Edit &r, BrushSettings &whole, BrushSettings &b)
{
  if (!fields_begin()) {
    return;
  }
  if (tip_stretched(b) && !searching()) {
    hint_row("Stretched: random changes come once per copy of the picture; pressure, speed and tilt follow the pen "
             "along the strip");
  }
  layer_color_rows(r, b);
  if ((b.layer_color_on && b.layer_color_blend == int(BrushLayerColorBlend::Normal)) && !searching()) {
    ImGui::TableNextRow();
    ImGui::TableSetColumnIndex(1);
    ImGui::TextDisabled("Mixed in %s:", whole.mix_space == int(BrushMixSpace::Cone) ? "Pigment" : "Standard (RGB)");
    ImGui::SameLine(0.0f, 4.0f);
    ImGui::PushStyleColor(ImGuiCol_Text, ui_col(UiColor::AccentText));
    ImGui::TextUnformatted("Color Mixing > Mix Colors In");
    ImGui::PopStyleColor();
    if (ImGui::IsItemHovered()) {
      ImGui::SetMouseCursor(ImGuiMouseCursor_Hand);
      ImGui::SetTooltip("Set in Color Mixing, for the whole brush");
    }
    if (ImGui::IsItemClicked()) {
      g_window.section = WET;
    }
  }
  ui_group_gap();
  /* A shift taken up from nothing changes at random, either way (its Random input on, -100% to 100%), as the
   * tooltip says; its dynamics popover can still make it a steady shift or one way. */
  const auto shift_row = [&](BrushDynamic which, const char *label, const char *id, float &amount, const char *tip) {
    const float was = amount;
    drag_dyn(r, b, which, label, id, amount, 100.0f, 0.5f, 0.0f, 100.0f, "%.0f%%", tip);
    BrushInputDynamics &random = b.dynamics[which][BrushInput::Random];
    /* As it was before that, for a drag put back (Esc). */
    static std::map<int, BrushInputDynamics> before;
    if (was <= 0.0f && amount > 0.0f && !random.on) {
      before[int(which)] = random;
      random.on = true;
      random.min = -1.0f;
      random.max = 1.0f;
    }
    else if (const auto it = before.find(int(which)); it != before.end() && was > 0.0f && amount <= 0.0f) {
      BrushInputDynamics turned_on = it->second;
      turned_on.on = true;
      turned_on.min = -1.0f;
      turned_on.max = 1.0f;
      if (random == turned_on) {
        random = it->second;
      }
      before.erase(it);
    }
  };
  shift_row(BrushDynamic::Hue, "Hue Shift", "##hue", b.hue_drift,
            "Each stamp's hue changed at random, by up to this much");
  shift_row(BrushDynamic::Saturation, "Saturation Shift", "##sat", b.sat_drift,
            "Each stamp's saturation changed at random, by up to this much");
  shift_row(BrushDynamic::Value, "Brightness Shift", "##val", b.val_drift,
            "Each stamp's brightness changed at random, by up to this much");
  {
    static const char *const names[2] = {"Stamp", "Whole Stroke"};
    static const char *const tips[2] = {"The colour changes at every stamp", "The colour changes once for each line"};
    int every = b.color_per_line ? 1 : 0;
    choice_row(r, "Change Every", every, names, tips, 2);
    b.color_per_line = every == 1;
  }
  /* The line's own changes are the whole brush's: every brush layer starts from them. */
  if (&b == &whole && !b.color_per_line) {
    ui_group_gap();
    drag_scaled(r, "Line Hue Shift", "##line_hue", b.line_hue_drift, 100.0f, 0.5f, 0.0f, 200.0f, "%.0f%%",
                "Each line's hue changed at random, by up to this much; its stamps' changes come on top");
    drag_scaled(r, "Line Saturation Shift", "##line_sat", b.line_sat_drift, 100.0f, 0.5f, 0.0f, 100.0f, "%.0f%%",
                "Each line's saturation changed at random, by up to this much; its stamps' changes come on top");
    drag_scaled(r, "Line Brightness Shift", "##line_val", b.line_val_drift, 100.0f, 0.5f, 0.0f, 100.0f, "%.0f%%",
                "Each line's brightness changed at random, by up to this much; its stamps' changes come on top");
    if (b.layer_color_on) {
      drag_scaled(r, "Line Layer Color", "##line_layer", b.line_layer_color, 100.0f, 0.5f, 0.0f, 100.0f, "%.0f%%",
                  "Up to this much of the layer color mixed into each line's color, at random");
    }
  }
  older_jitter(r, "Opacity Jitter", "##opacity_jitter", b.opacity_jitter,
               "Each stamp more see-through at random, by up to this much. New brushes: Stamp Opacity's button, Random");
  ImGui::EndTable();
}

/* Global Blend Mode: how the finished stroke is laid on what is under it (Blend Mode's). */
static void blend_row(Edit &r, BrushSettings &b)
{
  static const char *const names[BRUSH_BLEND_COUNT] = {
      "Normal",       "Darken",      "Multiply",     "Color Burn",   "Linear Burn",  "Subtract",   "Darker Color",
      "Lighten",      "Screen",      "Color Dodge",  "Glow Dodge",   "Add",          "Add (Glow)", "Lighter Color",
      "Overlay",      "Soft Light",  "Hard Light",   "Vivid Light",  "Linear Light", "Pin Light",  "Hard Mix",
      "Difference",   "Exclusion",   "Hue",          "Saturation",   "Color",        "Brightness", "Divide",
      "Erase",        "Behind",      "Replace Alpha", "Dark Burn",   "Light Burn",   "Compare Density",
      "Erase by Compare"};
  /* Each mode's own (brush_put_down): the darkening and mixing ones paint over see-through paint as over white paper,
   * the lightening ones work only on paint already there. */
  static const char *const tips[BRUSH_BLEND_COUNT] = {
      "The stroke laid over what is there",
      "The darker of the stroke and the paint under it",
      "The paint under it darkened by the stroke's colour",
      "The paint under it deepened by the stroke, only where there is paint",
      "The two added less white: darker than Multiply",
      "The stroke's colour taken from the paint under it",
      "Whichever whole colour is darker; only where there is paint already",
      "The lighter of the stroke and the paint, only where there is paint",
      "The paint lightened by the stroke, only where there is paint",
      "The paint brightened by the stroke, only where there is paint",
      "Color Dodge laid on as a glow, stronger while see-through; only where there is paint already",
      "The two added; only where there is paint already",
      "Add laid on as a glow, stronger while see-through; only where there is paint already",
      "Whichever whole colour is lighter; only where there is paint already",
      "Lights lighter and darks darker, only where there is paint",
      "A gentle Overlay; only where there is paint already",
      "The stroke's colour lighting or darkening the paint under it",
      "A stronger Hard Light, burning or dodging by the stroke; only where there is paint already",
      "The paint lighter or darker by twice the stroke's change from grey; only where there is paint already",
      "The paint kept where the stroke's lightness allows; only where there is paint already",
      "Each colour channel full or empty, by whether the two add up to full; only where there is paint already",
      "The difference between the two colours",
      "A softer Difference",
      "The stroke's hue with the paint's saturation and lightness; only where there is paint already",
      "The stroke's saturation with the paint's hue and lightness; only where there is paint already",
      "The stroke's hue and saturation with the paint's lightness; only where there is paint already",
      "The stroke's lightness with the paint's hue and saturation",
      "The paint divided by the stroke's colour, only where there is paint",
      "Takes paint away",
      "Paints under what is there, showing only through what is see-through",
      "Sets how see-through the paint is where the stroke covers",
      "The paint darkened by the stroke's opacity, whatever its colour",
      "The paint lightened by the stroke's opacity, whatever its colour",
      "The stroke only where the paint under it isn't denser",
      "Takes paint away only where the stroke is stronger than what is left"};
  combo_row(r, "Global Blend Mode", "##blend", b.blend, names, tips, BRUSH_BLEND_COUNT,
            {int(BrushBlend::Darken), int(BrushBlend::Lighten), int(BrushBlend::Overlay), int(BrushBlend::Difference),
             int(BrushBlend::Hue), int(BrushBlend::Erase)},
            "How the finished stroke is laid on the paint under it");
}

/* The brush layer the per-layer sections edit (the base, the brush itself, or one above it). */
static BrushSettings &layer_picked(BrushSettings &b)
{
  g_window.layer = std::clamp(g_window.layer, 0, int(b.dual.tip.size()));
  return g_window.layer == 0 ? b : b.dual.tip[size_t(g_window.layer - 1)];
}

/* A brush layer's name in the list: its tip's. */
static std::string layer_name(const BrushSettings &layer)
{
  if (layer.name.empty()) {
    return "Solid";
  }
  const Brush *brush = brush_find(layer.name);
  return brush ? brush->name : layer.name;
}

bool brush_layer_colors_shown(Document & /*doc*/, const BrushSettings &b)
{
  return brush_layer_colors_any(b);
}

bool brush_layer_colors_rows(Document &doc, BrushSettings &b, bool *r_finished, const char *ids, bool several,
                             bool others_changed, bool *r_reset)
{
  bool changed = false;
  bool finished = false;
  ImGui::PushID(ids);
  /* Only the colours of the layers with Layer Color on: the switch, Strength and Color Blend are Brush Settings'. */
  const int count = 1 + int(b.dual.tip.size());
  for (int i = 0; i < count; i++) {
    BrushSettings &layer = i == 0 ? b : b.dual.tip[size_t(i - 1)];
    if (!layer.layer_color_on) {
      continue;
    }
    ImGui::PushID(i);
    const std::string name = count == 1 ? std::string("Layer Color") :
                             i == 0     ? std::string("Base Color") :
                                          "Layer " + std::to_string(i + 1) + " Color";
    ui_row_label(name.c_str());
    float rgba[4] = {layer.layer_color_r, layer.layer_color_g, layer.layer_color_b, 1.0f};
    bool done = false;
    if (ui_color_edit("##layer_color", rgba, false, &done, 0.0f, ImGui::GetContentRegionAvail().x, false)) {
      layer.layer_color_r = rgba[0];
      layer.layer_color_g = rgba[1];
      layer.layer_color_b = rgba[2];
      changed = true;
    }
    finished |= done;
    if (ImGui::IsItemHovered(ImGuiHoveredFlags_DelayNormal) && !ImGui::IsPopupOpen("##picker")) {
      ImGui::SetTooltip("The colour this line's %s lays on the drawing colour (%s)",
                        i == 0 ? "brush" : "brush layer", layer_name(layer).c_str());
    }
    ImGui::PopID();
  }
  /* Reset: the colours its brush was saved with (only the colours). */
  const BrushSettings *saved = brush_preset_settings_find(doc, b.preset);
  ui_row_label("");
  ImGui::BeginDisabled(!others_changed && (!saved || brush_layer_color_rgbs_same(*saved, b)));
  if (ui_button("Reset", ImGui::GetContentRegionAvail().x)) {
    if (saved) {
      brush_layer_color_rgbs_copy(*saved, b);
    }
    changed = finished = *r_reset = true;
  }
  color_picker_place_add("layer_colors_reset", ImGui::GetItemRectMin(), ImGui::GetItemRectMax());
  ImGui::EndDisabled();
  if (ImGui::IsItemHovered(ImGuiHoveredFlags_DelayNormal | ImGuiHoveredFlags_AllowWhenDisabled)) {
    if (several) {
      ImGui::SetTooltip("Each line picked back to the colours its own brush was saved with");
    }
    else {
      ImGui::SetTooltip(saved ? "Back to the colours the brush %s was saved with" :
                                "Only a line drawn with a saved brush has colours to go back to",
                        b.preset.c_str());
    }
  }
  ImGui::PopID();
  if (r_finished) {
    *r_finished = finished;
  }
  return changed;
}

/* Blending: how the picked brush layer, one above the base, combines with the layers below. The base has none: how it is
 * laid is the whole stroke's Blend Mode (section_left_out). While searching on the base, the first upper layer's rows are
 * shown, so they can be found. */
static void blending_section(Edit &r, BrushSettings &b, int layer)
{
  if (!fields_begin()) {
    return;
  }
  BrushSettings *tip = layer > 0 ? &b.dual.tip[size_t(layer - 1)] : searching() && !b.dual.tip.empty() ? &b.dual.tip[0]
                                                                                                        : nullptr;
  if (tip && (row_kept("Layer Blend Mode") || row_kept("Affects"))) {
    heading(layer_name(*tip).c_str(), "Combines onto brush layers below");
    static const char *const mode_names[BRUSH_DUAL_MODE_COUNT] = {
        "Normal",    "Multiply",   "Add",         "Subtract",    "Darken",   "Lighten", "Screen",
        "Overlay",   "Color Dodge", "Color Burn", "Linear Burn", "Hard Mix", "Height"};
    static const char *const mode_tips[BRUSH_DUAL_MODE_COUNT] = {
        "This layer paints wherever it lays, as well as where the layers below do",
        "Paint kept only where both this layer and the layers below lay",
        "This layer's coverage added to the layers' below",
        "This layer's coverage taken from the layers' below",
        "The weaker of this layer and the layers below",
        "The stronger of this layer and the layers below",
        "Both together, never past full",
        "Faint paint below weakened or strengthened by this layer",
        "The paint below strengthened by this layer; full paint stays full",
        "The paint below weakened where this layer lays little",
        "Both added less a full coat: paint only where together they pass full",
        "The layers below doubled, less what this layer leaves bare",
        "This layer as the paper's height for the paint below"};
    combo_row(r, "Layer Blend Mode", "##layer_mode", tip->dual_mode, mode_names, mode_tips, BRUSH_DUAL_MODE_COUNT, {},
              "How this layer combines with the layers below it");
    {
      static const char *const names[BRUSH_LAYER_AFFECTS_COUNT] = {"Shape Mask", "Shape & Color", "Color Only"};
      static const char *const tips[BRUSH_LAYER_AFFECTS_COUNT] = {
          "Only where the line lays paint: a texture or mask over the layers below",
          "Where it lays paint, and its colour into theirs by the same mode",
          "Only the colour, as much as it lays: the shape stays the layers' below"};
      choice_row(r, "Affects", tip->layer_affects, names, tips, BRUSH_LAYER_AFFECTS_COUNT);
    }
  }
  ImGui::EndTable();
}


/* A brush layer to start from: the line's own tip, half its size, a little apart. */
static BrushSettings dual_tip_default(const BrushSettings &b)
{
  BrushSettings tip;
  tip.name = b.name.empty() ? std::string(BRUSH_ROUND_TIP) : b.name;
  tip.draw_size = b.draw_size * 0.5f;
  tip.layer_scale = 0.5f;
  tip.spacing = 0.5f;
  return tip;
}

/* Brush Layers, in the section list: the brush itself at the bottom (the base) and up to three tips piled over it, each
 * combining with the ones below by its own mode; the picked one is what the Brush Layer sections edit. The look is
 * Properties' Shapes list's: striped rows, the picked one in the list blue, empty stripes to the bottom, and beside it
 * + (add), - (delete) and a menu (duplicate, move up and down). Picking a layer while a Whole Stroke section shows
 * goes to its Blending. */
static void brush_layers_list(Edit &r, BrushSettings &b)
{
  #define LIST_BG ui_col(UiColor::ListBack)
  #define LIST_ALT ui_col(UiColor::ListRowAlt)
  #define LIST_ACTIVE ui_col(UiColor::AccentListsFill)
  #define LIST_HOVER ui_col(UiColor::ListRowHover)
  WindowState &w = g_window;
  std::vector<BrushSettings> &above = b.dual.tip;
  layer_picked(b);
  const int count = int(above.size()) + 1;
  const float h = ImGui::GetFrameHeight();
  const float side_gap = 4.0f;
  const ImVec2 at = ImGui::GetCursorScreenPos() + ImVec2(8.0f, 0.0f);
  const float list_w = ImGui::GetContentRegionAvail().x - 8.0f - 6.0f - h - side_gap;
  /* A spare stripe or more under the rows (at least three in all), then the grip's dots. */
  const int stripes = std::max(count, 3);
  const float grip_h = 8.0f;
  const ImVec2 list_size(list_w, float(stripes) * h + grip_h);
  ImDrawList *dl = ImGui::GetWindowDrawList();
  dl->AddRectFilled(at, at + list_size, LIST_BG, 4.0f);
  dl->PushClipRect(at, at + list_size, true);
  int stripe = 0;
  for (int i = count - 1; i >= 0; i--, stripe++) {
    BrushSettings &layer = i == 0 ? b : above[size_t(i - 1)];
    ImGui::PushID(i);
    const ImVec2 row(at.x, at.y + float(stripe) * h);
    ImGui::SetCursorScreenPos(row);
    ImGui::SetNextItemAllowOverlap();
    if (ImGui::InvisibleButton("##layer_row", ImVec2(list_w, h))) {
      w.layer = i;
      if (!section_per_layer(w.section) || (i == 0 && w.section == BLENDING)) {
        w.section = i == 0 ? TIP : BLENDING;
      }
    }
    const bool hovered = ImGui::IsItemHovered();
    tooltip(i == 0 ? "Bottom brush layer (Base): the brush itself"
                   : "A tip along the same line, combined with the layers below");
    const bool active = w.layer == i;
    dl->AddRectFilled(row, row + ImVec2(list_w, h),
                      active ? LIST_ACTIVE : hovered ? LIST_HOVER : stripe % 2 == 0 ? LIST_BG : LIST_ALT);
    /* The tip's swatch: a dark ring, as a shape's in the Shapes list. */
    const ImVec2 swatch(row.x + 7.0f + 5.0f, row.y + h * 0.5f);
    dl->AddCircle(swatch, 4.0f, ui_col(UiColor::BrushSettingsSwatchRing), 16, 2.0f);
    float right = row.x + list_w - 5.0f;
    if (i > 0) {
      /* The eye: hides a layer above the base while tuning the rest. */
      const float s = h;
      const ImVec2 eye(right - s, row.y);
      ImGui::SetCursorScreenPos(eye);
      if (ImGui::InvisibleButton("##eye", ImVec2(s, s))) {
        layer.layer_hidden = !layer.layer_hidden;
        r.changed = r.done = true;
      }
      tooltip(layer.layer_hidden ? "Hidden: show this brush layer" : "Show or hide this brush layer");
      ui_icon_centered(dl, layer.layer_hidden ? "eye_closed" : "eye_open", eye + ImVec2(s, s) * 0.5f, 14.0f,
                       layer.layer_hidden ? ui_col(UiColor::BrushSettingsEyeHidden) : ui_col(UiColor::BrushSettingsEye));
      right = eye.x - 2.0f;
      /* Layers above the base show only in Rendered view on vector layers. */
      right -= mark_size();
      marks_draw(dl, ImVec2(right, row.y), h, MARK_RENDERED,
                 "Layers above the base: on vector layers, seen only in Rendered view (Z)");
      right -= 4.0f;
    }
    const std::string name = layer_name(layer);
    dl->PushClipRect(row, ImVec2(right, row.y + h), true);
    dl->AddText(ImVec2(swatch.x + 5.0f + 6.0f, row.y + (h - ImGui::GetTextLineHeight()) * 0.5f),
                layer.layer_hidden && i > 0 ? ui_col(UiColor::TextHidden) : ui_col(UiColor::Text),
                name.c_str());
    dl->PopClipRect();
    ImGui::PopID();
  }
  for (; stripe < stripes; stripe++) {
    const ImVec2 row(at.x, at.y + float(stripe) * h);
    dl->AddRectFilled(row, row + ImVec2(list_w, h), stripe % 2 == 0 ? LIST_BG : LIST_ALT);
  }
  {
    /* The grip's dots along the bottom, as the Shapes list's (it doesn't resize: the list holds at most four). */
    const float y = at.y + float(stripes) * h;
    dl->AddRectFilled(ImVec2(at.x, y), ImVec2(at.x + list_w, y + grip_h), LIST_BG);
    for (int gx = 0; gx < 4; gx++) {
      dl->AddCircleFilled(ImVec2(at.x + list_w * 0.5f - 6.0f + float(gx) * 4.0f, y + grip_h * 0.5f), 1.0f,
                          ui_col(UiColor::BrushSettingsGrip));
    }
  }
  dl->PopClipRect();
  dl->AddRect(at, at + list_size, ui_col(UiColor::BoxOutlineDark), 4.0f);
  /* Beside it: + (add), - (delete) and the menu. */
  const float sx = at.x + list_w + side_gap;
  const ImU32 ink = ui_col(UiColor::Text);
  const auto side = [&](const char *id, int n, bool enabled, const char *tip) {
    ImGui::SetCursorScreenPos(ImVec2(sx, at.y + float(n) * (h + 1.0f)));
    ImGui::BeginDisabled(!enabled);
    const bool clicked = ui_button(id, h, h);
    ImGui::EndDisabled();
    tooltip_disabled(tip);
    return clicked;
  };
  const bool room = count < BRUSH_LAYERS_MOST;
  if (side("##layer_add", 0, room,
           room ? "Add a brush layer on top: the brush's tip, half its size" : "A brush holds at most four layers")) {
    above.push_back(dual_tip_default(b));
    w.layer = int(above.size());
    w.section = BLENDING;
    r.changed = r.done = true;
  }
  {
    const ImVec2 c(sx + h * 0.5f, at.y + h * 0.5f);
    const ImU32 col = room ? ink : ui_col(UiColor::Text, 97);
    dl->AddLine(c - ImVec2(4.5f, 0.0f), c + ImVec2(4.5f, 0.0f), col, 1.5f);
    dl->AddLine(c - ImVec2(0.0f, 4.5f), c + ImVec2(0.0f, 4.5f), col, 1.5f);
  }
  if (side("##layer_remove", 1, w.layer > 0,
           w.layer == 0 ? "The base can't be deleted: it holds the whole brush's settings"
                        : "Delete the picked brush layer")) {
    above.erase(above.begin() + (w.layer - 1));
    w.layer -= 1;
    r.changed = r.done = true;
  }
  {
    const ImVec2 c(sx + h * 0.5f, at.y + (h + 1.0f) + h * 0.5f);
    dl->AddLine(c - ImVec2(4.5f, 0.0f), c + ImVec2(4.5f, 0.0f), w.layer > 0 ? ink : ui_col(UiColor::Text, 97),
                1.5f);
  }
  if (side("##layer_more", 2, true, "Duplicate or reorder the picked brush layer")) {
    ui_dropdown_open("##layer_menu");
  }
  ui_icon_centered(dl, "arrow_down", ImVec2(sx + h * 0.5f, at.y + 2.0f * (h + 1.0f) + h * 0.5f), 12.0f, ink);
  if (ImGui::BeginPopup("##layer_menu")) {
    if (ImGui::MenuItem("Duplicate Layer", nullptr, false, room)) {
      BrushSettings tip = layer_picked(b);
      tip.dual.tip.clear();
      if (w.layer == 0) {
        tip.dual_mode = int(BrushDualMode::Normal);
        tip.layer_affects = int(BrushLayerAffects::Shape);
        tip.layer_color_from = int(BrushLayerColorFrom::Line);
        tip.layer_opacity = 1.0f;
        tip.layer_hidden = false;
      }
      above.insert(above.begin() + w.layer, tip);
      w.layer += 1;
      r.changed = r.done = true;
    }
    if (ImGui::MenuItem("Move Up", nullptr, false, w.layer > 0 && w.layer < count - 1)) {
      std::swap(above[size_t(w.layer - 1)], above[size_t(w.layer)]);
      w.layer += 1;
      r.changed = r.done = true;
    }
    if (ImGui::MenuItem("Move Down", nullptr, false, w.layer > 1)) {
      std::swap(above[size_t(w.layer - 1)], above[size_t(w.layer - 2)]);
      w.layer -= 1;
      r.changed = r.done = true;
    }
    ImGui::EndPopup();
  }
  ImGui::SetCursorScreenPos(ImVec2(at.x - 8.0f, at.y + std::max(list_size.y, 3.0f * (h + 1.0f)) + 4.0f));
  ImGui::Dummy(ImVec2(0.0f, 0.0f));
}

/* The Draw tool's pressure curve (editors/viewport.cc). */
void pressure_curve_edit(InkSettings &ink);

/* ------------------------------------------------------------------------------------------------
 * Drawing: how the brush makes a line as it is drawn (the Traced engine: its stabilizer, data/traced_stabilizer.hh, its
 * stamps, gpu/raster_traced.cc). */

/* A row of buttons, one picked (`value` its index), as the Point panel's Corner. */
static void choice_row(Edit &r, const char *label, int &value, const char *const *names, const char *const *tips,
                       int count, const int *option_marks)
{
  std::string options;
  for (int i = 0; i < count; i++) {
    options += std::string(i ? " " : "") + names[i];
  }
  row_value(value);
  if (!row_shown(label, options.c_str())) {
    return;
  }
  label_cell(label);
  /* Joined, an enum row: one picked, in the selection blue. */
  const float w = (ImGui::GetContentRegionAvail().x - UI_JOIN_GAP * float(count - 1)) / float(count);
  const float h = ImGui::GetFrameHeight();
  ImGui::PushID(label);
  for (int i = 0; i < count; i++) {
    const bool picked = value == i;
    if (i > 0) {
      ImGui::SameLine(0.0f, UI_JOIN_GAP);
    }
    if (picked) {
      ImGui::PushStyleColor(ImGuiCol_Button, ImGui::GetStyleColorVec4(ImGuiCol_ButtonActive));
      ImGui::PushStyleColor(ImGuiCol_ButtonHovered, ImGui::GetStyleColorVec4(ImGuiCol_ButtonActive));
    }
    ImGui::PushID(i);
    const ImVec2 at = ImGui::GetCursorScreenPos();
    ui_join_in_row(i, count);
    if (ui_button("##choice", w, h) && !picked) {
      value = i;
      r.changed = r.done = true;
    }
    ImGui::PopID();
    if (picked) {
      ImGui::PopStyleColor(2);
    }
    tooltip(tips ? tips[i] : nullptr);
    /* Its name in the middle, after its mark (the Rendered view's on options Solid leaves out); clipped to the button. */
    const int marks = option_marks ? option_marks[i] : 0;
    ImDrawList *dl = ImGui::GetWindowDrawList();
    const float text_w = ImGui::CalcTextSize(names[i]).x, mw = marks_width(marks);
    const float x = std::max(at.x + 4.0f, std::round(at.x + (w - text_w - mw) * 0.5f));
    dl->PushClipRect(at, at + ImVec2(w, h), true);
    const float tx = marks_draw(dl, ImVec2(x, at.y), h, marks, nullptr);
    text_found(dl, ImVec2(tx, std::round(at.y + (h - ImGui::GetTextLineHeight()) * 0.5f)),
               picked ? ui_col(UiColor::AccentButtonsOn) : ImGui::GetColorU32(ImGuiCol_Text), names[i]);
    dl->PopClipRect();
  }
  ImGui::PopID();
}

/* A dropdown row: `value` one of `names` (each with its tooltip, if any); a separator before each index in
 * `breaks`. False when the search left it out. */
static bool combo_row(Edit &r, const char *label, const char *id, int &value, const char *const *names,
                      const char *const *tips, int count, std::initializer_list<int> breaks, const char *tip)
{
  std::string options;
  for (int i = 0; i < count; i++) {
    options += std::string(i ? " " : "") + names[i];
  }
  row_value(value);
  if (!row_shown(label, options.c_str())) {
    return false;
  }
  label_cell(label);
  const int shown = std::clamp(value, 0, count - 1);
  if (ImGui::BeginCombo(id, names[shown], count > 12 ? ImGuiComboFlags_HeightLarge : 0)) {
    for (int i = 0; i < count; i++) {
      if (std::find(breaks.begin(), breaks.end(), i) != breaks.end()) {
        ImGui::Separator();
      }
      if (ImGui::Selectable(names[i], i == shown) && i != shown) {
        value = i;
        r.changed = r.done = true;
      }
      tooltip(tips ? tips[i] : nullptr);
    }
    ImGui::EndCombo();
  }
  tooltip(tip ? tip : tips ? tips[shown] : nullptr);
  return true;
}

/* A share (0-1) shown as a percentage. */
static void percent(Edit &r, const char *label, const char *id, float &value, const char *tip)
{
  drag_scaled(r, label, id, value, 100.0f, 0.5f, 0.0f, 100.0f, "%.0f%%", tip);
}

/* ------------------------------------------------------------------------------------------------
 * Dynamics: what moves a setting as the line is drawn, in a popover from the button beside its field. */

static const char *const DYNAMIC_INPUT_NAMES[BRUSH_INPUT_COUNT] = {
    "Pressure", "Tilt", "Speed", "Random", "Start and End", "Direction", "Line Random", "Distance"};
static const char *const DYNAMIC_INPUT_SHORT[BRUSH_INPUT_COUNT] = {
    "Pressure", "Tilt", "Speed", "Random", "Taper", "Direction", "Line", "Distance"};
static const char *const DYNAMIC_INPUT_TIPS[BRUSH_INPUT_COUNT] = {
    "How hard the pen presses", "How far the pen leans, from upright to lying flat",
    "How fast the pen moves; full at 4 screen pixels a millisecond",
    "A new random amount for each stamp", "How far into the line's start or end taper the place is",
    "Which way the line goes: up, sideways or down (thick downstrokes, say)",
    "One random amount for the whole line, so no two lines are quite alike",
    "How far along the line the place is, over a length set below"};
/* The whole brush being edited (the base layer), whose Distance length every layer's popover sets. */
static BrushSettings *g_whole_brush = nullptr;
/* The input whose curve the open popover shows. */
static int g_dynamics_input = 0;

static void tooltip_disabled(const char *tip)
{
  if (tip && ImGui::IsItemHovered(ImGuiHoveredFlags_DelayNormal | ImGuiHoveredFlags_AllowWhenDisabled)) {
    ImGui::SetTooltip("%s", tip);
  }
}

/* What each input reads, left to right along its curve, in words. */
static const char *const DYNAMIC_INPUT_ENDS[BRUSH_INPUT_COUNT][2] = {
    {"Light", "Firm"}, {"Upright", "Flat"}, {"Slow", "Fast"}, {"Low roll", "High roll"}, {"At the tip", "Full width"},
    {"Up", "Down"}, {"Low roll", "High roll"}, {"Start", "End"}};

/* Settings whose preview line shows them as see-through rather than as width. */
static bool dynamic_as_alpha(BrushDynamic which)
{
  return which == BrushDynamic::Opacity || which == BrushDynamic::Flow || which == BrushDynamic::SubColor ||
         which == BrushDynamic::GrainDepth;
}

/* A straight curve from (0, 0) to (1, 1), its handles a third of the way along. */
static TimingCurve dynamics_curve_straight()
{
  TimingCurve c;
  c.points.resize(2);
  c.points[0].out = {1.0f / 3.0f, 1.0f / 3.0f};
  c.points[1].co = {1.0f, 1.0f};
  c.points[1].in = {-1.0f / 3.0f, -1.0f / 3.0f};
  return c;
}

/* The quick curves: Linear, Rise Early (up fast, then easing), Rise Late (slow, then up), and Flip (the curve upside
 * down). */
static TimingCurve dynamics_curve_preset(int which, const TimingCurve &now)
{
  TimingCurve c = dynamics_curve_straight();
  switch (which) {
    case 1:
      c.points[0].out = {0.08f, 0.55f};
      c.points[1].in = {-0.45f, 0.0f};
      break;
    case 2:
      c.points[0].out = {0.45f, 0.0f};
      c.points[1].in = {-0.08f, -0.55f};
      break;
    case 3:
      c = now.empty() ? dynamics_curve_straight() : now;
      for (TimingPoint &p : c.points) {
        p.co.y = 1.0f - p.co.y;
        p.in.y = -p.in.y;
        p.out.y = -p.out.y;
      }
      break;
    default:
      break;
  }
  return c;
}

/* An input's curve, small, in `a`..`a + size` (a dark well), bright while on. */
static void dynamics_mini_curve(ImDrawList *dl, ImVec2 a, ImVec2 size, const BrushInputDynamics &d)
{
  dl->AddRectFilled(a, a + size, WELL_BG, 2.0f);
  constexpr int N = 16;
  ImVec2 pts[N];
  for (int i = 0; i < N; i++) {
    const float x = float(i) / float(N - 1);
    const float y = std::clamp(brush_input_curve(d, x), 0.0f, 1.0f);
    pts[i] = ImVec2(a.x + 1.0f + x * (size.x - 2.0f), a.y + size.y - 1.0f - y * (size.y - 2.0f));
  }
  dl->AddPolyline(pts, N, d.on ? ui_col(UiColor::Text) : ui_col(UiColor::BrushSettingsCurveOff), ImDrawFlags_None,
                  1.2f);
}

/* What the setting does along the input, as a line: wider (or more solid) where its curve sends it higher. */
static void dynamics_preview(ImDrawList *dl, ImVec2 a, ImVec2 size, const BrushInputDynamics &d, bool alpha)
{
  dl->AddRectFilled(a, a + size, WELL_BG, 4.0f);
  const float most = std::max({1.0f, d.min, d.max});
  const auto value = [&](float x) {
    return std::max(0.0f, d.min + brush_input_curve(d, x) * (d.max - d.min)) / most;
  };
  constexpr int N = 60;
  const float x0 = a.x + 8.0f, w = size.x - 16.0f, cy = a.y + size.y * 0.5f;
  for (int i = 0; i < N; i++) {
    const float f0 = float(i) / float(N), f1 = float(i + 1) / float(N);
    if (alpha) {
      const int op = int(std::round(std::clamp(value((f0 + f1) * 0.5f), 0.0f, 1.0f) * 255.0f));
      dl->AddRectFilled(ImVec2(x0 + f0 * w, cy - 4.0f), ImVec2(x0 + f1 * w + 0.6f, cy + 4.0f),
                        ui_col(UiColor::Text, op));
    }
    else {
      const float half = size.y * 0.5f - 3.0f;
      const float h0 = std::max(0.3f, value(f0) * half), h1 = std::max(0.3f, value(f1) * half);
      dl->AddQuadFilled(ImVec2(x0 + f0 * w, cy - h0), ImVec2(x0 + f1 * w, cy - h1), ImVec2(x0 + f1 * w, cy + h1),
                        ImVec2(x0 + f0 * w, cy + h0), ui_col(UiColor::Text));
    }
  }
}

/* The dynamics popover, plainly: one list of what can change the setting (each switched on or off, its curve and range
 * at a glance), and under it the picked input's editor in words: what it does, its curve with its sides named for what
 * the input reads and its range on its ends (Highest at the top, Lowest at the bottom), a line showing what it does,
 * and quick curves. */
static void dynamics_popover(Edit &r, BrushSettings &b, BrushDynamic which, const char *name)
{
  ImDrawList *dl = ImGui::GetWindowDrawList();
  const float h = ImGui::GetFrameHeight();
  ImGui::Text("%s Dynamics", name);
  ImGui::Separator();
  ImGui::TextDisabled("Tick what changes %s as you draw.", name);
  if (ImGui::IsItemHovered(ImGuiHoveredFlags_DelayNormal)) {
    ImGui::SetTooltip("Each one ticked multiplies %s by what its curve gives", name);
  }
  BrushDynamics &dyn = b.dynamics[which];
  /* The picked input: one that is on, if the one picked isn't. */
  g_dynamics_input = std::clamp(g_dynamics_input, 0, BRUSH_INPUT_COUNT - 1);
  if (!dyn.inputs[size_t(g_dynamics_input)].on) {
    for (int i = 0; i < BRUSH_INPUT_COUNT; i++) {
      if (dyn.inputs[size_t(i)].on) {
        g_dynamics_input = i;
        g_graph_pick[GRAPH_DYNAMICS] = -1;
        break;
      }
    }
  }
  /* The list, striped as Properties' lists. */
  const float list_w = ImGui::GetContentRegionAvail().x;
  for (int i = 0; i < BRUSH_INPUT_COUNT; i++) {
    BrushInputDynamics &d = dyn.inputs[size_t(i)];
    ImGui::PushID(i);
    const ImVec2 row = ImGui::GetCursorScreenPos();
    const bool picked = i == g_dynamics_input;
    ImGui::SetNextItemAllowOverlap();
    if (ImGui::InvisibleButton("##pick", ImVec2(list_w, h)) && !picked) {
      g_dynamics_input = i;
      g_graph_pick[GRAPH_DYNAMICS] = -1;
    }
    tooltip(DYNAMIC_INPUT_TIPS[i]);
    const bool hovered = ImGui::IsItemHovered();
    dl->AddRectFilled(row, row + ImVec2(list_w, h),
                      picked    ? ui_col(UiColor::AccentListsFill)
                      : hovered ? ui_col(UiColor::ListRowHover)
                      : i % 2   ? ui_col(UiColor::ListRowAlt)
                                : ui_col(UiColor::ListBack));
    ImGui::SetCursorScreenPos(row + ImVec2(6.0f, 0.0f));
    if (ui_checkbox("##on", &d.on)) {
      if (d.on) {
        g_dynamics_input = i;
        g_graph_pick[GRAPH_DYNAMICS] = -1;
      }
      r.changed = r.done = true;
    }
    tooltip(DYNAMIC_INPUT_TIPS[i]);
    const float ty = std::round(row.y + (h - ImGui::GetTextLineHeight()) * 0.5f);
    const float name_x = ImGui::GetItemRectMax().x + 6.0f;
    dl->AddText(ImVec2(name_x, ty), ui_col(UiColor::Text), DYNAMIC_INPUT_NAMES[i]);
    if (i == int(BrushInput::Taper)) {
      dl->AddText(ImVec2(name_x + ImGui::CalcTextSize(DYNAMIC_INPUT_NAMES[i]).x + 5.0f, ty),
                  picked ? ui_col(UiColor::BrushSettingsPickedNote) : ui_col(UiColor::TextOff), "Taper & Fade Out");
    }
    /* Its range, right-aligned, and its curve before it. */
    char range[48];
    if (d.on) {
      std::snprintf(range, sizeof(range), "%.0f%% \xe2\x86\x92 %.0f%%", d.min * 100.0f, d.max * 100.0f);
    }
    else {
      std::snprintf(range, sizeof(range), "Off");
    }
    const float range_w = ImGui::CalcTextSize("400% \xe2\x86\x92 400%").x;
    const float rx = row.x + list_w - 6.0f - ImGui::CalcTextSize(range).x;
    dl->AddText(ImVec2(rx, ty), d.on ? ui_col(UiColor::Text) : ui_col(UiColor::TextDim), range);
    dynamics_mini_curve(dl, ImVec2(row.x + list_w - 6.0f - range_w - 8.0f - 38.0f, std::round(row.y + (h - 14.0f) * 0.5f)),
                        ImVec2(38.0f, 14.0f), d);
    ImGui::SetCursorScreenPos(ImVec2(row.x, row.y + h));
    ImGui::Dummy(ImVec2(0.0f, 0.0f));
    ImGui::PopID();
  }
  /* The picked input's editor. */
  ImGui::Spacing();
  ImGui::Separator();
  ImGui::Spacing();
  const int k = g_dynamics_input;
  BrushInputDynamics &d = dyn.inputs[size_t(k)];
  {
    /* What it does, in a sentence, its input's name in bold. */
    const ImVec2 at = ImGui::GetCursorScreenPos();
    ImFont *bold = theme_font_bold();
    const float fs = ImGui::GetFontSize();
    /* The ends' words in lower case inside the sentence. */
    std::string lo[2] = {DYNAMIC_INPUT_ENDS[k][0], DYNAMIC_INPUT_ENDS[k][1]};
    for (std::string &word : lo) {
      word[0] = char(std::tolower(uint8_t(word[0])));
    }
    char rest[160];
    const char *lead = d.on ? "As " : "";
    if (d.on) {
      std::snprintf(rest, sizeof(rest), " goes from %s to %s, %s goes from %.0f%% to %.0f%%", lo[0].c_str(),
                    lo[1].c_str(), name, d.min * 100.0f, d.max * 100.0f);
    }
    else {
      std::snprintf(rest, sizeof(rest), " is off: tick it above to use it");
    }
    /* Too long for the popover: without the setting's name, which its title has. */
    if (d.on && ImGui::CalcTextSize(lead).x + bold->CalcTextSizeA(fs, FLT_MAX, 0.0f, DYNAMIC_INPUT_NAMES[k]).x +
                        ImGui::CalcTextSize(rest).x >
                    ImGui::GetContentRegionAvail().x)
    {
      std::snprintf(rest, sizeof(rest), " goes from %s to %s: %.0f%% to %.0f%%", lo[0].c_str(), lo[1].c_str(),
                    d.min * 100.0f, d.max * 100.0f);
    }
    const std::string sentence_rest(rest);
    float x = at.x;
    const ImU32 text = ui_col(UiColor::Text);
    dl->AddText(ImVec2(x, at.y), text, lead);
    x += ImGui::CalcTextSize(lead).x;
    dl->AddText(bold, fs, ImVec2(x, at.y), ui_col(UiColor::BrushSettingsInputName), DYNAMIC_INPUT_NAMES[k]);
    x += bold->CalcTextSizeA(fs, FLT_MAX, 0.0f, DYNAMIC_INPUT_NAMES[k]).x;
    dl->PushClipRect(at, at + ImVec2(ImGui::GetContentRegionAvail().x, ImGui::GetTextLineHeight() + 2.0f), true);
    dl->AddText(ImVec2(x, at.y), text, sentence_rest.c_str());
    dl->PopClipRect();
    ImGui::Dummy(ImVec2(ImGui::GetContentRegionAvail().x, ImGui::GetTextLineHeight()));
    ImGui::Spacing();
  }
  ImGui::BeginDisabled(!d.on);
  if (k == int(BrushInput::Distance)) {
    /* How much of the line it runs over, and what it does past that: one for the whole brush. */
    BrushSettings &whole = g_whole_brush ? *g_whole_brush : b;
    const float w = (ImGui::GetContentRegionAvail().x - UI_JOIN_GAP) * 0.5f;
    ImGui::SetNextItemWidth(w);
    ui_join_in_row(0, 2);
    float length = whole.distance_length;
    if (ui_drag_float("##distance_length", &length, 0.2f, BRUSH_DISTANCE_LEAST, 200.0f, "%.1f brush widths", 0,
                      BRUSH_DISTANCE_LEAST, BRUSH_DISTANCE_MOST)) {
      whole.distance_length = std::clamp(length, BRUSH_DISTANCE_LEAST, BRUSH_DISTANCE_MOST);
      r.changed = true;
    }
    r.done |= ImGui::IsItemDeactivatedAfterEdit();
    tooltip_disabled("How long a stretch of the line goes from Start to End, for every setting of this brush");
    ImGui::SameLine(0.0f, UI_JOIN_GAP);
    static const char *const modes[BRUSH_DISTANCE_COUNT] = {"Once", "Repeat", "Back and Forth"};
    ImGui::SetNextItemWidth(w);
    ui_join_in_row(1, 2);
    if (ImGui::Combo("##distance_mode", &whole.distance_mode, modes, BRUSH_DISTANCE_COUNT)) {
      r.changed = r.done = true;
    }
    tooltip_disabled("Past that length: stay at End, start again, or go back to Start and out again");
    ImGui::Spacing();
  }
  const float axis_w = 52.0f, gap = 6.0f;
  const float graph_h = std::round(h * 4.5f);
  const ImVec2 graph_at = ImGui::GetCursorScreenPos();
  {
    /* The range on the curve's own ends: Highest at its top, Lowest at its bottom. */
    ImGui::BeginGroup();
    ImGui::TextDisabled("Highest");
    for (int end = 1; end >= 0; end--) {
      if (end == 0) {
        ImGui::SetCursorScreenPos(ImVec2(graph_at.x, graph_at.y + graph_h - ImGui::GetTextLineHeight() - h - 2.0f));
      }
      float &value = end == 1 ? d.max : d.min;
      float pct = value * 100.0f;
      ImGui::SetNextItemWidth(axis_w);
      if (ui_drag_float(end == 1 ? "##max" : "##min", &pct, 0.5f, 0.0f, 100.0f, "%.0f%%", 0, -BRUSH_INPUT_MOST * 100.0f,
                        BRUSH_INPUT_MOST * 100.0f)) {
        value = pct / 100.0f;
        r.changed = true;
      }
      r.done |= ImGui::IsItemDeactivatedAfterEdit();
      char tip[160];
      std::snprintf(tip, sizeof(tip),
                    end == 1 ? "Highest %s: the curve's top, as a share of the %s set"
                             : "Lowest %s: the curve's bottom, as a share of the %s set",
                    name, name);
      tooltip_disabled(tip);
    }
    ImGui::TextDisabled("Lowest");
    ImGui::EndGroup();
  }
  ImGui::SetCursorScreenPos(ImVec2(graph_at.x + axis_w + gap, graph_at.y));
  ImGui::BeginGroup();
  {
    CurveGraphLook look;
    look.which = GRAPH_DYNAMICS;
    look.mirrored = false;
    look.tip = "How the input (left to right) moves the setting from Lowest to Highest.\n"
               "Ctrl click adds a point, X removes one, Alt frees a handle, V sets handles";
    curve_graph(r, d.curve, dynamics_curve_straight(), look);
    /* Its sides named for what the input reads. */
    const ImVec2 xa = ImGui::GetCursorScreenPos();
    const float w = ImGui::GetContentRegionAvail().x;
    const ImU32 grey = ui_col(UiColor::BrushSettingsGrey);
    char mid[48];
    std::snprintf(mid, sizeof(mid), "%s \xe2\x86\x92", DYNAMIC_INPUT_NAMES[k]);
    dl->AddText(xa, grey, DYNAMIC_INPUT_ENDS[k][0]);
    dl->AddText(ImVec2(std::round(xa.x + (w - ImGui::CalcTextSize(mid).x) * 0.5f), xa.y), grey, mid);
    dl->AddText(ImVec2(xa.x + w - ImGui::CalcTextSize(DYNAMIC_INPUT_ENDS[k][1]).x, xa.y), grey, DYNAMIC_INPUT_ENDS[k][1]);
    ImGui::Dummy(ImVec2(w, ImGui::GetTextLineHeight() + 2.0f));
    /* What it does along the input. */
    const ImVec2 pa = ImGui::GetCursorScreenPos();
    dynamics_preview(dl, pa, ImVec2(w, 24.0f), d, dynamic_as_alpha(which));
    ImGui::Dummy(ImVec2(w, 24.0f));
    if (ImGui::IsItemHovered(ImGuiHoveredFlags_DelayNormal)) {
      ImGui::SetTooltip(dynamic_as_alpha(which) ? "The setting along the input: more solid where it is higher"
                                                : "The setting along the input: wider where it is higher");
    }
    ImGui::Spacing();
    /* Quick curves. */
    static const char *const presets[4] = {"Linear", "Rise Early", "Rise Late", "Flip"};
    static const char *const preset_tips[4] = {"Straight from Lowest to Highest",
                                               "Rises quickly, then eases into Highest",
                                               "Rises slowly at first, then quickly", "Turns the curve upside down"};
    const float bw = (w - UI_JOIN_GAP * 3.0f) / 4.0f;
    for (int i = 0; i < 4; i++) {
      if (i > 0) {
        ImGui::SameLine(0.0f, UI_JOIN_GAP);
      }
      ImGui::PushID(i);
      ui_join_in_row(i, 4);
      if (ui_button(presets[i], bw)) {
        d.curve = dynamics_curve_preset(i, d.curve);
        g_graph_pick[GRAPH_DYNAMICS] = -1;
        r.changed = r.done = true;
      }
      ImGui::PopID();
      tooltip_disabled(preset_tips[i]);
    }
  }
  ImGui::EndGroup();
  ImGui::EndDisabled();
}

static void dynamics_button(Edit &r, BrushSettings &b, BrushDynamic which, const char *name)
{
  const float s = ImGui::GetFrameHeight();
  ImGui::PushID(1000 + int(which));
  const bool on = b.dynamics[which].any();
  if (on) {
    ImGui::PushStyleColor(ImGuiCol_Button, ImGui::GetStyleColorVec4(ImGuiCol_ButtonActive));
  }
  const ImVec2 at = ImGui::GetCursorScreenPos();
  if (ui_button("##dynamics", s, s)) {
    ui_dropdown_open("##dynamics_popover");
  }
  if (on) {
    ImGui::PopStyleColor();
  }
  /* The pen pressure icon, as the header's Use Pressure (draw_pressure_buttons) draws it. */
  ui_pressure_icon(ImGui::GetWindowDrawList(), at + ImVec2(s * 0.5f, s * 0.5f), s * 0.72f,
                   ImGui::GetColorU32(ImGuiCol_Text));
  char tip[160];
  std::snprintf(tip, sizeof(tip), "%s Dynamics: pressure, tilt, speed, direction, distance, random and tapers", name);
  tooltip_disabled(tip);
  ImGui::SetNextWindowSize(ImVec2(360.0f, 0.0f));
  if (ImGui::BeginPopup("##dynamics_popover")) {
    dynamics_popover(r, b, which, name);
    ImGui::EndPopup();
  }
  ImGui::PopID();
}

/* A field with its dynamics button beside it. `moves`: what they move where it isn't the row's own setting. `value_off`:
 * only the field greyed (its value worked out), its dynamics still moving it. */
static void drag_dyn(Edit &r, BrushSettings &b, BrushDynamic which, const char *label, const char *id, float &value,
                     float factor, float speed, float min, float max, const char *format, const char *tip,
                     const char *moves, bool value_off)
{
  row_value(value);
  g_row_forced = !(b.dynamics[which] == brush_fresh().dynamics[which]);
  if (!row_shown(label)) {
    return;
  }
  label_cell(label);
  const float s = ImGui::GetFrameHeight();
  ImGui::SetNextItemWidth(ImGui::GetContentRegionAvail().x - s - UI_JOIN_GAP);
  ui_join_in_row(0, 2);
  float shown = value * factor;
  ImGui::BeginDisabled(value_off);
  if (ui_drag_float(id, &shown, speed, min, max, format, ImGuiSliderFlags_AlwaysClamp)) {
    value = shown / factor;
    r.changed = true;
  }
  ImGui::EndDisabled();
  r.done |= ImGui::IsItemDeactivatedAfterEdit();
  tooltip(tip);
  ImGui::SameLine(0.0f, UI_JOIN_GAP);
  ui_join_in_row(1, 2);
  dynamics_button(r, b, which, moves ? moves : label);
}

/* A row for dynamics with no number of their own: what moves the setting, named, and their button. */
static void dynamics_row(Edit &r, BrushSettings &b, BrushDynamic which, const char *label, const char *tip)
{
  g_row_forced = !(b.dynamics[which] == brush_fresh().dynamics[which]);
  if (!row_shown(label)) {
    return;
  }
  label_cell(label);
  std::string by;
  for (int i = 0; i < BRUSH_INPUT_COUNT; i++) {
    if (b.dynamics[which].inputs[size_t(i)].on) {
      by += (by.empty() ? "By " : ", ") + std::string(DYNAMIC_INPUT_NAMES[i]);
    }
  }
  const float s = ImGui::GetFrameHeight();
  const float room = ImGui::GetContentRegionAvail().x - s - UI_JOIN_GAP;
  ImGui::AlignTextToFramePadding();
  const ImVec2 at = ImGui::GetCursorScreenPos();
  ImGui::TextDisabled("%s", by.empty() ? "Always the same" : by.c_str());
  tooltip(tip);
  ImGui::SetCursorScreenPos(ImVec2(at.x + room + UI_JOIN_GAP, at.y));
  dynamics_button(r, b, which, label);
}

/* An int field with its dynamics button beside it. */
static void drag_int_dyn(Edit &r, BrushSettings &b, BrushDynamic which, const char *label, const char *id, int &value,
                         int min, int max, const char *format, const char *tip)
{
  row_value(value);
  g_row_forced = !(b.dynamics[which] == brush_fresh().dynamics[which]);
  if (!row_shown(label)) {
    return;
  }
  label_cell(label);
  const float s = ImGui::GetFrameHeight();
  ImGui::SetNextItemWidth(ImGui::GetContentRegionAvail().x - s - UI_JOIN_GAP);
  ui_join_in_row(0, 2);
  if (ui_drag_int(id, &value, 0.2f, min, max, format, ImGuiSliderFlags_AlwaysClamp)) {
    r.changed = true;
  }
  r.done |= ImGui::IsItemDeactivatedAfterEdit();
  tooltip(tip);
  ImGui::SameLine(0.0f, UI_JOIN_GAP);
  ui_join_in_row(1, 2);
  dynamics_button(r, b, which, label);
}

/* The shapes a taper takes: Hardness's, read from the stamp's edge in, and Custom. */
static const BrushFalloff TAPER_SHAPES[] = {BrushFalloff::Smooth,        BrushFalloff::Sphere, BrushFalloff::Root,
                                            BrushFalloff::InverseSquare, BrushFalloff::Sharp,  BrushFalloff::Linear,
                                            BrushFalloff::Sine,          BrushFalloff::Custom};

/* A taper's outline: from its point to the line's width (`end`: the other way, as a line's end). */
static void taper_glyph(ImDrawList *dl, ImVec2 min, float s, int shape, const TimingCurve &curve, bool end, ImU32 col)
{
  constexpr int N = 17;
  ImVec2 top[N], bottom[N];
  const float pad = s * 0.18f, len = s - 2.0f * pad, half = len * 0.34f, cy = min.y + s * 0.5f;
  for (int i = 0; i < N; i++) {
    const float f = float(i) / float(N - 1);
    const float wv = taper_shape_at(shape, curve, f);
    const float x = min.x + pad + (end ? 1.0f - f : f) * len;
    top[i] = ImVec2(x, cy - wv * half);
    bottom[i] = ImVec2(x, cy + wv * half);
  }
  dl->AddPolyline(top, N, col, ImDrawFlags_None, 1.2f);
  dl->AddPolyline(bottom, N, col, ImDrawFlags_None, 1.2f);
}

/* A taper's shape: a dropdown of them, and for Custom its curve with buttons that set it to one of the shapes. */
static void taper_shape_row(Edit &r, const char *label, int &shape, TimingCurve &curve, bool end, int graph = -1)
{
  const ImU32 ink = ui_col(UiColor::Text);
  const int which = graph >= 0 ? graph : end ? GRAPH_TAPER_END : GRAPH_TAPER_START;
  row_value(shape);
  if (!row_shown(label)) {
    return;
  }
  ImGui::PushID(which);
  label_cell(label);
  ImGui::SetNextItemWidth(-1);
  const int shown = taper_shape_clamp(shape);
  const auto tip = [](BrushFalloff f) {
    switch (f) {
      case BrushFalloff::Smooth:
        return "Easing out of the point and into the line's width: a soft S";
      case BrushFalloff::Sphere:
        return "Round: a blunt, rounded end";
      case BrushFalloff::Root:
        return "Widening fast from a blunt point, then easing into the line";
      case BrushFalloff::InverseSquare:
        return "Widening quickly from the point, easing into the line's width";
      case BrushFalloff::Sharp:
        return "A long, needle-thin point, widening late";
      case BrushFalloff::Linear:
        return "A straight wedge from the point to the line's width";
      case BrushFalloff::Sine:
        return "Widening steeply from the point, easing in as a quarter of a wave";
      case BrushFalloff::Custom:
        return "Your own curve: drawn below";
      default:
        return "";
    }
  };
  if (ImGui::BeginCombo("##taper_shape", nullptr, ImGuiComboFlags_CustomPreview)) {
    const float row_h = ImGui::GetFrameHeight();
    for (const BrushFalloff f : TAPER_SHAPES) {
      const ImVec2 row = ImGui::GetCursorScreenPos();
      ImGui::PushID(int(f));
      if (ImGui::Selectable("##taper_item", int(f) == shown, 0, ImVec2(0.0f, row_h)) && int(f) != shown) {
        if (f == BrushFalloff::Custom) {
          /* Custom starts from the shape it had. */
          curve = taper_shape_curve(BrushFalloff(shown));
        }
        else {
          curve.points.clear();
        }
        shape = int(f);
        g_graph_pick[which] = -1;
        r.changed = r.done = true;
      }
      tooltip(tip(f));
      ImGui::PopID();
      ImDrawList *pdl = ImGui::GetWindowDrawList();
      taper_glyph(pdl, row, row_h, int(f), curve, end, ink);
      pdl->AddText(row + ImVec2(row_h + 6.0f, (row_h - ImGui::GetTextLineHeight()) * 0.5f), ink, brush_falloff_name(f));
    }
    ImGui::EndCombo();
  }
  if (ImGui::BeginComboPreview()) {
    const float row_h = ImGui::GetFrameHeight();
    const ImVec2 at = ImGui::GetCursorScreenPos();
    taper_glyph(ImGui::GetWindowDrawList(),
                ImVec2(at.x - ImGui::GetStyle().FramePadding.x, at.y - ImGui::GetStyle().FramePadding.y), row_h, shown,
                curve, end, ink);
    ImGui::SetCursorScreenPos(at + ImVec2(row_h - ImGui::GetStyle().FramePadding.x + 2.0f, 0.0f));
    ImGui::TextUnformatted(brush_falloff_name(BrushFalloff(shown)));
    ImGui::EndComboPreview();
  }
  tooltip(tip(BrushFalloff(shown)));
  if (shown == int(BrushFalloff::Custom)) {
    label_cell("");
    CurveGraphLook look;
    look.which = which;
    look.mirrored = false;
    look.flip = end;
    look.full_fixed = true;
    look.tip = end ? "How wide the line's end is, from full width (left) to its point (right).\n"
                     "Ctrl click adds a point, X removes one, Alt frees a handle, V sets handles"
                   : "How wide the line's start is, from its point (left) to full width (right).\n"
                     "Ctrl click adds a point, X removes one, Alt frees a handle, V sets handles";
    curve_graph(r, curve, taper_shape_curve(BrushFalloff::InverseSquare), look);
    label_cell("");
    static const BrushFalloff presets[] = {BrushFalloff::Smooth,        BrushFalloff::Sphere, BrushFalloff::Root,
                                           BrushFalloff::InverseSquare, BrushFalloff::Sharp,  BrushFalloff::Linear};
    constexpr int count = int(std::size(presets));
    const float bw = (ImGui::GetContentRegionAvail().x - UI_JOIN_GAP * float(count - 1)) / float(count);
    const float bh = ImGui::GetFrameHeight();
    for (int i = 0; i < count; i++) {
      if (i > 0) {
        ImGui::SameLine(0.0f, UI_JOIN_GAP);
      }
      ImGui::PushID(i);
      const ImVec2 at = ImGui::GetCursorScreenPos();
      ui_join_in_row(i, count);
      if (ui_button("##taper_preset", bw, bh)) {
        curve = taper_shape_curve(presets[i]);
        g_graph_pick[which] = -1;
        r.changed = r.done = true;
      }
      ImGui::PopID();
      if (ImGui::IsItemHovered(ImGuiHoveredFlags_DelayNormal)) {
        ImGui::SetTooltip("%s: the curve set to this shape", brush_falloff_name(presets[i]));
      }
      taper_glyph(ImGui::GetWindowDrawList(), at + ImVec2((bw - bh) * 0.5f, 0.0f), bh, int(presets[i]), {}, end, ink);
    }
  }
  ImGui::PopID();
}

/* What the taper's bar shows: each column's half width (0-1 of the line's) and opacity, for a straight line `w` pixels
 * long and `thick` across, as the Traced engine tapers a line drawn that size with the brush (traced_taper_bar). */
void taper_bar_widths(const BrushSettings &b, float w, float thick, std::vector<float> &r_width,
                      std::vector<float> &r_opacity)
{
  const int n = std::max(int(w), 2);
  r_width = traced_taper_bar(b, n, thick);
  r_opacity.assign(size_t(n), 1.0f);
}

static void taper_affects_default(BrushSettings &b);

/* The taper's bar: a line as thick as the bar shows it drawn with the brush, tapered as the brush tapers a line that
 * long and thick, with a handle at each taper's length, however the lengths are given. The bar is the brush's line at
 * its width: in Sizes a handle runs 20 of its widths, by Length (and Fade's one handle, from the start) the document's
 * length at the brush's size, by Percentage the bar's length. Same Start and End: an end's handle moves its start's.
 * An end switched off has no handle. */
static void taper_bar(Edit &r, BrushSettings &b)
{
  label_cell("");
  const float w = ImGui::GetContentRegionAvail().x, h = std::round(ImGui::GetFrameHeight() * 1.8f);
  const float thick = 2.0f * std::round(h * 0.2f);
  const BrushTaperKind kind = BrushTaperKind(b.taper_kind);
  const bool same = kind == BrushTaperKind::Widths && b.draw_taper_same;
  /* The start's handle, the end's and Fade Out's (from the start). */
  float *values[3] = {nullptr, nullptr, &b.fade_length};
  bool shown[3] = {b.taper_on && b.taper_start_on, b.taper_on && (same ? b.taper_start_on : b.taper_end_on), b.fade_on};
  /* The bar's pixels one of each handle's setting is, and the most it is set to (Fade Out's always a length). */
  const float length_reach = 1.0f / traced_taper_bar_unit(b, thick), length_most = w / length_reach;
  float reach = length_reach, most = length_most;
  switch (kind) {
    case BrushTaperKind::Widths:
      values[0] = &b.draw_start_taper;
      values[1] = same ? &b.draw_start_taper : &b.draw_end_taper;
      reach = TAPER_WIDTHS * thick;
      most = 1.0f;
      break;
    case BrushTaperKind::Length:
      values[0] = &b.taper_start_length;
      values[1] = &b.taper_end_length;
      break;
    case BrushTaperKind::Share:
      values[0] = &b.taper_start_share;
      values[1] = &b.taper_end_share;
      reach = w;
      most = 1.0f;
      break;
    default:
      break;
  }
  for (int k = 0; k < 3; k++) {
    shown[k] = shown[k] && values[k];
  }
  const auto reach_of = [&](int k) { return k == 2 ? length_reach : reach; };
  const auto place = [&](int k) { return k != 1 ? *values[k] * reach_of(k) : w - *values[k] * reach_of(k); };
  const ImVec2 a = ImGui::GetCursorScreenPos();
  ImGui::InvisibleButton("##taper_bar", ImVec2(w, h));
  static int dragged = -1;
  if (ImGui::IsItemActivated()) {
    const ImVec2 m = ImGui::GetIO().MousePos - a;
    const auto off = [&](int k) { return shown[k] ? std::abs(m.x - std::clamp(place(k), 0.0f, w)) : 1e30f; };
    dragged = -1;
    for (int k = 0; k < 3; k++) {
      if (shown[k] && (dragged < 0 || off(k) < off(dragged))) {
        dragged = k;
      }
    }
  }
  if (ImGui::IsItemActive() && dragged >= 0) {
    const float mx = ImGui::GetIO().MousePos.x - a.x;
    const float v = std::clamp((dragged != 1 ? mx : w - mx) / reach_of(dragged), 0.0f, dragged == 2 ? length_most : most);
    if (std::abs(*values[dragged] - v) > 1e-6f) {
      *values[dragged] = v;
      if (v > 0.0f) {
        taper_affects_default(b);
      }
      r.changed = true;
    }
  }
  if (ImGui::IsItemDeactivated()) {
    dragged = -1;
    r.done = true;
  }
  tooltip("The line as the brush draws it; drag the handles to set the tapers and fade");
  ImDrawList *dl = ImGui::GetWindowDrawList();
  dl->AddRectFilled(a, a + ImVec2(w, h), WELL_BG, 3.0f);
  if (const unsigned int texture = taper_line_texture(b, std::max(int(w), 2), std::max(int(h), 2), thick)) {
    /* The render is bottom-up. */
    dl->AddImage(ImTextureRef(ImTextureID(intptr_t(texture))), a, a + ImVec2(w, h), ImVec2(0, 1), ImVec2(1, 0));
  }
  const ImU32 color = ui_col(UiColor::AccentOutline);
  for (int k = 0; k < 3; k++) {
    if (!shown[k]) {
      continue;
    }
    const float px = std::round(a.x + std::clamp(place(k), 3.0f, w - 3.0f));
    dl->AddLine(ImVec2(px, a.y + 2.0f), ImVec2(px, a.y + h - 2.0f), color, 2.0f);
    if (k == 2) {
      dl->AddCircleFilled(ImVec2(px, a.y + h - 4.0f), 3.5f, WELL_BG);
      dl->AddCircle(ImVec2(px, a.y + h - 4.0f), 3.5f, color, 0, 1.5f);
    }
    else {
      dl->AddCircleFilled(ImVec2(px, a.y + 4.0f), 3.5f, color);
    }
  }
}

/* Same Start and End: the end tapers as the start does. Turned off, the end keeps what it showed. */
static void taper_same(Edit &r, BrushSettings &b)
{
  bool same = b.draw_taper_same;
  ui_checks_row();
  if (ui_checkbox("Same Start and End", &same)) {
    if (!same) {
      b.draw_end_taper = b.draw_start_taper;
      b.draw_end_taper_shape = b.draw_start_taper_shape;
      b.draw_end_taper_curve = b.draw_start_taper_curve;
    }
    b.draw_taper_same = same;
    r.changed = r.done = true;
  }
  tooltip("The end tapers as the start does: its length and its shape");
}

/* The settings Starting and ending can change: each one's dynamics' Taper input, its
 * minimum how thin, faint or light the line's ends go. */
static const BrushDynamic TAPERED[] = {BrushDynamic::Size,      BrushDynamic::Opacity,    BrushDynamic::Flow,
                                       BrushDynamic::Thickness, BrushDynamic::GrainDepth, BrushDynamic::Scatter,
                                       BrushDynamic::Count};
static const char *const TAPERED_NAMES[] = {"Size", "Line Opacity", "Stamp Opacity", "Roundness", "Grain Depth", "Scatter",
                                              "Count"};
static constexpr int TAPERED_COUNT = int(sizeof(TAPERED) / sizeof(TAPERED[0]));

static bool taper_affects_any(const BrushSettings &b)
{
  for (const BrushDynamics &d : b.dynamics.of) {
    if (d.inputs[size_t(BrushInput::Taper)].on) {
      return true;
    }
  }
  return false;
}

/* A taper given a length with nothing to change changes the size, to a point. */
static void taper_affects_default(BrushSettings &b)
{
  if (!taper_affects_any(b)) {
    BrushInputDynamics &d = b.dynamics[BrushDynamic::Size][BrushInput::Taper];
    d.on = true;
    d.min = 0.0f;
    d.max = 1.0f;
  }
}

/* Affects: the settings ticked, a popover to tick them. How thin or faint each goes is its own dynamics' (Taper). */
static void taper_affects(Edit &r, BrushSettings &b)
{
  label_cell("Affects");
  std::string shown;
  for (int i = 0; i < TAPERED_COUNT; i++) {
    if (b.dynamics[TAPERED[i]][BrushInput::Taper].on) {
      shown += (shown.empty() ? "" : ", ") + std::string(TAPERED_NAMES[i]);
    }
  }
  if (shown.empty()) {
    shown = "Nothing";
  }
  if (ImGui::Button((shown + "##taper_affects").c_str(), ImVec2(ImGui::GetContentRegionAvail().x, 0.0f))) {
    ui_dropdown_open("##taper_affects_popup");
  }
  tooltip("Which settings the tapers change; how far, each one's own button sets (its Taper input)");
  if (ImGui::BeginPopup("##taper_affects_popup")) {
    for (int i = 0; i < TAPERED_COUNT; i++) {
      ImGui::PushID(i);
      BrushInputDynamics &d = b.dynamics[TAPERED[i]][BrushInput::Taper];
      bool on = d.on;
      if (ui_checkbox(TAPERED_NAMES[i], &on)) {
        d.on = on;
        if (on && d.min >= d.max) {
          d.min = 0.0f;
          d.max = 1.0f;
        }
        r.changed = r.done = true;
      }
      tooltip("How far the tapers take it: its own button's Taper input");
      ImGui::PopID();
    }
    ImGui::EndPopup();
  }
}

/* Start Taper or End Taper: its switch, then how long, in the unit Measure In
 * picks; with Same Start & End one row, Both Ends. Switched off, it says so in place of its length. */
static void taper_end_row(Context &C, Edit &r, BrushSettings &b, bool end)
{
  const BrushTaperKind kind = BrushTaperKind(b.taper_kind);
  const bool same = kind == BrushTaperKind::Widths && b.draw_taper_same;
  const char *label = end ? "End Taper" : same ? "Both Ends" : "Start Taper";
  if (!row_shown(label)) {
    return;
  }
  label_cell(label);
  ImGui::PushID(end ? "end" : "start");
  bool &on = end ? b.taper_end_on : b.taper_start_on;
  if (ui_checkbox("##on", &on)) {
    if (on) {
      taper_affects_default(b);
    }
    r.changed = r.done = true;
  }
  tooltip(end ? "Taper the line's end: it shows once the pen lifts" : "Taper the line's start");
  ImGui::SameLine();
  if (!on) {
    ImGui::AlignTextToFramePadding();
    ImGui::TextDisabled("Off");
    ImGui::PopID();
    return;
  }
  const float units_to_pixels = C.document ? float(C.document->height) * 0.5f : 540.0f;
  float *value = nullptr;
  float factor = 1.0f, speed = 1.0f, most = 2000.0f;
  const char *format = "%.0f px";
  const char *tip = "";
  switch (kind) {
    case BrushTaperKind::Length:
      value = end ? &b.taper_end_length : &b.taper_start_length;
      factor = units_to_pixels;
      tip = "How far the taper goes, in pixels of the document's height";
      break;
    case BrushTaperKind::Share:
      value = end ? &b.taper_end_share : &b.taper_start_share;
      factor = 100.0f;
      speed = 0.5f;
      most = 100.0f;
      format = "%.0f%%";
      tip = "How much of the line the taper takes: a long line tapers long";
      break;
    default:
      value = end && !same ? &b.draw_end_taper : &b.draw_start_taper;
      factor = TAPER_WIDTHS;
      speed = 0.05f;
      most = TAPER_WIDTHS;
      format = "%.1f sizes";
      tip = "How far the taper goes, in brush sizes (at most 20)";
      break;
  }
  float shown = *value * factor;
  ImGui::SetNextItemWidth(-1.0f);
  /* What the length was as it was taken hold of, and whether the taper changed anything then. */
  static struct {
    ImGuiID id = 0;
    float value = 0.0f;
    bool nothing = false;
    BrushInputDynamics size;
  } taken;
  const float was = *value;
  const bool changed = ui_drag_float("##length", &shown, speed, 0.0f, most, format, ImGuiSliderFlags_AlwaysClamp);
  if (ImGui::IsItemActivated()) {
    taken = {ImGui::GetItemID(), was, !taper_affects_any(b), b.dynamics[BrushDynamic::Size][BrushInput::Taper]};
  }
  if (changed) {
    *value = shown / factor;
    if (kind == BrushTaperKind::Widths) {
      *value = std::clamp(*value, 0.0f, 1.0f);
    }
    if (taken.id == ImGui::GetItemID() && std::abs(*value - taken.value) <= 1e-6f * std::max(1.0f, taken.value)) {
      /* Back where it was (the drag given up): so is what it changes. */
      *value = taken.value;
      if (taken.nothing) {
        b.dynamics[BrushDynamic::Size][BrushInput::Taper] = taken.size;
      }
    }
    else if (*value > 0.0f) {
      taper_affects_default(b);
    }
    r.changed = true;
  }
  r.done |= ImGui::IsItemDeactivatedAfterEdit();
  tooltip(tip);
  ImGui::PopID();
}

/* What Taper's Affects picks, named: "Size, Opacity", or "nothing yet". */
static std::string taper_affects_names(const BrushSettings &b)
{
  std::string shown;
  for (int i = 0; i < TAPERED_COUNT; i++) {
    if (b.dynamics[TAPERED[i]][BrushInput::Taper].on) {
      shown += (shown.empty() ? "" : ", ") + std::string(TAPERED_NAMES[i]);
    }
  }
  return shown;
}

/* Smoothing: the Traced engine's stabilizer (data/traced_stabilizer.hh), a moving average of the pen's samples, the
 * line's points the middles between successive averages, and Post-Smoothing once the pen lifts, which keeps only the
 * points the line needs (post_correct in gpu/raster_traced.cc). It acts only as a line is drawn, so it dims while
 * selected shapes are edited. */
static void smoothing_section(Edit &r, BrushSettings &b, bool shapes)
{
  if (shapes) {
    note("Editing a selected shape: Smoothing applies when drawing new strokes.");
  }
  if (!fields_begin()) {
    return;
  }
  ImGui::BeginDisabled(shapes);
  drag_int(r, "Stabilization", "##stabilize_window", b.stabilize_window, 0, 100, "%d",
           "How many of the pen's newest samples the line is averaged over");
  drag_int(r, "Settle", "##stabilize_settle", b.stabilize_settle, 0, 100, "%d",
           "How much smoothing the line starts with, and how gently pressure falls");
  drag_int(r, "Wobble Filter", "##wobble_filter", b.wobble_filter, 0, 100, b.wobble_filter ? "%d" : "Off (0)",
           "Takes a shaky hand's wobble out of the line without lagging behind the pen (0 off)");
  if (b.wobble_filter > 0 || searching()) {
    ImGui::BeginDisabled(b.wobble_filter <= 0);
    drag_int(r, "Expression", "##wobble_expression", b.wobble_expression, 0, 100, "%d",
             "How much of the hand's larger movement the Wobble Filter keeps");
    ImGui::EndDisabled();
  }
  {
    static const char *const names[3] = {"Off", "Less Fast", "More Slow"};
    static const char *const tips[3] = {
        "The smoothing grows in at its usual pace, whatever the pen's speed",
        "The faster the pen goes, the slower the smoothing grows in",
        "Below Stabilization 40, a slowly moving pen is smoothed more, however low the amount"};
    choice_row(r, "Speed Scaling", b.stabilize_by_speed, names, tips, 3);
  }
  check(r, "Sharpen Corners", b.sharpen_corners, "Where the pen turns sharply, the line keeps a corner");
  drag_int(r, "Post-Smoothing", "##post_correction", b.post_correction, 0, 100, b.post_correction ? "%d" : "Off (0)",
           "Smooth out the line's wobble once the pen lifts (0 off)");
  if (b.post_correction > 0 || searching()) {
    ImGui::BeginDisabled(b.post_correction <= 0);
    check(r, "Match Screen Zoom", b.post_correction_by_view,
          "Measure Post-Smoothing on the screen, so it's the same at any zoom", "Post Options");
    check(r, "Less When Slow", b.post_correction_by_speed,
          "Correct the line less where the pen went slowly");
    ImGui::EndDisabled();
  }
  ImGui::EndDisabled();
  ImGui::EndTable();
}

/* Blend Mode: the finished stroke's, laid on what is under it. */
static void blend_mode_section(Edit &r, BrushSettings &b)
{
  if (!fields_begin()) {
    return;
  }
  blend_row(r, b);
  hint_row("How the whole stroke lays onto the strokes and paint under it. Each brush layer's own mode is in its "
           "Blending.");
  ImGui::EndTable();
}

/* Taper (a solid line tapers too): what it changes, its unit, the bar, each end's
 * length and shape. Its switch in the section list turns both ends off whatever their own switches say. */
static void taper_section(Context &C, Edit &r, BrushSettings &b)
{
  if (!fields_begin()) {
    return;
  }
  ImGui::BeginDisabled(!b.taper_on);
  if (row_shown("Affects")) {
    taper_affects(r, b);
  }
  {
    static const int order[3] = {int(BrushTaperKind::Widths), int(BrushTaperKind::Length), int(BrushTaperKind::Share)};
    static const char *const names[3] = {"Sizes", "Pixels", "Stroke %"};
    static const char *const tips[3] = {
        "Each end's taper in the brush's size: a longer taper on a wider brush",
        "Each end's taper a length in the document's pixels",
        "Each end's taper a share of the line's length: a long line tapers long"};
    int pick = 0;
    for (int i = 0; i < 3; i++) {
      if (order[i] == b.taper_kind) {
        pick = i;
      }
    }
    choice_row(r, "Measure In", pick, names, tips, 3);
    if (order[pick] != b.taper_kind) {
      brush_taper_kind_set(b, order[pick], b.taper_kind);
    }
  }
  const bool sizes = b.taper_kind == int(BrushTaperKind::Widths);
  if (!searching()) {
    taper_bar(r, b);
  }
  taper_end_row(C, r, b, false);
  if (!(sizes && b.draw_taper_same)) {
    taper_end_row(C, r, b, true);
  }
  /* Each end's shape, however the lengths are given: Same Start & End (Sizes only) one shape for both. */
  if (sizes && b.draw_taper_same) {
    taper_shape_row(r, "Shape", b.draw_start_taper_shape, b.draw_start_taper_curve, false);
  }
  else {
    taper_shape_row(r, "Start Shape", b.draw_start_taper_shape, b.draw_start_taper_curve, false);
    taper_shape_row(r, "End Shape", b.draw_end_taper_shape, b.draw_end_taper_curve, true);
  }
  if (sizes) {
    taper_same(r, b);
  }
  check(r, "Shorter When Drawn Slowly", b.taper_by_speed,
        "Slowly drawn lines taper less");
  ImGui::EndDisabled();
  ImGui::EndTable();
}

/* Fade Out: from where it starts, what Taper's Affects picks goes from full to its minimum over
 * Length, in Shape, and keeps the minimum to the end. Its own switch, so it works with the tapers or alone. */
static void fade_section(Context &C, Edit &r, BrushSettings &b)
{
  if (!fields_begin()) {
    return;
  }
  ImGui::BeginDisabled(!b.fade_on);
  const float units_to_pixels = C.document ? float(C.document->height) * 0.5f : 540.0f;
  drag_scaled(r, "Length", "##fade_length", b.fade_length, units_to_pixels, 1.0f, 0.0f, 1000.0f, "%.0f px",
              "How far the line goes as it fades, in pixels of the document's height");
  taper_shape_row(r, "Shape", b.fade_shape, b.fade_curve, true, GRAPH_FADE);
  {
    const std::string names = taper_affects_names(b);
    const std::string hint = "Fades " + (names.empty() ? std::string("nothing yet") : names) +
                             ", as Taper's Affects picks, to its minimum";
    hint_row(hint.c_str());
  }
  ImGui::EndDisabled();
  ImGui::EndTable();
}

/* Color Mixing: how the brush mixes with the paint under the line (Smudge, Blend, Carry; raster layers only, vector lines
 * lay plain paint). Off by its switch at first, the line lays plain paint. Mix Colors In is every brush layer's Layer
 * Color's too, so it stays live with the switch off. */
static void mixing_section(Edit &r, BrushSettings &b)
{
  if (!fields_begin()) {
    return;
  }
  ImGui::BeginDisabled(!b.wet_paint);
  {
    static const char *const names[3] = {"Smudge", "Blend", "Carry"};
    static const char *const tips[3] = {"Takes up the colour under it and mixes it with its own (raster layers)",
                                        "Blurs the colours under it and mixes them with its own (raster layers)",
                                        "Carries the colours it takes up and lays them solid, by the Blend Mode, as thick "
                                        "paint does (raster layers). A Smudge with Brush Layers mixes this way too"};
    static const int marks[3] = {MARK_RENDERED, MARK_RENDERED, MARK_RENDERED};
    int mode = b.raster_mode - 1;
    choice_row(r, "Paint Mode", mode, names, tips, 3, marks);
    b.raster_mode = mode + 1;
  }
  if (b.raster_mode > 0 || searching()) {
    ImGui::BeginDisabled(b.raster_mode == 0);
    marks_next(MARK_RENDERED);
    drag_dyn(r, b, BrushDynamic::Pickup, "Color Pickup", "##raster_strength", b.raster_strength, 100.0f, 0.5f, 0.0f,
             100.0f, "%.0f%%", "How much of the colours under it it lays down");
    marks_next(MARK_RENDERED);
    dynamics_row(r, b, BrushDynamic::PaintAmount, "Own Color", "How much of its own colour it lays, along the line");
    marks_next(MARK_RENDERED);
    percent(r, "Stretch (Pull)", "##raster_pull", b.raster_pull,
            "How far it carries the colours it takes up along the line");
    marks_next(MARK_RENDERED);
    drag_dyn(r, b, BrushDynamic::PaintDensity, "Require Paint Under", "##raster_wetness", b.raster_wetness, 100.0f, 0.5f,
             0.0f, 100.0f, "%.0f%%",
             "How much it needs paint under it to lay any down. Its button changes how much it lays on bare canvas",
             "Paint on Bare Canvas");
    if (b.raster_mode == 2 || searching()) {
      ImGui::BeginDisabled(b.raster_mode != 2);
      marks_next(MARK_RENDERED);
      drag_dyn(r, b, BrushDynamic::Blur, "Blur Radius", "##raster_blur", b.raster_blur, 100.0f, 0.5f, 0.0f, 2000.0f,
               "%.0f%%", "How far it blurs, a share of the line's radius", nullptr, b.raster_blur_follows);
      ImGui::EndDisabled();
      ImGui::BeginDisabled(b.raster_mode != 2);
      check(r, "Blur Follows Size", b.raster_blur_follows, "Each stamp blurs as far as a third of its own size");
      check(r, "Smooth Blur", b.raster_blur_smooth, "Blurs softly rather than evenly, slower");
      ImGui::EndDisabled();
    }
    marks_next(MARK_RASTER, "Only on raster layers");
    check(r, "Sample All Layers", b.raster_all_layers, "Picks up the colours of every layer, not just its own");
    ImGui::EndDisabled();
  }
  ImGui::EndDisabled();
  ui_group_gap();
  {
    static const char *const names[2] = {"Standard (RGB)", "Pigment"};
    static const char *const tips[2] = {"Mixes colours as they are stored, Layer Color too",
                                        "Mix colours as paint mixes, Layer Color too"};
    choice_row(r, "Mix Colors In", b.mix_space, names, tips, 2);
  }
  if (b.mix_space == int(BrushMixSpace::Cone) || searching()) {
    ImGui::BeginDisabled(b.mix_space != int(BrushMixSpace::Cone));
    percent(r, "Pigment Light", "##mix_light", b.mix_light,
            "How far toward light colours are taken before they mix: brighter mixes");
    ImGui::EndDisabled();
  }
  hint_row("For Smudge, Blend and Carry, and every brush layer's Layer Color");
  ImGui::EndTable();
}

/* The Watercolor Edge, on raster layers and vector lines. On a vector line it is painted on the CPU as the line's picture,
 * seen only in Rendered view. */
static void water_section(Edit &r, BrushSettings &b)
{
  if (!fields_begin()) {
    return;
  }
  ImGui::BeginDisabled(!b.water_edge);
  {
    static const char *const names[2] = {"% of Size", "Pixels"};
    static const char *const tips[2] = {"Rim Width and Rim Blur a share of the line's radius",
                                        "Rim Width and Rim Blur in pixels, the same whatever the brush's size"};
    int unit = b.water_edge_pixels ? 1 : 0;
    choice_row(r, "Rim Unit", unit, names, tips, 2);
    b.water_edge_pixels = unit == 1;
  }
  if (b.water_edge_pixels) {
    drag_scaled(r, "Rim Width", "##water_edge_size_px", b.water_edge_size_px, 1.0f, 0.1f, 0.0f,
                BRUSH_WATER_EDGE_PX_MOST, "%.1f px", "How far in from its edges the paint gathers, in pixels");
  }
  else {
    drag_scaled(r, "Rim Width", "##water_edge_size", b.water_edge_size, 100.0f, 0.5f, 0.0f, 2000.0f, "%.0f%%",
                "How far in from its edges the paint gathers, a share of the radius");
  }
  {
    static const char *const names[2] = {"Crisp Rim", "Soft Pool"};
    static const char *const tips[2] = {"The paint gathers in a rim at the line's edge",
                                        "The paint pools softly just inside the line's edges"};
    int style = b.water_edge_smooth ? 1 : 0;
    choice_row(r, "Edge Style", style, names, tips, 2);
    b.water_edge_smooth = style == 1;
  }
  if (!b.water_edge_smooth || searching()) {
    ImGui::BeginDisabled(b.water_edge_smooth);
    percent(r, "Rim Opacity", "##water_edge_opacity", b.water_edge_opacity, "How much paint gathers at the edges, whatever the line's opacity");
    percent(r, "Rim Darkness", "##water_edge_darkness", b.water_edge_darkness, "How much darker the edges are");
    if (b.water_edge_pixels) {
      drag_scaled(r, "Rim Blur", "##water_edge_blur_px", b.water_edge_blur_px, 1.0f, 0.1f, 0.0f,
                  BRUSH_WATER_EDGE_PX_MOST, "%.1f px", "How softly the edges blur, in pixels");
    }
    else {
      drag_scaled(r, "Rim Blur", "##water_edge_blur", b.water_edge_blur, 100.0f, 0.5f, 0.0f, 2000.0f, "%.0f%%",
                  "How softly the edges blur, a share of the line's radius");
    }
    ImGui::EndDisabled();
  }
  if (b.water_edge_smooth || searching()) {
    ImGui::BeginDisabled(!b.water_edge_smooth);
    percent(r, "Pool Strength", "##water_edge_strength", b.water_edge_strength, "How much the paint pools");
    percent(r, "Pool Vividness", "##water_edge_vividness", b.water_edge_vividness,
            "How much brighter the pools are");
    ImGui::EndDisabled();
  }
  check(r, "Gather Only When Pen Lifts", b.water_edge_on_lift, "The edges gather only once the pen lifts");
  check(r, "Edge on Vector Lines", b.water_edge_vector,
        "Vector lines get the edge too. Off, only raster layers do (previews always show it)");
  hint_row("On vector lines the edge shows in Rendered view");
  ImGui::EndDisabled();
  ImGui::EndTable();
}

/* The grain's pattern grid, as Stamp Shape's: None, then every grain (the library's Grains and the app's). */
static void grain_grid(Edit &r, BrushSettings &b)
{
  std::vector<const Grain *> all;
  for (const Grain &g : grains()) {
    all.push_back(&g);
  }
  /* The one it has, where only the file carries it. */
  if (const Grain *own = grain_carried(b.grain_name);
      own && std::none_of(all.begin(), all.end(), [&](const Grain *g) { return g->name == own->name; }))
  {
    all.push_back(own);
  }
  const float gap = 4.0f, pad = 6.0f;
  const float room = ImGui::GetContentRegionAvail().x - pad * 2.0f;
  const int columns = std::max(4, int((room + gap) / (52.0f + gap)));
  const float cell = std::floor((room - gap * float(columns - 1)) / float(columns));
  const int cells = 1 + int(all.size());
  const int rows = (cells + columns - 1) / columns;
  const float height = std::min(170.0f, float(rows) * (cell + gap) - gap + pad * 2.0f);
  ImGui::PushStyleColor(ImGuiCol_ChildBg, WELL_BG);
  ImGui::PushStyleVar(ImGuiStyleVar_WindowPadding, ImVec2(pad, pad));
  if (ImGui::BeginChild("##grains", ImVec2(0, height), ImGuiChildFlags_AlwaysUseWindowPadding)) {
    ImGui::PushStyleVar(ImGuiStyleVar_ItemSpacing, ImVec2(gap, gap));
    ImDrawList *dl = ImGui::GetWindowDrawList();
    for (int i = 0; i < cells; i++) {
      if (i % columns != 0) {
        ImGui::SameLine();
      }
      const Grain *g = i == 0 ? nullptr : all[size_t(i - 1)];
      const bool picked = g ? g->name == b.grain_name : b.grain_name.empty();
      ImGui::PushID(i);
      const ImVec2 a = ImGui::GetCursorScreenPos(), z = a + ImVec2(cell, cell);
      if (ImGui::InvisibleButton("##grain", ImVec2(cell, cell)) && !picked) {
        b.grain_name = g ? g->name : std::string();
        r.changed = r.done = true;
      }
      const bool hovered = ImGui::IsItemHovered();
      dl->AddRectFilled(a, z, hovered ? CARD_HOVER : CARD_BG, 3.0f);
      if (!g) {
        /* None: a dashed square. */
        const ImVec2 c = (a + z) * 0.5f;
        const float s = cell * 0.22f;
        for (int k = 0; k < 4; k++) {
          const ImVec2 corner[5] = {c + ImVec2(-s, -s), c + ImVec2(s, -s), c + ImVec2(s, s), c + ImVec2(-s, s),
                                    c + ImVec2(-s, -s)};
          const ImVec2 p0 = corner[k], p1 = corner[k + 1];
          for (int d = 0; d < 4; d += 2) {
            dl->AddLine(p0 + (p1 - p0) * (float(d) / 4.0f), p0 + (p1 - p0) * (float(d + 1) / 4.0f),
                        ui_col(UiColor::BrushSettingsDash), 1.0f);
          }
        }
        tooltip("No grain pattern");
      }
      else {
        if (ImGui::IsItemVisible()) {
          if (const BrushImage *image = grain_image(g->name)) {
            dl->AddImage(ImTextureRef(ImTextureID(intptr_t(thumbnail(*image)))), a + ImVec2(3, 3), z - ImVec2(3, 3));
          }
        }
        tooltip(g->name.c_str());
      }
      if (picked) {
        dl->AddRect(a, z, ui_col(UiColor::AccentOutline), 3.0f, 0, 2.0f);
      }
      ImGui::PopID();
    }
    ImGui::PopStyleVar();
    if (all.empty()) {
      ImGui::TextDisabled("No grains: put PNGs in the library's Grains folder.");
    }
  }
  ImGui::EndChild();
  ImGui::PopStyleVar();
  ImGui::PopStyleColor();
}

/* Grain: the stamps printed through a repeating picture, as paper's tooth. */
static void grain_section(Edit &r, BrushSettings &b)
{
  if (row_shown("Pattern")) {
    if (!searching() || section_name_hit(g_window.section, find_text())) {
      heading_label("Pattern");
    }
    grain_grid(r, b);
    ImGui::Spacing();
  }
  if (!fields_begin()) {
    return;
  }
  if (b.grain_follow_size) {
    drag_scaled(r, "Scale", "##grain_scale", b.grain_scale, 100.0f, 1.0f, 0.5f, GRAIN_FOLLOW_SCALE_MAX * 100.0f,
                "%.1f%%", "How big the grain's tile is, of the line's width");
  }
  else {
    drag_scaled(r, "Scale", "##grain_scale", b.grain_scale, 100.0f, 0.2f, 0.5f, 400.0f, "%.1f%%",
                "How big the grain's tile is, of the frame's height");
  }
  {
    bool follow = b.grain_follow_size;
    check(r, "Scale With Brush Size", follow,
          "Grain size follows the line's width, not the frame's height");
    if (follow != b.grain_follow_size) {
      /* Scale changes what it is a share of (the frame, 2 units tall, or the line's width), so the grain keeps its
       * size at the brush's size now. */
      constexpr float FRAME = 2.0f;
      /* What it was before the last press, and what that made it (held at the most there is, on a thin line): pressed
       * again with nothing changed between, it is what it was. */
      static float was = 0.0f, made = 0.0f, made_size = 0.0f;
      static bool made_follow = false;
      const float before = b.grain_scale;
      if (made_follow == !follow && before == made && b.draw_size == made_size) {
        b.grain_scale = was;
      }
      else if (b.draw_size > 0.0f) {
        b.grain_scale = follow ? b.grain_scale * FRAME / b.draw_size : b.grain_scale * b.draw_size / FRAME;
      }
      b.grain_follow_size = follow;
      b.grain_scale = std::clamp(b.grain_scale, 0.005f, follow ? GRAIN_FOLLOW_SCALE_MAX : 4.0f);
      was = before;
      made = b.grain_scale;
      made_size = b.draw_size;
      made_follow = follow;
    }
  }
  drag_scaled(r, "Rotation", "##grain_rotation", b.grain_rotation, 1.0f / DEG, 1.0f, -180.0f, 180.0f, "%.0f deg",
              "The grain turned this much");
  check(r, "Randomize Offset Per Stroke", b.grain_offset,
        "Each line starts at another place on the grain, so lines don't repeat");
  ui_group_gap();
  drag_dyn(r, b, BrushDynamic::GrainDepth, "Depth", "##grain_depth", b.grain_depth, 100.0f, 0.5f, 0.0f, 100.0f,
           "%.0f%%", "How much the grain shows");
  {
    static const char *const names[BRUSH_GRAIN_MODE_COUNT] = {"Normal",  "Multiply",    "Subtract",    "Compare",
                                                              "Outline", "Overlay",     "Color Dodge", "Color Burn",
                                                              "Hard Mix", "Height"};
    static const char *const tips[BRUSH_GRAIN_MODE_COUNT] = {
        "Each stamp raised where the paper is light, cut where it is dark",
        "The grain takes paint away from each stamp evenly",
        "The grain's dark parts subtracted from each stamp",
        "Each stamp no stronger than the paper lets it be",
        "Paint gathered where the stroke is stronger than the paper is deep",
        "The paper's lightness overlaid on faint paint; solid paint stays solid",
        "Faint paint brightened where the paper is light; solid paint stays solid",
        "Faint paint deepened where the paper is dark; solid paint stays solid",
        "Each stamp made solid or empty by the grain, but for a narrow ramp",
        "Paint piling up where the paper stands high, more with every stamp"};
    combo_row(r, "Blend Mode", "##grain_mode", b.grain_mode, names, tips, BRUSH_GRAIN_MODE_COUNT);
  }
  {
    static const char *const names[BRUSH_GRAIN_PLACE_COUNT] = {"Canvas", "Per Stamp", "Stretched"};
    static const char *const tips[BRUSH_GRAIN_PLACE_COUNT] = {
        "Fixed to the canvas: the line moves over the paper",
        "Carried by each stamp, turning with it",
        "Run along the line, bending round its curves"};
    choice_row(r, "Placement", b.grain_place, names, tips, BRUSH_GRAIN_PLACE_COUNT);
  }
  if ((b.grain_place == int(BrushGrainPlace::Stretched) && tip_stretched(b)) || searching()) {
    check(r, "Match Picture", b.grain_match,
          "Repeat the grain a whole number of times in each copy");
  }
  if (b.grain_place == int(BrushGrainPlace::Canvas) || searching()) {
    static const char *const names[2] = {"Whole Stroke", "Each Stamp"};
    static const char *const tips[2] = {
        "The grain printed through the whole line once",
        "The grain printed through every stamp, building up where they overlap"};
    int each = b.grain_each_stamp ? 1 : 0;
    choice_row(r, "Apply Per", each, names, tips, 2);
    b.grain_each_stamp = each == 1;
  }
  else if (!searching()) {
    hint_row("Moving with the line, the grain is printed through each stamp");
  }
  {
    const bool kept = row_kept("Tone Adjustments") || row_kept("Brightness") || row_kept("Contrast") ||
                      row_kept("Boost Contrast") || row_kept("Invert Light & Dark");
    const BrushSettings &fresh = brush_fresh();
    const bool toned = b.grain_brightness != fresh.grain_brightness || b.grain_contrast != fresh.grain_contrast ||
                       b.grain_emphasize != fresh.grain_emphasize || b.grain_invert != fresh.grain_invert;
    if (kept && (advanced_shown() || searching() || toned) &&
        ui_subpanel_begin("Brush/GrainTone", "Tone Adjustments", false)) {
      drag_scaled(r, "Brightness", "##grain_brightness", b.grain_brightness, 100.0f, 0.5f, -100.0f, 100.0f, "%.0f%%",
                  "The grain lighter, or darker below 0");
      drag_scaled(r, "Contrast", "##grain_contrast", b.grain_contrast, 100.0f, 0.5f, -100.0f, 100.0f, "%.0f%%",
                  "The grain's light and dark pushed apart (or drawn together, below 0)");
      check(r, "Boost Contrast", b.grain_emphasize,
            "Push the grain away from its middle grey");
      check(r, "Invert Light & Dark", b.grain_invert, "The grain's light and dark swapped");
      ui_subpanel_end();
    }
  }
  ImGui::EndTable();
}

static bool search_matches(const std::string &search, const std::string &name)
{
  if (search.empty()) {
    return true;
  }
  const auto lower = [](std::string s) {
    std::transform(s.begin(), s.end(), s.begin(), [](unsigned char ch) { return char(std::tolower(ch)); });
    return s;
  };
  return lower(name).find(lower(search)) != std::string::npos;
}

/* ------------------------------------------------------------------------------------------------
 * The window. */

/* The Brushes tab, and a brush shown picked in it: with the brush panel, whose contents it shares (below). */
static void brushes_tab(Context &C, const BrushSettings &current, const Style &style, BrushTarget target);
static void brushes_tab_reveal(Context &C, const std::string &name, bool library);
static ImVec2 panel_room(float brushes_down);

/* A project preset saved from its menu into a new category. */
static void new_category_popup(Context &C)
{
  WindowState &w = g_window;
  if (!w.save_preset.empty() && !ImGui::IsPopupOpen("New Category")) {
    ImGui::OpenPopup("New Category");
  }
  if (ImGui::BeginPopupModal("New Category", nullptr, ImGuiWindowFlags_AlwaysAutoResize)) {
    ImGui::Text("Save \"%s\" to the library in a new category:", w.save_preset.c_str());
    ImGui::SetNextItemWidth(260.0f);
    if (ImGui::IsWindowAppearing()) {
      ImGui::SetKeyboardFocusHere();
    }
    const bool entered = ui_input_text_hint("##name", "Category name", &w.save_category,
                                                  ImGuiInputTextFlags_EnterReturnsTrue);
    ImGui::Spacing();
    ImGui::BeginDisabled(w.save_category.empty());
    if (ImGui::Button("Save", ImVec2(100, 0)) || (entered && !w.save_category.empty())) {
      operator_call(C, "brush.preset_save_to_library", {{"preset", w.save_preset}, {"category", w.save_category}});
      w.save_preset.clear();
      ImGui::CloseCurrentPopup();
    }
    ImGui::EndDisabled();
    ImGui::SameLine();
    if (ImGui::Button("Cancel", ImVec2(100, 0)) || ImGui::IsKeyPressed(ImGuiKey_Escape)) {
      w.save_preset.clear();
      ImGui::CloseCurrentPopup();
    }
    ImGui::EndPopup();
  }
}

/* The scratch pad along the bottom of the window: a stroke drawn on it (every sample the pen sends, or the mouse's at
 * the pressure it has) takes the place of the one there, and is drawn again as the settings change; the button at its
 * top left brings back the made-up stroke every preview draws. White, the line in the colour the Draw tool holds. */
/* ------------------------------------------------------------------------------------------------
 * Animation: how a vector line's stamps follow it as it is animated (BrushSettings' anim_* and boil_*). */

/* The Methods in the menu's order, and the number each is saved by (2 was Fill In Without Fade, taken out). */
static const BrushAnimStamps ANIM_STAMP_SAVED[4] = {BrushAnimStamps::Carried, BrushAnimStamps::FadeIn,
                                                   BrushAnimStamps::Along, BrushAnimStamps::DrawIntoGaps};
static const char *const ANIM_STAMP_NAMES[4] = {"Carried", "Fade In", "Along the Stroke", "Draw Into Gaps"};
static const char *const ANIM_STAMP_TIPS[4] = {
    "Carried with the points: a stretch spreads the stamps apart",
    "Carried, with new stamps fading in where a stretch opens a gap",
    "Laid along the line from its start each frame, adding stamps as it grows",
    "Carried, with gaps drawn into from the stamps that moved further"};
static const char *const ANIM_STAMP_SAY[4] = {"Stamps ride with the points; a stretch leaves gaps",
                                              "Gaps fill with stamps that fade in from their neighbours",
                                              "Laid again each frame from the start; adds stamps as it grows",
                                              "Gaps fill from the end that moved; new stamps at the other end"};
/* A line of help whose whole text is its tooltip. */
static void hint_row_tip(const char *text, const char *tip)
{
  if (searching()) {
    return;
  }
  hint_row(text);
  tooltip(tip);
}

static void follow_points_row(Edit &r, const char *id, float &value)
{
  const int shown = int(std::lround(value * 100.0f));
  drag_scaled(r, "Follow Points", id, value, 100.0f, 0.5f, 0.0f, 100.0f,
              shown >= 100 ? "%.0f%% (stuck)" : shown <= 0 ? "%.0f%% (even)" : "%.0f%%",
              "How closely stamps keep to the points: 100% stuck, 0% evenly spread");
}

static void animation_section(Edit &r, BrushSettings &b)
{
  if (!fields_begin()) {
    return;
  }
  heading("Stamps When Animated", "Vector layers");
  /* One way for the whole line, tips and all (a closed shape's all the way round). */
  const BrushAnimStamps method = brush_anim_stamps(b);
  /* A Stretched tip (the base layer's) is carried or laid again: Fade In and Draw Into Gaps add stamps between
   * stamps, which a strip has none of (its old numbers carry it). */
  const bool stretched = tip_stretched(b);
  const bool along = method == BrushAnimStamps::Along;
  const bool into_gaps = !stretched && method == BrushAnimStamps::DrawIntoGaps;
  if (stretched && !searching()) {
    static const char *const names[2] = {"Carried", "Along the Stroke"};
    static const char *const tips[2] = {
        "The copies ride with the line's points, stretching and bending with it",
        "Copies keep their Length; a growing line gains copies"};
    static const char *const say[2] = {"Copies stretch and squash with the line",
                                       "Copies keep their length; a growing line gains copies"};
    int pick = along ? 1 : 0;
    if (combo_row(r, "Method", "##anim_middle", pick, names, tips, 2, {},
                  "How the strip's copies follow the line as it is animated"))
    {
      if (pick != (along ? 1 : 0)) {
        b.anim_middle = int(pick == 1 ? BrushAnimStamps::Along : BrushAnimStamps::Carried);
      }
      hint_row_tip(say[pick], tips[pick]);
    }
  }
  else {
    int pick = int(std::find(ANIM_STAMP_SAVED, ANIM_STAMP_SAVED + 4, method) - ANIM_STAMP_SAVED);
    if (combo_row(r, "Method", "##anim_middle", pick, ANIM_STAMP_NAMES, ANIM_STAMP_TIPS, 4, {},
                  "How the line's stamps follow it as it is animated"))
    {
      b.anim_middle = int(ANIM_STAMP_SAVED[std::clamp(pick, 0, 3)]);
      hint_row_tip(ANIM_STAMP_SAY[pick], ANIM_STAMP_TIPS[pick]);
    }
  }
  if (!along || searching()) {
    follow_points_row(r, "##anim_follow", b.anim_follow);
  }
  if (along || searching()) {
    static const char *const names[3] = {"Start", "End", "Middle"};
    static const char *const tips[3] = {
        "Laid from the line's start; growing at its end adds stamps there",
        "Laid from the line's end; growing at its start adds stamps there",
        "Laid both ways from the middle: the ends gain or lose stamps"};
    static const char *const strip_tips[3] = {
        "The pattern pinned at the line's start",
        "The pattern pinned at the line's end",
        "The pattern pinned at the line's middle"};
    choice_row(r, "From", b.anim_from, names, stretched ? strip_tips : tips, 3);
  }
  if (stretched && along && !searching()) {
    /* New Copies, shown in the menu's order (Grow, Pop, Fade In) and saved by BrushAnimEnds. */
    static const int saved[3] = {int(BrushAnimEnds::Grow), int(BrushAnimEnds::Pop), int(BrushAnimEnds::Fade)};
    static const char *const names[3] = {"Grow", "Pop", "Fade In"};
    static const char *const tips[3] = {
        "The newest copy revealed as if drawn on, as the line has room",
        "A new copy shows whole the frame there is room for it",
        "A new copy fades in by how much of it there is room for"};
    static const char *const fit_tips[3] = {
        "Fitted copies stay whole: the newest pops in when there's room",
        "Fitted copies stay whole: the newest pops in when there's room",
        "Fitted copies stay whole: the newest fades in as the line grows"};
    int pick = int(std::find(saved, saved + 3, std::clamp(b.anim_ends, 0, 2)) - saved);
    if (combo_row(r, "New Copies", "##anim_ends", pick, names, b.stretch_fit ? fit_tips : tips, 3, {},
                  "How a copy appears as the line grows to reach it"))
    {
      b.anim_ends = saved[std::clamp(pick, 0, 2)];
    }
  }
  else if (along || into_gaps || searching()) {
    if (b.anim_ends > int(BrushAnimEnds::Fade)) {
      /* Grow is a strip's: shown here as Pop. */
      b.anim_ends = int(BrushAnimEnds::Pop);
    }
    static const char *const names[2] = {"Pop", "Fade In"};
    static const char *const tips[2] = {"A new stamp shows whole the frame there is room for it",
                                        "A new stamp comes in over one spacing of the line"};
    choice_row(r, "New Stamps", b.anim_ends, names, tips, 2);
    if (!searching()) {
      hint_row(along ? "How each new stamp appears, as the line reaches it" :
                       "How each new stamp appears, at the end of each gap that moved least");
    }
  }
  /* Boil: on top of any of them, for lines and shapes alike, in steps worked out from the frame. */
  const bool kept = row_kept("Boil", "Off Every N Frames On Keys Only While Moving") || row_kept("Every") ||
                    row_kept("Variants") || row_kept("Amount") || row_kept("Shift") || row_kept("Seed");
  if (kept && ui_subpanel_begin("Brush/Boil", "Boil", true)) {
    static const char *const names[4] = {"Off", "Every N Frames", "On Keys", "Only While Moving"};
    static const char *const tips[4] = {
        "The stamps keep their look on every frame",
        "Stamps re-rolled every N frames, the same each time the frame is shown",
        "Stamps re-rolled on each key of the layer, held between",
        "Re-rolled every N frames while the line moves; still on holds"};
    combo_row(r, "Boil", "##boil_mode", b.boil_mode, names, tips, 4, {},
              "The stamps re-rolled now and then, a hand-drawn line's boil");
    const int mode = std::clamp(b.boil_mode, 0, 3);
    if (mode != int(BrushBoil::Off) || searching()) {
      ImGui::BeginDisabled(mode == int(BrushBoil::Off));
      if (mode != int(BrushBoil::OnKeys) || searching()) {
        drag_int(r, "Every", "##boil_every", b.boil_every, 1, BOIL_EVERY_MOST, b.boil_every == 1 ? "%d frame" : "%d frames",
                 "How many frames each look is held");
      }
      drag_int(r, "Variants", "##boil_variants", b.boil_variants, 0, BOIL_VARIANTS_MOST,
               b.boil_variants == 0 ? "%.0dEndless" : "%d",
               "How many looks it cycles through (Endless: always new)");
      percent(r, "Amount", "##boil_amount", b.boil_amount,
              stretched ? "The share of copies that take another of the tip's pictures on each step" :
                          "The share of stamps that change on each step");
      if (stretched) {
        drag_scaled(r, "Shift", "##boil_shift", b.boil_shift, 100.0f, 0.5f, 0.0f, 100.0f, "%.0f%% of a copy",
                    "How far the whole pattern may slide each step, a share of a copy");
      }
      else {
        drag_scaled(r, "Shift", "##boil_shift", b.boil_shift, 100.0f, 0.5f, 0.0f, 100.0f, "%.0f%% of spacing",
                    "How far a changing stamp may move, a share of the gap between stamps");
      }
      drag_int(r, "Seed", "##boil_seed", b.boil_seed, 0, 9999, "%d", "Another seed gives other looks");
      ImGui::EndDisabled();
      if (mode != int(BrushBoil::Off) && !searching()) {
        hint_row(tips[mode]);
      }
    }
    ui_subpanel_end();
  }
  ImGui::EndTable();
}

/* The Animation section's preview, in place of the scratch pad: a line animated (keys on frames 6, 24, 30 and 48), drawn
 * by the renderer with the brush. The demo, play and frame aren't saved. */
bool brush_licence_combo(const char *id, std::string *licence)
{
  bool changed = false;
  if (ImGui::BeginCombo(id, brush_licence_name(*licence).c_str())) {
    for (const char *l : {BRUSH_LICENCE_FREE, BRUSH_LICENCE_BY, BRUSH_LICENCE_OWN}) {
      if (ImGui::Selectable(brush_licence_name(l).c_str(), *licence == l) && *licence != l) {
        *licence = l;
        changed = true;
      }
      tooltip(brush_licence_meaning(l).c_str());
    }
    ImGui::EndCombo();
  }
  return changed;
}

/* Who made the brush. Somebody else's keeps their name and licence (they aren't settings, but the preset's it was
 * loaded from); the person's own takes the ones they share under, the same on every brush. */
static void about_section(Context &C, const BrushSettings &b)
{
  const BrushPreset *from = nullptr;
  if (!b.preset.empty()) {
    const BrushPreset *in_library = library_brush_preset_find(b.preset);
    const BrushPreset *in_file = document_brush_preset_find(*C.document, b.preset);
    const bool library_first = g_window.target == BrushTarget::Tool && C.wm->tool_settings.brush_preset_library;
    from = library_first ? (in_library ? in_library : in_file) : (in_file ? in_file : in_library);
  }
  const std::string licence = from ? brush_licence_of(*from) : std::string();
  const bool theirs = from && brush_is_theirs(from->author, licence);
  if (!fields_begin()) {
    return;
  }
  const auto fixed = [](const std::string &text) {
    ImGui::AlignTextToFramePadding();
    ImGui::TextUnformatted(text.c_str());
  };
  Preferences &prefs = preferences();
  if (row_shown("Made By")) {
    label_cell("Made By");
    if (from && from->builtin) {
      fixed(from->author.empty() ? "Comes with Open Animate" : from->author);
      if (!from->author.empty()) {
        tooltip("Comes with Open Animate, its pictures by them");
      }
    }
    else if (theirs) {
      fixed(from->author.empty() ? "Not known" : from->author);
    }
    else {
      ui_input_text_hint("##made_by", "Your name (optional)", &prefs.brush_author);
      tooltip("On every brush you share");
      if (ImGui::IsItemDeactivatedAfterEdit()) {
        prefs.brush_author = brush_name_clean(prefs.brush_author, "");
        preferences_save();
      }
    }
  }
  if (!(from && from->builtin && from->licence.empty()) && row_shown("Licence")) {
    label_cell("Licence");
    if (theirs) {
      fixed(licence.empty() ? "Not known" : brush_licence_name(licence));
    }
    else {
      if (brush_licence_combo("##licence", &prefs.brush_licence)) {
        preferences_save();
      }
      hint_row(brush_licence_meaning(prefs.brush_licence).c_str());
    }
  }
  if (theirs) {
    hint_row("Stays with the brush when you change or copy it");
  }
  ImGui::EndTable();
}

struct AnimPreview {
  int demo = 0;
  bool playing = true;
  float t = 0.0f;
  double last = 0.0;
};
static AnimPreview g_anim;
static constexpr int ANIM_PREVIEW_FRAMES = 48;
static constexpr float ANIM_PREVIEW_PICTURE_H = 120.0f;

/* The demo's points set up and at the far pose, in a picture 120 high (y down) round x 200. */
static bool anim_demo_points(int demo, std::vector<float2> &r_setup, std::vector<float2> &r_far)
{
  r_setup.clear();
  r_far.clear();
  if (demo == 0) {
    r_setup = {{30, 95}, {90, 80}, {150, 72}, {210, 70}};
    r_far = r_setup;
    r_far[3] = {380, 48};
    return false;
  }
  if (demo == 1) {
    r_setup = {{190, 95}, {250, 80}, {310, 72}, {370, 70}};
    r_far = r_setup;
    r_far[0] = {30, 113};
    return false;
  }
  if (demo == 2) {
    r_setup = {{30, 95}, {90, 80}, {150, 72}, {210, 70}, {270, 78}};
    r_far = r_setup;
    r_far[2] = {220, 58};
    r_far[3] = {350, 70};
    r_far[4] = {410, 78};
    return false;
  }
  for (int i = 0; i < 12; i++) {
    const float a = float(i) / 12.0f * 2.0f * 3.14159265f;
    r_setup.push_back({120.0f + 55.0f * std::cos(a), 60.0f + 34.0f * std::sin(a)});
    r_far.push_back({120.0f + 55.0f * 2.6f * std::cos(a) + 60.0f, 60.0f + 34.0f * 0.75f * std::sin(a)});
  }
  return true;
}

static unsigned int anim_preview_texture(const BrushSettings &settings, int demo, int frame, int width, int height)
{
  Preview &p = previews()["window:anim"];
  p.used_frame = ImGui::GetFrameCount();
  char extra[96];
  const Color ink = preview_ink();
  const unsigned int back = ui_rgb(UiColor::BrushSettingsPreviewBack);
  std::snprintf(extra, sizeof(extra), "|%dx%d|%d|%d|%d|%.3f,%.3f,%.3f|%x", width, height, demo, frame,
                brush_find(settings.name) ? 1 : 0, ink.r, ink.g, ink.b, back);
  const std::string signature = brush_settings_to_json(settings) + extra;
  if (p.texture && p.signature == signature) {
    return p.texture;
  }
  std::vector<float2> setup, out;
  const bool closed = anim_demo_points(demo, setup, out);
  Document doc;
  doc.width = width;
  doc.height = height;
  doc.frame_current = 0;
  Layer &layer = document_add_layer(doc, LayerType::Vector, "Animation");
  VectorDrawing &drawing = layer.drawing;
  /* The picture's 120 pixels are the frame's 2 units. */
  const auto unit = [](float2 q) {
    return float2((q.x - 200.0f) / (ANIM_PREVIEW_PICTURE_H * 0.5f), (ANIM_PREVIEW_PICTURE_H * 0.5f - q.y) /
                                                                         (ANIM_PREVIEW_PICTURE_H * 0.5f));
  };
  Curve curve;
  for (size_t i = 0; i < setup.size(); i++) {
    const float2 s = unit(setup[i]), d = unit(out[i]) - s;
    const int pi = drawing_add_point(drawing, s);
    MeshPoint &mp = drawing.points[size_t(pi)];
    mp.setup_pos = s;
    mp.pos_keys.set_key(0, float2(0.0f, 0.0f));
    mp.pos_keys.set_key(6, float2(0.0f, 0.0f));
    mp.pos_keys.set_key(24, d);
    mp.pos_keys.set_key(30, d);
    mp.pos_keys.set_key(ANIM_PREVIEW_FRAMES, float2(0.0f, 0.0f));
    curve.points.push_back({pi});
  }
  curve.closed = closed;
  drawing.curves.push_back(curve);
  /* Thinner than the scratch pad's, so its stamps show. */
  const float pixel = 2.0f / float(height), line_px = std::min(float(height) * 0.12f, 14.0f);
  Shape shape;
  shape.has_fill = false;
  shape.style.brush = settings;
  brush_tip_required(shape.style.brush);
  shape.style.line = ink;
  shape.style.line_width = line_px * pixel;
  /* The grain as big next to the line as in a drawing, as the scratch pad keeps it. */
  const float own_width = settings.draw_size > 0.0f ? settings.draw_size : shape.style.line_width;
  if (!settings.grain_follow_size && own_width > 0.0f && std::isfinite(own_width)) {
    shape.style.brush.grain_scale *= shape.style.line_width / own_width;
  }
  for (int i = 0; i < drawing.curves[0].segment_count(); i++) {
    shape.edges.push_back({0, i});
  }
  drawing.shapes.push_back(shape);
  animation_evaluate(doc, frame);
  doc.frame_current = frame;
  /* A new revision for each frame's document: the renderer keeps a layer's geometry by its id and revision, the same in
   * every preview document. */
  document_touch_all(doc);
  if (!p.renderer) {
    p.renderer = std::make_unique<SceneRenderer>();
  }
  const float scale = float(height) * 0.5f;
  const Transform2D to_pixels{scale, 0, 0, scale, float(width) * 0.5f, float(height) * 0.5f};
  const Color background{float((back >> 16) & 0xff) / 255.0f, float((back >> 8) & 0xff) / 255.0f,
                         float(back & 0xff) / 255.0f, 1.0f};
  p.texture = p.renderer->render(doc, width, height, to_pixels, 24, 8, &background);
  p.signature = signature;
  return p.texture;
}

/* The preview's height: the picture, and the row of its demo, Play and frame under it. */
static float anim_preview_height()
{
  return ANIM_PREVIEW_PICTURE_H + 4.0f + ImGui::GetFrameHeight();
}

static void anim_preview(const BrushSettings &b, ImVec2 a, float width)
{
  AnimPreview &s = g_anim;
  const double now = ImGui::GetTime();
  if (s.playing && s.last > 0.0) {
    /* 48 frames in 4 seconds, as 12 frames a second. */
    s.t = float(std::fmod(double(s.t) + std::min(0.1, now - s.last) / 4.0, 1.0));
  }
  s.last = now;
  int frame = std::clamp(int(s.t * float(ANIM_PREVIEW_FRAMES)), 0, ANIM_PREVIEW_FRAMES - 1);
  ImDrawList *dl = ImGui::GetWindowDrawList();
  const ImVec2 size(width, ANIM_PREVIEW_PICTURE_H);
  dl->AddRectFilled(a, a + size, ui_col(UiColor::BrushSettingsPreviewBack), 4.0f);
  dl->AddRect(a, a + size, ui_col(UiColor::BrushSettingsPreviewEdge), 4.0f);
  const ImVec2 inner_a = a + ImVec2(2, 2), inner = size - ImVec2(4, 4);
  if (const unsigned int texture = anim_preview_texture(b, s.demo, frame, std::max(int(inner.x), 1),
                                                        std::max(int(inner.y), 1)))
  {
    dl->AddImage(ImTextureRef(ImTextureID(intptr_t(texture))), inner_a, inner_a + inner, ImVec2(0, 1), ImVec2(1, 0));
  }
  ImGui::SetCursorScreenPos(a);
  ImGui::InvisibleButton("##anim_preview", size);
  tooltip("The line animated with these settings (keys on 6, 24, 30 and 48)");
  if (ImGui::IsItemClicked()) {
    s.playing = !s.playing;
  }
  /* Its demo, Play and frame. */
  const float h = ImGui::GetFrameHeight(), gap = 8.0f;
  const float demo_w = std::floor((width - gap) * 0.7f), play_w = 52.0f;
  ImGui::SetCursorScreenPos(ImVec2(a.x, a.y + size.y + 4.0f));
  static const char *const demos[4] = {"Grow at End", "Grow at Start", "Stretch Middle", "Closed Shape"};
  static const char *const demo_tips[4] = {"An open line whose end moves out and back",
                                           "An open line whose start moves out and back",
                                           "An open line whose middle and end stretch out and back",
                                           "A closed shape stretching out and back: Middle all the way round"};
  const float bw = (demo_w - UI_JOIN_GAP * 3.0f) / 4.0f;
  for (int i = 0; i < 4; i++) {
    if (i > 0) {
      ImGui::SameLine(0.0f, UI_JOIN_GAP);
    }
    const bool picked = s.demo == i;
    if (picked) {
      ImGui::PushStyleColor(ImGuiCol_Button, ImGui::GetStyleColorVec4(ImGuiCol_ButtonActive));
      ImGui::PushStyleColor(ImGuiCol_ButtonHovered, ImGui::GetStyleColorVec4(ImGuiCol_ButtonActive));
    }
    ImGui::PushID(i);
    ui_join_in_row(i, 4);
    if (ui_button(demos[i], bw, h)) {
      s.demo = i;
    }
    ImGui::PopID();
    if (picked) {
      ImGui::PopStyleColor(2);
    }
    tooltip(demo_tips[i]);
  }
  ImGui::SameLine(0.0f, gap);
  ui_join_in_row(0, 2);
  if (ui_button(s.playing ? "Pause##anim_play" : "Play##anim_play", play_w, h)) {
    s.playing = !s.playing;
  }
  ImGui::SameLine(0.0f, UI_JOIN_GAP);
  ui_join_in_row(1, 2);
  ImGui::SetNextItemWidth(std::max(a.x + width - ImGui::GetCursorScreenPos().x, 20.0f));
  if (ui_slider_int("##anim_frame", &frame, 0, ANIM_PREVIEW_FRAMES - 1, "Frame %d", 0, 0.0f,
                    float(ANIM_PREVIEW_FRAMES - 1))) {
    s.t = (float(frame) + 0.5f) / float(ANIM_PREVIEW_FRAMES);
    s.playing = false;
  }
  tooltip("The frame shown: drag to scrub");
  ImGui::SetCursorScreenPos(ImVec2(a.x, a.y + anim_preview_height()));
  ImGui::Dummy(ImVec2(0.0f, 0.0f));
}

static void scratch_pad(Context &C, const BrushSettings &b, const Style &style, ImVec2 a, ImVec2 size)
{
  static bool drawing = false;
  static uint64_t pen_id = 0;
  static size_t pen_taken = 0;
  static std::vector<InkSample> samples;
  const ImVec2 inner_a = a + ImVec2(4, 4), inner = size - ImVec2(8, 8);
  const ImVec2 center = inner_a + inner * 0.5f;
  const float scale = std::max(inner.y * 0.5f, 1.0f);
  const auto to_pad = [&](float x, float y) { return float2((x - center.x) / scale, (center.y - y) / scale); };
  ImDrawList *dl = ImGui::GetWindowDrawList();
  dl->AddRectFilled(a, a + size, ui_col(UiColor::BrushSettingsPadBack), 4.0f);
  ImGui::SetCursorScreenPos(a);
  ImGui::SetNextItemAllowOverlap();
  ImGui::InvisibleButton("##scratch_pad", size);
  tooltip("Draw on it to try the brush");
  if (ImGui::IsItemActivated()) {
    drawing = true;
    samples.clear();
    pen_taken = 0;
    /* The pen's touch, if the press is the pen's (one that began a moment ago): every sample from where it went down. */
    const uint64_t id = pen_stroke_id();
    pen_id = id != 0 && !pen_stroke().empty() && tablet_state().touching && pen_now() - pen_stroke_began() < 0.5 ? id
                                                                                                                 : 0;
  }
  if (drawing) {
    if (pen_id) {
      /* Its own touch's, and the one after it, the tablet having lost the touch for a moment while the press held. */
      static std::vector<PenSample> pen;
      pen_touch_take(&pen_id, &pen_taken, ImGui::IsMouseDown(ImGuiMouseButton_Left), pen);
      for (const PenSample &p : pen) {
        samples.push_back({to_pad(p.x, p.y), p.pressure, pen_tilt_on_page(p), p.time});
      }
    }
    else {
      const float2 at = to_pad(ImGui::GetIO().MousePos.x, ImGui::GetIO().MousePos.y);
      const auto last = std::find_if(samples.rbegin(), samples.rend(), [](const InkSample &s) {
        return !std::isnan(s.pos.x);
      });
      if (last == samples.rend() || distance(at, last->pos) > 0.25f / scale) {
        samples.push_back({at, C.wm->pen_pressure, {}, ImGui::GetTime()});
      }
    }
    /* Each frame's wait, as the Draw tool holds its stroke: held still, a stabilized line creeps up to the pen. */
    const double now = pen_id ? pen_now() : ImGui::GetTime();
    if (!samples.empty() && now > samples.back().time) {
      samples.push_back({{std::numeric_limits<float>::quiet_NaN(), std::numeric_limits<float>::quiet_NaN()}, 0.0f, {},
                         now});
    }
    if (std::any_of(samples.begin(), samples.end(), [](const InkSample &s) { return !std::isnan(s.pos.x); })) {
      brush_pad_set(samples);
    }
    drawing = ImGui::IsItemActive();
  }
  Style held = style;
  held.line = C.wm->tool_settings.style.line;
  const unsigned int texture = preview_texture("window:pad", b, held, std::max(int(inner.x), 1),
                                               std::max(int(inner.y), 1), 0xffffff, false, true);
  if (texture) {
    /* The render is bottom-up. */
    dl->AddImage(ImTextureRef(ImTextureID(intptr_t(texture))), inner_a, inner_a + inner, ImVec2(0, 1), ImVec2(1, 0));
  }
  /* Reset Stroke, over the pad's top left corner. */
  const float button = ImGui::GetFrameHeight();
  const ImVec2 at = a + ImVec2(4.0f, 4.0f);
  ImGui::SetCursorScreenPos(at);
  if (ImGui::InvisibleButton("##pad_reset", ImVec2(button, button))) {
    brush_pad_reset();
  }
  const bool hovered = ImGui::IsItemHovered();
  tooltip("Reset Stroke: back to the preview's own stroke");
  if (hovered) {
    dl->AddRectFilled(at, at + ImVec2(button, button), ui_col(UiColor::BrushSettingsPadButtonHover, ImGui::IsItemActive() ? 60 : 30), 4.0f);
  }
  ui_icon_centered(dl, "loop_back", at + ImVec2(button, button) * 0.5f, 16.0f, ui_col(UiColor::BrushSettingsPadIcon));
  ImGui::SetCursorScreenPos(a + ImVec2(0.0f, size.y));
  ImGui::Dummy(ImVec2(0.0f, 0.0f));
}

/* The section list's row: its switch (if it has one) and name, and while searching how many of its rows the search
 * finds (dimmed with none). `idle`: a stamp section of a solid line, its switch and name greyed but the row still
 * picked to show its settings. */
static bool section_row(int index, bool *on, bool idle, int matches, Edit &r, const char *idle_tip = nullptr)
{
  WindowState &w = g_window;
  const SectionInfo &info = section_info(index);
  ImGui::PushID(index);
  const bool picked = w.section == index;
  const bool no_match = searching() && matches == 0;
  const float h = ImGui::GetFrameHeight();
  const ImVec2 a = ImGui::GetCursorScreenPos() + ImVec2(4.0f, 0.0f);
  const float width = ImGui::GetContentRegionAvail().x - 8.0f;
  ImGui::SetCursorScreenPos(a);
  ImGui::SetNextItemAllowOverlap();
  if (ImGui::InvisibleButton("##section", ImVec2(width, h))) {
    w.section = index;
    w.section_before_find = -1;
  }
  const bool hovered = ImGui::IsItemHovered();
  if (idle) {
    tooltip(idle_tip ? idle_tip : "A solid line has no stamps: pick a tip in Brush Tip to use these");
  }
  else {
    tooltip(info.tip);
  }
  ImDrawList *dl = ImGui::GetWindowDrawList();
  if (picked || hovered) {
    dl->AddRectFilled(a, a + ImVec2(width, h), picked ? ui_col(UiColor::AccentTabsFill) : ui_col(UiColor::UnpickedTab),
                      4.0f);
  }
  const float alpha = no_match ? 0.35f : 1.0f;
  ImGui::PushStyleVar(ImGuiStyleVar_Alpha, ImGui::GetStyle().Alpha * alpha);
  /* The checkbox: its own click switches the section (and picks it); the rest of the row picks it. */
  const float box_w = std::round(h * 14.0f / 20.0f);
  float x = a.x + 8.0f;
  if (on) {
    ImGui::SetCursorScreenPos(ImVec2(x, a.y));
    ImGui::BeginDisabled(idle);
    if (ui_checkbox("##on", on)) {
      r.changed = r.done = true;
      w.section = index;
    }
    ImGui::EndDisabled();
  }
  x += box_w + 7.0f;
  const ImU32 text = idle ? ui_col(UiColor::TextHidden) : picked ? ui_col(UiColor::AccentTabsOn)
                                                                     : ui_col(UiColor::Text);
  const ImU32 shown = (text & 0x00ffffff) | (ImU32(float(text >> 24) * alpha) << 24);
  text_found(dl, ImVec2(x, std::round(a.y + (h - ImGui::GetTextLineHeight()) * 0.5f)), shown, info.name);
  ImGui::PopStyleVar();
  if (matches > 0) {
    /* The count, on a blue pill at the row's right. */
    char n[8];
    std::snprintf(n, sizeof(n), "%d", matches);
    const float tw = ImGui::CalcTextSize(n).x, pw = tw + 10.0f, ph = 15.0f;
    const ImVec2 p0(a.x + width - 6.0f - pw, std::round(a.y + (h - ph) * 0.5f));
    dl->AddRectFilled(p0, p0 + ImVec2(pw, ph), picked ? ui_col(UiColor::AccentListsFill) : ui_col(UiColor::AccentFill),
                      ph * 0.5f);
    dl->AddText(ImVec2(p0.x + 5.0f, std::round(p0.y + (ph - ImGui::GetTextLineHeight()) * 0.5f)), ui_col(UiColor::AccentListsOn), n);
  }
  ImGui::SetCursorScreenPos(ImVec2(a.x - 4.0f, a.y + h + 1.0f));
  ImGui::Dummy(ImVec2(0, 0));
  ImGui::PopID();
  return picked;
}

/* A group's name in the section list, in the heading colour. */
static void section_group(const char *name)
{
  ImGui::Dummy(ImVec2(0, 4));
  ImGui::SetCursorPosX(ImGui::GetCursorPosX() + 12.0f);
  heading_label(name);
  ImGui::Dummy(ImVec2(0, 1));
}

/* While searching: the picked section with nothing found moves to the first one with a match, and back to it once the
 * search is cleared. */
static void find_follow(const BrushSettings &b)
{
  WindowState &w = g_window;
  const std::string find = find_text();
  const bool above = !b.dual.tip.empty();
  if (find.empty()) {
    if (w.section_before_find >= 0) {
      w.section = w.section_before_find;
      w.section_before_find = -1;
    }
    return;
  }
  if (section_matches(w.section, find, above) > 0) {
    return;
  }
  for (const int i : SECTION_ORDER) {
    if (section_matches(i, find, above) > 0) {
      if (w.section_before_find < 0) {
        w.section_before_find = w.section;
      }
      w.section = i;
      return;
    }
  }
}

/* A section with nothing to show: Blending on the bottom layer (while searching, only without layers above it), and with
 * Advanced off Blend Mode, unless this brush changed it. */
static bool section_left_out(int section, const BrushSettings &b)
{
  if (section == BLENDING && g_window.layer == 0) {
    return !searching() || b.dual.tip.empty();
  }
  return section == BLEND_MODE && !preferences().brush_settings_advanced && !searching() &&
         b.blend == brush_fresh().blend;
}

static constexpr float SCRATCH_PAD_H = 92.0f;
/* The Animation section's preview shown this frame (set by settings_tab), and the window grown for it. */
static bool g_anim_footer_wanted = false;
static bool g_anim_footer_grown = false;
/* How much taller the window is for it, how far up that moved it and to where. */
static float g_anim_footer_taller = 0.0f, g_anim_footer_up = 0.0f, g_anim_footer_top = 0.0f;
static ImVec2 g_brush_window_size(0.0f, 0.0f), g_brush_window_pos(0.0f, 0.0f);

static void settings_tab(Context &C, Edit &r, BrushSettings &b, const Style &style, float footer)
{
  WindowState &w = g_window;
  const bool shapes = w.target == BrushTarget::Shapes;
  find_follow(b);
  if (section_left_out(w.section, b)) {
    w.section = TIP;
  }
  const std::string find = find_text();
  /* In the Animation section (not while searching) the line animated takes the scratch pad's place, taller: the
   * window grows to hold it (brush_window_draw). */
  const bool animated = w.section == ANIMATION && find.empty();
  g_anim_footer_wanted = animated;
  const float preview_h = animated ? anim_preview_height() : SCRATCH_PAD_H;
  const float body_h = ImGui::GetContentRegionAvail().y - preview_h - footer - ImGui::GetStyle().ItemSpacing.y * 2.0f;
  /* The sections down the left: the Whole Stroke's, the Brush Layers list, the picked layer's. */
  ImGui::PushStyleColor(ImGuiCol_ChildBg, ui_col(UiColor::BrushSettingsSectionsBack));
  ImGui::PushStyleVar(ImGuiStyleVar_WindowPadding, ImVec2(0, 4));
  ImGui::PushStyleVar(ImGuiStyleVar_ItemSpacing, ImVec2(0, 0));
  if (ImGui::BeginChild("##sections", ImVec2(184.0f, body_h), ImGuiChildFlags_AlwaysUseWindowPadding)) {
    /* The per-layer sections' switches are the picked layer's; the Whole Stroke's the brush's. */
    BrushSettings &lb = layer_picked(b);
    bool *const switches[SECTIONS] = {nullptr,          nullptr,         &b.taper_on,     &b.fade_on,
                                      &b.wet_paint,     nullptr,         nullptr,         &lb.shape_dynamics,
                                      &lb.scattering,   &lb.color_dynamics, &lb.grain,   nullptr,
                                      nullptr,          &b.water_edge};
    const bool above = !b.dual.tip.empty(), mixed = b.wet_paint;
    for (const int i : SECTION_ORDER) {
      if (i == SMOOTHING) {
        section_group("Whole Stroke");
      }
      if (i == BLENDING) {
        section_group("Brush Layers");
        brush_layers_list(r, b);
        section_group("Brush Layer");
      }
      if (section_left_out(i, b)) {
        continue;
      }
      if (i == ABOUT) {
        section_group("Sharing");
      }
      /* A Stretched strip stays on the line: no Scattering. */
      const bool unscattered = i == SCATTERING && tip_stretched(lb);
      section_row(i, switches[i], (lb.name.empty() && section_stamps(i)) || unscattered, section_matches(i, find, above),
                  r, unscattered ? "A Stretched tip stays on the line: set Tip Mode to Stamped" : nullptr);
    }
    /* Switched on with no way to mix yet: Smudge. */
    if (b.wet_paint && !mixed && b.raster_mode == 0) {
      b.raster_mode = 1;
    }
  }
  ImGui::EndChild();
  ImGui::PopStyleVar(2);
  ImGui::PopStyleColor();
  ImGui::SameLine(0.0f, 1.0f);
  /* The section's settings: its title (and pen mark) and the search over the sections, then its rows. */
  ImGui::BeginGroup();
  {
    const SectionInfo &info = section_info(w.section);
    const float h = ImGui::GetFrameHeight();
    const ImVec2 a = ImGui::GetCursorScreenPos();
    const float width = ImGui::GetContentRegionAvail().x;
    const float search_w = 160.0f;
    ImDrawList *dl = ImGui::GetWindowDrawList();
    dl->AddRectFilled(a, a + ImVec2(width, h + 6.0f), ui_col(UiColor::BrushSettingsSectionsBack));
    dl->AddLine(ImVec2(a.x, a.y + h + 6.0f), ImVec2(a.x + width, a.y + h + 6.0f), ui_col(UiColor::BoxOutlineDark));
    const float ty = std::round(a.y + 3.0f + (h - ImGui::GetTextLineHeight()) * 0.5f);
    dl->AddText(ImVec2(a.x + 8.0f, ty), ui_col(UiColor::BrushSettingsHeading), info.name);
    if (info.pen) {
      marks_draw(dl, ImVec2(a.x + 8.0f + ImGui::CalcTextSize(info.name).x + 6.0f, a.y + 3.0f), h, MARK_PEN,
                 "Applies as lines are drawn; vector lines can be changed after");
    }
    const float advanced_w = std::round(ImGui::CalcTextSize("Advanced").x + ui_space(20.0f));
    ImGui::SetCursorScreenPos(ImVec2(a.x + width - advanced_w - search_w - 10.0f, a.y + 3.0f));
    if (ImGui::IsWindowFocused(ImGuiFocusedFlags_RootAndChildWindows) && ImGui::IsKeyChordPressed(ImGuiMod_Ctrl | ImGuiKey_F)) {
      ImGui::SetKeyboardFocusHere();
    }
    ui_search_field("##find_settings", &w.find, search_w);
    tooltip("Search settings across all sections, by their names or old ones");
    /* Advanced, lit while on: every setting. */
    ImGui::SetCursorScreenPos(ImVec2(a.x + width - advanced_w - 6.0f, a.y + 3.0f));
    bool &advanced = preferences().brush_settings_advanced;
    if (advanced) {
      ImGui::PushStyleColor(ImGuiCol_Button, ui_col(UiColor::AccentButtonsFill));
      ImGui::PushStyleColor(ImGuiCol_ButtonHovered, ui_col(UiColor::AccentFillHover));
      ImGui::PushStyleColor(ImGuiCol_Text, ui_col(UiColor::AccentButtonsOn));
    }
    const bool clicked = ImGui::Button("Advanced##brush_advanced", ImVec2(advanced_w, h));
    if (advanced) {
      ImGui::PopStyleColor(3);
    }
    if (clicked) {
      advanced = !advanced;
      preferences_save();
    }
    tooltip("Show every setting. Off: the common ones and any this brush changes");
    ImGui::SetCursorScreenPos(ImVec2(a.x, a.y + h + 7.0f));
  }
  ImGui::PushStyleVar(ImGuiStyleVar_WindowPadding, ImVec2(8, 6));
  if (ImGui::BeginChild("##settings", ImVec2(0, body_h - ImGui::GetFrameHeight() - 7.0f),
                        ImGuiChildFlags_AlwaysUseWindowPadding)) {
    const int section = w.section;
    BrushSettings &lb = layer_picked(b);
    BrushSettings &sb = section_per_layer(section) ? lb : b;
    /* A solid line has no stamps: their sections show greyed. Off by its switch, a section's rows dim. */
    const bool no_stamps = (sb.name.empty() && section_stamps(section)) || (section == SCATTERING && tip_stretched(sb));
    if (section == SCATTERING && tip_stretched(sb) && !searching()) {
      /* Orange, above the greyed rows, so it reads as why they are greyed. */
      note("Scattering is off while Tip Mode is Stretched: the strip stays on the line. Set Tip Mode to Stamped "
           "(Brush Tip) to scatter.");
    }
    const bool *on[SECTIONS] = {nullptr, nullptr, nullptr, nullptr, nullptr, nullptr, nullptr, &sb.shape_dynamics,
                                &sb.scattering, &sb.color_dynamics, &sb.grain, nullptr, nullptr, nullptr};
    ui_subpanels_open(!find.empty());
    g_levels_on = true;
    g_row_brushes[0] = &b;
    g_whole_brush = &b;
    g_row_brushes[1] = &sb;
    g_rows_hidden = 0;
    g_rows_drawing.clear();
    ImGui::BeginDisabled(no_stamps || (on[section] && !*on[section]));
    switch (section) {
      case SMOOTHING: smoothing_section(r, b, shapes); break;
      case BLEND_MODE: blend_mode_section(r, b); break;
      case TAPER: taper_section(C, r, b); break;
      case FADE: fade_section(C, r, b); break;
      case WET: mixing_section(r, b); break;
      case WATER: water_section(r, b); break;
      case BLENDING: blending_section(r, b, w.layer); break;
      case TIP: tip_section(C, r, b, sb, w.layer, shapes); break;
      case SHAPE_DYNAMICS: shape_dynamics_section(r, sb); break;
      case SCATTERING: scattering_section(C, r, b, sb, w.layer == 0); break;
      case COLOR_DYNAMICS: color_section(r, b, sb); break;
      case GRAIN: grain_section(r, sb); break;
      case ANIMATION: animation_section(r, b); break;
      case ABOUT: about_section(C, b); break;
      default: break;
    }
    ImGui::EndDisabled();
    g_levels_on = false;
    g_row_brushes[0] = g_row_brushes[1] = nullptr;
    g_whole_brush = nullptr;
    g_heading_waits = false;
    g_rows_drawn_hidden = g_rows_hidden;
    g_rows_drawn = g_rows_drawing;
    if (g_rows_hidden > 0 && find.empty()) {
      /* What Advanced hides here, and a link that turns it on. */
      ImGui::Spacing();
      ImGui::TextDisabled("%d more with", g_rows_hidden);
      ImGui::SameLine(0.0f, 4.0f);
      ImGui::PushStyleColor(ImGuiCol_Text, ui_col(UiColor::AccentText));
      ImGui::TextUnformatted("Advanced");
      ImGui::PopStyleColor();
      if (ImGui::IsItemHovered()) {
        ImGui::SetMouseCursor(ImGuiMouseCursor_Hand);
        ImGui::SetTooltip("Turn Advanced on: every setting");
      }
      if (ImGui::IsItemClicked()) {
        preferences().brush_settings_advanced = true;
        preferences_save();
      }
    }
    ui_subpanels_open(false);
    if (!find.empty() && section_matches(section, find, !b.dual.tip.empty()) == 0) {
      ImGui::Spacing();
      ImGui::TextDisabled("No matching settings in any section.");
    }
  }
  ImGui::EndChild();
  ImGui::PopStyleVar();
  ImGui::EndGroup();
  /* The scratch pad along the bottom, or the line animated. */
  ImGui::Spacing();
  if (animated) {
    anim_preview(b, ImGui::GetCursorScreenPos(), ImGui::GetContentRegionAvail().x);
  }
  else {
    scratch_pad(C, b, style, ImGui::GetCursorScreenPos(), ImVec2(ImGui::GetContentRegionAvail().x, preview_h));
  }
}

/* ------------------------------------------------------------------------------------------------
 * Editing a saved brush. */

/* What of its brush the Fill Pen doesn't use, said quietly. */
static void fill_pen_note(const ToolSettings &ts)
{
  if (tool_brush_is_fill(ts)) {
    ImGui::TextDisabled("The Fill Pen paints flat colour: only a brush's size, taper and nib count");
  }
}

static DrawnWith drawn_with(const ToolSettings &ts)
{
  DrawnWith d;
  d.brush = ts.style.brush;
  d.fill_brush = ts.fill_brush;
  d.fill_library = ts.fill_brush_library;
  d.line_width = ts.style.line_width;
  d.opacity = ts.style.line.a;
  d.library = ts.brush_preset_library;
  d.mode = ts.draw_mode;
  d.pen = ts.draw_preset;
  if (const auto it = ts.draw_kind_preset.find(int(DrawMode::Freehand)); it != ts.draw_kind_preset.end()) {
    d.freehand_pen = it->second;
  }
  return d;
}

static void drawn_with_put(ToolSettings &ts, const DrawnWith &d)
{
  ts.style.brush = d.brush;
  ts.fill_brush = d.fill_brush;
  ts.fill_brush_library = d.fill_library;
  ts.style.line_width = d.line_width;
  ts.style.line.a = d.opacity;
  ts.brush_preset_library = d.library;
  if (d.freehand_pen) {
    ts.draw_kind_preset[int(DrawMode::Freehand)] = *d.freehand_pen;
  }
  else {
    ts.draw_kind_preset.erase(int(DrawMode::Freehand));
  }
  /* Another kind of pen may have been picked since. */
  if (ts.draw_mode == d.mode) {
    ts.draw_preset = d.pen;
  }
  else if (ts.draw_mode == DrawMode::Freehand && d.freehand_pen) {
    ts.draw_preset = *d.freehand_pen;
  }
  draw_brush_sync(ts);
}

static const BrushPreset *edit_preset(Context &C)
{
  return g_edit.library ? library_brush_preset_find(g_edit.from) : document_brush_preset_find(*C.document, g_edit.from);
}

/* The name typed, without the spaces round it. */
static std::string edit_name()
{
  const std::string &n = g_edit.name;
  const size_t a = n.find_first_not_of(" \t"), b = n.find_last_not_of(" \t");
  return a == std::string::npos ? std::string() : n.substr(a, b - a + 1);
}

/* The settings that are the brush's: Stay Inside Line Art is the tool's. */
static BrushSettings edit_settings(BrushSettings b)
{
  b.stay_inside_line_art = false;
  return brush_settings_unnamed(b);
}

static bool edit_changed()
{
  return edit_name() != g_edit.from || edit_settings(g_edit.brush) != edit_settings(g_edit.start);
}

/* Why it can't be saved as it is, "" when it can. */
static std::string edit_problem(Context &C)
{
  const std::string name = edit_name();
  if (g_edit.library && !asset_library_ready()) {
    return "Set up an asset library first: Edit > Preferences";
  }
  if (name.empty()) {
    return "The brush needs a name";
  }
  if (name != g_edit.from &&
      (g_edit.library ? library_brush_preset_find(name) : document_brush_preset_find(*C.document, name)))
  {
    return "Another brush has this name";
  }
  return {};
}

static void edit_start(Context &C, const std::string &name, bool library)
{
  WindowState &w = g_window;
  ToolSettings &ts = C.wm->tool_settings;
  g_wanted = {};
  hover_restore(C);
  draw_brush_sync(ts);
  BrushEdit e;
  e.before = drawn_with(ts);
  e.all_changes = ts.draw_changes;
  if (const auto it = ts.draw_changes.find(name); it != ts.draw_changes.end()) {
    e.pen_changes = it->second;
  }
  e.window_open = w.open;
  e.target = w.target;
  e.tab = w.tab;
  /* As saved, whatever was changed on it since it was picked. */
  if (operator_call(C, "brush.preset_load", {{"preset", name}, {"library", library ? "1" : "0"}, {"target", "TOOL"}}) !=
      OpStatus::Finished)
  {
    return;
  }
  draw_brush_sync(ts);
  e.on = true;
  e.from = e.name = name;
  e.library = library;
  e.opened = documents_opened();
  e.start = e.brush = tool_brush(ts);
  e.on_fill = tool_brush_is_fill(ts);
  g_edit = std::move(e);
  if (const BrushPreset *preset = edit_preset(C)) {
    g_edit.group = preset->group.empty() ? std::string(BRUSH_PROJECT_GROUP_DEFAULT) : preset->group;
    g_edit.builtin = preset->builtin;
  }
  ts.brush_editing = name;
  w.target = BrushTarget::Tool;
  w.layer = 0;
  w.find.clear();
  w.section_before_find = -1;
  w.open = w.raise = true;
}

void brush_edit_open(Context &C, const std::string &name, bool library)
{
  if (!g_edit.on) {
    edit_start(C, name, library);
    return;
  }
  g_window.raise = true;
  if (g_edit.from != name || g_edit.library != library) {
    g_edit.leave = true;
    g_edit.next = [=](Context &context) { edit_start(context, name, library); };
  }
}

bool brush_edit_on(std::string *r_name, bool *r_changed)
{
  if (r_name) {
    *r_name = g_edit.on ? g_edit.from : std::string();
  }
  if (r_changed) {
    *r_changed = g_edit.on && edit_changed();
  }
  return g_edit.on;
}

/* Ends the edit, saved into the brush or dropped with what was drawn with before put back. A save that fails (said in the
 * reports) keeps it open. */
static void edit_finish(Context &C, bool save)
{
  WindowState &w = g_window;
  ToolSettings &ts = C.wm->tool_settings;
  const std::string name = edit_name(), from = g_edit.from;
  if (save) {
    const DrawnWith now = drawn_with(ts);
    if (!g_edit.on_tool) {
      tool_brush(ts) = g_edit.brush;
    }
    const OpStatus status = operator_call(
        C, "brush.preset_edit", {{"preset", from}, {"library", g_edit.library ? "1" : "0"}, {"name", name}});
    if (!g_edit.on_tool) {
      drawn_with_put(ts, now);
    }
    if (status != OpStatus::Finished) {
      g_edit.leave = g_edit.asking = false;
      g_edit.next = {};
      return;
    }
    brushes_tab_reveal(C, name, g_edit.library);
  }
  else {
    if (g_edit.on_tool) {
      drawn_with_put(ts, g_edit.before);
    }
    else {
      /* Another pen or brush is drawn with now, and stays; the pen left with the edited brush has its own back. */
      const DrawnWith &before = g_edit.before;
      if (ts.style.brush.preset == from && ts.brush_preset_library == g_edit.library) {
        ts.style.brush = before.brush;
        ts.brush_preset_library = before.library;
        ts.style.line_width = before.line_width;
        ts.style.line.a = before.opacity;
      }
      if (ts.fill_brush.preset == from && ts.fill_brush_library == g_edit.library) {
        ts.fill_brush = before.fill_brush;
        ts.fill_brush_library = before.fill_library;
      }
      for (auto &[pen, change] : ts.draw_changes) {
        if (change.brush.preset != from || change.library != g_edit.library) {
          continue;
        }
        if (pen == before.pen) {
          const bool fill = before.mode == DrawMode::FillPen;
          change.brush = fill ? before.fill_brush : before.brush;
          change.library = fill ? before.fill_library : before.library;
        }
        else if (const auto was = g_edit.all_changes.find(pen); was != g_edit.all_changes.end()) {
          change.brush = was->second.brush;
          change.library = was->second.library;
        }
      }
    }
    if (g_edit.pen_changes) {
      ts.draw_changes[from] = *g_edit.pen_changes;
    }
    else {
      ts.draw_changes.erase(from);
    }
  }
  const std::function<void(Context &)> next = std::move(g_edit.next);
  ts.brush_editing.clear();
  w.open = g_edit.window_open;
  w.target = g_edit.target;
  w.tab_request = g_edit.tab;
  g_edit = BrushEdit();
  if (next) {
    next(C);
  }
}

/* Before the window is drawn: the edit takes what the Draw tool's header changed on the brush, and ends if the brush is
 * gone (deleted, undone, another file opened) or it was asked to with nothing changed. */
static void edit_update(Context &C)
{
  ToolSettings &ts = C.wm->tool_settings;
  if (!edit_preset(C) || (!g_edit.library && g_edit.opened != documents_opened())) {
    report(ReportType::Info, "The brush being edited, " + g_edit.from + ", is gone");
    g_edit.next = {};
    edit_finish(C, false);
    return;
  }
  if (tool_brush(ts).preset != g_edit.from || tool_brush_library(ts) != g_edit.library) {
    g_edit.on_tool = false;
  }
  else if (g_edit.on_tool && g_edit.on_fill == tool_brush_is_fill(ts)) {
    draw_brush_sync(ts);
    g_edit.brush = tool_brush(ts);
  }
  else {
    /* Picked again: as it is edited, not as it is saved. */
    tool_brush(ts) = g_edit.brush;
    g_edit.on_tool = true;
    g_edit.on_fill = tool_brush_is_fill(ts);
    draw_brush_sync(ts);
  }
  if (g_edit.leave) {
    g_edit.leave = false;
    if (edit_changed()) {
      g_edit.asking = true;
    }
    else {
      edit_finish(C, false);
    }
  }
}

enum class EditEnd { None, Save, Cancel };

/* Under the settings: what saving does, or why it can't be, then Save and Cancel. */
static EditEnd edit_footer(Context &C)
{
  EditEnd end = EditEnd::None;
  const std::string problem = edit_problem(C);
  const float button_w = ui_space(80.0f), gap = ui_space(UI_JOIN_GAP) * 2.0f;
  const float x = ImGui::GetCursorPosX() + ImGui::GetContentRegionAvail().x - button_w * 2.0f - gap;
  ImGui::AlignTextToFramePadding();
  if (!problem.empty()) {
    ImGui::TextColored(ImGui::ColorConvertU32ToFloat4(ui_col(UiColor::MeaningWarningText)), "%s", problem.c_str());
  }
  else {
    ImGui::TextDisabled("%s", !g_edit.library  ? "Saving changes this brush in this project"
                              : g_edit.builtin ? "Saving makes your own version, used in every project"
                                               : "Saving changes this brush in every project");
  }
  ImGui::SameLine(x);
  ImGui::BeginDisabled(!problem.empty() || !edit_changed());
  ImGui::PushStyleColor(ImGuiCol_Button, ui_col(UiColor::AccentButtonsFill));
  ImGui::PushStyleColor(ImGuiCol_ButtonHovered, ui_col(UiColor::AccentFillHover));
  ImGui::PushStyleColor(ImGuiCol_Text, ui_col(UiColor::AccentButtonsOn));
  if (ui_button("Save", button_w)) {
    end = EditEnd::Save;
  }
  ImGui::PopStyleColor(3);
  ImGui::EndDisabled();
  brush_place_add("save", ImGui::GetItemRectMin(), ImGui::GetItemRectMax());
  tooltip(g_edit.library ? "Save the changes to this brush. Lines already drawn keep their look. Can't be undone"
                         : "Save the changes to this brush. Lines already drawn keep their look");
  ImGui::SameLine(0.0f, gap);
  if (ui_button("Cancel", button_w)) {
    end = EditEnd::Cancel;
  }
  brush_place_add("cancel", ImGui::GetItemRectMin(), ImGui::GetItemRectMax());
  tooltip("Drop the changes and go back to the brush you had before");
  return end;
}

/* Closed with changes on it: whether to keep them. */
static EditEnd edit_ask(Context &C)
{
  static constexpr const char *ASK = "Save Brush###brush_edit_ask";
  EditEnd end = EditEnd::None;
  if (g_edit.asking && !ImGui::IsPopupOpen(ASK)) {
    ImGui::OpenPopup(ASK);
  }
  ImGui::SetNextWindowPos(ImGui::GetWindowPos() + ImGui::GetWindowSize() * 0.5f, ImGuiCond_Appearing, ImVec2(0.5f, 0.5f));
  if (ImGui::BeginPopupModal(ASK, nullptr, ImGuiWindowFlags_AlwaysAutoResize | ImGuiWindowFlags_NoSavedSettings)) {
    ImGui::Text("Save changes to %s?", g_edit.from.c_str());
    ImGui::Spacing();
    const float w = ui_space(92.0f);
    ImGui::BeginDisabled(!edit_problem(C).empty());
    if (ui_button("Save", w)) {
      end = EditEnd::Save;
    }
    ImGui::EndDisabled();
    brush_place_add("ask:Save", ImGui::GetItemRectMin(), ImGui::GetItemRectMax());
    ImGui::SameLine();
    if (ui_button("Don't Save", w)) {
      end = EditEnd::Cancel;
    }
    brush_place_add("ask:Don't Save", ImGui::GetItemRectMin(), ImGui::GetItemRectMax());
    ImGui::SameLine();
    const bool stay = ui_button("Cancel", w) || ImGui::IsKeyPressed(ImGuiKey_Escape);
    brush_place_add("ask:Cancel", ImGui::GetItemRectMin(), ImGui::GetItemRectMax());
    if (stay) {
      g_edit.next = {};
    }
    if (stay || end != EditEnd::None) {
      g_edit.asking = false;
      ImGui::CloseCurrentPopup();
    }
    ImGui::EndPopup();
  }
  return end;
}

void brush_window_rescaled(float ratio)
{
  for (ImVec2 &size : g_window.tab_size) {
    size = ImVec2(std::floor(size.x * ratio), std::floor(size.y * ratio));
  }
}

/* The picked shapes' brushes before the change going on, each its own: given up with Esc or a right click (or the picker's
 * Original), every one goes back to it (the field knows only the active one's, and that only as it shows it). */
struct ShapeBrushRest {
  uint64_t layer = 0, shape = 0;
  BrushSettings brush;
};
static std::vector<ShapeBrushRest> g_shapes_rest;

static void shapes_rest_take(Context &C)
{
  for (const Layer *layer : editable_layers(C)) {
    const std::vector<bool> selected = drawing_selected_shapes(layer->drawing);
    for (size_t s = 0; s < selected.size(); s++) {
      if (selected[s]) {
        const Shape &shape = layer->drawing.shapes[s];
        g_shapes_rest.push_back({layer->id, shape.id, shape.style.brush});
      }
    }
  }
}

static Shape *shape_rest_find(Document &doc, const ShapeBrushRest &rest)
{
  Layer *layer = layer_find(doc, rest.layer);
  const int i = layer ? drawing_shape_index(layer->drawing, rest.shape) : -1;
  return i >= 0 ? &layer->drawing.shapes[size_t(i)] : nullptr;
}

/* Whether the change going on is given up this frame. */
static bool shapes_edit_given_up(Document &doc, const Shape &shown, const Edit &r, const BrushSettings &brush)
{
  if (!r.changed && !r.done) {
    return false;
  }
  if (!color_picker_is_open()) {
    return ImGui::IsKeyPressed(ImGuiKey_Escape) || ImGui::IsMouseClicked(ImGuiMouseButton_Right);
  }
  /* (Esc in a picker that stays open is a field's in it: only the colour it opened with, picked again, gives it up.) */
  return std::any_of(g_shapes_rest.begin(), g_shapes_rest.end(), [&](const ShapeBrushRest &rest) {
    return shape_rest_find(doc, rest) == &shown && rest.brush == brush;
  });
}

/* The window's change to the picked shapes' brushes (`shown` the one it shows), from `before` to `brush`. */
static void shapes_brush_edit(Context &C, const Shape &shown, const Edit &r, const BrushSettings &before,
                              const BrushSettings &brush)
{
  Document &doc = *C.document;
  /* Nothing held any more, or a picker going on from a colour something else set (undo): what they have now is their own. */
  if ((!r.changed && !r.done && ImGui::GetActiveID() == 0 && !color_picker_is_open()) || color_picker_began_again()) {
    g_shapes_rest.clear();
  }
  if (!g_shapes_rest.empty() && shapes_edit_given_up(doc, shown, r, brush)) {
    for (const ShapeBrushRest &rest : g_shapes_rest) {
      if (Shape *shape = shape_rest_find(doc, rest)) {
        shape->style.brush = rest.brush;
      }
    }
  }
  else if (r.changed) {
    if (g_shapes_rest.empty()) {
      shapes_rest_take(C);
    }
    shapes_change_brush(C, before, brush, true);
  }
  if (r.done) {
    g_shapes_rest.clear();
    C.undo->push("Brush", doc);
  }
}

void brush_window_draw(Context &C)
{
  WindowState &w = g_window;
  if (g_edit.on) {
    edit_update(C);
  }
  const bool editing = g_edit.on;
  if (!w.open) {
    return;
  }
  const ImGuiViewport *main = ImGui::GetMainViewport();
  /* Each tab has the window at a size of its own: Brushes no bigger than the brush panel it is. */
  if (w.sized_tab < 0) {
    w.tab_size[0] = ImVec2(std::min(ui_space(680.0f), main->WorkSize.x), std::min(ui_space(645.0f), main->WorkSize.y));
    w.tab_size[1] = panel_room(6.5f) + ImVec2(0.0f, ImGui::GetFrameHeightWithSpacing() * 2.0f + ImGui::GetTextLineHeight() * 2.0f);
  }
  const int tab = editing ? 0 : w.tab_request >= 0 ? w.tab_request : w.tab;
  const bool grown_wanted = g_anim_footer_wanted;
  g_anim_footer_wanted = false;
  ui_window_first_place(w.tab_size[tab]);
  if (tab != w.sized_tab) {
    if (w.sized_tab >= 0) {
      w.tab_size[w.sized_tab] = g_brush_window_size;
      if (g_anim_footer_grown) {
        w.tab_size[0].y -= g_anim_footer_taller;
        g_anim_footer_grown = false;
        g_anim_footer_up = 0.0f;
      }
      /* Its corner stays, so the tabs stay under the pointer, unless it would grow past the screen's edge. */
      const ImVec2 most = main->WorkPos + main->WorkSize - w.tab_size[tab];
      const ImVec2 at = g_brush_window_pos;
      if (at.x > most.x || at.y > most.y) {
        ImGui::SetNextWindowPos(ImVec2(std::max(main->WorkPos.x, std::min(at.x, most.x)),
                                       std::max(main->WorkPos.y, std::min(at.y, most.y))));
      }
    }
    ImGui::SetNextWindowSize(ImMin(w.tab_size[tab], main->WorkSize));
    w.sized_tab = tab;
  }
  else if (tab == 0 && grown_wanted != g_anim_footer_grown && g_brush_window_size.y > 0.0f) {
    /* Taller while the Animation section's preview shows (last frame's), back as it was once it goes: as far as the app's
     * window has room, moved up where it would go past the bottom (its buttons are there). */
    ImVec2 at = g_brush_window_pos;
    if (grown_wanted) {
      const float bottom = main->WorkPos.y + main->WorkSize.y;
      const float room = std::max(main->WorkSize.y - g_brush_window_size.y, 0.0f);
      g_anim_footer_taller = std::round(std::min(anim_preview_height() - SCRATCH_PAD_H, room));
      g_anim_footer_up = std::clamp(at.y + g_brush_window_size.y + g_anim_footer_taller - bottom, 0.0f, std::max(at.y - main->WorkPos.y, 0.0f));
      at.y = std::floor(at.y - g_anim_footer_up);
      g_anim_footer_up = g_brush_window_pos.y - at.y;
      g_anim_footer_top = at.y;
      ImGui::SetNextWindowSize(ImVec2(g_brush_window_size.x, g_brush_window_size.y + g_anim_footer_taller));
    }
    else {
      /* (Moved meanwhile, it stays there.) */
      g_anim_footer_up = std::fabs(at.y - g_anim_footer_top) < 1.0f ? g_anim_footer_up : 0.0f;
      at.y += g_anim_footer_up;
      ImGui::SetNextWindowSize(ImVec2(g_brush_window_size.x, g_brush_window_size.y - g_anim_footer_taller));
    }
    if (g_anim_footer_up > 0.0f) {
      ImGui::SetNextWindowPos(at);
    }
    g_anim_footer_grown = grown_wanted;
  }
  const ImVec2 settings_least(std::min(ui_space(520.0f), main->WorkSize.x), std::min(ui_space(440.0f), main->WorkSize.y));
  ImGui::SetNextWindowSizeConstraints(ImMin(tab == 0 ? settings_least : panel_room(3.0f), main->WorkSize),
                                      ImVec2(FLT_MAX, FLT_MAX));
  if (w.raise) {
    ImGui::SetNextWindowFocus();
    w.raise = false;
  }
  /* (An edit's window closes once it is saved or dropped.) */
  bool keep = true;
  const std::string title = editing ? "Edit Brush: " + g_edit.from + WINDOW_ID : std::string("Brush Settings") + WINDOW_ID;
  if (!ImGui::Begin(title.c_str(), editing ? &keep : &w.open, ImGuiWindowFlags_NoDocking | ImGuiWindowFlags_NoCollapse)) {
    ImGui::End();
    return;
  }
  g_brush_window_size = ImGui::GetWindowSize();
  g_brush_window_pos = ImGui::GetWindowPos();
  brush_place_add("window", g_brush_window_pos, g_brush_window_pos + g_brush_window_size);
  const bool tool = w.target == BrushTarget::Tool;
  ToolSettings &ts = C.wm->tool_settings;
  Shape *shape = tool ? nullptr : shown_shape(C);
  const bool editable = tool || shape;
  const bool apart = editing && !g_edit.on_tool;
  BrushSettings brush = apart ? g_edit.brush : tool ? tool_brush(ts) : shape ? shape->style.brush : BrushSettings{};
  const BrushSettings before = brush;
  Style style = tool ? tool_style(ts) : shape ? shape->style : ts.style;
  if (apart) {
    style.brush = brush;
    style.line_width = brush.draw_size > 0.0f ? brush.draw_size : style.line_width;
  }
  /* While a preset is hovered the brush shows it: the Brushes tab marks the one from before. */
  const BrushSettings current = g_shown.active && g_shown.target == w.target ? g_shown.original : brush;

  if (editing) {
    ImGui::AlignTextToFramePadding();
    ImGui::TextUnformatted("Name");
    ImGui::SameLine();
    ImGui::SetNextItemWidth(ui_space(230.0f));
    ui_input_text("##edit_name", &g_edit.name);
    brush_place_add("name", ImGui::GetItemRectMin(), ImGui::GetItemRectMax());
    ImGui::SameLine();
    ImGui::TextDisabled("%s / %s", g_edit.library ? "Library" : "Project", g_edit.group.c_str());
    ImGui::Spacing();
    Edit r;
    w.tab = 0;
    settings_tab(C, r, brush, style, ImGui::GetFrameHeightWithSpacing());
    EditEnd end = edit_footer(C);
    if (const EditEnd asked = edit_ask(C); asked != EditEnd::None) {
      end = asked;
    }
    ImGui::End();
    if (r.changed) {
      brush_settings_apply_changes(before, brush, apart ? g_edit.brush : tool_brush(ts));
      if (!apart) {
        draw_brush_sync(ts);
        g_edit.brush = tool_brush(ts);
      }
    }
    if (end != EditEnd::None) {
      edit_finish(C, end == EditEnd::Save);
    }
    else if (!keep) {
      g_edit.leave = true;
    }
    return;
  }

  /* What it edits, and the brush's name. */
  int selected = 0;
  if (!tool) {
    for (const Layer *layer : editable_layers(C)) {
      for (const bool s : drawing_selected_shapes(layer->drawing)) {
        selected += s ? 1 : 0;
      }
    }
  }
  {
    std::string what = tool ? std::string(tool_brush_is_fill(ts) ? "The Fill Pen's brush" : "The Draw tool's brush (new strokes)")
                            : selected == 0 ? std::string("No shape selected")
                            : selected == 1 ? std::string("1 selected shape")
                                            : std::to_string(selected) + " selected shapes";
    ImGui::TextUnformatted(editable ? brush_shown_name(*C.document, current).c_str() : "");
    ImGui::SameLine();
    ImGui::TextDisabled("%s", what.c_str());
    if (!tool && selected > 1 && ImGui::IsItemHovered(ImGuiHoveredFlags_DelayNormal)) {
      ImGui::SetTooltip("Showing the active shape's brush; changes go to every selected shape");
    }
  }
  if (tool) {
    fill_pen_note(ts);
  }
  ImGui::Spacing();

  Edit r;
  ImGui::BeginDisabled(!editable);
  if (ImGui::BeginTabBar("##brush_tabs")) {
    const ImGuiTabItemFlags settings_flags = w.tab_request == 0 ? ImGuiTabItemFlags_SetSelected : 0;
    const ImGuiTabItemFlags brushes_flags = w.tab_request == 1 ? ImGuiTabItemFlags_SetSelected : 0;
    w.tab_request = -1;
    const bool settings_shown = ImGui::BeginTabItem("Brush Settings", nullptr, settings_flags);
    brush_place_add("tab:Brush Settings", ImGui::GetItemRectMin(), ImGui::GetItemRectMax());
    if (settings_shown) {
      w.tab = 0;
      settings_tab(C, r, brush, style, 0.0f);
      ImGui::EndTabItem();
    }
    const bool brushes_shown = ImGui::BeginTabItem("Brushes", nullptr, brushes_flags);
    brush_place_add("tab:Brushes", ImGui::GetItemRectMin(), ImGui::GetItemRectMax());
    if (brushes_shown) {
      w.tab = 1;
      brushes_tab(C, current, style, w.target);
      ImGui::EndTabItem();
    }
    ImGui::EndTabBar();
  }
  ImGui::EndDisabled();
  new_category_popup(C);
  if (!editable) {
    const char *text = "Select a shape to edit its brush";
    const ImVec2 at = ImGui::GetWindowPos() + ImGui::GetWindowSize() * 0.5f - ImGui::CalcTextSize(text) * 0.5f;
    ImGui::GetWindowDrawList()->AddText(at, ui_col(UiColor::Text), text);
  }
  ImGui::End();

  if (!tool && shape) {
    shapes_brush_edit(C, *shape, r, before, brush);
  }
  else if (tool && r.changed) {
    brush_settings_apply_changes(before, brush, tool_brush(ts));
  }
}

/* ------------------------------------------------------------------------------------------------
 * The Material panel's row. */

static BrushRowPlace g_brush_row_place;

BrushRowPlace brush_row_place()
{
  return g_brush_row_place;
}

bool brush_row(Context &C, const BrushSettings &brush, const Style &style, const char *revert_tip)
{
  const float revert_w = revert_tip ? ui_revert_button_space() : 0.0f;
  const float preview_h = std::round(ImGui::GetFrameHeight() * 1.45f), gap = ui_space(UI_JOIN_GAP);
  ui_row_label_quiet("Brush", preview_h);
  /* The preview: the brush's name, then its stroke; clicking it opens the presets (the window's Brushes tab). */
  const ImVec2 pa = ImGui::GetCursorScreenPos();
  const ImVec2 size(std::max(ImGui::GetContentRegionAvail().x - revert_w, 60.0f), preview_h);
  /* Brush Settings' button (three sliders) inside it on the right, the preview's click everywhere left of it. */
  const float s = ImGui::GetFrameHeight();
  const ImVec2 b0(pa.x + size.x - s - 3.0f, pa.y + std::round((preview_h - s) * 0.5f));
  if (ImGui::InvisibleButton("##brush_preview", ImVec2(b0.x - pa.x - 1.0f, size.y))) {
    g_window.tab_request = 1;
    brush_window_open(BrushTarget::Shapes);
  }
  bool hot = ImGui::IsItemHovered();
  /* E over it: the brush eyedropper its button used to start. */
  bool e_key = ui_eyedropper_key();
  g_brush_row_place = {pa, pa + size, true};
  const bool missing = !brush.name.empty() && !brush_find(brush.name);
  tooltip(missing ? "This brush's shape isn't in the asset library, so lines draw plain. E: eyedropper"
                  : "Click for the brush presets. E: brush eyedropper");
  ImDrawList *dl = ImGui::GetWindowDrawList();
  const ImU32 back = ui_col(UiColor::BrushSettingsPreviewBack);
  const float rounding = ImGui::GetStyle().FrameRounding;
  const ImDrawFlags corners = revert_tip ? ImDrawFlags_RoundCornersLeft : ImDrawFlags_RoundCornersAll;
  dl->AddRectFilled(pa, pa + size, back, rounding, corners);
  const std::string name = brush_shown_name(*C.document, brush) + (missing ? "  (shape missing)" : "");
  const float name_x = 6.0f, text_h = ImGui::GetTextLineHeight();
  dl->AddText(pa + ImVec2(name_x, std::round((preview_h - text_h) * 0.5f)),
              missing ? MISSING_TEXT : ui_contrast_text(back, ui_col(UiColor::BrushSettingsCardName)), name.c_str());
  /* The stroke between the name and the button. */
  const float stroke_x0 = pa.x + name_x + std::min(ImGui::CalcTextSize(name.c_str()).x, size.x * 0.4f) + 10.0f;
  if (b0.x - 4.0f - stroke_x0 > 12.0f) {
    preview_draw(dl, "panel:shapes", brush, preview_style(style), ImVec2(stroke_x0, pa.y + 2.0f),
                 ImVec2(b0.x - 4.0f, pa.y + preview_h - 2.0f), rgb_of(back));
  }
  const ImVec2 after = ImGui::GetCursorScreenPos();
  ImGui::SetCursorScreenPos(ImVec2(b0.x - 1.0f, pa.y));
  const bool settings_clicked = ImGui::InvisibleButton("##brush_settings", ImVec2(pa.x + size.x - b0.x + 1.0f, size.y));
  const bool settings_hot = ImGui::IsItemHovered() &&
                            ImRect(b0, b0 + ImVec2(s, s)).Contains(ImGui::GetIO().MousePos);
  hot = hot || ImGui::IsItemHovered();
  e_key = e_key || ui_eyedropper_key();
  tooltip("Brush Settings: tip, dynamics and presets. E: brush eyedropper");
  if (settings_clicked) {
    g_window.tab_request = settings_hot ? 0 : 1;
    brush_window_open(BrushTarget::Shapes);
  }
  if (e_key) {
    ui_style_eyedropper_start("BRUSH", "brush");
  }
  const bool picking = ui_shape_eyedropper_active("BRUSH");
  if (hot || picking) {
    /* Thickness before the corners (ImGui 1.92.8 swapped them): a five-argument call reads the corners as a
     * thickness of 160 pixels, a grey box over the rows above. */
    dl->AddRect(pa, pa + size, picking ? ImGui::GetColorU32(ImGuiCol_ButtonActive) : ui_col(UiColor::BrushSettingsCardEdge),
                rounding, 1.0f, corners);
  }
  dl->AddRectFilled(b0, b0 + ImVec2(s, s),
                    settings_hot ? ui_col(UiColor::BrushSettingsCardButtonHot) : ui_col(UiColor::BrushSettingsCardButton),
                    rounding);
  brush_preset_icon(dl, b0, b0 + ImVec2(s, s),
                    ui_contrast_text(ui_col(settings_hot ? UiColor::BrushSettingsCardButtonHot : UiColor::BrushSettingsCardButton),
                                     ImGui::GetColorU32(ImGuiCol_Text)));
  bool revert = false;
  if (revert_tip) {
    ImGui::SetCursorScreenPos(ImVec2(pa.x + size.x + gap, pa.y));
    ui_join_next(ImDrawFlags_RoundCornersRight);
    revert = ui_revert_button("##revert_brush", revert_tip);
  }
  /* Back below the row (an item there, as ImGui wants after moving the cursor). */
  ImGui::SetCursorScreenPos(after);
  ImGui::Dummy(ImVec2(0.0f, 0.0f));
  return revert;
}


/* ------------------------------------------------------------------------------------------------
 * The Draw tool's brush button: a preview of its line brush, and the brush panel of the brushes to draw with. */

void brush_button_preview(ImDrawList *dl, const Document &doc, const BrushSettings &brush, const Style &style, ImVec2 a,
                          ImVec2 b, unsigned int under)
{
  (void)doc;
  preview_draw(dl, "tool_button", brush, preview_style(style), a, b, rgb_of(under), 1.0f, true);
}

/* The brush panel, a brush library: a search over every brush on top, the groups down the left (Recent, then
 * the project's and the library's, each section with New group) and the picked group's brushes down the right, each its
 * name over its stroke. */

namespace {

/* The left column's three sections: Recent, the project's groups and the library's. */
enum class PanelSection { Recent, Project, Library };

struct PanelGroup {
  PanelSection section = PanelSection::Recent;
  std::string name;
  bool operator==(const PanelGroup &) const = default;
};

struct PanelState {
  /* The group shown. */
  PanelGroup group;
  std::string search;
  /* The library's categories, read as the panel opens (a folder listing: not every frame). */
  std::vector<std::string> categories;
  /* A library preset waiting for Delete's yes. */
  std::string delete_name;
  /* New group's name as typed, and the section it goes in. */
  std::string new_group;
  PanelSection new_group_in = PanelSection::Project;
  /* Bring the picked row into view on the next frame. */
  bool reveal = false;
  /* What its brushes are for: the Draw tool's popover, or the Brush Settings window's Brushes tab, on the Draw tool's
   * brush or the selected shapes'. */
  BrushTarget target = BrushTarget::Tool;
  bool window = false;
  /* When it was last drawn, and its groups last read. */
  int frame = -10;
  double read_at = 0.0;
  /* What a row's menu picked, run once the panel is drawn: a command can replace the very list the rows are read from. */
  std::string later;
  OpArgs later_args;
};

PanelState g_panel, g_window_panel;

}  // namespace

/* One row: the name, a note on the right (its group while searching), and the stroke under them. Picked rows are
 * blue. True when clicked; the row is the last item, for a context menu. */
static bool panel_row(PanelState &s, const std::string &key, const std::string &name, const std::string &note,
                      const BrushSettings &brush, const Style &style, float width, bool picked, float alpha = 1.0f)
{
  const float h = ImGui::GetFrameHeight();
  const ImVec2 size(width, std::floor(h * 2.6f));
  const ImVec2 a = ImGui::GetCursorScreenPos();
  const bool clicked = ImGui::InvisibleButton(key.c_str(), size);
  const bool hovered = ImGui::IsItemHovered();
  ImDrawList *dl = ImGui::GetWindowDrawList();
  dl->AddRectFilled(a, a + size, picked ? CARD_PICKED : CARD_BG, 4.0f);
  if (hovered && !picked) {
    dl->AddRect(a, a + size, ui_col(UiColor::BrushSettingsCardHoverEdge), 4.0f);
  }
  const float pad = 6.0f, text_h = ImGui::GetTextLineHeight();
  const ImVec2 text_at = a + ImVec2(pad + 2.0f, 4.0f);
  const float note_w = note.empty() ? 0.0f : ImGui::CalcTextSize(note.c_str()).x;
  if (!note.empty()) {
    dl->AddText(ImVec2(a.x + size.x - pad - note_w, text_at.y), ui_col(UiColor::TextMissing), note.c_str());
  }
  dl->PushClipRect(text_at, ImVec2(a.x + size.x - pad - note_w - (note.empty() ? 0.0f : 8.0f), a.y + size.y), true);
  dl->AddText(text_at, ui_col(UiColor::BrushSettingsCardText, int(255 * alpha)), name.c_str());
  dl->PopClipRect();
  if (ImGui::IsItemVisible()) {
    /* In Brush Preview, whatever colour is being drawn with: a sample of the brush. */
    const ImVec2 pa = a + ImVec2(pad, text_h + 6.0f), pb = a + size - ImVec2(pad, 3.0f);
    preview_draw(dl, (s.window ? "window:" : "panel:") + key, brush, preview_style(style), pa, pb, rgb_of(picked ? CARD_PICKED : CARD_BG), alpha,
                 true);
  }
  if (s.window) {
    brush_place_add("brush:" + name, a, a + size);
  }
  if (picked && s.reveal) {
    ImGui::SetScrollHereY(0.5f);
    s.reveal = false;
  }
  return clicked;
}

/* A grey note across the list, wrapped to its width. */
static void panel_note(const char *text)
{
  ImGui::PushStyleColor(ImGuiCol_Text, ImGui::GetStyleColorVec4(ImGuiCol_TextDisabled));
  ImGui::TextWrapped("%s", text);
  ImGui::PopStyleColor();
}

static std::string library_arg(bool library)
{
  return library ? "1" : "0";
}

static std::string panel_project_group(const BrushPreset &p);

/* In the window, the brush under the pointer shows on what the window edits until the pointer leaves it. */
static void panel_hover(const PanelState &s, const std::string &key, const BrushPreset &preset, const BrushSettings &current)
{
  if (s.window) {
    g_wanted.set = true;
    g_wanted.target = s.target;
    g_wanted.key = key;
    g_wanted.preset = preset;
    g_wanted.original = current;
  }
}

/* What the pointer showed goes back first, so an edit starts from the brush before it. */
static void panel_hover_end(Context &C, const PanelState &s)
{
  if (s.window) {
    g_wanted = {};
    hover_restore(C);
  }
}

/* A preset's row and its right-click menu. `r_close`: Edit opened the Brush Settings window, so the panel goes. */
static void panel_preset_row(Context &C, PanelState &s, const BrushSettings &current, const Style &style,
                             const BrushPreset &preset, bool library, const BrushPreset *active, const std::string &note,
                             float width, bool *r_close, bool movable = false)
{
  const std::string target = target_arg(s.target);
  const bool missing = !preset.settings.name.empty() && !brush_find(preset.settings.name);
  const std::string key = std::string(library ? "lib:" : "file:") + preset.group + "/" + preset.name;
  const bool picked = &preset == active;
  const auto later = [&](const char *idname, OpArgs args) {
    s.later = idname;
    s.later_args = std::move(args);
  };
  const bool clicked = panel_row(s, key, preset.name, note, preset_applied(preset, current), style, width, picked,
                                 missing ? 0.45f : 1.0f);
  /* Dragged, the row goes to another place in its group (ui_reorder); a click that ends a drag picks nothing. */
  if (movable) {
    ui_reorder_grip(preset.name);
  }
  if (clicked && !ui_reorder_busy()) {
    later("brush.preset_load", {{"preset", preset.name}, {"library", library_arg(library)}, {"target", target}});
  }
  else if (ImGui::IsItemHovered() && !ui_reorder_busy()) {
    panel_hover(s, key, preset, current);
  }
  if (ImGui::IsItemHovered(ImGuiHoveredFlags_DelayNormal) && !ui_reorder_busy()) {
    if (missing) {
      ImGui::SetTooltip("Its shape \"%s\" isn't in the asset library: loading keeps your shape",
                        brush_display_name(preset.settings.name).c_str());
    }
    else {
      std::string credit;
      if (const std::string licence = brush_licence_of(preset); brush_is_theirs(preset.author, licence)) {
        credit = preset.author.empty() ? brush_licence_name(licence)
                                       : "By " + preset.author + (licence.empty() ? "" : ", " + brush_licence_name(licence));
        credit += "\n";
      }
      ImGui::SetTooltip("%s\n%sClick to %s, drag to move it. Right-click for more.", preset.name.c_str(),
                        credit.c_str(), s.target == BrushTarget::Tool ? "draw with it" : "give it to the selected shapes");
    }
  }
  if (ImGui::BeginPopupContextItem("##row_menu")) {
    if (ImGui::MenuItem("Edit")) {
      panel_hover_end(C, s);
      brush_edit_open(C, preset.name, library);
      *r_close = true;
    }
    brush_place_add("menu:Edit", ImGui::GetItemRectMin(), ImGui::GetItemRectMax());
    if (ImGui::IsItemHovered()) {
      ImGui::SetTooltip("Change this brush's own settings, and its name");
    }
    const bool library_missing = library && !asset_library_ready();
    ImGui::BeginDisabled(library_missing);
    if (ImGui::MenuItem("Replace with Current Brush")) {
      later("brush.preset_replace",
            {{"preset", preset.name}, {"library", library_arg(library)}, {"target", target}});
    }
    if (ImGui::IsItemHovered(ImGuiHoveredFlags_AllowWhenDisabled)) {
      ImGui::SetTooltip("%s", library_missing ? "Set up an asset library first (Edit > Preferences)"
                                              : s.target == BrushTarget::Tool
                                                    ? "Write the brush you're drawing with over this one"
                                                    : "Write the selected shape's brush over this one");
    }
    if (ImGui::MenuItem("Duplicate")) {
      later("brush.preset_duplicate", {{"preset", preset.name}, {"library", library_arg(library)}});
    }
    ImGui::EndDisabled();
    ImGui::BeginDisabled(preset.builtin);
    if (ImGui::MenuItem("Export...")) {
      later("brush.export",
            {{"group", library ? preset.group : panel_project_group(preset)},
             {"preset", preset.name},
             {"library", library_arg(library)}});
      *r_close = true;
    }
    ImGui::EndDisabled();
    if (preset.builtin && ImGui::IsItemHovered(ImGuiHoveredFlags_AllowWhenDisabled)) {
      ImGui::SetTooltip("Comes with the app");
    }
    if (s.window && !library) {
      /* In a category: one of the library's, or a new one. */
      ImGui::BeginDisabled(!asset_library_ready());
      if (ImGui::BeginMenu("Save to Library")) {
        for (const std::string &category : s.categories) {
          if (ImGui::MenuItem(category.c_str())) {
            later("brush.preset_save_to_library", {{"preset", preset.name}, {"category", category}});
          }
        }
        ImGui::Separator();
        if (ImGui::MenuItem("New Category...")) {
          g_window.save_preset = preset.name;
          g_window.save_category.clear();
        }
        ImGui::EndMenu();
      }
      ImGui::EndDisabled();
    }
    if (!preset.builtin) {
      ImGui::Separator();
      if (library) {
        if (ImGui::MenuItem("Delete...")) {
          s.delete_name = preset.name;
        }
      }
      else if (ImGui::MenuItem("Delete")) {
        later("brush.preset_remove", {{"preset", preset.name}, {"library", "0"}});
      }
    }
    ImGui::EndPopup();
  }
}

/* A file preset's project group (an older one's without, the first). */
static std::string panel_project_group(const BrushPreset &p)
{
  return p.group.empty() ? std::string(BRUSH_PROJECT_GROUP_DEFAULT) : p.group;
}

/* The project's groups as the left column lists them: a project with none has the default one, for Add Brush. */
static std::vector<std::string> panel_project_groups(const Document &doc)
{
  return doc.brush_groups.empty() ? std::vector<std::string>{BRUSH_PROJECT_GROUP_DEFAULT} : doc.brush_groups;
}

/* The group a preset is in, as the left column names it (Recent when there's none). */
static PanelGroup panel_group_of(const Document &doc, const BrushPreset *preset)
{
  if (!preset) {
    return {};
  }
  for (const BrushPreset &p : doc.brush_presets) {
    if (&p == preset) {
      return {PanelSection::Project, panel_project_group(p)};
    }
  }
  return {PanelSection::Library, preset->group};
}

static void panel_categories_read(PanelState &s)
{
  s.categories = library_brush_categories();
}

void brush_panel_groups_changed(const std::string &group)
{
  for (PanelState *s : {&g_panel, &g_window_panel}) {
    panel_categories_read(*s);
    const std::vector<std::string> &names = s->categories;
    if (std::find(names.begin(), names.end(), group) != names.end()) {
      s->group = {PanelSection::Library, group};
    }
    else if (s->group.section == PanelSection::Library &&
             std::find(names.begin(), names.end(), s->group.name) == names.end())
    {
      s->group = {};
    }
  }
}

/* A section's name over its groups, as a subpanel heading. */
static void panel_section_header(const char *name)
{
  ImGui::Dummy(ImVec2(0.0f, 2.0f));
  ImGui::PushStyleColor(ImGuiCol_Text, ImGui::GetStyleColorVec4(ImGuiCol_TextDisabled));
  ImGui::TextUnformatted(name);
  ImGui::PopStyleColor();
}

/* A group's right-click menu: its brushes as a file to share, and a file's brushes into it. */
static void group_menu(Context &C, PanelSection section, const std::string &name, bool *r_close)
{
  if (!ImGui::BeginPopupContextItem("##group_menu")) {
    return;
  }
  const bool library = section == PanelSection::Library;
  bool own = false, any = false;
  for (const BrushPreset &p : library ? library_brush_presets() : C.document->brush_presets) {
    if ((library ? p.group : panel_project_group(p)) == name) {
      any = true;
      own |= !p.builtin;
    }
  }
  ImGui::BeginDisabled(!own);
  if (ImGui::MenuItem("Export Group...")) {
    operator_call(C, "brush.export", {{"group", name}, {"library", library_arg(library)}});
    *r_close = true;
  }
  ImGui::EndDisabled();
  if (!own && ImGui::IsItemHovered(ImGuiHoveredFlags_AllowWhenDisabled)) {
    ImGui::SetTooltip("%s", any ? "Comes with the app" : "No brushes in it");
  }
  if (library) {
    ImGui::BeginDisabled(!asset_library_ready());
    if (ImGui::MenuItem("Import into This Group...")) {
      operator_call(C, "brush.import_open", {{"group", name}});
      *r_close = true;
    }
    ImGui::EndDisabled();
  }
  ImGui::EndPopup();
}

/* A section's groups, each a row a drag moves to another place (ui_reorder: the one taken follows the mouse and the
 * others slide out of its way, eased). Dropped somewhere new, brush.group_move puts it there. */
static void panel_group_list(Context &C, PanelState &s, PanelSection section, const std::vector<std::string> &names, bool searching,
                             bool movable, bool *r_close)
{
  const bool library = section == PanelSection::Library;
  const std::string list = std::string(s.window ? "window " : "") + (library ? "brush_groups:library" : "brush_groups:project");
  const float w = ImGui::GetContentRegionAvail().x, gap = ImGui::GetStyle().ItemSpacing.y;
  const float row_h = ImGui::GetTextLineHeightWithSpacing();
  ImDrawList *dl = ImGui::GetWindowDrawList();
  ui_reorder_begin(list, &names);
  for (int i = 0; i < int(names.size()); i++) {
    const std::string &name = names[size_t(i)];
    const PanelGroup group = {section, name};
    ui_reorder_item(name);
    const bool lifted = ui_reorder_lifted(name);
    if (lifted) {
      /* Raised over the others. */
      const ImVec2 at = ImGui::GetCursorScreenPos();
      dl->AddRectFilled(at - ImVec2(0.0f, gap * 0.5f), at + ImVec2(w, row_h - gap * 0.5f), ui_col(UiColor::BrushSettingsDragRow),
                        3.0f);
    }
    ImGui::PushID(library ? "l" : "p");
    ImGui::PushID(i);
    const bool picked = !searching && s.group == group;
    if (ImGui::Selectable((name + "##group").c_str(), picked || lifted, ImGuiSelectableFlags_None, ImVec2(w, 0.0f)) &&
        !ui_reorder_busy())
    {
      s.group = group;
      s.search.clear();
    }
    if (movable) {
      ui_reorder_grip(name);
    }
    if (library) {
      brush_group_place(name, ImGui::GetItemRectMin(), ImGui::GetItemRectMax());
    }
    if (s.window) {
      brush_place_add("group:" + name, ImGui::GetItemRectMin(), ImGui::GetItemRectMax());
    }
    group_menu(C, section, name, r_close);
    ImGui::PopID();
    ImGui::PopID();
    ui_reorder_item_end();
  }
  ui_reorder_end();
  std::string moved;
  int to = 0;
  if (ui_reorder_dropped(list, &moved, &to)) {
    OpArgs args = {{"name", moved}, {"index", std::to_string(to)}};
    if (library) {
      args["library"] = "1";
    }
    operator_call(C, "brush.group_move", args);
    panel_categories_read(s);
  }
}

/* The left column: Recent, then the project's groups and the library's, each with New group. */
static void panel_groups(Context &C, PanelState &s, bool searching, bool *r_close)
{
  const Document &doc = *C.document;
  const float h = ImGui::GetFrameHeight();
  const auto group_item = [&](const PanelGroup &group, const std::string &label, const char *id) {
    const bool picked = !searching && s.group == group;
    if (ImGui::Selectable((label + "##" + id + label).c_str(), picked)) {
      s.group = group;
      s.search.clear();
    }
  };
  const auto new_group_item = [&](PanelSection section, const char *id, bool enabled, const char *tooltip) {
    ImGui::PushStyleColor(ImGuiCol_Text, ui_col(UiColor::BrushSettingsNewGroupText));
    ImGui::BeginDisabled(!enabled);
    if (ui_icon_selectable((std::string("+ New group##") + id).c_str(), "plus", "New group")) {
      s.new_group.clear();
      s.new_group_in = section;
      ImGui::OpenPopup("##new_group");
    }
    ImGui::EndDisabled();
    ImGui::PopStyleColor();
    if (ImGui::IsItemHovered(ImGuiHoveredFlags_AllowWhenDisabled | ImGuiHoveredFlags_DelayNormal)) {
      ImGui::SetTooltip("%s", tooltip);
    }
  };

  /* Recent is its own section: one row, no heading over it. */
  group_item({PanelSection::Recent, ""}, "Recent", "r");
  ImGui::Separator();

  panel_section_header("Project");
  panel_group_list(C, s, PanelSection::Project, panel_project_groups(doc), searching, !doc.brush_groups.empty(), r_close);
  new_group_item(PanelSection::Project, "p", true, "A new group of brushes in this project, saved with it");
  ImGui::Separator();

  panel_section_header("Library");
  panel_group_list(C, s, PanelSection::Library, std::vector<std::string>(s.categories), searching, asset_library_ready(),
                   r_close);
  new_group_item(PanelSection::Library, "l", asset_library_ready(),
                 asset_library_ready() ? "A new group of brushes in the asset library, for every project"
                                       : "Set up an asset library first (Edit > Preferences)");

  if (ImGui::BeginPopup("##new_group")) {
    if (ImGui::IsWindowAppearing()) {
      ImGui::SetKeyboardFocusHere();
    }
    ImGui::SetNextItemWidth(h * 8.0f);
    const bool enter = ui_input_text_hint("##group_name", "Group name", &s.new_group, ImGuiInputTextFlags_EnterReturnsTrue);
    ImGui::SameLine();
    const bool add = ImGui::Button("Add");
    if ((enter || add) && !s.new_group.empty()) {
      /* The group just made is the one picked: whichever wasn't listed before. */
      const bool library = s.new_group_in == PanelSection::Library;
      const std::vector<std::string> before = library ? s.categories : doc.brush_groups;
      OpArgs args = {{"name", s.new_group}};
      if (library) {
        args["library"] = "1";
      }
      operator_call(C, "brush.group_add", args);
      panel_categories_read(s);
      for (const std::string &group : library ? s.categories : C.document->brush_groups) {
        if (std::find(before.begin(), before.end(), group) == before.end()) {
          s.group = {s.new_group_in, group};
        }
      }
      ImGui::CloseCurrentPopup();
    }
    ImGui::EndPopup();
  }
}

/* The preset a brush was picked from: the one its `preset` names, where it came from (`library_first`) and else the
 * other, even changed since; with none of that name, one it matches. The brush panel's rows show it picked, in its
 * group and in the search. */
static const BrushPreset *picked_preset(const Document &doc, const BrushSettings &brush, bool library_first)
{
  if (const std::string &name = brush.preset; !name.empty()) {
    const BrushPreset *in_file = nullptr;
    for (const BrushPreset &p : doc.brush_presets) {
      if (p.name == name) {
        in_file = &p;
        break;
      }
    }
    const BrushPreset *in_library = library_brush_preset_find(name);
    const BrushPreset *first = library_first ? in_library : in_file;
    if (const BrushPreset *found = first ? first : in_library ? in_library : in_file) {
      return found;
    }
  }
  return matching_preset(doc, brush);
}

/* The columns' widths: the groups', and the brushes' at the size the Draw tool's popover has them. */
static float panel_groups_width()
{
  return std::floor(ImGui::GetFrameHeight() * 7.0f);
}
static float panel_brushes_width()
{
  return std::floor(ImGui::GetFrameHeight() * 12.5f);
}

/* The brush panel: the search, the groups and the group's brushes, `size` big (the brushes' column and both lists'
 * height). `current`, `style`: the brush it is for and its line. In the window Add Brush stays under the brushes as they
 * scroll. */
static void panel_draw(Context &C, PanelState &s, const BrushSettings &current, const Style &style, ImVec2 size, bool *r_close)
{
  const Document &doc = *C.document;
  const ToolSettings &ts = C.wm->tool_settings;
  const float left_w = panel_groups_width(), right_w = size.x, list_h = size.y;
  const std::string target = target_arg(s.target);
  const BrushPreset *active = picked_preset(doc, current, s.target == BrushTarget::Tool && tool_brush_library(ts));
  const bool opened = s.frame < ImGui::GetFrameCount() - 1;
  s.frame = ImGui::GetFrameCount();
  if (!opened && s.window && ImGui::GetTime() - s.read_at > 1.0) {
    /* Open for long, unlike a popover: folders made elsewhere come in. */
    s.read_at = ImGui::GetTime();
    panel_categories_read(s);
  }
  if (opened) {
    panel_categories_read(s);
    s.reveal = true;
    s.search.clear();
    const PanelGroup active_group = panel_group_of(doc, active);
    const std::vector<std::string> project = panel_project_groups(doc);
    const std::vector<std::string> &names = s.group.section == PanelSection::Project ? project : s.categories;
    const bool known = s.group.section == PanelSection::Recent ||
                       std::find(names.begin(), names.end(), s.group.name) != names.end();
    if (active_group.section != PanelSection::Recent) {
      s.group = active_group;
    }
    else if (!known) {
      s.group = {};
    }
  }

  /* The brush there is now, kept in this group; and the library's, brushes from a file. */
  const auto add_row = [&](float width) {
    const bool to_library = s.group.section == PanelSection::Library;
    ImGui::BeginDisabled(to_library && !asset_library_ready());
    const float import_w =
        to_library ? ImGui::CalcTextSize("Import...").x + ImGui::GetStyle().FramePadding.x * 2.0f : 0.0f;
    if (ui_icon_button("+ Add Brush", "plus", to_library ? width - import_w - ImGui::GetStyle().ItemSpacing.x : width, 0.0f,
                       "Add Brush"))
    {
      OpArgs args = {{"name", brush_shown_name(doc, current)}, {"target", target}, {"category", s.group.name}};
      if (to_library) {
        args["library"] = "1";
      }
      panel_hover_end(C, s);
      operator_call(C, "brush.preset_add", args);
      s.reveal = true;
    }
    if (s.window) {
      brush_place_add("add", ImGui::GetItemRectMin(), ImGui::GetItemRectMax());
    }
    ImGui::EndDisabled();
    if (ImGui::IsItemHovered(ImGuiHoveredFlags_AllowWhenDisabled | ImGuiHoveredFlags_DelayNormal)) {
      ImGui::SetTooltip("%s", to_library && !asset_library_ready()
                                  ? "Set up an asset library first (Edit > Preferences)"
                                  : to_library ? "Keep this brush in this group, for every project"
                                               : "Keep this brush in this group, saved with the project");
    }
    if (to_library) {
      ImGui::SameLine();
      ImGui::BeginDisabled(!asset_library_ready());
      if (ui_button("Import...", import_w)) {
        operator_call(C, "brush.import_open", {{"group", s.group.name}});
        *r_close = true;
      }
      ImGui::EndDisabled();
      if (ImGui::IsItemHovered(ImGuiHoveredFlags_DelayNormal)) {
        ImGui::SetTooltip("Add brushes from a file. You can also drag one in");
      }
    }
  };

  /* The search, over every brush. The picked brush's row comes into view as the results change. */
  ImGui::SetNextItemWidth(left_w + right_w + ImGui::GetStyle().ItemSpacing.x);
  if (ui_input_text_hint("##brush_search", "Search all brushes", &s.search)) {
    s.reveal = true;
  }
  const bool searching = !s.search.empty();

  /* The groups. */
  ImGui::PushStyleColor(ImGuiCol_ChildBg, ui_col(UiColor::BrushSettingsGroupsBack));
  ImGui::BeginChild("##brush_groups", ImVec2(left_w, list_h), ImGuiChildFlags_Borders);
  panel_groups(C, s, searching, r_close);
  ImGui::EndChild();
  ImGui::PopStyleColor();
  /* (A group made, renamed or deleted there reads the library again.) */
  active = picked_preset(doc, current, s.target == BrushTarget::Tool && tool_brush_library(ts));

  /* The brushes. */
  ImGui::SameLine();
  const bool to_library = s.group.section == PanelSection::Library;
  const bool adds = !searching && s.group.section != PanelSection::Recent, add_under = adds && s.window;
  ImGui::BeginGroup();
  ImGui::BeginChild("##brush_list",
                    ImVec2(right_w, list_h - (add_under ? ImGui::GetFrameHeightWithSpacing() : 0.0f)), ImGuiChildFlags_None);
  const float row_w = ImGui::GetContentRegionAvail().x;
  ImGui::PushStyleVar(ImGuiStyleVar_ItemSpacing, ImVec2(4.0f, 4.0f));
  if (searching) {
    int found = 0;
    for (const BrushPreset &p : doc.brush_presets) {
      if (search_matches(s.search, p.name)) {
        ImGui::PushID("file");
        panel_preset_row(C, s, current, style, p, false, active, "Project / " + panel_project_group(p), row_w, r_close);
        ImGui::PopID();
        found++;
      }
    }
    for (const BrushPreset &p : library_brush_presets()) {
      if (search_matches(s.search, p.name)) {
        ImGui::PushID("lib");
        panel_preset_row(C, s, current, style, p, true, active, p.group, row_w, r_close);
        ImGui::PopID();
        found++;
      }
    }
    if (found == 0) {
      panel_note("No brush has that in its name");
    }
  }
  else if (s.group.section == PanelSection::Recent) {
    const BrushSettings now = brush_settings_unnamed(current);
    for (size_t i = 0; i < ts.brush_recent.size(); i++) {
      const BrushSettings &brush = ts.brush_recent[i];
      const bool picked = brush_settings_unnamed(brush) == now;
      const auto pick = [&] {
        s.later = "brush.recent_pick";
        s.later_args = {{"index", std::to_string(i)}, {"target", target}};
      };
      ImGui::PushID(int(i));
      if (panel_row(s, "recent" + std::to_string(i), brush_shown_name(doc, brush), "", brush, style, row_w, picked)) {
        pick();
      }
      else if (ImGui::IsItemHovered()) {
        BrushPreset shown;
        shown.settings = brush;
        shown.name = brush.preset;
        panel_hover(s, "recent" + std::to_string(i), shown, current);
      }
      if (ImGui::BeginPopupContextItem("##row_menu")) {
        /* The brush it was picked from, if that is still there; else this copy has nowhere to be saved, and is drawn
         * with. */
        const bool in_library = library_brush_preset_find(brush.preset) != nullptr;
        if (in_library || document_brush_preset_find(*C.document, brush.preset)) {
          if (ImGui::MenuItem("Edit")) {
            panel_hover_end(C, s);
            brush_edit_open(C, brush.preset, in_library);
            *r_close = true;
          }
        }
        else if (ImGui::MenuItem("Brush Settings")) {
          if (!picked) {
            pick();
          }
          brush_window_open(s.target, false, g_window.section);
          *r_close = true;
        }
        ImGui::EndPopup();
      }
      ImGui::PopID();
    }
    if (ts.brush_recent.empty()) {
      panel_note("The brushes you draw with show here");
    }
  }
  else {
    /* The group's brushes, a ui_reorder list: a row dragged goes to another place in the group (brush.preset_move). */
    std::vector<const BrushPreset *> rows;
    for (const BrushPreset &p : to_library ? library_brush_presets() : doc.brush_presets) {
      if ((to_library ? p.group : panel_project_group(p)) == s.group.name) {
        rows.push_back(&p);
      }
    }
    std::vector<std::string> names;
    for (const BrushPreset *p : rows) {
      names.push_back(p->name);
    }
    const std::string list = std::string(s.window ? "window " : "") + (to_library ? "brushes:library/" : "brushes:project/") + s.group.name;
    const bool movable = !to_library || asset_library_ready();
    int shown = 0;
    ui_reorder_begin(list, &names);
    for (const BrushPreset *p : rows) {
      ui_reorder_item(p->name);
      ImGui::PushID(shown++);
      panel_preset_row(C, s, current, style, *p, to_library, active, "", row_w, r_close, movable);
      ImGui::PopID();
      ui_reorder_item_end();
    }
    ui_reorder_end();
    std::string moved;
    int to = 0;
    if (ui_reorder_dropped(list, &moved, &to)) {
      OpArgs args = {{"preset", moved}, {"index", std::to_string(to)}};
      if (to_library) {
        args["library"] = "1";
      }
      operator_call(C, "brush.preset_move", args);
    }
    if (shown == 0) {
      panel_note(!to_library ? s.target == BrushTarget::Tool
                                   ? "None yet: Add Brush keeps the brush you're drawing with here, saved with the project"
                                   : "None yet: Add Brush keeps the selected shape's brush here, saved with the project"
                             : "No brushes in this group yet");
    }
    if (!add_under) {
      ImGui::Spacing();
      add_row(row_w);
    }
  }
  ImGui::PopStyleVar();
  ImGui::EndChild();
  if (add_under) {
    add_row(right_w);
  }
  ImGui::EndGroup();

  /* Delete's yes, for a library brush (it can't be undone). */
  if (!s.delete_name.empty() && !ImGui::IsPopupOpen("Delete Brush")) {
    ImGui::OpenPopup("Delete Brush");
  }
  if (ImGui::BeginPopupModal("Delete Brush", nullptr, ImGuiWindowFlags_AlwaysAutoResize)) {
    ImGui::Text("Delete \"%s\" from the asset library?", s.delete_name.c_str());
    ImGui::TextDisabled("Every project loses it; this can't be undone.");
    ImGui::Spacing();
    if (ImGui::Button("Delete", ImVec2(100, 0))) {
      operator_call(C, "brush.preset_remove", {{"preset", s.delete_name}, {"library", "1"}});
      s.delete_name.clear();
      ImGui::CloseCurrentPopup();
    }
    ImGui::SameLine();
    if (ImGui::Button("Cancel", ImVec2(100, 0)) || ImGui::IsKeyPressed(ImGuiKey_Escape)) {
      s.delete_name.clear();
      ImGui::CloseCurrentPopup();
    }
    ImGui::EndPopup();
  }

  if (!s.later.empty()) {
    panel_hover_end(C, s);
    operator_call(C, std::exchange(s.later, {}), std::exchange(s.later_args, {}));
  }
}

/* The Brush Settings window's room for the panel, about `brushes_down` of its rows showing. */
static ImVec2 panel_room(float brushes_down)
{
  const ImGuiStyle &st = ImGui::GetStyle();
  return ImVec2(panel_groups_width() + panel_brushes_width() + st.ItemSpacing.x + st.WindowPadding.x * 2.0f + 2.0f,
                std::floor(ImGui::GetFrameHeight() * (2.8f * brushes_down + 3.0f)));
}

static void brushes_tab(Context &C, const BrushSettings &current, const Style &style, BrushTarget target)
{
  PanelState &s = g_window_panel;
  s.window = true;
  if (s.target != target) {
    /* On something else now: its own brush shown. */
    s.target = target;
    s.frame = -10;
  }
  bool close = false;
  const ImVec2 room = ImGui::GetContentRegionAvail();
  const ImGuiStyle &st = ImGui::GetStyle();
  panel_draw(C, s, current, style,
             ImVec2(std::max(room.x - panel_groups_width() - st.ItemSpacing.x, 60.0f),
                    std::max(room.y - ImGui::GetFrameHeightWithSpacing(), 60.0f)),
             &close);
}

static void brushes_tab_reveal(Context &C, const std::string &name, bool library)
{
  PanelState &s = g_window_panel;
  s.search.clear();
  s.group = panel_group_of(*C.document, library ? library_brush_preset_find(name) : document_brush_preset_find(*C.document, name));
  s.reveal = true;
}

void brush_tool_popover(Context &C)
{
  const ToolSettings &ts = C.wm->tool_settings;
  bool close = false;
  panel_draw(C, g_panel, tool_brush(ts), tool_style(ts),
             ImVec2(panel_brushes_width(), std::floor(ImGui::GetFrameHeight() * 17.0f)), &close);
  fill_pen_note(ts);
  if (close) {
    ImGui::CloseCurrentPopup();
  }
}


std::vector<std::string> brush_settings_rows_drawn(int *r_hidden)
{
  if (r_hidden) {
    *r_hidden = g_rows_drawn_hidden;
  }
  return g_rows_drawn;
}

std::vector<std::pair<std::string, std::string>> brush_settings_found(const std::string &find)
{
  std::vector<std::pair<std::string, std::string>> out;
  for (int i = 0; i < SECTIONS; i++) {
    for (const char *term : section_info(i).terms) {
      if (text_has(term, find) || alias_hit(term, find)) {
        out.emplace_back(section_info(i).name, term);
      }
    }
  }
  return out;
}

bool brush_settings_row_simple(const std::string &section, const std::string &label)
{
  for (int i = 0; i < SECTIONS; i++) {
    if (section == section_info(i).name) {
      return row_simple(i, label.c_str());
    }
  }
  return false;
}

}  // namespace oanim
