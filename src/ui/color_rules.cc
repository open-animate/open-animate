#include "ui/color_rules.hh"

#include <algorithm>
#include <cctype>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <cstring>

namespace oanim {

namespace {

/* OKLab (Bjorn Ottosson's), from and to sRGB. */
struct Lab {
  float l, a, b;
};

float to_linear(float c)
{
  return c <= 0.04045f ? c / 12.92f : std::pow((c + 0.055f) / 1.055f, 2.4f);
}

float to_srgb(float c)
{
  c = std::clamp(c, 0.0f, 1.0f);
  return c <= 0.0031308f ? c * 12.92f : 1.055f * std::pow(c, 1.0f / 2.4f) - 0.055f;
}

void rgb_floats(uint32_t rgb, float *r, float *g, float *b)
{
  *r = float((rgb >> 16) & 0xff) / 255.0f;
  *g = float((rgb >> 8) & 0xff) / 255.0f;
  *b = float(rgb & 0xff) / 255.0f;
}

uint32_t rgb_of_floats(float r, float g, float b)
{
  const auto c = [](float v) { return uint32_t(std::clamp(int(std::lround(v * 255.0f)), 0, 255)); };
  return c(r) << 16 | c(g) << 8 | c(b);
}

Lab lab_of(uint32_t rgb)
{
  float r, g, b;
  rgb_floats(rgb, &r, &g, &b);
  r = to_linear(r);
  g = to_linear(g);
  b = to_linear(b);
  const float l = std::cbrt(0.4122214708f * r + 0.5363325363f * g + 0.0514459929f * b);
  const float m = std::cbrt(0.2119034982f * r + 0.6806995451f * g + 0.1073969566f * b);
  const float s = std::cbrt(0.0883024619f * r + 0.2817188376f * g + 0.6299787005f * b);
  return {0.2104542553f * l + 0.7936177850f * m - 0.0040720468f * s,
          1.9779984951f * l - 2.4285922050f * m + 0.4505937099f * s,
          0.0259040371f * l + 0.7827717662f * m - 0.8086757660f * s};
}

uint32_t rgb_of_lab(Lab c)
{
  const float l = c.l + 0.3963377774f * c.a + 0.2158037573f * c.b;
  const float m = c.l - 0.1055613458f * c.a - 0.0638541728f * c.b;
  const float s = c.l - 0.0894841775f * c.a - 1.2914855480f * c.b;
  const float l3 = l * l * l, m3 = m * m * m, s3 = s * s * s;
  return rgb_of_floats(to_srgb(4.0767416621f * l3 - 3.3077115913f * m3 + 0.2309699292f * s3),
                       to_srgb(-1.2684380046f * l3 + 2.6097574011f * m3 - 0.3413193965f * s3),
                       to_srgb(-0.0041960863f * l3 - 0.7034186147f * m3 + 1.7076147010f * s3));
}

float luminance(uint32_t rgb)
{
  float r, g, b;
  rgb_floats(rgb, &r, &g, &b);
  return 0.2126f * to_linear(r) + 0.7152f * to_linear(g) + 0.0722f * to_linear(b);
}

/* --- Reading rules. */

struct Reader {
  const std::string &s;
  size_t at = 0;
  std::string error;

  void space()
  {
    while (at < s.size() && std::isspace((unsigned char)s[at])) {
      at++;
    }
  }
  bool eat(char c)
  {
    space();
    if (at < s.size() && s[at] == c) {
      at++;
      return true;
    }
    return false;
  }
  bool fail(const std::string &why)
  {
    if (error.empty()) {
      error = why;
    }
    return false;
  }
  std::string word()
  {
    space();
    const size_t from = at;
    while (at < s.size() && (std::isalnum((unsigned char)s[at]) || s[at] == '_' || s[at] == '-')) {
      at++;
    }
    return s.substr(from, at - from);
  }
  /* A number, `%` making it a fraction (`percent` refuses one without); or with `r_ref`, a share by name. */
  bool number(float *r, bool percent, std::string *r_ref = nullptr)
  {
    space();
    if (r_ref && at < s.size() && s[at] == '{') {
      const size_t from = ++at;
      while (at < s.size() && s[at] != '}') {
        at++;
      }
      *r_ref = s.substr(from, at - from);
      *r = 0.0f;
      return (eat('}') && !r_ref->empty()) || fail("a name in braces, such as {strength.quiet}, was expected");
    }
    const char *from = s.c_str() + at;
    char *end = nullptr;
    const float v = std::strtof(from, &end);
    if (end == from) {
      return fail("a number was expected");
    }
    at += size_t(end - from);
    const bool has_percent = eat('%');
    if (percent && !has_percent) {
      return fail("a percentage (such as 40%) was expected");
    }
    *r = has_percent ? v / 100.0f : v;
    return std::isfinite(*r) || fail("the number isn't finite");
  }
  bool hex(RuleColor *r)
  {
    const size_t from = at;
    while (at < s.size() && std::isxdigit((unsigned char)s[at])) {
      at++;
    }
    const std::string h = s.substr(from, at - from);
    if (h.size() != 6 && h.size() != 8) {
      return fail("a colour is #RRGGBB or #RRGGBBAA");
    }
    const unsigned long v = std::strtoul(h.c_str(), nullptr, 16);
    r->rgb = h.size() == 6 ? uint32_t(v) : uint32_t(v >> 8);
    r->alpha = h.size() == 6 ? 255 : int(v & 0xff);
    return true;
  }
  bool rule(ColorRule *r, int depth)
  {
    if (depth > 16) {
      return fail("rules are nested too deep");
    }
    space();
    if (eat('#')) {
      r->kind = ColorRule::Fixed;
      return hex(&r->fixed);
    }
    if (eat('{')) {
      space();
      const size_t from = at;
      while (at < s.size() && s[at] != '}') {
        at++;
      }
      r->kind = ColorRule::Ref;
      r->ref = s.substr(from, at - from);
      while (!r->ref.empty() && std::isspace((unsigned char)r->ref.back())) {
        r->ref.pop_back();
      }
      if (!eat('}') || r->ref.empty()) {
        return fail("a name in braces, such as {text.quiet}, was expected");
      }
      return true;
    }
    const std::string f = word();
    if (f.empty()) {
      return fail("a colour, a {name} or a rule such as mix(...) was expected");
    }
    if (!eat('(')) {
      return fail("'(' was expected after " + f);
    }
    r->args.resize(1);
    if (f == "mix") {
      r->kind = ColorRule::Mix;
      r->args.resize(2);
      if (!rule(&r->args[0], depth + 1) || !eat(',') || !rule(&r->args[1], depth + 1) || !eat(',') ||
          !number(&r->amount, true, &r->amount_ref))
      {
        return fail("mix is mix(a, b, 40%)");
      }
    }
    else if (f == "lightness" || f == "saturation" || f == "alpha") {
      r->kind = f == "lightness" ? ColorRule::Lightness : f == "saturation" ? ColorRule::Saturation : ColorRule::Alpha;
      if (!rule(&r->args[0], depth + 1) || !eat(',') || !number(&r->amount, true)) {
        return fail(f + " is " + f + "(a, " + (f == "lightness" ? "+8%" : "80%") + ")");
      }
    }
    else if (f == "readable") {
      r->kind = ColorRule::Readable;
      r->args.resize(2);
      if (!rule(&r->args[0], depth + 1) || !eat(',')) {
        return fail("readable is readable(a, on b, 4.5)");
      }
      space();
      if (s.compare(at, 3, "on ") == 0) {
        at += 3;
      }
      if (!rule(&r->args[1], depth + 1) || !eat(',') || !number(&r->amount, false)) {
        return fail("readable is readable(a, on b, 4.5)");
      }
      r->amount = std::clamp(r->amount, 1.0f, 21.0f);
    }
    else if (f == "hue") {
      /* hue(a, from b, to c): a turned round OKLab's hue circle as far as c is from b. */
      r->kind = ColorRule::Hue;
      r->args.resize(3);
      const auto word_then = [&](const char *w) {
        space();
        if (s.compare(at, std::strlen(w), w) == 0) {
          at += std::strlen(w);
        }
      };
      if (!rule(&r->args[0], depth + 1) || !eat(',')) {
        return fail("hue is hue(a, from b, to c)");
      }
      word_then("from ");
      if (!rule(&r->args[1], depth + 1) || !eat(',')) {
        return fail("hue is hue(a, from b, to c)");
      }
      word_then("to ");
      if (!rule(&r->args[2], depth + 1)) {
        return fail("hue is hue(a, from b, to c)");
      }
    }
    else {
      return fail("there is no rule called " + f);
    }
    return eat(')') || fail("')' was expected");
  }
};

std::string percent_text(float f, bool sign)
{
  char buf[32];
  std::snprintf(buf, sizeof(buf), sign ? "%+g%%" : "%g%%", double(std::round(f * 1000.0f) / 10.0f));
  return buf;
}

}  // namespace

std::string color_hex(RuleColor c)
{
  char buf[16];
  if (c.alpha >= 255) {
    std::snprintf(buf, sizeof(buf), "#%06X", unsigned(c.rgb & 0xFFFFFF));
  }
  else {
    std::snprintf(buf, sizeof(buf), "#%06X%02X", unsigned(c.rgb & 0xFFFFFF), unsigned(std::clamp(c.alpha, 0, 255)));
  }
  return buf;
}

bool color_rule_parse(const std::string &text, ColorRule *r_rule, std::string *r_error)
{
  Reader r{text};
  ColorRule rule;
  bool ok = r.rule(&rule, 0);
  r.space();
  if (ok && r.at != text.size()) {
    ok = r.fail("there is more after the rule");
  }
  if (!ok) {
    if (r_error) {
      *r_error = r.error;
    }
    return false;
  }
  *r_rule = std::move(rule);
  return true;
}

RuleColor color_mix_oklab(RuleColor a, RuleColor b, float t)
{
  if (a.rgb == b.rgb) {
    return {a.rgb, int(std::lround(float(a.alpha) + (float(b.alpha) - float(a.alpha)) * t))};
  }
  const Lab x = lab_of(a.rgb), y = lab_of(b.rgb);
  return {rgb_of_lab({x.l + (y.l - x.l) * t, x.a + (y.a - x.a) * t, x.b + (y.b - x.b) * t}),
          std::clamp(int(std::lround(float(a.alpha) + (float(b.alpha) - float(a.alpha)) * t)), 0, 255)};
}

float color_share_oklab(uint32_t a, uint32_t b, uint32_t c)
{
  const Lab x = lab_of(a), y = lab_of(b), z = lab_of(c);
  const float d[3] = {y.l - x.l, y.a - x.a, y.b - x.b}, e[3] = {z.l - x.l, z.a - x.a, z.b - x.b};
  const float len = d[0] * d[0] + d[1] * d[1] + d[2] * d[2];
  return len > 1e-12f ? (d[0] * e[0] + d[1] * e[1] + d[2] * e[2]) / len : 0.0f;
}

RuleColor color_lightness(RuleColor c, float by)
{
  Lab x = lab_of(c.rgb);
  x.l = std::clamp(x.l + by, 0.0f, 1.0f);
  return {rgb_of_lab(x), c.alpha};
}

RuleColor color_darker(RuleColor c, float share)
{
  if (share <= 0.0f) {
    return c;
  }
  if (share >= 1.0f) {
    return {0, c.alpha};
  }
  const Lab x = lab_of(c.rgb);
  const float l = x.l * (1.0f - std::clamp(share, 0.0f, 1.0f));
  /* the most of its colourfulness that fits in sRGB at the new lightness, halving toward none */
  const auto fits = [l](float a, float b) {
    const float lm = l + 0.3963377774f * a + 0.2158037573f * b;
    const float mm = l - 0.1055613458f * a - 0.0638541728f * b;
    const float sm = l - 0.0894841775f * a - 1.2914855480f * b;
    const float l3 = lm * lm * lm, m3 = mm * mm * mm, s3 = sm * sm * sm;
    const float rgb[3] = {4.0767416621f * l3 - 3.3077115913f * m3 + 0.2309699292f * s3,
                          -1.2684380046f * l3 + 2.6097574011f * m3 - 0.3413193965f * s3,
                          -0.0041960863f * l3 - 0.7034186147f * m3 + 1.7076147010f * s3};
    return std::all_of(rgb, rgb + 3, [](float v) { return v >= -1e-4f && v <= 1.0f + 1e-4f; });
  };
  float lo = 0.0f, hi = 1.0f;
  if (!fits(x.a, x.b)) {
    for (int i = 0; i < 16; i++) {
      const float mid = (lo + hi) * 0.5f;
      (fits(x.a * mid, x.b * mid) ? lo : hi) = mid;
    }
    hi = lo;
  }
  return {rgb_of_lab({l, x.a * hi, x.b * hi}), c.alpha};
}

RuleColor color_saturation(RuleColor c, float times)
{
  Lab x = lab_of(c.rgb);
  x.a *= std::max(times, 0.0f);
  x.b *= std::max(times, 0.0f);
  return {rgb_of_lab(x), c.alpha};
}

RuleColor color_hue_turn(RuleColor c, uint32_t from, uint32_t to)
{
  if (from == to) {
    return c;
  }
  Lab x = lab_of(c.rgb);
  const Lab f = lab_of(from), t = lab_of(to);
  const float chroma = std::hypot(x.a, x.b), chroma_to = std::hypot(t.a, t.b);
  /* Turned to a grey: grey too, as a colourless layer colour takes the colour out of its parts. */
  if (chroma_to < 0.02f) {
    x.a = x.b = 0.0f;
    return {rgb_of_lab(x), c.alpha};
  }
  if (chroma < 1e-6f) {
    return c;
  }
  /* From a grey there is no turn to measure: c takes to's hue. */
  const float turn = std::hypot(f.a, f.b) < 0.02f ? std::atan2(t.b, t.a) - std::atan2(x.b, x.a)
                                                  : std::atan2(t.b, t.a) - std::atan2(f.b, f.a);
  const float h = std::atan2(x.b, x.a) + turn;
  x.a = chroma * std::cos(h);
  x.b = chroma * std::sin(h);
  return {rgb_of_lab(x), c.alpha};
}

float color_contrast(uint32_t a, uint32_t b)
{
  const float x = luminance(a), y = luminance(b);
  return (std::max(x, y) + 0.05f) / (std::min(x, y) + 0.05f);
}

RuleColor color_readable(RuleColor c, uint32_t back, float ratio)
{
  if (color_contrast(c.rgb, back) >= ratio) {
    return c;
  }
  const Lab x = lab_of(c.rgb);
  const auto at = [&](float l) { return rgb_of_lab({l, x.a, x.b}); };
  /* The least change each way that reaches `ratio`: lightness only moves contrast one way on each side. */
  float best_l = x.l, best_change = 2.0f;
  bool reached = false;
  for (const float end : {1.0f, 0.0f}) {
    if (color_contrast(at(end), back) < ratio) {
      continue;
    }
    float near = x.l, far = end;
    for (int i = 0; i < 24; i++) {
      const float mid = (near + far) * 0.5f;
      (color_contrast(at(mid), back) >= ratio ? far : near) = mid;
    }
    if (std::fabs(far - x.l) < best_change) {
      best_change = std::fabs(far - x.l);
      best_l = far;
      reached = true;
    }
  }
  if (!reached) {
    /* Out of reach: the end that reads best, as near as it can get. */
    best_l = color_contrast(0xFFFFFF, back) >= color_contrast(0x000000, back) ? 1.0f : 0.0f;
    /* A strong hue isn't white or black even there: it gives up as much of itself as `ratio` takes. */
    const auto faded = [&](float keep) { return rgb_of_lab({best_l, x.a * keep, x.b * keep}); };
    float keep = 0.0f, lost = 1.0f;
    if (color_contrast(faded(0.0f), back) >= ratio) {
      for (int i = 0; i < 24; i++) {
        const float mid = (keep + lost) * 0.5f;
        (color_contrast(faded(mid), back) >= ratio ? keep : lost) = mid;
      }
    }
    return {faded(keep), c.alpha};
  }
  return {at(best_l), c.alpha};
}

RuleColor color_rule_eval(const ColorRule &rule, const ColorRuleLookup &lookup, const ColorRuleNumber &numbers)
{
  switch (rule.kind) {
    case ColorRule::Fixed:
      return rule.fixed;
    case ColorRule::Ref: {
      RuleColor c;
      return lookup && lookup(rule.ref, &c) ? c : RuleColor{0xFF00FF, 255};
    }
    case ColorRule::Mix: {
      float share = rule.amount;
      if (!rule.amount_ref.empty() && !(numbers && numbers(rule.amount_ref, &share))) {
        share = 0.0f;
      }
      return color_mix_oklab(color_rule_eval(rule.args[0], lookup, numbers),
                             color_rule_eval(rule.args[1], lookup, numbers), std::clamp(share, 0.0f, 1.0f));
    }
    case ColorRule::Lightness:
      return color_lightness(color_rule_eval(rule.args[0], lookup, numbers), rule.amount);
    case ColorRule::Saturation:
      return color_saturation(color_rule_eval(rule.args[0], lookup, numbers), rule.amount);
    case ColorRule::Alpha: {
      RuleColor c = color_rule_eval(rule.args[0], lookup, numbers);
      c.alpha = std::clamp(int(std::lround(float(c.alpha) * std::max(rule.amount, 0.0f))), 0, 255);
      return c;
    }
    case ColorRule::Readable:
      return color_readable(color_rule_eval(rule.args[0], lookup, numbers),
                            color_rule_eval(rule.args[1], lookup, numbers).rgb, rule.amount);
    case ColorRule::Hue:
      return color_hue_turn(color_rule_eval(rule.args[0], lookup, numbers),
                            color_rule_eval(rule.args[1], lookup, numbers).rgb,
                            color_rule_eval(rule.args[2], lookup, numbers).rgb);
  }
  return {};
}

void color_rule_refs(const ColorRule &rule, std::vector<std::string> *r_names, std::vector<std::string> *r_numbers)
{
  if (rule.kind == ColorRule::Ref) {
    r_names->push_back(rule.ref);
  }
  if (r_numbers && !rule.amount_ref.empty()) {
    r_numbers->push_back(rule.amount_ref);
  }
  for (const ColorRule &a : rule.args) {
    color_rule_refs(a, r_names, r_numbers);
  }
}

std::string color_rule_text(const ColorRule &rule)
{
  switch (rule.kind) {
    case ColorRule::Fixed:
      return color_hex(rule.fixed);
    case ColorRule::Ref:
      return "{" + rule.ref + "}";
    case ColorRule::Mix:
      return "mix(" + color_rule_text(rule.args[0]) + ", " + color_rule_text(rule.args[1]) + ", " +
             (rule.amount_ref.empty() ? percent_text(rule.amount, false) : "{" + rule.amount_ref + "}") + ")";
    case ColorRule::Lightness:
      return "lightness(" + color_rule_text(rule.args[0]) + ", " + percent_text(rule.amount, true) + ")";
    case ColorRule::Saturation:
      return "saturation(" + color_rule_text(rule.args[0]) + ", " + percent_text(rule.amount, false) + ")";
    case ColorRule::Alpha:
      return "alpha(" + color_rule_text(rule.args[0]) + ", " + percent_text(rule.amount, false) + ")";
    case ColorRule::Readable: {
      char ratio[32];
      std::snprintf(ratio, sizeof(ratio), "%g", double(rule.amount));
      return "readable(" + color_rule_text(rule.args[0]) + ", on " + color_rule_text(rule.args[1]) + ", " + ratio +
             ")";
    }
    case ColorRule::Hue:
      return "hue(" + color_rule_text(rule.args[0]) + ", from " + color_rule_text(rule.args[1]) + ", to " +
             color_rule_text(rule.args[2]) + ")";
  }
  return "";
}

}  // namespace oanim
