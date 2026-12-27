#include "editors/box_fit.hh"

#include <algorithm>
#include <cmath>

namespace oanim {

std::vector<float2> convex_hull(std::vector<float2> places)
{
  std::sort(places.begin(), places.end(), [](float2 a, float2 b) { return a.x != b.x ? a.x < b.x : a.y < b.y; });
  places.erase(std::unique(places.begin(), places.end(), [](float2 a, float2 b) { return a.x == b.x && a.y == b.y; }),
               places.end());
  if (places.size() < 3) {
    return places;
  }
  std::vector<float2> hull;
  for (const bool lower : {true, false}) {
    const size_t start = hull.size();
    for (size_t i = 0; i < places.size(); i++) {
      const float2 p = lower ? places[i] : places[places.size() - 1 - i];
      while (hull.size() >= start + 2 &&
             double(cross(hull[hull.size() - 1] - hull[hull.size() - 2], p - hull[hull.size() - 2])) <= 0.0)
      {
        hull.pop_back();
      }
      hull.push_back(p);
    }
    /* Each half's last place is the other's first. */
    hull.pop_back();
  }
  return hull;
}

/* The box at `angle` round the places: the topmost one, how far from the middle of the top it is, and the box's width
 * and area. */
struct BoxFit {
  size_t top = 0;
  float off = 0.0f, width = 0.0f, area = 0.0f;
};
static BoxFit fit_at(const std::vector<float2> &p, float angle)
{
  const float2 across(std::cos(angle), std::sin(angle)), up(-across.y, across.x);
  float w0 = 1e30f, w1 = -1e30f, h0 = 1e30f, h1 = -1e30f;
  BoxFit fit;
  for (size_t i = 0; i < p.size(); i++) {
    const float w = dot(p[i], across), h = dot(p[i], up);
    w0 = std::min(w0, w);
    w1 = std::max(w1, w);
    h0 = std::min(h0, h);
    if (h > h1) {
      h1 = h;
      fit.top = i;
    }
  }
  fit.width = w1 - w0;
  fit.area = fit.width * (h1 - h0);
  fit.off = dot(p[fit.top], across) - (w0 + w1) * 0.5f;
  return fit;
}

std::vector<BoxStop> box_fit_stops(const std::vector<float2> &places)
{
  const std::vector<float2> hull = convex_hull(places);
  std::vector<BoxStop> stops;
  if (hull.size() < 2) {
    return stops;
  }
  struct Found {
    BoxStop stop;
    float area;
  };
  std::vector<Found> found;
  float least = 1e30f, most = 0.0f;
  const auto seen = [&](float area) {
    least = std::min(least, area);
    most = std::max(most, area);
  };
  /* Flat on an outer side: the box's top along it (two places: the line between them, from either side). */
  const size_t n = hull.size();
  for (size_t i = 0; i < n; i++) {
    const float2 a = hull[i], b = hull[(i + 1) % n];
    /* Anticlockwise, the outside is to the right of a to b: the box's x axis runs from b to a with that side up. */
    const float angle = std::atan2(a.y - b.y, a.x - b.x);
    const BoxFit fit = fit_at(hull, angle);
    seen(fit.area);
    if (distance(a, b) >= BOX_FIT_SIDE * fit.width) {
      found.push_back({{angle, {a, b}}, fit.area});
    }
  }
  /* On one place: the middle of the top passes over it as the box turns. */
  const int steps = 1440;
  const float full = 2.0f * PI;
  float a = 0.0f;
  BoxFit at_a = fit_at(hull, a);
  for (int k = 0; k < steps; k++) {
    const float b = full * float(k + 1) / float(steps);
    const BoxFit at_b = fit_at(hull, b);
    seen(at_a.area);
    /* From the one place at the top to the next: the flat stops above. */
    if (at_a.top == at_b.top && ((at_a.off < 0.0f) != (at_b.off < 0.0f) || at_a.off == 0.0f) &&
        !(at_a.off == 0.0f && at_b.off == 0.0f))
    {
      float lo = a, hi = b;
      const bool below = at_a.off < 0.0f;
      for (int it = 0; it < 30; it++) {
        const float mid = (lo + hi) * 0.5f;
        ((fit_at(hull, mid).off < 0.0f) == below ? lo : hi) = mid;
      }
      const float angle = at_a.off == 0.0f ? a : (lo + hi) * 0.5f;
      const BoxFit fit = fit_at(hull, angle);
      found.push_back({{angle, {hull[fit.top]}}, fit.area});
    }
    a = b;
    at_a = at_b;
  }
  for (Found &f : found) {
    if (f.stop.at.size() > 1 || f.area <= BOX_FIT_ROOM * least + 1e-6f * most) {
      stops.push_back(std::move(f.stop));
    }
  }
  return stops;
}

std::vector<BoxStop> box_eighth_stops(const Transform2D &to_document)
{
  const Transform2D from = to_document.inverted();
  std::vector<BoxStop> stops;
  for (int k = 0; k < 8; k++) {
    const float a = float(k) * PI / 4.0f;
    const float2 v = from.apply_vector({std::cos(a), std::sin(a)});
    if (length(v) > 1e-12f) {
      stops.push_back({std::atan2(v.y, v.x), {}});
    }
  }
  return stops;
}

float box_stop_near(const BoxStop &stop, float angle)
{
  return angle + std::remainder(stop.angle - angle, 2.0f * PI);
}

const BoxStop *box_nearest_stop(const std::vector<BoxStop> &stops, float angle)
{
  const BoxStop *best = nullptr;
  float off = 1e30f;
  for (const BoxStop &stop : stops) {
    const float d = std::fabs(box_stop_near(stop, angle) - angle);
    /* As near: the one that lies on something (they come first). */
    if (d < off - 1e-5f) {
      off = d;
      best = &stop;
    }
  }
  return best;
}

}  // namespace oanim
