#include "ui/ui_colors.hh"

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <iterator>
#include <map>

#include "imgui.h"

#include "ui/colour_sample.hh"
#include "ui/theme_colors.hh"

namespace oanim {

namespace {

/* The theme's main colours as rules name them ({main.text}), in UI_MAIN order, and what Preferences calls them. */
const char *const MAIN_NAMES[UI_MAIN_COUNT] = {"main.text",   "main.greyed", "main.area",   "main.panel", "main.bar",
                                               "main.gap",    "main.popup",  "main.button", "main.field", "main.accent",
                                               "main.vector", "main.raster", "main.bone",   "main.layer"};
const char *const MAIN_LABELS[UI_MAIN_COUNT] = {"Text", "Greyed", "Area", "Panel", "Title and Menu Bar",
                                                "Gap Between Areas", "Menu and Popup", "Button", "Text Field",
                                                "Accent Color", "Vector", "Raster", "Bone Group",
                                                "Universal Layer Color"};

struct Entry {
  const char *name;
  const char *description;
  const char *dark, *light;
};

const Entry ENTRIES[] = {
#define UI_COLOR(id, name, description, dark, light) {name, description, dark, light},
#include "ui/ui_colors_list.hh"
#undef UI_COLOR
};
static_assert(std::size(ENTRIES) == size_t(UI_COLOR_COUNT));

/* Names a colour had before (old theme files and scripts still use them). */
struct Alias {
  const char *was, *now;
};
const Alias ALIASES[] = {
#define UI_COLOR_ALIAS(was, now) {was, now},
#include "ui/ui_colors_aliases.hh"
#undef UI_COLOR_ALIAS
    {nullptr, nullptr}};

struct Defaults {
  ColorRule dark, light;
};

const std::vector<Defaults> &defaults()
{
  static const std::vector<Defaults> parsed = [] {
    std::vector<Defaults> out(UI_COLOR_COUNT);
    for (int i = 0; i < UI_COLOR_COUNT; i++) {
      std::string error;
      if (!color_rule_parse(ENTRIES[i].dark, &out[size_t(i)].dark, &error) ||
          !color_rule_parse(ENTRIES[i].light, &out[size_t(i)].light, &error))
      {
        std::fprintf(stderr, "ui_colors: %s's default: %s\n", ENTRIES[i].name, error.c_str());
      }
    }
    return out;
  }();
  return parsed;
}

/* Colour-blind friendly bases (ThemeColors::colour_blind), after Okabe and Ito's palette: Error and Good, Info and
 * Guide, and the weights' Hot, Mid and Cold told apart by lightness as well as hue. */
struct ColourBlind {
  UiColor color;
  const char *rule;
};
const ColourBlind COLOUR_BLIND[] = {
    {UiColor::MeaningHighlight, "#E69F00"}, {UiColor::MeaningWarning, "#F0E442"}, {UiColor::MeaningError, "#D55E00"},
    {UiColor::MeaningInfo, "#0072B2"},      {UiColor::MeaningGood, "#56B4E9"},    {UiColor::MeaningGuide, "#CC79A7"},
    {UiColor::WeightHot, "#FDE725"},        {UiColor::WeightMid, "#21918C"},      {UiColor::WeightCold, "#440154"},
};

const ColorRule *colour_blind_default(int i)
{
  static const std::vector<std::pair<int, ColorRule>> parsed = [] {
    std::vector<std::pair<int, ColorRule>> out;
    for (const ColourBlind &c : COLOUR_BLIND) {
      ColorRule rule;
      color_rule_parse(c.rule, &rule);
      out.emplace_back(int(c.color), rule);
    }
    return out;
  }();
  for (const auto &[at, rule] : parsed) {
    if (at == i) {
      return &rule;
    }
  }
  return nullptr;
}

int main_index(const std::string &name)
{
  for (int i = 0; i < UI_MAIN_COUNT; i++) {
    if (name == MAIN_NAMES[i]) {
      return i;
    }
  }
  return -1;
}

int color_index(const std::string &name)
{
  static const std::map<std::string, int> index = [] {
    std::map<std::string, int> m;
    for (int i = 0; i < UI_COLOR_COUNT; i++) {
      m[ENTRIES[i].name] = i;
    }
    for (const Alias *a = ALIASES; a->was; a++) {
      if (const auto it = m.find(a->now); it != m.end()) {
        m.emplace(a->was, it->second);
      }
    }
    return m;
  }();
  const auto it = index.find(name);
  return it == index.end() ? -1 : it->second;
}

/* `s` against a pattern where * stands for any run of characters. */
bool glob_match(const char *p, const char *s)
{
  if (*p == '\0') {
    return *s == '\0';
  }
  if (*p == '*') {
    for (const char *t = s;; t++) {
      if (glob_match(p + 1, t)) {
        return true;
      }
      if (*t == '\0') {
        return false;
      }
    }
  }
  return *s != '\0' && *p == *s && glob_match(p + 1, s + 1);
}

/* Works out a theme's named colours: each colour's rule is its own change (by name or an old name), else the most
 * specific wildcard change that fits its name (the one with the most letters besides *), else its default. Changes
 * that lead round in a loop are left out (the defaults never do). */
struct Resolver {
  const ThemeColors &theme;
  bool light;
  std::vector<ColorRule> own;
  std::vector<bool> has_own;
  std::vector<int> state;
  std::vector<RuleColor> value;

  explicit Resolver(const ThemeColors &t, int skip_own = -1)
      : theme(t), light(theme_kind_light(t.kind)), own(UI_COLOR_COUNT), has_own(UI_COLOR_COUNT, false),
        state(UI_COLOR_COUNT, 0), value(UI_COLOR_COUNT)
  {
    std::vector<int> wildcard_score(UI_COLOR_COUNT, -1);
    std::vector<bool> exact(UI_COLOR_COUNT, false);
    for (const auto &[key, text] : theme.named) {
      ColorRule rule;
      if (!color_rule_parse(text, &rule)) {
        continue;
      }
      if (key.find('*') == std::string::npos) {
        const int i = color_index(key);
        /* The name itself wins over an old name for it. */
        if (i >= 0 && (!exact[size_t(i)] || key == ENTRIES[i].name)) {
          own[size_t(i)] = std::move(rule);
          has_own[size_t(i)] = true;
          exact[size_t(i)] = true;
        }
        continue;
      }
      const int score = int(std::count_if(key.begin(), key.end(), [](char c) { return c != '*'; }));
      for (int i = 0; i < UI_COLOR_COUNT; i++) {
        if (!exact[size_t(i)] && score > wildcard_score[size_t(i)] && glob_match(key.c_str(), ENTRIES[i].name)) {
          own[size_t(i)] = rule;
          has_own[size_t(i)] = true;
          wildcard_score[size_t(i)] = score;
        }
      }
    }
    if (skip_own >= 0) {
      has_own[size_t(skip_own)] = false;
    }
    loops_drop();
  }

  const ColorRule &rule(int i) const
  {
    if (has_own[size_t(i)]) {
      return own[size_t(i)];
    }
    if (theme.colour_blind) {
      if (const ColorRule *r = colour_blind_default(i)) {
        return *r;
      }
    }
    return light ? defaults()[size_t(i)].light : defaults()[size_t(i)].dark;
  }

  void refs(int i, std::vector<int> *r_to) const
  {
    std::vector<std::string> names;
    color_rule_refs(rule(i), &names);
    for (const std::string &n : names) {
      if (const int j = color_index(n); j >= 0) {
        r_to->push_back(j);
      }
    }
  }

  /* The walk from `i` (marked 1 while on it): true when it comes back onto itself. */
  bool loop_found(int i, std::vector<int> &mark) const
  {
    mark[size_t(i)] = 1;
    std::vector<int> to;
    refs(i, &to);
    for (const int j : to) {
      if (mark[size_t(j)] == 1 || (mark[size_t(j)] == 0 && loop_found(j, mark))) {
        return true;
      }
    }
    mark[size_t(i)] = 2;
    return false;
  }

  void loops_drop()
  {
    for (int round = 0; round < UI_COLOR_COUNT; round++) {
      std::vector<int> mark(UI_COLOR_COUNT, 0);
      bool found = false;
      for (int i = 0; i < UI_COLOR_COUNT && !found; i++) {
        found = mark[size_t(i)] == 0 && loop_found(i, mark);
      }
      if (!found) {
        return;
      }
      /* Leave out a change on the walk that went round (marked 1): defaults alone never loop, so one is there. */
      int drop = -1;
      for (int i = 0; i < UI_COLOR_COUNT; i++) {
        if (mark[size_t(i)] == 1 && has_own[size_t(i)]) {
          drop = i;
        }
      }
      if (drop < 0) {
        return;
      }
      has_own[size_t(drop)] = false;
    }
  }

  bool number(const std::string &name, float *r) const
  {
    if (name == "strength.off") {
      *r = theme_off_strength(theme);
      return true;
    }
    for (const ThemeStrength &s : theme_strengths()) {
      if (name == std::string("strength.") + s.key) {
        *r = std::clamp(theme.*s.member / 100.0f, 0.0f, 1.0f);
        return true;
      }
    }
    return false;
  }

  bool lookup(const std::string &name, RuleColor *r)
  {
    if (const int m = main_index(name); m >= 0) {
      *r = {ui_main_ref(const_cast<ThemeColors &>(theme), m) & 0xFFFFFF, 255};
      return true;
    }
    if (const int i = color_index(name); i >= 0) {
      *r = get(i);
      return true;
    }
    return false;
  }

  RuleColor get(int i)
  {
    if (state[size_t(i)] == 2) {
      return value[size_t(i)];
    }
    if (state[size_t(i)] == 1) {
      return {0xFF00FF, 255};
    }
    state[size_t(i)] = 1;
    value[size_t(i)] = color_rule_eval(
        rule(i), [this](const std::string &n, RuleColor *r) { return lookup(n, r); },
        [this](const std::string &n, float *r) { return number(n, r); });
    state[size_t(i)] = 2;
    return value[size_t(i)];
  }
};

RuleColor g_now[UI_COLOR_COUNT];
bool g_worked_out = false;
bool g_contrast = false;

/* Defaults asked for again and again by Preferences' rows: kept for the theme last asked about. */
struct DefaultsKept {
  ThemeColors theme;
  std::map<int, RuleColor> values;
  bool valid = false;
};
DefaultsKept g_defaults_kept;

}  // namespace

const std::vector<ThemeStrength> &theme_strengths()
{
  static const std::vector<ThemeStrength> strengths = {
      {"quiet", "Quiet", &ThemeColors::quiet_strength,
       "How strong quieter text and icons are on every surface.",
       89.4f},
      {"faint", "Faint", &ThemeColors::faint_strength,
       "How strong the text and icons of hidden or switched-off things are.",
       41.2f},
      {"hover", "Hover", &ThemeColors::hover_strength,
       "How much things under the pointer take of the State Layer colour.", 28.0f},
      {"press", "Press", &ThemeColors::press_strength,
       "How much a thing being pressed takes of the State Layer colour.", 12.0f},
      {"drag", "Drag", &ThemeColors::drag_strength,
       "How much a thing being dragged takes of the State Layer colour.", 60.0f},
      {"picked_hover", "Picked Hover", &ThemeColors::picked_hover_strength,
       "How much a picked thing under the pointer takes of its On Accent colour.", 10.0f},
  };
  return strengths;
}

void theme_strengths_kind_defaults(ThemeColors &theme)
{
  static const ThemeColors dark;
  for (const ThemeStrength &s : theme_strengths()) {
    theme.*s.member = theme_kind_light(theme.kind) ? s.light : dark.*s.member;
  }
}

float theme_off_strength(const ThemeColors &theme)
{
  /* Greyed projected onto the line from Area to Text: how far along it is, however far off the line. */
  return std::clamp(color_share_oklab(theme.area, theme.text, theme.text_off), 0.0f, 1.0f);
}

const char *ui_main_name(int main)
{
  return MAIN_NAMES[std::clamp(main, 0, UI_MAIN_COUNT - 1)];
}

RuleColor ui_color_default_rgba(UiColor color, const ThemeColors &theme)
{
  if (!g_defaults_kept.valid || !(g_defaults_kept.theme == theme)) {
    g_defaults_kept.theme = theme;
    g_defaults_kept.values.clear();
    g_defaults_kept.valid = true;
  }
  const auto it = g_defaults_kept.values.find(int(color));
  if (it != g_defaults_kept.values.end()) {
    return it->second;
  }
  Resolver r(theme, int(color));
  const RuleColor c = r.get(int(color));
  g_defaults_kept.values[int(color)] = c;
  return c;
}

uint32_t ui_color_default(UiColor color, const ThemeColors &theme)
{
  return ui_color_default_rgba(color, theme).rgb & 0xFFFFFF;
}

const char *ui_color_rule_default(UiColor color, bool light)
{
  return light ? ENTRIES[int(color)].light : ENTRIES[int(color)].dark;
}

std::string ui_color_rule(UiColor color, const ThemeColors &theme)
{
  Resolver r(theme);
  return color_rule_text(r.rule(int(color)));
}

bool ui_color_rule_check(const std::string &text, std::string *r_error)
{
  ColorRule rule;
  if (!color_rule_parse(text, &rule, r_error)) {
    return false;
  }
  std::vector<std::string> names, numbers;
  color_rule_refs(rule, &names, &numbers);
  for (const std::string &n : names) {
    if (main_index(n) < 0 && color_index(n) < 0) {
      if (r_error) {
        *r_error = "there is no colour called " + n;
      }
      return false;
    }
  }
  for (const std::string &n : numbers) {
    std::string known = "strength.off";
    bool found = n == known;
    for (const ThemeStrength &s : theme_strengths()) {
      known += std::string(", strength.") + s.key;
      found = found || n == std::string("strength.") + s.key;
    }
    if (!found) {
      if (r_error) {
        *r_error = "there is no strength called " + n + " (" + known + ")";
      }
      return false;
    }
  }
  return true;
}

bool ui_color_rule_eval(const std::string &text, const ThemeColors &theme, RuleColor *r_color, std::string *r_error)
{
  if (!ui_color_rule_check(text, r_error)) {
    return false;
  }
  ColorRule rule;
  color_rule_parse(text, &rule);
  Resolver r(theme);
  *r_color = color_rule_eval(
      rule, [&r](const std::string &n, RuleColor *c) { return r.lookup(n, c); },
      [&r](const std::string &n, float *v) { return r.number(n, v); });
  return true;
}

void ui_colors_apply(const ThemeColors &theme)
{
  Resolver r(theme);
  for (int i = 0; i < UI_COLOR_COUNT; i++) {
    g_now[i] = r.get(i);
  }
  g_contrast = theme_kind_contrast(theme.kind);
  g_worked_out = true;
}

uint32_t ui_rgb(UiColor color)
{
  if (!g_worked_out) {
    ui_colors_apply(ThemeColors());
  }
  return g_now[int(color)].rgb & 0xFFFFFF;
}

int ui_alpha(UiColor color)
{
  if (!g_worked_out) {
    ui_colors_apply(ThemeColors());
  }
  return g_now[int(color)].alpha;
}

unsigned int ui_col(UiColor color, int alpha)
{
  const uint32_t rgb = ui_rgb(color);
  const int a = std::clamp(alpha, 0, 255) * ui_alpha(color) / 255;
  return colour_sample_mark(IM_COL32((rgb >> 16) & 0xff, (rgb >> 8) & 0xff, rgb & 0xff, a), int(color));
}

const char *ui_main_label(int main)
{
  return MAIN_LABELS[std::clamp(main, 0, UI_MAIN_COUNT - 1)];
}

uint32_t &ui_main_ref(ThemeColors &theme, int main)
{
  switch (std::clamp(main, 0, UI_MAIN_COUNT - 1)) {
    case 0: return theme.text;
    case 1: return theme.text_off;
    case 2: return theme.area;
    case 3: return theme.panel;
    case 4: return theme.bar;
    case 5: return theme.gap;
    case 6: return theme.popup;
    case 7: return theme.button;
    case 8: return theme.typed;
    case 9: return theme.selected;
    case 10: return theme.layer_vector;
    case 11: return theme.layer_raster;
    case 12: return theme.layer_bone;
    default: return theme.accent;
  }
}

std::vector<int> ui_color_from(UiColor color, const ThemeColors &theme)
{
  Resolver r(theme);
  std::vector<int> mains;
  std::vector<bool> seen(UI_COLOR_COUNT, false);
  /* Through the named colours it follows, to the main colours at the end of each. */
  std::vector<int> todo{int(color)};
  while (!todo.empty()) {
    const int i = todo.back();
    todo.pop_back();
    if (seen[size_t(i)]) {
      continue;
    }
    seen[size_t(i)] = true;
    std::vector<std::string> names;
    color_rule_refs(r.rule(i), &names);
    for (const std::string &n : names) {
      if (const int m = main_index(n); m >= 0) {
        if (std::find(mains.begin(), mains.end(), m) == mains.end()) {
          mains.push_back(m);
        }
      }
      else if (const int j = color_index(n); j >= 0) {
        todo.push_back(j);
      }
    }
  }
  return mains;
}

std::vector<int> ui_color_follows(UiColor color, const ThemeColors &theme)
{
  Resolver r(theme);
  std::vector<int> to;
  r.refs(int(color), &to);
  return to;
}

unsigned int ui_contrast_border_or(unsigned int otherwise)
{
  return g_contrast ? ui_col(UiColor::ContrastBorder) : otherwise;
}

unsigned int ui_contrast_or(UiColor on, unsigned int otherwise)
{
  return g_contrast ? ui_col(on) : otherwise;
}

/* How light a colour (ImU32) is, WCAG 2's, with the .05 its ratios add. */
static double light_of(unsigned int col)
{
  const auto part = [&](int shift) {
    const double v = double((col >> shift) & 0xFF) / 255.0;
    return v <= 0.04045 ? v / 12.92 : std::pow((v + 0.055) / 1.055, 2.4);
  };
  return 0.2126 * part(IM_COL32_R_SHIFT) + 0.7152 * part(IM_COL32_G_SHIFT) + 0.0722 * part(IM_COL32_B_SHIFT) + 0.05;
}

unsigned int ui_contrast_selection(unsigned int fill, unsigned int text, unsigned int selected)
{
  if (!g_contrast) {
    return selected;
  }
  const double words = light_of(text);
  for (int alpha = int(selected >> IM_COL32_A_SHIFT); alpha > 0; alpha -= 8) {
    unsigned int laid = 0;
    for (const int shift : {IM_COL32_R_SHIFT, IM_COL32_G_SHIFT, IM_COL32_B_SHIFT}) {
      const int over = int((selected >> shift) & 0xFF), under = int((fill >> shift) & 0xFF);
      laid |= unsigned((over * alpha + under * (255 - alpha)) / 255) << shift;
    }
    /* (Less than the field's own 4.5, which may be all it has: anything laid on it takes from that.) */
    const double under = light_of(laid);
    if (std::max(under, words) >= 3.6 * std::min(under, words)) {
      return (selected & ~IM_COL32_A_MASK) | unsigned(alpha) << IM_COL32_A_SHIFT;
    }
  }
  return selected;
}

unsigned int ui_contrast_text(unsigned int fill, unsigned int text)
{
  if (!g_contrast) {
    return text;
  }
  const double under = light_of(fill), words = light_of(text);
  if (std::max(under, words) >= 4.5 * std::min(under, words)) {
    return text;
  }
  const unsigned int alpha = text & IM_COL32_A_MASK;
  return 1.05 / under > under / 0.05 ? alpha | ~IM_COL32_A_MASK : alpha;
}

const char *ui_color_name(UiColor color)
{
  return ENTRIES[int(color)].name;
}

const char *ui_color_description(UiColor color)
{
  return ENTRIES[int(color)].description;
}

bool ui_color_find(const std::string &name, UiColor *r_color)
{
  const int i = color_index(name);
  if (i < 0) {
    return false;
  }
  *r_color = UiColor(i);
  return true;
}

std::string ui_color_name_now(const std::string &name)
{
  const int i = color_index(name);
  return i < 0 ? name : std::string(ENTRIES[i].name);
}

bool ui_color_rule_loops(UiColor color, const std::string &text, const ThemeColors &theme)
{
  ColorRule rule;
  if (!color_rule_parse(text, &rule)) {
    return false;
  }
  /* From what the new rule names, through every other colour's rule as the theme has it: back at `color` is a loop. */
  Resolver r(theme, int(color));
  std::vector<bool> seen(UI_COLOR_COUNT, false);
  std::vector<int> todo;
  std::vector<std::string> names;
  color_rule_refs(rule, &names);
  for (const std::string &n : names) {
    if (const int j = color_index(n); j >= 0) {
      todo.push_back(j);
    }
  }
  while (!todo.empty()) {
    const int i = todo.back();
    todo.pop_back();
    if (i == int(color)) {
      return true;
    }
    if (seen[size_t(i)]) {
      continue;
    }
    seen[size_t(i)] = true;
    r.refs(i, &todo);
  }
  return false;
}

UiColorGraph ui_color_graph(const ThemeColors &theme)
{
  Resolver r(theme);
  UiColorGraph g;
  g.refs.resize(UI_COLOR_COUNT);
  g.mains.resize(UI_COLOR_COUNT);
  g.followers.assign(UI_COLOR_COUNT, 0);
  g.parent.assign(UI_COLOR_COUNT, -1);
  for (int i = 0; i < UI_COLOR_COUNT; i++) {
    std::vector<std::string> named;
    color_rule_refs(r.rule(i), &named);
    for (const std::string &n : named) {
      if (const int m = main_index(n); m >= 0) {
        if (std::find(g.mains[size_t(i)].begin(), g.mains[size_t(i)].end(), m) == g.mains[size_t(i)].end()) {
          g.mains[size_t(i)].push_back(m);
        }
      }
      else if (const int j = color_index(n); j >= 0 && j != i) {
        if (std::find(g.refs[size_t(i)].begin(), g.refs[size_t(i)].end(), j) == g.refs[size_t(i)].end()) {
          g.refs[size_t(i)].push_back(j);
          g.followers[size_t(j)]++;
        }
      }
    }
  }
  /* Its place in the tree: under the last colour named in its rule (a mix of a surface and its text sits under the
   * text, `readable(x, on y)` under x... the first named), or at a main colour's root, or among the fixed ones. */
  for (int i = 0; i < UI_COLOR_COUNT; i++) {
    if (!g.refs[size_t(i)].empty()) {
      g.parent[size_t(i)] = g.refs[size_t(i)].front();
    }
  }
  return g;
}

std::vector<std::string> ui_colors_matching(const std::string &pattern)
{
  std::vector<std::string> out;
  for (int i = 0; i < UI_COLOR_COUNT; i++) {
    if (glob_match(pattern.c_str(), ENTRIES[i].name)) {
      out.push_back(ENTRIES[i].name);
    }
  }
  return out;
}

/* What each foreground is drawn on, and the contrast WCAG 2 asks of it: 4.5:1 for words, 3:1 for icons, lines and
 * marks. Off and Faint are left out: WCAG asks nothing of what can't be used or is switched off. */
const std::vector<UiReadablePair> &ui_readable_pairs()
{
  static const std::vector<UiReadablePair> pairs = [] {
    std::vector<UiReadablePair> p;
    const auto add = [&p](const char *fore, const std::string &back, float ratio, bool icon) {
      UiColor c;
      if (ui_color_find(fore, &c)) {
        p.push_back({c, back, ratio, icon});
      }
    };
    static const std::pair<const char *, const char *> SURFACES[] = {
        {"area", "{main.area}"},     {"panel", "{main.panel}"},   {"list", "{list.back}"},
        {"header", "{main.bar}"},    {"popup", "{main.popup}"},   {"tooltip", "{main.popup}"},
        {"button", "{main.button}"}, {"field", "{main.field}"},   {"toolbar", "{toolbar.tile}"},
        {"timeline", "{timeline.region}"}, {"viewport_header", "{viewport.header}"}};
    for (const auto &[name, back] : SURFACES) {
      const std::string n = name;
      add((n + ".text").c_str(), back, 4.5f, false);
      add((n + ".quiet").c_str(), back, 4.5f, false);
      add((n + ".icon").c_str(), back, 3.0f, true);
      add((n + ".icon.quiet").c_str(), back, 3.0f, true);
      add((n + ".accent").c_str(), back, 3.0f, false);
    }
    for (const char *place : {"lists", "buttons", "tabs"}) {
      add((std::string("accent.") + place + ".on").c_str(), std::string("{accent.") + place + ".fill}", 4.5f, false);
    }
    add("accent.lists.picked_on", "{accent.lists.picked}", 4.5f, false);
    add("brush_settings.preview", "{card}", 3.0f, false);
    add("brush_settings.preview", "{brush_settings.preview.back}", 3.0f, false);
    add("brush_settings.preview", "{card.well}", 3.0f, false);
    add("text.hint", "{main.field}", 4.5f, false);
    add("text.notice", "{main.area}", 4.5f, false);
    add("brush_settings.heading", "{brush_settings.sections.back}", 4.5f, false);
    add("text", "{brush_settings.sections.back}", 4.5f, false);
    add("toolbar.icon_picked", "{accent.toolbar.fill}", 3.0f, true);
    add("icon.on_accent", "{accent.lists.fill}", 3.0f, true);
    add("icon.highlight_on_accent", "{accent.lists.fill}", 3.0f, true);
    for (const char *m : {"highlight", "warning", "error", "info", "good", "guide"}) {
      add((std::string("meaning.") + m + ".text").c_str(), "{main.area}", 4.5f, false);
    }
    for (const char *part : {"selection", "vector", "sculpt", "motion_path", "motion_path_soft", "raster",
                             "raster_sculpt", "annotate", "bones", "cursor"})
    {
      add((std::string("icon.part.") + part).c_str(), "{toolbar.tile}", 3.0f, true);
    }
    return p;
  }();
  return pairs;
}

const UiReadablePair *ui_readable_pair(UiColor fore)
{
  for (const UiReadablePair &p : ui_readable_pairs()) {
    if (p.fore == fore) {
      return &p;
    }
  }
  return nullptr;
}

std::string ui_readable_fix_rule(UiColor fore, const ThemeColors &theme)
{
  std::string rule = ui_color_rule(fore, theme);
  /* What it is drawn on, whether the rule makes it readable there already, and whether it is. */
  const auto wrapped_on = [&](const std::string &back) {
    ColorRule on, at;
    if (!color_rule_parse(back, &on) || !color_rule_parse(rule, &at)) {
      return false;
    }
    for (const ColorRule *r = &at; r->kind == ColorRule::Readable; r = &r->args[0]) {
      if (color_rule_text(r->args[1]) == color_rule_text(on)) {
        return true;
      }
    }
    return false;
  };
  const auto reads = [&](const UiReadablePair &pair) {
    RuleColor c, back;
    if (!ui_color_rule_eval(rule, theme, &c) || !ui_color_rule_eval(pair.back, theme, &back)) {
      return true;
    }
    if (c.alpha < 255) {
      c = color_mix_oklab({back.rgb, 255}, {c.rgb, 255}, float(c.alpha) / 255.0f);
    }
    return color_contrast(c.rgb, back.rgb) >= pair.ratio;
  };
  bool any = false;
  for (const UiReadablePair &pair : ui_readable_pairs()) {
    if (pair.fore != fore) {
      continue;
    }
    const bool first = !any;
    any = true;
    ColorRule parsed;
    if (first && color_rule_parse(rule, &parsed) && parsed.kind == ColorRule::Readable) {
      /* already made readable: only its ratio raised, never wrapped twice */
      parsed.amount = std::max(parsed.amount, pair.ratio);
      rule = color_rule_text(parsed);
    }
    if (wrapped_on(pair.back) || ((!first || parsed.kind == ColorRule::Readable) && reads(pair))) {
      continue;
    }
    /* (The next of its backgrounds, where the last didn't do for it.) */
    char ratio[16];
    std::snprintf(ratio, sizeof(ratio), "%g", double(pair.ratio));
    rule = "readable(" + rule + ", on " + pair.back + ", " + ratio + ")";
  }
  return any ? rule : std::string();
}

}  // namespace oanim
