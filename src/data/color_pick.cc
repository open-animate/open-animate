#include "data/color_pick.hh"

#include <algorithm>
#include <cctype>
#include <cmath>
#include <cstdio>
#include <cstdlib>

namespace oanim {

static double clamp01(double x)
{
  return std::clamp(x, 0.0, 1.0);
}

std::array<double, 3> color_hsv_to_rgb(double h, double s, double v)
{
  const auto part = [&](double n) {
    const double k = std::fmod(n + h * 6.0, 6.0);
    return v - v * s * std::max(0.0, std::min({k, 4.0 - k, 1.0}));
  };
  return {part(5.0), part(3.0), part(1.0)};
}

/* A grey has no hue and black no saturation: they keep the ones they had (`was`). */
static std::array<double, 3> rgb_to_hsv(const std::array<double, 3> &rgb, const std::array<double, 3> &was)
{
  const auto [r, g, b] = rgb;
  const double v = std::max({r, g, b}), d = v - std::min({r, g, b});
  if (v < 1e-6) {
    return {was[0], was[1], 0.0};
  }
  if (d < 1e-6) {
    return {was[0], 0.0, v};
  }
  double h = v == r ? (g - b) / d : v == g ? 2.0 + (b - r) / d : 4.0 + (r - g) / d;
  h = std::fmod(h / 6.0 + 1.0, 1.0);
  /* Red is at both ends of the bar: it stays at the end it was. */
  return {h < 1e-6 && was[0] > 0.999 ? 1.0 : h, d / v, v};
}

static double srgb_to_linear(double x)
{
  return x <= 0.04045 ? x / 12.92 : std::pow((x + 0.055) / 1.055, 2.4);
}

static double linear_to_srgb(double x)
{
  return x <= 0.0031308 ? x * 12.92 : 1.055 * std::pow(x, 1.0 / 2.4) - 0.055;
}

/* The D50 white, and where Lab's curve turns straight near black. */
static constexpr double WHITE_X = 0.96422, WHITE_Z = 0.82521;
static constexpr double LAB_E = 216.0 / 24389.0, LAB_K = 24389.0 / 27.0;

std::array<double, 3> color_rgb_to_lab(const std::array<double, 3> &rgb)
{
  const double r = srgb_to_linear(rgb[0]), g = srgb_to_linear(rgb[1]), b = srgb_to_linear(rgb[2]);
  const auto f = [](double t) { return t > LAB_E ? std::cbrt(t) : (LAB_K * t + 16.0) / 116.0; };
  const double x = f((0.4360747 * r + 0.3850649 * g + 0.1430804 * b) / WHITE_X);
  const double y = f(0.2225045 * r + 0.7168786 * g + 0.0606169 * b);
  const double z = f((0.0139322 * r + 0.0971045 * g + 0.7141733 * b) / WHITE_Z);
  return {116.0 * y - 16.0, 500.0 * (x - y), 200.0 * (y - z)};
}

std::array<double, 3> color_lab_to_rgb(const std::array<double, 3> &lab)
{
  const auto f = [](double t) { return t * t * t > LAB_E ? t * t * t : (116.0 * t - 16.0) / LAB_K; };
  const double y = (lab[0] + 16.0) / 116.0;
  const double X = WHITE_X * f(y + lab[1] / 500.0), Y = f(y), Z = WHITE_Z * f(y - lab[2] / 200.0);
  return {linear_to_srgb(3.1338561 * X - 1.6168667 * Y - 0.4906146 * Z),
          linear_to_srgb(-0.9787684 * X + 1.9161415 * Y + 0.0334540 * Z),
          linear_to_srgb(0.0719453 * X - 0.2289914 * Y + 1.4052427 * Z)};
}

void ColorPick::rgb_set(double r, double g, double b)
{
  rgb = {clamp01(r), clamp01(g), clamp01(b)};
  hsv = rgb_to_hsv(rgb, hsv);
  lab = color_rgb_to_lab(rgb);
}

void ColorPick::hsv_set(double h, double s, double v)
{
  hsv = {clamp01(h), clamp01(s), clamp01(v)};
  rgb = color_hsv_to_rgb(hsv[0], hsv[1], hsv[2]);
  lab = color_rgb_to_lab(rgb);
}

double ColorPick::number_min(PickChannel c)
{
  return c == PickChannel::LabA || c == PickChannel::LabB ? -128.0 : 0.0;
}

double ColorPick::number_max(PickChannel c)
{
  switch (c) {
    case PickChannel::Hue:
      return 360.0;
    case PickChannel::Red:
    case PickChannel::Green:
    case PickChannel::Blue:
      return 255.0;
    case PickChannel::LabA:
    case PickChannel::LabB:
      return 127.0;
    default:
      return 100.0;
  }
}

double ColorPick::channel(PickChannel c) const
{
  switch (c) {
    case PickChannel::Hue:
    case PickChannel::Saturation:
    case PickChannel::Value:
      return hsv[size_t(c) - size_t(PickChannel::Hue)];
    case PickChannel::Red:
    case PickChannel::Green:
    case PickChannel::Blue:
      return rgb[size_t(c) - size_t(PickChannel::Red)];
    case PickChannel::Lightness:
    case PickChannel::LabA:
    case PickChannel::LabB: {
      const double lo = number_min(c), hi = number_max(c);
      return clamp01((lab[size_t(c) - size_t(PickChannel::Lightness)] - lo) / (hi - lo));
    }
    case PickChannel::Alpha:
      return alpha;
  }
  return 0.0;
}

void ColorPick::channel_set(PickChannel c, double t)
{
  t = clamp01(t);
  switch (c) {
    case PickChannel::Hue:
    case PickChannel::Saturation:
    case PickChannel::Value: {
      std::array<double, 3> to = hsv;
      to[size_t(c) - size_t(PickChannel::Hue)] = t;
      hsv_set(to[0], to[1], to[2]);
      break;
    }
    case PickChannel::Red:
    case PickChannel::Green:
    case PickChannel::Blue: {
      std::array<double, 3> to = rgb;
      to[size_t(c) - size_t(PickChannel::Red)] = t;
      rgb_set(to[0], to[1], to[2]);
      break;
    }
    case PickChannel::Lightness:
    case PickChannel::LabA:
    case PickChannel::LabB: {
      /* The numbers stay as set, even where a screen shows only the nearest colour to them. */
      std::array<double, 3> to = lab;
      to[size_t(c) - size_t(PickChannel::Lightness)] = number_min(c) + t * (number_max(c) - number_min(c));
      const std::array<double, 3> shown = color_lab_to_rgb(to);
      rgb_set(shown[0], shown[1], shown[2]);
      lab = to;
      break;
    }
    case PickChannel::Alpha:
      alpha = t;
      break;
  }
}

std::array<double, 3> ColorPick::with_channel(PickChannel c, double t, bool *r_shown) const
{
  ColorPick there = *this;
  there.channel_set(c, t);
  if (r_shown) {
    *r_shown = true;
    if (c == PickChannel::Lightness || c == PickChannel::LabA || c == PickChannel::LabB) {
      /* A hair past the edge is a colour's own rounding. */
      for (const double x : color_lab_to_rgb(there.lab)) {
        *r_shown &= x > -0.004 && x < 1.004;
      }
    }
  }
  return there.rgb;
}

double ColorPick::number(PickChannel c) const
{
  if (c == PickChannel::Lightness || c == PickChannel::LabA || c == PickChannel::LabB) {
    return lab[size_t(c) - size_t(PickChannel::Lightness)];
  }
  return channel(c) * number_max(c);
}

void ColorPick::number_set(PickChannel c, double value)
{
  channel_set(c, (value - number_min(c)) / (number_max(c) - number_min(c)));
}

std::string ColorPick::hex(bool with_alpha) const
{
  const auto byte = [](double x) { return int(std::lround(clamp01(x) * 255.0)); };
  char text[16];
  if (with_alpha && byte(alpha) < 255) {
    std::snprintf(text, sizeof(text), "#%02X%02X%02X%02X", byte(rgb[0]), byte(rgb[1]), byte(rgb[2]), byte(alpha));
  }
  else {
    std::snprintf(text, sizeof(text), "#%02X%02X%02X", byte(rgb[0]), byte(rgb[1]), byte(rgb[2]));
  }
  return text;
}

bool ColorPick::hex_set(const std::string &text, bool with_alpha)
{
  std::string digits;
  for (const char c : text) {
    if (std::isxdigit(static_cast<unsigned char>(c))) {
      digits += c;
    }
  }
  if (digits.size() == 3) {
    digits = {digits[0], digits[0], digits[1], digits[1], digits[2], digits[2]};
  }
  if (digits.size() != 6 && digits.size() != 8) {
    return false;
  }
  const auto part = [&](size_t i) { return double(std::strtol(digits.substr(i, 2).c_str(), nullptr, 16)) / 255.0; };
  /* (Two digits are a rounding of what a part is: with only the alpha's typed, the colour stays as it is.) */
  const std::string own = hex(false);
  if (!std::equal(own.begin() + 1, own.end(), digits.begin(), digits.begin() + 6,
                  [](char a, char b) { return std::tolower(static_cast<unsigned char>(a)) == std::tolower(static_cast<unsigned char>(b)); }))
  {
    rgb_set(part(0), part(2), part(4));
  }
  if (with_alpha) {
    const double to = digits.size() == 8 ? part(6) : 1.0;
    alpha = std::lround(std::clamp(alpha, 0.0, 1.0) * 255.0) == std::lround(to * 255.0) ? alpha : to;
  }
  return true;
}

Color color_taken(const Color &own, const Color &was, const Color &now, bool alpha_only)
{
  if (was == now && !alpha_only) {
    return now;
  }
  /* (Typed as hex it is `was` to the nearest whole 255th, in every part.) */
  const auto same = [](float a, float b) { return std::abs(a - b) <= 1e-6f; };
  const auto as_hex = [&](float a, float b) { return same(std::round(a * 255.0f) / 255.0f, b); };
  const auto all = [&](auto &&alike) { return alike(was.r, now.r) && alike(was.g, now.g) && alike(was.b, now.b); };
  return all(same) || all(as_hex) ? Color{own.r, own.g, own.b, now.a} : now;
}

void recent_colors_add(std::vector<std::string> &recent, const std::string &hex)
{
  std::erase(recent, hex);
  recent.insert(recent.begin(), hex);
  recent.resize(std::min(recent.size(), RECENT_COLORS));
}

}  // namespace oanim
