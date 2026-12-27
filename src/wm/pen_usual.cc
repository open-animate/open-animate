#include "wm/pen_usual.hh"

#include <algorithm>
#include <cmath>
#include <deque>
#include <filesystem>
#include <fstream>
#include <sstream>

#include "core/app_files.hh"
#include "assets/asset_library.hh"
#include "ops/user_settings.hh"

namespace oanim {

/* The strokes the usual pressure is the middle of, and what it is before any: a light hand's, counted as so many
 * strokes so the first real one doesn't decide it alone. */
static constexpr size_t STROKES_KEPT = 25, STROKES_FIRST = 5;
static constexpr float PRESSURE_FIRST = 0.45f;
/* The least length of a line that tells (screen pixels). */
static constexpr float LINE_LEAST = 12.0f;

static std::deque<float> g_strokes;
static bool g_loaded = false;

static std::filesystem::path file()
{
  const std::string dir = settings_dir();
  return std::filesystem::path(std::u8string(dir.begin(), dir.end())) / "pen-pressure.txt";
}

static std::deque<float> &strokes()
{
  if (!g_loaded) {
    g_loaded = true;
    g_strokes.assign(STROKES_FIRST, PRESSURE_FIRST);
    if (preferences_persistent()) {
      std::ifstream in(file());
      std::deque<float> read;
      for (float p; read.size() < STROKES_KEPT && in >> p;) {
        if (std::isfinite(p) && p >= 0.0f && p <= 1.0f) {
          read.push_back(p);
        }
      }
      if (!read.empty()) {
        g_strokes = std::move(read);
      }
    }
  }
  return g_strokes;
}

float pen_stroke_pressure(const std::vector<InkSample> &samples, float least)
{
  std::vector<std::pair<float, float>> parts;
  float total = 0.0f;
  const InkSample *last = nullptr;
  for (const InkSample &s : samples) {
    if (!std::isfinite(s.pos.x) || !std::isfinite(s.pos.y) || !std::isfinite(s.pressure)) {
      continue;
    }
    if (last) {
      const float went = distance(last->pos, s.pos);
      parts.push_back({std::clamp((last->pressure + s.pressure) * 0.5f, 0.0f, 1.0f), went});
      total += went;
    }
    last = &s;
  }
  if (!(total > 0.0f) || total < least) {
    return -1.0f;
  }
  std::sort(parts.begin(), parts.end());
  float along = 0.0f;
  for (const auto &[pressure, went] : parts) {
    along += went;
    if (along >= total * 0.5f) {
      return pressure;
    }
  }
  return parts.back().first;
}

float pen_usual_pressure()
{
  std::vector<float> sorted(strokes().begin(), strokes().end());
  std::sort(sorted.begin(), sorted.end());
  const size_t n = sorted.size();
  return n == 0 ? PRESSURE_FIRST : (sorted[(n - 1) / 2] + sorted[n / 2]) * 0.5f;
}

void pen_usual_learn(const std::vector<InkSample> &samples, float pixel)
{
  const float pressure = pen_stroke_pressure(samples, LINE_LEAST * pixel);
  if (pressure < 0.0f) {
    return;
  }
  std::deque<float> &kept = strokes();
  kept.push_back(pressure);
  while (kept.size() > STROKES_KEPT) {
    kept.pop_front();
  }
  if (!preferences_persistent()) {
    return;
  }
  std::ostringstream out;
  for (const float p : kept) {
    out << p << '\n';
  }
  file_replace(file(), out.str());
}

void pen_usual_reload()
{
  g_loaded = false;
}

}  // namespace oanim
