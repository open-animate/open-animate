#include "anim/channel.hh"

#include <algorithm>
#include <atomic>
#include <bit>
#include <cmath>
#include <cstring>
#include <functional>
#include <limits>
#include <type_traits>

namespace oanim {

static constexpr const char *INTERP_IDS[INTERP_COUNT] = {"LINEAR", "SMOOTH", "EASE_IN_OUT", "EASE_IN", "EASE_OUT",
                                                         "STEP",   "BEZIER", "BACK",        "BOUNCE",  "ELASTIC",
                                                         "NOISY",  "CYCLE",  "POSE",        "CUSTOM"};
static constexpr const char *INTERP_NAMES[INTERP_COUNT] = {
    "Linear", "Smooth", "Ease In/Out", "Ease In", "Ease Out", "Step", "Bezier",
    "Back",   "Bounce", "Elastic",     "Noisy",   "Cycle",    "Pose",     "Custom"};

const char *key_type_identifier(KeyType type)
{
  return type == KeyType::Breakdown ? "BREAKDOWN" : "KEYFRAME";
}

const char *key_type_name(KeyType type)
{
  return type == KeyType::Breakdown ? "Breakdown" : "Key";
}

bool key_type_from_identifier(const std::string &identifier, KeyType *r_type)
{
  if (identifier == "KEYFRAME" || identifier == "BREAKDOWN") {
    *r_type = identifier == "BREAKDOWN" ? KeyType::Breakdown : KeyType::Key;
    return true;
  }
  return false;
}

const char *interp_identifier(Interp interp)
{
  return INTERP_IDS[int(interp)];
}

const char *interp_name(Interp interp)
{
  return INTERP_NAMES[int(interp)];
}

bool interp_from_identifier(const std::string &identifier, Interp *r_interp)
{
  for (int i = 0; i < INTERP_COUNT; i++) {
    if (identifier == INTERP_IDS[i]) {
      *r_interp = Interp(i);
      return true;
    }
  }
  return false;
}

static constexpr const char *EASE_IDS[EASE_COUNT] = {"SINE", "QUAD", "CUBIC", "QUART", "QUINT", "EXPO", "CIRC"};
static constexpr const char *EASE_NAMES[EASE_COUNT] = {"Gentle (Sine)", "Quad",          "Cubic", "Quart",
                                                       "Quint",         "Strong (Expo)", "Circ"};

const char *ease_identifier(Ease ease)
{
  return EASE_IDS[int(ease)];
}

const char *ease_name(Ease ease)
{
  return EASE_NAMES[int(ease)];
}

bool ease_from_identifier(const std::string &identifier, Ease *r_ease)
{
  for (int i = 0; i < EASE_COUNT; i++) {
    if (identifier == EASE_IDS[i]) {
      *r_ease = Ease(i);
      return true;
    }
  }
  return false;
}

NewKeySettings &new_key_settings()
{
  static NewKeySettings settings;
  return settings;
}

NewKeysPlain::NewKeysPlain(bool on) : on_(on), was_(new_key_settings())
{
  if (on_) {
    NewKeySettings &now = new_key_settings();
    now.copy_previous = false;
    now.settings.hold = KeySettings().hold;
    now.settings.interval = KeySettings().interval;
    if (now.settings.interp == Interp::Cycle) {
      now.settings.interp = KeySettings().interp;
    }
  }
}

NewKeysPlain::~NewKeysPlain()
{
  if (on_) {
    new_key_settings() = was_;
  }
}

static thread_local bool g_setup_keys_plain = false;

SetupKeysPlain::SetupKeysPlain(bool on) : was_(g_setup_keys_plain)
{
  g_setup_keys_plain = on;
}

SetupKeysPlain::~SetupKeysPlain()
{
  g_setup_keys_plain = was_;
}

static bool g_stepped_preview = false;

bool &new_keys_corners()
{
  static bool on = true;
  return on;
}

bool stepped_preview()
{
  return g_stepped_preview;
}

void stepped_preview_set(bool on)
{
  g_stepped_preview = on;
}

/* --- Easing curves, 0..1 -> 0..1 (Robert Penner's ease-out forms). --------------- */

/* Slowing into the end (Penner's "out" form) at each strength. */
static float ease_slowing(Ease ease, float t)
{
  const float u = 1.0f - t;
  switch (ease) {
    case Ease::Sine:
      return std::sin(t * PI * 0.5f);
    case Ease::Quad:
      return 1.0f - u * u;
    case Ease::Cubic:
      return 1.0f - u * u * u;
    case Ease::Quart:
      return 1.0f - u * u * u * u;
    case Ease::Quint:
      return 1.0f - u * u * u * u * u;
    case Ease::Expo:
      return t >= 1.0f ? 1.0f : 1.0f - std::pow(2.0f, -10.0f * t);
    case Ease::Circ:
      return std::sqrt(std::max(0.0f, 1.0f - u * u));
  }
  return t;
}

static float ease_back(float t, float overshoot)
{
  t -= 1.0f;
  return t * t * ((overshoot + 1.0f) * t + overshoot) + 1.0f;
}

static float ease_bounce(float t)
{
  if (t < 1.0f / 2.75f) {
    return 7.5625f * t * t;
  }
  if (t < 2.0f / 2.75f) {
    t -= 1.5f / 2.75f;
    return 7.5625f * t * t + 0.75f;
  }
  if (t < 2.5f / 2.75f) {
    t -= 2.25f / 2.75f;
    return 7.5625f * t * t + 0.9375f;
  }
  t -= 2.625f / 2.75f;
  return 7.5625f * t * t + 0.984375f;
}

static float ease_elastic(float t, float amplitude, float period)
{
  if (t <= 0.0f || t >= 1.0f) {
    return t <= 0.0f ? 0.0f : 1.0f;
  }
  period = std::max(period, 0.02f);
  /* Penner's elastic out: below 1 the swing can't reach past the move, so it is the move. */
  float s = period / 4.0f;
  if (amplitude < 1.0f) {
    amplitude = 1.0f;
  }
  else {
    s = period / (2.0f * PI) * std::asin(1.0f / amplitude);
  }
  return amplitude * std::pow(2.0f, -10.0f * t) * std::sin((t - s) * (2.0f * PI) / period) + 1.0f;
}

/* Ease In slows into this key, Ease Out slows away from the one before. */
static float ease_shaped(Interp interp, Ease ease, float t)
{
  switch (interp) {
    case Interp::EaseIn:
      return ease_slowing(ease, t);
    case Interp::EaseOut:
      return 1.0f - ease_slowing(ease, 1.0f - t);
    default:
      return t < 0.5f ? 0.5f - 0.5f * ease_slowing(ease, 1.0f - 2.0f * t)
                      : 0.5f + 0.5f * ease_slowing(ease, 2.0f * t - 1.0f);
  }
}

BezierHandles bezier_clamped(const BezierHandles &h)
{
  return {std::clamp(h[0], 0.0f, 1.0f), std::clamp(h[1], -2.0f, 3.0f), std::clamp(h[2], 0.0f, 1.0f),
          std::clamp(h[3], -2.0f, 3.0f)};
}

/* One coordinate of a cubic Bezier from 0 to 1 with control values c1, c2, at parameter s. */
static float bezier_1d(float c1, float c2, float s)
{
  const float u = 1.0f - s;
  return 3.0f * u * u * s * c1 + 3.0f * u * s * s * c2 + s * s * s;
}

/* The curve's parameter where its time is `t`: with both handle times in 0..1 time only goes forward, so halving
 * finds it. */
static float bezier_param(float x1, float x2, float t)
{
  float lo = 0.0f, hi = 1.0f;
  for (int i = 0; i < 24; i++) {
    const float mid = (lo + hi) * 0.5f;
    (bezier_1d(x1, x2, mid) < t ? lo : hi) = mid;
  }
  return (lo + hi) * 0.5f;
}

float bezier_ease(const BezierHandles &handles, float t)
{
  const BezierHandles h = bezier_clamped(handles);
  t = std::clamp(t, 0.0f, 1.0f);
  if (t <= 0.0f || t >= 1.0f) {
    return t;
  }
  return bezier_1d(h[1], h[3], bezier_param(h[0], h[2], t));
}

bool interp_bezier_fit(const KeySettings &s, BezierHandles &r_handles)
{
  switch (s.interp) {
    case Interp::Bezier:
      r_handles = bezier_clamped(s.bezier);
      return true;
    case Interp::Linear:
      r_handles = BEZIER_EVEN;
      return true;
    case Interp::Smooth:
      /* 3t^2 - 2t^3 exactly. */
      r_handles = {1.0f / 3.0f, 0.0f, 2.0f / 3.0f, 1.0f};
      return true;
    case Interp::EaseIn:
    case Interp::EaseOut:
    case Interp::EaseInOut:
    case Interp::Back:
      break;
    default:
      return false;
  }
  /* For each pair of handle times the progress is linear in the two handle heights, so those come from least
   * squares; the times are searched on a grid. */
  constexpr int SAMPLES = 32, GRID = 20;
  float best = 1e30f;
  for (int i = 0; i <= GRID; i++) {
    for (int j = 0; j <= GRID; j++) {
      const float x1 = float(i) / GRID, x2 = float(j) / GRID;
      float a11 = 0, a12 = 0, a22 = 0, b1 = 0, b2 = 0;
      float ts[SAMPLES], p1[SAMPLES], p2[SAMPLES], r[SAMPLES];
      for (int k = 0; k < SAMPLES; k++) {
        const float t = (float(k) + 0.5f) / SAMPLES;
        const float u = bezier_param(x1, x2, t), v = 1.0f - u;
        ts[k] = t;
        p1[k] = 3.0f * v * v * u;
        p2[k] = 3.0f * v * u * u;
        r[k] = interp_curve(s, t) - u * u * u;
        a11 += p1[k] * p1[k];
        a12 += p1[k] * p2[k];
        a22 += p2[k] * p2[k];
        b1 += p1[k] * r[k];
        b2 += p2[k] * r[k];
      }
      const float det = a11 * a22 - a12 * a12;
      if (std::fabs(det) < 1e-9f) {
        continue;
      }
      const float y1 = std::clamp((b1 * a22 - b2 * a12) / det, -2.0f, 3.0f);
      const float y2 = std::clamp((a11 * b2 - a12 * b1) / det, -2.0f, 3.0f);
      float err = 0.0f;
      for (int k = 0; k < SAMPLES; k++) {
        const float e = p1[k] * y1 + p2[k] * y2 - r[k];
        err += e * e;
      }
      if (err < best) {
        best = err;
        r_handles = {x1, y1, x2, y2};
      }
    }
  }
  return best < 1e29f;
}

float interp_curve(const KeySettings &s, float t)
{
  t = std::clamp(t, 0.0f, 1.0f);
  switch (s.interp) {
    case Interp::Step:
    case Interp::Pose:
      return t >= 1.0f ? 1.0f : 0.0f;
    case Interp::Linear:
    case Interp::Noisy:
    case Interp::Custom:
      return t;
    case Interp::EaseIn:
    case Interp::EaseOut:
    case Interp::EaseInOut:
      return ease_shaped(s.interp, s.ease, t);
    case Interp::Back:
      return ease_back(t, s.overshoot);
    case Interp::Bounce:
      return ease_bounce(t);
    case Interp::Elastic:
      return ease_elastic(t, s.elastic_amplitude, s.elastic_period);
    case Interp::Cycle:
      /* Back to the start and again: a saw. */
      return t < 0.5f ? t * 2.0f : (t - 0.5f) * 2.0f;
    case Interp::Bezier:
      return bezier_ease(s.bezier, t);
    case Interp::Smooth:
      break;
  }
  return t * t * (3.0f - 2.0f * t);
}

/* Smooth noise, -1..1, from a hash at whole numbers. */
static float noise1(uint32_t seed, float x)
{
  const auto hash = [](uint32_t v) {
    v ^= v >> 16;
    v *= 0x7feb352dU;
    v ^= v >> 15;
    v *= 0x846ca68bU;
    v ^= v >> 16;
    return float(v & 0xffffff) / float(0x800000) - 1.0f;
  };
  const float f = std::floor(x);
  const float t = x - f;
  const uint32_t i = uint32_t(int32_t(f));
  const float a = hash(seed ^ (i * 2654435761U)), b = hash(seed ^ ((i + 1) * 2654435761U));
  const float s = t * t * (3.0f - 2.0f * t);
  return a + (b - a) * s;
}

static float noise_of(float /*value*/, const Key<float> &key, float frame)
{
  return key.noise_amplitude * noise1(0x51ed270bU, frame * key.noise_frequency);
}

static float2 noise_of(float2 /*value*/, const Key<float2> &key, float frame)
{
  return {key.noise_amplitude * noise1(0x51ed270bU, frame * key.noise_frequency),
          key.noise_amplitude * noise1(0x2f6b3c1dU, frame * key.noise_frequency)};
}

/* The slope at a key from its neighbours' values and frame gaps (an auto-clamped
 * handle): flat at a peak, valley or plateau, else the neighbours' line, limited so the curve
 * can't overshoot either side (Fritsch-Carlson). */
static float clamped_slope(float vp, float v, float vn, float dp, float dn, bool has_prev, bool has_next)
{
  if (!has_prev && !has_next) {
    return 0.0f;
  }
  if (!has_prev) {
    return dn > 0.0f ? (vn - v) / dn : 0.0f;
  }
  if (!has_next) {
    return dp > 0.0f ? (v - vp) / dp : 0.0f;
  }
  const float d0 = dp > 0.0f ? (v - vp) / dp : 0.0f;
  const float d1 = dn > 0.0f ? (vn - v) / dn : 0.0f;
  if (d0 * d1 <= 0.0f) {
    return 0.0f;
  }
  const float m = (dp + dn) > 0.0f ? (vn - vp) / (dp + dn) : 0.0f;
  const float limit = 3.0f * std::min(std::fabs(d0), std::fabs(d1));
  return std::clamp(m, -limit, limit);
}

static void for_each_component(float &r, float v, float vp, float vn,
                               const std::function<void(float &, float, float, float)> &f)
{
  f(r, v, vp, vn);
}

static void for_each_component(float2 &r, float2 v, float2 vp, float2 vn,
                               const std::function<void(float &, float, float, float)> &f)
{
  f(r.x, v.x, vp.x, vn.x);
  f(r.y, v.y, vp.y, vn.y);
}

static void keys_changed();

/* Smooth's slope at key `i` (value per frame), from its neighbours. */
template<typename T> static T key_slope(const std::vector<Key<T>> &keys, int i)
{
  const int n = int(keys.size());
  const bool has_prev = i > 0, has_next = i + 1 < n;
  T m{};
  for_each_component(m, keys[i].value, has_prev ? keys[i - 1].value : keys[i].value,
                     has_next ? keys[i + 1].value : keys[i].value, [&](float &r, float v, float vp, float vn) {
                       const float fp = has_prev ? float(keys[i - 1].frame) : 0.0f;
                       const float fn = has_next ? float(keys[i + 1].frame) : 0.0f;
                       const float f = float(keys[i].frame);
                       r = clamped_slope(vp, v, vn, f - fp, fn - f, has_prev, has_next);
                     });
  return m;
}

/* The frames a stretch from key `a` to key `b` moves over (after a's hold). */
template<typename T> static float stretch_span(const Key<T> &a, const Key<T> &b)
{
  return float(b.frame - std::min(a.frame + std::max(a.hold, 0), b.frame));
}

static Interp stretch_interp(Interp arriving)
{
  return arriving == Interp::Cycle ? Interp::Smooth : arriving;
}

/* Timed by the curve's own parameter, as Smooth's Hermite is. */
static bool interp_smooth(Interp interp)
{
  return interp == Interp::Smooth;
}

/* Shaped as Smooth (Auto handles from the slopes): Custom and Bezier go along the path Smooth makes, at their own
 * timing. */
static bool interp_smooth_shape(Interp interp)
{
  return interp_smooth(interp) || interp == Interp::Custom || interp == Interp::Bezier;
}

bool interp_path_smooth(Interp interp)
{
  return interp_smooth_shape(stretch_interp(interp));
}

void key_path_handles_freeze(std::vector<Key<float2>> &keys, size_t i)
{
  if (i >= keys.size() || keys[i].path_handles != PathHandles::Auto) {
    return;
  }
  /* A corner's too (its shape is straight whatever comes): what a Smooth stretch's timing is measured along stays. */
  float2 in, out;
  key_path_handles_ticked(keys, i, in, out);
  keys[i].path_in = in;
  keys[i].path_out = out;
  keys[i].path_handles = PathHandles::Broken;
  keys_changed();
}

void keys_ends_release(Channel<float2> &ch, const KeyEnds &was)
{
  if (!was.any) {
    return;
  }
  if (ch.keys.size() <= 1) {
    /* (The mainline's: keys deleted in an action leave it be.) */
    if (!ch.actions.contains("")) {
      ch.on_path = false;
    }
    if (ch.keys.empty()) {
      return;
    }
    Key<float2> &k = ch.keys.front();
    if (k.path_handles != PathHandles::Auto || !(k.path_in == float2{}) || !(k.path_out == float2{}) ||
        !(k.path_offset == float2{}) || !k.path_controls.empty())
    {
      k.path_handles = PathHandles::Auto;
      k.path_in = k.path_out = k.path_offset = float2{};
      k.path_controls.clear();
      k.path_control_handles.clear();
      keys_changed();
    }
    return;
  }
  Key<float2> &first = ch.keys.front(), &last = ch.keys.back();
  bool changed = false;
  if (first.frame != was.first) {
    if (first.path_handles != PathHandles::Auto) {
      first.path_in = -first.path_out;
      first.path_handles = PathHandles::Aligned;
      changed = true;
    }
    if (!first.path_controls.empty()) {
      first.path_controls.clear();
      first.path_control_handles.clear();
      changed = true;
    }
  }
  if (last.frame != was.last && last.path_handles != PathHandles::Auto) {
    last.path_out = -last.path_in;
    last.path_handles = PathHandles::Aligned;
    changed = true;
  }
  if (changed) {
    keys_changed();
  }
}

template<typename T> void key_speeds_set(std::vector<Key<T>> &keys, size_t i, const std::vector<float> &speeds)
{
  /* Speeds its own curve already plays keep that curve: fitting it again would move every dot by a hair each time,
   * adding up over edits that change nothing (a dot slid to where it is, a spacing scaled by 1). */
  if (i < keys.size() && keys[i].interp == Interp::Custom && speeds.size() >= 2) {
    const int n = int(speeds.size());
    float total = 0.0f;
    for (const float v : speeds) {
      total += v;
    }
    if (std::abs(total) > 1e-9f) {
      const std::vector<float> has = timing_frame_progress(keys[i].timing, n);
      float u = 0.0f, off = 0.0f;
      for (int k = 1; k <= n; k++) {
        u += speeds[size_t(k - 1)] / total;
        off = std::max(off, std::abs(u - has[size_t(k)]));
      }
      if (off < TIMING_TOLERANCE * 0.05f) {
        return;
      }
    }
  }
  key_timing_set(keys, i, timing_from_speeds(speeds));
}
template void key_speeds_set(std::vector<Key<float>> &keys, size_t i, const std::vector<float> &speeds);
template void key_speeds_set(std::vector<Key<float2>> &keys, size_t i, const std::vector<float> &speeds);

template<typename T> void key_timing_set(std::vector<Key<T>> &keys, size_t i, TimingCurve curve)
{
  if (i >= keys.size()) {
    return;
  }
  keys[i].interp = Interp::Custom;
  keys[i].timing = std::move(curve);
  keys_changed();
}
template void key_timing_set(std::vector<Key<float>> &keys, size_t i, TimingCurve curve);
template void key_timing_set(std::vector<Key<float2>> &keys, size_t i, TimingCurve curve);

static void path_handles_all(const std::vector<Key<float2>> &keys, size_t i, float2 &r_in, float2 &r_out);

static void path_handles_of(const std::vector<Key<float2>> &keys, size_t i, float2 &r_in, float2 &r_out,
                            bool corners)
{
  path_handles_all(keys, i, r_in, r_out);
  if (corners && i < keys.size()) {
    /* A side whose stretch has Use Handles off has no length, so the path runs straight in or out there. */
    if (!keys[i].use_handles) {
      r_in = float2{0.0f, 0.0f};
    }
    if (i + 1 < keys.size() && !keys[i + 1].use_handles) {
      r_out = float2{0.0f, 0.0f};
    }
  }
}

static void path_handles_all(const std::vector<Key<float2>> &keys, size_t i, float2 &r_in, float2 &r_out)
{
  r_in = r_out = float2{0.0f, 0.0f};
  if (i >= keys.size()) {
    return;
  }
  const Key<float2> &k = keys[i];
  if (k.path_handles != PathHandles::Auto) {
    r_in = k.path_in;
    r_out = k.path_out;
    return;
  }
  if (i > 0) {
    const Key<float2> &a = keys[i - 1];
    r_in = interp_smooth_shape(stretch_interp(k.interp)) ? key_slope(keys, int(i)) * (-stretch_span(a, k) / 3.0f)
                                                    : (a.value - k.value) / 3.0f;
  }
  if (i + 1 < keys.size()) {
    const Key<float2> &b = keys[i + 1];
    r_out = interp_smooth_shape(stretch_interp(b.interp)) ? key_slope(keys, int(i)) * (stretch_span(k, b) / 3.0f)
                                                     : (b.value - k.value) / 3.0f;
  }
}

void key_path_handles(const std::vector<Key<float2>> &keys, size_t i, float2 &r_in, float2 &r_out)
{
  path_handles_of(keys, i, r_in, r_out, true);
}

void key_path_handles_ticked(const std::vector<Key<float2>> &keys, size_t i, float2 &r_in, float2 &r_out)
{
  path_handles_of(keys, i, r_in, r_out, false);
}

/* A key with Auto handles given handles of its own, smooth through it, Aligned: what turning Use Handles on next to it
 * starts from. */
static void key_handles_smooth_through(std::vector<Key<float2>> &keys, size_t i)
{
  Key<float2> &k = keys[i];
  {
    /* Smooth through the key: Smooth's slope there (each a third of its stretch's frames, as Auto's), whatever the
     * stretches' interpolation. */
    const bool has_prev = i > 0, has_next = i + 1 < keys.size();
    const float span_in = has_prev ? stretch_span(keys[i - 1], k) : 0.0f;
    const float span_out = has_next ? stretch_span(k, keys[i + 1]) : 0.0f;
    const float2 slope = key_slope(keys, int(i));
    float2 in = slope * (-span_in / 3.0f), out = slope * (span_out / 3.0f);
    if (length(in) + length(out) < 1e-9f) {
      /* Flat there (a turn back, the same place either side): along the line from the key before to the key after,
       * else toward the one there is, each a third of the way to its neighbour. */
      float2 dir{0.0f, 0.0f};
      if (has_prev && has_next) {
        dir = keys[i + 1].value - keys[i - 1].value;
      }
      if (length(dir) < 1e-9f && has_next) {
        dir = keys[i + 1].value - k.value;
      }
      if (length(dir) < 1e-9f && has_prev) {
        dir = k.value - keys[i - 1].value;
      }
      if (length(dir) > 1e-9f) {
        dir = dir / length(dir);
        in = has_prev ? dir * (-length(k.value - keys[i - 1].value) / 3.0f) : float2{0.0f, 0.0f};
        out = has_next ? dir * (length(keys[i + 1].value - k.value) / 3.0f) : float2{0.0f, 0.0f};
      }
    }
    k.path_in = in;
    k.path_out = out;
    k.path_handles = PathHandles::Aligned;
  }
}

bool key_use_handles_set(std::vector<Key<float2>> &keys, size_t i, bool on, bool start, bool end)
{
  if (i == 0 || i >= keys.size() || keys[i].use_handles == on) {
    return false;
  }
  /* A stretch with control points keeps it on: they shape it through their handles. */
  if (!on && !keys[i].path_controls.empty()) {
    return false;
  }
  keys[i].use_handles = on;
  if (on) {
    /* Its own key first: the key before's slope then is the one it always had. */
    if (end && keys[i].path_handles == PathHandles::Auto) {
      key_handles_smooth_through(keys, i);
    }
    if (start && keys[i - 1].path_handles == PathHandles::Auto) {
      key_handles_smooth_through(keys, i - 1);
    }
  }
  keys_changed();
  return true;
}

static float2 bezier(const float2 p[4], float t)
{
  const float s = 1.0f - t;
  return p[0] * (s * s * s) + p[1] * (3.0f * s * s * t) + p[2] * (3.0f * s * t * t) + p[3] * (t * t * t);
}

/* bezier_along's pieces, and the parameter `want` along them by length (`lengths` up to each piece's end). */
constexpr int ALONG_PIECES = 32;
static float bezier_parameter(const float2 p[4], const float *lengths, float want)
{
  constexpr int PIECES = ALONG_PIECES;
  int j = 1;
  while (j < PIECES && lengths[j] < want) {
    j++;
  }
  /* Inside the piece, the parameter whose straight distance from the piece's start is what's left: the parameter
   * isn't even along a piece where the handles crowd it, so a share of it would land off by up to 0.1% of the way. */
  const float need = want - lengths[j - 1];
  const float2 base = bezier(p, float(j - 1) / PIECES);
  float lo = float(j - 1) / PIECES, hi = float(j) / PIECES;
  for (int it = 0; it < 16; it++) {
    const float mid = 0.5f * (lo + hi);
    if (length(bezier(p, mid) - base) < need) {
      lo = mid;
    }
    else {
      hi = mid;
    }
  }
  return 0.5f * (lo + hi);
}

/* Where a stretch with handles is, `u` of the way along it by length (Linear moves at an even speed); past either end
 * (Back, Elastic) it carries on along the end's direction. */
static float2 bezier_along(const float2 p[4], float u)
{
  constexpr int PIECES = ALONG_PIECES;
  float lengths[PIECES + 1] = {0.0f};
  float2 prev = p[0];
  for (int j = 1; j <= PIECES; j++) {
    const float2 q = bezier(p, float(j) / PIECES);
    lengths[j] = lengths[j - 1] + length(q - prev);
    prev = q;
  }
  const float total = lengths[PIECES];
  if (total < 1e-9f) {
    return p[0];
  }
  const auto direction = [](float2 from, float2 to, float2 fallback) {
    const float2 d = to - from;
    const float l = length(d);
    return l > 1e-9f ? d / l : fallback;
  };
  const float2 chord = direction(p[0], p[3], float2{1.0f, 0.0f});
  /* A handle next to nothing (a flat Auto one is float noise) gives no way: the curve leaves toward the other. */
  const float tiny = 1e-4f * total;
  if (u <= 0.0f) {
    const float2 d = direction(p[0], length(p[1] - p[0]) > tiny ? p[1] : p[2], chord);
    return p[0] + d * (u * total);
  }
  if (u >= 1.0f) {
    const float2 d = direction(length(p[2] - p[3]) > tiny ? p[2] : p[1], p[3], chord);
    return p[3] + d * ((u - 1.0f) * total);
  }
  return bezier(p, bezier_parameter(p, lengths, u * total));
}

/* How far along a stretch's Bezier by length (as bezier_along measures it) its parameter `t` is. */
static float bezier_progress(const float2 p[4], float t)
{
  constexpr int PIECES = 32;
  float lengths[PIECES + 1] = {0.0f};
  float2 prev = p[0];
  for (int j = 1; j <= PIECES; j++) {
    const float2 q = bezier(p, float(j) / PIECES);
    lengths[j] = lengths[j - 1] + length(q - prev);
    prev = q;
  }
  const float total = lengths[PIECES];
  if (total < 1e-9f) {
    return t;
  }
  t = std::clamp(t, 0.0f, 1.0f);
  const int j = std::min(int(t * PIECES) + 1, PIECES);
  return (lengths[j - 1] + length(bezier(p, t) - bezier(p, float(j - 1) / PIECES))) / total;
}

bool channel_loops_on(const Channel<float2> &ch)
{
  if (ch.keys.size() < 2 || ch.keys.back().interp != Interp::Cycle) {
    return false;
  }
  return cycle_start(ch, ch.keys.back()) < ch.keys.back().frame;
}

bool channel_on_path(const Channel<float2> &ch)
{
  /* (With the mainline's keys put by, its keys are those of the action being edited.) */
  return ch.on_path && ch.keys.size() >= 2 && !ch.actions.contains("");
}

bool channel_on_path_at(const Channel<float2> &ch, int frame)
{
  frame = frame_number(frame);
  return channel_on_path(ch) && frame >= ch.keys.front().frame && frame <= ch.keys.back().frame;
}

float2 channel_path_offset_at(const Channel<float2> &ch, int frame)
{
  if (ch.keys.empty()) {
    return float2{0.0f, 0.0f};
  }
  if (frame <= ch.keys.front().frame) {
    return ch.keys.front().path_offset;
  }
  for (size_t i = 1; i < ch.keys.size(); i++) {
    const Key<float2> &a = ch.keys[i - 1], &b = ch.keys[i];
    if (frame <= b.frame) {
      const float w = b.frame > a.frame ? float(frame - a.frame) / float(b.frame - a.frame) : 1.0f;
      return a.path_offset + (b.path_offset - a.path_offset) * w;
    }
  }
  return ch.keys.back().path_offset;
}

/* The Bezier from `q.front()` to `q.back()` nearest the points between, by least squares (Schneider's: parameters by
 * the length along the points, then each moved to its nearest place on the curve and fitted again). The handles as
 * offsets from the ends; `r_t` each point's parameter. */
static void bezier_fit(const std::vector<float2> &q, float2 &r_out, float2 &r_in, std::vector<float> &r_t)
{
  const size_t n = q.size();
  const float2 p0 = q.front(), p3 = q.back();
  r_out = (p3 - p0) / 3.0f;
  r_in = (p0 - p3) / 3.0f;
  r_t.assign(n, 0.0f);
  float total = 0.0f;
  for (size_t j = 1; j < n; j++) {
    total += length(q[j] - q[j - 1]);
    r_t[j] = total;
  }
  if (total < 1e-9f) {
    r_out = r_in = float2{0.0f, 0.0f};
    for (size_t j = 0; j < n; j++) {
      r_t[j] = n > 1 ? float(j) / float(n - 1) : 0.0f;
    }
    return;
  }
  for (float &t : r_t) {
    t /= total;
  }
  if (n < 4) {
    return;
  }
  for (int round = 0; round < 6; round++) {
    float c11 = 0.0f, c12 = 0.0f, c22 = 0.0f;
    float2 x1{0.0f, 0.0f}, x2{0.0f, 0.0f};
    for (size_t j = 1; j + 1 < n; j++) {
      const float t = r_t[j], s = 1.0f - t;
      const float a1 = 3.0f * s * s * t, a2 = 3.0f * s * t * t;
      const float2 rest = q[j] - (p0 * (s * s * s + 3.0f * s * s * t) + p3 * (3.0f * s * t * t + t * t * t));
      c11 += a1 * a1;
      c12 += a1 * a2;
      c22 += a2 * a2;
      x1 += rest * a1;
      x2 += rest * a2;
    }
    const float det = c11 * c22 - c12 * c12;
    if (std::abs(det) < 1e-12f) {
      return;
    }
    /* Solved for the handles as offsets from their ends (the rest above takes each end with its handle's weight). */
    r_out = (x1 * c22 - x2 * c12) / det;
    r_in = (x2 * c11 - x1 * c12) / det;
    const float2 p1 = p0 + r_out, p2 = p3 + r_in;
    /* Each point's parameter moved to its nearest place (a Newton step), kept in order. */
    const float2 p[4] = {p0, p1, p2, p3};
    for (size_t j = 1; j + 1 < n; j++) {
      const float t = r_t[j], s = 1.0f - t;
      const float2 d1 = (p1 - p0) * (3.0f * s * s) + (p2 - p1) * (6.0f * s * t) + (p3 - p2) * (3.0f * t * t);
      const float2 d2 = (p2 - p1 * 2.0f + p0) * (6.0f * s) + (p3 - p2 * 2.0f + p1) * (6.0f * t);
      const float2 off = bezier(p, t) - q[j];
      const float den = dot(d1, d1) + dot(off, d2);
      if (std::abs(den) > 1e-12f) {
        r_t[j] = std::clamp(t - dot(off, d1) / den, r_t[j - 1], 1.0f);
      }
    }
  }
}

/* One Bezier of a stretch fitted to points `lo` to `hi` of a path: its handles, and each point's parameter on it. */
struct FitPiece {
  size_t lo = 0, hi = 0;
  float2 out{}, in{};
  std::vector<float> t;
};

/* `q` from `lo` to `hi` in as few Beziers as keep each point within `off` of its place: one, or cut where it misses
 * most (where a path turns back on itself, say) and each side fitted again. */
static void path_fit_pieces(const std::vector<float2> &q, size_t lo, size_t hi, float off, std::vector<FitPiece> &r_pieces)
{
  FitPiece piece{lo, hi};
  const std::vector<float2> part(q.begin() + long(lo), q.begin() + long(hi) + 1);
  bezier_fit(part, piece.out, piece.in, piece.t);
  const float2 p[4] = {part.front(), part.front() + piece.out, part.back() + piece.in, part.back()};
  size_t worst = 0;
  float most = off;
  for (size_t j = 1; j + 1 < part.size(); j++) {
    if (const float miss = length(bezier(p, piece.t[j]) - part[j]); miss > most) {
      most = miss;
      worst = j;
    }
  }
  if (worst == 0) {
    r_pieces.push_back(std::move(piece));
    return;
  }
  path_fit_pieces(q, lo, lo + worst, off, r_pieces);
  path_fit_pieces(q, lo + worst, hi, off, r_pieces);
}

/* Whether the stretch from `a` (at `from`) to `b` moves, as `at` has each frame, on frames it holds still (Step, a's
 * hold and interval), and how far on those (`r_carried`). */
template<typename At>
static bool stretch_carried(const Key<float2> &a, const Key<float2> &b, float2 from, At &&at, float &r_carried)
{
  const Interp interp = stretch_interp(b.interp);
  const bool step = interp == Interp::Step || interp == Interp::Pose;
  const int start = std::min(a.frame + std::max(a.hold, 0), b.frame), interval = std::max(a.interval, 1);
  float travel = 0.0f, off = 0.0f;
  float2 held = from, before = from;
  r_carried = 0.0f;
  for (int f = a.frame + 1; f <= b.frame; f++) {
    const float2 now = at(f);
    travel += length(now - before);
    if (f < b.frame && (step || f <= start || (f - start) % interval != 0)) {
      r_carried += length(now - before);
      off = std::max(off, length(now - held));
    }
    else {
      held = now;
    }
    before = now;
  }
  return off > std::max(travel * 1e-3f, 1e-5f);
}

void keys_fit_path(std::vector<Key<float2>> &keys, const std::map<int, float2> &want, bool controls)
{
  const auto at = [&](int f) {
    const auto it = want.find(f);
    return it != want.end() ? it->second : float2{0.0f, 0.0f};
  };
  for (Key<float2> &k : keys) {
    k.value = at(k.frame);
    k.path_handles = PathHandles::Broken;
    k.path_in = k.path_out = float2{0.0f, 0.0f};
  }
  for (size_t i = 1; i < keys.size(); i++) {
    Key<float2> &a = keys[i - 1], &b = keys[i];
    b.path_controls.clear();
    b.path_control_handles.clear();
    const Interp interp = stretch_interp(b.interp);
    /* Holding still on frames it moves on (Step, a hold, 2s and 3s, where what moves it goes on under them): it can't
     * hold and look so. Those go, the frames as they show its shape and timing. */
    float carried = 0.0f;
    const bool holds = controls && stretch_carried(a, b, a.value, at, carried);
    if (holds) {
      a.hold = 0;
      a.interval = 1;
    }
    else if (interp == Interp::Step || interp == Interp::Pose) {
      continue;
    }
    /* From the end of the key before's hold, the way the stretch moves (held there till then). */
    const int start = std::min(a.frame + std::max(a.hold, 0), b.frame);
    std::vector<float2> q;
    for (int f = start; f <= b.frame; f++) {
      q.push_back(f == start ? a.value : at(f));
    }
    /* Within a hundredth of its length: past that (a knob gone out and back between two keys) control points. */
    float travel = 0.0f;
    for (size_t j = 1; j < q.size(); j++) {
      travel += length(q[j] - q[j - 1]);
    }
    if (holds) {
      /* Of what goes on under its holds, not of its own steps: a sway under a long jump would be lost in it. */
      travel = carried;
    }
    std::vector<FitPiece> pieces;
    path_fit_pieces(q, 0, q.size() - 1, controls ? std::max(travel * 0.01f, 1e-5f) : std::numeric_limits<float>::max(),
                    pieces);
    a.path_out = pieces.front().out;
    b.path_in = pieces.back().in;
    b.use_handles = true;
    if (pieces.size() > 1) {
      /* The handles at the keys as a stretch with control points takes them: a share of the whole's (stretch_points). */
      float sum = 0.0f;
      const auto chord = [&](const FitPiece &piece) { return length(q[piece.hi] - q[piece.lo]); };
      for (const FitPiece &piece : pieces) {
        sum += chord(piece);
      }
      sum = std::max(sum, 1e-9f);
      const auto whole = [&](float2 handle, const FitPiece &piece) {
        const float share = chord(piece) / sum;
        return share > 1e-6f ? handle / share : float2{0.0f, 0.0f};
      };
      a.path_out = whole(a.path_out, pieces.front());
      b.path_in = whole(b.path_in, pieces.back());
      for (size_t k = 0; k + 1 < pieces.size(); k++) {
        PathControlHandles h;
        h.in = pieces[k].in;
        h.out = pieces[k + 1].out;
        h.set = true;
        const float li = length(h.in), lo = length(h.out);
        h.aligned = li > 1e-9f && lo > 1e-9f && dot(h.in, h.out) < -0.995f * li * lo;
        b.path_controls.push_back(path_control_stored(a.value, b.value, q[pieces[k].hi]));
        b.path_control_handles.push_back(h);
      }
      /* Timed by length along the line it plays on (stretch_control_line, its points evenly spaced on each piece). */
      const std::vector<float2> line = stretch_control_line(keys, i);
      const size_t per = (line.size() - 1) / pieces.size();
      std::vector<float> upto(line.size(), 0.0f);
      for (size_t j = 1; j < line.size(); j++) {
        upto[j] = upto[j - 1] + length(line[j] - line[j - 1]);
      }
      std::vector<float> progress;
      for (size_t k = 0; k < pieces.size(); k++) {
        for (size_t j = k == 0 ? 0 : 1; j < pieces[k].t.size(); j++) {
          const float along = std::clamp(pieces[k].t[j], 0.0f, 1.0f) * float(per);
          const size_t s = std::min(size_t(along), per - 1);
          const float w = along - float(s);
          progress.push_back((upto[k * per + s] * (1.0f - w) + upto[k * per + s + 1] * w) / std::max(upto.back(), 1e-9f));
        }
      }
      progress.front() = 0.0f;
      progress.back() = 1.0f;
      b.interp = Interp::Custom;
      b.timing = timing_fit(progress);
      continue;
    }
    const std::vector<float> &t = pieces.front().t;
    const float2 p[4] = {a.value, a.value + a.path_out, b.value + b.path_in, b.value};
    std::vector<float> progress;
    for (const float x : t) {
      progress.push_back(bezier_progress(p, x));
    }
    if (progress.size() >= 2) {
      progress.front() = 0.0f;
      progress.back() = 1.0f;
      b.interp = Interp::Custom;
      b.timing = timing_fit(progress);
    }
  }
  /* In line through a key: Aligned, so dragging one handle keeps the path smooth there. */
  for (size_t i = 1; i + 1 < keys.size(); i++) {
    Key<float2> &k = keys[i];
    const float li = length(k.path_in), lo = length(k.path_out);
    if (li > 1e-9f && lo > 1e-9f && dot(k.path_in, k.path_out) < -0.995f * li * lo) {
      k.path_handles = PathHandles::Aligned;
    }
  }
  keys_changed();
}

/* Stored where they are (in the keys' own space): moving a key leaves them, only the curve's shape changing toward
 * them, as a vector point's neighbours stay when it moves. (The keys are still asked for, so a way of keeping them
 * can change in one place.) */
float2 path_control_value(float2 /*a*/, float2 /*b*/, float2 stored)
{
  return stored;
}

float2 path_control_stored(float2 /*a*/, float2 /*b*/, float2 value)
{
  return value;
}

float2 path_control_offset_value(float2 /*a*/, float2 /*b*/, float2 stored)
{
  return stored;
}

float2 path_control_offset_stored(float2 /*a*/, float2 /*b*/, float2 offset)
{
  return offset;
}

PathControlHandles path_control_handles_of(const Key<float2> &key, size_t j)
{
  return j < key.path_control_handles.size() ? key.path_control_handles[j] : PathControlHandles{};
}

/* Control point `j` of the stretch from `a` arriving at `b`: where it is and its handles as offsets. */
static std::pair<float2, PathControlHandles> path_control_placed(const Key<float2> &a, const Key<float2> &b, size_t j)
{
  PathControlHandles h = path_control_handles_of(b, j);
  h.in = path_control_offset_value(a.value, b.value, h.in);
  h.out = path_control_offset_value(a.value, b.value, h.out);
  return {path_control_value(a.value, b.value, b.path_controls[j]), h};
}

/* Stores placed control points on `b`, for the stretch from `a`. */
static void path_controls_store(const Key<float2> &a, Key<float2> &b,
                                const std::vector<std::pair<float2, PathControlHandles>> &placed)
{
  b.path_controls.clear();
  b.path_control_handles.clear();
  for (auto [at, h] : placed) {
    b.path_controls.push_back(path_control_stored(a.value, b.value, at));
    h.in = path_control_offset_stored(a.value, b.value, h.in);
    h.out = path_control_offset_stored(a.value, b.value, h.out);
    b.path_control_handles.push_back(h);
  }
  /* Control points shape a stretch through their handles: its Use Handles on. */
  if (!b.path_controls.empty()) {
    b.use_handles = true;
  }
}

void key_controls_split(std::vector<Key<float2>> &keys, size_t i, int piece)
{
  if (i == 0 || i + 1 >= keys.size() || keys[i + 1].path_controls.empty()) {
    return;
  }
  const Key<float2> &a = keys[i - 1];
  Key<float2> &k = keys[i], &b = keys[i + 1];
  std::vector<std::pair<float2, PathControlHandles>> placed;
  std::vector<float2> line = {a.value};
  for (size_t j = 0; j < b.path_controls.size(); j++) {
    placed.push_back(path_control_placed(a, b, j));
    line.push_back(placed.back().first);
  }
  line.push_back(b.value);
  /* The new key's place along the line through them: the nearest segment's. */
  size_t segment = 0;
  float nearest = std::numeric_limits<float>::max();
  if (piece >= 0) {
    segment = std::min(size_t(piece), line.size() - 2);
  }
  for (size_t s = 0; piece < 0 && s + 1 < line.size(); s++) {
    const float2 d = line[s + 1] - line[s];
    const float l2 = d.x * d.x + d.y * d.y;
    const float t = l2 > 1e-12f ? std::clamp(((k.value.x - line[s].x) * d.x + (k.value.y - line[s].y) * d.y) / l2, 0.0f, 1.0f)
                                : 0.0f;
    const float dist = length(line[s] + d * t - k.value);
    if (dist < nearest) {
      nearest = dist;
      segment = s;
    }
  }
  /* Control points before the segment (line[1..segment]) end the stretch into the new key. */
  const std::vector<std::pair<float2, PathControlHandles>> before(placed.begin(), placed.begin() + long(segment)),
      after(placed.begin() + long(segment), placed.end());
  path_controls_store(a, k, before);
  path_controls_store(k, b, after);
  keys_changed();
}

float stretch_path_length(const std::vector<Key<float2>> &keys, size_t i)
{
  if (i == 0 || i >= keys.size()) {
    return 0.0f;
  }
  const auto polyline = [](const std::vector<float2> &line) {
    float total = 0.0f;
    for (size_t j = 1; j < line.size(); j++) {
      total += length(line[j] - line[j - 1]);
    }
    return total;
  };
  if (!keys[i].path_controls.empty()) {
    return polyline(stretch_control_line(keys, i));
  }
  /* As bezier_along measures it. */
  float2 in, out, unused;
  key_path_handles(keys, i - 1, unused, out);
  key_path_handles(keys, i, in, unused);
  const float2 p[4] = {keys[i - 1].value, keys[i - 1].value + out, keys[i].value + in, keys[i].value};
  constexpr int PIECES = 32;
  std::vector<float2> line;
  for (int j = 0; j <= PIECES; j++) {
    line.push_back(bezier(p, float(j) / PIECES));
  }
  return polyline(line);
}

/* Where `v` is on the curve through `s`: the piece and its parameter there. False where it isn't on it (a dot past a
 * key, in an overshoot) or is at one of the curve's points. */
static bool curve_place(const StretchPoints &s, float2 v, size_t &r_piece, float &r_t)
{
  if (s.p.size() < 2 || s.in.size() != s.p.size() || s.out.size() != s.p.size()) {
    return false;
  }
  const size_t n = s.p.size() - 1;
  const auto piece = [&](size_t j, float t) {
    const float2 q[4] = {s.p[j], s.p[j] + s.out[j], s.p[j + 1] + s.in[j + 1], s.p[j + 1]};
    return bezier(q, t);
  };
  size_t at_piece = 0;
  float at_t = 0.0f, best = std::numeric_limits<float>::max(), size = 0.0f;
  constexpr int SAMPLES = 64;
  for (size_t j = 0; j < n; j++) {
    size += length(s.p[j + 1] - s.p[j]);
    for (int k = 0; k <= SAMPLES; k++) {
      const float d = length(piece(j, float(k) / SAMPLES) - v);
      if (d < best) {
        best = d;
        at_piece = j;
        at_t = float(k) / SAMPLES;
      }
    }
  }
  float lo = std::max(at_t - 1.0f / SAMPLES, 0.0f), hi = std::min(at_t + 1.0f / SAMPLES, 1.0f);
  for (int it = 0; it < 40; it++) {
    const float m1 = lo + (hi - lo) / 3.0f, m2 = hi - (hi - lo) / 3.0f;
    if (length(piece(at_piece, m1) - v) < length(piece(at_piece, m2) - v)) {
      hi = m2;
    }
    else {
      lo = m1;
    }
  }
  at_t = 0.5f * (lo + hi);
  best = length(piece(at_piece, at_t) - v);
  if (best > 1e-3f * std::max(size, 1e-6f) || at_t <= 1e-4f || at_t >= 1.0f - 1e-4f) {
    return false;
  }
  r_piece = at_piece;
  r_t = at_t;
  return true;
}

CurvePlace curve_place_along(const StretchPoints &s, float u)
{
  CurvePlace at;
  if (s.p.size() < 2 || s.in.size() != s.p.size() || s.out.size() != s.p.size()) {
    return at;
  }
  const size_t n = s.p.size() - 1;
  /* Measured as the stretch plays: finely with no control points (bezier_along), else along a line of points a piece
   * (stretch_control_line). */
  const int per = n == 1 ? ALONG_PIECES : CONTROL_LINE_PIECES;
  std::vector<float> lengths = {0.0f};
  float2 before = s.p[0];
  const auto curve = [&](size_t j, float2 q[4]) {
    q[0] = s.p[j];
    q[1] = s.p[j] + s.out[j];
    q[2] = s.p[j + 1] + s.in[j + 1];
    q[3] = s.p[j + 1];
  };
  float2 q[4];
  for (size_t j = 0; j < n; j++) {
    curve(j, q);
    for (int k = 1; k <= per; k++) {
      const float2 next = bezier(q, float(k) / float(per));
      lengths.push_back(lengths.back() + length(next - before));
      before = next;
    }
  }
  const float want = std::clamp(u, 0.0f, 1.0f) * lengths.back();
  if (n == 1) {
    at.t = u <= 0.0f ? 0.0f : u >= 1.0f ? 1.0f : bezier_parameter(q, lengths.data(), want);
    return at;
  }
  size_t k = 1;
  while (k + 1 < lengths.size() && lengths[k] < want) {
    k++;
  }
  const float l = lengths[k] - lengths[k - 1];
  at.piece = (k - 1) / size_t(per);
  at.t = (float((k - 1) % size_t(per)) + (l > 1e-12f ? std::clamp((want - lengths[k - 1]) / l, 0.0f, 1.0f) : 0.0f)) /
         float(per);
  return at;
}

/* Piece `j` of `s` split at `t` (de Casteljau), as points: its start's new handle tip `a1`, the split `m` with its
 * handle tips `a2` and `b1`, its end's new handle tip `b2`. */
struct CurveSplit {
  float2 a1, a2, m, b1, b2;
};
static CurveSplit curve_split(const StretchPoints &s, size_t j, float t)
{
  const float2 P0 = s.p[j], P1 = s.p[j] + s.out[j], P2 = s.p[j + 1] + s.in[j + 1], P3 = s.p[j + 1];
  CurveSplit c;
  c.a1 = P0 + (P1 - P0) * t;
  const float2 mid = P1 + (P2 - P1) * t;
  c.b2 = P2 + (P3 - P2) * t;
  c.a2 = c.a1 + (mid - c.a1) * t;
  c.b1 = mid + (c.b2 - mid) * t;
  c.m = c.a2 + (c.b1 - c.a2) * t;
  return c;
}

/* A key's handle as stretch_points reads it: the Bezier's own with no control points, else a share of its piece. */
static float2 stretch_key_handle(const StretchPoints &s, bool start)
{
  const size_t m = s.p.size() - 1;
  if (m == 1) {
    return start ? s.out[0] : s.in[1];
  }
  float sum = 0.0f;
  for (size_t j = 0; j < m; j++) {
    sum += length(s.p[j + 1] - s.p[j]);
  }
  const float chord = start ? length(s.p[1] - s.p[0]) : length(s.p[m] - s.p[m - 1]);
  if (chord < 1e-9f) {
    return float2{0.0f, 0.0f};
  }
  return (start ? s.out[0] : s.in[m]) * (sum / chord);
}

/* A key frozen from Auto (Broken) is Aligned again where its handles are in line, as Auto's smooth ones are. */
static void key_aligned_again(Key<float2> &key, bool was_broken)
{
  const float li = length(key.path_in), lo = length(key.path_out);
  const float cross = key.path_in.x * key.path_out.y - key.path_in.y * key.path_out.x;
  if (!was_broken && li > 1e-9f && lo > 1e-9f && dot(key.path_in, key.path_out) < 0.0f &&
      std::abs(cross) <= 1e-4f * li * lo)
  {
    key.path_handles = PathHandles::Aligned;
  }
}

bool key_control_split(std::vector<Key<float2>> &keys, size_t i, float2 v, size_t *r_index)
{
  if (i == 0 || i >= keys.size()) {
    return false;
  }
  StretchPoints s = stretch_points(keys, i);
  size_t J = 0;
  float t = 0.0f;
  if (!curve_place(s, v, J, t)) {
    return false;
  }
  const CurveSplit c = curve_split(s, J, t);
  s.out[J] = c.a1 - s.p[J];
  s.in[J + 1] = c.b2 - s.p[J + 1];
  s.p.insert(s.p.begin() + std::ptrdiff_t(J + 1), c.m);
  s.in.insert(s.in.begin() + std::ptrdiff_t(J + 1), c.a2 - c.m);
  s.out.insert(s.out.begin() + std::ptrdiff_t(J + 1), c.b1 - c.m);
  const bool a_broken = keys[i - 1].path_handles == PathHandles::Broken;
  const bool b_broken = keys[i].path_handles == PathHandles::Broken;
  key_path_handles_freeze(keys, i - 1);
  key_path_handles_freeze(keys, i);
  Key<float2> &a = keys[i - 1], &b = keys[i];
  const Key<float2> b_was = b;
  /* Every control point's handles set as they ran: smooth ones would turn with a new neighbour. */
  b.path_controls.clear();
  b.path_control_handles.clear();
  for (size_t j = 1; j + 1 < s.p.size(); j++) {
    PathControlHandles h;
    h.set = true;
    h.aligned = true;
    if (j - 1 != J) {
      const PathControlHandles was = path_control_handles_of(b_was, j - 1 < J ? j - 1 : j - 2);
      h.aligned = was.set ? was.aligned : true;
    }
    h.in = path_control_offset_stored(a.value, b.value, s.in[j]);
    h.out = path_control_offset_stored(a.value, b.value, s.out[j]);
    b.path_controls.push_back(path_control_stored(a.value, b.value, s.p[j]));
    b.path_control_handles.push_back(h);
  }
  a.path_out = stretch_key_handle(s, true);
  key_aligned_again(a, a_broken);
  b.path_in = stretch_key_handle(s, false);
  key_aligned_again(b, b_broken);
  /* A control point added: its stretch's Use Handles on. */
  keys[i].use_handles = true;
  keys_changed();
  if (r_index) {
    *r_index = J;
  }
  return true;
}

bool key_curve_split(std::vector<Key<float2>> &keys, size_t i, const StretchPoints &old, CurvePlace at)
{
  if (i == 0 || i + 1 >= keys.size() || old.p.size() < 2 || old.in.size() != old.p.size() ||
      old.out.size() != old.p.size() || at.piece + 1 >= old.p.size())
  {
    return false;
  }
  Key<float2> &a = keys[i - 1], &k = keys[i], &b = keys[i + 1];
  const size_t n = old.p.size() - 1;
  const size_t J = at.piece;
  const float t = std::clamp(at.t, 0.0f, 1.0f);
  const CurveSplit c = curve_split(old, J, t);
  const float2 P0 = old.p[J], P3 = old.p[J + 1];
  const float2 A1 = c.a1, A2 = c.a2, B1 = c.b1, B2 = c.b2, M = c.m;
  /* The two stretches as points with the handles they run along. */
  StretchPoints s1, s2;
  for (size_t j = 0; j <= J; j++) {
    s1.p.push_back(old.p[j]);
    s1.in.push_back(old.in[j]);
    s1.out.push_back(old.out[j]);
  }
  /* On a control point (or as near it as a fitted timing holds a dot put there, TIMING_TOLERANCE of the way): that one
   * becomes the key, or it would stay as another right on top of it. */
  float size = 0.0f;
  for (size_t j = 0; j < n; j++) {
    size += length(old.p[j + 1] - old.p[j]);
  }
  const auto beside = [&](float2 control) { return length(M - control) <= 2.0f * TIMING_TOLERANCE * size; };
  const size_t on = t > 0.5f ? (J + 1 < n && beside(P3) ? J + 1 : 0) : (J > 0 && beside(P0) ? J : 0);
  if (on == 0) {
    s1.out[J] = A1 - P0;
    s1.p.push_back(M);
    s1.in.push_back(A2 - M);
    s1.out.push_back(float2{0.0f, 0.0f});
    s2.p.push_back(M);
    s2.in.push_back(float2{0.0f, 0.0f});
    s2.out.push_back(B1 - M);
  }
  else if (on > J) {
    s1.p.push_back(old.p[on]);
    s1.in.push_back(old.in[on]);
    s1.out.push_back(old.out[on]);
  }
  for (size_t j = on == 0 ? J + 1 : on; j <= n; j++) {
    s2.p.push_back(old.p[j]);
    s2.in.push_back(old.in[j]);
    s2.out.push_back(old.out[j]);
  }
  if (on == 0) {
    s2.in[1] = B2 - P3;
  }
  const bool a_broken = a.path_handles == PathHandles::Broken, b_broken = b.path_handles == PathHandles::Broken;
  key_path_handles_freeze(keys, i - 1);
  key_path_handles_freeze(keys, i + 1);
  /* Control points: each side's, their handles set as they ran (so a new neighbour doesn't turn them). */
  const Key<float2> b_was = b;
  const auto controls_from_old = [&](const Key<float2> &from, Key<float2> &to, const StretchPoints &s,
                                     size_t first_old) {
    to.path_controls.clear();
    to.path_control_handles.clear();
    for (size_t j = 1; j + 1 < s.p.size(); j++) {
      const PathControlHandles was = path_control_handles_of(b_was, first_old + j - 1);
      PathControlHandles h;
      h.set = true;
      h.aligned = was.set ? was.aligned : true;
      h.in = path_control_offset_stored(from.value, to.value, s.in[j]);
      h.out = path_control_offset_stored(from.value, to.value, s.out[j]);
      to.path_controls.push_back(path_control_stored(from.value, to.value, s.p[j]));
      to.path_control_handles.push_back(h);
    }
  };
  controls_from_old(a, k, s1, 0);
  controls_from_old(k, b, s2, on == 0 ? J : on);
  a.path_out = stretch_key_handle(s1, true);
  key_aligned_again(a, a_broken);
  k.path_in = stretch_key_handle(s1, false);
  k.path_out = stretch_key_handle(s2, true);
  const PathControlHandles was_on = on > 0 ? path_control_handles_of(b_was, on - 1) : PathControlHandles{};
  k.path_handles = was_on.set && !was_on.aligned ? PathHandles::Broken : PathHandles::Aligned;
  /* Put into a curved stretch (control points, or Use Handles on), both halves need their handles to keep the curve:
   * Use Handles on. Into a straight one it stays straight. */
  if (old.p.size() > 2 || b.use_handles) {
    k.use_handles = true;
    b.use_handles = true;
  }
  b.path_in = stretch_key_handle(s2, false);
  key_aligned_again(b, b_broken);
  keys_changed();
  return true;
}

/* Control points `from` .. `to` - 1 of `s` (their handles as they ran) stored on `key` for the stretch from `start`;
 * `was_index(j)` is each one's index in `was`, or -1 for one that wasn't a control point. */
static void controls_store_from(const Key<float2> &start, Key<float2> &key, const StretchPoints &s, size_t from,
                                size_t to, const Key<float2> &was, const std::function<int(size_t)> &was_index)
{
  key.path_controls.clear();
  key.path_control_handles.clear();
  for (size_t j = from; j < to; j++) {
    PathControlHandles h;
    h.set = true;
    h.aligned = true;
    if (const int w = was_index(j); w >= 0) {
      const PathControlHandles old = path_control_handles_of(was, size_t(w));
      h.aligned = old.set ? old.aligned : true;
    }
    h.in = path_control_offset_stored(start.value, key.value, s.in[j]);
    h.out = path_control_offset_stored(start.value, key.value, s.out[j]);
    key.path_controls.push_back(path_control_stored(start.value, key.value, s.p[j]));
    key.path_control_handles.push_back(h);
  }
  if (!key.path_controls.empty()) {
    key.use_handles = true;
  }
}

bool key_overshoot_split(std::vector<Key<float2>> &keys, size_t i, const StretchPoints &old, bool past_end)
{
  if (i == 0 || i + 1 >= keys.size() || old.p.size() < 2 || old.in.size() != old.p.size() ||
      old.out.size() != old.p.size())
  {
    return false;
  }
  const bool a_broken = keys[i - 1].path_handles == PathHandles::Broken;
  const bool b_broken = keys[i + 1].path_handles == PathHandles::Broken;
  key_path_handles_freeze(keys, i - 1);
  key_path_handles_freeze(keys, i + 1);
  Key<float2> &a = keys[i - 1], &k = keys[i], &b = keys[i + 1];
  const Key<float2> b_was = b;
  const float2 v = k.value;
  const size_t n = old.p.size() - 1;
  StretchPoints s = old;
  if (past_end) {
    /* Into the key: the old curve, its end now a control point, then on straight to where the dot went. */
    s.out[n] = (v - s.p[n]) / 3.0f;
    s.p.push_back(v);
    s.in.push_back((old.p[n] - v) / 3.0f);
    s.out.push_back(float2{0.0f, 0.0f});
    controls_store_from(a, k, s, 1, n + 1, b_was, [&](size_t j) { return j < n ? int(j) - 1 : -1; });
    a.path_out = stretch_key_handle(s, true);
    k.path_in = stretch_key_handle(s, false);
    /* And straight back. */
    k.path_out = (b.value - v) / 3.0f;
    b.path_in = (v - b.value) / 3.0f;
    b.path_controls.clear();
    b.path_control_handles.clear();
  }
  else {
    /* Out to where the dot went, straight; then back through the old start, now a control point, along the old
     * curve. */
    s.p.insert(s.p.begin(), v);
    s.in.insert(s.in.begin(), float2{0.0f, 0.0f});
    s.out.insert(s.out.begin(), (old.p[0] - v) / 3.0f);
    s.in[1] = (v - old.p[0]) / 3.0f;
    a.path_out = (v - a.value) / 3.0f;
    k.path_in = (a.value - v) / 3.0f;
    k.path_controls.clear();
    k.path_control_handles.clear();
    controls_store_from(k, b, s, 1, n + 1, b_was, [&](size_t j) { return j > 1 ? int(j) - 2 : -1; });
    k.path_out = stretch_key_handle(s, true);
    b.path_in = stretch_key_handle(s, false);
  }
  /* It turns back on itself there, along the handles it is given (Use Handles on both ways). */
  k.path_handles = PathHandles::Broken;
  k.use_handles = true;
  b.use_handles = true;
  key_aligned_again(a, a_broken);
  key_aligned_again(b, b_broken);
  keys_changed();
  return true;
}

void key_controls_join(std::vector<Key<float2>> &keys, size_t i)
{
  if (i == 0 || i + 1 >= keys.size() || (keys[i].path_controls.empty() && keys[i + 1].path_controls.empty())) {
    return;
  }
  const Key<float2> &a = keys[i - 1], &k = keys[i];
  Key<float2> &b = keys[i + 1];
  std::vector<std::pair<float2, PathControlHandles>> placed;
  for (size_t j = 0; j < k.path_controls.size(); j++) {
    placed.push_back(path_control_placed(a, k, j));
  }
  for (size_t j = 0; j < b.path_controls.size(); j++) {
    placed.push_back(path_control_placed(k, b, j));
  }
  path_controls_store(a, b, placed);
  keys_changed();
}

StretchPoints stretch_points(const std::vector<Key<float2>> &keys, size_t i)
{
  StretchPoints s;
  if (i == 0 || i >= keys.size()) {
    return s;
  }
  const Key<float2> &a = keys[i - 1], &b = keys[i];
  s.p.push_back(a.value);
  for (const float2 c : b.path_controls) {
    s.p.push_back(path_control_value(a.value, b.value, c));
  }
  s.p.push_back(b.value);
  const size_t n = s.p.size() - 1;
  std::vector<float> chord(n);
  float sum = 0.0f;
  for (size_t j = 0; j < n; j++) {
    chord[j] = length(s.p[j + 1] - s.p[j]);
    sum += chord[j];
  }
  sum = std::max(sum, 1e-9f);
  /* Through the points smoothly (Catmull-Rom between control points); at the keys along their handles, each a third of
   * its piece as a Bezier's, so the path leaves and reaches the keys as it would without them. */
  float2 in, out, unused;
  key_path_handles(keys, i - 1, unused, out);
  key_path_handles(keys, i, in, unused);
  std::vector<float2> tangent(n + 1);
  for (size_t j = 1; j < n; j++) {
    tangent[j] = (s.p[j + 1] - s.p[j - 1]) * 0.5f;
  }
  tangent[0] = length(out) > 1e-9f ? out * (3.0f * chord[0] / sum) : (s.p[1] - s.p[0]);
  tangent[n] = length(in) > 1e-9f ? in * (-3.0f * chord[n - 1] / sum) : (s.p[n] - s.p[n - 1]);
  if (n == 1) {
    /* No control points: the Bezier's own handles. */
    tangent[0] = out * 3.0f;
    tangent[1] = in * -3.0f;
  }
  for (size_t j = 0; j <= n; j++) {
    s.in.push_back(tangent[j] * (-1.0f / 3.0f));
    s.out.push_back(tangent[j] * (1.0f / 3.0f));
  }
  /* A control point's own handles, once set. */
  for (size_t j = 1; j < n; j++) {
    const PathControlHandles h = path_control_handles_of(b, j - 1);
    if (h.set) {
      s.in[j] = path_control_offset_value(a.value, b.value, h.in);
      s.out[j] = path_control_offset_value(a.value, b.value, h.out);
    }
  }
  return s;
}

std::vector<float2> stretch_control_line(const std::vector<Key<float2>> &keys, size_t i, int per)
{
  std::vector<float2> line;
  if (i == 0 || i >= keys.size()) {
    return line;
  }
  const StretchPoints sp = stretch_points(keys, i);
  const std::vector<float2> &p = sp.p;
  const size_t n = p.size() - 1;
  line.push_back(p[0]);
  for (size_t j = 0; j < n; j++) {
    const float2 q[4] = {p[j], p[j] + sp.out[j], p[j + 1] + sp.in[j + 1], p[j + 1]};
    for (int s = 1; s <= per; s++) {
      const float t = float(s) / float(per), m = 1.0f - t;
      line.push_back(q[0] * (m * m * m) + q[1] * (3.0f * m * m * t) + q[2] * (3.0f * m * t * t) + q[3] * (t * t * t));
    }
  }
  return line;
}

/* The point `u` of the way along `line` by length; past either end (overshoot) it carries on along the end's
 * direction, as a stretch without control points does. */
static float2 line_at(const std::vector<float2> &line, float u)
{
  float total = 0.0f;
  for (size_t j = 1; j < line.size(); j++) {
    total += length(line[j] - line[j - 1]);
  }
  const auto beyond = [&](size_t from, size_t to, float by) {
    const float2 d = line[to] - line[from];
    const float l = length(d);
    return l > 1e-12f ? line[to] + d * (by * total / l) : line[to];
  };
  if (line.size() >= 2 && u < 0.0f) {
    return beyond(1, 0, -u);
  }
  if (line.size() >= 2 && u > 1.0f) {
    return beyond(line.size() - 2, line.size() - 1, u - 1.0f);
  }
  float want = std::clamp(u, 0.0f, 1.0f) * total;
  for (size_t j = 1; j < line.size(); j++) {
    const float l = length(line[j] - line[j - 1]);
    if (want <= l && l > 1e-12f) {
      return line[j - 1] + (line[j] - line[j - 1]) * (want / l);
    }
    want -= l;
  }
  return line.back();
}

static std::atomic<int64_t> g_smooth_measured{0};

int64_t stretch_smooth_measured()
{
  return g_smooth_measured.load();
}

float stretch_smooth_progress(const std::vector<Key<float2>> &keys, size_t i, int frame)
{
  if (i == 0 || i >= keys.size()) {
    return 0.0f;
  }
  const Key<float2> &a = keys[i - 1], &b = keys[i];
  const int start = std::min(a.frame + std::max(a.hold, 0), b.frame);
  if (frame <= start) {
    return 0.0f;
  }
  const int interval = std::max(a.interval, 1);
  const int f = std::min(start + (frame - start) / interval * interval, b.frame);
  const float t = float(f - start) / float(std::max(b.frame - start, 1));
  /* Smooth runs along the Bezier its handles make by the curve's own timing: as far along it by length as that
   * Bezier has gone at the frame's place on it, measured finely (a straight piece per frame cuts its corners). A corner
   * changes where it goes, not when: measured with the handles it would have with Use Handles on. */
  float2 in, out, unused;
  key_path_handles_ticked(keys, i - 1, unused, out);
  key_path_handles_ticked(keys, i, in, unused);
  const float2 p[4] = {a.value, a.value + out, b.value + in, b.value};
  /* The last few thousand measured are kept, each found by its Bezier and place to the bit: a rig's actions ask for the
   * same ones several times a frame, and frame after frame while they rest (a third of a scrubbed frame's time). */
  struct Measured {
    float2 p[4];
    /* 0: none kept here. */
    float t = 0.0f, progress = 0.0f;
  };
  constexpr size_t KEPT = 4096;
  static thread_local std::vector<Measured> kept(KEPT);
  uint64_t h = std::bit_cast<uint32_t>(t);
  for (const float2 &q : p) {
    h = (h ^ (uint64_t(std::bit_cast<uint32_t>(q.x)) << 32 | std::bit_cast<uint32_t>(q.y))) * 0x9e3779b97f4a7c15ull;
    h ^= h >> 29;
  }
  Measured &place = kept[size_t(h % KEPT)];
  if (t != 0.0f && std::memcmp(place.p, p, sizeof(p)) == 0 && place.t == t) {
    return place.progress;
  }
  g_smooth_measured++;
  constexpr int PIECES = 256;
  float total = 0.0f, upto = 0.0f;
  float2 prev = p[0];
  for (int j = 1; j <= PIECES; j++) {
    const float from = float(j - 1) / PIECES, to = float(j) / PIECES;
    const float2 q = bezier(p, to);
    const float l = length(q - prev);
    total += l;
    upto += l * std::clamp((t - from) * PIECES, 0.0f, 1.0f);
    prev = q;
  }
  std::copy(p, p + 4, place.p);
  place.t = t;
  place.progress = total > 1e-9f ? upto / total : t;
  return place.progress;
}

/* While set, Channel::evaluate leaves control points out (the stretch as it would go without them). */
static thread_local bool g_controls_off = false;

/* The stretch arriving at key `i` with control points, on `frame`: as far along its path through them, by length, as
 * the stretch without them has gone along its own by then, so its timing (eases, holds, Custom speeds) is kept. */
static float2 controls_evaluate(const Channel<float2> &ch, size_t i, int frame)
{
  const Key<float2> &a = ch.keys[i - 1], &b = ch.keys[i];
  /* A mode that runs along its path by length (all but Smooth and Noisy): its own progress, signed, so Custom speeds
   * and eases space the dots as they say and an overshoot goes past the key. Measured off the path without the
   * control points, a sharp turn in that path (its handles drawn long) would bunch the dots there. */
  const Interp interp = stretch_interp(b.interp);
  if (interp != Interp::Smooth && interp != Interp::Noisy && interp != Interp::Cycle && interp != Interp::Step &&
      interp != Interp::Pose)
  {
    const int start = std::min(a.frame + std::max(a.hold, 0), b.frame);
    if (frame <= start) {
      return a.value;
    }
    const int interval = std::max(a.interval, 1);
    const int f = std::min(start + (frame - start) / interval * interval, b.frame);
    const float t = float(f - start) / float(std::max(b.frame - start, 1));
    KeySettings settings = key_settings(b);
    settings.interp = interp;
    const float u = interp == Interp::Custom ? timing_progress(b.timing, t) : interp_curve(settings, t);
    return line_at(stretch_control_line(ch.keys, i), u);
  }
  if (interp_smooth(interp)) {
    return line_at(stretch_control_line(ch.keys, i), stretch_smooth_progress(ch.keys, i, frame));
  }
  g_controls_off = true;
  std::vector<float2> plain;
  for (int f = a.frame; f <= b.frame; f++) {
    plain.push_back(ch.evaluate(f));
  }
  g_controls_off = false;
  float total = 0.0f, upto = 0.0f;
  for (size_t j = 1; j < plain.size(); j++) {
    const float l = length(plain[j] - plain[j - 1]);
    total += l;
    if (int(j) <= frame - a.frame) {
      upto += l;
    }
  }
  const float u = total > 1e-9f ? upto / total : float(frame - a.frame) / float(std::max(b.frame - a.frame, 1));
  return line_at(stretch_control_line(ch.keys, i), u);
}

float2 stretch_path_point(const std::vector<Key<float2>> &keys, size_t i, float u)
{
  if (i == 0 || i >= keys.size()) {
    return i < keys.size() ? keys[i].value : float2{0.0f, 0.0f};
  }
  if (!keys[i].path_controls.empty()) {
    /* Through its control points, as the stretch plays (controls_evaluate). */
    return line_at(stretch_control_line(keys, i), u);
  }
  float2 in, out, unused;
  key_path_handles(keys, i - 1, unused, out);
  key_path_handles(keys, i, in, unused);
  const float2 p[4] = {keys[i - 1].value, keys[i - 1].value + out, keys[i].value + in, keys[i].value};
  return bezier_along(p, u);
}

float stretch_path_progress(const std::vector<Key<float2>> &keys, size_t i, float2 v, float about)
{
  if (i == 0 || i >= keys.size()) {
    return 0.0f;
  }
  /* Measured as stretch_path_point places it (the one curve built once), so a dot timed by the result lands on it. */
  std::vector<float2> line;
  float2 p[4];
  if (!keys[i].path_controls.empty()) {
    line = stretch_control_line(keys, i);
  }
  else {
    float2 in, out, unused;
    key_path_handles(keys, i - 1, unused, out);
    key_path_handles(keys, i, in, unused);
    p[0] = keys[i - 1].value;
    p[1] = keys[i - 1].value + out;
    p[2] = keys[i].value + in;
    p[3] = keys[i].value;
  }
  const auto at = [&](float u) { return line.empty() ? bezier_along(p, u) : line_at(line, u); };
  const auto off = [&](float u) { return length(at(u) - v); };
  const float way = stretch_path_length(keys, i);
  if (way < 1e-9f) {
    return std::clamp(about, 0.0f, 1.0f);
  }
  constexpr int SAMPLES = 200;
  std::vector<float> d(size_t(SAMPLES + 1));
  for (int k = 0; k <= SAMPLES; k++) {
    d[size_t(k)] = off(float(k) / SAMPLES);
  }
  /* Each place that is nearer than those beside it, one on every pass of the path by `v`: the nearest, going along the
   * path from `about` counting too. A dot off the path (an overshoot past a key the path turns at) stays by the pass
   * it left, whatever other pass it comes nearer to. */
  constexpr float ALONG = 0.25f;
  float found = 0.0f, best = std::numeric_limits<float>::max();
  for (int k = 0; k <= SAMPLES; k++) {
    if ((k > 0 && d[size_t(k - 1)] < d[size_t(k)]) || (k < SAMPLES && d[size_t(k + 1)] < d[size_t(k)])) {
      continue;
    }
    /* Nearest an end: perhaps past it (an overshoot), on along the end's direction. */
    float lo = k == 0 ? -1.0f : float(k - 1) / SAMPLES, hi = k == SAMPLES ? 2.0f : float(k + 1) / SAMPLES;
    for (int it = 0; it < 60; it++) {
      const float m1 = lo + (hi - lo) / 3.0f, m2 = hi - (hi - lo) / 3.0f;
      if (off(m1) < off(m2)) {
        hi = m2;
      }
      else {
        lo = m1;
      }
    }
    const float u = 0.5f * (lo + hi);
    if (const float far = off(u) + ALONG * way * std::abs(u - about); far < best) {
      best = far;
      found = u;
    }
  }
  return found;
}

bool key_curve_join(std::vector<Key<float2>> &keys, size_t i)
{
  if (i == 0 || i + 1 >= keys.size()) {
    return false;
  }
  const StretchPoints s1 = stretch_points(keys, i), s2 = stretch_points(keys, i + 1);
  const Key<float2> k = keys[i], b_was = keys[i + 1];
  const bool a_broken = keys[i - 1].path_handles == PathHandles::Broken;
  const bool b_broken = keys[i + 1].path_handles == PathHandles::Broken;
  key_path_handles_freeze(keys, i - 1);
  key_path_handles_freeze(keys, i + 1);
  /* The two stretches as one: the key's place a point with the handles the path ran along either side of it. */
  StretchPoints s = s1;
  const size_t at = s.p.size() - 1;
  s.out[at] = s2.out[0];
  for (size_t j = 1; j < s2.p.size(); j++) {
    s.p.push_back(s2.p[j]);
    s.in.push_back(s2.in[j]);
    s.out.push_back(s2.out[j]);
  }
  Key<float2> &a = keys[i - 1], &b = keys[i + 1];
  b.path_controls.clear();
  b.path_control_handles.clear();
  for (size_t j = 1; j + 1 < s.p.size(); j++) {
    PathControlHandles h;
    h.set = true;
    if (j == at) {
      /* The key: in line as an Aligned (or Auto) key's handles are. */
      h.aligned = k.path_handles != PathHandles::Broken;
    }
    else {
      const PathControlHandles was = j < at ? path_control_handles_of(k, j - 1) :
                                              path_control_handles_of(b_was, j - at - 1);
      h.aligned = was.set ? was.aligned : true;
    }
    h.in = path_control_offset_stored(a.value, b.value, s.in[j]);
    h.out = path_control_offset_stored(a.value, b.value, s.out[j]);
    b.path_controls.push_back(path_control_stored(a.value, b.value, s.p[j]));
    b.path_control_handles.push_back(h);
  }
  a.path_out = stretch_key_handle(s, true);
  key_aligned_again(a, a_broken);
  b.path_in = stretch_key_handle(s, false);
  key_aligned_again(b, b_broken);
  /* The key now a control point of the stretch through it: Use Handles on. */
  b.use_handles = true;
  keys.erase(keys.begin() + long(i));
  keys_changed();
  return true;
}

size_t key_control_to_key(std::vector<Key<float2>> &keys, size_t i, size_t j, int frame)
{
  if (i == 0 || i >= keys.size() || j >= keys[i].path_controls.size() || frame <= keys[i - 1].frame ||
      frame >= keys[i].frame)
  {
    return 0;
  }
  const StretchPoints s = stretch_points(keys, i);
  const Key<float2> b_was = keys[i];
  const PathControlHandles was = path_control_handles_of(b_was, j);
  const bool a_broken = keys[i - 1].path_handles == PathHandles::Broken;
  const bool b_broken = keys[i].path_handles == PathHandles::Broken;
  key_path_handles_freeze(keys, i - 1);
  key_path_handles_freeze(keys, i);
  /* The curve cut at the control point: the stretch into the new key and the one out of it. */
  const size_t at = j + 1, n = s.p.size() - 1;
  StretchPoints s1, s2;
  for (size_t q = 0; q <= at; q++) {
    s1.p.push_back(s.p[q]);
    s1.in.push_back(s.in[q]);
    s1.out.push_back(s.out[q]);
  }
  for (size_t q = at; q <= n; q++) {
    s2.p.push_back(s.p[q]);
    s2.in.push_back(s.in[q]);
    s2.out.push_back(s.out[q]);
  }
  Key<float2> k;
  k.frame = frame;
  k.value = s.p[at];
  k.interval = keys[i - 1].interval;
  k.path_handles = was.set && !was.aligned ? PathHandles::Broken : PathHandles::Aligned;
  k.path_in = stretch_key_handle(s1, false);
  k.path_out = stretch_key_handle(s2, true);
  Key<float2> &a = keys[i - 1], &b = keys[i];
  a.path_out = stretch_key_handle(s1, true);
  key_aligned_again(a, a_broken);
  b.path_in = stretch_key_handle(s2, false);
  key_aligned_again(b, b_broken);
  /* The control points either side, their handles as they ran. */
  const auto store = [&](const Key<float2> &from, Key<float2> &to, const StretchPoints &part, size_t first_old) {
    to.path_controls.clear();
    to.path_control_handles.clear();
    for (size_t q = 1; q + 1 < part.p.size(); q++) {
      const PathControlHandles old = path_control_handles_of(b_was, first_old + q - 1);
      PathControlHandles h;
      h.set = true;
      h.aligned = old.set ? old.aligned : true;
      h.in = path_control_offset_stored(from.value, to.value, part.in[q]);
      h.out = path_control_offset_stored(from.value, to.value, part.out[q]);
      to.path_controls.push_back(path_control_stored(from.value, to.value, part.p[q]));
      to.path_control_handles.push_back(h);
    }
  };
  store(a, k, s1, 0);
  store(k, b, s2, at);
  /* The curve through the control point kept either side of the new key. */
  k.use_handles = true;
  b.use_handles = true;
  keys.insert(keys.begin() + long(i), k);
  keys_changed();
  return i;
}

void key_path_handle_set(std::vector<Key<float2>> &keys, size_t i, bool out, float2 handle, bool broken)
{
  if (i >= keys.size()) {
    return;
  }
  float2 in_now, out_now;
  /* A handle set on a corner turns its stretch's Use Handles on: the bend is one that shows. */
  if (out ? i + 1 < keys.size() : i > 0) {
    keys[out ? i + 1 : i].use_handles = true;
  }
  key_path_handles(keys, i, in_now, out_now);
  Key<float2> &k = keys[i];
  if (k.path_handles == PathHandles::Auto) {
    k.path_in = in_now;
    k.path_out = out_now;
    k.path_handles = PathHandles::Aligned;
  }
  if (broken) {
    k.path_handles = PathHandles::Broken;
  }
  (out ? k.path_out : k.path_in) = handle;
  if (k.path_handles == PathHandles::Aligned) {
    float2 &other = out ? k.path_in : k.path_out;
    const float l = length(handle);
    const float keep = length(other) > 1e-9f ? length(other) : l;
    if (l > 1e-9f) {
      other = handle * (-keep / l);
    }
  }
  keys_changed();
}

const char *path_handles_identifier(PathHandles mode)
{
  switch (mode) {
    case PathHandles::Auto:
      return "AUTO";
    case PathHandles::Aligned:
      return "ALIGNED";
    case PathHandles::Broken:
      return "BROKEN";
  }
  return "AUTO";
}

bool path_handles_from_identifier(const std::string &identifier, PathHandles *r_mode)
{
  for (const PathHandles mode : {PathHandles::Auto, PathHandles::Aligned, PathHandles::Broken}) {
    if (identifier == path_handles_identifier(mode)) {
      *r_mode = mode;
      return true;
    }
  }
  return false;
}

static thread_local bool g_cycle_keys_own = false;

CycleKeysOwnValues::CycleKeysOwnValues() : was_(g_cycle_keys_own)
{
  g_cycle_keys_own = true;
}

CycleKeysOwnValues::~CycleKeysOwnValues()
{
  g_cycle_keys_own = was_;
}

template<typename T> T Channel<T>::evaluate(int frame) const
{
  if (keys.empty()) {
    return last;
  }
  if (frame == 0 && posed()) {
    return keys.front().rest;
  }
  if (frame == FRAME_POSE) {
    if (posed()) {
      return keys.front().value;
    }
    frame = 0;
  }
  if (on_key_only) {
    for (const Key<T> &k : keys) {
      if (k.frame == frame) {
        return k.value;
      }
    }
    return T{};
  }
  if constexpr (std::is_same_v<T, float2>) {
    /* On Path: past its first and last keys the actions move it again (they add to its own value then), from the key
     * less what they added there. */
    if (on_path && keys.size() >= 2 && frame < keys.front().frame) {
      return keys.front().value - keys.front().path_offset;
    }
    if (on_path && keys.size() >= 2 && frame > keys.back().frame) {
      return keys.back().value - keys.back().path_offset;
    }
  }
  if (frame <= keys.front().frame) {
    return keys.front().value;
  }
  /* The key at or before `frame`. */
  const auto after = std::upper_bound(keys.begin(), keys.end(), frame,
                                      [](int f, const Key<T> &k) { return f < k.frame; });
  const int k = int(after - keys.begin()) - 1;
  const Key<T> &a = keys[k];

  if (g_stepped_preview) {
    /* Blocking: hold each key until the next. */
    return a.value;
  }
  if constexpr (std::is_same_v<T, float2>) {
    /* Inside a stretch with control points: along its path through them. */
    if (!g_controls_off && size_t(k) + 1 < keys.size() && !keys[size_t(k) + 1].path_controls.empty() &&
        a.interp != Interp::Cycle && frame > a.frame && frame < keys[size_t(k) + 1].frame)
    {
      return controls_evaluate(*this, size_t(k) + 1, frame);
    }
  }
  if (a.interp == Interp::Cycle && !(g_cycle_keys_own && frame == a.frame)) {
    /* Play again from an earlier frame, looping until the next key. */
    const int start = cycle_start(*this, a);
    const int length = a.frame - start;
    if (length > 0 && start < a.frame && (k + 1 >= int(keys.size()) || frame < keys[k + 1].frame)) {
      const int again = start + (frame - a.frame) % length;
      if (again < a.frame) {
        return evaluate(frame_played(again));
      }
    }
    return a.value;
  }
  if (k + 1 >= int(keys.size()) || a.interp == Interp::Cycle) {
    return a.value;
  }
  const Key<T> &b = keys[k + 1];

  /* The hold, then the interval: on 2s the motion only moves every second frame. */
  const int start = std::min(a.frame + std::max(a.hold, 0), b.frame);
  if (frame <= start) {
    return a.value;
  }
  const int interval = std::max(a.interval, 1);
  int f = start + (frame - start) / interval * interval;
  f = std::min(f, b.frame);
  const float span = float(b.frame - start);
  const float t = span > 0.0f ? float(f - start) / span : 1.0f;

  /* The stretch arriving at a key takes that key's interpolation and its settings (how the
   * motion gets to this pose); a Cycle key's own interpolation is its loop after it, so the stretch
   * into one is Smooth. Hold, the interval and Cycle stay the earlier key's: what happens after it. */
  const Interp interp = stretch_interp(b.interp);
  if constexpr (std::is_same_v<T, float2>) {
    /* A dragged path handle at either end: the stretch runs along the Bezier the handles make, Smooth by the curve's
     * own timing (as without handles), any other mode by its progress along the curve's length. */
    /* A corner at either end (Use Handles off): its handles have no length, so the stretch runs straight in or out;
     * Smooth keeps its timing, going as far along by length as it would along the curve its handles would make. */
    const bool corner = !b.use_handles;
    if ((a.path_handles != PathHandles::Auto || b.path_handles != PathHandles::Auto || corner ||
         interp == Interp::Custom || interp == Interp::Bezier) &&
        interp != Interp::Step && interp != Interp::Pose)
    {
      float2 in, out, unused;
      key_path_handles(keys, size_t(k), unused, out);
      key_path_handles(keys, size_t(k) + 1, in, unused);
      const float2 p[4] = {a.value, a.value + out, b.value + in, b.value};
      if (interp_smooth(interp)) {
        return corner ? bezier_along(p, stretch_smooth_progress(keys, size_t(k) + 1, frame)) : bezier(p, t);
      }
      float u = t;
      switch (interp) {
        case Interp::EaseInOut:
        case Interp::EaseIn:
        case Interp::EaseOut:
          u = ease_shaped(interp, b.ease, t);
          break;
        case Interp::Back:
          u = ease_back(t, b.overshoot);
          break;
        case Interp::Bounce:
          u = ease_bounce(t);
          break;
        case Interp::Elastic:
          u = ease_elastic(t, b.elastic_amplitude, b.elastic_period);
          break;
        case Interp::Custom:
          u = timing_progress(b.timing, t);
          break;
        case Interp::Bezier:
          u = bezier_ease(b.bezier, t);
          break;
        default:
          break;
      }
      const float2 along = bezier_along(p, u);
      return interp == Interp::Noisy ? along + noise_of(a.value, b, float(frame)) : along;
    }
  }
  switch (interp) {
    case Interp::Step:
    case Interp::Pose:
      return a.value;
    case Interp::Linear:
      return a.value + (b.value - a.value) * t;
    case Interp::EaseInOut:
    case Interp::EaseIn:
    case Interp::EaseOut:
      return a.value + (b.value - a.value) * ease_shaped(interp, b.ease, t);
    case Interp::Back:
      return a.value + (b.value - a.value) * ease_back(t, b.overshoot);
    case Interp::Bounce:
      return a.value + (b.value - a.value) * ease_bounce(t);
    case Interp::Elastic:
      return a.value + (b.value - a.value) * ease_elastic(t, b.elastic_amplitude, b.elastic_period);
    case Interp::Noisy:
      return a.value + (b.value - a.value) * t + noise_of(a.value, b, float(frame));
    case Interp::Custom:
      return a.value + (b.value - a.value) * timing_progress(b.timing, t);
    case Interp::Bezier:
      return a.value + (b.value - a.value) * bezier_ease(b.bezier, t);
    case Interp::Smooth:
    case Interp::Cycle:
      break;
  }
  /* Smooth: a Hermite curve whose slope at each key comes from its neighbours (a key at either
   * end uses the straight line to its one neighbour), so it eases through keys.
   * As with auto-clamped handles, a key that is a peak, a valley or equal to a neighbour
   * is flat, so equal keys hold still and the motion never overshoots its keys. */
  const T m0 = key_slope(keys, k) * span, m1 = key_slope(keys, k + 1) * span;
  const float t2 = t * t, t3 = t2 * t;
  return a.value * (2 * t3 - 3 * t2 + 1) + m0 * (t3 - 2 * t2 + t) + b.value * (-2 * t3 + 3 * t2) + m1 * (t3 - t2);
}

template<typename T> Key<T> *Channel<T>::key_at(int frame)
{
  if (frame == FRAME_POSE) {
    return posed() ? &keys.front() : nullptr;
  }
  for (Key<T> &k : keys) {
    if (k.frame == frame) {
      return &k;
    }
  }
  return nullptr;
}

template<typename T> const Key<T> *Channel<T>::key_at(int frame) const
{
  return const_cast<Channel<T> *>(this)->key_at(frame);
}

static std::atomic<uint64_t> g_keys_generation{0};
static thread_local int g_keys_quiet = 0;

uint64_t channel_keys_generation()
{
  return g_keys_generation.load(std::memory_order_relaxed);
}

ChannelKeysQuiet::ChannelKeysQuiet()
{
  g_keys_quiet++;
}

ChannelKeysQuiet::~ChannelKeysQuiet()
{
  g_keys_quiet--;
}

static void keys_changed()
{
  if (g_keys_quiet == 0) {
    g_keys_generation.fetch_add(1, std::memory_order_relaxed);
  }
}

void channel_keys_changed()
{
  keys_changed();
}

template<typename T> Key<T> &Channel<T>::set_key(int frame, const T &value)
{
  if (frame == FRAME_POSE) {
    Key<T> *k = key_at(0);
    if (!k) {
      /* Before its first key it is as on it; not animated, as it was before the change. */
      k = &set_key(0, animated() || has_last ? T(evaluate(0)) : value);
    }
    if (!k->posed || !(k->value == value)) {
      keys_changed();
    }
    if (!k->posed) {
      k->rest = k->value;
      k->posed = true;
      if (g_setup_keys_plain) {
        /* The setup's until now, plain in an action (SetupKeysPlain): a pose on frame 0 is a key like the others, the
         * action's own, and takes what is set for new keys. */
        KeySettings plain = key_settings(*k), fresh = new_key_settings().settings;
        plain.interp = constant ? Interp::Smooth : plain.interp;
        if (plain == KeySettings()) {
          fresh.interp = constant ? Interp::Step : fresh.interp;
          fresh.type = KeyType::Key;
          key_settings_apply(*k, fresh);
        }
      }
    }
    k->value = value;
    return *k;
  }
  if (frame == 0 && posed()) {
    if (!(keys.front().rest == value)) {
      keys_changed();
    }
    keys.front().rest = value;
    return keys.front();
  }
  if (Key<T> *existing = key_at(frame)) {
    if (!(existing->value == value)) {
      keys_changed();
    }
    existing->value = value;
    return *existing;
  }
  keys_changed();
  if constexpr (std::is_same_v<T, float2>) {
    /* On Path with its keys gone but one at most (the setup's): keys made again are made as any are, onto the actions,
     * so it is On Path no more (else the actions' moves are left out with nothing in its keys to hold them). It is the
     * mainline's: keys made in an action (the setup's, put in on entering one) leave it be. */
    if (keys.size() < 2 && !actions.contains("")) {
      on_path = false;
    }
  }
  const auto at = std::lower_bound(keys.begin(), keys.end(), frame,
                                   [](const Key<T> &k, int f) { return k.frame < f; });
  Key<T> key;
  key.frame = frame;
  key.value = value;
  const NewKeySettings &defaults = new_key_settings();
  const bool copy = defaults.copy_previous && at != keys.begin();
  key_settings_apply(key, copy ? key_settings(*std::prev(at)) : defaults.settings);
  /* Its type is the new-key one even when copying the key before's interpolation. */
  key.type = frame == 0 ? KeyType::Key : defaults.settings.type;
  if (copy && key.interp == Interp::Cycle) {
    /* A cycle key ends a loop; the keys after it start out ordinary. */
    key.interp = defaults.settings.interp == Interp::Cycle ? Interp::Smooth : defaults.settings.interp;
  }
  if (frame == 0 && g_setup_keys_plain) {
    key_settings_apply(key, KeySettings());
  }
  if (constant) {
    key.interp = Interp::Step;
  }
  /* A new key on a place a motion path traces is a corner until Use Handles is turned on. */
  key.use_handles = !(traced && new_keys_corners());
  return *keys.insert(at, key);
}

template<typename T> void keys_curves_to_arriving(std::vector<Key<T>> &keys)
{
  /* Before, a key's curve was for the stretch after it: each key takes the one before's. A Cycle
   * key keeps its loop (it was never a stretch's curve), and the stretch after one was its loop. */
  std::vector<KeySettings> before;
  for (const Key<T> &k : keys) {
    before.push_back(key_settings(k));
  }
  for (size_t i = 0; i < keys.size(); i++) {
    if (keys[i].interp == Interp::Cycle) {
      continue;
    }
    KeySettings s = key_settings(keys[i]);
    const KeySettings from = i > 0 && before[i - 1].interp != Interp::Cycle ? before[i - 1] : KeySettings();
    s.interp = from.interp;
    s.ease = from.ease;
    s.overshoot = from.overshoot;
    s.elastic_amplitude = from.elastic_amplitude;
    s.elastic_period = from.elastic_period;
    s.noise_amplitude = from.noise_amplitude;
    s.noise_frequency = from.noise_frequency;
    s.bezier = from.bezier;
    key_settings_apply(keys[i], s);
  }
}
template void keys_curves_to_arriving(std::vector<Key<float>> &keys);
template void keys_curves_to_arriving(std::vector<Key<float2>> &keys);

template<typename T> bool Channel<T>::remove_key(int frame)
{
  if (frame == FRAME_POSE) {
    if (!posed()) {
      return false;
    }
    keys_changed();
    keys.front().value = keys.front().rest;
    keys.front().rest = T{};
    keys.front().posed = false;
    return true;
  }
  const size_t before = keys.size();
  std::erase_if(keys, [frame](const Key<T> &k) { return k.frame == frame; });
  if (keys.size() != before) {
    keys_changed();
  }
  return keys.size() != before;
}

template struct Channel<float>;
template struct Channel<float2>;

}  // namespace oanim
