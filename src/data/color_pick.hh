#pragma once

/* The colour a colour picker works on: one colour held as HSV, RGB and Lab at once, so a slider dragged to an end and back
 * loses nothing (a grey keeps the hue it had, a Lab number past what a screen shows stays as set). Its drawing is in
 * editors/color_picker.*. */

#include <array>
#include <string>
#include <vector>

#include "core/math.hh"

namespace oanim {

enum class PickChannel { Hue, Saturation, Value, Red, Green, Blue, Lightness, LabA, LabB, Alpha };

struct ColorPick {
  std::array<double, 3> hsv = {0.0, 0.0, 0.0};
  std::array<double, 3> rgb = {0.0, 0.0, 0.0};
  /* CIE L*a*b* under D50, from sRGB, as image editors and CSS have it: L 0-100, a and b about -128 to 127. */
  std::array<double, 3> lab = {0.0, 0.0, 0.0};
  double alpha = 1.0;

  void rgb_set(double r, double g, double b);
  void hsv_set(double h, double s, double v);
  /* A channel as a slider has it, 0 to 1 across its range. */
  double channel(PickChannel c) const;
  void channel_set(PickChannel c, double t);
  /* The colour there would be with that channel at `t`. `r_shown` (optional): whether a screen can show it; the nearest it
   * can is what is given. */
  std::array<double, 3> with_channel(PickChannel c, double t, bool *r_shown = nullptr) const;
  /* As its number field has it (degrees, percents, 0-255, Lab's own numbers), and the ends of that range. */
  double number(PickChannel c) const;
  void number_set(PickChannel c, double value);
  static double number_min(PickChannel c);
  static double number_max(PickChannel c);

  /* "#RRGGBB", with the alpha after it where there is some to see through. */
  std::string hex(bool with_alpha = true) const;
  /* Reads three, six or eight hex digits (others left out; without an alpha it is opaque). False: not a colour, left as it
   * was. */
  bool hex_set(const std::string &text, bool with_alpha = true);
};

std::array<double, 3> color_hsv_to_rgb(double h, double s, double v);
std::array<double, 3> color_rgb_to_lab(const std::array<double, 3> &rgb);
/* Past 0 to 1 where a screen can't show it. */
std::array<double, 3> color_lab_to_rgb(const std::array<double, 3> &lab);

/* What the colour `own` of something else picked becomes as the one shown goes from `was` to `now`: with only its Alpha changed,
 * each keeps its colour. The same colour given again is given to them all, but by its Alpha alone (`alpha_only`). */
Color color_taken(const Color &own, const Color &was, const Color &now, bool alpha_only = false);

/* The last colours picked, as hex, newest first, each once. */
inline constexpr size_t RECENT_COLORS = 12;
void recent_colors_add(std::vector<std::string> &recent, const std::string &hex);

}  // namespace oanim
