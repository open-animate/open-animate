#pragma once

/* The interface's colours by name: every colour drawn by hand (a list's rows, a toolbar tile, the timeline's grid) is
 * one of these, worked out from the theme each time it is applied (theme_shades_apply) and changeable one by one in
 * Preferences' All Colours. Their names, descriptions and defaults are in ui_colors_list.hh. */

#include <cstdint>
#include <string>
#include <vector>

#include "ui/color_rules.hh"
#include "ui/theme_colors.hh"

namespace oanim {

enum class UiColor : int {
#define UI_COLOR(id, name, description, dark, light) id,
#include "ui/ui_colors_list.hh"
#undef UI_COLOR
  Count
};

inline constexpr int UI_COLOR_COUNT = int(UiColor::Count);

/* A named colour as the theme in use has it, 0xRRGGBB, and its opacity (0-255). */
uint32_t ui_rgb(UiColor color);
int ui_alpha(UiColor color);
/* The same as ImGui takes it (ImU32), with `alpha` (times its own opacity). */
unsigned int ui_col(UiColor color, int alpha = 255);
/* Its name ("list.row_alt") and what it colours. */
const char *ui_color_name(UiColor color);
const char *ui_color_description(UiColor color);
/* The Contrast Border (ImU32) in a high contrast theme, `otherwise` in the others: for outlines drawn by hand. */
unsigned int ui_contrast_border_or(unsigned int otherwise);
/* `on` (ImU32) in a high contrast theme, `otherwise` in the others: words and icons on a picked row, a switched-on button or a
 * slider's filled part, whose fill there is the system's highlight colour, not a shade the plain text shows on. */
unsigned int ui_contrast_or(UiColor on, unsigned int otherwise);
/* `text` (ImU32) as it shows on `fill`: black or white in a high contrast theme where it hardly would (a keyed field's own
 * tint, which is no colour of the system's). */
unsigned int ui_contrast_text(unsigned int fill, unsigned int text);
/* What marks selected `text` (ImU32) in a field of `fill`: `selected`, in a high contrast theme only as strong as leaves the
 * text showing on it. */
unsigned int ui_contrast_selection(unsigned int fill, unsigned int text, unsigned int selected);
/* The colour a name names (or named before, ui_colors_aliases.hh); false for a name that isn't one. */
bool ui_color_find(const std::string &name, UiColor *r_color);
/* A colour's name as it is now (an old name's new one), or `name` itself. */
std::string ui_color_name_now(const std::string &name);
/* What a named colour is in `theme` without any change of its own (ThemeColors::named) on it. */
uint32_t ui_color_default(UiColor color, const ThemeColors &theme);
RuleColor ui_color_default_rgba(UiColor color, const ThemeColors &theme);
/* Its default rule (ui_colors_list.hh) in a dark or light theme, and the rule it has in `theme` (its own change, a
 * wildcard change that fits it, or the default). */
const char *ui_color_rule_default(UiColor color, bool light);
std::string ui_color_rule(UiColor color, const ThemeColors &theme);
/* Whether `text` is a rule whose names all name colours (why not, in `r_error`), and what it gives in `theme`. */
bool ui_color_rule_check(const std::string &text, std::string *r_error = nullptr);
bool ui_color_rule_eval(const std::string &text, const ThemeColors &theme, RuleColor *r_color,
                        std::string *r_error = nullptr);
/* Works every named colour out from `theme`: its own change where it has one, else its default for the theme's kind. */
void ui_colors_apply(const ThemeColors &theme);

/* The theme's main colours, the ones named colours are worked out from (Preferences' Text, Panel, Accent Color...),
 * by number: what Preferences calls them, and each in a theme. */
inline constexpr int UI_MAIN_COUNT = 14;
inline constexpr int UI_MAIN_TEXT = 0, UI_MAIN_TEXT_OFF = 1, UI_MAIN_AREA = 2, UI_MAIN_PANEL = 3, UI_MAIN_BAR = 4,
                     UI_MAIN_GAP = 5, UI_MAIN_POPUP = 6, UI_MAIN_BUTTON = 7, UI_MAIN_TYPED = 8, UI_MAIN_SELECTED = 9;
const char *ui_main_label(int main);
/* The share (0-1) a surface's Off text and icons sit from its background toward its Text: where Greyed sits between
 * Area and Text in OKLab. */
float theme_off_strength(const ThemeColors &theme);

/* A theme's strengths, each a share in percent rules read as {strength.<key>} (Off is worked out, not kept). */
struct ThemeStrength {
  const char *key;   /* "quiet": the rule's {strength.quiet}, the saved "quiet_strength" */
  const char *label; /* Preferences' row */
  float ThemeColors::*member;
  const char *tip;
  /* Its default in a light theme (a dark one's is ThemeColors'): a light theme's State Layer is white, nearer its
   * surfaces, so it is laid on more strongly to show as much. */
  float light;
};
const std::vector<ThemeStrength> &theme_strengths();
/* Every strength `theme`'s kind starts with. */
void theme_strengths_kind_defaults(ThemeColors &theme);
/* What rules call it: {main.text}, {main.greyed}, ... */
const char *ui_main_name(int main);
uint32_t &ui_main_ref(ThemeColors &theme, int main);
/* The main colours a named colour is worked out from in `theme`: none when it has a change of its own there or is a
 * fixed colour. */
std::vector<int> ui_color_from(UiColor color, const ThemeColors &theme);
/* The named colours its rule in `theme` refers to directly. */
std::vector<int> ui_color_follows(UiColor color, const ThemeColors &theme);

/* Who follows whom in `theme`: each named colour's rule's named colours (`refs`) and main colours (`mains`), how many
 * rules name it (`followers`), and its place in All Colours' tree: under the first colour its rule names (`parent`),
 * else (-1) at a main colour's root or among the fixed. */
struct UiColorGraph {
  std::vector<std::vector<int>> refs, mains;
  std::vector<int> followers, parent;
};
UiColorGraph ui_color_graph(const ThemeColors &theme);
/* Whether `color` given the rule `text` would come back round to itself through the theme's other rules (Set refuses
 * it: a loop is left out as the theme is worked out). */
bool ui_color_rule_loops(UiColor color, const std::string &text, const ThemeColors &theme);
/* Every colour's name a wildcard name (`*.icon.off`) fits, as a theme's change by that key would reach them. */
std::vector<std::string> ui_colors_matching(const std::string &pattern);
/* A foreground, what it is drawn on (a rule: `{main.area}`) and the contrast WCAG 2 asks of it there (4.5 for words,
 * 3 for icons, lines and marks). Off and Faint ask none. */
struct UiReadablePair {
  UiColor fore;
  std::string back;
  float ratio;
  bool icon;
};
const std::vector<UiReadablePair> &ui_readable_pairs();
const UiReadablePair *ui_readable_pair(UiColor fore);
/* Fix's rule: the colour's rule in `theme` made readable on its background (`readable(rule, on back, ratio)`), or a
 * readable rule's ratio raised; empty for a colour with no background to read on. */
std::string ui_readable_fix_rule(UiColor fore, const ThemeColors &theme);

}  // namespace oanim
