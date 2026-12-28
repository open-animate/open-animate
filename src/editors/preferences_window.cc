#include "editors/preferences_window.hh"

#include <algorithm>
#include <cctype>
#include <cmath>
#include <cstdio>
#include <filesystem>
#include <fstream>
#include <functional>
#include <map>
#include <set>
#include <sstream>
#include <string>
#include <tuple>
#include <vector>

#include <SDL3/SDL_video.h>

#include "imgui.h"
#include "imgui_internal.h"

#include "anim/channel.hh"
#include "anim/timing_curve.hh"
#include "assets/asset_library.hh"
#include "assets/brush_presets.hh"
#include "assets/brushes.hh"
#include "assets/theme_import.hh"
#include "core/log.hh"
#include "editors/brush_editor.hh"
#include "editors/color_picker.hh"
#include "editors/ui.hh"
#include "ops/file_ops.hh"
#include "ops/operator.hh"
#include "ops/undo.hh"
#include "ui/colour_sample.hh"
#include "ui/icons.hh"
#include "ui/theme.hh"
#include "ui/ui_colors.hh"
#include "wm/context.hh"
#include "wm/file_dialog.hh"
#include "wm/keymap.hh"
#include "wm/pen_input.hh"
#include "wm/pen_wintab.hh"
#include "wm/remote.hh"
#include "wm/system_contrast.hh"

namespace oanim {

namespace fs = std::filesystem;

/* How Themes' rows call the system they follow. */
#ifdef _WIN32
#  define SYSTEM_LABEL "Windows"
#  define SYSTEM_OWN "Windows'"
#  define SYSTEM_ITSELF "Windows"
#else
#  define SYSTEM_LABEL "System"
#  define SYSTEM_OWN "the system's"
#  define SYSTEM_ITSELF "the system"
#endif

/* ------------------------------------------------------------------------------------------------
 * The window's state: where it is, its search, its own undo, a theme shown while its preset is hovered, the Keymap's
 * folds and the key being set. */

namespace {

struct KeyListen {
  std::string keymap;
  int index = -1;
};

struct State {
  bool started = false;
  /* The search down the left reaches every section but Themes, which has a search of its own at its top. */
  std::string search;
  std::string theme_search;
  bool only_changed = false;
  /* Themes > All Colours: every named colour listed, by name (0) or as the tree of what each follows (1). */
  bool all_colours = false;
  int all_view = 0;
  /* The rule editor (a row's Rule menu): the colour, its rule as typed, the colour name filter. */
  std::string rule_name;
  std::string rule_text;
  std::string rule_filter;
  bool rule_open_request = false;
  /* Check Theme's and Set Matching's windows. */
  bool check_open_request = false;
  bool matching_open_request = false;
  std::string match_pattern = "*.icon.off";
  std::string match_rule;
  /* New Theme From Colours: what it is made from. */
  bool new_theme_open_request = false;
  float new_base[4] = {0.19f, 0.19f, 0.21f, 1.0f};
  float new_accent[4] = {0.28f, 0.45f, 0.70f, 1.0f};
  float new_contrast = 50.0f;
  std::string new_name = "My Theme";
  /* Find Colours Under Pointer's pick, listed in place of a search; and while its colours are drawn, every row of
   * them shows. */
  bool picked = false;
  ColourPick pick;
  bool showing_pick = false;
  std::vector<std::string> pick_set_rows, pick_from_rows, pick_other_rows;
  std::map<std::string, bool> folds;
  /* Preferences open at a place (preferences_window_open). */
  bool open_requested = false;
  /* Closed from a script (preferences_window_close), as its x would. */
  bool close_requested = false;
  std::string outline_panel;
  double outline_until = 0.0;
  bool scroll_to_outline = false;
  /* The window's undo: every change a step, a burst of them (a slider dragged) one step. */
  std::vector<std::string> steps;
  int at = -1;
  std::string pending;
  double pending_since = 0.0;
  /* A theme preset shown while hovered in its dropdown, and what goes back when it isn't. */
  bool previewing = false;
  ThemeColors saved_theme;
  OverlayColors saved_overlay;
  /* The setting a right-click menu is open on. */
  std::string menu_row;
  bool menu_open_request = false;
  bool factory_confirm = false;
  std::string new_preset_name;
  /* Keymap. */
  KeyListen listen;
  /* Its button was drawn this frame, and is under the mouse. */
  bool listen_drawn = false, listen_hovered = false;
  std::set<std::string> km_open, km_global_open, km_expanded;
  std::string km_filter;
  bool km_by_key = false;
  /* The Try It pad: dabs (x, y as a share of the pad, width in pixels). */
  std::vector<std::vector<ImVec4>> pad_lines;
  std::string pad_read = "Draw with your pen";
  /* The window under the mouse or holding the keys (the last frame's), for preferences_window_key. */
  bool hovered = false, focused = false;
  /* The frame a shortcut being set was last given its keys. */
  int key_given = -100;
};

State g;

/* A setting as a row of the window: what it is called and says (for the search, its tooltip and menus), whether it
 * differs from its default (a colour from its theme preset's), how it goes back, and how it is drawn. */
struct Row {
  std::string id;
  std::string label;
  std::string name;
  std::string tip;
  std::string words;
  std::string py;
  std::string sub;
  bool colour = false;
  /* Rows with menus of their own (the curve, the pad, the keymap): no row menu. */
  bool own_menu = false;
  /* Shown only with Show All Colours on (Themes > All Colours), or among Changed Only's or a search's. */
  bool advanced = false;
  /* All Colours' tree, shown in place of its rows when it is viewed by what each follows. */
  bool tree = false;
  /* Its group (`sub`) starts folded. */
  bool sub_closed = false;
  /* The colour it sets, for Find Colours Under Pointer: a named colour or UI_SOURCE_MAIN + a main colour. */
  int source = -1;
  std::function<bool()> changed;
  std::function<void()> reset;
  std::function<void(const Row &)> draw;
};

struct Panel {
  std::string name;
  std::vector<Row> rows;
  bool no_header = false;
};

struct Section {
  const char *id;
  const char *name;
  int group;
  /* Its preferences in Python: oanim.context.preferences.<py_group>. */
  const char *py_group;
  std::vector<Panel> panels;
};

std::string lower(std::string s)
{
  for (char &c : s) {
    c = char(std::tolower(static_cast<unsigned char>(c)));
  }
  return s;
}

bool has_text(const std::string &in, const std::string &query_lower)
{
  return lower(in).find(query_lower) != std::string::npos;
}

ImU32 rgb_u32(uint32_t rgb, int alpha = 255)
{
  return IM_COL32((rgb >> 16) & 0xff, (rgb >> 8) & 0xff, rgb & 0xff, alpha);
}

void rgb_to_rgba(uint32_t rgb, float rgba[4])
{
  rgba[0] = float((rgb >> 16) & 0xff) / 255.0f;
  rgba[1] = float((rgb >> 8) & 0xff) / 255.0f;
  rgba[2] = float(rgb & 0xff) / 255.0f;
  rgba[3] = 1.0f;
}

uint32_t rgba_to_rgb(const float rgba[4])
{
  const auto byte = [](float v) { return uint32_t(std::lround(std::clamp(v, 0.0f, 1.0f) * 255.0f)); };
  return byte(rgba[0]) << 16 | byte(rgba[1]) << 8 | byte(rgba[2]);
}

/* WCAG's contrast between two colours (1 to 21). */
float contrast_ratio(uint32_t a, uint32_t b)
{
  const auto lum = [](uint32_t rgb) {
    const auto ch = [](uint32_t v) {
      const float c = float(v & 0xff) / 255.0f;
      return c <= 0.03928f ? c / 12.92f : std::pow((c + 0.055f) / 1.055f, 2.4f);
    };
    return 0.2126f * ch(rgb >> 16) + 0.7152f * ch(rgb >> 8) + 0.0722f * ch(rgb);
  };
  const float la = lum(a), lb = lum(b);
  return (std::max(la, lb) + 0.05f) / (std::min(la, lb) + 0.05f);
}

void changed_dot(const Row &r, float x, float cy);

void tip_for(const Row &row)
{
  if (!ImGui::IsItemHovered(ImGuiHoveredFlags_DelayNormal | ImGuiHoveredFlags_AllowWhenDisabled) || row.tip.empty()) {
    return;
  }
  ImGui::BeginTooltip();
  ImGui::PushTextWrapPos(ImGui::GetFontSize() * 30.0f);
  ImGui::TextUnformatted(row.tip.c_str());
  ImGui::PopTextWrapPos();
  if (preferences().python_tooltips && !row.py.empty()) {
    ImGui::TextDisabled("Python: %s", row.py.c_str());
  }
  ImGui::EndTooltip();
}

/* --- The theme's presets. ------------------------------------------------------------------------ */

const ThemePreset *preset_find(const std::string &name)
{
  return theme_preset_find(name);
}

/* What a colour is changed from: the picked preset's, or Default's when that preset is gone. */
const ThemePreset &preset_base()
{
  const ThemePreset *p = preset_find(preferences().theme_preset);
  return p ? *p : theme_presets_builtin().front();
}

void theme_changed(Context &C)
{
  if (C.wm) {
    C.wm->ui_scale_changed = true;
  }
}

/* Follow System: the preset for Windows' mode now, when it is on and Windows says which. */
void follow_system_now(Context &C)
{
  const SDL_SystemTheme system = SDL_GetSystemTheme();
  if (system != SDL_SYSTEM_THEME_UNKNOWN && theme_follow_system_apply(system == SDL_SYSTEM_THEME_DARK)) {
    theme_changed(C);
  }
}

/* Picks a preset, the one picked before keeping its changes for when it is picked again. */
/* Shows a preset while the pointer is on it in the list, or with none, puts back what was there. */
void preset_preview(Context &C, const ThemePreset *preset)
{
  Preferences &p = preferences();
  if (!preset && !g.previewing) {
    return;
  }
  if (preset && !g.previewing) {
    g.saved_theme = p.theme;
    g.saved_overlay = overlay_colors_of(p);
  }
  g.previewing = preset != nullptr;
  p.theme = preset ? preset->colors : g.saved_theme;
  overlay_colors_set(p, preset ? preset->overlay : g.saved_overlay);
  theme_changed(C);
}

void preset_apply(Context &C, const ThemePreset &p)
{
  /* The colours shown while pointing at it aren't changes to the preset it is picked over. */
  preset_preview(C, nullptr);
  /* Following Windows, a preset picked by hand becomes the one for the mode Windows is in. */
  Preferences &prefs = preferences();
  const SDL_SystemTheme system = SDL_GetSystemTheme();
  if (prefs.theme_follow_system && system != SDL_SYSTEM_THEME_UNKNOWN) {
    (system == SDL_SYSTEM_THEME_DARK ? prefs.theme_dark_preset : prefs.theme_light_preset) = p.name;
  }
  theme_preset_switch(p.name);
  theme_changed(C);
  preferences_save();
}

/* --- Rows of each kind. ------------------------------------------------------------------------- */

Row check_row(const std::string &heading, const std::string &name, bool Preferences::*flag, const std::string &tip,
              const std::string &py, std::function<void(bool)> after = {})
{
  Row r;
  r.label = heading;
  r.name = name;
  r.tip = tip;
  r.py = py;
  r.changed = [flag] { return preferences().*flag != Preferences{}.*flag; };
  r.reset = [flag, after] {
    preferences().*flag = Preferences{}.*flag;
    if (after) {
      after(preferences().*flag);
    }
    preferences_save();
  };
  r.draw = [heading, name, flag, after](const Row &row) {
    ui_checks_row(heading.c_str());
    if (ui_checkbox(name.c_str(), &(preferences().*flag))) {
      if (after) {
        after(preferences().*flag);
      }
      preferences_save();
    }
    tip_for(row);
  };
  return r;
}

Row slider_row(const std::string &label, float Preferences::*value, float lo, float hi, const char *format,
               const std::string &tip, const std::string &py, std::function<void()> after = {})
{
  Row r;
  r.label = r.name = label;
  r.tip = tip;
  r.py = py;
  r.changed = [value] { return preferences().*value != Preferences{}.*value; };
  r.reset = [value, after] {
    preferences().*value = Preferences{}.*value;
    if (after) {
      after();
    }
    preferences_save();
  };
  r.draw = [label, value, lo, hi, format, after](const Row &row) {
    ui_row_label(label.c_str());
    ImGui::SetNextItemWidth(-1.0f);
    float v = preferences().*value;
    if (ui_slider_float(("##" + label).c_str(), &v, lo, hi, format, ImGuiSliderFlags_AlwaysClamp, lo, hi)) {
      preferences().*value = v;
      if (after) {
        after();
      }
    }
    if (ImGui::IsItemDeactivatedAfterEdit()) {
      preferences_save();
    }
    tip_for(row);
  };
  return r;
}

Row int_row(const std::string &label, int Preferences::*value, int lo, int hi, const std::string &tip,
            const std::string &py, std::function<void()> after = {})
{
  Row r;
  r.label = r.name = label;
  r.tip = tip;
  r.py = py;
  r.changed = [value] { return preferences().*value != Preferences{}.*value; };
  r.reset = [value, after] {
    preferences().*value = Preferences{}.*value;
    if (after) {
      after();
    }
    preferences_save();
  };
  r.draw = [label, value, lo, hi, after](const Row &row) {
    ui_row_label(label.c_str());
    ImGui::SetNextItemWidth(-1.0f);
    int v = preferences().*value;
    if (ui_slider_int(("##" + label).c_str(), &v, lo, hi, "%d", ImGuiSliderFlags_AlwaysClamp, float(lo), float(hi))) {
      preferences().*value = std::clamp(v, lo, hi);
      if (after) {
        after();
      }
    }
    if (ImGui::IsItemDeactivatedAfterEdit()) {
      preferences_save();
    }
    tip_for(row);
  };
  return r;
}

Row text_row(const std::string &text)
{
  Row r;
  r.own_menu = true;
  r.draw = [text](const Row &) {
    ui_checks_row(nullptr);
    ImGui::PushTextWrapPos(0.0f);
    ImGui::TextDisabled("%s", text.c_str());
    ImGui::PopTextWrapPos();
  };
  return r;
}

/* A theme colour, changed against its preset's. */
Row theme_colour_row(Context &C, const std::string &label, uint32_t ThemeColors::*member, const std::string &tip,
                     const std::string &words, const std::string &sub)
{
  Row r;
  r.label = r.name = label;
  r.tip = tip;
  r.words = words;
  r.sub = sub;
  r.colour = true;
  r.py = "theme." + lower(label);
  {
    ThemeColors t;
    for (int i = 0; i < UI_MAIN_COUNT; i++) {
      if (&(t.*member) == &ui_main_ref(t, i)) {
        r.source = UI_SOURCE_MAIN + i;
      }
    }
  }
  r.changed = [member] { return preferences().theme.*member != preset_base().colors.*member; };
  Context *ctx = &C;
  r.reset = [member, ctx] {
    preferences().theme.*member = preset_base().colors.*member;
    theme_changed(*ctx);
    preferences_save();
  };
  r.draw = [label, member, ctx](const Row &row) {
    ui_row_label(label.c_str());
    float rgba[4];
    rgb_to_rgba(preferences().theme.*member, rgba);
    bool finished = false;
    ImGui::SetNextItemWidth(-1.0f);
    if (ui_color_edit(("##" + label).c_str(), rgba, true, &finished, 0.0f, 0.0f, false)) {
      preferences().theme.*member = rgba_to_rgb(rgba);
      theme_changed(*ctx);
    }
    tip_for(row);
    if (finished) {
      preferences_save();
    }
  };
  return r;
}

/* --- What a named colour follows, its readability, its rule. ------------------------------------------------------ */

/* Who follows whom in the theme now, worked out again only when the theme changes. */
const UiColorGraph &colour_graph()
{
  static ThemeColors at;
  static UiColorGraph graph;
  static bool made = false;
  if (!made || !(at == preferences().theme)) {
    at = preferences().theme;
    graph = ui_color_graph(at);
    made = true;
  }
  return graph;
}

/* A named colour given `text` as its own rule (normalised), refused with why when it isn't one, names a colour that
 * isn't one, or would follow itself round. */
bool colour_rule_set(Context &C, UiColor color, const std::string &text, std::string *r_error = nullptr)
{
  ColorRule parsed;
  std::string error;
  if (!color_rule_parse(text, &parsed, &error) || !ui_color_rule_check(text, &error)) {
    if (r_error) {
      *r_error = error;
    }
    return false;
  }
  const std::string name = ui_color_name(color), normal = color_rule_text(parsed);
  /* a change that loops is dropped as the theme is worked out: refused here instead */
  if (ui_color_rule_loops(color, normal, preferences().theme)) {
    if (r_error) {
      *r_error = "that would make it follow itself round";
    }
    return false;
  }
  preferences().theme.named[name] = normal;
  theme_changed(C);
  preferences_save();
  return true;
}

/* The chain from a named colour to the main colour it comes from: itself, what it follows, ..., the main colour. */
std::vector<std::string> colour_chain(UiColor color)
{
  const UiColorGraph &graph = colour_graph();
  std::vector<std::string> chain;
  std::vector<bool> seen(UI_COLOR_COUNT, false);
  int i = int(color);
  while (i >= 0 && !seen[size_t(i)]) {
    seen[size_t(i)] = true;
    chain.push_back(ui_color_name(UiColor(i)));
    if (graph.parent[size_t(i)] < 0) {
      if (!graph.mains[size_t(i)].empty()) {
        chain.push_back(ui_main_name(graph.mains[size_t(i)].front()));
      }
      break;
    }
    i = graph.parent[size_t(i)];
  }
  return chain;
}

void colour_tree_draw();

/* Find Colours Under Pointer's other settings: those besides colours that change how a picked thing looks, the
 * names of their rows in Themes. From the names of the colours it is drawn in (an icon's Icon Rim, a toolbar
 * picture's parts' settings, text's font) and the rules of each and what it follows (the strengths they mix by, the
 * meanings Colour-blind Friendly swaps). */
std::vector<std::string> pick_other_settings(const std::vector<int> &sources)
{
  const ThemeColors &t = preferences().theme;
  bool icon = false, parts = false, text = false, blind = false, key = false;
  std::set<std::string> strengths;
  for (const int s : sources) {
    if (s == UI_SOURCE_MAIN + 0 || s == UI_SOURCE_MAIN + 1) {
      text = true; /* Text and Greyed */
    }
    if (s < 0 || s >= UI_COLOR_COUNT) {
      continue;
    }
    const std::string name = ui_color_name(UiColor(s));
    std::vector<std::string> words;
    for (size_t at = 0;;) {
      const size_t dot = name.find('.', at);
      words.push_back(name.substr(at, dot == std::string::npos ? std::string::npos : dot - at));
      if (dot == std::string::npos) {
        break;
      }
      at = dot + 1;
    }
    key = key || name.rfind("timeline.key", 0) == 0;
    const bool is_parts = name.rfind("icon.part.", 0) == 0 || name.rfind("weight.", 0) == 0;
    bool is_icon = is_parts || name.rfind("icon.", 0) == 0;
    bool is_text = false;
    for (const std::string &w : words) {
      /* An icon button's own back isn't an icon. */
      if (w == "icon" || (w.rfind("icon_", 0) == 0 && w != "icon_button") ||
          (w.size() > 5 && w.compare(w.size() - 5, 5, "_icon") == 0))
      {
        is_icon = true;
      }
      if (w.rfind("text", 0) == 0) {
        is_text = true;
      }
    }
    const std::string &last = words.back();
    if (last == "quiet" || last == "off" || last == "faint" || last == "on") {
      is_text = true;
    }
    icon = icon || is_icon;
    parts = parts || is_parts;
    text = text || (is_text && !is_icon);
    for (const std::string &c : colour_chain(UiColor(s))) {
      if (c.rfind("meaning.", 0) == 0 || c.rfind("weight.", 0) == 0) {
        blind = true;
      }
      UiColor follows;
      if (!ui_color_find(c, &follows)) {
        continue;
      }
      const std::string rule = ui_color_rule(follows, t);
      for (size_t at = rule.find("{strength."); at != std::string::npos; at = rule.find("{strength.", at + 1)) {
        const size_t end = rule.find('}', at);
        if (end != std::string::npos) {
          strengths.insert(rule.substr(at + 10, end - at - 10));
        }
      }
    }
  }
  std::vector<std::string> out;
  if (icon) {
    for (const char *n : {"Icon Rim", "Icon Rim Colour", "Icon Rim Darker By"}) {
      out.push_back(n);
    }
  }
  if (key) {
    for (const char *n : {"Key Rim Colour", "Key Rim Darker By"}) {
      out.push_back(n);
    }
  }
  if (parts) {
    for (const char *n : {"Icon Saturation", "Keep Parts Readable", "Parts on Accent"}) {
      out.push_back(n);
    }
  }
  if (text) {
    for (const char *n : {"Font", "Font Weight", "Letter Spacing", "Hinting", "Subpixel Anti-Aliasing", "Text Shadow"}) {
      out.push_back(n);
    }
  }
  for (const ThemeStrength &st : theme_strengths()) {
    if (strengths.count(st.key)) {
      out.push_back(st.label);
    }
  }
  /* Off is where Greyed sits between Area and Text. */
  if (strengths.count("off")) {
    out.push_back("Greyed");
  }
  if (blind) {
    out.push_back("Colour-blind Friendly");
  }
  return out;
}

/* A button row's: never changed itself, but found by a search. */
bool never_changed()
{
  return false;
}

/* "list.row_alt" as "List Row Alt". */
std::string colour_pretty(std::string w)
{
  std::replace(w.begin(), w.end(), '_', ' ');
  std::replace(w.begin(), w.end(), '.', ' ');
  for (size_t i = 0; i < w.size(); i++) {
    if (i == 0 || w[i - 1] == ' ') {
      w[i] = char(std::toupper(static_cast<unsigned char>(w[i])));
    }
  }
  return w;
}

/* Shows a colour's row: All Colours' row found by its name. */
void colour_go(const std::string &name)
{
  g.picked = false;
  g.search.clear();
  g.theme_search = name;
  preferences().preferences_section = "themes";
}

/* A readability pair's mark beside a colour's field, under its ratio: the contrast, why, and Fix. `width` is what it
 * takes, for the field to leave room. */
float readable_mark_width(UiColor color)
{
  const UiReadablePair *pair = ui_readable_pair(color);
  if (!pair || theme_readable(*pair).passes) {
    return 0.0f;
  }
  const ImGuiStyle &st = ImGui::GetStyle();
  return ImGui::CalcTextSize("0.0:1").x + ImGui::CalcTextSize("Fix").x + st.FramePadding.x * 2.0f +
         st.ItemSpacing.x * 2.0f;
}

/* Fix: the colour made readable on all it is drawn on; one drawn on both light and dark can't be, and that is said. Left as it was
 * where that would make it, or a colour that follows it, harder to read somewhere. */
void colour_make_readable(Context &C, UiColor color)
{
  theme_shades_apply();
  const std::vector<ThemeReadable> before = theme_check();
  const auto named = preferences().theme.named;
  if (!colour_rule_set(C, color, ui_readable_fix_rule(color, preferences().theme))) {
    return;
  }
  theme_shades_apply();
  const std::vector<ThemeReadable> after = theme_check();
  const std::string name = ui_color_name(color);
  for (size_t i = 0; i < after.size() && i < before.size(); i++) {
    const ThemeReadable &r = after[i];
    if (!r.passes && r.contrast < before[i].contrast - 0.01f) {
      preferences().theme.named = named;
      theme_shades_apply();
      theme_changed(C);
      preferences_save();
      report(ReportType::Info, name + " is left as it was: made readable, " +
                                   (r.pair->fore == color ? "it" : std::string(ui_color_name(r.pair->fore))) +
                                   " would be harder to read on " + r.pair->back + ". Change one of those");
      return;
    }
  }
  for (const ThemeReadable &r : after) {
    if (r.pair->fore == color && !r.passes) {
      report(ReportType::Info, name + " can't be made readable on " + r.pair->back +
                                   " and on the others it is drawn on: change one of those");
      return;
    }
  }
}

/* Fix All: what still fails as each one's turn comes. */
void colours_make_readable(Context &C)
{
  std::vector<UiColor> done;
  for (const UiReadablePair &pair : ui_readable_pairs()) {
    if (!theme_readable(pair).passes && std::find(done.begin(), done.end(), pair.fore) == done.end()) {
      done.push_back(pair.fore);
      colour_make_readable(C, pair.fore);
    }
  }
}

void readable_mark(Context &C, UiColor color)
{
  const UiReadablePair *pair = ui_readable_pair(color);
  if (!pair) {
    return;
  }
  const ThemeReadable r = theme_readable(*pair);
  if (r.passes) {
    return;
  }
  ImGui::SameLine();
  char text[16];
  std::snprintf(text, sizeof(text), "%.1f:1", double(r.contrast));
  ImGui::AlignTextToFramePadding();
  ImGui::TextColored(ImGui::ColorConvertU32ToFloat4(ui_col(UiColor::MeaningWarningText)), "%s", text);
  if (ImGui::IsItemHovered(ImGuiHoveredFlags_DelayShort)) {
    ImGui::SetTooltip("Hard to read: %.2f:1 on %s%s (%s needs %g:1).",
                      double(r.contrast), pair->back.c_str(), r.rim ? " with its rim" : "",
                      pair->icon ? "an icon" : "text", double(pair->ratio));
  }
  ImGui::SameLine();
  if (ui_button(("Fix##fix_" + std::string(ui_color_name(color))).c_str())) {
    colour_make_readable(C, color);
  }
}

/* Opens the rule editor on a colour with `text` to start from. */
void rule_edit_open(UiColor color, const std::string &text)
{
  g.rule_name = ui_color_name(color);
  g.rule_text = text;
  g.rule_filter.clear();
  g.rule_open_request = true;
}

/* The Rule menu's starting points, from the colour's rule now (`{?}` where a colour is still to be picked). */
void rule_menu_items(UiColor color)
{
  const ThemeColors &t = preferences().theme;
  const std::string rule = ui_color_rule(color, t);
  const UiReadablePair *pair = ui_readable_pair(color);
  if (ui_menu_item("Fixed...")) {
    rule_edit_open(color, color_hex({ui_rgb(color), ui_alpha(color)}));
  }
  if (ui_menu_item("Same as...")) {
    rule_edit_open(color, "{?}");
  }
  if (ui_menu_item("Mix...")) {
    rule_edit_open(color, "mix(" + rule + ", {?}, 50%)");
  }
  if (ui_menu_item("Lighter or Darker...")) {
    rule_edit_open(color, "lightness(" + rule + ", +10%)");
  }
  if (ui_menu_item("Readable on...")) {
    rule_edit_open(color, "readable(" + rule + ", on " + (pair ? pair->back : std::string("{?}")) + ", " +
                              (pair && pair->icon ? "3" : "4.5") + ")");
  }
  if (ui_menu_item("Edit Rule...")) {
    rule_edit_open(color, rule);
  }
}

/* A named colour (ui/ui_colors_list.hh), changed against its preset's: written to ThemeColors::named, its default
 * worked out from the theme's colours and kind when it has no change of its own. */
Row named_colour_row(Context &C, const std::string &label, UiColor color, const std::string &tip,
                     const std::string &words, const std::string &sub)
{
  Row r;
  r.label = r.name = label;
  r.tip = tip;
  r.words = words + " " + ui_color_name(color) + " " + ui_color_description(color);
  r.sub = sub;
  r.colour = true;
  r.source = int(color);
  const std::string name = ui_color_name(color);
  r.py = "theme.named[\"" + name + "\"]";
  const auto own = [name](const ThemeColors &t) {
    const auto it = t.named.find(name);
    return it == t.named.end() ? std::string() : it->second;
  };
  r.changed = [own] { return own(preferences().theme) != own(preset_base().colors); };
  Context *ctx = &C;
  r.reset = [name, ctx] {
    ThemeColors &t = preferences().theme;
    const auto it = preset_base().colors.named.find(name);
    if (it == preset_base().colors.named.end()) {
      t.named.erase(name);
    }
    else {
      t.named[name] = it->second;
    }
    theme_changed(*ctx);
    preferences_save();
  };
  r.draw = [label, name, color, own, ctx](const Row &row) {
    ui_row_label(label.c_str());
    ThemeColors &t = preferences().theme;
    float rgba[4];
    rgb_to_rgba(ui_rgb(color), rgba);
    rgba[3] = float(ui_alpha(color)) / 255.0f;
    bool finished = false;
    ImGui::SetNextItemWidth(-1.0f);
    const bool changed = ui_color_edit(("##" + name).c_str(), rgba, true, &finished, readable_mark_width(color));
    /* What the theme said of it as the edit began (nothing, where it follows): given up, it says that again. */
    static std::string was;
    if (ui_color_edit_began()) {
      was = own(t);
    }
    if (changed) {
      if (!ui_color_edit_given_back()) {
        t.named[name] = color_hex({rgba_to_rgb(rgba), int(std::lround(std::clamp(rgba[3], 0.0f, 1.0f) * 255.0f))});
      }
      else if (was.empty()) {
        t.named.erase(name);
      }
      else {
        t.named[name] = was;
      }
      theme_changed(*ctx);
    }
    tip_for(row);
    readable_mark(*ctx, color);
    /* Under a colour that follows another, a link to it. */
    const UiColorGraph &graph = colour_graph();
    if (!graph.refs[size_t(color)].empty()) {
      const std::string to = ui_color_name(UiColor(graph.parent[size_t(color)]));
      ImGui::PushStyleColor(ImGuiCol_TextLink, ImGui::GetStyleColorVec4(ImGuiCol_TextDisabled));
      if (ImGui::TextLink(("Follows " + colour_pretty(to) + "##follows").c_str())) {
        colour_go(to);
      }
      ImGui::PopStyleColor();
      if (ImGui::IsItemHovered(ImGuiHoveredFlags_DelayShort)) {
        ImGui::SetTooltip("Its rule: %s\nClick to show %s", ui_color_rule(color, preferences().theme).c_str(),
                          to.c_str());
      }
    }
    if (finished) {
      preferences_save();
    }
  };
  return r;
}

/* A rim's colour choice and how much darker its own colour is (Icon Rim Colour, Key Rim Colour). `what` names it
 * ("Icon", "Key"), `py` its preferences' prefix ("theme.icon_rim"). */
std::vector<Row> rim_colour_rows(Context &C, const std::string &what, int ThemeColors::*mode,
                                 float ThemeColors::*darker, const std::string &py, const std::string &sub,
                                 const std::string &rim_colour)
{
  static const char *const NAMES[] = {"Set Colour", "Own Colour, Darker"};
  Context *ctx = &C;
  std::vector<Row> rows;
  {
    Row r;
    r.label = "Rim Colour";
    r.name = what + " Rim Colour";
    r.sub = sub;
    r.py = py + "_colour";
    r.tip = "What " + what + " rims are drawn in: " + rim_colour + ", or each " +
            (what == "Icon" ? std::string("icon's own colours") : std::string("key's own fill")) + " made darker.";
    r.words = "rim outline edge border colour color own darker tinted shade " + what;
    r.changed = [mode] { return preferences().theme.*mode != preset_base().colors.*mode; };
    r.reset = [ctx, mode] {
      preferences().theme.*mode = preset_base().colors.*mode;
      theme_changed(*ctx);
      preferences_save();
    };
    r.draw = [ctx, mode, what](const Row &row) {
      ui_row_label("Rim Colour");
      int &now = preferences().theme.*mode;
      ImGui::SetNextItemWidth(-1.0f);
      if (ImGui::BeginCombo(("##rim_colour_" + what).c_str(), NAMES[std::clamp(now, 0, 1)])) {
        for (int i = 0; i < 2; i++) {
          if (ImGui::Selectable(NAMES[i], i == now) && i != now) {
            now = i;
            theme_changed(*ctx);
            preferences_save();
          }
        }
        ImGui::EndCombo();
      }
      tip_for(row);
    };
    rows.push_back(r);
  }
  {
    Row r;
    r.label = "Darker By";
    r.name = what + " Rim Darker By";
    r.sub = sub;
    r.py = py + "_darker";
    r.tip = "How much darker the rim is than the " + what + "'s own colour (Rim Colour: Own Colour).";
    r.words = "rim outline edge darker darkness shade own colour color " + what;
    r.changed = [darker] { return preferences().theme.*darker != preset_base().colors.*darker; };
    r.reset = [ctx, darker] {
      preferences().theme.*darker = preset_base().colors.*darker;
      theme_changed(*ctx);
      preferences_save();
    };
    r.draw = [ctx, mode, darker, what](const Row &row) {
      ui_row_label("Darker By");
      ImGui::BeginDisabled(preferences().theme.*mode != RIM_OWN_DARKER);
      ImGui::SetNextItemWidth(-1.0f);
      float v = preferences().theme.*darker;
      if (ui_slider_float(("##rim_darker_" + what).c_str(), &v, 0.0f, 100.0f, "%.0f%%")) {
        preferences().theme.*darker = std::clamp(v, 0.0f, 100.0f);
        theme_changed(*ctx);
      }
      if (ImGui::IsItemDeactivatedAfterEdit()) {
        preferences_save();
      }
      ImGui::EndDisabled();
      tip_for(row);
    };
    rows.push_back(r);
  }
  return rows;
}

/* A rim's set colour row (Icon Rim, Key Rim), greyed while its rim takes each thing's own colour instead. */
Row rim_set_colour_row(Row r, int ThemeColors::*mode, const std::string &from)
{
  const auto draw = r.draw;
  r.draw = [draw, mode, from](const Row &row) {
    const bool own = preferences().theme.*mode == RIM_OWN_DARKER;
    ImGui::BeginDisabled(own);
    draw(row);
    ImGui::EndDisabled();
    if (own) {
      ui_row_label("");
      ImGui::TextDisabled("%s", from.c_str());
    }
  };
  return r;
}

/* An overlay colour, changed against its preset's (wires and paths take their lighter and darker steps from it). */
Row overlay_colour_row(const std::string &label, uint32_t OverlayColors::*member, const std::string &tip,
                       const std::string &words, const std::string &sub)
{
  Row r;
  r.label = r.name = label;
  r.tip = tip;
  r.words = words;
  r.sub = sub;
  r.colour = true;
  r.py = "overlay." + lower(label);
  r.changed = [member] { return overlay_colors_of(preferences()).*member != preset_base().overlay.*member; };
  r.reset = [member] {
    OverlayColors o = overlay_colors_of(preferences());
    o.*member = preset_base().overlay.*member;
    overlay_colors_set(preferences(), o);
    preferences_save();
  };
  r.draw = [label, member](const Row &row) {
    ui_row_label(label.c_str());
    OverlayColors o = overlay_colors_of(preferences());
    float rgba[4];
    rgb_to_rgba(o.*member, rgba);
    bool finished = false;
    if (ui_color_edit(("##" + label).c_str(), rgba, true, &finished, 0.0f, 0.0f, false)) {
      o.*member = rgba_to_rgb(rgba);
      overlay_colors_set(preferences(), o);
    }
    tip_for(row);
    if (finished) {
      preferences_save();
    }
  };
  return r;
}

/* --- Previews of the colours (Themes). ------------------------------------------------------------ */

void preview_frame(const std::function<void(ImDrawList *, ImVec2, ImVec2)> &paint, float height_rows = 2.6f)
{
  ui_checks_row(nullptr);
  const float w = ImGui::GetContentRegionAvail().x, h = std::round(ImGui::GetFrameHeight() * height_rows);
  const ImVec2 a = ImGui::GetCursorScreenPos(), b(a.x + w, a.y + h);
  ImGui::Dummy(ImVec2(w, h));
  ImDrawList *dl = ImGui::GetWindowDrawList();
  dl->PushClipRect(a, b, true);
  paint(dl, a, b);
  dl->PopClipRect();
  dl->AddRect(a, b, rgb_u32(preferences().theme.gap), 3.0f);
}

Row preview_row(const std::string &sub, std::function<void(ImDrawList *, ImVec2, ImVec2)> paint, float rows = 2.6f)
{
  Row r;
  r.sub = sub;
  r.own_menu = true;
  r.draw = [paint, rows](const Row &) { preview_frame(paint, rows); };
  return r;
}

/* ------------------------------------------------------------------------------------------------
 * The Keymap: the keymaps nested as editors hold their tools, each item's checkbox, name, key and details. */

struct KmNode {
  const char *name;
  std::vector<KmNode> children;
};

const std::vector<KmNode> &km_tree()
{
  static const std::vector<KmNode> tree = {
      {"Window", {}},
      {"Viewport", {{"Draw", {}}, {"Sculpt", {}}, {"Raster", {{"Raster Sculpt", {}}}}, {"Motion Path", {}}}},
      {"Timeline", {{"Path Timing Graph", {}}}},
      {"Layers", {}},
      {"Properties", {}},
      {"Text Editor", {}},
  };
  return tree;
}

/* Every keymap in the tree's order, then any other a script made. */
std::vector<std::string> km_order()
{
  std::vector<std::string> order;
  std::function<void(const KmNode &)> walk = [&](const KmNode &n) {
    order.push_back(n.name);
    for (const KmNode &c : n.children) {
      walk(c);
    }
  };
  for (const KmNode &n : km_tree()) {
    walk(n);
  }
  for (const auto &[name, items] : keymaps().all()) {
    if (std::find(order.begin(), order.end(), name) == order.end()) {
      order.push_back(name);
    }
  }
  return order;
}

std::vector<KeyMapItem> km_items(const std::string &keymap)
{
  const auto &all = keymaps().all();
  auto it = all.find(keymap);
  return it == all.end() ? std::vector<KeyMapItem>() : it->second;
}

void km_store(const std::string &keymap, std::vector<KeyMapItem> items)
{
  keymaps().set_items(keymap, std::move(items));
  preferences().keymap_changes = keymaps().changes_json();
  preferences_save();
}

/* An item the app has (its index within the defaults) taken out: kept in its place with no key, hidden. */
bool km_item_removed(const std::string &keymap, int index, const KeyMapItem &item)
{
  return index < int(keymaps().defaults_of(keymap).size()) && item.event.type.empty() && !item.active;
}

bool km_item_changed(const std::string &keymap, int index, const KeyMapItem &item)
{
  const std::vector<KeyMapItem> &defaults = keymaps().defaults_of(keymap);
  return index >= int(defaults.size()) || !(defaults[size_t(index)] == item);
}

std::string km_op_name(const std::string &idname)
{
  if (const OperatorType *ot = operators().find(idname)) {
    return ot->name;
  }
  return idname.empty() ? std::string("(no operator)") : idname;
}

/* Another key doing something else in the same keymap, or in Window under it: what the item clashes with. */
std::string km_clash(const std::string &keymap, int index, const KeyMapItem &item)
{
  if (!item.active || item.event.type.empty()) {
    return {};
  }
  std::string found;
  const auto look = [&](const std::string &km, int skip) {
    const std::vector<KeyMapItem> items = km_items(km);
    for (int i = 0; i < int(items.size()); i++) {
      const KeyMapItem &o = items[size_t(i)];
      if (i != skip && o.active && o.event == item.event && o.idname != item.idname) {
        found += (found.empty() ? "" : ", ") + km_op_name(o.idname) + " (" + km + ")";
      }
    }
  };
  look(keymap, index);
  if (keymap != "Window") {
    look("Window", -1);
  }
  return found;
}

bool km_matches(const KeyMapItem &item, const std::string &filter_lower, bool by_key)
{
  if (filter_lower.empty()) {
    return true;
  }
  if (by_key) {
    return item.event.type.empty() ? false : has_text(key_event_label(item.event), filter_lower);
  }
  return has_text(km_op_name(item.idname), filter_lower) || has_text(item.idname, filter_lower);
}

void km_restore_button(const std::string &keymap)
{
  if (!keymaps().changed(keymap)) {
    return;
  }
  ImGui::SameLine();
  ImGui::SetCursorPosX(std::max(ImGui::GetCursorPosX(), ImGui::GetWindowContentRegionMax().x - ui_space(70.0f)));
  if (ui_button(("Restore##" + keymap).c_str(), ui_space(70.0f))) {
    keymaps().restore(keymap);
    preferences().keymap_changes = keymaps().changes_json();
    preferences_save();
  }
  if (ImGui::IsItemHovered(ImGuiHoveredFlags_DelayNormal)) {
    ImGui::SetTooltip("Put %s's shortcuts back as the app has them", keymap.c_str());
  }
}

void km_item_draw(const std::string &keymap, int index, float indent)
{
  std::vector<KeyMapItem> items = km_items(keymap);
  if (index >= int(items.size())) {
    return;
  }
  KeyMapItem item = items[size_t(index)];
  const std::string key = keymap + "#" + std::to_string(index);
  ImGui::PushID(key.c_str());
  const float row_h = ImGui::GetFrameHeight();
  const float full = ImGui::GetContentRegionAvail().x;
  ImDrawList *dl = ImGui::GetWindowDrawList();
  if (km_item_changed(keymap, index, item)) {
    /* Changed from the app's own: the orange dot, as every changed setting has. */
    const ImVec2 row = ImGui::GetCursorScreenPos();
    Row dot_row;
    dot_row.tip = "Changed from the app's own shortcut.";
    changed_dot(dot_row, row.x + indent - ui_space(6.0f), row.y + row_h * 0.5f);
  }
  ImGui::SetCursorPosX(ImGui::GetCursorPosX() + indent);
  /* The arrow unfolding its details. */
  const bool expanded = g.km_expanded.count(key) > 0;
  {
    const ImVec2 at = ImGui::GetCursorScreenPos();
    if (ImGui::InvisibleButton("##expand", ImVec2(row_h, row_h))) {
      if (expanded) {
        g.km_expanded.erase(key);
      }
      else {
        g.km_expanded.insert(key);
      }
    }
    ui_icon_centered(dl, expanded ? "arrow_down" : "arrow_right", ImVec2(at.x + row_h * 0.5f, at.y + row_h * 0.5f),
                     std::round(ui_space(12.0f)), ImGui::GetColorU32(ImGuiCol_Text));
  }
  ImGui::SameLine(0.0f, 2.0f);
  bool active = item.active;
  if (ui_checkbox("##active", &active)) {
    item.active = active;
    items[size_t(index)] = item;
    km_store(keymap, items);
  }
  if (ImGui::IsItemHovered(ImGuiHoveredFlags_DelayNormal)) {
    ImGui::SetTooltip("Off: the shortcut is kept but does nothing");
  }
  ImGui::SameLine();
  const float name_w = std::max(ui_space(80.0f), (full - indent) * 0.45f);
  const ImVec2 name_at = ImGui::GetCursorScreenPos();
  ImGui::Dummy(ImVec2(name_w, row_h));
  {
    const std::string name = km_op_name(item.idname);
    dl->PushClipRect(name_at, ImVec2(name_at.x + name_w - 4.0f, name_at.y + row_h), true);
    dl->AddText(ImVec2(name_at.x, name_at.y + (row_h - ImGui::GetFontSize()) * 0.5f),
                ImGui::GetColorU32(item.active ? ImGuiCol_Text : ImGuiCol_TextDisabled), name.c_str());
    dl->PopClipRect();
    if (ImGui::IsItemHovered(ImGuiHoveredFlags_DelayNormal)) {
      const OperatorType *ot = operators().find(item.idname);
      ImGui::SetTooltip("%s%s%s", ot ? ot->description.c_str() : "No operator of that name",
                        preferences().python_tooltips ? "\n\nPython: oanim.ops." : "",
                        preferences().python_tooltips ? (item.idname + "()").c_str() : "");
    }
  }
  ImGui::SameLine();
  const float end_w = row_h * 2.0f + 4.0f;
  const float key_w = std::max(ui_space(60.0f), ImGui::GetContentRegionAvail().x - end_w);
  const bool listening = g.listen.keymap == keymap && g.listen.index == index;
  const std::string key_label = listening ? "Press a key..." : item.event.type.empty() ? "(none)"
                                                                                        : key_event_label(item.event);
  if (listening) {
    ImGui::PushStyleColor(ImGuiCol_Button, ImGui::GetColorU32(ImGuiCol_ButtonActive));
  }
  if (ui_button((key_label + "##key").c_str(), key_w)) {
    g.listen = listening ? KeyListen{} : KeyListen{keymap, index};
    g.listen_drawn = g.listen_hovered = true;
  }
  if (listening) {
    ImGui::PopStyleColor();
    g.listen_drawn = true;
    g.listen_hovered = ImGui::IsItemHovered();
  }
  if (ImGui::IsItemHovered(ImGuiHoveredFlags_DelayNormal)) {
    ImGui::SetTooltip("Click, then press a key with any of Ctrl, Shift and Alt. Esc cancels");
  }
  ImGui::SameLine(0.0f, 2.0f);
  const bool changed = km_item_changed(keymap, index, item);
  const bool added = index >= int(keymaps().defaults_of(keymap).size());
  /* A changed item the app has: back as it was; an added one, or one unchanged: taken out. */
  const bool restore = changed && !added;
  {
    const ImVec2 at = ImGui::GetCursorScreenPos();
    if (ImGui::InvisibleButton("##restore_remove", ImVec2(row_h, row_h))) {
      if (restore) {
        items[size_t(index)] = keymaps().defaults_of(keymap)[size_t(index)];
      }
      else if (added) {
        items.erase(items.begin() + index);
        g.km_expanded.clear();
      }
      else {
        items[size_t(index)].event = {};
        items[size_t(index)].active = false;
      }
      km_store(keymap, items);
    }
    if (ImGui::IsItemHovered()) {
      dl->AddRectFilled(at, ImVec2(at.x + row_h, at.y + row_h), ImGui::GetColorU32(ImGuiCol_ButtonHovered), 3.0f);
      if (ImGui::IsItemHovered(ImGuiHoveredFlags_DelayNormal)) {
        ImGui::SetTooltip(restore ? "Put this shortcut back as the app has it" : "Take this shortcut out");
      }
    }
    ui_icon_centered(dl, restore ? "reset" : "remove", ImVec2(at.x + row_h * 0.5f, at.y + row_h * 0.5f),
                     std::round(ui_space(14.0f)), ImGui::GetColorU32(ImGuiCol_Text));
  }
  /* A changed key doing the same as another: a warning after it. */
  if (changed) {
    const std::string clash = km_clash(keymap, index, item);
    if (!clash.empty()) {
      ImGui::SameLine(0.0f, 2.0f);
      ImGui::TextColored(ImGui::ColorConvertU32ToFloat4(ui_col(UiColor::MeaningWarningText)), "!");
      if (ImGui::IsItemHovered()) {
        ImGui::SetTooltip("%s also does: %s", key_event_label(item.event).c_str(), clash.c_str());
      }
    }
  }
  if (expanded) {
    /* Its operator by idname, and the key with its modifiers as buttons. */
    ImGui::SetCursorPosX(ImGui::GetCursorPosX() + indent + row_h * 2.0f);
    std::string idname = item.idname;
    ImGui::SetNextItemWidth(std::max(ui_space(120.0f), ImGui::GetContentRegionAvail().x * 0.5f));
    if (ui_input_text("##idname", &idname, ImGuiInputTextFlags_EnterReturnsTrue) ||
        (ImGui::IsItemDeactivatedAfterEdit() && idname != item.idname))
    {
      items[size_t(index)].idname = idname;
      km_store(keymap, items);
    }
    if (ImGui::IsItemHovered(ImGuiHoveredFlags_DelayNormal)) {
      ImGui::SetTooltip("The operator it runs, as Python names it (view.frame_all)");
    }
    for (const auto &[label, member] : {std::pair{"Ctrl", &KeyEvent::ctrl}, std::pair{"Shift", &KeyEvent::shift},
                                        std::pair{"Alt", &KeyEvent::alt}})
    {
      ImGui::SameLine(0.0f, ui_space(UI_JOIN_GAP));
      const bool on = item.event.*member;
      if (on) {
        ImGui::PushStyleColor(ImGuiCol_Button, ImGui::GetColorU32(ImGuiCol_ButtonActive));
      }
      if (ui_button(label, ui_space(44.0f))) {
        items[size_t(index)].event.*member = !on;
        km_store(keymap, items);
      }
      if (on) {
        ImGui::PopStyleColor();
      }
    }
  }
  ImGui::PopID();
}

void km_items_draw(const std::string &keymap, float indent)
{
  const std::vector<KeyMapItem> items = km_items(keymap);
  for (int i = 0; i < int(items.size()); i++) {
    if (!km_item_removed(keymap, i, items[size_t(i)])) {
      km_item_draw(keymap, i, indent);
    }
  }
  ImGui::SetCursorPosX(ImGui::GetCursorPosX() + indent);
  if (ui_icon_button(("+ Add New##" + keymap).c_str(), "plus", ui_space(110.0f), 0.0f, "Add New")) {
    std::vector<KeyMapItem> now = km_items(keymap);
    KeyMapItem added;
    now.push_back(added);
    const std::string key = keymap + "#" + std::to_string(now.size() - 1);
    g.km_expanded.insert(key);
    km_store(keymap, now);
  }
  if (ImGui::IsItemHovered(ImGuiHoveredFlags_DelayNormal)) {
    ImGui::SetTooltip("Add a shortcut to %s", keymap.c_str());
  }
}

bool km_header(const std::string &label, const std::string &key, std::set<std::string> &open, float indent,
               bool dot = false)
{
  ImGui::SetCursorPosX(ImGui::GetCursorPosX() + indent);
  const bool is_open = open.count(key) > 0;
  const float row_h = ImGui::GetFrameHeight();
  const ImVec2 at = ImGui::GetCursorScreenPos();
  const float w = std::max(ui_space(100.0f), ImGui::GetContentRegionAvail().x - ui_space(80.0f));
  if (ImGui::InvisibleButton(("##kmh" + key).c_str(), ImVec2(w, row_h))) {
    if (is_open) {
      open.erase(key);
    }
    else {
      open.insert(key);
    }
  }
  ImDrawList *dl = ImGui::GetWindowDrawList();
  if (!dot) {
    ui_icon_centered(dl, is_open ? "arrow_down" : "arrow_right", ImVec2(at.x + row_h * 0.5f, at.y + row_h * 0.5f),
                     std::round(ui_space(12.0f)), ImGui::GetColorU32(ImGuiCol_Text));
  }
  dl->AddText(ImVec2(at.x + row_h, at.y + (row_h - ImGui::GetFontSize()) * 0.5f), ImGui::GetColorU32(ImGuiCol_Text),
              (dot ? "\xE2\x80\xA2 " + label : label).c_str());
  return is_open || dot;
}

void km_node_draw(const KmNode &node, int level)
{
  const float step = ui_space(16.0f);
  const std::string name = node.name;
  const bool open = km_header(name, name, g.km_open, step * float(level));
  km_restore_button(name);
  if (!open) {
    return;
  }
  float item_indent = step * float(level + 1);
  bool show = true;
  if (!node.children.empty()) {
    /* An editor with tools inside it: its own keys under "Name (Global)", level with the tools. */
    show = km_header(name + " (Global)", name, g.km_global_open, step * float(level + 1));
    item_indent = step * float(level + 2);
  }
  if (show) {
    km_items_draw(name, item_indent);
  }
  for (const KmNode &c : node.children) {
    km_node_draw(c, level + 1);
  }
}

/* Export...: the changed keymaps as a Python script that puts them back, Import... reads one. */
void km_export(const std::string &path)
{
  std::ofstream out(fs::path(reinterpret_cast<const char8_t *>(path.c_str())), std::ios::binary | std::ios::trunc);
  out << "# Open Animate keymap: the shortcuts changed from the app's own.\n"
         "# Load it in Preferences > Keymap > Import..., or run it.\n"
         "import oanim\n\n"
         "oanim.keymap.load_changes(r'''"
      << (keymaps().changes_json().empty() ? std::string("[]") : keymaps().changes_json()) << "''')\n";
}

bool km_import(const std::string &path)
{
  std::ifstream in(fs::path(reinterpret_cast<const char8_t *>(path.c_str())), std::ios::binary);
  std::stringstream text;
  text << in.rdbuf();
  const std::string s = text.str();
  const size_t a = s.find("r'''"), b = a == std::string::npos ? a : s.find("'''", a + 4);
  if (a == std::string::npos || b == std::string::npos) {
    report(ReportType::Error, "Not an Open Animate keymap: " + path);
    return false;
  }
  if (!keymaps().changes_load(s.substr(a + 4, b - a - 4))) {
    report(ReportType::Error, "Could not read the keymap in " + path);
    return false;
  }
  preferences().keymap_changes = keymaps().changes_json();
  preferences_save();
  report(ReportType::Info, "Keymap loaded from " + path);
  return true;
}

void keymap_draw()
{
  /* Preset and files. */
  ImGui::SetNextItemWidth(std::max(ui_space(140.0f), ImGui::GetContentRegionAvail().x * 0.45f));
  if (ImGui::BeginCombo("##km_preset", "Open Animate (default)")) {
    ImGui::Selectable("Open Animate (default)", true);
    ImGui::EndCombo();
  }
  ImGui::SameLine();
  if (ui_button("Import...")) {
    file_dialog_open("Python scripts", "py", [](const std::string &path) { km_import(path); });
  }
  if (ImGui::IsItemHovered(ImGuiHoveredFlags_DelayNormal)) {
    ImGui::SetTooltip("Import key configuration from a Python script");
  }
  ImGui::SameLine(0.0f, ui_space(UI_JOIN_GAP));
  if (ui_button("Export...")) {
    file_dialog_save("Python scripts", "py", "my_keymap.py", [](const std::string &path) {
      km_export(path);
      report(ReportType::Info, "Keymap saved to " + path);
    });
  }
  if (ImGui::IsItemHovered(ImGuiHoveredFlags_DelayNormal)) {
    ImGui::SetTooltip("Export key configuration to a Python script");
  }
  /* Name | Key-Binding, and the filter. */
  for (int k = 0; k < 2; k++) {
    if (k > 0) {
      ImGui::SameLine(0.0f, ui_space(UI_JOIN_GAP));
    }
    const bool on = g.km_by_key == (k == 1);
    if (on) {
      ImGui::PushStyleColor(ImGuiCol_Button, ImGui::GetColorU32(ImGuiCol_ButtonActive));
    }
    if (ui_button(k == 0 ? "Name" : "Key-Binding", ui_space(84.0f))) {
      g.km_by_key = k == 1;
    }
    if (on) {
      ImGui::PopStyleColor();
    }
  }
  ImGui::SameLine();
  ui_search_field("##km_filter", &g.km_filter, ImGui::GetContentRegionAvail().x);
  ImGui::Spacing();

  const std::string filter = lower(g.km_filter.empty() ? g.search : g.km_filter);
  const bool by_key = !g.km_filter.empty() && g.km_by_key;
  if (filter.empty() && !g.only_changed) {
    for (const KmNode &n : km_tree()) {
      km_node_draw(n, 0);
    }
    /* Keymaps scripts made that the tree doesn't hold. */
    for (const std::string &name : km_order()) {
      bool in_tree = false;
      std::function<void(const KmNode &)> walk = [&](const KmNode &n) {
        in_tree = in_tree || name == n.name;
        for (const KmNode &c : n.children) {
          walk(c);
        }
      };
      for (const KmNode &n : km_tree()) {
        walk(n);
      }
      if (!in_tree) {
        km_node_draw(KmNode{name.c_str(), {}}, 0);
      }
    }
    return;
  }
  /* Filtered, or Changed Only: every keymap with a match, flat. */
  for (const std::string &name : km_order()) {
    const std::vector<KeyMapItem> items = km_items(name);
    std::vector<int> found;
    for (int i = 0; i < int(items.size()); i++) {
      const KeyMapItem &it = items[size_t(i)];
      const bool ok = g.only_changed ? km_item_changed(name, i, it) && km_matches(it, filter, by_key)
                                     : !km_item_removed(name, i, it) && km_matches(it, filter, by_key);
      if (ok) {
        found.push_back(i);
      }
    }
    if (found.empty()) {
      continue;
    }
    std::set<std::string> dummy;
    km_header(name, name, dummy, 0.0f, true);
    km_restore_button(name);
    for (const int i : found) {
      if (km_item_removed(name, i, items[size_t(i)])) {
        /* Taken out (Changed Only): say so, with the way back. */
        ImGui::SetCursorPosX(ImGui::GetCursorPosX() + ui_space(16.0f));
        ImGui::TextDisabled("%s (%s) taken out", km_op_name(keymaps().defaults_of(name)[size_t(i)].idname).c_str(),
                            key_event_label(keymaps().defaults_of(name)[size_t(i)].event).c_str());
        ImGui::SameLine();
        if (ui_button(("Put Back##" + name + std::to_string(i)).c_str())) {
          std::vector<KeyMapItem> now = km_items(name);
          now[size_t(i)] = keymaps().defaults_of(name)[size_t(i)];
          km_store(name, now);
        }
        continue;
      }
      km_item_draw(name, i, ui_space(16.0f));
    }
  }
}

/* ------------------------------------------------------------------------------------------------
 * The sections and their rows, built each frame. */

#ifdef _WIN32
std::string tablet_status()
{
  const Preferences &prefs = preferences();
  if (prefs.tablet_api != 1 && !wintab_started()) {
    return prefs.tablet_api == 2 ? "WinTab isn't installed (it comes with a tablet's driver): using Windows Ink"
                                 : "Using Windows Ink (WinTab comes with a tablet's driver; none here)";
  }
  return prefs.tablet_api == 2   ? "Using WinTab"
         : prefs.tablet_api == 1 ? "Using Windows Ink"
         : pen_input_from_wintab() ? "Using WinTab, the pen sending nothing through Windows Ink"
                                   : "Using Windows Ink, with WinTab ready";
}
#endif

const char *const INTERP_NAMES[] = {"Smooth", "Linear", "Ease In/Out", "Ease In", "Ease Out", "Step"};
const Interp INTERP_VALUES[] = {Interp::Smooth, Interp::Linear, Interp::EaseInOut, Interp::EaseIn, Interp::EaseOut,
                                Interp::Step};
const float FPS_VALUES[] = {12.0f, 15.0f, 23.976f, 24.0f, 25.0f, 29.97f, 30.0f, 48.0f, 50.0f, 60.0f};
const char *const FPS_NAMES[] = {"12", "15", "23.98", "24", "25", "29.97", "30", "48", "50", "60"};

std::vector<Section> sections_build(Context &C)
{
  Context *ctx = &C;
  Preferences &prefs = preferences();
  std::vector<Section> out;

  /* --- Interface. */
  {
    Section s{"interface", "Interface", 0, "view", {}};
    Panel display{"Display", {}};
    {
      Row r;
      r.label = r.name = "Interface Scale";
      r.py = "ui_scale";
      r.tip = "How big the interface is drawn, on top of the monitor's own scale.";
      r.words = "resolution size zoom dpi";
      const auto apply = [ctx] {
        if (ctx->wm) {
          ctx->wm->ui_scale = std::clamp(ctx->wm->display_scale * preferences().ui_scale, 0.5f, 4.0f);
          ctx->wm->ui_scale_changed = true;
        }
      };
      r.changed = [] { return preferences().ui_scale != Preferences{}.ui_scale; };
      r.reset = [apply] {
        preferences().ui_scale = Preferences{}.ui_scale;
        apply();
        preferences_save();
      };
      r.draw = [apply](const Row &row) {
        /* Shown as dragged, put to work when let go (the window growing under the mouse mid-drag moves it). */
        static float shown = -1.0f;
        static bool dragging = false;
        if (!dragging) {
          shown = preferences().ui_scale;
        }
        ui_row_label("Interface Scale");
        ImGui::SetNextItemWidth(-1.0f);
        ui_slider_float("##ui_scale", &shown, 0.5f, 2.0f, "%.2f", ImGuiSliderFlags_AlwaysClamp, 0.5f, 2.0f);
        dragging = ImGui::IsItemActive();
        if (ImGui::IsItemDeactivatedAfterEdit() || (!dragging && shown != preferences().ui_scale)) {
          preferences().ui_scale = std::clamp(std::round(shown * 100.0f) / 100.0f, 0.5f, 2.0f);
          apply();
          preferences_save();
        }
        tip_for(row);
      };
      display.rows.push_back(r);
    }
    {
      Row r;
      r.own_menu = true;
      r.draw = [ctx](const Row &) {
        ui_checks_row(nullptr);
        const float monitor = ctx->wm ? ctx->wm->display_scale : 1.0f;
        char note[128];
        std::snprintf(note, sizeof(note), "Your monitor's own scale is %.0f%%: the interface is drawn at %.0f%%.",
                      double(monitor * 100.0f), double(monitor * preferences().ui_scale * 100.0f));
        ImGui::PushTextWrapPos(0.0f);
        ImGui::TextDisabled("%s", note);
        ImGui::PopTextWrapPos();
      };
      display.rows.push_back(r);
    }
    s.panels.push_back(display);
    out.push_back(std::move(s));
  }

  /* --- Animation. */
  {
    Section s{"animation", "Animation", 0, "edit", {}};
    Panel keys{"Keyframes", {}};
    {
      Row r;
      r.label = r.name = "New Keys";
      r.py = "keyframe_new_interpolation_type";
      r.words = "interpolation keyframe default";
      r.tip = "The interpolation a new key gets.";
      r.changed = [] { return new_key_settings().settings.interp != KeySettings{}.interp; };
      r.reset = [] {
        new_key_settings().settings.interp = KeySettings{}.interp;
        preferences_save();
      };
      r.draw = [](const Row &row) {
        ui_row_label("New Keys");
        const Interp now = new_key_settings().settings.interp;
        const char *shown = "Other";
        for (int i = 0; i < 6; i++) {
          if (INTERP_VALUES[i] == now) {
            shown = INTERP_NAMES[i];
          }
        }
        ImGui::SetNextItemWidth(-1.0f);
        if (ImGui::BeginCombo("##new_keys", shown)) {
          for (int i = 0; i < 6; i++) {
            if (ImGui::Selectable(INTERP_NAMES[i], INTERP_VALUES[i] == now) && INTERP_VALUES[i] != now) {
              new_key_settings().settings.interp = INTERP_VALUES[i];
              preferences_save();
            }
          }
          ImGui::EndCombo();
        }
        tip_for(row);
      };
      keys.rows.push_back(r);
    }
    keys.rows.push_back(check_row("New Vector Layers", "Key Whole Drawing", &Preferences::new_key_whole_drawing,
                                  "Keying one point keys the whole drawing, in new vector layers.",
                                  "use_key_whole_drawing",
                                  [](bool on) { new_layers_key_whole_drawing() = on; }));
    s.panels.push_back(keys);
    Panel docs{"New Documents", {}};
    docs.rows.push_back(check_row("", "Auto-Key", &Preferences::new_auto_key,
                                  "New documents start with Auto-Key on: edits off frame 0 become keys.",
                                  "use_auto_keying"));
    {
      Row r;
      r.label = r.name = "Frame Rate";
      r.py = "fps";
      r.words = "fps";
      r.tip = "Frames a second for new documents.";
      r.changed = [] { return preferences().new_fps != Preferences{}.new_fps; };
      r.reset = [] {
        preferences().new_fps = Preferences{}.new_fps;
        preferences_save();
      };
      r.draw = [](const Row &row) {
        ui_row_label("Frame Rate");
        char shown[16];
        std::snprintf(shown, sizeof(shown), "%g", double(preferences().new_fps));
        for (int i = 0; i < 10; i++) {
          if (std::abs(FPS_VALUES[i] - preferences().new_fps) < 0.01f) {
            std::snprintf(shown, sizeof(shown), "%s", FPS_NAMES[i]);
          }
        }
        ImGui::SetNextItemWidth(-1.0f);
        if (ImGui::BeginCombo("##fps", shown)) {
          for (int i = 0; i < 10; i++) {
            if (ImGui::Selectable(FPS_NAMES[i], std::abs(FPS_VALUES[i] - preferences().new_fps) < 0.01f)) {
              preferences().new_fps = FPS_VALUES[i];
              preferences_save();
            }
          }
          ImGui::EndCombo();
        }
        tip_for(row);
      };
      docs.rows.push_back(r);
    }
    {
      Row r = int_row("End Frame", &Preferences::new_frame_end, 1, 1000, "The last frame of a new document.",
                      "frame_end");
      r.words = "length duration";
      docs.rows.push_back(r);
    }
    s.panels.push_back(docs);
    out.push_back(std::move(s));
  }

  /* --- Themes. */
  {
    Section s{"themes", "Themes", 1, "themes[0]", {}};
    Panel theme{"Theme", {}};
    {
      Row r;
      r.label = r.name = "Preset";
      r.py = "theme_preset";
      r.tip = "Colours saved under a name.";
      r.words = "light dark site grey";
      r.changed = [] { return preferences().theme_preset != Preferences{}.theme_preset; };
      r.reset = [ctx] { preset_apply(*ctx, theme_presets_builtin().front()); };
      r.draw = [ctx](const Row &row) {
        Preferences &p = preferences();
        ui_row_label("Preset");
        const ThemePreset &base = preset_base();
        const bool differs = !(p.theme == base.colors) || !(overlay_colors_of(p) == base.overlay);
        const std::string shown = base.name + (differs ? " (changed)" : "");
        const float button = ImGui::GetFrameHeight();
        ImGui::SetNextItemWidth(std::max(ui_space(60.0f), ImGui::GetContentRegionAvail().x - button * 2.0f - 4.0f));
        const ThemePreset *hovered_preset = nullptr;
        const bool open = ImGui::BeginCombo("##theme_preset", shown.c_str());
        if (open) {
          const auto item = [&](const ThemePreset &t) {
            if (ImGui::Selectable(t.name.c_str(), t.name == base.name)) {
              preset_apply(*ctx, t);
            }
            if (ImGui::IsItemHovered()) {
              hovered_preset = &t;
            }
          };
          for (const ThemePreset &t : theme_presets_builtin()) {
            item(t);
          }
          if (!p.theme_presets_user.empty()) {
            ImGui::Separator();
            for (const ThemePreset &t : p.theme_presets_user) {
              item(t);
            }
          }
          ImGui::EndCombo();
        }
        /* Shown while hovered; what was there comes back once nothing is. */
        preset_preview(*ctx, open ? hovered_preset : nullptr);
        tip_for(row);
        ImGui::SameLine(0.0f, 2.0f);
        if (ui_icon_button("+##preset_add", "plus", button)) {
          g.new_preset_name = "My Theme";
          ImGui::OpenPopup("##preset_name");
        }
        if (ImGui::IsItemHovered(ImGuiHoveredFlags_DelayNormal)) {
          ImGui::SetTooltip("Save the colours shown as a new preset");
        }
        ImGui::SameLine(0.0f, 2.0f);
        const bool user = preset_find(p.theme_preset) && !preset_find(p.theme_preset)->builtin;
        ImGui::BeginDisabled(!user);
        if (ui_icon_button("-##preset_remove", "minus", button)) {
          const std::string gone = p.theme_preset;
          theme_preset_switch("Default");
          std::erase_if(p.theme_presets_user, [&](const ThemePreset &t) { return t.name == gone; });
          p.theme_changes.erase(gone);
          theme_changed(*ctx);
          preferences_save();
        }
        ImGui::EndDisabled();
        if (ImGui::IsItemHovered(ImGuiHoveredFlags_DelayNormal | ImGuiHoveredFlags_AllowWhenDisabled)) {
          ImGui::SetTooltip(user ? "Delete this preset" : "The app's own presets can't be deleted");
        }
        if (ImGui::BeginPopup("##preset_name")) {
          ImGui::TextUnformatted("Name");
          ImGui::SetNextItemWidth(ui_space(180.0f));
          if (ImGui::IsWindowAppearing()) {
            ImGui::SetKeyboardFocusHere();
          }
          const bool enter = ui_input_text("##name", &g.new_preset_name, ImGuiInputTextFlags_EnterReturnsTrue);
          if ((enter || ui_button("OK", ui_space(60.0f))) && !g.new_preset_name.empty()) {
            const ThemePreset *same = preset_find(g.new_preset_name);
            if (!same || !same->builtin) {
              std::erase_if(p.theme_presets_user, [&](const ThemePreset &t) { return t.name == g.new_preset_name; });
              p.theme_presets_user.push_back({g.new_preset_name, p.theme, overlay_colors_of(p), false});
              p.theme_preset = g.new_preset_name;
              preferences_save();
            }
            ImGui::CloseCurrentPopup();
          }
          ImGui::EndPopup();
        }
      };
      theme.rows.push_back(r);
    }
    {
      Row r;
      r.label = r.name = "Kind";
      r.py = "theme.kind";
      r.tip = "The kind of theme, which the colours not set here are worked out for.";
      r.words = "dark light high contrast accessibility border";
      r.changed = [] { return preferences().theme.kind != preset_base().colors.kind; };
      r.reset = [ctx] {
        preferences().theme.kind = preset_base().colors.kind;
        theme_changed(*ctx);
        preferences_save();
      };
      r.draw = [ctx](const Row &row) {
        ui_row_label("Kind");
        ThemeColors &t = preferences().theme;
        ImGui::SetNextItemWidth(-FLT_MIN);
        if (ImGui::BeginCombo("##theme_kind", THEME_KIND_NAMES[std::clamp(t.kind, 0, 3)])) {
          for (int k = 0; k < 4; k++) {
            if (ImGui::Selectable(THEME_KIND_NAMES[k], k == t.kind) && k != t.kind) {
              t.kind = k;
              theme_changed(*ctx);
              preferences_save();
            }
          }
          ImGui::EndCombo();
        }
        tip_for(row);
      };
      theme.rows.push_back(r);
    }
    {
      Row r;
      r.label = SYSTEM_LABEL;
      r.name = "Follow System";
      r.py = "theme_follow_system";
      r.tip = "Switch presets with " SYSTEM_OWN " light or dark mode.";
      r.words = "system windows dark mode light mode auto automatic";
      r.changed = [] { return preferences().theme_follow_system != Preferences{}.theme_follow_system; };
      r.reset = [ctx] {
        preferences().theme_follow_system = Preferences{}.theme_follow_system;
        preferences_save();
      };
      r.draw = [ctx](const Row &row) {
        ui_checks_row(SYSTEM_LABEL);
        if (ui_checkbox("Follow System", &preferences().theme_follow_system)) {
          follow_system_now(*ctx);
          preferences_save();
        }
        tip_for(row);
      };
      theme.rows.push_back(r);
    }
#ifdef _WIN32  /* (Linux's desktops have no one way to read theirs) */
    {
      Row r;
      r.name = "Follow Contrast Themes";
      r.py = "theme_follow_contrast";
      r.tip = "Use Windows' contrast theme colours while one is on.";
      r.words = "contrast high contrast accessibility windows aquatic desert dusk night sky";
      r.changed = [] { return preferences().theme_follow_contrast != Preferences{}.theme_follow_contrast; };
      r.reset = [ctx] {
        preferences().theme_follow_contrast = Preferences{}.theme_follow_contrast;
        preferences_save();
        theme_changed(*ctx);
      };
      r.draw = [ctx](const Row &row) {
        ui_checks_row(nullptr);
        if (ui_checkbox("Follow Contrast Themes", &preferences().theme_follow_contrast)) {
          SystemContrast sys;
          if (preferences().theme_follow_contrast && system_contrast_read(&sys)) {
            theme_follow_contrast_apply(sys);
          }
          /* off while one is used: back to the preset before */
          else if (!preferences().theme_follow_contrast && preferences().theme_preset == THEME_CONTRAST_PRESET) {
            preferences().theme_follow_contrast = true;
            theme_follow_contrast_apply(SystemContrast{});
            preferences().theme_follow_contrast = false;
          }
          theme_changed(*ctx);
          preferences_save();
        }
        tip_for(row);
      };
      theme.rows.push_back(r);
    }
#endif
    for (const bool dark : {true, false}) {
      Row r;
      r.label = r.name = dark ? "Dark Preset" : "Light Preset";
      r.py = dark ? "theme_dark_preset" : "theme_light_preset";
      r.tip = dark ? "The preset Follow System picks while " SYSTEM_ITSELF " is in dark mode."
                   : "The preset Follow System picks while " SYSTEM_ITSELF " is in light mode.";
      r.words = "system windows follow";
      std::string Preferences::*field = dark ? &Preferences::theme_dark_preset : &Preferences::theme_light_preset;
      r.changed = [field] { return preferences().*field != Preferences{}.*field; };
      r.reset = [ctx, field] {
        preferences().*field = Preferences{}.*field;
        follow_system_now(*ctx);
        preferences_save();
      };
      r.draw = [ctx, field, dark](const Row &row) {
        Preferences &p = preferences();
        ImGui::BeginDisabled(!p.theme_follow_system);
        ui_row_label(dark ? "Dark Preset" : "Light Preset");
        ImGui::SetNextItemWidth(-FLT_MIN);
        if (ImGui::BeginCombo(dark ? "##dark_preset" : "##light_preset", (p.*field).c_str())) {
          const auto item = [&](const ThemePreset &t) {
            if (ImGui::Selectable(t.name.c_str(), t.name == p.*field)) {
              p.*field = t.name;
              follow_system_now(*ctx);
              preferences_save();
            }
          };
          for (const ThemePreset &t : theme_presets_builtin()) {
            item(t);
          }
          for (const ThemePreset &t : p.theme_presets_user) {
            item(t);
          }
          ImGui::EndCombo();
        }
        ImGui::EndDisabled();
        tip_for(row);
      };
      theme.rows.push_back(r);
    }
    {
      Row r;
      r.own_menu = true;
      r.tip = "Save the colours to a theme file to share, or load one";
      r.draw = [ctx](const Row &row) {
        ui_checks_row(nullptr);
        const float w = (ImGui::GetContentRegionAvail().x - ui_space(UI_JOIN_GAP)) * 0.5f;
        if (ui_button("Save As...##theme", w)) {
          file_dialog_save("Open Animate themes", "oatheme", preset_base().name + ".oatheme", [](const std::string &path) {
            std::ofstream out(fs::path(reinterpret_cast<const char8_t *>(path.c_str())), std::ios::binary);
            out << theme_file_text(preferences().theme, overlay_colors_of(preferences())) << "\n";
            report(ReportType::Info, "Theme saved to " + path);
          });
        }
        tip_for(row);
        ImGui::SameLine(0.0f, ui_space(UI_JOIN_GAP));
        if (ui_button("Load...##theme", w)) {
          file_dialog_open("Open Animate themes", "oatheme", [ctx](const std::string &path) {
            std::ifstream in(fs::path(reinterpret_cast<const char8_t *>(path.c_str())), std::ios::binary);
            std::stringstream text;
            text << in.rdbuf();
            ThemePreset t;
            if (!theme_file_read(text.str(), &t.colors, &t.overlay)) {
              report(ReportType::Error, "Not an Open Animate theme: " + path);
              return;
            }
            /* Kept as a preset named after the file. */
            t.name = fs::path(reinterpret_cast<const char8_t *>(path.c_str())).stem().string();
            if (const ThemePreset *same = preset_find(t.name); same && same->builtin) {
              t.name += " (file)";
            }
            Preferences &p = preferences();
            std::erase_if(p.theme_presets_user, [&](const ThemePreset &o) { return o.name == t.name; });
            p.theme_presets_user.push_back(t);
            preset_apply(*ctx, p.theme_presets_user.back());
          });
        }
        tip_for(row);
      };
      theme.rows.push_back(r);
    }
    {
      Row r;
      r.own_menu = true;
      r.name = "Import Theme...";
      r.tip = "Make presets from code editor themes (.json, .vsix) or design tokens.";
      r.words = "import theme json vsix extension editor code design tokens w3c";
      r.draw = [ctx](const Row &row) {
        ui_checks_row(nullptr);
        if (ui_button("Import Theme...##theme", ImGui::GetContentRegionAvail().x)) {
          file_dialog_open("Themes", "json;vsix", [ctx](const std::string &path) {
            if (theme_import_add(theme_import_file(path), path)) {
              theme_changed(*ctx);
            }
          });
        }
        tip_for(row);
      };
      theme.rows.push_back(r);
    }
    {
      Row r;
      r.own_menu = true;
      r.name = "New Theme From Colours...";
      r.tip = "Make a preset from a base colour, an accent and a contrast.";
      r.words = "new theme generate make base colour accent contrast palette";
      r.changed = never_changed;
      r.draw = [](const Row &row) {
        ui_checks_row(nullptr);
        if (ui_button("New Theme From Colours...##theme", ImGui::GetContentRegionAvail().x)) {
          g.new_theme_open_request = true;
        }
        tip_for(row);
      };
      theme.rows.push_back(r);
    }
    {
      Row r;
      r.own_menu = true;
      r.name = "Export Design Tokens...";
      r.tip = "Save the theme as design tokens (.tokens.json).";
      r.words = "export design tokens w3c json save share";
      r.changed = never_changed;
      r.draw = [](const Row &row) {
        ui_checks_row(nullptr);
        if (ui_button("Export Design Tokens...##theme", ImGui::GetContentRegionAvail().x)) {
          const std::string name = preferences().theme_preset.empty() ? "theme" : preferences().theme_preset;
          file_dialog_save("Design Tokens", "tokens.json;json", name + ".tokens.json", [](const std::string &path) {
            std::ofstream f(std::filesystem::path(reinterpret_cast<const char8_t *>(path.c_str())), std::ios::binary);
            f << theme_tokens_text(preferences().theme, preferences().theme_preset);
            report(f ? ReportType::Info : ReportType::Error,
                   (f ? "Saved the theme's design tokens to " : "Can't write ") + path);
          });
        }
        tip_for(row);
      };
      theme.rows.push_back(r);
    }
    s.panels.push_back(theme);

    Panel ui{"Interface", {}};
    ui.rows.push_back(text_row("Hovered, pressed and held shades, borders and tabs are worked out from these."));
    ui.rows.push_back(preview_row("Text", [](ImDrawList *dl, ImVec2 a, ImVec2 b) {
      const ThemeColors &t = preferences().theme;
      dl->AddRectFilled(a, b, rgb_u32(t.area));
      const float row = ImGui::GetFrameHeight();
      dl->AddText(ImVec2(a.x + 8.0f, a.y + (row - ImGui::GetFontSize()) * 0.5f + 2.0f), rgb_u32(t.text),
                  "Text on an area");
      dl->AddText(ImVec2(a.x + 8.0f, a.y + row + (row - ImGui::GetFontSize()) * 0.5f), rgb_u32(t.text_off),
                  "Greyed: can't be used now");
      const float x = (a.x + b.x) * 0.5f;
      dl->AddRectFilled(ImVec2(x, a.y + 4.0f), ImVec2(b.x - 6.0f, a.y + row), rgb_u32(t.panel), 3.0f);
      dl->AddText(ImVec2(x + 6.0f, a.y + 4.0f + (row - 4.0f - ImGui::GetFontSize()) * 0.5f), rgb_u32(t.text),
                  "On a panel");
    }));
    ui.rows.push_back(theme_colour_row(C, "Text", &ThemeColors::text, "Labels, values, menus and check marks",
                                       "white font letters label foreground", "Text"));
    ui.rows.push_back(theme_colour_row(C, "Greyed", &ThemeColors::text_off,
                                       "Hints, and settings that can't be used now", "grey gray disabled dim muted",
                                       "Text"));
    {
      Row r;
      r.label = r.name = "Font";
      r.sub = "Text";
      r.py = "theme.font";
      r.tip = "The interface's font: Inter, an installed font, or a .ttf or .otf file.";
      r.words = "typeface inter";
      r.changed = [] { return preferences().theme.font != preset_base().colors.font; };
      r.reset = [ctx] {
        preferences().theme.font = preset_base().colors.font;
        theme_changed(*ctx);
        preferences_save();
      };
      r.draw = [ctx](const Row &row) {
        ui_row_label("Font");
        int count = 0;
        const char *const *fonts = theme_fonts(&count);
        const float button = ImGui::GetFrameHeight();
        ImGui::SetNextItemWidth(ImGui::GetContentRegionAvail().x - button - 2.0f);
        if (ImGui::BeginCombo("##font", preferences().theme.font.c_str())) {
          for (int i = 0; i < count; i++) {
            if (ImGui::Selectable(fonts[i], preferences().theme.font == fonts[i])) {
              preferences().theme.font = fonts[i];
              theme_changed(*ctx);
              preferences_save();
            }
          }
          ImGui::EndCombo();
        }
        tip_for(row);
        ImGui::SameLine(0.0f, 2.0f);
        if (ui_button("...##font_file", button)) {
          file_dialog_open("Fonts", "ttf;otf", [ctx](const std::string &path) {
            preferences().theme.font = path;
            theme_changed(*ctx);
            preferences_save();
          });
        }
        if (ImGui::IsItemHovered(ImGuiHoveredFlags_DelayNormal)) {
          ImGui::SetTooltip("Use a .ttf or .otf file");
        }
      };
      ui.rows.push_back(r);
    }
    {
      Row r;
      r.label = r.name = "Font Weight";
      r.sub = "Text";
      r.py = "theme.font_weight";
      r.tip = "How heavy the interface's letters are, from 100 (Thin) to 900 (Black).";
      r.words = "bold light thin heavy black thickness";
      r.changed = [] { return preferences().theme.font_weight != preset_base().colors.font_weight; };
      r.reset = [ctx] {
        preferences().theme.font_weight = preset_base().colors.font_weight;
        theme_changed(*ctx);
        preferences_save();
      };
      r.draw = [ctx](const Row &row) {
        ui_row_label("Font Weight");
        ImGui::SetNextItemWidth(-1.0f);
        /* The weight's name beside its number, as type is named. */
        static const char *const NAMES[] = {"Thin",     "Extra Light", "Light",      "Regular", "Medium",
                                            "Semibold", "Bold",        "Extra Bold", "Black"};
        int &weight = preferences().theme.font_weight;
        const int named = std::clamp((weight + 50) / 100, 1, 9);
        const std::string format = std::string("%d  ") + NAMES[named - 1];
        int v = weight;
        if (ui_slider_int("##font_weight", &v, FONT_WEIGHT_MIN, FONT_WEIGHT_MAX, format.c_str(),
                          ImGuiSliderFlags_AlwaysClamp, float(FONT_WEIGHT_MIN), float(FONT_WEIGHT_MAX)))
        {
          weight = std::clamp(v, FONT_WEIGHT_MIN, FONT_WEIGHT_MAX);
          theme_changed(*ctx);
        }
        if (ImGui::IsItemDeactivatedAfterEdit()) {
          preferences_save();
        }
        tip_for(row);
      };
      ui.rows.push_back(r);
    }
    {
      Row r;
      r.label = r.name = "Letter Spacing";
      r.sub = "Text";
      r.py = "theme.letter_spacing";
      r.tip = "Room between letters: below 0 closer, above further apart.";
      r.words = "tracking kerning space gap";
      r.changed = [] { return preferences().theme.letter_spacing != preset_base().colors.letter_spacing; };
      r.reset = [ctx] {
        preferences().theme.letter_spacing = preset_base().colors.letter_spacing;
        theme_changed(*ctx);
        preferences_save();
      };
      r.draw = [ctx](const Row &row) {
        ui_row_label("Letter Spacing");
        ImGui::SetNextItemWidth(-1.0f);
        int v = preferences().theme.letter_spacing;
        if (ui_slider_int("##letter_spacing", &v, LETTER_SPACING_MIN, LETTER_SPACING_MAX, "%d%%",
                          ImGuiSliderFlags_AlwaysClamp, float(LETTER_SPACING_MIN), float(LETTER_SPACING_MAX)))
        {
          preferences().theme.letter_spacing = std::clamp(v, LETTER_SPACING_MIN, LETTER_SPACING_MAX);
          theme_changed(*ctx);
        }
        if (ImGui::IsItemDeactivatedAfterEdit()) {
          preferences_save();
        }
        tip_for(row);
      };
      ui.rows.push_back(r);
    }
    {
      Row r;
      r.label = r.name = "Hinting";
      r.sub = "Text";
      r.py = "theme.font_hinting";
      r.tip = "How far letters snap to the screen's pixels.";
      r.words = "sharp blurry crisp soft pixel grid";
      r.changed = [] { return preferences().theme.font_hinting != preset_base().colors.font_hinting; };
      r.reset = [ctx] {
        preferences().theme.font_hinting = preset_base().colors.font_hinting;
        theme_changed(*ctx);
        preferences_save();
      };
      r.draw = [ctx](const Row &row) {
        ui_row_label("Hinting");
        int &now = preferences().theme.font_hinting;
        ImGui::SetNextItemWidth(-1.0f);
        if (ImGui::BeginCombo("##font_hinting", FONT_HINTING_NAMES[std::clamp(now, 0, 3)])) {
          for (int i = 0; i < 4; i++) {
            if (ImGui::Selectable(FONT_HINTING_NAMES[i], i == now) && i != now) {
              now = i;
              theme_changed(*ctx);
              preferences_save();
            }
          }
          ImGui::EndCombo();
        }
        tip_for(row);
      };
      ui.rows.push_back(r);
    }
    {
      Row r;
      r.label = "";
      r.name = "Subpixel Anti-Aliasing";
      r.sub = "Text";
      r.py = "theme.subpixel_aa";
      r.tip = "Sharper text on RGB screens, with faint coloured edges.";
      r.words = "cleartype lcd sharp blurry crisp colour fringe rgb";
      r.changed = [] { return preferences().theme.subpixel_aa != preset_base().colors.subpixel_aa; };
      r.reset = [ctx] {
        preferences().theme.subpixel_aa = preset_base().colors.subpixel_aa;
        theme_changed(*ctx);
        preferences_save();
      };
      r.draw = [ctx](const Row &row) {
        ui_checks_row(nullptr);
        if (ui_checkbox("Subpixel Anti-Aliasing", &preferences().theme.subpixel_aa)) {
          theme_changed(*ctx);
          preferences_save();
        }
        tip_for(row);
      };
      ui.rows.push_back(r);
    }
    {
      Row r;
      r.label = "";
      r.name = "Text Shadow";
      r.sub = "Text";
      r.py = "theme.text_shadow";
      r.tip = "A shadow under light text, so it reads on any background.";
      r.changed = [] { return preferences().theme.text_shadow != preset_base().colors.text_shadow; };
      r.reset = [ctx] {
        preferences().theme.text_shadow = preset_base().colors.text_shadow;
        theme_changed(*ctx);
        preferences_save();
      };
      r.draw = [ctx](const Row &row) {
        ui_checks_row(nullptr);
        if (ui_checkbox("Text Shadow", &preferences().theme.text_shadow)) {
          theme_changed(*ctx);
          preferences_save();
        }
        tip_for(row);
      };
      ui.rows.push_back(r);
    }
    {
      /* Text too faint against what it sits on: said under the colours. */
      Row r;
      r.sub = "Text";
      r.own_menu = true;
      r.draw = [](const Row &) {
        const ThemeColors &t = preferences().theme;
        std::string warn;
        for (const auto &[name, under] : {std::pair{"Area", t.area}, std::pair{"Panel", t.panel},
                                          std::pair{"Button", t.button}, std::pair{"Menu and Popup", t.popup}})
        {
          const float ratio = contrast_ratio(t.text, under);
          if (ratio < 3.0f) {
            char line[96];
            std::snprintf(line, sizeof(line), "Text is hard to read on %s (%.1f:1)", name, double(ratio));
            warn += (warn.empty() ? "" : "\n") + std::string(line);
          }
        }
        ui_checks_row(nullptr);
        if (warn.empty()) {
          ImGui::Dummy(ImVec2(1.0f, 1.0f));
          return;
        }
        ImGui::TextColored(ImGui::ColorConvertU32ToFloat4(ui_col(UiColor::MeaningWarningText)), "%s", warn.c_str());
      };
      ui.rows.push_back(r);
    }
    ui.rows.push_back(preview_row("Areas and Menus", [](ImDrawList *dl, ImVec2 a, ImVec2 b) {
      const ThemeColors &t = preferences().theme;
      const float row = ImGui::GetFrameHeight();
      dl->AddRectFilled(a, b, rgb_u32(t.gap));
      dl->AddRectFilled(a, ImVec2(b.x, a.y + row), rgb_u32(t.bar));
      dl->AddText(ImVec2(a.x + 8.0f, a.y + (row - ImGui::GetFontSize()) * 0.5f), rgb_u32(t.text), "File  Edit  View");
      const float mid = (a.x + b.x) * 0.5f;
      dl->AddRectFilled(ImVec2(a.x, a.y + row + 2.0f), ImVec2(mid - 1.0f, b.y), rgb_u32(t.area), 3.0f);
      dl->AddRectFilled(ImVec2(a.x + 6.0f, a.y + row + 8.0f), ImVec2(mid - 7.0f, a.y + row * 2.0f + 4.0f),
                        rgb_u32(t.panel), 3.0f);
      dl->AddRectFilled(ImVec2(mid + 1.0f, a.y + row + 2.0f), ImVec2(b.x, b.y), rgb_u32(t.area), 3.0f);
      dl->AddRectFilled(ImVec2(mid + 16.0f, a.y + row + 6.0f), ImVec2(b.x - 16.0f, b.y - 4.0f), rgb_u32(t.popup), 3.0f);
      dl->AddText(ImVec2(mid + 24.0f, a.y + row + 10.0f), rgb_u32(t.text), "Menu");
    }, 3.2f));
    ui.rows.push_back(theme_colour_row(C, "Area", &ThemeColors::area,
                                       "Behind an editor's contents, and the tab of the editor shown",
                                       "background editor window canvas back", "Areas and Menus"));
    ui.rows.push_back(theme_colour_row(C, "Panel", &ThemeColors::panel,
                                       "Panels, list rows, and a tab under the mouse",
                                       "background box section sidebar", "Areas and Menus"));
    ui.rows.push_back(theme_colour_row(C, "Title and Menu Bar", &ThemeColors::bar,
                                       "The top bar, window titles, headers and tabs", "header top menubar titlebar tabs",
                                       "Areas and Menus"));
    ui.rows.push_back(theme_colour_row(C, "Gap Between Areas", &ThemeColors::gap,
                                       "The dark lines between editors (borders a step lighter)",
                                       "border divider separator outline edge", "Areas and Menus"));
    ui.rows.push_back(theme_colour_row(C, "Menu and Popup", &ThemeColors::popup, "Menus, popovers and tooltips",
                                       "dropdown tooltip context right-click", "Areas and Menus"));
    ui.rows.push_back(preview_row("Buttons and Fields", [](ImDrawList *dl, ImVec2 a, ImVec2 b) {
      const ThemeColors &t = preferences().theme;
      const float row = ImGui::GetFrameHeight();
      dl->AddRectFilled(a, b, rgb_u32(t.area));
      const float w = (b.x - a.x - 32.0f) / 3.0f;
      const float y = a.y + (b.y - a.y - row) * 0.5f;
      dl->AddRectFilled(ImVec2(a.x + 8.0f, y), ImVec2(a.x + 8.0f + w, y + row), rgb_u32(t.button), 3.0f);
      dl->AddText(ImVec2(a.x + 14.0f, y + (row - ImGui::GetFontSize()) * 0.5f), rgb_u32(t.text), "Button");
      dl->AddRectFilled(ImVec2(a.x + 16.0f + w, y), ImVec2(a.x + 16.0f + w * 2.0f, y + row), rgb_u32(t.typed), 3.0f);
      dl->AddText(ImVec2(a.x + 22.0f + w, y + (row - ImGui::GetFontSize()) * 0.5f), rgb_u32(t.text), "Typed");
      dl->AddRectFilled(ImVec2(a.x + 24.0f + w * 2.0f, y), ImVec2(a.x + 24.0f + w * 3.0f, y + row), rgb_u32(t.button),
                        3.0f);
      dl->AddRectFilled(ImVec2(a.x + 24.0f + w * 2.0f, y), ImVec2(a.x + 24.0f + w * 2.6f, y + row), rgb_u32(t.selected),
                        3.0f);
      dl->AddText(ImVec2(a.x + 30.0f + w * 2.0f, y + (row - ImGui::GetFontSize()) * 0.5f), rgb_u32(t.text), "60%");
    }));
    ui.rows.push_back(theme_colour_row(C, "Button", &ThemeColors::button,
                                       "Number fields, buttons, checkboxes and dropdowns",
                                       "widget control input slider checkbox field", "Buttons and Fields"));
    ui.rows.push_back(theme_colour_row(C, "Text Field", &ThemeColors::typed,
                                       "Where text is typed, and a button while it is pressed",
                                       "input textbox entry pressed typed", "Buttons and Fields"));
    ui.rows.push_back(theme_colour_row(C, "Accent Color", &ThemeColors::selected,
                                       "Picked rows, slider fills, switched-on buttons and key curves",
                                       "blue highlight active picked selected selection interpolation curve key",
                                       "Buttons and Fields"));
    /* The icon colours: what icons are drawn in (each surface's Icon follows Icon unless changed). */
    for (const auto &[label, color, tip] :
         {std::tuple{"Icon", UiColor::Icon,
                     "What icons are drawn in; each surface's icons follow it."},
          std::tuple{"Icon on Accent", UiColor::IconOnAccent,
                     "Icons on a picked row in the Accent Color."},
          std::tuple{"Highlight on Picked Rows", UiColor::IconHighlightOnAccent,
                     "The clip arrow and mask symbol on a picked layer's row."},
          std::tuple{"Icon Off", UiColor::AreaIconOff,
                     "An icon that can't be used now, on an area's background."},
          std::tuple{"Toolbar Icon", UiColor::ToolbarIcon,
                     "The white parts of the toolbar's icons, menus and shelves."},
          std::tuple{"Toolbar Icon Picked", UiColor::ToolbarIconPicked,
                     "Toolbar Icon, for the picked tool on its Accent Color tile."},
          std::tuple{"Icon Rim", UiColor::IconRim,
                     "The rim round an icon that's hard to see on what it sits on."}})
    {
      Row r = named_colour_row(C, label, color, tip, "icon white dim grey gray toolbar tool picked brightness", "Icons");
      if (color != UiColor::IconRim) {
        ui.rows.push_back(r);
        continue;
      }
      /* the rim's own colour, and the choice of it under it */
      ui.rows.push_back(rim_set_colour_row(r, &ThemeColors::icon_rim_colour, "From each icon's own colours"));
      for (const Row &choice : rim_colour_rows(C, "Icon", &ThemeColors::icon_rim_colour, &ThemeColors::icon_rim_darker,
                                               "theme.icon_rim", "Icons", "Icon Rim"))
      {
        ui.rows.push_back(choice);
      }
    }
    /* The strengths every surface's quiet and faint text and icons, and its hover, press and drag, are worked out by. */
    for (const ThemeStrength &strength : theme_strengths()) {
      const char *label = strength.label;
      Row r;
      r.label = r.name = label;
      r.sub = "Strengths";
      r.py = std::string("theme.") + strength.key + "_strength";
      r.tip = strength.tip;
      r.words = "strength quiet faint off dim soft muted hidden tier icon text opacity state layer hover press "
                "pressed drag dragged picked";
      const auto m = strength.member;
      r.changed = [m] { return preferences().theme.*m != preset_base().colors.*m; };
      r.reset = [ctx, m] {
        preferences().theme.*m = preset_base().colors.*m;
        theme_changed(*ctx);
        preferences_save();
      };
      r.draw = [ctx, m, label](const Row &row) {
        ui_row_label(label);
        ImGui::SetNextItemWidth(-1.0f);
        float v = preferences().theme.*m;
        if (ui_slider_float((std::string("##strength_") + label).c_str(), &v, 0.0f, 100.0f, "%.0f%%")) {
          preferences().theme.*m = std::clamp(v, 0.0f, 100.0f);
          theme_changed(*ctx);
        }
        if (ImGui::IsItemDeactivatedAfterEdit()) {
          preferences_save();
        }
        tip_for(row);
      };
      ui.rows.push_back(r);
    }
    /* Icon Rim and Icon Saturation: sliders in percent, like the strengths. */
    for (const auto &[label, member, most, py, tip, words] :
         {std::tuple{"Icon Rim", &ThemeColors::icon_rim, 100.0f, "theme.icon_rim",
                     "How strong the dark rim round hard-to-see icons is.",
                     "icon shadow halo rim outline contrast strength"},
          std::tuple{"Icon Saturation", &ThemeColors::icon_saturation, 200.0f, "theme.icon_saturation",
                     "How colourful the toolbar's icon parts are: 0% grey, 100% as set.",
                     "icon colour color saturation chroma vivid grey gray muted parts toolbar"}})
    {
      Row r;
      r.label = r.name = label;
      r.sub = "Icons";
      r.py = py;
      r.tip = tip;
      r.words = words;
      const auto m = member;
      const float top = most;
      r.changed = [m] { return preferences().theme.*m != preset_base().colors.*m; };
      r.reset = [ctx, m] {
        preferences().theme.*m = preset_base().colors.*m;
        theme_changed(*ctx);
        preferences_save();
      };
      r.draw = [ctx, m, label, top](const Row &row) {
        ui_row_label(label);
        ImGui::SetNextItemWidth(-1.0f);
        float v = preferences().theme.*m;
        if (ui_slider_float((std::string("##icons_") + label).c_str(), &v, 0.0f, top, "%.0f%%")) {
          preferences().theme.*m = std::clamp(v, 0.0f, top);
          theme_changed(*ctx);
        }
        if (ImGui::IsItemDeactivatedAfterEdit()) {
          preferences_save();
        }
        tip_for(row);
      };
      ui.rows.push_back(r);
    }
    {
      Row r;
      r.label = "";
      r.name = "Keep Parts Readable";
      r.sub = "Icons";
      r.py = "theme.parts_readable";
      r.tip = "Make icon parts light or dark enough to stand out from their tile.";
      r.words = "icon parts readable contrast legible light theme toolbar";
      r.changed = [] { return preferences().theme.parts_readable != preset_base().colors.parts_readable; };
      r.reset = [ctx] {
        preferences().theme.parts_readable = preset_base().colors.parts_readable;
        theme_changed(*ctx);
        preferences_save();
      };
      r.draw = [ctx](const Row &row) {
        ui_checks_row(nullptr);
        if (ui_checkbox("Keep Parts Readable", &preferences().theme.parts_readable)) {
          theme_changed(*ctx);
          preferences_save();
        }
        tip_for(row);
      };
      ui.rows.push_back(r);
    }
    {
      static const char *const NAMES[] = {"Keep Colours", "Follow On Accent"};
      Row r;
      r.label = r.name = "Parts on Accent";
      r.sub = "Icons";
      r.py = "theme.parts_on_accent";
      r.tip = "The picked tool's coloured icon parts: kept, or in Toolbar Icon Picked.";
      r.words = "icon parts accent picked tool tile colour color";
      r.changed = [] { return preferences().theme.parts_on_accent != preset_base().colors.parts_on_accent; };
      r.reset = [ctx] {
        preferences().theme.parts_on_accent = preset_base().colors.parts_on_accent;
        theme_changed(*ctx);
        preferences_save();
      };
      r.draw = [ctx](const Row &row) {
        ui_row_label("Parts on Accent");
        int &now = preferences().theme.parts_on_accent;
        ImGui::SetNextItemWidth(-1.0f);
        if (ImGui::BeginCombo("##parts_on_accent", NAMES[std::clamp(now, 0, 1)])) {
          for (int i = 0; i < 2; i++) {
            if (ImGui::Selectable(NAMES[i], i == now) && i != now) {
              now = i;
              theme_changed(*ctx);
              preferences_save();
            }
          }
          ImGui::EndCombo();
        }
        tip_for(row);
      };
      ui.rows.push_back(r);
    }
    /* Icon parts: each coloured part of the toolbar's pictures, its own named colour. */
    for (const auto &[label, color, tip] :
         {std::tuple{"Selection", UiColor::IconPartSelection, "The dashed box round Select Box, Lasso and Magic Wand."},
          std::tuple{"Vector", UiColor::IconPartVector,
                     "The Vector tools. Turns with the Vector layer colour."},
          std::tuple{"Sculpt", UiColor::IconPartSculpt, "The Sculpt brushes on vector layers."},
          std::tuple{"Motion Path", UiColor::IconPartMotionPath,
                     "The Motion Path tool. Turns with the motion path colour."},
          std::tuple{"Motion Path Soft", UiColor::IconPartMotionPathSoft,
                     "The Motion Path tool's paler part and the timeline button's dots."},
          std::tuple{"Raster", UiColor::IconPartRaster, "The Raster tools. Turns with the Raster layer colour."},
          std::tuple{"Raster Sculpt", UiColor::IconPartRasterSculpt, "The Sculpt brushes on raster layers."},
          std::tuple{"Annotate", UiColor::IconPartAnnotate, "The Annotate tool."},
          std::tuple{"Onion Skins", UiColor::IconPartOnion, "The ghosts in the timeline's Onion Skins button."},
          std::tuple{"Bones", UiColor::IconPartBones, "Transform Bones. Turns with the Bone Group colour."},
          std::tuple{"Cursor", UiColor::IconPartCursor, "The Cursor tool's red ring."},
          std::tuple{"Cursor Bright", UiColor::IconPartCursorBright, "The cursor's red ring on the canvas."}})
    {
      ui.rows.push_back(named_colour_row(C, label, color, tip, "icon part colour color toolbar tool picture", "Icon Parts"));
    }
    /* Meaning colours: each a base its fills, lines, tints and words are worked out from (All Colours has them all). */
    for (const auto &[label, color, tip] :
         {std::tuple{"Highlight", UiColor::MeaningHighlight,
                     "Drop marks, drag targets, outlines saying here, peeked layers and masks."},
          std::tuple{"Warning", UiColor::MeaningWarning, "Draw order rules and things that need a look."},
          std::tuple{"Error", UiColor::MeaningError, "Missing or broken targets."},
          std::tuple{"Info", UiColor::MeaningInfo, "References, linked things and shape handles."},
          std::tuple{"Good", UiColor::MeaningGood, "On and working."},
          std::tuple{"Guide", UiColor::MeaningGuide, "Guides and their render switch."}})
    {
      ui.rows.push_back(named_colour_row(C, label, color, tip,
                                         "meaning highlight warning error info good guide status semantic", "Meaning"));
    }
    {
      Row r;
      r.label = "";
      r.name = "Colour-blind Friendly";
      r.sub = "Meaning";
      r.py = "theme.colour_blind";
      r.tip = "Tell meaning and weight colours apart by lightness, not only hue.";
      r.words = "colour color blind blindness deuteranopia protanopia accessible accessibility meaning weight";
      r.changed = [] { return preferences().theme.colour_blind != preset_base().colors.colour_blind; };
      r.reset = [ctx] {
        preferences().theme.colour_blind = preset_base().colors.colour_blind;
        theme_changed(*ctx);
        preferences_save();
      };
      r.draw = [ctx](const Row &row) {
        ui_checks_row(nullptr);
        if (ui_checkbox("Colour-blind Friendly", &preferences().theme.colour_blind)) {
          theme_changed(*ctx);
          preferences_save();
        }
        tip_for(row);
      };
      ui.rows.push_back(r);
    }
    s.panels.push_back(ui);

    /* What sits on each surface: its text and icons in their tiers and its Accent Mark, each changeable on that surface
     * alone (they follow Text and Icon and the strengths until changed). */
    Panel on{"On Each Surface", {}};
    on.rows.push_back(text_row("Each surface's text and icons follow Text, Icon and the strengths above. Change them "
                               "here for one surface alone."));
    {
      static const std::pair<const char *, const char *> SURFACES[] = {
          {"area", "Areas"},        {"panel", "Panels"},     {"list", "Lists"},
          {"header", "Headers"},    {"popup", "Menus"},      {"tooltip", "Tooltips"},
          {"button", "Buttons"},    {"field", "Text Fields"}, {"toolbar", "Toolbar"},
          {"timeline", "Timeline"}, {"viewport_header", "Viewport Header"}};
      static const std::pair<const char *, const char *> ROLES[] = {
          {".text", "Text"},       {".quiet", "Quiet"},          {".off", "Off"},
          {".faint", "Faint"},     {".icon", "Icon"},            {".icon.quiet", "Icon Quiet"},
          {".icon.off", "Icon Off"}, {".icon.faint", "Icon Faint"}, {".accent", "Accent Mark"}};
      for (const auto &[surface, label] : SURFACES) {
        for (const auto &[role, role_label] : ROLES) {
          UiColor c;
          if (!ui_color_find(std::string(surface) + role, &c)) {
            continue;
          }
          Row r = named_colour_row(C, role_label, c, ui_color_description(c), std::string("on ") + label, label);
          r.sub_closed = true;
          on.rows.push_back(std::move(r));
        }
      }
    }
    s.panels.push_back(on);

    Panel layers{"Layer Types", {}};
    layers.rows.push_back(preview_row("", [](ImDrawList *dl, ImVec2 a, ImVec2 b) {
      const ThemeColors &t = preferences().theme;
      dl->AddRectFilled(a, b, rgb_u32(t.area));
      const float row = (b.y - a.y) / 2.0f, icon = std::round(ImGui::GetFontSize() * 1.1f);
      const std::pair<const char *, uint32_t> kinds[] = {{"layer_vector", t.layer_vector},
                                                         {"layer_raster", t.layer_raster},
                                                         {"layer_bone", t.layer_bone},
                                                         {"layer_group", t.text}};
      const char *names[] = {"Vector", "Raster", "Bones", "Group"};
      float x = a.x + 10.0f;
      for (int i = 0; i < 4; i++) {
        const ImVec2 c(x + icon * 0.5f, a.y + row);
        if (!ui_icon_centered(dl, kinds[i].first, c, icon, rgb_u32(kinds[i].second))) {
          dl->AddCircleFilled(c, icon * 0.35f, rgb_u32(kinds[i].second));
        }
        dl->AddText(ImVec2(x + icon + 4.0f, a.y + row - ImGui::GetFontSize() * 0.5f), rgb_u32(t.text), names[i]);
        x += (b.x - a.x - 20.0f) / 4.0f;
      }
    }, 1.6f));
    layers.rows.push_back(theme_colour_row(C, "Vector", &ThemeColors::layer_vector,
                                           "Vector layers' icons and their Properties tab",
                                           "green layer kind icon text gradient", ""));
    layers.rows.push_back(theme_colour_row(C, "Raster", &ThemeColors::layer_raster,
                                           "Raster and media layers' icons and their Properties tab",
                                           "red layer kind icon pixels media image", ""));
    layers.rows.push_back(theme_colour_row(C, "Bone Group", &ThemeColors::layer_bone,
                                           "Bone groups' icons and their Properties tab",
                                           "purple violet layer kind icon armature rig skeleton", ""));
    layers.rows.push_back(theme_colour_row(C, "Universal Layer Color", &ThemeColors::accent,
                                           "Properties' Layer, Masking and Modifiers tabs, and references",
                                           "blue icon tab modifiers masking reference link universal", ""));
    layers.rows.push_back(text_row("Plain groups take the text colour."));
    s.panels.push_back(layers);

    /* The timeline's keys: shown here, not only among All Colours. */
    Panel timeline{"Timeline", {}};
    timeline.rows.push_back(preview_row("", [](ImDrawList *dl, ImVec2 a, ImVec2 b) {
      dl->AddRectFilled(a, b, ui_col(UiColor::TimelineRegion));
      const float y = (a.y + b.y) * 0.5f, r = ImGui::GetFrameHeight() * 0.32f;
      const auto diamond = [&](float x, float s, ImU32 fill, ImU32 edge) {
        const ImVec2 d[4] = {ImVec2(x, y - s), ImVec2(x + s, y), ImVec2(x, y + s), ImVec2(x - s, y)};
        dl->AddConvexPolyFilled(d, 4, fill);
        if ((edge >> IM_COL32_A_SHIFT) != 0) {
          dl->AddPolyline(d, 4, edge, ImDrawFlags_Closed, 1.0f);
        }
      };
      const float step = (b.x - a.x) / 6.0f;
      for (const auto &[x, fill] : {std::pair{1.0f, ui_col(UiColor::TimelineKey)},
                                    std::pair{2.0f, ui_col(UiColor::TimelineKeySelected)},
                                    std::pair{3.0f, ui_col(UiColor::TimelineKey)}})
      {
        diamond(a.x + step * x, r, fill, theme_key_rim(fill));
      }
      diamond(a.x + step * 3.0f, r * 0.5f, ui_col(UiColor::TimelineKeyHole), IM_COL32(0, 0, 0, 0));
      for (const auto &[x, fill] : {std::pair{a.x + step * 4.0f, ui_col(UiColor::TimelineKeyBreakdown)},
                                    std::pair{a.x + step * 5.0f, ui_col(UiColor::TimelineKeyBreakdownSelected)}})
      {
        dl->AddCircleFilled(ImVec2(x, y), r * 0.6f, fill);
        dl->AddCircle(ImVec2(x, y), r * 0.6f, theme_key_rim(fill), 0, 1.0f);
      }
    }, 1.6f));
    for (const auto &[label, color, tip, words] :
         {std::tuple{"Key", UiColor::TimelineKey, "A key in the timeline", "keyframe diamond fill"},
          std::tuple{"Selected Key", UiColor::TimelineKeySelected, "A selected key", "keyframe diamond picked fill"},
          std::tuple{"Key Rim", UiColor::TimelineKeyOutline, "The edge round every key and breakdown in the timeline",
                     "keyframe diamond rim outline edge border stroke line"},
          std::tuple{"Key Hole", UiColor::TimelineKeyHole,
                     "The hole in a key only some of a folded row's channels have", "keyframe hollow empty middle"},
          std::tuple{"Breakdown", UiColor::TimelineKeyBreakdown, "A breakdown key (a small circle)",
                     "keyframe circle fill"},
          std::tuple{"Selected Breakdown", UiColor::TimelineKeyBreakdownSelected, "A selected breakdown key",
                     "keyframe circle picked fill"}})
    {
      Row r = named_colour_row(C, label, color, tip, words, "");
      if (color != UiColor::TimelineKeyOutline) {
        timeline.rows.push_back(r);
        continue;
      }
      timeline.rows.push_back(rim_set_colour_row(r, &ThemeColors::key_rim_colour, "From each key's own colour"));
      for (const Row &choice : rim_colour_rows(C, "Key", &ThemeColors::key_rim_colour, &ThemeColors::key_rim_darker,
                                               "theme.key_rim", "", "Key Rim"))
      {
        timeline.rows.push_back(choice);
      }
    }
    /* What shows motion paths in the timeline: the waves between keys whose path bends, and the picked stretches'
     * teal (turned with the Path colour under Viewport Overlays). */
    for (const auto &[label, color, tip, words] :
         {std::tuple{"Bent Path", UiColor::TimelineBentPath,
                     "The wave between keys where the motion path bends",
                     "motion path wave wavy bezier control point handles curve stretch grey"},
          std::tuple{"Bent Path Keys Picked", UiColor::TimelineBentPathKeys,
                     "The bent-path wave with both keys picked",
                     "motion path wave wavy selected orange"},
          std::tuple{"Bent Path Stretch Picked", UiColor::TimelineBentPathPicked,
                     "The wave on a picked stretch of a motion path", "motion path wave wavy selected teal"},
          std::tuple{"Picked Stretch", UiColor::TimelinePathStretch,
                     "The shade on a picked stretch of a motion path",
                     "motion path stretch selected teal band shade"},
          std::tuple{"Other Picked Stretches", UiColor::TimelinePathStretchOther,
                     "The shade on the other picked stretches", "motion path stretch selected teal band shade"},
          std::tuple{"Key Header Path", UiColor::TimelineKeyHeaderPath,
                     "The key header's button while a stretch is picked", "motion path stretch teal button"},
          std::tuple{"Key Header Path Hover", UiColor::TimelineKeyHeaderPathHover,
                     "The key header's button with a stretch picked, under the pointer",
                     "motion path stretch teal button hover"},
          std::tuple{"Key Header Path Curve", UiColor::TimelineKeyHeaderPathCurve,
                     "The interpolation curve on the key header's button with a stretch picked",
                     "motion path stretch teal interpolation"},
          std::tuple{"Key Header Path Text", UiColor::TimelineKeyHeaderPathText,
                     "The key header's name of the stretches picked", "motion path stretch teal label"}})
    {
      timeline.rows.push_back(named_colour_row(C, label, color, tip, words, "Motion Paths"));
    }
    s.panels.push_back(timeline);

    Panel overlays{"Viewport Overlays", {}};
    overlays.rows.push_back(
        text_row("Where a wire or path is hard to see on the drawing under it, it turns lighter or darker by itself."));
    overlays.rows.push_back(overlay_colour_row("Point Selected", &OverlayColors::point_selected,
                                               "Picked points, keys, control points and motion path dots.",
                                               "orange picked highlight point vertex key control active", ""));
    overlays.rows.push_back(preview_row("Vectors", [](ImDrawList *dl, ImVec2 a, ImVec2 b) {
      const Preferences &p = preferences();
      dl->AddRectFilled(a, b, rgb_u32(0x3D3D3D));
      const float y = (a.y + b.y) * 0.5f, x0 = a.x + 20.0f, x1 = b.x - 20.0f;
      dl->AddBezierCubic(ImVec2(x0, y + 10.0f), ImVec2(x0 + 60.0f, y - 25.0f), ImVec2(x1 - 60.0f, y + 25.0f),
                         ImVec2(x1, y - 10.0f), rgb_u32(p.wire_color), 1.2f);
      const ImVec2 m((x0 + x1) * 0.5f, y);
      dl->AddLine(m, ImVec2(m.x - 30.0f, m.y - 8.0f), rgb_u32(p.handle_color), 1.2f);
      dl->AddCircleFilled(ImVec2(m.x - 30.0f, m.y - 8.0f), 2.5f, rgb_u32(p.handle_color));
      dl->AddLine(m, ImVec2(m.x + 30.0f, m.y + 8.0f), rgb_u32(p.handle_selected), 1.2f);
      dl->AddCircleFilled(ImVec2(m.x + 30.0f, m.y + 8.0f), 2.5f, rgb_u32(p.handle_selected));
      dl->AddRectFilled(ImVec2(m.x - 2.5f, m.y - 2.5f), ImVec2(m.x + 2.5f, m.y + 2.5f), rgb_u32(p.point_selected));
      dl->AddRectFilled(ImVec2(x0 - 2.5f, y + 7.5f), ImVec2(x0 + 2.5f, y + 12.5f), rgb_u32(p.wire_color));
    }));
    overlays.rows.push_back(overlay_colour_row("Wire", &OverlayColors::wire, "Vector wires and points",
                                               "grey gray line curve outline edge vertex", "Vectors"));
    overlays.rows.push_back(overlay_colour_row("Handle", &OverlayColors::handle, "A vector handle's line and tip",
                                               "red pink tangent bezier", "Vectors"));
    overlays.rows.push_back(overlay_colour_row("Handle Selected", &OverlayColors::handle_selected,
                                               "A vector handle's line where it is picked",
                                               "red picked tangent bezier active", "Vectors"));
    overlays.rows.push_back(preview_row("Motion Paths", [](ImDrawList *dl, ImVec2 a, ImVec2 b) {
      const Preferences &p = preferences();
      dl->AddRectFilled(a, b, rgb_u32(0x3D3D3D));
      const float y = (a.y + b.y) * 0.5f;
      float prev_x = a.x + 16.0f, prev_y = y + 8.0f;
      for (int i = 0; i <= 12; i++) {
        const float x = a.x + 16.0f + (b.x - a.x - 32.0f) * float(i) / 12.0f;
        const float yy = y + 8.0f - std::sin(float(i) / 12.0f * 3.14159f) * 16.0f;
        if (i > 0) {
          dl->AddLine(ImVec2(prev_x, prev_y), ImVec2(x, yy), rgb_u32(p.path_color), 1.2f);
        }
        dl->AddCircleFilled(ImVec2(x, yy), 2.0f, rgb_u32(p.path_color));
        prev_x = x;
        prev_y = yy;
      }
      const ImVec2 m((a.x + b.x) * 0.5f, y - 8.0f);
      dl->AddLine(m, ImVec2(m.x - 26.0f, m.y), rgb_u32(p.path_handle_color), 1.2f);
      dl->AddCircleFilled(ImVec2(m.x - 26.0f, m.y), 2.2f, rgb_u32(p.path_handle_color));
      dl->AddLine(m, ImVec2(m.x + 26.0f, m.y), rgb_u32(p.path_handle_selected), 1.2f);
      dl->AddCircleFilled(ImVec2(m.x + 26.0f, m.y), 2.2f, rgb_u32(p.path_handle_selected));
      dl->AddRect(ImVec2(m.x - 3.3f, m.y - 3.3f), ImVec2(m.x + 3.3f, m.y + 3.3f), rgb_u32(p.point_selected), 0.0f, 0,
                  1.5f);
    }));
    overlays.rows.push_back(overlay_colour_row("Path", &OverlayColors::path,
                                               "A motion path's line and dots",
                                               "teal trail trajectory onion dots", "Motion Paths"));
    overlays.rows.push_back(overlay_colour_row("Key Handle", &OverlayColors::path_handle,
                                               "A motion path handle's line and tip",
                                               "purple violet tangent bezier", "Motion Paths"));
    overlays.rows.push_back(overlay_colour_row("Key Handle Selected", &OverlayColors::path_handle_selected,
                                               "A motion path key's or control point's handle where it is picked",
                                               "purple violet picked tangent bezier", "Motion Paths"));
    s.panels.push_back(overlays);

    /* Every named colour, for changes the colours above don't reach: behind Show All Colours. */
    Panel all{"All Colours", {}};
    {
      Row r;
      r.own_menu = true;
      r.name = "Show All Colours";
      r.tip = "List every interface colour to change one by one.";
      r.words = "advanced all colours colors named every each list";
      r.draw = [](const Row &row) {
        ui_checks_row("Advanced");
        ui_checkbox("Show All Colours", &g.all_colours);
        tip_for(row);
      };
      all.rows.push_back(r);
    }
    {
      Row r;
      r.own_menu = true;
      r.name = "Check Theme";
      r.tip = "List the text, icons and marks that are hard to read, each with Fix.";
      r.words = "check theme readable readability contrast wcag accessibility fix set matching wildcard pattern";
      /* never changed itself, but found by a search */
      r.changed = [] { return false; };
      r.draw = [](const Row &row) {
        ui_checks_row(nullptr);
        if (ui_button("Check Theme...")) {
          g.check_open_request = true;
        }
        tip_for(row);
        ImGui::SameLine();
        if (ui_button("Set Matching...")) {
          g.matching_open_request = true;
        }
        tip_for(row);
      };
      all.rows.push_back(r);
    }
    {
      Row r;
      r.own_menu = true;
      r.advanced = true;
      r.name = "View";
      r.tip = "List colours by name, or as a tree by what they follow.";
      r.words = "tree follows view by name";
      r.draw = [](const Row &row) {
        ui_row_label("View");
        ImGui::SetNextItemWidth(-FLT_MIN);
        const char *views[] = {"By Name", "By What It Follows"};
        ImGui::Combo("##all_view", &g.all_view, views, 2);
        tip_for(row);
      };
      all.rows.push_back(r);
    }
    {
      Row r;
      r.own_menu = true;
      r.advanced = true;
      r.tree = true;
      r.draw = [](const Row &) { colour_tree_draw(); };
      all.rows.push_back(r);
    }
    {
      /* "list.row_alt" as "Row Alt" under "List", "timeline.key.outline" as "Key Outline" under "Timeline"; names
       * without a group under General. */
      const auto pretty = [](std::string w) {
        std::replace(w.begin(), w.end(), '_', ' ');
        std::replace(w.begin(), w.end(), '.', ' ');
        for (size_t i = 0; i < w.size(); i++) {
          if (i == 0 || w[i - 1] == ' ') {
            w[i] = char(std::toupper(static_cast<unsigned char>(w[i])));
          }
        }
        return w;
      };
      std::vector<Row> colours;
      for (int i = 0; i < UI_COLOR_COUNT; i++) {
        const UiColor col = UiColor(i);
        const std::string name = ui_color_name(col);
        const size_t dot = name.find('.');
        Row r = named_colour_row(C, pretty(dot == std::string::npos ? name : name.substr(dot + 1)), col,
                                 ui_color_description(col), "",
                                 dot == std::string::npos ? "General" : pretty(name.substr(0, dot)));
        r.advanced = true;
        colours.push_back(std::move(r));
      }
      std::stable_sort(colours.begin(), colours.end(), [](const Row &a, const Row &b) {
        return (a.sub != "General") < (b.sub != "General") || ((a.sub != "General") == (b.sub != "General") && a.sub < b.sub);
      });
      for (Row &r : colours) {
        all.rows.push_back(std::move(r));
      }
    }
    s.panels.push_back(all);
    out.push_back(std::move(s));
  }

  /* --- Input. */
  {
    Section s{"input", "Input", 2, "inputs", {}};
    Panel tablet{"Tablet", {}};
#ifdef _WIN32
    /* (One way for pens to come on Linux.) */
    {
      Row r;
      r.label = r.name = "Tablet API";
      r.py = "tablet_api";
      r.words = "pen wacom wintab ink";
      r.tip = "How the pen is read. Automatic suits nearly everyone.";
      r.changed = [] { return preferences().tablet_api != Preferences{}.tablet_api; };
      r.reset = [ctx] { operator_call(*ctx, "preferences.tablet_api_set", {{"api", "AUTOMATIC"}}); };
      r.draw = [ctx](const Row &row) {
        ui_row_label("Tablet API");
        static const char *const apis[] = {"Automatic", "Windows Ink", "WinTab"};
        static const char *const ids[] = {"AUTOMATIC", "WINDOWS_INK", "WINTAB"};
        int api = std::clamp(preferences().tablet_api, 0, 2);
        ImGui::SetNextItemWidth(-1.0f);
        if (ImGui::Combo("##tablet_api", &api, apis, 3)) {
          operator_call(*ctx, "preferences.tablet_api_set", {{"api", ids[api]}});
        }
        tip_for(row);
      };
      tablet.rows.push_back(r);
    }
    {
      Row r;
      r.own_menu = true;
      r.draw = [](const Row &) {
        ui_checks_row(nullptr);
        ImGui::TextDisabled("%s", tablet_status().c_str());
      };
      tablet.rows.push_back(r);
    }
#endif
    {
      Row r = slider_row("Prediction", &Preferences::pen_prediction, 0.0f, 30.0f,
                         prefs.pen_prediction > 0.0f ? "%.0f ms" : "Off",
                         "Draw the line ahead of the pen, so it keeps up with your hand.",
                         "pen_prediction");
      tablet.rows.push_back(r);
    }
    s.panels.push_back(tablet);
    Panel mouse{"Mouse", {}};
    mouse.rows.push_back(slider_row("Click Reach", &Preferences::click_reach, 0.5f, 3.0f, "%.2fx",
                                    "How far from a point, handle or line a click still takes it.",
                                    "click_reach"));
    mouse.rows.push_back(check_row("Moving", "Continuous Grab", &Preferences::continuous_grab,
                                   "The cursor wraps round the editor's edges while moving things.",
                                   "use_mouse_continuous"));
    s.panels.push_back(mouse);
    Panel nav{"Navigation", {}};
    nav.rows.push_back(check_row("Zoom", "Zoom to Mouse Position", &Preferences::zoom_to_mouse,
                                 "Zoom at the mouse, not the middle of the view.",
                                 "use_zoom_to_mouse"));
    nav.rows.push_back(check_row("", "Invert Wheel Zoom", &Preferences::invert_zoom_wheel,
                                 "Rolling the wheel away from you zooms out instead of in.", "invert_zoom_wheel"));
    {
      Row r = slider_row("Zoom Speed", &Preferences::zoom_speed, 0.25f, 3.0f, "%.2fx",
                         "How far one notch of the wheel, a Ctrl middle drag or a pinch zooms.", "zoom_speed");
      r.words = "wheel scroll";
      nav.rows.push_back(r);
    }
    s.panels.push_back(nav);
    Panel curve{"Pressure Curve", {}};
    {
      Row r;
      r.label = r.name = "Curve";
      r.py = "pressure_curve";
      r.own_menu = true;
      r.words = "pen pressure softness";
      r.tip = "How your pen's pressure maps to the pressure brushes draw with.";
      r.changed = [] { return !preferences().pen_pressure_curve.empty(); };
      r.reset = [] {
        preferences().pen_pressure_curve = {};
        preferences_save();
      };
      r.draw = [](const Row &row) {
        ui_row_label("Curve");
        bool done = false;
        ui_curve_graph(preferences().pen_pressure_curve, timing_even(),
                       "Pressed (across) against drawn pressure (up).\n"
                       "Ctrl click adds a point, X removes one, Alt frees a handle, V or right-click sets handles",
                       &done);
        if (done) {
          preferences_save();
        }
        (void)row;
      };
      curve.rows.push_back(r);
    }
    {
      Row r;
      r.own_menu = true;
      r.tip = "Back to a straight line: the pressure as the pen gives it";
      r.draw = [](const Row &row) {
        ui_checks_row(nullptr);
        ImGui::BeginDisabled(preferences().pen_pressure_curve.empty());
        if (ui_button("Reset##pressure_curve", ui_space(80.0f))) {
          preferences().pen_pressure_curve = {};
          preferences_save();
        }
        ImGui::EndDisabled();
        tip_for(row);
      };
      curve.rows.push_back(r);
    }
    curve.rows.push_back(text_row("Drag points and handles (Alt frees a handle). Ctrl click adds a point, X takes one "
                                  "out, V or right-click sets its handles."));
    {
      Row r;
      r.label = r.name = "Try It";
      r.own_menu = true;
      r.tip = "Draw here with your pen to try the curve.";
      r.draw = [](const Row &row) {
        ui_row_label("Try It");
        const float w = ImGui::GetContentRegionAvail().x, h = std::round(ImGui::GetFrameHeight() * 4.0f);
        const ImVec2 a = ImGui::GetCursorScreenPos(), b(a.x + w, a.y + h);
        ImGui::InvisibleButton("##pad", ImVec2(w, h));
        tip_for(row);
        const ImGuiIO &io = ImGui::GetIO();
        const bool pen = io.MouseSource == ImGuiMouseSource_Pen || tablet_state().touching;
        if (ImGui::IsItemActivated()) {
          g.pad_lines.emplace_back();
        }
        if (ImGui::IsItemActive() && !g.pad_lines.empty()) {
          const float raw = pen ? std::clamp(tablet_state().pressure, 0.0f, 1.0f) : 0.5f;
          const TimingCurve &c = preferences().pen_pressure_curve;
          const float q = c.empty() ? raw : std::clamp(timing_progress(c, raw), 0.0f, 1.0f);
          const float x = (io.MousePos.x - a.x) / std::max(w, 1.0f), y = (io.MousePos.y - a.y) / std::max(h, 1.0f);
          const float width = 0.5f + q * 6.0f;
          std::vector<ImVec4> &line = g.pad_lines.back();
          if (!line.empty()) {
            /* Dabs close enough to read as a line. */
            const ImVec4 last = line.back();
            const float dx = (x - last.x) * w, dy = (y - last.y) * h;
            const int n = int(std::ceil(std::hypot(dx, dy) / 1.5f));
            for (int i = 1; i <= n; i++) {
              const float t = float(i) / float(n);
              line.push_back(ImVec4(last.x + (x - last.x) * t, last.y + (y - last.y) * t, last.z + (width - last.z) * t, 0));
            }
          }
          else {
            line.push_back(ImVec4(x, y, width, 0));
          }
          char text[96];
          std::snprintf(text, sizeof(text), "Pressure %.2f -> %.2f%s", double(raw), double(q),
                        pen ? "" : " (a mouse gives 0.50)");
          g.pad_read = text;
        }
        ImDrawList *dl = ImGui::GetWindowDrawList();
        const ThemeColors &t = preferences().theme;
        dl->AddRectFilled(a, b, rgb_u32(t.typed), 3.0f);
        dl->PushClipRect(a, b, true);
        const ImU32 ink = theme_dark() ? ui_col(UiColor::PreferencesPadInk) : rgb_u32(t.text);
        for (const std::vector<ImVec4> &line : g.pad_lines) {
          for (const ImVec4 &d : line) {
            dl->AddCircleFilled(ImVec2(a.x + d.x * w, a.y + d.y * h), std::max(0.4f, d.z * ui_space(1.0f) * 0.5f), ink);
          }
        }
        dl->PopClipRect();
        ImGui::TextDisabled("%s", g.pad_read.c_str());
        ImGui::SameLine();
        if (ui_button("Clear##pad")) {
          g.pad_lines.clear();
          g.pad_read = "Draw with your pen";
        }
      };
      curve.rows.push_back(r);
    }
    s.panels.push_back(curve);
    out.push_back(std::move(s));
  }

  /* --- Keymap. */
  {
    Section s{"keymap", "Keymap", 2, "keymap", {}};
    Panel km{"Keymap", {}, true};
    Row r;
    r.own_menu = true;
    r.label = r.name = "Keymap";
    r.words = "shortcut hotkey key binding";
    r.changed = [] {
      for (const std::string &name : km_order()) {
        if (keymaps().changed(name)) {
          return true;
        }
      }
      return false;
    };
    r.reset = [] {
      keymaps().restore_all();
      preferences().keymap_changes.clear();
      preferences_save();
    };
    r.draw = [](const Row &) { keymap_draw(); };
    km.rows.push_back(r);
    s.panels.push_back(km);
    out.push_back(std::move(s));
  }

  /* --- Save & Load. */
  {
    Section s{"saveload", "Save & Load", 3, "filepaths", {}};
    Panel autosave{"Auto Save", {}};
    autosave.rows.push_back(check_row("", "Auto Save", &Preferences::auto_save,
                                      "Save a copy every few minutes, for File > Recover.",
                                      "use_auto_save_temporary_files"));
    {
      Row r = int_row("Timer (Minutes)", &Preferences::auto_save_minutes, 1, 60, "How often the copy is kept.",
                      "auto_save_time");
      r.words = "autosave interval";
      autosave.rows.push_back(r);
    }
    {
      Row r;
      r.label = r.name = "Folder";
      r.py = "temporary_directory";
      r.words = "autosave recover temporary";
      r.tip = "Where the copies go. File > Recover looks here.";
      r.changed = [] { return !preferences().auto_save_dir.empty(); };
      r.reset = [] {
        preferences().auto_save_dir.clear();
        preferences_save();
      };
      r.draw = [](const Row &row) {
        ui_row_label("Folder");
        const float button = ImGui::GetFrameHeight();
        std::string shown = autosave_dir();
        ImGui::SetNextItemWidth(ImGui::GetContentRegionAvail().x - button - 2.0f);
        const bool entered = ui_input_text("##autosave_dir", &shown, ImGuiInputTextFlags_EnterReturnsTrue);
        /* Left with Tab or a click elsewhere it is taken too, as every field here (Esc puts it back). */
        if ((entered || ImGui::IsItemDeactivatedAfterEdit()) && shown != autosave_dir()) {
          preferences().auto_save_dir = shown;
          preferences_save();
        }
        tip_for(row);
        ImGui::SameLine(0.0f, 2.0f);
        if (ui_button("...##autosave_dir_pick", button)) {
          file_dialog_folder([](const std::string &path) {
            preferences().auto_save_dir = path;
            preferences_save();
          });
        }
        if (ImGui::IsItemHovered(ImGuiHoveredFlags_DelayNormal)) {
          ImGui::SetTooltip("Pick a folder");
        }
      };
      autosave.rows.push_back(r);
    }
    s.panels.push_back(autosave);
    Panel saving{"Saving", {}};
    {
      Row r = int_row("Save Versions", &Preferences::save_versions, 0, 32,
                      "How many earlier saves to keep beside the file.",
                      "save_version");
      r.words = "backup oanim1";
      saving.rows.push_back(r);
    }
    {
      Row r = int_row("Recent Files", &Preferences::recent_files, 0, 30, "How many files File > Open Recent lists.",
                      "recent_files");
      r.words = "open recent history";
      saving.rows.push_back(r);
    }
    s.panels.push_back(saving);
    out.push_back(std::move(s));
  }

  /* --- File Paths. */
  {
    Section s{"files", "File Paths", 3, "filepaths", {}};
    Panel lib{"Asset Library", {}};
    {
      Row r;
      r.label = r.name = "Folder";
      r.py = "asset_library";
      r.words = "asset library brushes";
      r.tip = "Where your brushes, brush shapes and grains are kept";
      r.own_menu = true;
      r.draw = [ctx](const Row &row) {
        ui_row_label("Folder");
        const std::string &library = preferences().asset_library;
        const float bw = ui_space(80.0f);
        const ImVec2 at = ImGui::GetCursorScreenPos();
        const float w = ImGui::GetContentRegionAvail().x - bw - 2.0f;
        ImGui::Dummy(ImVec2(w, ImGui::GetFrameHeight()));
        tip_for(row);
        ImDrawList *dl = ImGui::GetWindowDrawList();
        dl->PushClipRect(at, ImVec2(at.x + w - 4.0f, at.y + ImGui::GetFrameHeight()), true);
        dl->AddText(ImVec2(at.x, at.y + (ImGui::GetFrameHeight() - ImGui::GetFontSize()) * 0.5f),
                    ImGui::GetColorU32(library.empty() ? ImGuiCol_TextDisabled : ImGuiCol_Text),
                    library.empty() ? "(not set)" : library.c_str());
        dl->PopClipRect();
        ImGui::SameLine(0.0f, 2.0f);
        if (ui_button("Change...##library", bw)) {
          operator_call(*ctx, "preferences.asset_library_set");
        }
      };
      lib.rows.push_back(r);
    }
    {
      Row r;
      r.label = r.name = "Brushes";
      r.own_menu = true;
      r.tip = "Brushes and brush shapes found in the asset library.";
      r.draw = [ctx](const Row &row) {
        ui_row_label("Brushes");
        ImGui::AlignTextToFramePadding();
        ImGui::Text("%d brushes, %d brush shapes", int(library_brush_presets().size()), int(brushes().size()));
        tip_for(row);
        ImGui::SameLine();
        ImGui::BeginDisabled(!asset_library_ready());
        if (ui_button("Reload##brushes")) {
          operator_call(*ctx, "preferences.brushes_reload");
        }
        ImGui::EndDisabled();
      };
      lib.rows.push_back(r);
    }
    s.panels.push_back(lib);
    out.push_back(std::move(s));
  }

  /* --- System. */
  {
    Section s{"system", "System", 3, "system", {}};
    Panel mem{"Memory & Limits", {}};
    {
      Row r = int_row("Undo Steps", &Preferences::undo_steps, 1, 256,
                      "How many edits Ctrl Z can go back; more use more memory.",
                      "undo_steps", [] { UndoStack::steps_max() = size_t(std::clamp(preferences().undo_steps, 1, 256)); });
      r.words = "history ctrl z redo memory";
      mem.rows.push_back(r);
    }
    s.panels.push_back(mem);
    /* How the viewport draws on this computer; renders keep the document's (Document > Quality). */
    Panel view{"Viewport", {}};
    {
      Row r = int_row("Quality", &Preferences::viewport_quality, 1, 64,
                      "Curve smoothness in the viewport: lower is faster.",
                      "viewport_quality");
      r.words = "stroke resolution curves smooth speed performance";
      view.rows.push_back(r);
    }
    {
      Row r = int_row("Samples", &Preferences::viewport_samples, 1, 16,
                      "Anti-aliasing samples per pixel in the viewport; more use more GPU memory.",
                      "viewport_samples");
      r.words = "anti-aliasing antialiasing msaa edges smooth speed performance";
      view.rows.push_back(r);
    }
    s.panels.push_back(view);
    Panel bugs{"Bug Reports", {}};
    {
      Row r = check_row("After a Crash", "Ask to Report It", &Preferences::ask_after_crash,
                        "After a crash, offer to report it on the next start",
                        "ask_after_crash");
      r.words = "crash bug report help";
      bugs.rows.push_back(r);
    }
    s.panels.push_back(bugs);
    out.push_back(std::move(s));
  }

  /* --- Developer. */
  {
    Section s{"developer", "Developer", 4, "developer", {}};
    Panel extras{"Developer Extras", {}};
    extras.rows.push_back(check_row("", "Developer Extras", &Preferences::developer_extras,
                                    "Add Copy Data Path to every field's right-click menu (Shift Ctrl C).",
                                    "show_developer_ui"));
    extras.rows.push_back(check_row("", "Python Tooltips", &Preferences::python_tooltips,
                                    "Show the Python for fields and buttons in their tooltips.",
                                    "show_tooltips_python"));
    s.panels.push_back(extras);
    Panel logging{"Logging", {}};
    logging.rows.push_back(check_row("", "Log Operators as Python", &Preferences::log_operators,
                                     "Log every button and shortcut used to the Info editor as Python.",
                                     "log_operators"));
    s.panels.push_back(logging);
    Panel status{"Status Bar", {}};
    status.rows.push_back(check_row("", "Frame Time", &Preferences::show_frame_time,
                                    "How long a frame of the app takes, at the status bar's right end.",
                                    "show_statusbar_frame_time"));
    s.panels.push_back(status);
    Panel remote{"Remote Control", {}};
    remote.rows.push_back(check_row("", "Allow Remote Control", &Preferences::remote_control,
                                    "Let programs on this computer drive Open Animate (local only).",
                                    "use_remote_control", [](bool on) {
                                      if (on) {
                                        preferences().remote_control = remote_start(preferences().remote_port) != 0;
                                      }
                                      else {
                                        remote_stop();
                                      }
                                    }));
    {
      Row r;
      r.label = r.name = "Port";
      r.py = "remote_port";
      r.tip = "The port it listens on. Change it while Remote Control is off.";
      r.changed = [] { return preferences().remote_port != Preferences{}.remote_port; };
      r.reset = [] {
        if (!preferences().remote_control) {
          preferences().remote_port = Preferences{}.remote_port;
          preferences_save();
        }
      };
      r.draw = [](const Row &row) {
        ui_row_label("Port");
        ImGui::BeginDisabled(preferences().remote_control);
        int port = preferences().remote_port;
        ImGui::SetNextItemWidth(-1.0f);
        if (ui_drag_int("##remote_port", &port, 1.0f, 1024, 65535, "%d", 0, 1024.0f, 65535.0f)) {
          preferences().remote_port = std::clamp(port, 1024, 65535);
        }
        if (ImGui::IsItemDeactivatedAfterEdit()) {
          preferences_save();
        }
        ImGui::EndDisabled();
        tip_for(row);
      };
      remote.rows.push_back(r);
    }
    {
      Row r;
      r.own_menu = true;
      r.draw = [](const Row &) {
        ui_checks_row(nullptr);
        if (remote_port() != 0) {
          ImGui::TextDisabled("Listening on 127.0.0.1:%d", remote_port());
        }
        else {
          ImGui::TextDisabled("Off");
        }
      };
      remote.rows.push_back(r);
    }
    s.panels.push_back(remote);
    out.push_back(std::move(s));
  }

  /* Ids and Python paths. */
  for (Section &s : out) {
    for (Panel &p : s.panels) {
      for (size_t i = 0; i < p.rows.size(); i++) {
        Row &r = p.rows[i];
        r.id = std::string(s.id) + "/" + p.name + "/" + std::to_string(i);
        if (!r.py.empty()) {
          r.py = std::string("oanim.context.preferences.") + s.py_group + "." + r.py;
        }
      }
    }
  }
  return out;
}

/* ------------------------------------------------------------------------------------------------
 * Search, Changed Only and the row marks. */

bool row_matches(const Section &s, const Panel &p, const Row &r, const std::string &q)
{
  if (q.empty()) {
    return true;
  }
  if (r.draw == nullptr) {
    return false;
  }
  if (has_text(r.label, q) || has_text(r.name, q) || has_text(r.tip, q) || has_text(r.words, q) ||
      has_text(p.name, q) || has_text(s.name, q) || has_text(r.sub, q))
  {
    return true;
  }
  /* Several words: each somewhere in what the row says ("key rim" finds Key Rim by its name and words). */
  const std::string all = lower(r.label + " " + r.name + " " + r.tip + " " + r.words + " " + p.name + " " + s.name +
                                " " + r.sub);
  std::istringstream words(q);
  std::string w;
  int n = 0;
  while (words >> w) {
    if (all.find(w) == std::string::npos) {
      return false;
    }
    n++;
  }
  return n > 1;
}

bool row_counts(const Row &r)
{
  return r.changed != nullptr && !r.name.empty();
}

bool is_themes(const Section &s)
{
  return s.id == std::string("themes");
}

/* What a section is searched for: Themes by its own search, the rest by the one down the left. */
const std::string &section_query(const Section &s)
{
  return is_themes(s) ? g.theme_search : g.search;
}

bool row_shown(const Section &s, const Panel &p, const Row &r)
{
  if (g.showing_pick) {
    return true;
  }
  const std::string q = lower(section_query(s));
  if (r.tree) {
    return g.all_colours && g.all_view == 1 && !g.only_changed && q.empty();
  }
  if (r.advanced && !g.all_colours && !g.only_changed && q.empty()) {
    return false;
  }
  /* Seen as a tree, All Colours' rows give way to it (a search still finds them). */
  if (r.advanced && r.colour && g.all_view == 1 && !g.only_changed && q.empty() && p.name == "All Colours") {
    return false;
  }
  if (s.id == std::string("keymap")) {
    /* The keymap filters itself (by name or key). */
    return !g.only_changed || (r.changed && r.changed());
  }
  if (g.only_changed) {
    return r.changed && r.changed() && row_matches(s, p, r, q);
  }
  if (q.empty()) {
    return true;
  }
  /* Text and previews show with the rows found near them. */
  if (!row_counts(r)) {
    for (const Row &o : p.rows) {
      if (row_counts(o) && row_matches(s, p, o, q) && o.sub == r.sub) {
        return true;
      }
    }
    return false;
  }
  return row_matches(s, p, r, q);
}

/* Rows of Themes that have `query`, for the main search's way across to Themes' own. */
int theme_rows_having(const std::vector<Section> &sections, const std::string &query)
{
  const std::string q = lower(query);
  int n = 0;
  for (const Section &s : sections) {
    if (!is_themes(s)) {
      continue;
    }
    for (const Panel &p : s.panels) {
      for (const Row &r : p.rows) {
        n += row_counts(r) && row_matches(s, p, r, q) ? 1 : 0;
      }
    }
  }
  return n;
}

int section_hits(const Section &s)
{
  int n = 0;
  /* The main search leaves Themes to its own. */
  if (is_themes(s) && !g.search.empty()) {
    return 0;
  }
  const std::string q = lower(section_query(s));
  for (const Panel &p : s.panels) {
    for (const Row &r : p.rows) {
      if (g.only_changed) {
        n += r.changed && r.changed() && (q.empty() || row_matches(s, p, r, q)) ? 1 : 0;
      }
      else if (r.advanced && !g.all_colours && q.empty()) {
        continue;
      }
      else if (row_counts(r) && row_matches(s, p, r, q)) {
        n++;
      }
    }
  }
  if (!g.only_changed && s.id == std::string("keymap") && !q.empty()) {
    /* Shortcuts whose operator has the text. */
    for (const std::string &name : km_order()) {
      for (const KeyMapItem &it : km_items(name)) {
        n += km_matches(it, q, false) ? 1 : 0;
      }
    }
  }
  return n;
}

const char *const CHG_TIP = "Changed from its default. Right-click or Backspace resets it.";

/* The orange dot of a changed setting, at the left of its row, with what it means. */
void changed_dot(const Row &r, float x, float cy)
{
  ImDrawList *dl = ImGui::GetWindowDrawList();
  const float rad = std::round(ui_space(3.0f));
  /* Left of the field's table cell, which would clip it: the window's own edges. */
  const ImGuiWindow *window = ImGui::GetCurrentWindow();
  dl->PushClipRect(window->InnerClipRect.Min, window->InnerClipRect.Max, false);
  dl->AddCircleFilled(ImVec2(x, cy), rad, ui_col(UiColor::PreferencesChanged));
  dl->PopClipRect();
  const ImVec2 lo(x - rad * 2.0f, cy - rad * 2.0f), hi(x + rad * 2.0f, cy + rad * 2.0f);
  if (ImGui::IsMouseHoveringRect(lo, hi, false) && ImGui::IsWindowHovered()) {
    if (!r.own_menu && !r.tip.empty() && r.name.empty()) {
      ImGui::SetTooltip("%s", r.tip.c_str());
    }
    else if (r.colour) {
      ImGui::SetTooltip("Changed from the %s theme's colour. Right-click or Backspace resets it.",
                        preset_base().name.c_str());
    }
    else {
      ImGui::SetTooltip("%s", CHG_TIP);
    }
  }
}

/* ------------------------------------------------------------------------------------------------
 * The window's undo: a snapshot of every preference (the section shown left out). */

std::string snapshot()
{
  Preferences &prefs = preferences();
  const std::string section = prefs.preferences_section;
  prefs.preferences_section.clear();
  std::string s = preferences_to_json();
  prefs.preferences_section = section;
  return s;
}

void history_restore(Context &C, const std::string &step)
{
  const std::string section = preferences().preferences_section;
  preferences_from_json(step);
  preferences().preferences_section = section;
  UndoStack::steps_max() = size_t(std::clamp(preferences().undo_steps, 1, 256));
  new_layers_key_whole_drawing() = preferences().new_key_whole_drawing;
  theme_changed(C);
  preferences_save();
}

/* `at_once`: a change waiting to settle (typing, the wheel) is a step now. */
void history_update(bool at_once = false)
{
  /* Another field, button or swatch taken up: what was changed before it is a step now, or the next change would be in it
   * too. (Not in a picker, whose sliders all pick the one colour.) */
  static ImGuiID held = 0;
  const ImGuiID active = ImGui::GetActiveID();
  const bool next = active != 0 && active != held && !color_picker_is_open();
  held = active != 0 ? active : held;
  if (g.previewing || (!next && ImGui::IsMouseDown(ImGuiMouseButton_Left))) {
    return;
  }
  at_once |= next;
  /* (A colour still being picked, or a code being typed, isn't a change yet: Esc may give it up.) */
  if (!at_once && (color_picker_is_open() || ImGui::IsAnyItemActive())) {
    return;
  }
  const std::string now = snapshot();
  if (g.at >= 0 && now == g.steps[size_t(g.at)]) {
    g.pending.clear();
    return;
  }
  const double t = ImGui::GetTime();
  if (now != g.pending) {
    g.pending = now;
    g.pending_since = t;
    if (!at_once) {
      return;
    }
  }
  if (!at_once && t - g.pending_since < 0.4) {
    return;
  }
  g.steps.resize(size_t(g.at + 1));
  g.steps.push_back(now);
  if (g.steps.size() > 101) {
    g.steps.erase(g.steps.begin());
  }
  g.at = int(g.steps.size()) - 1;
  g.pending.clear();
}

void history_step(Context &C, int d)
{
  const int to = g.at + d;
  if (to < 0 || to >= int(g.steps.size())) {
    return;
  }
  g.at = to;
  history_restore(C, g.steps[size_t(to)]);
}

/* ------------------------------------------------------------------------------------------------
 * The bottom-left menu: Auto-Save Preferences, saving and loading. */

void prefs_menu(Context &C)
{
  Context *ctx = &C;
  Preferences &prefs = preferences();
  const float h = ImGui::GetFrameHeight();
  const ImVec2 at = ImGui::GetCursorScreenPos();
  if (ImGui::InvisibleButton("##prefs_menu", ImVec2(h * 1.4f, h))) {
    ui_dropdown_open("##prefs_menu_popup");
  }
  ImDrawList *dl = ImGui::GetWindowDrawList();
  if (ImGui::IsItemHovered()) {
    dl->AddRectFilled(at, ImVec2(at.x + h * 1.4f, at.y + h), ImGui::GetColorU32(ImGuiCol_ButtonHovered), 3.0f);
    if (ImGui::IsItemHovered(ImGuiHoveredFlags_DelayNormal)) {
      ImGui::SetTooltip("Save, load and put back the preferences");
    }
  }
  /* Three lines. */
  const float cx = at.x + h * 0.7f, cy = at.y + h * 0.5f, w = std::round(h * 0.3f);
  for (int k = -1; k <= 1; k++) {
    dl->AddLine(ImVec2(cx - w, cy + float(k) * std::round(h * 0.2f)), ImVec2(cx + w, cy + float(k) * std::round(h * 0.2f)),
                ImGui::GetColorU32(ImGuiCol_Text), 1.4f);
  }
  if (ui_menu_begin("##prefs_menu_popup")) {
    bool autosave = prefs.auto_save_preferences;
    if (ui_menu_item("Auto-Save Preferences", nullptr, autosave)) {
      prefs.auto_save_preferences = !autosave;
      preferences_save_now();
    }
    if (ImGui::IsItemHovered(ImGuiHoveredFlags_DelayNormal)) {
      ImGui::SetTooltip("Save every change as it is made");
    }
    ImGui::Separator();
    if (ui_menu_item("Save Preferences")) {
      preferences_save_now();
      report(ReportType::Info, "Preferences saved");
    }
    if (ui_menu_item("Save Preferences As...")) {
      file_dialog_save("Open Animate preferences", "oaprefs", "my_preferences.oaprefs", [](const std::string &path) {
        std::ofstream out(fs::path(reinterpret_cast<const char8_t *>(path.c_str())), std::ios::binary);
        out << preferences_to_json() << "\n";
        report(ReportType::Info, "Preferences saved to " + path);
      });
    }
    if (ui_menu_item("Load Preferences...")) {
      file_dialog_open("Open Animate preferences", "oaprefs", [ctx](const std::string &path) {
        std::ifstream in(fs::path(reinterpret_cast<const char8_t *>(path.c_str())), std::ios::binary);
        std::stringstream text;
        text << in.rdbuf();
        if (!preferences_from_json(text.str())) {
          report(ReportType::Error, "Not Open Animate preferences: " + path);
          return;
        }
        theme_changed(*ctx);
        preferences_save();
        report(ReportType::Info, "Preferences loaded from " + path);
      });
    }
    if (ui_menu_item("Revert to Saved Preferences")) {
      if (preferences_revert()) {
        theme_changed(C);
        report(ReportType::Info, "Preferences as last saved");
      }
    }
    if (ui_menu_item("Load Factory Preferences...")) {
      g.factory_confirm = true;
    }
    ui_menu_end();
  }
  if (g.factory_confirm) {
    ImGui::OpenPopup("Load Factory Preferences?");
    g.factory_confirm = false;
  }
  if (ImGui::BeginPopupModal("Load Factory Preferences?", nullptr, ImGuiWindowFlags_AlwaysAutoResize)) {
    ImGui::TextUnformatted("Every preference back as Open Animate comes, and written.\n"
                           "Your asset library is kept. Ctrl Z in this window takes it back.");
    if (ui_button("Load Factory Preferences")) {
      if (prefs.remote_control) {
        remote_stop();
      }
      preferences_factory();
      theme_changed(C);
      ImGui::CloseCurrentPopup();
    }
    ImGui::SameLine();
    if (ui_button("Cancel") || ImGui::IsKeyPressed(ImGuiKey_Escape)) {
      ImGui::CloseCurrentPopup();
    }
    ImGui::EndPopup();
  }
  /* Changes not written: a button that writes them. */
  if (!prefs.auto_save_preferences && preferences_unsaved()) {
    ImGui::SameLine();
    if (ui_button("Save Preferences*")) {
      preferences_save_now();
    }
    if (ImGui::IsItemHovered(ImGuiHoveredFlags_DelayNormal)) {
      ImGui::SetTooltip("Write the changes made since the last save");
    }
  }
}

/* ------------------------------------------------------------------------------------------------
 * Drawing. */

/* --- The rule editor, Check Theme and Set Matching. ---------------------------------------------------------- */

void new_theme_popup(Context &C)
{
  if (g.new_theme_open_request) {
    ImGui::OpenPopup("##new_theme");
    g.new_theme_open_request = false;
  }
  ImGui::SetNextWindowPos(ImGui::GetMainViewport()->GetCenter(), ImGuiCond_Appearing, ImVec2(0.5f, 0.5f));
  ImGui::SetNextWindowSize(ImVec2(ui_space(380.0f), 0.0f), ImGuiCond_Always);
  if (!ImGui::BeginPopup("##new_theme")) {
    return;
  }
  ImGui::PushFont(theme_font_bold());
  ImGui::TextUnformatted("New Theme From Colours");
  ImGui::PopFont();
  ImGui::SetNextItemWidth(-FLT_MIN);
  ui_input_text_hint("##new_name", "Name", &g.new_name);
  ImGui::AlignTextToFramePadding();
  ImGui::TextUnformatted("Base Colour");
  ImGui::SameLine(ui_space(100.0f));
  ui_color_edit("##new_base", g.new_base, true, nullptr, 0.0f, 0.0f, false);
  ImGui::AlignTextToFramePadding();
  ImGui::TextUnformatted("Accent");
  ImGui::SameLine(ui_space(100.0f));
  ui_color_edit("##new_accent", g.new_accent, true, nullptr, 0.0f, 0.0f, false);
  ImGui::AlignTextToFramePadding();
  ImGui::TextUnformatted("Contrast");
  ImGui::SameLine(ui_space(100.0f));
  ImGui::SetNextItemWidth(-FLT_MIN);
  ui_slider_float("##new_contrast", &g.new_contrast, 0.0f, 100.0f, "%.0f%%");
  /* What it would make: its surfaces with text on them, and a picked row. */
  const ThemePreset made = theme_from_colours(g.new_name, rgba_to_rgb(g.new_base), rgba_to_rgb(g.new_accent),
                                              g.new_contrast);
  const ThemeColors &t = made.colors;
  const ImVec2 at = ImGui::GetCursorScreenPos();
  const float w = ImGui::GetContentRegionAvail().x, h = ImGui::GetFrameHeight();
  ImDrawList *dl = ImGui::GetWindowDrawList();
  const uint32_t surfaces[] = {t.bar, t.area, t.panel, t.button, t.selected};
  const char *names[] = {"Bar", "Area", "Panel", "Button", "Picked"};
  for (int i = 0; i < 5; i++) {
    const float x0 = at.x + w * float(i) / 5.0f, x1 = at.x + w * float(i + 1) / 5.0f;
    dl->AddRectFilled(ImVec2(x0, at.y), ImVec2(x1, at.y + h * 1.6f), rgb_u32(surfaces[i]));
    dl->AddText(ImVec2(x0 + 6.0f, at.y + (h * 1.6f - ImGui::GetFontSize()) * 0.5f), rgb_u32(t.text), names[i]);
  }
  ImGui::Dummy(ImVec2(w, h * 1.6f));
  ImGui::TextDisabled("%s, text %.1f:1 on its area", theme_kind_light(t.kind) ? "Light" : "Dark",
                      double(color_contrast(t.text, t.area)));
  if (ui_button("Make", ui_space(80.0f)) && !g.new_name.empty()) {
    theme_from_colours_add(made);
    theme_changed(C);
    ImGui::CloseCurrentPopup();
  }
  ImGui::SameLine();
  if (ui_button("Cancel", ui_space(80.0f))) {
    ImGui::CloseCurrentPopup();
  }
  ImGui::EndPopup();
}

void rule_edit_popup(Context &C)
{
  if (g.rule_open_request) {
    ImGui::OpenPopup("##rule_edit");
    g.rule_open_request = false;
  }
  ImGui::SetNextWindowSize(ImVec2(ui_space(420.0f), 0.0f), ImGuiCond_Always);
  ImGui::SetNextWindowPos(ImGui::GetMainViewport()->GetCenter(), ImGuiCond_Appearing, ImVec2(0.5f, 0.5f));
  if (!ImGui::BeginPopup("##rule_edit")) {
    return;
  }
  UiColor color;
  if (!ui_color_find(g.rule_name, &color)) {
    ImGui::CloseCurrentPopup();
    ImGui::EndPopup();
    return;
  }
  ImGui::PushFont(theme_font_bold());
  ImGui::TextUnformatted(colour_pretty(g.rule_name).c_str());
  ImGui::PopFont();
  ImGui::SameLine();
  ImGui::TextDisabled("%s", g.rule_name.c_str());
  ImGui::PushTextWrapPos(0.0f);
  ImGui::TextDisabled("%s", ui_color_description(color));
  ImGui::PopTextWrapPos();
  if (ImGui::IsWindowAppearing()) {
    ImGui::SetKeyboardFocusHere();
  }
  ImGui::SetNextItemWidth(-FLT_MIN);
  ui_input_text("##rule_text", &g.rule_text);
  RuleColor c;
  std::string error;
  const bool picking = g.rule_text.find("{?}") != std::string::npos;
  const bool ok = !picking && ui_color_rule_check(g.rule_text, &error) &&
                  ui_color_rule_eval(g.rule_text, preferences().theme, &c, &error);
  if (ok && ui_color_rule_loops(color, g.rule_text, preferences().theme)) {
    error = "that would make it follow itself round";
  }
  if (ok && error.empty()) {
    const ImVec2 at = ImGui::GetCursorScreenPos();
    const float h = ImGui::GetFrameHeight();
    ImGui::GetWindowDrawList()->AddRectFilled(at, ImVec2(at.x + h * 1.6f, at.y + h),
                                              (c.rgb & 0xFF) << 16 | (c.rgb & 0xFF00) | (c.rgb >> 16 & 0xFF) |
                                                  uint32_t(c.alpha) << 24,
                                              ImGui::GetStyle().FrameRounding);
    ImGui::Dummy(ImVec2(h * 1.6f, h));
    ImGui::SameLine();
    ImGui::AlignTextToFramePadding();
    ImGui::TextDisabled("%s", color_hex(c).c_str());
  }
  else {
    ImGui::AlignTextToFramePadding();
    ImGui::TextColored(ImGui::ColorConvertU32ToFloat4(ui_col(UiColor::MeaningWarningText)), "%s",
                       picking ? "Pick a colour below for {?}" : error.c_str());
  }
  /* The colours to put in: a click puts one in place of {?}, or makes the rule the same as it. */
  ImGui::SetNextItemWidth(-FLT_MIN);
  ui_input_text_hint("##rule_filter", "Find a colour to put in", &g.rule_filter);
  ImGui::BeginChild("##rule_names", ImVec2(0.0f, ImGui::GetTextLineHeightWithSpacing() * 8.0f),
                    ImGuiChildFlags_Borders);
  const std::string q = lower(g.rule_filter);
  const auto put = [](const std::string &name) {
    const size_t at = g.rule_text.find("{?}");
    if (at != std::string::npos) {
      g.rule_text.replace(at, 3, "{" + name + "}");
    }
    else {
      g.rule_text = "{" + name + "}";
    }
  };
  for (int m = 0; m < UI_MAIN_COUNT; m++) {
    const std::string name = ui_main_name(m);
    if ((q.empty() || has_text(name, q) || has_text(ui_main_label(m), q)) &&
        ImGui::Selectable((std::string(ui_main_label(m)) + "  (" + name + ")").c_str()))
    {
      put(name);
    }
  }
  for (int i = 0; i < UI_COLOR_COUNT; i++) {
    const std::string name = ui_color_name(UiColor(i));
    if (i != int(color) && (q.empty() || has_text(name, q)) && ImGui::Selectable(name.c_str())) {
      put(name);
    }
  }
  ImGui::EndChild();
  if (ui_button("Set", ui_space(80.0f)) && ok && error.empty()) {
    if (colour_rule_set(C, color, g.rule_text, &error)) {
      ImGui::CloseCurrentPopup();
    }
  }
  ImGui::SameLine();
  if (ui_button("Back to Default", ui_space(110.0f))) {
    preferences().theme.named.erase(g.rule_name);
    theme_changed(C);
    preferences_save();
    ImGui::CloseCurrentPopup();
  }
  ImGui::SameLine();
  if (ui_button("Cancel", ui_space(80.0f))) {
    ImGui::CloseCurrentPopup();
  }
  ImGui::EndPopup();
}

void check_theme_popup(Context &C)
{
  static bool show_passing = false;
  if (g.check_open_request) {
    ImGui::OpenPopup("##check_theme");
    g.check_open_request = false;
  }
  ImGui::SetNextWindowSize(ImVec2(ui_space(560.0f), ui_space(440.0f)), ImGuiCond_Always);
  ImGui::SetNextWindowPos(ImGui::GetMainViewport()->GetCenter(), ImGuiCond_Appearing, ImVec2(0.5f, 0.5f));
  if (!ImGui::BeginPopup("##check_theme")) {
    return;
  }
  const std::vector<ThemeReadable> checks = theme_check();
  const int failing = int(std::count_if(checks.begin(), checks.end(), [](const ThemeReadable &r) { return !r.passes; }));
  ImGui::PushFont(theme_font_bold());
  ImGui::TextUnformatted("Check Theme");
  ImGui::PopFont();
  ImGui::PushTextWrapPos(0.0f);
  if (failing == 0) {
    ImGui::TextDisabled("Every text, icon and mark is readable on what it is drawn on (WCAG 2: 4.5:1 for text, 3:1 "
                        "for icons and marks).");
  }
  else {
    ImGui::TextDisabled("%d of %d are hard to read (WCAG 2: 4.5:1 for text, 3:1 for icons and marks). Fix makes "
                        "one just light or dark enough.",
                        failing, int(checks.size()));
  }
  ImGui::PopTextWrapPos();
  ui_checkbox("Show Readable Ones Too", &show_passing);
  if (failing > 0) {
    ImGui::SameLine();
    if (ui_button("Fix All")) {
      colours_make_readable(C);
    }
  }
  ImGui::BeginChild("##check_rows", ImVec2(0.0f, 0.0f), ImGuiChildFlags_Borders);
  for (const ThemeReadable &r : checks) {
    if (r.passes && !show_passing) {
      continue;
    }
    const std::string name = ui_color_name(r.pair->fore);
    ImGui::PushID(name.c_str());
    /* A sample: the foreground on its background, as words or a mark. */
    const float h = ImGui::GetFrameHeight();
    const ImVec2 at = ImGui::GetCursorScreenPos();
    const auto u32 = [](uint32_t rgb) { return (rgb & 0xFF) << 16 | (rgb & 0xFF00) | (rgb >> 16 & 0xFF) | 0xFF000000u; };
    ImDrawList *dl = ImGui::GetWindowDrawList();
    dl->AddRectFilled(at, ImVec2(at.x + h * 2.0f, at.y + h), u32(r.against), 3.0f);
    if (r.pair->icon) {
      dl->AddCircleFilled(ImVec2(at.x + h, at.y + h * 0.5f), h * 0.28f, u32(r.fore));
    }
    else {
      dl->AddText(ImVec2(at.x + h * 0.45f, at.y + (h - ImGui::GetFontSize()) * 0.5f), u32(r.fore), "Aa");
    }
    const float right = ImGui::GetCursorPosX() + ImGui::GetContentRegionAvail().x;
    ImGui::Dummy(ImVec2(h * 2.0f, h));
    ImGui::SameLine();
    ImGui::AlignTextToFramePadding();
    if (ImGui::TextLink(colour_pretty(name).c_str())) {
      colour_go(name);
      ImGui::CloseCurrentPopup();
    }
    if (ImGui::IsItemHovered(ImGuiHoveredFlags_DelayShort)) {
      ImGui::SetTooltip("%s on %s%s", name.c_str(), r.pair->back.c_str(), r.rim ? ", with its rim" : "");
    }
    ImGui::SameLine();
    ImGui::SetCursorPosX(right - ui_space(130.0f));
    if (r.passes) {
      ImGui::TextDisabled("%.1f:1", double(r.contrast));
    }
    else {
      ImGui::TextColored(ImGui::ColorConvertU32ToFloat4(ui_col(UiColor::MeaningWarningText)), "%.1f:1 of %g",
                         double(r.contrast), double(r.pair->ratio));
      ImGui::SameLine();
      if (ui_button("Fix")) {
        colour_make_readable(C, r.pair->fore);
      }
    }
    ImGui::PopID();
  }
  ImGui::EndChild();
  ImGui::EndPopup();
}

void set_matching_popup(Context &C)
{
  if (g.matching_open_request) {
    ImGui::OpenPopup("##set_matching");
    g.matching_open_request = false;
  }
  ImGui::SetNextWindowSize(ImVec2(ui_space(440.0f), 0.0f), ImGuiCond_Always);
  ImGui::SetNextWindowPos(ImGui::GetMainViewport()->GetCenter(), ImGuiCond_Appearing, ImVec2(0.5f, 0.5f));
  if (!ImGui::BeginPopup("##set_matching")) {
    return;
  }
  ThemeColors &t = preferences().theme;
  ImGui::PushFont(theme_font_bold());
  ImGui::TextUnformatted("Set Matching");
  ImGui::PopFont();
  ImGui::PushTextWrapPos(0.0f);
  ImGui::TextDisabled("One rule for every colour whose name fits, * standing for any part: *.icon.off is every "
                      "surface's Icon Off. A colour's own change still wins, and a closer fit wins over a looser one.");
  ImGui::PopTextWrapPos();
  ImGui::SetNextItemWidth(-FLT_MIN);
  ui_input_text_hint("##match_pattern", "Names, as *.icon.off", &g.match_pattern);
  const std::vector<std::string> hits = ui_colors_matching(g.match_pattern);
  std::string some;
  for (size_t i = 0; i < hits.size() && i < 4; i++) {
    some += (i ? ", " : "") + hits[i];
  }
  if (hits.size() > 4) {
    some += ", ...";
  }
  ImGui::PushTextWrapPos(0.0f);
  ImGui::TextDisabled("%d colours: %s", int(hits.size()), some.c_str());
  ImGui::PopTextWrapPos();
  ImGui::SetNextItemWidth(-FLT_MIN);
  ui_input_text_hint("##match_rule", "Rule, as mix({main.panel}, {panel.text}, 30%)", &g.match_rule);
  std::string error;
  const bool ok = g.match_pattern.find('*') != std::string::npos && !hits.empty() &&
                  ui_color_rule_check(g.match_rule, &error);
  if (!ok) {
    ImGui::TextColored(ImGui::ColorConvertU32ToFloat4(ui_col(UiColor::MeaningWarningText)), "%s",
                       g.match_pattern.find('*') == std::string::npos ? "Names need a * to match several"
                       : hits.empty()                               ? "No colour's name fits"
                                                                    : error.c_str());
  }
  if (ui_button("Set", ui_space(80.0f)) && ok) {
    ColorRule parsed;
    color_rule_parse(g.match_rule, &parsed);
    t.named[g.match_pattern] = color_rule_text(parsed);
    theme_changed(C);
    preferences_save();
  }
  ImGui::SameLine();
  if (ui_button("Close", ui_space(80.0f))) {
    ImGui::CloseCurrentPopup();
  }
  /* The wildcard rules the theme has, each to take away. */
  bool any = false;
  for (auto it = t.named.begin(); it != t.named.end();) {
    if (it->first.find('*') == std::string::npos) {
      ++it;
      continue;
    }
    if (!any) {
      ImGui::Separator();
      ImGui::TextDisabled("This theme's matching rules");
      any = true;
    }
    ImGui::PushID(it->first.c_str());
    const bool remove = ui_button("x", ImGui::GetFrameHeight());
    ImGui::SameLine();
    ImGui::AlignTextToFramePadding();
    ImGui::Text("%s  =  %s", it->first.c_str(), it->second.c_str());
    ImGui::PopID();
    if (remove) {
      it = t.named.erase(it);
      theme_changed(C);
      preferences_save();
    }
    else {
      ++it;
    }
  }
  ImGui::EndPopup();
}

/* All Colours seen by what each follows: the main colours at the roots, each colour under what it follows. */
void colour_tree_draw()
{
  const UiColorGraph &graph = colour_graph();
  std::vector<std::vector<int>> under(UI_COLOR_COUNT), at_main(UI_MAIN_COUNT);
  std::vector<int> fixed;
  for (int i = 0; i < UI_COLOR_COUNT; i++) {
    const int parent = graph.parent[size_t(i)];
    if (parent >= 0) {
      under[size_t(parent)].push_back(i);
    }
    else if (!graph.mains[size_t(i)].empty()) {
      at_main[size_t(graph.mains[size_t(i)].front())].push_back(i);
    }
    else {
      fixed.push_back(i);
    }
  }
  const std::function<void(int)> node = [&](int i) {
    const UiColor c = UiColor(i);
    const std::string name = ui_color_name(c);
    const bool leaf = under[size_t(i)].empty();
    const uint32_t rgb = ui_rgb(c);
    const float sw = ImGui::GetFontSize();
    ImGui::PushID(i);
    const bool open = ImGui::TreeNodeEx("##n", (leaf ? ImGuiTreeNodeFlags_Leaf | ImGuiTreeNodeFlags_NoTreePushOnOpen : 0) |
                                                   ImGuiTreeNodeFlags_SpanAvailWidth);
    const bool clicked = ImGui::IsItemClicked(ImGuiMouseButton_Right);
    const bool twice = ImGui::IsItemHovered() && ImGui::IsMouseDoubleClicked(ImGuiMouseButton_Left);
    if (ImGui::IsItemHovered(ImGuiHoveredFlags_DelayShort)) {
      ImGui::SetTooltip("%s\n%s\nIts rule: %s\nDouble-click to show it, right-click to change its rule", name.c_str(),
                        ui_color_description(c), ui_color_rule(c, preferences().theme).c_str());
    }
    ImGui::SameLine();
    const ImVec2 at = ImGui::GetCursorScreenPos();
    ImGui::GetWindowDrawList()->AddRectFilled(
        ImVec2(at.x, at.y + 2.0f), ImVec2(at.x + sw, at.y + 2.0f + sw),
        (rgb & 0xFF) << 16 | (rgb & 0xFF00) | (rgb >> 16 & 0xFF) | 0xFF000000u, 2.0f);
    ImGui::Dummy(ImVec2(sw, sw));
    ImGui::SameLine();
    ImGui::TextUnformatted(colour_pretty(name).c_str());
    if (graph.followers[size_t(i)] > 0) {
      ImGui::SameLine();
      ImGui::TextDisabled("%d follow it", graph.followers[size_t(i)]);
    }
    if (twice) {
      colour_go(name);
    }
    if (clicked) {
      rule_edit_open(c, ui_color_rule(c, preferences().theme));
    }
    if (open && !leaf) {
      for (const int j : under[size_t(i)]) {
        node(j);
      }
      ImGui::TreePop();
    }
    ImGui::PopID();
  };
  ui_checks_row(nullptr);
  for (int m = 0; m < UI_MAIN_COUNT; m++) {
    if (at_main[size_t(m)].empty()) {
      continue;
    }
    if (ImGui::TreeNodeEx(ui_main_name(m), ImGuiTreeNodeFlags_SpanAvailWidth, "%s", ui_main_label(m))) {
      for (const int i : at_main[size_t(m)]) {
        node(i);
      }
      ImGui::TreePop();
    }
  }
  if (!fixed.empty() && ImGui::TreeNodeEx("##fixed", ImGuiTreeNodeFlags_SpanAvailWidth, "Fixed Colours")) {
    for (const int i : fixed) {
      node(i);
    }
    ImGui::TreePop();
  }
}

void row_menu(Context &C, std::vector<Section> &sections)
{
  if (g.menu_open_request) {
    ImGui::OpenPopup("##prefs_row_menu");
    g.menu_open_request = false;
  }
  if (!ui_menu_begin("##prefs_row_menu")) {
    return;
  }
  const Row *row = nullptr;
  for (const Section &s : sections) {
    for (const Panel &p : s.panels) {
      for (const Row &r : p.rows) {
        if (r.id == g.menu_row) {
          row = &r;
        }
      }
    }
  }
  if (row) {
    const bool changed = row->changed && row->changed();
    const bool named = row->colour && row->source >= 0 && row->source < UI_COLOR_COUNT;
    const std::string label = named          ? std::string("Back to Default")
                              : row->colour ? "Reset to " + preset_base().name + "'s"
                                            : std::string("Reset to Default Value");
    if (ui_menu_item(label.c_str(), "Backspace", false, changed) && row->reset) {
      row->reset();
      theme_changed(C);
    }
    if (named) {
      const UiColor color = UiColor(row->source);
      ImGui::Separator();
      if (ui_submenu_begin("Rule")) {
        rule_menu_items(color);
        ui_submenu_end();
      }
      if (ui_menu_item("Copy Rule")) {
        ImGui::SetClipboardText(ui_color_rule(color, preferences().theme).c_str());
      }
      const char *clip = ImGui::GetClipboardText();
      const std::string pasted = clip ? clip : "";
      if (ui_menu_item("Paste Rule", nullptr, false, !pasted.empty() && ui_color_rule_check(pasted))) {
        colour_rule_set(C, color, pasted);
      }
      if (ui_readable_pair(color) && ui_menu_item("Make Readable")) {
        colour_make_readable(C, color);
      }
      if (ui_menu_item("Set Matching...")) {
        const std::string name = ui_color_name(color);
        const size_t dot = name.find('.');
        g.match_pattern = dot == std::string::npos ? name : "*" + name.substr(dot);
        g.match_rule = ui_color_rule(color, preferences().theme);
        g.matching_open_request = true;
      }
    }
    if (preferences().developer_extras && !row->py.empty()) {
      ImGui::Separator();
      const std::string short_path = row->py.substr(row->py.rfind('.') + 1);
      if (ui_menu_item("Copy Data Path", "Shift Ctrl C")) {
        ImGui::SetClipboardText(short_path.c_str());
      }
      if (ui_menu_item("Copy Full Data Path", "Shift Ctrl Alt C")) {
        ImGui::SetClipboardText(row->py.c_str());
      }
      ui_menu_item("Copy As New Driver", nullptr, false, false);
      if (ImGui::IsItemHovered(ImGuiHoveredFlags_DelayNormal | ImGuiHoveredFlags_AllowWhenDisabled)) {
        ImGui::SetTooltip("Preferences can't drive a document's values");
      }
    }
  }
  ui_menu_end();
}

void section_draw(Context &C, const Section &s, bool heading)
{
  if (heading) {
    ImGui::PushFont(theme_font_bold());
    ImGui::TextUnformatted(s.name);
    ImGui::PopFont();
  }
  bool any_panel = false;
  for (const Panel &p : s.panels) {
    bool any = false;
    for (const Row &r : p.rows) {
      any = any || (r.draw && row_shown(s, p, r));
    }
    if (!any) {
      continue;
    }
    any_panel = true;
    ImGui::PushID(p.name.c_str());
    const ImVec2 panel_top = ImGui::GetCursorScreenPos();
    if (p.no_header) {
      for (const Row &r : p.rows) {
        r.draw(r);
      }
      ImGui::PopID();
      continue;
    }
    const bool outlined = g.outline_panel == p.name && ImGui::GetTime() < g.outline_until;
    if (outlined && g.scroll_to_outline) {
      ImGui::SetScrollHereY(0.0f);
      g.scroll_to_outline = false;
      ui_fold_record(ui_fold_scope() + "/" + p.name, true, true);
    }
    if (!section_query(s).empty() || g.only_changed || g.showing_pick) {
      ui_subpanels_open(true);
    }
    if (ui_panel_begin(p.name.c_str())) {
      std::string sub;
      bool sub_open = true;
      for (const Row &r : p.rows) {
        if (!r.draw || !row_shown(s, p, r)) {
          continue;
        }
        if (r.sub != sub) {
          if (!sub.empty() && sub_open) {
            ui_subpanel_end();
          }
          sub = r.sub;
          sub_open = sub.empty() ? true : ui_subpanel_begin(p.name + "/" + sub, sub, !r.sub_closed);
        }
        if (!sub_open) {
          continue;
        }
        /* The row: from where it starts, across the panel, to where the next starts. */
        const ImVec2 start = ImGui::GetCursorScreenPos();
        const float row_w = ImGui::GetContentRegionAvail().x;
        ImGui::PushID(r.id.c_str());
        r.draw(r);
        ImGui::PopID();
        if (!r.name.empty()) {
          /* In the panel's table of labels and fields, the row as the table has it. */
          float top = start.y, left = start.x, right = start.x + row_w;
          if (const ImGuiTable *table = ImGui::GetCurrentTable()) {
            top = table->RowPosY1;
            left = table->OuterRect.Min.x;
            right = table->OuterRect.Max.x;
          }
          const float bottom = std::max(ImGui::GetItemRectMax().y, top + ImGui::GetFrameHeight());
          const ImVec2 lo(left, top), hi(right, bottom);
          const bool changed = r.changed && r.changed();
          if (changed) {
            changed_dot(r, lo.x + ui_space(6.0f), std::min((top + bottom) * 0.5f, top + ImGui::GetFrameHeight() * 0.6f));
          }
          const bool hovered = ImGui::IsWindowHovered(ImGuiHoveredFlags_AllowWhenBlockedByActiveItem) &&
                               ImGui::IsMouseHoveringRect(lo, hi, false);
          if (hovered && !r.own_menu && ImGui::IsMouseReleased(ImGuiMouseButton_Right) && !ImGui::IsAnyItemActive()) {
            g.menu_row = r.id;
            g.menu_open_request = true;
          }
          /* Backspace over it puts it back (not while typing, or while a key is being set). */
          if (hovered && changed && r.reset && g.listen.index < 0 && !ImGui::GetIO().WantTextInput &&
              ImGui::IsKeyPressed(ImGuiKey_Backspace, false))
          {
            r.reset();
            theme_changed(C);
          }
        }
      }
      if (!sub.empty() && sub_open) {
        ui_subpanel_end();
      }
      ui_panel_end();
    }
    ui_subpanels_open(false);
    if (outlined) {
      const ImVec2 bottom = ImGui::GetCursorScreenPos();
      ImGui::GetWindowDrawList()->AddRect(panel_top, ImVec2(panel_top.x + ImGui::GetContentRegionAvail().x, bottom.y),
                                          ImGui::GetColorU32(ImGuiCol_SliderGrab), 4.0f, 0, 2.0f);
    }
    ImGui::PopID();
  }
  if (!any_panel && !heading) {
    ImGui::TextDisabled(g.only_changed ? "Nothing in %s is changed from its default." : "Nothing in %s has that.",
                        s.name);
  }
}

/* Find Colours Under Pointer's pick: the rows of the colours drawn there ("Set on This"), and of the main colours
 * those are worked out from ("Worked Out From"), each the row outside All Colours where it has one. */
void pick_draw(Context &C, const std::vector<Section> &sections)
{
  const ThemeColors &t = preferences().theme;
  const auto row_of = [&](int source) -> const Row * {
    const Row *found = nullptr;
    for (const Section &s : sections) {
      for (const Panel &p : s.panels) {
        for (const Row &r : p.rows) {
          if (r.source == source && r.draw && (found == nullptr || (found->advanced && !r.advanced))) {
            found = &r;
          }
        }
      }
    }
    return found;
  };
  /* Under their groups (All Colours' "Toolbar"), those of none first. */
  const auto listed = [](const Row &r) {
    Row c = r;
    c.advanced = false;
    return c;
  };
  const auto by_group = [](std::vector<Row> &rows) {
    std::stable_sort(rows.begin(), rows.end(), [](const Row &a, const Row &b) {
      return a.sub.empty() != b.sub.empty() ? a.sub.empty() : a.sub < b.sub;
    });
  };
  Panel set{"Set on This", {}, false}, from{"Worked Out From", {}, false}, other{"Other Settings For This", {}, false};
  std::vector<int> from_sources;
  for (const int s : g.pick.sources) {
    if (const Row *r = row_of(s)) {
      set.rows.push_back(listed(*r));
    }
    if (s >= 0 && s < UI_COLOR_COUNT) {
      for (const int m : ui_color_from(UiColor(s), t)) {
        const int main = UI_SOURCE_MAIN + m;
        if (std::find(g.pick.sources.begin(), g.pick.sources.end(), main) == g.pick.sources.end() &&
            std::find(from_sources.begin(), from_sources.end(), main) == from_sources.end())
        {
          from_sources.push_back(main);
        }
      }
    }
  }
  for (const int s : from_sources) {
    if (const Row *r = row_of(s)) {
      from.rows.push_back(listed(*r));
    }
  }
  /* The other settings' rows in Themes, but for one already listed above (Greyed among the colours). */
  for (const std::string &n : pick_other_settings(g.pick.sources)) {
    const auto above = [&](const std::vector<Row> &rows) {
      return std::any_of(rows.begin(), rows.end(), [&](const Row &r) { return r.name == n; });
    };
    if (above(set.rows) || above(from.rows)) {
      continue;
    }
    const Row *found = nullptr;
    for (const Section &s : sections) {
      if (std::string(s.id) != "themes") {
        continue;
      }
      for (const Panel &p : s.panels) {
        for (const Row &r : p.rows) {
          /* Icon Rim's slider, not its colour (which is among the colours when drawn there). */
          if (r.name == n && r.draw && (found == nullptr || (found->colour && !r.colour))) {
            found = &r;
          }
        }
      }
    }
    if (found != nullptr) {
      Row c = listed(*found);
      c.sub.clear();
      other.rows.push_back(std::move(c));
    }
  }
  by_group(set.rows);
  by_group(from.rows);
  g.pick_set_rows.clear();
  g.pick_from_rows.clear();
  g.pick_other_rows.clear();
  for (const Row &r : other.rows) {
    g.pick_other_rows.push_back(r.name);
  }
  for (const Row &r : set.rows) {
    g.pick_set_rows.push_back(r.name);
  }
  for (const Row &r : from.rows) {
    g.pick_from_rows.push_back(r.name);
  }
  const std::string title = "Colours of " + g.pick.label;
  Section picked{"picked", title.c_str(), 0, "", {}};
  if (!set.rows.empty()) {
    picked.panels.push_back(std::move(set));
  }
  if (!from.rows.empty()) {
    picked.panels.push_back(std::move(from));
  }
  if (!other.rows.empty()) {
    picked.panels.push_back(std::move(other));
  }
  g.showing_pick = true;
  section_draw(C, picked, true);
  g.showing_pick = false;
  /* How each comes to be: the colour drawn there, what it follows, on to the main colour; each link shows its row. */
  bool any_chain = false;
  for (const int src : g.pick.sources) {
    if (src < 0 || src >= UI_COLOR_COUNT) {
      continue;
    }
    const std::vector<std::string> chain = colour_chain(UiColor(src));
    if (chain.size() < 2) {
      continue;
    }
    if (!any_chain) {
      ImGui::Spacing();
      ImGui::TextDisabled("Where each comes from");
      any_chain = true;
    }
    ImGui::PushID(src);
    for (size_t i = 0; i < chain.size(); i++) {
      if (i > 0) {
        ImGui::SameLine();
        ImGui::TextDisabled(">");
        ImGui::SameLine();
      }
      UiColor c;
      const bool named = ui_color_find(chain[i], &c);
      ImGui::PushID(int(i));
      if (named) {
        if (ImGui::TextLink(colour_pretty(chain[i]).c_str())) {
          rule_edit_open(c, ui_color_rule(c, preferences().theme));
        }
        if (ImGui::IsItemHovered(ImGuiHoveredFlags_DelayShort)) {
          ImGui::SetTooltip("%s: %s\nClick to change its rule", chain[i].c_str(),
                            ui_color_rule(c, preferences().theme).c_str());
        }
      }
      else {
        ImGui::TextUnformatted(colour_pretty(chain[i].substr(chain[i].find('.') + 1)).c_str());
      }
      ImGui::PopID();
    }
    ImGui::PopID();
  }
  if (!g.pick.fixed.empty()) {
    std::string hexes;
    for (const unsigned int f : g.pick.fixed) {
      char hex[16];
      std::snprintf(hex, sizeof(hex), "#%06X", f & 0xFFFFFF);
      hexes += (hexes.empty() ? "" : ", ") + std::string(hex);
    }
    ImGui::PushTextWrapPos(0.0f);
    ImGui::TextDisabled("Also drawn there in colours no setting changes: %s.", hexes.c_str());
    ImGui::PopTextWrapPos();
  }
  else if (picked.panels.empty()) {
    ImGui::TextDisabled("Nothing there is drawn in a colour a setting changes.");
  }
}

/* The pick in place of the search field: what was picked; a click lets it go, for typing again. */
void pick_tag(float width)
{
  const float h = ImGui::GetFrameHeight();
  const ImVec2 at = ImGui::GetCursorScreenPos();
  if (ImGui::InvisibleButton("##pick_tag", ImVec2(width, h))) {
    g.picked = false;
  }
  const bool hovered = ImGui::IsItemHovered();
  if (ImGui::IsItemHovered(ImGuiHoveredFlags_DelayNormal)) {
    ImGui::SetTooltip("Listing the colours of %s. Click to search by typing again", g.pick.label.c_str());
  }
  ImDrawList *dl = ImGui::GetWindowDrawList();
  dl->AddRectFilled(at, ImVec2(at.x + width, at.y + h),
                    ImGui::GetColorU32(hovered ? ImGuiCol_ButtonHovered : ImGuiCol_Button), ImGui::GetStyle().FrameRounding);
  const float icon = std::round(ui_space(14.0f)), pad = std::round(ui_space(6.0f));
  const ImU32 text = ImGui::GetColorU32(ImGuiCol_Text);
  ui_icon(dl, "inspect", ImVec2(at.x + pad, at.y + std::round((h - icon) * 0.5f)), icon, text);
  /* A cross at the right end. */
  const float cx = at.x + width - pad - icon * 0.35f, cy = at.y + h * 0.5f, r = icon * 0.25f;
  dl->AddLine(ImVec2(cx - r, cy - r), ImVec2(cx + r, cy + r), text, 1.5f);
  dl->AddLine(ImVec2(cx - r, cy + r), ImVec2(cx + r, cy - r), text, 1.5f);
  const float tx = at.x + pad * 2.0f + icon;
  dl->PushClipRect(ImVec2(tx, at.y), ImVec2(cx - r - pad, at.y + h), true);
  dl->AddText(ImVec2(tx, at.y + (h - ImGui::GetFontSize()) * 0.5f), text, g.pick.label.c_str());
  dl->PopClipRect();
}

/* Find Colours Under Pointer's button. */
void inspect_button()
{
  const float h = ImGui::GetFrameHeight();
  const ImVec2 at = ImGui::GetCursorScreenPos();
  if (ImGui::InvisibleButton("##colours_under_pointer", ImVec2(h, h))) {
    if (colour_sample_on()) {
      colour_sample_cancel();
    }
    else {
      colour_sample_start();
    }
  }
  ImDrawList *dl = ImGui::GetWindowDrawList();
  dl->AddRectFilled(at, ImVec2(at.x + h, at.y + h),
                    ImGui::GetColorU32(colour_sample_on()    ? ImGuiCol_ButtonActive
                                       : ImGui::IsItemHovered() ? ImGuiCol_ButtonHovered
                                                                : ImGuiCol_Button),
                    3.0f);
  ui_icon_centered(dl, "inspect", ImVec2(at.x + h * 0.5f, at.y + h * 0.5f), std::round(ui_space(14.0f)),
                   ImGui::GetColorU32(ImGuiCol_Text));
  if (ImGui::IsItemHovered(ImGuiHoveredFlags_DelayNormal)) {
    ImGui::SetTooltip("Point at anything to see its theme colours (wheel: bigger or smaller, Esc: stop)");
  }
}

}  // namespace

void preferences_theme_fix(Context &C, const std::string &color)
{
  UiColor c;
  if (color.empty()) {
    colours_make_readable(C);
  }
  else if (ui_color_find(color, &c)) {
    colour_make_readable(C, c);
  }
}

void preferences_colour_tools_show(int all_view, const std::string &popup)
{
  g.all_view = std::clamp(all_view, 0, 1);
  if (popup == "check") {
    g.check_open_request = true;
  }
  else if (popup == "matching") {
    g.matching_open_request = true;
  }
  else if (popup.rfind("rule:", 0) == 0) {
    UiColor c;
    if (ui_color_find(popup.substr(5), &c)) {
      rule_edit_open(c, ui_color_rule(c, preferences().theme));
    }
  }
}

void preferences_window_open(const std::string &section, const std::string &panel)
{
  g.open_requested = true;
  if (!section.empty()) {
    preferences().preferences_section = section;
  }
  g.outline_panel = panel;
  g.outline_until = panel.empty() ? 0.0 : ImGui::GetTime() + 2.5;
  g.scroll_to_outline = !panel.empty();
  /* Sent to the list of every colour: shown. */
  if (panel == "All Colours") {
    g.all_colours = true;
  }
}

std::vector<std::string> preferences_search_rows(Context &C, const std::string &query, const std::string &where)
{
  const std::string was = g.search, was_theme = g.theme_search;
  const bool was_all = g.all_colours, was_changed = g.only_changed;
  g.search = where == "themes" ? "" : query;
  g.theme_search = where == "main" ? "" : query;
  g.all_colours = g.only_changed = false;
  std::vector<std::string> out;
  for (const Section &s : sections_build(C)) {
    if ((where == "main" && is_themes(s)) || (where == "themes" && !is_themes(s))) {
      continue;
    }
    for (const Panel &p : s.panels) {
      for (const Row &r : p.rows) {
        if (r.draw && row_counts(r) && row_shown(s, p, r)) {
          out.push_back(r.name);
        }
      }
    }
  }
  g.search = was;
  g.theme_search = was_theme;
  g.all_colours = was_all;
  g.only_changed = was_changed;
  return out;
}

void preferences_pick_rows(std::vector<std::string> *r_set, std::vector<std::string> *r_from, std::string *r_label)
{
  *r_set = g.picked ? g.pick_set_rows : std::vector<std::string>();
  *r_from = g.picked ? g.pick_from_rows : std::vector<std::string>();
  *r_label = g.picked ? g.pick.label : "";
}

void preferences_preset_point(Context &C, const std::string &name)
{
  preset_preview(C, theme_preset_find(name));
}

bool preferences_preset_pick(Context &C, const std::string &name)
{
  const ThemePreset *p = theme_preset_find(name);
  if (p) {
    preset_apply(C, *p);
  }
  return p != nullptr;
}

std::vector<std::string> preferences_pick_other_rows()
{
  return g.picked ? g.pick_other_rows : std::vector<std::string>();
}

std::vector<std::string> preferences_pick_settings(const std::vector<std::string> &colours)
{
  std::vector<int> sources;
  for (const std::string &n : colours) {
    UiColor c;
    if (ui_color_find(n, &c)) {
      sources.push_back(int(c));
    }
    for (int m = 0; m < UI_MAIN_COUNT; m++) {
      if (n == ui_main_name(m)) {
        sources.push_back(UI_SOURCE_MAIN + m);
      }
    }
  }
  return pick_other_settings(sources);
}

void preferences_window_close()
{
  g.close_requested = true;
}

bool preferences_window_open_requested()
{
  const bool r = g.open_requested;
  g.open_requested = false;
  return r;
}

bool preferences_window_key(const KeyEvent &key)
{
  /* Finding colours under the pointer: the keys are its (Esc stops), not the document's. */
  if (colour_sample_on()) {
    if (key.type == "ESC") {
      colour_sample_cancel();
    }
    return true;
  }
  if (g.listen.index >= 0) {
    const std::string &t = key.type;
    /* Ctrl, Shift and Alt alone wait for the key they go with. */
    if (t.find("CTRL") != std::string::npos || t.find("SHIFT") != std::string::npos ||
        t.find("ALT") != std::string::npos || t.find("GUI") != std::string::npos)
    {
      return true;
    }
    if (t != "ESC") {
      g.key_given = ImGui::GetFrameCount();
      std::vector<KeyMapItem> items = km_items(g.listen.keymap);
      if (g.listen.index < int(items.size())) {
        items[size_t(g.listen.index)].event = key;
        if (items[size_t(g.listen.index)].idname.empty()) {
          items[size_t(g.listen.index)].active = true;
        }
        km_store(g.listen.keymap, items);
      }
    }
    g.listen = {};
    return true;
  }
  return g.hovered || g.focused;
}

void preferences_window_draw(Context &C, bool *open)
{
  if (g.close_requested) {
    g.close_requested = false;
    *open = false;
  }
  if (!*open) {
    g.hovered = g.focused = false;
    g.listen = {};
    return;
  }
  Preferences &prefs = preferences();
  g.listen_drawn = g.listen_hovered = false;
  if (!g.started) {
    g.started = true;
    g.steps = {snapshot()};
    g.at = 0;
  }
  /* A pick is listed at Themes' top, where its button is. */
  if (colour_sample_take(&g.pick)) {
    g.picked = true;
    g.search.clear();
    prefs.preferences_section = "themes";
  }
  ui_window_first_place(ImVec2(ui_space(760.0f), ui_space(560.0f)));
  if (!ImGui::Begin("Preferences", open, ImGuiWindowFlags_NoCollapse | ImGuiWindowFlags_NoDocking)) {
    ImGui::End();
    g.hovered = g.focused = false;
    return;
  }
  /* Folds of its own: they aren't the document's. */
  ui_fold_store(&g.folds);
  g.hovered = ImGui::IsWindowHovered(ImGuiHoveredFlags_RootAndChildWindows | ImGuiHoveredFlags_AllowWhenBlockedByPopup);
  g.focused = ImGui::IsWindowFocused(ImGuiFocusedFlags_RootAndChildWindows) && ImGui::GetIO().WantTextInput;
  std::vector<Section> sections = sections_build(C);
  if (prefs.preferences_section.empty() ||
      std::none_of(sections.begin(), sections.end(), [&](const Section &s) { return s.id == prefs.preferences_section; }))
  {
    prefs.preferences_section = "interface";
  }

  /* The window's own undo, while it has the keys (as preferences_window_key has it: with the mouse over the drawing they
   * are the drawing's; a press just given to a shortcut as its keys is that alone, and ImGui may hear of it a frame later). */
  const bool undo_given = ImGui::GetFrameCount() - g.key_given <= 3;
  if (g.hovered && !undo_given && !ImGui::GetIO().WantTextInput && ImGui::GetIO().KeyCtrl && ImGui::IsKeyPressed(ImGuiKey_Z, false)) {
    history_update(true);
    history_step(C, ImGui::GetIO().KeyShift ? 1 : -1);
  }

  /* --- The sections down the left. */
  const float nav_w = ui_space(180.0f);
  ImGui::BeginChild("##prefs_nav", ImVec2(nav_w, 0.0f), ImGuiChildFlags_None);
  {
    const float h = ImGui::GetFrameHeight();
    const float field_w = nav_w - h - 6.0f;
    ImGui::SetNextItemWidth(field_w);
    if (ui_search_field("##prefs_search", &g.search, field_w) && !g.search.empty()) {
      g.picked = false;
    }
    if (ImGui::IsItemHovered(ImGuiHoveredFlags_DelayNormal)) {
      ImGui::SetTooltip("Search every section but Themes");
    }
    ImGui::SameLine(0.0f, 2.0f);
    {
      const ImVec2 at = ImGui::GetCursorScreenPos();
      if (ImGui::InvisibleButton("##changed_only", ImVec2(h, h))) {
        g.only_changed = !g.only_changed;
      }
      ImDrawList *dl = ImGui::GetWindowDrawList();
      dl->AddRectFilled(at, ImVec2(at.x + h, at.y + h),
                        ImGui::GetColorU32(g.only_changed ? ImGuiCol_ButtonActive
                                           : ImGui::IsItemHovered() ? ImGuiCol_ButtonHovered
                                                                    : ImGuiCol_Button),
                        3.0f);
      dl->AddCircle(ImVec2(at.x + h * 0.5f, at.y + h * 0.5f), h * 0.26f, ui_col(UiColor::PreferencesChanged), 0, 1.4f);
      dl->AddCircleFilled(ImVec2(at.x + h * 0.5f, at.y + h * 0.5f), h * 0.1f, ui_col(UiColor::PreferencesChanged));
      if (ImGui::IsItemHovered(ImGuiHoveredFlags_DelayNormal)) {
        ImGui::SetTooltip("Show only settings changed from their defaults");
      }
    }
    ImGui::Spacing();
    int group = -1;
    const bool filtering = !g.search.empty() || g.only_changed;
    for (const Section &s : sections) {
      if (s.group != group) {
        if (group >= 0) {
          ImGui::Dummy(ImVec2(1.0f, ui_space(8.0f)));
        }
        group = s.group;
      }
      const int hits = filtering ? section_hits(s) : 0;
      const bool on = prefs.preferences_section == s.id;
      const ImVec2 at = ImGui::GetCursorScreenPos();
      const float w = ImGui::GetContentRegionAvail().x;
      if (ImGui::InvisibleButton(s.id, ImVec2(w, h))) {
        prefs.preferences_section = s.id;
        preferences_save();
      }
      ImDrawList *dl = ImGui::GetWindowDrawList();
      if (on || ImGui::IsItemHovered()) {
        dl->AddRectFilled(at, ImVec2(at.x + w, at.y + h),
                          ImGui::GetColorU32(on ? ImGuiCol_ButtonActive : ImGuiCol_ButtonHovered), 3.0f);
      }
      const ImU32 text = on ? ui_col(UiColor::AccentButtonsOn) :
                            ImGui::GetColorU32(filtering && hits == 0 ? ImGuiCol_TextDisabled : ImGuiCol_Text);
      ui_icon_centered(dl, (std::string("prefs_") + s.id).c_str(), ImVec2(at.x + h * 0.6f, at.y + h * 0.5f),
                       std::round(ui_space(14.0f)), text);
      dl->AddText(ImVec2(at.x + h * 1.2f, at.y + (h - ImGui::GetFontSize()) * 0.5f), text, s.name);
      if (filtering && hits > 0) {
        char n[16];
        std::snprintf(n, sizeof(n), "%d", hits);
        const float tw = ImGui::CalcTextSize(n).x;
        dl->AddText(ImVec2(at.x + w - tw - 6.0f, at.y + (h - ImGui::GetFontSize()) * 0.5f),
                    on ? text : ImGui::GetColorU32(ImGuiCol_TextDisabled), n);
      }
    }
    /* The menu at the bottom left. */
    const float bottom = ImGui::GetWindowHeight() - h - ImGui::GetStyle().WindowPadding.y;
    if (ImGui::GetCursorPosY() < bottom) {
      ImGui::SetCursorPosY(bottom);
    }
    prefs_menu(C);
  }
  ImGui::EndChild();
  ImGui::SameLine();

  /* --- The section shown, or with a search every section that has it. */
  const bool themes_shown = g.search.empty() && prefs.preferences_section == "themes";
  ImGui::BeginGroup();
  if (themes_shown) {
    /* Themes' own search and Find Colours Under Pointer, kept over the page as it scrolls. */
    const float h = ImGui::GetFrameHeight();
    const float field_w = ImGui::GetContentRegionAvail().x - h - 2.0f;
    if (g.picked) {
      pick_tag(field_w);
    }
    else {
      ImGui::SetNextItemWidth(field_w);
      ui_search_field("##theme_search", &g.theme_search, field_w);
      if (ImGui::IsItemHovered(ImGuiHoveredFlags_DelayNormal)) {
        ImGui::SetTooltip("Search the theme's settings and colours");
      }
    }
    ImGui::SameLine(0.0f, 2.0f);
    inspect_button();
  }
  ImGui::BeginChild("##prefs_main", ImVec2(0.0f, 0.0f), ImGuiChildFlags_None);
  if (themes_shown && g.picked) {
    pick_draw(C, sections);
  }
  else if (!g.search.empty()) {
    bool any = false;
    for (const Section &s : sections) {
      if (section_hits(s) > 0) {
        any = true;
        section_draw(C, s, true);
        ImGui::Spacing();
      }
    }
    if (!any) {
      ImGui::TextDisabled("No setting has \"%s\".", g.search.c_str());
    }
    /* Themes isn't searched from here: the way across to its own search. */
    if (const int n = theme_rows_having(sections, g.search); n > 0) {
      ImGui::Spacing();
      char line[160];
      std::snprintf(line, sizeof(line), "Search Themes for \"%s\" (%d found)", g.search.c_str(), n);
      if (ImGui::TextLink(line)) {
        g.theme_search = g.search;
        g.search.clear();
        g.picked = false;
        prefs.preferences_section = "themes";
        preferences_save();
      }
    }
  }
  else {
    for (const Section &s : sections) {
      if (s.id == prefs.preferences_section) {
        section_draw(C, s, false);
      }
    }
  }
  ImGui::EndChild();
  ImGui::EndGroup();
  row_menu(C, sections);
  rule_edit_popup(C);
  new_theme_popup(C);
  check_theme_popup(C);
  set_matching_popup(C);
  ui_fold_store(nullptr);
  ImGui::End();
  /* A click anywhere else, or its row gone from view, lets go of a key button waiting for its key. */
  if (g.listen.index >= 0 &&
      (!g.listen_drawn || (!g.listen_hovered && (ImGui::IsMouseClicked(ImGuiMouseButton_Left) ||
                                                 ImGui::IsMouseClicked(ImGuiMouseButton_Right)))))
  {
    g.listen = {};
  }
  history_update();
}

}  // namespace oanim
