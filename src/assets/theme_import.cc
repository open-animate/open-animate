#include "assets/theme_import.hh"

#include <algorithm>
#include <cctype>
#include <cmath>
#include <cstdint>
#include <filesystem>
#include <fstream>
#include <functional>
#include <map>
#include <sstream>
#include <utility>

#include <miniz.h>
#include <nlohmann/json.hpp>

#include "assets/asset_library.hh"
#include "core/log.hh"
#include "ui/color_rules.hh"
#include "ui/ui_colors.hh"

namespace oanim {

namespace fs = std::filesystem;
using json = nlohmann::json;

namespace {

/* Where each of our colours comes from: the first of `keys` the theme sets, a see-through one laid over `over` (one of
 * ours, taken before it). Our 14 colours, then named ones (ui/ui_colors_list.hh), which keep their defaults unset. */
struct Source {
  const char *ours;
  const char *keys[5];
  const char *over;
};
const Source THEME_IMPORT_MAP[] = {
    {"area", {"editor.background"}, nullptr},
    {"text", {"editor.foreground", "foreground"}, "area"},
    {"text_off", {"disabledForeground", "descriptionForeground", "editorLineNumber.foreground"}, "area"},
    {"panel", {"sideBar.background", "panel.background"}, "area"},
    {"bar", {"titleBar.activeBackground", "activityBar.background", "statusBar.background"}, "area"},
    {"gap", {"editorGroup.border", "sideBar.border", "panel.border", "contrastBorder"}, "area"},
    {"popup", {"menu.background", "editorWidget.background", "dropdown.background", "quickInput.background"}, "panel"},
    {"button", {"button.secondaryBackground", "dropdown.background", "input.background"}, "panel"},
    {"typed", {"input.background"}, "panel"},
    {"selected", {"list.activeSelectionBackground", "button.background", "focusBorder"}, "panel"},
    {"accent", {"textLink.foreground"}, "area"},
    {"layer_vector", {"terminal.ansiGreen"}, "area"},
    {"layer_raster", {"terminal.ansiRed"}, "area"},
    {"layer_bone", {"terminal.ansiMagenta"}, "area"},
    {"contrast_border", {"contrastBorder"}, "area"},
    {"text.picked", {"list.activeSelectionForeground"}, "selected"},
    {"text.on_accent", {"button.foreground"}, "selected"},
    {"icon", {"icon.foreground"}, "area"},
    /* Each place's accent where the theme gives it, and the meanings and focus it has. */
    {"accent.lists.fill", {"list.activeSelectionBackground"}, "panel"},
    {"accent.lists.on", {"list.activeSelectionForeground"}, "accent.lists.fill"},
    {"accent.buttons.fill", {"button.background"}, "panel"},
    {"accent.buttons.on", {"button.foreground"}, "accent.buttons.fill"},
    {"accent.tabs.fill", {"tab.activeBackground"}, "panel"},
    {"meaning.warning", {"editorWarning.foreground", "list.warningForeground"}, "area"},
    {"meaning.error", {"editorError.foreground", "errorForeground"}, "area"},
    {"meaning.info", {"editorInfo.foreground"}, "area"},
    {"focus", {"focusBorder"}, "area"},
};

const std::map<std::string, uint32_t ThemeColors::*> &theme_fields()
{
  static const std::map<std::string, uint32_t ThemeColors::*> fields = {
      {"text", &ThemeColors::text},       {"text_off", &ThemeColors::text_off},
      {"area", &ThemeColors::area},       {"panel", &ThemeColors::panel},
      {"bar", &ThemeColors::bar},         {"gap", &ThemeColors::gap},
      {"popup", &ThemeColors::popup},     {"button", &ThemeColors::button},
      {"typed", &ThemeColors::typed},     {"selected", &ThemeColors::selected},
      {"accent", &ThemeColors::accent},   {"layer_vector", &ThemeColors::layer_vector},
      {"layer_raster", &ThemeColors::layer_raster}, {"layer_bone", &ThemeColors::layer_bone}};
  return fields;
}

/* `a` toward `b` by `t`, each channel. */
uint32_t mix(uint32_t a, uint32_t b, float t)
{
  uint32_t out = 0;
  for (int s = 16; s >= 0; s -= 8) {
    const float v = float((a >> s) & 0xff) * (1.0f - t) + float((b >> s) & 0xff) * t;
    out |= uint32_t(std::clamp(std::lround(v), 0l, 255l)) << s;
  }
  return out;
}

/* "#RGB", "#RGBA", "#RRGGBB" or "#RRGGBBAA": its colour and its opacity, 0-1. */
bool colour_read(const json &v, uint32_t *rgb, float *alpha)
{
  if (!v.is_string()) {
    return false;
  }
  std::string s = v.get<std::string>();
  if (s.empty() || s[0] != '#') {
    return false;
  }
  s.erase(0, 1);
  if (!std::all_of(s.begin(), s.end(), [](char c) { return std::isxdigit(static_cast<unsigned char>(c)) != 0; })) {
    return false;
  }
  if (s.size() == 3 || s.size() == 4) {
    std::string wide;
    for (const char c : s) {
      wide += c;
      wide += c;
    }
    s = wide;
  }
  if (s.size() != 6 && s.size() != 8) {
    return false;
  }
  *rgb = uint32_t(std::stoul(s.substr(0, 6), nullptr, 16));
  *alpha = s.size() == 8 ? float(std::stoul(s.substr(6, 2), nullptr, 16)) / 255.0f : 1.0f;
  return true;
}

float luminance(uint32_t rgb)
{
  return (float((rgb >> 16) & 0xff) * 0.3f + float((rgb >> 8) & 0xff) * 0.59f + float(rgb & 0xff) * 0.11f) / 255.0f;
}

std::string lower(std::string s)
{
  std::transform(s.begin(), s.end(), s.begin(), [](unsigned char c) { return char(std::tolower(c)); });
  return s;
}

/* Paths as '/' strings, worked out without the disk ("a/b/../c.json" is "a/c.json"): a zip's entries and files alike. */
std::string path_normal(const std::string &path)
{
  return reinterpret_cast<const char *>(
      fs::path(reinterpret_cast<const char8_t *>(path.c_str())).lexically_normal().generic_u8string().c_str());
}

std::string path_join(const std::string &dir, const std::string &rel)
{
  return path_normal(dir.empty() ? rel : dir + "/" + rel);
}

std::string path_dir(const std::string &path)
{
  const size_t slash = path.find_last_of('/');
  return slash == std::string::npos ? std::string() : path.substr(0, slash);
}

std::string path_stem(const std::string &path)
{
  return reinterpret_cast<const char *>(
      fs::path(reinterpret_cast<const char8_t *>(path.c_str())).stem().u8string().c_str());
}

/* A file's text by path: from the disk, or from inside a zip. */
using Reader = std::function<bool(const std::string &path, std::string *text)>;

bool disk_read(const std::string &path, std::string *text)
{
  std::ifstream in(fs::path(reinterpret_cast<const char8_t *>(path.c_str())), std::ios::binary);
  if (!in) {
    return false;
  }
  std::stringstream s;
  s << in.rdbuf();
  *text = s.str();
  return true;
}

/* What a theme file says, its includes' under it. */
struct ThemeJson {
  json colors = json::object();
  std::string type;
  std::string name;
};

bool theme_json_read(const Reader &read, const std::string &path, std::vector<std::string> &chain, ThemeJson *out,
                     std::string *error)
{
  if (chain.size() >= 9) {
    *error = "its includes go more than 8 deep";
    return false;
  }
  const std::string key = lower(path);
  if (std::find(chain.begin(), chain.end(), key) != chain.end()) {
    *error = "its includes loop back to " + path;
    return false;
  }
  std::string text;
  if (!read(path, &text)) {
    *error = "can't read " + path;
    return false;
  }
  const json j = json::parse(json_relaxed(text), nullptr, false);
  if (!j.is_object()) {
    *error = path + " isn't a theme (not JSON)";
    return false;
  }
  chain.push_back(key);
  if (auto it = j.find("include"); it != j.end() && it->is_string()) {
    if (!theme_json_read(read, path_join(path_dir(path), it->get<std::string>()), chain, out, error)) {
      return false;
    }
  }
  chain.pop_back();
  /* The file's own colours win over those it includes. */
  if (auto it = j.find("colors"); it != j.end() && it->is_object()) {
    for (const auto &[k, v] : it->items()) {
      out->colors[k] = v;
    }
  }
  if (auto it = j.find("type"); it != j.end() && it->is_string()) {
    out->type = it->get<std::string>();
  }
  if (auto it = j.find("name"); it != j.end() && it->is_string()) {
    out->name = it->get<std::string>();
  }
  return true;
}

/* Our kind from a package's "uiTheme" or a theme's "type"; -1 when neither says. */
int kind_named(const std::string &word)
{
  const std::string w = lower(word);
  if (w == "vs" || w == "light") {
    return THEME_LIGHT;
  }
  if (w == "vs-dark" || w == "dark") {
    return THEME_DARK;
  }
  if (w == "hc-black" || w == "hc" || w == "hcdark" || w == "hc-dark") {
    return THEME_HC_DARK;
  }
  if (w == "hc-light" || w == "hclight") {
    return THEME_HC_LIGHT;
  }
  return -1;
}

/* The preset a theme makes: its colours mapped, the rest worked out on Default or Light. */
ThemeImported theme_made(const ThemeJson &t, const std::string &ui_theme, const std::string &name)
{
  uint32_t area = 0;
  float area_alpha = 0.0f;
  int kind = kind_named(ui_theme);
  if (kind < 0) {
    kind = kind_named(t.type);
  }
  if (kind < 0) {
    kind = t.colors.contains("editor.background") && colour_read(t.colors["editor.background"], &area, &area_alpha) &&
                   luminance(area) > 0.5f
               ? THEME_LIGHT
               : THEME_DARK;
  }
  const bool light = theme_kind_light(kind);
  const ThemePreset &base = theme_plain(light);

  ThemeImported out;
  out.preset.name = name;
  out.preset.overlay = base.overlay;
  ThemeColors &c = out.preset.colors;
  c = base.colors;
  c.kind = kind;
  c.named.clear();
  std::map<std::string, uint32_t> got;
  const auto &fields = theme_fields();
  const auto value = [&](const char *ours) -> uint32_t {
    if (const auto f = fields.find(ours); f != fields.end()) {
      return c.*(f->second);
    }
    const auto g = got.find(ours);
    return g == got.end() ? c.area : g->second;
  };
  /* Worked out from what came before when the theme doesn't set it. */
  const auto fallback = [&](const std::string &ours) {
    const uint32_t black = 0x000000, white = 0xFFFFFF;
    if (ours == "text_off") {
      c.text_off = mix(c.text, c.area, 0.45f);
    }
    else if (ours == "panel") {
      c.panel = mix(c.area, c.text, 0.05f);
    }
    else if (ours == "bar") {
      c.bar = mix(c.area, black, light ? 0.12f : 0.25f);
    }
    else if (ours == "gap") {
      c.gap = mix(c.area, black, light ? 0.3f : 0.4f);
    }
    else if (ours == "popup") {
      c.popup = c.panel;
    }
    else if (ours == "button") {
      c.button = mix(c.panel, c.text, 0.15f);
    }
    else if (ours == "typed") {
      c.typed = light ? mix(c.area, white, 0.6f) : mix(c.area, black, 0.3f);
    }
  };
  for (const Source &s : THEME_IMPORT_MAP) {
    out.total++;
    bool found = false;
    for (const char *key : s.keys) {
      if (key == nullptr) {
        break;
      }
      uint32_t rgb = 0;
      float alpha = 1.0f;
      const auto it = t.colors.find(key);
      if (it == t.colors.end() || !colour_read(*it, &rgb, &alpha)) {
        continue;
      }
      /* A see-through colour as it shows, over what it sits on. */
      if (alpha < 1.0f) {
        rgb = mix(s.over ? value(s.over) : (light ? 0xFFFFFFu : 0x000000u), rgb, alpha);
      }
      if (const auto f = fields.find(s.ours); f != fields.end()) {
        c.*(f->second) = rgb;
      }
      else {
        got[s.ours] = rgb;
      }
      found = true;
      break;
    }
    if (found) {
      out.matched++;
    }
    else if (fields.count(s.ours)) {
      fallback(s.ours);
    }
  }
  for (const auto &[n, rgb] : got) {
    c.named[n] = color_hex({rgb, 255});
  }
  return out;
}

/* The themes a package lists (contributes.themes), each from its own path under `dir`. */
bool package_themes(const Reader &read, const json &package, const std::string &dir, ThemeImport *out)
{
  const json *themes = nullptr;
  if (auto c = package.find("contributes"); c != package.end() && c->is_object()) {
    if (auto t = c->find("themes"); t != c->end() && t->is_array()) {
      themes = &*t;
    }
  }
  if (!themes || themes->empty()) {
    out->error = "it lists no colour themes";
    return false;
  }
  std::string last_error;
  for (const json &entry : *themes) {
    if (!entry.is_object() || !entry.contains("path") || !entry["path"].is_string()) {
      continue;
    }
    const std::string path = path_join(dir, entry["path"].get<std::string>());
    ThemeJson t;
    std::vector<std::string> chain;
    if (!theme_json_read(read, path, chain, &t, &last_error)) {
      continue;
    }
    /* (Of another kind than text: as if left out.) */
    const auto words = [&](const char *key) {
      const auto it = entry.find(key);
      return it != entry.end() && it->is_string() ? it->get<std::string>() : std::string();
    };
    std::string name = words("label");
    if (name.empty() || name[0] == '%') {
      name = t.name.empty() ? path_stem(path) : t.name;
    }
    ThemeImported made = theme_made(t, words("uiTheme"), name);
    if (made.matched > 0) {
      out->themes.push_back(std::move(made));
    }
    else {
      last_error = name + " sets none of the interface's colours";
    }
  }
  if (out->themes.empty()) {
    out->error = last_error.empty() ? "it lists no colour themes" : last_error;
    return false;
  }
  return true;
}

}  // namespace

std::string json_relaxed(const std::string &text)
{
  const size_t n = text.size();
  size_t i = text.compare(0, 3, "\xEF\xBB\xBF") == 0 ? 3 : 0;
  /* Past whitespace and comments from `at`. */
  const auto skip = [&](size_t at) {
    while (at < n) {
      if (std::isspace(static_cast<unsigned char>(text[at]))) {
        at++;
      }
      else if (text.compare(at, 2, "//") == 0) {
        at = text.find('\n', at);
        at = at == std::string::npos ? n : at + 1;
      }
      else if (text.compare(at, 2, "/*") == 0) {
        at = text.find("*/", at + 2);
        at = at == std::string::npos ? n : at + 2;
      }
      else {
        break;
      }
    }
    return at;
  };
  std::string out;
  out.reserve(n);
  while (i < n) {
    const char c = text[i];
    if (c == '"') {
      const size_t start = i++;
      while (i < n && text[i] != '"') {
        i += text[i] == '\\' ? 2 : 1;
      }
      i = std::min(i + 1, n);
      out.append(text, start, i - start);
    }
    else if (text.compare(i, 2, "//") == 0 || text.compare(i, 2, "/*") == 0) {
      i = skip(i);
      out += ' ';
    }
    else if (c == ',') {
      const size_t next = skip(i + 1);
      if (next >= n || (text[next] != '}' && text[next] != ']')) {
        out += c;
      }
      i++;
    }
    else {
      out += c;
      i++;
    }
  }
  return out;
}

/* --- New Theme from colours. */

ThemePreset theme_from_colours(const std::string &name, uint32_t base, uint32_t accent, float contrast)
{
  const float k = std::clamp(contrast, 0.0f, 100.0f) / 100.0f;
  /* Light by how light the base is, as text on it would read best. */
  const bool light = color_contrast(base, 0x000000) > color_contrast(base, 0xFFFFFF);
  ThemePreset p = theme_plain(light);
  p.name = name;
  p.builtin = false;
  ThemeColors &c = p.colors;
  c.named.clear();
  c.kind = light ? THEME_LIGHT : THEME_DARK;
  /* The surfaces a step lighter or darker than the base in OKLab, its hue kept, further apart with more contrast. */
  const float spread = 0.6f + 0.8f * k;
  const auto step = [&](float by) { return color_lightness({base, 255}, by * spread).rgb; };
  c.area = base;
  if (light) {
    c.panel = step(-0.04f);
    c.bar = step(-0.07f);
    c.gap = step(-0.20f);
    c.popup = step(0.04f);
    c.button = step(0.05f);
    c.typed = step(0.08f);
  }
  else {
    c.panel = step(0.05f);
    c.bar = step(-0.08f);
    c.gap = step(-0.12f);
    c.popup = step(-0.11f);
    c.button = step(0.13f);
    c.typed = step(-0.08f);
  }
  /* Text: the base's tint, near white or black, readable on every surface it is drawn on (7:1 up to 15:1 on the
   * area by Contrast, at least 4.5:1 on buttons). */
  const RuleColor tint = color_saturation({base, 255}, 0.3f);
  const float want = light ? 0.22f - 0.14f * k : 0.86f + 0.12f * k;
  RuleColor text = color_lightness(tint, want - color_share_oklab(0x000000, 0xFFFFFF, tint.rgb));
  text = color_readable(text, c.area, 7.0f + 8.0f * k);
  text = color_readable(text, c.button, 4.5f);
  text = color_readable(text, c.panel, 4.5f);
  c.text = text.rgb;
  c.selected = accent;
  /* Then on until every surface's text and quiet text reads (quiet text sits part way back toward its surface). */
  for (int i = 0; i < 120; i++) {
    bool short_of = false;
    std::string short_on;
    for (const UiReadablePair &pair : ui_readable_pairs()) {
      const std::string n = ui_color_name(pair.fore);
      if (n.size() < 5 || (n.substr(n.size() - 5) != ".text" && n.substr(n.size() - 6) != ".quiet") ||
          n.rfind("meaning.", 0) == 0)
      {
        continue;
      }
      RuleColor fore, back;
      if (ui_color_rule_eval("{" + n + "}", c, &fore) && ui_color_rule_eval(pair.back, c, &back) &&
          color_contrast(fore.rgb, back.rgb) < pair.ratio)
      {
        short_of = true;
        short_on = pair.back;
        break;
      }
    }
    if (!short_of) {
      break;
    }
    const uint32_t was = c.text;
    c.text = color_lightness({c.text, 255}, light ? -0.01f : 0.01f).rgb;
    if (c.text != was) {
      continue;
    }
    /* Text as far as it goes: the surface it is short on brought back toward the area. */
    uint32_t *surface = short_on == "{main.button}" ? &c.button
                        : short_on == "{main.panel}" ? &c.panel
                        : short_on == "{main.popup}" ? &c.popup
                        : short_on == "{main.bar}"   ? &c.bar
                        : short_on == "{main.field}" ? &c.typed
                                                     : nullptr;
    if (surface == nullptr) {
      break;
    }
    const uint32_t before = *surface;
    *surface = color_mix_oklab({*surface, 255}, {c.area, 255}, 0.1f).rgb;
    if (*surface == before) {
      break;
    }
  }
  c.text_off = color_mix_oklab({c.area, 255}, {c.text, 255}, 0.55f + 0.1f * k).rgb;
  return p;
}

bool theme_from_colours_add(const ThemePreset &preset)
{
  Preferences &prefs = preferences();
  ThemePreset made = preset;
  if (const ThemePreset *same = theme_preset_find(made.name); same && same->builtin) {
    made.name += " (new)";
  }
  /* Made again under its name: its colours replaced, not kept as changes to the old one. */
  if (made.name == prefs.theme_preset) {
    prefs.theme_preset.clear();
  }
  std::erase_if(prefs.theme_presets_user, [&made](const ThemePreset &p) { return p.name == made.name; });
  prefs.theme_changes.erase(made.name);
  prefs.theme_presets_user.push_back(made);
  theme_preset_switch(made.name);
  preferences_save();
  report(ReportType::Info, "Made the theme \"" + made.name + "\"");
  return true;
}

/* --- Design tokens (the W3C Design Tokens format): each colour a token, `{"$type": "color", "$value": "#RRGGBB"}`,
 * the main colours in group "main", every named colour in the group of its name's first part ("panel.icon.off" is
 * panel's "icon-off"; names of one part in "ui"), its rule kept in `$extensions` for a round trip. */

namespace {

constexpr const char *TOKENS_RULE = "org.openanimate.rule";
constexpr const char *TOKENS_THEME = "org.openanimate.theme";

void tokens_place(const std::string &name, std::string *r_group, std::string *r_token)
{
  const size_t dot = name.find('.');
  *r_group = dot == std::string::npos ? "ui" : name.substr(0, dot);
  *r_token = dot == std::string::npos ? name : name.substr(dot + 1);
  std::replace(r_token->begin(), r_token->end(), '.', '-');
}

std::string tokens_name(const std::string &group, std::string token)
{
  std::replace(token.begin(), token.end(), '-', '.');
  return group == "ui" ? token : group + "." + token;
}

}  // namespace

std::string theme_tokens_text(const ThemeColors &theme, const std::string &name)
{
  json out = json::object();
  out["$description"] = "The Open Animate theme \"" + name + "\" as design tokens";
  out["$extensions"][TOKENS_THEME] = {{"kind", THEME_KIND_KEYS[std::clamp(theme.kind, 0, 3)]}};
  ThemeColors t = theme;
  json &main = out["main"];
  for (int m = 0; m < UI_MAIN_COUNT; m++) {
    const std::string key = std::string(ui_main_name(m)).substr(5);
    main[key] = {{"$type", "color"},
                 {"$value", color_hex({ui_main_ref(t, m), 255})},
                 {"$description", ui_main_label(m)}};
  }
  for (int i = 0; i < UI_COLOR_COUNT; i++) {
    const UiColor c = UiColor(i);
    std::string group, token;
    tokens_place(ui_color_name(c), &group, &token);
    RuleColor value;
    ui_color_rule_eval("{" + std::string(ui_color_name(c)) + "}", theme, &value);
    json tok = {{"$type", "color"}, {"$value", color_hex(value)}, {"$description", ui_color_description(c)}};
    tok["$extensions"][TOKENS_RULE] = ui_color_rule(c, theme);
    out[group][token] = std::move(tok);
  }
  return out.dump(2);
}

bool theme_tokens_is(const std::string &text)
{
  const json j = json::parse(json_relaxed(text), nullptr, false);
  if (!j.is_object()) {
    return false;
  }
  for (const auto &[key, group] : j.items()) {
    if (!group.is_object() || key.empty() || key[0] == '$') {
      continue;
    }
    for (const auto &[k, tok] : group.items()) {
      if (tok.is_object() && tok.contains("$value")) {
        return true;
      }
    }
  }
  return false;
}

ThemeImport theme_tokens_read(const std::string &text, const std::string &name)
{
  ThemeImport out;
  const json j = json::parse(json_relaxed(text), nullptr, false);
  if (!j.is_object()) {
    out.error = "it isn't JSON";
    return out;
  }
  const auto value_of = [](const json &tok, uint32_t *rgb, float *alpha) {
    return tok.is_object() && tok.contains("$value") && colour_read(tok["$value"], rgb, alpha);
  };
  ThemeImported made;
  made.preset.name = name;
  /* Light or dark: as the file says, else by its area. */
  int kind = -1;
  if (j.contains("$extensions") && j["$extensions"].contains(TOKENS_THEME)) {
    const json &e = j["$extensions"][TOKENS_THEME];
    if (e.contains("kind") && e["kind"].is_string()) {
      for (int i = 0; i < 4; i++) {
        if (e["kind"].get<std::string>() == THEME_KIND_KEYS[i]) {
          kind = i;
        }
      }
    }
  }
  uint32_t area = 0;
  float alpha = 1.0f;
  if (kind < 0) {
    kind = j.contains("main") && j["main"].contains("area") && value_of(j["main"]["area"], &area, &alpha) &&
                   luminance(area) > 0.5f
               ? THEME_LIGHT
               : THEME_DARK;
  }
  const ThemePreset &base = theme_plain(theme_kind_light(kind));
  made.preset.overlay = base.overlay;
  ThemeColors &c = made.preset.colors;
  c = base.colors;
  c.kind = kind;
  c.named.clear();
  if (j.contains("main") && j["main"].is_object()) {
    for (int m = 0; m < UI_MAIN_COUNT; m++) {
      const std::string key = std::string(ui_main_name(m)).substr(5);
      uint32_t rgb = 0;
      made.total++;
      if (j["main"].contains(key) && value_of(j["main"][key], &rgb, &alpha)) {
        ui_main_ref(c, m) = rgb;
        made.matched++;
      }
    }
  }
  /* Named colours: the rule kept with it, an alias ("{panel.text}") as a rule following that one, else its value;
   * each only where it differs from what the main colours give anyway, so the theme keeps following them. */
  std::map<std::string, std::string> wanted;
  for (const auto &[group, toks] : j.items()) {
    if (group == "main" || group.empty() || group[0] == '$' || !toks.is_object()) {
      continue;
    }
    for (const auto &[token, tok] : toks.items()) {
      if (!tok.is_object() || !tok.contains("$value")) {
        continue;
      }
      UiColor color;
      if (!ui_color_find(tokens_name(group, token), &color)) {
        continue;
      }
      made.total++;
      std::string rule;
      if (tok.contains("$extensions") && tok["$extensions"].contains(TOKENS_RULE) &&
          tok["$extensions"][TOKENS_RULE].is_string() &&
          ui_color_rule_check(tok["$extensions"][TOKENS_RULE].get<std::string>()))
      {
        rule = tok["$extensions"][TOKENS_RULE].get<std::string>();
      }
      else if (tok["$value"].is_string() && tok["$value"].get<std::string>().rfind("{", 0) == 0) {
        std::string path = tok["$value"].get<std::string>();
        path = path.substr(1, path.size() - 2);
        const size_t dot = path.find('.');
        UiColor to = UiColor(0);
        if (dot != std::string::npos && path.substr(0, dot) == "main") {
          rule = "{" + path + "}";
        }
        else if (dot != std::string::npos && ui_color_find(tokens_name(path.substr(0, dot), path.substr(dot + 1)), &to)) {
          rule = "{" + std::string(ui_color_name(to)) + "}";
        }
      }
      else if (uint32_t rgb = 0; colour_read(tok["$value"], &rgb, &alpha)) {
        rule = color_hex({rgb, int(std::lround(alpha * 255.0f))});
      }
      if (rule.empty()) {
        continue;
      }
      made.matched++;
      wanted[ui_color_name(color)] = rule;
    }
  }
  for (const auto &[n, rule] : wanted) {
    UiColor color;
    ui_color_find(n, &color);
    ColorRule parsed;
    if (!color_rule_parse(rule, &parsed)) {
      continue;
    }
    const std::string normal = color_rule_text(parsed);
    if (normal == ui_color_rule(color, c)) {
      continue;
    }
    /* a plain value the same as what it gives already: left following */
    RuleColor now;
    if (parsed.kind == ColorRule::Fixed && ui_color_rule_eval("{" + n + "}", c, &now) && color_hex(now) == normal) {
      continue;
    }
    c.named[n] = normal;
  }
  if (made.matched == 0) {
    out.error = "it has none of the interface's colours";
    return out;
  }
  out.themes.push_back(std::move(made));
  return out;
}

ThemeImport theme_import_file(const std::string &path)
{
  ThemeImport out;
  const std::string file = path_normal(path);
  const std::string ext = lower(reinterpret_cast<const char *>(
      fs::path(reinterpret_cast<const char8_t *>(path.c_str())).extension().u8string().c_str()));
  if (ext == ".vsix") {
    std::string bytes;
    if (!disk_read(path, &bytes)) {
      out.error = "can't read " + path;
      return out;
    }
    mz_zip_archive zip{};
    if (!mz_zip_reader_init_mem(&zip, bytes.data(), bytes.size(), 0)) {
      out.error = "it isn't a zip";
      return out;
    }
    const Reader read = [&zip](const std::string &entry, std::string *text) {
      size_t size = 0;
      void *data = mz_zip_reader_extract_file_to_heap(&zip, entry.c_str(), &size, 0);
      if (!data) {
        return false;
      }
      text->assign(static_cast<const char *>(data), size);
      mz_free(data);
      return true;
    };
    std::string text;
    const json package = read("extension/package.json", &text) ? json::parse(json_relaxed(text), nullptr, false)
                                                                : json();
    if (!package.is_object()) {
      out.error = "it has no extension/package.json";
    }
    else {
      package_themes(read, package, "extension", &out);
    }
    mz_zip_reader_end(&zip);
    return out;
  }
  std::string text;
  if (!disk_read(path, &text)) {
    out.error = "can't read " + path;
    return out;
  }
  const json j = json::parse(json_relaxed(text), nullptr, false);
  if (!j.is_object()) {
    out.error = "it isn't JSON";
    return out;
  }
  /* Design tokens (a .tokens.json or .json whose groups hold tokens with "$value"). */
  if (theme_tokens_is(text)) {
    std::string stem = path_stem(path);
    if (stem.size() > 7 && stem.substr(stem.size() - 7) == ".tokens") {
      stem.resize(stem.size() - 7);
    }
    return theme_tokens_read(text, stem);
  }
  /* A package's own list of themes, from a folder unpacked. */
  if (j.contains("contributes")) {
    package_themes(disk_read, j, path_dir(file), &out);
    return out;
  }
  ThemeJson t;
  std::vector<std::string> chain;
  if (!theme_json_read(disk_read, file, chain, &t, &out.error)) {
    return out;
  }
  ThemeImported made = theme_made(t, "", t.name.empty() ? path_stem(path) : t.name);
  if (made.matched == 0) {
    out.error = "it sets none of the interface's colours";
    return out;
  }
  out.themes.push_back(std::move(made));
  return out;
}

bool theme_import_add(const ThemeImport &read, const std::string &path)
{
  if (read.themes.empty()) {
    report(ReportType::Error, "Can't import " + path + ": " + read.error);
    return false;
  }
  Preferences &prefs = preferences();
  std::vector<std::string> names;
  /* Importing again the preset picked: its colours replaced, not kept as changes to the new one. */
  for (const ThemeImported &t : read.themes) {
    if (t.preset.name == prefs.theme_preset || t.preset.name + " (imported)" == prefs.theme_preset) {
      prefs.theme_preset.clear();
    }
  }
  for (ThemeImported t : read.themes) {
    if (const ThemePreset *same = theme_preset_find(t.preset.name); same && same->builtin) {
      t.preset.name += " (imported)";
    }
    std::erase_if(prefs.theme_presets_user, [&](const ThemePreset &p) { return p.name == t.preset.name; });
    prefs.theme_changes.erase(t.preset.name);
    prefs.theme_presets_user.push_back(t.preset);
    names.push_back(t.preset.name);
  }
  theme_preset_switch(names.front());
  preferences_save();
  if (read.themes.size() == 1) {
    const ThemeImported &t = read.themes.front();
    report(ReportType::Info, "Imported the theme \"" + names.front() + "\" (" +
                                 THEME_KIND_NAMES[std::clamp(t.preset.colors.kind, 0, 3)] + "): " +
                                 std::to_string(t.matched) + " of " + std::to_string(t.total) +
                                 " colours taken from it, the rest worked out");
  }
  else {
    std::string list;
    for (const std::string &n : names) {
      list += (list.empty() ? "" : ", ") + n;
    }
    report(ReportType::Info, "Imported " + std::to_string(names.size()) + " themes: " + list);
  }
  return true;
}

}  // namespace oanim
