#pragma once

/* What the Traced engine (raster_traced.cc) reads at each stamp: a setting's dynamics, which of the tip's images and its
 * flips, and where a spray's particles go. Each takes its random numbers from `random` (a callable giving 0-1), drawing
 * only what it needs, one number after another from the line's stream. */

#include <algorithm>
#include <cmath>
#include <cstdint>
#include <cstdlib>
#include <cstring>
#include <sstream>
#include <string>
#include <vector>

#include "anim/timing_curve.hh"
#include "data/vector.hh"

namespace oanim {

/* What the dynamics read at a stamp: the pen's pressure, lean and speed (0-1) and how far it is out of a taper (0 at
 * its tip, 1 past it). The random input is drawn. */
struct BrushInputs {
  float pressure = 1.0f, tilt = 0.0f, speed = 0.0f, taper = 1.0f;
  /* The way the line goes (brush_direction_input), its own random number and how far along it the stamp is
   * (brush_distance_input), all 0-1: as a brush held still reads them until the line says. */
  float direction = 0.5f, line = 0.5f, distance = 0.0f;
  /* How far along the line the stamp is (pixels, from its start), for what wanders smoothly along it. */
  float along = 0.0f;
  /* The line's seed, `line`'s numbers made from it a setting at a time (raster_traced.cc). */
  uint32_t line_seed = 0;
};

/* The Direction input for a line going `dir` (radians, up the page a quarter turn): 0 up, 1 down, half sideways. */
inline float brush_direction_input(float dir)
{
  return 0.5f - 0.5f * std::sin(dir);
}

/* The Distance input `along` a line (`length` the way it runs over once, the same units). */
inline float brush_distance_input(BrushDistance mode, float along, float length)
{
  const float t = std::max(along, 0.0f) / std::max(length, 1e-6f);
  switch (mode) {
    case BrushDistance::Repeat:
      return t - std::floor(t);
    case BrushDistance::BackAndForth: {
      const float u = t - 2.0f * std::floor(t * 0.5f);
      return u <= 1.0f ? u : 2.0f - u;
    }
    default:
      return std::min(t, 1.0f);
  }
}

inline float brush_input_curve(const BrushInputDynamics &d, float x)
{
  x = std::clamp(x, 0.0f, 1.0f);
  return d.curve.empty() ? x : timing_progress(d.curve, x);
}

/* A setting's multiplier: over its inputs that are on, min + (max - min) x curve(input), the random one a number drawn
 * (only when on). With `r_random` the random input isn't one of the factors: it is returned there (-1 to 1, 0 when
 * off), for the colour changes. */
template<class Random>
float brush_dynamic(const BrushDynamics &d, const BrushInputs &in, Random &&random, float *r_random = nullptr)
{
  float f = 1.0f;
  const float values[BRUSH_INPUT_COUNT] = {in.pressure, in.tilt,      in.speed, 0.0f,
                                           in.taper,    in.direction, in.line,  in.distance};
  if (r_random) {
    *r_random = 0.0f;
  }
  for (int i = 0; i < BRUSH_INPUT_COUNT; i++) {
    const BrushInputDynamics &input = d.inputs[size_t(i)];
    if (!input.on) {
      continue;
    }
    if (BrushInput(i) == BrushInput::Random) {
      const float u = random();
      if (r_random) {
        *r_random = (2.0f * u - 1.0f) * (input.min + (input.max - input.min) * brush_input_curve(input, u));
        continue;
      }
      f *= input.min + (input.max - input.min) * brush_input_curve(input, u);
      continue;
    }
    f *= input.min + (input.max - input.min) * brush_input_curve(input, values[i]);
  }
  return f;
}

/* A List order's images (from 1 in the setting, from 0 here), separated by commas or spaces. */
inline std::vector<int> brush_tip_list(const std::string &text)
{
  std::vector<int> list;
  std::string spaced = text;
  std::replace(spaced.begin(), spaced.end(), ',', ' ');
  std::stringstream items(spaced);
  std::string item;
  while (items >> item) {
    const int k = std::atoi(item.c_str());
    if (k > 0) {
      list.push_back(k - 1);
    }
  }
  return list;
}

/* Whether a line of `count` images has none left for its `n`th stamp: an order that uses each once. */
inline bool brush_tip_images_done(const BrushSettings &b, int64_t n, int count)
{
  const BrushTipOrder order = BrushTipOrder(b.tip_order);
  return (order == BrushTipOrder::EachOnce || order == BrushTipOrder::EachOnceRandom) &&
         n >= std::max(count, 1);
}

/* Which of `count` images the `n`th stamp uses, by the brush's order (BrushTipOrder); `list` is the List's, or
 * EachOnceRandom's order for the line. */
template<class Random>
int brush_tip_image(const BrushSettings &b, int64_t n, int count, const std::vector<int> &list, Random &&random)
{
  count = std::max(count, 1);
  n = std::max<int64_t>(n, 0);
  switch (BrushTipOrder(b.tip_order)) {
    case BrushTipOrder::InTurn:
      return int(n % count);
    case BrushTipOrder::BackAndForth: {
      const int64_t period = std::max<int64_t>(2 * count - 2, 1);
      const int64_t k = n % period;
      return int(k < count ? k : period - k);
    }
    case BrushTipOrder::HoldLast:
    case BrushTipOrder::OnceHoldLast:
    case BrushTipOrder::EachOnce:
      return int(std::min<int64_t>(n, count - 1));
    case BrushTipOrder::Random:
      return count > 1 ? std::min(int(random() * float(count)), count - 1) : 0;
    case BrushTipOrder::List:
    case BrushTipOrder::EachOnceRandom:
      return list.empty() ? int(n % count) : std::clamp(list[size_t(n % int64_t(list.size()))], 0, count - 1);
  }
  return 0;
}

/* Whether the `n`th stamp is mirrored on an axis whose flip is `mode` (BrushFlip). */
template<class Random>
bool brush_tip_flip(int mode, int64_t n, Random &&random)
{
  switch (BrushFlip(mode)) {
    case BrushFlip::Always:
      return true;
    case BrushFlip::Random:
      return random() < 0.5f;
    case BrushFlip::Alternate:
      return (n & 1) != 0;
    default:
      return false;
  }
}

/* Spray's Fixed Places (BrushSettings::spray_places): each particle's place in the stamp's radius from its middle,
 * before the stamp turns; empty when they are off or none are given. */
inline std::vector<float2> brush_spray_places(const BrushSettings &b)
{
  std::vector<float2> out;
  if (!b.spray_fixed) {
    return out;
  }
  const char *s = b.spray_places.c_str();
  while (*s && out.size() < 1000) {
    char *end = nullptr;
    const float x = std::strtof(s, &end);
    if (end == s || *end != ',') {
      break;
    }
    s = end + 1;
    const float y = std::strtof(s, &end);
    if (end == s) {
      break;
    }
    if (std::isfinite(x) && std::isfinite(y)) {
      out.push_back({x, y});
    }
    s = end;
    while (*s == ';' || *s == ' ') {
      s++;
    }
  }
  return out;
}

/* Scattering's Bias (`b`, -1 to 1; Spray's Deviation is brush_spray_reach): how far out from the middle a stamp lands,
 * as a share of the reach, from a uniform number `u` (0-1), in a disc (`dims` 2) or along a line across the stroke
 * (`dims` 1).
 *
 * Even over the disc's area, the share is sqrt(u) (the inverse of its distribution, P(share < x) = x^2); in general
 * share = u^e gives P(share < x) = x^(1/e), a density over the area of x^(1/e - 2). So the bias only moves the power:
 * e = g / dims with g = 1 + b below 0 (down to 0 at -1: every stamp on the rim, "as far out as they go") and 1 + 3b above
 * (4 at +1: a density of x^-1.5 over the disc, packed toward the middle, half of them within a sixteenth of its area,
 * yet some still reaching the rim). At 0 it is u^(1/dims): even over the disc, or along the line. */
inline float brush_spray_share(float b, float u, int dims = 2)
{
  b = std::isfinite(b) ? std::clamp(b, -1.0f, 1.0f) : 0.0f;
  const float g = b < 0.0f ? 1.0f + b : 1.0f + 3.0f * b;
  if (g <= 0.0f) {
    return 1.0f;
  }
  return std::pow(std::clamp(u, 0.0f, 1.0f), g / float(std::max(dims, 1)));
}

/* Spray Deviation (`b`, -1 to 1): how far out in the brush's circle a spray particle lands, as a share of its radius,
 * from a uniform number `u` (0-1) and, drawn in toward the middle only, a second one (`more`, called once then).
 *
 * At 0 the share is sqrt(u), even over the circle's area. Below 0 each particle is pushed out toward the rim by -b of
 * the way left to it, so at -1 every one is on the rim. Above 0 each is drawn in by a second number v to the power
 * k = b (3 + 2 b) / 5: at 1 the share is sqrt(u) v, a density along the radius falling straight from the middle to
 * none at the rim. Fitted to the reference's Spray Deviation ladder (-1, -0.5, 0, 0.5 and 1, the same numbers at each):
 * pushed out, every particle went exactly -b of the way to the rim; drawn in, the shares spread as sqrt(u) v^0.4 at
 * 0.5 and sqrt(u) v at 1 (their means within 1%, their distributions within sampling). */
template<class Random>
float brush_spray_reach(float b, float u, Random &&more)
{
  b = std::isfinite(b) ? std::clamp(b, -1.0f, 1.0f) : 0.0f;
  const float even = std::sqrt(std::clamp(u, 0.0f, 1.0f));
  if (b < 0.0f) {
    return even + (-b) * (1.0f - even);
  }
  if (b > 0.0f) {
    const float k = b * (3.0f + 2.0f * b) / 5.0f;
    return even * std::pow(std::clamp(float(more()), 0.0f, 1.0f), k);
  }
  return even;
}

/* --- The grain (the brush shader in gpu_device_gl.cc works it out the same way) --------------------------------- */

/* The steepest Contrast makes the grain's curve: a slope of 64, so at +100% the grain is all but a threshold (a 64th of
 * the way from dark to light is the whole step) without the slope going to infinity (1 / 0). */
inline constexpr float BRUSH_GRAIN_SLANT_MOST = 64.0f;
/* How far Brightness moves the grain's lightness, added after Contrast: half the setting. Fitted to the reference's
 * library brushes with grain (Brightness -0.8 to +0.75, Contrast -0.7 to 0, Normal, Multiply and Color Burn, depths
 * 0.5 to 1, each with its Brightness, Contrast, Depth, Invert and Mode reset alone): this lays their ink within 3% at
 * every pressure where scaling the lightness toward black or white (the curve before) laid 0.8 to 1.7 times it. */
inline constexpr float BRUSH_GRAIN_BRIGHTNESS_SHIFT = 0.5f;

/* What the grain takes away (0-1) where its picture's alpha is `alpha` (0-1): inverted with `invert`, then through the
 * grain's Brightness `brightness` and Contrast `contrast` (each -1 to 1). The brush shader's grain_taken in
 * gpu_device_gl.cc is its twin, word for word.
 *
 * Brightness and Contrast are a brightness-contrast curve applied to the grain's lightness, 1 less what it takes away
 * (the paper's light parts are where paint shows): Contrast turns it about its middle, by a slope of 1 + c below 0 and
 * 1 / (1 - c) above (1 at 0, flat at -1, steep at +1: here at most BRUSH_GRAIN_SLANT_MOST), and Brightness adds
 * BRUSH_GRAIN_BRIGHTNESS_SHIFT of it, after a Contrast below 0 but before one above, which steepens it as it does the
 * grain; the result held to 0-1. Measured on single stamps of an even strength, pixel by pixel (2026-12-22): Contrast
 * -70 to 50, Brightness -100 to 100 and the two together. So a lighter grain takes less away and a darker one
 * more, as the tooltips say, and at the ends of its range nothing or everything. `levels` (whether the line is the
 * Traced engine's, every line now) changes nothing: one curve for every line. */
inline float brush_grain_taken(float alpha, bool invert, float contrast, float brightness, bool levels)
{
  (void)levels;
  float t = std::clamp(invert ? 1.0f - alpha : alpha, 0.0f, 1.0f);
  const float b = BRUSH_GRAIN_BRIGHTNESS_SHIFT * (std::isfinite(brightness) ? std::clamp(brightness, -1.0f, 1.0f) : 0.0f);
  const float c = std::isfinite(contrast) ? std::clamp(contrast, -1.0f, 1.0f) : 0.0f;
  if (b == 0.0f && c == 0.0f) {
    return t;
  }
  const float light = c <= 0.0f ? (0.5f - t) * (1.0f + c) + 0.5f + b :
                                  (0.5f - t + b) / std::max(1.0f - c, 1.0f / BRUSH_GRAIN_SLANT_MOST) + 0.5f;
  t = 1.0f - light;
  return std::clamp(t, 0.0f, 1.0f);
}

/* Emphasize (Boost Contrast): what the paper takes pushed away from the grain's mean by ten times the depth, so a
 * grain that is mostly mid grey gets light and dark parts of its own ("a bolder grain"), all but a threshold at full
 * depth. Measured from recorded hook grids at depths 1/2 and 1. */
inline constexpr float BRUSH_GRAIN_EMPHASIZE = 10.0f;
/* Height's gain: an amount is worth ten times itself at full depth (in proportion at less) against the paper's depth
 * below its top, so a stamp of a tenth's amount just reaches the paper's deepest parts at full depth, fainter ones lay
 * only on its high ground, and a few stamps over one place fill it in. Measured from recorded strokes. */
inline constexpr float BRUSH_GRAIN_HEIGHT_GAIN = 10.0f;
/* Normal's lift: where the paper is light the amount is raised by half again (where it is dark, taken away evenly),
 * so the grain shows as a texture on solid paint too. Measured from recorded strokes. */
inline constexpr float BRUSH_GRAIN_NORMAL_LIFT = 0.5f;
/* Color Burn's least lightness to divide by: where the paper is (all but) black, paint within a 10000th of full is
 * burnt only part of the way, as recorded (a soft stroke's middle, a step or two short of full, came out 0.69 and 0.39
 * of full over black paper, not empty). An emphasised paper has no such least: where it takes everything, paint short
 * of full by however little is all gone (a line's soft middle at full pressure left its paper's holes white). */
inline constexpr float BRUSH_GRAIN_BURN_LEAST = 1e-4f;

/* The grain's mode (BrushGrainMode `mode`): what an amount `a` (0-1) comes to where the paper takes `t` away (0-1,
 * brush_grain_taken's) at the grain's depth `d` (0-1); `flow` the stamp's flow (the line's opacity for the whole stroke
 * printed once: at 70% the reference's paper took 0.7 where it took all, not 1),
 * with Emphasize (`emphasize`, the panel's Boost Contrast) about `mean`, the mean of the grain picture's alpha; 0-1.
 * Called by raster_traced.cc's grain_mode and _oanim.brush_grain_amount; the brush shader's grain_amount in
 * gpu_device_gl.cc is its twin, word for word.
 *
 * Each mode works on the amount as the backdrop, with the paper's lightness at this depth, s = 1 - k (k = t d what
 * the paper takes), as the source: so solid paint stays solid in the modes that keep a full backdrop full (Overlay,
 * Color Dodge, Color Burn), and the paper shows on the stroke's softer parts. The modes and the way round they work
 * were fitted to strokes recorded from settings and pixels alone:
 *   Normal      the amount raised where the paper is light and taken where it is dark, a (1/2 + s)
 *               (BRUSH_GRAIN_NORMAL_LIFT);
 *   Multiply    evenly, a s (W3C Compositing and Blending Level 1's multiply, https://www.w3.org/TR/compositing-1/);
 *   Subtract    the grain's dark parts subtracted, a - k: crisp where it is dark;
 *   Compare     no stronger than the paper lets the stamp be, min(a, s) (W3C's darken);
 *   Outline     the amount pushed away from the paper's own height, a + d (a - t): paint gathers where the stroke is
 *               stronger than the paper is deep, so a soft stroke's edges trace the grain;
 *   Overlay     W3C's overlay of the amount (backdrop) and s (source);
 *   Color Dodge W3C's color-dodge of the amount by s, a / k: brighter where the paper is light;
 *   Color Burn  W3C's color-burn of the amount by s: deeper where the paper is dark (s no less than
 *               BRUSH_GRAIN_BURN_LEAST);
 *   Hard Mix    the amount doubled less what the paper takes, 2 a - k: solid or empty but for a narrow ramp;
 *   Height      the paint piling up on the paper's high ground, BRUSH_GRAIN_HEIGHT_GAIN d a - flow (1 - t), held to
 *               the stamp's flow, so more with every stamp.
 * Normal, Overlay, Color Dodge and Hard Mix raise a soft amount even at depth 0 (the paper's lightness is 1 there) and
 * Height lays nothing at depth 0, as recorded.
 *
 * Emphasize takes what the paper takes as k = mean + BRUSH_GRAIN_EMPHASIZE d (t - mean), held to 0-1, in place of t d:
 * at the mean the paper takes as much as it is grey, and each side of it soon all or nothing. Most modes are the same
 * on that k (and an amount may come in past 1, brush_emphasised_tip); as recorded, Normal lifts by the mean in place of
 * BRUSH_GRAIN_NORMAL_LIFT, Subtract and Compare work with the stamp's flow (a - flow k, min(a, flow s)), Outline pushes
 * the amount itself away from a half by the same gain, 1/2 + BRUSH_GRAIN_EMPHASIZE d (a - 1/2) - flow k, and Height, on the paper's own height, isn't changed. */
inline float brush_grain_amount(int mode, float a, float t, float d, float flow, bool emphasize, float mean)
{
  a = std::max(a, 0.0f);
  t = std::clamp(t, 0.0f, 1.0f);
  d = std::clamp(d, 0.0f, 1.0f);
  flow = std::clamp(flow, 1e-6f, 1.0f);
  const float k = emphasize ? std::clamp(mean + BRUSH_GRAIN_EMPHASIZE * d * (t - mean), 0.0f, 1.0f) : t * d;
  const float s = 1.0f - k;
  /* Emphasize's share of the stamp's flow in Subtract, Compare and Outline. */
  const float held = emphasize ? flow : 1.0f;
  float r;
  switch (BrushGrainMode(mode)) {
    case BrushGrainMode::Normal:
      r = a * ((emphasize ? mean : BRUSH_GRAIN_NORMAL_LIFT) + s);
      break;
    case BrushGrainMode::Multiply:
    default:
      r = a * s;
      break;
    case BrushGrainMode::Subtract:
      r = a - held * k;
      break;
    case BrushGrainMode::Compare:
      r = std::min(a, held * s);
      break;
    case BrushGrainMode::Outline:
      r = emphasize ? 0.5f + BRUSH_GRAIN_EMPHASIZE * d * (a - 0.5f) - flow * k : a + d * (a - t);
      break;
    case BrushGrainMode::Overlay:
      r = a <= 0.5f ? 2.0f * a * s : 1.0f - 2.0f * (1.0f - a) * (1.0f - s);
      break;
    case BrushGrainMode::ColorDodge:
      r = a <= 0.0f ? 0.0f : s >= 1.0f ? 1.0f : std::min(1.0f, a / (1.0f - s));
      break;
    case BrushGrainMode::ColorBurn:
      r = a >= 1.0f               ? 1.0f :
          emphasize && !(s > 0.0f) ? 0.0f :
                                     1.0f - std::min(1.0f, (1.0f - a) / std::max(s, BRUSH_GRAIN_BURN_LEAST));
      break;
    case BrushGrainMode::HardMix:
      r = 2.0f * a - k;
      break;
    case BrushGrainMode::Height:
      r = std::min(BRUSH_GRAIN_HEIGHT_GAIN * d * a - flow * (1.0f - t), flow);
      break;
  }
  return std::clamp(r, 0.0f, 1.0f);
}

/* A soft Round tip with Edge Inside whose stamps each go through an emphasised paper has another falloff, eased evenly
 * from its middle to its edge (brush_emphasised_falloff) and this many times as strong, past full in its middle, so the
 * paper bites less there; 0 for any other brush. By its hardness, read from how much larger than its size it is drawn
 * (`given_size`: from 1.5 times, softest, to 1). Measured on the reference's lone stamps, pixel by pixel: where the paper
 * takes nothing they are the ease itself at hardnesses 1, 5, 10 and 20, and 1.10, 1.40, 1.93, 3.1 and 7.6 times it at 30,
 * 45, 60, 75 and 90, one over 1.3 times what the hardness leaves, at any size, Anti-aliasing and thickness; where it
 * takes all, what is past full is left. Without Emphasize, and in a line printed once, the tip keeps its own falloff. */
inline float brush_emphasised_tip(const BrushSettings &b)
{
  if (!b.edge_inside || b.name != BRUSH_ROUND_TIP || b.falloff != int(BrushFalloff::Custom) || !b.grain ||
      !b.grain_each_stamp || !b.grain_emphasize || !(b.given_size > 0.0f && b.given_size < 1.0f)) {
    return 0.0f;
  }
  const float hardness = std::clamp(3.0f - 2.0f / b.given_size, 0.0f, 0.99f);
  return std::max(1.0f, 1.0f / (1.3f * (1.0f - hardness)));
}
/* Its falloff, `t` of the way from the middle to the edge (the brush shader's traced_tip has it word for word). */
inline float brush_emphasised_falloff(float t)
{
  return t < 0.5f ? 1.0f - 2.0f * t * t : 2.0f * (1.0f - t) * (1.0f - t);
}

/* The mode a brush's grain draws by. */
inline int brush_grain_mode_drawn(const BrushSettings &b)
{
  return b.grain_mode;
}

/* A finished line's coverage in whole 255ths, cut down as the reference cuts it (lines with `edge_inside`): at
 * opacities of 5, 15 and 30% it lies at 12, 38 and 76 of 255 where rounding made 13, 38 and 77, and a flow of 1% at 2
 * where it made 3. BRUSH_LEVEL_SLACK: what a level read back from a half float may be short of itself. The composite
 * shader in gpu_device_gl.cc is its twin. */
inline constexpr float BRUSH_LEVEL_SLACK = 0.07f;
inline float brush_whole_level(float a)
{
  return std::floor(std::clamp(a, 0.0f, 1.0f) * 255.0f + BRUSH_LEVEL_SLACK) / 255.0f;
}

/* What Emphasize pushes the grain away from: the mean of its picture's alpha (RGBA bytes) and a step and a half of 255
 * more (an inverted grain's: 1 less it; Brightness and Contrast leave it as it is). Measured on two papers of mean
 * 0.4999, at Brightness -80 to 80, depths 0.2 to 1 and inverted: 0.506 in each, the slope ten times the depth. */
inline constexpr float BRUSH_GRAIN_PIVOT_OVER_MEAN = 1.5f / 255.0f;
inline float brush_grain_mean(const std::vector<uint8_t> &rgba)
{
  const size_t n = rgba.size() / 4;
  double sum = 0.0;
  for (size_t i = 0; i < n; i++) {
    sum += rgba[i * 4 + 3];
  }
  return n ? float(sum / double(n) / 255.0) + BRUSH_GRAIN_PIVOT_OVER_MEAN : 0.0f;
}

/* --- A line's blend mode (the brush shader's line_blend in gpu_device_gl.cc works it out the same way) ------------- */

inline float brush_q8(float v)
{
  return std::round(std::clamp(v, 0.0f, 1.0f) * 255.0f) / 255.0f;
}

inline float brush_lum(const float c[3])
{
  return 0.30f * c[0] + 0.59f * c[1] + 0.11f * c[2];
}

inline void brush_clip_color(float c[3])
{
  const float l = brush_lum(c), n = std::min({c[0], c[1], c[2]}), x = std::max({c[0], c[1], c[2]});
  for (int k = 0; k < 3; k++) {
    if (n < 0.0f) {
      c[k] = l + (c[k] - l) * l / std::max(l - n, 1e-6f);
    }
    if (x > 1.0f) {
      c[k] = l + (c[k] - l) * (1.0f - l) / std::max(x - l, 1e-6f);
    }
  }
}

inline void brush_set_lum(const float c[3], float l, float out[3])
{
  const float d = l - brush_lum(c);
  for (int k = 0; k < 3; k++) {
    out[k] = c[k] + d;
  }
  brush_clip_color(out);
}

inline float brush_sat_of(const float c[3])
{
  return std::max({c[0], c[1], c[2]}) - std::min({c[0], c[1], c[2]});
}

inline void brush_set_sat(const float c[3], float s, float out[3])
{
  const float mx = std::max({c[0], c[1], c[2]}), mn = std::min({c[0], c[1], c[2]});
  for (int k = 0; k < 3; k++) {
    out[k] = mx > mn ? (c[k] - mn) * s / (mx - mn) : 0.0f;
  }
}

/* A separable blend mode of base `b` and brush `s` (0-1), B(Cb, Cs) in W3C Compositing and Blending Level 1's terms
 * (https://www.w3.org/TR/compositing-1/, section 9.1): Darken, Multiply, Color Burn, Lighten, Screen, Color Dodge,
 * Overlay, Soft Light, Hard Light, Difference and Exclusion are its formulas. The ones it doesn't define are the
 * common formulas: Linear Burn, Subtract, Add, Vivid Light, Linear Light, Pin Light, Hard Mix (light where the two add
 * up to 1 or more) and Divide (white wherever it divides by 0).
 * Painting programs' own modes are ours, each fitted to strokes recorded from settings and pixels alone:
 *   Glow Dodge  the brush dodged by the base, s / (1 - b) (Color Dodge the other way round): the brush's colour
 *               glowing brighter the brighter the base, and black where the brush is black;
 *   Add (Glow)  Add's colour, b + s; it differs from Add in how a line is laid on (brush_put_down).
 * Glow Dodge here is a layer's; a line's is Color Dodge of its faded colour (brush_put_down). Dark Burn and Light Burn,
 * lines' only, don't take the brush's colour at all (brush_put_down). */
inline float brush_blend_channel(BrushBlend mode, float b, float s)
{
  switch (mode) {
    case BrushBlend::Darken:
      return std::min(b, s);
    case BrushBlend::Multiply:
      return b * s;
    case BrushBlend::ColorBurn:
      return b >= 1.0f ? 1.0f : s <= 0.0f ? 0.0f : 1.0f - std::min(1.0f, (1.0f - b) / s);
    case BrushBlend::LinearBurn:
      return std::max(0.0f, b + s - 1.0f);
    case BrushBlend::Subtract:
      return std::max(0.0f, b - s);
    case BrushBlend::Lighten:
      return std::max(b, s);
    case BrushBlend::Screen:
      return 1.0f - (1.0f - b) * (1.0f - s);
    case BrushBlend::ColorDodge:
      return b <= 0.0f ? 0.0f : s >= 1.0f ? 1.0f : std::min(1.0f, b / (1.0f - s));
    case BrushBlend::GlowDodge:
      return s <= 0.0f ? 0.0f : b >= 1.0f ? 1.0f : std::min(1.0f, s / (1.0f - b));
    case BrushBlend::AddGlow:
      return std::min(1.0f, b + s);
    case BrushBlend::Add:
      return std::min(1.0f, b + s);
    case BrushBlend::Overlay:
      return b < 0.5f ? 2.0f * b * s : 1.0f - 2.0f * (1.0f - b) * (1.0f - s);
    case BrushBlend::SoftLight: {
      if (s <= 0.5f) {
        return b - (1.0f - 2.0f * s) * b * (1.0f - b);
      }
      const float d = b <= 0.25f ? ((16.0f * b - 12.0f) * b + 4.0f) * b : std::sqrt(b);
      return b + (2.0f * s - 1.0f) * (d - b);
    }
    case BrushBlend::HardLight:
      return s < 0.5f ? 2.0f * b * s : 1.0f - 2.0f * (1.0f - b) * (1.0f - s);
    case BrushBlend::VividLight:
      return s < 0.5f ? brush_blend_channel(BrushBlend::ColorBurn, b, 2.0f * s)
                      : brush_blend_channel(BrushBlend::ColorDodge, b, 2.0f * (s - 0.5f));
    case BrushBlend::LinearLight:
      return std::clamp(b + 2.0f * s - 1.0f, 0.0f, 1.0f);
    case BrushBlend::PinLight:
      return s < 0.5f ? std::min(b, 2.0f * s) : std::max(b, 2.0f * s - 1.0f);
    case BrushBlend::HardMix:
      /* 1 or more: two 8-bit values adding up to 255 count (the float sum may come a hair under 1). */
      return b + s >= 1.0f - 1e-5f ? 1.0f : 0.0f;
    case BrushBlend::Difference:
      return std::abs(b - s);
    case BrushBlend::Exclusion:
      return b + s - 2.0f * b * s;
    case BrushBlend::Divide:
      return s <= 0.0f ? 1.0f : std::min(1.0f, b / s);
    default:
      return s;
  }
}

/* A blend mode of base `b` and brush `s` (RGB, 0-1) into `out`: Hue, Saturation, Color and Brightness (W3C's
 * luminosity) are W3C Compositing and Blending Level 1's non-separable modes (section 9.2, its Lum, ClipColor, SetLum,
 * Sat and SetSat above). Darker Color and Lighter Color take whichever whole colour is darker or lighter by W3C's Lum,
 * the base where they tie;
 * every other mode channel by channel (brush_blend_channel). */
inline void brush_blend_color(BrushBlend mode, const float b[3], const float s[3], float out[3])
{
  switch (mode) {
    case BrushBlend::DarkerColor:
    case BrushBlend::LighterColor: {
      const float lb = brush_lum(b), ls = brush_lum(s);
      const bool brush = mode == BrushBlend::DarkerColor ? ls < lb : ls > lb;
      for (int k = 0; k < 3; k++) {
        out[k] = brush ? s[k] : b[k];
      }
      return;
    }
    case BrushBlend::Hue: {
      float t[3];
      brush_set_sat(s, brush_sat_of(b), t);
      brush_set_lum(t, brush_lum(b), out);
      return;
    }
    case BrushBlend::Saturation: {
      float t[3];
      brush_set_sat(b, brush_sat_of(s), t);
      brush_set_lum(t, brush_lum(b), out);
      return;
    }
    case BrushBlend::Color:
      brush_set_lum(s, brush_lum(b), out);
      return;
    case BrushBlend::Brightness:
      brush_set_lum(b, brush_lum(s), out);
      return;
    default:
      for (int k = 0; k < 3; k++) {
        out[k] = brush_blend_channel(mode, b[k], s[k]);
      }
  }
}

/* Whether blend mode `mode` keeps the pixel's alpha (brush_put_down): the modes that can only work on paint already
 * there, which lay nothing over a transparent pixel. */
inline bool brush_blend_keeps_alpha(BrushBlend mode)
{
  switch (mode) {
    case BrushBlend::ColorBurn:
    case BrushBlend::DarkerColor:
    case BrushBlend::Lighten:
    case BrushBlend::Screen:
    case BrushBlend::ColorDodge:
    case BrushBlend::GlowDodge:
    case BrushBlend::Add:
    case BrushBlend::AddGlow:
    case BrushBlend::LighterColor:
    case BrushBlend::Overlay:
    case BrushBlend::SoftLight:
    case BrushBlend::VividLight:
    case BrushBlend::LinearLight:
    case BrushBlend::PinLight:
    case BrushBlend::HardMix:
    case BrushBlend::Hue:
    case BrushBlend::Saturation:
    case BrushBlend::Color:
    case BrushBlend::Divide:
    case BrushBlend::DarkBurn:
    case BrushBlend::LightBurn:
      return true;
    default:
      return false;
  }
}

/* How far Dark Burn and Light Burn move the paint at full opacity (brush_put_down). */
inline constexpr float BRUSH_BURN_STEP = 0.25f;

/* A pixel of the layer (`px`, premultiplied RGBA 0-1, changed in place) with the stroke put down over it by its blend
 * mode `mode`: `cover` the stroke's coverage there (0-1, before the line's opacity), `opacity` the line's opacity
 * (0-1), `color` its colour there (RGB 0-1, not premultiplied). Called by raster_stamps_paint in raster_traced.cc;
 * LINE_BLEND_FRAGMENT_SHADER in gpu_device_gl.cc is its twin, word for word.
 *
 * The layer is 8-bit: the stroke comes to it as an 8-bit picture (its alpha, the coverage times the opacity, and its
 * colour each rounded to a 255th, brush_q8), the pixel's straight colour and alpha are read as 8-bit values too, and
 * the pixel it makes is kept in 255ths (each premultiplied channel rounded), so a layer painted over and over never
 * holds more than a byte's worth, as it would saved.
 *
 * With as the stroke's alpha, Cs its colour, ab the pixel's alpha and Cb its colour (cb premultiplied), each mode
 * fitted to strokes recorded from settings and pixels alone (2026-12-22: every mode by two colours, one of them at half
 * opacity too, over light, dark, strong and half see-through paint and over nothing, all within 2 of 255):
 *   the modes that keep the pixel's alpha (brush_blend_keeps_alpha): the pixel's own colour taken toward the blend
 *     B(Cb, Cs) by as, its alpha as it was: over a transparent pixel they lay nothing. Among them,
 *     Glow Dodge and Add (Glow) fade the brush's colour by as and then lay the blend whole, B(Cb, as Cs), Glow Dodge's
 *       by Color Dodge: at full opacity they are Color Dodge and Add, at less they glow stronger;
 *     Dark Burn and Light Burn take from the paint, or add to it, the same amount in every channel whatever the brush's
 *       colour, BRUSH_BURN_STEP as^2;
 *   every other mode from Normal to Brightness: the blend of the pixel as it shows over white paper, Cw = ab Cb + 1 -
 *     ab (Brightness of the pixel's own colour, where it has any), laid over the pixel by source-over (Porter and Duff,
 *     "Compositing Digital Images", SIGGRAPH 1984), co = as B(Cw, Cs) + (1 - as) cb and ao = as + ab (1 - as): over a
 *     transparent pixel a mode paints as if over white (Multiply and Darken as Normal, Subtract and Difference the
 *     colour's inverse);
 *   Erase: Porter-Duff's destination-out: the pixel times 1 - as, paint taken away;
 *   Behind: Porter-Duff's destination-over: the stroke under what is there, showing only through what isn't opaque;
 *   Replace Alpha: the pixel's straight colour taken toward the stroke's and its alpha toward the line's opacity, both
 *     by the coverage, so where the stroke covers fully the pixel is exactly as see-through as its opacity says;
 *   Compare Density: the denser wins, the stroke where they tie: where the pixel's alpha is above the stroke's it is
 *     left alone, elsewhere it becomes the stroke;
 *   Erase by Compare: the pixel's alpha cut to no more than 1 - as, its colour kept: it takes away only as much as
 *     the stroke is stronger than what is left, so going over a place again at the same strength erases no further. */
inline void brush_put_down(BrushBlend mode, float cover, float opacity, const float color[3], float px[4])
{
  /* `cover` may pass 1 where something added to the stroke's alpha after its opacity (the water edge): the stroke's
   * alpha is the product, clamped. */
  cover = std::max(cover, 0.0f);
  opacity = std::clamp(opacity, 0.0f, 1.0f);
  const float as = brush_q8(cover * opacity);
  /* Nothing laid at all (as a line's own picture holds nothing there, the shader's case): the pixel as it is, whatever
   * the mode. */
  if (as <= 0.0f) {
    return;
  }
  const float cs[3] = {brush_q8(color[0]), brush_q8(color[1]), brush_q8(color[2])};
  const float ab = std::clamp(px[3], 0.0f, 1.0f), ab8 = brush_q8(ab);
  /* The pixel's straight colour, as 8-bit values. */
  float cb[3] = {0.0f, 0.0f, 0.0f};
  if (ab > 0.0f) {
    for (int k = 0; k < 3; k++) {
      cb[k] = brush_q8(px[k] / ab);
    }
  }
  switch (mode) {
    case BrushBlend::Erase:
      for (int k = 0; k < 4; k++) {
        px[k] *= 1.0f - as;
      }
      break;
    case BrushBlend::Behind:
      for (int k = 0; k < 3; k++) {
        px[k] += (1.0f - ab) * as * cs[k];
      }
      px[3] = ab + (1.0f - ab) * as;
      break;
    case BrushBlend::ReplaceAlpha: {
      const float c = brush_q8(std::min(cover, 1.0f)), o = brush_q8(opacity);
      if (c <= 0.0f) {
        return;
      }
      px[3] = brush_q8(ab + (o - ab) * c);
      for (int k = 0; k < 3; k++) {
        px[k] = (cb[k] + (cs[k] - cb[k]) * c) * px[3];
      }
      break;
    }
    case BrushBlend::CompareDensity:
      if (as < ab8) {
        return;
      }
      for (int k = 0; k < 3; k++) {
        px[k] = cs[k] * as;
      }
      px[3] = as;
      break;
    case BrushBlend::EraseByCompare: {
      const float most = 1.0f - as;
      if (ab <= most) {
        return;
      }
      const float keep = ab > 0.0f ? most / ab : 0.0f;
      for (int k = 0; k < 4; k++) {
        px[k] *= keep;
      }
      break;
    }
    default: {
      float mixed[3];
      if (brush_blend_keeps_alpha(mode)) {
        if (ab <= 0.0f) {
          return;
        }
        float w = as;
        if (mode == BrushBlend::GlowDodge || mode == BrushBlend::AddGlow) {
          const float faded[3] = {cs[0] * as, cs[1] * as, cs[2] * as};
          brush_blend_color(mode == BrushBlend::GlowDodge ? BrushBlend::ColorDodge : mode, cb, faded, mixed);
          w = 1.0f;
        }
        else if (mode == BrushBlend::DarkBurn || mode == BrushBlend::LightBurn) {
          const float step = (mode == BrushBlend::DarkBurn ? -BRUSH_BURN_STEP : BRUSH_BURN_STEP) * as * as;
          for (int k = 0; k < 3; k++) {
            mixed[k] = cb[k] + step;
          }
          w = 1.0f;
        }
        else {
          brush_blend_color(mode, cb, cs, mixed);
        }
        for (int k = 0; k < 3; k++) {
          px[k] = (cb[k] + (std::clamp(mixed[k], 0.0f, 1.0f) - cb[k]) * w) * ab;
        }
        px[3] = ab;
        break;
      }
      float under[3];
      for (int k = 0; k < 3; k++) {
        /* 1 less the paint's darkness: exactly 1 where the paint is white, so the modes' tests for white hold. */
        under[k] = mode == BrushBlend::Brightness && ab > 0.0f ? cb[k] :
                                                                 std::clamp(1.0f - ab8 * (1.0f - cb[k]), 0.0f, 1.0f);
      }
      brush_blend_color(mode, under, cs, mixed);
      for (int k = 0; k < 3; k++) {
        px[k] = as * std::clamp(mixed[k], 0.0f, 1.0f) + (1.0f - as) * px[k];
      }
      px[3] = as + ab * (1.0f - as);
      break;
    }
  }
  px[3] = brush_q8(px[3]);
  for (int k = 0; k < 3; k++) {
    px[k] = std::min(brush_q8(px[k]), px[3]);
  }
}

/* Whether brush_put_down's outcome in `mode` is what is there with something laid over it (source-over of the blended
 * colour: Normal to Divide, but for the modes that keep the pixel's alpha), so a picture already showing what is there
 * takes the line's change laid Normally over it. Not Erase, Behind, Replace Alpha, Compare Density, Erase by Compare or
 * the modes that keep the pixel's alpha, which take from what is there, go under it or change it in place. */
inline bool brush_blend_lays_over(int mode)
{
  return mode < int(BrushBlend::Erase) && !brush_blend_keeps_alpha(BrushBlend(mode));
}

/* A mixing stamp's own paint's share, `own` as set (1 less what it takes up), with what it takes up times `pickup` (the
 * Pickup dynamics: how hard the pen pressed). */
inline float brush_own_paint(float own, float pickup)
{
  const float take = 1.0f - std::clamp(own, 0.0f, 1.0f);
  return std::clamp(1.0f - take * std::max(pickup, 0.0f), 0.0f, 1.0f);
}

/* RGB (as sRGB's primaries) to LMS cone responses: the Hunt-Pointer-Estevez matrix (XYZ to LMS; R. W. G. Hunt, "The Reproduction of
 * Colour", 6th ed., 2004, and M. D. Fairchild, "Color Appearance Models", 3rd ed., 2013, section 9.2) with its rows
 * scaled so D65 white comes to L = M = S = 1, after sRGB's primaries to XYZ (IEC 61966-2-1, D65). Every entry of the
 * product is positive, so every sRGB colour has cone responses of 0 or more. BRUSH_LMS_TO_RGB is its inverse. */
inline constexpr float BRUSH_RGB_TO_LMS[3][3] = {{0.31398999f, 0.63951249f, 0.04649751f},
                                                 {0.15537733f, 0.75791850f, 0.08670417f},
                                                 {0.01775658f, 0.10946796f, 0.87277546f}};
inline constexpr float BRUSH_LMS_TO_RGB[3][3] = {{5.47221589f, -4.64181289f, 0.16959699f},
                                                 {-1.12524268f, 2.29309821f, -0.16785553f},
                                                 {0.02980167f, -0.19317460f, 1.16337293f}};

/* Cone mixing (brush_mix): the power its responses are averaged at and the little added to each first. */
inline constexpr float BRUSH_PIGMENT_POWER = 0.1242f;
inline constexpr float BRUSH_PIGMENT_FLOOR = 0.000689f;

/* Pigment Light's curve, on a stored channel (0-1): the form of sRGB's own (IEC 61966-2-1), ((v + a) / (1 + a))^g with
 * a straight line below BRUSH_PIGMENT_TOE, where the two meet. Nothing at 0 (g 1, a 0), g and a grow evenly with it, and
 * at 40% it is sRGB's curve, g 2.4 and a 0.055, so the mixing is in linear light there. */
inline constexpr float BRUSH_PIGMENT_LIGHT = 3.5f;
inline constexpr float BRUSH_PIGMENT_OFFSET = 0.1375f;
inline constexpr float BRUSH_PIGMENT_TOE = BRUSH_PIGMENT_OFFSET / BRUSH_PIGMENT_LIGHT;

struct BrushPigmentLight {
  float g = 1.0f, a = 0.0f, toe = 0.0f;  // the curve's exponent and offset, and what it is where the line ends
  explicit BrushPigmentLight(float light)
  {
    light = std::clamp(light, 0.0f, 1.0f);
    g = 1.0f + BRUSH_PIGMENT_LIGHT * light;
    a = BRUSH_PIGMENT_OFFSET * light;
    toe = std::pow((BRUSH_PIGMENT_TOE + a) / (1.0f + a), g);
  }
  float in(float v) const
  {
    return !(g > 1.0f)            ? v :
           v < BRUSH_PIGMENT_TOE  ? v * (toe / BRUSH_PIGMENT_TOE) :
                                    std::pow((v + a) / (1.0f + a), g);
  }
  float out(float v) const
  {
    return !(g > 1.0f) ? v :
           v < toe     ? v * (BRUSH_PIGMENT_TOE / toe) :
                         std::pow(v, 1.0f / g) * (1.0f + a) - a;
  }
};

/* A straight RGB colour (0-1) as cone mixing averages it (brush_mix): each cone's response with BRUSH_PIGMENT_FLOOR
 * added, to BRUSH_PIGMENT_POWER. Weighted means of these, taken back by brush_pigment_out, are the colours mixed, so
 * many colours are averaged (a blur, the paint a brush carries) by turning each once. */
inline void brush_pigment_in(float light, const float rgb[3], float out[3])
{
  const BrushPigmentLight curve(light);
  float lifted[3];
  for (int c = 0; c < 3; c++) {
    lifted[c] = curve.in(std::clamp(rgb[c], 0.0f, 1.0f));
  }
  for (int k = 0; k < 3; k++) {
    out[k] = std::pow(BRUSH_PIGMENT_FLOOR + BRUSH_RGB_TO_LMS[k][0] * lifted[0] + BRUSH_RGB_TO_LMS[k][1] * lifted[1] +
                          BRUSH_RGB_TO_LMS[k][2] * lifted[2],
                      BRUSH_PIGMENT_POWER);
  }
}

/* brush_pigment_in taken back: straight RGB, each channel clamped to 0-1. */
inline void brush_pigment_out(float light, const float in[3], float rgb[3])
{
  const BrushPigmentLight curve(light);
  float m[3];
  for (int k = 0; k < 3; k++) {
    m[k] = std::pow(std::max(in[k], 0.0f), 1.0f / BRUSH_PIGMENT_POWER) - BRUSH_PIGMENT_FLOOR;
  }
  for (int c = 0; c < 3; c++) {
    rgb[c] = curve.out(std::clamp(
        BRUSH_LMS_TO_RGB[c][0] * m[0] + BRUSH_LMS_TO_RGB[c][1] * m[1] + BRUSH_LMS_TO_RGB[c][2] * m[2], 0.0f, 1.0f));
  }
}

/* `a` and `b` (straight RGB, 0-1) mixed by weights `wa` and `wb` (0 or more), into `out` (0-1). No weight on `b` (or
 * none at all) gives `a`.
 *
 * Without `cone` (Mix Colors In Standard): the weighted mean of the colours as stored.
 *
 * With `cone` (Pigment): as the eye's cones see them. Each colour, as stored through Pigment Light's curve
 * (BrushPigmentLight), is taken to LMS cone responses (BRUSH_RGB_TO_LMS), and the responses are averaged as a
 * weighted power mean of what a little was added to, M + f = (wa (a + f)^p + wb (b + f)^p)^(1/p) per cone (p
 * BRUSH_PIGMENT_POWER, f BRUSH_PIGMENT_FLOOR, so black still mixes), then taken back. Fitted to the reference's
 * pigment mixing: fourteen pairs of colours mixed from one to the other at its Pigment Light 0, 1, 2 and 3 of 10
 * (the matrix, left free, came out as the published one, and the curve's growth as 0.351 and 0.0142 a step, sRGB's
 * being 0.35 and 0.01375), 0.9 to 1.3 levels of 255 off; without the curve's straight foot it was 1.3 to 2.5, and
 * lone stamps of paint a little off black came out too dark on white. Black and white halfway come out nearly black
 * (0.05), red into white goes through orange, blue and yellow make green: darker and less washed out than RGB's
 * mean, the way paints mix, a dark paint taking over.
 *
 * More Pigment Light mixes brighter. A power mean lies between the two responses for any p (G. H. Hardy, J. E.
 * Littlewood and G. Polya, "Inequalities", 1934, chapter II), so a colour mixed with itself stays itself. Out of
 * sRGB's range after (a mix of saturated colours can be), each channel is clamped. */
inline void brush_mix(bool cone, float light, const float a[3], float wa, const float b[3], float wb, float out[3])
{
  wa = std::max(wa, 0.0f);
  const float sum = wa + wb;
  if (!(sum > 0.0f) || !(wb > 0.0f)) {
    std::memcpy(out, a, sizeof(float) * 3);
    return;
  }
  const float t = wb / sum;
  if (!cone) {
    for (int c = 0; c < 3; c++) {
      out[c] = a[c] + (b[c] - a[c]) * t;
    }
    return;
  }
  float ma[3], mb[3];
  brush_pigment_in(light, a, ma);
  brush_pigment_in(light, b, mb);
  for (int k = 0; k < 3; k++) {
    ma[k] += (mb[k] - ma[k]) * t;
  }
  brush_pigment_out(light, ma, out);
}

inline void brush_mix(const BrushSettings &b, const float a[3], float wa, const float c[3], float wc, float out[3])
{
  brush_mix(b.mix_space == int(BrushMixSpace::Cone), b.mix_light, a, wa, c, wc, out);
}

}  // namespace oanim
