/* The Traced engine on raster layers: a stroke is the line through the pen's own samples, stamped as it goes.
 *
 * The path is a centripetal Catmull-Rom spline through the samples, a cubic Bezier from each to the next, from exactly
 * the first to exactly the last, split at Sharpen Corners' corners (path_pieces). Stamps are laid by length along each
 * piece, measured over as many chords as keep it within a tenth of a pixel of the curve (piece_steps), the
 * distance left over carried on to the next piece, and the step to the next stamp worked out from each stamp's own
 * radius. Every input (pressure, tilt, speed, the taper) runs
 * linearly along each piece and goes through the brush's dynamics at each stamp; the random numbers come from one
 * stream per stroke, drawn in a fixed order, so a stroke painted again gives the same stamps.
 *
 * Each stroke builds up in a coverage buffer of its own, 16 bits a pixel: each stamp takes a pixel toward the stamp's
 * cap (its opacity's dynamics) by its amount there (tip x flow), or with Light Glaze to the stronger of the two. The
 * line's opacity is applied once, as the finished stroke is put down on the layer by its Blend Mode in 8-bit values,
 * so overlapping stamps never pass it.
 *
 * While drawing, the stamps that came out the same as the last time are settled into a buffer of their own, and only
 * the end is stamped again over a copy of it, so a long stroke stays quick to paint. */

#include "gpu/line_art.hh"
#include "gpu/raster_paint.hh"
#include "gpu/traced_line.hh"

#include <algorithm>
#include <array>
#include <atomic>
#include <bit>
#include <cmath>
#include <cstring>
#include <limits>
#include <map>
#include <memory>
#include <mutex>
#include <sstream>
#include <unordered_map>

#include "anim/timing_curve.hh"
#include "assets/brushes.hh"
#include "gpu/brush_dynamics.hh"
#include "core/parallel.hh"
#include "core/profile.hh"
#include "data/layer.hh"
#include "data/line_end_clear.hh"
#include "data/raster_mask.hh"
#include "data/vector.hh"

namespace oanim {

static constexpr int T = RASTER_TILE;
/* A tile's rows are painted in bands side by side (each pixel takes its stamps in order whichever rows go together): the
 * few tiles a line's new end reaches would otherwise keep a thread or two busy. */
static constexpr int BAND = 32;
static constexpr size_t BANDS = size_t(T / BAND);
static_assert(T % BAND == 0);
/* Full coverage in the stroke's buffer (Buffer::a): 15-bit fixed point (value / 32768), each stamp's step rounded down
 * (paint_stamp), as strokes recorded from settings and pixels alone build up: a soft stroke's middle comes within a
 * step or two of full and stays there (no stamp but one laying all of its cap there reaches it), which shows where the
 * grain's Color Burn divides by a nearly white paper's darkness. A step of 1/32768 is 128 times finer than the 8-bit
 * layer the stroke is put down on, so a glaze of many faint stamps builds up smoothly to its cap: a stamp is lost only
 * where it would add under one step (within 1/32768 / amount of the cap, a 5th of a 255th even at a flow of 0.02), and
 * a tile's coat is half the size floats would make it (a long line's few hundred tiles held twice over while drawn). */
static constexpr int FULL = 32768;
/* The most stamps a stroke lays (a guard against a line millions of pixels long). */
static constexpr size_t MOST_STAMPS = 4000000;

/* --- The tip's pictures -------------------------------------------------------------------------------------------- */

/* A tip image's coverage and colour (levels[0]), and any smaller copies made of it for stamps drawn small (tip_of),
 * each half the one before. */
struct TracedTip {
  struct Level {
    int w = 0, h = 0;
    /* Coverage 0-1, and unpremultiplied colour, rows from the top. */
    std::vector<float> a, rgb;
  };
  std::vector<Level> levels;
};

static std::shared_ptr<const TracedTip> tip_of(const BrushImage &image)
{
  auto tip = std::make_shared<TracedTip>();
  TracedTip::Level l0;
  l0.w = std::max(image.width, 1);
  l0.h = std::max(image.height, 1);
  const size_t n = size_t(l0.w) * size_t(l0.h);
  l0.a.assign(n, 0.0f);
  l0.rgb.assign(n * 3, 1.0f);
  if (image.rgba.size() >= n * 4) {
    for (size_t i = 0; i < n; i++) {
      const float a = image.rgba[i * 4 + 3] / 255.0f;
      l0.a[i] = a;
      if (a > 0.0f) {
        for (int c = 0; c < 3; c++) {
          l0.rgb[i * 3 + size_t(c)] = std::clamp(image.rgba[i * 4 + size_t(c)] / 255.0f / a, 0.0f, 1.0f);
        }
      }
    }
  }
  tip->levels.push_back(std::move(l0));
  /* Its halved copies, each a mean of four of the one before, down to a single texel: a mipmap chain as OpenGL lays one
   * out (each level max(1, floor(size / 2)) a side, an odd last row or column left out; the OpenGL 4.6 core profile's
   * section 8.14.4), its texels box-filtered as GenerateMipmap's are (the GPU's copies of the same picture, so the brush
   * shader's traced_tip reads the same levels). Averaged premultiplied (coverage times colour), so a texel next to an
   * empty one keeps its own colour rather than greying toward the empty one's white (J. Blinn, "Compositing, Part 1:
   * Theory", IEEE Computer Graphics and Applications 14(5), 1994, on filtering premultiplied colours). */
  while (tip->levels.back().w > 1 || tip->levels.back().h > 1) {
    const TracedTip::Level &up = tip->levels.back();
    TracedTip::Level l;
    l.w = std::max(up.w / 2, 1);
    l.h = std::max(up.h / 2, 1);
    const size_t count = size_t(l.w) * size_t(l.h);
    l.a.assign(count, 0.0f);
    l.rgb.assign(count * 3, 1.0f);
    for (int y = 0; y < l.h; y++) {
      for (int x = 0; x < l.w; x++) {
        float a = 0.0f, c[3] = {0.0f, 0.0f, 0.0f};
        for (int dy = 0; dy < 2; dy++) {
          for (int dx = 0; dx < 2; dx++) {
            const size_t o = size_t(std::min(2 * y + dy, up.h - 1)) * size_t(up.w) +
                             size_t(std::min(2 * x + dx, up.w - 1));
            a += up.a[o];
            for (int k = 0; k < 3; k++) {
              c[k] += up.a[o] * up.rgb[o * 3 + size_t(k)];
            }
          }
        }
        const size_t o = size_t(y) * size_t(l.w) + size_t(x);
        l.a[o] = a * 0.25f;
        if (a > 0.0f) {
          for (int k = 0; k < 3; k++) {
            l.rgb[o * 3 + size_t(k)] = std::clamp(c[k] / a, 0.0f, 1.0f);
          }
        }
      }
    }
    tip->levels.push_back(std::move(l));
  }
  return tip;
}

/* --- The grain ----------------------------------------------------------------------------------------------------- */

/* The grain as paper: how much each texel takes away (0-1, the picture's alpha as our grains keep it), at its own size
 * and halved again and again (each texel the mean of four, an odd row or column left off), and the mean. */
struct TracedGrainLevel {
  int w = 0, h = 0;
  std::vector<float> t;
};

struct TracedGrain {
  std::vector<TracedGrainLevel> levels;
  float mean = 0.0f;
};

static std::vector<TracedGrainLevel> grain_levels(const BrushImage &image)
{
  std::vector<TracedGrainLevel> levels(1);
  TracedGrainLevel &l0 = levels[0];
  l0.w = std::max(image.width, 1);
  l0.h = std::max(image.height, 1);
  const size_t n = size_t(l0.w) * size_t(l0.h);
  l0.t.assign(n, 0.0f);
  if (image.rgba.size() >= n * 4) {
    for (size_t i = 0; i < n; i++) {
      l0.t[i] = image.rgba[i * 4 + 3] / 255.0f;
    }
  }
  while (levels.back().w > 1 || levels.back().h > 1) {
    const TracedGrainLevel &up = levels.back();
    TracedGrainLevel l;
    l.w = std::max(up.w / 2, 1);
    l.h = std::max(up.h / 2, 1);
    l.t.resize(size_t(l.w) * size_t(l.h));
    for (int y = 0; y < l.h; y++) {
      for (int x = 0; x < l.w; x++) {
        float sum = 0.0f;
        for (int dy = 0; dy < 2; dy++) {
          for (int dx = 0; dx < 2; dx++) {
            sum += up.t[size_t(std::min(2 * y + dy, up.h - 1)) * size_t(up.w) + size_t(std::min(2 * x + dx, up.w - 1))];
          }
        }
        l.t[size_t(y) * size_t(l.w) + size_t(x)] = sum * 0.25f;
      }
    }
    levels.push_back(std::move(l));
  }
  return levels;
}

static std::shared_ptr<const TracedGrain> grain_of(const BrushImage &image)
{
  auto g = std::make_shared<TracedGrain>();
  g->levels = grain_levels(image);
  double sum = 0.0;
  for (const float t : g->levels[0].t) {
    sum += t;
  }
  g->mean = float(sum / double(std::max<size_t>(g->levels[0].t.size(), 1)));
  return g;
}

/* One document is open at a time; its frame's width over its height, for where the paper starts. */
static std::atomic<float> g_paper_frame_aspect{16.0f / 9.0f};
static std::atomic<float> g_paper_pixel{0.0f};

void traced_paper_frame_set(float aspect, float pixel)
{
  g_paper_frame_aspect.store(std::max(aspect, 1e-3f), std::memory_order_relaxed);
  g_paper_pixel.store(std::max(pixel, 0.0f), std::memory_order_relaxed);
}

float traced_paper_pixel()
{
  return g_paper_pixel.load(std::memory_order_relaxed);
}

/* traced_paper_frame_hold's, on this thread (0: none). */
static thread_local float t_paper_frame_held = 0.0f;

void traced_paper_frame_hold(float aspect)
{
  t_paper_frame_held = std::max(aspect, 0.0f);
}

float traced_paper_frame()
{
  if (t_paper_frame_held > 0.0f) {
    return t_paper_frame_held;
  }
  return g_paper_frame_aspect.load(std::memory_order_relaxed);
}

/* The most times a shrunk paper's picture is halved: drawn smaller than a quarter of its picture, it is read at the
 * quarter, several texels a pixel, so its grain stays as fine as a pixel instead of growing into blotches (measured
 * on reference strokes at 1/2 to 1/40 of the picture: each read the quarter from 1/4 down). */
static constexpr int PAPER_MOST_HALVINGS = 2;

int traced_paper_level(int picture_h, float tile, float *r_step)
{
  /* The smallest halving still at least a texel a pixel, never past PAPER_MOST_HALVINGS: a shrunk paper keeps its
   * grain's contrast (each pixel one texel), while its texels stay as even as the picture's own. */
  float step = float(std::max(picture_h, 1)) / std::max(tile, 1e-6f);
  int level = 0;
  while (step >= 2.0f && level < PAPER_MOST_HALVINGS && (std::max(picture_h, 1) >> (level + 1)) >= 1) {
    step *= 0.5f;
    level++;
  }
  if (r_step) {
    *r_step = step;
  }
  return level;
}

std::vector<uint8_t> traced_paper_level_rgba(const BrushImage &image, int level, int &r_w, int &r_h)
{
  const std::vector<TracedGrainLevel> levels = grain_levels(image);
  const TracedGrainLevel &l = levels[size_t(std::clamp(level, 0, int(levels.size()) - 1))];
  r_w = l.w;
  r_h = l.h;
  std::vector<uint8_t> rgba(l.t.size() * 4, 255);
  for (size_t i = 0; i < l.t.size(); i++) {
    rgba[i * 4 + 3] = uint8_t(std::lround(std::clamp(l.t[i], 0.0f, 1.0f) * 255.0f));
  }
  return rgba;
}

/* How the grain is laid on the canvas: fixed to it, tiled from the frame's top-left corner (`left`, `top`: that
 * corner's place in layer pixels, x to the right and y up), turned, read at halving `level`, `step` of its texels a
 * pixel (texels as tall as wide). */
struct GrainLook {
  const TracedGrain *grain = nullptr;
  float tile = 1.0f, cos_a = 1.0f, sin_a = 0.0f;
  float left = 0.0f, top = 0.0f, step = 1.0f;
  int level = 0;
  bool invert = false, emphasize = false;
  float brightness = 0.0f, contrast = 0.0f;
  int mode = 0;
};

/* What the paper takes away at (X, Y) on it (its pixels across and down, before its turn), through Brightness and
 * Contrast (brush_grain_taken). */
static float grain_t_at(const GrainLook &g, float X, float Y)
{
  const TracedGrainLevel &l = g.grain->levels[size_t(g.level)];
  const bool between = g.step < 1.0f;
  const float u = (X * g.cos_a - Y * g.sin_a) * g.step, v = (X * g.sin_a + Y * g.cos_a) * g.step;
  float t;
  const auto at = [&](int64_t i, int64_t j) {
    const int64_t w = l.w, h = l.h;
    i %= w;
    j %= h;
    if (i < 0) {
      i += w;
    }
    if (j < 0) {
      j += h;
    }
    return l.t[size_t(j) * size_t(l.w) + size_t(i)];
  };
  if (between) {
    const float fu = u - 0.5f, fv = v - 0.5f;
    const int64_t i = int64_t(std::floor(fu)), j = int64_t(std::floor(fv));
    const float a = fu - float(i), b = fv - float(j);
    t = (at(i, j) * (1.0f - a) + at(i + 1, j) * a) * (1.0f - b) + (at(i, j + 1) * (1.0f - a) + at(i + 1, j + 1) * a) * b;
  }
  else {
    t = at(int64_t(std::floor(u)), int64_t(std::floor(v)));
  }
  /* Brightness and Contrast (brush_grain_taken). */
  return brush_grain_taken(t, g.invert, g.contrast, g.brightness, true);
}

/* What the paper takes away at pixel (x, y) (layer pixels): the pixel's corner by the frame's top-left, from that
 * corner across and down (its middle where texels are larger than pixels, read between them). */
static float grain_t(const GrainLook &g, int64_t x, int64_t y)
{
  const bool between = g.step < 1.0f;
  return grain_t_at(g, float(x) - g.left + (between ? 0.5f : 0.0f), g.top - float(y) - (between ? 0.5f : 1.0f));
}

/* Where on the grain a point `off` (pixels) from stamp `s`'s middle is, the grain carried by the stamp or run along the
 * line (BrushGrainPlace), in its pixels along and down, before its turn. A Stretched tip's slice carries it as its
 * copy does: Per Stamp each copy its own, Stretched from the line's start (with `match` a whole number of tiles a
 * copy, `tile` pixels each). */
static float2 grain_local(const TracedStamp &s, float2 off, int place, bool match, float tile)
{
  const bool slice = s.slice_axis >= 0;
  const float way = slice ? s.angle - s.slice_turn : place == int(BrushGrainPlace::Stamp) ? s.angle : s.line_dir;
  const float2 t{std::cos(way), std::sin(way)};
  const float a = dot(off, t), c = -cross(t, off);
  if (!slice) {
    return place == int(BrushGrainPlace::Stamp) ? float2(a, c) : float2(s.along + a, c);
  }
  const float half = s.slice_axis == 1 ? s.ry : s.rx;
  const float span = std::max(s.slice1 - s.slice0, 1e-6f);
  const float copy = 2.0f * half / span;
  const float into = s.slice0 + span * std::clamp((a + half) / std::max(2.0f * half, 1e-6f), 0.0f, 1.0f);
  if (place == int(BrushGrainPlace::Stamp)) {
    return {(into - 0.5f) * copy, c};
  }
  if (match) {
    const float tiles = std::max(1.0f, std::round(copy / std::max(tile, 1e-3f)));
    return {into * tiles * tile, c};
  }
  return {s.along + a + half, c};
}

/* The grain's mode: what amount `a` comes to with the paper taking `t` away at depth `d` (`flow`: the stamp's flow). */
static float grain_mode(const GrainLook &g, float a, float t, float d, float flow)
{
  return brush_grain_amount(g.mode, a, t, d, flow, g.emphasize, g.grain->mean);
}

/* --- Colour -------------------------------------------------------------------------------------------------------- */

static void rgb_to_hsv(const float c[3], float &h, float &s, float &v)
{
  const float mx = std::max({c[0], c[1], c[2]}), mn = std::min({c[0], c[1], c[2]});
  v = mx;
  const float d = mx - mn;
  s = mx > 0.0f ? d / mx : 0.0f;
  if (d <= 0.0f) {
    h = 0.0f;
    return;
  }
  if (mx == c[0]) {
    h = (c[1] - c[2]) / d;
  }
  else if (mx == c[1]) {
    h = 2.0f + (c[2] - c[0]) / d;
  }
  else {
    h = 4.0f + (c[0] - c[1]) / d;
  }
  h /= 6.0f;
  h -= std::floor(h);
}

static void hsv_to_rgb(float h, float s, float v, float c[3])
{
  h = (h - std::floor(h)) * 6.0f;
  const int i = std::min(int(h), 5);
  const float f = h - float(i), p = v * (1.0f - s), q = v * (1.0f - s * f), t = v * (1.0f - s * (1.0f - f));
  const float table[6][3] = {{v, t, p}, {q, v, p}, {p, v, t}, {p, q, v}, {t, p, v}, {v, p, q}};
  for (int k = 0; k < 3; k++) {
    c[k] = table[i][k];
  }
}

/* --- The stamps ---------------------------------------------------------------------------------------------------- */

/* A place on the line and what the pen did there (raster pixels; tilt 0-1, a lean of 90 degrees 1; speed 0-1). */
struct Place {
  float2 pos;
  float pressure = 1.0f, tilt = 0.0f, azimuth = 0.0f, speed = 0.0f;
  /* Sharpen Corners: the line turns sharply here, so the path goes through it as a corner. */
  bool corner = false;
  /* A vector line's own size and flow here (its point's, an edit's), multiplying what the brush makes of the pen, or
   * with `size_fixed` and `flow_fixed` what they are, the brush's dynamics no longer applying. */
  float size_scale = 1.0f, flow_scale = 1.0f;
  bool size_fixed = false, flow_fixed = false;
  /* A vector line's point's own opacity (MeshPoint::opacity), capping its stamps' opacity. */
  float opacity = 1.0f;
  /* Its line is a pen's that leaned (places_lean_settle): Follow Pen Direction turns it. */
  bool leans = false;
};

/* Follow Pen Direction's turn at a place: that much of the way the pen leans, plus the offset (degrees). A line the pen
 * never leaned along (a mouse's) has no way to follow, so it isn't turned at all, offset and all, as the reference's
 * mouse lines keep the tip's own angle. */
static float pen_turn(const BrushSettings &b, const Place &at)
{
  return b.draw_follow_pen && at.leans ? b.draw_pen_amount * at.azimuth + b.draw_pen_offset * PI / 180.0f : 0.0f;
}

/* Whether Follow Pen Direction turns a line, decided for the whole line, as the reference's turn follows the way the pen
 * leans smoothly all along: a line the pen leaned along is a pen's everywhere, a place where it came upright (a stray
 * reading, a touch-down's first) facing the way it last leaned, or before that the way it first leans, so the turn never
 * jumps; a line it never leaned along (a mouse's) isn't turned. An open vector line's ends can be other lines' points,
 * welded with their pen data: with places between them, those alone say whether it leaned. */
static void places_lean_settle(Place *const *places, size_t n, bool ends_borrowed)
{
  const bool inner = ends_borrowed && n > 2;
  bool leaned = n > 0;
  if (inner || !ends_borrowed) {
    leaned = false;
    for (size_t i = inner ? 1 : 0; i < (inner ? n - 1 : n); i++) {
      leaned = leaned || places[i]->tilt > 0.0f;
    }
  }
  else {
    /* Ends only: both its own. */
    for (size_t i = 0; i < n; i++) {
      leaned = leaned && places[i]->tilt > 0.0f;
    }
  }
  float way = 0.0f;
  for (size_t i = 0; i < n; i++) {
    if (places[i]->tilt > 0.0f) {
      way = places[i]->azimuth;
      break;
    }
  }
  for (size_t i = 0; i < n; i++) {
    places[i]->leans = leaned;
    if (!leaned) {
      continue;
    }
    if (places[i]->tilt > 0.0f) {
      way = places[i]->azimuth;
    }
    else {
      places[i]->azimuth = way;
    }
  }
}

static Place place_mix(const Place &a, const Place &b, float t)
{
  Place p;
  p.pos = lerp(a.pos, b.pos, t);
  p.pressure = a.pressure + (b.pressure - a.pressure) * t;
  p.tilt = a.tilt + (b.tilt - a.tilt) * t;
  p.speed = a.speed + (b.speed - a.speed) * t;
  p.size_scale = a.size_scale + (b.size_scale - a.size_scale) * t;
  p.flow_scale = a.flow_scale + (b.flow_scale - a.flow_scale) * t;
  p.opacity = a.opacity + (b.opacity - a.opacity) * t;
  p.size_fixed = a.size_fixed;
  p.flow_fixed = a.flow_fixed;
  p.leans = a.leans || b.leans;
  /* The azimuth turns the shorter way round. */
  float turn = b.azimuth - a.azimuth;
  turn -= 2.0f * PI * std::round(turn / (2.0f * PI));
  p.azimuth = a.azimuth + turn * t;
  return p;
}

/* A piece of the path: a cubic Bezier from a to b with handles c1 and c2, from one place to the next, so a vector line
 * made from the path has the places as its points and the handles as theirs. */
struct Piece {
  Place a, b;
  float2 c1, c2;
  /* A vector line's segment: its points' widths along it (as its outline's, by distance), multiplying the stamps'
   * size where they are laid. */
  bool sized = false;
  SegmentWidths widths;
  /* A line's first or last piece, where the pen touched down or left the paper at no pressure: which of its ends that
   * is (`b` at 1, `a` at -1; pieces_reversed turns it round, 0 on every other piece) and whether the pen left there
   * rather than touched down. Its pressure is eased to none there as stamps are laid (pen_end_pressure). */
  int pen_end = 0;
  bool pen_left = false;
};

/* The least width a stamp is laid at, so one laid where a point's width is 0 can still be carried onto a wider line. */
static constexpr float LAID_WIDTH_LEAST = 1e-3f;

static float2 piece_at(const Piece &p, float t)
{
  const float u = 1.0f - t;
  return p.a.pos * (u * u * u) + p.c1 * (3.0f * u * u * t) + p.c2 * (3.0f * u * t * t) + p.b.pos * (t * t * t);
}

/* A chord shorter than this (pixels) has no direction: the places at its ends are one place to the curve. */
static constexpr float CHORD_LEAST = 1e-6f;

/* The path through one run of places (`n` of them, from `s`; a corner, if any, only at its ends): a centripetal
 * Catmull-Rom spline, each piece a cubic Bezier from one place to the next.
 *
 * Centripetal means each chord's knot interval is the square root of its length. With the pen's samples unevenly
 * spaced (it slows into a turn and speeds out of it) uniform Catmull-Rom overshoots and can loop inside a piece; the
 * centripetal one never makes a cusp or a loop within a piece and stays close to the places (Yuksel, Schaefer and
 * Keyser, "Parameterization and applications of Catmull-Rom curves", Computer-Aided Design 43(7), 2011). The tangent
 * at a place between two chords is the non-uniform Catmull-Rom one, the derivative of the Barry-Goldman pyramid at
 * that knot:
 *   m = (P - P_prev) / d0 - (P_next - P_prev) / (d0 + d1) + (P_next - P) / d1
 * (d0, d1 the knot intervals either side), and a piece's handles are its Hermite tangents over its own interval d:
 * a + m_a d / 3 and b - m_b d / 3. Neighbouring pieces share the tangent's direction, so the path turns smoothly
 * through each place; a vector line's points there come out with their handles in one line.
 *
 * A run's ends (the line's ends, and corners) have one neighbour: their tangent is the natural spline's end, the
 * curvature 0 there (for a Hermite piece over d, m_end = (3 (b - a) / d - m_other) / 2), so the path leaves an end
 * heading for the next place and bends only as the places after it ask. A run of two places is a straight piece. A
 * chord of no length (a lift where the pen already was) is a piece of no length, and its places count as ends to
 * the pieces either side. */
static std::vector<Piece> run_pieces(const Place *s, size_t n)
{
  std::vector<Piece> out;
  if (n < 2) {
    return out;
  }
  out.reserve(n - 1);
  std::vector<float> d(n - 1);
  for (size_t i = 0; i + 1 < n; i++) {
    const float len = distance(s[i].pos, s[i + 1].pos);
    d[i] = len > CHORD_LEAST ? std::sqrt(len) : 0.0f;
  }
  /* Whether the place has a chord with a direction coming in and going out, and if both its tangent. */
  const auto in = [&](size_t i) { return i > 0 && d[i - 1] > 0.0f; };
  const auto on = [&](size_t i) { return i + 1 < n && d[i] > 0.0f; };
  std::vector<float2> m(n, float2(0.0f, 0.0f));
  for (size_t i = 1; i + 1 < n; i++) {
    if (in(i) && on(i)) {
      const float d0 = d[i - 1], d1 = d[i];
      m[i] = (s[i].pos - s[i - 1].pos) / d0 - (s[i + 1].pos - s[i - 1].pos) / (d0 + d1) +
             (s[i + 1].pos - s[i].pos) / d1;
    }
  }
  for (size_t i = 0; i + 1 < n; i++) {
    const Place &a = s[i], &b = s[i + 1];
    if (d[i] <= 0.0f) {
      out.push_back({a, b, a.pos, b.pos});
      continue;
    }
    const float2 chord = (b.pos - a.pos) / d[i];
    const bool start_known = in(i), end_known = on(i + 1);
    float2 ma = start_known ? m[i] : chord, mb = end_known ? m[i + 1] : chord;
    if (start_known && !end_known) {
      mb = (chord * 3.0f - ma) * 0.5f;
    }
    else if (!start_known && end_known) {
      ma = (chord * 3.0f - mb) * 0.5f;
    }
    out.push_back({a, b, a.pos + ma * (d[i] / 3.0f), b.pos - mb * (d[i] / 3.0f)});
  }
  return out;
}

/* The path through the places: starting exactly at the first and ending exactly at the last, split at the places
 * marked as corners into runs (run_pieces) that meet there at a hard joint. One place: no pieces (a dot). */
static std::vector<Piece> path_pieces(const std::vector<Place> &s)
{
  std::vector<Piece> out;
  if (s.size() < 2) {
    return out;
  }
  out.reserve(s.size() - 1);
  size_t start = 0;
  for (size_t i = 1; i < s.size(); i++) {
    if (s[i].corner || i + 1 == s.size()) {
      const std::vector<Piece> run = run_pieces(&s[start], i - start + 1);
      out.insert(out.end(), run.begin(), run.end());
      start = i;
    }
  }
  return out;
}

/* How far (pixels) a piece's chords may stray from the curve. Stamps are laid along the chords, so this is also how
 * far off the curve a stamp can sit, and the chords' length is the length the spacing is measured by.
 *
 * Measured with a model of the path and the laying in the scratch pad, stamps 2 pixels apart: round a circle of radius
 * 8 pixels with places 3 or 5 pixels apart, the steps between stamps vary by 1.4-1.9% at 0.5 and 0.2, 0.2-0.4% at 0.1
 * and 0.1-0.2% at 0.05; radius 15 and 30 alike (1-1.5% at 0.5, 0.2-0.4% at 0.1). The two strokes of
 * tests/data/pen_lines.json take 1.6 and 2.2 chords a piece at 0.2, 2.0 and 3.0 at 0.1, 2.6 and 4.0 at 0.05. At 0.1 a
 * tight curve's stamps are as even as makes no difference and a long line costs two or three chords a piece. */
static constexpr float PIECE_TOLERANCE = 0.1f;
/* The most chords a piece is cut into (a guard against a wild piece hundreds of pixels across). */
static constexpr int PIECE_STEPS_MOST = 256;

/* How many chords a piece is measured and laid along: Wang's formula, the fewest equal steps in t that keep every
 * chord within PIECE_TOLERANCE of the cubic. A chord over a step h of t is off the curve by at most h^2/8 times the
 * curve's largest second derivative, which for a cubic Bezier is at most 6 times the larger of its control polygon's
 * second differences, L, so n = ceil(sqrt(3 L / (4 tolerance))) steps are enough (Wang Guozhao, 1984; see Sederberg,
 * "Computer Aided Geometric Design" course notes, Brigham Young University, section 10.6). It needs nothing but the
 * piece, so a tight bend gets many chords and a straight one a single one. */
static int piece_steps(const Piece &p)
{
  const float2 d1 = p.a.pos - p.c1 * 2.0f + p.c2, d2 = p.c1 - p.c2 * 2.0f + p.b.pos;
  const float l = std::max(length(d1), length(d2));
  const float n = std::ceil(std::sqrt(0.75f * l / PIECE_TOLERANCE));
  if (!(n >= 1.0f)) {
    return 1;
  }
  return n >= float(PIECE_STEPS_MOST) ? PIECE_STEPS_MOST : int(n);
}

static float piece_length(const Piece &p)
{
  const int n = piece_steps(p);
  float len = 0.0f;
  float2 at = p.a.pos;
  for (int i = 1; i <= n; i++) {
    const float2 next = piece_at(p, float(i) / float(n));
    len += distance(at, next);
    at = next;
  }
  return len;
}

static float smooth01(float x)
{
  x = std::clamp(x, 0.0f, 1.0f);
  return x * x * (3.0f - 2.0f * x);
}

/* Whether a brush's line follows the pen's pressure in its width or in how much it lays down: its Size, Opacity or
 * Flow dynamics read Pressure. Only such a line is ramped at its ends (with Use Pressure off nothing reads it:
 * traced_stroke_brush). */
static bool brush_follows_pressure(const BrushSettings &b)
{
  for (const BrushDynamic which : {BrushDynamic::Size, BrushDynamic::Opacity, BrushDynamic::Flow}) {
    if (b.dynamics[which][BrushInput::Pressure].on) {
      return true;
    }
  }
  return false;
}

/* The pressure ramps at a finger's line's ends, so it starts and ends in a point rather than a blob: a finger has no
 * pressure at all (it sends full pressure throughout), so its line would start and end at its full width; both its
 * ends are eased, to taper as a pen line does. A pen's line has none: its stabilizer (traced_stabilizer.cc) ends it
 * at no pressure itself, and starts it at the pressure the pen landed with, as the recorded lines it was fitted to do.
 * A mouse is left as it is: its pressure is not a reading of the hand but what Mouse Pressure makes of its speed (or
 * full), already as the person set it.
 *
 * The start ramp is in time from the first sample, as a device's readings settle in time: a finger's 50 ms, about
 * twelve of a 240 Hz screen's reports. The end ramp is along the line, in screen pixels: a finger's 30. Neither
 * takes more than a third of the line; lines under 4 screen pixels (a dot, a tap, which should keep the pressure it
 * was pressed with) are left alone, and the ramps come in smoothly up to 16, so a line growing past that changes
 * gradually rather than at once. */
static constexpr float RAMP_START_TOUCH_MS = 50.0f;
static constexpr float RAMP_END_TOUCH = 30.0f;
static constexpr float RAMP_SHARE_MOST = 1.0f / 3.0f;
static constexpr float RAMP_SHORT_LEAST = 4.0f;
static constexpr float RAMP_SHORT_FULL = 16.0f;

/* How much of the ramps a line `screen_length` screen pixels long gets (0-1). */
static float ramp_strength(float screen_length)
{
  return smooth01((screen_length - RAMP_SHORT_LEAST) / (RAMP_SHORT_FULL - RAMP_SHORT_LEAST));
}

/* The start ramp's time (milliseconds), or 0 for none (a pen's and a mouse's): see RAMP_START_TOUCH_MS. */
static float pressure_ramp(const BrushSettings &settings, const TracedLook &look)
{
  if (!look.touch || look.mouse || !brush_follows_pressure(settings)) {
    return 0.0f;
  }
  return RAMP_START_TOUCH_MS;
}

/* `p` cut in two where `at` pixels of its length are behind (de Casteljau's construction at the matching t, so the
 * two halves are the same curve), the place there mixed as stamps laid there would mix it. */
static void piece_split(const Piece &p, float at, Piece &r_first, Piece &r_second)
{
  const int n = piece_steps(p);
  float t = 1.0f, done = 0.0f;
  float2 from = p.a.pos;
  for (int i = 1; i <= n; i++) {
    const float2 to = piece_at(p, float(i) / float(n));
    const float chord = distance(from, to);
    if (done + chord >= at) {
      t = (float(i - 1) + (chord > 0.0f ? (at - done) / chord : 0.0f)) / float(n);
      break;
    }
    done += chord;
    from = to;
  }
  const float2 ab = lerp(p.a.pos, p.c1, t), bc = lerp(p.c1, p.c2, t), cd = lerp(p.c2, p.b.pos, t);
  const float2 abc = lerp(ab, bc, t), bcd = lerp(bc, cd, t);
  Place mid = place_mix(p.a, p.b, t);
  mid.pos = lerp(abc, bcd, t);
  mid.corner = false;
  r_first = p;
  r_first.b = mid;
  r_first.c1 = ab;
  r_first.c2 = abc;
  r_second = p;
  r_second.a = mid;
  r_second.c1 = bcd;
  r_second.c2 = cd;
}

/* A finger's lifted line's end ramp: the pressure at each place within the ramp of the end (RAMP_END_TOUCH) taken
 * down by a smoothstep of how far it is from the end, to none at the end itself (between places it runs linearly, as
 * all the pen's inputs do along a piece). A piece the ramp starts in that reaches more than the ramp's length further
 * back (Post-Smoothing leaves long ones) is cut where the ramp starts, so the ramp stays its own length rather than
 * stretching over the whole piece. */
static void pressure_ramp_end(std::vector<Piece> &pieces, const BrushSettings &settings, const TracedLook &look,
                              bool lifted)
{
  if (!lifted || !look.touch || look.mouse || pieces.empty() || !brush_follows_pressure(settings)) {
    return;
  }
  std::vector<float> lengths(pieces.size());
  float total = 0.0f;
  for (size_t k = 0; k < pieces.size(); k++) {
    lengths[k] = piece_length(pieces[k]);
    total += lengths[k];
  }
  const float view = std::max(look.view_scale, 1e-9f);
  const float strength = ramp_strength(total * view);
  const float ramp = std::min(RAMP_END_TOUCH / view, total * RAMP_SHARE_MOST);
  if (!(strength > 0.0f) || !(ramp > 0.0f)) {
    return;
  }
  const auto eased = [&](float from_end) { return 1.0f - strength * (1.0f - smooth01(from_end / ramp)); };
  float from_end = 0.0f;
  for (size_t k = pieces.size(); k-- > 0;) {
    if (from_end >= ramp) {
      break;
    }
    const float inside = ramp - from_end;
    if (!pieces[k].sized && lengths[k] > inside + ramp) {
      Piece first, second;
      piece_split(pieces[k], lengths[k] - inside, first, second);
      pieces[k] = second;
      pieces.insert(pieces.begin() + std::ptrdiff_t(k), first);
      lengths.insert(lengths.begin() + std::ptrdiff_t(k), lengths[k] - inside);
      lengths[k + 1] = inside;
      k++;
    }
    pieces[k].b.pressure *= eased(from_end);
    from_end += lengths[k];
    pieces[k].a.pressure *= eased(from_end);
  }
}

/* Marks a line's ends where the pen touched down or left the paper (Piece::pen_end): its first piece where it starts
 * at no pressure, and with `lifted` its last where it runs down to none (a pen's lifted line, whose stabilizer ends it
 * there; a finger's is ramped by pressure_ramp_end, a mouse's keeps its pressure; a vector line's ends drawn so). */
static void piece_pen_ends_mark(std::vector<Piece> &pieces, bool lifted)
{
  if (pieces.empty()) {
    return;
  }
  if (pieces.front().a.pressure <= 0.0f && pieces.front().b.pressure > 0.0f) {
    pieces.front().pen_end = -1;
  }
  if (lifted && pieces.back().b.pressure <= 0.0f && pieces.back().a.pressure > 0.0f) {
    pieces.back().pen_end = 1;
    pieces.back().pen_left = true;
  }
}

/* How much of the pressure at a pen's end piece's other end is left `from_end` (0-1, of the piece's length) from
 * where the pen touched down or left, when the brush's Size or Opacity reads the pressure: none at that end itself,
 * rising steeply over the first few hundredths and then more and more gently to all of it at the other. The points
 * are fitted to the reference's pressure ladder (the size of every stamp in the last piece of lines held at 0.05 to
 * 0.9 and of the ramp, Size by pressure between several Minimums and Maximums and through several curves, measured as
 * a share of the pressure before it), read linearly between them (within 0.002 of every stamp measured); the ramp's
 * first piece, from no pressure, rose by the same. */
static float pen_end_ease(float from_end)
{
  static constexpr float2 POINTS[] = {
      {0.0f, 0.0f},      {0.0618f, 0.2473f}, {0.098f, 0.297f},   {0.117f, 0.3231f}, {0.147f, 0.3622f},
      {0.2f, 0.4341f},   {0.215f, 0.4535f},  {0.25f, 0.5f},      {0.2977f, 0.5381f}, {0.3207f, 0.5564f},
      {0.352f, 0.5817f}, {0.44f, 0.652f},    {0.5f, 0.7f},       {0.528f, 0.7224f},  {0.5578f, 0.7464f},
      {0.587f, 0.7638f}, {1.0f, 1.0f}};
  const float u = std::clamp(from_end, 0.0f, 1.0f);
  for (size_t i = 1; i < std::size(POINTS); i++) {
    if (u <= POINTS[i].x) {
      const float2 a = POINTS[i - 1], b = POINTS[i];
      return a.y + (b.y - a.y) * (u - a.x) / (b.x - a.x);
    }
  }
  return 1.0f;
}

/* The pressure a stamp is laid with on a pen's end piece (Piece::pen_end), `from_end` (0-1, by its length) from where
 * the pen touched down or left (`left`) and `t` along the curve from the piece's other end (as its places mix), from
 * `other`, the pressure at that other end. A brush whose Size or Opacity reads the pressure eases it to none at the
 * pen's end (pen_end_ease). Any other runs down linearly along the curve, where the pen left to half of it, so the
 * last stamp, as the reference's lifted lines' last stamps did, lays half the flow (and thickness, and anything else
 * read by pressure) of the one before; where it touched down to none, as the places mix. */
static float pen_end_pressure(const BrushSettings &b, float other, float from_end, float t, bool left)
{
  if (b.dynamics[BrushDynamic::Size][BrushInput::Pressure].on ||
      b.dynamics[BrushDynamic::Opacity][BrushInput::Pressure].on)
  {
    return other * pen_end_ease(from_end);
  }
  return other * (1.0f - (left ? 0.5f : 1.0f) * std::clamp(t, 0.0f, 1.0f));
}

/* The path through the places (path_pieces, in the line's pixels) with a lifted line's end ramped down
 * (pressure_ramp_end), or for a pen's its ends eased (piece_pen_ends_mark). */
static std::vector<Piece> traced_path(const std::vector<Place> &places, const BrushSettings &settings,
                                      const TracedLook &look, bool lifted)
{
  std::vector<Piece> pieces = path_pieces(places);
  pressure_ramp_end(pieces, settings, look, lifted);
  if (!look.touch && !look.mouse) {
    piece_pen_ends_mark(pieces, lifted);
  }
  return pieces;
}

using Inputs = BrushInputs;

/* A setting's multiplier (brush_dynamic), its random input the stream's next number. */
static float dynamic(const BrushDynamics &d, const Inputs &in, TracedStream &rnd, float *r_random = nullptr)
{
  return brush_dynamic(d, in, [&]() { return rnd.next(); }, r_random);
}

/* A setting's multiplier from its inputs but the random one, which draws nothing. */
static float dynamic_steady(const BrushDynamics &d, const Inputs &in)
{
  BrushDynamics steady = d;
  steady.inputs[size_t(BrushInput::Random)].on = false;
  return brush_dynamic(steady, in, []() { return 0.0f; });
}

/* The random input's own factor (1 when it is off, drawing nothing). */
static float dynamic_random(const BrushDynamics &d, TracedStream &rnd)
{
  const BrushInputDynamics &input = d.inputs[size_t(BrushInput::Random)];
  if (!input.on) {
    return 1.0f;
  }
  const float u = rnd.next();
  return input.min + (input.max - input.min) * brush_input_curve(input, u);
}

static float boil_random(uint32_t x);

/* Boil's shift for a Stretched tip at Boil step `boil` (-1: none): how far into its first copy the strip starts, a
 * share of a copy up to the brush's Shift, so the whole pattern slides along the line and never tears. */
static float ribbon_boil_shift(const BrushSettings &b, int boil, uint32_t seed)
{
  if (boil < 0 || !b.ribbon || !(b.boil_shift > 0.0f)) {
    return 0.0f;
  }
  return boil_random(uint32_t(boil) * 7919u + uint32_t(b.boil_seed) * 104729u + seed + 0x2545f491u) *
         std::min(b.boil_shift, 1.0f);
}

/* Everything a stroke's stamps are made from. */
struct Maker {
  const BrushSettings &b;
  /* The line's radius before its dynamics (raster pixels). */
  float r0 = 1.0f;
  int images = 1;
  /* Each image's width over its height. */
  std::vector<float> aspects;
  std::vector<int> list;
  Color main, sub;
  /* The colours after a once-per-line colour change. */
  Color line_main, line_sub;
  bool line_colors = false;
  bool erase = false;
  /* An image tip, not the Round one. */
  bool image_tip = false;
  /* Mixing with what is under it (raster layers, Smudge or Blend, not erasing). */
  bool mix = false;
  /* Scattering's Fixed Places (in the scatter's reach), read once a stroke. */
  std::vector<float2> spray_places;
  /* Ribbon: how far into its picture the band is (0-1), the picture and flips it is showing, and the random stream as
   * it was at the picture's start (each of its slices draws the same numbers: one picture, one size jitter). */
  float ribbon_at = 0.0f;
  int ribbon_image = 0, ribbon_flips = 0;
  TracedStream ribbon_rnd;
  /* Stretched, set before laying: how far into its first copy the strip starts (Boil's shift, a share of a copy) and
   * where Along the Stroke pins the pattern (BrushAnimFrom). Worked out from a first pass that measures the line in
   * copies (`ribbon_measuring`): the copies' length over their own (Fit to Line), and with the pattern pinned at its end
   * or middle each copy's numbers by its place from there (`ribbon_keyed`: the first copy's, and +1 or -1 a copy). */
  float ribbon_phase = 0.0f;
  int ribbon_from = 0;
  bool ribbon_measuring = false;
  float ribbon_fit = 1.0f;
  bool ribbon_keyed = false;
  int64_t ribbon_first = 0, ribbon_way = 1;
  /* As laid: whether a copy has begun, how many were finished, and (measuring) the copies the whole line and its first
   * half hold. */
  bool ribbon_started = false;
  int64_t ribbon_done = 0;
  float ribbon_copies = 0.0f, ribbon_mid = -1.0f;
  /* Angle Drift's and Size Wave's wandering along the line: its numbers' seed (the line's, both ways a line laid from
   * its middle goes: set by stamps_laid_from) and one wave's length (pixels). */
  uint32_t wander_seed = 0;
  bool wander_seeded = false;
  float wave_px = 1.0f;
};

/* A smooth wander along a line, -1 to 1: numbers at whole steps of `x` (from `seed` and `which`), eased between. */
static float wander(uint32_t seed, uint32_t which, float x)
{
  const auto at = [&](int64_t i) {
    uint32_t h = seed ^ (which * 0x9e3779b9u) ^ uint32_t(i * 0x85ebca6b);
    h ^= h >> 16;
    h *= 0x7feb352du;
    h ^= h >> 15;
    h *= 0x846ca68bu;
    h ^= h >> 16;
    return float(h) / 4294967295.0f * 2.0f - 1.0f;
  };
  const float f = std::floor(x);
  const float t = x - f;
  const float s = t * t * (3.0f - 2.0f * t);
  return at(int64_t(f)) + (at(int64_t(f) + 1) - at(int64_t(f))) * s;
}

/* One colour's hue, saturation and value changes: `dh` in turns of the hue circle (wrapped), `ds` and `dv` added to
 * the saturation and value and clamped to 0-1, each change made in HSV. A grey has no hue to saturate toward
 * (rgb_to_hsv calls it red), so a saturation change leaves it grey; a value change on it stays grey, as HSV keeps its
 * saturation at 0. */
static void color_shift(Color &c, float dh, float ds, float dv)
{
  const float rgb[3] = {std::clamp(c.r, 0.0f, 1.0f), std::clamp(c.g, 0.0f, 1.0f), std::clamp(c.b, 0.0f, 1.0f)};
  float h, sat, v;
  rgb_to_hsv(rgb, h, sat, v);
  const bool grey = !(sat > 0.0f);
  h += dh;
  if (!grey) {
    sat = std::clamp(sat + ds, 0.0f, 1.0f);
  }
  v = std::clamp(v + dv, 0.0f, 1.0f);
  float out[3];
  hsv_to_rgb(h, sat, v, out);
  c.r = out[0];
  c.g = out[1];
  c.b = out[2];
}

/* The colour changes on `main` and `sub` (a stamp's colours, from stamp_colors; or with Change Every Whole Stroke,
 * `color_per_line`, the line's once, from maker_line_start): the Color section's Hue, Saturation and Brightness Shift
 * (`b.hue_drift`, `b.sat_drift`, `b.val_drift`, 0-1). Each Shift is the most it moves its part: its dynamics' steady
 * inputs (pressure, tilt, speed, taper) scale it and its Random input picks where in it each stamp lands, from min to
 * max (the row sets -100% to 100% when the Shift is first raised: either way, as its tooltip says; a minimum of 0 makes
 * it one way, and with the Random input off it is a steady shift). Hue Shift's 100% is half a turn of the hue circle,
 * the furthest a hue can move from where it was, so the range at 100% reaches every hue; Saturation and Brightness
 * Shift's 100% the whole of their 0-1 range (color_shift). Only with Color on (`b.color_dynamics`), never erasing; on
 * the colours `b.color_target` picks, both with Layer Color on (its colour is a stamp's second colour, so a stamp's
 * two colours change together). Both colours change alike, by the same numbers. Each part's number comes from a
 * stream of its own forked from `rnd` (forks 1 to 3; stamp_colors' Layer Color share takes 0), `rnd` left as it is,
 * so the stamps' other numbers stay as they are and a redraw changes the colours alike. */
static void color_change(const Maker &m, const Inputs &in, TracedStream &rnd, Color &main, Color &sub)
{
  const BrushSettings &b = m.b;
  if (!b.color_dynamics || m.erase) {
    return;
  }
  const auto shift = [&](BrushDynamic which, float amount, uint64_t part) {
    const float most = std::clamp(amount, 0.0f, 1.0f);
    if (!(most > 0.0f)) {
      return 0.0f;
    }
    const BrushDynamics &d = b.dynamics[which];
    TracedStream draw = rnd.fork(part);
    return most * dynamic_steady(d, in) * dynamic_random(d, draw);
  };
  const float dh = 0.5f * shift(BrushDynamic::Hue, b.hue_drift, 1);
  const float ds = shift(BrushDynamic::Saturation, b.sat_drift, 2);
  const float dv = shift(BrushDynamic::Value, b.val_drift, 3);
  if (dh == 0.0f && ds == 0.0f && dv == 0.0f) {
    return;
  }
  const BrushColorTarget target = BrushColorTarget(b.color_target);
  if (b.layer_color_on || target != BrushColorTarget::Sub) {
    color_shift(main, dh, ds, dv);
  }
  if (b.layer_color_on || target != BrushColorTarget::Main) {
    color_shift(sub, dh, ds, dv);
  }
}

/* Layer Color's blend: the layer colour `c` laid on the drawing colour `d` (0-1 each), into `c`. */
static void layer_color_blend(int mode, const float d[3], float c[3])
{
  switch (BrushLayerColorBlend(mode)) {
    case BrushLayerColorBlend::Normal:
      return;
    case BrushLayerColorBlend::Multiply:
      for (int k = 0; k < 3; k++) {
        c[k] = d[k] * c[k];
      }
      return;
    case BrushLayerColorBlend::Screen:
      for (int k = 0; k < 3; k++) {
        c[k] = 1.0f - (1.0f - d[k]) * (1.0f - c[k]);
      }
      return;
    case BrushLayerColorBlend::Overlay:
      for (int k = 0; k < 3; k++) {
        c[k] = d[k] < 0.5f ? 2.0f * d[k] * c[k] : 1.0f - 2.0f * (1.0f - d[k]) * (1.0f - c[k]);
      }
      return;
    default:
      break;
  }
  /* Hue, Saturation and Color: in hue, saturation and value, the drawing colour's value kept. */
  float dh, ds, dv, ch, cs, cv;
  rgb_to_hsv(d, dh, ds, dv);
  rgb_to_hsv(c, ch, cs, cv);
  const BrushLayerColorBlend m = BrushLayerColorBlend(mode);
  const bool hue_from_drawing = m == BrushLayerColorBlend::Saturation;
  const float h = hue_from_drawing ? dh : ch;
  /* A grey has no hue (rgb_to_hsv calls it red): where the colour the hue comes from is grey, so is the result. */
  const float s = (hue_from_drawing ? ds : cs) <= 0.0f ? 0.0f : m == BrushLayerColorBlend::Hue ? ds : cs;
  hsv_to_rgb(h, s, dv, c);
}

/* A stamp's colours: the sub colour's share, then the colour changes, each from a stream of its own forked from `rnd`
 * (left as it is). */
struct StampColors {
  Color main, sub;
  float sub_share = 0.0f;
};

static StampColors stamp_colors(const Maker &m, const Inputs &in, TracedStream &rnd)
{
  const BrushSettings &b = m.b;
  StampColors c;
  c.main = m.line_colors ? m.line_main : m.main;
  c.sub = m.line_colors ? m.line_sub : m.sub;
  /* Layer Color's strength (an older brush's Sub Colour where it is off), through the same dynamics. */
  TracedStream share_rnd = rnd.fork(0);
  c.sub_share = std::clamp((b.layer_color_on ? b.layer_color_strength : b.sub_color) *
                               dynamic(b.dynamics[BrushDynamic::SubColor], in, share_rnd),
                           0.0f, 1.0f);
  if (!b.color_per_line) {
    color_change(m, in, rnd, c.main, c.sub);
  }
  return c;
}

/* What a stamp is made with besides its place: a spray particle's colours and the random part of its size, and the
 * spacing's dynamics it gives back. */
struct StampOptions {
  const StampColors *colors = nullptr;
  const BrushDynamics *particle_size = nullptr;
  float *r_spacing = nullptr;
  /* A spray particle's facing, in place of the tip's Angle, the line's direction and the pen's turn. */
  const float *facing = nullptr;
};

/* The parts of a stamp that take random numbers, each from a stream of its own (make_stamp): the stamp draws one
 * number from the line's stream, and each part's stream is forked from it, so a part switched on or off, or drawing
 * more or fewer numbers, leaves every other part's numbers as they were. */
enum class StampDraw : uint64_t {
  Size = 1, Image, FlipX, FlipY, Rotation, Jitter, Thickness, Opacity, OpacityJitter, Flow, Grain, Colors, Paint,
  Density, Blur, Spacing
};

/* A stamp whose radius is under this many pixels is under a pixel. Soft, it is drawn at this radius, the paint it lays
 * (its amount) cut to its share of a line this wide (BRUSH_MIN_WIDTH_MOST across, so Minimum Width's most keeps it at
 * full strength).
 * Measured with a model of stamp_cover's soft Round tip (a straight line of stamps a quarter pixel apart, glazed at
 * a flow of 0.02, moved across the rows by tenths of a pixel): at radius 0.5 its middle row's alpha swings by 13.6
 * levels of 255 and its ink by 5.8, at 0.75 by 9.5 and 7.5, at 1 by 6.1 and 2.0, at 1.25 by 4.3 and 2.8, at 1.5 by 3.4
 * and 3.9. A pixel's radius steadies the line's ink the most, and its look nearly as well as anything wider. The
 * radius it is drawn at and the share going into the amount (not the opacity it builds up to) are fitted to the
 * reference's pressure ladder: a stamp of radius r under a pixel came out a pixel's radius round, laying r of its
 * flow, its cap untouched. */
static constexpr float SUB_PIXEL_RADIUS = 0.5f * BRUSH_MIN_WIDTH_MOST;
/* The least half thickness (pixels) a stamp squashed by Roundness or Thickness keeps, so a pixel's middle always falls
 * in it on one row or column at least, and a hard or picture tip can't slip between them: a pixel's radius, as the
 * reference's Thickness ladder kept its thinnest stamps (half a pixel's thickness came out a pixel's). */
static constexpr float THIN_HALF_LEAST = 1.0f;
/* The least step (pixels) between stamps, however small they are and however small the spacing. Measured with the same
 * model (stamps of a pixel's radius, the smallest a soft one is drawn, flows 0.05 and 0.3, Anti-aliasing 1.6 and 0.5
 * px, steps that don't divide a pixel evenly): the line's middle row wavers along it by at most 1.4 levels of 255 at
 * steps up to 0.23 px, 2.6 to 4.6 at 0.37-0.48 and 5-23 at 0.73-0.98. A quarter of a pixel keeps the thinnest lines
 * even, and a line at most four stamps a pixel of its length. */
static constexpr float STEP_LEAST = 0.25f;
/* The least step for wide stamps (pixels): fitted to the reference's ladders, where stamps of any width never came
 * under a pixel apart. A wide stamp gains nothing from closer steps but paint piled on (a 40 pixel stamp at a Spacing
 * of 0.01 laid two and a half times the reference's), so stamps STEP_LEAST_WIDE pixels across or wider keep a pixel
 * between them, those a pixel across or thinner keep STEP_LEAST, and the floor grows evenly between, so a taper
 * through those widths shows no step. */
static constexpr float STEP_LEAST_FULL = 1.0f;
static constexpr float STEP_LEAST_WIDE = 4.0f;

/* The least step for a stamp `across` pixels wide on its narrower side (the line's own width, or Minimum Width's, before
 * a stamp under a pixel is drawn a pixel round, so the thinnest lines keep STEP_LEAST). */
static float stamp_step_least(float across)
{
  const float t = std::clamp((across - 1.0f) / (STEP_LEAST_WIDE - 1.0f), 0.0f, 1.0f);
  return STEP_LEAST + (STEP_LEAST_FULL - STEP_LEAST) * (std::isfinite(t) ? t : 0.0f);
}

/* The step (pixels) from a stamp of the brush's given size `r` (its radius, pixels) and thickness `thick`, the
 * spacing's dynamics `spaced`: Spacing is a share of the stamp's diameter, narrowed by its thickness too where it is
 * squashed with `spacing_thin`, so a thin stamp moving across its thin side stays solid; never under
 * stamp_step_least of its narrower side, measured from `floor_r` (the radius before a stamp under a pixel is drawn a
 * pixel round) where given, else `r`. */
static float stamp_step(const BrushSettings &b, float r, float thick, float spaced, float floor_r = -1.0f)
{
  const float across = b.spacing_thin ? std::clamp(thick, 0.0f, 1.0f) : 1.0f;
  const float step = 2.0f * std::max(r, 0.0f) * across * std::max(b.spacing, 0.0f) * std::max(spaced, 0.0f);
  const float least = stamp_step_least(2.0f * std::max(floor_r >= 0.0f ? floor_r : r, 0.0f) *
                                       std::clamp(thick, 0.0f, 1.0f));
  return step >= least && std::isfinite(step) ? step : least;
}

/* The least step (pixels) between a spray's places, times its particles' thickness (Roundness times the Thickness's
 * dynamics, at most 1): fitted to the reference's spray ladders, where a place came every Spacing of a particle's width
 * but never under a pixel (particles 6 pixels wide at a Spacing of 0.1, or under a pixel wide), and under it only by
 * the particles' thickness (at Roundness 0.5 the same particles' places came 0.6 pixels apart). */
static constexpr float SPRAY_STEP_LEAST = 1.0f;

/* The fewest particles a spray's place gets, whatever the Count's dynamics: fitted to the reference's spray cases,
 * where a Particle Density of 5 eased by pressure to under half a particle still sprayed one at every place and Random
 * never left a place empty (from 0.5 a Density of 2 came as one or two, rounded as pressure's 5.4 came as 5). */
static constexpr int SPRAY_COUNT_LEAST = 1;

/* The step (pixels) from a spray's place to the next: Spacing of a particle's width, `particle` its radius as set
 * times its own dynamics but the random one (not the brush's circle, which the Size's dynamics narrow), as stamp_step
 * goes by a stamp's; never under SPRAY_STEP_LEAST of its thickness `thick`. */
static float spray_step(const BrushSettings &b, float particle, float thick, float spaced)
{
  const float least = SPRAY_STEP_LEAST * std::clamp(thick, 0.0f, 1.0f);
  /* Its own least step only: stamp_step's (measured as from no width, so STEP_LEAST) never raises it. */
  return std::max(stamp_step(b, particle, thick, spaced, 0.0f), least);
}

/* What Flow by Spacing does to the flow of a stamp laid `step` pixels before the next, its spacing going by radius
 * `r`: the flow scaled by the step over a third of the diameter, never above the flow itself, so a line of close
 * stamps lays less paint each and comes out about as strong as one spaced a third of its width. The third is fitted to
 * the reference's spacing ladder: there every stamp laid Flow times 3 times its step over its diameter, at every
 * Spacing from 0.02 to 0.3 of the diameter and every pressure. */
static float flow_by_spacing(float flow, float step, float r)
{
  if (!(r > 0.0f) || !(step > 0.0f)) {
    return flow;
  }
  return flow * std::min(1.0f, 3.0f * step / (2.0f * r));
}

/* Size Wave: the width wandering smoothly along the line (Shape Along Stroke), down by up to its amount, a wave every
 * Wave Length; it draws no random numbers (wander). */
static float size_wave(const Maker &m, const Inputs &in)
{
  const BrushSettings &b = m.b;
  if (!b.shape_dynamics || !(b.size_variation_amp > 0.0f)) {
    return 1.0f;
  }
  const float w = wander(m.wander_seed, 1, in.along / std::max(m.wave_px, 1e-6f));
  return std::max(1.0f - std::clamp(b.size_variation_amp, 0.0f, 1.0f) * (0.5f + 0.5f * w), 0.0f);
}

/* A stamp at `pos` (pixels) on the line running `dir` there, the `n`th, from the place `at` and what the pen did there
 * (`in`): `base` its radius before its size's dynamics (pixels), which apply with `size_dynamics` (else only the random
 * factor of `opt.particle_size`, when given). `rnd`: the line's stream, of which it draws exactly one number. Gives back
 * its radius after its size's dynamics (`r_radius`), its thickness (Roundness times the Thickness's dynamics,
 * `r_thick`) and the radius its spacing goes by (`r_given`: as drawn, before its shape, times the brush's given size).
 *
 * Its size: the Size's dynamics times the point's own size (or, fixed, the point's own alone) and Size Wave. Its shape:
 * squashed across by a thickness under 1, stretched along by one over 1. Under a pixel (SUB_PIXEL_RADIUS), a soft stamp
 * (Anti-aliasing or Hardness) is drawn a pixel's radius round, the paint it lays (its amount) cut to its share of a
 * line that wide (its own width, but at least Minimum Width's), so the ink across a thin line goes with its width and
 * comes to that line's at a pixel's radius with no step. A hard one is drawn as it is, no narrower than Minimum Width.
 * One squashed thinner than that is kept THIN_HALF_LEAST thick. */
static TracedStamp make_stamp(const Maker &m, const Inputs &in, const Place &at, float2 pos, float dir, int64_t n,
                              float base, bool size_dynamics, TracedStream &rnd, float *r_radius = nullptr,
                              float *r_thick = nullptr, float *r_given = nullptr, const StampOptions &opt = {})
{
  const BrushSettings &b = m.b;
  const TracedStream stamp{rnd.next_u64()};
  const auto own = [&](StampDraw part) { return stamp.fork(uint64_t(part)); };
  TracedStamp s;
  s.x = pos.x;
  s.y = pos.y;
  /* The spacing's dynamics, given back to the laying. */
  if (opt.r_spacing) {
    TracedStream draw = own(StampDraw::Spacing);
    *opt.r_spacing = dynamic(b.dynamics[BrushDynamic::Spacing], in, draw);
  }
  /* Its size. */
  float size = 1.0f;
  if (size_dynamics) {
    TracedStream draw = own(StampDraw::Size);
    const float dyn = dynamic(b.dynamics[BrushDynamic::Size], in, draw);
    size = at.size_fixed ? at.size_scale : dyn * at.size_scale * size_wave(m, in);
  }
  else if (opt.particle_size) {
    TracedStream draw = own(StampDraw::Size);
    size = dynamic_random(*opt.particle_size, draw);
  }
  const float r = std::isfinite(base * size) ? std::max(base * size, 0.0f) : 0.0f;
  /* The tip's picture and flips. */
  {
    TracedStream draw = own(StampDraw::Image);
    s.image = brush_tip_image(b, n, m.images, m.list, [&]() { return draw.next(); });
    TracedStream fx = own(StampDraw::FlipX), fy = own(StampDraw::FlipY);
    s.flips = (brush_tip_flip(b.flip_x_mode, n, [&]() { return fx.next(); }) ? 1 : 0) |
              (brush_tip_flip(b.flip_y_mode, n, [&]() { return fy.next(); }) ? 2 : 0);
  }
  /* Its turn: a spray particle's facing, or the tip's Angle (times its dynamics) with the line's direction where the
   * stamps follow it, the pen's turn and Angle Drift; then Angle Jitter, evenly either way about it. */
  float angle;
  if (opt.facing) {
    angle = *opt.facing;
  }
  else {
    TracedStream draw = own(StampDraw::Rotation);
    angle = b.tip_angle * dynamic(b.dynamics[BrushDynamic::Rotation], in, draw) + (brush_aligned(b) ? dir : 0.0f) +
            pen_turn(b, at);
    if (b.shape_dynamics && b.angle_drift > 0.0f) {
      angle += b.angle_drift * 0.5f * wander(m.wander_seed, 2, in.along / std::max(m.wave_px, 1e-6f));
    }
  }
  if (const float jitter = brush_jitter(b); jitter > 0.0f) {
    TracedStream draw = own(StampDraw::Jitter);
    angle += (draw.next() - 0.5f) * jitter;
  }
  s.angle = std::isfinite(angle) ? angle : 0.0f;
  /* Thickness and Roundness. */
  float thick;
  {
    TracedStream draw = own(StampDraw::Thickness);
    thick = std::clamp(b.roundness, 0.01f, BRUSH_ROUNDNESS_MOST) *
            std::max(dynamic(b.dynamics[BrushDynamic::Thickness], in, draw), 0.0f);
  }
  /* Opacity (its cap), Opacity Jitter and flow. */
  {
    TracedStream draw = own(StampDraw::Opacity);
    /* A line that mixes lays every stamp at its full opacity, its Opacity dynamics left out, as the reference's
     * colour-mixing brushes do (random opacity, by speed alike); its tapers still fade it. */
    const float dyn = m.mix ? 1.0f : dynamic(b.dynamics[BrushDynamic::Opacity], in, draw);
    float cap = dyn * std::clamp(at.opacity, 0.0f, 1.0f);
    if (b.color_dynamics && b.opacity_jitter > 0.0f) {
      TracedStream jitter = own(StampDraw::OpacityJitter);
      cap *= 1.0f - std::clamp(b.opacity_jitter, 0.0f, 1.0f) * jitter.next();
    }
    s.cap = std::clamp(cap, 0.0f, 1.0f);
  }
  float flow;
  {
    TracedStream draw = own(StampDraw::Flow);
    const float dyn = dynamic(b.dynamics[BrushDynamic::Flow], in, draw);
    flow = std::clamp(b.flow, 0.0f, 1.0f) * std::max(at.flow_fixed ? at.flow_scale : dyn * at.flow_scale, 0.0f);
    flow = std::clamp(flow, 0.0f, 1.0f);
  }
  /* The shape, and stamps under a pixel or thinner than one. A picture keeps its own proportions, its longer side the
   * stamp's size (fitted to the reference's tip and spray cases: a 128 x 64 picture drawn 2:1, a 239 x 274 one
   * 0.872:1, spray pictures the same), before Roundness squashes or stretches it. */
  float aspect_x = 1.0f, aspect_y = 1.0f;
  if (m.image_tip && !m.aspects.empty()) {
    const float aspect = m.aspects[size_t(s.image) % m.aspects.size()];
    (aspect < 1.0f ? aspect_x : aspect_y) = aspect < 1.0f ? aspect : 1.0f / std::max(aspect, 1e-4f);
  }
  float rx = r * std::max(thick, 1.0f) * aspect_x, ry = r * std::min(thick, 1.0f) * aspect_y;
  float drawn = r;
  const bool soft = b.anti_alias > 0.0f || b.falloff != int(BrushFalloff::Constant);
  const float least = std::clamp(b.min_width, 0.0f, BRUSH_MIN_WIDTH_MOST);
  if (std::max(rx, ry) < SUB_PIXEL_RADIUS) {
    if (soft) {
      const float width = 2.0f * std::sqrt(rx * ry);
      const float share = std::clamp(std::max(width, least) / (2.0f * SUB_PIXEL_RADIUS), 0.0f, 1.0f);
      rx = ry = drawn = SUB_PIXEL_RADIUS;
      flow *= share;
    }
    else {
      rx = std::max(rx, 0.5f * least);
      ry = std::max(ry, 0.5f * least);
      drawn = std::max(r, 0.5f * least);
    }
  }
  else if (std::min(rx, ry) < THIN_HALF_LEAST) {
    (rx < ry ? rx : ry) = THIN_HALF_LEAST;
  }
  s.rx = rx;
  s.ry = ry;
  s.amount = flow;
  /* The grain's depth. */
  {
    TracedStream draw = own(StampDraw::Grain);
    s.depth = std::clamp(b.grain_depth * dynamic(b.dynamics[BrushDynamic::GrainDepth], in, draw), 0.0f, 1.0f);
  }
  /* Its colour: the line's (and sub colour, both after the colour changes), the layer colour laid on the drawing colour
   * by its blend, then mixed in by its share. */
  {
    TracedStream draw = own(StampDraw::Colors);
    const StampColors colors = opt.colors ? *opt.colors : stamp_colors(m, in, draw);
    float d[3] = {colors.main.r, colors.main.g, colors.main.b};
    float c[3] = {colors.sub.r, colors.sub.g, colors.sub.b};
    if (b.layer_color_on) {
      layer_color_blend(b.layer_color_blend, d, c);
    }
    float out[3] = {d[0], d[1], d[2]};
    if (colors.sub_share > 0.0f) {
      brush_mix(b, d, 1.0f - colors.sub_share, c, colors.sub_share, out);
    }
    s.r = std::clamp(out[0], 0.0f, 1.0f);
    s.g = std::clamp(out[1], 0.0f, 1.0f);
    s.b = std::clamp(out[2], 0.0f, 1.0f);
  }
  /* Mixing with what is under it: its own paint's share (1 less Color Pickup, its dynamics, then Pressure's take),
   * its paint's density (1 less Require Paint Under) and Blend's blur radius. */
  if (m.mix) {
    TracedStream paint = own(StampDraw::Paint), density = own(StampDraw::Density), blur = own(StampDraw::Blur);
    const float own_paint = std::clamp(
        (1.0f - std::clamp(b.raster_strength, 0.0f, 1.0f)) * dynamic(b.dynamics[BrushDynamic::PaintAmount], in, paint),
        0.0f, 1.0f);
    s.paint = brush_own_paint(own_paint, b.raster_pressure, in.pressure);
    s.density = std::clamp((1.0f - std::clamp(b.raster_wetness, 0.0f, 1.0f)) *
                               dynamic(b.dynamics[BrushDynamic::PaintDensity], in, density),
                           0.0f, 1.0f);
    /* Blur Follows Size: a third of the stamp's own size (its width across, rx + ry), as its tooltip promises. */
    const float reach = b.raster_blur_follows ? (rx + ry) / 3.0f :
                                                std::max(b.raster_blur, 0.0f) * m.r0;
    s.blur = std::max(reach * dynamic(b.dynamics[BrushDynamic::Blur], in, blur), 0.0f);
  }
  if (r_radius) {
    *r_radius = r;
  }
  if (r_thick) {
    *r_thick = thick;
  }
  if (r_given) {
    *r_given = drawn * std::max(b.given_size, 0.0f);
  }
  return s;
}

/* Taper By Speed: how many of the pen's samples at each end a taper may reach over. At the 7.5 ms reports of the
 * tablet in tests/data/pen_lines.json, 8 are 60 ms of the pen: its quick loopy line (1.9 pixels a millisecond at its
 * middle speed, samples 14 pixels apart) reaches 115 pixels, past an ordinary taper, while its slower one (0.7, samples
 * 5 apart) reaches 40 and a careful line at 0.1 only 6, so the slower a line is begun or ended, the shorter its taper. */
static constexpr size_t TAPER_SPEED_SAMPLES = 8;

/* The start and end tapers' lengths (raster pixels) for a line `total` long, of pieces `lengths` long (one from each
 * sample to the next), and Fade Out's length (0: none). The end taper is there while the line is drawn too, reaching
 * back from wherever the pen is, so what is drawn is what stays. */
static void taper_lengths(const BrushSettings &b, float r0, float ps, float total, const std::vector<float> &lengths,
                          float &in, float &out, float &fade)
{
  fade = b.fade_on ? std::max(b.fade_length / ps, 0.0f) : 0.0f;
  switch (BrushTaperKind(b.taper_kind)) {
    case BrushTaperKind::Length:
      in = b.taper_start_length / ps;
      out = b.taper_end_length / ps;
      break;
    case BrushTaperKind::Share:
      in = b.taper_start_share * total;
      out = b.taper_end_share * total;
      break;
    default:
      in = b.draw_start_taper * TAPER_WIDTHS * 2.0f * r0;
      out = (b.draw_taper_same ? b.draw_start_taper : b.draw_end_taper) * TAPER_WIDTHS * 2.0f * r0;
      break;
  }
  const bool same = BrushTaperKind(b.taper_kind) == BrushTaperKind::Widths && b.draw_taper_same;
  in = b.taper_on && b.taper_start_on ? std::max(in, 0.0f) : 0.0f;
  out = b.taper_on && (same ? b.taper_start_on : b.taper_end_on) ? std::max(out, 0.0f) : 0.0f;
  /* Taper By Speed (Shorter When Drawn Slowly): each taper no longer than the pen went over the line's first (or
   * last) TAPER_SPEED_SAMPLES samples, the pieces being one from each sample to the next. Drawn quickly the samples
   * are far apart and the tapers keep their length; drawn slowly they are close together and the tapers shrink with
   * them. (Post-Smoothing keeps those samples for it: post_correct.) */
  if (b.taper_by_speed && !lengths.empty()) {
    const size_t n = std::min(lengths.size(), TAPER_SPEED_SAMPLES);
    float first = 0.0f, last = 0.0f;
    for (size_t i = 0; i < n; i++) {
      first += lengths[i];
      last += lengths[lengths.size() - 1 - i];
    }
    in = std::min(in, first);
    out = std::min(out, last);
  }
  /* Tapers longer than the line together are shortened to fit it, each keeping its share. */
  if (in + out > total && in + out > 0.0f) {
    const float fit = std::max(total, 0.0f) / (in + out);
    in *= fit;
    out *= fit;
  }
}

/* How much of the line's width a stamp `d` along it gets from the tapers. Every way of giving the lengths takes each
 * end's shape (Same Start and End, only in widths: the start's for both); Fade Out its own shape, from the line's full
 * width at its start to the thinnest where the fade is done. */
static float taper_at(const BrushSettings &b, float d, float total, float in, float out, float fade)
{
  const bool same = BrushTaperKind(b.taper_kind) == BrushTaperKind::Widths && b.draw_taper_same;
  const int end_shape = same ? b.draw_start_taper_shape : b.draw_end_taper_shape;
  const TimingCurve &end_curve = same ? b.draw_start_taper_curve : b.draw_end_taper_curve;
  float t = 1.0f;
  if (fade > 0.0f) {
    t *= taper_shape_at(b.fade_shape, b.fade_curve, std::clamp(1.0f - d / fade, 0.0f, 1.0f));
  }
  if (in > 0.0f) {
    t *= taper_shape_at(b.draw_start_taper_shape, b.draw_start_taper_curve, std::clamp(d / in, 0.0f, 1.0f));
  }
  if (out > 0.0f) {
    t *= taper_shape_at(end_shape, end_curve, std::clamp((total - d) / out, 0.0f, 1.0f));
  }
  return t;
}

float traced_taper_bar_unit(const BrushSettings &b, float thick)
{
  return (b.draw_size > 0.0f ? b.draw_size : 0.01f) / std::max(thick, 1e-3f);
}

std::vector<float> traced_taper_bar(const BrushSettings &brush, int n, float thick)
{
  BrushSettings b = brush;
  b.taper_by_speed = false;
  n = std::max(n, 2);
  const std::vector<float> lengths(static_cast<size_t>(n), 1.0f);
  float in = 0.0f, out = 0.0f, fade = 0.0f;
  taper_lengths(b, thick * 0.5f, traced_taper_bar_unit(b, thick), float(n), lengths, in, out, fade);
  std::vector<float> widths(static_cast<size_t>(n));
  for (int i = 0; i < n; i++) {
    widths[size_t(i)] = taper_at(b, float(i) + 0.5f, float(n), in, out, fade);
  }
  return widths;
}

/* Where a stamp was laid on the path: its piece, the chord it is on (the `step`th of `steps`), how far along that chord,
 * the way the chord runs, and how far a spray particle is from the path there. A vector line's stamps are carried onto
 * the line as it is shown by these. */
struct StampAt {
  int piece = 0, step = 1, steps = 1;
  float f = 0.0f, dir = 0.0f;
  float2 off{0.0f, 0.0f};
  /* How far along its piece by distance (0-1): what its width is read at. */
  float share = 0.0f;
  /* How far into its chord it was laid (pixels) and the chord's length then: carried onto a chord the same length,
   * it goes where it was laid to the last bit (stamp_carried). */
  float into = 0.0f, chord = 0.0f;
  /* How far along the whole line it was laid (from its start, whichever way it was laid) and the step to the place
   * after it: what Along the Stroke's Ends and Boil's shift go by. */
  float along = 0.0f, gap = 0.0f;
  /* What an ordinary stamp was made from (make_stamp's pen inputs, place, way and number, and the random stream as it
   * stood), so one like it can be made again with numbers of its own: a stamp Fade In adds beside it (stamp_remade).
   * Off for a scattered, sprayed or ribbon stamp. */
  bool remake = false;
  BrushInputs in;
  Place place;
  float made_dir = 0.0f;
  int64_t n = 0;
  TracedStream rnd;
};

/* How traced_stamps_on walks the pieces: backwards (the pieces given reversed, so the line is laid from its end: the
 * tapers and the way stamps face still the line's own), from `start_at` along them, the first place dropped (1), kept
 * (0) or dropped only when stamps turn with the line (-1, as a line is laid). */
struct LayWay {
  bool backwards = false;
  float start_at = 0.0f;
  int drop_first = -1;
};

/* Where the laying stood at the start of a piece: all it carries from the pieces before. */
struct StampsCheckpoint {
  bool ribbon_started = false;
  int64_t ribbon_done = 0;
  TracedStream rnd, ribbon_rnd;
  int64_t n = 0;
  bool unturned = false;
  float next = 0.0f, done = 0.0f, ribbon_at = 0.0f;
  int ribbon_image = 0, ribbon_flips = 0;
  size_t stamps = 0, ats = 0;
};

/* A line laid again as it grows: laying starts again at piece `from` (its checkpoint, and the stamps before it, left
 * from the last time), and each piece's checkpoint is kept for the next time, with the end's after the last. */
struct StampsResume {
  int from = 0;
  std::vector<StampsCheckpoint> at_piece;
  /* What the tapers came to: laying may start again only where they are the same. */
  float taper_in = 0.0f, taper_out = 0.0f, taper_fade = 0.0f, total = 0.0f;
};

/* Scattering at one place `at` on the line running `dir` there (its `n`th), the line's pixel `ps` layer units: its
 * stamps onto `out` and each one's offset from the place onto `offs`. Draws exactly one number from the line's stream
 * `rnd`: the place's own stream is forked from it, and each stamp's from that by its number, so Count, Count Jitter or
 * Particle Density changing leaves the other stamps where they were. Gives back the radius the step to the next place
 * goes by, and `step_thick` the thickness it goes by.
 *
 * Scattering: Count stamps (times its dynamics; fewer at random by up to Count Jitter), each of the brush's size at
 * the place (the Size's dynamics but its random input, which is each stamp's own), pushed off the place by up to
 * Scatter (times its own dynamics) of that size's width: across the line, or anywhere in a disc with Both Axes, out from
 * the middle by Bias (brush_spray_share). The step goes by that size as given.
 *
 * Spray: Particle Density particles (times the Count's dynamics, at least SPRAY_COUNT_LEAST) anywhere in the brush's
 * circle, its radius the brush's size there as given (the Size's dynamics and tapers narrow only the circle), out from
 * its middle by Spray Deviation (brush_spray_reach); each Particle Size wide (Pixels: in document units; Percent: a
 * share of the brush's size as set), times its own dynamics alone (their random input each particle's own, the rest the
 * place's), facing by Direction of Particle and turned by its angle more (with Random a share of it, from its Minimum),
 * the place's colours shared by its particles. The step goes by a particle as set times its dynamics but the random
 * one and the brush's given size, as a stamp's goes by its size as given (spray_step), and `step_thick` is the first
 * particle's thickness: as the reference sprays, a place every Spacing of a particle's width, whatever the circle's
 * size (with a given size of 0.67 its places came 0.67 as far apart, its particles as wide).
 *
 * Fixed Places put the stamps where the brush's list says (Count, Count Jitter and Bias left aside), in the push's
 * reach (Spray: the circle's) from the middle, turned as the stamp is before its random turns: the tip's Angle, and
 * the line's direction where the stamps follow it. */
static float scattered_place(const Maker &m, const Inputs &in, const Place &at, float dir, int64_t n, float ps,
                             TracedStream &rnd, std::vector<TracedStamp> &out, std::vector<float2> &offs,
                             float &step_thick)
{
  const BrushSettings &b = m.b;
  /* The place's stream, and its parts' (each stamp's from STAMPS on); its seed numbers its particles' place. */
  const uint64_t place_seed = rnd.next_u64();
  const TracedStream place{place_seed};
  const uint32_t place_number = uint32_t(place_seed ^ (place_seed >> 32)) | 1u;
  enum : uint64_t { SIZE = 1, COUNT, COUNT_JITTER, REACH, COLORS, STAMPS = 1024 };
  const auto own = [&](uint64_t part) { return place.fork(part); };
  step_thick = 1.0f;
  const bool fixed = b.spray_fixed && !m.spray_places.empty();
  const float given = std::max(b.given_size, 0.0f);
  /* The brush's size at the place but its random input. */
  const float steady = at.size_fixed ? at.size_scale :
                                       dynamic_steady(b.dynamics[BrushDynamic::Size], in) * at.size_scale *
                                           size_wave(m, in);
  const float pattern_turn = (brush_aligned(b) ? dir : 0.0f) + b.tip_angle + pen_turn(b, at);
  const float pc = std::cos(pattern_turn), psn = std::sin(pattern_turn);
  const auto pattern = [&](size_t i, float reach) {
    const float2 q = m.spray_places[i];
    return float2(q.x * pc - q.y * psn, q.x * psn + q.y * pc) * reach;
  };
  TracedStream count_draw = own(COUNT);
  const float count_set = float(std::clamp(b.count, 1, BRUSH_COUNT_MOST)) *
                          std::max(dynamic(b.dynamics[BrushDynamic::Count], in, count_draw), 0.0f);
  const int count_least = brush_sprays(b) ? SPRAY_COUNT_LEAST : 0;
  int count = fixed ? int(m.spray_places.size()) :
                      std::clamp(int(std::lround(count_set)), count_least, BRUSH_COUNT_MOST);
  if (brush_sprays(b)) {
    TracedStream size_draw = own(SIZE);
    const float circle_random = at.size_fixed ? 1.0f : dynamic_random(b.dynamics[BrushDynamic::Size], size_draw);
    const float circle = std::max(m.r0 * steady * circle_random, 0.0f) * given;
    float particle = b.particle_unit == int(BrushParticleUnit::Pixels) ?
                         0.5f * std::max(b.particle_size, 0.0f) / std::max(ps, 1e-9f) :
                         std::max(b.particle_size, 0.0f) * m.r0;
    particle *= std::max(dynamic_steady(b.dynamics[BrushDynamic::ParticleSize], in), 0.0f);
    /* A circle the Size's dynamics take to nothing lays no particles, as the reference's spray lays none at size 0: a
     * second brush whose Size follows the pen's lean, drawn by a mouse (no lean), laid them all down the middle.
     * Nothing to a thousandth of a pixel: an input's curve reads back a hair off 0 at its end (2.7e-19). */
    if (!(circle >= 1e-3f)) {
      return particle * given;
    }
    TracedStream colors_draw = own(COLORS);
    const StampColors colors = stamp_colors(m, in, colors_draw);
    for (int i = 0; i < count; i++) {
      TracedStream draw = own(STAMPS + uint64_t(i));
      float2 off;
      if (fixed) {
        off = pattern(size_t(i), circle);
      }
      else {
        const float a = 2.0f * PI * draw.next();
        const float u = draw.next();
        off = float2(std::cos(a), std::sin(a)) *
              (circle * brush_spray_reach(b.spray_bias, u, [&]() { return draw.next(); }));
      }
      float facing = 0.0f;
      switch (BrushParticleDirection(std::clamp(b.particle_direction, 0, BRUSH_PARTICLE_DIRECTION_COUNT - 1))) {
        case BrushParticleDirection::None:
          break;
        case BrushParticleDirection::Line:
          facing = dir;
          break;
        case BrushParticleDirection::WholeSpray:
          facing = b.tip_angle;
          break;
        case BrushParticleDirection::TowardCenter:
          facing = length(off) > 1e-6f ? std::atan2(-off.y, -off.x) : dir;
          break;
      }
      const float min_share = std::clamp(b.particle_angle_min, 0.0f, 1.0f);
      facing += b.particle_angle * (b.particle_angle_random ? min_share + (1.0f - min_share) * draw.next() : 1.0f);
      StampOptions opt;
      opt.colors = &colors;
      opt.particle_size = &b.dynamics[BrushDynamic::ParticleSize];
      opt.facing = &facing;
      float thick = 1.0f;
      out.push_back(make_stamp(m, in, at, at.pos + off, dir, n, particle, false, draw, nullptr, &thick, nullptr, opt));
      /* Its place, where mixing takes up what is under all the place's particles at once (PICK_BY_PLACE). */
      out.back().pick_place = place_number;
      offs.push_back(off);
      if (i == 0) {
        step_thick = thick;
      }
    }
    return particle * given;
  }
  /* Scattering: each stamp the place's size, pushed off it. */
  const float size = std::max(m.r0 * steady, 0.0f);
  TracedStream reach_draw = own(REACH);
  const float reach = std::max(b.scatter, 0.0f) *
                      std::max(dynamic(b.dynamics[BrushDynamic::Scatter], in, reach_draw), 0.0f) * 2.0f * size;
  if (!fixed && b.count_jitter > 0.0f) {
    TracedStream jitter = own(COUNT_JITTER);
    count = int(std::lround(float(count) * (1.0f - std::clamp(b.count_jitter, 0.0f, 1.0f) * jitter.next())));
  }
  const float2 across{-std::sin(dir), std::cos(dir)};
  StampOptions opt;
  /* The Size's random input is each stamp's own (none where the point's size is fixed). */
  opt.particle_size = at.size_fixed ? nullptr : &b.dynamics[BrushDynamic::Size];
  for (int i = 0; i < count; i++) {
    TracedStream draw = own(STAMPS + uint64_t(i));
    float2 off;
    if (fixed) {
      off = pattern(size_t(i), reach);
    }
    else if (b.scatter_both) {
      const float a = 2.0f * PI * draw.next();
      off = float2(std::cos(a), std::sin(a)) * (reach * brush_spray_share(b.spray_bias, draw.next(), 2));
    }
    else {
      const float side = draw.next() < 0.5f ? -1.0f : 1.0f;
      off = across * (side * reach * brush_spray_share(b.spray_bias, draw.next(), 1));
    }
    float thick = 1.0f;
    out.push_back(make_stamp(m, in, at, at.pos + off, dir, n, size, false, draw, nullptr, &thick, nullptr, opt));
    offs.push_back(off);
    if (i == 0) {
      step_thick = thick;
    }
  }
  return size * given;
}

/* What a line's stamps start from: the Maker's state for a new line, and a once-per-line colour change (drawn from
 * `rnd`, the line's stream, at the place `first` it starts). */
static void maker_line_start(Maker &m, const Place &first, TracedStream &rnd)
{
  const BrushSettings &b = m.b;
  m.line_main = m.main;
  m.line_sub = m.sub;
  m.line_colors = false;
  m.spray_places = brush_spray_places(b);
  m.ribbon_at = 0.0f;
  m.ribbon_image = m.ribbon_flips = 0;
  m.ribbon_started = false;
  m.ribbon_done = 0;
  m.ribbon_mid = -1.0f;
  /* The line's colour number is drawn whether the colour changes once a line or not, so switching it leaves every
   * stamp's numbers as they were. */
  TracedStream line_rnd{rnd.next_u64()};
  if (b.color_per_line) {
    /* The colour changes once, for the whole stroke, at its start. */
    Inputs in;
    in.pressure = first.pressure;
    in.tilt = first.tilt;
    in.speed = first.speed;
    color_change(m, in, line_rnd, m.line_main, m.line_sub);
    m.line_colors = true;
  }
}

/* The stamps along `pieces`, in the order laid (`first`: the place the line starts, for a once-per-line colour and a
 * line with no pieces); with `r_at`, where each was laid. With `resume`, from its piece on (the stamps before kept in
 * `out` and `r_at`), when the tapers allow: what a stamp is depends only on the pieces up to it, unless an end taper
 * reaches back from the line's end. */
static void traced_stamps_on(const std::vector<Piece> &pieces, const Place &first, Maker &m, float ps,
                             uint32_t seed, std::vector<TracedStamp> &out, std::vector<StampAt> *r_at,
                             StampsResume *resume = nullptr, const LayWay &way = LayWay())
{
  const BrushSettings &b = m.b;
  TracedStream rnd{seed};
  if (!m.wander_seeded) {
    m.wander_seed = seed;
  }
  /* Wave Length is a share of the frame's height (2 units). */
  m.wave_px = std::max(std::max(b.size_variation_scale, 0.01f) * 2.0f / std::max(ps, 1e-9f), 1.0f);
  int from = resume ? resume->from : 0;
  if (from <= 0) {
    out.clear();
    if (r_at) {
      r_at->clear();
    }
  }
  maker_line_start(m, first, rnd);
  /* Stretched wins over Scattering: a strip has to stay on the line. */
  const bool ribbon = b.ribbon && m.image_tip;
  const bool scatters = brush_scatters(b) && !ribbon;
  std::vector<float> lengths;
  float total = 0.0f;
  for (const Piece &p : pieces) {
    lengths.push_back(piece_length(p));
    total += lengths.back();
  }
  float taper_in = 0.0f, taper_out = 0.0f, taper_fade = 0.0f;
  if (way.backwards) {
    /* The tapers are the line's own: worked out over its pieces the way it runs. */
    std::vector<float> forwards(lengths.rbegin(), lengths.rend());
    taper_lengths(b, m.r0, ps, total, forwards, taper_in, taper_out, taper_fade);
  }
  else {
    taper_lengths(b, m.r0, ps, total, lengths, taper_in, taper_out, taper_fade);
  }
  /* Stretched: the copies fitted to the line, the pattern pinned at its end or middle, from a first pass measuring the
   * line in copies (with tapers and pressure as they are); the strip starting `ribbon_phase` into its first copy. */
  if (ribbon && !m.ribbon_measuring) {
    m.ribbon_fit = 1.0f;
    m.ribbon_keyed = false;
    m.ribbon_first = 0;
    m.ribbon_way = 1;
    float phase = m.ribbon_phase - std::floor(m.ribbon_phase);
    const int pin = m.ribbon_from;
    if (b.stretch_fit || pin != int(BrushAnimFrom::Start)) {
      Maker probe = m;
      probe.ribbon_measuring = true;
      probe.ribbon_phase = 0.0f;
      std::vector<TracedStamp> scratch;
      traced_stamps_on(pieces, first, probe, ps, seed, scratch, nullptr, nullptr, way);
      const float x = probe.ribbon_copies;
      if (b.stretch_fit && x > 0.0f) {
        const float whole = std::max(1.0f, std::round(x));
        m.ribbon_fit = x / whole;
        if (pin == int(BrushAnimFrom::End)) {
          m.ribbon_keyed = true;
          m.ribbon_first = int64_t(whole) - 1;
          m.ribbon_way = -1;
        }
        else if (pin == int(BrushAnimFrom::Middle)) {
          m.ribbon_keyed = true;
          m.ribbon_first = -int64_t(whole) / 2;
        }
      }
      else if (pin == int(BrushAnimFrom::End) && x > 0.0f) {
        /* A copy's end at the line's end; numbered back from there. */
        const float lead = std::ceil(x) - x;
        phase = lead + phase - std::floor(lead + phase);
        m.ribbon_keyed = true;
        m.ribbon_first = int64_t(std::ceil(x + phase - 1e-4f)) - 1;
        m.ribbon_way = -1;
      }
      else if (pin == int(BrushAnimFrom::Middle) && probe.ribbon_mid >= 0.0f) {
        /* A copy's start at the line's middle; numbered from there both ways. */
        const float xm = probe.ribbon_mid, lead = std::ceil(xm) - xm;
        phase = lead + phase - std::floor(lead + phase);
        m.ribbon_keyed = true;
        m.ribbon_first = -int64_t(std::lround(xm + phase));
      }
    }
    m.ribbon_at = phase;
    if (resume && (b.stretch_fit || m.ribbon_keyed || phase > 0.0f)) {
      /* Fitted or pinned, every copy can change with the line's length: laid again whole. */
      from = 0;
      out.clear();
      if (r_at) {
        r_at->clear();
      }
    }
  }
  int64_t n = 0;
  /* Turned by the line's direction, the first stamp has none yet: it is made (drawing its numbers) but not laid. A line
   * of no length (a tap on a vector layer: two knots on one spot) never gets a second, so its one is laid, as a dot's. */
  bool unturned = way.drop_first < 0 ? brush_aligned(b) && total > 0.0f : way.drop_first > 0;
  if (resume) {
    /* An end taper as long as before reaches back from wherever the end now is: laid again from the piece it reached
     * last time (a stamp before that was laid at its full width, and still is). */
    if (from > 0 && taper_out > 0.0f && taper_out == resume->taper_out && total != resume->total) {
      const float reached = resume->total - taper_out;
      float along = 0.0f;
      int k = 0;
      while (k < from && size_t(k) < lengths.size() && along + lengths[size_t(k)] <= reached) {
        along += lengths[size_t(k)];
        k++;
      }
      from = k;
    }
    /* Tapers that came to something else lay it all again. */
    if (from > 0 && (taper_in != resume->taper_in || taper_fade != resume->taper_fade || taper_out != resume->taper_out ||
                     size_t(from) >= resume->at_piece.size() || size_t(from) > pieces.size()))
    {
      from = 0;
      out.clear();
      if (r_at) {
        r_at->clear();
      }
    }
    resume->from = from;
    resume->taper_in = taper_in;
    resume->taper_out = taper_out;
    resume->taper_fade = taper_fade;
    resume->total = total;
    resume->at_piece.resize(pieces.size() + 1);
  }
  /* Where the stamps being laid are. */
  StampAt where;
  /* Where the line is `dist` on from a place laid at `w` and the way it runs there, chord by chord as the walk below
   * goes (so where the next stamp `dist` on is laid); past the line's end, straight on. False without a place. */
  /* `dist` on along the path from `w`, laid at `from`. */
  const auto ahead_of = [&](const StampAt &w, float dist, float2 from, float2 &r_pos, float &r_dir) {
    if (w.piece < 0 || size_t(w.piece) >= pieces.size()) {
      return false;
    }
    size_t k = size_t(w.piece);
    int i = w.step, steps = w.steps;
    float f = w.f;
    float2 last = pieces[k].a.pos;
    float last_dir = w.dir;
    for (;;) {
      const Piece &p = pieces[k];
      const float2 a = i == 1 ? p.a.pos : piece_at(p, float(i - 1) / float(steps));
      const float2 b = piece_at(p, float(i) / float(steps));
      const float chord = distance(a, b);
      if (chord > 0.0f) {
        const float dir = std::atan2(b.y - a.y, b.x - a.x);
        const float left = chord * (1.0f - f);
        if (dist <= left) {
          /* From where the stamp was laid by the chord's direction (as it was laid), not by a share of the chord. */
          r_pos = from + (b - a) * (1.0f / chord) * dist;
          r_dir = dir;
          return true;
        }
        dist -= left;
        last_dir = dir;
      }
      last = b;
      from = b;
      f = 0.0f;
      if (++i > steps) {
        if (++k >= pieces.size()) {
          r_pos = last + float2(std::cos(last_dir), std::sin(last_dir)) * dist;
          r_dir = last_dir;
          return true;
        }
        i = 1;
        steps = piece_steps(pieces[k]);
      }
    }
  };
  const auto record = [&](float2 off) {
    if (r_at) {
      where.off = off;
      r_at->push_back(where);
    }
  };
  const auto lay = [&](const Place &at, float dist, float dir) {
    /* Laid backwards, how far along the line it is and the way the line runs there are the line's own. */
    if (way.backwards) {
      dist = total - dist;
      dir += PI;
    }
    where.along = dist;
    where.remake = false;
    Inputs in;
    in.pressure = at.pressure;
    in.tilt = at.tilt;
    in.speed = at.speed;
    in.taper = taper_at(b, dist, total, taper_in, taper_out, taper_fade);
    in.along = dist;
    /* The spacing to the next stamp is measured from this one's radius before its shape (a spray's from its
     * particles') and its thickness. */
    float step_r, step_thick = 1.0f, floor_r = -1.0f;
    /* The spacing's dynamics (an ordinary stamp draws them among its own; -1: not yet). */
    float spaced = -1.0f;
    const size_t first_laid = out.size(), first_at = r_at ? r_at->size() : 0;
    const bool drop = unturned && !ribbon;
    unturned = false;
    if (scatters) {
      /* Each stamp of the place keeps what it was made from: a place Fade In adds is laid again whole. */
      where.remake = true;
      where.in = in;
      where.place = at;
      where.made_dir = dir;
      where.n = n;
      where.rnd = rnd;
      std::vector<float2> offs;
      const size_t before = out.size();
      step_r = scattered_place(m, in, at, dir, n, ps, rnd, out, offs, step_thick);
      for (size_t i = 0; i < offs.size() && before + i < out.size(); i++) {
        record(offs[i]);
      }
    }
    else if (ribbon) {
      /* A slice of the picture 4 pixels long (shorter to finish it), from here on along the line; the picture is the
       * stamp's size across and keeps its own shape along, times the thickness (a long strip runs a long way). */
      float r = 0.0f, thick = 1.0f;
      /* What is left of the line: the last slice ends at its end (a closed line's at its start, joined there). */
      const float left = total - dist;
      if (m.ribbon_started && left < 0.05f) {
        return 4.0f;
      }
      const bool new_copy = !m.ribbon_started || m.ribbon_at <= 0.0f;
      /* Pinned, a copy's numbers go by its place from the pin, so it keeps its look as the line changes at the other
       * end; else they come from the line's stream as it stands. */
      const int64_t copy = m.ribbon_first + m.ribbon_way * m.ribbon_done;
      if (new_copy) {
        m.ribbon_rnd = m.ribbon_keyed ? TracedStream{seed ^ (uint32_t(uint64_t(copy) * 0x9e3779b1u) + 0x7f4a7c15u)} : rnd;
      }
      TracedStream draws = m.ribbon_rnd;
      const int64_t made_n = m.ribbon_keyed ? copy + (int64_t(1) << 40) : n;
      TracedStamp s = make_stamp(m, in, at, at.pos, dir, made_n, m.r0, true, draws, &r, &thick);
      if (new_copy) {
        m.ribbon_image = s.image;
        m.ribbon_flips = s.flips;
        if (!m.ribbon_keyed) {
          rnd = draws;
        }
        m.ribbon_started = true;
      }
      const int quarter = ((int(std::lround(b.tip_angle / (0.5f * PI))) % 4) + 4) % 4;
      const float aspect = m.aspects.empty() ? 1.0f : m.aspects[size_t(m.ribbon_image) % m.aspects.size()];
      const float shape = quarter % 2 == 0 ? 1.0f / std::max(aspect, 1e-4f) : aspect;
      const float length = 2.0f * r * thick * shape * std::clamp(b.stretch_length, BRUSH_STRETCH_LENGTH_LEAST,
                                                                  BRUSH_STRETCH_LENGTH_MOST) * m.ribbon_fit;
      if (length <= 1e-4f || r <= 0.0f) {
        return 4.0f;
      }
      float step = std::max(std::min(4.0f, (1.0f - m.ribbon_at) * length), 0.01f);
      if (left > 0.0f) {
        step = std::max(std::min(step, left), 0.01f);
      }
      if (m.ribbon_measuring && m.ribbon_mid < 0.0f && dist + step >= 0.5f * total) {
        m.ribbon_mid = float(m.ribbon_done) + m.ribbon_at + std::max(0.5f * total - dist, 0.0f) / length;
      }
      s.angle = dir + 0.5f * PI * float(1 + quarter);
      s.image = m.ribbon_image;
      s.flips = m.ribbon_flips;
      s.slice_axis = quarter % 2 == 0 ? 1 : 0;
      s.slice_turn = 0.5f * PI * float(1 + quarter);
      /* Its far edge where the next slice starts, `step` on along the line (one strip, no gap round a curve). */
      float2 end;
      float end_dir = dir;
      if (ahead_of(where, step, at.pos, end, end_dir)) {
        s.end_x = end.x;
        s.end_y = end.y;
        s.end_dir = end_dir;
        s.end_set = 1;
      }
      s.slice0 = m.ribbon_at;
      s.slice1 = std::min(1.0f, m.ribbon_at + step / length);
      (s.slice_axis == 1 ? s.rx : s.ry) = r;
      (s.slice_axis == 1 ? s.ry : s.rx) = 0.5f * step;
      const float2 ahead{std::cos(dir) * 0.5f * step, std::sin(dir) * 0.5f * step};
      s.x = at.pos.x + ahead.x;
      s.y = at.pos.y + ahead.y;
      s.along = dist;
      s.line_dir = way.backwards ? dir - PI : dir;
      s.copy_fit = m.ribbon_fit;
      if (!m.ribbon_measuring) {
        out.push_back(s);
        record(ahead);
      }
      const bool done_copy = s.slice1 >= 1.0f - 1e-5f;
      m.ribbon_at = done_copy ? 0.0f : s.slice1;
      if (done_copy) {
        n++;
        m.ribbon_done++;
      }
      m.ribbon_copies = float(m.ribbon_done) + m.ribbon_at;
      return step;
    }
    else {
      float r = 0.0f, own_r = 0.0f;
      StampOptions opt;
      opt.r_spacing = &spaced;
      where.remake = true;
      where.in = in;
      where.place = at;
      where.made_dir = dir;
      where.n = n;
      where.rnd = rnd;
      out.push_back(make_stamp(m, in, at, at.pos, dir, n, m.r0, true, rnd, &own_r, &step_thick, &r, opt));
      record({0.0f, 0.0f});
      step_r = r;
      /* The width the least step goes by: the line's own, or Minimum Width's where that holds it wider, so a line held
       * to a width steps as one that wide. */
      floor_r = std::max(own_r * std::max(b.given_size, 0.0f), 0.5f * std::clamp(b.min_width, 0.0f, BRUSH_MIN_WIDTH_MOST));
    }
    n++;
    /* Its step is still from its size. */
    const auto dropped = [&]() {
      if (drop) {
        out.resize(first_laid);
        if (r_at) {
          r_at->resize(first_at);
        }
      }
    };
    if (spaced < 0.0f) {
      /* A scattered place's spacing from a stream of its own, drawing nothing from the line's. */
      TracedStream draw = rnd.fork(uint64_t(StampDraw::Spacing));
      spaced = dynamic(b.dynamics[BrushDynamic::Spacing], in, draw);
    }
    /* The step to the next place, from the radius this one's spacing goes by (stamp_step). With Flow by Spacing each
     * stamp laid here lays less as the step is shorter (flow_by_spacing). */
    const float step = scatters && brush_sprays(b) ? spray_step(b, step_r, step_thick, spaced) :
                                                     stamp_step(b, step_r, step_thick, spaced, floor_r);
    if (b.flow_by_spacing) {
      for (size_t i = first_laid; i < out.size(); i++) {
        out[i].amount = flow_by_spacing(out[i].amount, step, step_r);
      }
    }
    if (r_at) {
      for (size_t i = first_at; i < r_at->size(); i++) {
        (*r_at)[i].gap = step;
      }
    }
    for (size_t i = first_laid; i < out.size(); i++) {
      out[i].along = dist;
      out[i].line_dir = way.backwards ? dir - PI : dir;
    }
    dropped();
    return step;
  };
  if (pieces.empty()) {
    /* A dot keeps its one stamp. */
    unturned = false;
    where = StampAt();
    where.piece = -1;
    lay(first, 0.0f, 0.0f);
    return;
  }
  /* The distance to the next stamp: the first at the start (or as far along as the way starts). */
  float next = std::max(way.start_at, 0.0f), done = 0.0f;
  const auto keep = [&](size_t k) {
    if (!resume) {
      return;
    }
    StampsCheckpoint &c = resume->at_piece[k];
    c.rnd = rnd;
    c.ribbon_rnd = m.ribbon_rnd;
    c.n = n;
    c.unturned = unturned;
    c.next = next;
    c.done = done;
    c.ribbon_at = m.ribbon_at;
    c.ribbon_image = m.ribbon_image;
    c.ribbon_flips = m.ribbon_flips;
    c.ribbon_started = m.ribbon_started;
    c.ribbon_done = m.ribbon_done;
    c.stamps = out.size();
    c.ats = r_at ? r_at->size() : 0;
  };
  size_t start = 0;
  if (resume && from > 0) {
    const StampsCheckpoint &c = resume->at_piece[size_t(from)];
    rnd = c.rnd;
    m.ribbon_rnd = c.ribbon_rnd;
    n = c.n;
    unturned = c.unturned;
    next = c.next;
    done = c.done;
    m.ribbon_at = c.ribbon_at;
    m.ribbon_image = c.ribbon_image;
    m.ribbon_flips = c.ribbon_flips;
    m.ribbon_started = c.ribbon_started;
    m.ribbon_done = c.ribbon_done;
    out.resize(c.stamps);
    if (r_at) {
      r_at->resize(c.ats);
    }
    start = size_t(from);
  }
  for (size_t k = start; k < pieces.size() && out.size() < MOST_STAMPS; k++) {
    keep(k);
    const Piece &p = pieces[k];
    const int steps = piece_steps(p);
    /* A vector line's widths are read by distance along the piece, over the same chords, as is a pen's end's ease. */
    const float length = p.sized ? piece_length(p) : 0.0f;
    const float end_length = p.pen_end != 0 ? (p.sized ? length : piece_length(p)) : 0.0f;
    float piece_done = 0.0f;
    float2 at = p.a.pos;
    for (int i = 1; i <= steps && out.size() < MOST_STAMPS; i++) {
      const float t0 = float(i - 1) / float(steps), t1 = float(i) / float(steps);
      const float2 to = piece_at(p, t1);
      const float chord = distance(at, to);
      const float dir = chord > 0.0f ? std::atan2(to.y - at.y, to.x - at.x) : 0.0f;
      float along = 0.0f;
      while (next <= chord - along && out.size() < MOST_STAMPS) {
        along += next;
        const float f = chord > 0.0f ? along / chord : 0.0f;
        const float t = t0 + (t1 - t0) * f;
        Place here = place_mix(p.a, p.b, t);
        /* By the chord's direction times the distance, not a share of the chord: a long straight chord (one is all
         * a straight piece needs) then lays its stamps where whole steps put them, without a share's rounding. */
        here.pos = chord > 0.0f ? at + (to - at) * (1.0f / chord) * along : at;
        const float share = length > 0.0f ? std::clamp((piece_done + along) / length, 0.0f, 1.0f) : t;
        if (p.sized) {
          here.size_scale *= std::max(p.widths.at(share), LAID_WIDTH_LEAST);
        }
        if (p.pen_end != 0) {
          const float gone = end_length > 0.0f ? std::clamp((piece_done + along) / end_length, 0.0f, 1.0f) : 1.0f;
          here.pressure = p.pen_end > 0 ? pen_end_pressure(m.b, p.a.pressure, 1.0f - gone, t, p.pen_left) :
                                          pen_end_pressure(m.b, p.b.pressure, gone, 1.0f - t, p.pen_left);
        }
        where = {int(k), i, steps, f, dir, {0.0f, 0.0f}, share};
        where.into = along;
        where.chord = chord;
        next = lay(here, done + along, dir);
      }
      next -= chord - along;
      done += chord;
      piece_done += chord;
      at = to;
    }
  }
  if (resume) {
    if (out.size() < MOST_STAMPS) {
      keep(pieces.size());
    }
    else {
      /* Cut short: nothing after it was laid, so nothing can start again from there. */
      resume->at_piece.clear();
    }
  }
}

/* --- Painting stamps into the stroke's buffer --------------------------------------------------------------------- */

struct Buffer {
  /* Coverage, 0 to FULL, and the colour laid there (0-1), T * T pixels, rows up. */
  std::vector<uint16_t> a;
  std::vector<float> rgb;
  /* How much of the layer under it the stroke has taken the place of, 0 to FULL: at least `a`, more where a mixing
   * stamp laid paint fainter than the pixels it took up, such as the clear paper beside a line (paint_stamp). What
   * shows is the paint laid over what is left of the layer: a x rgb + (1 - max(a, k)) x layer. */
  std::vector<uint16_t> k;
  void clear()
  {
    a.assign(size_t(T) * T, 0);
    rgb.assign(size_t(T) * T * 3, 0.0f);
    k.assign(size_t(T) * T, 0);
  }
};

struct Painter {
  std::vector<std::shared_ptr<const TracedTip>> tips;
  /* The Round tip's falloff: 1024 places from its middle to its edge, read nearest. */
  std::vector<float> falloff;
  bool round = true, constant = true, light = false;
  /* How the tip's colours come in (brush_tip_colors). */
  int tip_colors = 0;
  /* Anti-aliasing: the pixels the edge fades over, centred on it (0 hard). */
  float edge = 1.0f;
  GrainLook grain;
  bool grain_each = false;
  /* The grain's Placement (BrushGrainPlace) and Match Picture. */
  int grain_place = 0;
  bool grain_match = false;
  /* A blender's stamp (one that lays only what it picks up, Color Pickup 100%) mixes pixels the line already covers
   * again (paint_stamp) when it blurs or its Flow is under 100%, as the reference's Blur, Painterly, Wet bleed and
   * Textured blenders do. At full Flow its Blend and Finger tip lay only where they first cover, and so do brushes
   * laying paint of their own: the reference's rows matched that, not the re-mix (its Paint and apply in white kept
   * the bands' colours, which laying its white again washed out). */
  bool remix = false;
};

struct Rect {
  float x0 = 1e30f, y0 = 1e30f, x1 = -1e30f, y1 = -1e30f;
  bool empty() const { return x1 < x0; }
  void add(const Rect &r)
  {
    x0 = std::min(x0, r.x0);
    y0 = std::min(y0, r.y0);
    x1 = std::max(x1, r.x1);
    y1 = std::max(y1, r.y1);
  }
};

static Rect stamp_rect(const TracedStamp &s)
{
  const float r = std::max(s.rx, s.ry) + 4.0f;
  return {s.x - r, s.y - r, s.x + r, s.y + r};
}

/* What a stamp that mixed with what was under it lays down: one colour and a share of its cap (Smudge), or for Blend
 * a colour and share at each pixel of `field`. */
struct MixField {
  int64_t x0 = 0, y0 = 0;
  int w = 0, h = 0;
  /* Each pixel's colour and share of the cap. */
  std::vector<float> paint;
  /* Each pixel's blur of what was under it (premultiplied RGBA), carried into the next stamp; and the stamp's
   * coverage there (0 where it wasn't). */
  std::vector<float> blurred, mask;
};

struct StampMix {
  float r = 0.0f, g = 0.0f, b = 0.0f, alpha = 1.0f;
  const MixField *field = nullptr;
};

/* --- How a stamp covers a pixel (the brush shader's traced_tip in gpu_device_gl.cc is the twin, word for word) -------- */

/* How far (pixels, out positive) a point (u, v) in a stamp's own axes is from the edge of its ellipse of half sizes rx
 * and ry: the implicit curve f = q - 1 (q the point's radius in the ellipse's own measure, 1 on the edge) over its
 * gradient's length, the first-order distance to an implicit curve (G. Taubin, "Distance approximations for rasterizing
 * implicit curves", ACM Transactions on Graphics 13(1), 1994). Exact for a circle, (q - 1) r, and exact along an
 * ellipse's axes; at the middle, where the gradient vanishes, as far in as the nearer edge. */
static float stamp_edge_distance(float u, float v, float rx, float ry)
{
  const float a = u / rx, b = v / ry;
  const float q = std::sqrt(a * a + b * b);
  const float g = std::sqrt(a * a / (rx * rx) + b * b / (ry * ry));
  if (!(g > 1e-12f)) {
    return -std::min(rx, ry);
  }
  return (q - 1.0f) * q / g;
}

/* The Round tip's coverage at a pixel whose middle is `d` (stamp_edge_distance) from its edge, with Anti-aliasing `edge`
 * (pixels) on a stamp of half sizes rx, ry.
 *
 * Hard (no Anti-aliasing): the pixel is in where its middle is inside the ellipse, the standard point-sampling rule (a
 * middle on the edge itself left out, so a line centred on a pixel's edge covers as many rows on either side). A stamp
 * under 2 pixels across is given HARD_EDGE_SLACK to spare: a line of them is scalloped between its stamps, a stamp's
 * sagitta r (1 - sqrt(1 - (spacing / 2)^2)) in (0.0025 px at a spacing of a 10th of its width, 0.016 px at a quarter),
 * and without the slack a hard line a pixel wide at a slant loses its only pixel in a column wherever its
 * edge runs through pixel middles; a wider line always has another row there.
 *
 * Soft: a linear ramp of the distance over `edge` pixels centred on the edge, 1/2 on it: for a straight edge across a
 * pixel this is exactly the share of a box filter `edge` pixels wide that is inside (unweighted area sampling, as in
 * Foley, van Dam, Feiner and Hughes, "Computer Graphics: Principles and Practice", 2nd ed., section 3.17), and centred
 * on the edge it takes as much from inside as it adds outside, so the line is as wide as it is set at any softness.
 * Our rule for small stamps: the ramp is never wider than the stamp's narrower diameter, so its middle always comes to
 * full coverage and a stamp keeps its strength however soft its edge (a stamp a pixel round, the least a soft one is
 * drawn, fades over at most 2 pixels however much more Anti-aliasing asks; the line's look then comes from its
 * spacing and the amount make_stamp cuts, which are steady). */
static constexpr float HARD_EDGE_SLACK = 1.0f / 32.0f;
static float round_tip_cover(float d, float edge, float rx, float ry)
{
  if (!(edge > 0.0f)) {
    return d < (std::min(rx, ry) < 1.0f ? HARD_EDGE_SLACK : 0.0f) ? 1.0f : 0.0f;
  }
  const float w = std::min(edge, 2.0f * std::min(rx, ry));
  return std::clamp(0.5f - d / std::max(w, 1e-6f), 0.0f, 1.0f);
}

/* A picture tip's smallest copy a stamp is read from: halved no further than TIP_COPY_LEAST texels along its longer
 * side, and a picture of TIP_UNHALVED_MOST texels or fewer a side never halved (fitted to the reference's tip cases: a
 * 128 picture read down to its 32-texel copy however small the stamp, a 512 one to its 32, a 64 and a 16 one only
 * whole). */
static constexpr int TIP_COPY_LEAST = 32, TIP_UNHALVED_MOST = 64;
static int tip_copies_most(const TracedTip &tip)
{
  const int side = std::max(tip.levels[0].w, tip.levels[0].h);
  if (side <= TIP_UNHALVED_MOST) {
    return 0;
  }
  const int most = int(std::floor(std::log2(float(side) / float(TIP_COPY_LEAST))));
  return std::clamp(most, 0, int(tip.levels.size()) - 1);
}

/* Which of a picture tip's copies a stamp reads (0 the picture itself, each one more halved again). With Anti-aliasing
 * 0 always the picture itself. Otherwise by the texels a pixel spans along the stamp's longer axis (`rho`, the fewer of
 * its two axes': the OpenGL 4.6 core profile's scale factor, section 8.14.1, here from the stamp itself, so it doesn't
 * change with the stamp's turn), halved once for the 2 by 2 taps a pixel reads (tip_sample: four taps a pixel, so a
 * copy may have twice the texels across before they are skipped), the next whole copy down from there, and further by
 * Anti-aliasing's softening (brush_edge_tip_read); never past tip_copies_most. Fitted to the reference's tip cases: a
 * 128 picture on a 48 pixel stamp read whole, on 24 or 32 its first halving, on 16 its 32-texel copy; with
 * Anti-aliasing 2.5 the 48 pixel stamp read once halved, with 5 twice. `texels_u`, `texels_v`: the texels across the
 * stamp's whole width and height (a Stretched slice's share of the picture). */
static int tip_level(const TracedTip &tip, float texels_u, float texels_v, float rx, float ry, float edge)
{
  if (!(edge > 0.0f)) {
    return 0;
  }
  const float rho = std::min(texels_u / std::max(2.0f * rx, 1e-6f), texels_v / std::max(2.0f * ry, 1e-6f));
  const float at = std::log2(std::max(0.5f * rho, 1e-6f)) + brush_edge_tip_read(edge);
  return std::clamp(int(std::floor(at)), 0, tip_copies_most(tip));
}

/* A picture tip's coverage (0-1) at (gx, gy) on it (0-1 across and down), and its colour there (`rgb`, not
 * premultiplied), from copy `level` (tip_level's). Each tap reads the texel the place falls in (nearest, sharp: as
 * GL_NEAREST reads it; past the picture's edge its edge texels, clamp to edge). With `taps`, four taps, a quarter of
 * a pixel either way along the stamp's axes from the pixel's middle (`hx`, `hy`: a quarter pixel's share of the
 * picture across and down), their mean; the colours weighted by their coverage. Otherwise the one tap at the middle.
 * Fitted to the reference's tip cases: every pixel of them, stripes, checks, dots, noise and single texels, turned and
 * squashed, comes out of these taps exactly (a tap exactly on a texel's edge takes the texel after it, as floor does
 * with the place worked out this way in floats). */
static float tip_sample(const TracedTip &tip, int level, bool taps, float gx, float gy, float hx, float hy,
                        float rgb[3])
{
  const TracedTip::Level &lv = tip.levels[size_t(std::clamp(level, 0, int(tip.levels.size()) - 1))];
  float a = 0.0f, c[3] = {0.0f, 0.0f, 0.0f};
  const auto tap = [&](float x, float y) {
    const int ti = std::clamp(int(std::floor(x * float(lv.w))), 0, lv.w - 1);
    const int tj = std::clamp(int(std::floor(y * float(lv.h))), 0, lv.h - 1);
    const size_t o = size_t(tj) * size_t(lv.w) + size_t(ti);
    a += lv.a[o];
    for (int k = 0; k < 3; k++) {
      c[k] += lv.a[o] * lv.rgb[o * 3 + size_t(k)];
    }
  };
  if (taps) {
    tap(gx - hx, gy - hy);
    tap(gx + hx, gy - hy);
    tap(gx - hx, gy + hy);
    tap(gx + hx, gy + hy);
    a *= 0.25f;
    for (int k = 0; k < 3; k++) {
      c[k] *= 0.25f;
    }
  }
  else {
    tap(gx, gy);
  }
  for (int k = 0; k < 3; k++) {
    rgb[k] = a > 0.0f ? std::clamp(c[k] / a, 0.0f, 1.0f) : 1.0f;
  }
  return std::clamp(a, 0.0f, 1.0f);
}

/* Calls fn(x, y, cov, a, tip_rgb) at each pixel of stamp `s` in [x0, x1) x [y0, y1) of the tile (or window) at
 * (tx0, ty0) that it covers: `cov` its shape there, `a` the amount it lays (times its flow and, per stamp, the
 * grain). */
template<typename Fn>
static void stamp_cover(const Painter &pt, const TracedStamp &s, int64_t tx0, int64_t ty0, int x0, int y0, int x1,
                        int y1, Fn &&fn)
{
  const Rect box = stamp_rect(s);
  const int bx0 = std::max(x0, int(std::floor(box.x0 - float(tx0)))), bx1 = std::min(x1, int(std::ceil(box.x1 - float(tx0))));
  const int by0 = std::max(y0, int(std::floor(box.y0 - float(ty0)))), by1 = std::min(y1, int(std::ceil(box.y1 - float(ty0))));
  if (bx0 >= bx1 || by0 >= by1 || s.rx <= 0.0f || s.ry <= 0.0f) {
    return;
  }
  const float ca = std::cos(s.angle), sa = std::sin(s.angle);
  const TracedTip *tip = pt.round || pt.tips.empty() ? nullptr : pt.tips[size_t(s.image) % pt.tips.size()].get();
  /* Which of a picture tip's copies the stamp reads, by its size (a Stretched slice by its share of the picture), and
   * its taps' quarter pixel either way on the picture (tip_sample: four a pixel with Anti-aliasing, else one). */
  const bool taps = pt.edge > 0.0f;
  int level = 0;
  float tap_x = 0.0f, tap_y = 0.0f;
  if (tip) {
    const TracedTip::Level &l0 = tip->levels[0];
    const float span = std::abs(s.slice1 - s.slice0);
    level = tip_level(*tip, float(l0.w) * (s.slice_axis == 0 ? span : 1.0f),
                      float(l0.h) * (s.slice_axis == 1 ? span : 1.0f), s.rx, s.ry, pt.edge);
    tap_x = 0.25f * (0.5f / s.rx) * (s.slice_axis == 0 ? span : 1.0f);
    tap_y = 0.25f * (0.5f / s.ry) * (s.slice_axis == 1 ? span : 1.0f);
  }
  /* A ribbon's slice joined to the next: between its near edge (through p0, square to t0, the way the line runs where
   * it starts) and its far edge (through p1, square to t1). A pixel is in it where it is past the one and short of
   * the other (the next slice takes it from there: no gap, no seam), and is read where it would be on the rectangle:
   * as far along as its share of the way between the edges, as far across as it is off the middle line there. */
  const bool joined = s.slice_axis >= 0 && s.end_set != 0;
  float2 j_mid{s.x, s.y}, j_t0, j_n0, j_p0, j_t1, j_n1, j_p1;
  float j_half = 0.0f;
  if (joined) {
    const float along_dir = s.angle - s.slice_turn;
    j_t0 = {std::cos(along_dir), std::sin(along_dir)};
    j_n0 = {-j_t0.y, j_t0.x};
    j_half = s.slice_axis == 1 ? s.ry : s.rx;
    j_p0 = j_mid - j_t0 * j_half;
    j_t1 = {std::cos(s.end_dir), std::sin(s.end_dir)};
    j_n1 = {-j_t1.y, j_t1.x};
    j_p1 = {s.end_x, s.end_y};
  }
  for (int y = by0; y < by1; y++) {
    const float cy = float(ty0 + y) + 0.5f;
    const float dy = cy - s.y;
    for (int x = bx0; x < bx1; x++) {
      const float cx = float(tx0 + x) + 0.5f;
      float dx = cx - s.x, dyx = dy;
      if (joined) {
        const float2 pp{cx, cy};
        const float d0 = dot(pp - j_p0, j_t0), d1 = dot(j_p1 - pp, j_t1);
        if (d0 < 0.0f || d1 <= 0.0f) {
          continue;
        }
        const float f = d0 / (d0 + d1);
        const float2 on = j_p0 + (j_p1 - j_p0) * f;
        float2 n = j_n0 * (1.0f - f) + j_n1 * f;
        const float nl = std::sqrt(dot(n, n));
        n = nl > 1e-6f ? n * (1.0f / nl) : j_n0;
        const float2 flat = j_t0 * ((2.0f * f - 1.0f) * j_half) + j_n0 * dot(pp - on, n);
        dx = flat.x;
        dyx = flat.y;
      }
      float u = dx * ca + dyx * sa, v = -dx * sa + dyx * ca;
      if (s.flips & 1) {
        u = -u;
      }
      if (s.flips & 2) {
        v = -v;
      }
      float cov;
      float tc[3] = {1.0f, 1.0f, 1.0f};
      /* A ribbon's slice fades by how far across the band it is only. */
      const float q = s.slice_axis == 1 ? std::abs(u / s.rx) :
                      s.slice_axis == 0 ? std::abs(v / s.ry) :
                                          std::sqrt((u / s.rx) * (u / s.rx) + (v / s.ry) * (v / s.ry));
      /* The stamp's coverage at this pixel's middle: a picture tip's own, read from its copy, inside the stamp's
       * rectangle; the Round tip's by its edge (round_tip_cover). Hardness after. */
      if (tip) {
        if (std::abs(u) > s.rx || std::abs(v) > s.ry) {
          continue;
        }
        float gx = u / s.rx * 0.5f + 0.5f, gy = 0.5f - v / s.ry * 0.5f;
        if (s.slice_axis == 0) {
          gx = s.slice0 + (s.slice1 - s.slice0) * gx;
        }
        else if (s.slice_axis == 1) {
          gy = s.slice0 + (s.slice1 - s.slice0) * gy;
        }
        cov = tip_sample(*tip, level, taps, gx, gy, tap_x, tap_y, tc);
      }
      else {
        /* A Stretched slice of it is a band: its edges only across it. */
        const float d = s.slice_axis == 0 ? std::abs(v) - s.ry :
                        s.slice_axis == 1 ? std::abs(u) - s.rx :
                                            stamp_edge_distance(u, v, s.rx, s.ry);
        cov = round_tip_cover(d, pt.edge, s.rx, s.ry);
        if (cov <= 0.0f) {
          continue;
        }
      }
      if (!pt.constant) {
        cov *= pt.falloff[size_t(std::clamp(int(q * 1024.0f), 0, 1023))];
      }
      if (cov <= 0.0f) {
        continue;
      }
      float a = cov * s.amount;
      if (pt.grain.grain && pt.grain_each) {
        float t;
        if (pt.grain_place == int(BrushGrainPlace::Canvas)) {
          t = grain_t(pt.grain, tx0 + x, ty0 + y);
        }
        else {
          const float2 g = grain_local(s, {dx, dyx}, pt.grain_place, pt.grain_match, pt.grain.tile);
          const float half_px = pt.grain.step < 1.0f ? 0.0f : 0.5f;
          t = grain_t_at(pt.grain, g.x - half_px, g.y - half_px);
        }
        a = grain_mode(pt.grain, a, t, s.depth, s.amount);
      }
      fn(x, y, cov, a, tc);
    }
  }
}

/* Stamp `s` into the buffer of the tile at (tx0, ty0), pixels [x0, x1) x [y0, y1) of it only; with `mix`, in the
 * colour (and at the share of its cap) it mixed. */
static void paint_stamp(const Painter &pt, const TracedStamp &s, int64_t tx0, int64_t ty0, int x0, int y0, int x1,
                        int y1, Buffer &buf, const StampMix *mix = nullptr)
{
  const MixField *field = mix ? mix->field : nullptr;
  const float stamp_cap = s.cap * (mix && !field ? mix->alpha : 1.0f);
  stamp_cover(pt, s, tx0, ty0, x0, y0, x1, y1, [&](int x, int y, float, float a, const float *tc) {
    if (a <= 0.0f) {
      return;
    }
    const float *fp = nullptr;
    if (field) {
      const int64_t fx = tx0 + x - field->x0, fy = ty0 + y - field->y0;
      if (fx < 0 || fy < 0 || fx >= field->w || fy >= field->h) {
        return;
      }
      fp = &field->paint[(size_t(fy) * size_t(field->w) + size_t(fx)) * 4];
    }
    const float cap = fp ? s.cap * fp[3] : stamp_cap;
    const size_t i = size_t(y) * T + size_t(x);
    const int old = buf.a[i];
    /* The coverage the stamp brings the pixel to: toward its cap by its amount (Light Glaze: the larger of the two),
     * worked out in floats and rounded down to the buffer's step (FULL). */
    const float was = float(old) / float(FULL), amount = std::clamp(a, 0.0f, 1.0f);
    const float to = pt.light ? std::max(was, cap * amount) : cap > was ? was + (cap - was) * amount : was;
    const int now = int(std::floor(double(std::clamp(to, 0.0f, 1.0f)) * double(FULL)));
    if (mix) {
      /* A mixing stamp takes the place of what is under it by its strength, whatever it lays there: where it carries
       * paint fainter than what was there (clear paper dragged over a line) the pixel shows its paint and less of the
       * layer, so a blender thins and spreads a line on a clear layer as the reference's do (Buffer::k). */
      const float k_was = float(buf.k[i]) / float(FULL), k_cap = s.cap;
      const float k_to = pt.light       ? std::max(k_was, k_cap * amount) :
                         k_cap > k_was ? k_was + (k_cap - k_was) * amount :
                                         k_was;
      const int k_now = int(std::floor(double(std::clamp(k_to, 0.0f, 1.0f)) * double(FULL)));
      buf.k[i] = uint16_t(std::min(std::max(k_now, int(buf.k[i])), FULL));
    }
    /* A mixing stamp moves what shows toward the colour it mixed by how strongly it lays (its amount at its cap), on a
     * pixel already covered too, as the reference's blenders do: a blur builds up stamp after stamp. Its share of the
     * coat's colour is that strength over the coat's coverage after it, which lays the stamp over the coat and what
     * is under it as one. Painting only raises coverage, so a covered pixel took no more from later stamps. */
    if (mix && pt.remix) {
      const int kept = std::max(now, old);
      if (kept <= 0) {
        return;
      }
      buf.a[i] = uint16_t(std::min(kept, FULL));
    }
    else if (now <= old) {
      return;
    }
    else {
      buf.a[i] = uint16_t(std::min(now, FULL));
    }
    const float w = mix && pt.remix ? std::clamp(amount * std::min(cap, 1.0f) / (float(std::max(now, old)) / float(FULL)), 0.0f,
                                     1.0f) :
                          float(now - old) / float(now);
    if (!(w > 0.0f)) {
      return;
    }
    float col[3] = {s.r, s.g, s.b};
    if (pt.tip_colors != 0) {
      for (int k = 0; k < 3; k++) {
        col[k] = pt.tip_colors == 1   ? tc[k] :
                 pt.tip_colors == 2 ? tc[k] * col[k] :
                                      1.0f - (1.0f - tc[k]) * (1.0f - col[k]);
      }
    }
    if (fp) {
      col[0] = fp[0];
      col[1] = fp[1];
      col[2] = fp[2];
    }
    else if (mix) {
      col[0] = mix->r;
      col[1] = mix->g;
      col[2] = mix->b;
    }
    for (int c = 0; c < 3; c++) {
      float &into = buf.rgb[i * 3 + size_t(c)];
      into += (col[c] - into) * w;
    }
  });
}

/* --- The stroke ---------------------------------------------------------------------------------------------------- */

/* The Speed input's full speed, in screen pixels a millisecond (so zooming doesn't change it): 6, fitted to the
 * reference's own lines drawn at steady speeds (a round brush whose size follows speed down to 20%, dragged at 0.25 to
 * 12 pixels a millisecond, every 4 to 16 ms: its sizes read 0.05, 0.09, 0.16, 0.35, 0.48, 0.68 and 0.98 of full speed
 * at 0.25, 0.5, 1, 2, 3, 4 and 6, the same at 29% and 100% zoom and however often the mouse reported). */
static constexpr float SPEED_FULL = 6.0f;
/* How long each place's speed is measured over, in milliseconds: the length of line drawn in the last 20 ms over 20,
 * the pen at rest before the line, so a line's speed comes up from none over its first 20 ms. Fitted to the same rows:
 * at every speed the reference's lines start at the size of a pen at rest and reach their steady size over the first
 * 20 to 30 ms (19 and 22 fitted best, the mean size within 3.6 pixels of the reference's over each line's start, 14.3
 * when measured over the two places before). Measured only backwards, a place's speed is settled as soon as it is
 * laid, so a line being drawn reads as it will when done. */
static constexpr double SPEED_WINDOW_MS = 20.0;

/* Each place's speed (0-1 of SPEED_FULL): the length of the line over the SPEED_WINDOW_MS before it (read between
 * places, the line's first place before its start) over that time, a mean over several samples (one sample's step is
 * noisy, as reports come late or two at once and their times are whole milliseconds). A lifted line's last place is
 * measured so too, at the lift's time: a pen held still before it lifts slows to none there and the line's end widens
 * to a pen at rest's, as the reference's lines do (a round brush by speed, lifted after 50 or 300 ms held, ends full
 * width; lifted at once, its stored end speed 0.29 of full, as its own lift comes a few ms after the last move). */
static void places_speed(std::vector<Place> &places, const std::vector<double> &times, const TracedLook &look)
{
  const size_t n = places.size();
  const double view = std::max(double(look.view_scale), 1e-9);
  std::vector<double> along(n, 0.0);
  for (size_t i = 1; i < n; i++) {
    along[i] = along[i - 1] + double(distance(places[i - 1].pos, places[i].pos)) * view;
  }
  size_t j = 0;
  for (size_t i = 0; i < n; i++) {
    /* Where the line was SPEED_WINDOW_MS before this place: between the two places either side of then. */
    const double from = times[i] - SPEED_WINDOW_MS;
    double at = along[0];
    if (from > times[0]) {
      while (j + 1 < i && times[j + 1] <= from) {
        j++;
      }
      const double span = times[j + 1] - times[j];
      const double u = span > 1e-9 ? std::clamp((from - times[j]) / span, 0.0, 1.0) : 1.0;
      at = along[j] + (along[j + 1] - along[j]) * u;
    }
    places[i].speed = float(std::clamp((along[i] - at) / SPEED_WINDOW_MS / double(SPEED_FULL), 0.0, 1.0));
  }
}

/* The start ramp (pressure_ramp): the pressure eased in from none over the ramp's time from the first sample, or by a
 * third of the line if that comes first, by as much as ramp_strength gives a line this long. */
static void places_ramp_start(std::vector<Place> &places, const std::vector<double> &times,
                              const BrushSettings &settings, const TracedLook &look)
{
  const float ramp_ms = pressure_ramp(settings, look);
  const size_t n = places.size();
  if (!(ramp_ms > 0.0f) || n < 2) {
    return;
  }
  const float view = std::max(look.view_scale, 1e-9f);
  std::vector<float> along(n, 0.0f);
  for (size_t i = 1; i < n; i++) {
    along[i] = along[i - 1] + distance(places[i - 1].pos, places[i].pos) * view;
  }
  const float strength = ramp_strength(along.back());
  const float reach = along.back() * RAMP_SHARE_MOST;
  if (!(strength > 0.0f) || !(reach > 0.0f)) {
    return;
  }
  for (size_t i = 0; i < n; i++) {
    const float by_time = smooth01(float(times[i] - times[0]) / ramp_ms), by_length = smooth01(along[i] / reach);
    const float eased = std::max(by_time, by_length);
    if (eased >= 1.0f) {
      break;
    }
    places[i].pressure *= 1.0f - strength * (1.0f - eased);
  }
}

/* Sharpen Corners: the places where the pen turned sharply, found as ShortStraw finds them (Wolin, Eoff and Hammond,
 * "ShortStraw: A Simple and Effective Corner Finder for Polylines", Eurographics Workshop on Sketch-Based Interfaces
 * and Modeling, 2008). The line is resampled at an even spacing, and each resampled point's "straw" is the distance
 * between the points CORNER_ARM before and after it: along a straight stretch it is 2 * CORNER_ARM spacings, and it
 * shortens where the line turns, to cos(turn / 2) of that for a turn between straight arms. A corner is where the
 * straw is shortest among its neighbours and short enough.
 *
 * ShortStraw resamples by the stroke's size and sets its threshold from the median straw; here both are fixed, in
 * screen pixels, so a corner is found the same at any zoom, the line growing as it is drawn finds the same corners
 * it will keep, and a corner is a turn of the hand, not a share of the stroke. A pen is resampled every 4 screen
 * pixels (its arms 12 either side), a mouse or a finger, less precise, every 6 (arms 18), so the jitter of either
 * is far shorter than the arms. A corner turns at least 63 degrees (a straw under 0.85 of straight; a square's are
 * 0.71); and as ShortStraw's median does, it must stand out from the line around it: under 0.92 of the longest straw
 * within two arms, so a tight circle (its straws all alike) or a slight wiggle (a few pixels, its straws all near
 * straight) has none. Measured on synthetic strokes (tests/test_traced_path_feel.py: a hand-drawn square's four
 * corners found, circles of radius 20 to 200 pixels and a 3 pixel wiggle none) and the loops of
 * tests/data/pen_lines.json, which have none.
 *
 * A stabilized line rounds its corners off, so a corner found has its apex put back: where the straight arms either
 * side (from one to two arms away) meet, if they meet within an arm's length of the line, with the places on the
 * rounding (within an arm of the apex along the line) left out. The path then runs into it from both sides and turns
 * there (path_pieces). */
static constexpr float CORNER_SPACING_PEN = 4.0f;
static constexpr float CORNER_SPACING_COARSE = 6.0f;
static constexpr int CORNER_ARM = 3;
static constexpr float CORNER_STRAW = 0.85f;
static constexpr float CORNER_STANDS_OUT = 0.92f;

static void places_corners(std::vector<Place> &places, const TracedLook &look)
{
  const size_t n = places.size();
  if (n < 3) {
    return;
  }
  const float spacing = (look.mouse || look.touch ? CORNER_SPACING_COARSE : CORNER_SPACING_PEN) /
                        std::max(look.view_scale, 1e-9f);
  /* The resampled points, and where each is among the places (a place's index and how far on to the next). */
  std::vector<float2> q{places[0].pos};
  std::vector<float> at{0.0f};
  float need = spacing;
  for (size_t i = 0; i + 1 < n; i++) {
    const float2 a = places[i].pos, b = places[i + 1].pos;
    const float len = distance(a, b);
    float used = 0.0f;
    while (len - used >= need) {
      used += need;
      q.push_back(lerp(a, b, used / len));
      at.push_back(float(i) + used / len);
      need = spacing;
    }
    need -= len - used;
  }
  const int arm = CORNER_ARM;
  const int count = int(q.size());
  if (count < 2 * arm + 1) {
    return;
  }
  std::vector<float> straw(size_t(count), std::numeric_limits<float>::max());
  for (int j = arm; j + arm < count; j++) {
    straw[size_t(j)] = distance(q[size_t(j - arm)], q[size_t(j + arm)]);
  }
  const float straight = 2.0f * float(arm) * spacing;
  struct Found {
    size_t place;
    float2 apex;
    bool moved;
  };
  std::vector<Found> found;
  for (int j = arm; j + arm < count; j++) {
    const float s = straw[size_t(j)];
    if (!(s < CORNER_STRAW * straight)) {
      continue;
    }
    bool least = true;
    float around = 0.0f;
    for (int k = std::max(j - 2 * arm, arm); k <= std::min(j + 2 * arm, count - 1 - arm); k++) {
      if (k != j && std::abs(k - j) <= arm && (straw[size_t(k)] < s || (straw[size_t(k)] == s && k < j))) {
        least = false;
        break;
      }
      around = std::max(around, straw[size_t(k)]);
    }
    if (!least || !(s < CORNER_STANDS_OUT * around)) {
      continue;
    }
    /* The place nearest the resampled point, never the line's first or last. */
    const size_t i0 = size_t(at[size_t(j)]);
    size_t place = std::min(i0 + 1, n - 1);
    if (distance(places[i0].pos, q[size_t(j)]) <= distance(places[place].pos, q[size_t(j)])) {
      place = i0;
    }
    place = std::clamp<size_t>(place, 1, n - 2);
    if (!found.empty() && found.back().place == place) {
      continue;
    }
    Found f{place, places[place].pos, false};
    if (j - 2 * arm >= 0 && j + 2 * arm < count) {
      /* The arms' lines: from two arms before to one arm before, and from one arm after to two after. */
      const float2 p0 = q[size_t(j - 2 * arm)], p1 = q[size_t(j - arm)];
      const float2 r0 = q[size_t(j + arm)], r1 = q[size_t(j + 2 * arm)];
      const float2 u = p1 - p0, v = r1 - r0;
      const float denom = cross(u, v);
      /* Arms within 20 degrees of parallel (a hairpin) meet too far off to say where: the place stays. */
      if (std::abs(denom) > std::sin(20.0f * PI / 180.0f) * length(u) * length(v)) {
        const float t = cross(r0 - p0, v) / denom;
        const float2 apex = p0 + u * t;
        if (distance(apex, q[size_t(j)]) < float(arm) * spacing) {
          f.apex = apex;
          f.moved = true;
        }
      }
    }
    found.push_back(f);
  }
  if (found.empty()) {
    return;
  }
  std::vector<float> along(n, 0.0f);
  for (size_t i = 1; i < n; i++) {
    along[i] = along[i - 1] + distance(places[i - 1].pos, places[i].pos);
  }
  std::vector<char> keep(n, 1);
  for (const Found &f : found) {
    places[f.place].corner = true;
  }
  for (const Found &f : found) {
    if (!f.moved) {
      continue;
    }
    const float reach = float(arm) * spacing;
    for (size_t i = f.place; i-- > 1 && along[f.place] - along[i] < reach && !places[i].corner;) {
      keep[i] = 0;
    }
    for (size_t i = f.place + 1; i + 1 < n && along[i] - along[f.place] < reach && !places[i].corner; i++) {
      keep[i] = 0;
    }
  }
  for (const Found &f : found) {
    if (f.moved) {
      places[f.place].pos = f.apex;
    }
  }
  size_t to = 0;
  for (size_t i = 0; i < n; i++) {
    if (keep[i]) {
      places[to++] = places[i];
    }
  }
  places.resize(to);
}

/* What the pen did at each place, worked out from the places and their times (milliseconds): its speed, the start
 * ramp, and with Sharpen Corners the corners. */
static void traced_feel(std::vector<Place> &places, const std::vector<double> &times, const BrushSettings &settings,
                        const TracedLook &look)
{
  places_speed(places, times, look);
  places_ramp_start(places, times, settings, look);
  if (settings.sharpen_corners) {
    places_corners(places, look);
  }
}

/* The distance from `p` to the segment from `a` to `b`. */
static float segment_distance(float2 p, float2 a, float2 b)
{
  const float2 ab = b - a;
  const float l2 = dot(ab, ab);
  const float t = l2 > 1e-12f ? std::clamp(dot(p - a, ab) / l2, 0.0f, 1.0f) : 0.0f;
  return distance(p, a + ab * t);
}

/* Post-Smoothing (BrushSettings::post_correction, 1-100): once the pen lifts, the line's wobble is taken out of its
 * places, then the places it no longer needs are left out.
 *
 * Its tolerance: POST_TOLERANCE_MOST pixels at 100, in proportion to the amount (1 pixel at 25); in screen pixels with
 * Match Screen Zoom, else the line's own. With Less When
 * Slow each place's is its share of it by its speed, full from POST_SLOW_SPEED (750 screen pixels a second) and none
 * where the pen stopped.
 *
 * 1. Smoothing: each place moved to a Gaussian mean of the line around it by length along the line (a curve smoothed
 *    at a scale, as Mokhtarian and Mackworth's curvature scale space does, "A theory of multiscale, curvature-based
 *    shape representation for planar curves", IEEE PAMI 14(8), 1992), sigma POST_SIGMA tolerances, each place
 *    weighted by the length of line it stands for so uneven samples don't pull it. A Gaussian mean pulls a curve
 *    inward (by about sigma^2 / 2R on a circle of radius R), so it is applied twice and the difference added back
 *    (Tukey's "twicing", Exploratory Data Analysis, 1977: 2 G(x) - G(G(x))), which keeps the line's shape to second
 *    order while the wobble, far finer than sigma, is still taken out. Ends and corners never move, the line past
 *    them read as its own odd reflection (gaussian_along); and no place moves further than its tolerance.
 * 2. Simplifying: Ramer-Douglas-Peucker (Ramer, "An iterative procedure for the polygonal approximation of plane
 *    curves", 1972; Douglas and Peucker, 1973) between the places that stay (the ends, the corners, and with Taper By
 *    Speed the TAPER_SPEED_SAMPLES at each end it measures), leaving out a place only if it is within half its
 *    tolerance of the chord and its pressure, tilt and speed within POST_PROFILE of what the chord's ends would give
 *    it there: a swell of pressure, or a lean of the pen, keeps the places it needs, so the line's width and opacity
 *    run as they were drawn. The path through what is left (path_pieces) is smooth by itself.
 *
 * Measured with a model of these two steps in the scratch pad. A hand's jitter on the tablet strokes of
 * tests/data/pen_lines.json is about a pixel, over 10 to 40 pixels along (their places' distance from a Gaussian mean
 * of sigma 4: 0.55 pixels root mean square, 1 at the 90th percentile). Of a 1 pixel wobble every 10 pixels the
 * smoothing leaves 91% at 10, 38% at 25 and none from 50; of one every 16, 77% at 25, 14% at 50 and none from 75; of a
 * 3 pixel wobble every 24 pixels (tests/test_traced_path_feel.py's), 93% at 25, 61% at 50, 21% at 75 and 5% at 100.
 * A tolerance by the amount's square left all of the 1 pixel wobbles at 25, too little for most of the scale; a
 * sigma of 2 tolerances left a third of the 3 pixel wobble at 100. Twiced, a circle of radius 40 pixels at 100 comes
 * in by 0.07 pixels, one of 20 by 0.6 and one of 10 by 0.8 (with a single mean: 1.7, 3.1 and 2.6, up to the
 * tolerance). */
static constexpr float POST_TOLERANCE_MOST = 4.0f;
static constexpr float POST_SIGMA = 3.0f;
static constexpr float POST_SIMPLIFY = 0.5f;
static constexpr float POST_PROFILE = 0.03f;
static constexpr float POST_SLOW_SPEED = 0.3f;
/* Post-Smoothing's own reading of the pen's speed, apart from the Speed input's (places_speed), which is fitted to how
 * the reference's brushes read it: a share of 2.5 screen pixels a millisecond (so POST_SLOW_SPEED is 750 a second),
 * over a few places either side, fewer the more the brush stabilizes (post_speed_window). Its tolerances and the
 * speed profile it keeps were chosen on this reading. */
static constexpr float POST_SPEED_FULL = 2.5f;

/* How many places either side Post-Smoothing's speed is averaged over, for a brush's Stabilization. Measured on the
 * two strokes of tests/data/pen_lines.json through the stabilizer (a tablet's reports, 7.5 ms apart, their times whole
 * milliseconds so they alternate 7 and 8): how much the speed (0-1) steps from one place to the next, on average over
 * both strokes. Unstabilized, over 1 to 4 places either side: 0.066, 0.058, 0.047 and 0.036; at Stabilization 8:
 * 0.055, 0.049, 0.041, 0.032; at 20: 0.035, 0.031, 0.026, 0.021; at 50 the places are averaged so far that every
 * window gives 0.005. So 4 places unstabilized, 3 from Stabilization 8 and 2 from 20 keep it about as steady
 * (0.03-0.04) while reaching no further than it must. */
static size_t post_speed_window(const BrushSettings &brush)
{
  return brush.stabilize_window >= 20 ? 2 : brush.stabilize_window >= 8 ? 3 : 4;
}

/* Post-Smoothing's speed at each place (0-1 of POST_SPEED_FULL): the length of the line over post_speed_window places
 * either side over the time it took; where no time passed over the window it keeps the speed before it. */
static std::vector<float> post_speeds(const std::vector<Place> &places, const std::vector<double> &times,
                                      const BrushSettings &settings, const TracedLook &look)
{
  const size_t n = places.size(), w = post_speed_window(settings);
  const double view = std::max(double(look.view_scale), 1e-9);
  std::vector<double> along(n, 0.0);
  for (size_t i = 1; i < n; i++) {
    along[i] = along[i - 1] + double(distance(places[i - 1].pos, places[i].pos)) * view;
  }
  std::vector<float> speed(n, 0.0f);
  float last = 0.0f;
  for (size_t i = 0; i < n; i++) {
    const size_t a = i >= w ? i - w : 0, b = std::min(n - 1, i + w);
    const double dt = times[b] - times[a];
    if (dt > 1e-3) {
      last = float(std::clamp((along[b] - along[a]) / dt / double(POST_SPEED_FULL), 0.0, 1.0));
    }
    speed[i] = last;
  }
  return speed;
}

/* One Gaussian mean of `pos` over each run between anchors (Post-Smoothing's first step), each place's sigma from
 * `sigma`, by `along` (its length along the line). Past an anchor the run goes on as itself turned half round about
 * the anchor (an odd reflection, as signal smoothing extends a signal past a fixed end): a straight run goes on
 * straight, so the mean keeps the anchor where it is and the places near it are smoothed as fully as the rest. Cut
 * short at the anchor instead, the wobble next to an end stayed, and the path's long smooth piece after it was
 * thrown wide by the kink. */
static std::vector<float2> gaussian_along(const std::vector<float2> &pos, const std::vector<float> &along,
                                          const std::vector<float> &sigma, const std::vector<char> &anchor)
{
  const size_t n = pos.size();
  std::vector<float2> out = pos;
  /* The length of line each place stands for: half its chords either side. */
  std::vector<float> share(n, 0.0f);
  for (size_t i = 0; i < n; i++) {
    share[i] = 0.5f * ((i + 1 < n ? along[i + 1] : along[i]) - (i > 0 ? along[i - 1] : along[i]));
  }
  size_t lo = 0;
  for (size_t hi = 1; hi < n; hi++) {
    if (!anchor[hi]) {
      continue;
    }
    /* The run's own ends stand for only the half chord inside it. */
    const auto stands_for = [&](size_t j) {
      return j == lo ? 0.5f * (along[lo + 1] - along[lo]) : j == hi ? 0.5f * (along[hi] - along[hi - 1]) : share[j];
    };
    for (size_t k = lo + 1; k < hi; k++) {
      const float reach = 3.0f * sigma[k];
      if (!(reach > 1e-4f)) {
        continue;
      }
      const float k2 = 9.0f / (2.0f * reach * reach);
      float2 sum(0.0f, 0.0f);
      float weight = 0.0f;
      const auto take = [&](const float2 &at, float d, float w) {
        const float g = std::exp(-d * d * k2) * w;
        sum += at * g;
        weight += g;
      };
      for (size_t j = k + 1; j-- > lo && along[k] - along[j] <= reach;) {
        take(pos[j], along[k] - along[j], stands_for(j));
      }
      for (size_t j = k + 1; j <= hi && along[j] - along[k] <= reach; j++) {
        take(pos[j], along[j] - along[k], stands_for(j));
      }
      /* Turned about the run's ends (the anchors themselves taken once, above). */
      for (size_t j = lo + 1; j <= hi && (along[k] - along[lo]) + (along[j] - along[lo]) <= reach; j++) {
        take(pos[lo] * 2.0f - pos[j], (along[k] - along[lo]) + (along[j] - along[lo]), stands_for(j));
      }
      for (size_t j = hi; j-- > lo && (along[hi] - along[k]) + (along[hi] - along[j]) <= reach;) {
        take(pos[hi] * 2.0f - pos[j], (along[hi] - along[k]) + (along[hi] - along[j]), stands_for(j));
      }
      if (weight > 0.0f) {
        out[k] = sum / weight;
      }
    }
    lo = hi;
  }
  return out;
}

static void post_correct(std::vector<Place> &places, const std::vector<double> &times, const BrushSettings &settings,
                         const TracedLook &look)
{
  const int amount = std::clamp(settings.post_correction, 0, 100);
  const size_t n = places.size();
  if (amount <= 0 || n < 3) {
    return;
  }
  const float share = float(amount) / 100.0f;
  float tolerance = POST_TOLERANCE_MOST * share;
  if (settings.post_correction_by_view) {
    tolerance /= std::max(look.view_scale, 1e-9f);
  }
  std::vector<float> tol(n, tolerance);
  const std::vector<float> speed = post_speeds(places, times, settings, look);
  if (settings.post_correction_by_speed) {
    for (size_t i = 0; i < n; i++) {
      tol[i] *= std::clamp(speed[i] / POST_SLOW_SPEED, 0.0f, 1.0f);
    }
  }
  /* Anchors never move and split the line into runs; kept places may move but stay. */
  std::vector<char> anchor(n, 0), kept(n, 0);
  anchor[0] = anchor[n - 1] = 1;
  for (size_t i = 0; i < n; i++) {
    anchor[i] = anchor[i] || places[i].corner;
  }
  for (size_t i = 0; i < n; i++) {
    kept[i] = anchor[i] ||
              (settings.taper_by_speed && (i <= TAPER_SPEED_SAMPLES || i + TAPER_SPEED_SAMPLES >= n - 1));
  }
  /* 1. Smoothing, twiced. */
  std::vector<float2> pos(n);
  std::vector<float> along(n, 0.0f), sigma(n);
  for (size_t i = 0; i < n; i++) {
    pos[i] = places[i].pos;
    along[i] = i > 0 ? along[i - 1] + distance(pos[i - 1], pos[i]) : 0.0f;
    sigma[i] = POST_SIGMA * tol[i];
  }
  const std::vector<float2> once = gaussian_along(pos, along, sigma, anchor);
  const std::vector<float2> twice = gaussian_along(once, along, sigma, anchor);
  for (size_t i = 0; i < n; i++) {
    if (anchor[i]) {
      continue;
    }
    float2 move = once[i] * 2.0f - twice[i] - pos[i];
    const float far = length(move);
    if (far > tol[i]) {
      move = move * (tol[i] / far);
    }
    pos[i] += move;
  }
  /* 2. Simplifying, between the places kept. */
  for (size_t i = 1; i < n; i++) {
    along[i] = along[i - 1] + distance(pos[i - 1], pos[i]);
  }
  std::vector<char> stays = kept;
  std::vector<std::pair<size_t, size_t>> spans;
  for (size_t lo = 0, hi = 1; hi < n; hi++) {
    if (kept[hi]) {
      if (hi > lo + 1) {
        spans.emplace_back(lo, hi);
      }
      lo = hi;
    }
  }
  while (!spans.empty()) {
    const auto [lo, hi] = spans.back();
    spans.pop_back();
    const float span = along[hi] - along[lo];
    const Place &a = places[lo], &b = places[hi];
    float worst = 1.0f;
    size_t at = 0;
    for (size_t k = lo + 1; k < hi; k++) {
      const float t = span > 1e-6f ? (along[k] - along[lo]) / span : 0.5f;
      const Place &p = places[k];
      const float off = segment_distance(pos[k], pos[lo], pos[hi]) / std::max(POST_SIMPLIFY * tol[k], 1e-6f);
      const float profile = std::max({std::abs(p.pressure - (a.pressure + (b.pressure - a.pressure) * t)),
                                      std::abs(p.tilt - (a.tilt + (b.tilt - a.tilt) * t)),
                                      std::abs(speed[k] - (speed[lo] + (speed[hi] - speed[lo]) * t))}) /
                            POST_PROFILE;
      const float e = std::max(off, profile);
      if (e > worst) {
        worst = e;
        at = k;
      }
    }
    if (at != 0) {
      stays[at] = 1;
      if (at > lo + 1) {
        spans.emplace_back(lo, at);
      }
      if (hi > at + 1) {
        spans.emplace_back(at, hi);
      }
    }
  }
  size_t to = 0;
  for (size_t i = 0; i < n; i++) {
    if (stays[i]) {
      Place p = places[i];
      p.pos = pos[i];
      places[to++] = p;
    }
  }
  places.resize(to);
}

/* The samples in pixels of `ps` layer units, those that moved, with what the pen did at each (traced_feel); lifted,
 * corrected by the brush's Post Correction. */
static std::vector<Place> traced_places(const std::vector<InkSample> &samples, const BrushSettings &settings,
                                        const TracedLook &look, float ps, bool lifted)
{
  std::vector<Place> places;
  std::vector<double> times;
  size_t last = samples.size();
  for (size_t i = samples.size(); i-- > 0;) {
    if (std::isfinite(samples[i].pos.x) && std::isfinite(samples[i].pos.y)) {
      last = i;
      break;
    }
  }
  for (size_t i = 0; i < samples.size(); i++) {
    const InkSample &s = samples[i];
    if (!std::isfinite(s.pos.x) || !std::isfinite(s.pos.y)) {
      continue;
    }
    Place p;
    p.pos = s.pos * (1.0f / ps);
    p.pressure = std::clamp(s.pressure, 0.0f, 1.0f);
    p.tilt = std::clamp(length(s.tilt) / 90.0f, 0.0f, 1.0f);
    p.azimuth = length(s.tilt) > 0.0f ? std::atan2(s.tilt.y, s.tilt.x) : 0.0f;
    /* A lifted line's last sample, where the pen left, is a place of its own even where the line already is: the end
     * ramp counts it, so the line keeps its width until its last stretch. */
    const bool lift_end = lifted && i == last && places.size() >= 2;
    /* A sample where the last one was adds nothing: the first there keeps its pressure. */
    if (!places.empty() && distance(places.back().pos, p.pos) < 0.01f && !lift_end) {
      continue;
    }
    places.push_back(p);
    times.push_back(s.time * 1000.0);
  }
  {
    std::vector<Place *> each(places.size());
    for (size_t i = 0; i < places.size(); i++) {
      each[i] = &places[i];
    }
    places_lean_settle(each.data(), each.size(), false);
  }
  if (!places.empty()) {
    traced_feel(places, times, settings, look);
    if (lifted) {
      post_correct(places, times, settings, look);
    }
  }
  return places;
}

/* A stroke's maker for the brush's tip `images`, its radius `r0` (pixels) and colours. */
static void maker_fill(Maker &m, const std::vector<BrushImage> &images, float r0, Color main, Color sub)
{
  m.r0 = std::max(r0, 0.01f);
  m.images = int(images.size());
  m.aspects.clear();
  for (const BrushImage &image : images) {
    m.aspects.push_back(float(std::max(image.width, 1)) / float(std::max(image.height, 1)));
  }
  m.list = brush_tip_list(m.b.tip_list);
  m.image_tip = m.b.name != BRUSH_ROUND_TIP;
  m.main = main;
  /* Layer Color on: the second colour is the layer's own (the colour changes move it with the drawing colour). */
  m.sub = m.b.layer_color_on ? Color{m.b.layer_color_r, m.b.layer_color_g, m.b.layer_color_b, sub.a} : sub;
}

/* One coat of a stroke: its stamps so far, and those settled into a buffer of their own (those before the first that
 * changed, the last two paints). The line is one coat; each brush layer above it, another. */
struct Coat {
  std::vector<TracedStamp> painted;
  size_t settled_count = 0;
  std::map<int64_t, std::unique_ptr<Buffer>> settled;
  /* A coat that mixes with what is under it is painted a stamp at a time, each mixing with what the ones before laid:
   * each stamp's pick-up as carried on (premultiplied RGBA), what it laid (for the test hook), the last settled
   * stamp's blur (Blend's, carried into the next), and the tiles the stamps since were painted into, in order, over
   * copies of the settled ones. */
  bool mixing = false;
  std::vector<std::array<float, 4>> carry;
  std::vector<TracedMix> mixes;
  std::shared_ptr<const MixField> last_field;
  std::map<int64_t, std::unique_ptr<Buffer>> working;
};

struct TracedState {
  Coat line;
  std::vector<std::unique_ptr<Coat>> layers;
  /* Whether the last paint showed the water edge. */
  bool edge_shown = false;
  std::map<uint64_t, std::shared_ptr<const TracedTip>> tips;
  std::shared_ptr<const TracedGrain> grain;
  std::string grain_name;
  std::vector<std::shared_ptr<const TracedGrain>> layer_grains;
  std::vector<std::string> layer_grain_names;
};

static std::vector<TracedStamp> g_last_stamps, g_last_dual_stamps;
static std::vector<TracedMix> g_last_mixes;
static uint32_t g_last_seed = 0;

const std::vector<TracedMix> &raster_traced_last_mixes()
{
  return g_last_mixes;
}

const std::vector<TracedStamp> &raster_traced_last_stamps(uint32_t *r_seed)
{
  if (r_seed) {
    *r_seed = g_last_seed;
  }
  return g_last_stamps;
}

const std::vector<TracedStamp> &raster_traced_last_dual_stamps()
{
  return g_last_dual_stamps;
}

static bool stamps_equal(const TracedStamp &a, const TracedStamp &b)
{
  return std::memcmp(&a, &b, sizeof(TracedStamp)) == 0;
}

/* How a brush layer's coverage, or a channel of its colour, `d` (0-1) combines with the layers' below it `m` (0-1) by
 * its mode `mode` (BrushDualMode); 0-1. Called by traced_paint's stroke_at and _oanim.brush_dual_combine. A layer's
 * coverage works as a mask on theirs (the modes applied to the dab's alpha, as masking brushes do), each mode W3C
 * Compositing and Blending Level 1's blend function B(m, d) with the layers below as the backdrop, which way round
 * every mode works checked against strokes recorded from settings and pixels alone (a full backdrop stays full in
 * Overlay, Color Dodge and Color Burn, as recorded):
 *   Normal       source-over of the two coverages, m + d - m d (W3C's alpha compositing, section 5.1): this layer
 *                paints wherever it lays, as well as where the ones below do;
 *   Multiply, Screen, Overlay, Darken, Lighten, Color Dodge, Color Burn: W3C's multiply, screen, overlay, darken,
 *                lighten, color-dodge and color-burn;
 *   Add, Subtract, Linear Burn: m + d, m - d and m + d - 1, clamped;
 *   Hard Mix     the layers below doubled, less what this one leaves bare: 2 m - (1 - d), solid where both lay well
 *                and empty where together they lay little, with a ramp half as wide as their range between;
 *   Height       this layer as the paper's height, the layers below overlaid on how much it leaves bare (W3C's
 *                overlay of m by 1 - d): thin paint below gathers where this layer lays little and full paint stays
 *                full, as the grain's Overlay does with the paper's lightness. */
float brush_dual_combine(int mode, float m, float d)
{
  m = std::clamp(m, 0.0f, 1.0f);
  d = std::clamp(d, 0.0f, 1.0f);
  float r;
  switch (BrushDualMode(mode)) {
    case BrushDualMode::Normal:
      r = m + d - m * d;
      break;
    case BrushDualMode::Multiply:
    default:
      r = m * d;
      break;
    case BrushDualMode::Add:
      r = m + d;
      break;
    case BrushDualMode::Subtract:
      r = m - d;
      break;
    case BrushDualMode::Darken:
      r = std::min(m, d);
      break;
    case BrushDualMode::Lighten:
      r = std::max(m, d);
      break;
    case BrushDualMode::Screen:
      r = m + d - m * d;
      break;
    case BrushDualMode::Overlay:
      r = m <= 0.5f ? 2.0f * m * d : 1.0f - 2.0f * (1.0f - m) * (1.0f - d);
      break;
    case BrushDualMode::ColorDodge:
      r = m <= 0.0f ? 0.0f : d >= 1.0f ? 1.0f : m / (1.0f - d);
      break;
    case BrushDualMode::ColorBurn:
      r = m >= 1.0f ? 1.0f : d <= 0.0f ? 0.0f : 1.0f - (1.0f - m) / d;
      break;
    case BrushDualMode::LinearBurn:
      r = m + d - 1.0f;
      break;
    case BrushDualMode::HardMix:
      r = 2.0f * m - (1.0f - d);
      break;
    case BrushDualMode::Height: {
      const float s = 1.0f - d;
      r = m <= 0.5f ? 2.0f * m * s : 1.0f - 2.0f * (1.0f - m) * (1.0f - s);
      break;
    }
  }
  return std::clamp(r, 0.0f, 1.0f);
}

/* A brush layer's colour channel `d` combined into the layers' below `m` by its mode: as its coverage combines, but
 * Normal takes the layer's own colour (W3C's normal blend, B = Cs: source-over is for the coverage, not the colour). */
static float dual_color(int mode, float m, float d)
{
  return BrushDualMode(mode) == BrushDualMode::Normal ? std::clamp(d, 0.0f, 1.0f) : brush_dual_combine(mode, m, d);
}

/* How a brush's stamps are painted: its tip, falloff, edges and build-up. */
static Painter painter_for(const BrushSettings &b, const std::vector<BrushImage> &images, TracedState &st)
{
  Painter pt;
  pt.round = b.name == BRUSH_ROUND_TIP;
  pt.constant = b.falloff == int(BrushFalloff::Constant);
  pt.edge = std::clamp(b.anti_alias, 0.0f, BRUSH_EDGE_MOST);
  pt.light = brush_rendering(b) == BrushRendering::LightGlaze;
  pt.remix = b.raster_strength >= 0.9999f && (b.flow < 0.9999f || (brush_wet_mode(b) == 2 && b.raster_blur > 0.0f));
  if (!pt.constant) {
    pt.falloff.resize(1024);
    for (int i = 0; i < 1024; i++) {
      pt.falloff[size_t(i)] = std::clamp(brush_falloff_at(b, (float(i) + 0.5f) / 1024.0f, i), 0.0f, 1.0f);
    }
  }
  if (!pt.round) {
    for (const BrushImage &image : images) {
      std::shared_ptr<const TracedTip> &tip = st.tips[image.id];
      if (!tip) {
        tip = tip_of(image);
      }
      pt.tips.push_back(tip);
    }
  }
  return pt;
}

/* A painter's grain (a picture `b.grain_scale` of the frame's height tall, the frame 2 layer units), its picture kept
 * in `cache` while its name is the same. */
static void grain_setup(Painter &pt, const BrushSettings &b, float ps, std::shared_ptr<const TracedGrain> &cache,
                        std::string &cache_name)
{
  if (!b.grain || b.grain_name.empty()) {
    return;
  }
  if (!cache || cache_name != b.grain_name) {
    const BrushImage *picture = grain_image(b.grain_name);
    cache = picture && picture->width > 0 ? grain_of(*picture) : nullptr;
    cache_name = b.grain_name;
  }
  if (!cache) {
    return;
  }
  pt.grain.grain = cache.get();
  pt.grain.tile = std::max(b.grain_scale * 2.0f / ps, 1e-3f);
  pt.grain.level = traced_paper_level(cache->levels[0].h, pt.grain.tile, &pt.grain.step);
  pt.grain.left = -traced_paper_frame() / ps;
  pt.grain.top = 1.0f / ps;
  pt.grain.cos_a = std::cos(b.grain_rotation);
  pt.grain.sin_a = std::sin(b.grain_rotation);
  pt.grain.invert = b.grain_invert;
  pt.grain.emphasize = b.grain_emphasize;
  pt.grain.brightness = b.grain_brightness;
  pt.grain.contrast = b.grain_contrast;
  pt.grain.mode = b.grain_mode;
  pt.grain_place = std::clamp(b.grain_place, 0, BRUSH_GRAIN_PLACE_COUNT - 1);
  pt.grain_match = b.grain_match;
  /* Carried by the stamps or along the line, printed through each stamp. */
  pt.grain_each = b.grain_each_stamp || pt.grain_place != int(BrushGrainPlace::Canvas);
}

static int tile_of(int64_t pixel)
{
  return int(std::floor(double(pixel) / T));
}

/* A coat's new stamps against what it painted last: the changed area grows by those from the first that differs on,
 * and those that came out the same are settled (stamped once into its settled buffer). */
static void coat_update(Coat &coat, std::vector<TracedStamp> &&stamps, const Painter &pt, Rect &changed)
{
  size_t first = 0;
  while (first < coat.painted.size() && first < stamps.size() && stamps_equal(coat.painted[first], stamps[first])) {
    first++;
  }
  for (size_t i = first; i < coat.painted.size(); i++) {
    changed.add(stamp_rect(coat.painted[i]));
  }
  for (size_t i = first; i < stamps.size(); i++) {
    changed.add(stamp_rect(stamps[i]));
  }
  if (first < coat.settled_count) {
    coat.settled.clear();
    coat.settled_count = 0;
  }
  if (first > coat.settled_count) {
    OANIM_PROFILE("raster_traced_settle");
    std::vector<int64_t> touched;
    for (size_t i = coat.settled_count; i < first; i++) {
      const Rect r = stamp_rect(stamps[i]);
      for (int ty = tile_of(int64_t(std::floor(r.y0))); ty <= tile_of(int64_t(std::ceil(r.y1))); ty++) {
        for (int tx = tile_of(int64_t(std::floor(r.x0))); tx <= tile_of(int64_t(std::ceil(r.x1))); tx++) {
          touched.push_back(raster_tile_key(tx, ty));
        }
      }
    }
    std::sort(touched.begin(), touched.end());
    touched.erase(std::unique(touched.begin(), touched.end()), touched.end());
    std::vector<Buffer *> bufs;
    for (const int64_t key : touched) {
      std::unique_ptr<Buffer> &b = coat.settled[key];
      if (!b) {
        b = std::make_unique<Buffer>();
        b->clear();
      }
      bufs.push_back(b.get());
    }
    const size_t from = coat.settled_count;
    parallel_for(touched.size() * BANDS, 1, [&](size_t begin, size_t end) {
      for (size_t t = begin; t < end; t++) {
        const size_t k = t / BANDS;
        const int b0 = int(t % BANDS) * BAND;
        const int64_t tx0 = int64_t(raster_tile_x(touched[k])) * T, ty0 = int64_t(raster_tile_y(touched[k])) * T;
        for (size_t i = from; i < first; i++) {
          paint_stamp(pt, stamps[i], tx0, ty0, 0, b0, T, b0 + BAND, *bufs[k]);
        }
      }
    });
    coat.settled_count = first;
  }
  coat.painted = std::move(stamps);
}

/* --- Mixing with what is under the stroke -------------------------------------------------------------------------- */

/* What a stamp sees under it: the layer as it was before the stroke, through the stroke's own paint so far (the
 * settled buffers, or the working ones over them), at the line's opacity. */
struct Under {
  const Coat &coat;
  const RasterImage &before;
  float opacity = 1.0f;
  bool working = false;
  /* Read the layer as it was before the stroke, its coat left out. */
  bool layer_only = false;
  int64_t key = 0;
  bool have = false;
  const Buffer *buf = nullptr;
  const RasterTile *tile = nullptr;

  /* Premultiplied RGBA: with p the stroke's alpha there, q how much of the layer it took the place of (p or more) and a
   * the layer's, p + (1 - q) a, and its colour p x stroke + (1 - q) x a x layer. */
  void at(int64_t x, int64_t y, float out[4])
  {
    const int tx = tile_of(x), ty = tile_of(y);
    const int64_t k = raster_tile_key(tx, ty);
    if (!have || k != key) {
      have = true;
      key = k;
      buf = nullptr;
      if (working) {
        const auto w = coat.working.find(k);
        if (w != coat.working.end()) {
          buf = w->second.get();
        }
      }
      if (!buf) {
        const auto st = coat.settled.find(k);
        buf = st != coat.settled.end() ? st->second.get() : nullptr;
      }
      const auto t = before.tiles.find(k);
      tile = t != before.tiles.end() ? t->second.get() : nullptr;
    }
    const size_t i = size_t(y - int64_t(ty) * T) * T + size_t(x - int64_t(tx) * T);
    const float p = buf && !layer_only ? float(buf->a[i]) / float(FULL) * opacity : 0.0f;
    /* How much of the layer the stroke has taken the place of (Buffer::k), at least what it laid. */
    const float q = buf && !layer_only ? std::max(p, float(buf->k[i]) / float(FULL) * opacity) : 0.0f;
    float layer[4] = {0.0f, 0.0f, 0.0f, 0.0f};
    if (tile) {
      for (int c = 0; c < 4; c++) {
        layer[c] = raster_float(tile->rgba[i * 4 + size_t(c)]);
      }
    }
    out[3] = p + (1.0f - q) * layer[3];
    for (int c = 0; c < 3; c++) {
      out[c] = p * (buf ? buf->rgb[i * 3 + size_t(c)] : 0.0f) + (1.0f - q) * layer[c];
    }
  }
};

/* Blend's blur past BLUR_EXACT_MOST pixels is worked out on blocks of pixels, at least BLUR_CELLS_LEAST of them to its
 * radius: read pixel by pixel, every stamp read a square twice its radius across, which grew with the radius squared
 * (Blur Radius 2000% of a 25 pixel line read 535 by 535 pixels a stamp, 9 to 12 s for a 150 pixel stroke). */
static constexpr float BLUR_EXACT_MOST = 64.0f;
static constexpr float BLUR_CELLS_LEAST = 32.0f;

/* The block (pixels a side) Blend's blur of `radius` pixels is worked out on: 1, every pixel, up to BLUR_EXACT_MOST. */
static int blur_block(float radius)
{
  return radius > BLUR_EXACT_MOST ? std::max(int(radius / BLUR_CELLS_LEAST), 2) : 1;
}

/* The block of `f` pixels a side holding pixel `p`. */
static int64_t block_of(int64_t p, int f)
{
  return int64_t(std::floor(double(p) / double(f)));
}

/* What is under a mixing coat as blocks of f by f pixels, each their mean (premultiplied RGBA), for Blend's wide blurs
 * (blur_block): kept while a coat's stamps are mixed one after another, those a stamp paints over let go of (`drop`),
 * so a stamp reads only the pixels that changed since the last and the cost no longer grows with the radius. */
struct BlurBlocks {
  std::map<int, std::unordered_map<uint64_t, std::array<float, 4>>> sizes;

  static uint64_t key(int64_t bx, int64_t by)
  {
    return (uint64_t(uint32_t(int32_t(bx))) << 32) | uint64_t(uint32_t(int32_t(by)));
  }

  std::array<float, 4> mean(int f, int64_t bx, int64_t by, Under &under)
  {
    auto [it, made] = sizes[f].try_emplace(key(bx, by));
    if (made) {
      double sum[4] = {0.0, 0.0, 0.0, 0.0};
      for (int y = 0; y < f; y++) {
        for (int x = 0; x < f; x++) {
          float px[4];
          under.at(bx * f + x, by * f + y, px);
          for (int c = 0; c < 4; c++) {
            sum[c] += double(px[c]);
          }
        }
      }
      for (int c = 0; c < 4; c++) {
        it->second[size_t(c)] = float(sum[c] / double(f * f));
      }
    }
    return it->second;
  }

  /* The blocks a stamp painted into (its rectangle, a pixel more each way) are read again. */
  void drop(const Rect &r)
  {
    const int64_t x0 = int64_t(std::floor(r.x0)) - 1, y0 = int64_t(std::floor(r.y0)) - 1;
    const int64_t x1 = int64_t(std::ceil(r.x1)) + 1, y1 = int64_t(std::ceil(r.y1)) + 1;
    for (auto &[f, blocks] : sizes) {
      for (int64_t by = block_of(y0, f); by <= block_of(y1, f); by++) {
        for (int64_t bx = block_of(x0, f); bx <= block_of(x1, f); bx++) {
          blocks.erase(key(bx, by));
        }
      }
    }
  }
};

/* How a mixing coat mixes (mix_stamp): Smudge or Blend (`blend`), Smooth Blur (`smooth`), Stretch (Pull) (`pull`,
 * 0-1, smudge_keep and pull_keep), and the colours' cone space and Pigment Light (brush_mix). */
struct MixWay {
  bool blend = false, smooth = false, cone = false;
  float pull = 0.0f, light = 0.0f;
};

/* The pixels a stamp's rectangle covers. */
static void stamp_pixels(const TracedStamp &s, int64_t &x0, int64_t &y0, int &w, int &h)
{
  const Rect r = stamp_rect(s);
  x0 = int64_t(std::floor(r.x0));
  y0 = int64_t(std::floor(r.y0));
  w = std::max(int(int64_t(std::ceil(r.x1)) - x0), 1);
  h = std::max(int(int64_t(std::ceil(r.y1)) - y0), 1);
}

/* The default dab step (half a radius) as a share of a stamp's width (pull_keep). */
static constexpr float PULL_STEP_OF_WIDTH = 0.25f;

/* Stretch (Pull) for Blend: how much of what the stamp before carried this one keeps (0-1), the rest what it takes up now.
 * The carried colour is a running blend, carried = keep x carried + (1 - keep) x picked, a stamp at a time, so a pull
 * of 0 follows what is under each stamp at once and 1 keeps the first colour taken up for ever. Keeping that share at
 * every dab would make how far it carries a colour change with the spacing; here Pull is the share kept over the step
 * between dabs at a default spacing (dabs_per_actual_radius 2: half a radius, a quarter of the stamp's width rx + ry),
 * and each stamp keeps pull^(moved / step), `moved` how far along the line it is from the last (where they sit at one
 * place, as a Scattering's several do, the distance between them). So a Pull carries a colour as far as keeping the
 * same share at every dab does there, and as far along the line whatever the spacing, as its tooltip says. */
static float pull_keep(float pull, const TracedStamp &s, const TracedStamp *last)
{
  pull = std::clamp(pull, 0.0f, 1.0f);
  if (!last || pull <= 0.0f) {
    return 0.0f;
  }
  if (pull >= 1.0f) {
    return 1.0f;
  }
  float moved = std::abs(s.along - last->along);
  if (!(moved > 0.0f)) {
    moved = std::hypot(s.x - last->x, s.y - last->y);
  }
  const float step = std::max(PULL_STEP_OF_WIDTH * (s.rx + s.ry), 0.25f);
  return std::pow(pull, moved / step);
}

/* How many stamps' worth of what it took up a Smudge carries at Stretch (Pull) 100%. */
static constexpr float SMUDGE_PULL_HELD = 20.0f;

/* Stretch (Pull) for Smudge: how much of what the stamp before carried this one keeps. The brush holds
 * SMUDGE_PULL_HELD x pull stamps' worth of paint and each stamp takes up one more, so it keeps
 * held / (held + 1) of what it carried, whatever the spacing or the stamp's size, and even at 100% goes on taking up a
 * little of what is under it. Fitted to the reference's Smudge rows: Pull 0.15, 0.4, 0.7 and 1 kept 0.75, 0.89, 0.93
 * and 0.95 of the carried colour a stamp, the same at a spacing of 0.1 and 0.3 of a 30 pixel line and on a 40 pixel
 * library brush at 0.05 (within half a level of 255 of every stamp's recorded colour); 0 keeps none. */
static float smudge_keep(float pull, const TracedStamp *last)
{
  pull = std::clamp(pull, 0.0f, 1.0f);
  if (!last || pull <= 0.0f) {
    return 0.0f;
  }
  const float held = SMUDGE_PULL_HELD * pull;
  return held / (held + 1.0f);
}

/* What a stamp lays from its own brush colour `own` (straight RGB) and the paint it carries, `carried` (premultiplied
 * RGBA, from what was under it), into `out` (straight RGB, then the share of its cap): its own paint's share `paint`
 * (1 less Color Pickup) of its own colour and the rest of what it carries, each by how much paint it is, mixed as
 * Mix Colors In says (brush_mix), so where it carries no paint its own colour stands in. How much it lays goes by the
 * paint it carries alone: all of its cap where that is opaque and only its density (1 less Require Paint Under) where
 * it carries none, so a stamp that needs paint under it lays nothing on an empty layer, whatever it takes up. Both are
 * fitted to the reference's Paint Amount rows on an empty layer, whose ink no Color Pickup or Paint Amount changed,
 * though Require Paint Under's did; going by the paint carried rather than that under the stamp now came closer to
 * them (its ink 2.6% off rather than 3.6% at full pressure, 12.5% rather than 18.4% with Require Paint Under by
 * pressure).
 *
 * Smudge mixes its own colour in by the square of its own paint's share, the rest going to what it carries by how much
 * paint that is: it lays as a stamp that took up what is under it and then mixed that in again at the same share would.
 * Fitted to the reference's Smudge rows (Color Pickup 0.25, 0.6 and 1, by pressure, Paint Amount by pressure), whose
 * first stamps took up 1 - (1 - pickup)^2 of the colour under them over opaque paint (0.44 at 0.25, 0.84 at 0.6) and,
 * over paint at half alpha, that share again by its alpha against their own paint's square (0.28, 0.72). */
static void mix_paint(const MixWay &way, const float own[3], float paint, float density, const float carried[4],
                      float out[4])
{
  paint = std::clamp(paint, 0.0f, 1.0f);
  const float a_carried = std::clamp(carried[3], 0.0f, 1.0f);
  const float w_own = way.blend ? paint : paint * paint;
  /* Blend mixes the colour it carries in by its share alone, however little paint that is (fitted to the reference's
   * Blend rows over paint at half alpha, whose first stamps took up 0.25, 0.6 and all of the colour under them at Color
   * Pickup 0.25, 0.6 and 1, as over opaque paint). */
  const float w_carried = (1.0f - w_own) * (way.blend ? (a_carried > 0.0f ? 1.0f : 0.0f) : a_carried);
  float picked[3] = {own[0], own[1], own[2]};
  if (a_carried > 0.0f) {
    for (int c = 0; c < 3; c++) {
      picked[c] = std::clamp(carried[c] / carried[3], 0.0f, 1.0f);
    }
  }
  brush_mix(way.cone, way.light, own, w_own, picked, w_carried, out);
  out[3] = std::clamp(density + (1.0f - density) * a_carried, 0.0f, 1.0f);
}

/* The most places a side Smudge reads under a stamp to take up its colour: a stamp up to 64 pixels across (a radius of
 * 28 or so) reads every pixel, a bigger one every second, third... pixel each way. Measured on a model of the soft
 * Round stamp over random paint in patches an eighth of its width (radii 20 to 160, 30 places each): against reading
 * every pixel, 32 a side is out by 1.4 levels of 255 on average (4.4 at worst), 48 by 0.75 (3.5), 64 by 0.60 (2.2):
 * under a level on average, at most 4096 reads a stamp however big. */
static constexpr int PICK_SIDE = 64;

/* PICK_BY_PLACE: a spray takes up what is under it once a place, every pixel under any of the place's particles
 * counted alike, before any of them is laid, and all its particles mix that in; taken up a particle at a time, each
 * after the last was laid, later ones took up more of the place's own paint and a line settled higher. Fitted to the
 * reference's spray rows under mixing (Wet wash's picture tip, Paint Density 50, particles 0.6 of the size, Spray
 * Bias -50): Particle Density 4 and 8 settled at 0.91 and 0.94 (a particle at a time 0.96 and 0.98, once a place 0.94
 * and 0.97), a round tip's at 0.97 (1.00, 0.99), at 20% spacing 0.72 (0.77, 0.70); one particle a place settled the
 * same either way (0.77 there, 0.79 here). Taking up over the spray's whole circle came to 1.00 at Density 4, over the
 * circle grown by a particle to 0.80. A place's particles are known by its number (TracedStamp::pick_place). */

/* PICK_EVEN: Smudge's take-up counts every pixel the stamp touches alike, not by how strongly it covers each, so a soft
 * tip's faint rim, where the line is thin or not yet painted, weighs as much as its middle. On an empty layer that is
 * what holds a soft line below full: each stamp lays toward its density plus the rest by the paint it took up, and its
 * rim keeps taking up less. Fitted to the reference's Paint Density rows under a soft picture tip at 4% spacing, which
 * settled at 0.56, 0.79 and 0.92 at Paint Density 25, 50 and 75 (weighted by coverage they settled at 0.76, 0.91 and
 * 0.96; counted alike, 0.53 to 0.59, 0.77 to 0.81 and 0.91 to 0.93) and at 0.64 at 20% spacing (0.69 by coverage,
 * 0.63 to 0.65 alike); a hard round tip covers its pixels alike either way and settled at 0.95 in both. */

/* PICK_THROUGH_PAPER: under a paper printed with each stamp, Smudge's take-up counts each pixel by the share of the stamp
 * the paper lets through there (1 without a paper, so PICK_EVEN stands). Counted alike, the pixels the paper held back
 * from the line's earlier stamps, still thin, held the whole line down: the reference's Gouache (Smudge, its paper in
 * Outline at full depth) laid 0.910 across a raster line, 0.968 where it crosses another and 0.899 down one; ours 0.888,
 * 0.965 and 0.873 counted alike, 0.914, 0.978 and 0.906 so. */

/* box_pass's fixed point: its running sums are of whole numbers, exact, so a pixel's result is the same wherever the
 * run of pixels it is worked out in begins (a tile's part, a band, a whole repaint or a live line's new end). */
static constexpr double BOX_ONE = 16777216.0;

/* A box filter of half width `h` (pixels, 0.5 or more: 0.5 is each pixel itself) along rows (`step` 1) or columns
 * (`step` the row's length) of `n` lines of `len` places of 4 floats each, `from` into `to`, the lines `line` floats
 * apart: each place the mean of the pixels within h of its middle, the two pixels the window's ends fall in by the
 * share of them inside it. From running sums (a summed-area table in one direction: F. C. Crow, "Summed-area tables
 * for texture mapping", SIGGRAPH 1984), so it costs the same whatever its width. Past the ends, the end pixels. */
static void box_pass(const std::vector<float> &from, std::vector<float> &to, int len, int n, size_t step, size_t line,
                     float h)
{
  h = std::max(h, 0.5f);
  std::vector<int64_t> q(size_t(len) * 4), sum(size_t(len + 1) * 4);
  /* Where a window starts and ends, from a pixel's middle: the same share of an end pixel for every pixel. */
  const double lo_off = 0.5 - double(h), hi_off = 0.5 + double(h);
  const int64_t lo_cell = int64_t(std::floor(lo_off)), hi_cell = int64_t(std::floor(hi_off));
  const double lo_in = double(lo_cell + 1) - lo_off, hi_in = hi_off - double(hi_cell);
  const double scale = 1.0 / (2.0 * double(h) * BOX_ONE);
  for (int k = 0; k < n; k++) {
    const size_t base = size_t(k) * line;
    for (int i = 0; i < len; i++) {
      for (int c = 0; c < 4; c++) {
        q[size_t(i) * 4 + size_t(c)] = std::llround(double(from[base + size_t(i) * step * 4 + size_t(c)]) * BOX_ONE);
      }
    }
    for (int c = 0; c < 4; c++) {
      sum[size_t(c)] = 0;
    }
    for (int i = 0; i < len; i++) {
      for (int c = 0; c < 4; c++) {
        sum[size_t(i + 1) * 4 + size_t(c)] = sum[size_t(i) * 4 + size_t(c)] + q[size_t(i) * 4 + size_t(c)];
      }
    }
    const auto cell = [&](int64_t i, int c) { return q[size_t(std::clamp<int64_t>(i, 0, len - 1)) * 4 + size_t(c)]; };
    /* The pixels [i0, i1) whole, those past the ends as the end pixels. */
    const auto whole = [&](int64_t i0, int64_t i1, int c) {
      if (i1 <= i0) {
        return int64_t(0);
      }
      int64_t total = 0;
      if (i0 < 0) {
        total += (std::min<int64_t>(i1, 0) - i0) * q[size_t(c)];
        i0 = 0;
      }
      if (i1 > len) {
        total += (i1 - std::max<int64_t>(i0, len)) * q[size_t(len - 1) * 4 + size_t(c)];
        i1 = len;
      }
      if (i1 > i0) {
        total += sum[size_t(i1) * 4 + size_t(c)] - sum[size_t(i0) * 4 + size_t(c)];
      }
      return total;
    };
    for (int i = 0; i < len; i++) {
      const int64_t l = int64_t(i) + lo_cell, r = int64_t(i) + hi_cell;
      for (int c = 0; c < 4; c++) {
        double v;
        if (l == r) {
          v = (hi_off - lo_off) * double(cell(l, c));
        }
        else {
          v = double(whole(l + 1, r, c)) + lo_in * double(cell(l, c)) + hi_in * double(cell(r, c));
        }
        to[base + size_t(i) * step * 4 + size_t(c)] = float(v * scale);
      }
    }
  }
}

/* The half width box_pass needs for its filter to have variance `v` (pixels squared). Its weights are the share of
 * each pixel within h of the middle over 2h: with m = floor(h - 0.5) pixels whole each side and the next by
 * h - m - 0.5, the variance is (m(m + 1)(2m + 1) / 3 + 2(m + 1)^2 (h - m - 0.5)) / (2h), which is solved for h in turn
 * for each m. */
static float box_half_width(float v)
{
  if (!(v > 0.0f)) {
    return 0.5f;
  }
  for (int m = 0;; m++) {
    const double A = double(m) * double(m + 1) * double(2 * m + 1) / 3.0, B = 2.0 * double(m + 1) * double(m + 1);
    const double h = (B * (double(m) + 0.5) - A) / (B - 2.0 * double(v));
    if (B - 2.0 * double(v) > 0.0 && h >= double(m) + 0.5 && h < double(m) + 1.5) {
      return float(h);
    }
    if (m > 100000) {
      return std::sqrt(3.0f * v);
    }
  }
}

/* Three box_passes each way one after another, together a Gaussian of `sigma` (pixels): each box of a third of its
 * variance (box_half_width), whose sum is the Gaussian's, and the shape within a few per cent of it (W. M. Wells,
 * "Efficient synthesis of Gaussian filters by cascaded uniform filters", IEEE PAMI 8(2), 1986). `px` is `w` by `h`
 * places of 4 floats; `tmp` is scratch. */
static void gauss_passes(std::vector<float> &px, std::vector<float> &tmp, int w, int h, float sigma)
{
  const float half = box_half_width(sigma * sigma / 3.0f);
  tmp.resize(px.size());
  for (int pass = 0; pass < 3; pass++) {
    box_pass(px, tmp, w, h, 1, size_t(w) * 4, half);
    box_pass(tmp, px, h, w, size_t(w), 4, half);
  }
}

/* How far three box_passes of half width `half` reach (whole pixels): each reads the pixels its ends fall in. */
static int gauss_reach(float half)
{
  return int(std::ceil(3.0f * (half + 0.5f)));
}

/* A Gaussian's sigma for Blend's radius `radius` (Smooth Blur): the one that falls to 1/255 of its peak at the radius,
 * so nothing past it changes an 8-bit pixel (std_dev = sqrt(-radius^2 / (2 log(1 / 255)))), sigma = radius / 3.33. */
static float blur_sigma(float radius)
{
  return radius / std::sqrt(2.0f * std::log(255.0f));
}

/* Stamp `s` mixed with what is under it, Raster Layers' Smudge (Paint Mode Smudge) or with `way.blend` Blend, into
 * what it lays.
 *
 * Smudge takes up the colour under the stamp, the mean of what is under its pixels (premultiplied, so transparent
 * places add no colour), each pixel it touches counted alike however faintly (PICK_EVEN), at most PICK_SIDE places a
 * side. What it carries along the line (`carry_out`,
 * premultiplied RGBA) is that blended with the last stamp's (`carry_in`) by Stretch (Pull) (smudge_keep), and it lays
 * that mixed with its own paint (mix_paint): one colour and share of its cap, `r_field` left empty.
 *
 * Blend with no blur (the reference's Finger tip) carries one colour so too, taken up from the layer as it was before
 * the stroke (its coat left out: taken up again, the line's own paint would carry the first colour on for ever) and
 * kept by pull_keep, a share over the distance moved. Fitted to the reference's Finger tip (30 pixels, Color Stretch
 * 70%) dragged from one band into the next: the band before 0.99, 0.95, 0.55 and 0.04 of the way at 0, 10, 25 and 50
 * pixels on at a 1% spacing, 0.96, 0.81, 0.49 and 0.15 at 10%, alike soft or hard; a colour carried pixel by pixel
 * as Blend's blur is lost at a soft tip's edges within 10 pixels (0.44, 0.11, 0.01), whatever the Pull.
 *
 * Blend blurs what is under the stamp by its radius `s.blur` (pixels): evenly, a box filter of that half width each
 * way, or with Smooth Blur a Gaussian falling to 1/255 at the radius (blur_sigma) as three box filters one after
 * another (gauss_passes). As Smudge drags the colour it took up, each pixel's blur is carried on from the last stamp's,
 * moved along with the brush (`prev`'s `blurred` as far back as the stamp moved, by its `mask` times pull_keep), and
 * mixed with its own paint as Smudge mixes (mix_paint): a MixField over the stamp's pixels (stamp_pixels) in
 * `r_field`, and in StampMix what it laid at the pixel holding its middle. With `blocks`, a blur wider than
 * BLUR_EXACT_MOST is worked out on blocks of pixels (blur_block, BlurBlocks). */
static StampMix mix_stamp(const Painter &pt, const TracedStamp &s, Under &under, const MixWay &way,
                          const TracedStamp *last, const float *carry_in, const MixField *prev, float carry_out[4],
                          std::shared_ptr<MixField> &r_field, BlurBlocks *blocks = nullptr,
                          const double *place_pick = nullptr)
{
  r_field.reset();
  const float own[3] = {s.r, s.g, s.b};
  const float keep = pull_keep(way.pull, s, last);
  int64_t x0, y0;
  int w, h;
  stamp_pixels(s, x0, y0, w, h);
  StampMix mix;
  if (!way.blend || !(s.blur > 0.0f)) {
    /* What is under it: every place the stamp touches alike, however faintly (PICK_EVEN), through its paper
     * (PICK_THROUGH_PAPER). */
    double sum[4] = {0.0, 0.0, 0.0, 0.0}, weight = 0.0;
    if (place_pick) {
      /* A spray's particle: what its caller took up under its whole place (PICK_BY_PLACE). */
      for (int c = 0; c < 4; c++) {
        sum[c] = place_pick[c];
      }
      weight = place_pick[4];
    }
    else {
      const int stride = std::max(1, (std::max(w, h) + PICK_SIDE - 1) / PICK_SIDE);
      stamp_cover(pt, s, x0, y0, 0, 0, w, h, [&](int x, int y, float cov, float laid, const float *) {
        if (x % stride != 0 || y % stride != 0 || !(cov > 0.0f)) {
          return;
        }
        /* PICK_THROUGH_PAPER: a place the stamp's paper holds it back from counts only as far as the stamp lays there. */
        const float bare = cov * s.amount;
        const double wt = bare > 0.0f ? std::clamp(double(laid) / double(bare), 0.0, 1.0) : 1.0;
        float px[4];
        under.layer_only = way.blend;
        under.at(x0 + x, y0 + y, px);
        under.layer_only = false;
        for (int c = 0; c < 4; c++) {
          sum[c] += double(px[c]) * wt;
        }
        weight += wt;
      });
    }
    float picked[4] = {0.0f, 0.0f, 0.0f, 0.0f};
    if (weight > 0.0) {
      for (int c = 0; c < 4; c++) {
        picked[c] = float(sum[c] / weight);
      }
    }
    const float held = way.blend ? keep : smudge_keep(way.pull, last);
    for (int c = 0; c < 4; c++) {
      carry_out[c] = carry_in ? carry_in[c] * held + picked[c] * (1.0f - held) : picked[c];
    }
    float out[4];
    mix_paint(way, own, s.paint, s.density, carry_out, out);
    mix.r = out[0];
    mix.g = out[1];
    mix.b = out[2];
    mix.alpha = out[3];
    return mix;
  }
  /* Blend: what is under the stamp and the blur's reach round it, blurred. */
  const float radius = std::max(s.blur, 0.0f);
  const int f = blocks && radius > 0.0f ? blur_block(radius) : 1;
  int margin = 0, bw = w, bh = h;
  std::vector<float> under_px;
  if (f == 1) {
    const float sigma = blur_sigma(radius);
    margin = !(radius > 0.0f) ? 0 :
             way.smooth       ? gauss_reach(box_half_width(sigma * sigma / 3.0f)) :
                                int(std::ceil(radius + 0.5f));
    bw = w + 2 * margin;
    bh = h + 2 * margin;
    under_px.resize(size_t(bw) * size_t(bh) * 4);
    std::vector<float> tmp(under_px.size());
    for (int y = 0; y < bh; y++) {
      for (int x = 0; x < bw; x++) {
        under.at(x0 - margin + x, y0 - margin + y, &under_px[(size_t(y) * size_t(bw) + size_t(x)) * 4]);
      }
    }
    if (radius > 0.0f) {
      if (way.smooth) {
        gauss_passes(under_px, tmp, bw, bh, sigma);
      }
      else {
        box_pass(under_px, tmp, bw, bh, 1, size_t(bw) * 4, radius);
        box_pass(tmp, under_px, bh, bw, size_t(bw), 4, radius);
      }
    }
  }
  else {
    /* Blurred as blocks of f pixels, each their mean, by the radius in blocks (the same filter as on pixels), then read
     * at each pixel's middle between the middles of the four blocks round it (bilinear): a wide blur is smooth, so
     * this differs from the pixel-by-pixel blur only where an edge in the picture falls within a block of the blur's
     * reach, by at most about a block over the radius of that edge's contrast (over stripes 7 pixels wide, Blur Radius
     * 600-2000% of a 25 pixel line: a level of 255 at most, a hundredth of one on average). */
    const float rc = radius / float(f), sc = blur_sigma(rc);
    const int mc = way.smooth ? gauss_reach(box_half_width(sc * sc / 3.0f)) : int(std::ceil(rc + 0.5f));
    const int64_t cx0 = block_of(x0, f) - 1 - mc, cy0 = block_of(y0, f) - 1 - mc;
    const int cw = int(block_of(x0 + w - 1, f) + 2 + mc - cx0), ch = int(block_of(y0 + h - 1, f) + 2 + mc - cy0);
    std::vector<float> cells(size_t(cw) * size_t(ch) * 4), tmp(cells.size());
    for (int y = 0; y < ch; y++) {
      for (int x = 0; x < cw; x++) {
        const std::array<float, 4> m = blocks->mean(f, cx0 + x, cy0 + y, under);
        std::copy(m.begin(), m.end(), cells.begin() + std::ptrdiff_t((size_t(y) * size_t(cw) + size_t(x)) * 4));
      }
    }
    if (way.smooth) {
      gauss_passes(cells, tmp, cw, ch, sc);
    }
    else {
      box_pass(cells, tmp, cw, ch, 1, size_t(cw) * 4, rc);
      box_pass(tmp, cells, ch, cw, size_t(cw), 4, rc);
    }
    under_px.resize(size_t(w) * size_t(h) * 4);
    for (int y = 0; y < h; y++) {
      const double v = (double(y0 + y) + 0.5) / double(f) - 0.5 - double(cy0);
      const int iv = int(std::floor(v));
      const float wv = float(v - double(iv));
      for (int x = 0; x < w; x++) {
        const double u = (double(x0 + x) + 0.5) / double(f) - 0.5 - double(cx0);
        const int iu = int(std::floor(u));
        const float wu = float(u - double(iu));
        const float *c00 = &cells[(size_t(iv) * size_t(cw) + size_t(iu)) * 4];
        const float *c01 = c00 + size_t(cw) * 4;
        float *out = &under_px[(size_t(y) * size_t(w) + size_t(x)) * 4];
        for (int c = 0; c < 4; c++) {
          const float top = c00[c] + (c00[4 + c] - c00[c]) * wu;
          const float bottom = c01[c] + (c01[4 + c] - c01[c]) * wu;
          out[c] = top + (bottom - top) * wv;
        }
      }
    }
  }
  auto field = std::make_shared<MixField>();
  field->x0 = x0;
  field->y0 = y0;
  field->w = w;
  field->h = h;
  field->paint.assign(size_t(w) * size_t(h) * 4, 0.0f);
  field->blurred.assign(size_t(w) * size_t(h) * 4, 0.0f);
  field->mask.assign(size_t(w) * size_t(h), 0.0f);
  stamp_cover(pt, s, x0, y0, 0, 0, w, h, [&](int x, int y, float cov, float, const float *) {
    field->mask[size_t(y) * size_t(w) + size_t(x)] = cov;
  });
  const float moved_x = last ? s.x - last->x : 0.0f, moved_y = last ? s.y - last->y : 0.0f;
  for (int y = 0; y < h; y++) {
    for (int x = 0; x < w; x++) {
      const size_t i = size_t(y) * size_t(w) + size_t(x);
      const float *blurred = &under_px[(size_t(y + margin) * size_t(bw) + size_t(x + margin)) * 4];
      float *carried = &field->blurred[i * 4];
      /* The last stamp's blur where this pixel was in it, carried along by as far as the stamp moved (read between
       * its pixels: bilinear), so the blur is dragged with the brush. */
      float kept = 0.0f, before[4] = {0.0f, 0.0f, 0.0f, 0.0f};
      if (prev && keep > 0.0f) {
        const float u = float(x0 + x - prev->x0) - moved_x, v = float(y0 + y - prev->y0) - moved_y;
        const float fu = std::floor(u), fv = std::floor(v);
        const int iu = int(fu), iv = int(fv);
        const float wu = u - fu, wv = v - fv;
        float mask = 0.0f;
        for (int dj = 0; dj < 2; dj++) {
          for (int di = 0; di < 2; di++) {
            const int px = iu + di, py = iv + dj;
            const float wt = (di ? wu : 1.0f - wu) * (dj ? wv : 1.0f - wv);
            if (px < 0 || py < 0 || px >= prev->w || py >= prev->h || !(wt > 0.0f)) {
              continue;
            }
            const size_t j = size_t(py) * size_t(prev->w) + size_t(px);
            mask += wt * std::clamp(prev->mask[j], 0.0f, 1.0f);
            for (int c = 0; c < 4; c++) {
              before[c] += wt * prev->blurred[j * 4 + size_t(c)];
            }
          }
        }
        kept = keep * mask;
      }
      for (int c = 0; c < 4; c++) {
        carried[c] = kept > 0.0f ? before[c] * kept + blurred[c] * (1.0f - kept) : blurred[c];
      }
      mix_paint(way, own, s.paint, s.density, carried, &field->paint[i * 4]);
    }
  }
  const int mx = std::clamp(int(int64_t(std::floor(s.x)) - x0), 0, w - 1);
  const int my = std::clamp(int(int64_t(std::floor(s.y)) - y0), 0, h - 1);
  const size_t mid = size_t(my) * size_t(w) + size_t(mx);
  mix.r = field->paint[mid * 4];
  mix.g = field->paint[mid * 4 + 1];
  mix.b = field->paint[mid * 4 + 2];
  mix.alpha = field->paint[mid * 4 + 3];
  for (int c = 0; c < 4; c++) {
    carry_out[c] = field->blurred[mid * 4 + size_t(c)];
  }
  r_field = std::move(field);
  return mix;
}

/* A mixing coat's new stamps: those that came out the same as before are settled, mixed again in order against the
 * settled buffers (as they were mixed the last time); from the first that changed on, each is mixed against what the
 * ones before it laid and painted into the working tiles before the next. */
static void coat_update_mixing(Coat &coat, std::vector<TracedStamp> &&stamps, const Painter &pt, const MixWay &way,
                               const RasterImage &before, float opacity, Rect &changed)
{
  size_t first = 0;
  while (first < coat.painted.size() && first < stamps.size() && stamps_equal(coat.painted[first], stamps[first])) {
    first++;
  }
  for (size_t i = first; i < coat.painted.size(); i++) {
    changed.add(stamp_rect(coat.painted[i]));
  }
  for (size_t i = first; i < stamps.size(); i++) {
    changed.add(stamp_rect(stamps[i]));
  }
  if (first < coat.settled_count) {
    coat.settled.clear();
    coat.settled_count = 0;
    coat.last_field.reset();
  }
  coat.carry.resize(stamps.size());
  coat.mixes.resize(stamps.size());
  std::shared_ptr<const MixField> prev = coat.last_field;
  /* What is under the coat in blocks for Blend's wide blurs, as each stamp leaves it (BlurBlocks). */
  BlurBlocks blocks;
  const auto buffer = [&](int64_t key, bool working) -> Buffer & {
    if (!working) {
      std::unique_ptr<Buffer> &b = coat.settled[key];
      if (!b) {
        b = std::make_unique<Buffer>();
        b->clear();
      }
      return *b;
    }
    std::unique_ptr<Buffer> &b = coat.working[key];
    if (!b) {
      const auto st = coat.settled.find(key);
      b = st != coat.settled.end() ? std::make_unique<Buffer>(*st->second) : std::make_unique<Buffer>();
      if (st == coat.settled.end()) {
        b->clear();
      }
    }
    return *b;
  };
  double place_pick[5] = {0.0, 0.0, 0.0, 0.0, 0.0};
  /* By the place's number: worked out from the place's middle, float rounding split a place's particles apart. */
  const auto same_place = [&](size_t a, size_t b) { return stamps[a].pick_place == stamps[b].pick_place; };
  const auto run = [&](size_t i, bool working) {
    const TracedStamp &s = stamps[i];
    Under under{coat, before, opacity, working};
    const bool by_place = !way.blend && s.pick_place != 0;
    if (by_place && (i == 0 || !same_place(i, i - 1))) {
      /* A spray's place: what is under all its particles, before any is laid (PICK_BY_PLACE). */
      std::fill(place_pick, place_pick + 5, 0.0);
      for (size_t j = i; j < stamps.size() && same_place(i, j); j++) {
        const TracedStamp &q = stamps[j];
        int64_t qx0, qy0;
        int qw, qh;
        stamp_pixels(q, qx0, qy0, qw, qh);
        const int stride = std::max(1, (std::max(qw, qh) + PICK_SIDE - 1) / PICK_SIDE);
        stamp_cover(pt, q, qx0, qy0, 0, 0, qw, qh, [&](int x, int y, float cov, float, const float *) {
          if (x % stride != 0 || y % stride != 0 || !(cov > 0.0f)) {
            return;
          }
          float px[4];
          under.at(qx0 + x, qy0 + y, px);
          for (int c = 0; c < 4; c++) {
            place_pick[c] += double(px[c]);
          }
          place_pick[4] += 1.0;
        });
      }
    }
    std::shared_ptr<MixField> field;
    StampMix mix = mix_stamp(pt, s, under, way, i > 0 ? &stamps[i - 1] : nullptr,
                             i > 0 ? coat.carry[i - 1].data() : nullptr, prev.get(), coat.carry[i].data(), field,
                             &blocks, by_place ? place_pick : nullptr);
    mix.field = field.get();
    coat.mixes[i] = {mix.r, mix.g, mix.b, mix.alpha};
    const Rect r = stamp_rect(s);
    blocks.drop(r);
    for (int ty = tile_of(int64_t(std::floor(r.y0))); ty <= tile_of(int64_t(std::ceil(r.y1))); ty++) {
      for (int tx = tile_of(int64_t(std::floor(r.x0))); tx <= tile_of(int64_t(std::ceil(r.x1))); tx++) {
        paint_stamp(pt, s, int64_t(tx) * T, int64_t(ty) * T, 0, 0, T, T, buffer(raster_tile_key(tx, ty), working),
                    &mix);
      }
    }
    prev = std::move(field);
  };
  if (first > coat.settled_count) {
    OANIM_PROFILE("raster_traced_settle");
    for (size_t i = coat.settled_count; i < first; i++) {
      run(i, false);
    }
    coat.last_field = prev;
    coat.settled_count = first;
  }
  coat.working.clear();
  blocks = BlurBlocks();
  {
    OANIM_PROFILE("raster_traced_mix");
    for (size_t i = first; i < stamps.size(); i++) {
      run(i, true);
    }
  }
  coat.painted = std::move(stamps);
}

/* A coat as built up in the tile at (tx0, ty0), pixels [x0, x1) of rows [y0, y1) only, into `buf` already a tile's size
 * (its other rows left as they were, another band's painted side by side): what is settled there (or a mixing coat's
 * working buffer), with the stamps since painted over it. */
static void coat_rows(const Coat &coat, const Painter &pt, int64_t key, int64_t tx0, int64_t ty0, int x0, int y0, int x1,
                      int y1, Buffer &buf)
{
  const Buffer *from = nullptr;
  bool working = false;
  if (coat.mixing) {
    const auto w = coat.working.find(key);
    if (w != coat.working.end()) {
      from = w->second.get();
      working = true;
    }
  }
  if (!from) {
    const auto settled = coat.settled.find(key);
    from = settled != coat.settled.end() ? settled->second.get() : nullptr;
  }
  const size_t r0 = size_t(y0) * T, r1 = size_t(y1) * T;
  if (from) {
    std::copy(from->a.begin() + std::ptrdiff_t(r0), from->a.begin() + std::ptrdiff_t(r1), buf.a.begin() + std::ptrdiff_t(r0));
    std::copy(from->rgb.begin() + std::ptrdiff_t(r0 * 3), from->rgb.begin() + std::ptrdiff_t(r1 * 3),
              buf.rgb.begin() + std::ptrdiff_t(r0 * 3));
    std::copy(from->k.begin() + std::ptrdiff_t(r0), from->k.begin() + std::ptrdiff_t(r1), buf.k.begin() + std::ptrdiff_t(r0));
  }
  else {
    std::fill(buf.a.begin() + std::ptrdiff_t(r0), buf.a.begin() + std::ptrdiff_t(r1), uint16_t(0));
    std::fill(buf.rgb.begin() + std::ptrdiff_t(r0 * 3), buf.rgb.begin() + std::ptrdiff_t(r1 * 3), 0.0f);
    std::fill(buf.k.begin() + std::ptrdiff_t(r0), buf.k.begin() + std::ptrdiff_t(r1), uint16_t(0));
  }
  if (working) {
    return;
  }
  const float fx0 = float(tx0 + x0), fy0 = float(ty0 + y0), fx1 = float(tx0 + x1), fy1 = float(ty0 + y1);
  for (size_t i = coat.settled_count; i < coat.painted.size(); i++) {
    const Rect r = stamp_rect(coat.painted[i]);
    if (coat.mixing || r.x1 < fx0 || r.x0 > fx1 || r.y1 < fy0 || r.y0 > fy1) {
      continue;
    }
    paint_stamp(pt, coat.painted[i], tx0, ty0, x0, y0, x1, y1, buf);
  }
}

/* A buffer the size of a tile, its pixels as they were (each band sets its own). */
static void buffer_sized(Buffer &buf)
{
  if (buf.a.size() != size_t(T) * T) {
    buf.clear();
  }
}

/* --- The water edge ------------------------------------------------------------------------------------------------ */

/* A stroke's water edge, as water_edge_of works it out from the brush. Paint pools at a watercolour wash's edge as it
 * dries: the water at the edge evaporates first, flow carries pigment out to it, and the edge dries darker and denser
 * than the middle (Curtis, Anderson, Seims, Fleischer and Salesin, "Computer-Generated Watercolor", SIGGRAPH 1997,
 * section 2 and "edge darkening", section 4.3.3). Two looks:
 *  - Crisp Rim: a band of Rim Width just inside the stroke's edge, strongest at it and fading inward, by how far each
 *    pixel is from where the stroke is transparent or much fainter (water_edge_tile);
 *  - Soft Pool: the paint pools in what is fainter than the strongest paint near it (water_edge_smooth_tile), the
 *    more the fainter it is, the darker, denser colour of more pigment (Bousseau, Kaplan, Thollot and Sillion,
 *    "Interactive watercolor rendering with temporal coherence and abstraction", NPAR 2006, section 4).
 * traced_paint reads `on` (whether it shows) and `reach` + `blur` (how many pixels round a pixel water_edge_tile reads
 * the stroke's alpha: every change is widened by that much, and the neighbouring tiles' coats are built that far
 * out). */
struct WaterEdge {
  bool on = false;
  int reach = 0, blur = 0;
  bool smooth = false;
  /* Rim Width (pixels). */
  float width = 0.0f;
  /* Crisp Rim: the thickness the rim's paint adds at its strongest (WATER_GATHER_MOST of Rim Opacity), Rim Darkness
   * (0-1), and Rim Blur's three boxes' half width (box_half_width; 0 for none). */
  float gather = 0.0f, darkness = 0.0f, blur_half = 0.0f;
  /* Soft Pool: Pool Strength and Pool Vividness (0-1). */
  float strength = 0.0f, vividness = 0.0f;
};

/* A pixel's neighbour counts as the edge where it holds at most this share of the pixel's paint: a wash ends where
 * its paint falls to half or less, whether to nothing (its outside) or to a fainter wash beside it. Each power of two
 * down to WATER_LEVELS halvings (1/256: below one 8-bit level of alpha) has its own distance transform, a pixel's
 * distance found between the two its own half falls between (water_edge_tile). */
static constexpr float WATER_FAINT = 0.5f;
static constexpr int WATER_LEVELS = 8;
/* Rim Opacity's most: the rim's paint at 100% adds three times a pixel's own alpha as optical thickness (Beer-Lambert:
 * a coverage of 1 - e^-thickness), so at the rim's strongest a half see-through wash (0.5) comes to 0.89, at the
 * default 10% to 0.55, and a 100% wash's outer row, half covered, to 0.89 too: the whole range from a faint line at
 * the edge to nearly opaque. */
static constexpr float WATER_GATHER_MOST = 3.0f;
/* Pool Strength's most: a pixel faded all the way (no paint near it is fainter than the paint it lost) has its
 * thickness multiplied by up to 1 + this, as the rim's paint at its most (WATER_GATHER_MOST). */
static constexpr float WATER_POOL_MOST = 3.0f;
/* A Soft Pool fade under one 8-bit level of alpha below the strongest paint near it is the stamps' own unevenness, not
 * a fade: a hard edged line, flat inside, pools nowhere. */
static constexpr float WATER_FADE_LEAST = 1.0f / 255.0f;

/* The water edge for brush `b` (its water_edge* settings), `r0` the line's radius in the painted picture's pixels: Rim
 * Width and Rim Blur a share of it, or pixels with Rim Unit Pixels, at most BRUSH_WATER_EDGE_PX_MOST. traced_paint
 * calls it only when the brush has a water edge (brush_water_edge) and it shows now (When Lifted). */
static WaterEdge water_edge_of(const BrushSettings &b, float r0)
{
  WaterEdge e;
  e.smooth = b.water_edge_smooth;
  const float most = BRUSH_WATER_EDGE_PX_MOST;
  const float width = b.water_edge_pixels ? b.water_edge_size_px : b.water_edge_size * r0;
  const float blur = b.water_edge_pixels ? b.water_edge_blur_px : b.water_edge_blur * r0;
  e.width = std::isfinite(width) ? std::clamp(width, 0.0f, most) : 0.0f;
  if (e.smooth) {
    e.strength = std::clamp(b.water_edge_strength, 0.0f, 1.0f);
    e.vividness = std::clamp(b.water_edge_vividness, 0.0f, 1.0f);
    /* The strongest paint within Rim Width each way, whole pixels. */
    e.reach = int(std::floor(e.width));
    e.on = e.reach >= 1 && (e.strength > 0.0f || e.vividness > 0.0f);
    return e;
  }
  e.gather = WATER_GATHER_MOST * std::clamp(b.water_edge_opacity, 0.0f, 1.0f);
  e.darkness = std::clamp(b.water_edge_darkness, 0.0f, 1.0f);
  /* A rim pixel looks for the edge as far as Rim Width and the half pixel to its middle (water_edge_tile). */
  e.reach = int(std::ceil(e.width + 0.5f)) + 1;
  const float blur_px = std::isfinite(blur) ? std::clamp(blur, 0.0f, most) : 0.0f;
  if (blur_px > 0.0f) {
    const float sigma = blur_sigma(blur_px);
    e.blur_half = box_half_width(sigma * sigma / 3.0f);
    e.blur = gauss_reach(e.blur_half);
  }
  e.on = e.width > 0.0f && (e.gather > 0.0f || e.darkness > 0.0f);
  return e;
}

/* `x` divided by `y` (> 0), rounded down. */
static int64_t floor_div(int64_t x, int64_t y)
{
  const int64_t q = x / y;
  return q * y > x ? q - 1 : q;
}

/* The squared distance from each of `w` by `h` pixels to the nearest of those `outside` marks (squared pixels, whole
 * numbers; no mark: more than any distance in it), the exact Euclidean distance transform of A. Meijster, J. B. T. M.
 * Roerdink and W. H. Hesselink, "A general algorithm for computing distance transforms in linear time", Mathematical
 * Morphology and its Applications to Image and Signal Processing, 2000: down each column the distance to the nearest
 * mark in it, then along each row the lower envelope of the parabolas those make. Whole numbers throughout, so a
 * pixel's distance is the same wherever the pixels it is worked out over begin. */
static void distance_transform(const std::vector<char> &outside, int w, int h, std::vector<int64_t> &r_dt)
{
  const int64_t none = int64_t(w) + int64_t(h) + 1;
  std::vector<int64_t> g(size_t(w) * size_t(h));
  for (int x = 0; x < w; x++) {
    g[size_t(x)] = outside[size_t(x)] ? 0 : none;
    for (int y = 1; y < h; y++) {
      const size_t i = size_t(y) * size_t(w) + size_t(x);
      g[i] = outside[i] ? 0 : std::min(none, g[i - size_t(w)] + 1);
    }
    for (int y = h - 2; y >= 0; y--) {
      const size_t i = size_t(y) * size_t(w) + size_t(x);
      if (g[i + size_t(w)] < g[i]) {
        g[i] = g[i + size_t(w)] + 1;
      }
    }
  }
  r_dt.resize(g.size());
  std::vector<int> sx(static_cast<size_t>(w)), tx(static_cast<size_t>(w));
  for (int y = 0; y < h; y++) {
    const int64_t *gy = &g[size_t(y) * size_t(w)];
    const auto f = [&](int64_t x, int64_t i) { return (x - i) * (x - i) + gy[i] * gy[i]; };
    const auto sep = [&](int64_t i, int64_t u) {
      return floor_div(u * u - i * i + gy[u] * gy[u] - gy[i] * gy[i], 2 * (u - i));
    };
    int q = 0;
    sx[0] = 0;
    tx[0] = 0;
    for (int u = 1; u < w; u++) {
      while (q >= 0 && f(tx[size_t(q)], sx[size_t(q)]) > f(tx[size_t(q)], u)) {
        q--;
      }
      if (q < 0) {
        q = 0;
        sx[0] = u;
      }
      else {
        const int64_t wpos = 1 + sep(sx[size_t(q)], u);
        if (wpos < w) {
          q++;
          sx[size_t(q)] = u;
          tx[size_t(q)] = int(wpos);
        }
      }
    }
    for (int u = w - 1; u >= 0; u--) {
      r_dt[size_t(y) * size_t(w) + size_t(u)] = f(u, sx[size_t(q)]);
      if (u == tx[size_t(q)]) {
        q--;
      }
    }
  }
}

/* The Soft Pool style's water_edge_tile (the same inputs and output): in each pixel's first float how far it has
 * faded, 1 less its alpha over the strongest alpha within Rim Width of it (the most over a square, a sliding window
 * maximum one way then the other, exact), less WATER_FADE_LEAST; 0 where it holds no paint. A line's middle at full
 * strength pools nowhere, its soft edges, taper and light pressure more the fainter they are. */
template<typename Alpha>
static void water_edge_smooth_tile(const WaterEdge &edge, int64_t x0, int64_t y0, int w, int h, Alpha &&alpha,
                                   std::vector<float> &out)
{
  out.assign(size_t(w) * size_t(h) * 4, 0.0f);
  const int n = edge.reach;
  const int rw = w + 2 * n, rh = h + 2 * n;
  std::vector<float> a(size_t(rw) * size_t(rh));
  for (int y = 0; y < rh; y++) {
    for (int x = 0; x < rw; x++) {
      a[size_t(y) * size_t(rw) + size_t(x)] = alpha(x0 - n + x, y0 - n + y, nullptr);
    }
  }
  /* The most of `len` places `step` apart from `from`, within n of each, into `to`: a deque of the places that may
   * still be the most, as each window moves on. */
  std::vector<int> dq(size_t(std::max(rw, rh)));
  const auto window_max = [&](const float *from, float *to, int len, size_t step) {
    int head = 0, tail = 0;
    int next = 0;
    for (int i = 0; i < len; i++) {
      const int last = std::min(len - 1, i + n);
      for (; next <= last; next++) {
        while (tail > head && from[size_t(dq[size_t(tail - 1)]) * step] <= from[size_t(next) * step]) {
          tail--;
        }
        dq[size_t(tail++)] = next;
      }
      while (dq[size_t(head)] < i - n) {
        head++;
      }
      to[size_t(i) * step] = from[size_t(dq[size_t(head)]) * step];
    }
  };
  std::vector<float> rows(a.size()), most(a.size());
  for (int y = 0; y < rh; y++) {
    window_max(&a[size_t(y) * size_t(rw)], &rows[size_t(y) * size_t(rw)], rw, 1);
  }
  for (int x = 0; x < rw; x++) {
    window_max(&rows[size_t(x)], &most[size_t(x)], rh, size_t(rw));
  }
  for (int y = 0; y < h; y++) {
    for (int x = 0; x < w; x++) {
      const size_t i = size_t(y + n) * size_t(rw) + size_t(x + n);
      if (a[i] > 0.0f && most[i] > 0.0f) {
        out[(size_t(y) * size_t(w) + size_t(x)) * 4] =
            std::clamp((most[i] - a[i] - WATER_FADE_LEAST) / most[i], 0.0f, 1.0f);
      }
    }
  }
}

/* The water edge over pixels [x0, x0 + w) x [y0, y0 + h) of the canvas into `out`, 4 floats a pixel, rows from y0,
 * for water_edge_apply. `alpha(x, y, r_rgb)` gives the stroke's alpha (0-1) at any canvas pixel, and its colour
 * (straight RGB) through `r_rgb` when that isn't null, reading the neighbouring tiles too. Every step reads only the
 * pixels within edge.reach + edge.blur and is worked out in whole numbers or in the same order whatever the region
 * (distance_transform, box_pass), so the result doesn't change with how the stroke is split into tiles and bands.
 *
 * Crisp Rim: each pixel's distance d (pixel middles) to the nearest pixel holding WATER_FAINT of its paint or less,
 * the rim strongest at the edge, s = 1 - smoothstep((d - 0.5) / Rim Width): full on the edge's own row, nothing past
 * Rim Width in, and no step where it ends (its slope 0 there, so the rim's inner side shows no line). The rim's paint
 * is s times the pixel's alpha, in its colour; Rim Blur blurs that (a Gaussian falling to 1/255 at Rim Blur,
 * gauss_passes), so it softens and spreads past the line in the rim's colour. The 4 floats: the rim's paint times its
 * colour, and its paint. */
template<typename Alpha>
static void water_edge_tile(const WaterEdge &edge, int64_t x0, int64_t y0, int w, int h, Alpha &&alpha,
                            std::vector<float> &out)
{
  if (edge.smooth) {
    water_edge_smooth_tile(edge, x0, y0, w, h, alpha, out);
    return;
  }
  out.assign(size_t(w) * size_t(h) * 4, 0.0f);
  const int bm = edge.blur, m = edge.reach + edge.blur;
  const int rw = w + 2 * m, rh = h + 2 * m;
  /* The pixels the rim is worked out at: the part and Rim Blur's reach round it. */
  const int iw = w + 2 * bm, ih = h + 2 * bm;
  std::vector<float> a(size_t(rw) * size_t(rh));
  std::vector<float> paint(size_t(iw) * size_t(ih) * 4, 0.0f);
  for (int y = 0; y < rh; y++) {
    for (int x = 0; x < rw; x++) {
      const int ix = x - edge.reach, iy = y - edge.reach;
      const bool inner = ix >= 0 && iy >= 0 && ix < iw && iy < ih;
      const float *rgb = nullptr;
      const float v = alpha(x0 - m + x, y0 - m + y, inner ? &rgb : nullptr);
      a[size_t(y) * size_t(rw) + size_t(x)] = v;
      if (inner && rgb) {
        float *p = &paint[(size_t(iy) * size_t(iw) + size_t(ix)) * 4];
        p[0] = rgb[0];
        p[1] = rgb[1];
        p[2] = rgb[2];
      }
    }
  }
  /* Which halvings the pixels here need: level k marks the pixels holding at most 2^-k. */
  float lo = float(WATER_LEVELS), hi = 1.0f;
  const auto level_of = [](float v) {
    return std::clamp(-std::log2(WATER_FAINT * v), 1.0f, float(WATER_LEVELS));
  };
  for (int y = 0; y < ih; y++) {
    for (int x = 0; x < iw; x++) {
      const float v = a[size_t(y + edge.reach) * size_t(rw) + size_t(x + edge.reach)];
      if (v > 0.0f) {
        const float j = level_of(v);
        lo = std::min(lo, j);
        hi = std::max(hi, j);
      }
    }
  }
  if (hi < lo) {
    return;
  }
  const int k0 = int(std::floor(lo)), k1 = int(std::ceil(hi));
  std::vector<std::vector<int64_t>> dts(size_t(k1 - k0 + 1));
  std::vector<char> outside(a.size());
  for (int k = k0; k <= k1; k++) {
    const float most = std::ldexp(1.0f, -k);
    for (size_t i = 0; i < a.size(); i++) {
      outside[i] = a[i] <= most ? 1 : 0;
    }
    distance_transform(outside, rw, rh, dts[size_t(k - k0)]);
  }
  const float width = std::max(edge.width, 1e-6f), far = edge.width + 0.5f;
  for (int y = 0; y < ih; y++) {
    for (int x = 0; x < iw; x++) {
      const size_t r = size_t(y + edge.reach) * size_t(rw) + size_t(x + edge.reach);
      float *p = &paint[(size_t(y) * size_t(iw) + size_t(x)) * 4];
      const float v = a[r];
      if (!(v > 0.0f)) {
        p[0] = p[1] = p[2] = 0.0f;
        continue;
      }
      const float j = level_of(v);
      const int ja = int(std::floor(j)), jb = std::min(ja + 1, k1);
      /* Each level's distance only as far as the rim reaches (Rim Width and the half pixel): past it the pixels it is
       * found over may end before the nearest faint pixel, and all of it is past the rim anyway. */
      const float da = std::min(std::sqrt(float(dts[size_t(ja - k0)][r])), far);
      const float db = std::min(std::sqrt(float(dts[size_t(jb - k0)][r])), far);
      const float d = da + (db - da) * (j - float(ja));
      const float t = std::clamp((d - 0.5f) / width, 0.0f, 1.0f);
      const float rim = (1.0f - t * t * (3.0f - 2.0f * t)) * v;
      p[0] *= rim;
      p[1] *= rim;
      p[2] *= rim;
      p[3] = rim;
    }
  }
  if (edge.blur_half > 0.5f) {
    std::vector<float> tmp;
    gauss_passes(paint, tmp, iw, ih, edge.blur_half);
  }
  for (int y = 0; y < h; y++) {
    std::memcpy(&out[size_t(y) * size_t(w) * 4], &paint[(size_t(y + bm) * size_t(iw) + size_t(bm)) * 4],
                sizeof(float) * 4 * size_t(w));
  }
}

/* A pixel's water edge `e` (its 4 floats from water_edge_tile) laid on the stroke's alpha `a` there (0-1, changed in
 * place) and its colour `rgb` (straight RGB 0-1; changed into `edged`, with `rgb` pointed at it). Called from
 * traced_paint's per-pixel `emit` after stroke_at, before the stroke is laid down by its blend mode. Where the edge
 * gives nothing, the pixel is left exactly as it was.
 *
 * Crisp Rim: the rim's paint p adds WATER_GATHER_MOST x Rim Opacity x p of optical thickness, covering g = 1 - e^-that
 * of what the stroke leaves uncovered (Beer-Lambert), in the rim's colour by the two's coverage; Rim Darkness darkens
 * it by the rim's share of the paint there (p over the larger of p and the stroke's alpha: all of it past the line),
 * the colour times 1 - Rim Darkness x that share, from none to black at 100%.
 *
 * Soft Pool: a pixel faded by f (water_edge_smooth_tile) has its optical thickness -ln(1 - a) multiplied by
 * 1 + WATER_POOL_MOST x Pool Strength x f, and its colour deepened as more pigment deepens it in Bousseau et al.'s
 * density model (2006, section 4: C' = C - (C - C^2)(d - 1), d - 1 = Pool Strength x f here); Pool Vividness
 * multiplies its saturation by 1 + Pool Vividness x f (in HSV, so its hue and value stay, and a grey stays grey). */
static void water_edge_apply(const WaterEdge &edge, const float *e, float &a, const float *&rgb, float edged[3])
{
  if (edge.smooth) {
    const float f = e[0];
    if (!(f > 0.0f) || !(a > 0.0f)) {
      return;
    }
    if (a < 1.0f) {
      const float thick = -std::log1p(-a) * (1.0f + WATER_POOL_MOST * edge.strength * f);
      a = std::clamp(-std::expm1(-thick), 0.0f, 1.0f);
    }
    const float deeper = edge.strength * f;
    float c[3];
    for (int k = 0; k < 3; k++) {
      const float v = std::clamp(rgb[k], 0.0f, 1.0f);
      c[k] = v - (v - v * v) * deeper;
    }
    if (edge.vividness > 0.0f) {
      float hue, sat, val;
      rgb_to_hsv(c, hue, sat, val);
      if (sat > 0.0f) {
        hsv_to_rgb(hue, std::min(sat * (1.0f + edge.vividness * f), 1.0f), val, c);
      }
    }
    std::memcpy(edged, c, sizeof(c));
    rgb = edged;
    return;
  }
  const float p = e[3];
  if (!(p > 0.0f)) {
    return;
  }
  const float was = std::clamp(a, 0.0f, 1.0f);
  const float g = edge.gather > 0.0f ? -std::expm1(-edge.gather * p) : 0.0f;
  float c[3];
  for (int k = 0; k < 3; k++) {
    const float rim = std::clamp(e[k] / p, 0.0f, 1.0f);
    const float own = std::clamp(rgb[k], 0.0f, 1.0f);
    c[k] = was + g > 0.0f ? (own * was + rim * g) / (was + g) : rim;
  }
  a = std::clamp(was + g - was * g, 0.0f, 1.0f);
  if (edge.darkness > 0.0f) {
    const float share = std::min(p / std::max(was, p), 1.0f);
    for (float &v : c) {
      v *= 1.0f - edge.darkness * share;
    }
  }
  std::memcpy(edged, c, sizeof(c));
  rgb = edged;
}

/* A brush layer above the base, as painted: its settings, tip and pictures, its place in the brush's list (its
 * stream's step), and its stamps (pixels). `settings` is `own`, the layer's settings with the whole stroke's ends in
 * (layer_takes_stroke_ends), kept where it stays put while the layer's Maker holds it. */
struct TracedLayer {
  const BrushSettings *settings = nullptr;
  const Brush *brush = nullptr;
  const std::vector<BrushImage> *images = nullptr;
  int index = 0;
  std::vector<TracedStamp> stamps;
  std::shared_ptr<BrushSettings> own;
};

/* Taper and Fade Out are the whole stroke's (the base's sections): a brush layer takes them from the base, and which
 * of its settings they change (each dynamic's Taper input), so all the layers thin and fade together. A taper in the
 * line's widths becomes its length (`base_half` the line's half width, document units): a layer narrower than the
 * line thins over the same stretch of it. */
static void layer_takes_stroke_ends(BrushSettings &tip, const BrushSettings &base, float base_half)
{
  tip.taper_on = base.taper_on;
  tip.taper_start_on = base.taper_start_on;
  tip.taper_end_on = base.taper_end_on;
  tip.taper_by_speed = base.taper_by_speed;
  tip.taper_kind = base.taper_kind;
  tip.taper_start_length = base.taper_start_length;
  tip.taper_end_length = base.taper_end_length;
  tip.taper_start_share = base.taper_start_share;
  tip.taper_end_share = base.taper_end_share;
  tip.draw_taper_same = base.draw_taper_same;
  tip.draw_start_taper = base.draw_start_taper;
  tip.draw_end_taper = base.draw_end_taper;
  tip.draw_start_taper_shape = base.draw_start_taper_shape;
  tip.draw_end_taper_shape = base.draw_end_taper_shape;
  tip.draw_start_taper_curve = base.draw_start_taper_curve;
  tip.draw_end_taper_curve = base.draw_end_taper_curve;
  tip.fade_on = base.fade_on;
  tip.fade_length = base.fade_length;
  tip.fade_shape = base.fade_shape;
  tip.fade_curve = base.fade_curve;
  for (int w = 0; w < BRUSH_DYNAMIC_COUNT; w++) {
    tip.dynamics.of[size_t(w)][BrushInput::Taper] = base.dynamics.of[size_t(w)][BrushInput::Taper];
  }
  if (BrushTaperKind(base.taper_kind) == BrushTaperKind::Widths) {
    const bool same = base.draw_taper_same;
    tip.taper_kind = int(BrushTaperKind::Length);
    tip.taper_start_length = base.draw_start_taper * TAPER_WIDTHS * 2.0f * base_half;
    tip.taper_end_length = (same ? base.draw_start_taper : base.draw_end_taper) * TAPER_WIDTHS * 2.0f * base_half;
    if (same) {
      tip.taper_end_on = base.taper_start_on;
      tip.draw_end_taper_shape = base.draw_start_taper_shape;
      tip.draw_end_taper_curve = base.draw_start_taper_curve;
    }
  }
}

/* A brush's layers above the base that are shown and have pictures, bottom first. */
static std::vector<TracedLayer> traced_layers_of(const BrushSettings &settings)
{
  std::vector<TracedLayer> layers;
  for (size_t i = 0; i < settings.dual.tip.size(); i++) {
    const BrushSettings &tip = settings.dual.tip[i];
    const Brush *brush = tip.layer_hidden ? nullptr : brush_find(tip.name);
    const std::vector<BrushImage> *images = brush ? &brush_tip_images(*brush, tip) : nullptr;
    if (images && !images->empty()) {
      auto own = std::make_shared<BrushSettings>(tip);
      layers.push_back({own.get(), brush, images, int(i), {}, own});
    }
  }
  return layers;
}

/* A brush layer's stamps: along the same path, by its own settings, spacing and stream (its place in the list plus one
 * from the line's `seed`, so hiding one leaves the others' as they were), its size with Scale With Brush Size
 * its share of the line's half width `half_px` (pixels), else its own whatever the line's, its colours the line's or, from the sub colour, the sub
 * colour's. */
/* The pieces the other way round, from the line's end to its start. */
static std::vector<Piece> pieces_reversed(const std::vector<Piece> &pieces)
{
  std::vector<Piece> out;
  out.reserve(pieces.size());
  for (auto it = pieces.rbegin(); it != pieces.rend(); ++it) {
    Piece p = *it;
    std::swap(p.a, p.b);
    std::swap(p.c1, p.c2);
    p.widths = it->widths.reversed();
    p.pen_end = -it->pen_end;
    out.push_back(p);
  }
  return out;
}

/* Where stamps laid on a line's pieces reversed are on its own pieces (`count` of them). */
static void stamps_at_unreversed(std::vector<StampAt> &at, int count)
{
  for (StampAt &w : at) {
    if (w.piece >= 0) {
      w.piece = count - 1 - w.piece;
      w.step = w.steps - w.step + 1;
      w.f = 1.0f - w.f;
      w.dir += PI;
      w.share = 1.0f - w.share;
    }
  }
}

/* An open line's stamps as Along the Stroke lays them from `from` (BrushAnimFrom), in order from the line's start: from
 * its End backwards, so the stamps near the end keep their random numbers as the line grows or shrinks at its start;
 * from its Middle both ways, each way its own numbers; from its Start (and a ribbon, which runs one way) as
 * traced_stamps_on lays it. Where each was laid is on the line's own pieces. */
static void stamps_laid_from(const std::vector<Piece> &pieces, const Place &first, Maker &m, float ps, uint32_t seed,
                             int from, std::vector<TracedStamp> &out, std::vector<StampAt> *r_at)
{
  const bool ribbon = m.b.ribbon && m.image_tip;
  /* Both ways from the middle wander as one line. */
  m.wander_seed = seed;
  m.wander_seeded = true;
  if (from == int(BrushAnimFrom::Start) || ribbon || pieces.empty()) {
    /* A Stretched tip runs one way: its pattern pinned where From says instead. */
    m.ribbon_from = ribbon ? from : 0;
    traced_stamps_on(pieces, first, m, ps, seed, out, r_at);
    return;
  }
  float total = 0.0f;
  for (const Piece &p : pieces) {
    total += piece_length(p);
  }
  const bool middle = from == int(BrushAnimFrom::Middle);
  LayWay back_way;
  back_way.backwards = true;
  if (middle) {
    /* The middle's own place is laid going forwards. */
    back_way.start_at = 0.5f * total;
    back_way.drop_first = 1;
  }
  std::vector<TracedStamp> back;
  std::vector<StampAt> back_at;
  traced_stamps_on(pieces_reversed(pieces), first, m, ps, middle ? seed ^ 0x5bd1e995u : seed, back,
                   r_at ? &back_at : nullptr, nullptr, back_way);
  std::reverse(back.begin(), back.end());
  std::reverse(back_at.begin(), back_at.end());
  stamps_at_unreversed(back_at, int(pieces.size()));
  out = std::move(back);
  if (r_at) {
    *r_at = std::move(back_at);
  }
  if (!middle) {
    return;
  }
  LayWay on_way;
  on_way.start_at = 0.5f * total;
  on_way.drop_first = 0;
  std::vector<TracedStamp> on;
  std::vector<StampAt> on_at;
  traced_stamps_on(pieces, first, m, ps, seed, on, r_at ? &on_at : nullptr, nullptr, on_way);
  out.insert(out.end(), on.begin(), on.end());
  if (r_at) {
    r_at->insert(r_at->end(), on_at.begin(), on_at.end());
  }
}

/* A brush layer's stamps laid on the line (as stamps_laid_from), and with `r_maker` what made them as it stood when
 * they began (maker_line_start): what Fade In and Draw Into Gaps make more from. */
static void layer_stamps_on(const std::vector<Piece> &pieces, const Place &first, const BrushSettings &settings,
                            const TracedLayer &layer, float half_px, Color main, Color sub, float ps,
                            uint32_t seed, std::vector<TracedStamp> &out, std::vector<StampAt> *r_at, int from = 0,
                            std::unique_ptr<Maker> *r_maker = nullptr, int boil = -1)
{
  layer_takes_stroke_ends(*layer.own, settings, std::max(half_px, 0.01f) * ps);
  const BrushSettings &tip = *layer.settings;
  Maker dm{tip};
  /* Boil's shift (the brush's) slides a Stretched layer's pattern along. */
  if (tip.ribbon) {
    BrushSettings boiled = settings;
    boiled.ribbon = true;
    dm.ribbon_phase = ribbon_boil_shift(boiled, boil, seed);
  }
  const float share = tip.layer_scale >= 0.0f      ? tip.layer_scale
                      : settings.draw_size > 0.0f ? tip.draw_size / settings.draw_size
                                                  : 0.5f;
  const float half = tip.layer_size_scales ? half_px * share : 0.5f * std::max(tip.draw_size, 0.0f) / ps;
  const bool from_sub = tip.layer_color_from == int(BrushLayerColorFrom::Sub);
  maker_fill(dm, *layer.images, half, from_sub ? sub : main, from_sub ? main : sub);
  /* The layer's own stream: the line's seed and the layer's place in the brush's list mixed (traced_mix64), so each
   * layer's numbers are its own and the same each time the line is drawn. */
  const uint32_t layer_seed = uint32_t(traced_mix64((uint64_t(seed) << 32) | uint64_t(uint32_t(layer.index + 1))) >> 32);
  if (r_maker) {
    *r_maker = std::make_unique<Maker>(dm);
    TracedStream rnd{layer_seed};
    maker_line_start(**r_maker, first, rnd);
  }
  stamps_laid_from(pieces, first, dm, ps, layer_seed, from, out, r_at);
}

/* What a Traced stroke is painted from: its stamps and its brush layers' (pixels), the brush and its tip pictures, the
 * line's radius before its dynamics (pixels), the pixel's size, its colour (its alpha the line's opacity), whether it
 * mixes with what is under it, and whether the pen has lifted. */
struct TracedPaintIn {
  const BrushSettings &settings;
  const Brush &brush;
  const std::vector<BrushImage> &images;
  std::vector<TracedLayer> layers;
  std::vector<TracedStamp> stamps;
  float r0 = 1.0f, ps = 1.0f;
  Color main;
  bool mix = false, lifted = true;
  /* Stay Inside Line Art: the area the stroke paints inside (pixels), or none. */
  const LineArtArea *area = nullptr;
};

/* Paints a Traced stroke's coats into `st` (what came out the same as the last paint settled there), mixing with
 * `under`, and hands over each tile the change reaches: prepare(keys) first, then, in parallel, emit(k, key, tx0, ty0,
 * x0, y0, x1, y1, stroke) once a tile, for its pixels [x0, x1) x [y0, y1), where stroke(x, y, a, rgb, scratch) gives
 * the stroke's alpha (its opacity, the whole-stroke grain, the dual tip and the water edge in) and colour there. False
 * when nothing changed. */
template<typename Prepare, typename Emit>
static bool traced_paint(TracedState &st, TracedPaintIn &in, const RasterImage &under, Prepare &&prepare, Emit &&emit)
{
  const BrushSettings &settings = in.settings;
  /* How it paints. */
  Painter pt = painter_for(settings, in.images, st);
  pt.tip_colors = brush_tip_colors(settings, brush_tip_is_color(in.brush, settings));
  grain_setup(pt, settings, in.ps, st.grain, st.grain_name);
  /* Each brush layer's own grain. */
  const size_t n_layers = in.layers.size();
  st.layer_grains.resize(n_layers);
  st.layer_grain_names.resize(n_layers);
  std::vector<Painter> lpt(n_layers);
  for (size_t l = 0; l < n_layers; l++) {
    const TracedLayer &layer = in.layers[l];
    lpt[l] = painter_for(*layer.settings, *layer.images, st);
    lpt[l].tip_colors = brush_tip_colors(*layer.settings, brush_tip_is_color(*layer.brush, *layer.settings));
    grain_setup(lpt[l], *layer.settings, in.ps, st.layer_grains[l], st.layer_grain_names[l]);
  }
  const float opacity = std::clamp(in.main.a, 0.0f, 1.0f);

  /* What changed since the last paint, in either coat; what came out the same is settled. */
  Rect changed;
  if (st.line.mixing != in.mix) {
    st.line = Coat();
    st.line.mixing = in.mix;
  }
  if (in.mix) {
    MixWay way;
    way.blend = brush_wet_mode(settings) == 2;
    way.smooth = settings.raster_blur_smooth;
    way.cone = settings.mix_space == int(BrushMixSpace::Cone);
    way.light = settings.mix_light;
    way.pull = settings.raster_pull;
    coat_update_mixing(st.line, std::move(in.stamps), pt, way, under, opacity, changed);
  }
  else {
    coat_update(st.line, std::move(in.stamps), pt, changed);
  }
  if (st.layers.size() != n_layers) {
    /* Layers came or went: everything they laid changes. */
    for (const std::unique_ptr<Coat> &coat : st.layers) {
      for (const TracedStamp &stamp : coat->painted) {
        changed.add(stamp_rect(stamp));
      }
    }
    st.layers.clear();
    for (size_t l = 0; l < n_layers; l++) {
      st.layers.push_back(std::make_unique<Coat>());
    }
  }
  std::vector<char> has_layer(n_layers, 0);
  bool any_layer = false;
  for (size_t l = 0; l < n_layers; l++) {
    coat_update(*st.layers[l], std::move(in.layers[l].stamps), lpt[l], changed);
    has_layer[l] = !st.layers[l]->painted.empty() || !st.layers[l]->settled.empty();
    any_layer = any_layer || has_layer[l];
  }

  /* The water edge, when it shows now: how far it reaches, and its blur's; a change reaches that much further. Shown
   * for the first time (the pen lifting, with When Lifted), the whole stroke changes. */
  WaterEdge edge;
  if (brush_water_edge(settings) && (in.lifted || !settings.water_edge_on_lift)) {
    edge = water_edge_of(settings, in.r0);
  }
  if (edge.on != st.edge_shown) {
    const auto add = [&](const Coat &coat) {
      for (const TracedStamp &stamp : coat.painted) {
        changed.add(stamp_rect(stamp));
      }
    };
    add(st.line);
    for (const std::unique_ptr<Coat> &coat : st.layers) {
      add(*coat);
    }
    st.edge_shown = edge.on;
  }
  if (changed.empty()) {
    return false;
  }
  const int reach = edge.on ? edge.reach + edge.blur : 0;
  const int64_t rx0 = int64_t(std::floor(changed.x0)) - reach, ry0 = int64_t(std::floor(changed.y0)) - reach;
  const int64_t rx1 = int64_t(std::ceil(changed.x1)) + reach, ry1 = int64_t(std::ceil(changed.y1)) + reach;
  if (rx1 - rx0 > int64_t(1) << 20 || ry1 - ry0 > int64_t(1) << 20 || std::abs(rx0) > int64_t(1) << 30 ||
      std::abs(ry0) > int64_t(1) << 30)
  {
    return false;
  }

  /* Each tile the changed pixels are in: each coat built up there, and the stroke put down over the layer as it was
   * before it (stroke_at, the water edge and the caller's blend mode). */
  std::vector<int64_t> keys;
  for (int ty = tile_of(ry0); ty <= tile_of(ry1 - 1); ty++) {
    for (int tx = tile_of(rx0); tx <= tile_of(rx1 - 1); tx++) {
      keys.push_back(raster_tile_key(tx, ty));
    }
  }
  /* With a water edge, a pixel's edge needs the stroke around it, across tiles: the coats are built for every tile
   * within its reach first. */
  struct Coats {
    Buffer line;
    std::vector<Buffer> layers;
  };
  std::map<int64_t, std::unique_ptr<Coats>> built;
  if (edge.on) {
    OANIM_PROFILE("raster_traced_edge_coats");
    std::vector<int64_t> around;
    for (int ty = tile_of(ry0 - reach); ty <= tile_of(ry1 - 1 + reach); ty++) {
      for (int tx = tile_of(rx0 - reach); tx <= tile_of(rx1 - 1 + reach); tx++) {
        around.push_back(raster_tile_key(tx, ty));
      }
    }
    std::vector<Coats *> into;
    for (const int64_t key : around) {
      into.push_back((built[key] = std::make_unique<Coats>()).get());
      into.back()->layers.resize(n_layers);
    }
    for (Coats *c : into) {
      buffer_sized(c->line);
      for (size_t l = 0; l < n_layers; l++) {
        if (has_layer[l]) {
          buffer_sized(c->layers[l]);
        }
      }
    }
    parallel_for(around.size() * BANDS, 1, [&](size_t begin, size_t end) {
      for (size_t t = begin; t < end; t++) {
        const size_t k = t / BANDS;
        const int b0 = int(t % BANDS) * BAND;
        const int64_t tx0 = int64_t(raster_tile_x(around[k])) * T, ty0 = int64_t(raster_tile_y(around[k])) * T;
        coat_rows(st.line, pt, around[k], tx0, ty0, 0, b0, T, b0 + BAND, into[k]->line);
        for (size_t l = 0; l < n_layers; l++) {
          if (has_layer[l]) {
            coat_rows(*st.layers[l], lpt[l], around[k], tx0, ty0, 0, b0, T, b0 + BAND, into[k]->layers[l]);
          }
        }
      }
    });
  }
  prepare(keys);
  const float line_rgb[3] = {in.main.r, in.main.g, in.main.b};
  /* The stroke's alpha (0-1) at pixel `i` of a tile's coats (layer pixel x, y), and its colour there in `*r_rgb` when
   * asked (good until this thread calls it again: its callers read it at once). In this order, and why:
   *   1. each coat's coverage as its stamps built it (the stamps' amounts with any grain printed through each stamp);
   *   2. a brush layer's own grain printed once through its coat: the layer's grain is its own, as its tip is; with
   *      brush layers the base's too, through the base's coat alone (at the line's opacity, as step 5 prints it, so
   *      the base draws as it would without them where they lay nothing), never through the layers above it;
   *   3. the brush layers combined onto the base, bottom first (brush_dual_combine; a layer's Opacity how far the
   *      combination goes, 0 leaving the layers below as they were, 1 all of it, as a layer's opacity mixes it over
   *      what is under it), their colours by their Affects, each mixed in by as much as the layer lays there times
   *      its Opacity (dual_color): the brush's shape is made first, as a mask over its base;
   *   4. the line's opacity, once over the whole shape, so a brush layer covering it fully leaves the line as it would
   *      be alone and nothing a layer adds takes the line past its opacity;
   *   5. without brush layers, the brush's own grain printed once through all of it (Apply Per Whole Stroke: "the
   *      whole line once"), paper
   *      under the finished line, the line's opacity already in (as the brush shader prints a line's grain once
   *      through the line drawn so far, GrainThrough and the u_grain_line pass, so the GPU's lines agree);
   *   6. Stay Inside Line Art's area.
   * The water edge (water_edge_apply, the callers') then works on this alpha, and the blend mode lays the result on
   * what is under it last (brush_put_down), as a finished stroke is. With a water edge, step 5's paper is left out
   * (`paper` false) and printed after the edge (paper_through): the edge pools and rims the line's shape, never the
   * paper's pale flecks, as in the reference, whose Flat watercolor brush keeps its paper as crisp as with no edge
   * (ours pooled every fleck, lifting the line's ink from 0.49 to 0.56 and flattening its grain). */
  const bool base_grain_own = n_layers > 0 && pt.grain.grain && !pt.grain_each;
  const bool line_paper = pt.grain.grain && !pt.grain_each && !base_grain_own;
  /* Step 5 alone, on an alpha worked out without it. */
  const auto paper_through = [&](float a, int64_t x, int64_t y) {
    if (!(a > 0.0f) || !line_paper) {
      return a;
    }
    return std::clamp(grain_mode(pt.grain, a, grain_t(pt.grain, x, y), std::clamp(settings.grain_depth, 0.0f, 1.0f),
                                 1.0f),
                      0.0f, 1.0f);
  };
  const auto stroke_at = [&](const Buffer &buf, const Buffer *const *lbufs, size_t i, int64_t x, int64_t y,
                             const float **r_rgb, float *r_cover = nullptr, bool paper = true) {
    thread_local float mixed[3];
    float m = float(buf.a[i]) / float(FULL);
    if (base_grain_own && m > 0.0f && opacity > 0.0f) {
      m = std::min(1.0f, grain_mode(pt.grain, m * opacity, grain_t(pt.grain, x, y),
                                    std::clamp(settings.grain_depth, 0.0f, 1.0f), 1.0f) /
                             opacity);
    }
    const float *rgb = buf.a[i] > 0 ? &buf.rgb[i * 3] : line_rgb;
    for (size_t l = 0; l < n_layers; l++) {
      const Buffer *lb = lbufs ? lbufs[l] : nullptr;
      const BrushSettings &ls = *in.layers[l].settings;
      float d = lb ? float(lb->a[i]) / float(FULL) : 0.0f;
      if (d > 0.0f && lpt[l].grain.grain && !lpt[l].grain_each) {
        d = grain_mode(lpt[l].grain, d, grain_t(lpt[l].grain, x, y), std::clamp(ls.grain_depth, 0.0f, 1.0f), 1.0f);
      }
      const int mode = std::clamp(ls.dual_mode, 0, BRUSH_DUAL_MODE_COUNT - 1);
      const float strength = std::clamp(ls.layer_opacity, 0.0f, 1.0f);
      const int affects = std::clamp(ls.layer_affects, 0, BRUSH_LAYER_AFFECTS_COUNT - 1);
      if (affects != int(BrushLayerAffects::Shape) && d > 0.0f && lb && lb->a[i] > 0) {
        const float share = d * strength;
        const float *own = &lb->rgb[i * 3];
        for (int c = 0; c < 3; c++) {
          mixed[c] = rgb[c] + (dual_color(mode, rgb[c], own[c]) - rgb[c]) * share;
        }
        rgb = mixed;
      }
      if (affects != int(BrushLayerAffects::Colour)) {
        m += (brush_dual_combine(mode, m, d) - m) * strength;
      }
    }
    float a = std::clamp(m, 0.0f, 1.0f) * opacity;
    if (paper && a > 0.0f && line_paper) {
      a = grain_mode(pt.grain, a, grain_t(pt.grain, x, y), std::clamp(settings.grain_depth, 0.0f, 1.0f), 1.0f);
    }
    float area = 1.0f;
    if (in.area) {
      area = in.area->at(x, y);
      a *= area;
    }
    if (r_rgb) {
      *r_rgb = rgb;
    }
    a = std::clamp(a, 0.0f, 1.0f);
    if (r_cover) {
      /* How much of the layer it takes the place of (Buffer::k), at the line's opacity, at least what it lays. */
      *r_cover = std::max(a, std::clamp(float(buf.k[i]) / float(FULL) * opacity * area, 0.0f, 1.0f));
    }
    return a;
  };
  OANIM_PROFILE("raster_traced_tiles");
  /* The part of tile `k` the change reaches (empty: x1 <= x0 or y1 <= y0). */
  const auto part_of = [&](size_t k, int64_t &tx0, int64_t &ty0, int &x0, int &y0, int &x1, int &y1) {
    tx0 = int64_t(raster_tile_x(keys[k])) * T;
    ty0 = int64_t(raster_tile_y(keys[k])) * T;
    x0 = int(std::max(rx0, tx0) - tx0);
    y0 = int(std::max(ry0, ty0) - ty0);
    x1 = int(std::min(rx1, tx0 + T) - tx0);
    y1 = int(std::min(ry1, ty0 + T) - ty0);
  };
  /* Without a water edge, a chunk of tiles' coats are built first, a band of rows of a tile at a time (the few tiles a
   * line's new end reaches keep every thread busy), then each tile is put down; as many tiles a chunk as there are
   * threads, twice, so that many buffers are held. */
  const size_t chunk = edge.on ? std::max<size_t>(keys.size(), 1) : size_t(std::max(parallel_threads(), 1)) * 2;
  std::vector<Coats> held;
  for (size_t c0 = 0; c0 < keys.size(); c0 += chunk) {
    const size_t c1 = std::min(keys.size(), c0 + chunk);
    if (!edge.on) {
      held.resize(c1 - c0);
      for (Coats &c : held) {
        buffer_sized(c.line);
        c.layers.resize(n_layers);
        for (size_t l = 0; l < n_layers; l++) {
          if (has_layer[l]) {
            buffer_sized(c.layers[l]);
          }
        }
      }
      parallel_for((c1 - c0) * BANDS, 1, [&](size_t begin, size_t end) {
        for (size_t t = begin; t < end; t++) {
          const size_t k = c0 + t / BANDS;
          const int b0 = int(t % BANDS) * BAND;
          int64_t tx0, ty0;
          int x0, y0, x1, y1;
          part_of(k, tx0, ty0, x0, y0, x1, y1);
          const int r0 = std::max(y0, b0), r1 = std::min(y1, b0 + BAND);
          if (x1 <= x0 || r1 <= r0) {
            continue;
          }
          Coats &c = held[k - c0];
          coat_rows(st.line, pt, keys[k], tx0, ty0, x0, r0, x1, r1, c.line);
          for (size_t l = 0; l < n_layers; l++) {
            if (has_layer[l]) {
              coat_rows(*st.layers[l], lpt[l], keys[k], tx0, ty0, x0, r0, x1, r1, c.layers[l]);
            }
          }
        }
      });
    }
    parallel_for(c1 - c0, 1, [&](size_t begin, size_t end) {
      std::vector<const Buffer *> lbufs(n_layers, nullptr);
      std::vector<const Buffer *> around_bufs(n_layers, nullptr);
      std::vector<float> edges;
      for (size_t kk = begin; kk < end; kk++) {
        const size_t k = c0 + kk;
        int64_t tx0, ty0;
        int x0, y0, x1, y1;
        part_of(k, tx0, ty0, x0, y0, x1, y1);
        if (x1 <= x0 || y1 <= y0) {
          continue;
        }
        const Coats &c = edge.on ? *built.at(keys[k]) : held[kk];
        const Buffer *buf = &c.line;
        for (size_t l = 0; l < n_layers; l++) {
          lbufs[l] = has_layer[l] ? &c.layers[l] : nullptr;
        }
        const Buffer *const *layer_bufs = any_layer ? lbufs.data() : nullptr;
        const int ew = x1 - x0;
        if (edge.on) {
          water_edge_tile(edge, tx0 + x0, ty0 + y0, ew, y1 - y0,
                          [&](int64_t x, int64_t y, const float **r_rgb) {
                            const int64_t key = raster_tile_key(tile_of(x), tile_of(y));
                            const auto it = built.find(key);
                            if (it == built.end()) {
                              return 0.0f;
                            }
                            const size_t i = size_t(y - int64_t(tile_of(y)) * T) * T + size_t(x - int64_t(tile_of(x)) * T);
                            for (size_t l = 0; l < n_layers; l++) {
                              around_bufs[l] = has_layer[l] ? &it->second->layers[l] : nullptr;
                            }
                            return stroke_at(it->second->line, any_layer ? around_bufs.data() : nullptr, i, x, y,
                                             r_rgb, nullptr, false);
                          },
                          edges);
        }
        emit(k, keys[k], tx0, ty0, x0, y0, x1, y1,
             [&](int x, int y, float &a, const float *&rgb, float edged[3], float *cover = nullptr) {
               a = stroke_at(*buf, layer_bufs, size_t(y) * T + size_t(x), tx0 + x, ty0 + y, &rgb, cover, !edge.on);
               if (edge.on) {
                 water_edge_apply(edge, &edges[(size_t(y - y0) * size_t(ew) + size_t(x - x0)) * 4], a, rgb, edged);
                 a = paper_through(a, tx0 + x, ty0 + y);
               }
               if (cover) {
                 *cover = std::max(*cover, a);
               }
             });
      }
    });
  }
  return true;
}

/* A stroke's stamps (in `in`) painted into a raster layer, put down over it as it was before the stroke by the line's
 * blend mode (Erase with `erase`). False when nothing changed. */
static bool raster_stamps_paint(RasterStroke &stroke, TracedPaintIn &in, bool erase, Layer &layer)
{
  const BrushSettings &settings = in.settings;
  TracedState &st = *stroke.traced;
  const BrushBlend mode = erase ? BrushBlend::Erase :
                                  BrushBlend(std::clamp(brush_raster_blend(settings), 0, BRUSH_BLEND_COUNT - 1));
  const float opacity = std::clamp(in.main.a, 0.0f, 1.0f);
  std::vector<int64_t> keys;
  std::vector<RasterTilePtr> made;
  std::vector<char> keep;
  std::vector<int64_t> pixels;
  stroke.last_pixels = 0;
  /* Each tile the change reaches: the stroke put down over the layer as it was before it, by its blend mode. */
  const bool painted = traced_paint(
      st, in, stroke.sample ? *stroke.sample : stroke.before,
      [&](const std::vector<int64_t> &k) {
        keys = k;
        made.assign(keys.size(), nullptr);
        keep.assign(keys.size(), 1);
        pixels.assign(keys.size(), 0);
      },
      [&](size_t k, int64_t key, int64_t tx0, int64_t ty0, int x0, int y0, int x1, int y1, const auto &stroke_px) {
        const auto before = stroke.before.tiles.find(key);
        const RasterTile *base = before != stroke.before.tiles.end() ? before->second.get() : nullptr;
        if (mode == BrushBlend::Erase && !base) {
          return;
        }
        const auto now = layer.raster.tiles.find(key);
        std::vector<uint16_t> halves(size_t(T) * T * 4, 0);
        if (now != layer.raster.tiles.end()) {
          std::memcpy(halves.data(), now->second->rgba.data(), halves.size() * sizeof(uint16_t));
        }
        bool differs = false;
        const RasterClip *clip = stroke.clip.get();
        const float selected = clip ? clip->over(tx0, ty0, T) : 1.0f;
        for (int y = y0; y < y1; y++) {
          for (int x = x0; x < x1; x++) {
            const size_t i = size_t(y) * T + size_t(x), o = i * 4;
            float px[4];
            for (int c = 0; c < 4; c++) {
              px[c] = base ? raster_float(base->rgba[o + size_t(c)]) : 0.0f;
            }
            float a = 0.0f, edged[3], cover = 0.0f;
            const float *rgb = nullptr;
            stroke_px(x, y, a, rgb, edged, &cover);
            if (mode == BrushBlend::Normal && cover > a && rgb) {
              /* A mixing stroke that took the place of more of the layer than it laid paint (Buffer::k): its paint over
               * what is left of the layer, premultiplied. */
              for (int c = 0; c < 3; c++) {
                px[c] = rgb[c] * a + px[c] * (1.0f - cover);
              }
              px[3] = a + px[3] * (1.0f - cover);
            }
            else if (a > 0.0f) {
              brush_put_down(mode, opacity > 0.0f ? a / opacity : 0.0f, opacity, rgb, px);
              if (clip) {
                /* As much of it as the pixel is selected. */
                const float share = selected >= 0.0f ? selected : clip->at(tx0 + x, ty0 + y);
                for (int c = 0; c < 4; c++) {
                  const float was = base ? raster_float(base->rgba[o + size_t(c)]) : 0.0f;
                  px[c] = was + (px[c] - was) * share;
                }
              }
            }
            for (int c = 0; c < 4; c++) {
              const uint16_t value = raster_half(px[c]);
              differs = differs || value != halves[o + size_t(c)];
              halves[o + size_t(c)] = value;
            }
          }
        }
        pixels[k] = int64_t(x1 - x0) * (y1 - y0);
        if (differs) {
          keep[k] = 0;
          made[k] = raster_tile_from_halves(std::move(halves));
        }
      });
  g_last_mixes = st.line.mixing ? st.line.mixes : std::vector<TracedMix>();
  if (!painted) {
    return false;
  }
  bool any_change = false;
  for (size_t k = 0; k < keys.size(); k++) {
    stroke.last_pixels += pixels[k];
    if (keep[k]) {
      continue;
    }
    const auto it = layer.raster.tiles.find(keys[k]);
    if (made[k]) {
      layer.raster.tiles[keys[k]] = std::move(made[k]);
      any_change = true;
    }
    else if (it != layer.raster.tiles.end()) {
      layer.raster.tiles.erase(it);
      any_change = true;
    }
  }
  return any_change;
}

bool raster_stroke_paint_traced(RasterStroke &stroke, const std::vector<InkSample> &samples,
                                const BrushSettings &settings, const TracedLook &look, bool lifted, Layer &layer)
{
  OANIM_PROFILE("raster_stroke_paint_traced");
  if (!stroke.active) {
    return false;
  }
  const Brush *brush = brush_find(settings.name);
  if (!brush) {
    return false;
  }
  const std::vector<BrushImage> &images = brush_tip_images(*brush, settings);
  if (images.empty()) {
    return false;
  }
  if (!stroke.traced) {
    stroke.traced = std::make_shared<TracedState>();
  }
  const float ps = std::max(stroke.before.pixel_size, 1e-9f);

  std::vector<Place> places = traced_places(samples, settings, look, ps, lifted);
  if (places.empty()) {
    return false;
  }
  const std::vector<Piece> pieces = traced_path(places, settings, look, lifted);
  /* Stay Inside Line Art: the area around the stroke's first pixel, found once. */
  if (stroke.line_art && !stroke.line_art_started) {
    stroke.line_art_started = true;
    stroke.line_art_area = line_art_area(*stroke.line_art, int64_t(std::floor(places[0].pos.x)),
                                         int64_t(std::floor(places[0].pos.y)));
  }

  Maker m{settings};
  maker_fill(m, images, look.half_width / ps, look.main, look.sub);
  m.erase = stroke.erase || settings.blend == int(BrushBlend::Erase);
  /* Erasing takes nothing up. */
  m.mix = brush_wet_mode(settings) != 0 && !m.erase;
  const uint32_t seed = brush_seed(layer.id, stroke.before.strokes);
  std::vector<TracedStamp> stamps;
  {
    OANIM_PROFILE("raster_traced_stamps");
    traced_stamps_on(pieces, places[0], m, ps, seed, stamps, nullptr);
  }
  g_last_stamps = stamps;
  g_last_seed = seed;

  TracedPaintIn in{settings, *brush, images};
  in.layers = traced_layers_of(settings);
  for (TracedLayer &l : in.layers) {
    layer_stamps_on(pieces, places[0], settings, l, look.half_width / ps, look.main, look.sub, ps, seed,
                    l.stamps, nullptr);
  }
  g_last_dual_stamps = in.layers.empty() ? std::vector<TracedStamp>() : in.layers[0].stamps;
  in.stamps = std::move(stamps);
  in.r0 = m.r0;
  in.ps = ps;
  in.main = look.main;
  in.mix = m.mix;
  in.lifted = lifted;
  in.area = settings.stay_inside_line_art ? stroke.line_art_area.get() : nullptr;
  return raster_stamps_paint(stroke, in, m.erase, layer);
}

/* --- Traced lines on vector layers -------------------------------------------------------------------------------- */

std::vector<TracedKnot> traced_line_knots(const std::vector<InkSample> &samples, const BrushSettings &settings,
                                          const TracedLook &look, float ps, bool lifted)
{
  std::vector<TracedKnot> out;
  ps = std::max(ps, 1e-9f);
  const std::vector<Place> places = traced_places(samples, settings, look, ps, lifted);
  if (places.empty()) {
    return out;
  }
  const auto knot = [&](const Place &p) {
    TracedKnot k;
    k.pos = p.pos * ps;
    k.pressure = p.pressure;
    k.tilt = p.tilt;
    k.azimuth = p.azimuth;
    k.speed = p.speed;
    return k;
  };
  std::vector<Piece> pieces = traced_path(places, settings, look, lifted);
  /* The lift where the pen already was ends the path with a piece of no length, there for the end ramp: the line
   * needs no second point on its last. */
  while (pieces.size() > 1 && distance(pieces.back().a.pos, pieces.back().b.pos) < 1e-6f) {
    pieces.pop_back();
  }
  if (pieces.empty()) {
    /* A pen that went down and up in one place: a dot where it went down, as a line of no length (a curve keeps at
     * least two points), both ends on the tap. */
    out.push_back(knot(places[0]));
    out.push_back(out.back());
    return out;
  }
  out.push_back(knot(pieces[0].a));
  for (const Piece &p : pieces) {
    out.back().handle_out = (p.c1 - p.a.pos) * ps;
    out.push_back(knot(p.b));
    out.back().handle_in = (p.c2 - p.b.pos) * ps;
  }
  /* Where the handles on either side don't run on in one line, the path turned there (a corner). A handle of no
   * length (a piece leaving a corner is its own control there) points the way its piece goes: to its far handle. */
  for (size_t i = 1; i + 1 < out.size(); i++) {
    float2 a = out[i].handle_in, b = out[i].handle_out;
    if (length(a) <= 1e-12f) {
      a = out[i - 1].pos + out[i - 1].handle_out - out[i].pos;
    }
    if (length(b) <= 1e-12f) {
      b = out[i + 1].pos + out[i + 1].handle_in - out[i].pos;
    }
    const float la = length(a), lb = length(b);
    out[i].corner = la > 1e-12f && lb > 1e-12f && dot(a / la, b / lb) > -0.99999f;
  }
  return out;
}

uint32_t traced_line_seed(const Shape &shape, uint64_t layer_id, int shape_index)
{
  return shape.seed != 0 ? uint32_t(shape.seed) ^ uint32_t(shape.seed >> 32) : brush_seed(layer_id, shape_index);
}

/* A line's segments as the path's pieces (pixels of `ps`), with what the pen did at their points, whether each shows
 * and its points' widths along it. False when its edges don't join up. */
struct LinePieces {
  std::vector<Piece> pieces;
  std::vector<char> visible;
  bool closed = false;
};
static bool line_pieces(const VectorDrawing &drawing, const Shape &shape, float ps, LinePieces &r)
{
  std::vector<OrientedEdge> chain;
  bool closed = false;
  if (!shape_chain(drawing, shape, chain, &closed) || chain.empty()) {
    return false;
  }
  r.closed = closed;
  const float k = 1.0f / ps;
  const auto place = [&](float2 pos, const MeshPoint &p) {
    Place out;
    out.pos = pos * k;
    out.pressure = std::clamp(p.pressure, 0.0f, 1.0f);
    out.tilt = std::clamp(p.tilt, 0.0f, 1.0f);
    out.azimuth = p.azimuth;
    out.speed = std::clamp(p.speed, 0.0f, 1.0f);
    out.size_scale = p.size_scale;
    out.flow_scale = p.flow_scale;
    out.size_fixed = p.size_fixed;
    out.flow_fixed = p.flow_fixed;
    out.opacity = std::clamp(p.opacity, 0.0f, 1.0f);
    return out;
  };
  for (const OrientedEdge &o : chain) {
    const Curve &curve = drawing.curves[size_t(o.edge.curve)];
    float2 ctrl[4];
    curve_segment_bezier(drawing, curve, o.edge.segment, ctrl);
    int from = 0, to = 0;
    curve_segment_points(curve, o.edge.segment, &from, &to);
    if (o.reversed) {
      std::swap(ctrl[0], ctrl[3]);
      std::swap(ctrl[1], ctrl[2]);
      std::swap(from, to);
    }
    const MeshPoint &a = drawing.points[size_t(from)], &b = drawing.points[size_t(to)];
    const SegmentWidths widths = curve_segment_widths(drawing, curve, o.edge.segment);
    r.pieces.push_back({place(ctrl[0], a), place(ctrl[3], b), ctrl[1] * k, ctrl[2] * k, true,
                        o.reversed ? widths.reversed() : widths});
    r.visible.push_back(curve.points[size_t(o.edge.segment)].edge_hidden ? 0 : 1);
  }
  /* The line's points in order (each piece's start, then the last's end), settled as one line, and given back to both
   * pieces each joins. */
  if (!r.pieces.empty()) {
    std::vector<Place> points;
    points.reserve(r.pieces.size() + 1);
    for (const Piece &piece : r.pieces) {
      points.push_back(piece.a);
    }
    if (!closed) {
      points.push_back(r.pieces.back().b);
    }
    std::vector<Place *> each(points.size());
    for (size_t i = 0; i < points.size(); i++) {
      each[i] = &points[i];
    }
    places_lean_settle(each.data(), each.size(), !closed);
    for (size_t i = 0; i < r.pieces.size(); i++) {
      const Place &from = points[i], &to = points[(i + 1) % points.size()];
      r.pieces[i].a.leans = from.leans;
      r.pieces[i].a.azimuth = from.azimuth;
      r.pieces[i].b.leans = to.leans;
      r.pieces[i].b.azimuth = to.azimuth;
    }
  }
  if (!closed) {
    piece_pen_ends_mark(r.pieces, true);
  }
  return true;
}

/* The stamps laid on lines that haven't changed, kept: a drawing redrawn stamps only what moved on its setup frame. */
struct LaidLine {
  std::vector<float> key;
  uint32_t seed = 0;
  BrushSettings settings;
  std::vector<TracedStamp> stamps;
  std::vector<StampAt> at;
};
static std::mutex g_laid_mutex;
static std::unordered_map<uint64_t, LaidLine> g_laid;
static TracedLineCounts g_line_counts;

TracedLineCounts traced_line_counts()
{
  std::lock_guard<std::mutex> lock(g_laid_mutex);
  return g_line_counts;
}

static uint64_t key_hash(const std::vector<float> &key)
{
  uint64_t h = 1469598103934665603ULL;
  const unsigned char *bytes = reinterpret_cast<const unsigned char *>(key.data());
  for (size_t i = 0; i < key.size() * sizeof(float); i++) {
    h = (h ^ bytes[i]) * 1099511628211ULL;
  }
  return h;
}

/* A Traced line's stamps as laid (pixels) and where each was laid, with the line's pieces as shown and as on its setup
 * frame (`carried`: laid on those and carried onto the shown ones): kept from the last redraw when nothing they are
 * made from changed. False when its edges don't join up. */
struct LineLaid {
  LinePieces now, setup;
  bool carried = false;
  /* Where Along the Stroke laid it from (BrushAnimFrom). */
  int from = 0;
  float half = 0.0f;
  std::vector<TracedStamp> stamps;
  std::vector<StampAt> at;
  /* Fade In's and Draw Into Gaps': what made its stamps, to make the ones they add (stamp_remade,
   * stamp_remade_place), and the pixel they were laid in. */
  std::shared_ptr<const Maker> maker;
  float ps = 1.0f;
  const LinePieces &laid_on() const
  {
    return carried ? setup : now;
  }
};
uint64_t traced_line_dabs_key(const VectorDrawing &shown, const Shape &shown_shape, const VectorDrawing *rest,
                              const Shape *rest_shape, Color main, Color sub, float ps, uint32_t seed, bool open_end)
{
  ps = std::max(ps, 1e-9f);
  LinePieces now, setup;
  if (!line_pieces(shown, shown_shape, ps, now)) {
    return 0;
  }
  const bool carried = rest && rest_shape && line_pieces(*rest, *rest_shape, ps, setup) &&
                       setup.pieces.size() == now.pieces.size();
  std::vector<float> key;
  key.reserve(now.pieces.size() * 29 * (carried ? 2 : 1) + 20);
  for (const LinePieces *l : {&now, carried ? &setup : nullptr}) {
    if (!l) {
      continue;
    }
    for (size_t k = 0; k < l->pieces.size(); k++) {
      const Piece &p = l->pieces[k];
      for (const Place *q : {&p.a, &p.b}) {
        key.insert(key.end(), {q->pos.x, q->pos.y, q->pressure, q->tilt, q->azimuth, q->speed, q->size_scale,
                               q->flow_scale, float(q->size_fixed) + 2.0f * float(q->flow_fixed), q->opacity});
      }
      key.insert(key.end(), {p.c1.x, p.c1.y, p.c2.x, p.c2.y, float(l->visible[k]), p.widths.r0, p.widths.r1,
                             p.widths.m0, p.widths.m1});
    }
  }
  key.insert(key.end(), {ps, shown_shape.style.line_width, main.r, main.g, main.b, main.a, sub.r, sub.g, sub.b, sub.a,
                         open_end ? 1.0f : 0.0f, carried ? 1.0f : 0.0f, float(now.pieces.size()),
                         traced_paper_pixel(), traced_paper_frame()});
  return key_hash(key) ^ (uint64_t(seed) * 0x9e3779b97f4a7c15ULL);
}

/* A key's floats for each piece, and after the pieces. */
static constexpr size_t KEY_PIECE = 28, KEY_TAIL = 11;

/* A line laid last time: what from, its stamps and where each was laid, and where laying may start again. */
struct MemoLine {
  bool valid = false;
  uint64_t used = 0;
  std::vector<float> key;
  uint32_t seed = 0;
  BrushSettings settings;
  std::vector<TracedStamp> stamps;
  std::vector<StampAt> at;
  StampsResume resume;
};
/* A few, as one frame may lay the line more than once (at each pixel size it is seen at, say). */
struct TracedLineMemo {
  std::mutex mutex;
  MemoLine lines[4];
  uint64_t tick = 0;
};

std::shared_ptr<TracedLineMemo> traced_line_memo_new()
{
  return std::make_shared<TracedLineMemo>();
}

static bool line_laid_stamps(const VectorDrawing &shown, const Shape &shown_shape, const VectorDrawing *rest,
                             const Shape *rest_shape, const BrushSettings &settings,
                             const std::vector<BrushImage> &images, Color main, Color sub, float ps, uint32_t seed,
                             bool open_end, LineLaid &r, TracedLineMemo *memo, int boil)
{
  /* A Stretched tip's pattern slid along by Boil's step. */
  const float shift = ribbon_boil_shift(settings, boil, seed);
  if (!line_pieces(shown, shown_shape, ps, r.now)) {
    return false;
  }
  /* Along the Stroke lays the stamps on the line as shown; the other ways carry those laid on its setup line. */
  const bool along = brush_anim_stamps(settings) == BrushAnimStamps::Along;
  r.carried = !along && rest && rest_shape && line_pieces(*rest, *rest_shape, ps, r.setup) &&
              r.setup.pieces.size() == r.now.pieces.size();
  const LinePieces &laid_on = r.laid_on();
  const float half = r.half = shown_shape.style.line_width * 0.5f;
  /* Laid from the line's End or Middle (an open one, laid whole: a line being drawn grows from its start). */
  const int from = r.from = along && !r.now.closed && !memo ? settings.anim_from : int(BrushAnimFrom::Start);

  std::vector<float> key;
  key.reserve(laid_on.pieces.size() * KEY_PIECE + KEY_TAIL);
  for (const Piece &p : laid_on.pieces) {
    for (const Place *q : {&p.a, &p.b}) {
      key.insert(key.end(), {q->pos.x, q->pos.y, q->pressure, q->tilt, q->azimuth, q->speed, q->size_scale,
                             q->flow_scale, float(q->size_fixed) + 2.0f * float(q->flow_fixed), q->opacity});
    }
    key.insert(key.end(), {p.c1.x, p.c1.y, p.c2.x, p.c2.y, p.widths.r0, p.widths.r1, p.widths.m0, p.widths.m1});
  }
  key.insert(key.end(), {ps, half, main.r, main.g, main.b, sub.r, sub.g, sub.b, sub.a, open_end ? 1.0f : 0.0f, shift});
  if (memo && key.size() == laid_on.pieces.size() * KEY_PIECE + KEY_TAIL) {
    /* A line being drawn: laid on from the first piece that isn't as it was, everything else the same (the pieces laid
     * on, the setup line's when carried: carrying them onto the line shown comes after). */
    std::lock_guard<std::mutex> lock(memo->mutex);
    /* The kept line that starts the most pieces the same (else the one used longest ago). */
    MemoLine *line = nullptr;
    size_t same = 0;
    for (MemoLine &l : memo->lines) {
      size_t n = 0;
      if (l.valid && l.seed == seed && l.settings == settings && l.key.size() >= KEY_TAIL &&
          std::equal(key.end() - KEY_TAIL, key.end(), l.key.end() - KEY_TAIL))
      {
        const size_t was = (l.key.size() - KEY_TAIL) / KEY_PIECE, now = laid_on.pieces.size();
        while (n < was && n < now &&
               std::equal(key.begin() + n * KEY_PIECE, key.begin() + (n + 1) * KEY_PIECE, l.key.begin() + n * KEY_PIECE))
        {
          n++;
        }
      }
      if (!line || n > same || (n == same && same == 0 && l.used < line->used)) {
        line = &l;
        same = n;
      }
    }
    line->used = ++memo->tick;
    Maker m{settings};
    maker_fill(m, images, half / ps, main, sub);
    m.erase = settings.blend == int(BrushBlend::Erase);
    m.ribbon_phase = shift;
    line->resume.from = int(same);
    r.stamps = std::move(line->stamps);
    r.at = std::move(line->at);
    traced_stamps_on(laid_on.pieces, laid_on.pieces.empty() ? Place() : laid_on.pieces[0].a, m, ps, seed,
                     r.stamps, &r.at, &line->resume);
    line->valid = true;
    line->key = std::move(key);
    line->seed = seed;
    line->settings = settings;
    line->stamps = r.stamps;
    line->at = r.at;
    std::lock_guard<std::mutex> counts(g_laid_mutex);
    g_line_counts.laid++;
    g_line_counts.resumed += line->resume.from > 0 ? 1 : 0;
    g_line_counts.pieces += int64_t(laid_on.pieces.size()) - std::max(line->resume.from, 0);
    return true;
  }
  const uint64_t hash = key_hash(key) ^ (uint64_t(seed) * 0x9e3779b97f4a7c15ULL);
  {
    std::lock_guard<std::mutex> lock(g_laid_mutex);
    const auto it = g_laid.find(hash);
    if (it != g_laid.end() && it->second.seed == seed && it->second.key == key && it->second.settings == settings) {
      r.stamps = it->second.stamps;
      r.at = it->second.at;
      g_line_counts.kept++;
      return true;
    }
  }
  Maker m{settings};
  maker_fill(m, images, half / ps, main, sub);
  m.erase = settings.blend == int(BrushBlend::Erase);
  m.ribbon_phase = shift;
  stamps_laid_from(laid_on.pieces, laid_on.pieces.empty() ? Place() : laid_on.pieces[0].a, m, ps, seed, from,
                   r.stamps, &r.at);
  std::lock_guard<std::mutex> lock(g_laid_mutex);
  if (g_laid.size() > 4096) {
    g_laid.clear();
  }
  g_laid[hash] = {std::move(key), seed, settings, r.stamps, r.at};
  g_line_counts.laid++;
  g_line_counts.pieces += int64_t(laid_on.pieces.size());
  return true;
}

/* A line's stamps laid (line_laid_stamps), and for a line Fade In or Draw Into Gaps carries, what made them: the
 * stamps they add are made again from the brush (stamp_remade), each with its own look. */
static bool line_laid(const VectorDrawing &shown, const Shape &shown_shape, const VectorDrawing *rest,
                      const Shape *rest_shape, const BrushSettings &settings, const std::vector<BrushImage> &images,
                      Color main, Color sub, float ps, uint32_t seed, bool open_end, LineLaid &r,
                      TracedLineMemo *memo = nullptr, int boil = -1)
{
  if (!line_laid_stamps(shown, shown_shape, rest, rest_shape, settings, images, main, sub, ps, seed, open_end, r,
                        memo, boil))
  {
    return false;
  }
  const BrushAnimStamps method = brush_anim_stamps(settings);
  if (r.carried && !settings.ribbon &&
      (method == BrushAnimStamps::FadeIn || method == BrushAnimStamps::DrawIntoGaps))
  {
    auto m = std::make_shared<Maker>(Maker{settings});
    maker_fill(*m, images, r.half / ps, main, sub);
    m->erase = settings.blend == int(BrushBlend::Erase);
    TracedStream rnd{seed};
    maker_line_start(*m, r.setup.pieces.empty() ? Place() : r.setup.pieces[0].a, rnd);
    r.maker = std::move(m);
    r.ps = ps;
  }
  return true;
}

/* A stamp like the one laid at `w` (`laid`, as laid), made again from the brush with the random numbers `key` starts:
 * its own turn, picture, flips, size, thickness, opacity, flow, colour and grain depth as the brush draws them, each
 * moved from `laid` by as much as the new numbers move a stamp made there (so what was done to `laid` after it was
 * made, as Flow by Spacing, is kept). An ordered tip keeps its picture (it goes by the stamp's number). */
static TracedStamp stamp_remade(const Maker &m, const StampAt &w, const TracedStamp &laid, uint32_t key)
{
  float spaced = 0.0f;
  StampOptions opt;
  opt.r_spacing = &spaced;
  TracedStream was{w.rnd}, other{key};
  const TracedStamp a = make_stamp(m, w.in, w.place, w.place.pos, w.made_dir, w.n, m.r0, true, was, nullptr, nullptr,
                                   nullptr, opt);
  const TracedStamp b = make_stamp(m, w.in, w.place, w.place.pos, w.made_dir, w.n, m.r0, true, other, nullptr, nullptr,
                                   nullptr, opt);
  const auto moved = [](float have, float from, float to) { return from > 0.0f ? have * (to / from) : to; };
  TracedStamp s = laid;
  s.angle = laid.angle + (b.angle - a.angle);
  s.image = b.image;
  s.flips = b.flips;
  s.rx = moved(laid.rx, a.rx, b.rx);
  s.ry = moved(laid.ry, a.ry, b.ry);
  s.cap = std::clamp(moved(laid.cap, a.cap, b.cap), 0.0f, 1.0f);
  s.amount = std::clamp(moved(laid.amount, a.amount, b.amount), 0.0f, 1.0f);
  s.r = b.r;
  s.g = b.g;
  s.b = b.b;
  s.depth = b.depth;
  s.paint = b.paint;
  s.density = b.density;
  s.blur = moved(laid.blur, a.blur, b.blur);
  return s;
}

/* A scattered place like the one laid at `w` (its first stamp `laid`, as laid; `ps` the line's pixel), laid again whole
 * from the brush with the random numbers `key` starts (scattered_place): as many stamps as the brush gives, each where
 * it puts it (its offset from the place into `offs`) with its own look, onto `out`. Flow by Spacing, done to the
 * stamps after they were made, done to these too. False with none. */
static bool stamp_remade_place(const Maker &m, const StampAt &w, const TracedStamp &laid, float ps, uint32_t key,
                               std::vector<TracedStamp> &out, std::vector<float2> &offs)
{
  float thick = 1.0f;
  float flow = 1.0f;
  if (m.b.flow_by_spacing) {
    std::vector<TracedStamp> was_made;
    std::vector<float2> was_offs;
    TracedStream was{w.rnd};
    scattered_place(m, w.in, w.place, w.made_dir, w.n, ps, was, was_made, was_offs, thick);
    if (!was_made.empty() && was_made[0].amount > 0.0f) {
      flow = laid.amount / was_made[0].amount;
    }
  }
  const size_t first = out.size();
  TracedStream other{key};
  scattered_place(m, w.in, w.place, w.made_dir, w.n, ps, other, out, offs, thick);
  for (size_t i = first; i < out.size(); i++) {
    out[i].amount = std::clamp(out[i].amount * flow, 0.0f, 1.0f);
  }
  offs.resize(out.size() - first);
  return out.size() > first;
}

/* The place `share` of the way along piece `p` by distance, the piece walked in `steps` chords: which chord and how far
 * along it. A stamp laid that share of the way along its segment goes there on a segment walked in more chords than it
 * was laid on, so one that only changes how its handles stand along it (a straight edge stays straight) keeps its
 * stamps evenly spread. */
static void chord_at_share(const Piece &p, int steps, float share, int &step, float &f)
{
  float total = 0.0f;
  float2 at = p.a.pos;
  for (int i = 1; i <= steps; i++) {
    const float2 next = piece_at(p, float(i) / float(steps));
    total += distance(at, next);
    at = next;
  }
  const float want = std::clamp(share, 0.0f, 1.0f) * total;
  float done = 0.0f;
  at = p.a.pos;
  for (int i = 1; i <= steps; i++) {
    const float2 next = piece_at(p, float(i) / float(steps));
    const float len = distance(at, next);
    if (done + len >= want || i == steps) {
      step = i;
      f = len > 0.0f ? std::clamp((want - done) / len, 0.0f, 1.0f) : 0.0f;
      return;
    }
    done += len;
    at = next;
  }
}

/* The way piece `p` runs at `t` (its curve's own direction, not a chord's): what a stamp turns by, the way the line shown
 * runs where it goes against the way the setup line ran where it was laid, so its turn changes smoothly as the line
 * bends and doesn't jump when the line is walked in a chord more. */
static float piece_way(const Piece &p, float t)
{
  t = std::clamp(t, 0.0f, 1.0f);
  const float u = 1.0f - t;
  float2 d = (p.c1 - p.a.pos) * (3.0f * u * u) + (p.c2 - p.c1) * (6.0f * u * t) + (p.b.pos - p.c2) * (3.0f * t * t);
  if (length(d) <= CHORD_LEAST) {
    /* A handle drawn into its point: the way from just before to just after. */
    d = piece_at(p, std::min(t + 1e-3f, 1.0f)) - piece_at(p, std::max(t - 1e-3f, 0.0f));
  }
  if (length(d) <= CHORD_LEAST) {
    d = p.b.pos - p.a.pos;
  }
  return std::atan2(d.y, d.x);
}

/* Where stamp `w` was laid on its piece, as the curve's own `t`. */
static float laid_t(const StampAt &w)
{
  return std::clamp((float(std::clamp(w.step, 1, std::max(w.steps, 1)) - 1) + w.f) / float(std::max(w.steps, 1)),
                    0.0f, 1.0f);
}

/* A stamp laid at `w` carried onto the line as shown: the same chord of the same segment, as far along it, turned and
 * sized with it (`pos` in and out, pixels). False on a hidden edge. */
static bool stamp_carried(const LineLaid &l, const StampAt &w, float2 &pos, float &r_turn, float &r_scale)
{
  r_turn = 0.0f;
  r_scale = 1.0f;
  if (w.piece < 0 || size_t(w.piece) >= l.now.pieces.size()) {
    return true;
  }
  const size_t k = size_t(w.piece);
  if (!l.now.visible[k]) {
    return false;
  }
  if (!l.carried) {
    return true;
  }
  const Piece &p = l.now.pieces[k];
  /* A segment that bends more as shown than it was laid (straight on the setup frame, curved by its handles or a
   * deform now) is walked in its own finer chords, the stamp at the same share of the segment as it was laid: the
   * chord it was laid on alone would keep it on a straight line from point to point. */
  int step = w.step, steps = w.steps;
  float f = w.f;
  if (const int fine = piece_steps(p); fine > steps) {
    chord_at_share(p, fine, w.share, step, f);
    steps = fine;
  }
  const float2 from = step <= 1 ? p.a.pos : piece_at(p, float(step - 1) / float(steps));
  const float2 to = piece_at(p, float(step) / float(steps));
  /* Turned as much as the line shown runs off the way the setup line ran where it was laid. */
  r_turn = piece_way(p, (float(step - 1) + f) / float(steps)) - piece_way(l.setup.pieces[k], laid_t(w));
  const float c = std::cos(r_turn), s = std::sin(r_turn);
  /* A chord as long as it was laid on puts the stamp as laying put it (the same sums), so a line that hasn't moved
   * shows its stamps exactly where they were laid; one stretched, at the same share of it. */
  const float now = distance(from, to);
  const float2 on = steps == w.steps && w.chord > 0.0f && now == w.chord ? from + (to - from) * (1.0f / now) * w.into :
                                                                           lerp(from, to, f);
  pos = on + float2(w.off.x * c - w.off.y * s, w.off.x * s + w.off.y * c);
  /* Laid at the setup line's width there, so sized by the width shown over it. */
  const float r_rest = std::max(l.setup.pieces[k].widths.at(w.share), LAID_WIDTH_LEAST);
  const float r_now = l.now.pieces[k].widths.at(w.share);
  r_scale = std::max(r_now / r_rest, 0.0f);
  return true;
}

/* A stamp as shown: which stamp it is (one Fade In added where a gap opened, made again from the one beside it, after
 * those laid), where it goes on the line as shown (pixels), turned and sized from how it was laid, the share of its
 * strength it keeps (fading in or out), the way the line ran where it was laid and the step after it there; Boil's turn
 * and picture (-1: its own), and its number for Boil. */
struct Shown {
  uint32_t src = 0;
  float2 pos{0.0f, 0.0f};
  float turn = 0.0f, scale = 1.0f, alpha = 1.0f, at_dir = 0.0f, spacing = 0.0f;
  float boil_turn = 0.0f;
  int image = -1;
  uint32_t id = 0;
  bool shows = true;
};

/* A line walked in the chords it was laid in (`steps` a piece): how far along the whole line each chord's end is, and
 * where. Each piece's chord ends from `first[k]`, its start the first. */
struct LineArcs {
  std::vector<int> steps;
  std::vector<size_t> first;
  std::vector<float> at;
  std::vector<float2> pos;
  float total = 0.0f;
};

static LineArcs line_arcs(const std::vector<Piece> &pieces, const std::vector<int> &steps)
{
  LineArcs a;
  a.steps = steps;
  float done = 0.0f;
  for (size_t k = 0; k < pieces.size(); k++) {
    const Piece &p = pieces[k];
    a.first.push_back(a.at.size());
    float2 was = p.a.pos;
    a.at.push_back(done);
    a.pos.push_back(was);
    const int n = std::max(steps[k], 1);
    for (int i = 1; i <= n; i++) {
      const float2 to = piece_at(p, float(i) / float(n));
      done += distance(was, to);
      a.at.push_back(done);
      a.pos.push_back(to);
      was = to;
    }
  }
  a.total = done;
  return a;
}

/* How far along the line the `step`th chord of piece `k` is, `f` of the way along it. `laid_steps`: the chords the
 * piece was laid in, when `a` walks it in more (a line bent more as shown than laid): the place at the same share of
 * the piece, on the chord of `a`'s it falls in. */
static float arc_of(const LineArcs &a, int k, int step, float f, int laid_steps = 0, float share = 0.0f)
{
  const size_t piece = size_t(std::clamp(k, 0, int(a.first.size()) - 1));
  const int steps = std::max(a.steps[piece], 1);
  if (laid_steps > 0 && laid_steps < steps) {
    /* Walked in more chords than it was laid on: as far along its segment by distance (chord_at_share's). */
    const size_t first = a.first[piece];
    return a.at[first] + (a.at[first + size_t(steps)] - a.at[first]) * std::clamp(share, 0.0f, 1.0f);
  }
  const size_t i = a.first[piece] + size_t(std::clamp(step, 1, steps)) - 1;
  return a.at[i] + (a.at[i + 1] - a.at[i]) * f;
}

/* The place `d` along the line (round a closed one): its piece, how far along it by distance, where it is and the way
 * the line runs there. */
struct ArcPlace {
  int k = 0, step = 1;
  float f = 0.0f, share = 0.0f, dir = 0.0f;
  float2 pos{0.0f, 0.0f};
};
static ArcPlace arc_place(const LineArcs &a, float d, bool closed)
{
  ArcPlace q;
  if (a.first.empty()) {
    return q;
  }
  if (closed && a.total > 0.0f) {
    d = std::fmod(d, a.total);
    d += d < 0.0f ? a.total : 0.0f;
  }
  d = std::clamp(d, 0.0f, a.total);
  /* The last piece starting at or before it (looked for by halves: walked from the first, each stamp of a long line
   * being drawn with Fade In took a walk along all of its pieces, most of a frame), then its chord. */
  const size_t k = size_t(std::partition_point(a.first.begin() + 1, a.first.end(),
                                               [&](size_t first) { return a.at[first] <= d; }) -
                          a.first.begin()) -
                   1;
  const size_t begin = a.first[k], end = begin + size_t(std::max(a.steps[k], 1));
  size_t i = size_t(std::upper_bound(a.at.begin() + std::ptrdiff_t(begin) + 1, a.at.begin() + std::ptrdiff_t(end),
                                     d) -
                    a.at.begin());
  i = std::clamp(i, begin + 1, end);
  const float len = a.at[i] - a.at[i - 1];
  const float f = len > 0.0f ? std::clamp((d - a.at[i - 1]) / len, 0.0f, 1.0f) : 0.0f;
  const float2 chord = a.pos[i] - a.pos[i - 1];
  q.k = int(k);
  q.step = int(i - begin);
  q.f = f;
  q.pos = lerp(a.pos[i - 1], a.pos[i], f);
  q.dir = length(chord) > 0.0f ? std::atan2(chord.y, chord.x) : 0.0f;
  const float piece_len = a.at[end] - a.at[begin];
  q.share = piece_len > 0.0f ? std::clamp((d - a.at[begin]) / piece_len, 0.0f, 1.0f) : 0.0f;
  return q;
}

/* A number from 0 to 1 for `x`, for Boil. */
static float boil_random(uint32_t x)
{
  x ^= x >> 16;
  x *= 0x7feb352du;
  x ^= x >> 15;
  x *= 0x846ca68bu;
  x ^= x >> 16;
  return float(x >> 8) / 16777216.0f;
}

/* A stamp laid at `w` (setup line) put `a` along the line as shown: where, turned the way the line runs there and sized
 * by its width there over the width it was laid at. */
static void stamp_put(const LineLaid &l, const LineArcs &now, const StampAt &w, float a, Shown &s)
{
  const ArcPlace q = arc_place(now, a, l.now.closed);
  /* Turned as much as the line shown runs there off the way the setup line ran where it was laid (piece_way's). */
  const size_t now_k = size_t(std::clamp(q.k, 0, int(l.now.pieces.size()) - 1));
  const size_t was_k = size_t(std::clamp(w.piece, 0, int(l.setup.pieces.size()) - 1));
  const int now_steps = std::max(now.steps[now_k], 1);
  s.turn = l.now.pieces.empty() || l.setup.pieces.empty() ?
               q.dir - w.dir :
               piece_way(l.now.pieces[now_k], (float(q.step - 1) + q.f) / float(now_steps)) -
                   piece_way(l.setup.pieces[was_k], laid_t(w));
  const float c = std::cos(s.turn), sn = std::sin(s.turn);
  s.pos = q.pos + float2(w.off.x * c - w.off.y * sn, w.off.x * sn + w.off.y * c);
  const size_t laid_k = size_t(std::clamp(w.piece, 0, int(l.setup.pieces.size()) - 1));
  const float r_rest = std::max(l.setup.pieces[laid_k].widths.at(w.share), LAID_WIDTH_LEAST);
  s.scale = std::max(l.now.pieces[size_t(q.k)].widths.at(q.share) / r_rest, 0.0f);
  s.shows = l.now.visible[size_t(q.k)] != 0;
}

/* Thinning's share for `v` (0-1 over the ramp): faded, or all or nothing past its middle (Draw Into Gaps' Pop). */
static float fill_ramp(float v, bool fade)
{
  return fade ? std::clamp(v, 0.0f, 1.0f) : (v >= 0.5f ? 1.0f : 0.0f);
}

/* The stamps laid (`from`, at `at`) as the line shows them, by how the brush follows an animated line
 * (BrushAnimStamps): Along the Stroke's as laid on it, the stamp it is just reaching popping or fading in; carried
 * ones where their points take them, Follow Points' share of the way (the rest where spreading them evenly over the
 * length shown puts them), and with Fade In stamps added in halves where a gap has opened past what it was laid at
 * (sliding out from under a neighbour to the middle by twice), every other one sliding onto its neighbour (Draw Into
 * Gaps with Pop: popping out) where the line is squashed under three quarters; with
 * Draw Into Gaps each gap drawn into again at the drawn spacing from its end that moved further, a new stamp coming
 * (popping or fading in by New Stamps) at its other end once there is a step and a half of room, squashed as Fade In.
 * Then Boil's step (-1: none) gives a share of them a new look and moves them. `maker`: what made `from` (the brush's,
 * or a brush layer's), as it stood when they began: what Fade In and Draw Into Gaps make more from (none: neither adds
 * any). */
static void stamps_shown(const LineLaid &laid, const BrushSettings &settings, const BrushSettings &own,
                         const std::vector<TracedStamp> &from,
                         const std::vector<StampAt> &at, int boil, uint32_t seed, size_t images,
                         std::vector<Shown> &out, std::vector<TracedStamp> *r_more, const Maker *maker)
{
  const size_t count = std::min(from.size(), at.size());
  out.assign(count, Shown());
  parallel_for(count, 1024, [&](size_t begin, size_t end) {
    for (size_t i = begin; i < end; i++) {
      Shown &s = out[i];
      s.src = uint32_t(i);
      s.id = uint32_t(i);
      s.pos = float2(from[i].x, from[i].y);
      s.shows = stamp_carried(laid, at[i], s.pos, s.turn, s.scale);
      s.at_dir = at[i].dir;
      s.spacing = at[i].gap;
    }
  });
  const bool closed = laid.now.closed;
  const BrushAnimStamps method = brush_anim_stamps(settings);
  /* A Stretched tip's slices: its copies (each slice's copy, counted from 0 in order laid), handled as copies below
   * (no seam stamp left out: the strip ends where the line does, joined round a closed one). */
  const bool strip = count > 0 && from[0].slice_axis >= 0;
  /* Scattering is the stamps' own brush's (a brush layer's own); a strip stays on the line whatever it says. */
  const bool scatters = !strip && brush_scatters(own);
  std::vector<int> copy_of;
  int copies = 0;
  if (strip) {
    copy_of.resize(count);
    for (size_t i = 0; i < count; i++) {
      if (i > 0 && from[i].slice0 <= 1e-5f) {
        copies++;
      }
      copy_of[i] = copies;
    }
    copies++;
  }
  if (strip && method == BrushAnimStamps::Along && !laid.carried) {
    /* New Copies: the copy only partly on the line at the end it grows from (each end, from its Middle; the start, from
     * its End) grows (shown as far as it is), pops in once whole, or fades in by how much of it is there. Fitted, every
     * copy is whole: the newest fades in as the line grows from half a copy short of holding it to holding it. */
    const int ends = std::clamp(settings.anim_ends, 0, int(BrushAnimEnds::Grow));
    const bool end_from_end = laid.from == int(BrushAnimFrom::End);
    const float fit = from[0].copy_fit;
    const auto copy_alpha = [&](int c, float a) {
      for (size_t i = 0; i < count; i++) {
        if (copy_of[i] == c) {
          out[i].alpha *= a;
        }
      }
    };
    if (own.stretch_fit) {
      if (ends == int(BrushAnimEnds::Fade) && !closed) {
        const float x = float(copies) * fit;
        copy_alpha(end_from_end ? 0 : copies - 1, std::clamp((x - (float(copies) - 0.5f)) / 0.5f, 0.0f, 1.0f));
      }
    }
    else if (ends != int(BrushAnimEnds::Grow) && !closed) {
      const float last_share = from[count - 1].slice1, first_share = 1.0f - from[0].slice0;
      const bool last_part = last_share < 1.0f - 1e-4f, first_part = first_share < 1.0f - 1e-4f;
      const bool fade = ends == int(BrushAnimEnds::Fade);
      if (last_part && laid.from != int(BrushAnimFrom::End)) {
        copy_alpha(copies - 1, fade ? last_share : 0.0f);
      }
      if (first_part && laid.from != int(BrushAnimFrom::Start)) {
        copy_alpha(0, fade ? first_share : 0.0f);
      }
    }
  }
  if (closed && method != BrushAnimStamps::Along && count > 0 && !strip) {
    /* A closed shape laid once (Carried, Fade In): its last place, when nearer its first point than half a step, is
     * left out, as Along's Pop does (laid round to where it started, the two stamps lay over each other, one dark
     * spot at the seam). Measured on the line laid on, so it is the same on every frame. */
    float total = 0.0f;
    for (const Piece &p : laid.laid_on().pieces) {
      total += piece_length(p);
    }
    float most = -1.0f, most_step = 0.0f;
    for (size_t i = 0; i < count; i++) {
      if (at[i].piece >= 0 && at[i].gap > 0.0f && at[i].along > most) {
        most = at[i].along;
        most_step = at[i].gap;
      }
    }
    if (most > 0.0f && total - most < 0.5f * most_step) {
      for (size_t i = 0; i < count; i++) {
        if (at[i].piece >= 0 && at[i].along == most) {
          out[i].alpha = 0.0f;
        }
      }
    }
  }
  if (method == BrushAnimStamps::Along && !laid.carried && !strip) {
    float total = 0.0f;
    for (const Piece &p : laid.now.pieces) {
      total += piece_length(p);
    }
    const bool fade = settings.anim_ends == int(BrushAnimEnds::Fade);
    /* Laid from the end, a stamp's number counts from there, so the stamps there keep theirs as the line grows. */
    if (laid.from == int(BrushAnimFrom::End)) {
      for (size_t i = 0; i < count; i++) {
        out[i].id = uint32_t(count - 1 - i);
      }
    }
    float most = -1.0f, least = 1e30f;
    float most_step = 0.0f, least_step = 0.0f;
    for (size_t i = 0; i < count; i++) {
      if (at[i].piece < 0 || !(at[i].gap > 0.0f)) {
        continue;
      }
      if (at[i].along > most) {
        most = at[i].along;
        most_step = at[i].gap;
      }
      if (at[i].along < least) {
        least = at[i].along;
        least_step = at[i].gap;
      }
    }
    /* The share each end's place keeps: a closed shape's last before its first point, gone when nearer it than half a
     * step (else the two overlap), or faded in over the step after that; an open line's newest at the end it grows
     * from, faded in over its step. */
    float most_keep = 1.0f, least_keep = 1.0f;
    if (most >= 0.0f && closed) {
      const float left = total - most;
      most_keep = fade ? std::clamp((left - 0.5f * most_step) / most_step, 0.0f, 1.0f) :
                         (left < 0.5f * most_step ? 0.0f : 1.0f);
    }
    else if (most >= 0.0f && fade) {
      if (laid.from != int(BrushAnimFrom::End)) {
        most_keep = std::clamp((total - most) / most_step, 0.0f, 1.0f);
      }
      if (laid.from != int(BrushAnimFrom::Start)) {
        least_keep = std::clamp(least / least_step, 0.0f, 1.0f);
      }
    }
    for (size_t i = 0; i < count && (most_keep < 1.0f || least_keep < 1.0f); i++) {
      if (at[i].piece < 0) {
        continue;
      }
      if (at[i].along == most) {
        out[i].alpha *= most_keep;
      }
      if (at[i].along == least) {
        out[i].alpha *= least_keep;
      }
    }
  }
  else if (laid.carried && count > 0 && (!own.ribbon || strip)) {
    const float follow = std::clamp(settings.anim_follow, 0.0f, 1.0f);
    /* A strip is only carried (Follow Points spreading its slices): Fade In and Draw Into Gaps add stamps between
     * stamps, which it has none of. */
    const bool into_gaps = !strip && method == BrushAnimStamps::DrawIntoGaps;
    const bool fill = !strip && (method == BrushAnimStamps::FadeIn || into_gaps);
    /* Draw Into Gaps slides and fades as Fade In with New Stamps' Fade In, and with its Pop shows a stamp whole or
     * not at all. */
    const bool fade = !into_gaps || settings.anim_ends == int(BrushAnimEnds::Fade);
    if (follow < 1.0f || fill) {
      std::vector<int> steps(laid.setup.pieces.size()), steps_now(steps.size());
      for (size_t k = 0; k < steps.size(); k++) {
        steps[k] = piece_steps(laid.setup.pieces[k]);
        /* The line shown walked in finer chords where it bends more than it was laid (stamp_carried's). */
        steps_now[k] = std::max(steps[k], piece_steps(laid.now.pieces[k]));
      }
      const LineArcs setup = line_arcs(laid.setup.pieces, steps), now = line_arcs(laid.now.pieces, steps_now);
      const auto laid_steps = [&](int k) { return steps[size_t(std::clamp(k, 0, int(steps.size()) - 1))]; };
      const float stretch = setup.total > 0.0f ? now.total / setup.total : 1.0f;
      /* How far along the line as shown a place `s` along the setup line goes: Follow Points' share where its point
       * takes it, the rest spread evenly. */
      const auto shown_at = [&](int k, int step, float f, float share, float s) {
        const float stuck = arc_of(now, k, step, f, laid_steps(k), share);
        return follow * stuck + (1.0f - follow) * s * stretch;
      };
      /* Each place (the stamps laid at one: a scattered place's several): its stamps, how far along the setup line
       * and the line shown, and where on the line shown and on the setup line. */
      struct Spot {
        size_t b = 0, e = 0;
        float s = 0.0f, a = 0.0f;
        float2 path{0.0f, 0.0f}, laid{0.0f, 0.0f};
      };
      std::vector<Spot> spots;
      for (size_t i = 0; i < count; i++) {
        const StampAt &w = at[i];
        /* Left out at a closed shape's seam: not a place to fill from (the closing gap runs from the place before it
         * to the first, else Fade In slid a copy of the first stamp out beside it, the seam's dark spot again). */
        if (w.piece < 0 || out[i].alpha <= 0.0f) {
          continue;
        }
        const bool same = !spots.empty() && spots.back().e == i && at[spots.back().b].piece == w.piece &&
                          at[spots.back().b].step == w.step && at[spots.back().b].f == w.f;
        if (same) {
          spots.back().e = i + 1;
        }
        else {
          Spot sp;
          sp.b = i;
          sp.e = i + 1;
          sp.s = arc_of(setup, w.piece, w.step, w.f);
          sp.a = follow < 1.0f ? shown_at(w.piece, w.step, w.f, w.share, sp.s) :
                                 arc_of(now, w.piece, w.step, w.f, laid_steps(w.piece), w.share);
          sp.path = arc_place(now, sp.a, closed).pos;
          sp.laid = arc_place(setup, sp.s, closed).pos;
          spots.push_back(sp);
        }
        if (follow < 1.0f) {
          stamp_put(laid, now, w, spots.back().a, out[i]);
        }
      }
      if (fill && spots.size() > 1) {
        const size_t n = spots.size();
        /* Each gap's stretch: as far apart as shown over as far apart as laid, both straight across (round a closed
         * shape, the last to the first). Over the length laid along the line, a gap round a tight curve (big stamps
         * far apart on a small loop) was squashed where nothing had moved, and its stamps slid off their places on
         * the setup frame, where the line has to draw what the stroke drew. */
        const auto gap_stretch = [&](size_t j) {
          const Spot &p = spots[j], &q = spots[(j + 1) % n];
          const float laid_gap = distance(p.laid, q.laid);
          return laid_gap > 0.0f ? distance(p.path, q.path) / laid_gap : 1.0f;
        };
        const size_t gaps = closed ? n : n - 1;
        std::vector<float> stretched(gaps);
        for (size_t j = 0; j < gaps; j++) {
          stretched[j] = gap_stretch(j);
        }
        std::vector<Shown> filled;
        filled.reserve(out.size() + out.size() / 2);
        size_t done = 0;
        for (size_t j = 0; j < n; j++) {
          const Spot &p = spots[j];
          /* Stamps not on a piece (none on a line) keep their places in order. */
          while (done < p.b) {
            filled.push_back(out[done++]);
          }
          /* Squashed: every other place goes under three quarters of its spacing, every fourth under three eighths and
           * so on (a line's ends stay). Fade In slides it onto the place before it, whole, by half its spacing, fading
           * only for the last quarter of the way, lying on that place (faded where it stood, a pose held there showed
           * every other stamp faint, a pale bite each in a rough brush's line); Draw Into Gaps with Pop drops it
           * halfway. */
          float keep = 1.0f, slide = 0.0f;
          const bool end = !closed && (j == 0 || j + 1 == n);
          if (!end && j > 0) {
            const float before = stretched[j - 1];
            const float after = j < gaps ? stretched[j] : before;
            const float near = std::min(before, after);
            const int level = std::min(int(std::countr_zero(uint32_t(j))), 20);
            const float k = 1.0f / float(1 << level);
            if (fade) {
              slide = std::clamp((0.75f * k - near) / (0.25f * k), 0.0f, 1.0f);
              keep = std::clamp((1.0f - slide) / 0.25f, 0.0f, 1.0f);
            }
            else {
              keep = fill_ramp((near - 0.5f * k) / (0.25f * k), false);
            }
          }
          for (size_t i = p.b; i < p.e; i++) {
            Shown s = out[i];
            if (slide > 0.0f && keep > 0.0f) {
              stamp_put(laid, now, at[i], p.a + (spots[j - 1].a - p.a) * slide, s);
            }
            s.alpha *= keep;
            filled.push_back(s);
          }
          done = p.e;
          if (j >= gaps) {
            continue;
          }
          /* Stretched: Fade In slides a stamp out from under the end of the gap it copies, whole, as the gap opens past
           * what it was laid at, reaching the gap's middle at twice (fading in only for the first quarter of the way,
           * lying on that end: one fading in at the middle from one and a half to twice stayed faint on a pose held
           * there, every other stamp a pale bite in a rough brush's line), so no gap opens past about 1.1 times; then
           * each part either side of it as that part passes what was laid, and so on (six times at most): where the
           * line shows a gap unevenly (its handles kept their length as its points moved apart), the longer part
           * fills first. */
          const Spot &q = spots[(j + 1) % n];
          const float laid_gap = j + 1 < n ? q.s - p.s : setup.total - p.s + q.s;
          if (into_gaps) {
            /* Drawn into again from one of its stamps, a step (the gap as drawn) at a time along the line shown, as
             * though the pen went on from it: each new stamp stays where it is from that stamp, and one more comes at
             * the gap's other end once a step and a half is open there (popping in, or fading in over the step after),
             * so the gap left before that end is never under half a step nor, but fading, over one and a half. Drawn
             * from the end that has moved further from where it was laid (else the one before it): a point pulled out
             * of a line's middle takes the stamps either side with it alike, new ones coming where the line stays
             * (always from the one before, the side drawn towards the point hung from its far end and crept while the
             * other rode with the point). */
            const float shown_gap = j + 1 < n ? q.a - p.a : now.total - p.a + q.a;
            const auto moved = [&](const Spot &sp) {
              return distance(sp.path, arc_place(setup, sp.s, closed).pos);
            };
            const bool back = laid_gap > 0.0f && moved(q) > moved(p) + 0.05f * laid_gap;
            const Spot &on = back ? q : p;
            /* Each new place's stamps, from the end drawn from: put in order along the line below. */
            std::vector<size_t> places;
            const size_t first_new = filled.size();
            for (int k = 1; laid_gap > 0.0f && k < 4096 && filled.size() < MOST_STAMPS; k++) {
              const float room = shown_gap - (float(k) + 0.5f) * laid_gap;
              if (!(room >= 0.0f)) {
                break;
              }
              const float a = fade ? std::clamp(room / laid_gap, 0.0f, 1.0f) : 1.0f;
              if (a <= 0.0f) {
                continue;
              }
              const float a_now = back ? p.a + shown_gap - float(k) * laid_gap : p.a + float(k) * laid_gap;
              const uint32_t id = ((uint32_t(j) << 12) ^ uint32_t(k) ^ 0x51ed2701u) * 2654435761u;
              places.push_back(filled.size());
              /* Its own look, made again from the brush with numbers by its id (the same on every frame); a scattered
               * place laid again whole (as Fade In's). */
              std::vector<float2> offs;
              const size_t more_from = r_more ? r_more->size() : 0;
              const bool scattered = r_more && maker && scatters && at[on.b].remake &&
                                     stamp_remade_place(*maker, at[on.b], from[on.b], laid.ps,
                                                        (id ^ 0x6a09e667u) * 2246822519u + seed, *r_more, offs);
              for (size_t o = 0; scattered && o < offs.size(); o++) {
                Shown s = out[on.b];
                StampAt w = at[on.b];
                w.off = offs[o];
                stamp_put(laid, now, w, a_now, s);
                s.alpha *= a;
                s.id = id + uint32_t(o);
                s.src = uint32_t(from.size() + more_from + o);
                filled.push_back(s);
              }
              for (size_t i = on.b; i < on.e && !scattered; i++) {
                Shown s = out[i];
                stamp_put(laid, now, at[i], a_now, s);
                s.alpha *= a;
                s.id = id + uint32_t(i - on.b);
                if (r_more && maker && at[i].remake && !scatters) {
                  s.src = uint32_t(from.size() + r_more->size());
                  const uint32_t key = (s.id ^ 0x6a09e667u) * 2246822519u + seed;
                  r_more->push_back(stamp_remade(*maker, at[i], from[i], key));
                }
                filled.push_back(s);
              }
            }
            if (back && places.size() > 1) {
              /* Drawn from the end, its places came last first. */
              std::vector<Shown> laid_out;
              laid_out.reserve(filled.size() - first_new);
              places.push_back(filled.size());
              for (size_t m = places.size() - 1; m-- > 0;) {
                laid_out.insert(laid_out.end(), filled.begin() + std::ptrdiff_t(places[m]),
                                filled.begin() + std::ptrdiff_t(places[m + 1]));
              }
              std::copy(laid_out.begin(), laid_out.end(), filled.begin() + std::ptrdiff_t(first_new));
            }
            continue;
          }
          struct Added {
            float t;
            Shown s;
          };
          std::vector<Added> added;
          struct Half {
            float t0, t1;
            float2 p0, p1;
            float alpha;
            int level;
          };
          std::vector<Half> halves{{0.0f, 1.0f, p.path, q.path, 1.0f, 1}};
          while (!halves.empty() && laid_gap > 0.0f) {
            const Half h = halves.back();
            halves.pop_back();
            const float opened = distance(h.p0, h.p1) / laid_gap;
            const float t_mid = 0.5f * (h.t0 + h.t1);
            const int parts = 1 << h.level;
            const int m = int(std::lround(t_mid * float(parts)));
            const Spot &copy = 2 * m < parts ? p : q;
            /* From just past what was laid: a gap the same length shown measures a hair over it in floats, and its
             * stamp, all but clear, came out under its neighbour six deep. */
            const float way = std::clamp((opened - 1.02f) / 0.98f, 0.0f, 1.0f);
            const float start = &copy == &p ? h.t0 : h.t1;
            const float t = start + (t_mid - start) * way;
            const float a = std::min(h.alpha, std::clamp(way / 0.25f, 0.0f, 1.0f));
            if (a <= 0.0f) {
              continue;
            }
            const float s_at = p.s + laid_gap * t;
            /* Its chord on the setup line, carried as a point carries the stamps beside it. */
            const ArcPlace on_setup = arc_place(setup, s_at, closed);
            const float a_now = shown_at(on_setup.k, on_setup.step, on_setup.f, on_setup.share,
                                         closed ? std::fmod(s_at, setup.total) : s_at);
            const uint32_t id = (uint32_t(j) * 64u + uint32_t(parts + m)) * 2654435761u;
            /* Its own look, made again from the brush with numbers by its id (the same on every frame): a copy of its
             * neighbour, a brush's random turns and pictures showed it as a twin beside it. A scattered place is laid
             * again whole: its own stamps, as many as the brush gives, each where it puts them. */
            std::vector<float2> offs;
            const size_t more_from = r_more ? r_more->size() : 0;
            const bool scattered = r_more && maker && scatters && at[copy.b].remake &&
                                   stamp_remade_place(*maker, at[copy.b], from[copy.b], laid.ps,
                                                      (id ^ 0x6a09e667u) * 2246822519u + seed, *r_more, offs);
            for (size_t k = 0; scattered && k < offs.size(); k++) {
              Shown s = out[copy.b];
              StampAt w = at[copy.b];
              w.off = offs[k];
              stamp_put(laid, now, w, a_now, s);
              s.alpha *= a;
              s.id = id + uint32_t(k);
              s.src = uint32_t(from.size() + more_from + k);
              added.push_back({t, s});
            }
            for (size_t i = copy.b; i < copy.e && !scattered; i++) {
              Shown s = out[i];
              stamp_put(laid, now, at[i], a_now, s);
              s.alpha *= a;
              s.id = id + uint32_t(i - copy.b);
              if (r_more && maker && at[i].remake && !scatters) {
                s.src = uint32_t(from.size() + r_more->size());
                const uint32_t key = (s.id ^ 0x6a09e667u) * 2246822519u + seed;
                r_more->push_back(stamp_remade(*maker, at[i], from[i], key));
              }
              added.push_back({t, s});
            }
            /* Its parts are halved in turn once it is all the way out: while it slides neither is longer than about
             * 1.1 times what was laid, and the longer one splitting then piled faint stamps on the gap's end. */
            if (h.level < 6 && way >= 1.0f) {
              const float2 mid = arc_place(now, a_now, closed).pos;
              halves.push_back({t, h.t1, mid, h.p1, a, h.level + 1});
              halves.push_back({h.t0, t, h.p0, mid, a, h.level + 1});
            }
          }
          std::stable_sort(added.begin(), added.end(), [](const Added &x, const Added &y) { return x.t < y.t; });
          for (const Added &x : added) {
            filled.push_back(x.s);
          }
        }
        while (done < count) {
          filled.push_back(out[done++]);
        }
        out = std::move(filled);
      }
    }
  }
  for (Shown &s : out) {
    if (s.alpha <= 0.0f) {
      s.shows = false;
    }
  }
  if (boil < 0) {
    return;
  }
  /* Boil: each stamp's own numbers by its number, the step and the brush's seed. */
  const float amount = std::clamp(settings.boil_amount, 0.0f, 1.0f);
  const float jitter = brush_jitter(settings);
  if (strip) {
    /* A strip boils a copy at a time: a share of its copies show another of the tip's pictures (moved, or turned, a
     * slice would tear it; its shift slides the whole pattern along instead, as it is laid: ribbon_boil_shift). */
    for (Shown &s : out) {
      const uint32_t k = uint32_t(copy_of[std::min(size_t(s.src), count - 1)]) * 131u + uint32_t(boil) * 7919u +
                         uint32_t(settings.boil_seed) * 104729u + seed;
      if (images > 1 && boil_random(k) < amount) {
        s.image = int(boil_random(k + 4) * float(images)) % int(images);
      }
    }
    return;
  }
  for (Shown &s : out) {
    const uint32_t k = s.id * 131u + uint32_t(boil) * 7919u + uint32_t(settings.boil_seed) * 104729u + seed;
    if (boil_random(k) >= amount) {
      continue;
    }
    const float turn = boil_random(k + 1) * 2.0f * PI;
    const float d = boil_random(k + 2) * std::max(settings.boil_shift, 0.0f) * s.spacing;
    s.pos += float2(std::cos(turn), std::sin(turn)) * d;
    if (jitter > 0.0f) {
      s.boil_turn = (boil_random(k + 3) - 0.5f) * jitter;
    }
    if (images > 1) {
      s.image = int(boil_random(k + 4) * float(images)) % int(images);
    }
  }
}

/* End Lines at Edge on a Traced line: for each stamp as shown (`shown`, of those laid `from`, pixels of `ps`), 0 where
 * `cut` takes it away, else the share of its size it keeps. Its middle decides which stamps show; with Ends: Brush the
 * stamps at each cut then go back along the line until the end one clears the edge all round by its radius less
 * Reach's share (line_end_clear), or on past it while within that share past the edge, however far that is along a
 * line meeting the edge at a slant, and the stamps either side of a cut taper over the brush's start and end taper
 * lengths from it. */
static std::vector<float> stamps_cut(const LineLaid &laid, const BrushSettings &settings, float ps, const BrushCut *cut,
                                     const std::vector<TracedStamp> &from, const std::vector<Shown> &shown)
{
  std::vector<float> keep(shown.size(), 1.0f);
  if (!cut || !cut->shows) {
    return keep;
  }
  std::vector<char> gone(shown.size(), 0);
  std::vector<float> along(shown.size(), 0.0f);
  /* Ends: Brush: each stamp's clearance (its radius times 1 - 2 Reach) and the stamps shown, in order. */
  std::vector<float> clear(shown.size(), 0.0f);
  std::vector<size_t> order;
  float done = 0.0f;
  float2 last(0.0f, 0.0f);
  for (size_t i = 0; i < shown.size(); i++) {
    const Shown &s = shown[i];
    const float2 pos = s.pos;
    const float scale = s.scale;
    const bool shows = s.shows;
    done += i > 0 ? distance(pos, last) : 0.0f;
    last = pos;
    along[i] = done;
    if (!shows) {
      continue;
    }
    const float2 p = pos * ps;
    gone[i] = !cut->shows(p);
    if (cut->taper) {
      clear[i] = std::max(from[s.src].rx, from[s.src].ry) * scale * ps * (1.0f - 2.0f * cut->reach);
      order.push_back(i);
    }
  }
  if (cut->taper && !order.empty()) {
    const auto sits = [&](size_t k) { return line_end_clear(cut->shows, shown[order[k]].pos * ps, clear[order[k]]); };
    const std::vector<char> was = gone;
    const size_t count = order.size();
    for (size_t k = 0; k < count; k++) {
      if (was[order[k]]) {
        continue;
      }
      /* A run of stamps that show, from k to end_k. */
      size_t end_k = k;
      while (end_k + 1 < count && !was[order[end_k + 1]]) {
        end_k++;
      }
      const bool cut_before = k > 0, cut_after = end_k + 1 < count;
      if (cut->reach <= 0.5f) {
        /* Back from each cut until the end stamp clears the edge. */
        size_t lo = k, hi = end_k + 1;
        if (cut_after) {
          while (hi > lo && !sits(hi - 1)) {
            gone[order[--hi]] = 1;
          }
        }
        if (cut_before) {
          while (lo < hi && !sits(lo)) {
            gone[order[lo++]] = 1;
          }
        }
      }
      else {
        /* On past each cut while the end stamp's middle is within its reach of what shows. */
        for (size_t j = end_k + 1; cut_after && j < count && was[order[j]] && sits(j); j++) {
          gone[order[j]] = 0;
        }
        for (size_t j = k; cut_before && j-- > 0 && was[order[j]] && sits(j);) {
          gone[order[j]] = 0;
        }
      }
      k = end_k;
    }
  }
  float in = 0.0f, out = 0.0f;
  if (cut->taper) {
    const LinePieces &on = laid.laid_on();
    std::vector<float> lengths;
    float total = 0.0f;
    for (const Piece &p : on.pieces) {
      lengths.push_back(piece_length(p));
      total += lengths.back();
    }
    float fade = 0.0f;
    taper_lengths(settings, laid.half / ps, ps, total, lengths, in, out, fade);
  }
  constexpr float FAR = 1e30f;
  std::vector<float> since(shown.size(), FAR), until(shown.size(), FAR);
  for (size_t i = 0, cut_at = SIZE_MAX; i < shown.size(); i++) {
    if (gone[i]) {
      cut_at = i;
    }
    else if (cut_at != SIZE_MAX) {
      since[i] = along[i] - along[cut_at];
    }
  }
  for (size_t i = shown.size(), cut_at = SIZE_MAX; i-- > 0;) {
    if (gone[i]) {
      cut_at = i;
    }
    else if (cut_at != SIZE_MAX) {
      until[i] = along[cut_at] - along[i];
    }
  }
  for (size_t i = 0; i < shown.size(); i++) {
    float f = gone[i] ? 0.0f : 1.0f;
    if (f > 0.0f && in > 0.0f && since[i] < FAR) {
      f = std::min(f, since[i] / in);
    }
    if (f > 0.0f && out > 0.0f && until[i] < FAR) {
      f = std::min(f, until[i] / out);
    }
    keep[i] = std::clamp(f, 0.0f, 1.0f);
  }
  return keep;
}

/* Grain pictures load the first time they are asked for: drawings are painted side by side. */
static std::mutex g_line_grain_mutex;

uint64_t traced_grain_id(const std::string &name)
{
  std::lock_guard<std::mutex> lock(g_line_grain_mutex);
  const BrushImage *picture = grain_image(name);
  return picture && picture->width > 0 ? picture->id : 0;
}

bool traced_line_dabs(const VectorDrawing &shown, const Shape &shown_shape, const VectorDrawing *rest,
                      const Shape *rest_shape, const BrushSettings &settings, Color main, Color sub, float ps,
                      uint32_t seed, bool open_end, BrushDabs &r_dabs, std::vector<TracedStamp> *r_stamps,
                      const BrushCut *cut, TracedLineMemo *memo, int boil)
{
  OANIM_PROFILE("traced_line_dabs");
  const Brush *brush = brush_find(settings.name);
  if (!brush) {
    return false;
  }
  const std::vector<BrushImage> &images = brush_tip_images(*brush, settings);
  if (images.empty()) {
    return false;
  }
  ps = std::max(ps, 1e-9f);
  LineLaid laid;
  if (!line_laid(shown, shown_shape, rest, rest_shape, settings, images, main, sub, ps, seed, open_end, laid, memo,
                 boil)) {
    return true;
  }
  if (r_stamps) {
    *r_stamps = laid.stamps;
  }
  const size_t places = laid.stamps.size();
  std::vector<Shown> shown_stamps;
  std::vector<TracedStamp> more;
  stamps_shown(laid, settings, settings, laid.stamps, laid.at, boil, seed, images.size(), shown_stamps, &more,
               laid.maker.get());
  /* The stamps Fade In and Draw Into Gaps added, after those laid (their Shown's `src`). */
  laid.stamps.insert(laid.stamps.end(), more.begin(), more.end());
  const std::vector<TracedStamp> &stamps = laid.stamps;
  const std::vector<float> keep = stamps_cut(laid, settings, ps, cut, stamps, shown_stamps);

  /* Each stamp onto the line as shown: the same chord of the same segment, as far along it, turned and sized with it. */
  for (auto &list : r_dabs.per_image) {
    list.clear();
  }
  r_dabs.per_image.resize(images.size());
  r_dabs.centers.clear();
  r_dabs.alphas.clear();
  r_dabs.count = 0;
  r_dabs.traced_pixel = ps;

  const float opacity = std::clamp(main.a, 0.0f, 1.0f);
  const bool grain = settings.grain && !settings.grain_name.empty();
  /* The paper as the painter lays it (grain_t): from the frame's top-left corner, at the halving it reads, in that
   * halving's pictures across and down; each pixel's middle taking the corner's place as the painter reads it. In the
   * pixels the line is stamped in (`pp`): zoomed in, the screen's, so the paper shows the detail it has there as the
   * painter would read it at that size (the shader reads each pixel as the painter does, BrushDabs::grain_snap), as
   * the tip does (traced_line_pixel); in the document's at its size. */
  const float pp = ps;
  float grain_step = 1.0f, grain_w = 1.0f, grain_h = 1.0f;
  const float gc = std::cos(settings.grain_rotation), gs = std::sin(settings.grain_rotation);
  const float frame_left = -traced_paper_frame() / pp, frame_top = 1.0f / pp;
  /* Carried by the stamps or along the line, the grain is printed through each stamp; its tile in pixels. */
  const int grain_place = std::clamp(settings.grain_place, 0, BRUSH_GRAIN_PLACE_COUNT - 1);
  const bool grain_each = settings.grain_each_stamp || grain_place != int(BrushGrainPlace::Canvas);
  const float grain_tile_px = std::max(std::max(settings.grain_scale, 0.005f) * 2.0f / pp, 1e-3f);
  r_dabs.grain_level = -1;
  r_dabs.grain_snap = 0;
  if (grain) {
    std::lock_guard<std::mutex> lock(g_line_grain_mutex);
    if (const BrushImage *picture = grain_image(settings.grain_name); picture && picture->width > 0) {
      const float tile = std::max(std::max(settings.grain_scale, 0.005f) * 2.0f / pp, 1e-3f);
      r_dabs.grain_level = traced_paper_level(picture->height, tile, &grain_step);
      grain_w = float(std::max(picture->width >> r_dabs.grain_level, 1));
      grain_h = float(std::max(picture->height >> r_dabs.grain_level, 1));
    }
  }
  const bool grain_between = grain_step < 1.0f;
  if (r_dabs.grain_level >= 0) {
    r_dabs.grain_snap = grain_between ? 2 : 1;
    const float sx = grain_step / grain_w, sy = grain_step / grain_h;
    r_dabs.grain_cell[0] = gc * sx;
    r_dabs.grain_cell[1] = gs * sy;
    r_dabs.grain_cell[2] = -gs * sx;
    r_dabs.grain_cell[3] = gc * sy;
  }
  /* Each stamp at its own size: the brush shader samples its tip, and makes the Round tip's edge, as the engine does
   * (gpu::Draw::traced_tip). */
  /* Each stamp carried and made into its corners side by side (most of a moving line's time: a 48,000-stamp line about
   * 12 ms on one thread), each into its place among its picture's stamps, room for all of them made first (grown a
   * stamp at a time, the lists were copied over and over); those left out (cut away, hidden, nothing to lay) closed
   * up after, in order, so the lists are as laid one by one. */
  const size_t count = shown_stamps.size();
  /* Its picture (Boil's where it gave it another). */
  const auto image_of = [&](const Shown &s) {
    return size_t(std::clamp(s.image >= 0 ? s.image : stamps[s.src].image, 0, int(images.size()) - 1));
  };
  std::vector<uint32_t> slot(count);
  std::vector<size_t> each(images.size(), 0);
  for (size_t i = 0; i < count; i++) {
    slot[i] = uint32_t(each[image_of(shown_stamps[i])]++);
  }
  for (size_t i = 0; i < images.size(); i++) {
    r_dabs.per_image[i].resize(each[i] * 6);
  }
  r_dabs.centers.resize(count);
  std::vector<uint8_t> made(count, 0);
  const bool aligned = brush_aligned(settings);
  const float edge_px = std::clamp(settings.anti_alias, 0.0f, BRUSH_EDGE_MOST);
  const bool round_fade = traced_tip_round(settings.name) && edge_px > 0.0f;
  parallel_for(count, 1024, [&](size_t begin, size_t end) {
    for (size_t i = begin; i < end; i++) {
      const Shown &sh = shown_stamps[i];
      const TracedStamp &st = stamps[sh.src];
      const float2 pos = sh.pos;
      float scale = sh.scale;
      if (keep[i] <= 0.0f || !sh.shows) {
        continue;
      }
      scale *= keep[i];
      const float angle = st.angle + (aligned ? sh.turn : 0.0f) + sh.boil_turn;
      /* A Round tip's square grown to hold the outer part of its edge's fade, centred on its edge (traced_tip draws
       * it): at most half the Anti-aliasing past the edge (round_tip_cover's ramp, never wider than that), and a pixel
       * more for stamp_edge_distance, first-order off an ellipse's axes. */
      const float grow =
          round_fade ? 0.5f * std::min(edge_px, 2.0f * std::min(st.rx, st.ry) * scale) + 1.0f : 0.0f;
      const float gx = round_fade ? (st.rx * scale + grow) / std::max(st.rx * scale, 1e-6f) : 1.0f;
      const float gy = round_fade ? (st.ry * scale + grow) / std::max(st.ry * scale, 1e-6f) : 1.0f;
      const float hx = st.rx * scale * ps * gx, hy = st.ry * scale * ps * gy;
      /* A stamp fading in or out (sh.alpha, as Fade In's) by its strength, not its cap: toward the line's opacity by
       * less. Its cap lowered, a faint stamp laid by the blend alone (Solid's, set_glaze_plain) took the line under a
       * full one beside it down to its own, a pale blotch each where Fade In slid stamps out from under their
       * neighbours. Alone on the paper the two come to the same. */
      const float cap = std::clamp(st.cap, 0.0f, 1.0f) * opacity;
      const float strength = std::clamp(st.amount, 0.0f, 1.0f) * std::clamp(sh.alpha, 0.0f, 1.0f);
      if (hx <= 0.0f || hy <= 0.0f || cap <= 0.0f || strength <= 0.0f) {
        continue;
      }
      const float2 p = pos * ps;
      const float ca = std::cos(angle), sa = std::sin(angle);
      const float2 ax(ca * hx, sa * hx), ay(-sa * hy, ca * hy);
      /* A ribbon's slice shows its stretch of the picture. */
      float ua = st.slice_axis == 0 ? st.slice0 : 0.0f, ub = st.slice_axis == 0 ? st.slice1 : 1.0f;
      float va = st.slice_axis == 1 ? st.slice0 : 0.0f, vb = st.slice_axis == 1 ? st.slice1 : 1.0f;
      if (round_fade) {
        /* Grown, its picture past 0 to 1 by as much (the Round tip has no slices). */
        ua = 0.5f - 0.5f * gx;
        ub = 0.5f + 0.5f * gx;
        va = 0.5f - 0.5f * gy;
        vb = 0.5f + 0.5f * gy;
      }
      const float u0 = (st.flips & 1) ? ub : ua, u1 = (st.flips & 1) ? ua : ub, v0 = (st.flips & 2) ? vb : va,
                  v1 = (st.flips & 2) ? va : vb;
      const float r = st.r * cap, g = st.g * cap, b = st.b * cap;
      BrushVertex tl{p.x - ax.x + ay.x, p.y - ax.y + ay.y, u0, v0, r, g, b, cap};
      BrushVertex tr{p.x + ax.x + ay.x, p.y + ax.y + ay.y, u1, v0, r, g, b, cap};
      BrushVertex br{p.x + ax.x - ay.x, p.y + ax.y - ay.y, u1, v1, r, g, b, cap};
      BrushVertex bl{p.x - ax.x - ay.x, p.y - ax.y - ay.y, u0, v1, r, g, b, cap};
      /* A grain the stamp carries or run along the line: the stamp as shown, to place it by. */
      TracedStamp placed = st;
      if (grain && grain_place != int(BrushGrainPlace::Canvas)) {
        placed.angle = angle;
        placed.line_dir = st.line_dir + sh.turn;
        placed.rx = st.rx * scale;
        placed.ry = st.ry * scale;
      }
      for (BrushVertex *v : {&tl, &tr, &br, &bl}) {
        v->strength = strength;
        v->tip_rx = st.rx * scale;
        v->tip_ry = st.ry * scale;
        if (grain) {
          float X, Y;
          if (grain_place == int(BrushGrainPlace::Canvas)) {
            X = v->x / pp - frame_left - (grain_between ? 0.0f : 0.5f);
            Y = frame_top - v->y / pp - (grain_between ? 0.0f : 0.5f);
          }
          else {
            /* In the stamps' pixels, then the paper's (as the CPU's stamp_cover places it). */
            const float2 at_g = grain_local(placed, (float2(v->x, v->y) - p) / ps, grain_place, settings.grain_match,
                                         grain_tile_px);
            X = at_g.x * ps / pp - (grain_between ? 0.0f : 0.5f);
            Y = at_g.y * ps / pp - (grain_between ? 0.0f : 0.5f);
          }
          v->gx = (X * gc - Y * gs) * grain_step / grain_w;
          v->gy = (X * gs + Y * gc) * grain_step / grain_h;
          v->gd = grain_each ? st.depth : std::clamp(settings.grain_depth, 0.0f, 1.0f);
        }
      }
      BrushVertex *to = r_dabs.per_image[image_of(sh)].data() + size_t(slot[i]) * 6;
      to[0] = tl;
      to[1] = tr;
      to[2] = br;
      to[3] = tl;
      to[4] = br;
      to[5] = bl;
      r_dabs.centers[i] = p;
      made[i] = 1;
    }
  });
  /* A ribbon's slices as one strip: each slice's far corners moved onto the next one's near corners, on the same side
   * of the line, so its stretch of the picture bends round a curve instead of a gap opening there (the CPU joins them
   * the same way, stamp_cover). */
  const bool round = laid.now.closed && count > 1 && shown_stamps[0].src == 0 &&
                     shown_stamps[count - 1].src + 1 == stamps.size();
  for (size_t i = 0; i + 1 < count || (round && i + 1 == count); i++) {
    const size_t j = i + 1 < count ? i + 1 : 0;
    const Shown &a = shown_stamps[i], &b = shown_stamps[j];
    if (!made[i] || !made[j] || (j != 0 && b.src != a.src + 1) || stamps[a.src].slice_axis < 0 ||
        stamps[b.src].slice_axis < 0)
    {
      continue;
    }
    BrushVertex *va = r_dabs.per_image[image_of(a)].data() + size_t(slot[i]) * 6;
    BrushVertex *vb = r_dabs.per_image[image_of(b)].data() + size_t(slot[j]) * 6;
    const float2 pa = r_dabs.centers[i], pb = r_dabs.centers[j];
    /* Each slice's own way along the line, as its quad was turned. */
    const auto along_of = [&](const Shown &sh) {
      const TracedStamp &st = stamps[sh.src];
      const float d = st.angle + (aligned ? sh.turn : 0.0f) + sh.boil_turn - st.slice_turn;
      return float2(std::cos(d), std::sin(d));
    };
    const float2 ta = along_of(a), tb = along_of(b);
    /* The quad's corners (tl, tr, br, bl), with tl and br in it twice. */
    static constexpr int corner[4] = {0, 1, 2, 5};
    for (int ca : corner) {
      const float2 c{va[ca].x, va[ca].y};
      if (dot(c - pa, ta) <= 0.0f) {
        continue;
      }
      const bool side = cross(ta, c - pa) > 0.0f;
      for (int cb : corner) {
        const float2 d{vb[cb].x, vb[cb].y};
        if (dot(d - pb, tb) < 0.0f && (cross(tb, d - pb) > 0.0f) == side) {
          for (int dup : {ca, ca == 0 ? 3 : ca == 2 ? 4 : -1}) {
            if (dup >= 0) {
              va[dup].x = d.x;
              va[dup].y = d.y;
            }
          }
          break;
        }
      }
    }
  }
  std::vector<size_t> kept(images.size(), 0);
  for (size_t i = 0; i < count; i++) {
    if (!made[i]) {
      continue;
    }
    const size_t image = image_of(shown_stamps[i]);
    std::vector<BrushVertex> &list = r_dabs.per_image[image];
    if (kept[image] != slot[i]) {
      std::copy_n(list.begin() + std::ptrdiff_t(slot[i]) * 6, 6, list.begin() + std::ptrdiff_t(kept[image]) * 6);
    }
    kept[image]++;
    r_dabs.centers[size_t(r_dabs.count)] = r_dabs.centers[i];
    r_dabs.count++;
  }
  for (size_t i = 0; i < images.size(); i++) {
    r_dabs.per_image[i].resize(kept[i] * 6);
  }
  r_dabs.centers.resize(size_t(r_dabs.count));
  r_dabs.alphas.assign(size_t(r_dabs.count), 1.0f);
  r_dabs.places = int(places);
  if (places > 0) {
    r_dabs.last_place = r_dabs.centers.empty() ? float2(0.0f, 0.0f) : r_dabs.centers.back();
  }
  return true;
}

bool traced_outline_widths(const VectorDrawing &drawing, const Shape &shape, const std::vector<float2> &outline,
                           const float /*doc_pixel*/, std::vector<float> &r_radii)
{
  const float width = shape.style.line_width;
  if (!(width > 0.0f) || outline.empty()) {
    return false;
  }
  /* Laid where the line is, an eighth of its width a pixel: its tapers' tips as fine as the outline's places. */
  const float ps = std::max(width / 16.0f, 1e-6f);
  BrushDabs dabs;
  std::vector<TracedStamp> stamps;
  if (!traced_line_dabs(drawing, shape, nullptr, nullptr, shape.style.brush, shape.style.line, shape.style.line, ps, 0,
                        false, dabs, &stamps) ||
      stamps.empty())
  {
    return false;
  }
  /* Each place's stamp: the nearest, looked for near the last one first (the outline runs along the stamps), and
   * along the whole line where none there is close. */
  const auto dist2 = [&](const float2 q, const TracedStamp &s) {
    const float dx = s.x * ps - q.x, dy = s.y * ps - q.y;
    return dx * dx + dy * dy;
  };
  const int count = int(stamps.size());
  const int window = 64;
  r_radii.resize(outline.size());
  int last = -1;
  for (size_t k = 0; k < outline.size(); k++) {
    const float2 q = outline[k];
    int best = -1;
    float best_d = std::numeric_limits<float>::infinity();
    if (last >= 0) {
      for (int i = std::max(0, last - window); i < std::min(count, last + window); i++) {
        const float d = dist2(q, stamps[size_t(i)]);
        if (d < best_d) {
          best_d = d;
          best = i;
        }
      }
    }
    if (best < 0 || best_d > width * width) {
      for (int i = 0; i < count; i++) {
        const float d = dist2(q, stamps[size_t(i)]);
        if (d < best_d) {
          best_d = d;
          best = i;
        }
      }
    }
    last = best;
    const TracedStamp &s = stamps[size_t(best)];
    /* As wide as it is seen: its edge's fade is centred on the stamps' edge. */
    const float r = std::max(s.rx, s.ry) * ps;
    r_radii[k] = r / (width * 0.5f);
  }
  return true;
}

bool brush_paints_by_stamps(const BrushSettings &settings)
{
  /* Not for mixing: a vector line never mixes (traced_line_paint). */
  return settings.blend != int(BrushBlend::Erase) &&
         (brush_water_edge(settings) || !settings.dual.tip.empty() || settings.stay_inside_line_art);
}

bool traced_line_paints(const BrushSettings &settings)
{
  return brush_paints_by_stamps(settings);
}

/* Stamps (pixels) laid on `laid`'s line as it was laid out, carried onto it as shown, as the brush renderer's are.
 * `own`: the brush that laid them (a brush layer's own: its tip's Follow Stroke Direction, Stretched and Scattering are
 * its own), `settings` the whole line's. `maker`: what made them (stamps_shown). */
static void stamps_carried(const LineLaid &laid, const BrushSettings &settings, const BrushSettings &own,
                           const std::vector<TracedStamp> &from,
                           const std::vector<StampAt> &at, std::vector<TracedStamp> &out, float ps,
                           const BrushCut *cut, int boil, uint32_t seed, size_t images, const Maker *maker)
{
  std::vector<Shown> shown;
  std::vector<TracedStamp> more;
  stamps_shown(laid, settings, own, from, at, boil, seed, images, shown, &more, maker);
  /* The stamps Fade In and Draw Into Gaps added, after those laid (their Shown's `src`). */
  std::vector<TracedStamp> joined;
  if (!more.empty()) {
    joined.reserve(from.size() + more.size());
    joined = from;
    joined.insert(joined.end(), more.begin(), more.end());
  }
  const std::vector<TracedStamp> &made = more.empty() ? from : joined;
  out.reserve(shown.size());
  const std::vector<float> keep = stamps_cut(laid, settings, ps, cut, made, shown);
  /* Each kept stamp's place among those made: a ribbon's slices next to each other there are joined again. */
  std::vector<size_t> srcs;
  srcs.reserve(shown.size());
  for (size_t i = 0; i < shown.size(); i++) {
    const Shown &sh = shown[i];
    TracedStamp s = made[sh.src];
    s.end_set = 0;
    float scale = sh.scale;
    if (keep[i] <= 0.0f || !sh.shows) {
      continue;
    }
    scale *= keep[i];
    s.x = sh.pos.x;
    s.y = sh.pos.y;
    s.rx *= scale;
    s.ry *= scale;
    s.blur *= scale;
    if (brush_aligned(own)) {
      s.angle += sh.turn;
    }
    s.angle += sh.boil_turn;
    s.line_dir += sh.turn;
    /* Fading by its strength, as the GPU's stamps (traced_line_dabs). */
    if (sh.alpha < 1.0f) {
      s.amount *= std::max(sh.alpha, 0.0f);
    }
    if (sh.image >= 0) {
      s.image = sh.image;
    }
    out.push_back(s);
    srcs.push_back(sh.src);
  }
  /* A ribbon's slices as one strip where it is now: each slice's far edge where the next one starts (round a closed
   * line, the last's where the first starts). */
  const bool round = laid.now.closed && out.size() > 1 && srcs.front() == 0 && srcs.back() + 1 == made.size();
  for (size_t k = 0; k + 1 < out.size() || (round && k + 1 == out.size()); k++) {
    TracedStamp &a = out[k];
    const size_t next = k + 1 < out.size() ? k + 1 : 0;
    const TracedStamp &b = out[next];
    if (a.slice_axis < 0 || b.slice_axis < 0 || (next != 0 && srcs[next] != srcs[k] + 1)) {
      continue;
    }
    const float dir = b.angle - b.slice_turn;
    const float half = b.slice_axis == 1 ? b.ry : b.rx;
    a.end_x = b.x - std::cos(dir) * half;
    a.end_y = b.y - std::sin(dir) * half;
    a.end_dir = dir;
    a.end_set = 1;
  }
}

/* A line being painted again each frame (traced_paint_memo_new): the painter's coats (what came out the same settled)
 * and the picture it made, with everything it was painted from but its stamps, which say what changed. */
struct PaintMemoLine {
  bool used = false;
  uint32_t seed = 0;
  float ps = 0.0f;
  BrushSettings settings;
  Color main, sub;
  const BrushImage *images = nullptr;
  std::shared_ptr<const LineArtArea> area;
  /* What it was painted over (empty: vector lines don't mix). */
  RasterImage under;
  TracedState st;
  std::map<int64_t, RasterTilePtr> tiles;
  uint64_t tick = 0;
};
/* A few, as one frame may paint more than one line (or one at more than one pixel size). */
struct TracedPaintMemo {
  std::mutex mutex;
  PaintMemoLine lines[4];
  uint64_t tick = 0;
};

/* The same pixels: the same tiles, or tiles made again of the same paint. */
static bool same_picture(const RasterImage &a, const RasterImage &b)
{
  if (a.pixel_size != b.pixel_size || a.tiles.size() != b.tiles.size()) {
    return false;
  }
  for (auto ia = a.tiles.begin(), ib = b.tiles.begin(); ia != a.tiles.end(); ++ia, ++ib) {
    if (ia->first != ib->first) {
      return false;
    }
    if (ia->second != ib->second && (!ia->second || !ib->second || ia->second->rgba != ib->second->rgba)) {
      return false;
    }
  }
  return true;
}

std::shared_ptr<TracedPaintMemo> traced_paint_memo_new()
{
  return std::make_shared<TracedPaintMemo>();
}

static std::atomic<int> g_painted_tiles{0};

int traced_line_painted_tiles()
{
  return g_painted_tiles.load();
}

/* A line's own picture (traced_line_paint, fitted_line_paint), its stamps in `in`: its dual tip laid on `laid`'s line
 * and carried onto it, mixing with `under`, its water edge, clipped to the line art around its first point. With a
 * memo, only the tiles its changed stamps reach are painted, into those kept from the last time. */
static bool line_picture(const LineLaid &laid, TracedPaintIn &in, const BrushSettings &settings, Color main,
                         Color sub, float ps, uint32_t seed, bool open_end, const RasterImage &under,
                         RasterImage &r_line, const std::shared_ptr<const LineArtWalls> &line_art,
                         const BrushCut *cut, TracedPaintMemo *memo = nullptr, bool memo_keep = true,
                         int boil = -1)
{
  in.layers = traced_layers_of(settings);
  for (TracedLayer &l : in.layers) {
    const LinePieces &on = laid.laid_on();
    std::vector<TracedStamp> stamps;
    std::vector<StampAt> at;
    /* Its own maker for what Fade In and Draw Into Gaps add (the brush's made them in the brush's pictures). */
    std::unique_ptr<Maker> maker;
    layer_stamps_on(on.pieces, on.pieces.empty() ? Place() : on.pieces[0].a, settings, l, laid.half / ps, main, sub,
                    ps, seed, stamps, &at, laid.from, laid.maker ? &maker : nullptr, boil);
    stamps_carried(laid, settings, *l.settings, stamps, at, l.stamps, ps, cut, boil, seed, l.images->size(),
                   maker.get());
  }
  if (!in.layers.empty()) {
    g_last_dual_stamps = in.layers[0].stamps;
  }
  in.r0 = std::max(laid.half / ps, 0.01f);
  in.ps = ps;
  in.main = main;
  /* A vector line never mixes: the reference's vector layers lay plain paint whatever the brush's Paint Mode (a mixing
   * wash drawn across a line of another colour took none of it up), so Smudge and Blend are for raster layers. */
  in.mix = false;
  in.lifted = !open_end;
  /* Stay Inside Line Art: the area around the line's first point as shown (the last one found kept, for a line
   * being drawn, painted again each time it grows). */
  std::shared_ptr<const LineArtArea> area;
  if (settings.stay_inside_line_art && line_art && !laid.now.pieces.empty()) {
    const float2 start = laid.now.pieces[0].a.pos;
    const int64_t x = int64_t(std::floor(start.x)), y = int64_t(std::floor(start.y));
    static std::mutex kept_mutex;
    static std::shared_ptr<const LineArtWalls> kept_walls;
    static std::shared_ptr<const LineArtArea> kept_area;
    static int64_t kept_x = 0, kept_y = 0;
    bool found = false;
    {
      const std::lock_guard<std::mutex> lock(kept_mutex);
      if (kept_walls == line_art && kept_x == x && kept_y == y) {
        area = kept_area;
        found = true;
      }
    }
    if (!found) {
      area = line_art_area(*line_art, x, y);
      const std::lock_guard<std::mutex> lock(kept_mutex);
      kept_walls = line_art;
      kept_area = area;
      kept_x = x;
      kept_y = y;
    }
    in.area = area.get();
  }

  TracedState fresh;
  TracedState *state = &fresh;
  PaintMemoLine *kept = nullptr;
  std::unique_lock<std::mutex> memo_lock;
  if (memo) {
    memo_lock = std::unique_lock<std::mutex>(memo->mutex);
    /* This line's (by its seed, pixel, brush and colours: lines on one layer may share a seed, two painted in the same
     * frame), else the one used longest ago. */
    for (PaintMemoLine &line : memo->lines) {
      if (line.used && line.seed == seed && line.ps == ps && line.main == main && line.sub == sub &&
          line.settings == settings)
      {
        kept = &line;
      }
    }
    if (!kept && memo_keep) {
      kept = &memo->lines[0];
      for (PaintMemoLine &line : memo->lines) {
        kept = line.tick < kept->tick ? &line : kept;
      }
    }
  }
  if (kept) {
    const bool same = kept->used && kept->seed == seed && kept->ps == ps && kept->settings == settings &&
                      kept->main == main && kept->sub == sub && kept->images == in.images.data() &&
                      kept->area == area && (!in.mix || same_picture(kept->under, under));
    if (!same && !memo_keep) {
      /* Painted from other settings: painted whole, the line kept as it was. */
      kept = nullptr;
      memo_lock.unlock();
    }
    else if (!same) {
      *kept = PaintMemoLine();
      kept->used = true;
      kept->seed = seed;
      kept->ps = ps;
      kept->settings = settings;
      kept->main = main;
      kept->sub = sub;
      kept->images = in.images.data();
      kept->area = area;
      if (in.mix) {
        kept->under = under;
      }
    }
  }
  if (kept) {
    kept->tick = ++memo->tick;
    state = &kept->st;
    r_line.tiles = kept->tiles;
  }
  else if (memo_lock.owns_lock()) {
    /* Not there (and nothing new kept): painted whole, other lines free to use the memo meanwhile. */
    memo_lock.unlock();
  }
  TracedState &st = *state;
  if (settings.grain && !settings.grain_name.empty()) {
    std::lock_guard<std::mutex> lock(g_line_grain_mutex);
    const BrushImage *picture = grain_image(settings.grain_name);
    st.grain = picture && picture->width > 0 ? grain_of(*picture) : nullptr;
    st.grain_name = settings.grain_name;
  }
  std::vector<int64_t> keys;
  std::vector<RasterTilePtr> made;
  std::vector<char> emitted;
  /* Each tile: the line's own paint there, premultiplied, over nothing (the drawing lays it over what is under it in
   * its place among the shapes). */
  traced_paint(
      st, in, under,
      [&](const std::vector<int64_t> &k) {
        keys = k;
        made.assign(keys.size(), nullptr);
        emitted.assign(keys.size(), 0);
      },
      [&](size_t k, int64_t key, int64_t, int64_t, int x0, int y0, int x1, int y1, const auto &stroke_px) {
        emitted[k] = 1;
        if (kept) {
          /* The tile as it was, its changed pixels painted again (each as raster_tile_make stores it). */
          std::vector<uint16_t> halves(size_t(T) * T * 4, 0);
          if (const auto was = r_line.tiles.find(key); was != r_line.tiles.end()) {
            std::memcpy(halves.data(), was->second->rgba.data(), halves.size() * sizeof(uint16_t));
          }
          for (int y = y0; y < y1; y++) {
            for (int x = x0; x < x1; x++) {
              float a = 0.0f, edged[3];
              const float *rgb = nullptr;
              stroke_px(x, y, a, rgb, edged);
              uint16_t *o = &halves[(size_t(y) * T + size_t(x)) * 4];
              if (a > 0.0f && rgb) {
                o[0] = raster_half(rgb[0] * a);
                o[1] = raster_half(rgb[1] * a);
                o[2] = raster_half(rgb[2] * a);
                o[3] = raster_half(a);
              }
              else {
                std::fill(o, o + 4, uint16_t(0));
              }
            }
          }
          made[k] = raster_tile_from_halves(std::move(halves));
          return;
        }
        std::vector<float> rgba(size_t(T) * T * 4, 0.0f);
        for (int y = y0; y < y1; y++) {
          for (int x = x0; x < x1; x++) {
            float a = 0.0f, edged[3];
            const float *rgb = nullptr;
            stroke_px(x, y, a, rgb, edged);
            if (a > 0.0f && rgb) {
              float *o = &rgba[(size_t(y) * T + size_t(x)) * 4];
              o[0] = rgb[0] * a;
              o[1] = rgb[1] * a;
              o[2] = rgb[2] * a;
              o[3] = a;
            }
          }
        }
        made[k] = raster_tile_make(rgba.data());
      });
  for (size_t k = 0; k < keys.size(); k++) {
    if (made[k]) {
      r_line.tiles[keys[k]] = std::move(made[k]);
    }
    else if (emitted[k]) {
      /* Nothing left there. */
      r_line.tiles.erase(keys[k]);
    }
  }
  if (kept) {
    kept->tiles = r_line.tiles;
  }
  g_painted_tiles = int(std::count(emitted.begin(), emitted.end(), char(1)));
  return true;
}


bool traced_line_paint(const VectorDrawing &shown, const Shape &shown_shape, const VectorDrawing *rest,
                       const Shape *rest_shape, const BrushSettings &settings, Color main, Color sub, float ps,
                       uint32_t seed, bool open_end, const RasterImage &under, RasterImage &r_line,
                       std::shared_ptr<const LineArtWalls> line_art, const BrushCut *cut, TracedLineMemo *line_memo,
                       TracedPaintMemo *paint_memo, bool paint_memo_keep, int boil)
{
  OANIM_PROFILE("traced_line_paint");
  r_line.tiles.clear();
  const Brush *brush = brush_find(settings.name);
  if (!brush) {
    return false;
  }
  const std::vector<BrushImage> &images = brush_tip_images(*brush, settings);
  if (images.empty()) {
    return false;
  }
  ps = std::max(ps, 1e-9f);
  r_line.pixel_size = ps;
  LineLaid laid;
  if (!line_laid(shown, shown_shape, rest, rest_shape, settings, images, main, sub, ps, seed, open_end, laid,
                 line_memo, boil))
  {
    return true;
  }
  TracedPaintIn in{settings, *brush, images};
  stamps_carried(laid, settings, settings, laid.stamps, laid.at, in.stamps, ps, cut, boil, seed, images.size(),
                 laid.maker.get());
  return line_picture(laid, in, settings, main, sub, ps, seed, open_end, under, r_line, line_art, cut, paint_memo,
                      paint_memo_keep, boil);
}

void traced_picture_over(RasterImage &under, const RasterImage &over)
{
  for (const auto &[key, tile] : over.tiles) {
    RasterTilePtr &into = under.tiles[key];
    if (!into) {
      into = tile;
      continue;
    }
    /* Where the line on top has nothing, covers whole, or has nothing under it, a pixel is one of the two as it was
     * (the sum below gives the same halves; a -0 aside, which it may turn into 0, so those go the long way): a line's
     * tiles are mostly empty, and the lines under the next that mixes are laid so again at each redraw. */
    const auto copied = [](const uint16_t *from, uint16_t *to) {
      std::memcpy(to, from, 4 * sizeof(uint16_t));
    };
    const auto no_minus_zero = [](const uint16_t *p) {
      return p[0] != 0x8000u && p[1] != 0x8000u && p[2] != 0x8000u && p[3] != 0x8000u;
    };
    const auto all_zero = [](const uint16_t *p) { return (p[0] | p[1] | p[2] | p[3]) == 0; };
    std::vector<uint16_t> halves(size_t(T) * T * 4);
    for (size_t i = 0; i < halves.size(); i += 4) {
      const uint16_t *top = &tile->rgba[i], *below = &into->rgba[i];
      if (all_zero(top) && no_minus_zero(below)) {
        copied(below, &halves[i]);
        continue;
      }
      if ((top[3] == 0x3c00u || all_zero(below)) && no_minus_zero(top)) {
        copied(top, &halves[i]);
        continue;
      }
      const float a = raster_float(tile->rgba[i + 3]);
      for (size_t c = 0; c < 4; c++) {
        halves[i + c] = raster_half(raster_float(tile->rgba[i + c]) + (1.0f - a) * raster_float(into->rgba[i + c]));
      }
    }
    into = raster_tile_from_halves(std::move(halves));
  }
  std::erase_if(under.tiles, [](const auto &item) { return !item.second; });
}

}  // namespace oanim
