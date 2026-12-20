#pragma once

/* Colours written as rules: what a theme's named colour is, as text. A rule is a colour (`#RRGGBB`, `#RRGGBBAA`),
 * another colour by name in braces (`{text.quiet}`, `{main.area}`) or one of these worked out from others:
 *
 *   mix(a, b, 40%)              40% of the way from a to b, in OKLab (so halfway looks halfway); the share may be
 *                               one of the theme's strengths by name, mix(a, b, {strength.quiet})
 *   lightness(a, +8%)           lighter (or darker, below 0) by that much of OKLab's lightness, even across hues
 *   saturation(a, 80%)          its colourfulness (OKLab chroma) times that
 *   alpha(a, 50%)               its opacity times that
 *   readable(a, on b, 4.5)      a, its lightness moved as little as needed to reach that contrast on b (WCAG 2)
 *   hue(a, from b, to c)        a turned round OKLab's hue circle as far as c is from b (a grey c makes it grey):
 *                               an icon part following its layer kind's colour
 *
 * They nest. Worked out by ui_colors.cc each time the theme changes, never each frame. */

#include <cstdint>
#include <functional>
#include <memory>
#include <string>
#include <vector>

namespace oanim {

/* A colour as rules give it: 0xRRGGBB and its opacity, 0-255. */
struct RuleColor {
  uint32_t rgb = 0;
  int alpha = 255;
  bool operator==(const RuleColor &) const = default;
};

struct ColorRule {
  enum Kind { Fixed, Ref, Mix, Lightness, Saturation, Alpha, Readable, Hue } kind = Fixed;
  RuleColor fixed;
  std::string ref;
  std::vector<ColorRule> args;
  /* Mix's share and the adjusters' amounts as a fraction (40% is 0.4, +8% 0.08); Readable's ratio as written. */
  float amount = 0.0f;
  /* Mix's share by name instead ({strength.quiet}), worked out as a fraction by the caller. */
  std::string amount_ref;
};

/* `text` read as a rule; false (and why, in `r_error`) when it isn't one. */
bool color_rule_parse(const std::string &text, ColorRule *r_rule, std::string *r_error = nullptr);
/* What a name in braces is, or false when it names nothing (worked out as the default then). */
using ColorRuleLookup = std::function<bool(const std::string &name, RuleColor *r_color)>;
/* What a share by name is, as a fraction; false when it names nothing (0 then). */
using ColorRuleNumber = std::function<bool(const std::string &name, float *r_value)>;
RuleColor color_rule_eval(const ColorRule &rule, const ColorRuleLookup &lookup, const ColorRuleNumber &numbers = {});
/* Every colour a rule refers to by name, in order (and every share by name, in `r_numbers`). */
void color_rule_refs(const ColorRule &rule, std::vector<std::string> *r_names,
                     std::vector<std::string> *r_numbers = nullptr);
/* The rule written back as text (as `color_rule_parse` reads it). */
std::string color_rule_text(const ColorRule &rule);
/* `#RRGGBB`, or `#RRGGBBAA` when see-through. */
std::string color_hex(RuleColor c);

/* The pieces, for anything else that wants them. */
RuleColor color_mix_oklab(RuleColor a, RuleColor b, float t);
/* How far `c` is along the line from `a` to `b` in OKLab (0 at a, 1 at b), however far off it it lies. */
float color_share_oklab(uint32_t a, uint32_t b, uint32_t c);
RuleColor color_lightness(RuleColor c, float by);
RuleColor color_saturation(RuleColor c, float times);
/* `c` darker by `share` (0-1) of its OKLab lightness, its hue and colourfulness kept as far as sRGB can show them at
 * that lightness (a rim in a thing's own colour). */
RuleColor color_darker(RuleColor c, float share);
/* WCAG 2's contrast ratio between two colours (opacity left out), 1 to 21. */
float color_contrast(uint32_t a, uint32_t b);
RuleColor color_readable(RuleColor c, uint32_t back, float ratio);
/* `c` turned round OKLab's hue circle as far as `to` is from `from` (unchanged when they are the same). */
RuleColor color_hue_turn(RuleColor c, uint32_t from, uint32_t to);

}  // namespace oanim
