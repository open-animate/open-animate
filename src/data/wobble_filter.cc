#include "data/wobble_filter.hh"

#include <algorithm>
#include <cmath>

#include "data/ink_stroke.hh"

namespace oanim {

/* How far to each side the fit reaches at 100 (milliseconds): a hand trembles some 4 to 12 times a second, and a fit has to
 * span a couple of trembles to see past them. */
static constexpr double REACH_MOST = 300.0;
/* The finest shake, taken out even where the movement is kept, is what this share of the reach takes out. */
static constexpr double FINE_SHARE = 0.25;
/* The furthest a tremble moves a place (screen pixels) with Expression at 0. */
static constexpr double TREMBLE_MOST = 40.0;
/* A pen that waited goes on as if it hadn't: times between samples count at most this, and at least a little (ms). */
static constexpr double GAP_LEAST = 1.0, GAP_MOST = 25.0;

struct WobblePlace {
  double x, y, t;
};

/* The place at `i` on the parabola fitted to those within `reach` of it in time, the nearer counting more. */
static WobblePlace fitted(const std::vector<WobblePlace> &places, size_t i, double reach)
{
  const WobblePlace &at = places[i];
  double s0 = 0.0, s1 = 0.0, s2 = 0.0, s3 = 0.0, s4 = 0.0;
  double x0 = 0.0, x1 = 0.0, x2 = 0.0, y0 = 0.0, y1 = 0.0, y2 = 0.0;
  int count = 0;
  const auto add = [&](const WobblePlace &p) {
    const double u = (p.t - at.t) / reach;
    if (std::abs(u) >= 1.0) {
      return false;
    }
    const double near = 1.0 - u * u, w = near * near, wu = w * u, wuu = wu * u;
    const double x = p.x - at.x, y = p.y - at.y;
    s0 += w;
    s1 += wu;
    s2 += wuu;
    s3 += wuu * u;
    s4 += wuu * u * u;
    x0 += w * x;
    x1 += wu * x;
    x2 += wuu * x;
    y0 += w * y;
    y1 += wu * y;
    y2 += wuu * y;
    count++;
    return true;
  };
  for (size_t k = i; k < places.size() && add(places[k]); k++) {
  }
  for (size_t k = i; k > 0 && add(places[k - 1]); k--) {
  }
  const double a = s2 * s4 - s3 * s3, b = s2 * s3 - s1 * s4, c = s1 * s3 - s2 * s2;
  const double det = s0 * a + s1 * b + s2 * c;
  if (count < 4 || det <= 1e-9 * s0 * s0 * s0) {
    return at;
  }
  return {at.x + (x0 * a + x1 * b + x2 * c) / det, at.y + (y0 * a + y1 * b + y2 * c) / det, at.t};
}

std::vector<InkSample> wobble_filtered(const std::vector<InkSample> &samples, int amount, int expression, float pixel,
                                       size_t *r_settled)
{
  if (r_settled) {
    *r_settled = samples.size();
  }
  if (amount <= 0) {
    return samples;
  }
  const double unit = std::max(double(pixel), 1e-12);
  std::vector<WobblePlace> places;
  std::vector<size_t> from;
  double last = 0.0;
  for (size_t i = 0; i < samples.size(); i++) {
    const InkSample &s = samples[i];
    if (!std::isfinite(s.pos.x) || !std::isfinite(s.pos.y)) {
      continue;
    }
    const double now = std::isfinite(s.time) ? s.time * 1000.0 : last;
    const double t = places.empty() ? 0.0 : places.back().t + std::clamp(now - last, GAP_LEAST, GAP_MOST);
    places.push_back({double(s.pos.x) / unit, double(s.pos.y) / unit, t});
    from.push_back(i);
    last = now;
  }
  std::vector<InkSample> out = samples;
  const double reach = REACH_MOST * std::min(amount, 100) / 100.0;
  const double meant = 1.0 - std::clamp(expression, 0, 100) / 100.0;
  const double tremble = TREMBLE_MOST * meant * meant;
  for (size_t i = 0; i < places.size(); i++) {
    const double before = places[i].t, after = places.back().t - places[i].t;
    if (r_settled && after < reach && *r_settled == samples.size()) {
      *r_settled = from[i];
    }
    const double r = std::min({reach, before, after});
    if (r <= GAP_LEAST) {
      continue;
    }
    WobblePlace at = fitted(places, i, r * FINE_SHARE);
    if (tremble > 0.0) {
      const WobblePlace smooth = fitted(places, i, r);
      const double moved = std::hypot(smooth.x - at.x, smooth.y - at.y) / tremble;
      const double take = 1.0 / (1.0 + moved * moved * moved * moved);
      at.x += (smooth.x - at.x) * take;
      at.y += (smooth.y - at.y) * take;
    }
    out[from[i]].pos = float2(float(at.x * unit), float(at.y * unit));
  }
  return out;
}

}  // namespace oanim
