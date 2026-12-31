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

#include "gpu/flat_end.hh"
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
#include <numeric>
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

/* std::floor as an int, for the places a painter reads by the million (a library call each, on the plainest x86-64). */
static inline int floor_int(float x)
{
  const int i = int(x);
  return i - int(float(i) > x);
}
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
    /* The box its ink lies in, in texels [ink_x0, ink_x1) x [ink_y0, ink_y1), rows from the top (none: empty). */
    int ink_x0 = 0, ink_y0 = 0, ink_x1 = 0, ink_y1 = 0;
  };
  std::vector<Level> levels;
  /* How many times more it may be halved to be read (BRUSH_PICTURE_HALVINGS less those it was loaded with). */
  int most = BRUSH_PICTURE_HALVINGS;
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
  tip->most = std::max(BRUSH_PICTURE_HALVINGS - image.halved, 0);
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
  for (TracedTip::Level &l : tip->levels) {
    l.ink_x0 = l.w;
    l.ink_y0 = l.h;
    for (int y = 0; y < l.h; y++) {
      const float *row = l.a.data() + size_t(y) * size_t(l.w);
      int x0 = 0, x1 = l.w;
      while (x0 < l.w && !(row[x0] > 0.0f)) {
        x0++;
      }
      if (x0 == l.w) {
        continue;
      }
      while (!(row[x1 - 1] > 0.0f)) {
        x1--;
      }
      l.ink_x0 = std::min(l.ink_x0, x0);
      l.ink_x1 = std::max(l.ink_x1, x1);
      l.ink_y0 = std::min(l.ink_y0, y);
      l.ink_y1 = y + 1;
    }
  }
  return tip;
}

/* A picture's tip with its halved copies, the last few made kept for every line painted from the picture: made for each
 * line painted whole, a big picture's took longer than a small line's paint. An image's id is never another picture's.
 * At most TIPS_KEPT_BYTES of those no painter holds. */
static std::shared_ptr<const TracedTip> tip_kept_of(const BrushImage &image)
{
  constexpr size_t TIPS_KEPT_BYTES = size_t(64) << 20;
  struct Kept {
    uint64_t id = 0;
    size_t bytes = 0;
    std::shared_ptr<const TracedTip> tip;
  };
  static std::mutex mutex;
  /* The one asked for last at the end. */
  static std::vector<Kept> kept;
  const size_t texels = size_t(std::max(image.width, 0)) * size_t(std::max(image.height, 0));
  if (texels == 0 || image.rgba.size() < texels * 4) {
    /* Not read in yet. */
    return tip_of(image);
  }
  {
    const std::lock_guard<std::mutex> lock(mutex);
    for (size_t i = kept.size(); i-- > 0;) {
      if (kept[i].id == image.id) {
        std::rotate(kept.begin() + ptrdiff_t(i), kept.begin() + ptrdiff_t(i) + 1, kept.end());
        return kept.back().tip;
      }
    }
  }
  const std::shared_ptr<const TracedTip> tip = tip_of(image);
  Kept one;
  one.id = image.id;
  one.tip = tip;
  for (const TracedTip::Level &l : tip->levels) {
    one.bytes += (l.a.capacity() + l.rgb.capacity()) * sizeof(float);
  }
  /* (Those let go of are freed after the lock.) */
  std::vector<Kept> gone;
  const std::lock_guard<std::mutex> lock(mutex);
  for (const Kept &k : kept) {
    if (k.id == image.id) {
      /* Another thread's, made meanwhile. */
      return k.tip;
    }
  }
  kept.push_back(std::move(one));
  size_t bytes = 0, first = kept.size();
  while (first > 0 && bytes + kept[first - 1].bytes <= TIPS_KEPT_BYTES) {
    bytes += kept[--first].bytes;
  }
  gone.assign(std::make_move_iterator(kept.begin()), std::make_move_iterator(kept.begin() + ptrdiff_t(first)));
  kept.erase(kept.begin(), kept.begin() + ptrdiff_t(first));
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

/* A picture's paper: the last few made kept (by the picture's own number, new each time one is loaded), and any still in
 * use. A line being drawn asked for its own every frame, 4 ms of adding up halved copies for one 2048 square. */
static std::shared_ptr<const TracedGrain> grain_of(const BrushImage &image)
{
  struct Kept {
    uint64_t id = 0;
    std::weak_ptr<const TracedGrain> paper;
  };
  constexpr size_t LAST = 2;
  static std::mutex mutex;
  static std::vector<Kept> kept;
  static std::shared_ptr<const TracedGrain> last[LAST];
  const std::lock_guard<std::mutex> lock(mutex);
  const auto used = [&](const std::shared_ptr<const TracedGrain> &paper) {
    if (last[0] != paper) {
      last[1] = std::move(last[0]);
      last[0] = paper;
    }
    return paper;
  };
  kept.erase(std::remove_if(kept.begin(), kept.end(), [](const Kept &k) { return k.paper.expired(); }), kept.end());
  for (const Kept &k : kept) {
    if (k.id == image.id && image.id != 0) {
      if (const std::shared_ptr<const TracedGrain> paper = k.paper.lock()) {
        return used(paper);
      }
    }
  }
  auto g = std::make_shared<TracedGrain>();
  g->levels = grain_levels(image);
  double sum = 0.0;
  for (const float t : g->levels[0].t) {
    sum += t;
  }
  g->mean = float(sum / double(std::max<size_t>(g->levels[0].t.size(), 1))) + BRUSH_GRAIN_PIVOT_OVER_MEAN;
  kept.push_back({image.id, g});
  return used(g);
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
  /* The tile's own column or row for one anywhere on the paper (the divisions, slow, only outside the first tile, and
   * once a place: the texel after it is the next one, or the first again). */
  const auto wrapped = [](int at, int size) {
    if (at >= 0 && at < size) {
      return at;
    }
    at %= size;
    return at < 0 ? at + size : at;
  };
  if (between) {
    const float fu = u - 0.5f, fv = v - 0.5f;
    const int i = floor_int(fu), j = floor_int(fv);
    const float a = fu - float(i), b = fv - float(j);
    const int i0 = wrapped(i, l.w), j0 = wrapped(j, l.h);
    const int i1 = i0 + 1 == l.w ? 0 : i0 + 1, j1 = j0 + 1 == l.h ? 0 : j0 + 1;
    const float *r0 = l.t.data() + size_t(j0) * size_t(l.w), *r1 = l.t.data() + size_t(j1) * size_t(l.w);
    t = (r0[i0] * (1.0f - a) + r0[i1] * a) * (1.0f - b) + (r1[i0] * (1.0f - a) + r1[i1] * a) * b;
  }
  else {
    /* A pixel's corner is often on a texel's very edge, where a frame's side worked out as 2499.9998 pixels would read
     * the texel before (and past 4096 pixels, where a float is coarser, the right one again). */
    constexpr float TEXEL_TIE = 1.0f / 256.0f;
    t = l.t[size_t(wrapped(floor_int(v + TEXEL_TIE), l.h)) * size_t(l.w) +
            size_t(wrapped(floor_int(u + TEXEL_TIE), l.w))];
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
  return brush_grain_amount(g.mode, a, t, d, flow, g.emphasize, g.invert ? 1.0f - g.grain->mean : g.grain->mean);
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
  /* A vector line's point put there since it was drawn (MeshPoint::added). */
  bool added = false;
  /* A vector line's point's own opacity (MeshPoint::opacity), capping its stamps' opacity. */
  float opacity = 1.0f;
  /* Its line is a pen's that leaned (places_lean_settle): Follow Pen Direction turns it. */
  bool leans = false;
  /* Kept by Post-Smoothing: the path runs through its places as one smooth curve (spline_tangents). */
  bool spline = false;
  /* How many more reports the pen sent from here before it moved on (Continuous Spraying). */
  int held = 0;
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
  /* A line's last piece where the pen left the paper at no pressure: which of its ends that is (`b` at 1, `a` at -1 as
   * pieces_reversed turns it round, 0 on every other piece), for the last stamps' pressure (pen_left_pressure). */
  int pen_left = 0;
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

/* The derivative at each of `at` of the natural cubic spline through them, one step of its parameter from each to the next:
 * smooth to its second derivative, which is 0 at both ends. Its equations (1, 4, 1 inside, 2, 1 at the ends) solved by
 * elimination down and substitution back. */
static void spline_tangents(const std::vector<float2> &at, std::vector<float2> &r_tangent)
{
  const size_t n = at.size();
  r_tangent.assign(n, float2(0.0f, 0.0f));
  if (n < 2) {
    return;
  }
  if (n == 2) {
    r_tangent[0] = r_tangent[1] = at[1] - at[0];
    return;
  }
  std::vector<float> over(n, 0.0f);
  over[0] = 0.5f;
  r_tangent[0] = (at[1] - at[0]) * 1.5f;
  for (size_t i = 1; i < n; i++) {
    const bool last = i + 1 == n;
    const float2 right = (last ? at[i] - at[i - 1] : at[i + 1] - at[i - 1]) * 3.0f;
    const float pivot = (last ? 2.0f : 4.0f) - over[i - 1];
    over[i] = 1.0f / pivot;
    r_tangent[i] = (right - r_tangent[i - 1]) / pivot;
  }
  for (size_t i = n - 1; i-- > 0;) {
    r_tangent[i] = r_tangent[i] - r_tangent[i + 1] * over[i];
  }
}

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
  if (s[0].spline && s[n - 1].spline) {
    std::vector<float2> at(n), m;
    for (size_t i = 0; i < n; i++) {
      at[i] = s[i].pos;
    }
    spline_tangents(at, m);
    for (size_t i = 0; i + 1 < n; i++) {
      out.push_back({s[i], s[i + 1], at[i] + m[i] / 3.0f, at[i + 1] - m[i + 1] / 3.0f});
    }
    return out;
  }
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

/* A line's opacity as it is laid on: in whole 255ths with Edge Inside (brush_whole_level). */
static float line_opacity(const BrushSettings &b, float opacity)
{
  return b.edge_inside ? brush_whole_level(opacity) : std::clamp(opacity, 0.0f, 1.0f);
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

/* Marks the piece a pen's lifted line runs down to no pressure on, its last (Piece::pen_left): the stabilizer ends the
 * line there. (A finger's line is ramped by pressure_ramp_end, a mouse's keeps its pressure.) */
static void piece_pen_left_mark(std::vector<Piece> &pieces)
{
  if (!pieces.empty() && pieces.back().b.pressure <= 0.0f && pieces.back().a.pressure > 0.0f) {
    pieces.back().pen_left = 1;
  }
}

/* The pressure of a stamp `t` along a piece the pen left the paper on (Piece::pen_left). A brush whose Size or Opacity
 * reads the pressure follows it down to none evenly along the curve, as between any two places (place_mix; a line that
 * starts at no pressure rises so too): the reference's pressure goes by the curve's parameter, whatever the handles
 * (its ramps from no pressure, all along them, for every brush measured). Any other runs down to half of it, so the
 * last stamp, as the reference's lifted lines' last stamps did, lays half the flow (and thickness, and anything else
 * read by pressure) of the one before. */
static float pen_left_pressure(const BrushSettings &b, const Piece &p, float t)
{
  const float least = b.dynamics[BrushDynamic::Size][BrushInput::Pressure].on ||
                              b.dynamics[BrushDynamic::Opacity][BrushInput::Pressure].on ?
                          0.0f :
                          0.5f;
  const float before = p.pen_left > 0 ? p.a.pressure : p.b.pressure;
  const float gone = std::clamp(p.pen_left > 0 ? t : 1.0f - t, 0.0f, 1.0f);
  return before * (1.0f - (1.0f - least) * gone);
}

/* The path through the places (path_pieces, in the line's pixels) with a lifted line's end ramped down
 * (pressure_ramp_end), or a pen's marked (piece_pen_left_mark). */
static std::vector<Piece> traced_path(const std::vector<Place> &places, const BrushSettings &settings,
                                      const TracedLook &look, bool lifted)
{
  std::vector<Piece> pieces = path_pieces(places);
  pressure_ramp_end(pieces, settings, look, lifted);
  if (lifted && !look.touch && !look.mouse) {
    piece_pen_left_mark(pieces);
  }
  return pieces;
}

using Inputs = BrushInputs;

/* The line's one random number for a setting (the Line input): its seed's, each setting's its own, drawn from none of the
 * stamps' streams, so a brush that doesn't use it lays every line as it did. */
static float line_random(uint32_t seed, BrushDynamic which)
{
  return float(traced_mix64((uint64_t(seed) << 32) | (0x4c696e65u + uint64_t(which))) >> 40) / float(1 << 24);
}

/* A setting's multiplier (brush_dynamic), its random input the stream's next number. */
static float dynamic(const BrushSettings &b, BrushDynamic which, Inputs in, TracedStream &rnd, float *r_random = nullptr)
{
  in.line = line_random(in.line_seed, which);
  return brush_dynamic(b.dynamics[which], in, [&]() { return rnd.next(); }, r_random);
}

/* A setting's multiplier from its inputs but the random one, which draws nothing. */
static float dynamic_steady(const BrushSettings &b, BrushDynamic which, Inputs in)
{
  in.line = line_random(in.line_seed, which);
  BrushDynamics steady = b.dynamics[which];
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
  float line_white = 1.0f;
  /* A picture tip's white end as the line starts (LineColors::white). */
  float start_white = 1.0f;
  bool line_colors = false;
  /* The stream every stamp's Layer Color share takes its random number from then, so the line keeps one. */
  TracedStream line_share_rnd;
  bool erase = false;
  /* An image tip, not the Round one. */
  bool image_tip = false;
  /* Mixing with what is under it (raster layers, Smudge, Blend or Carry, not erasing). */
  bool mix = false;
  /* It mixes as Carry does, laying paint of its own (a Smudge or a Blend with Brush Layers showing too, see
   * brush_wet_mode): its opacity dynamics stay. */
  bool carry = false;
  /* Continuous Spraying (raster layers): each of the pen's reports lays a stamp at least. */
  bool each_report = false;
  /* Scattering's Fixed Places (in the scatter's reach), read once a stroke. */
  std::vector<float2> spray_places;
  /* Ribbon: how far into its picture the band is (0-1), the picture and flips it is showing, and the random stream as
   * it was at the picture's start (each of its slices draws the same numbers: one picture, one size jitter). */
  float ribbon_at = 0.0f;
  int ribbon_image = 0, ribbon_flips = 0, ribbon_node = 0;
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
  /* The line's seed, for its Line input (every brush layer's the same), and the Distance input's length (pixels). */
  uint32_t line_seed = 0;
  float distance_px = 1.0f;
  BrushDistance distance_mode = BrushDistance::Once;
  /* How much larger than its size a soft Round tip with Edge Inside is given, to fade as wide as it (soft_tip_reach). */
  float reach = 1.0f;
};

/* With Edge Inside a soft Round tip's size is given grown, from 1.5 times (softest) to 1 (hard), and the least sizes a
 * stamp is drawn at (SUB_PIXEL_RADIUS, THIN_HALF_LEAST) grow with it: read off the reference's lone soft stamps, 5 and
 * 8 pixels long and thinner than two, whose middles are the falloff's a grown pixel out, to a level. How soft from
 * where the falloff is at half, 0.35 of the way from the hard middle to the edge. */
static float soft_tip_grown(const BrushSettings &b, bool image_tip)
{
  if (image_tip || b.falloff == int(BrushFalloff::Constant) || b.falloff == int(BrushFalloff::Random)) {
    return 1.0f;
  }
  float in = 0.0f, out = 1.0f;
  for (int i = 0; i < 12; i++) {
    const float t = 0.5f * (in + out);
    (brush_falloff_at(b, t, 0) > 0.5f ? in : out) = t;
  }
  return 1.5f - 0.5f * std::clamp((in - 0.35f) / 0.65f, 0.0f, 1.0f);
}
static float soft_tip_reach(const BrushSettings &b, bool image_tip)
{
  return b.edge_inside ? soft_tip_grown(b, image_tip) : 1.0f;
}

/* Detail's Auto: what painting a line costs, for each pixel of its length: a stamp's area over the pixels to the next
 * (never counted under PAINT_COST_STEP_LEAST), times what a pixel of the tip takes (the Round tip 1, up to twice that
 * the softer it is, a picture 3, one of several pictures 6, 2 more with a paper; half with no Anti-aliasing), times a
 * spray's particles a place. Past PAINT_COST_HALF it is painted at half the canvas's detail, past PAINT_COST_QUARTER at
 * a quarter. Dynamics don't count. Read off 3400 of the reference's lines, 10 to 1200 pixels wide: each size where one
 * changed lies where this puts it. */
static constexpr double PAINT_COST_HALF = 30000.0, PAINT_COST_QUARTER = 100000.0;
static constexpr double PAINT_COST_STEP_LEAST = 2.0;

/* The cost of a tip `width` pixels (of `ps`) wide as drawn, of `images` pictures. */
static double paint_cost(const BrushSettings &b, float width, float ps, size_t images)
{
  const bool image_tip = b.name != BRUSH_ROUND_TIP;
  const double given_share = std::max(b.given_size, 0.0f);
  double given = double(width) * given_share, count = 1.0;
  if (brush_scatters(b) && brush_sprays(b)) {
    given = given_share * std::max(b.particle_size, 0.0f) *
            (b.particle_unit == int(BrushParticleUnit::Pixels) ? 1.0 / ps : double(width));
    count = std::clamp(b.count, 1, BRUSH_COUNT_MOST);
  }
  const double thick = std::clamp(b.roundness, 0.01f, 1.0f);
  /* A size in whole pixels as that number, the spacing as it was typed (0.04, not the float nearest it), and the step as
   * a float rounds it: a line exactly at a limit isn't past it. */
  given = std::round(given * 1000.0) / 1000.0;
  const double spacing = std::round(double(std::max(b.spacing, 0.0f)) * 1e6) / 1e6;
  const double step = std::max(double(float(spacing * (b.spacing_thin ? thick : 1.0) * given)),
                               PAINT_COST_STEP_LEAST);
  double each = image_tip ? (images > 1 ? 6.0 : 3.0) : 2.0 * soft_tip_grown(b, false) - 1.0;
  if (b.grain && !b.grain_name.empty()) {
    each += 2.0;
  }
  if (!(b.anti_alias > 0.0f)) {
    each *= 0.5;
  }
  return given * given * thick * count / step * each;
}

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

/* A colour change's reach on one part of a colour (0-1): from `from` to `to`, and where in it a stamp lands (`at`,
 * 0-1). The ends are held to what the part has room for before the place between them is found, so a random change on
 * a colour near black or white spreads over what is left and doesn't pile up at the end, as the reference's do (black
 * changed by up to 20% either way comes out evenly 0 to 20% bright). */
struct ColorPart {
  float from = 0.0f, to = 0.0f, at = 0.0f;
  bool on() const { return from != 0.0f || to != 0.0f; }
  float of(float v) const
  {
    const float a = std::clamp(v + from, 0.0f, 1.0f), b = std::clamp(v + to, 0.0f, 1.0f);
    return a + (b - a) * at;
  }
};

/* A part's change for colours that change together (`v`, that part of each of the `n`): one number for all of them, its
 * ends held to the largest room any of them has, as the reference's two colours do (a bright main colour beside a darker
 * second one goes on past white). For one colour it is ColorPart::of's. */
static float color_part_change(const ColorPart &p, const float *v, int n)
{
  float a = 0.0f, b = 0.0f;
  for (int i = 0; i < n; i++) {
    const float x = std::clamp(v[i] + p.from, 0.0f, 1.0f) - v[i], y = std::clamp(v[i] + p.to, 0.0f, 1.0f) - v[i];
    a = i == 0 || std::fabs(x) > std::fabs(a) ? x : a;
    b = i == 0 || std::fabs(y) > std::fabs(b) ? y : b;
  }
  return a + (b - a) * p.at;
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

/* `b`'s colour changes made: `hue` (1 half a turn), `ds` and `dv` on the colours `b.color_target` picks (color_change's
 * rules). */
static void color_parts_change(const BrushSettings &b, const ColorPart &hue, const ColorPart &ds, const ColorPart &dv,
                               Color &main, Color &sub, float &white)
{
  const float dh = 0.5f * (hue.from + (hue.to - hue.from) * hue.at);
  if (dh == 0.0f && !ds.on() && !dv.on()) {
    return;
  }
  const BrushColorTarget target = BrushColorTarget(b.color_target);
  const bool main_alone = target == BrushColorTarget::MainAlone, main_moves = target != BrushColorTarget::Sub;
  const bool sub_moves = target != BrushColorTarget::Main ? !main_alone : b.layer_color_on;
  /* Two colours both seen change by the same amount; a second one that isn't (no Layer Color) has no say. */
  const auto change = [&](Color *const *colors, int n) {
    float sats[2], values[2];
    int sats_n = 0;
    for (int i = 0; i < n; i++) {
      const float rgb[3] = {std::clamp(colors[i]->r, 0.0f, 1.0f), std::clamp(colors[i]->g, 0.0f, 1.0f),
                            std::clamp(colors[i]->b, 0.0f, 1.0f)};
      float h, sat;
      rgb_to_hsv(rgb, h, sat, values[i]);
      if (sat > 0.0f) {
        sats[sats_n++] = sat;
      }
    }
    const float by_sat = color_part_change(ds, sats, sats_n), by_value = color_part_change(dv, values, n);
    for (int i = 0; i < n; i++) {
      color_shift(*colors[i], dh, by_sat, by_value);
    }
  };
  Color *const both[2] = {&main, &sub};
  if (main_moves && sub_moves && b.layer_color_on) {
    change(both, 2);
  }
  else {
    if (main_moves) {
      change(both, 1);
    }
    if (sub_moves) {
      change(both + 1, 1);
    }
  }
  if (target != BrushColorTarget::Main && !main_alone) {
    white = dv.of(white);
  }
}

/* The colour changes on `main` and `sub` (a stamp's colours, from stamp_colors; or with Change Every Whole Stroke,
 * `color_per_line`, the line's once, from maker_line_start): the Color section's Hue, Saturation and Brightness Shift
 * (`b.hue_drift`, `b.sat_drift`, `b.val_drift`, 0-1). Each Shift is the most it moves its part: its dynamics' steady
 * inputs (pressure, tilt, speed, taper) scale it and its Random input picks where in it each stamp lands, from min to
 * max (the row sets -100% to 100% when the Shift is first raised: either way, as its tooltip says; a minimum of 0 makes
 * it one way, and with the Random input off it is a steady shift). Hue Shift's 100% is half a turn of the hue circle,
 * the furthest a hue can move from where it was, so the range at 100% reaches every hue; Saturation and Brightness
 * Shift's 100% the whole of their 0-1 range (color_shift). Only with Color on (`b.color_dynamics`), never erasing; on
 * the colours `b.color_target` picks (Main moves both with Layer Color on: its colour is a stamp's second colour, so a
 * stamp's two colours change together). Both colours change alike, by the same numbers. Each part's number comes from a
 * stream of its own forked from `rnd` (forks 1 to 3; stamp_colors' Layer Color share takes 0), `rnd` left as it is,
 * so the stamps' other numbers stay as they are and a redraw changes the colours alike. `white`, the white end of a
 * tip screened with the line's colour (TracedStamp::white), changes with the sub colour: brighter or darker only, a
 * grey having no hue or saturation to move. */
static void color_change(const Maker &m, const Inputs &in, TracedStream &rnd, Color &main, Color &sub, float &white)
{
  const BrushSettings &b = m.b;
  if (!b.color_dynamics || m.erase) {
    return;
  }
  const auto shift = [&](BrushDynamic which, float amount, uint64_t part) {
    const float most = std::clamp(amount, 0.0f, 1.0f);
    ColorPart out;
    if (!(most > 0.0f)) {
      return out;
    }
    const BrushDynamics &d = b.dynamics[which];
    const float steady = most * dynamic_steady(b, which, in);
    const BrushInputDynamics &random = d.inputs[size_t(BrushInput::Random)];
    if (!random.on) {
      out.from = out.to = steady;
      return out;
    }
    TracedStream draw = rnd.fork(part);
    out.from = steady * random.min;
    out.to = steady * random.max;
    out.at = brush_input_curve(random, draw.next());
    return out;
  };
  color_parts_change(b, shift(BrushDynamic::Hue, b.hue_drift, 1), shift(BrushDynamic::Saturation, b.sat_drift, 2),
                     shift(BrushDynamic::Value, b.val_drift, 3), main, sub, white);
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
  float white = 1.0f;
  float sub_share = 0.0f;
};

static StampColors stamp_colors(const Maker &m, const Inputs &in, TracedStream &rnd)
{
  const BrushSettings &b = m.b;
  StampColors c;
  c.main = m.line_colors ? m.line_main : m.main;
  c.sub = m.line_colors ? m.line_sub : m.sub;
  c.white = m.line_colors ? m.line_white : m.start_white;
  /* Layer Color's strength (an older brush's Sub Colour where it is off), through the same dynamics. */
  /* With Change Every Whole Stroke its Random input is one number for the line, its other inputs still each stamp's. */
  TracedStream share_rnd = m.line_colors ? m.line_share_rnd : rnd.fork(0);
  c.sub_share = std::clamp((b.layer_color_on ? b.layer_color_strength : b.sub_color) *
                               dynamic(b, BrushDynamic::SubColor, in, share_rnd),
                           0.0f, 1.0f);
  if (!b.color_per_line) {
    color_change(m, in, rnd, c.main, c.sub, c.white);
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
  /* Which of the tip's images it uses goes by this number (a line's count of the images it has laid) in place of the
   * stamp's own. */
  int64_t image_n = -1;
};

/* The parts of a stamp that take random numbers, each from a stream of its own (make_stamp): the stamp draws one
 * number from the line's stream, and each part's stream is forked from it, so a part switched on or off, or drawing
 * more or fewer numbers, leaves every other part's numbers as they were. */
enum class StampDraw : uint64_t {
  Size = 1, Image, FlipX, FlipY, Rotation, Jitter, Thickness, Opacity, OpacityJitter, Flow, Grain, Colors, Paint,
  Density, Blur, Spacing, Pickup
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
/* How much a spray's hard round particle grows with Edge Inside (make_stamp), pixels of radius. */
static constexpr float PARTICLE_HARD_MORE = 0.1f;
/* What a full-thickness stamp drawn as a squashed one is squashed by: just enough for round_tip_inside to take it so. */
static constexpr float SQUASHED_LEAST = 0.998f;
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

/* How far past its edge a picture tip's stamp reaches with Anti-aliasing, in pixels: a pixel whose middle is outside
 * may have a tap half a pixel left and up of it inside (tip_sample). */
static constexpr float TIP_TAPS_REACH = 0.71f;
/* How little past a Stretched slice's edge a pixel counts as on it still, in pixels (stamp_cover). */
static constexpr float SLICE_HAIR = 1e-3f;

/* The least step (pixels) of a brush whose edge is drawn inside its size (Edge Inside), as the reference steps, for a
 * stamp of radius `r` and thickness `thick`: a pixel, however thin the line, and for a squashed stamp the share of a
 * pixel its narrower side is of its longer (that side as drawn, no thinner than two pixels), down to half of one. Read
 * off how far apart the reference kept its stamps at sizes 1 to 200: at a thickness of 0.45, 1 px at sizes 1 and 2,
 * 0.667 at 3 and 0.5 from 5 up; at 0.6, 0.6. */
static float stamp_step_pixel(float r, float thick)
{
  const float half = std::max(r, SUB_PIXEL_RADIUS);
  return std::clamp(std::max(half * std::clamp(thick, 0.0f, 1.0f), THIN_HALF_LEAST) / half, 0.5f, 1.0f);
}

/* The step (pixels) the Spacing alone asks for after a stamp of radius `r` and thickness `thick`, however short
 * (stamp_step holds it to the least step). */
static float stamp_step_asked(const BrushSettings &b, float r, float thick, float spaced)
{
  const float across = b.spacing_thin ? std::clamp(thick, 0.0f, 1.0f) : 1.0f;
  return 2.0f * std::max(r, 0.0f) * across * std::max(b.spacing, 0.0f) * std::max(spaced, 0.0f);
}

/* The step (pixels) from a stamp of the brush's given size `r` (its radius, pixels) and thickness `thick`, the
 * spacing's dynamics `spaced`: Spacing is a share of the stamp's diameter, narrowed by its thickness too where it is
 * squashed with `spacing_thin`, so a thin stamp moving across its thin side stays solid; never under
 * stamp_step_least of its narrower side, measured from `floor_r` (the radius before a stamp under a pixel is drawn a
 * pixel round) where given, else `r`. With Edge Inside the least step goes by `least_thick` where given: the thickness
 * but its random input, which each stamp's own step follows but the least doesn't. In the reference a line 8 pixels
 * wide squashed at random down to 0.2 lays the ink of one stepping a whole pixel (ours a third more, stepping closer
 * with every thin stamp), and at 200 pixels, where no step is so short, the two agree either way. */
static float stamp_step(const BrushSettings &b, float r, float thick, float spaced, float floor_r = -1.0f,
                        float least_thick = -1.0f)
{
  const float step = stamp_step_asked(b, r, thick, spaced);
  const float least = b.edge_inside ? stamp_step_pixel(r, least_thick >= 0.0f ? least_thick : thick) :
                                      stamp_step_least(2.0f * std::max(floor_r >= 0.0f ? floor_r : r, 0.0f) *
                                                       std::clamp(thick, 0.0f, 1.0f));
  return step >= least && std::isfinite(step) ? step : least;
}

/* The least step (pixels) between a spray's places, times its particles' thickness (Roundness times the Thickness's
 * dynamics but the random one, at most 1): fitted to the reference's spray ladders, where a place came every Spacing
 * of a particle's width but never under a pixel (particles 6 pixels wide at a Spacing of 0.1, or under a pixel wide),
 * and under it only by the particles' thickness (at Roundness 0.5 the same particles' places came 0.6 pixels apart).
 * With Edge Inside a pixel however thin they are: the reference's particles 6 pixels long and a quarter as thick laid
 * the same ink at Spacings of 0.05, 0.1 and 0.15, that of places a pixel apart. But with a spacing narrowed by their
 * thickness (`spacing_thin`), and for a picture tip, stamp_step_pixel's: the reference's pictures sprayed 9 pixels wide
 * at Spacings of 0.02 and 0.05 laid a third more ink than ours a pixel apart at a thickness of 0.3 to 0.6, the same at 1. */
static constexpr float SPRAY_STEP_LEAST = 1.0f;

/* The fewest particles a spray's place gets, whatever the Count's dynamics: fitted to the reference's spray cases,
 * where a Particle Density of 5 eased by pressure to under half a particle still sprayed one at every place and Random
 * never left a place empty (from 0.5 a Density of 2 came as one or two, rounded as pressure's 5.4 came as 5). */
static constexpr int SPRAY_COUNT_LEAST = 1;

/* The step (pixels) from a spray's place to the next: Spacing of a particle's width, `particle` its radius as set
 * times its own dynamics but the random one (not the brush's circle, which the Size's dynamics narrow), as stamp_step
 * goes by a stamp's; never under SPRAY_STEP_LEAST of its thickness `thick`. */
static float spray_step(const BrushSettings &b, bool image_tip, float particle, float thick, float spaced)
{
  if (b.edge_inside) {
    const float asked = stamp_step_asked(b, particle, thick, spaced);
    const float least = b.spacing_thin || image_tip ? stamp_step_pixel(particle, thick) : SPRAY_STEP_LEAST;
    return asked >= least && std::isfinite(asked) ? asked : least;
  }
  const float least = SPRAY_STEP_LEAST * std::clamp(thick, 0.0f, 1.0f);
  /* Its own least step only: stamp_step's (measured as from no width, so STEP_LEAST) never raises it. */
  return std::max(stamp_step(b, particle, thick, spaced, 0.0f), least);
}

/* What Flow by Spacing does to the flow of a stamp laid `step` pixels before the next, its spacing going by radius
 * `r` and its thickness `thick`: the flow scaled by the step over a third of the diameter, or of its narrower side where
 * it is squashed, so a line of close stamps lays less paint each and comes out about as
 * strong as one spaced a third of its width. The third is fitted to the reference's spacing ladder: there every stamp
 * laid Flow times 3 times its step over its diameter, at every Spacing from 0.02 to 0.3 of the diameter and every
 * pressure. The narrower side is too: at thicknesses of 1, 0.7, 0.45 and 0.3, fixed or by pressure, its line laid the
 * same ink within 3%, whether its spacing narrowed with it or not. Spaced a third of the whole diameter or more apart a
 * stamp lays the flow over its thickness, however far apart: single stamps at a flow of 0.25 read 63 of 255 at a
 * thickness of 1, 85 at 0.75 and 127 at 0.5, spaced 0.6 to 4 diameters, sprayed or not. That goes by the step the
 * Spacing `asked` for: thin stamps kept further apart than that by the least step alone lay the flow at the most, as
 * the reference's lines 2 pixels wide did at a thickness of 0.45. */
static float flow_by_spacing(float flow, float step, float asked, float r, float thick)
{
  const float across = 2.0f * r, narrow = std::clamp(thick, 0.0f, 1.0f);
  if (!(across * narrow > 0.0f) || !(step > 0.0f)) {
    return flow;
  }
  const float close = std::min(1.0f, 3.0f * step / (across * narrow));
  const float apart = std::min(1.0f, 3.0f * asked / across) / narrow;
  return std::min(1.0f, flow * std::max(close, apart));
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

/* Whether the tip's images are used up at the line's `image_n`th: an order that uses each once (a tip of one picture
 * laid once, as the reference's; the Round tip has none to order). */
static bool images_used_up(const Maker &m, int64_t image_n)
{
  return m.image_tip && brush_tip_images_done(m.b, image_n, m.images);
}

/* A stamp at `pos` (pixels) on the line running `dir` there, the `n`th, from the place `at` and what the pen did there
 * (`in`): `base` its radius before its size's dynamics (pixels), which apply with `size_dynamics` (else only the random
 * factor of `opt.particle_size`, when given). `rnd`: the line's stream, of which it draws exactly one number. Gives back
 * its radius after its size's dynamics (`r_radius`), its thickness (Roundness times the Thickness's dynamics,
 * `r_thick`) and the radius its spacing goes by (`r_given`: as drawn, before its shape, times the brush's given size).
 *
 * Its size: the Size's dynamics times the point's own size (or, fixed, the point's own alone) and Size Wave. Its shape:
 * squashed across by a thickness under 1, stretched along by one over 1 (thick_one_side: its height both ways). Under a pixel (SUB_PIXEL_RADIUS), a soft stamp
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
    *opt.r_spacing = dynamic(b, BrushDynamic::Spacing, in, draw);
  }
  /* Its size, and what its random input alone made of it (`size_random`). */
  float size = 1.0f, size_random = 1.0f;
  if (size_dynamics) {
    TracedStream draw = own(StampDraw::Size), again = own(StampDraw::Size);
    const float dyn = dynamic(b, BrushDynamic::Size, in, draw);
    size = at.size_fixed ? at.size_scale : dyn * at.size_scale * size_wave(m, in);
    size_random = at.size_fixed ? 1.0f : dynamic_random(b.dynamics[BrushDynamic::Size], again);
  }
  else if (opt.particle_size) {
    TracedStream draw = own(StampDraw::Size);
    size = size_random = dynamic_random(*opt.particle_size, draw);
  }
  const float r = std::isfinite(base * size) ? std::max(base * size, 0.0f) : 0.0f;
  /* The tip's picture and flips. */
  {
    TracedStream draw = own(StampDraw::Image);
    s.image = brush_tip_image(b, opt.image_n >= 0 ? opt.image_n : n, m.images, m.list,
                              [&]() { return draw.next(); });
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
    angle = b.tip_angle * dynamic(b, BrushDynamic::Rotation, in, draw) + (brush_aligned(b) ? dir : 0.0f) +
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
  float thick, thick_random = 1.0f;
  {
    TracedStream draw = own(StampDraw::Thickness), again = own(StampDraw::Thickness);
    thick_random = dynamic_random(b.dynamics[BrushDynamic::Thickness], again);
    thick = std::clamp(b.roundness, 0.01f, BRUSH_ROUNDNESS_MOST) *
            std::max(dynamic(b, BrushDynamic::Thickness, in, draw), 0.0f);
  }
  /* Opacity (its cap), Opacity Jitter and flow. */
  {
    TracedStream draw = own(StampDraw::Opacity);
    /* A line that smudges or blends lays every stamp at its full opacity, its Opacity dynamics left out, as the
     * reference's colour-mixing brushes do (random opacity, by speed alike); its tapers still fade it. One that carries
     * paint keeps them, set to Carry or by its second tip: by the pen's pressure, its tilt and its speed the
     * reference's lay as little as without mixing. */
    const float dyn = m.mix && !m.carry ? 1.0f : dynamic(b, BrushDynamic::Opacity, in, draw);
    float cap = dyn * std::clamp(at.opacity, 0.0f, 1.0f);
    if (b.color_dynamics && b.opacity_jitter > 0.0f) {
      TracedStream jitter = own(StampDraw::OpacityJitter);
      cap *= 1.0f - std::clamp(b.opacity_jitter, 0.0f, 1.0f) * jitter.next();
    }
    s.cap = std::clamp(cap, 0.0f, 1.0f);
    if (b.edge_inside) {
      /* The reference keeps a stamp's opacity in whole 255ths, cut down: its flat lines at opacities of 0.03 to 0.5
       * through seventeen papers came out at 7, 15, 30, 63 and 127 of 255. */
      s.cap = std::floor(s.cap * 255.0f + 1e-3f) / 255.0f;
    }
  }
  float flow;
  {
    TracedStream draw = own(StampDraw::Flow);
    const float dyn = dynamic(b, BrushDynamic::Flow, in, draw);
    flow = std::clamp(b.flow, 0.0f, 1.0f) * std::max(at.flow_fixed ? at.flow_scale : dyn * at.flow_scale, 0.0f);
    /* One its inputs take past full stays so till Flow by Spacing has thinned it (flow_by_spacing): the reference's
     * close stamps at 2.5 times full lay 2.5 times what they lay at full. */
    if (!brush_flow_by_spacing(b, m.mix) || (b.ribbon && m.image_tip)) {
      flow = std::min(flow, 1.0f);
    }
  }
  /* The shape, and stamps under a pixel or thinner than one. A picture keeps its own proportions, its longer side the
   * stamp's size (fitted to the reference's tip and spray cases: a 128 x 64 picture drawn 2:1, a 239 x 274 one
   * 0.872:1, spray pictures the same), before Roundness squashes or stretches it. */
  float aspect_x = 1.0f, aspect_y = 1.0f;
  if (m.image_tip && !m.aspects.empty()) {
    const float aspect = m.aspects[size_t(s.image) % m.aspects.size()];
    (aspect < 1.0f ? aspect_x : aspect_y) = aspect < 1.0f ? aspect : 1.0f / std::max(aspect, 1e-4f);
  }
  /* With Edge Inside what the least sizes below make of a spray's particle goes by its size and thickness but their
   * random inputs, and those shrink what comes of it, however small. Read off the reference's sprays of particles under
   * two pixels: at random down to 0, 0.3 and 0.7 of their size they laid 0.33, 0.48 and 0.75 of the ink and touched as
   * few of the pixels, the mean of the square of the random size, where ours, each held at a pixel's radius with its
   * paint cut instead, touched every pixel full-sized ones do. A line's own stamps are held and fade, random or not (its
   * lines 2 and 3 pixels wide of random sizes are full-sized stamps at as many strengths). */
  const bool shrinks = b.edge_inside && opt.particle_size && size_random > 1e-4f && thick_random > 1e-4f;
  const float set_r = shrinks ? r / size_random : r, set_thick = shrinks ? thick / thick_random : thick;
  /* What a thickness makes of the tip's width and height: squashed across under 1, stretched along past it (or its
   * height grown past 1 too, BrushSettings::thick_one_side). */
  const auto wide_of = [&](float t) { return b.thick_one_side ? 1.0f : std::max(t, 1.0f); };
  const auto high_of = [&](float t) { return b.thick_one_side ? t : std::min(t, 1.0f); };
  float rx = set_r * wide_of(set_thick) * aspect_x, ry = set_r * high_of(set_thick) * aspect_y;
  /* With Edge Inside a picture is kept from being squashed too thin before its own proportions, so a narrow one is
   * drawn narrower than that (the reference's lone stamps 2 to 14 pixels long, of six pictures). */
  const bool own_shape = b.edge_inside && m.image_tip;
  float drawn = r;
  const bool soft = b.anti_alias > 0.0f || b.falloff != int(BrushFalloff::Constant);
  const float least = std::clamp(b.min_width, 0.0f, BRUSH_MIN_WIDTH_MOST);
  const float sub = SUB_PIXEL_RADIUS * m.reach, thin = THIN_HALF_LEAST * m.reach;
  if (std::max(rx, ry) < sub) {
    /* With Edge Inside by its longer side, however thin (the reference's lone stamps under 2 pixels long, of the Round
     * tip and three pictures, are the same at any thickness). */
    if (own_shape) {
      const float longer = set_r * std::max(wide_of(set_thick), high_of(set_thick));
      rx = longer * aspect_x;
      ry = longer * aspect_y;
    }
    if (soft) {
      const float width = 2.0f * (b.edge_inside ? std::max(rx, ry) : std::sqrt(rx * ry));
      const float share = std::clamp(std::max(width, least) / (2.0f * sub), 0.0f, 1.0f);
      rx = own_shape ? sub * aspect_x : sub;
      ry = own_shape ? sub * aspect_y : sub;
      drawn = sub;
      flow *= share;
    }
    else {
      rx = std::max(rx, 0.5f * least);
      ry = std::max(ry, 0.5f * least);
      drawn = std::max(r, 0.5f * least);
    }
  }
  else if (own_shape) {
    rx = std::max(rx, thin * aspect_x);
    ry = std::max(ry, thin * aspect_y);
  }
  else if (std::min(rx, ry) < thin) {
    (rx < ry ? rx : ry) = thin;
  }
  /* Edge Inside without Anti-aliasing: a spray's round particles, at any place on their pixels, come out a little fuller
   * than their size (the reference's at sizes 1 to 40, each a tenth of a pixel past its radius). */
  if (b.edge_inside && !m.image_tip && !soft && opt.particle_size && rx == ry &&
      !b.dynamics[BrushDynamic::Thickness].any())
  {
    rx += PARTICLE_HARD_MORE;
    ry += PARTICLE_HARD_MORE;
  }
  if (shrinks) {
    rx *= size_random * wide_of(thick) / wide_of(set_thick);
    ry *= size_random * high_of(thick) / std::max(high_of(set_thick), 1e-6f);
  }
  /* A Round tip whose Thickness has an input is drawn as a squashed one is (round_tip_inside), at full thickness too:
   * the reference's lone stamps 4 to 30 pixels across with its thickness by tilt, the pen upright, are not those of the
   * same brush without it (at 14 pixels 75 pixels of ink for 90), and so are a spray's particles. */
  if (b.edge_inside && !m.image_tip && rx == ry && b.dynamics[BrushDynamic::Thickness].any()) {
    ry *= SQUASHED_LEAST;
  }
  s.rx = rx;
  s.ry = ry;
  s.amount = flow;
  /* The grain's depth. */
  {
    TracedStream draw = own(StampDraw::Grain);
    s.depth = std::clamp(b.grain_depth * dynamic(b, BrushDynamic::GrainDepth, in, draw), 0.0f, 1.0f);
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
    s.white = colors.white;
  }
  /* Mixing with what is under it: its own paint's share (1 less Color Pickup, its dynamics, then the pickup's own),
   * its paint's density (1 less Require Paint Under) and Blend's blur radius. */
  if (m.mix) {
    TracedStream paint = own(StampDraw::Paint), density = own(StampDraw::Density), blur = own(StampDraw::Blur),
                 pickup = own(StampDraw::Pickup);
    const float own_paint = std::clamp(
        (1.0f - std::clamp(b.raster_strength, 0.0f, 1.0f)) * dynamic(b, BrushDynamic::PaintAmount, in, paint),
        0.0f, 1.0f);
    s.paint = brush_own_paint(own_paint, dynamic(b, BrushDynamic::Pickup, in, pickup));
    s.density = std::clamp((1.0f - std::clamp(b.raster_wetness, 0.0f, 1.0f)) *
                               dynamic(b, BrushDynamic::PaintDensity, in, density),
                           0.0f, 1.0f);
    /* Blur Follows Size: a third of the stamp's own size (its width across, rx + ry), as its tooltip promises. */
    const float reach = b.raster_blur_follows ? (rx + ry) / 3.0f :
                                                std::max(b.raster_blur, 0.0f) * m.r0;
    s.blur = std::max(reach * dynamic(b, BrushDynamic::Blur, in, blur), 0.0f);
  }
  if (r_radius) {
    *r_radius = r;
  }
  if (r_thick) {
    *r_thick = thick;
  }
  if (r_given) {
    /* With Edge Inside a stamp under a pixel's radius, drawn a pixel round, is still spaced by its own size (the least step
     * is stamp_step_pixel's): the reference's lines 0.5, 1 and 1.5 pixels wide at spacings of 0.8 and 1.5 laid the ink of
     * stamps that far apart, up to three times what stamps spaced as ones two pixels wide do. */
    *r_given = (b.edge_inside ? std::max(r, 0.5f * least) : drawn) * std::max(b.given_size, 0.0f);
  }
  return s;
}

/* The least half width (pixels) a ribbon's band runs from or to, so a slice can start at nothing and widen. */
static constexpr float RIBBON_HALF_LEAST = 0.01f;
/* The half width (pixels) of a ribbon's band of size `r` squashed to `thick`: with Edge Inside no thinner than a pixel a
 * side, unless its size alone is (the reference's bands 60 pixels wide squashed to 1, 2 and 3% are all 2 pixels wide). */
static float ribbon_half(const BrushSettings &b, float r, float thick)
{
  const float least = b.edge_inside ? std::min(r, THIN_HALF_LEAST) : 0.0f;
  return std::max(std::max(r * thick, least), RIBBON_HALF_LEAST);
}
/* How long a Stretched picture's slices are along the line, pixels (the last of a copy only what finishes it). */
static constexpr float RIBBON_SLICE = 4.0f;

/* Taper By Speed: how many of the path's pieces (one from each sample to the next, the first and last half as long) a
 * taper may reach over at the line's start and at its end, so the slower a line is begun or ended, the shorter its taper.
 * Measured from the reference's lines (pens at 0.12 to 3 screen pixels a millisecond, reports 5, 7.5 and 10 ms apart):
 * 11.5 of the pen's samples and 10.5, whatever the time between them. */
static constexpr size_t TAPER_SPEED_START = 12, TAPER_SPEED_END = 11;

/* How long the pieces between a line's samples are: those a point added since cut in two (Place::added) as the one they
 * were, so a taper By Speed stays as it was drawn. */
static std::vector<float> sample_lengths(const std::vector<Piece> &pieces, const std::vector<float> &lengths)
{
  std::vector<float> out;
  out.reserve(lengths.size());
  for (size_t i = 0; i < lengths.size(); i++) {
    if (i > 0 && pieces[i].a.added) {
      out.back() += lengths[i];
    }
    else {
      out.push_back(lengths[i]);
    }
  }
  return out;
}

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
   * last) TAPER_SPEED_START (or TAPER_SPEED_END) samples, the pieces being one from each sample to the next. Drawn
   * quickly the samples are far apart and the tapers keep their length; drawn slowly they are close together and the
   * tapers shrink with them. */
  if (b.taper_by_speed && !lengths.empty()) {
    float first = 0.0f, last = 0.0f;
    for (size_t i = 0; i < std::min(lengths.size(), TAPER_SPEED_START); i++) {
      first += lengths[i];
    }
    for (size_t i = 0; i < std::min(lengths.size(), TAPER_SPEED_END); i++) {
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
  int64_t n = 0, image_n = 0;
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
  int64_t n = 0, image_n = 0;
  bool unturned = false;
  float next = 0.0f, done = 0.0f, ribbon_at = 0.0f;
  int ribbon_image = 0, ribbon_flips = 0, ribbon_node = 0;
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
 * goes by, and `step_thick` the thickness it goes by. The tip's images go on from the `image_n`th: a spray's by one a
 * particle, as the reference's do (one that uses each once lays no more once they are used up), Scatter's by one a place.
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
 * one and the brush's given size, as a stamp's goes by its size as given (spray_step), and `step_thick` is its
 * particles' thickness but the random one: as the reference sprays, a place every Spacing of a particle's width,
 * whatever the circle's size (with a given size of 0.67 its places came 0.67 as far apart, its particles as wide). The
 * Spacing's random input moves nothing either: with Random on the size, the thickness and the spacing alike, the places
 * the reference kept count of came exactly as far apart as without.
 *
 * Fixed Places put the stamps where the brush's list says (Count, Count Jitter and Bias left aside), in the push's
 * reach (Spray: the circle's) from the middle, turned as the stamp is before its random turns: the tip's Angle, and
 * the line's direction where the stamps follow it. */
static float scattered_place(const Maker &m, const Inputs &in, const Place &at, float dir, int64_t n, int64_t image_n,
                             float ps, TracedStream &rnd, std::vector<TracedStamp> &out, std::vector<float2> &offs,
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
                                       dynamic_steady(b, BrushDynamic::Size, in) * at.size_scale *
                                           size_wave(m, in);
  const float pattern_turn = (brush_aligned(b) ? dir : 0.0f) + b.tip_angle + pen_turn(b, at);
  const float pc = std::cos(pattern_turn), psn = std::sin(pattern_turn);
  const auto pattern = [&](size_t i, float reach) {
    const float2 q = m.spray_places[i];
    return float2(q.x * pc - q.y * psn, q.x * psn + q.y * pc) * reach;
  };
  TracedStream count_draw = own(COUNT);
  const float count_set = float(std::clamp(b.count, 1, BRUSH_COUNT_MOST)) *
                          std::max(dynamic(b, BrushDynamic::Count, in, count_draw), 0.0f);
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
    particle *= std::max(dynamic_steady(b, BrushDynamic::ParticleSize, in), 0.0f);
    /* A circle the Size's dynamics take to nothing still lays its particles, all at its middle: the reference's sprays
     * whose size follows the pen's lean, drawn upright, run them down the line (a pixel wide each, in every way they
     * were set). */
    TracedStream colors_draw = own(COLORS);
    const StampColors colors = stamp_colors(m, in, colors_draw);
    for (int i = 0; i < count; i++) {
      if (images_used_up(m, image_n + i)) {
        break;
      }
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
      opt.image_n = image_n + i;
      out.push_back(make_stamp(m, in, at, at.pos + off, dir, n, particle, false, draw, nullptr, nullptr, nullptr, opt));
      /* Its place, where mixing takes up what is under all the place's particles at once (PICK_BY_PLACE). */
      out.back().pick_place = place_number;
      offs.push_back(off);
    }
    step_thick = std::clamp(b.roundness, 0.01f, BRUSH_ROUNDNESS_MOST) *
                 std::max(dynamic_steady(b, BrushDynamic::Thickness, in), 0.0f);
    return particle * given;
  }
  /* Scattering: each stamp the place's size, pushed off it. */
  const float size = std::max(m.r0 * steady, 0.0f);
  TracedStream reach_draw = own(REACH);
  const float reach = std::max(b.scatter, 0.0f) *
                      std::max(dynamic(b, BrushDynamic::Scatter, in, reach_draw), 0.0f) * 2.0f * size;
  if (!fixed && b.count_jitter > 0.0f) {
    TracedStream jitter = own(COUNT_JITTER);
    count = int(std::lround(float(count) * (1.0f - std::clamp(b.count_jitter, 0.0f, 1.0f) * jitter.next())));
  }
  const float2 across{-std::sin(dir), std::cos(dir)};
  StampOptions opt;
  /* The Size's random input is each stamp's own (none where the point's size is fixed). */
  opt.particle_size = at.size_fixed ? nullptr : &b.dynamics[BrushDynamic::Size];
  opt.image_n = image_n;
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
/* What the Line and Distance inputs go by: the line's seed, and the whole brush's settings and size (`half`, pixels). */
static void maker_line_inputs(Maker &m, uint32_t seed, const BrushSettings &brush, float half)
{
  m.line_seed = seed;
  m.distance_px = std::max(brush.distance_length * 2.0f * half, 1e-3f);
  m.distance_mode = BrushDistance(std::clamp(brush.distance_mode, 0, BRUSH_DISTANCE_COUNT - 1));
}

static void maker_line_start(Maker &m, const Place &first, TracedStream &rnd)
{
  const BrushSettings &b = m.b;
  m.line_main = m.main;
  m.line_sub = m.sub;
  m.line_white = m.start_white;
  m.line_colors = false;
  m.spray_places = brush_spray_places(b);
  m.ribbon_at = 0.0f;
  m.ribbon_image = m.ribbon_flips = m.ribbon_node = 0;
  m.ribbon_started = false;
  m.ribbon_done = 0;
  m.ribbon_mid = -1.0f;
  if (b.tip_order == int(BrushTipOrder::EachOnceRandom)) {
    /* The line's own order of the tip's images, shuffled by a stream forked from the line's (left as it is). */
    TracedStream draw = rnd.fork(0x6f6e6365);
    m.list.resize(size_t(std::max(m.images, 1)));
    for (size_t i = 0; i < m.list.size(); i++) {
      m.list[i] = int(i);
    }
    for (size_t i = m.list.size(); i > 1; i--) {
      std::swap(m.list[i - 1], m.list[std::min(size_t(draw.next() * float(i)), i - 1)]);
    }
  }
  /* The line's colour number is drawn whether the colour changes once a line or not, so switching it leaves every
   * stamp's numbers as they were. */
  TracedStream line_rnd{rnd.next_u64()};
  if (b.color_per_line) {
    /* The colour changes once, for the whole stroke, at its start. */
    Inputs in;
    in.pressure = first.pressure;
    in.tilt = first.tilt;
    in.speed = first.speed;
    in.line_seed = m.line_seed;
    color_change(m, in, line_rnd, m.line_main, m.line_sub, m.line_white);
    m.line_share_rnd = line_rnd.fork(0);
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
  std::vector<float> samples = sample_lengths(pieces, lengths);
  if (way.backwards) {
    /* The tapers are the line's own: worked out over its pieces the way it runs. */
    std::reverse(samples.begin(), samples.end());
  }
  taper_lengths(b, m.r0, ps, total, samples, taper_in, taper_out, taper_fade);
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
    }
  }
  const bool to_the_end = b.stretch_fit || m.ribbon_keyed || m.ribbon_measuring ||
                          (pieces.size() > 1 && distance(pieces.front().a.pos, pieces.back().b.pos) < 0.01f);
  /* The place being laid, and how many of the tip's images have been. */
  int64_t n = 0, image_n = 0;
  /* Turned by the line's direction, the first stamp has none yet: it is made (drawing its numbers) but not laid, and
   * the next still has the tip's first image, as the reference's. A line of no length (a tap on a vector layer: two
   * knots on one spot) never gets a second, so its one is laid, as a dot's. */
  bool unturned = way.drop_first < 0 ? brush_aligned(b) && total > 0.0f : way.drop_first > 0;
  if (resume) {
    /* What a stamp is can depend on the line past it, as it was the last time and as it is now. An end taper, as long
     * as before, reaches back from both its ends: the nearer one, where the line got shorter (a pen's predicted end
     * drawn back). A Stretched line's slice runs on past where it starts, round what comes after it, so the first piece
     * that changed bends it too, and one the line ends in the middle of is left out. Laid again from the piece the
     * first of those is on (a hair before it, for the rounding in the lengths). */
    const float past = ribbon ? RIBBON_SLICE : 0.0f;
    if (from > 0 && (taper_out > 0.0f || past > 0.0f)) {
      constexpr float HAIR = 0.1f;
      const float same = std::accumulate(lengths.begin(), lengths.begin() + std::min(size_t(from), lengths.size()), 0.0f);
      const float end = std::min(total, resume->total) - taper_out;
      const float reached = std::min(end, past > 0.0f ? same : end) - past - HAIR;
      float along = 0.0f;
      int k = 0;
      while (k < from && size_t(k) < lengths.size() && along + lengths[size_t(k)] <= reached) {
        along += lengths[size_t(k)];
        k++;
      }
      from = k;
    }
    /* Tapers that came to something else lay it all again. */
    if (taper_in != resume->taper_in || taper_fade != resume->taper_fade || taper_out != resume->taper_out ||
        size_t(from) >= resume->at_piece.size() || size_t(from) > pieces.size())
    {
      from = 0;
    }
    resume->from = from;
    resume->taper_in = taper_in;
    resume->taper_out = taper_out;
    resume->taper_fade = taper_fade;
    resume->total = total;
    resume->at_piece.resize(pieces.size() + 1);
  }
  if (from <= 0) {
    /* Laid from the start, whichever way it came to: none of the last time's stamps stay. */
    out.clear();
    if (r_at) {
      r_at->clear();
    }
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
    in.direction = total <= 0.0f ? 0.5f : brush_direction_input(dir);
    in.line_seed = m.line_seed;
    in.distance = brush_distance_input(m.distance_mode, dist, m.distance_px);
    /* The spacing to the next stamp is measured from this one's radius before its shape (a spray's from its
     * particles') and its thickness. */
    float step_r, step_thick = 1.0f, floor_r = -1.0f;
    /* The spacing's dynamics (an ordinary stamp draws them among its own; -1: not yet). */
    float spaced = -1.0f;
    const size_t first_laid = out.size(), first_at = r_at ? r_at->size() : 0;
    /* A place whose images are used up (each once) lays nothing, but keeps its step and its random numbers. */
    const bool undrawn = unturned && !ribbon;
    const bool drop = undrawn || (images_used_up(m, image_n) && !ribbon);
    unturned = false;
    if (scatters) {
      /* Each stamp of the place keeps what it was made from: a place Fade In adds is laid again whole. */
      where.remake = true;
      where.in = in;
      where.place = at;
      where.made_dir = dir;
      where.n = n;
      where.image_n = image_n;
      where.rnd = rnd;
      std::vector<float2> offs;
      const size_t before = out.size();
      step_r = scattered_place(m, in, at, dir, n, image_n, ps, rnd, out, offs, step_thick);
      for (size_t i = 0; i < offs.size() && before + i < out.size(); i++) {
        record(offs[i]);
      }
    }
    else if (ribbon) {
      /* A slice of the picture 4 pixels long (shorter to finish it), from here on along the line; the picture is the
       * stamp's size times its thickness across, and as long as its own shape makes it at that size (a long strip runs
       * a long way). The reference's band at thicknesses 0.3 to 2 is that much as wide, its picture as long as at 1. */
      float r = 0.0f, thick = 1.0f;
      /* What is left of the line. A line fitted or pinned, or one that ends where it starts, has its last slice cut at
       * its end. Any other has whole slices only, as the reference's: one 6.75 pixels long shows 4 of them, one of
       * 27.01 shows 24, and a dot or a line shorter than a slice nothing at all. */
      const float left = total - dist;
      if (m.ribbon_started && left < 0.05f) {
        return RIBBON_SLICE;
      }
      const bool new_copy = !m.ribbon_started || m.ribbon_at <= 0.0f;
      /* Pinned, a copy's numbers go by its place from the pin, so it keeps its look as the line changes at the other
       * end; else they come from the line's stream as it stands. */
      const int64_t copy = m.ribbon_first + m.ribbon_way * m.ribbon_done;
      if (new_copy) {
        m.ribbon_rnd = m.ribbon_keyed ? TracedStream{seed ^ (uint32_t(uint64_t(copy) * 0x9e3779b1u) + 0x7f4a7c15u)} : rnd;
      }
      TracedStream draws = m.ribbon_rnd;
      const bool each_once = b.tip_order == int(BrushTipOrder::EachOnce) ||
                             b.tip_order == int(BrushTipOrder::EachOnceRandom);
      const int64_t made_n = m.ribbon_keyed && !each_once ? copy + (int64_t(1) << 40) : n;
      const bool used_up = images_used_up(m, made_n);
      TracedStamp s = make_stamp(m, in, at, at.pos, dir, made_n, m.r0, true, draws, &r, &thick);
      if (new_copy) {
        m.ribbon_image = s.image;
        m.ribbon_flips = s.flips;
        if (!m.ribbon_keyed) {
          rnd = draws;
        }
        m.ribbon_started = true;
        m.ribbon_node = 0;
      }
      /* Where a slice starts the band has a width of its own, and runs straight on to the next one's: at random sizes or
       * thicknesses the reference's edge is a zigzag with a corner every 4 pixels, not a width a copy. The numbers go
       * by the copy and the slice in it, so the far width is the one the next slice starts with. */
      float far_r = r, far_thick = thick;
      const bool uneven = b.dynamics[BrushDynamic::Size].inputs[size_t(BrushInput::Random)].on ||
                          b.dynamics[BrushDynamic::Thickness].inputs[size_t(BrushInput::Random)].on;
      const auto width_at = [&](const Inputs &with, int64_t of, int node, float &r_r, float &r_thick) {
        TracedStream rolls{seed ^ (uint32_t(uint64_t(of) * 0x9e3779b1u) + uint32_t(node) * 0x85ebca6bu + 0x3c6ef372u)};
        make_stamp(m, with, at, at.pos, dir, made_n, m.r0, true, rolls, &r_r, &r_thick);
      };
      if (uneven) {
        width_at(in, copy, m.ribbon_node, r, thick);
      }
      /* Thickness Along the Line: the picture runs through each slice that much faster, the strip as wide as its size.
       * With a random thickness from 0.3 to 1 the reference's copies are 0.59 of their length on average, which is one
       * thickness a slice (their harmonic mean, 0.58), not one a copy (0.65); fixed, each copy is that much as long. */
      const float along = b.stretch_along ? thick : 1.0f;
      if (b.stretch_along) {
        thick = far_thick = 1.0f;
      }
      const int quarter = ((int(std::lround(b.tip_angle / (0.5f * PI))) % 4) + 4) % 4;
      const float aspect = m.aspects.empty() ? 1.0f : m.aspects[size_t(m.ribbon_image) % m.aspects.size()];
      const float shape = quarter % 2 == 0 ? 1.0f / std::max(aspect, 1e-4f) : aspect;
      const float whole = 2.0f * r * shape;
      float copy_long = whole * along *
                        std::clamp(b.stretch_length, BRUSH_STRETCH_LENGTH_LEAST, BRUSH_STRETCH_LENGTH_MOST);
      if (b.edge_inside) {
        /* Its copies squashed along are no shorter than 2 pixels either. */
        copy_long = std::max(copy_long, std::min(whole, 2.0f * THIN_HALF_LEAST));
      }
      const float length = copy_long * m.ribbon_fit;
      if (length <= 1e-4f || r <= 0.0f) {
        return RIBBON_SLICE;
      }
      float step = std::max(std::min(RIBBON_SLICE, (1.0f - m.ribbon_at) * length), 0.01f);
      if (!to_the_end && left < step - 0.01f) {
        return RIBBON_SLICE;
      }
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
        s.end_set = to_the_end && left > 0.0f && step >= left - 0.05f ? 2 : 1;
      }
      s.slice0 = m.ribbon_at;
      s.slice1 = std::min(1.0f, m.ribbon_at + step / length);
      const bool done_copy = s.slice1 >= 1.0f - 1e-5f;
      if (uneven) {
        Inputs then = in;
        then.taper = taper_at(b, dist + step, total, taper_in, taper_out, taper_fade);
        then.distance = brush_distance_input(m.distance_mode, dist + step, m.distance_px);
        width_at(then, done_copy ? copy + m.ribbon_way : copy, done_copy ? 0 : m.ribbon_node + 1, far_r, far_thick);
        far_thick = b.stretch_along ? 1.0f : far_thick;
      }
      const float wide = ribbon_half(b, r, thick);
      s.end_wide = uneven ? ribbon_half(b, far_r, far_thick) / wide : 1.0f;
      (s.slice_axis == 1 ? s.rx : s.ry) = wide;
      (s.slice_axis == 1 ? s.ry : s.rx) = 0.5f * step;
      const float2 ahead{std::cos(dir) * 0.5f * step, std::sin(dir) * 0.5f * step};
      s.x = at.pos.x + ahead.x;
      s.y = at.pos.y + ahead.y;
      s.along = dist;
      s.line_dir = way.backwards ? dir - PI : dir;
      s.copy_fit = m.ribbon_fit;
      if (!m.ribbon_measuring && !used_up) {
        out.push_back(s);
        record(ahead);
      }
      m.ribbon_at = done_copy ? 0.0f : s.slice1;
      m.ribbon_node++;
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
      opt.image_n = image_n;
      where.remake = true;
      where.in = in;
      where.place = at;
      where.made_dir = dir;
      where.n = n;
      where.image_n = image_n;
      where.rnd = rnd;
      out.push_back(make_stamp(m, in, at, at.pos, dir, n, m.r0, true, rnd, &own_r, &step_thick, &r, opt));
      record({0.0f, 0.0f});
      step_r = r;
      /* The width the least step goes by: the line's own, or Minimum Width's where that holds it wider, so a line held
       * to a width steps as one that wide. */
      floor_r = std::max(own_r * std::max(b.given_size, 0.0f), 0.5f * std::clamp(b.min_width, 0.0f, BRUSH_MIN_WIDTH_MOST));
    }
    n++;
    if (!undrawn) {
      image_n += brush_sprays(b) ? int64_t(out.size() - first_laid) : 1;
    }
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
      /* A spray's places come evenly, its Spacing's random input left out (scattered_place). */
      spaced = brush_sprays(b) ? dynamic_steady(b, BrushDynamic::Spacing, in) :
                                 dynamic(b, BrushDynamic::Spacing, in, draw);
    }
    /* The step to the next place, from the radius this one's spacing goes by (stamp_step). With Flow by Spacing each
     * stamp laid here lays less as the step is shorter (flow_by_spacing). */
    float least_thick = -1.0f;
    if (b.edge_inside && b.dynamics[BrushDynamic::Thickness].inputs[size_t(BrushInput::Random)].on) {
      least_thick = std::clamp(b.roundness, 0.01f, BRUSH_ROUNDNESS_MOST) *
                    std::max(dynamic_steady(b, BrushDynamic::Thickness, in), 0.0f);
    }
    float step = scatters && brush_sprays(b) ? spray_step(b, m.image_tip, step_r, step_thick, spaced) :
                                               stamp_step(b, step_r, step_thick, spaced, floor_r, least_thick);
    if (undrawn && b.edge_inside) {
      /* The first place has no direction yet and lays nothing: the reference's first stamp comes a quarter of its size
       * on, whatever the spacing, or a step on where that is less (10 pixels at a size of 40 and spacings of 0.3 to 2,
       * 5 at 20, 20 at 80 and 30 at 120; 6 at a size of 40 and a spacing of 0.15). A spray's goes by its particles'
       * size (5 to 10 pixels on for particles of 20 to 40, one place more than a whole step on gave). */
      step = std::min(step, 0.5f * step_r);
    }
    if (brush_flow_by_spacing(b, m.mix)) {
      const float asked = stamp_step_asked(b, step_r, step_thick, spaced);
      for (size_t i = first_laid; i < out.size(); i++) {
        out[i].amount = flow_by_spacing(out[i].amount, step, asked, step_r, step_thick);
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
  /* Continuous Spraying: a stamp for each report the pen sent while held at a place, there. */
  const auto lay_held = [&](const Place &at, float dist, float dir) {
    if (!m.each_report || ribbon) {
      return;
    }
    for (int i = 0; i < at.held && out.size() < MOST_STAMPS; i++) {
      unturned = false;
      lay(at, dist, dir);
    }
  };
  if (pieces.empty()) {
    /* A dot keeps its one stamp. */
    unturned = false;
    where = StampAt();
    where.piece = -1;
    lay(first, 0.0f, 0.0f);
    lay_held(first, 0.0f, 0.0f);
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
    c.image_n = image_n;
    c.unturned = unturned;
    c.next = next;
    c.done = done;
    c.ribbon_at = m.ribbon_at;
    c.ribbon_image = m.ribbon_image;
    c.ribbon_flips = m.ribbon_flips;
    c.ribbon_node = m.ribbon_node;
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
    image_n = c.image_n;
    unturned = c.unturned;
    next = c.next;
    done = c.done;
    m.ribbon_at = c.ribbon_at;
    m.ribbon_image = c.ribbon_image;
    m.ribbon_flips = c.ribbon_flips;
    m.ribbon_node = c.ribbon_node;
    m.ribbon_started = c.ribbon_started;
    m.ribbon_done = c.ribbon_done;
    out.resize(c.stamps);
    if (r_at) {
      r_at->resize(c.ats);
    }
    start = size_t(from);
  }
  if (m.each_report && start == 0 && first.held > 0) {
    /* Held where it went down: turned the way the line sets off. */
    const float2 on = piece_at(pieces[0], 1.0f / float(piece_steps(pieces[0]))) - pieces[0].a.pos;
    lay_held(first, 0.0f, length(on) > 0.0f ? std::atan2(on.y, on.x) : 0.0f);
  }
  for (size_t k = start; k < pieces.size() && out.size() < MOST_STAMPS; k++) {
    keep(k);
    const Piece &p = pieces[k];
    const int steps = piece_steps(p);
    /* A vector line's widths are read by distance along the piece, over the same chords. */
    const float length = p.sized ? piece_length(p) : 0.0f;
    float piece_done = 0.0f;
    float2 at = p.a.pos;
    const int64_t before = n;
    float last_dir = 0.0f;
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
        if (p.pen_left != 0) {
          here.pressure = pen_left_pressure(m.b, p, t);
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
      last_dir = dir;
    }
    /* Continuous Spraying: a report whose stretch of the line the spacing laid nothing on lays one where it is, the
     * spacing going on as it was (a pen moving 30 pixels a report lays one each at a spacing of 60, and at one of 10
     * only the spacing's), then one for each report the pen stayed there. */
    if (m.each_report && !ribbon && out.size() < MOST_STAMPS) {
      if (n == before && piece_done > 0.0f) {
        lay(p.b, done, last_dir);
      }
      lay_held(p.b, done, last_dir);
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
  /* A mixing coat's in cone space (MixWay::cone) as brush_pigment_in gives it: its stamps' colours lie over each other
   * as they mix, as the reference's do (every colour between two its mixing brushes left was on the mixing curve, 1 to
   * 2 levels of 255 off it, 7 to 11 off RGB's straight line). */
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
  bool edge_inside = false;   /* brush_edge_inside: the fade wholly inside the stamp (round_tip_inside). */
  bool soft_corner = false;   /* A soft Round tip with Edge Inside (stamp_place). */
  GrainLook grain;
  bool grain_each = false;
  /* The grain's Placement (BrushGrainPlace) and Match Picture. */
  int grain_place = 0;
  bool grain_match = false;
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
  const float r = std::max(s.rx, s.ry) * (s.slice_axis >= 0 ? std::max(s.end_wide, 1.0f) : 1.0f);
  /* Turned, a picture's corners reach past its sides. */
  const float ca = std::abs(std::cos(s.angle)), sa = std::abs(std::sin(s.angle));
  const float rx = std::max(r, s.rx * ca + s.ry * sa) + 4.0f, ry = std::max(r, s.rx * sa + s.ry * ca) + 4.0f;
  return {s.x - rx, s.y - ry, s.x + rx, s.y + ry};
}

/* The pixels a stamp's rectangle covers. */
static void stamp_pixels(const TracedStamp &s, int64_t &x0, int64_t &y0, int &w, int &h)
{
  const Rect r = stamp_rect(s);
  x0 = int64_t(std::floor(r.x0));
  y0 = int64_t(std::floor(r.y0));
  w = std::max(int(int64_t(std::ceil(r.x1)) - x0), 1);
  h = std::max(int(int64_t(std::ceil(r.y1)) - y0), 1);
}

/* What a stamp that mixed with what was under it lays down: one colour and a share of its cap (Smudge), or for Blend
 * a colour and share at each pixel of `field`. */
struct MixField {
  int64_t x0 = 0, y0 = 0;
  int w = 0, h = 0;
  /* Each pixel's colour and share of the cap. */
  std::vector<float> paint;
  /* Each pixel's blur of what was under it (premultiplied RGBA) as carried, on into the next stamp, and the pixel the
   * stamp's middle is in. */
  std::vector<float> blurred;
  int64_t cx = 0, cy = 0;
};

struct Under;

struct StampMix {
  float r = 0.0f, g = 0.0f, b = 0.0f, alpha = 1.0f;
  const MixField *field = nullptr;
  /* What is under it, which the stamp's colour is averaged with as it lands (stamp_averaged); none for Carry, which
   * lies over it whole. */
  Under *under = nullptr;
  /* How much of its colour is its own paint's (the rest what it carried), and that paint as it was mixed in
   * (brush_pigment_in's in cone space): a picture's own colours take its place pixel by pixel (paint_mixed). */
  float own = 0.0f, mine[3] = {0.0f, 0.0f, 0.0f};
  bool cone = false;
  float light = 0.0f;
};

static void under_at(Under &under, int64_t x, int64_t y, float out[4]);

/* A mixing stamp's colour `col` averaged with the colour under it, `there` (premultiplied RGBA), each by how much paint
 * it is: the stamp lays `w` of paint `alpha`, over paint of alpha a, so what shows after it is their mean by w x alpha
 * and a. The stamp then goes on as any does, taking the place of w of what is there, which makes the mean of a colour
 * w a / (a + w alpha) of the way to the one under it. Read off the reference's lone stamps, 150% apart over paint and
 * clear paper: its own colour at Paint Amount 100% laid half of itself on paint (128 of 255 on white), all of itself on
 * clear paper, a third of the colour it carried at Flow 50%, and 0.44 of the way from paint of alpha 0.5. */
static void stamp_averaged(float col[3], const float there[4], float w, float alpha)
{
  const float a = there[3], both = a + w * alpha;
  if (!(a > 0.0f) || !(both > 0.0f)) {
    return;
  }
  const float share = std::clamp(w * a / both, 0.0f, 1.0f);
  for (int c = 0; c < 3; c++) {
    col[c] += (there[c] / a - col[c]) * share;
  }
}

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

/* A squashed Round tip's coverage with Edge Inside at a pixel (round_tip_inside), by the row of pixels it is in. The
 * row crosses the stamp's ellipse, and one `edge` pixels smaller all round:
 * - between the smaller one's two crossings it is full, and from there out to the stamp's own it falls evenly, by the
 *   way between them and a pixel more;
 * - a row that misses the smaller one rises evenly from both ends to its middle, over half its stretch in the stamp and
 *   half a pixel more on the left, one and a half on the right; and, near the stamp's top and bottom, by how far in from
 *   there the row's upper edge is over `edge`.
 * Read off lone stamps of the reference's, 6 to 100 pixels long, 0.14 to 0.95 as thick, at three Anti-aliasings and
 * four turns: they are this to a thousandth of their ink. */
static float round_tip_rows(float u, float v, float edge, float rx, float ry, float2 right, float2 up)
{
  /* The pixel from the stamp's middle, along the canvas. */
  const float x = u * right.x + v * right.y, y = u * up.x + v * up.y;
  /* Where the row crosses an ellipse of half sizes ax and ay turned as the stamp: its middle and half its length there
   * (under 0 where it misses). */
  const auto crossing = [&](float ax, float ay) {
    const float ix = 1.0f / (ax * ax), iy = 1.0f / (ay * ay);
    const float a = right.x * right.x * ix + right.y * right.y * iy;
    const float b = y * (right.x * up.x * ix + right.y * up.y * iy);
    const float c = y * y * (up.x * up.x * ix + up.y * up.y * iy) - 1.0f;
    const float under = b * b - a * c;
    return float2{-b / a, under > 0.0f ? std::sqrt(under) / a : -1.0f};
  };
  const float2 outer = crossing(rx, ry);
  if (outer.y <= 0.0f) {
    return 0.0f;
  }
  /* (A pixel on the very middle is the left side's, whatever the rounding.) */
  const bool left = x <= outer.x + 1e-3f;
  const float in = outer.y - std::abs(x - outer.x);
  const float2 inner = std::min(rx, ry) > edge ? crossing(rx - edge, ry - edge) : float2{0.0f, -1.0f};
  if (inner.y > 0.0f) {
    if (std::abs(x - inner.x) < inner.y) {
      return 1.0f;
    }
    const float between = left ? (inner.x - inner.y) - (outer.x - outer.y) : (outer.x + outer.y) - (inner.x + inner.y);
    return std::clamp(in / (between + 1.0f), 0.0f, 1.0f);
  }
  const float top = std::sqrt(rx * rx * up.x * up.x + ry * ry * up.y * up.y);
  const float row = top - std::abs(y) + (y > 0.0f ? 0.5f : -0.5f);
  return std::clamp(in / (outer.y + (left ? 0.5f : 1.5f)), 0.0f, 1.0f) * std::clamp(row / edge, 0.0f, 1.0f);
}

/* The Round tip's coverage with Edge Inside (brush_edge_inside) at a pixel whose middle is (u, v) in the stamp's own
 * axes, `d` from its edge (stamp_edge_distance): the fade wholly inside the stamp, nothing at its edge. Read off single
 * stamps of the reference's, 160 sizes, thicknesses and Anti-aliasings:
 * - round: full `edge` pixels in, or at its middle where it is narrower than that;
 * - squashed or stretched: a row of the canvas's pixels at a time, however it is turned (round_tip_rows);
 * - squashed thin (its narrower half under 2 pixels and half the Anti-aliasing): the product of a ramp a pixel long
 *   across it and one along it, that ending 0.8 pixels short of its ends, as long as 1.5 pixels and the least of its
 *   narrower half, the Anti-aliasing and what its longer half has over 3 pixels; one under 8 pixels long full to 0.75
 *   pixels out and gone at 0.8 of its longer half (its lone stamps 2.5 to 8 long, to a level or two). At any
 *   turn: the share of the pixel's middle row inside the rectangle half a pixel short of its narrower half across and
 *   that far along, times the ramp along it at the pixel's left edge (24 turns, to 1% of a stamp's ink).
 * Without Anti-aliasing (`edge` 0) a round one is hard at its edge, as is a squashed one, but that one squashed thin is
 * the same rectangle, hard: the reference's sprayed particles 6 pixels long and 3 thick were 9.8 pixels each, 12 long and
 * 3 thick 20.7, and 6 long and 1.5 thick 4.9, a single row of them.
 * `right`, `up`: how far (u, v) goes for a pixel to the right and one up. */
static float round_tip_inside(float u, float v, float d, float edge, float rx, float ry, float2 right, float2 up)
{
  const float narrow = std::min(rx, ry), wide = std::max(rx, ry);
  if (!(edge > 0.0f)) {
    if (wide - narrow < 1e-3f * wide || narrow >= 2.0f) {
      return round_tip_cover(d, 0.0f, rx, ry);
    }
    /* (Pixel middles on its very sides are in on one side only, so it is as thick wherever it lies.) */
    const float across = rx < ry ? u : v, side = narrow - 0.5f;
    return across > SLICE_HAIR - side && across <= SLICE_HAIR + side &&
                   std::abs(rx < ry ? v : u) < (wide < 4.0f ? 0.8f * wide : wide - 0.8f) ?
               1.0f :
               0.0f;
  }
  if (wide - narrow < 1e-3f * wide) {
    return std::clamp(-d / std::max(std::min(edge, narrow), 1e-6f), 0.0f, 1.0f);
  }
  if (narrow < 2.0f + 0.5f * edge) {
    const float across = rx < ry ? u : v, along = rx < ry ? v : u;
    const float across_go = rx < ry ? right.x : right.y, along_go = rx < ry ? right.y : right.x;
    const float ends = wide < 4.0f ? 0.8f * wide : wide - 0.8f;
    const float ramp = wide < 4.0f ? std::max(ends - 0.75f, 0.05f) :
                                     std::min(std::min(narrow, edge), wide - 3.0f) + 1.5f;
    /* The row's stretch inside, in pixels from this one's middle. */
    float from = -0.5f, to = 0.5f;
    const auto cut = [&](float at, float go, float half) {
      if (std::abs(go) < 1e-3f) {
        to = std::abs(at) > half + 1e-3f ? from : to;
        return;
      }
      const float a = (-half - at) / go, b = (half - at) / go;
      from = std::max(from, std::min(a, b));
      to = std::min(to, std::max(a, b));
    };
    cut(across, across_go, narrow - 0.5f);
    cut(along, along_go, ends);
    return std::max(to - from, 0.0f) *
           std::clamp((ends - std::abs(along - 0.5f * along_go)) / ramp, 0.0f, 1.0f);
  }
  return round_tip_rows(u, v, edge, rx, ry, right, up);
}

/* A picture tip's smallest copy a stamp is read from: a quarter of its picture (BRUSH_PICTURE_HALVINGS), however small
 * the stamp. The reference keeps each picture with its half and its quarter and no less, and lone stamps of it 8 to 40
 * pixels across, of pictures a thousand texels a side, are its quarter read a texel a tap, to a thousandth. */
static int tip_copies_most(const TracedTip &tip)
{
  return std::clamp(tip.most, 0, int(tip.levels.size()) - 1);
}

/* Which of a picture tip's copies a stamp reads (0 the picture as loaded, each one more halved again). With
 * Anti-aliasing under BRUSH_EDGE_TIP_SOFT_FROM the picture itself, however small the stamp. From there by the texels a
 * pixel spans along the stamp's longer axis (`rho`, the fewer of its two axes': the OpenGL 4.6 core profile's scale
 * factor, section 8.14.1, here from the stamp itself, so it doesn't change with the stamp's turn), the next whole copy
 * down from there, and one further for each pixel more of Anti-aliasing (brush_edge_tip_read); never past
 * tip_copies_most, nor before the copy it was loaded as. Read off lone stamps of the reference's, eleven pictures 52 to
 * 1112 texels a side drawn 6 to 200 pixels across: at 1.5 px the picture itself at every size (185 texels a pixel too),
 * at 2.5 its half from 2 texels a pixel and its quarter from 4, at 3.5 its half from 1 and its quarter from 2.
 * `texels_u`, `texels_v`: the texels across the stamp's whole width and height (a Stretched slice's share of the
 * picture). */
static int tip_level(const TracedTip &tip, float texels_u, float texels_v, float rx, float ry, float edge)
{
  if (edge < BRUSH_EDGE_TIP_SOFT_FROM) {
    return 0;
  }
  const float rho = std::min(texels_u / std::max(2.0f * rx, 1e-6f), texels_v / std::max(2.0f * ry, 1e-6f));
  const float at = std::log2(std::max(rho, 1e-6f)) + brush_edge_tip_read(edge);
  return std::clamp(int(std::floor(at)), 0, tip_copies_most(tip));
}

/* How far on a picture (its share across and down, 0-1) half a pixel is, to the left and up on the canvas: where three
 * of a pixel's four taps are off its middle (tip_sample). `in_u`, `in_v`: a tap past the picture's edge that way reads
 * nothing (else its edge texels: along a Stretched slice, which goes on into the next). On such a slice a row of pixels
 * is in it or not as a whole, by the pixels' upper edges: the two upper taps say so for the two under them, which past
 * the picture's edge read what the upper ones do. Read off the reference's stretched lines, level and upright, 30 and 200
 * pixels wide at eight places within a pixel: a level one's outer rows are whole or empty where each tap told by its
 * own place leaves both at half, an upright one's outer columns half either way. */
struct TipTaps {
  float left_u = 0.0f, left_v = 0.0f, up_u = 0.0f, up_v = 0.0f;
  bool in_u = true, in_v = true;
};

/* A picture tip's coverage (0-1) at (gx, gy) on it (0-1 across and down), and its colour there (`rgb`, not
 * premultiplied), from copy `level` (tip_level's). Each tap reads the texel the place falls in (nearest, sharp: as
 * GL_NEAREST reads it), or nothing past the picture's edge. With `taps`, four: the pixel's middle, half a pixel left of
 * it, half a pixel up and both, along the canvas's own axes however the stamp is turned; their mean, the colours
 * weighted by their coverage. Without, the one tap at the middle. Read off lone stamps of the reference's, turned eight
 * ways: these taps match them to a thousandth, and taps along the stamp's axes, or a quarter pixel either way of the
 * middle, leave twenty times that and more. `rgb` null: the coverage alone (most brushes draw in the line's colour). */
static float tip_sample(const TracedTip &tip, int level, const TipTaps *taps, float gx, float gy, float rgb[3])
{
  const TracedTip::Level &lv = tip.levels[size_t(std::clamp(level, 0, int(tip.levels.size()) - 1))];
  float a = 0.0f, c[3] = {0.0f, 0.0f, 0.0f};
  const bool by_upper = taps && !(taps->in_u && taps->in_v);
  /* The copy's texels across and down the whole picture. Each is 2, 4... of the picture's own texels wide and the copy
   * lies in the picture's middle, so where a side halves unevenly half of what is left over reads as nothing at either
   * end, as in the reference: its lone stamps of a 224 x 215 picture, whose quarter is 53 rows of four, are matched to
   * half a pixel's ink in all, where the 53 spread over the 215 laid 1.5% too much. A Stretched slice that goes on into
   * the next has its copy fill the picture that way, so no gap shows between them. */
  const TracedTip::Level &whole = tip.levels.front();
  const float halved = 1.0f / float(1 << std::clamp(level, 0, 30));
  const float across = taps && taps->in_u ? float(whole.w) * halved : float(lv.w);
  const float down = taps && taps->in_v ? float(whole.h) * halved : float(lv.h);
  const auto past = [&](float x, float y) {
    return taps && ((taps->in_u && !(x >= 0.0f && x < 1.0f)) || (taps->in_v && !(y >= 0.0f && y < 1.0f)));
  };
  const auto tap = [&](float x, float y) {
    if (past(x, y)) {
      return;
    }
    int ti = floor_int((x - 0.5f) * across + 0.5f * float(lv.w));
    int tj = floor_int((y - 0.5f) * down + 0.5f * float(lv.h));
    if (taps && ((taps->in_u && (ti < 0 || ti >= lv.w)) || (taps->in_v && (tj < 0 || tj >= lv.h)))) {
      return;
    }
    ti = std::clamp(ti, 0, lv.w - 1);
    tj = std::clamp(tj, 0, lv.h - 1);
    const size_t o = size_t(tj) * size_t(lv.w) + size_t(ti);
    a += lv.a[o];
    for (int k = 0; k < 3 && rgb; k++) {
      c[k] += lv.a[o] * lv.rgb[o * 3 + size_t(k)];
    }
  };
  if (!taps) {
    tap(gx, gy);
  }
  else {
    for (const float left : {0.0f, 1.0f}) {
      const float x = gx + left * taps->left_u, y = gy + left * taps->left_v;
      const float up_x = x + taps->up_u, up_y = y + taps->up_v;
      const bool upper = by_upper && (past(up_x, up_y) || past(x, y));
      tap(upper ? up_x : x, upper ? up_y : y);
      tap(up_x, up_y);
    }
    a *= 0.25f;
    for (int k = 0; k < 3; k++) {
      c[k] *= 0.25f;
    }
  }
  for (int k = 0; k < 3 && rgb; k++) {
    rgb[k] = a > 0.0f ? std::clamp(c[k] / a, 0.0f, 1.0f) : 1.0f;
  }
  return std::clamp(a, 0.0f, 1.0f);
}

/* tip_sample (`r_rgb` null: the coverage alone), for the ROW_BLOCK pixels of a row from `dx` (their middles' places from
 * the stamp's, each the one before and one) at `dy`: what most stamps read, and most of a wide brush's work. The same
 * sums in the same order, so the same to the last bit, but with nothing in the loop that is the stamp's (its flips, its
 * copy's size, its turn), the places worked out in plain loops of a set length the compiler does several at a time. */
constexpr int ROW_BLOCK = 16;
struct TipRow {
  const TracedTip::Level *lv = nullptr;
  float across = 0.0f, down = 0.0f, half_w = 0.0f, half_h = 0.0f;
  float ca = 1.0f, sa = 0.0f, rx = 1.0f, ry = 1.0f, flip_u = 1.0f, flip_v = 1.0f, most_u = 0.0f, most_v = 0.0f;
  float off_u[4] = {}, off_v[4] = {};
  /* Four, or with no Anti-aliasing the one at the pixel's middle, held to the picture. */
  int taps = 4;
};

static void tip_row_block(const TipRow &t, const float dx[ROW_BLOCK], float dy, float r_cov[ROW_BLOCK],
                          float (*r_rgb)[3])
{
  float gx[ROW_BLOCK], gy[ROW_BLOCK];
  int in[ROW_BLOCK];
  std::fill(r_cov, r_cov + ROW_BLOCK, 0.0f);
  const float du = dy * t.sa, dv = dy * t.ca;
  for (int i = 0; i < ROW_BLOCK; i++) {
    const float u = (dx[i] * t.ca + du) * t.flip_u, v = (-dx[i] * t.sa + dv) * t.flip_v;
    in[i] = int(u <= t.most_u) & int(u >= -t.most_u) & int(v <= t.most_v) & int(v >= -t.most_v);
    gx[i] = u / t.rx * 0.5f + 0.5f;
    gy[i] = 0.5f - v / t.ry * 0.5f;
  }
  const int w = t.lv->w, h = t.lv->h;
  const float *a = t.lv->a.data();
  float sum[ROW_BLOCK] = {}, col[ROW_BLOCK][3] = {};
  if (t.taps == 1) {
    for (int i = 0; i < ROW_BLOCK; i++) {
      if (!in[i]) {
        continue;
      }
      const int x = std::clamp(floor_int((gx[i] - 0.5f) * t.across + t.half_w), 0, w - 1);
      const int y = std::clamp(floor_int((gy[i] - 0.5f) * t.down + t.half_h), 0, h - 1);
      const size_t o = size_t(y) * size_t(w) + size_t(x);
      r_cov[i] = std::clamp(a[o], 0.0f, 1.0f);
      for (int c = 0; c < 3 && r_rgb; c++) {
        r_rgb[i][c] = a[o] > 0.0f ? std::clamp(a[o] * t.lv->rgb[o * 3 + size_t(c)] / a[o], 0.0f, 1.0f) : 1.0f;
      }
    }
    return;
  }
  for (int k = 0; k < 4; k++) {
    int ti[ROW_BLOCK], tj[ROW_BLOCK], ok[ROW_BLOCK];
    for (int i = 0; i < ROW_BLOCK; i++) {
      /* (Left and then up, as two sums: one of both rounds otherwise.) */
      const float x = gx[i] + t.off_u[k & 2] + t.off_u[k & 1], y = gy[i] + t.off_v[k & 2] + t.off_v[k & 1];
      const float px = (x - 0.5f) * t.across + t.half_w, py = (y - 0.5f) * t.down + t.half_h;
      ok[i] = in[i] & int(x >= 0.0f) & int(x < 1.0f) & int(y >= 0.0f) & int(y < 1.0f) & int(px >= 0.0f) &
              int(py >= 0.0f);
      /* (Whole parts: none under 0 is read. Kept within what an int holds, as a place far off isn't.) */
      ti[i] = int(std::clamp(px, 0.0f, 1e6f));
      tj[i] = int(std::clamp(py, 0.0f, 1e6f));
    }
    for (int i = 0; i < ROW_BLOCK; i++) {
      if (ok[i] && ti[i] < w && tj[i] < h) {
        const size_t o = size_t(tj[i]) * size_t(w) + size_t(ti[i]);
        sum[i] += a[o];
        for (int c = 0; c < 3 && r_rgb; c++) {
          col[i][c] += a[o] * t.lv->rgb[o * 3 + size_t(c)];
        }
      }
    }
  }
  for (int i = 0; i < ROW_BLOCK; i++) {
    r_cov[i] = std::clamp(sum[i] * 0.25f, 0.0f, 1.0f);
  }
  for (int i = 0; i < ROW_BLOCK && r_rgb; i++) {
    const float all = sum[i] * 0.25f;
    for (int c = 0; c < 3; c++) {
      r_rgb[i][c] = all > 0.0f ? std::clamp(col[i][c] * 0.25f / all, 0.0f, 1.0f) : 1.0f;
    }
  }
}

/* Whether a stamp is a picture with no Anti-aliasing that is turned or flipped. The reference lays such a one a row of
 * pixels at a time, half a pixel lower than its place, each row from a whole pixel (the one its left end falls in) and
 * read a pixel a step from that end on. Read off its lone stamps, flipped ones 60 and 20 pixels across at eight places
 * within a pixel and ones at ten turns, 5 to 31 pixels across, at four: laid by their own place they miss by about half
 * their ink. With Anti-aliasing they lie as the rest. */
static bool stamp_by_rows(bool round, float angle, int flips, float edge)
{
  return !round && !(edge > 0.0f) && (flips != 0 || std::abs(std::sin(angle)) > 1e-4f || std::cos(angle) < 0.0f);
}

/* How far before a slice's edge a pixel already past it lies, along the line (`along`, the way it runs there, y up):
 * where two slices of a Stretched line meet, a pixel is the one's its upper right corner is in, whichever way the
 * line runs. So the last half pixel of a copy going right shows the next one's start, and the first half pixel of
 * one going left the last one's end. A corner on the very edge is the next slice's, and the first slice's where the
 * line starts, but on a line going right: `SLICE_TIE` either way, over what the GPU rounds a corner's place by. Read
 * off the reference's stretched lines 2 to 30 pixels wide, all four ways and slanted, whose joins lay at every place
 * within a pixel: with each pixel given to the slice its middle is in, a line 2 pixels wide missed by half its ink.
 * Without Anti-aliasing, by its middle. */
static float slice_reach(float2 along, float edge)
{
  constexpr float SLICE_TIE = 1.0f / 128.0f;
  return edge > 0.0f ? 0.5f * (along.x + along.y) + (along.x > 1e-3f ? -SLICE_TIE : SLICE_TIE) : 0.0f;
}

/* Where a line's last whole slice ends, from its middle, and the way the line runs there: as it was laid (`made`), where
 * another slice would start, carried with it to where it is now, turned to `angle` and `half` its length. */
static float2 whole_slice_end(const TracedStamp &made, float angle, float half, float &r_dir)
{
  const float turn = angle - made.angle;
  const float scale = half / std::max(made.slice_axis == 1 ? made.ry : made.rx, 1e-6f);
  const float2 off = float2(made.end_x - made.x, made.end_y - made.y) * scale;
  r_dir = made.end_dir + turn;
  return {off.x * std::cos(turn) - off.y * std::sin(turn), off.x * std::sin(turn) + off.y * std::cos(turn)};
}

/* Where a stamp of the Round tip (`round`; `soft`: soft with Edge Inside) or of a picture is laid, in pixels (y up): its
 * own place, but for two with no Anti-aliasing:
 * - a soft round one half a pixel right and down (the reference's, 3 to 14 pixels wide at eight places within a pixel,
 *   are their falloff at each pixel's upper left corner, not its middle, to the last level);
 * - a picture turned or flipped (stamp_by_rows), half a pixel lower. */
static float2 stamp_place(float2 at, bool round, bool soft, float angle, int flips, float edge)
{
  if (round) {
    return soft && !(edge > 0.0f) ? float2{at.x + 0.5f, at.y - 0.5f} : at;
  }
  return stamp_by_rows(round, angle, flips, edge) ? float2{at.x, at.y - 0.5f} : at;
}

/* Calls fn(x, y, cov, a, tip_rgb) at each pixel of stamp `s` in [x0, x1) x [y0, y1) of the tile (or window) at
 * (tx0, ty0) that it covers: `cov` its shape there, `a` the amount it lays (times its flow and, per stamp, the
 * grain). A row's pixels are gone through ROW_BLOCK at a time, those left out where done(x, n, y) says that nothing
 * the stamp could lay at the `n` from x on changes them: neither its picture nor the paper is read there. */
template<typename Fn, typename Done>
static void stamp_cover(const Painter &pt, const TracedStamp &s, int64_t tx0, int64_t ty0, int x0, int y0, int x1,
                        int y1, Fn &&fn, Done &&done)
{
  const TracedTip *tip = pt.round || pt.tips.empty() ? nullptr : pt.tips[size_t(s.image) % pt.tips.size()].get();
  const float2 place = s.slice_axis < 0 ? stamp_place({s.x, s.y}, !tip, pt.soft_corner, s.angle, s.flips, pt.edge) :
                                          float2{s.x, s.y};
  const bool by_rows = s.slice_axis < 0 && stamp_by_rows(!tip, s.angle, s.flips, pt.edge);
  Rect box = stamp_rect(s);
  box.x0 += place.x - s.x;
  box.x1 += place.x - s.x;
  box.y0 += place.y - s.y;
  box.y1 += place.y - s.y;
  const int bx0 = std::max(x0, int(std::floor(box.x0 - float(tx0)))), bx1 = std::min(x1, int(std::ceil(box.x1 - float(tx0))));
  const int by0 = std::max(y0, int(std::floor(box.y0 - float(ty0)))), by1 = std::min(y1, int(std::ceil(box.y1 - float(ty0))));
  if (bx0 >= bx1 || by0 >= by1 || s.rx <= 0.0f || s.ry <= 0.0f) {
    return;
  }
  const float ca = std::cos(s.angle), sa = std::sin(s.angle);
  const float2 right{s.flips & 1 ? -ca : ca, s.flips & 2 ? sa : -sa}, up{s.flips & 1 ? -sa : sa, s.flips & 2 ? -ca : ca};
  /* Which of a picture tip's copies the stamp reads, by its size (a Stretched slice by its share of the picture), and
   * its taps' half pixel left and up on the picture (tip_sample: four a pixel with Anti-aliasing, else one). */
  TipTaps taps;
  int level = 0;
  float past_u = 0.0f, past_v = 0.0f;
  if (tip) {
    const TracedTip::Level &l0 = tip->levels[0];
    const float span = std::abs(s.slice1 - s.slice0);
    level = tip_level(*tip, float(l0.w) * (s.slice_axis == 0 ? span : 1.0f),
                      float(l0.h) * (s.slice_axis == 1 ? span : 1.0f), s.rx, s.ry, pt.edge);
    const float along_u = (s.flips & 1 ? -0.25f : 0.25f) / s.rx * (s.slice_axis == 0 ? span : 1.0f);
    const float along_v = (s.flips & 2 ? -0.25f : 0.25f) / s.ry * (s.slice_axis == 1 ? span : 1.0f);
    taps.left_u = -ca * along_u;
    taps.left_v = -sa * along_v;
    taps.up_u = sa * along_u;
    taps.up_v = -ca * along_v;
    /* (A slice as long as its whole copy, as a line a few pixels wide has, is one all the same.) */
    taps.in_u = s.slice_axis != 0;
    taps.in_v = s.slice_axis != 1;
    /* Pixels just past its edges have taps inside it too: past a Stretched slice's sides only, its ends being the next
     * slices' (the reference's stretched strips have that last faint row along them). */
    past_u = pt.edge > 0.0f && s.slice_axis != 0 ? TIP_TAPS_REACH : 0.0f;
    past_v = pt.edge > 0.0f && s.slice_axis != 1 ? TIP_TAPS_REACH : 0.0f;
  }
  /* A ribbon's slice joined to the next: between its near edge (through p0, square to t0, the way the line runs where
   * it starts) and its far edge (through p1, square to t1). A pixel is in it where it is past the one and short of
   * the other (the next slice takes it from there: no gap, no seam), and is read where it would be on the rectangle:
   * as far along as its share of the way between the edges, as far across as it is off the middle line there. Which
   * pixels are past an edge: slice_reach; none past the far one of a slice cut at its line's end. */
  const bool joined = s.slice_axis >= 0;
  float2 j_mid{s.x, s.y}, j_t0, j_n0, j_p0, j_t1, j_n1, j_p1;
  float j_half = 0.0f, j_wide = 1.0f, j_on0 = 0.0f, j_on1 = 0.0f;
  if (joined) {
    const float along_dir = s.angle - s.slice_turn;
    j_t0 = {std::cos(along_dir), std::sin(along_dir)};
    j_n0 = {-j_t0.y, j_t0.x};
    j_half = s.slice_axis == 1 ? s.ry : s.rx;
    j_p0 = j_mid - j_t0 * j_half;
    j_t1 = s.end_set != 0 ? float2{std::cos(s.end_dir), std::sin(s.end_dir)} : j_t0;
    j_n1 = {-j_t1.y, j_t1.x};
    j_p1 = s.end_set != 0 ? float2{s.end_x, s.end_y} : j_mid + j_t0 * j_half;
    j_wide = s.end_set != 0 ? s.end_wide : 1.0f;
    j_on0 = slice_reach(j_t0, pt.edge);
    j_on1 = s.end_set == 1 ? slice_reach(j_t1, pt.edge) : 0.0f;
  }
  /* How far from its middle it can show at all, along each of its own ways: the box is wider (4 pixels each way, a turned
   * one's corners), three times what a stamp 10 pixels across covers. Each row starts and ends by it, a pixel and a
   * half over for the rounding and the row's own shift. */
  const float show_u = tip ? s.rx + past_u : s.rx + 0.5f * pt.edge + 1.0f,
              show_v = tip ? s.ry + past_v : s.ry + 0.5f * pt.edge + 1.0f;
  /* A picture whole (tip_row_block). */
  const bool in_rows = tip && !joined;
  TipRow row;
  float ink_u0 = -1e6f, ink_u1 = 1e6f, ink_v0 = -1e6f, ink_v1 = 1e6f;
  if (in_rows) {
    const TracedTip::Level &whole = tip->levels.front();
    const int at = std::clamp(level, 0, int(tip->levels.size()) - 1);
    const float halved = 1.0f / float(1 << std::clamp(level, 0, 30));
    row.lv = &tip->levels[size_t(at)];
    row.taps = pt.edge > 0.0f ? 4 : 1;
    row.across = row.taps == 4 ? float(whole.w) * halved : float(row.lv->w);
    row.down = row.taps == 4 ? float(whole.h) * halved : float(row.lv->h);
    row.half_w = 0.5f * float(row.lv->w);
    row.half_h = 0.5f * float(row.lv->h);
    row.ca = ca;
    row.sa = sa;
    row.rx = s.rx;
    row.ry = s.ry;
    row.flip_u = s.flips & 1 ? -1.0f : 1.0f;
    row.flip_v = s.flips & 2 ? -1.0f : 1.0f;
    row.most_u = s.rx + past_u;
    row.most_v = s.ry + past_v;
    row.off_u[1] = taps.up_u;
    row.off_v[1] = taps.up_v;
    row.off_u[2] = taps.left_u;
    row.off_v[2] = taps.left_v;
    if (row.lv->ink_x1 <= row.lv->ink_x0) {
      return;
    }
    /* Where its ink is, along each of its ways (a side the ink touches left open, held to the picture's edge where it
     * is read without Anti-aliasing): a second tip's picture can be mostly margin. */
    const auto ink = [](int from, int to, int size, float half, float over, float reach, float &r_a, float &r_b) {
      r_a = from <= 0 ? -1e6f : (float(from) - half) / over * 2.0f * reach;
      r_b = to >= size ? 1e6f : (float(to) - half) / over * 2.0f * reach;
    };
    float a, b;
    ink(row.lv->ink_x0, row.lv->ink_x1, row.lv->w, row.half_w, row.across, s.rx, a, b);
    ink_u0 = s.flips & 1 ? -b : a;
    ink_u1 = s.flips & 1 ? -a : b;
    ink(row.lv->ink_y0, row.lv->ink_y1, row.lv->h, row.half_h, row.down, s.ry, a, b);
    /* (The picture's rows go down, the stamp's way up.) */
    ink_v0 = s.flips & 2 ? a : -b;
    ink_v1 = s.flips & 2 ? b : -a;
  }
  for (int y = by0; y < by1; y++) {
    const float cy = float(ty0 + y) + 0.5f;
    const float dy = cy - place.y;
    int row0 = bx0, row1 = bx1;
    if (!joined) {
      float from = -1e6f, to = 1e6f;
      const auto within = [&](float at, float go, float least, float most) {
        if (std::abs(go) < 1e-4f) {
          to = at < least - 1.5f || at > most + 1.5f ? -1e6f : to;
          return;
        }
        const float a = (least - at) / go, b = (most - at) / go;
        from = std::max(from, std::min(a, b));
        to = std::min(to, std::max(a, b));
      };
      /* (The ink's a pixel over: its taps lie up to that far off the pixel's middle.) */
      within(dy * sa, ca, std::max(-show_u, ink_u0 - 1.0f), std::min(show_u, ink_u1 + 1.0f));
      within(dy * ca, -sa, std::max(-show_v, ink_v0 - 1.0f), std::min(show_v, ink_v1 + 1.0f));
      const float left = place.x - float(tx0) - 0.5f;
      row0 = std::max(row0, floor_int(std::clamp(left + from, -1e6f, 1e6f) - 1.5f));
      row1 = std::min(row1, floor_int(std::clamp(left + to, -1e6f, 1e6f) + 1.5f) + 1);
      if (row0 >= row1) {
        continue;
      }
    }
    else {
      /* Only where the row lies between the slice's edges (tested to the pixel below), a pixel and a half over: a
       * slice a few pixels long of a wide line running slanted has a box as big as the line is wide, nearly all of it
       * past one edge or the other. */
      const float first = float(tx0 + row0) + 0.5f, last = float(tx0 + row1) - 0.5f;
      bool none = false;
      const auto beyond = [&](float2 through, float2 way, float least) {
        /* dot((cx, cy) - through, way) >= least. */
        const float at = (cy - through.y) * way.y, need = least - at;
        if (std::max((first - through.x) * way.x, (last - through.x) * way.x) < need - 0.01f) {
          none = true;
          return;
        }
        if (std::abs(way.x) < 0.01f) {
          return;
        }
        const float x = std::clamp(through.x + need / way.x - float(tx0) - 0.5f, -1e6f, 1e6f);
        if (way.x > 0.0f) {
          row0 = std::max(row0, floor_int(x - 1.5f));
        }
        else {
          row1 = std::min(row1, floor_int(x + 1.5f) + 1);
        }
      };
      beyond(j_p0, j_t0, SLICE_HAIR - j_on0);
      beyond(j_p1, j_t1 * -1.0f, j_on1 - SLICE_HAIR);
      if (none || row0 >= row1) {
        continue;
      }
    }
    /* How far right of its middle this row's pixels are read (stamp_by_rows). */
    float row_on = 0.0f;
    if (by_rows) {
      float from = -1e9f, to = 1e9f;
      const auto cut = [&](float at, float go, float half) {
        if (std::abs(go) < 1e-6f) {
          to = std::abs(at) > half ? -1e9f : to;
          return;
        }
        const float a = (-half - at) / go, b = (half - at) / go;
        from = std::max(from, std::min(a, b));
        to = std::min(to, std::max(a, b));
      };
      cut(dy * sa, ca, s.rx);
      cut(dy * ca, -sa, s.ry);
      if (to <= from) {
        continue;
      }
      const float left = place.x + from + 1e-4f;
      row_on = left - std::floor(left);
    }
    /* What the stamp lays at a pixel its shape covers by `cov`: its hardness, amount and paper. */
    const auto lay = [&](int x, float cov, float dx, float dyx, float u, float v, const float *tc) {
      if (!pt.constant && cov > 0.0f) {
        /* A ribbon's slice fades by how far across the band it is only. */
        const float q = s.slice_axis == 1 ? std::abs(u / s.rx) :
                        s.slice_axis == 0 ? std::abs(v / s.ry) :
                                            std::sqrt((u / s.rx) * (u / s.rx) + (v / s.ry) * (v / s.ry));
        cov *= pt.falloff[size_t(std::clamp(int(q * 1024.0f), 0, 1023))];
      }
      if (cov <= 0.0f) {
        return;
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
    };
    if (in_rows) {
      for (int x = row0; x < row1; x += ROW_BLOCK) {
        if (done(x, std::min(ROW_BLOCK, row1 - x), y)) {
          continue;
        }
        float dx[ROW_BLOCK], cov[ROW_BLOCK], rgb[ROW_BLOCK][3];
        for (int i = 0; i < ROW_BLOCK; i++) {
          dx[i] = float(int(tx0) + x + i) + 0.5f - place.x + row_on;
        }
        tip_row_block(row, dx, dy, cov, pt.tip_colors != 0 ? rgb : nullptr);
        for (int i = 0; i < std::min(ROW_BLOCK, row1 - x); i++) {
          if (cov[i] > 0.0f) {
            /* (The falloff reads only how far, not which way.) */
            lay(x + i, cov[i], dx[i], dy, dx[i] * ca + dy * sa, -dx[i] * sa + dy * ca, rgb[i]);
          }
        }
      }
      continue;
    }
    for (int x = row0; x < row1; x++) {
      if ((x - row0) % ROW_BLOCK == 0 && done(x, std::min(ROW_BLOCK, row1 - x), y)) {
        x += ROW_BLOCK - 1;
        continue;
      }
      const float cx = float(tx0 + x) + 0.5f;
      float dx = cx - place.x + row_on, dyx = dy;
      if (joined) {
        const float2 pp{cx, cy};
        const float d0 = dot(pp - j_p0, j_t0), d1 = dot(j_p1 - pp, j_t1);
        /* (A hair over, so an edge between two pixels takes neither's.) */
        if (d0 + j_on0 <= SLICE_HAIR || d1 - j_on1 < -SLICE_HAIR || !(d0 + d1 > 1e-6f)) {
          continue;
        }
        const float f = d0 / (d0 + d1);
        const float2 on = j_p0 + (j_p1 - j_p0) * f;
        float2 n = j_n0 * (1.0f - f) + j_n1 * f;
        const float nl = std::sqrt(dot(n, n));
        n = nl > 1e-6f ? n * (1.0f / nl) : j_n0;
        const float2 flat = j_t0 * ((2.0f * f - 1.0f) * j_half) +
                            j_n0 * (dot(pp - on, n) / (1.0f + (j_wide - 1.0f) * f));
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
      /* The stamp's coverage at this pixel's middle: a picture tip's own, read from its copy, inside the stamp's
       * rectangle; the Round tip's by its edge (round_tip_cover). Hardness after. */
      if (tip) {
        /* (Along a slice its edges have said.) */
        if ((s.slice_axis != 0 && std::abs(u) > s.rx + past_u) || (s.slice_axis != 1 && std::abs(v) > s.ry + past_v)) {
          continue;
        }
        float gx = u / s.rx * 0.5f + 0.5f, gy = 0.5f - v / s.ry * 0.5f;
        if (s.slice_axis == 0) {
          gx = s.slice0 + (s.slice1 - s.slice0) * gx;
        }
        else if (s.slice_axis == 1) {
          gy = s.slice0 + (s.slice1 - s.slice0) * gy;
        }
        cov = tip_sample(*tip, level, pt.edge > 0.0f ? &taps : nullptr, gx, gy, pt.tip_colors != 0 ? tc : nullptr);
      }
      else {
        /* A Stretched slice of it is a band: its edges only across it. */
        const float d = s.slice_axis == 0 ? std::abs(v) - s.ry :
                        s.slice_axis == 1 ? std::abs(u) - s.rx :
                                            stamp_edge_distance(u, v, s.rx, s.ry);
        cov = !pt.edge_inside    ? round_tip_cover(d, pt.edge, s.rx, s.ry) :
              s.slice_axis >= 0 ? std::clamp(-d / std::max(std::min(pt.edge, std::min(s.rx, s.ry)), 1e-6f), 0.0f, 1.0f) :
                                  round_tip_inside(u, v, d, pt.edge, s.rx, s.ry, right, up);
        if (cov <= 0.0f) {
          continue;
        }
      }
      lay(x, cov, dx, dyx, u, v, tc);
    }
  }
}

template<typename Fn>
static void stamp_cover(const Painter &pt, const TracedStamp &s, int64_t tx0, int64_t ty0, int x0, int y0, int x1,
                        int y1, Fn &&fn)
{
  stamp_cover(pt, s, tx0, ty0, x0, y0, x1, y1, fn, [](int, int, int) { return false; });
}

/* Stamp `s`'s own colour at a pixel whose picture shows `tc` there (brush_tip_colors), into `col`. */
static void tip_colored(const Painter &pt, const TracedStamp &s, const float *tc, float col[3])
{
  const float line[3] = {s.r, s.g, s.b};
  for (int k = 0; k < 3; k++) {
    col[k] = pt.tip_colors == 0 ? line[k] :
             pt.tip_colors == 1 ? tc[k] :
             pt.tip_colors == 2 ? tc[k] * line[k] :
                                  tc[k] * s.white + (1.0f - tc[k]) * line[k];
  }
}

/* A mixing stamp's pixel (x, y), its place `i` in `buf`: the stamp takes the place of what is there by its strength `w`
 * (its amount `a` at its cap) and lays its paint by the share of it the paint it carries makes (StampMix::alpha), its
 * colour averaged with what is under it (stamp_averaged). So where it carries paint fainter than what was there (clear
 * paper dragged over a line) the pixel comes to show less, and a blender thins and spreads a line on a clear layer
 * as the reference's do. Each stamp works on what the last left, covered or not. A cap under full is as far as the
 * stamp takes a pixel, one further along left as it is. A picture's own colours (`tc` there) are its own paint's, as
 * they are without mixing, for Carry, which mixes each pixel's in place of the line's; Smudge's and Blend's own paint is
 * the line's colour whatever the picture's, as in the reference. */
static void paint_mixed(const Painter &pt, const TracedStamp &s, const StampMix &mix, int64_t x, int64_t y, float a,
                        const float *tc, Buffer &buf, size_t i)
{
  float col[3] = {mix.r, mix.g, mix.b}, alpha = mix.alpha;
  if (const MixField *field = mix.field) {
    const int64_t fx = x - field->x0, fy = y - field->y0;
    if (fx < 0 || fy < 0 || fx >= field->w || fy >= field->h) {
      return;
    }
    const float *fp = &field->paint[(size_t(fy) * size_t(field->w) + size_t(fx)) * 4];
    std::copy(fp, fp + 3, col);
    alpha = fp[3];
  }
  else if (pt.tip_colors != 0 && pt.tip_colors != 3 && mix.own > 0.0f) {
    /* A grey picture screened with the line's colour lays the line's alone, its light parts too: the reference's carrying
     * brush with such a tip draws solid black in black, its picture's greys up to 113 of 255. */
    float own[3];
    tip_colored(pt, s, tc, own);
    if (mix.cone) {
      brush_pigment_in(mix.light, own, own);
    }
    for (int c = 0; c < 3; c++) {
      col[c] += (own[c] - mix.mine[c]) * mix.own;
    }
  }
  const float cap = std::min(s.cap, 1.0f), amount = std::clamp(a, 0.0f, 1.0f), w = amount * cap;
  if (mix.under) {
    float there[4];
    under_at(*mix.under, x, y, there);
    stamp_averaged(col, there, w, alpha);
  }
  const float was = float(buf.a[i]) / float(FULL), k_was = float(buf.k[i]) / float(FULL), full = cap * alpha;
  const float to = full >= was ? full : alpha >= was ? was : full + (1.0f - cap) * was;
  const float now = pt.light ? std::max(was, full * amount) : was + (to - was) * amount;
  const float k = pt.light ? std::max(k_was, w) : cap > k_was ? k_was + (cap - k_was) * amount : k_was;
  const int old = buf.a[i];
  buf.a[i] = uint16_t(std::clamp(int(double(now) * double(FULL) + 0.5), 0, FULL));
  buf.k[i] = uint16_t(std::clamp(int(double(std::max(k, now)) * double(FULL) + 0.5), int(buf.k[i]), FULL));
  /* Light Glaze's strongest stamp with its colour, as paint_stamp's. */
  const float share = pt.light     ? (int(buf.a[i]) > old ? 1.0f : 0.0f) :
                      now > 0.0f ? std::clamp(w * alpha / now, 0.0f, 1.0f) :
                                     0.0f;
  for (int c = 0; c < 3; c++) {
    float &into = buf.rgb[i * 3 + size_t(c)];
    into += (col[c] - into) * share;
  }
}

/* A mixing stamp's shape: each pixel it covers (stamp_cover, the canvas's own pixels), row by row. It is worked out apart
 * from the mixing, which needs it twice (what the stamp takes up, then what it lays) and has to go a stamp at a time:
 * the shapes don't, so they are made ahead, many side by side. */
struct StampShape {
  struct Px {
    int x, y;
    float cov, a;
  };
  int64_t x0 = 0, y0 = 0;
  std::vector<Px> px;
  /* The picture's own colours, where the brush draws in them. */
  std::vector<std::array<float, 3>> rgb;
};

static void stamp_shape(const Painter &pt, const TracedStamp &s, StampShape &r)
{
  int w, h;
  stamp_pixels(s, r.x0, r.y0, w, h);
  r.px.clear();
  r.rgb.clear();
  stamp_cover(pt, s, r.x0, r.y0, 0, 0, w, h, [&](int x, int y, float cov, float a, const float *tc) {
    r.px.push_back({x, y, cov, a});
    if (pt.tip_colors != 0) {
      r.rgb.push_back({tc[0], tc[1], tc[2]});
    }
  });
}

/* Stamp `s` into the buffer of the tile at (tx0, ty0), pixels [x0, x1) x [y0, y1) of it only. */
static void paint_stamp(const Painter &pt, const TracedStamp &s, int64_t tx0, int64_t ty0, int x0, int y0, int x1,
                        int y1, Buffer &buf)
{
  const float cap = s.cap;
  /* A pixel in the stamp's own colour that is as covered as the stamp's cap brings it to stays as it is, whatever the
   * stamp's shape and the paper come to there. Most of a line of close stamps is like that: in a wash 150 pixels wide,
   * four of five of the pixels its stamps cover. (A hair over the cap, for what the sums below round up.) */
  const int full = int(std::clamp(double(cap) * (1.0 + 1e-6), 0.0, 1.0) * double(FULL));
  const auto done = [&](int x, int n, int y) {
    if (pt.tip_colors != 0) {
      return false;
    }
    const size_t i = size_t(y) * T + size_t(x);
    const uint16_t *was = &buf.a[i];
    if (was[0] < full || was[n - 1] < full) {
      return false;
    }
    int least = FULL;
    for (int k = 0; k < n; k++) {
      least = std::min(least, int(was[k]));
    }
    if (least < full) {
      return false;
    }
    const float *there = &buf.rgb[i * 3];
    int other = 0;
    for (int k = 0; k < n; k++) {
      other |= int(there[k * 3] != s.r) | int(there[k * 3 + 1] != s.g) | int(there[k * 3 + 2] != s.b);
    }
    return other == 0;
  };
  stamp_cover(pt, s, tx0, ty0, x0, y0, x1, y1, [&](int x, int y, float, float a, const float *tc) {
    if (a <= 0.0f) {
      return;
    }
    const size_t i = size_t(y) * T + size_t(x);
    const int old = buf.a[i];
    /* The coverage the stamp brings the pixel to: toward its cap by its amount (Light Glaze: the larger of the two),
     * worked out in floats and rounded down to the buffer's step (FULL). */
    const float was = float(old) / float(FULL), amount = std::clamp(a, 0.0f, 1.0f);
    const float to = pt.light ? cap * amount : cap > was ? was + (cap - was) * amount : was;
    const int now = int(double(std::clamp(to, 0.0f, 1.0f)) * double(FULL));
    /* Light Glaze keeps the strongest stamp, its colour with it: where a later one is no stronger the earlier one's
     * stays, as in the reference's lines of many-coloured stamps. */
    if (pt.light) {
      if (now > old) {
        buf.a[i] = uint16_t(std::min(now, FULL));
        float col[3];
        tip_colored(pt, s, tc, col);
        std::copy(col, col + 3, &buf.rgb[i * 3]);
      }
      return;
    }
    /* Otherwise a stamp's colour always lies over those before it, by its strength's share of the coverage after it, also
     * where it adds no coverage (a covered pixel, or a stamp fainter than what is there): the reference's stamps of
     * different brightness, laid over each other at several flows and opacities, showed the last one on top. */
    const int kept = std::max(now, old);
    if (kept <= 0) {
      return;
    }
    const float *there = &buf.rgb[i * 3];
    if (pt.tip_colors == 0 && there[0] == s.r && there[1] == s.g && there[2] == s.b) {
      /* In the stamp's own colour already: only its coverage grows (blending the two would add none). */
      buf.a[i] = uint16_t(std::min(kept, FULL));
      return;
    }
    buf.a[i] = uint16_t(std::min(kept, FULL));
    const float w = std::clamp(amount * std::min(cap, 1.0f) / (float(kept) / float(FULL)), 0.0f, 1.0f);
    if (!(w > 0.0f)) {
      return;
    }
    float col[3];
    tip_colored(pt, s, tc, col);
    for (int c = 0; c < 3; c++) {
      float &into = buf.rgb[i * 3 + size_t(c)];
      into += (col[c] - into) * w;
    }
  }, done);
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

/* Post-Smoothing (BrushSettings::post_correction, 1-100): once the pen lifts, the places its line no longer needs are
 * left out and the path runs through the rest as one smooth curve. Measured from the reference's own corrected lines,
 * whose points are kept places of the line to the last digit.
 *
 * 1. It chooses from the line's places (the stabilizer's: the first and last samples and the middles between), the path
 *    between two further apart than POST_PIECE_WHOLE screen pixels also cut in POST_PIECE_STEPS (post_places).
 * 2. Passes, until one leaves everything as it is: from the line's start each two pieces are joined into one when they
 *    may be, dropping the place between them, else the first is left and the next two are tried. So the places kept sit
 *    at halves, quarters, eighths of the line. Two pieces may be joined when the smooth curve through what is left
 *    (spline_tangents, over the POST_AROUND places either side) keeps every place dropped so far on the joined piece,
 *    and on the pieces either side of it, within its tolerance; and when the pressure and the pen's lean at the place
 *    between them are close to what the ends give there (POST_PROFILE of the amount, POST_PROFILE_MOST at the most), so
 *    a swell of pressure keeps the places it needs. The end where the pen lifts counts as no pressure, which keeps the
 *    place before it. At least three places are kept.
 *
 * A place's tolerance is POST_TOLERANCE pixels times the amount squared (9 pixels at 10, 35 at 20, 875 at 100, where
 * nothing but the ends and one place is kept). Match Screen Zoom divides it by the view's zoom, so a line drawn zoomed
 * out, where a hand's wobble is larger on the canvas, is smoothed more. Less When Slow takes the share of it that the
 * pen's speed was there (Place::speed), POST_SLOW_LEAST of it at the least.
 *
 * How it was found: lines of 5 to 376 samples drawn in the reference at every amount and three zooms. From 40 up all
 * but the fastest come out within 0.05 pixels of its lines (unsmoothed they are 29 to 52 away on average), most at 20
 * too; at 5 and 10, where a line keeps dozens of places, 0.5 and 2.5 pixels away on average. */
static constexpr float POST_TOLERANCE = 0.0875f;
static constexpr float POST_SLOW_LEAST = 0.11f;
static constexpr float POST_PIECE_WHOLE = 16.0f;
static constexpr int POST_PIECE_STEPS = 4;
static constexpr float POST_PROFILE = 0.036f;
static constexpr float POST_PROFILE_MOST = 0.75f;
static constexpr size_t POST_AROUND = 2;

/* The places of one run of the line (`n` of them from `s`) Post-Smoothing chooses from: its own, and more along a long
 * piece of its path. */
static std::vector<Place> post_places(const Place *s, size_t n, float view)
{
  std::vector<Place> out{s[0]};
  for (const Piece &piece : run_pieces(s, n)) {
    const int steps = distance(piece.a.pos, piece.b.pos) * view > POST_PIECE_WHOLE ? POST_PIECE_STEPS : 1;
    for (int k = 1; k < steps; k++) {
      const float t = float(k) / float(steps);
      Place p = place_mix(piece.a, piece.b, t);
      p.pos = piece_at(piece, t);
      p.corner = false;
      out.push_back(p);
    }
    out.push_back(piece.b);
  }
  return out;
}

/* How far `p` is from a cubic piece from `a` to `b` with tangents `ma` and `mb` (its derivative at its ends). */
static float hermite_distance(float2 p, float2 a, float2 ma, float2 b, float2 mb)
{
  constexpr int STEPS = 16;
  float least = std::numeric_limits<float>::max();
  float2 from = a;
  for (int k = 1; k <= STEPS; k++) {
    const float t = float(k) / float(STEPS), t2 = t * t, t3 = t2 * t;
    const float2 to = a * (2.0f * t3 - 3.0f * t2 + 1.0f) + ma * (t3 - 2.0f * t2 + t) + b * (3.0f * t2 - 2.0f * t3) +
                      mb * (t3 - t2);
    least = std::min(least, segment_distance(p, from, to));
    from = to;
  }
  return least;
}

/* The places of one run that are kept, of `all` it chooses from; `lift`: its end is where the pen left. */
static std::vector<Place> post_kept(const std::vector<Place> &all, const BrushSettings &settings,
                                    const TracedLook &look, bool lift)
{
  const size_t count = all.size();
  if (count <= 3) {
    return all;
  }
  const float amount = float(std::clamp(settings.post_correction, 0, 100));
  float most = POST_TOLERANCE * amount * amount;
  if (settings.post_correction_by_view) {
    most /= std::max(look.view_scale, 1e-9f);
  }
  const float profile = std::min(POST_PROFILE * amount, POST_PROFILE_MOST);
  const auto within = [&](size_t i, float d) {
    return d <= most * (settings.post_correction_by_speed ? std::clamp(all[i].speed, POST_SLOW_LEAST, 1.0f) : 1.0f);
  };
  const auto pressure = [&](size_t i) { return lift && i + 1 == count ? 0.0f : all[i].pressure; };
  std::vector<float> along(count, 0.0f);
  for (size_t i = 1; i < count; i++) {
    along[i] = along[i - 1] + distance(all[i - 1].pos, all[i].pos);
  }
  std::vector<size_t> now(count), next;
  for (size_t i = 0; i < count; i++) {
    now[i] = i;
  }
  std::vector<size_t> around;
  std::vector<float2> at, tangent;
  for (bool joined = true; joined && now.size() > 3;) {
    joined = false;
    next.assign(1, now[0]);
    for (size_t i = 0; i + 1 < now.size();) {
      const auto may_join = [&]() {
        if (i + 2 >= now.size()) {
          return false;
        }
        const size_t a = now[i], m = now[i + 1], b = now[i + 2];
        const float span = along[b] - along[a], t = span > 1e-6f ? (along[m] - along[a]) / span : 0.5f;
        if (std::abs(pressure(m) - (pressure(a) + (pressure(b) - pressure(a)) * t)) > profile ||
            std::abs(all[m].tilt - (all[a].tilt + (all[b].tilt - all[a].tilt) * t)) > profile)
        {
          return false;
        }
        /* The places either side as they are now: those this pass has kept, then those it hasn't come to. */
        const size_t before = std::min(POST_AROUND, next.size() - 1);
        around.assign(next.end() - std::ptrdiff_t(before + 1), next.end());
        for (size_t k = i + 2; k < now.size() && k <= i + 2 + POST_AROUND; k++) {
          around.push_back(now[k]);
        }
        at.clear();
        for (const size_t k : around) {
          at.push_back(all[k].pos);
        }
        spline_tangents(at, tangent);
        for (size_t k = before > 0 ? before - 1 : 0; k < std::min(before + 2, around.size() - 1); k++) {
          for (size_t j = around[k] + 1; j < around[k + 1]; j++) {
            if (!within(j, hermite_distance(all[j].pos, at[k], tangent[k], at[k + 1], tangent[k + 1]))) {
              return false;
            }
          }
        }
        return true;
      };
      if (may_join()) {
        next.push_back(now[i + 2]);
        i += 2;
        joined = true;
      }
      else {
        next.push_back(now[i + 1]);
        i++;
      }
    }
    now.swap(next);
  }
  std::vector<Place> out;
  out.reserve(now.size());
  for (const size_t i : now) {
    out.push_back(all[i]);
    out.back().spline = true;
  }
  return out;
}

static void post_correct(std::vector<Place> &places, const BrushSettings &settings, const TracedLook &look)
{
  if (settings.post_correction <= 0 || places.size() < 3) {
    return;
  }
  std::vector<Place> out;
  size_t start = 0;
  for (size_t i = 1; i < places.size(); i++) {
    const bool last = i + 1 == places.size();
    if (!places[i].corner && !last) {
      continue;
    }
    const std::vector<Place> all = post_places(&places[start], i - start + 1, look.view_scale);
    std::vector<Place> run = post_kept(all, settings, look, last);
    for (Place &p : run) {
      p.spline = true;
    }
    out.insert(out.end(), run.begin() + (out.empty() ? 0 : 1), run.end());
    start = i;
  }
  places = std::move(out);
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
    p.held = s.held;
    p.tilt = std::clamp(length(s.tilt) / 90.0f, 0.0f, 1.0f);
    p.azimuth = length(s.tilt) > 0.0f ? std::atan2(s.tilt.y, s.tilt.x) : 0.0f;
    /* A lifted line's last sample, where the pen left, is a place of its own even where the line already is: the end
     * ramp counts it, so the line keeps its width until its last stretch. */
    const bool lift_end = lifted && i == last && places.size() >= 2;
    /* A sample where the last one was adds nothing: the first there keeps its pressure. */
    if (!places.empty() && distance(places.back().pos, p.pos) < 0.01f && !lift_end) {
      places.back().held += 1 + s.held;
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
      post_correct(places, settings, look);
    }
  }
  return places;
}

/* A line's colours before its stamps change them: `layer` its Layer Color, `white` a picture tip's white end. */
struct LineColors {
  Color main, sub, layer;
  float white = 1.0f;
};

/* The colours the line `seed` numbers starts from: Every Line's changes (`line_hue_drift`, `line_sat_drift`,
 * `line_val_drift`: up to that much either way, one number each for the line), then its share of the second colour
 * mixed into the drawing colour (up to `line_layer_color`). The stamps' own changes come on top, as the reference
 * changes a line's colours as it is drawn and its stamps' from those. Worked out from the brush, so every brush layer
 * starts from the same. Change Every Whole Stroke is the older way to the same thing, by the stamps' own settings:
 * with it on these do nothing. */
static LineColors line_colors_of(const BrushSettings &b, Color main, Color sub, uint32_t seed)
{
  LineColors c;
  c.main = main;
  c.sub = sub;
  c.layer = Color{b.layer_color_r, b.layer_color_g, b.layer_color_b, sub.a};
  if (!brush_line_changes_color(b)) {
    return c;
  }
  TracedStream rnd{traced_mix64((uint64_t(seed) << 32) | 0x6c696e65)};
  /* All four numbers drawn whatever is on, so turning one on leaves the others' as they were. */
  float at[4];
  for (float &v : at) {
    v = rnd.next();
  }
  const auto part = [&](float amount, int k) {
    ColorPart p;
    p.from = -amount;
    p.to = amount;
    p.at = at[k];
    return p;
  };
  Color &second = b.layer_color_on ? c.layer : c.sub;
  color_parts_change(b, part(b.line_hue_drift, 0), part(b.line_sat_drift, 1), part(b.line_val_drift, 2), c.main, second,
                     c.white);
  const float share = b.line_layer_color * at[3];
  if (share > 0.0f) {
    const float d[3] = {c.main.r, c.main.g, c.main.b}, e[3] = {second.r, second.g, second.b};
    float laid[3] = {e[0], e[1], e[2]}, out[3];
    if (b.layer_color_on) {
      layer_color_blend(b.layer_color_blend, d, laid);
    }
    brush_mix(b, d, 1.0f - share, laid, share, out);
    c.main.r = std::clamp(out[0], 0.0f, 1.0f);
    c.main.g = std::clamp(out[1], 0.0f, 1.0f);
    c.main.b = std::clamp(out[2], 0.0f, 1.0f);
  }
  return c;
}

/* A stroke's maker for the brush's tip `images`, its radius `r0` (pixels) and colours (`from_sub`: a brush layer
 * painting in the sub colour). */
static void maker_fill(Maker &m, const std::vector<BrushImage> &images, float r0, const LineColors &colors,
                       bool from_sub = false)
{
  m.r0 = std::max(r0, 0.01f);
  m.images = int(images.size());
  m.aspects.clear();
  for (const BrushImage &image : images) {
    m.aspects.push_back(float(std::max(image.width, 1)) / float(std::max(image.height, 1)));
  }
  m.list = brush_tip_list(m.b.tip_list);
  m.image_tip = m.b.name != BRUSH_ROUND_TIP;
  m.reach = soft_tip_reach(m.b, m.image_tip);
  m.main = from_sub ? colors.sub : colors.main;
  /* Layer Color on: the second colour is the layer's own (the colour changes move it with the drawing colour). */
  m.sub = m.b.layer_color_on ? colors.layer : from_sub ? colors.main : colors.sub;
  m.start_white = colors.white;
}

/* A layer's tiles as mixing averages them (in cone space, brush_pigment_in), premultiplied RGBA floats, each turned once: a stamp
 * reads thousands of its pixels, and its neighbours the same ones. At most PIGMENT_TILES_MOST are held. */
struct PigmentTiles {
  static constexpr size_t PIGMENT_TILES_MOST = 32;
  struct Turned {
    const RasterTile *of = nullptr;
    std::vector<float> px;
  };
  std::unordered_map<int64_t, Turned> tiles;

  /* Good until the next call. */
  const float *tile(int64_t key, const RasterTile &from, bool cone, float light)
  {
    const auto it = tiles.find(key);
    if (it != tiles.end() && it->second.of == &from) {
      return it->second.px.data();
    }
    if (it == tiles.end() && tiles.size() >= PIGMENT_TILES_MOST) {
      tiles.clear();
    }
    Turned &t = tiles[key];
    t.of = &from;
    t.px.assign(size_t(T) * T * 4, 0.0f);
    if (!cone) {
      /* As they are, in floats. */
      for (size_t i = 0; i < size_t(T) * T * 4; i++) {
        t.px[i] = raster_float(from.rgba[i]);
      }
      return t.px.data();
    }
    parallel_for(size_t(T), 16, [&](size_t begin, size_t end) {
      /* Painted areas repeat a colour from pixel to pixel. */
      uint16_t was[4] = {0, 0, 0, 0};
      float now[4] = {0.0f, 0.0f, 0.0f, 0.0f};
      for (size_t i = begin * T; i < end * T; i++) {
        const uint16_t *px = &from.rgba[i * 4];
        if (std::memcmp(px, was, sizeof(was)) != 0) {
          std::memcpy(was, px, sizeof(was));
          std::fill(now, now + 4, 0.0f);
          const float a = raster_float(px[3]);
          if (a > 0.0f) {
            const float straight[3] = {raster_float(px[0]) / a, raster_float(px[1]) / a, raster_float(px[2]) / a};
            brush_pigment_in(light, straight, now);
            for (int k = 0; k < 3; k++) {
              now[k] *= a;
            }
            now[3] = a;
          }
        }
        std::memcpy(&t.px[i * 4], now, sizeof(now));
      }
    });
    return t.px.data();
  }
};

/* One coat of a stroke: its stamps so far, and those settled into a buffer of their own (those before the first that
 * changed, the last two paints). The line is one coat; each brush layer above it, another. */
struct Coat {
  std::vector<TracedStamp> painted;
  /* Where each of them can show (stamp_rect; not a mixing coat's). */
  std::vector<Rect> rects;
  size_t settled_count = 0;
  std::map<int64_t, std::unique_ptr<Buffer>> settled;
  /* Stamps are settled as soon as they are likely to stay (coat_settle): the last few times' tiles as they were before,
   * to go back to where one changed after all, and how many at the end changed each of the last few times. */
  struct Step {
    size_t count = 0;
    std::shared_ptr<const MixField> field;
    std::vector<std::pair<int64_t, std::unique_ptr<Buffer>>> tiles;
  };
  std::vector<Step> steps;
  size_t changing[4] = {0, 0, 0, 0};
  /* A coat that mixes with what is under it is painted a stamp at a time, each mixing with what the ones before laid:
   * each stamp's pick-up as carried on (premultiplied RGBA), what it laid (for the test hook), the last settled
   * stamp's blur (Blend's, carried into the next), and the tiles the stamps since were painted into, in order, over
   * copies of the settled ones. */
  bool mixing = false;
  std::vector<std::array<float, 4>> carry;
  std::vector<TracedMix> mixes;
  std::shared_ptr<const MixField> last_field;
  PigmentTiles pigment;
  std::map<int64_t, std::unique_ptr<Buffer>> working;
};

struct TracedState {
  Coat line;
  /* What a mixing stroke painted in cells mixes with, in cells (layer_in_cells), and what that was made of. */
  RasterImage cells_under;
  const RasterImage *cells_under_of = nullptr;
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
 *                full, as the grain's Overlay does with the paper's lightness.
 * 1 is the line's opacity. A grain of the layer's own, or of those below, can lift its paint past that, up to `most`
 * (1 over the opacity: full paint). Both count whole in every mode (but `d` in Height, where nothing stays bare past
 * 1), and Color Dodge then paints where the layers below lay nothing too. The result stops at 1, the line's opacity,
 * but where one paint is shown as it is: Lighten, Subtract, and Normal where only one of them lays. Measured on the
 * reference with papers that lift the base, the second tip and both, in every mode at an opacity of 70% and five of
 * them at 40%. */
float brush_dual_combine(int mode, float m, float d, float most)
{
  most = std::max(most, 1.0f);
  m = std::clamp(m, 0.0f, most);
  d = std::clamp(d, 0.0f, most);
  const bool as_it_is = BrushDualMode(mode) == BrushDualMode::Lighten ||
                        BrushDualMode(mode) == BrushDualMode::Subtract ||
                        (BrushDualMode(mode) == BrushDualMode::Normal && (m <= 0.0f || d <= 0.0f));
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
      r = d > 1.0f ? 1.0f : m <= 0.0f ? 0.0f : d >= 1.0f ? 1.0f : m / (1.0f - d);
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
      const float s = 1.0f - std::min(d, 1.0f);
      r = m <= 0.5f ? 2.0f * m * s : 1.0f - 2.0f * (1.0f - m) * (1.0f - s);
      break;
    }
  }
  return std::clamp(r, 0.0f, as_it_is ? most : 1.0f);
}

/* A brush layer's colour channel `d` combined into the layers' below `m` by its mode, before it is held to 0-1: as its
 * coverage combines, but for
 *   Normal      the layer's own colour (W3C's normal blend, B = Cs: source-over is for the coverage, not the colour);
 *   Hard Mix    0 or 1, by whether the two together reach 1;
 *   Height      1 - 2 (1 - m) d all the way down, the half of W3C's overlay its coverage takes above the middle;
 *   Subtract, Linear Burn: under 0 where they take more than there is, which counts where two paints lie on each other
 *               (stroke_at): only their sum is held.
 * All four measured on the reference with a grey picture under a second tip of one colour, at opacities of 70 and
 * 100%. */
static float dual_color_open(int mode, float m, float d)
{
  switch (BrushDualMode(mode)) {
    case BrushDualMode::Normal:
      return d;
    case BrushDualMode::Subtract:
      return m - d;
    case BrushDualMode::LinearBurn:
      return m + d - 1.0f;
    case BrushDualMode::HardMix:
      return m + d >= 1.0f ? 1.0f : 0.0f;
    case BrushDualMode::Height:
      return 1.0f - 2.0f * (1.0f - m) * d;
    default:
      return brush_dual_combine(mode, m, d);
  }
}

static float dual_color(int mode, float m, float d)
{
  return std::clamp(dual_color_open(mode, m, d), 0.0f, 1.0f);
}

/* Whether a brush layer whose colour combines too (BrushLayerAffects::Both) paints past the layers below it. Its mode
 * is then a blend of the two paints rather than of their coverages, what is bare below it standing as white: a mode
 * that changes white (Multiply lays its colour there) paints there, one that leaves white as it is (Add, Screen) lays
 * nothing there and only recolours what is below. Measured on the reference with a wide layer and a narrow one, black
 * and white, under each mode: its coverage was the two together (m + d - m d) in the first kind and the lower one's
 * own in the second, whatever the colours. */
static bool dual_paints_past(int mode)
{
  switch (BrushDualMode(mode)) {
    case BrushDualMode::Normal:
    case BrushDualMode::Multiply:
    case BrushDualMode::Subtract:
    case BrushDualMode::Darken:
    case BrushDualMode::LinearBurn:
    case BrushDualMode::Height:
      return true;
    default:
      return false;
  }
}

/* How a brush's stamps are painted: its tip, falloff, edges and build-up. */
static Painter painter_for(const BrushSettings &b, const std::vector<BrushImage> &images, TracedState &st)
{
  Painter pt;
  pt.round = b.name == BRUSH_ROUND_TIP;
  pt.constant = b.falloff == int(BrushFalloff::Constant);
  pt.edge = std::clamp(b.anti_alias, 0.0f, BRUSH_EDGE_MOST);
  pt.edge_inside = brush_edge_inside(b, !traced_tip_round(b.name));
  pt.soft_corner = b.edge_inside && b.falloff != int(BrushFalloff::Constant);
  pt.light = brush_rendering(b) == BrushRendering::LightGlaze;
  if (!pt.constant) {
    const float emphasised = brush_emphasised_tip(b);
    pt.falloff.resize(1024);
    for (int i = 0; i < 1024; i++) {
      const float t = (float(i) + 0.5f) / 1024.0f;
      pt.falloff[size_t(i)] = emphasised > 0.0f ? emphasised * brush_emphasised_falloff(t) :
                                                  std::clamp(brush_falloff_at(b, t, i), 0.0f, 1.0f);
    }
  }
  if (!pt.round) {
    for (const BrushImage &image : images) {
      std::shared_ptr<const TracedTip> &tip = st.tips[image.id];
      if (!tip) {
        tip = tip_kept_of(image);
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
  return int(pixel >= 0 ? pixel / T : -((T - 1 - pixel) / T));
}

/* Rows [y0, y1) of a tile's buffer as `from`'s, or empty with none. */
static void buffer_rows_copy(const Buffer *from, Buffer &buf, int y0, int y1)
{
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
}

/* Stamps painted into settled buffers so far, over every line (traced_settled_stamps). */
static std::atomic<uint64_t> g_settled_stamps{0};

uint64_t traced_settled_stamps()
{
  return g_settled_stamps.load();
}

/* Settled buffers back to where the first `first` stamps are all that is in them: to the last step from there, or none. */
static void coat_steps_back(Coat &coat, size_t first)
{
  while (first < coat.settled_count && !coat.steps.empty()) {
    Coat::Step &step = coat.steps.back();
    for (auto &[key, buf] : step.tiles) {
      if (buf) {
        coat.settled[key] = std::move(buf);
      }
      else {
        coat.settled.erase(key);
      }
    }
    coat.settled_count = step.count;
    coat.last_field = step.field;
    coat.steps.pop_back();
  }
  if (first < coat.settled_count) {
    coat.settled.clear();
    coat.settled_count = 0;
    coat.last_field.reset();
  }
}

/* How far a coat's `now` stamps are likely to stay as they are: the first `first` came out as the last time, when there
 * were `was`. A line being drawn changes only so many stamps at its end from one frame to the next, so all but as many as
 * changed lately are settled at once: settled only when seen twice the same, each was painted three or four times over (as
 * part of the changing end, frame after frame, then for good), most of a wide brush's frame. One that changed after all:
 * back to the buffers of the step before it (coat_steps_back). The stamps are painted in the same order on the same paint
 * either way, so the pixels are the same. */
static size_t coat_settle_to(Coat &coat, size_t first, size_t was, size_t now)
{
  if (first == 0) {
    /* Another line, or its first time. */
    std::fill(std::begin(coat.changing), std::end(coat.changing), size_t(0));
    coat.steps.clear();
    return 0;
  }
  std::copy_backward(std::begin(coat.changing), std::end(coat.changing) - 1, std::end(coat.changing));
  coat.changing[0] = was - first;
  const size_t end = *std::max_element(std::begin(coat.changing), std::end(coat.changing));
  return std::max(first, now - std::min(now, end));
}

/* A new step from the settled buffers as they are, the last three kept; the oldest's buffers given back to use again. */
static std::vector<std::unique_ptr<Buffer>> coat_step_begin(Coat &coat)
{
  std::vector<std::unique_ptr<Buffer>> spare;
  constexpr size_t STEPS = 3;
  if (coat.steps.size() >= STEPS) {
    for (auto &tile : coat.steps.front().tiles) {
      if (tile.second) {
        spare.push_back(std::move(tile.second));
      }
    }
    coat.steps.erase(coat.steps.begin());
  }
  coat.steps.push_back({coat.settled_count, coat.last_field, {}});
  return spare;
}

/* Paints a coat's stamps into its settled buffers, as far as they are likely to stay (coat_settle_to). */
static void coat_settle(Coat &coat, const Painter &pt, size_t first, size_t was)
{
  coat_steps_back(coat, first);
  const size_t to = coat_settle_to(coat, first, was, coat.painted.size()), from = coat.settled_count;
  if (to <= from) {
    return;
  }
  OANIM_PROFILE("raster_traced_settle");
  std::vector<int64_t> touched;
  for (size_t i = from; i < to; i++) {
    const Rect &r = coat.rects[i];
    for (int ty = tile_of(int64_t(std::floor(r.y0))); ty <= tile_of(int64_t(std::ceil(r.y1))); ty++) {
      for (int tx = tile_of(int64_t(std::floor(r.x0))); tx <= tile_of(int64_t(std::ceil(r.x1))); tx++) {
        touched.push_back(raster_tile_key(tx, ty));
      }
    }
  }
  std::sort(touched.begin(), touched.end());
  touched.erase(std::unique(touched.begin(), touched.end()), touched.end());
  /* The tiles as they were kept, the oldest step's buffers used again for them. */
  std::vector<std::unique_ptr<Buffer>> spare = coat_step_begin(coat);
  std::vector<std::pair<int64_t, std::unique_ptr<Buffer>>> &step_tiles = coat.steps.back().tiles;
  struct Work {
    const Buffer *old = nullptr;
    Buffer *now = nullptr;
  };
  std::vector<Work> work;
  for (const int64_t key : touched) {
    std::unique_ptr<Buffer> &b = coat.settled[key];
    std::unique_ptr<Buffer> next;
    if (!spare.empty()) {
      next = std::move(spare.back());
      spare.pop_back();
    }
    else {
      next = std::make_unique<Buffer>();
      next->clear();
    }
    work.push_back({b.get(), next.get()});
    step_tiles.push_back({key, std::move(b)});
    b = std::move(next);
  }
  parallel_for_each(touched.size() * BANDS, [&](size_t t) {
    const size_t k = t / BANDS;
    const int b0 = int(t % BANDS) * BAND;
    const int64_t tx0 = int64_t(raster_tile_x(touched[k])) * T, ty0 = int64_t(raster_tile_y(touched[k])) * T;
    buffer_rows_copy(work[k].old, *work[k].now, b0, b0 + BAND);
    const float fx0 = float(tx0), fy0 = float(ty0 + b0), fx1 = float(tx0 + T), fy1 = float(ty0 + b0 + BAND);
    for (size_t i = from; i < to; i++) {
      const Rect &r = coat.rects[i];
      if (r.x1 < fx0 || r.x0 > fx1 || r.y1 < fy0 || r.y0 > fy1) {
        continue;
      }
      paint_stamp(pt, coat.painted[i], tx0, ty0, 0, b0, T, b0 + BAND, *work[k].now);
    }
  });
  g_settled_stamps += to - std::min(from, to);
  coat.settled_count = to;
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
    changed.add(coat.rects[i]);
  }
  coat.rects.resize(stamps.size());
  for (size_t i = first; i < stamps.size(); i++) {
    coat.rects[i] = stamp_rect(stamps[i]);
    changed.add(coat.rects[i]);
  }
  const size_t was = coat.painted.size();
  coat.painted = std::move(stamps);
  coat_settle(coat, pt, first, was);
}

/* --- Mixing with what is under the stroke -------------------------------------------------------------------------- */

/* How a mixing coat mixes (mix_stamp): Smudge, Blend (`blend`) or Carry (`carry`), Smooth Blur (`smooth`), Stretch
 * (Pull) (`pull`, 0-1, smudge_keep), and the colours' cone space and Pigment Light (brush_mix). */
struct MixWay {
  bool blend = false, carry = false, smooth = false, cone = false;
  float pull = 0.0f, light = 0.0f;
};

/* What a stamp sees under it: the layer as it was before the stroke, through the stroke's own paint so far (the
 * settled buffers, or the working ones over them), whatever the line's opacity: the reference's lines at Opacity 50%
 * are its lines at 100% faded by half, colours carried as far. */
struct Under {
  const Coat &coat;
  const RasterImage &before;
  const MixWay &way;
  /* The layer's tiles in cone space (Coat::pigment). */
  PigmentTiles &pigment;
  bool working = false;
  /* The tile read last, its first pixel. */
  int64_t tile_x = 0, tile_y = 0;
  bool have = false;
  const Buffer *buf = nullptr;
  const float *layer = nullptr;

  void tile_at(int64_t x, int64_t y)
  {
    const int tx = tile_of(x), ty = tile_of(y);
    const int64_t k = raster_tile_key(tx, ty);
    have = true;
    tile_x = int64_t(tx) * T;
    tile_y = int64_t(ty) * T;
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
    layer = t != before.tiles.end() && t->second ? pigment.tile(k, *t->second, way.cone, way.light) : nullptr;
  }

  /* Premultiplied RGBA, its colour in cone space for a coat that mixes there (Buffer::rgb): with p the stroke's alpha there, q how much of the layer it took the place of (p or more) and a
   * the layer's, p + (1 - q) a, and its colour p x stroke + (1 - q) x a x layer. */
  void at(int64_t x, int64_t y, float out[4])
  {
    if (!have || x < tile_x || y < tile_y || x >= tile_x + T || y >= tile_y + T) {
      tile_at(x, y);
    }
    constexpr float NONE[4] = {0.0f, 0.0f, 0.0f, 0.0f};
    const size_t i = size_t(y - tile_y) * T + size_t(x - tile_x);
    const float *under = layer ? layer + i * 4 : NONE;
    if (!buf) {
      std::copy(under, under + 4, out);
      return;
    }
    const float p = float(buf->a[i]) / float(FULL);
    /* How much of the layer the stroke has taken the place of (Buffer::k), at least what it laid. */
    const float q = std::max(p, float(buf->k[i]) / float(FULL));
    out[3] = p + (1.0f - q) * under[3];
    const float *rgb = &buf->rgb[i * 3];
    for (int c = 0; c < 3; c++) {
      out[c] = p * rgb[c] + (1.0f - q) * under[c];
    }
  }
};

static void under_at(Under &under, int64_t x, int64_t y, float out[4])
{
  under.at(x, y, out);
}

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

/* How many stamps' worth of what it took up a Smudge carries at Stretch (Pull) 100%. */
static constexpr float SMUDGE_PULL_HELD = 20.0f;

/* Stretch (Pull) for Smudge: how much of what the stamp before carried this one keeps. The brush holds
 * SMUDGE_PULL_HELD x pull stamps' worth of paint and each stamp takes up one more, so it keeps
 * held / (held + 1) of what it carried, whatever the spacing or the stamp's size, and even at 100% goes on taking up a
 * little of what is under it. Fitted to the reference's Smudge rows: Pull 0.15, 0.4, 0.7 and 1 kept 0.75, 0.89, 0.93
 * and 0.95 of the carried colour a stamp, the same at a spacing of 0.1 and 0.3 of a 30 pixel line and on a 40 pixel
 * library brush at 0.05 (within half a level of 255 of every stamp's recorded colour); 0 keeps none. */
static float smudge_keep(float pull)
{
  pull = std::clamp(pull, 0.0f, 1.0f);
  const float held = SMUDGE_PULL_HELD * pull;
  return held / (held + 1.0f);
}

/* The least alpha of paint a brush carries that is any: half a 65535th. Read off the reference's lone Blend stamps over
 * clear paper past a red band, whose carried paint thins to a fifth a stamp: seven of them lay the band's red
 * unchanged, the eighth the brush's own colour. */
static constexpr float CARRIED_LEAST = 0.5f / 65535.0f;

/* The paint a brush carries on (`out`) from what it carried (`was`) and what it took up (`now`), keeping `keep` of what
 * it carried; premultiplied RGBA. How much paint there is and its colour go each their own way: the alphas are blended,
 * and the colours too, by the same share however much paint either is, so clear paper thins what is carried without
 * changing its colour, and a brush thinned over it takes a new colour up no faster. Read off the reference's lone
 * stamps, Smudge and Carry alike, across clear, half clear and solid bands: every stamp's colour within 1 of 255 (each
 * by how much paint it is, ours went from red to half clear blue in half as many stamps, up to 40 of 255 off). */
static void carry_on(const float was[4], const float now[4], float keep, float out[4])
{
  const float a = was[3] * keep + now[3] * (1.0f - keep);
  const bool had = was[3] >= CARRIED_LEAST, took = now[3] >= CARRIED_LEAST;
  const float share = !took ? 0.0f : had ? 1.0f - keep : 1.0f;
  for (int c = 0; c < 3; c++) {
    const float before = had ? was[c] / was[3] : 0.0f, after = took ? now[c] / now[3] : 0.0f;
    out[c] = (before + (after - before) * share) * a;
  }
  out[3] = a;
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
 * How much of its own colour goes in by its own paint's share, read off the reference's lone stamps at Paint Amount 20,
 * 50, 85 and 100%: Smudge the share squared, the rest going to what it carries by how much paint that is; Blend the
 * share itself, the rest going to the colour it carries however little paint that is (over paint at half alpha as over
 * opaque); Carry the share to the power 2.5 (0.176 at 50%, 0.667 at 85%), the rest as Smudge's, and always all of its
 * cap, whatever its density. `own_turned`: `own` in cone space where it is, worked out before. */
static void mix_paint(const MixWay &way, const float own[3], float paint, float density, const float carried[4],
                      float out[4], StampMix *r_mix = nullptr, const float *own_turned = nullptr)
{
  paint = std::clamp(paint, 0.0f, 1.0f);
  const float a_carried = std::clamp(carried[3], 0.0f, 1.0f);
  const float w_own = way.blend ? paint : way.carry ? paint * paint * std::sqrt(paint) : paint * paint;
  const float w_carried = (1.0f - w_own) * (way.blend ? (a_carried >= CARRIED_LEAST ? 1.0f : 0.0f) : a_carried);
  float mine[3] = {own[0], own[1], own[2]};
  if (own_turned) {
    std::copy(own_turned, own_turned + 3, mine);
  }
  else if (way.cone) {
    brush_pigment_in(way.light, own, mine);
  }
  const float share = w_own + w_carried > 0.0f && a_carried > 0.0f ? w_carried / (w_own + w_carried) : 0.0f;
  for (int c = 0; c < 3; c++) {
    out[c] = share > 0.0f ? mine[c] + (carried[c] / carried[3] - mine[c]) * share : mine[c];
  }
  out[3] = way.carry ? 1.0f : std::clamp(density + (1.0f - density) * a_carried, 0.0f, 1.0f);
  if (r_mix && way.carry) {
    r_mix->own = 1.0f - share;
    std::copy(mine, mine + 3, r_mix->mine);
    r_mix->cone = way.cone;
    r_mix->light = way.light;
  }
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
        /* (llround, a call: a float this many times over and a half more is exact in a double.) */
        const double whole = double(from[base + size_t(i) * step * 4 + size_t(c)]) * BOX_ONE;
        q[size_t(i) * 4 + size_t(c)] = int64_t(whole < 0.0 ? whole - 0.5 : whole + 0.5);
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
      if (l >= 0 && r < len && l < r) {
        /* Most windows: all of it inside. */
        const int64_t *ql = &q[size_t(l) * 4], *qr = &q[size_t(r) * 4], *sl = &sum[size_t(l + 1) * 4], *sr = &sum[size_t(r) * 4];
        float *out = &to[base + size_t(i) * step * 4];
        for (int c = 0; c < 4; c++) {
          out[c] = float((double(sr[c] - sl[c]) + lo_in * double(ql[c]) + hi_in * double(qr[c])) * scale);
        }
        continue;
      }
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
 * side. It lays what the stamps before it took up (`carry_in`, premultiplied RGBA; the line's first stamp what is under
 * itself) mixed with its own paint (mix_paint), one colour and share of its cap, `r_field` left empty, and hands on
 * that blended with what it took up by Stretch (Pull) (`carry_out`, smudge_keep). So a colour comes out a stamp after
 * it was taken up: the reference's lone stamps over a band's edge lay the colour before the edge once more whatever
 * the Stretch, 10/11 of what it carried kept a stamp at 50%. Carry does the same.
 *
 * Blend blurs what is under the stamp by its radius `s.blur` (pixels; under half of one, no blur): evenly, a box filter
 * of the whole pixels within it each way, or with Smooth Blur a Gaussian falling to 1/255 at the radius (blur_sigma) as
 * three box filters one after another (gauss_passes). Each pixel lays its blur blended with what the last stamp laid at
 * the same place in the brush (`prev`'s `blurred`, moved along by whole pixels) by Stretch (Pull), a share a stamp
 * whatever the spacing (0.7 kept at 70%, at 3, 25 and 150% apart), mixed with its own paint: a MixField over the
 * stamp's pixels (stamp_pixels) in
 * `r_field`, and in StampMix what it laid at the pixel holding its middle. With `blocks`, a blur wider than
 * BLUR_EXACT_MOST is worked out on blocks of pixels (blur_block, BlurBlocks). */
static StampMix mix_stamp(const StampShape &shape, const TracedStamp &s, Under &under, const MixWay &way,
                          const float *carry_in, const MixField *prev, float carry_out[4],
                          std::shared_ptr<MixField> &r_field, BlurBlocks *blocks = nullptr,
                          const double *place_pick = nullptr)
{
  r_field.reset();
  const float own[3] = {s.r, s.g, s.b};
  int64_t x0, y0;
  int w, h;
  stamp_pixels(s, x0, y0, w, h);
  StampMix mix;
  if (!way.blend) {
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
      for (const auto &[x, y, cov, laid] : shape.px) {
        if (x % stride != 0 || y % stride != 0 || !(cov > 0.0f)) {
          continue;
        }
        /* PICK_THROUGH_PAPER: a place the stamp's paper holds it back from counts only as far as the stamp lays there. */
        const float bare = cov * s.amount;
        const double wt = bare > 0.0f ? std::clamp(double(laid) / double(bare), 0.0, 1.0) : 1.0;
        float px[4];
        under.at(x0 + x, y0 + y, px);
        for (int c = 0; c < 4; c++) {
          sum[c] += double(px[c]) * wt;
        }
        weight += wt;
      }
    }
    float picked[4] = {0.0f, 0.0f, 0.0f, 0.0f};
    if (weight > 0.0) {
      for (int c = 0; c < 4; c++) {
        picked[c] = float(sum[c] / weight);
      }
    }
    const float held = smudge_keep(way.pull);
    float lays[4];
    for (int c = 0; c < 4; c++) {
      lays[c] = carry_in ? carry_in[c] : picked[c];
    }
    carry_on(lays, picked, held, carry_out);
    float out[4];
    mix_paint(way, own, s.paint, s.density, lays, out, &mix);
    mix.r = out[0];
    mix.g = out[1];
    mix.b = out[2];
    mix.alpha = out[3];
    return mix;
  }
  /* Blend: what is under the stamp and the blur's reach round it, blurred. */
  const float radius = s.blur >= 0.5f ? s.blur : 0.0f;
  const int f = blocks && radius > 0.0f ? blur_block(radius) : 1;
  int margin = 0, bw = w, bh = h;
  std::vector<float> under_px;
  if (f == 1) {
    const float sigma = blur_sigma(radius);
    margin = !(radius > 0.0f) ? 0 :
             way.smooth       ? gauss_reach(box_half_width(sigma * sigma / 3.0f)) :
                                int(radius);
    bw = w + 2 * margin;
    bh = h + 2 * margin;
    under_px.resize(size_t(bw) * size_t(bh) * 4);
    std::vector<float> tmp(under_px.size());
    for (int y = 0; y < bh; y++) {
      for (int x = 0; x < bw; x++) {
        float *px = &under_px[(size_t(y) * size_t(bw) + size_t(x)) * 4];
        under.at(x0 - margin + x, y0 - margin + y, px);
      }
    }
    if (radius > 0.0f) {
      if (way.smooth) {
        gauss_passes(under_px, tmp, bw, bh, sigma);
      }
      else {
        /* The whole pixels within the radius (the reference's 13, 25 and 37 wide at 6, 12 and 18 pixels). */
        const float half = std::floor(radius) + 0.5f;
        box_pass(under_px, tmp, bw, bh, 1, size_t(bw) * 4, half);
        box_pass(tmp, under_px, bh, bw, size_t(bw), 4, half);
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
  /* Where the brush's middle is, by whole pixels. */
  field->cx = int64_t(std::floor(s.x));
  field->cy = int64_t(std::floor(s.y));
  /* Its own colour as mix_paint mixes it, the same at every pixel. */
  float mine[3] = {own[0], own[1], own[2]};
  if (way.cone) {
    brush_pigment_in(way.light, own, mine);
  }
  const float keep = prev ? std::clamp(way.pull, 0.0f, 1.0f) : 0.0f;
  const int64_t sx = prev ? x0 - prev->x0 - (field->cx - prev->cx) : 0, sy = prev ? y0 - prev->y0 - (field->cy - prev->cy) : 0;
  for (int y = 0; y < h; y++) {
    for (int x = 0; x < w; x++) {
      const size_t i = size_t(y) * size_t(w) + size_t(x);
      const float *blurred = &under_px[(size_t(y + margin) * size_t(bw) + size_t(x + margin)) * 4];
      float *carried = &field->blurred[i * 4];
      const int64_t px = x + sx, py = y + sy;
      const bool kept = keep > 0.0f && px >= 0 && py >= 0 && px < prev->w && py < prev->h;
      const float *before = kept ? &prev->blurred[(size_t(py) * size_t(prev->w) + size_t(px)) * 4] : blurred;
      /* Blend's carried colour goes by how much paint each is, unlike Smudge's (carry_on). */
      for (int c = 0; c < 4; c++) {
        carried[c] = before[c] * keep + blurred[c] * (1.0f - keep);
      }
      mix_paint(way, own, s.paint, s.density, carried, &field->paint[i * 4], nullptr, mine);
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
                               const RasterImage &before, Rect &changed)
{
  size_t first = 0;
  while (first < coat.painted.size() && first < stamps.size() && stamps_equal(coat.painted[first], stamps[first])) {
    first++;
  }
  /* By the place's number: worked out from the place's middle, float rounding split a place's particles apart. */
  const auto same_place = [&](size_t a, size_t b) {
    return stamps[a].pick_place != 0 && stamps[a].pick_place == stamps[b].pick_place;
  };
  /* A spray's place is mixed whole: from its first particle. */
  while (!way.blend && first > 0 && first < stamps.size() && same_place(first, first - 1)) {
    first--;
  }
  for (size_t i = first; i < coat.painted.size(); i++) {
    changed.add(stamp_rect(coat.painted[i]));
  }
  for (size_t i = first; i < stamps.size(); i++) {
    changed.add(stamp_rect(stamps[i]));
  }
  /* As far as the stamps are likely to stay (coat_settle_to), a spray's places whole. */
  coat_steps_back(coat, first);
  size_t to = coat_settle_to(coat, first, coat.painted.size(), stamps.size());
  while (!way.blend && to > first && to < stamps.size() && same_place(to, to - 1)) {
    to--;
  }
  /* The shapes of the stamps to come, made some at a time side by side (StampShape). */
  std::vector<StampShape> shapes;
  size_t shapes_from = 0;
  const auto shape_of = [&](size_t i, size_t now) -> const StampShape & {
    if (i < shapes_from || i >= shapes_from + shapes.size()) {
      /* From the stamp being laid on (a spray's place reads its particles ahead). */
      constexpr double PIXELS = 1e6;
      constexpr size_t MOST = 256;
      size_t end = now;
      for (double px = 0.0; end < stamps.size() && (end <= i || (px < PIXELS && end - now < MOST)); end++) {
        px += 4.0 * double(stamps[end].rx) * double(stamps[end].ry);
      }
      shapes_from = now;
      shapes.resize(end - now);
      parallel_for(shapes.size(), 4, [&](size_t begin, size_t stop) {
        for (size_t k = begin; k < stop; k++) {
          stamp_shape(pt, stamps[shapes_from + k], shapes[k]);
        }
      });
    }
    return shapes[i - shapes_from];
  };
  coat.carry.resize(stamps.size());
  coat.mixes.resize(stamps.size());
  std::shared_ptr<const MixField> prev = coat.last_field;
  /* What is under the coat in blocks for Blend's wide blurs, as each stamp leaves it (BlurBlocks). */
  BlurBlocks blocks;
  const auto buffer = [&](int64_t key, bool working) -> Buffer & {
    if (!working) {
      std::unique_ptr<Buffer> &b = coat.settled[key];
      std::vector<std::pair<int64_t, std::unique_ptr<Buffer>>> &kept = coat.steps.back().tiles;
      if (std::none_of(kept.begin(), kept.end(), [&](const auto &tile) { return tile.first == key; })) {
        kept.push_back({key, b ? std::make_unique<Buffer>(*b) : nullptr});
      }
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
  /* What the stamp before the place's first carried, which all its particles lay. */
  std::array<float, 4> place_carry{};
  bool place_carried = false;
  const auto run = [&](size_t i, bool working) {
    const TracedStamp &s = stamps[i];
    Under under{coat, before, way, coat.pigment, working};
    const bool by_place = !way.blend && s.pick_place != 0;
    if (by_place && (i == 0 || !same_place(i, i - 1))) {
      place_carried = i > 0;
      place_carry = i > 0 ? coat.carry[i - 1] : place_carry;
      /* A spray's place: what is under all its particles, before any is laid (PICK_BY_PLACE). */
      std::fill(place_pick, place_pick + 5, 0.0);
      for (size_t j = i; j < stamps.size() && same_place(i, j); j++) {
        const TracedStamp &q = stamps[j];
        int64_t qx0, qy0;
        int qw, qh;
        stamp_pixels(q, qx0, qy0, qw, qh);
        const int stride = std::max(1, (std::max(qw, qh) + PICK_SIDE - 1) / PICK_SIDE);
        for (const auto &[x, y, cov, laid] : shape_of(j, i).px) {
          if (x % stride != 0 || y % stride != 0 || !(cov > 0.0f)) {
            continue;
          }
          float px[4];
          under.at(qx0 + x, qy0 + y, px);
          for (int c = 0; c < 4; c++) {
            place_pick[c] += double(px[c]);
          }
          place_pick[4] += 1.0;
        }
      }
    }
    std::shared_ptr<MixField> field;
    const float *carried = by_place ? (place_carried ? place_carry.data() : nullptr) :
                                      i > 0 ? coat.carry[i - 1].data() : nullptr;
    const StampShape &shape = shape_of(i, i);
    StampMix mix = mix_stamp(shape, s, under, way, carried, prev.get(), coat.carry[i].data(), field, &blocks,
                             by_place ? place_pick : nullptr);
    mix.field = field.get();
    mix.under = way.carry ? nullptr : &under;
    float shown[3] = {mix.r, mix.g, mix.b};
    if (way.cone) {
      brush_pigment_out(way.light, shown, shown);
    }
    coat.mixes[i] = {shown[0], shown[1], shown[2], mix.alpha};
    blocks.drop(stamp_rect(s));
    /* A run of pixels on one row of one tile at a time (each pixel only once, so in any order). */
    constexpr float NO_COLOR[3] = {1.0f, 1.0f, 1.0f};
    Buffer *buf = nullptr;
    int64_t tile_x0 = 0, tile_y0 = 0;
    for (size_t k = 0; k < shape.px.size(); k++) {
      const StampShape::Px &p = shape.px[k];
      if (p.a <= 0.0f) {
        continue;
      }
      const int64_t x = shape.x0 + p.x, y = shape.y0 + p.y;
      if (!buf || x < tile_x0 || y < tile_y0 || x >= tile_x0 + T || y >= tile_y0 + T) {
        const int tx = tile_of(x), ty = tile_of(y);
        tile_x0 = int64_t(tx) * T;
        tile_y0 = int64_t(ty) * T;
        buf = &buffer(raster_tile_key(tx, ty), working);
      }
      paint_mixed(pt, s, mix, x, y, p.a, shape.rgb.empty() ? NO_COLOR : shape.rgb[k].data(), *buf,
                  size_t(y - tile_y0) * T + size_t(x - tile_x0));
    }
    prev = std::move(field);
  };
  if (to > coat.settled_count) {
    OANIM_PROFILE("raster_traced_settle");
    coat_step_begin(coat);
    for (size_t i = coat.settled_count; i < to; i++) {
      run(i, false);
    }
    coat.last_field = prev;
    g_settled_stamps += to - coat.settled_count;
    coat.settled_count = to;
  }
  coat.working.clear();
  blocks = BlurBlocks();
  {
    OANIM_PROFILE("raster_traced_mix");
    for (size_t i = to; i < stamps.size(); i++) {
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
  buffer_rows_copy(from, buf, y0, y1);
  if (working) {
    return;
  }
  const float fx0 = float(tx0 + x0), fy0 = float(ty0 + y0), fx1 = float(tx0 + x1), fy1 = float(ty0 + y1);
  for (size_t i = coat.settled_count; i < coat.painted.size() && !coat.mixing; i++) {
    const Rect &r = coat.rects[i];
    if (r.x1 < fx0 || r.x0 > fx1 || r.y1 < fy0 || r.y0 > fy1) {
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
 *    pixel is from where there is no paint (water_edge_tile);
 *  - Soft Pool: the paint pools where it is stronger than what is around it (water_edge_smooth_tile), darker and more
 *    saturated there.
 * traced_paint reads `on` (whether it shows) and `reach` + `blur` (how many pixels round a pixel water_edge_tile reads
 * the stroke's alpha: every change is widened by that much, and the neighbouring tiles' coats are built that far
 * out). */
struct WaterEdge {
  bool on = false;
  int reach = 0, blur = 0;
  bool smooth = false;
  /* Rim Width (pixels). */
  float width = 0.0f;
  /* Crisp Rim: the paint the rim adds at its strongest (WATER_GATHER_MOST of Rim Opacity), Rim Darkness (0-1), and Rim
   * Blur's sigma (pixels, 0 for none). */
  float gather = 0.0f, darkness = 0.0f, blur_sigma = 0.0f;
  /* Soft Pool: Pool Strength and Pool Vividness (0-1). */
  float strength = 0.0f, vividness = 0.0f;
};

/* A pixel with less paint than this (under one 8-bit level) is outside the stroke: the rim follows where the paint ends,
 * round every speck and hole of it, however faint the paint is there. */
static constexpr float WATER_OUTSIDE = 0.5f / 255.0f;
/* Rim Opacity's most: at 100% the rim adds this much coverage where it is strongest, so at 11% it is solid at the edge,
 * and more makes it solid further in (measured from the reference's lines at 10, 30, 60 and 100%). */
static constexpr float WATER_GATHER_MOST = 9.0f;
/* The share of it on the pixels right beside the outside: a softer outer row (measured alike). */
static constexpr float WATER_OUTER_ROW = 1.0f / 3.0f;
/* Rim Darkness's most: the brightness (HSV's value) the rim's paint loses at 100%, whatever its colour. */
static constexpr float WATER_DARKEN_MOST = 200.0f / 255.0f;
/* Pool Strength's most: at 100% the paint a pixel holds over the mean round it counts this much more, times 1 + its
 * brightness (measured from the reference's lines in nine colours). */
static constexpr float WATER_POOL_MOST = 1.245f;

/* The water edge for brush `b` (its water_edge* settings), `r0` the line's radius in the painted picture's pixels: Rim
 * Width and Rim Blur a share of it, or pixels with Rim Unit Pixels, at most BRUSH_WATER_EDGE_PX_MOST. traced_paint
 * calls it only when the brush has a water edge (water_edge) and it shows now (When Lifted). */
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
    /* The mean within Rim Width each way, whole pixels. */
    e.reach = int(std::floor(e.width));
    e.on = e.reach >= 1 && e.strength > 0.0f;
    return e;
  }
  e.gather = WATER_GATHER_MOST * std::clamp(b.water_edge_opacity, 0.0f, 1.0f);
  e.darkness = std::clamp(b.water_edge_darkness, 0.0f, 1.0f);
  /* A rim pixel looks for the outside as far as Rim Width and a pixel more (water_edge_tile). */
  e.reach = int(std::ceil(e.width)) + 1;
  const float blur_px = std::isfinite(blur) ? std::clamp(blur, 0.0f, most) : 0.0f;
  if (blur_px > 0.0f) {
    e.blur_sigma = blur_sigma(blur_px);
    e.blur = gauss_reach(box_half_width(e.blur_sigma * e.blur_sigma / 3.0f));
  }
  e.on = e.width > 0.0f && e.gather > 0.0f;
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

/* The Soft Pool style's water_edge_tile (the same inputs and output): in each pixel's first float how much more paint it
 * holds than the mean of the square of Rim Width pixels each way round it (0 where it holds less). A line's middle and
 * the paper past it pool nothing; the paint just inside an edge, soft or hard, does. The mean is summed in whole
 * numbers, so it is the same whatever region it is worked out over. */
template<typename Alpha>
static void water_edge_smooth_tile(const WaterEdge &edge, int64_t x0, int64_t y0, int w, int h, Alpha &&alpha,
                                   std::vector<float> &out)
{
  out.assign(size_t(w) * size_t(h) * 4, 0.0f);
  const int n = edge.reach;
  const int rw = w + 2 * n, rh = h + 2 * n;
  constexpr float ONE = 65535.0f;
  /* Sums of all above and left, a row and column of zeros first. */
  std::vector<int64_t> sums(size_t(rw + 1) * size_t(rh + 1), 0);
  std::vector<float> own(size_t(w) * size_t(h));
  for (int y = 0; y < rh; y++) {
    int64_t row = 0;
    for (int x = 0; x < rw; x++) {
      const float a = alpha(x0 - n + x, y0 - n + y, nullptr);
      row += int64_t(std::lround(a * ONE));
      sums[size_t(y + 1) * size_t(rw + 1) + size_t(x + 1)] = sums[size_t(y) * size_t(rw + 1) + size_t(x + 1)] + row;
      if (x >= n && y >= n && x < n + w && y < n + h) {
        own[size_t(y - n) * size_t(w) + size_t(x - n)] = a;
      }
    }
  }
  const int side = 2 * n + 1;
  const double places = double(side) * double(side) * double(ONE);
  for (int y = 0; y < h; y++) {
    for (int x = 0; x < w; x++) {
      const auto sum = [&](int sx, int sy) { return sums[size_t(sy) * size_t(rw + 1) + size_t(sx)]; };
      const int64_t all = sum(x + side, y + side) - sum(x, y + side) - sum(x + side, y) + sum(x, y);
      const float a = own[size_t(y) * size_t(w) + size_t(x)];
      out[(size_t(y) * size_t(w) + size_t(x)) * 4] = std::max(a - float(double(all) / places) - 1.0f / ONE, 0.0f);
    }
  }
}

/* The water edge over pixels [x0, x0 + w) x [y0, y0 + h) of the canvas into `out`, 4 floats a pixel, rows from y0,
 * for water_edge_apply. `alpha(x, y, r_rgb)` gives the stroke's alpha (0-1) at any canvas pixel, and its colour
 * (straight RGB) through `r_rgb` when that isn't null, reading the neighbouring tiles too. Every step reads only the
 * pixels within edge.reach + edge.blur and is worked out in whole numbers or in the same order whatever the region
 * (distance_transform, box_pass), so the result doesn't change with how the stroke is split into tiles and bands.
 *
 * Crisp Rim: each pixel's distance d (pixel middles) to the nearest pixel outside the stroke (WATER_OUTSIDE) gives the
 * paint the rim adds there, falling evenly from the edge to nothing a pixel past Rim Width: `gather` x (Rim Width + 1 -
 * d) / Rim Width, of it WATER_OUTER_ROW beside the outside. It may pass 1: how far it does decides the rim's share of
 * the colour (water_edge_apply). Rim Blur blurs it, held to 1, with its colour (a Gaussian falling to 1/255 at Rim Blur,
 * gauss_passes), so it softens and spreads past the line. The 4 floats: the rim's paint times its colour, and its
 * paint. */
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
  std::vector<char> outside(size_t(rw) * size_t(rh));
  std::vector<float> paint(size_t(iw) * size_t(ih) * 4, 0.0f);
  bool any_in = false, any_out = false;
  for (int y = 0; y < rh; y++) {
    for (int x = 0; x < rw; x++) {
      const int ix = x - edge.reach, iy = y - edge.reach;
      const bool inner = ix >= 0 && iy >= 0 && ix < iw && iy < ih;
      const float *rgb = nullptr;
      const float v = alpha(x0 - m + x, y0 - m + y, inner ? &rgb : nullptr);
      const bool out_here = v < WATER_OUTSIDE;
      outside[size_t(y) * size_t(rw) + size_t(x)] = out_here ? 1 : 0;
      any_out = any_out || out_here;
      any_in = any_in || (inner && !out_here);
      if (inner && rgb) {
        float *p = &paint[(size_t(iy) * size_t(iw) + size_t(ix)) * 4];
        p[0] = rgb[0];
        p[1] = rgb[1];
        p[2] = rgb[2];
      }
    }
  }
  if (!any_in || !any_out) {
    return;
  }
  std::vector<int64_t> dt;
  distance_transform(outside, rw, rh, dt);
  const float width = std::max(edge.width, 1e-6f);
  for (int y = 0; y < ih; y++) {
    for (int x = 0; x < iw; x++) {
      const size_t r = size_t(y + edge.reach) * size_t(rw) + size_t(x + edge.reach);
      float *p = &paint[(size_t(y) * size_t(iw) + size_t(x)) * 4];
      /* The distance only as far as the rim reaches: past it the pixels it is found over may end before the nearest
       * outside one, and all of it is past the rim anyway. */
      float rim = 0.0f;
      if (!outside[r] && float(dt[r]) < (edge.width + 1.0f) * (edge.width + 1.0f)) {
        rim = edge.gather * std::min((edge.width + 1.0f - std::sqrt(float(dt[r]))) / width, 1.0f);
        rim *= dt[r] <= 1 ? WATER_OUTER_ROW : 1.0f;
        rim = edge.blur_sigma > 0.0f ? std::min(rim, 1.0f) : rim;
      }
      p[0] *= rim;
      p[1] *= rim;
      p[2] *= rim;
      p[3] = rim;
    }
  }
  if (edge.blur_sigma > 0.0f) {
    std::vector<float> tmp;
    gauss_passes(paint, tmp, iw, ih, edge.blur_sigma);
  }
  for (int y = 0; y < h; y++) {
    std::memcpy(&out[size_t(y) * size_t(w) * 4], &paint[(size_t(y + bm) * size_t(iw) + size_t(bm)) * 4],
                sizeof(float) * 4 * size_t(w));
  }
}

/* The colour of a Crisp Rim's paint (`e` from water_edge_tile) into `r_rgb`: its own, its brightness (HSV's value) less
 * WATER_DARKEN_MOST x Rim Darkness, its hue and saturation kept. */
static void water_edge_rim_color(const WaterEdge &edge, const float *e, float r_rgb[3])
{
  float most = 0.0f;
  for (int k = 0; k < 3; k++) {
    r_rgb[k] = e[3] > 0.0f ? std::clamp(e[k] / e[3], 0.0f, 1.0f) : 0.0f;
    most = std::max(most, r_rgb[k]);
  }
  const float keep = most > 0.0f ? std::max(most - WATER_DARKEN_MOST * edge.darkness, 0.0f) / most : 0.0f;
  for (int k = 0; k < 3; k++) {
    r_rgb[k] *= keep;
  }
}

/* A mixing stroke's Crisp Rim at a pixel (`e` from water_edge_tile): its colour, and how much it covers, into `rim`. It
 * goes under what the stroke left on the layer (raster_stamps_paint): the reference's rim fills in only what is still
 * see-through there, so a blender dragged over a solid painting leaves no rim on it. */
static void water_edge_rim(const WaterEdge &edge, const float *e, float rim[4])
{
  water_edge_rim_color(edge, e, rim);
  rim[3] = std::clamp(e[3], 0.0f, 1.0f);
}

/* A pixel's water edge `e` (its 4 floats from water_edge_tile) laid on the stroke's alpha `a` there (0-1, changed in
 * place) and its colour `rgb` (straight RGB 0-1; changed into `edged`, with `rgb` pointed at it). Called from
 * traced_paint's per-pixel `emit` after stroke_at, before the stroke is laid down by its blend mode. Where the edge
 * gives nothing, the pixel is left exactly as it was.
 *
 * Crisp Rim: the rim's paint p is added to the stroke's alpha, and its colour (water_edge_rim_color) takes p / (p + a)
 * of the pixel's, so past a solid pixel it still darkens.
 *
 * Soft Pool: a pixel with x more paint than what is round it (water_edge_smooth_tile) gains WATER_POOL_MOST x Pool
 * Strength x x x (1 + its brightness), the colour spread over the more paint and so darker, and more saturated: its
 * largest channel gains twice its smallest, and its spread up to four times that, for as much of x. Pool Vividness adds
 * brightness by the colour's own spread instead. */
static void water_edge_apply(const WaterEdge &edge, const float *e, float &a, const float *&rgb, float edged[3])
{
  float c[3];
  if (edge.smooth) {
    if (!(e[0] > 0.0f) || !(a > 0.0f)) {
      return;
    }
    for (int k = 0; k < 3; k++) {
      c[k] = std::clamp(rgb[k], 0.0f, 1.0f);
    }
    const float x = WATER_POOL_MOST * edge.strength * e[0];
    const float hi = std::max({c[0], c[1], c[2]}), lo = std::min({c[0], c[1], c[2]}), spread = hi - lo;
    const float all = a + x * (1.0f + hi);
    const float saturation = spread / std::max(hi, 1e-6f), vivid = 3.2f * spread * edge.vividness;
    const float hi_more = 2.0f * lo + vivid;
    /* The smallest channel brightens along in colours that aren't already strong. */
    const float lo_more = 2.0f * lo - lo * std::min(8.0f * saturation, 4.0f) +
                          vivid * (1.0f - saturation) * std::clamp((0.7f - saturation) * 10.0f, 0.0f, 1.0f);
    for (float &v : c) {
      const float t = spread > 1e-6f ? (v - lo) / spread : 1.0f;
      v = std::clamp((a * v + x * (lo_more + (hi_more - lo_more) * t)) / all, 0.0f, 1.0f);
    }
    a = std::min(all, 1.0f);
  }
  else {
    const float p = e[3];
    if (!(p > 0.0f)) {
      return;
    }
    a = std::clamp(a, 0.0f, 1.0f);
    float rim[3];
    water_edge_rim_color(edge, e, rim);
    for (int k = 0; k < 3; k++) {
      c[k] = (std::clamp(rgb[k], 0.0f, 1.0f) * a + rim[k] * p) / (a + p);
    }
    a = std::min(a + p, 1.0f);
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
    p.pen_left = -it->pen_left;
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

/* A brush layer's stamps on a Carry line mix as the brush does and in its colours, each from random numbers of its own:
 * in the reference a round second tip round a blot lays, where the blot doesn't reach, the brush's own colour (its sub
 * colour and colour changes in, a new one each stamp) mixed with what that tip was drawn over. A layer that gives its
 * colour too (BrushLayerAffects::Both) mixes that colour, its own: over a green stripe the reference's lightened the
 * paint below to a lighter green, not to its picture's yellow. */
static void layer_takes_mixing(BrushSettings &tip, const BrushSettings &brush)
{
  tip.raster_strength = brush.raster_strength;
  tip.raster_wetness = brush.raster_wetness;
  for (const BrushDynamic of : {BrushDynamic::PaintAmount, BrushDynamic::PaintDensity, BrushDynamic::Pickup}) {
    tip.dynamics[of] = brush.dynamics[of];
  }
  if (tip.layer_affects == int(BrushLayerAffects::Both)) {
    return;
  }
  tip.layer_color_on = brush.layer_color_on;
  tip.layer_color_strength = brush.layer_color_strength;
  tip.layer_color_r = brush.layer_color_r;
  tip.layer_color_g = brush.layer_color_g;
  tip.layer_color_b = brush.layer_color_b;
  tip.layer_color_blend = brush.layer_color_blend;
  tip.sub_color = brush.sub_color;
  tip.color_dynamics = brush.color_dynamics;
  tip.hue_drift = brush.hue_drift;
  tip.sat_drift = brush.sat_drift;
  tip.val_drift = brush.val_drift;
  tip.color_target = brush.color_target;
  tip.color_per_line = brush.color_per_line;
  for (const BrushDynamic of : {BrushDynamic::SubColor, BrushDynamic::Hue, BrushDynamic::Saturation, BrushDynamic::Value}) {
    tip.dynamics[of] = brush.dynamics[of];
  }
}

/* A brush layer's stamps laid on the line (as stamps_laid_from), and with `r_maker` what made them as it stood when
 * they began (maker_line_start): what Fade In and Draw Into Gaps make more from. */
static void layer_stamps_on(const std::vector<Piece> &pieces, const Place &first, const BrushSettings &settings,
                            const TracedLayer &layer, float half_px, Color main, Color sub, float ps,
                            uint32_t seed, std::vector<TracedStamp> &out, std::vector<StampAt> *r_at, int from = 0,
                            std::unique_ptr<Maker> *r_maker = nullptr, int boil = -1, bool mixes = false,
                            StampsResume *resume = nullptr)
{
  layer_takes_stroke_ends(*layer.own, settings, std::max(half_px, 0.01f) * ps);
  mixes = mixes && brush_wet_mode(settings) == 3 && layer.own->layer_affects != int(BrushLayerAffects::Colour);
  if (mixes) {
    layer_takes_mixing(*layer.own, settings);
  }
  const BrushSettings &tip = *layer.settings;
  Maker dm{tip};
  dm.mix = mixes;
  dm.carry = mixes;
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
  LineColors colors = line_colors_of(settings, main, sub, seed);
  if (tip.layer_color_on && (!mixes || tip.layer_affects == int(BrushLayerAffects::Both))) {
    /* Its own Layer Color, not the brush's. */
    colors.layer = Color{tip.layer_color_r, tip.layer_color_g, tip.layer_color_b, sub.a};
  }
  maker_fill(dm, *layer.images, half, colors, from_sub);
  maker_line_inputs(dm, seed, settings, half_px);
  /* The layer's own stream: the line's seed and the layer's place in the brush's list mixed (traced_mix64), so each
   * layer's numbers are its own and the same each time the line is drawn. */
  const uint32_t layer_seed = uint32_t(traced_mix64((uint64_t(seed) << 32) | uint64_t(uint32_t(layer.index + 1))) >> 32);
  if (r_maker) {
    *r_maker = std::make_unique<Maker>(dm);
    TracedStream rnd{layer_seed};
    maker_line_start(**r_maker, first, rnd);
  }
  if (resume) {
    /* As stamps_laid_from lays one from its start. */
    dm.wander_seed = layer_seed;
    dm.wander_seeded = true;
    traced_stamps_on(pieces, first, dm, ps, layer_seed, out, r_at, resume);
    return;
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
  /* How many pixels wide each cell its coats are painted in is (brush_paint_cells). */
  int cells = 1;
};

/* A stroke painted at less than the canvas's detail (brush_paint_cells): its stamps are laid as ever, then its coats
 * are painted in cells `size` pixels wide, on a grid that starts at the frame's top left corner (its pixel there
 * `left`, `top`), Anti-aliasing's pixels and a paper printed through each stamp the cells', and enlarged
 * (coats_enlarged). What is done to the whole stroke after (its paper, water edge, opacity) is at the canvas's own. */
struct CellGrid {
  int size = 1;
  int64_t left = 0, top = 0;
};

static CellGrid cell_grid(int size, float ps)
{
  return {size, int64_t(std::lround(-traced_paper_frame() / ps)), int64_t(std::lround(1.0f / ps))};
}

/* Stamps in pixels turned into stamps in cells. One under a cell's radius that isn't hard is drawn a cell round with its
 * paint cut to its share, as make_stamp does under a pixel's. */
static void stamps_in_cells(const CellGrid &grid, const BrushSettings &b, std::vector<TracedStamp> &stamps)
{
  const float k = 1.0f / float(grid.size), left = float(grid.left), top = float(grid.top);
  const bool soft = b.anti_alias > 0.0f || b.falloff != int(BrushFalloff::Constant);
  const float sub = SUB_PIXEL_RADIUS * soft_tip_reach(b, b.name != BRUSH_ROUND_TIP);
  for (TracedStamp &s : stamps) {
    s.x = (s.x - left) * k;
    s.y = (s.y - top) * k;
    s.end_x = (s.end_x - left) * k;
    s.end_y = (s.end_y - top) * k;
    s.rx *= k;
    s.ry *= k;
    s.blur *= k;
    s.along *= k;
    const float r = std::max(s.rx, s.ry);
    if (soft && s.slice_axis < 0 && r > 0.0f && r < sub) {
      s.rx *= sub / r;
      s.ry *= sub / r;
      s.amount *= r / sub;
    }
  }
}

/* Whole-number division going down, for negative pixels too. */
static int64_t div_down(int64_t a, int64_t b)
{
  const int64_t q = a / b;
  return a % b != 0 && (a < 0) != (b < 0) ? q - 1 : q;
}

/* The two cells pixel `x` lies between (`r_cell` and the next right) and how far toward the second, and the same going
 * down for `y` (`r_cell` and the next below it, one less). As the reference enlarges: a cell stands on the pixel half a
 * cell in from its left and top. */
static void cell_across(const CellGrid &grid, int64_t x, int64_t &r_cell, float &r_t)
{
  const int64_t at = x - grid.left - grid.size / 2;
  r_cell = div_down(at, grid.size);
  r_t = float(at - r_cell * grid.size) / float(grid.size);
}
static void cell_down(const CellGrid &grid, int64_t y, int64_t &r_cell, float &r_t)
{
  const int64_t at = grid.top - 1 - y - grid.size / 2, row = div_down(at, grid.size);
  r_cell = -1 - row;
  r_t = float(at - row * grid.size) / float(grid.size);
}

/* A layer as a stroke painted in cells mixes with it: each cell the mean of its pixels. */
static RasterImage layer_in_cells(const CellGrid &grid, const RasterImage &layer)
{
  OANIM_PROFILE("raster_traced_layer_cells");
  RasterImage out;
  out.pixel_size = layer.pixel_size * float(grid.size);
  std::vector<int64_t> keys;
  for (const auto &[key, tile] : layer.tiles) {
    const int64_t x0 = int64_t(raster_tile_x(key)) * T - grid.left, y0 = int64_t(raster_tile_y(key)) * T - grid.top;
    const int64_t wide = int64_t(T) * grid.size;
    for (int64_t ty = div_down(y0, wide); ty <= div_down(y0 + T - 1, wide); ty++) {
      for (int64_t tx = div_down(x0, wide); tx <= div_down(x0 + T - 1, wide); tx++) {
        keys.push_back(raster_tile_key(int(tx), int(ty)));
      }
    }
  }
  std::sort(keys.begin(), keys.end());
  keys.erase(std::unique(keys.begin(), keys.end()), keys.end());
  std::vector<RasterTilePtr> made(keys.size());
  const int n = grid.size;
  parallel_for(keys.size(), 1, [&](size_t begin, size_t end) {
    std::vector<float> rgba;
    for (size_t k = begin; k < end; k++) {
      rgba.assign(size_t(T) * T * 4, 0.0f);
      /* The layer's tiles under this tile of cells, a row of pixels at a time. */
      const int64_t px0 = int64_t(raster_tile_x(keys[k])) * T * n + grid.left;
      const int64_t py0 = int64_t(raster_tile_y(keys[k])) * T * n + grid.top;
      for (int64_t ty = div_down(py0, T); ty <= div_down(py0 + int64_t(T) * n - 1, T); ty++) {
        for (int64_t tx = div_down(px0, T); tx <= div_down(px0 + int64_t(T) * n - 1, T); tx++) {
          const auto it = layer.tiles.find(raster_tile_key(int(tx), int(ty)));
          if (it == layer.tiles.end()) {
            continue;
          }
          const int64_t x0 = std::max(px0, tx * T), x1 = std::min(px0 + int64_t(T) * n, (tx + 1) * T);
          const int64_t y0 = std::max(py0, ty * T), y1 = std::min(py0 + int64_t(T) * n, (ty + 1) * T);
          for (int64_t y = y0; y < y1; y++) {
            const uint16_t *from = &it->second->rgba[(size_t(y - ty * T) * T + size_t(x0 - tx * T)) * 4];
            float *row = &rgba[size_t((y - py0) / n) * T * 4];
            for (int64_t x = x0; x < x1; x++, from += 4) {
              if (from[3] == 0) {
                continue;
              }
              float *to = row + size_t((x - px0) / n) * 4;
              for (size_t c = 0; c < 4; c++) {
                to[c] += raster_float(from[c]);
              }
            }
          }
        }
      }
      for (float &v : rgba) {
        v /= float(n * n);
      }
      made[k] = raster_tile_make(rgba.data());
    }
  });
  for (size_t k = 0; k < keys.size(); k++) {
    if (made[k]) {
      out.tiles[keys[k]] = std::move(made[k]);
    }
  }
  return out;
}

/* Pixels [x0, x1) of rows [y0, y1) of the tile at (tx0, ty0) read into `buf` (a tile's size) from a coat's cells, each
 * between the four nearest: `cells_of(key)` the coat's tile of cells there, or null for none. */
template<typename CellsOf>
static void coats_enlarged(const CellGrid &grid, int64_t tx0, int64_t ty0, int x0, int y0, int x1, int y1,
                           CellsOf &&cells_of, Buffer &buf)
{
  if (x1 <= x0 || y1 <= y0) {
    return;
  }
  /* The cells they need, as amounts (paint times its amount, and what it took the place of). */
  int64_t cx0, cx1, cy0, cy1;
  float t;
  cell_across(grid, tx0 + x0, cx0, t);
  cell_across(grid, tx0 + x1 - 1, cx1, t);
  cell_down(grid, ty0 + y1 - 1, cy1, t);
  cell_down(grid, ty0 + y0, cy0, t);
  cx1 += 2;
  cy0 -= 1;
  cy1 += 1;
  const size_t w = size_t(cx1 - cx0), h = size_t(cy1 - cy0);
  thread_local std::vector<float> cells;
  cells.assign(w * h * 5, 0.0f);
  for (int64_t cy = cy0; cy < cy1; cy++) {
    const int64_t ty = div_down(cy, T);
    for (int64_t cx = cx0; cx < cx1;) {
      const int64_t tx = div_down(cx, T), end = std::min(cx1, (tx + 1) * T);
      if (const Buffer *from = cells_of(raster_tile_key(int(tx), int(ty)))) {
        for (int64_t x = cx; x < end; x++) {
          const size_t i = size_t(cy - ty * T) * T + size_t(x - tx * T);
          float *o = &cells[(size_t(cy - cy0) * w + size_t(x - cx0)) * 5];
          const float a = float(from->a[i]);
          o[0] = a;
          o[1] = from->rgb[i * 3] * a;
          o[2] = from->rgb[i * 3 + 1] * a;
          o[3] = from->rgb[i * 3 + 2] * a;
          o[4] = float(from->k[i]);
        }
      }
      cx = end;
    }
  }
  for (int y = y0; y < y1; y++) {
    int64_t row;
    float v;
    cell_down(grid, ty0 + y, row, v);
    const float *upper = &cells[size_t(row - cy0) * w * 5], *lower = &cells[size_t(row - 1 - cy0) * w * 5];
    for (int x = x0; x < x1; x++) {
      int64_t col;
      float u;
      cell_across(grid, tx0 + x, col, u);
      const size_t c = size_t(col - cx0) * 5;
      float sum[5];
      for (size_t n = 0; n < 5; n++) {
        const float above = upper[c + n] + (upper[c + 5 + n] - upper[c + n]) * u;
        const float below = lower[c + n] + (lower[c + 5 + n] - lower[c + n]) * u;
        sum[n] = above + (below - above) * v;
      }
      const size_t i = size_t(y) * T + size_t(x);
      buf.a[i] = uint16_t(std::clamp(sum[0] + 0.5f, 0.0f, float(FULL)));
      buf.k[i] = uint16_t(std::clamp(sum[4] + 0.5f, 0.0f, float(FULL)));
      for (size_t n = 0; n < 3; n++) {
        buf.rgb[i * 3 + n] = sum[0] > 0.0f ? sum[n + 1] / sum[0] : 0.0f;
      }
    }
  }
}

/* Paints a Traced stroke's coats into `st` (what came out the same as the last paint settled there), mixing with
 * `under`, and hands over each tile the change reaches: prepare(keys) first, then, in parallel, emit(k, key, tx0, ty0,
 * x0, y0, x1, y1, stroke) once a tile, for its pixels [x0, x1) x [y0, y1), where stroke(x, y, a, rgb, scratch) gives
 * the stroke's alpha (its opacity, the whole-stroke grain, the dual tip and the water edge in) and colour there. False
 * when nothing changed. */
template<typename Prepare, typename Emit>
static bool traced_paint(TracedState &st, TracedPaintIn &in, const RasterImage &under, Prepare &&prepare, Emit &&emit)
{
  const BrushSettings &settings = in.settings;
  /* Painted in cells of several pixels: the stamps in cells from here on. */
  const CellGrid grid = cell_grid(in.cells, in.ps);
  const bool in_cells = grid.size > 1;
  if (in_cells) {
    stamps_in_cells(grid, settings, in.stamps);
    for (TracedLayer &layer : in.layers) {
      stamps_in_cells(grid, *layer.settings, layer.stamps);
    }
  }
  if (in_cells && in.mix && st.cells_under_of != &under) {
    st.cells_under = layer_in_cells(grid, under);
    st.cells_under_of = &under;
  }
  const RasterImage &below = in_cells && in.mix ? st.cells_under : under;
  /* A paper printed through each stamp is read in cells with them, one printed through the whole stroke in pixels. */
  const auto paper_setup = [&](Painter &p, const BrushSettings &b, std::shared_ptr<const TracedGrain> &cache,
                               std::string &cache_name, bool each = false) {
    const bool by_cells = in_cells && (each || b.grain_each_stamp || b.grain_place != int(BrushGrainPlace::Canvas));
    grain_setup(p, b, by_cells ? in.ps * float(grid.size) : in.ps, cache, cache_name);
    if (by_cells) {
      p.grain.left -= float(grid.left) / float(grid.size);
      p.grain.top -= float(grid.top) / float(grid.size);
    }
    p.grain_each = p.grain_each || each;
  };
  /* A Carry line's layers mix each on its own, a stamp at a time: over the layer as it was and what this one laid. */
  const auto layer_mixes = [&](const TracedLayer &layer) {
    return in.mix && brush_wet_mode(settings) == 3 &&
           layer.settings->layer_affects != int(BrushLayerAffects::Colour);
  };
  /* How it paints. */
  Painter pt = painter_for(settings, in.images, st);
  pt.tip_colors = brush_tip_colors(settings, brush_tip_is_color(in.brush, settings));
  paper_setup(pt, settings, st.grain, st.grain_name);
  /* Each brush layer's own grain. */
  const size_t n_layers = in.layers.size();
  st.layer_grains.resize(n_layers);
  st.layer_grain_names.resize(n_layers);
  std::vector<Painter> lpt(n_layers);
  for (size_t l = 0; l < n_layers; l++) {
    const TracedLayer &layer = in.layers[l];
    lpt[l] = painter_for(*layer.settings, *layer.images, st);
    lpt[l].tip_colors = brush_tip_colors(*layer.settings, brush_tip_is_color(*layer.brush, *layer.settings));
    /* A mixing layer's stamps go down on the layer one by one, so its paper is printed through each of them: read on the
     * reference with Color Burn, whose paper showed in the solid middle of a mixing stroke's second tip as 5 to 7
     * overlapping stamps each taken down by it, and not at all on a line that doesn't mix. */
    paper_setup(lpt[l], *layer.settings, st.layer_grains[l], st.layer_grain_names[l], layer_mixes(layer));
  }
  const float opacity = line_opacity(in.settings, in.main.a);

  /* What changed since the last paint, in either coat; what came out the same is settled. */
  Rect changed;
  if (st.line.mixing != in.mix) {
    st.line = Coat();
    st.line.mixing = in.mix;
  }
  MixWay way;
  if (in.mix) {
    way.blend = brush_wet_mode(settings) == 2;
    way.carry = brush_wet_mode(settings) == 3;
    way.smooth = settings.raster_blur_smooth;
    way.cone = settings.mix_space == int(BrushMixSpace::Cone);
    way.light = settings.mix_light;
    way.pull = settings.raster_pull;
    if (!way.carry) {
      /* Smudge and Blend build up as every stamp mixes again what the last left: a Light Glaze's strongest stamp alone
       * doesn't hold them, as in the reference (its smudging brush's line 0.49 of full where the strongest stamp alone
       * gave 0.38). */
      pt.light = false;
    }
    coat_update_mixing(st.line, std::move(in.stamps), pt, way, below, changed);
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
    const bool mixes = layer_mixes(in.layers[l]);
    if (st.layers[l]->mixing != mixes) {
      for (const TracedStamp &stamp : st.layers[l]->painted) {
        changed.add(stamp_rect(stamp));
      }
      *st.layers[l] = Coat();
      st.layers[l]->mixing = mixes;
    }
    if (mixes) {
      coat_update_mixing(*st.layers[l], std::move(in.layers[l].stamps), lpt[l], way, below, changed);
    }
    else {
      coat_update(*st.layers[l], std::move(in.layers[l].stamps), lpt[l], changed);
    }
    has_layer[l] = !st.layers[l]->painted.empty() || !st.layers[l]->settled.empty();
    any_layer = any_layer || has_layer[l];
  }

  /* The water edge, when it shows now: how far it reaches, and its blur's; a change reaches that much further. Shown
   * for the first time (the pen lifting, with When Lifted), the whole stroke changes. */
  WaterEdge edge;
  if (settings.water_edge && (in.lifted || !settings.water_edge_on_lift)) {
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
  if (in_cells) {
    /* The pixels read from those cells: a cell further each way. */
    const auto pixels = [&](float cell, int64_t from) { return cell * float(grid.size) + float(from); };
    Rect wide;
    wide.add({pixels(std::floor(changed.x0) - 1.0f, grid.left), pixels(std::floor(changed.y0) - 1.0f, grid.top),
              pixels(std::ceil(changed.x1) + 1.0f, grid.left), pixels(std::ceil(changed.y1) + 1.0f, grid.top)});
    changed = wide;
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
  /* Painted in cells: every tile of cells the pixels read, built first. */
  std::map<int64_t, std::unique_ptr<Coats>> cells;
  if (in_cells) {
    OANIM_PROFILE("raster_traced_cells");
    int64_t cx0, cx1, cy0, cy1;
    float t;
    cell_across(grid, rx0 - reach, cx0, t);
    cell_across(grid, rx1 + reach, cx1, t);
    cell_down(grid, ry0 - reach, cy0, t);
    cell_down(grid, ry1 + reach, cy1, t);
    if (edge.on) {
      /* The edge's tiles are built whole. */
      cell_across(grid, int64_t(tile_of(rx0 - reach)) * T, cx0, t);
      cell_across(grid, int64_t(tile_of(rx1 - 1 + reach) + 1) * T, cx1, t);
      cell_down(grid, int64_t(tile_of(ry0 - reach)) * T, cy0, t);
      cell_down(grid, int64_t(tile_of(ry1 - 1 + reach) + 1) * T, cy1, t);
    }
    std::vector<std::pair<int64_t, Coats *>> into;
    for (int ty = tile_of(cy0 - 1); ty <= tile_of(cy1); ty++) {
      for (int tx = tile_of(cx0); tx <= tile_of(cx1 + 1); tx++) {
        const int64_t key = raster_tile_key(tx, ty);
        into.push_back({key, (cells[key] = std::make_unique<Coats>()).get()});
        Coats &c = *into.back().second;
        buffer_sized(c.line);
        c.layers.resize(n_layers);
        for (size_t l = 0; l < n_layers; l++) {
          if (has_layer[l]) {
            buffer_sized(c.layers[l]);
          }
        }
      }
    }
    parallel_for(into.size() * BANDS, 1, [&](size_t begin, size_t end) {
      for (size_t n = begin; n < end; n++) {
        const auto &[key, c] = into[n / BANDS];
        const int b0 = int(n % BANDS) * BAND;
        const int64_t tx0 = int64_t(raster_tile_x(key)) * T, ty0 = int64_t(raster_tile_y(key)) * T;
        coat_rows(st.line, pt, key, tx0, ty0, 0, b0, T, b0 + BAND, c->line);
        for (size_t l = 0; l < n_layers; l++) {
          if (has_layer[l]) {
            coat_rows(*st.layers[l], lpt[l], key, tx0, ty0, 0, b0, T, b0 + BAND, c->layers[l]);
          }
        }
      }
    });
  }
  /* Rows of a tile of pixels' coats: built there, or read from their cells. */
  const auto coats_rows = [&](int64_t key, int64_t tx0, int64_t ty0, int x0, int y0, int x1, int y1, Coats &c) {
    for (size_t l = 0; l <= n_layers; l++) {
      const bool line = l == n_layers;
      if (!line && !has_layer[l]) {
        continue;
      }
      Buffer &buf = line ? c.line : c.layers[l];
      if (in_cells) {
        coats_enlarged(grid, tx0, ty0, x0, y0, x1, y1,
                       [&](int64_t cell_key) -> const Buffer * {
                         const auto it = cells.find(cell_key);
                         return it == cells.end() ? nullptr : line ? &it->second->line : &it->second->layers[l];
                       },
                       buf);
      }
      else {
        coat_rows(line ? st.line : *st.layers[l], line ? pt : lpt[l], key, tx0, ty0, x0, y0, x1, y1, buf);
      }
    }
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
    /* Only what the edge reads: that far round the change (a pixel over). */
    const int64_t ex0 = rx0 - reach - 1, ey0 = ry0 - reach - 1, ex1 = rx1 + reach + 1, ey1 = ry1 + reach + 1;
    parallel_for_each(around.size() * BANDS, [&](size_t t) {
      const size_t k = t / BANDS;
      const int64_t b0 = int64_t(t % BANDS) * BAND;
      const int64_t tx0 = int64_t(raster_tile_x(around[k])) * T, ty0 = int64_t(raster_tile_y(around[k])) * T;
      const int x0 = int(std::max<int64_t>(ex0 - tx0, 0)), x1 = int(std::min<int64_t>(ex1 - tx0, T));
      const int y0 = int(std::max(ey0 - ty0, b0)), y1 = int(std::min(ey1 - ty0, b0 + BAND));
      if (x0 < x1 && y0 < y1) {
        coats_rows(around[k], tx0, ty0, x0, y0, x1, y1, *into[k]);
      }
    });
  }
  prepare(keys);
  const float line_rgb[3] = {in.main.r, in.main.g, in.main.b};
  /* The stroke's alpha (0-1) at pixel `i` of a tile's coats (layer pixel x, y), and its colour there in `*r_rgb` when
   * asked (good until this thread calls it again: its callers read it at once). In this order, and why:
   *   1. each coat's coverage as its stamps built it (the stamps' amounts with any grain printed through each stamp);
   *   2. a brush layer's own grain printed once through its coat: the layer's grain is its own, as its tip is; with
   *      brush layers the base's too, through the base's coat alone (both at the line's opacity, as step 5 prints it,
   *      so the base draws as it would without them where they lay nothing), never through the layers above it;
   *   3. the brush layers combined onto the base, bottom first (brush_dual_combine; a layer's Opacity how far the
   *      combination goes, 0 leaving the layers below as they were, 1 all of it, as a layer's opacity mixes it over
   *      what is under it), their colours by their Affects, each mixed in by as much as the layer lays there times
   *      its Opacity (dual_color): the brush's shape is made first, as a mask over its base; one that combines its
   *      colour with its shape (Both) is laid over the paint below by its mode instead (dual_paints_past);
   *   4. the line's opacity, once over the whole shape, so a brush layer covering it fully leaves the line as it would
   *      be alone; only a grain of its own or the base's takes the line past its opacity, where its paint shows as
   *      it is;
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
                                 opacity),
                      0.0f, 1.0f);
  };
  /* The most a brush layer's paint comes to, in the line's opacity: full paint (a mixing stroke's stops at 1). */
  const float layers_most = !in.mix && opacity > 0.0f ? 1.0f / opacity : 1.0f;
  /* Whether a pixel no coat covers shows nothing (as every way of combining two nothings gives today). */
  const bool none_is_none = [&] {
    for (size_t l = 0; l < n_layers; l++) {
      const int mode = std::clamp(in.layers[l].settings->dual_mode, 0, BRUSH_DUAL_MODE_COUNT - 1);
      if (brush_dual_combine(mode, 0.0f, 0.0f) != 0.0f || brush_dual_combine(mode, 0.0f, 0.0f, layers_most) != 0.0f) {
        return false;
      }
    }
    return true;
  }();
  const auto stroke_at = [&](const Buffer &buf, const Buffer *const *lbufs, size_t i, int64_t x, int64_t y,
                             const float **r_rgb, float *r_cover = nullptr, bool paper = true) {
    if (buf.a[i] == 0 && buf.k[i] == 0 && none_is_none) {
      /* Most of a frame's box is beside the line. */
      bool none = true;
      for (size_t l = 0; l < n_layers && none; l++) {
        const Buffer *lb = lbufs ? lbufs[l] : nullptr;
        none = !lb || (lb->a[i] == 0 && lb->k[i] == 0);
      }
      if (none) {
        if (r_rgb) {
          *r_rgb = line_rgb;
        }
        if (r_cover) {
          *r_cover = 0.0f;
        }
        return 0.0f;
      }
    }
    thread_local float mixed[3];
    float m = float(buf.a[i]) / float(FULL);
    /* How much of the layer a mixing stroke took the place of (Buffer::k), its paint or more: the paper and the second
     * tip work on that, and the paint goes down by as much (at full opacity both are the same). */
    float took = in.mix ? std::max(m, std::clamp(float(buf.k[i]) / float(FULL), 0.0f, 1.0f)) : m;
    if (base_grain_own && took > 0.0f && opacity > 0.0f) {
      const float printed = std::min(layers_most, grain_mode(pt.grain, took * opacity, grain_t(pt.grain, x, y),
                                                             std::clamp(settings.grain_depth, 0.0f, 1.0f), opacity) /
                                                      opacity);
      m = in.mix ? m * (printed / took) : printed;
      took = printed;
    }
    const float *rgb = buf.a[i] > 0 ? &buf.rgb[i * 3] : line_rgb;
    thread_local float turned[3];
    if (way.cone && buf.a[i] > 0) {
      brush_pigment_out(way.light, rgb, turned);
      rgb = turned;
    }
    for (size_t l = 0; l < n_layers; l++) {
      const Buffer *lb = lbufs ? lbufs[l] : nullptr;
      const BrushSettings &ls = *in.layers[l].settings;
      float d = lb ? float(lb->a[i]) / float(FULL) : 0.0f;
      /* A mixing layer's own share of paint in what it took the place of. */
      float d_paint = 1.0f;
      if (lb && st.layers[l]->mixing) {
        const float d_took = std::max(d, std::clamp(float(lb->k[i]) / float(FULL), 0.0f, 1.0f));
        d_paint = d_took > 0.0f ? d / d_took : 1.0f;
        d = d_took;
      }
      if (d > 0.0f && opacity > 0.0f && lpt[l].grain.grain && !lpt[l].grain_each) {
        /* At the line's opacity, as the base's: the reference's second tip on a line at 70% loses to its own paper what
         * it would at 70% of its strength, and a grain that lifts it takes it past the opacity (brush_dual_combine). */
        d = std::min(layers_most, grain_mode(lpt[l].grain, d * opacity, grain_t(lpt[l].grain, x, y),
                                             std::clamp(ls.grain_depth, 0.0f, 1.0f), opacity) /
                                      opacity);
      }
      const int mode = std::clamp(ls.dual_mode, 0, BRUSH_DUAL_MODE_COUNT - 1);
      const float strength = std::clamp(ls.layer_opacity, 0.0f, 1.0f);
      const int affects = std::clamp(ls.layer_affects, 0, BRUSH_LAYER_AFFECTS_COUNT - 1);
      if (affects == int(BrushLayerAffects::Both)) {
        /* Its colour with its shape: laid over the paint below by its mode (dual_paints_past). */
        const float lays = lb && lb->a[i] > 0 ? std::min(d, 1.0f) * strength : 0.0f;
        if (lays > 0.0f) {
          float own[3] = {lb->rgb[i * 3], lb->rgb[i * 3 + 1], lb->rgb[i * 3 + 2]};
          if (way.cone && st.layers[l]->mixing) {
            brush_pigment_out(way.light, own, own);
          }
          if (!in.mix && dual_paints_past(mode) && opacity > 0.0f) {
            /* Two paints laid on each other as layers are, each at the line's opacity already, so the two together
             * cover more than it: W3C Compositing and Blending Level 1's
             *   co = cs as (1 - ab) + cb ab (1 - as) + as ab B(cb, cs), ao = as + ab - as ab. */
            const float ab = std::min(m * opacity, 1.0f), as = std::min(d * strength * opacity, 1.0f);
            const float ao = as + ab - as * ab;
            for (int c = 0; c < 3; c++) {
              const float co = dual_color(mode, 1.0f, own[c]) * as * (1.0f - ab) + rgb[c] * ab * (1.0f - as) +
                               as * ab * dual_color_open(mode, rgb[c], own[c]);
              mixed[c] = std::clamp(co / ao, 0.0f, 1.0f);
            }
            rgb = mixed;
            m = ao / opacity;
            continue;
          }
          const float past = dual_paints_past(mode) ? lays * (1.0f - m) : 0.0f;
          const float all = m + past;
          for (int c = 0; c < 3 && all > 0.0f; c++) {
            /* Its colour goes in by the line's opacity too: at 70% the reference's second tip changed the paint below by
             * 0.7 of its colour. */
            const float over = rgb[c] + (dual_color(mode, rgb[c], own[c]) - rgb[c]) * lays * opacity;
            mixed[c] = (m * over + past * dual_color(mode, 1.0f, own[c])) / all;
          }
          if (all > 0.0f) {
            rgb = mixed;
          }
          m = all;
          took = std::max(took, m);
        }
        continue;
      }
      if (affects == int(BrushLayerAffects::Colour) && d > 0.0f && lb && lb->a[i] > 0) {
        const float share = std::min(d, 1.0f) * strength;
        const float *own = &lb->rgb[i * 3];
        for (int c = 0; c < 3; c++) {
          mixed[c] = rgb[c] + (dual_color(mode, rgb[c], own[c]) - rgb[c]) * share;
        }
        rgb = mixed;
      }
      if (affects != int(BrushLayerAffects::Colour)) {
        const float was = m;
        if (in.mix) {
          /* What it takes the place of goes by the tips together: where the second tip leaves nothing the layer stays
           * as it was, never cleared by the paint missing there. */
          const float had = took;
          took = std::clamp(took + (brush_dual_combine(mode, took, d) - took) * strength, 0.0f, 1.0f);
          m = had > 0.0f ? m * (took / had) : took * d_paint;
        }
        else {
          m += (brush_dual_combine(mode, m, d, layers_most) - m) * strength;
        }
        if (st.layers[l]->mixing && !(was > 0.0f) && m > 0.0f && lb && lb->a[i] > 0) {
          /* What a mixing layer lays where those below lay nothing is in the colour it mixed; where they lay anything,
           * however faint, theirs shows whole. */
          std::copy(&lb->rgb[i * 3], &lb->rgb[i * 3] + 3, mixed);
          if (way.cone) {
            brush_pigment_out(way.light, mixed, mixed);
          }
          rgb = mixed;
        }
      }
    }
    float a = std::clamp(m, 0.0f, layers_most) * opacity;
    /* A mixing stroke took the place of some of the layer (Buffer::k): the paper prints that, and what it lays there
     * goes down by as much, so where the paper takes nothing the layer stays as it was. Its paper is printed before the
     * line's opacity, on the stroke at its whole strength (the reference's Subtract and Color Dodge papers at an opacity
     * of 70), where a line that doesn't mix has it printed on what its opacity left (paper_through). */
    float taken = std::max(a, std::clamp(took * opacity, 0.0f, 1.0f));
    if (paper && line_paper) {
      if (in.mix && taken > 0.0f && opacity > 0.0f) {
        const float whole = std::min(taken / opacity, 1.0f);
        const float printed = opacity * std::clamp(grain_mode(pt.grain, whole, grain_t(pt.grain, x, y),
                                                              std::clamp(settings.grain_depth, 0.0f, 1.0f), 1.0f),
                                                   0.0f, 1.0f);
        a *= printed / taken;
        taken = printed;
      }
      else {
        a = paper_through(a, x, y);
      }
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
      *r_cover = std::max(a, std::clamp(taken * area, 0.0f, 1.0f));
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
      OANIM_PROFILE("raster_traced_coats");
      parallel_for_each((c1 - c0) * BANDS, [&](size_t t) {
        const size_t k = c0 + t / BANDS;
        const int b0 = int(t % BANDS) * BAND;
        int64_t tx0, ty0;
        int x0, y0, x1, y1;
        part_of(k, tx0, ty0, x0, y0, x1, y1);
        const int r0 = std::max(y0, b0), r1 = std::min(y1, b0 + BAND);
        if (x1 > x0 && r1 > r0) {
          coats_rows(keys[k], tx0, ty0, x0, r0, x1, r1, held[k - c0]);
        }
      });
    }
    OANIM_PROFILE("raster_traced_put");
    parallel_for_each(c1 - c0, [&](size_t kk) {
      std::vector<const Buffer *> lbufs(n_layers, nullptr);
      std::vector<const Buffer *> around_bufs(n_layers, nullptr);
      std::vector<float> edges;
      {
        const size_t k = c0 + kk;
        int64_t tx0, ty0;
        int x0, y0, x1, y1;
        part_of(k, tx0, ty0, x0, y0, x1, y1);
        if (x1 <= x0 || y1 <= y0) {
          return;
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
             [&](int x, int y, float &a, const float *&rgb, float edged[3], float *cover = nullptr,
                 float *rim = nullptr) {
               const bool under = rim && in.mix && edge.on && !edge.smooth;
               a = stroke_at(*buf, layer_bufs, size_t(y) * T + size_t(x), tx0 + x, ty0 + y, &rgb, cover,
                             !edge.on || under);
               if (under) {
                 water_edge_rim(edge, &edges[(size_t(y - y0) * size_t(ew) + size_t(x - x0)) * 4], rim);
                 rim[3] = paper_through(rim[3], tx0 + x, ty0 + y);
               }
               else if (edge.on) {
                 water_edge_apply(edge, &edges[(size_t(y - y0) * size_t(ew) + size_t(x - x0)) * 4], a, rgb, edged);
                 a = paper_through(a, tx0 + x, ty0 + y);
               }
               if (in.settings.edge_inside && !in.mix) {
                 a = brush_whole_level(a);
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
  const float opacity = line_opacity(in.settings, in.main.a);
  const bool mixes = in.mix;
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
            float a = 0.0f, edged[3], cover = 0.0f, rim[4] = {0.0f, 0.0f, 0.0f, 0.0f};
            const float *rgb = nullptr;
            stroke_px(x, y, a, rgb, edged, &cover, mixes && mode == BrushBlend::Normal ? rim : nullptr);
            if (a > 0.0f || rim[3] > 0.0f || (mode == BrushBlend::Normal && cover > a && rgb)) {
              if (mixes && mode == BrushBlend::Normal && rgb) {
                /* A mixing stroke took the place of `cover` of the layer (Buffer::k) and laid `a` paint: its paint over
                 * what is left of the layer, premultiplied, the two colours mixed as its stamps mixed. */
                const float left = px[3] * (1.0f - cover), all = a + left;
                float under_rgb[3] = {0.0f, 0.0f, 0.0f}, both[3] = {rgb[0], rgb[1], rgb[2]};
                if (left > 0.0f) {
                  for (int c = 0; c < 3; c++) {
                    under_rgb[c] = std::clamp(px[c] / px[3], 0.0f, 1.0f);
                  }
                  brush_mix(settings, under_rgb, left, rgb, a, both);
                }
                for (int c = 0; c < 3; c++) {
                  px[c] = both[c] * all;
                }
                /* Its water edge under both. */
                const float add = std::min(rim[3], 1.0f - std::min(all, 1.0f));
                for (int c = 0; c < 3; c++) {
                  px[c] += rim[c] * add;
                }
                px[3] = all + add;
              }
              else {
                brush_put_down(mode, opacity > 0.0f ? a / opacity : 0.0f, opacity, rgb, px);
              }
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
  const uint32_t seed = brush_seed(layer.id, stroke.before.strokes);
  maker_fill(m, images, look.half_width / ps, line_colors_of(settings, look.main, look.sub, seed));
  maker_line_inputs(m, seed, settings, look.half_width / ps);
  m.erase = stroke.erase || settings.blend == int(BrushBlend::Erase);
  /* Erasing takes nothing up. */
  m.mix = brush_wet_mode(settings) != 0 && !m.erase;
  m.carry = m.mix && brush_wet_mode(settings) == 3;
  m.each_report = settings.continuous_spray;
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
                    l.stamps, nullptr, 0, nullptr, -1, m.mix);
  }
  g_last_dual_stamps = in.layers.empty() ? std::vector<TracedStamp>() : in.layers[0].stamps;
  in.stamps = std::move(stamps);
  in.r0 = m.r0;
  in.ps = ps;
  in.main = look.main;
  in.mix = m.mix;
  in.lifted = lifted;
  in.area = settings.stay_inside_line_art ? stroke.line_art_area.get() : nullptr;
  in.cells = brush_paint_cells(settings, 2.0f * look.half_width, ps);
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
  /* Another look's line goes on where this piece starts (CurvePoint::line_joined). */
  std::vector<char> joined;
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
    out.added = p.added;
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
    r.joined.push_back(
        curve.points[size_t(o.reversed ? (o.edge.segment + 1) % int(curve.points.size()) : o.edge.segment)].line_joined);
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
    piece_pen_left_mark(r.pieces);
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
  /* The picture that used it last (g_laid_redraw). */
  uint64_t used = 0;
  int64_t bytes() const
  {
    return int64_t(key.capacity() * sizeof(float) + stamps.capacity() * sizeof(TracedStamp) +
                   at.capacity() * sizeof(StampAt));
  }
};
static std::mutex g_laid_mutex;
static std::unordered_map<uint64_t, LaidLine> g_laid;
static uint64_t g_laid_redraw = 0;
static TracedLineCounts g_line_counts;

void traced_lines_redraw_begin(int64_t most)
{
  /* By pictures, not by age or size alone: what is on screen stays however much it is and however long the app sat still,
   * or each redraw would lay it all again. (Several views and thumbnails each draw their own.) */
  constexpr uint64_t REDRAWS_KEPT = 24;
  std::lock_guard<std::mutex> lock(g_laid_mutex);
  g_laid_redraw++;
  if (g_line_counts.kept_bytes <= most) {
    return;
  }
  for (auto it = g_laid.begin(); it != g_laid.end();) {
    if (it->second.used + REDRAWS_KEPT < g_laid_redraw) {
      g_line_counts.kept_bytes -= it->second.bytes();
      it = g_laid.erase(it);
    }
    else {
      ++it;
    }
  }
}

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
                               q->flow_scale, float(q->size_fixed) + 2.0f * float(q->flow_fixed) + 4.0f * float(q->added),
                               q->opacity});
      }
      key.insert(key.end(), {p.c1.x, p.c1.y, p.c2.x, p.c2.y, float(l->visible[k] + 2 * l->joined[k]), p.widths.r0, p.widths.r1,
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
  /* Each brush layer's (by its place in the brush), the last line's. */
  std::vector<MemoLine> layers;
  uint64_t tick = 0;
};

std::shared_ptr<TracedLineMemo> traced_line_memo_new()
{
  return std::make_shared<TracedLineMemo>();
}

/* What a line's stamps are laid from: its pieces, and `tail`. */
static std::vector<float> pieces_key(const std::vector<Piece> &pieces, const std::array<float, KEY_TAIL> &tail)
{
  std::vector<float> key;
  key.reserve(pieces.size() * KEY_PIECE + KEY_TAIL);
  for (const Piece &p : pieces) {
    for (const Place *q : {&p.a, &p.b}) {
      key.insert(key.end(), {q->pos.x, q->pos.y, q->pressure, q->tilt, q->azimuth, q->speed, q->size_scale,
                             q->flow_scale, float(q->size_fixed) + 2.0f * float(q->flow_fixed) + 4.0f * float(q->leans) +
                                 8.0f * float(q->added),
                             q->opacity});
    }
    key.insert(key.end(), {p.c1.x, p.c1.y, p.c2.x, p.c2.y, p.widths.r0, p.widths.r1, p.widths.m0, p.widths.m1});
  }
  key.insert(key.end(), tail.begin(), tail.end());
  return key;
}

/* How many pieces a kept line starts the same as `key`'s, everything after the pieces the same (else none). */
static size_t memo_pieces_same(const MemoLine &l, const std::vector<float> &key)
{
  if (!l.valid || l.key.size() < KEY_TAIL || key.size() < KEY_TAIL ||
      !std::equal(key.end() - KEY_TAIL, key.end(), l.key.end() - KEY_TAIL))
  {
    return 0;
  }
  const size_t was = (l.key.size() - KEY_TAIL) / KEY_PIECE, now = (key.size() - KEY_TAIL) / KEY_PIECE;
  size_t n = 0;
  while (n < was && n < now &&
         std::equal(key.begin() + n * KEY_PIECE, key.begin() + (n + 1) * KEY_PIECE, l.key.begin() + n * KEY_PIECE))
  {
    n++;
  }
  return n;
}

/* Whether a brush thins (or fades) its line toward its end by a taper. */
static bool line_end_tapers(const BrushSettings &b, float half, float ps, const std::vector<Piece> &pieces)
{
  if (!std::any_of(b.dynamics.of.begin(), b.dynamics.of.end(),
                   [](const BrushDynamics &d) { return d[BrushInput::Taper].on; }))
  {
    return false;
  }
  float total = 0.0f, in = 0.0f, out = 0.0f, fade = 0.0f;
  std::vector<float> lengths;
  for (const Piece &p : pieces) {
    lengths.push_back(piece_length(p));
    total += lengths.back();
  }
  taper_lengths(b, half / ps, ps, total, lengths, in, out, fade);
  return out > 0.0f;
}

/* An open line whose last point is pulled out further than the line stretches is laid as though its setup line went on that
 * far, as it would be with the point moved there on the setup frame: its End Taper runs to the new end (carried from the old
 * one, the thinned tip was dragged out into a thread), and a Stretched tip's strip goes on (its last picture was pulled long).
 * A line only stretched or bent is laid as it was. */
static void setup_end_follow(const LinePieces &now, LinePieces &setup, const BrushSettings &settings, float half, float ps)
{
  const size_t n = setup.pieces.size();
  const bool strip = settings.ribbon && settings.name != BRUSH_ROUND_TIP;
  const BrushAnimStamps method = brush_anim_stamps(settings);
  if (n < 2 || now.closed || setup.closed || n != now.pieces.size() ||
      (!strip && method != BrushAnimStamps::FadeIn && method != BrushAnimStamps::DrawIntoGaps))
  {
    return;
  }
  const Piece &shown = now.pieces.back();
  Piece &last = setup.pieces.back();
  const float width = std::max(2.0f * half / ps, 1.0f), was = piece_length(last), is = piece_length(shown);
  if (is - was <= 0.25f * width) {
    return;
  }
  /* How much the line stretches there: all of it, or the part just before the last piece where that does more. */
  float laid = 0.0f, drawn = 0.0f, stretch = 1.0f;
  bool near = false;
  for (size_t i = n - 1; i-- > 0;) {
    laid += piece_length(setup.pieces[i]);
    drawn += piece_length(now.pieces[i]);
    if (!near && laid >= width) {
      near = true;
      stretch = std::max(stretch, drawn / laid);
    }
  }
  if (!(laid > 0.0f)) {
    return;
  }
  stretch = std::max(stretch, drawn / laid);
  if (stretch < 1.0f + 1e-3f) {
    stretch = 1.0f;
  }
  /* Eased in over most of the line's width, so nothing jumps as the point leaves. */
  const float share = smooth01(((is / stretch - was) / width - 0.25f) / 0.75f);
  if (share <= 0.0f || (!strip && !line_end_tapers(settings, half, ps, setup.pieces))) {
    return;
  }
  /* The piece as shown, from the setup one's start and setting out its way. */
  const auto way = [](const Piece &p) {
    for (const float2 to : {p.c1, p.c2, p.b.pos}) {
      if (distance(p.a.pos, to) > 1e-4f) {
        return (to - p.a.pos) / distance(p.a.pos, to);
      }
    }
    return float2(1.0f, 0.0f);
  };
  const float2 from = way(shown), to = was > 1e-4f ? way(last) : from;
  const float c = dot(from, to) / stretch, sn = (from.x * to.y - from.y * to.x) / stretch;
  const auto put = [&](float2 &at, float2 p) {
    const float2 d = p - shown.a.pos;
    at = at + (last.a.pos + float2(d.x * c - d.y * sn, d.x * sn + d.y * c) - at) * share;
  };
  put(last.c1, shown.c1);
  put(last.c2, shown.c2);
  put(last.b.pos, shown.b.pos);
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
  const float half = r.half = shown_shape.style.line_width * 0.5f;
  if (r.carried && !memo) {
    setup_end_follow(r.now, r.setup, settings, half, ps);
  }
  const LinePieces &laid_on = r.laid_on();
  /* Laid from the line's End or Middle (an open one, laid whole: a line being drawn grows from its start). */
  const int from = r.from = along && !r.now.closed && !memo ? settings.anim_from : int(BrushAnimFrom::Start);

  std::vector<float> key =
      pieces_key(laid_on.pieces, {ps, half, main.r, main.g, main.b, sub.r, sub.g, sub.b, sub.a, open_end ? 1.0f : 0.0f, shift});
  if (memo && key.size() == laid_on.pieces.size() * KEY_PIECE + KEY_TAIL) {
    /* A line being drawn: laid on from the first piece that isn't as it was, everything else the same (the pieces laid
     * on, the setup line's when carried: carrying them onto the line shown comes after). */
    std::lock_guard<std::mutex> lock(memo->mutex);
    /* The kept line that starts the most pieces the same (else the one used longest ago). */
    MemoLine *line = nullptr;
    size_t same = 0;
    for (MemoLine &l : memo->lines) {
      const size_t n = l.seed == seed && l.settings == settings ? memo_pieces_same(l, key) : 0;
      if (!line || n > same || (n == same && same == 0 && l.used < line->used)) {
        line = &l;
        same = n;
      }
    }
    line->used = ++memo->tick;
    Maker m{settings};
    maker_fill(m, images, half / ps, line_colors_of(settings, main, sub, seed));
    maker_line_inputs(m, seed, settings, half / ps);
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
      it->second.used = g_laid_redraw;
      g_line_counts.kept++;
      return true;
    }
  }
  Maker m{settings};
  maker_fill(m, images, half / ps, line_colors_of(settings, main, sub, seed));
  maker_line_inputs(m, seed, settings, half / ps);
  m.erase = settings.blend == int(BrushBlend::Erase);
  m.ribbon_phase = shift;
  stamps_laid_from(laid_on.pieces, laid_on.pieces.empty() ? Place() : laid_on.pieces[0].a, m, ps, seed, from,
                   r.stamps, &r.at);
  std::lock_guard<std::mutex> lock(g_laid_mutex);
  if (g_laid.size() > 4096) {
    g_laid.clear();
    g_line_counts.kept_bytes = 0;
  }
  LaidLine &kept = g_laid[hash];
  g_line_counts.kept_bytes -= kept.bytes();
  kept = {std::move(key), seed, settings, r.stamps, r.at, g_laid_redraw};
  g_line_counts.kept_bytes += kept.bytes();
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
  /* (A Round tip is stamped, whatever a brush once Stretched kept.) */
  if (r.carried && !(settings.ribbon && settings.name != BRUSH_ROUND_TIP) &&
      (method == BrushAnimStamps::FadeIn || method == BrushAnimStamps::DrawIntoGaps))
  {
    /* (With the settings it goes by, which may be a copy made only for this call.) */
    struct Kept {
      explicit Kept(const BrushSettings &s) : settings(s), maker{settings} {}
      const BrushSettings settings;
      Maker maker;
    };
    const auto kept = std::make_shared<Kept>(settings);
    std::shared_ptr<Maker> m(kept, &kept->maker);
    maker_fill(*m, images, r.half / ps, line_colors_of(settings, main, sub, seed));
    maker_line_inputs(*m, seed, settings, r.half / ps);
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
 * made, as Flow by Spacing, is kept). An ordered tip keeps its picture (it goes by the images laid). */
static TracedStamp stamp_remade(const Maker &m, const StampAt &w, const TracedStamp &laid, uint32_t key)
{
  float spaced = 0.0f;
  StampOptions opt;
  opt.r_spacing = &spaced;
  opt.image_n = w.image_n;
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
  s.white = b.white;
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
  if (brush_flow_by_spacing(m.b, m.mix)) {
    std::vector<TracedStamp> was_made;
    std::vector<float2> was_offs;
    TracedStream was{w.rnd};
    scattered_place(m, w.in, w.place, w.made_dir, w.n, w.image_n, ps, was, was_made, was_offs, thick);
    if (!was_made.empty() && was_made[0].amount > 0.0f) {
      flow = laid.amount / was_made[0].amount;
    }
  }
  const size_t first = out.size();
  TracedStream other{key};
  scattered_place(m, w.in, w.place, w.made_dir, w.n, w.image_n, ps, other, out, offs, thick);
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

/* Whether two lines' pieces run the same way, to the bit. */
static bool pieces_alike(const std::vector<Piece> &a, const std::vector<Piece> &b)
{
  return a.size() == b.size() && std::equal(a.begin(), a.end(), b.begin(), [](const Piece &p, const Piece &q) {
           return p.a.pos == q.a.pos && p.c1 == q.c1 && p.c2 == q.c2 && p.b.pos == q.b.pos;
         });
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
  else if (laid.carried && count > 0) {
    const float follow = std::clamp(settings.anim_follow, 0.0f, 1.0f);
    /* A strip is only carried (Follow Points spreading its slices): Fade In and Draw Into Gaps add stamps between
     * stamps, which it has none of. */
    const bool into_gaps = !strip && method == BrushAnimStamps::DrawIntoGaps;
    const bool fill = !strip && (method == BrushAnimStamps::FadeIn || into_gaps);
    /* Draw Into Gaps slides and fades as Fade In with New Stamps' Fade In, and with its Pop shows a stamp whole or
     * not at all. */
    const bool fade = !into_gaps || settings.anim_ends == int(BrushAnimEnds::Fade);
    /* Not where the line is shown as it was laid (every one as it is drawn): no gap has opened or closed, and working
     * that out for each of a long line's stamps took a quarter of a frame of drawing it. */
    if ((follow < 1.0f || fill) && !pieces_alike(laid.setup.pieces, laid.now.pieces)) {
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
        /* A place's stamps once more, `a_now` along the line shown: their own look, made again from the brush with numbers
         * by `id` (the same on every frame); a scattered place laid again whole (as Fade In's). */
        const auto place_add = [&](const Spot &on, float a_now, float a, uint32_t id) {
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
        };
        /* An open line's end pulled out past its last stamp: stamps go on to it a step at a time, as between two that
         * part. A line drawn by hand ends in a piece shorter than a step, with no stamp on it: its end point moved, the
         * line stayed behind. Its start the same way back, the furthest first: a tip that turns with the line (Align) has
         * its first stamp only once the line has a direction. */
        const auto end_fill = [&](const Spot &on, bool start) {
          const float step = at[on.b].gap, laid_left = start ? on.s : setup.total - on.s,
                      left = start ? on.a : now.total - on.a;
          if (closed || !(step > 0.0f) || laid_left > 1.5f * step) {
            return;
          }
          const int most = int(std::clamp(left / step, 0.0f, 4095.0f));
          /* The places there was room for as it was laid, and none was: only as the end opens out, over half a step. */
          const float opened = std::clamp((left - laid_left) / (0.5f * step) - 0.05f, 0.0f, 1.0f);
          for (int n_way = 1; n_way <= most && filled.size() < MOST_STAMPS; n_way++) {
            const int k = start ? most + 1 - n_way : n_way;
            const float way = float(k) * step;
            float a = fade ? std::clamp((left - way) / (0.5f * step), 0.0f, 1.0f) : 1.0f;
            if (way <= laid_left) {
              a = fade ? std::min(a, opened) : float(opened >= 1.0f);
            }
            if (a > 0.0f) {
              place_add(on, start ? on.a - way : on.a + way, a,
                        ((uint32_t(start ? n + 1 : n) << 12) ^ uint32_t(k) ^ 0x51ed2701u) * 2654435761u);
            }
          }
        };
        size_t done = 0;
        for (size_t j = 0; j < n; j++) {
          const Spot &p = spots[j];
          /* Stamps not on a piece (none on a line) keep their places in order. */
          while (done < p.b) {
            filled.push_back(out[done++]);
          }
          if (j == 0) {
            end_fill(p, true);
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
            end_fill(p, false);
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
              place_add(on, a_now, a, id);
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
static void joint_stamps_taper(float ps, const BrushCut &cut, const std::vector<TracedStamp> &from,
                               const std::vector<Shown> &shown, const std::vector<size_t> &order,
                               const std::vector<char> &gone, float in, float out, std::vector<float> &keep);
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
    if (cut->taper || cut->joint) {
      clear[i] = cut->taper ? std::max(from[s.src].rx, from[s.src].ry) * scale * ps * (1.0f - 2.0f * cut->reach) : 0.0f;
      order.push_back(i);
    }
  }
  if (cut->taper && !order.empty()) {
    const auto sits = [&](size_t k) {
      const float2 p = shown[order[k]].pos * ps;
      return cut->joint ? cut->shows(p) && line_end_clear(cut->clears, p, clear[order[k]]) :
                          line_end_clear(cut->shows, p, clear[order[k]]);
    };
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
  if (cut->taper || cut->joint) {
    const LinePieces &on = laid.laid_on();
    std::vector<float> lengths;
    float total = 0.0f;
    for (const Piece &p : on.pieces) {
      lengths.push_back(piece_length(p));
      total += lengths.back();
    }
    float fade = 0.0f;
    taper_lengths(settings, laid.half / ps, ps, total, sample_lengths(on.pieces, lengths), in, out, fade);
  }
  if (cut->joint) {
    joint_stamps_taper(ps, *cut, from, shown, order, gone, in, out, keep);
    return keep;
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

/* A line Joint Patches cut (stamps_cut's `keep`; `order`: the stamps shown, `gone`: those cut away): each stamp as big as
 * its line is wide there (a plain Round one's straight end is cut by joint_flat_end). Where the line meets the other
 * piece's edge one stamp more is laid, so its line goes on from it without a nick. At a mask's edge as ever. */
static void joint_stamps_taper(float ps, const BrushCut &cut, const std::vector<TracedStamp> &from,
                               const std::vector<Shown> &shown, const std::vector<size_t> &order,
                               const std::vector<char> &gone, float in, float out, std::vector<float> &keep)
{
  for (size_t i = 0; i < keep.size(); i++) {
    keep[i] = gone[i] ? 0.0f : cut.width(shown[i].pos * ps);
  }
  const int count = int(order.size());
  const auto at = [&](int k) { return shown[order[size_t(k)]].pos * ps; };
  const auto away = [&](int k) { return gone[order[size_t(k)]] != 0; };
  /* A cut between stamp `k`, which shows, and the next one the `way` it goes. */
  const auto end = [&](int k, int way) {
    const float2 last = at(k), next = at(k + way);
    if (std::any_of(cut.tips.begin(), cut.tips.end(), [&](const LineTip &t) {
          return distance_to_segment(t.at, last, next) <= distance(last, next) * 0.5f + 1e-6f;
        }))
    {
      return;
    }
    if (cut.clears(next)) {
      /* No wider than one right on the edge reaches: a whole one past it would stick out of the corner there. */
      float lo = 0.0f, hi = 1.0f;
      for (int step = 0; step < 10; step++) {
        const float mid = (lo + hi) * 0.5f;
        (cut.shows(last + (next - last) * mid) ? lo : hi) = mid;
      }
      const size_t i = order[size_t(k + way)];
      const float radius = std::max(from[shown[i].src].rx, from[shown[i].src].ry) * shown[i].scale * ps;
      const float past = distance(last, next) * (1.0f - lo);
      keep[i] = std::max(keep[i], radius > past ? (1.0f - past / radius) * cut.width(last + (next - last) * lo) : 0.0f);
      return;
    }
    const float taper = (way > 0 ? out : in) * ps;
    if (!cut.taper || taper <= 0.0f) {
      return;
    }
    float gone_by = distance(last, next);
    for (int j = k; j >= 0 && j < count && !away(j) && gone_by < taper; j -= way) {
      const size_t i = order[size_t(j)];
      keep[i] = std::min(keep[i], gone_by / taper);
      if (j - way >= 0 && j - way < count) {
        gone_by += distance(at(j), at(j - way));
      }
    }
  };
  for (int k = 0; k < count; k++) {
    if (away(k)) {
      continue;
    }
    if (k > 0 && away(k - 1)) {
      end(k, -1);
    }
    if (k + 1 < count && away(k + 1)) {
      end(k, 1);
    }
  }
}

/* The crease's end a plain Round stamp at `p` reaches past and is cut straight at, or null. */
static const LineTip *joint_flat_end(const BrushCut *cut, const BrushSettings &settings, float2 p, float radius)
{
  if (!cut || !cut->joint || !brush_round_plain(settings)) {
    return nullptr;
  }
  for (const LineTip &t : cut->tips) {
    /* (A stamp past it is of a crease going the other way, from the other corner: whole there.) */
    if (t.flat && distance(p, t.at) <= radius * 1.5f && dot(p - t.at, t.way) <= radius * 0.05f) {
      return &t;
    }
  }
  return nullptr;
}

/* The settings a line is laid with: without the brush's tapers on a closed one whose ends are a Joint Patch's creases. */
static BrushSettings joint_laid_settings(const BrushSettings &settings, const VectorDrawing &shown, const Shape &shape,
                                         const BrushCut *cut)
{
  BrushSettings lay = settings;
  if (cut && !cut->own_tapers && lay.taper_on) {
    std::vector<float2> outline;
    bool closed = false;
    shape_outline(shown, shape, 1, outline, nullptr, &closed);
    lay.taper_on = !closed;
  }
  return lay;
}

/* A plain Round line that another look's line goes on from (a sub shape's own, CurvePoint::line_joined) ends flat there:
 * the stamps reaching past its end hold how far past it each corner is (layer units), for the brush shader to leave out
 * what is (`gd` -1: in `gx` and `gy`, the grain's, which such a line has none of), so no round end lies over the other
 * line. Only those from the end on back until one doesn't reach it, or a stamp's width: a line coming round
 * past its end again stays whole. Before a turn just there, cut across the way the line runs itself (FlatEnd).
 * `quad`: a shown stamp's six corners, none for one not laid. */
static void stamps_end_flat(const LineLaid &laid, const std::vector<Shown> &shown, float ps,
                            const std::function<BrushVertex *(size_t)> &quad)
{
  const LinePieces &line = laid.now;
  const size_t n = line.pieces.size();
  if (std::find(line.joined.begin(), line.joined.end(), char(1)) == line.joined.end()) {
    return;
  }
  std::vector<size_t> order;
  for (size_t i = 0; i < shown.size(); i++) {
    if (shown[i].src < laid.at.size()) {
      order.push_back(i);
    }
  }
  const auto at = [&](size_t k) -> const StampAt & { return laid.at[shown[order[k]].src]; };
  std::stable_sort(order.begin(), order.end(),
                   [&](size_t a, size_t b) { return laid.at[shown[a].src].along < laid.at[shown[b].src].along; });
  const size_t count = order.size();
  constexpr float NONE = -1e6f;
  /* From the stamp `k` on, `step` at a time, `past` out of the line at its end `end`. */
  std::vector<BrushVertex *> reaching;
  std::vector<FlatEndPlace> places;
  const auto cut = [&](size_t k, int step, float2 end, float2 past) {
    float2 last = end;
    float walked = 0.0f;
    reaching.clear();
    places.clear();
    for (size_t left = count; left > 0; left--) {
      BrushVertex *v = quad(order[k]);
      if (v) {
        const float2 middle = (float2(v[0].x, v[0].y) + float2(v[2].x, v[2].y)) * 0.5f;
        const float half = std::fabs(v[0].tip_rx) * ps;
        walked += distance(last, middle);
        last = middle;
        if (dot(middle - end, past) + half <= half * 0.01f || walked > half * 2.0f) {
          break;
        }
        /* (The nearest one is the end's, wherever the stamps fall.) */
        float2 way = past;
        if (!reaching.empty()) {
          const StampAt &w = at(k);
          const float a = piece_way(line.pieces[size_t(std::clamp(w.piece, 0, int(n) - 1))], laid_t(w));
          way = float2(std::cos(a), std::sin(a)) * (step < 0 ? 1.0f : -1.0f);
        }
        reaching.push_back(v);
        places.push_back({middle, half, way});
      }
      if ((step < 0 && k == 0) || (step > 0 && k + 1 == count)) {
        if (!line.closed) {
          break;
        }
        k = step < 0 ? count - 1 : 0;
      }
      else {
        k += size_t(step);
      }
    }
    const FlatEnd flat(end, past, places);
    for (size_t i = 0; i < reaching.size(); i++) {
      BrushVertex *v = reaching[i];
      float2 on, way;
      flat.cut_at(places[i], on, way);
      const bool second = v[0].gd < 0.0f;
      for (int c = 0; c < 6; c++) {
        (second ? v[c].gy : v[c].gx) = dot(float2(v[c].x, v[c].y) - on, way);
        if (!second) {
          v[c].gy = NONE;
          v[c].gd = -1.0f;
        }
      }
    }
  };
  /* The way a piece runs at its start or end, handles lying on its point passed over. */
  const auto way = [&](const Piece &p, bool at_end) {
    const float2 from = at_end ? p.b.pos : p.a.pos;
    for (const float2 to : {at_end ? p.c2 : p.c1, at_end ? p.c1 : p.c2, at_end ? p.a.pos : p.b.pos}) {
      if (const float2 d = to - from; length(d) > 1e-3f) {
        return d * (1.0f / length(d));
      }
    }
    return float2(0.0f, 0.0f);
  };
  for (size_t k = 0; k < n && count > 0; k++) {
    if (!line.joined[k] || (k == 0 && !line.closed)) {
      continue;
    }
    const size_t before = (k + n - 1) % n;
    if (line.visible[before] == line.visible[k]) {
      continue;
    }
    const bool ends = line.visible[before];
    const size_t piece = ends ? before : k;
    /* The stamp laid nearest the end on the piece that shows, or, that too short for one (a small rounding), on the one
     * it goes on from. */
    size_t from = count;
    for (size_t back = 0, p = piece; back < n && line.visible[p] && from == count; back++) {
      for (size_t i = 0; i < count; i++) {
        if (size_t(at(i).piece) == p && (ends || from == count)) {
          from = i;
        }
      }
      if (!line.closed && p == (ends ? 0 : n - 1)) {
        break;
      }
      p = ends ? (p + n - 1) % n : (p + 1) % n;
    }
    if (from < count) {
      cut(from, ends ? -1 : 1, (ends ? line.pieces[piece].b.pos : line.pieces[piece].a.pos) * ps,
          way(line.pieces[piece], ends) * -1.0f);
    }
  }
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
  const auto nothing = [&](bool traced) {
    r_dabs = BrushDabs();
    return traced;
  };
  if (!brush) {
    return nothing(false);
  }
  const std::vector<BrushImage> &images = brush_tip_images(*brush, settings);
  if (images.empty()) {
    return nothing(false);
  }
  ps = std::max(ps, 1e-9f);
  LineLaid laid;
  if (!line_laid(shown, shown_shape, rest, rest_shape, joint_laid_settings(settings, shown, shown_shape, cut), images, main,
                 sub, ps, seed, open_end, laid, memo, boil))
  {
    return nothing(true);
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
  /* (What the lists held is written over, not cleared first: a line being drawn hands back the ones it filled before.) */
  r_dabs.per_image.resize(images.size());
  r_dabs.centers.clear();
  r_dabs.alphas.clear();
  r_dabs.count = 0;
  r_dabs.traced_pixel = ps;

  const float opacity = line_opacity(settings, main.a);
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
  const bool tip_taps = !traced_tip_round(settings.name) && edge_px > 0.0f;
  const bool soft_corner = settings.edge_inside && settings.falloff != int(BrushFalloff::Constant);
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
       * more for stamp_edge_distance, first-order off an ellipse's axes. A picture's by its taps' reach (a
       * Stretched slice's across the line only: its ends are joined to the next ones'), one laid by rows by the pixel
       * a row starts early. */
      const bool by_rows = st.slice_axis < 0 && stamp_by_rows(traced_tip_round(settings.name), angle, st.flips, edge_px);
      const bool grown = round_fade || tip_taps || by_rows;
      const float grow = round_fade ? 0.5f * std::min(edge_px, 2.0f * std::min(st.rx, st.ry) * scale) + 1.0f :
                         by_rows    ? 1.0f :
                         grown      ? TIP_TAPS_REACH :
                                      0.0f;
      const bool along_x = tip_taps && st.slice_axis == 0, along_y = tip_taps && st.slice_axis == 1;
      const float gx = grown && !along_x ? (st.rx * scale + grow) / std::max(st.rx * scale, 1e-6f) : 1.0f;
      const float gy = grown && !along_y ? (st.ry * scale + grow) / std::max(st.ry * scale, 1e-6f) : 1.0f;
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
      /* Where the painter lays it (stamp_place). */
      const float2 p = (st.slice_axis >= 0 ? pos :
                                             stamp_place(pos, traced_tip_round(settings.name), soft_corner, angle,
                                                         st.flips, edge_px)) *
                       ps;
      const float ca = std::cos(angle), sa = std::sin(angle);
      const float2 ax(ca * hx, sa * hx), ay(-sa * hy, ca * hy);
      /* A ribbon's slice shows its stretch of the picture. */
      float ua = st.slice_axis == 0 ? st.slice0 : 0.0f, ub = st.slice_axis == 0 ? st.slice1 : 1.0f;
      float va = st.slice_axis == 1 ? st.slice0 : 0.0f, vb = st.slice_axis == 1 ? st.slice1 : 1.0f;
      if (grown) {
        /* Grown, its picture past 0 to 1 by as much (a slice's stretch of it as it is). */
        if (!along_x) {
          ua = 0.5f - 0.5f * gx;
          ub = 0.5f + 0.5f * gx;
        }
        if (!along_y) {
          va = 0.5f - 0.5f * gy;
          vb = 0.5f + 0.5f * gy;
        }
      }
      const float u0 = (st.flips & 1) ? ub : ua, u1 = (st.flips & 1) ? ua : ub, v0 = (st.flips & 2) ? vb : va,
                  v1 = (st.flips & 2) ? va : vb;
      const float r = st.r * cap, g = st.g * cap, b = st.b * cap;
      BrushVertex tl{p.x - ax.x + ay.x, p.y - ax.y + ay.y, u0, v0, r, g, b, cap};
      BrushVertex tr{p.x + ax.x + ay.x, p.y + ax.y + ay.y, u1, v0, r, g, b, cap};
      BrushVertex br{p.x + ax.x - ay.x, p.y + ax.y - ay.y, u1, v1, r, g, b, cap};
      BrushVertex bl{p.x - ax.x - ay.x, p.y - ax.y - ay.y, u0, v1, r, g, b, cap};
      /* A Stretched slice's near edge as far back as it takes pixels from the slice before (slice_reach), its picture on
       * past its own start; the slice before's far edge goes there too (below). */
      if (along_x || along_y) {
        const float to = angle - st.slice_turn;
        const float2 go{std::cos(to), std::sin(to)};
        const float back = slice_reach(go, edge_px);
        const float a_pixel = 0.5f * back / std::max((along_x ? st.rx : st.ry) * scale, 1e-6f);
        for (BrushVertex *v : {&tl, &tr, &br, &bl}) {
          if (dot(float2(v->x, v->y) - p, go) < 0.0f) {
            float &at = along_x ? v->u : v->v;
            at -= (st.slice0 + st.slice1 - 2.0f * at) * a_pixel;
            v->x -= go.x * back * ps;
            v->y -= go.y * back * ps;
          }
        }
      }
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
        v->white = st.white;
        /* (Under 0: a Stretched slice running that way, read with four taps; or, without Anti-aliasing, laid by rows.) */
        v->tip_rx = along_x ? -st.rx * scale : st.rx * scale;
        v->tip_ry = by_rows || along_y ? -st.ry * scale : st.ry * scale;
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
      if (const LineTip *flat = joint_flat_end(cut, settings, pos * ps, st.rx * scale * ps)) {
        /* As a joined line's flat end (stamps_end_flat): each corner's way past it, for the shader to leave out. */
        for (BrushVertex *v : {&tl, &tr, &br, &bl}) {
          v->gx = dot(float2(v->x, v->y) - flat->at, flat->way);
          v->gy = -1e6f;
          v->gd = -1.0f;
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
    /* How far the next slice reaches back over this one, as a share of twice this one's picture. */
    const TracedStamp &sa = stamps[a.src];
    const float back = tip_taps ? 0.5f * slice_reach(tb, edge_px) /
                                      std::max((sa.slice_axis == 0 ? sa.rx : sa.ry) * a.scale * keep[i], 1e-6f) :
                                  0.0f;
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
              float &at = sa.slice_axis == 0 ? va[dup].u : va[dup].v;
              at -= (2.0f * at - sa.slice0 - sa.slice1) * back;
              va[dup].x = d.x;
              va[dup].y = d.y;
            }
          }
          break;
        }
      }
    }
  }
  /* A line's last whole slice ends as if another came after it: its far edge as far back as that one would reach. */
  if (count > 0 && !round && made[count - 1] && shown_stamps[count - 1].src + 1 == stamps.size() &&
      stamps.back().slice_axis >= 0 && stamps.back().end_set == 1)
  {
    const Shown &a = shown_stamps[count - 1];
    const TracedStamp &sa = stamps[a.src];
    const float angle = sa.angle + (aligned ? a.turn : 0.0f) + a.boil_turn, scale = a.scale * keep[count - 1];
    const float half = (sa.slice_axis == 1 ? sa.ry : sa.rx) * scale;
    const float wide = (sa.slice_axis == 1 ? sa.rx : sa.ry) * scale;
    float end_dir = 0.0f;
    const float2 mid = r_dabs.centers[count - 1];
    const float2 end = mid + whole_slice_end(sa, angle, half, end_dir) * ps;
    const float2 go{std::cos(angle - sa.slice_turn), std::sin(angle - sa.slice_turn)};
    const float2 far_go{std::cos(end_dir), std::sin(end_dir)}, far_side{-far_go.y, far_go.x};
    const float reach = slice_reach(far_go, edge_px), back = 0.5f * reach / std::max(half, 1e-6f);
    BrushVertex *v = r_dabs.per_image[image_of(a)].data() + size_t(slot[count - 1]) * 6;
    for (int i = 0; i < 6; i++) {
      const float2 c = float2(v[i].x, v[i].y) - mid;
      if (dot(c, go) > 0.0f) {
        float &at = sa.slice_axis == 0 ? v[i].u : v[i].v;
        at -= (2.0f * at - sa.slice0 - sa.slice1) * back;
        const float2 to = end + (far_side * (cross(go, c) > 0.0f ? wide : -wide) - far_go * reach) * ps;
        v[i].x = to.x;
        v[i].y = to.y;
      }
    }
  }
  if (brush_round_plain(settings)) {
    stamps_end_flat(laid, shown_stamps, ps, [&](size_t i) {
      return made[i] ? r_dabs.per_image[image_of(shown_stamps[i])].data() + size_t(slot[i]) * 6 : nullptr;
    });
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
                           const float doc_pixel, std::vector<float> &r_radii, const BrushCut *cut,
                           std::vector<float> *r_keep, const VectorDrawing *rest, const Shape *rest_shape)
{
  const float width = shape.style.line_width;
  if (!(width > 0.0f) || outline.empty()) {
    return false;
  }
  /* Laid where the line is, a sixteenth of its width a pixel, a wide one's no more than the document's: its tapers' tips
   * as fine as the outline's places. */
  const float ps = std::max(std::min(width / 16.0f, doc_pixel), 1e-6f);
  const BrushSettings &brush = shape.style.brush;
  const Brush *tip = brush_find(brush.name);
  if (!tip) {
    return false;
  }
  const std::vector<BrushImage> &images = brush_tip_images(*tip, brush);
  LineLaid laid;
  if (images.empty() || !line_laid(drawing, shape, rest, rest_shape, joint_laid_settings(brush, drawing, shape, cut), images,
                                   shape.style.line, shape.style.line, ps, 0, false, laid) ||
      laid.stamps.empty())
  {
    return false;
  }
  std::vector<TracedStamp> stamps = laid.stamps;
  /* What the cut leaves of each stamp's size (stamps_cut); one it takes away as the nearest it leaves. */
  std::vector<float> keep;
  if (cut && r_keep) {
    std::vector<Shown> shown;
    std::vector<TracedStamp> more;
    stamps_shown(laid, brush, brush, stamps, laid.at, -1, 0, images.size(), shown, &more, laid.maker.get());
    /* (Those laid alone, whatever the brush's Animation adds.) */
    std::erase_if(shown, [&](const Shown &s) { return s.src >= stamps.size(); });
    keep = stamps_cut(laid, brush, ps, cut, stamps, shown);
    std::vector<size_t> nearest(keep.size(), SIZE_MAX);
    for (size_t i = 0, was = SIZE_MAX; i < keep.size(); i++) {
      was = keep[i] > 0.0f ? i : was;
      nearest[i] = was;
    }
    for (size_t i = keep.size(), next = SIZE_MAX; i-- > 0;) {
      next = keep[i] > 0.0f ? i : next;
      if (next != SIZE_MAX && (nearest[i] == SIZE_MAX || next - i < i - nearest[i])) {
        nearest[i] = next;
      }
    }
    const std::vector<float> left = std::move(keep);
    keep.assign(stamps.size(), 0.0f);
    for (size_t i = 0; i < left.size(); i++) {
      keep[shown[i].src] = nearest[i] == SIZE_MAX ? 0.0f : left[nearest[i]];
    }
    r_keep->resize(outline.size());
  }
  /* Where the line shown has them, and how big. */
  std::vector<float> scales(stamps.size(), 1.0f);
  for (size_t i = 0; laid.carried && i < stamps.size() && i < laid.at.size(); i++) {
    float2 pos(stamps[i].x, stamps[i].y);
    float turn = 0.0f;
    stamp_carried(laid, laid.at[i], pos, turn, scales[i]);
    stamps[i].x = pos.x;
    stamps[i].y = pos.y;
  }
  /* Each place's stamp: the nearest, looked for near the last one first (the outline runs along the stamps), and
   * along the whole line where none there is close. */
  const auto dist2 = [&](const float2 q, const TracedStamp &s) {
    const float dx = s.x * ps - q.x, dy = s.y * ps - q.y;
    return dx * dx + dy * dy;
  };
  /* A stamp under a pixel is laid a pixel round, its paint cut to its share (make_stamp): an outline has no paint to
   * cut, so it is as narrow as that share, to nothing where the line is, but no narrower than Minimum Width. */
  const float sub = SUB_PIXEL_RADIUS * 1.0001f;
  const float least = 0.5f * std::clamp(brush.min_width, 0.0f, BRUSH_MIN_WIDTH_MOST) * doc_pixel;
  const int count = int(stamps.size());
  const int window = 64;
  r_radii.resize(outline.size());
  /* Those laid on a hidden edge don't show, and may be another width beside one that does (where a sub shape's own line
   * takes over from its parent's). */
  std::vector<char> hidden(stamps.size(), 0);
  for (size_t i = 0; i < stamps.size() && i < laid.at.size(); i++) {
    const int on = laid.at[i].piece;
    hidden[i] = on >= 0 && on < int(laid.now.visible.size()) && !laid.now.visible[size_t(on)];
  }
  /* (The shown ones by where the line goes hidden: a place there may be nearest one of the others.) */
  std::vector<int> turns;
  const bool any_hidden = std::find(hidden.begin(), hidden.end(), 1) != hidden.end();
  for (int i = 0; any_hidden && i < count; i++) {
    for (int k = i - window; !hidden[size_t(i)] && k <= i + window; k++) {
      if (hidden[size_t((k % count + count) % count)]) {
        turns.push_back(i);
        break;
      }
    }
  }
  int last = -1, last_shown = -1;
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
    /* Not close: farther than the stamps there are from each other. A line folded onto itself (one Inside and wider than
     * its shape, along the shape's middle) leads the search back along the other side, and at the corner it was far off,
     * as wide there as somewhere else. */
    if (best >= 0) {
      const auto apart2 = [&](int i) {
        return dist2(float2(stamps[size_t(i)].x * ps, stamps[size_t(i)].y * ps), stamps[size_t(best)]);
      };
      const float near = std::sqrt(std::max(best > 0 ? apart2(best - 1) : 0.0f, best + 1 < count ? apart2(best + 1) : 0.0f));
      best = best_d > (near + ps) * (near + ps) ? -1 : best;
    }
    if (best < 0) {
      /* (From the start: the one just turned down may be the nearest there is, and is then the one.) */
      best_d = std::numeric_limits<float>::infinity();
      for (int i = 0; i < count; i++) {
        const float d = dist2(q, stamps[size_t(i)]);
        if (d < best_d) {
          best_d = d;
          best = i;
        }
      }
    }
    if (hidden[size_t(best)] && !turns.empty()) {
      int shown = -1;
      float shown_d = std::numeric_limits<float>::infinity();
      const auto look = [&](int i) {
        if (const float d = hidden[size_t(i)] ? shown_d : dist2(q, stamps[size_t(i)]); d < shown_d) {
          shown_d = d;
          shown = i;
        }
      };
      std::for_each(turns.begin(), turns.end(), look);
      shown = shown < 0 ? turns[0] : shown;
      for (int i = std::max(0, last_shown - window); last_shown >= 0 && i < std::min(count, last_shown + window); i++) {
        look(i);
      }
      /* (None as near as they are to each other: the place is on a hidden edge itself.) */
      const TracedStamp &s = stamps[size_t(shown)], &next = stamps[size_t(shown + 1 < count ? shown + 1 : shown)],
                        &before = stamps[size_t(std::max(shown - 1, 0))];
      const float2 at(s.x * ps, s.y * ps);
      const float near = std::sqrt(std::max(dist2(at, next), dist2(at, before))) + ps;
      best = shown_d <= near * near ? shown : best;
    }
    last = best;
    last_shown = hidden[size_t(best)] ? last_shown : best;
    const TracedStamp &s = stamps[size_t(best)];
    /* As wide as it is seen: its edge's fade is centred on the stamps' edge. */
    float r = std::max(s.rx, s.ry);
    if (r <= sub) {
      r *= std::clamp(s.amount, 0.0f, 1.0f);
    }
    r_radii[k] = std::max(r * scales[size_t(best)] * ps, least) / (width * 0.5f);
    if (!keep.empty()) {
      (*r_keep)[k] = keep[size_t(best)];
    }
  }
  return true;
}

bool brush_paints_by_stamps(const BrushSettings &settings)
{
  /* Not for mixing: a vector line never mixes (traced_line_paint). */
  return settings.blend != int(BrushBlend::Erase) &&
         (brush_water_edge_on_vector(settings) || !settings.dual.tip.empty() || settings.stay_inside_line_art);
}

int brush_paint_cells(const BrushSettings &settings, float width, float ps)
{
  /* A Stretched tip's strip is always painted whole. */
  if (settings.paint_detail == int(BrushDetail::Full) || (settings.ribbon && settings.name != BRUSH_ROUND_TIP)) {
    return 1;
  }
  if (settings.paint_detail == int(BrushDetail::Half)) {
    return 2;
  }
  if (settings.paint_detail == int(BrushDetail::Quarter)) {
    return 4;
  }
  /* The brush's tip or a brush layer's, whichever costs most. */
  const Brush *brush = brush_find(settings.name);
  ps = std::max(ps, 1e-9f);
  double cost = brush ? paint_cost(settings, width / ps, ps, brush_tip_images(*brush, settings).size()) : 0.0;
  for (const TracedLayer &layer : traced_layers_of(settings)) {
    const BrushSettings &tip = *layer.settings;
    const float share = tip.layer_scale >= 0.0f     ? tip.layer_scale
                        : settings.draw_size > 0.0f ? tip.draw_size / settings.draw_size
                                                    : 0.5f;
    const float own = tip.layer_size_scales ? width * share : std::max(tip.draw_size, 0.0f);
    cost = std::max(cost, paint_cost(tip, own / ps, ps, layer.images->size()));
  }
  return cost > PAINT_COST_QUARTER ? 4 : cost > PAINT_COST_HALF ? 2 : 1;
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
    /* And as wide there as the next one starts. */
    a.end_wide = (b.slice_axis == 1 ? b.rx : b.ry) / std::max(a.slice_axis == 1 ? a.rx : a.ry, 1e-6f);
  }
  /* A line's last whole slice ends as if another came after it. */
  if (!out.empty() && !round && out.back().slice_axis >= 0 && srcs.back() + 1 == made.size() && made.back().end_set == 1) {
    TracedStamp &a = out.back();
    const float2 end = whole_slice_end(made.back(), a.angle, a.slice_axis == 1 ? a.ry : a.rx, a.end_dir);
    a.end_x = a.x + end.x;
    a.end_y = a.y + end.y;
    a.end_set = 1;
    a.end_wide = 1.0f;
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
  int cells = 1;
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
                         int boil = -1, TracedLineMemo *line_memo = nullptr)
{
  in.layers = traced_layers_of(settings);
  for (TracedLayer &l : in.layers) {
    OANIM_PROFILE("traced_paint_layer_stamps");
    const LinePieces &on = laid.laid_on();
    std::vector<TracedStamp> stamps;
    std::vector<StampAt> at;
    /* Its own maker for what Fade In and Draw Into Gaps add (the brush's made them in the brush's pictures). */
    std::unique_ptr<Maker> maker;
    const Place first = on.pieces.empty() ? Place() : on.pieces[0].a;
    const bool whole = !line_memo || l.settings->ribbon || laid.from != int(BrushAnimFrom::Start);
    if (whole) {
      layer_stamps_on(on.pieces, first, settings, l, laid.half / ps, main, sub, ps, seed, stamps, &at, laid.from,
                      laid.maker ? &maker : nullptr, boil);
    }
    else {
      /* A line being drawn: its layers' stamps laid on from the first piece that isn't as it was, as the brush's own
       * are (line_laid_stamps). Laid whole each frame, a layer of small close stamps took longer than its paint. */
      std::lock_guard<std::mutex> lock(line_memo->mutex);
      if (line_memo->layers.size() <= size_t(l.index)) {
        line_memo->layers.resize(size_t(l.index) + 1);
      }
      MemoLine &line = line_memo->layers[size_t(l.index)];
      std::vector<float> key = pieces_key(
          on.pieces, {ps, laid.half, main.r, main.g, main.b, sub.r, sub.g, sub.b, sub.a, open_end ? 1.0f : 0.0f, main.a});
      line.resume.from = line.seed == seed && line.settings == settings ? int(memo_pieces_same(line, key)) : 0;
      stamps = std::move(line.stamps);
      at = std::move(line.at);
      layer_stamps_on(on.pieces, first, settings, l, laid.half / ps, main, sub, ps, seed, stamps, &at, laid.from,
                      laid.maker ? &maker : nullptr, boil, false, &line.resume);
      line.valid = true;
      line.key = std::move(key);
      line.seed = seed;
      line.settings = settings;
      line.stamps = stamps;
      line.at = at;
    }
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
  in.cells = brush_paint_cells(settings, 2.0f * laid.half, ps);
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
                      kept->area == area && kept->cells == in.cells && (!in.mix || same_picture(kept->under, under));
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
      kept->cells = in.cells;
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

/* The stamps of a line's picture that reach past its flat ends (stamps_end_flat), as painted (pixels). */
struct FlatEndStamp {
  size_t at = 0;  // among those painted
  float2 middle{0.0f, 0.0f};
  float r = 0.0f;
  /* How far past an end a place `d` from the middle is, for each end it reaches past: x + y d.x + z d.y. */
  struct Past {
    float from = 0.0f, by_x = 0.0f, by_y = 0.0f;
  } past[2];
  int ends = 0;
};
static std::vector<FlatEndStamp> flat_end_stamps(const LineLaid &laid, const BrushSettings &settings, float ps,
                                                 const BrushCut *cut, int boil, uint32_t seed, size_t images)
{
  std::vector<FlatEndStamp> out;
  const std::vector<char> &joined = laid.now.joined;
  if (!brush_round_plain(settings) || std::find(joined.begin(), joined.end(), char(1)) == joined.end()) {
    return out;
  }
  /* The stamps as stamps_carried puts them, each as the square the graphics card's would be. */
  std::vector<Shown> shown;
  std::vector<TracedStamp> more;
  stamps_shown(laid, settings, settings, laid.stamps, laid.at, boil, seed, images, shown, &more, laid.maker.get());
  std::vector<TracedStamp> stamps = laid.stamps;
  stamps.insert(stamps.end(), more.begin(), more.end());
  const std::vector<float> keep = stamps_cut(laid, settings, ps, cut, stamps, shown);
  std::vector<BrushVertex> squares(shown.size() * 6);
  std::vector<char> laid_down(shown.size(), 0);
  for (size_t i = 0; i < shown.size(); i++) {
    if (keep[i] <= 0.0f || !shown[i].shows) {
      continue;
    }
    laid_down[i] = 1;
    const float r = std::max(stamps[shown[i].src].rx * shown[i].scale * keep[i], 1e-3f);
    const float2 p = shown[i].pos * ps;
    const float h = r * ps;
    BrushVertex *v = &squares[i * 6];
    const float2 corners[6] = {{-h, h}, {h, h}, {h, -h}, {-h, h}, {h, -h}, {-h, -h}};
    for (int c = 0; c < 6; c++) {
      v[c].x = p.x + corners[c].x;
      v[c].y = p.y + corners[c].y;
      v[c].tip_rx = r;
    }
  }
  stamps_end_flat(laid, shown, ps, [&](size_t i) { return laid_down[i] ? &squares[i * 6] : nullptr; });
  size_t at = 0;
  for (size_t i = 0; i < shown.size(); i++) {
    if (!laid_down[i]) {
      continue;
    }
    const BrushVertex *v = &squares[i * 6];
    if (v[0].gd < 0.0f) {
      FlatEndStamp s;
      s.at = at;
      s.middle = shown[i].pos;
      s.r = v[0].tip_rx;
      for (float BrushVertex::*g : {&BrushVertex::gx, &BrushVertex::gy}) {
        if (v[0].*g > -1e5f) {
          s.past[s.ends++] = {(v[0].*g + v[2].*g) * 0.5f / ps, (v[1].*g - v[0].*g) * 0.5f / (s.r * ps),
                              (v[1].*g - v[2].*g) * 0.5f / (s.r * ps)};
        }
      }
      out.push_back(s);
    }
    at++;
  }
  return out;
}

/* `r_line`'s flat ends: where the stamps reaching past one (`ends`) lie past it, the line as painted `without` them, the
 * end's edge a pixel's fade, as the brush shader leaves it. */
static void flat_ends_leave(const std::vector<FlatEndStamp> &ends, const RasterImage &without, RasterImage &r_line)
{
  for (auto &[key, tile] : r_line.tiles) {
    const float left = float(raster_tile_x(key)) * float(T), bottom = float(raster_tile_y(key)) * float(T);
    std::vector<float> keeps;
    for (const FlatEndStamp &s : ends) {
      const float reach = s.r + 0.5f * BRUSH_EDGE_MOST + 1.0f;
      const int x0 = std::max(int(std::floor(s.middle.x - reach - left)), 0),
                x1 = std::min(int(std::ceil(s.middle.x + reach - left)), int(T)),
                y0 = std::max(int(std::floor(s.middle.y - reach - bottom)), 0),
                y1 = std::min(int(std::ceil(s.middle.y + reach - bottom)), int(T));
      for (int y = y0; y < y1; y++) {
        for (int x = x0; x < x1; x++) {
          const float2 d = float2(left + float(x) + 0.5f, bottom + float(y) + 0.5f) - s.middle;
          if (dot(d, d) > reach * reach) {
            continue;
          }
          float keep = 1.0f;
          for (int k = 0; k < s.ends; k++) {
            keep *= std::clamp(0.5f - (s.past[k].from + s.past[k].by_x * d.x + s.past[k].by_y * d.y), 0.0f, 1.0f);
          }
          if (keep < 1.0f) {
            keeps.resize(size_t(T) * T, 1.0f);
            float &now = keeps[size_t(y) * T + size_t(x)];
            now = std::min(now, keep);
          }
        }
      }
    }
    if (keeps.empty()) {
      continue;
    }
    const auto under = without.tiles.find(key);
    std::vector<uint16_t> halves(tile->rgba.begin(), tile->rgba.end());
    for (size_t i = 0; i < keeps.size(); i++) {
      for (size_t c = 0; keeps[i] < 1.0f && c < 4; c++) {
        const float less = under != without.tiles.end() ? raster_float(under->second->rgba[i * 4 + c]) : 0.0f;
        halves[i * 4 + c] = raster_half(less + (raster_float(halves[i * 4 + c]) - less) * keeps[i]);
      }
    }
    tile = raster_tile_from_halves(std::move(halves));
  }
  std::erase_if(r_line.tiles, [](const auto &item) { return !item.second; });
}

bool traced_line_paint(const VectorDrawing &shown, const Shape &shown_shape, const VectorDrawing *rest,
                       const Shape *rest_shape, const BrushSettings &brush_settings, Color main, Color sub, float ps,
                       uint32_t seed, bool open_end, const RasterImage &under, RasterImage &r_line,
                       std::shared_ptr<const LineArtWalls> line_art, const BrushCut *cut, TracedLineMemo *line_memo,
                       TracedPaintMemo *paint_memo, bool paint_memo_keep, int boil)
{
  OANIM_PROFILE("traced_line_paint");
  /* A water edge kept to raster layers is left out, where the line is painted for its brush layers or line art. */
  BrushSettings edgeless;
  const bool leave_edge = brush_settings.water_edge && !brush_settings.water_edge_vector;
  if (leave_edge) {
    edgeless = brush_settings;
    edgeless.water_edge = false;
  }
  const BrushSettings &settings = leave_edge ? edgeless : brush_settings;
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
  {
    OANIM_PROFILE("traced_paint_laid");
    if (!line_laid(shown, shown_shape, rest, rest_shape, joint_laid_settings(settings, shown, shown_shape, cut), images, main,
                   sub, ps, seed, open_end, laid, line_memo, boil))
    {
      return true;
    }
  }
  TracedPaintIn in{settings, *brush, images};
  {
    OANIM_PROFILE("traced_paint_carried");
    stamps_carried(laid, settings, settings, laid.stamps, laid.at, in.stamps, ps, cut, boil, seed, images.size(),
                   laid.maker.get());
  }
  const std::vector<FlatEndStamp> ends = flat_end_stamps(laid, settings, ps, cut, boil, seed, images.size());
  RasterImage without;
  if (!ends.empty()) {
    /* Painted without the stamps that reach past its flat ends too, for what is left past them. */
    TracedPaintIn fewer{settings, *brush, images};
    size_t next = 0;
    for (size_t i = 0; i < in.stamps.size(); i++) {
      if (next < ends.size() && ends[next].at == i) {
        next++;
        continue;
      }
      fewer.stamps.push_back(in.stamps[i]);
    }
    without.pixel_size = ps;
    line_picture(laid, fewer, settings, main, sub, ps, seed, open_end, under, without, line_art, cut, nullptr, false, boil);
  }
  const bool painted = line_picture(laid, in, settings, main, sub, ps, seed, open_end, under, r_line, line_art, cut,
                                    paint_memo, paint_memo_keep, boil, line_memo);
  if (!ends.empty()) {
    flat_ends_leave(ends, without, r_line);
  }
  return painted;
}

bool traced_line_mask(const VectorDrawing &shown, const Shape &shown_shape, const VectorDrawing *rest,
                      const Shape *rest_shape, const BrushSettings &brush, float ps, uint32_t seed, float grow,
                      float least, int boil, RasterImage &r_mask)
{
  OANIM_PROFILE("traced_line_mask");
  r_mask.tiles.clear();
  const Brush *tip = brush_find(brush.name);
  if (!tip) {
    return false;
  }
  const std::vector<BrushImage> &images = brush_tip_images(*tip, brush);
  if (images.empty()) {
    return false;
  }
  ps = std::max(ps, 1e-9f);
  r_mask.pixel_size = ps;
  const Color white{1.0f, 1.0f, 1.0f, 1.0f};
  LineLaid laid;
  if (!line_laid(shown, shown_shape, rest, rest_shape, brush, images, white, white, ps, seed, false, laid, nullptr, boil)) {
    return true;
  }
  /* Laid by the brush, painted as a Light Glaze of its tip alone: each pixel the strongest stamp's there. */
  BrushSettings alone = brush;
  alone.rendering = int(BrushRendering::LightGlaze);
  alone.blend = int(BrushBlend::Normal);
  alone.dual.tip.clear();
  alone.grain = false;
  alone.water_edge = false;
  alone.stay_inside_line_art = false;
  alone.paint_detail = int(BrushDetail::Full);
  TracedPaintIn in{alone, *tip, images};
  stamps_carried(laid, brush, brush, laid.stamps, laid.at, in.stamps, ps, nullptr, boil, seed, images.size(),
                 laid.maker.get());
  for (TracedStamp &s : in.stamps) {
    if (grow != 0.0f) {
      /* (A Stretched tip's slices run on into each other along the line: grown across it alone.) */
      s.rx = s.slice_axis == 0 ? s.rx : std::max(s.rx + grow / ps, 0.0f);
      s.ry = s.slice_axis == 1 ? s.ry : std::max(s.ry + grow / ps, 0.0f);
    }
  }
  std::erase_if(in.stamps, [](const TracedStamp &s) { return s.rx <= 0.0f || s.ry <= 0.0f; });
  RasterImage under, painted;
  under.pixel_size = painted.pixel_size = ps;
  line_picture(laid, in, alone, white, white, ps, seed, false, under, painted, nullptr, nullptr, nullptr, false, boil);
  const uint16_t one = raster_half(1.0f);
  for (const auto &[key, tile] : painted.tiles) {
    std::vector<uint16_t> halves(tile->rgba.size(), 0);
    for (size_t i = 0; i < halves.size(); i += 4) {
      if (raster_float(tile->rgba[i + 3]) >= least) {
        std::fill_n(halves.begin() + std::ptrdiff_t(i), 4, one);
      }
    }
    if (RasterTilePtr made = raster_tile_from_halves(std::move(halves))) {
      r_mask.tiles[key] = std::move(made);
    }
  }
  return true;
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
