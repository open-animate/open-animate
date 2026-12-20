#pragma once

/* The interface's colours as Preferences keeps them (Themes): the few a person sets, from which every shade the
 * interface draws is worked out (ui/theme.cc), and the overlay colours that go with them. Plain data, so the asset
 * library's preferences can hold it without the interface. */

#include <cstdint>
#include <map>
#include <string>
#include <vector>

namespace oanim {

/* The Font Weight slider's ends. */
inline constexpr int FONT_WEIGHT_MIN = 100;
inline constexpr int FONT_WEIGHT_MAX = 900;
/* The Letter Spacing slider's ends, percent of the font's size. */
inline constexpr int LETTER_SPACING_MIN = -10;
inline constexpr int LETTER_SPACING_MAX = 30;
/* Hinting: how far letters are moved onto the pixel grid. None keeps their shapes exactly (softest); Slight snaps
 * only heights; Full snaps stems and widths too (sharpest, least like the font); Auto follows the font's own
 * instructions where it has them. */
enum FontHinting { FONT_HINTING_NONE = 0, FONT_HINTING_SLIGHT = 1, FONT_HINTING_FULL = 2, FONT_HINTING_AUTO = 3 };
inline constexpr const char *FONT_HINTING_NAMES[] = {"None", "Slight", "Full", "Auto"};

/* Parts on Accent: an icon's coloured parts on the picked tool's tile kept, or drawn in Toolbar Icon Picked. */
enum PartsOnAccent { PARTS_KEEP_COLOURS = 0, PARTS_FOLLOW_ON_ACCENT = 1 };
/* What a rim (an icon's, a key's) is drawn in: its set colour (Icon Rim, Key Rim), or the thing's own colour darker. */
enum RimColour { RIM_SET_COLOUR = 0, RIM_OWN_DARKER = 1 };
inline constexpr const char *PARTS_ON_ACCENT_KEYS[] = {"keep", "follow"};
inline constexpr const char *RIM_COLOUR_KEYS[] = {"set", "own_darker"};

/* Which kind of theme: what the named colours' defaults are worked out for (ui/ui_colors_list.hh), and whether
 * buttons, fields and panels get the Contrast Border. */
enum ThemeKind { THEME_DARK = 0, THEME_LIGHT = 1, THEME_HC_DARK = 2, THEME_HC_LIGHT = 3 };
inline constexpr const char *THEME_KIND_NAMES[] = {"Dark", "Light", "High Contrast Dark", "High Contrast Light"};
inline constexpr const char *THEME_KIND_KEYS[] = {"dark", "light", "hc_dark", "hc_light"};
inline constexpr bool theme_kind_light(int kind)
{
  return kind == THEME_LIGHT || kind == THEME_HC_LIGHT;
}
inline constexpr bool theme_kind_contrast(int kind)
{
  return kind == THEME_HC_DARK || kind == THEME_HC_LIGHT;
}

struct ThemeColors {
  int kind = THEME_DARK;
  uint32_t text = 0xE6E6E6;
  uint32_t text_off = 0x8C8C8C;
  uint32_t area = 0x303030;
  uint32_t panel = 0x3D3D3D;
  uint32_t bar = 0x1D1D1D;
  uint32_t gap = 0x161616;
  uint32_t popup = 0x181818;
  /* Buttons, number fields, checkboxes and dropdowns. */
  uint32_t button = 0x545454;
  /* Where text is typed, and a button while pressed. */
  uint32_t typed = 0x1D1D1D;
  uint32_t selected = 0x4772B3;
  /* Each kind of layer's icon (Layers editor) and kind tab (Properties). */
  uint32_t layer_vector = 0x00D4A3;
  uint32_t layer_raster = 0xCC6670;
  uint32_t layer_bone = 0xB48CF2;
  /* Icons and lines for what belongs to every layer rather than one kind: Properties' Layer, Masking and Modifiers
   * tabs, references in the Layers editor (as links), and keys' interpolation curves (a step lighter). */
  uint32_t accent = 0x74A2FF;
  /* "Inter" (comes with the app), a font installed on this computer by its family name, or a .ttf/.otf path. */
  std::string font = "Inter";
  /* How heavy the interface's letters are, 100 (thin) to 900 (black), 400 the font as it is: drawn thicker or
   * thinner (`GOAnimFontWeight`), so every font has every weight. */
  int font_weight = 400;
  /* Room added between letters, a share of the font's size in percent (below 0, closer). */
  int letter_spacing = 0;
  int font_hinting = FONT_HINTING_SLIGHT;
  /* Letters drawn with the screen's red, green and blue parts as three thinner columns (for RGB-striped screens):
   * sharper sideways, with coloured fringes. */
  bool subpixel_aa = false;
  bool text_shadow = true;
  /* Icon Rim: how strong the rim a pixel round an icon is, percent, drawn only round an icon hard to see on what it
   * sits on (lighter than it, under 3:1); 0 draws none. Older themes' Icon Shadow switch is 0 or 100. */
  float icon_rim = 100.0f;
  /* Its colour: Icon Rim, or each icon's own colours (each coloured part its own) darker by `icon_rim_darker` percent
   * (mixed toward black in OKLab, so the hue stays). The timeline's keys the same, Key Rim or each key's fill. */
  int icon_rim_colour = RIM_SET_COLOUR;
  float icon_rim_darker = 45.0f;
  int key_rim_colour = RIM_SET_COLOUR;
  float key_rim_darker = 45.0f;
  /* Icon parts (the coloured parts of the toolbar's pictures, `icon.part.*` and `weight.*`): how colourful, percent
   * (OKLab chroma; 0 grey, above 100 stronger); each kept 3:1 from the toolbar's tile (Keep Parts Readable); and on
   * the picked tool's tile kept as they are or drawn in Toolbar Icon Picked (Parts on Accent). */
  float icon_saturation = 100.0f;
  bool parts_readable = true;
  int parts_on_accent = PARTS_KEEP_COLOURS;
  /* Colour-blind friendly: the meaning colours' and weight colours' bases told apart by lightness as well as hue
   * (Error and Good no longer only red and green), `COLOUR_BLIND` in ui/ui_colors.cc. */
  bool colour_blind = false;
  /* How far quiet and faint text and icons are from their background toward the surface's Text or Icon, percent
   * (OKLab), the same on every surface (ui_colors_list.hh's surface roles). Off's share is where Greyed sits between
   * Area and Text (`theme_off_strength`). */
  float quiet_strength = 89.4f;
  float faint_strength = 41.2f;
  /* State layers: a surface under the pointer, pressed or dragged is its State Layer colour laid on it at these
   * shares, percent (OKLab); a picked thing under the pointer its On Accent on its Accent Fill. One rule for every
   * surface, light or dark (`theme_strengths` in ui/ui_colors.hh lists them all). */
  float hover_strength = 9.0f;
  float press_strength = 12.0f;
  float drag_strength = 25.0f;
  float picked_hover_strength = 10.0f;
  /* Named colours (ui/ui_colors.hh) changed one by one, by name, each as a rule (ui/color_rules.hh: "#RRGGBB",
   * "{text.quiet}", "mix(...)"); a name with * in it changes every colour whose name fits it that has no change of
   * its own. The rest take their defaults. */
  std::map<std::string, std::string> named;
  bool operator==(const ThemeColors &) const = default;
};

/* The viewport's overlay colours a theme sets (the lighter and darker steps a wire or path takes where it is hard to
 * see are worked out from them). */
struct OverlayColors {
  uint32_t point_selected = 0xFF8C00;
  uint32_t wire = 0x919191;
  uint32_t handle = 0xFF9D9D;
  uint32_t handle_selected = 0xFF3737;
  uint32_t path = 0x4D9191;
  uint32_t path_handle = 0xC3A6FF;
  uint32_t path_handle_selected = 0x9B6BFF;
  bool operator==(const OverlayColors &) const = default;
};

/* The preset of the plain dark colours. */
inline constexpr const char *THEME_GREY_PRESET = "Grey";

/* A theme preset: colours saved under a name. The app's own (Default, Light, Site, Grey) can't be deleted. */
struct ThemePreset {
  std::string name;
  ThemeColors colors;
  OverlayColors overlay;
  bool builtin = false;
};

/* The plain colours, nothing changed one by one: the dark ones as declared above, and light ones to match. What imported
 * themes, themes made from colours and the contrast themes start from, whatever Default and Light are. */
const ThemePreset &theme_plain(bool light);

/* The presets that come with the app, Default first. */
const std::vector<ThemePreset> &theme_presets_builtin();

}  // namespace oanim
