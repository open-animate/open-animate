#include "ui/theme.hh"

#include <algorithm>
#include <cmath>
#include <cstdint>
#include <filesystem>
#include <fstream>
#include <iterator>
#include <map>
#include <string>
#include <utility>
#include <vector>

#include "core/app_files.hh"

#ifndef _WIN32
#  include <fontconfig/fontconfig.h>
#endif

#include "imgui.h"
#include "imgui_freetype.h"
#include "imgui_internal.h"

#include "assets/asset_library.hh"
#include "ui/colour_sample.hh"
#include "ui/icons.hh"
#include "ui/ui_colors.hh"

/* The text shadow, drawn by ImGui's text (patched in cmake/Dependencies.cmake): this much of the text's
 * opacity in black, this far under it. */
extern float GOAnimTextShadowAlpha;
extern float GOAnimTextShadowOffset;
/* How far (pixels at a font's own size) every glyph's outline grows on each side, below 0 shrinks: the theme's Font
 * Weight, read as FreeType makes each glyph (ImGui's loader patched in cmake/Dependencies.cmake). A variable font with
 * a weight axis is set to the weight itself instead, and grown only past its axis' ends. */
extern float GOAnimFontWeight;
extern int GOAnimFontWeightValue;
/* Glyphs made with a coverage for each third of a pixel and text blended per colour: the theme's Subpixel
 * Anti-Aliasing (ImGui's FreeType loader and OpenGL backend patched in cmake/Dependencies.cmake). */
extern bool GOAnimSubpixel;
/* Each glyph's coverage raised by this gamma as it is made (1.43; the FreeType loader's patch). */
extern float GOAnimGlyphGamma;
/* The weight axis' ends a variable font has, read by FreeType's own loader (patched in); false without one. */
bool OAnimFontWeightAxis(ImFont *font, float *min, float *max);
/* How far (pixels at a font's own size) each letter's advance moves: the theme's Letter Spacing, patched in too. */
extern float GOAnimLetterSpacing;
/* ImGui's arrows (combo boxes, submenus, arrow buttons, tree nodes), drawn here when this says so: patched in
 * cmake/Dependencies.cmake. */
extern bool (*GOAnimRenderArrow)(ImDrawList *, ImVec2, ImU32, int, float);
/* ImGui's close buttons' x (windows, docked tabs), drawn here when this says so: patched in cmake/Dependencies.cmake. */
extern bool (*GOAnimRenderCross)(ImDrawList *, ImVec2, ImU32, float);
/* Check marks as the check icon (ImGui's RenderCheckMark, patched in cmake/Dependencies.cmake). */
extern bool (*GOAnimRenderCheck)(ImDrawList *, ImVec2, ImU32, float);

namespace oanim {

static ImVec4 rgb(uint32_t hex, float alpha = 1.0f)
{
  return ImVec4(float((hex >> 16) & 0xff) / 255.0f, float((hex >> 8) & 0xff) / 255.0f, float(hex & 0xff) / 255.0f,
                alpha);
}

static ImFont *g_font_mono = nullptr;
static ImFont *g_font_bold = nullptr;
/* The interface font as loaded, and which theme font it is. */
static ImFont *g_font_ui = nullptr;
static std::string g_font_ui_name = "Inter";
/* The theme's Hinting as FreeType's load flags, which every font is loaded with. */
static unsigned g_hint_flags = ImGuiFreeTypeLoaderFlags_LightHinting;

static unsigned font_hinting_flags(int hinting)
{
  switch (hinting) {
    case FONT_HINTING_NONE:
      return ImGuiFreeTypeLoaderFlags_NoHinting;
    case FONT_HINTING_FULL:
      /* FreeType's own hinter on every font, fitting stems sideways too. */
      return ImGuiFreeTypeLoaderFlags_ForceAutoHint;
    case FONT_HINTING_AUTO:
      /* The font's own instructions where it has them, FreeType's hinter where it doesn't. */
      return 0;
    default:
      return ImGuiFreeTypeLoaderFlags_LightHinting;
  }
}
static std::map<std::string, ImFont *> g_fonts_loaded;

/* A font of data/fonts (UTF-8, as ImGui opens files): next to the executable in a build (copied there), else in the
 * source tree. */
static std::string font_file(const char *name)
{
  namespace fs = std::filesystem;
  const std::u8string path = app_file(fs::path("fonts") / name, fs::path("data/fonts") / name).u8string();
  return std::string(path.begin(), path.end());
}

float font_weight_pixels(int weight)
{
  return float(std::clamp(weight, FONT_WEIGHT_MIN, FONT_WEIGHT_MAX) - 400) / 300.0f * 0.3f;
}

static float letter_spacing_pixels(int spacing)
{
  /* Letter Spacing: a share of the font's 11 pixel em, as type's tracking is. */
  return float(std::clamp(spacing, LETTER_SPACING_MIN, LETTER_SPACING_MAX)) / 100.0f * UI_FONT_SIZE * 2048.0f /
         (1984.0f + 494.0f);
}

GlyphProbe font_glyph_probe(const std::string &path, int weight, int spacing, unsigned codepoint, int hinting,
                            bool subpixel, float gamma, bool snap)
{
  GlyphProbe out;
  if (std::error_code ec; !std::filesystem::exists(path, ec)) {
    return out;
  }
  ImGuiContext *before = ImGui::GetCurrentContext();
  ImFontAtlas *atlas = IM_NEW(ImFontAtlas)();
  ImGuiContext *context = ImGui::CreateContext(atlas);
  const float weight_was = GOAnimFontWeight, spacing_was = GOAnimLetterSpacing;
  const int value_was = GOAnimFontWeightValue;
  const bool subpixel_was = GOAnimSubpixel;
  const float gamma_was = GOAnimGlyphGamma;
  GOAnimSubpixel = subpixel;
  if (gamma > 0.0f) {
    GOAnimGlyphGamma = gamma;
  }
  GOAnimFontWeight = font_weight_pixels(weight);
  GOAnimFontWeightValue = std::clamp(weight, FONT_WEIGHT_MIN, FONT_WEIGHT_MAX);
  GOAnimLetterSpacing = letter_spacing_pixels(spacing);
  ImFontConfig cfg;
  cfg.FontLoaderFlags = font_hinting_flags(hinting);
  cfg.PixelSnapH = snap;
  cfg.ExtraSizeScale = font_fit(path).scale;
  if (ImFont *font = atlas->AddFontFromFileTTF(path.c_str(), UI_FONT_SIZE, &cfg)) {
    float lo = 0.0f, hi = 0.0f;
    out.weight_axis = OAnimFontWeightAxis(font, &lo, &hi);
    const float w = float(GOAnimFontWeightValue);
    out.grown = out.weight_axis ? (w - std::clamp(w, lo, hi)) / 300.0f * 0.3f : GOAnimFontWeight;
    ImFontBaked *baked = font->GetFontBaked(UI_FONT_SIZE);
    if (const ImFontGlyph *glyph = baked ? baked->FindGlyphNoFallback(ImWchar(codepoint)) : nullptr) {
      out.found = true;
      out.advance = glyph->AdvanceX;
      if (glyph->PackId != ImFontAtlasRectId_Invalid && atlas->TexData != nullptr) {
        const ImTextureRect *r = ImFontAtlasPackGetRect(atlas, glyph->PackId);
        ImTextureData *tex = atlas->TexData;
        int covered = 0, solid = 0;
        for (int y = r->y; y < r->y + r->h; y++) {
          for (int x = r->x; x < r->x + r->w; x++) {
            const unsigned char *p = static_cast<const unsigned char *>(tex->GetPixelsAt(x, y));
            /* Each third's coverage: its colour times the alpha (a grey glyph is white, its coverage the alpha). */
            float third[3];
            for (int c = 0; c < 3; c++) {
              third[c] = tex->Format == ImTextureFormat_RGBA32 ? float(p[c]) * float(p[3]) / (255.0f * 255.0f) :
                                                                  float(p[0]) / 255.0f;
            }
            const float a = (third[0] + third[1] + third[2]) / 3.0f;
            out.ink += a;
            out.fringe = std::max(out.fringe, std::max({third[0], third[1], third[2]}) -
                                                  std::min({third[0], third[1], third[2]}));
            covered += a > 0.0f ? 1 : 0;
            solid += a >= 0.8f ? 1 : 0;
          }
        }
        out.solid_share = covered > 0 ? float(solid) / float(covered) : 0.0f;
      }
    }
  }
  GOAnimFontWeight = weight_was;
  GOAnimFontWeightValue = value_was;
  GOAnimLetterSpacing = spacing_was;
  GOAnimSubpixel = subpixel_was;
  GOAnimGlyphGamma = gamma_was;
  ImGui::DestroyContext(context);
  IM_DELETE(atlas);
  ImGui::SetCurrentContext(before);
  return out;
}

FontFit font_fit(const std::string &path)
{
  std::ifstream in(std::filesystem::path(reinterpret_cast<const char8_t *>(path.c_str())), std::ios::binary);
  const std::vector<unsigned char> data((std::istreambuf_iterator<char>(in)), std::istreambuf_iterator<char>());
  if (data.empty()) {
    return {};
  }
  /* Big-endian numbers in the file, 0 past its end. */
  const auto u16 = [&](size_t at) { return at + 2 <= data.size() ? unsigned(data[at] << 8 | data[at + 1]) : 0u; };
  const auto u32 = [&](size_t at) { return size_t(u16(at)) << 16 | u16(at + 2); };
  /* A collection's first font. */
  const size_t start = u32(0) == 0x74746366u ? u32(12) : 0;
  const auto table = [&](uint32_t tag) -> size_t {
    for (unsigned i = 0, n = u16(start + 4); i < n; i++) {
      const size_t rec = start + 12 + size_t(i) * 16;
      if (u32(rec) == tag) {
        return u32(rec + 8);
      }
    }
    return 0;
  };
  /* The line as ImGui lays it out, hhea's ascent over its descent; the lowercase and capitals' heights from OS/2
   * (version 2 on). */
  const size_t hhea = table(0x68686561u), os2 = table(0x4F532F32u);
  if (hhea == 0 || os2 == 0 || u16(os2) < 2) {
    return {};
  }
  const int ascent = int16_t(u16(hhea + 4)), descent = int16_t(u16(hhea + 6)), cap = int16_t(u16(os2 + 88));
  const int x_height = int16_t(u16(os2 + 86));
  if (ascent - descent <= 0 || cap <= 0) {
    return {};
  }
  /* Shares of the line, Inter's from its OS/2 heights over its line (UI_FONT_SIZE's). Sized by the lowercase, which
   * most of the interface's words are (a font with Inter's capitals and a shorter, narrower lowercase looked
   * smaller); by the capitals where a font doesn't give its lowercase height. */
  const float line = float(ascent - descent), inter_line = 1984.0f + 494.0f;
  const float inter_x = 1118.0f / inter_line, inter_cap = 1490.0f / inter_line;
  FontFit fit;
  fit.scale = std::clamp(x_height > 0 ? inter_x / (float(x_height) / line) : inter_cap / (float(cap) / line), 0.5f,
                         2.0f);
  if (std::abs(fit.scale - 1.0f) < 1e-3f) {
    fit.scale = 1.0f;
  }
  /* The line keeps its ascent unscaled (ImGui lays it out without the letters' scale); the capitals at their new
   * size centred on it. */
  const float cap_middle = (float(ascent) - float(cap) * fit.scale * 0.5f) / line;
  fit.shift = 0.5f - cap_middle;
  return fit;
}

/* A font at the interface's size, its letters sized so its lowercase is as tall as Inter's (each font's letters
 * fill its line differently: Segoe UI's were small, Consolas' big) and moved so a capital's middle is the line's
 * (ImGui centres a line in a button, and each font has room above and below its letters of its own). The line
 * itself, and so every row's height, stays the interface's. */
static ImFont *font_add(const std::string &path, ImFont *fallback)
{
  if (std::error_code ec; !std::filesystem::exists(path, ec)) {
    return fallback;
  }
  ImFontConfig cfg;
  /* The theme's Hinting (Slight unless changed: letters' heights snapped to whole pixels, widths left as drawn). */
  cfg.FontLoaderFlags = g_hint_flags;
  /* Every letter starts on a whole pixel: each advance rounded, so letters after a Letter
   * Spacing or Font Weight that isn't whole are never read between the atlas's pixels and blurred. */
  cfg.PixelSnapH = true;
  const FontFit fit = font_fit(path);
  cfg.ExtraSizeScale = fit.scale;
  const float shift = fit.shift * UI_FONT_SIZE;
  cfg.GlyphOffset.y = std::abs(shift) < 0.05f ? 0.0f : shift;
  return ImGui::GetIO().Fonts->AddFontFromFileTTF(path.c_str(), UI_FONT_SIZE, &cfg);
}

/* One of the system's fonts: `file` in Windows' font folder; on Linux, what Fontconfig has for the family (for Arial,
 * most often one of the same widths). */
static std::string system_font_file(const char *family, const char *file)
{
#ifdef _WIN32
  (void)family;
  return std::string("C:/Windows/Fonts/") + file;
#else
  (void)file;
  std::string path;
  FcPattern *wanted = FcPatternCreate();
  FcPatternAddString(wanted, FC_FAMILY, reinterpret_cast<const FcChar8 *>(family));
  FcPatternAddBool(wanted, FC_OUTLINE, FcTrue);
  FcPatternAddBool(wanted, FC_VARIABLE, FcFalse);
  FcConfigSubstitute(nullptr, wanted, FcMatchPattern);
  FcDefaultSubstitute(wanted);
  FcResult result = FcResultMatch;
  if (FcPattern *match = FcFontMatch(nullptr, wanted, &result)) {
    FcChar8 *found = nullptr;
    if (FcPatternGetString(match, FC_FILE, 0, &found) == FcResultMatch) {
      path = reinterpret_cast<const char *>(found);
    }
    FcPatternDestroy(match);
  }
  FcPatternDestroy(wanted);
  return path;
#endif
}

void theme_load_fonts()
{
  ImGuiIO &io = ImGui::GetIO();
  /* The interface font, Inter (data/fonts: the .ttf files from Inter's own release, as ImGui
   * can't read .woff2). Segoe UI where it's missing. The first font added is the default. */
  ImFont *ui_font = font_add(font_file("Inter-Regular.ttf"), nullptr);
  if (!ui_font) {
    ui_font = font_add(system_font_file("Segoe UI", "segoeui.ttf"), nullptr);
  }
  if (!ui_font) {
    ui_font = io.Fonts->AddFontDefault();
  }
  g_font_mono = font_add(system_font_file("monospace", "consola.ttf"), ui_font);
  g_font_bold = font_add(font_file("Inter-Bold.ttf"), ui_font);
  g_font_ui = ui_font;
  g_fonts_loaded["Inter"] = ui_font;
}

/* The families offered by name, and their files in Windows' font folder (see system_font_file). */
static const std::pair<const char *, const char *> FONT_FILES[] = {
    {"Inter", nullptr},           {"Segoe UI", "segoeui.ttf"}, {"Arial", "arial.ttf"},
    {"Calibri", "calibri.ttf"},   {"Tahoma", "tahoma.ttf"},    {"Verdana", "verdana.ttf"},
    {"Georgia", "georgia.ttf"},   {"Consolas", "consola.ttf"},
};

const char *const *theme_fonts(int *r_count)
{
  static const char *names[std::size(FONT_FILES)];
  for (size_t i = 0; i < std::size(FONT_FILES); i++) {
    names[i] = FONT_FILES[i].first;
  }
  *r_count = int(std::size(FONT_FILES));
  return names;
}

/* The theme's font: Inter, a family offered by name, or a .ttf/.otf file. One that can't be read is Inter. */
static ImFont *theme_font(const std::string &name)
{
  if (auto it = g_fonts_loaded.find(name); it != g_fonts_loaded.end()) {
    return it->second;
  }
  std::string path;
  for (const auto &[family, file] : FONT_FILES) {
    if (name == family && file != nullptr) {
      path = system_font_file(family, file);
    }
  }
  if (path.empty()) {
    path = name;
  }
  std::error_code ec;
  const std::filesystem::path p(reinterpret_cast<const char8_t *>(path.c_str()));
  ImFont *font = std::filesystem::is_regular_file(p, ec) ? font_add(path, nullptr) : nullptr;
  g_fonts_loaded[name] = font;
  return font;
}

static bool g_dark = true;
static bool g_applied = false;

/* `rgb` a step lighter (or darker, below 0) in each channel. */
static uint32_t rgb_step(uint32_t rgb, int step)
{
  const auto c = [&](int shift) { return uint32_t(std::clamp(int((rgb >> shift) & 0xff) + step, 0, 255)) << shift; };
  return c(16) | c(8) | c(0);
}

unsigned int theme_text_field(bool hovered)
{
  const uint32_t rgb = rgb_step(g_applied ? preferences().theme.typed : 0x1D1D1D, hovered ? 7 : 0);
  return IM_COL32((rgb >> 16) & 0xff, (rgb >> 8) & 0xff, rgb & 0xff, 255);
}

/* Hue (degrees), strength and value of 0xRRGGBB, and back. */
struct Hsv {
  float h = 0.0f, s = 0.0f, v = 0.0f;
};

static Hsv rgb_hsv(uint32_t rgb)
{
  const float r = float((rgb >> 16) & 0xff) / 255.0f, g = float((rgb >> 8) & 0xff) / 255.0f,
              b = float(rgb & 0xff) / 255.0f;
  const float hi = std::max({r, g, b}), lo = std::min({r, g, b}), d = hi - lo;
  Hsv out;
  out.v = hi;
  out.s = hi > 0.0f ? d / hi : 0.0f;
  if (d > 0.0f) {
    out.h = hi == r ? 60.0f * std::fmod((g - b) / d + 6.0f, 6.0f) : hi == g ? 60.0f * ((b - r) / d + 2.0f)
                                                                            : 60.0f * ((r - g) / d + 4.0f);
  }
  return out;
}

static uint32_t hsv_rgb(Hsv c)
{
  const float h = std::fmod(std::fmod(c.h, 360.0f) + 360.0f, 360.0f) / 60.0f;
  const float x = c.v * c.s, m = c.v - x, f = x * (1.0f - std::fabs(std::fmod(h, 2.0f) - 1.0f));
  const int sector = std::min(int(h), 5);
  float r = 0.0f, g = 0.0f, b = 0.0f;
  switch (sector) {
    case 0: r = x, g = f; break;
    case 1: r = f, g = x; break;
    case 2: g = x, b = f; break;
    case 3: g = f, b = x; break;
    case 4: r = f, b = x; break;
    default: r = x, b = f; break;
  }
  const auto byte = [](float v) { return uint32_t(std::clamp(int(std::lround(v * 255.0f)), 0, 255)); };
  return byte(r + m) << 16 | byte(g + m) << 8 | byte(b + m);
}

unsigned int theme_accent_shade(unsigned int default_rgb, int alpha)
{
  uint32_t rgb = default_rgb & 0xFFFFFF;
  static const ThemeColors defaults;
  const uint32_t was = defaults.selected, now = g_applied ? preferences().theme.selected : was;
  if (now != was) {
    Hsv c = rgb_hsv(rgb);
    const Hsv from = rgb_hsv(was), to = rgb_hsv(now);
    c.h += to.h - from.h;
    c.s = to.s < 0.06f ? 0.0f : std::clamp(c.s * to.s / std::max(from.s, 0.01f), 0.0f, 1.0f);
    c.v = std::clamp(c.v * to.v / std::max(from.v, 0.01f), 0.0f, 1.0f);
    rgb = hsv_rgb(c);
  }
  return colour_sample_mark(IM_COL32((rgb >> 16) & 0xff, (rgb >> 8) & 0xff, rgb & 0xff, std::clamp(alpha, 0, 255)),
                            UI_SOURCE_MAIN + UI_MAIN_SELECTED);
}

/* The web's relative luminance: sRGB made linear, weighted. */
static float srgb_luminance(uint32_t rgb)
{
  const auto lin = [](uint32_t c) {
    const float v = float(c & 0xff) / 255.0f;
    return v <= 0.04045f ? v / 12.92f : std::pow((v + 0.055f) / 1.055f, 2.4f);
  };
  return 0.2126f * lin(rgb >> 16) + 0.7152f * lin(rgb >> 8) + 0.0722f * lin(rgb);
}

unsigned int theme_accent_rgb()
{
  return ui_rgb(UiColor::AccentFill);
}

bool theme_icon_shadowed(unsigned int icon_rgb, unsigned int back_rgb)
{
  if (preferences().theme.icon_rim <= 0.0f) {
    return false;
  }
  /* A dark shadow parts only an icon as light as what it is on or lighter, or a light one (a white icon on a white
   * panel, or a shade off it); and one standing out from it already (the 3:1 the web asks of icons) needs none. */
  const float icon = srgb_luminance(icon_rgb), back = srgb_luminance(back_rgb);
  const float contrast = (std::max(icon, back) + 0.05f) / (std::min(icon, back) + 0.05f);
  return (icon >= back || icon > 0.5f) && contrast < 3.0f;
}

unsigned int theme_rim_darker(unsigned int rgb, float percent)
{
  return color_darker({rgb & 0xFFFFFF, 255}, std::clamp(percent, 0.0f, 100.0f) / 100.0f).rgb & 0xFFFFFF;
}

float theme_icon_rim_darker()
{
  const ThemeColors &t = preferences().theme;
  return std::clamp(t.icon_rim_darker, 0.0f, 100.0f) * std::clamp(t.icon_rim, 0.0f, 100.0f) / 100.0f;
}

float theme_icon_rim_share()
{
  return 0.4f * std::clamp(preferences().theme.icon_rim, 0.0f, 100.0f) / 100.0f;
}

unsigned int theme_icon_rim_on(unsigned int icon_rgb, unsigned int back_rgb, float alpha)
{
  const ThemeColors &t = preferences().theme;
  const bool own = t.icon_rim_colour == RIM_OWN_DARKER;
  /* As the screen lays the halo on: mixed channel by channel (Icon Rim at 40% of its strength; an own colour solid, the
   * strength already in how dark it is). */
  const unsigned int to = own ? theme_rim_darker(icon_rgb, theme_icon_rim_darker()) : ui_rgb(UiColor::IconRim);
  const float share = std::clamp(alpha, 0.0f, 1.0f) * (own ? 1.0f : theme_icon_rim_share());
  unsigned int out = 0;
  for (const int shift : {16, 8, 0}) {
    const float v = float((back_rgb >> shift) & 0xff) * (1.0f - share) + float((to >> shift) & 0xff) * share;
    out |= unsigned(std::lround(std::clamp(v, 0.0f, 255.0f))) << shift;
  }
  return out;
}

unsigned int theme_key_rim(unsigned int fill, float fade)
{
  const ThemeColors &t = preferences().theme;
  if (t.key_rim_colour == RIM_OWN_DARKER) {
    /* ImGui's colours are 0xAABBGGRR */
    const unsigned int rgb = (fill & 0xff) << 16 | (fill & 0xff00) | ((fill >> 16) & 0xff);
    const unsigned int c = theme_rim_darker(rgb, t.key_rim_darker);
    return (fill & 0xff000000u) | (c & 0xff) << 16 | (c & 0xff00) | ((c >> 16) & 0xff);
  }
  const unsigned int rim = ui_col(UiColor::TimelineKeyOutline);
  const unsigned int alpha = unsigned(std::lround(float(rim >> 24) * std::clamp(fade, 0.0f, 1.0f)));
  return (rim & 0x00ffffffu) | alpha << 24;
}

ThemeReadable theme_readable(const UiReadablePair &pair)
{
  const ThemeColors &t = preferences().theme;
  ThemeReadable r;
  r.pair = &pair;
  RuleColor back;
  if (!ui_color_rule_eval(pair.back, t, &back)) {
    return r;
  }
  r.back = back.rgb & 0xFFFFFF;
  RuleColor fore{ui_rgb(pair.fore), ui_alpha(pair.fore)};
  /* a see-through colour as it shows on its background */
  if (fore.alpha < 255) {
    fore = color_mix_oklab({r.back, 255}, {fore.rgb, 255}, float(fore.alpha) / 255.0f);
  }
  /* an icon part as drawn: Keep Parts Readable makes it so */
  const std::string name = ui_color_name(pair.fore);
  if (t.parts_readable && name.rfind("icon.part.", 0) == 0) {
    fore = color_readable(fore, r.back, pair.ratio);
  }
  r.fore = fore.rgb & 0xFFFFFF;
  r.against = r.back;
  /* an icon hard to see gets its rim: read against that */
  if (pair.icon && theme_icon_shadowed(r.fore, r.back)) {
    if (t.icon_rim_colour == RIM_OWN_DARKER) {
      r.against = theme_icon_rim_on(r.fore, r.back);
    }
    else {
      r.against = color_mix_oklab({r.back, 255}, {ui_rgb(UiColor::IconRim), 255}, theme_icon_rim_share()).rgb;
    }
    r.rim = true;
  }
  r.contrast = color_contrast(r.fore, r.against);
  /* a hair under, as the rules round, still passes */
  r.passes = r.contrast + 0.005f >= pair.ratio;
  return r;
}

std::vector<ThemeReadable> theme_check()
{
  std::vector<ThemeReadable> out;
  for (const UiReadablePair &pair : ui_readable_pairs()) {
    out.push_back(theme_readable(pair));
  }
  return out;
}

static bool theme_icon_grey(unsigned int rgb)
{
  const unsigned int r = (rgb >> 16) & 0xff, g = (rgb >> 8) & 0xff, b = rgb & 0xff;
  return r == g && g == b && r >= 0xC0;
}

unsigned int theme_icon_white(unsigned int rgb, IconTint tint)
{
  rgb &= 0xFFFFFF;
  /* An icon asked for in the text colours, or in a light grey (an icon colour written as a number), is drawn in the
   * icon colours (a light theme's icons light on its buttons), on the Accent Color in its text colour: every plain
   * icon on a background one colour, as its text, unless Icon is split from it. Nothing is laid over another
   * colour; coloured icons (a layer's kind, a warning) stay as they are. */
  if (g_applied && (tint == IconTint::Plain || tint == IconTint::Accent)) {
    const ThemeColors &t = preferences().theme;
    if (rgb == (t.text_off & 0xFFFFFF) && rgb != (t.text & 0xFFFFFF)) {
      return ui_rgb(UiColor::AreaIconOff);
    }
    if (rgb == (t.text & 0xFFFFFF) || theme_icon_grey(rgb)) {
      return ui_rgb(tint == IconTint::Accent ? UiColor::TextOnAccent : UiColor::Icon);
    }
    return rgb;
  }
  /* A toolbar picture's white parts are drawn in the toolbar's Icon (its pale parts take it by how white they are). */
  const unsigned int over = ui_rgb(tint == IconTint::ToolbarPicked ? UiColor::ToolbarIconPicked : UiColor::ToolbarIcon);
  if (!g_applied || over == 0xFFFFFF) {
    return rgb;
  }
  const int r = int((rgb >> 16) & 0xff), g = int((rgb >> 8) & 0xff), b = int(rgb & 0xff);
  /* Laid on every colour, the more the closer it is to white: by how much white it holds (its least channel), so white
   * takes it all the way, pale colours nearly, strong ones a little and black not at all. */
  const float white = float(std::min({r, g, b})) / 255.0f;
  const auto c = [white](int v, unsigned int to) {
    const float f = 1.0f - white + white * float(to & 0xff) / 255.0f;
    return unsigned(std::clamp(std::lround(float(v) * f), 0l, 255l));
  };
  return c(r, over >> 16) << 16 | c(g, over >> 8) << 8 | c(b, over);
}

unsigned int theme_path_hue(unsigned int rgb)
{
  rgb &= 0xFFFFFF;
  Hsv c = rgb_hsv(rgb);
  if (c.s < 0.06f) {
    return rgb;
  }
  const Hsv path = rgb_hsv(preferences().path_color & 0xFFFFFF);
  if (path.s < 0.06f) {
    c.s = 0.0f;
  }
  else {
    c.h = path.h;
  }
  return hsv_rgb(c);
}

bool theme_dark()
{
  return g_dark;
}

ImFont *theme_font_mono()
{
  return g_font_mono;
}

ImFont *theme_font_bold()
{
  return g_font_bold;
}

/* The app's round arrows (scripts/icons/arrow_down.svg, arrow_right.svg, arrow_up.svg, arrow_left.svg) where ImGui
 * would draw its sharp triangle: as wide as that, centred where it is, on whole pixels. */
static bool round_arrow(ImDrawList *dl, ImVec2 pos, ImU32 col, int dir, float scale)
{
  const char *name = dir == ImGuiDir_Down    ? "arrow_down"
                     : dir == ImGuiDir_Right ? "arrow_right"
                     : dir == ImGuiDir_Up    ? "arrow_up"
                     : dir == ImGuiDir_Left  ? "arrow_left"
                                             : nullptr;
  if (name == nullptr) {
    return false;
  }
  const float h = dl->_Data->FontSize;
  const float size = std::max(1.0f, std::round(h * 0.9f * scale));
  const ImVec2 center(pos.x + h * 0.5f, pos.y + h * 0.5f * scale);
  return ui_icon(dl, name, ImVec2(std::round(center.x - size * 0.5f), std::round(center.y - size * 0.5f)), size, col);
}

/* The x icon in place of ImGui's crossed lines, its arms as long as ImGui's (`extent` from the middle; the icon's
 * arms reach 3.25 of its 16 across). */
CheckIconRect check_icon_rect(float x, float y, float size)
{
  /* The icon's mark is 12 of its 16 units wide with its round ends, as ImGui's own mark fills its square: drawn at a
   * whole number of pixels from a whole pixel, centred on the square. */
  CheckIconRect r;
  r.size = std::max(1.0f, std::round(size * 16.0f / 12.0f));
  r.x = std::round(x + (size - r.size) * 0.5f);
  r.y = std::round(y + (size - r.size) * 0.5f);
  return r;
}

static bool icon_check(ImDrawList *dl, ImVec2 pos, ImU32 col, float size)
{
  const CheckIconRect r = check_icon_rect(pos.x, pos.y, size);
  /* A ticked box's mark (in CheckMark's colour) sits on the Accent Color; a menu item's (the text's) on the menu. */
  const IconOnScope icon_on(col == ImGui::GetColorU32(ImGuiCol_CheckMark) ? IconOn::Accent : IconOn::Plain);
  return ui_icon(dl, "check", ImVec2(r.x, r.y), r.size, col);
}

static bool icon_cross(ImDrawList *dl, ImVec2 center, ImU32 col, float extent)
{
  const float size = std::max(1.0f, std::round(extent * 16.0f / 3.25f));
  return ui_icon_centered(dl, "remove", ImVec2(center.x + 0.5f, center.y + 0.5f), size, col);
}

void theme_shades_apply()
{
  const ThemeColors &t = preferences().theme;
  ui_colors_apply(t);
  g_dark = !theme_kind_light(t.kind);
  g_applied = true;
}

void theme_apply(float ui_scale)
{
  const ThemeColors &t = preferences().theme;
  theme_shades_apply();
  GOAnimRenderArrow = round_arrow;
  GOAnimRenderCross = icon_cross;
  GOAnimRenderCheck = icon_check;
  /* Widget text: its shadow black at half the text's opacity, a pixel under it (shadow 1, shady -1). Dark text (a
   * light theme) has none. */
  GOAnimTextShadowAlpha = t.text_shadow && g_dark ? 0.5f : 0.0f;
  GOAnimTextShadowOffset = std::max(1.0f, std::round(ui_scale));
  /* Font Weight: a typeface's Bold has strokes about 0.3 of a pixel thicker on each side than its Regular at the
   * interface's 11 pixel em, its Thin as much thinner; 100 to 900 in steps of that per 300. The glyphs made at the
   * old weight are let go of, to be made again. */
  const float weight = font_weight_pixels(t.font_weight);
  const float spacing = letter_spacing_pixels(t.letter_spacing);
  const int weight_value = std::clamp(t.font_weight, FONT_WEIGHT_MIN, FONT_WEIGHT_MAX);
  if (weight != GOAnimFontWeight || spacing != GOAnimLetterSpacing || weight_value != GOAnimFontWeightValue) {
    GOAnimFontWeight = weight;
    GOAnimFontWeightValue = weight_value;
    GOAnimLetterSpacing = spacing;
    ImGuiIO &io = ImGui::GetIO();
    if (io.Fonts != nullptr) {
      ImFontAtlasBuildDiscardBakes(io.Fonts, 0);
    }
  }
  /* Hinting and Subpixel Anti-Aliasing: every font's sources take the new flags, and the loader is set again (by way
   * of another, as setting the same one does nothing) so each font is opened again with them and its glyphs made
   * again. */
  const unsigned hint_flags = font_hinting_flags(t.font_hinting);
  if (hint_flags != g_hint_flags || t.subpixel_aa != GOAnimSubpixel) {
    g_hint_flags = hint_flags;
    GOAnimSubpixel = t.subpixel_aa;
    ImFontAtlas *atlas = ImGui::GetIO().Fonts;
    if (atlas != nullptr && !atlas->Fonts.empty() && !atlas->Locked) {
      for (ImFont *font : atlas->Fonts) {
        for (ImFontConfig *src : font->Sources) {
          src->FontLoaderFlags = hint_flags;
        }
      }
      atlas->SetFontLoader(ImFontAtlasGetFontLoaderForStbTruetype());
      atlas->SetFontLoader(ImGuiFreeType::GetFontLoader());
    }
  }
  if (t.font != g_font_ui_name || g_font_ui == nullptr) {
    ImFont *font = theme_font(t.font);
    g_font_ui = font != nullptr ? font : g_fonts_loaded["Inter"];
    g_font_ui_name = t.font;
    ImGui::GetIO().FontDefault = g_font_ui;
  }
  ImGuiStyle style;
  ImVec4 *c = style.Colors;

  /* The few colours set, and the named colours worked out from them (ui/ui_colors_list.hh). */
  const auto named = [](UiColor color, float alpha = 1.0f) { return rgb(ui_rgb(color), alpha); };
  const ImVec4 blue = rgb(t.selected);

  c[ImGuiCol_Text] = rgb(t.text);
  c[ImGuiCol_TextDisabled] = rgb(t.text_off);
  c[ImGuiCol_WindowBg] = rgb(t.area);
  c[ImGuiCol_ChildBg] = rgb(t.area, 0.0f);
  c[ImGuiCol_PopupBg] = rgb(t.popup, 0.97f);
  c[ImGuiCol_Border] = named(UiColor::Border);
  c[ImGuiCol_BorderShadow] = rgb(0x000000, 0.0f);
  c[ImGuiCol_FrameBg] = rgb(t.button);
  c[ImGuiCol_FrameBgHovered] = named(UiColor::ButtonHover);
  c[ImGuiCol_FrameBgActive] = named(UiColor::FieldPressed);
  c[ImGuiCol_TitleBg] = rgb(t.bar);
  c[ImGuiCol_TitleBgActive] = rgb(t.bar);
  c[ImGuiCol_TitleBgCollapsed] = rgb(t.bar);
  c[ImGuiCol_MenuBarBg] = rgb(t.bar);
  c[ImGuiCol_ScrollbarBg] = rgb(t.area, 0.0f);
  c[ImGuiCol_ScrollbarGrab] = rgb(t.button);
  c[ImGuiCol_ScrollbarGrabHovered] = named(UiColor::ButtonHover);
  c[ImGuiCol_ScrollbarGrabActive] = named(UiColor::ScrollbarPressed);
  c[ImGuiCol_CheckMark] = named(UiColor::CheckMark);
  /* A ticked box in the selection colour, as a switched-on button. */
  c[ImGuiCol_CheckboxSelectedBg] = named(UiColor::AccentButtonsFill);
  c[ImGuiCol_SliderGrab] = named(UiColor::AccentSlidersFill);
  c[ImGuiCol_SliderGrabActive] = named(UiColor::SliderPressed);
  c[ImGuiCol_Button] = rgb(t.button);
  c[ImGuiCol_ButtonHovered] = named(UiColor::ButtonHover);
  c[ImGuiCol_ButtonActive] = named(UiColor::ButtonPressed);
  /* Panel headers and selectable rows. */
  c[ImGuiCol_Header] = rgb(t.panel);
  c[ImGuiCol_HeaderHovered] = named(UiColor::PanelHover);
  c[ImGuiCol_HeaderActive] = named(UiColor::ButtonPressed);
  c[ImGuiCol_Separator] = named(UiColor::Border);
  c[ImGuiCol_SeparatorHovered] = blue;
  c[ImGuiCol_SeparatorActive] = blue;
  c[ImGuiCol_ResizeGrip] = rgb(0x000000, 0.0f);
  c[ImGuiCol_ResizeGripHovered] = rgb(t.selected, 0.5f);
  c[ImGuiCol_ResizeGripActive] = blue;
  /* Area tabs (wcol_tab). */
  c[ImGuiCol_Tab] = rgb(t.bar);
  c[ImGuiCol_TabHovered] = rgb(t.panel);
  c[ImGuiCol_TabSelected] = rgb(t.area);
  c[ImGuiCol_TabSelectedOverline] = rgb(t.area);
  c[ImGuiCol_TabDimmed] = rgb(t.bar);
  c[ImGuiCol_TabDimmedSelected] = rgb(t.area);
  c[ImGuiCol_TabDimmedSelectedOverline] = rgb(t.area);
  c[ImGuiCol_DockingPreview] = rgb(t.selected, 0.5f);
  /* The dark gap between areas. */
  c[ImGuiCol_DockingEmptyBg] = rgb(t.gap);
  c[ImGuiCol_TableHeaderBg] = rgb(t.panel);
  c[ImGuiCol_TableBorderStrong] = named(UiColor::Border);
  c[ImGuiCol_TableBorderLight] = named(UiColor::Border);
  c[ImGuiCol_TableRowBg] = rgb(0x000000, 0.0f);
  c[ImGuiCol_TableRowBgAlt] = rgb(g_dark ? 0xffffff : 0x000000, 0.03f);
  c[ImGuiCol_TextSelectedBg] = rgb(t.selected, 0.6f);
  c[ImGuiCol_NavCursor] = named(UiColor::Focus);
  c[ImGuiCol_TextLink] = named(UiColor::AreaAccent);
  c[ImGuiCol_ModalWindowDimBg] = rgb(0x000000, 0.4f);

  /* Widgets: roundness 0.2 of a ~20 px widget, tight spacing, no window borders. */
  style.WindowRounding = UI_WINDOW_ROUNDING;
  style.ChildRounding = 0.0f;
  style.FrameRounding = 4.0f;
  style.PopupRounding = 4.0f;
  style.GrabRounding = 4.0f;
  style.TabRounding = 4.0f;
  style.ScrollbarRounding = 8.0f;
  style.WindowBorderSize = 0.0f;
  style.FrameBorderSize = 0.0f;
  style.PopupBorderSize = 1.0f;
  /* High contrast: the Contrast Border round every button, field, pop-up and child window, and between things. */
  if (theme_kind_contrast(t.kind)) {
    const ImVec4 rim = named(UiColor::ContrastBorder);
    c[ImGuiCol_Border] = rim;
    c[ImGuiCol_Separator] = rim;
    c[ImGuiCol_TableBorderStrong] = rim;
    c[ImGuiCol_TableBorderLight] = rim;
    style.FrameBorderSize = 1.0f;
    style.ChildBorderSize = 1.0f;
    style.TabBorderSize = 1.0f;
  }
  style.WindowPadding = ImVec2(8, 8);
  style.FramePadding = ImVec2(6, 3);
  style.ItemSpacing = ImVec2(6, 4);
  style.ItemInnerSpacing = ImVec2(4, 4);
  style.IndentSpacing = 14.0f;
  style.ScrollbarSize = 10.0f;
  style.GrabMinSize = 8.0f;
  style.WindowMenuButtonPosition = ImGuiDir_None;

  style.ScaleAllSizes(ui_scale);
  /* Rows UI_FRAME_HEIGHT tall whatever the font's size (set after the scaling, which rounds paddings down). */
  style.FramePadding.y = (UI_FRAME_HEIGHT - UI_FONT_SIZE) * 0.5f * ui_scale;
  style.FontSizeBase = UI_FONT_SIZE;
  style.FontScaleDpi = ui_scale;

  /* Where each of the style's colours comes from, for Find Colours Under Pointer. */
  {
    int src[ImGuiCol_COUNT];
    std::fill(std::begin(src), std::end(src), -1);
    const auto main = [](int m) { return UI_SOURCE_MAIN + m; };
    const int border = int(theme_kind_contrast(t.kind) ? UiColor::ContrastBorder : UiColor::Border);
    src[ImGuiCol_Text] = main(UI_MAIN_TEXT);
    src[ImGuiCol_TextDisabled] = main(UI_MAIN_TEXT_OFF);
    for (const int i : {ImGuiCol_WindowBg, ImGuiCol_ChildBg, ImGuiCol_ScrollbarBg, ImGuiCol_TabSelected,
                        ImGuiCol_TabSelectedOverline, ImGuiCol_TabDimmedSelected, ImGuiCol_TabDimmedSelectedOverline})
    {
      src[i] = main(UI_MAIN_AREA);
    }
    for (const int i : {ImGuiCol_Header, ImGuiCol_TabHovered, ImGuiCol_TableHeaderBg}) {
      src[i] = main(UI_MAIN_PANEL);
    }
    for (const int i : {ImGuiCol_TitleBg, ImGuiCol_TitleBgActive, ImGuiCol_TitleBgCollapsed, ImGuiCol_MenuBarBg,
                        ImGuiCol_Tab, ImGuiCol_TabDimmed})
    {
      src[i] = main(UI_MAIN_BAR);
    }
    src[ImGuiCol_DockingEmptyBg] = main(UI_MAIN_GAP);
    src[ImGuiCol_PopupBg] = main(UI_MAIN_POPUP);
    for (const int i : {ImGuiCol_FrameBg, ImGuiCol_ScrollbarGrab, ImGuiCol_Button}) {
      src[i] = main(UI_MAIN_BUTTON);
    }
    src[ImGuiCol_CheckboxSelectedBg] = int(UiColor::AccentButtonsFill);
    src[ImGuiCol_SliderGrab] = int(UiColor::AccentSlidersFill);
    for (const int i : {ImGuiCol_SeparatorHovered, ImGuiCol_SeparatorActive, ImGuiCol_ResizeGripHovered, ImGuiCol_ResizeGripActive,
                        ImGuiCol_DockingPreview, ImGuiCol_TextSelectedBg})
    {
      src[i] = main(UI_MAIN_SELECTED);
    }
    for (const int i : {ImGuiCol_Border, ImGuiCol_Separator, ImGuiCol_TableBorderStrong, ImGuiCol_TableBorderLight}) {
      src[i] = border;
    }
    for (const int i : {ImGuiCol_FrameBgHovered, ImGuiCol_ScrollbarGrabHovered, ImGuiCol_ButtonHovered}) {
      src[i] = int(UiColor::ButtonHover);
    }
    src[ImGuiCol_FrameBgActive] = int(UiColor::FieldPressed);
    src[ImGuiCol_ScrollbarGrabActive] = int(UiColor::ScrollbarPressed);
    src[ImGuiCol_CheckMark] = int(UiColor::CheckMark);
    src[ImGuiCol_SliderGrabActive] = int(UiColor::SliderPressed);
    src[ImGuiCol_ButtonActive] = int(UiColor::ButtonPressed);
    src[ImGuiCol_HeaderActive] = int(UiColor::ButtonPressed);
    src[ImGuiCol_HeaderHovered] = int(UiColor::PanelHover);
    colour_sample_mark_style(style.Colors, src, ImGuiCol_COUNT);
  }

  ImGui::GetStyle() = style;
}

}  // namespace oanim
