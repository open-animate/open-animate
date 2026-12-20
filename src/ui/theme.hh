#pragma once

/* The default theme applied to Dear ImGui: dark greys with a blue accent. Its colours are ported from Blender's
 * `release/datafiles/userdef/userdef_default_theme.c` (GPL-2.0-or-later). */

#include <cstdint>
#include <string>
#include <vector>

#include "ui/ui_colors.hh"

struct ImFont;

namespace oanim {

/* Base font size in pixels at 100% interface scale, as ImGui measures it (ascent to descent): Inter's, whose
 * em is then 11 pixels (11 points at 72 dpi). */
inline constexpr float UI_FONT_SIZE = 11.0f * (1984.0f + 494.0f) / 2048.0f;
/* A field's height (the font and its frame padding), kept from the Segoe UI days so rows don't move. */
inline constexpr float UI_FRAME_HEIGHT = 21.0f;
/* Corner radius of floating windows (Preferences, Brush Settings, an editor dragged out, the prompts) at 100% scale:
 * the menus', buttons' and fields', so the app has one corner. Docked areas take their host's, square, and tooltips the
 * menus' (the ImGui patches in Dependencies.cmake). The splash keeps its own, rounder (ROUNDING in src/wm/splash.cc). */
inline constexpr float UI_WINDOW_ROUNDING = 4.0f;

/* Loads the interface and monospace fonts. Call once after creating the ImGui context. */
void theme_load_fonts();
/* Monospace font for the text editor and console. */
ImFont *theme_font_mono();
/* The UI font in bold (Segoe UI Bold), for a title line. */
ImFont *theme_font_bold();
/* Resets the ImGui style to the theme in Preferences (Themes) at the given interface scale, loading its font if it
 * changed. */
void theme_apply(float ui_scale);
/* The named colours (ui/ui_colors.hh) and the theme's kind, from the preferences' theme: the part of theme_apply that
 * needs no ImGui. */
void theme_shades_apply();
/* How a font file's letters are fitted to the interface when loaded: `scale`, their size, so its capitals are as tall
 * as Inter's; `shift`, how far down they move (a share of the line) so the capitals' middle is the line's middle.
 * Inter's are 1 and 0, and so are those of a file that can't be read or gives no capital height (OS/2 before 2). */
struct FontFit {
  float scale = 1.0f;
  float shift = 0.0f;
};
FontFit font_fit(const std::string &path);
/* How far (pixels at the interface's font size) the letters' strokes grow on each side at a Font Weight (100 to 900,
 * 400 the font as it is; below 400 they shrink). */
float font_weight_pixels(int weight);
/* One letter of a font file made as the interface makes it, at a Font Weight and Letter Spacing, in an atlas of its
 * own (works in a background run): how far it advances, its ink (coverage summed, in pixels) and how much of that
 * ink is solid (pixels at least 80% covered over those covered at all), for tests. */
struct GlyphProbe {
  bool found = false;
  float advance = 0.0f, ink = 0.0f, solid_share = 0.0f;
  /* The font has a weight axis (set to the weight) and how far its outline was grown besides. */
  bool weight_axis = false;
  float grown = 0.0f;
  /* The most a pixel's three thirds' coverages differ (0 for a grey glyph; above it, made per third). */
  float fringe = 0.0f;
};
/* Where the check icon (scripts/icons/check.svg) is drawn for a check mark ImGui would draw in the `size` square at
 * x, y: its top-left corner and size, whole pixels. */
struct CheckIconRect {
  float x = 0.0f, y = 0.0f, size = 0.0f;
};
CheckIconRect check_icon_rect(float x, float y, float size);
GlyphProbe font_glyph_probe(const std::string &path, int weight, int spacing, unsigned codepoint,
                            int hinting = 1, bool subpixel = false, float gamma = -1.0f, bool snap = true);
/* A shade of the Accent Color (Themes > Buttons and Fields, ThemeColors::selected) the default theme draws as
 * `default_rgb` (0xRRGGBB): turned, strengthened and lightened by as much as the Accent Color is from the default's
 * blue, so a darker row or a lighter frame stays that much darker or lighter. The default theme gets it as it is. */
unsigned int theme_accent_shade(unsigned int default_rgb, int alpha = 255);
/* Which of the theme's icon colours is laid on an icon: Icon (panels and buttons), Icon on Accent, Toolbar Icon or
 * Toolbar Icon Picked (the picked tool's tile). */
enum class IconTint { Plain, Accent, Toolbar, ToolbarPicked };
/* An icon's colour (0xRRGGBB) as the theme draws it: one in the Text or Greyed colour taking Icon Text's or Icon Off's,
 * then `tint`'s colour laid on, the more the closer the icon is to white (white all the way, black not at all). */
unsigned int theme_icon_white(unsigned int rgb, IconTint tint);
/* The Accent Color as drawn (0xRRGGBB). */
unsigned int theme_accent_rgb();
/* Whether an icon of colour `icon_rgb` on `back_rgb` gets the theme's Icon Rim: lighter than it and under 3:1 (never
 * with the rim's strength at 0). */
bool theme_icon_shadowed(unsigned int icon_rgb, unsigned int back_rgb);
/* `rgb` darker by `percent` (0-100) of its OKLab lightness, its hue and colourfulness kept (color_darker): a rim in a
 * thing's own colour. */
unsigned int theme_rim_darker(unsigned int rgb, float percent);
/* How much darker than an icon its rim is with Rim Colour Own Colour, percent: Darker By times Icon Rim's strength (the
 * rim solid, its strength how far it goes from the icon's colour). */
float theme_icon_rim_darker();
/* The share of the icon's opacity its rim is drawn at: Icon Rim's strength of the 40% it was first drawn at. */
float theme_icon_rim_share();
/* An icon's rim as laid on `back_rgb` round an icon of `icon_rgb` (0xRRGGBB, opaque), the icon `alpha` opaque: Icon
 * Rim at its share, or with Rim Colour Own Colour the icon's colour theme_icon_rim_darker() darker, solid. */
unsigned int theme_icon_rim_on(unsigned int icon_rgb, unsigned int back_rgb, float alpha = 1.0f);
/* The rim round a timeline key or breakdown filled with `fill` (as ImGui takes it): Key Rim at `fade` of its opacity,
 * or with Key Rim Colour Own Colour the fill darker, as see-through as the fill. */
unsigned int theme_key_rim(unsigned int fill, float fade = 1.0f);
/* A motion path icon's colour (`rgb`, as drawn) turned to the hue of the theme's motion paths (Preferences' Path
 * colour), its own lightness and strength kept; greys stay grey, and a grey path greys it. */
unsigned int theme_path_hue(unsigned int rgb);
/* A readability pair as the theme draws it now: the foreground (a see-through one laid on its background, an icon part
 * as Keep Parts Readable draws it), its background, what it is read against (the background, or an icon's rim where
 * one is drawn), the contrast (WCAG 2) and whether it reaches the pair's ratio. Check Theme lists them. */
struct ThemeReadable {
  const UiReadablePair *pair = nullptr;
  uint32_t fore = 0, back = 0, against = 0;
  float contrast = 21.0f;
  bool rim = false;
  bool passes = true;
};
ThemeReadable theme_readable(const UiReadablePair &pair);
std::vector<ThemeReadable> theme_check();
/* Where text is typed: the theme's Text Field colour, a step lighter hovered. */
unsigned int theme_text_field(bool hovered);
/* Whether the theme's text is light (a dark theme). */
bool theme_dark();
/* The font families offered by name (the app's Inter first, then common ones installed with Windows). */
const char *const *theme_fonts(int *r_count);

}  // namespace oanim
