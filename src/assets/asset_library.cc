#include "assets/asset_library.hh"

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <iterator>
#include <set>
#include <utility>

#include "core/app_files.hh"
#include <nlohmann/json.hpp>

#include "anim/channel.hh"
#include "assets/brushes.hh"
#include "core/log.hh"
#include "ops/file_ops.hh"
#include "ops/user_settings.hh"
#include "ui/ui_colors.hh"

namespace oanim {

namespace fs = std::filesystem;
using json = nlohmann::ordered_json;

static constexpr int LIBRARY_VERSION = 2;
static constexpr const char *LIBRARY_FILE = "library.json";
static constexpr const char *SHAPES_DIR = "Brush Shapes";

static fs::path path_from_utf8(const std::string &path)
{
  return fs::path(std::u8string(path.begin(), path.end()));
}

static std::string path_to_utf8(const fs::path &path)
{
  const std::u8string s = path.u8string();
  return std::string(s.begin(), s.end());
}

static bool g_persistent = true;

Preferences::Preferences()
{
  const ThemePreset &start = theme_presets_builtin().front();
  theme = start.colors;
  theme_preset = theme_dark_preset = start.name;
  overlay_colors_set(*this, start.overlay);
}

Preferences &preferences()
{
  static Preferences prefs;
  return prefs;
}

static fs::path preferences_path()
{
  return path_from_utf8(settings_dir()) / "preferences.json";
}

void preferences_set_persistent(bool persistent)
{
  g_persistent = persistent;
}

bool preferences_persistent()
{
  return g_persistent;
}

/* The overlay colours' names in preferences.json. */
static std::vector<std::pair<const char *, uint32_t Preferences::*>> overlay_color_prefs()
{
  return {{"wire_color", &Preferences::wire_color},   {"wire_lighter", &Preferences::wire_lighter},
          {"wire_darker", &Preferences::wire_darker}, {"path_color", &Preferences::path_color},
          {"path_lighter", &Preferences::path_lighter}, {"path_darker", &Preferences::path_darker},
          {"handle_color", &Preferences::handle_color}, {"handle_selected", &Preferences::handle_selected},
          {"path_handle_color", &Preferences::path_handle_color}};
}

/* A pressure curve's points, each [x, y, in x, in y, out x, out y, aligned] (as a brush's curves are saved). */
static json pressure_curve_to_json(const TimingCurve &curve)
{
  json points = json::array();
  for (const TimingPoint &p : curve.points) {
    points.push_back({p.co.x, p.co.y, p.in.x, p.in.y, p.out.x, p.out.y, p.aligned});
  }
  return points;
}

static TimingCurve pressure_curve_from_json(const json &points)
{
  TimingCurve curve;
  if (points.is_array()) {
    for (const json &p : points) {
      if (!p.is_array() || p.size() < 7) {
        return {};
      }
      const auto at = [&p](size_t i) { return p[i].is_number() ? p[i].get<float>() : NAN; };
      TimingPoint point;
      point.co = {at(0), at(1)};
      point.in = {at(2), at(3)};
      point.out = {at(4), at(5)};
      point.aligned = !p[6].is_boolean() || p[6].get<bool>();
      curve.points.push_back(point);
    }
  }
  brush_falloff_curve_clamp(curve);
  return curve;
}

/* The preferences that are switches, by their names in preferences.json. */
static std::vector<std::pair<const char *, bool Preferences::*>> preference_flags()
{
  return {{"remote_control", &Preferences::remote_control},
          {"brush_settings_advanced", &Preferences::brush_settings_advanced},
          {"status_statistics", &Preferences::status_statistics},
          {"status_frame", &Preferences::status_frame},
          /* (Not "status_version", saved as on by everyone while on was its default.) */
          {"status_show_version", &Preferences::status_version},
          {"layers_auto_focus", &Preferences::layers_auto_focus},
          {"layers_drag_open_groups", &Preferences::layers_drag_open_groups},
          {"timeline_alternate_rows", &Preferences::timeline_alternate_rows},
          {"timeline_move_gaps", &Preferences::timeline_move_gaps},
          {"ask_after_crash", &Preferences::ask_after_crash},
          {"report_hint_shown", &Preferences::report_hint_shown},
          {"continuous_grab", &Preferences::continuous_grab},
          {"new_key_whole_drawing", &Preferences::new_key_whole_drawing},
          {"new_auto_key", &Preferences::new_auto_key},
          {"zoom_to_mouse", &Preferences::zoom_to_mouse},
          {"invert_zoom_wheel", &Preferences::invert_zoom_wheel},
          {"auto_save", &Preferences::auto_save},
          {"developer_extras", &Preferences::developer_extras},
          {"python_tooltips", &Preferences::python_tooltips},
          {"log_operators", &Preferences::log_operators},
          {"show_frame_time", &Preferences::show_frame_time},
          {"auto_save_preferences", &Preferences::auto_save_preferences},
          {"theme_follow_system", &Preferences::theme_follow_system},
          {"theme_follow_contrast", &Preferences::theme_follow_contrast}};
}

const ThemePreset &theme_plain(bool light)
{
  static const ThemePreset dark;
  static const ThemePreset pale = [] {
    ThemePreset p;
    ThemeColors &l = p.colors;
    l.kind = THEME_LIGHT;
    theme_strengths_kind_defaults(l);
    l.text = 0x1D1D1D, l.text_off = 0x6E6E6E, l.area = 0xD9D9D9, l.panel = 0xE6E6E6, l.bar = 0xBFBFBF;
    l.gap = 0x9A9A9A, l.popup = 0xF2F2F2, l.button = 0xC8C8C8, l.typed = 0xF7F7F7, l.selected = 0x4772B3;
    l.layer_vector = 0x008F72, l.layer_raster = 0xB84C57, l.layer_bone = 0x7D4FD0, l.accent = 0x3F6FD0;
    return p;
  }();
  return light ? pale : dark;
}

/* The presets that come with the app, the first what it starts with. Light is Default turned light: its blue, and the
 * greys of Catppuccin Latte (catppuccin.com, MIT); Grey is the plain dark colours. */
const std::vector<ThemePreset> &theme_presets_builtin()
{
  static const std::vector<ThemePreset> presets = [] {
    std::vector<ThemePreset> list;
    ThemePreset def = theme_plain(false);
    def.name = "Default";
    def.builtin = true;
    ThemeColors &c = def.colors;
    c.text = 0xCECECE, c.text_off = 0x7B8E8E, c.area = 0x25262B, c.panel = 0x2C2D33, c.bar = 0x18191E;
    c.gap = 0x131318, c.popup = 0x1D1E23, c.button = 0x414248, c.typed = 0x18191E, c.selected = 0x85BDB3;
    c.layer_vector = 0x4BC3A0, c.layer_raster = 0xEA667F, c.layer_bone = 0x7D6AE6, c.accent = 0x73BBD7;
    c.font_weight = 425, c.letter_spacing = 1;
    c.icon_rim = 0.0f, c.icon_rim_colour = RIM_OWN_DARKER, c.icon_rim_darker = 42.0f, c.key_rim_darker = 79.0f;
    c.icon_saturation = 98.0f, c.parts_readable = false, c.parts_on_accent = PARTS_FOLLOW_ON_ACCENT;
    c.named = {
        {"accent.buttons.fill", "#65988F"},
        {"accent.buttons.on", "#FFFFFF"},
        {"accent.fill", "#398E91"},
        {"accent.lists.fill", "#477779"},
        {"accent.lists.on", "#FFFFFF"},
        {"accent.lists.picked", "#356060"},
        {"accent.shown", "#9BCED0"},
        {"accent.sliders.fill", "#569085"},
        {"accent.tabs.fill", "#597B75"},
        {"accent.text", "#549095"},
        {"accent.toolbar.fill", "#589193"},
        {"button.pressed", "#579695"},
        {"card", "#25262B00"},
        {"gradient.stop_rim_picked", "#FB9F32"},
        {"gradient.tick_picked", "#FB9F32"},
        {"grip", "#6D6F7C"},
        {"icon.faint_on_accent", "#DEDED9"},
        {"icon.rim", "#2B5051"},
        {"layer.bone", "#9080E7"},
        {"layers.more_count", "#B8E2E3"},
        {"meaning.highlight.line", "#797979"},
        {"navigation.strip", "#1E1F2399"},
        {"playhead", "#5A9A8F"},
        {"popup", "#25262B"},
        {"splash.separator", "#38393F"},
        {"text.hint", "#4F5369"},
        {"text.missing", "#B6D1D2"},
        {"text.notice", "#9ACB96"},
        {"text.off_on_accent", "#3C5D5F"},
        {"timeline.action.active", "#477779"},
        {"timeline.action.tint", "#4D888A2C"},
        {"timeline.graph.key_curve", "#FFBE33"},
        {"timeline.key.bent_path", "#9A9AA033"},
        {"timeline.key_header.keys", "#C089307C"},
        {"timeline.selected_row.back", "#C089300D"},
        {"timeline.selected_row.channel", "#C089304A"},
        {"timeline.selected_row.line", "#C089304A"},
        {"timeline.selected_row.text", "#FFC364"},
    };
    def.overlay = {0xFFB86C, 0x919191, 0x4BC3A0, 0xE7812D, 0x51C1BB, 0x1A6D7C, 0x2DE7E6};
    list.push_back(def);

    ThemePreset light = def;
    light.name = "Light";
    ThemeColors &l = light.colors;
    l.kind = THEME_LIGHT;
    theme_strengths_kind_defaults(l);
    l.parts_readable = true;
    l.text = 0x4C4F69, l.text_off = 0x7C7F93, l.area = 0xE6E9EF, l.panel = 0xEFF1F5, l.bar = 0xDCE0E8;
    l.gap = 0xCCD0DA, l.popup = 0xEFF1F5, l.button = 0xD3D7E1, l.typed = 0xDCE0E8, l.selected = 0x2A7F8C;
    l.layer_vector = 0x179299, l.layer_raster = 0xE64553, l.layer_bone = 0x7287FD, l.accent = 0x1F78A0;
    l.named = {
        {"accent.buttons.fill", "#B4DADF"},
        {"accent.buttons.on", "#14525B"},
        {"accent.card", "#C6E3E7"},
        {"accent.fill", "#B4DADF"},
        {"accent.fill_hover", "#A4D0D6"},
        {"accent.line", "#2A7F8C"},
        {"accent.lists.fill", "#BFE0E4"},
        {"accent.lists.on", "{main.text}"},
        {"accent.lists.picked", "#D6EBEE"},
        {"accent.outline", "#2A7F8C"},
        {"accent.shown", "#2A7F8C"},
        {"accent.sliders.fill", "#B4DADF"},
        {"accent.sliders.on", "{main.text}"},
        {"accent.tabs.fill", "#B4DADF"},
        {"accent.tabs.on", "#14525B"},
        {"accent.text", "#1C6F7B"},
        {"accent.toolbar.fill", "#B4DADF"},
        {"action_panel.text", "{main.text}"},
        {"asset_shelf.child_name", "{main.greyed}"},
        {"asset_shelf.child_picked", "{main.text}"},
        {"asset_shelf.hover", "#2A7F8CA0"},
        {"asset_shelf.name", "{main.text}"},
        {"asset_shelf.picked", "#2A7F8C"},
        {"brush_settings.card.edge", "#ACB0BE"},
        {"brush_settings.card.hover_edge", "#8C8FA1"},
        {"brush_settings.card.name", "#4C4F69DC"},
        {"brush_settings.card.text", "{main.text}"},
        {"brush_settings.card_button", "#EFF1F5E6"},
        {"brush_settings.card_button_hot", "#C6E3E7F2"},
        {"brush_settings.changed_dot", "#D9760B"},
        {"brush_settings.curve_off", "#ACB0BE"},
        {"brush_settings.dash", "#8C8FA1"},
        {"brush_settings.dial.line", "#6C6F85"},
        {"brush_settings.dial.line_hot", "#2A7F8C"},
        {"brush_settings.dial.ring", "#9CA0B0"},
        {"brush_settings.drag_row", "#EFF1F5"},
        {"brush_settings.eye", "{main.text}"},
        {"brush_settings.eye_hidden", "#9CA0B0"},
        {"brush_settings.grey", "{main.greyed}"},
        {"brush_settings.grip", "#8C8FA1"},
        {"brush_settings.groups.back", "#DCE0E8"},
        {"brush_settings.input_name", "{main.text}"},
        {"brush_settings.kept_text", "#A8530A"},
        {"brush_settings.missing", "#C2410C"},
        {"brush_settings.multi_dots", "#8C8FA1"},
        {"brush_settings.new_group_text", "#6C6F85"},
        {"brush_settings.picked_note", "#14525B"},
        {"brush_settings.raster_mark", "#E64553"},
        {"brush_settings.rendered_mark", "#6C6F85"},
        {"brush_settings.was_text", "{main.text}"},
        {"card", "#E6E9EF00"},
        {"console.error", "#D20F39"},
        {"console.info", "#2F7D1F"},
        {"console.input", "{main.text}"},
        {"console.output", "#1F78A0"},
        {"dropdown.arrow", "#6C6F85"},
        {"gradient.stop_rim_picked", "#FE640B"},
        {"gradient.tick_picked", "#FE640B"},
        {"graph.box.edge", "#4C4F698C"},
        {"graph.box.fill", "#4C4F6912"},
        {"graph.curve", "{main.text}"},
        {"graph.handle_dot", "#6C6F85DC"},
        {"graph.outside", "#CCD0DA"},
        {"graph.point", "{main.text}"},
        {"grip", "#9CA0B0"},
        {"grip.dots", "#8C8FA1C8"},
        {"icon", "{main.text}"},
        {"icon.document", "#6C6F85"},
        {"icon.faint_on_accent", "#76A3A9"},
        {"icon.on_accent", "{main.text}"},
        {"icon.part.annotate", "#1F78A0"},
        {"icon.part.bones", "#5A6CE6"},
        {"icon.part.motion_path", "#0C7FAE"},
        {"icon.part.motion_path_soft", "#2F82A8"},
        {"icon.part.onion", "#179299"},
        {"icon.part.raster", "#D93A4A"},
        {"icon.part.raster_sculpt", "#CF4563"},
        {"icon.part.sculpt", "#178A90"},
        {"icon.part.selection", "#A9680A"},
        {"icon.part.vector", "#178A90"},
        {"icon_button", "#6C6F85"},
        {"icon_button.hover", "{main.text}"},
        {"layers.found", "#2A7F8CDC"},
        {"layers.more_count", "{main.greyed}"},
        {"layers.rule", "#4C4F6918"},
        {"list.remove", "#BCC0CC"},
        {"meaning.highlight.line", "#E2560A"},
        {"menu.danger", "#D20F39"},
        {"navigation.hover", "#2A7F8C2E"},
        {"navigation.icon", "{main.text}"},
        {"navigation.strip", "#E6E9EFD9"},
        {"panel.arrow", "#6C6F85"},
        {"panel.box_band", "#4C4F690F"},
        {"panel.box_outline", "#4C4F6912"},
        {"path_timing.dot", "#4C4F69DC"},
        {"path_timing.key", "{main.text}"},
        {"path_timing.scale_dash", "#4C4F69C8"},
        {"path_timing.scale_text", "{main.text}"},
        {"pie.dim", "{main.greyed}"},
        {"pie.grey", "#ACB0BE"},
        {"pie.icon", "{main.text}"},
        {"pie.text", "{main.text}"},
        {"pie.text_lit", "{main.text}"},
        {"playhead", "#2A7F8C"},
        {"pressure_curve.back", "#EFF1F5"},
        {"pressure_curve.edge", "#BCC0CC"},
        {"pressure_curve.grid", "#DCE0E8"},
        {"pressure_curve.line", "{main.text}"},
        {"pressure_curve.middle", "#ACB0BE"},
        {"properties.corner_mark", "#7C7F93"},
        {"properties.tree_line", "#ACB0BE"},
        {"proportional.reach.dot", "{main.text}"},
        {"proportional.reach.edge", "#4C4F695A"},
        {"proportional.reach.fill", "#4C4F6910"},
        {"text.missing", "{main.greyed}"},
        {"text.notice", "readable(#40A02B, on {main.area}, 4.5)"},
        {"text.off_on_accent", "#5F868C"},
        {"text.on_accent", "{main.text}"},
        {"text.picked", "{main.text}"},
        {"timeline.action.active", "#BFE0E4"},
        {"timeline.action.tint", "#2A7F8C12"},
        {"timeline.channel.changed", "#179299"},
        {"timeline.filtered_text", "#D20F39"},
        {"timeline.fix.active", "#C9D3FB"},
        {"timeline.fix.text", "#5B4BC4"},
        {"timeline.graph.end", "{main.text}"},
        {"timeline.graph.frame_dot", "#4C4F69C8"},
        {"timeline.graph.key_curve", "#FE640B"},
        {"timeline.graph.key_handle", "#E64553"},
        {"timeline.key.bent_path", "#8C8FA199"},
        {"timeline.key.outline", "#4C4F69C8"},
        {"timeline.key.selected", "#FE8B2E"},
        {"timeline.key_header.keys", "#FE640B3D"},
        {"timeline.key_header.keys_hover", "#FE640B59"},
        {"timeline.key_header.path", "#17929940"},
        {"timeline.key_header.path_curve", "#0F6E73"},
        {"timeline.key_header.path_hover", "#1792995C"},
        {"timeline.key_header.path_text", "#0F6E73"},
        {"timeline.outside_range", "#4C4F6914"},
        {"timeline.pin", "#D20F39"},
        {"timeline.selected_row.back", "#FE640B12"},
        {"timeline.selected_row.channel", "#FE640B26"},
        {"timeline.selected_row.line", "#FE640B59"},
        {"timeline.selected_row.text", "#A33F00"},
        {"toolbar.corner_mark", "#7C7F93"},
        {"toolbar.icon", "{main.text}"},
        {"toolbar.icon_picked", "{main.text}"},
        {"toolbar.menu.back", "#EFF1F5F7"},
        {"toolbar.menu.heading", "{main.greyed}"},
        {"toolbar.menu.hover", "#DCE0E8"},
        {"toolbar.menu.text", "{main.text}"},
        {"toolbar.tray", "#E6E9EF"},
        {"toolbar.tray_hover", "#2A7F8C17"},
        {"toolbar.tray_stripe", "#DFE3EA"},
    };
    list.push_back(light);

    ThemePreset site = theme_plain(false);
    site.name = "Site";
    site.builtin = true;
    ThemeColors &t = site.colors;
    t.text = 0xEEF1F7, t.text_off = 0x9AA3B5, t.area = 0x161B26, t.panel = 0x1C2331, t.bar = 0x0F131B;
    t.gap = 0x0B0E14, t.popup = 0x1A1F2A, t.button = 0x2A3344, t.typed = 0x0F131B, t.selected = 0x8B56DD;
    t.layer_vector = 0x44C79A, t.layer_raster = 0xF8657F, t.layer_bone = 0xA77BE8, t.accent = 0x6C9CFF;
    site.overlay = {0x44C79A, 0x919191, 0xFFA3B3, 0xF8657F, 0x51C1BB, 0xA77BE8, 0x8B56DD};
    list.push_back(site);

    ThemePreset grey = theme_plain(false);
    grey.name = THEME_GREY_PRESET;
    grey.builtin = true;
    list.push_back(grey);
    return list;
  }();
  return presets;
}

static std::string hex_of(uint32_t rgb)
{
  char hex[8];
  std::snprintf(hex, sizeof(hex), "#%06X", unsigned(rgb & 0xFFFFFF));
  return hex;
}

static bool hex_read(const json &j, uint32_t *r_rgb)
{
  if (!j.is_string()) {
    return false;
  }
  const std::string hex = j.get<std::string>();
  if (hex.size() != 7 || hex[0] != '#' || hex.find_first_not_of("0123456789abcdefABCDEF", 1) != std::string::npos) {
    return false;
  }
  *r_rgb = uint32_t(std::stoul(hex.substr(1), nullptr, 16));
  return true;
}

/* The theme's colours by their names in preferences.json and theme files. */
static std::vector<std::pair<const char *, uint32_t ThemeColors::*>> theme_color_names()
{
  return {{"text", &ThemeColors::text},       {"text_off", &ThemeColors::text_off},
          {"area", &ThemeColors::area},       {"panel", &ThemeColors::panel},
          {"bar", &ThemeColors::bar},         {"gap", &ThemeColors::gap},
          {"popup", &ThemeColors::popup},     {"button", &ThemeColors::button},
          {"typed", &ThemeColors::typed},     {"selected", &ThemeColors::selected},
          {"layer_vector", &ThemeColors::layer_vector}, {"layer_raster", &ThemeColors::layer_raster},
          {"layer_bone", &ThemeColors::layer_bone},   {"accent", &ThemeColors::accent}};
}

static std::vector<std::pair<const char *, uint32_t OverlayColors::*>> overlay_color_names()
{
  return {{"point_selected", &OverlayColors::point_selected}, {"wire", &OverlayColors::wire},
          {"handle", &OverlayColors::handle},                 {"handle_selected", &OverlayColors::handle_selected},
          {"path", &OverlayColors::path},                     {"path_handle", &OverlayColors::path_handle},
          {"path_handle_selected", &OverlayColors::path_handle_selected}};
}

static json theme_to_json(const ThemeColors &colors, const OverlayColors &overlay)
{
  json j = json::object();
  j["kind"] = THEME_KIND_KEYS[std::clamp(colors.kind, 0, 3)];
  for (const auto &[key, member] : theme_color_names()) {
    j[key] = hex_of(colors.*member);
  }
  json named = json::object();
  for (const auto &[name, rule] : colors.named) {
    named[name] = rule;
  }
  j["named"] = named;
  j["font"] = colors.font;
  j["font_weight"] = colors.font_weight;
  j["letter_spacing"] = colors.letter_spacing;
  j["font_hinting"] = FONT_HINTING_NAMES[std::clamp(colors.font_hinting, 0, 3)];
  j["subpixel_aa"] = colors.subpixel_aa;
  j["text_shadow"] = colors.text_shadow;
  j["icon_rim"] = colors.icon_rim;
  j["icon_rim_colour"] = RIM_COLOUR_KEYS[std::clamp(colors.icon_rim_colour, 0, 1)];
  j["icon_rim_darker"] = colors.icon_rim_darker;
  j["key_rim_colour"] = RIM_COLOUR_KEYS[std::clamp(colors.key_rim_colour, 0, 1)];
  j["key_rim_darker"] = colors.key_rim_darker;
  j["icon_saturation"] = colors.icon_saturation;
  j["parts_readable"] = colors.parts_readable;
  j["parts_on_accent"] = PARTS_ON_ACCENT_KEYS[std::clamp(colors.parts_on_accent, 0, 1)];
  j["colour_blind"] = colors.colour_blind;
  for (const ThemeStrength &s : theme_strengths()) {
    j[std::string(s.key) + "_strength"] = colors.*s.member;
  }
  json o = json::object();
  for (const auto &[key, member] : overlay_color_names()) {
    o[key] = hex_of(overlay.*member);
  }
  j["overlay"] = o;
  return j;
}

static void theme_from_json(const json &j, ThemeColors *colors, OverlayColors *overlay)
{
  if (!j.is_object()) {
    return;
  }
  for (const auto &[key, member] : theme_color_names()) {
    if (auto it = j.find(key); it != j.end()) {
      hex_read(*it, &(colors->*member));
    }
  }
  /* A theme saved before kinds: light or dark by how bright its text is (what the interface went by then). */
  const bool was_light = theme_kind_light(colors->kind);
  bool kind_read = false;
  if (auto it = j.find("kind"); it != j.end() && it->is_string()) {
    for (int i = 0; i < 4; i++) {
      if (it->get<std::string>() == THEME_KIND_KEYS[i]) {
        colors->kind = i;
        kind_read = true;
      }
    }
  }
  if (!kind_read && j.contains("text")) {
    const uint32_t t = colors->text;
    const float lum = (float((t >> 16) & 0xff) * 0.3f + float((t >> 8) & 0xff) * 0.59f + float(t & 0xff) * 0.11f) / 255.0f;
    colors->kind = lum > 0.5f ? THEME_DARK : THEME_LIGHT;
  }
  /* Strengths it doesn't give are its kind's: a light theme read over a dark start takes the light ones. */
  if (theme_kind_light(colors->kind) != was_light) {
    theme_strengths_kind_defaults(*colors);
  }
  if (auto it = j.find("named"); it != j.end() && it->is_object()) {
    colors->named.clear();
    /* Rules as written (one that can't be read is kept, to be mended in Preferences; "default" puts the colour back);
     * an old name read as the colour's name now, unless the theme sets that name itself. */
    for (const bool old_names : {false, true}) {
      for (const auto &[name, value] : it->items()) {
        if (!value.is_string() || value.get<std::string>() == "default" || value.get<std::string>().empty()) {
          continue;
        }
        const std::string now = name.find('*') == std::string::npos ? ui_color_name_now(name) : name;
        if (!old_names && now == name) {
          colors->named[now] = value.get<std::string>();
        }
        else if (old_names && now != name) {
          colors->named.try_emplace(now, value.get<std::string>());
        }
      }
    }
  }
  if (auto it = j.find("font"); it != j.end() && it->is_string() && !it->get<std::string>().empty()) {
    colors->font = it->get<std::string>();
  }
  if (auto it = j.find("font_weight"); it != j.end() && it->is_number()) {
    colors->font_weight = std::clamp(int(std::lround(it->get<double>())), FONT_WEIGHT_MIN, FONT_WEIGHT_MAX);
  }
  if (auto it = j.find("letter_spacing"); it != j.end() && it->is_number()) {
    colors->letter_spacing = std::clamp(int(std::lround(it->get<double>())), LETTER_SPACING_MIN, LETTER_SPACING_MAX);
  }
  if (auto it = j.find("font_hinting"); it != j.end() && it->is_string()) {
    for (int i = 0; i < 4; i++) {
      if (it->get<std::string>() == FONT_HINTING_NAMES[i]) {
        colors->font_hinting = i;
      }
    }
  }
  if (auto it = j.find("subpixel_aa"); it != j.end() && it->is_boolean()) {
    colors->subpixel_aa = it->get<bool>();
  }
  if (auto it = j.find("text_shadow"); it != j.end() && it->is_boolean()) {
    colors->text_shadow = it->get<bool>();
  }
  /* Older themes' Icon Shadow switch: on, the rim at full strength; off, none. */
  if (auto it = j.find("icon_shadow"); it != j.end() && it->is_boolean()) {
    colors->icon_rim = it->get<bool>() ? 100.0f : 0.0f;
  }
  if (auto it = j.find("icon_rim"); it != j.end() && it->is_number() && std::isfinite(it->get<double>())) {
    colors->icon_rim = std::clamp(float(it->get<double>()), 0.0f, 100.0f);
  }
  for (const auto &[key, member] : {std::pair{"icon_rim_colour", &ThemeColors::icon_rim_colour},
                                    std::pair{"key_rim_colour", &ThemeColors::key_rim_colour}})
  {
    if (auto it = j.find(key); it != j.end() && it->is_string()) {
      for (int i = 0; i < 2; i++) {
        if (it->get<std::string>() == RIM_COLOUR_KEYS[i]) {
          colors->*member = i;
        }
      }
    }
  }
  for (const auto &[key, member] : {std::pair{"icon_rim_darker", &ThemeColors::icon_rim_darker},
                                    std::pair{"key_rim_darker", &ThemeColors::key_rim_darker}})
  {
    if (auto it = j.find(key); it != j.end() && it->is_number() && std::isfinite(it->get<double>())) {
      colors->*member = std::clamp(float(it->get<double>()), 0.0f, 100.0f);
    }
  }
  if (auto it = j.find("icon_saturation"); it != j.end() && it->is_number() && std::isfinite(it->get<double>())) {
    colors->icon_saturation = std::clamp(float(it->get<double>()), 0.0f, 200.0f);
  }
  if (auto it = j.find("parts_readable"); it != j.end() && it->is_boolean()) {
    colors->parts_readable = it->get<bool>();
  }
  if (auto it = j.find("parts_on_accent"); it != j.end() && it->is_string()) {
    for (int i = 0; i < 2; i++) {
      if (it->get<std::string>() == PARTS_ON_ACCENT_KEYS[i]) {
        colors->parts_on_accent = i;
      }
    }
  }
  if (auto it = j.find("colour_blind"); it != j.end() && it->is_boolean()) {
    colors->colour_blind = it->get<bool>();
  }
  for (const ThemeStrength &s : theme_strengths()) {
    if (auto it = j.find(std::string(s.key) + "_strength");
        it != j.end() && it->is_number() && std::isfinite(it->get<double>()))
    {
      colors->*s.member = std::clamp(float(it->get<double>()), 0.0f, 100.0f);
    }
  }
  /* Themes from before the icon colours had Icon Brightness (on every icon) and Icon Brightness Over Accent, percent:
   * that share of white is the grey the icons are drawn in, the same icons dimmed the same way. */
  for (const auto &[key, names] :
       {std::pair{"icon_brightness", std::pair{"icon", "toolbar.icon"}},
        std::pair{"icon_brightness_accent", std::pair{"icon.on_accent", "toolbar.icon_picked"}}})
  {
    if (auto it = j.find(key); it != j.end() && it->is_number()) {
      const double percent = std::clamp(it->get<double>(), 0.0, 100.0);
      if (percent < 100.0) {
        const uint32_t v = uint32_t(std::lround(percent * 2.55));
        for (const char *name : {names.first, names.second}) {
          colors->named.try_emplace(name, color_hex({v << 16 | v << 8 | v, 255}));
        }
      }
    }
  }
  if (auto it = j.find("overlay"); it != j.end() && it->is_object()) {
    for (const auto &[key, member] : overlay_color_names()) {
      if (auto c = it->find(key); c != it->end()) {
        hex_read(*c, &(overlay->*member));
      }
    }
  }
}

OverlayColors overlay_colors_of(const Preferences &prefs)
{
  return {prefs.point_selected, prefs.wire_color,          prefs.handle_color,        prefs.handle_selected,
          prefs.path_color,     prefs.path_handle_color, prefs.path_handle_selected};
}

/* A wire's or path's steps where it is hard to see: a fifth lighter over something darker, a quarter darker over
 * something lighter. */
static uint32_t rgb_scaled(uint32_t rgb, float f)
{
  const auto c = [&](int shift) {
    return uint32_t(std::clamp(std::lround(float((rgb >> shift) & 0xff) * f), 0l, 255l)) << shift;
  };
  return c(16) | c(8) | c(0);
}

void overlay_colors_set(Preferences &prefs, const OverlayColors &o)
{
  if (prefs.wire_color != o.wire) {
    prefs.wire_lighter = rgb_scaled(o.wire, 1.2f);
    prefs.wire_darker = rgb_scaled(o.wire, 0.76f);
  }
  if (prefs.path_color != o.path) {
    /* Grey's path has steps of its own, a little bluer. */
    const bool plain = o.path == OverlayColors().path;
    prefs.path_lighter = plain ? 0x5CA8AE : rgb_scaled(o.path, 1.2f);
    prefs.path_darker = plain ? 0x3A7070 : rgb_scaled(o.path, 0.76f);
  }
  prefs.point_selected = o.point_selected;
  prefs.wire_color = o.wire;
  prefs.handle_color = o.handle;
  prefs.handle_selected = o.handle_selected;
  prefs.path_color = o.path;
  prefs.path_handle_color = o.path_handle;
  prefs.path_handle_selected = o.path_handle_selected;
}

const ThemePreset *theme_preset_find(const std::string &name)
{
  for (const ThemePreset &p : theme_presets_builtin()) {
    if (p.name == name) {
      return &p;
    }
  }
  for (const ThemePreset &p : preferences().theme_presets_user) {
    if (p.name == name) {
      return &p;
    }
  }
  return nullptr;
}

std::string theme_changes_from(const ThemeColors &colors, const OverlayColors &overlay, const ThemePreset &base)
{
  const json now = theme_to_json(colors, overlay), was = theme_to_json(base.colors, base.overlay);
  json out = json::object();
  for (const auto &[key, value] : now.items()) {
    if (key == "overlay") {
      json o = json::object();
      for (const auto &[k, v] : value.items()) {
        if (!was["overlay"].contains(k) || was["overlay"][k] != v) {
          o[k] = v;
        }
      }
      if (!o.empty()) {
        out["overlay"] = o;
      }
    }
    else if (!was.contains(key) || was[key] != value) {
      out[key] = value;
    }
  }
  if (out.empty()) {
    return "";
  }
  /* Its kind always, so text changed alone isn't read as a theme saved before kinds. */
  out["kind"] = now["kind"];
  return out.dump();
}

void theme_preset_switch(const std::string &name)
{
  Preferences &prefs = preferences();
  if (name == prefs.theme_preset) {
    return;
  }
  if (const ThemePreset *was = theme_preset_find(prefs.theme_preset)) {
    const std::string kept = theme_changes_from(prefs.theme, overlay_colors_of(prefs), *was);
    if (kept.empty()) {
      prefs.theme_changes.erase(was->name);
    }
    else {
      prefs.theme_changes[was->name] = kept;
    }
  }
  const ThemePreset *next = theme_preset_find(name);
  if (!next) {
    next = &theme_presets_builtin().front();
  }
  ThemeColors colors = next->colors;
  OverlayColors overlay = next->overlay;
  if (auto it = prefs.theme_changes.find(next->name); it != prefs.theme_changes.end()) {
    theme_from_json(json::parse(it->second, nullptr, false), &colors, &overlay);
    prefs.theme_changes.erase(it);
  }
  prefs.theme = colors;
  overlay_colors_set(prefs, overlay);
  prefs.theme_preset = next->name;
}

bool theme_follow_system_apply(bool system_dark)
{
  Preferences &prefs = preferences();
  if (!prefs.theme_follow_system) {
    return false;
  }
  /* A contrast theme on wins over light and dark. */
  if (prefs.theme_follow_contrast && prefs.theme_preset == THEME_CONTRAST_PRESET) {
    return false;
  }
  const std::string &want = system_dark ? prefs.theme_dark_preset : prefs.theme_light_preset;
  if (want == prefs.theme_preset || !theme_preset_find(want)) {
    return false;
  }
  theme_preset_switch(want);
  return true;
}

ThemePreset theme_from_contrast(const SystemContrast &sys)
{
  const auto lum = [](uint32_t rgb) {
    return (float((rgb >> 16) & 0xff) * 0.3f + float((rgb >> 8) & 0xff) * 0.59f + float(rgb & 0xff) * 0.11f) / 255.0f;
  };
  const bool light = lum(sys.window) > 0.5f;
  ThemePreset p = theme_plain(light);
  p.name = THEME_CONTRAST_PRESET;
  p.builtin = false;
  ThemeColors &c = p.colors;
  c.named.clear();
  c.kind = light ? THEME_HC_LIGHT : THEME_HC_DARK;
  c.area = c.panel = c.bar = c.popup = c.typed = sys.window;
  c.gap = sys.window_text;
  c.text = sys.window_text;
  c.text_off = sys.gray_text;
  c.button = sys.button_face;
  c.selected = sys.highlight;
  const auto hex = [](uint32_t rgb) { return color_hex({rgb, 255}); };
  c.named["text.on_accent"] = hex(sys.highlight_text);
  c.named["*.off"] = hex(sys.gray_text);
  c.named["*.icon.off"] = hex(sys.gray_text);
  c.named["button.text"] = hex(sys.button_text);
  c.named["button.icon"] = hex(sys.button_text);
  c.named["*.accent"] = hex(sys.hot_light);
  return p;
}

bool theme_follow_contrast_apply(const SystemContrast &sys)
{
  Preferences &prefs = preferences();
  if (!prefs.theme_follow_contrast) {
    return false;
  }
  if (sys.on) {
    const ThemePreset made = theme_from_contrast(sys);
    const ThemePreset *now = theme_preset_find(THEME_CONTRAST_PRESET);
    if (prefs.theme_preset == THEME_CONTRAST_PRESET && now && now->colors == made.colors) {
      return false;
    }
    if (prefs.theme_preset != THEME_CONTRAST_PRESET) {
      prefs.theme_before_contrast = prefs.theme_preset;
    }
    else {
      /* made again from Windows' colours, not kept as changes to the old one */
      prefs.theme_preset.clear();
    }
    std::erase_if(prefs.theme_presets_user, [](const ThemePreset &t) { return t.name == THEME_CONTRAST_PRESET; });
    prefs.theme_changes.erase(THEME_CONTRAST_PRESET);
    prefs.theme_presets_user.push_back(made);
    theme_preset_switch(THEME_CONTRAST_PRESET);
    return true;
  }
  if (prefs.theme_preset == THEME_CONTRAST_PRESET) {
    theme_preset_switch(theme_preset_find(prefs.theme_before_contrast) ? prefs.theme_before_contrast : "Default");
    return true;
  }
  return false;
}

std::string theme_file_text(const ThemeColors &colors, const OverlayColors &overlay)
{
  json j = theme_to_json(colors, overlay);
  j["open_animate_theme"] = 1;
  /* The preset it was made from: a file that sets only some colours takes the rest from it. */
  j["base"] = preferences().theme_preset;
  return j.dump(2);
}

bool theme_file_read(const std::string &text, ThemeColors *colors, OverlayColors *overlay)
{
  const json j = json::parse(text, nullptr, false);
  if (!j.is_object() || !(j.contains("text") || j.contains("open_animate_theme"))) {
    return false;
  }
  ThemeColors c;
  OverlayColors o;
  if (auto it = j.find("base"); it != j.end() && it->is_string()) {
    if (const ThemePreset *base = theme_preset_find(it->get<std::string>())) {
      c = base->colors;
      o = base->overlay;
      /* Its kind, unless the file says. */
      if (!j.contains("kind")) {
        json k = j;
        k["kind"] = THEME_KIND_KEYS[std::clamp(c.kind, 0, 3)];
        theme_from_json(k, &c, &o);
        *colors = c;
        *overlay = o;
        return true;
      }
    }
  }
  theme_from_json(j, &c, &o);
  *colors = c;
  *overlay = o;
  return true;
}

static bool g_unsaved = false;
static std::vector<void (*)()> g_on_change;

void preferences_on_change(void (*callback)())
{
  g_on_change.push_back(callback);
}

static void preferences_changed()
{
  for (void (*callback)() : g_on_change) {
    callback();
  }
}

/* Every preference, as preferences.json holds it. */
static json preferences_json()
{
  const Preferences &prefs = preferences();
  const NewKeySettings &keys = new_key_settings();
  const KeySettings &s = keys.settings;
  const json new_keys = {{"interp", interp_identifier(s.interp)},
                         {"type", key_type_identifier(s.type)},
                         {"ease", ease_identifier(s.ease)},
                         {"hold", s.hold},
                         {"interval", s.interval},
                         {"overshoot", s.overshoot},
                         {"elastic_amplitude", s.elastic_amplitude},
                         {"elastic_period", s.elastic_period},
                         {"noise_amplitude", s.noise_amplitude},
                         {"noise_frequency", s.noise_frequency},
                         {"cycle_back", s.cycle_back},
                         {"bezier", s.bezier},
                         {"copy_previous", keys.copy_previous}};
  json j = {{"version", 2},
            {"asset_library", prefs.asset_library},
            {"remote_port", prefs.remote_port},
            {"tablet_api", prefs.tablet_api},
            {"pen_prediction", prefs.pen_prediction},
            {"brush_settings_advanced", prefs.brush_settings_advanced},
            {"brush_author", prefs.brush_author},
            {"brush_licence", prefs.brush_licence},
            {"pen_pressure_curve", pressure_curve_to_json(prefs.pen_pressure_curve)},
            {"click_reach", prefs.click_reach},
            {"new_keys", new_keys},
            {"ui_scale", prefs.ui_scale},
            {"theme", theme_to_json(prefs.theme, overlay_colors_of(prefs))},
            {"theme_preset", prefs.theme_preset},
            {"theme_dark_preset", prefs.theme_dark_preset},
            {"theme_light_preset", prefs.theme_light_preset},
            {"theme_before_contrast", prefs.theme_before_contrast},
            {"new_fps", prefs.new_fps},
            {"new_frame_end", prefs.new_frame_end},
            {"viewport_quality", prefs.viewport_quality},
            {"viewport_samples", prefs.viewport_samples},
            {"zoom_speed", prefs.zoom_speed},
            {"auto_save_minutes", prefs.auto_save_minutes},
            {"auto_save_dir", prefs.auto_save_dir},
            {"save_versions", prefs.save_versions},
            {"recent_files", prefs.recent_files},
            {"undo_steps", prefs.undo_steps},
            {"preferences_section", prefs.preferences_section}};
  for (const auto &[key, flag] : preference_flags()) {
    j[key] = prefs.*flag;
  }
  json presets = json::array();
  for (const ThemePreset &preset : prefs.theme_presets_user) {
    json p = theme_to_json(preset.colors, preset.overlay);
    p["name"] = preset.name;
    presets.push_back(p);
  }
  j["theme_presets"] = presets;
  /* Every preset's changes: the ones kept for presets not picked, and the picked one's. */
  json changes = json::object();
  for (const auto &[name, text] : prefs.theme_changes) {
    const json c = json::parse(text, nullptr, false);
    if (c.is_object()) {
      changes[name] = c;
    }
  }
  if (const ThemePreset *base = theme_preset_find(prefs.theme_preset)) {
    const std::string now = theme_changes_from(prefs.theme, overlay_colors_of(prefs), *base);
    if (!now.empty()) {
      changes[prefs.theme_preset] = json::parse(now);
    }
  }
  j["theme_changes"] = changes;
  for (const auto &[key, color] : overlay_color_prefs()) {
    j[key] = hex_of(prefs.*color);
  }
  /* Always written (empty when no keymap is changed), so loading a saved set takes changes away too. */
  const json keymap = prefs.keymap_changes.empty() ? json::array() : json::parse(prefs.keymap_changes, nullptr, false);
  j["keymap"] = keymap.is_array() ? keymap : json::array();
  return j;
}

/* Reads what `j` names over what is set, each value kept in its range. */
static void preferences_apply(const json &j)
{
  Preferences &prefs = preferences();
  const auto number = [&](const char *key, auto *r_value, auto lo, auto hi) {
    if (auto it = j.find(key); it != j.end() && it->is_number()) {
      using T = std::decay_t<decltype(*r_value)>;
      const double v = it->get<double>();
      if (std::isfinite(v)) {
        *r_value = std::clamp(T(v), T(lo), T(hi));
      }
    }
  };
  const auto text = [&](const char *key, std::string *r_value) {
    if (auto it = j.find(key); it != j.end() && it->is_string()) {
      *r_value = it->get<std::string>();
    }
  };
  /* Version 1 was before Default's own colours: what such a file leaves out of its theme is Grey's. */
  const auto version = j.find("version");
  const bool first_version = version != j.end() && version->is_number() && version->get<double>() < 2.0;
  if (first_version && j.contains("theme")) {
    prefs.theme = theme_plain(false).colors;
    overlay_colors_set(prefs, theme_plain(false).overlay);
  }
  text("asset_library", &prefs.asset_library);
  text("brush_author", &prefs.brush_author);
  text("brush_licence", &prefs.brush_licence);
  number("remote_port", &prefs.remote_port, 1024, 65535);
  number("tablet_api", &prefs.tablet_api, 0, 2);
  number("pen_prediction", &prefs.pen_prediction, 0.0f, 30.0f);
  if (auto it = j.find("pen_pressure_curve"); it != j.end()) {
    prefs.pen_pressure_curve = pressure_curve_from_json(*it);
  }
  for (const auto &[key, flag] : preference_flags()) {
    if (auto it = j.find(key); it != j.end() && it->is_boolean()) {
      prefs.*flag = it->get<bool>();
    }
  }
  number("click_reach", &prefs.click_reach, 0.5f, 3.0f);
  /* Older files: the overlay colours on their own, with their lighter and darker steps. */
  for (const auto &[key, color] : overlay_color_prefs()) {
    if (auto it = j.find(key); it != j.end()) {
      hex_read(*it, &(prefs.*color));
    }
  }
  if (auto it = j.find("theme"); it != j.end() && it->is_object()) {
    OverlayColors overlay = overlay_colors_of(prefs);
    theme_from_json(*it, &prefs.theme, &overlay);
    overlay_colors_set(prefs, overlay);
  }
  text("theme_preset", &prefs.theme_preset);
  text("theme_before_contrast", &prefs.theme_before_contrast);
  if (auto it = j.find("theme_presets"); it != j.end() && it->is_array()) {
    prefs.theme_presets_user.clear();
    for (const json &p : *it) {
      if (!p.is_object() || !p.contains("name") || !p["name"].is_string() || p["name"].get<std::string>().empty()) {
        continue;
      }
      ThemePreset preset;
      preset.name = p["name"].get<std::string>();
      theme_from_json(p, &preset.colors, &preset.overlay);
      prefs.theme_presets_user.push_back(preset);
    }
  }
  text("theme_dark_preset", &prefs.theme_dark_preset);
  text("theme_light_preset", &prefs.theme_light_preset);
  /* Files of version 1 call Grey "Default", as it was then: whoever used it keeps their colours. */
  const auto renamed = [&](const std::string &name) {
    return first_version && name == "Default" ? std::string(THEME_GREY_PRESET) : name;
  };
  prefs.theme_preset = renamed(prefs.theme_preset);
  prefs.theme_before_contrast = renamed(prefs.theme_before_contrast);
  if (prefs.theme_follow_system) {
    prefs.theme_dark_preset = renamed(prefs.theme_dark_preset);
  }
  /* The picked preset's changes are in `theme` already; the others' wait for it to be picked again. */
  if (auto it = j.find("theme_changes"); it != j.end() && it->is_object()) {
    prefs.theme_changes.clear();
    for (const auto &[name, c] : it->items()) {
      /* Version 1 could keep another preset's colours as a preset's changes (the one the pointer was on in the list as
       * it was picked): those change nearly every main colour, and go. */
      if (first_version && c.is_object() &&
          std::ranges::count_if(theme_color_names(), [&](const auto &n) { return c.contains(n.first); }) >= 10)
      {
        continue;
      }
      if (c.is_object() && renamed(name) != prefs.theme_preset) {
        prefs.theme_changes[renamed(name)] = c.dump();
      }
    }
  }
  number("ui_scale", &prefs.ui_scale, 0.5f, 2.0f);
  number("new_fps", &prefs.new_fps, 1.0f, 240.0f);
  number("new_frame_end", &prefs.new_frame_end, 1, 100000);
  number("viewport_quality", &prefs.viewport_quality, 1, 64);
  number("viewport_samples", &prefs.viewport_samples, 1, 16);
  number("zoom_speed", &prefs.zoom_speed, 0.25f, 3.0f);
  number("auto_save_minutes", &prefs.auto_save_minutes, 1, 60);
  text("auto_save_dir", &prefs.auto_save_dir);
  number("save_versions", &prefs.save_versions, 0, 32);
  number("recent_files", &prefs.recent_files, 0, 30);
  number("undo_steps", &prefs.undo_steps, 1, 256);
  text("preferences_section", &prefs.preferences_section);
  if (auto it = j.find("keymap"); it != j.end() && it->is_array()) {
    prefs.keymap_changes = it->empty() ? std::string() : it->dump();
  }
  /* What new keys get (the timeline's Interpolation menu with no keys selected). */
  if (auto it = j.find("new_keys"); it != j.end() && it->is_object()) {
    NewKeySettings &keys = new_key_settings();
    KeySettings &s = keys.settings;
    const json &k = *it;
    if (auto v = k.find("interp"); v != k.end() && v->is_string()) {
      interp_from_identifier(v->get<std::string>(), &s.interp);
      s.interp = s.interp == Interp::Cycle ? KeySettings().interp : s.interp;
    }
    if (auto v = k.find("ease"); v != k.end() && v->is_string()) {
      ease_from_identifier(v->get<std::string>(), &s.ease);
    }
    if (auto v = k.find("type"); v != k.end() && v->is_string()) {
      key_type_from_identifier(v->get<std::string>(), &s.type);
    }
    const auto knumber = [&](const char *name, auto &r_value) {
      if (auto v = k.find(name); v != k.end() && v->is_number()) {
        r_value = v->get<std::decay_t<decltype(r_value)>>();
      }
    };
    knumber("hold", s.hold);
    knumber("interval", s.interval);
    knumber("overshoot", s.overshoot);
    knumber("elastic_amplitude", s.elastic_amplitude);
    knumber("elastic_period", s.elastic_period);
    knumber("noise_amplitude", s.noise_amplitude);
    knumber("noise_frequency", s.noise_frequency);
    knumber("cycle_back", s.cycle_back);
    if (auto v = k.find("bezier"); v != k.end() && v->is_array() && v->size() == 4) {
      for (size_t i = 0; i < 4; i++) {
        if ((*v)[i].is_number()) {
          s.bezier[i] = (*v)[i].get<float>();
        }
      }
      s.bezier = bezier_clamped(s.bezier);
    }
    s.hold = std::max(0, s.hold);
    s.interval = std::clamp(s.interval, 1, 3);
    s.elastic_period = std::max(0.02f, s.elastic_period);
    if (auto v = k.find("copy_previous"); v != k.end() && v->is_boolean()) {
      keys.copy_previous = v->get<bool>();
    }
  }
}

static bool preferences_read()
{
  if (!g_persistent) {
    return false;
  }
  std::ifstream in(preferences_path());
  if (!in) {
    return false;
  }
  const json j = json::parse(in, nullptr, false);
  if (!j.is_object()) {
    /* Kept, as the next save writes over it. */
    in.close();
    std::error_code ec;
    if (fs::file_size(preferences_path(), ec) > 0 && !ec) {
      fs::path kept = preferences_path();
      kept.replace_filename("preferences_damaged.json");
      fs::copy_file(preferences_path(), kept, fs::copy_options::overwrite_existing, ec);
      report(ReportType::Warning, "The saved preferences can't be read: starting with the defaults" +
                                      (ec ? std::string() : ". They are kept in " + path_to_utf8(kept)));
    }
    return false;
  }
  preferences_apply(j);
  return true;
}

void preferences_load()
{
  preferences_read();
  /* With or without a library: the brushes that come with the app are read either way. */
  brushes_reload();
  preferences_changed();
}

static void preferences_write()
{
  g_unsaved = false;
  if (!g_persistent) {
    return;
  }
  static bool failed = false;
  const bool written = file_replace(preferences_path(), preferences_json().dump(2, ' ', false, json::error_handler_t::replace) + "\n");
  if (!written && !failed) {
    report(ReportType::Error, "Couldn't save the preferences to " + path_to_utf8(preferences_path()) +
                                  ": is the disk full? They are as they were saved last");
  }
  failed = !written;
}

void preferences_save()
{
  if (!preferences().auto_save_preferences) {
    g_unsaved = true;
    return;
  }
  preferences_write();
}

void preferences_save_now()
{
  preferences_write();
}

bool preferences_unsaved()
{
  return g_unsaved;
}

/* Everything as the app comes, the asset library and the window's place kept. */
static void preferences_defaults()
{
  Preferences &prefs = preferences();
  const std::string library = prefs.asset_library, section = prefs.preferences_section;
  prefs = Preferences{};
  prefs.asset_library = library;
  prefs.preferences_section = section;
  new_key_settings() = NewKeySettings{};
}

bool preferences_revert()
{
  if (!g_persistent) {
    return false;
  }
  std::ifstream in(preferences_path());
  const json j = in ? json::parse(in, nullptr, false) : json();
  if (!j.is_object()) {
    return false;
  }
  const bool remote = preferences().remote_control;
  preferences_defaults();
  preferences().remote_control = remote;
  preferences_apply(j);
  g_unsaved = false;
  preferences_changed();
  return true;
}

void preferences_factory()
{
  preferences_defaults();
  preferences_write();
  preferences_changed();
}

std::string preferences_to_json()
{
  return preferences_json().dump(2, ' ', false, json::error_handler_t::replace);
}

bool preferences_from_json(const std::string &text)
{
  const json j = json::parse(text, nullptr, false);
  if (!j.is_object()) {
    return false;
  }
  preferences_apply(j);
  preferences_changed();
  return true;
}

bool asset_library_ready()
{
  const std::string &folder = preferences().asset_library;
  std::error_code ec;
  return !folder.empty() && fs::is_regular_file(path_from_utf8(folder) / LIBRARY_FILE, ec);
}

bool asset_library_set(const std::string &folder)
{
  const fs::path root = path_from_utf8(folder);
  std::error_code ec;
  fs::create_directories(root / SHAPES_DIR, ec);
  fs::create_directories(root / "Brushes", ec);
  if (ec) {
    report(ReportType::Error, "Can't create the asset library in " + folder + ": " + ec.message());
    return false;
  }
  if (!fs::is_regular_file(root / LIBRARY_FILE, ec)) {
    if (!file_replace(root / LIBRARY_FILE,
                      json{{"format", "Open Animate asset library"}, {"version", LIBRARY_VERSION}}.dump(2) + "\n"))
    {
      report(ReportType::Error, "Can't write to " + folder);
      return false;
    }
  }
  preferences().asset_library = path_to_utf8(fs::absolute(root, ec).lexically_normal().make_preferred());
  preferences_save();
  brushes_reload();
  report(ReportType::Info, "Asset library: " + preferences().asset_library, false);
  return true;
}

std::string asset_library_shapes_dir()
{
  if (preferences().asset_library.empty()) {
    return "";
  }
  return path_to_utf8(path_from_utf8(preferences().asset_library) / SHAPES_DIR);
}

/* data/brushes: next to the executable in a build (copied there), else in the source tree. */
static fs::path builtin_brushes_root()
{
#ifdef __EMSCRIPTEN__
  /* The iPad's page has no folders: its brushes come from the PC (web/engine_web.cc). */
  return fs::path("/brushes");
#else
  return app_file("brushes", "data/brushes");
#endif
}

std::string builtin_shapes_dir()
{
  return path_to_utf8(builtin_brushes_root() / SHAPES_DIR);
}

std::string builtin_presets_dir()
{
  return path_to_utf8(builtin_brushes_root() / "Brushes");
}

std::string builtin_grains_dir()
{
  return path_to_utf8(builtin_brushes_root() / "Grains");
}

std::string asset_library_grains_dir()
{
  const std::string shapes = asset_library_shapes_dir();
  return shapes.empty() ? std::string() : path_to_utf8(path_from_utf8(shapes).parent_path() / "Grains");
}

int asset_library_version()
{
  if (preferences().asset_library.empty()) {
    return 0;
  }
  std::ifstream in(path_from_utf8(preferences().asset_library) / LIBRARY_FILE, std::ios::binary);
  const std::string text((std::istreambuf_iterator<char>(in)), std::istreambuf_iterator<char>());
  const json j = json::parse(text, nullptr, false);
  return j.is_object() && j.contains("version") && j["version"].is_number() ? j["version"].get<int>() : 0;
}

void asset_library_mark_current()
{
  if (preferences().asset_library.empty()) {
    return;
  }
  file_replace(path_from_utf8(preferences().asset_library) / LIBRARY_FILE,
               json{{"format", "Open Animate asset library"}, {"version", LIBRARY_VERSION}}.dump(2) + "\n");
}

}  // namespace oanim
