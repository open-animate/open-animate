#include "assets/brushes.hh"
#include "assets/draw_presets.hh"
#include "assets/sculpt_presets.hh"

#ifndef __EMSCRIPTEN__
#  include <SDL3/SDL.h>
#endif

#include <algorithm>
#include <cstdlib>
#include <cctype>
#include <chrono>
#include <cmath>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <functional>
#include <iterator>
#include <list>
#include <map>
#include <mutex>
#include <regex>
#include <set>

#include <miniz.h>
#include <nlohmann/json.hpp>

#include "assets/asset_library.hh"
#include "assets/brush_presets.hh"
#include "core/app_files.hh"
#include "core/log.hh"
#include "core/parallel.hh"
#include "io/oanim_file.hh"

namespace oanim {

namespace fs = std::filesystem;
using json = nlohmann::json;

/* A tip's pictures are halved, no more than BRUSH_PICTURE_HALVINGS times, down to as many pixels as this size square:
 * plenty for dabs a line's width across, and it keeps a library of large brushes small in memory. By their pixels, not
 * their longest side, so a long strip (a ribbon's picture, laid along a line) keeps its width across; never longer
 * than IMAGE_LONGEST either way. Whole halvings, for a stamp reads the picture, its half or its quarter, a texel a
 * tap (raster_traced.cc's tip_sample): scaled to some size between, every texel is a blend of its neighbours and the
 * picture's grain is lost. */
static constexpr int IMAGE_MAX_SIZE = 1280;
/* A picture still over this size square's worth after its halvings is scaled down to it. */
static constexpr int IMAGE_HALVED_MOST = 1280;
static constexpr int IMAGE_LONGEST = 4096;
/* A brush's pictures for a line zoomed in on (brush_images_full): their own pixels up to this size square's worth, so a
 * stamp bigger on the screen than IMAGE_MAX_SIZE shows the detail its picture has. */
static constexpr int IMAGE_FULL_SIZE = 2048;
/* Papers keep their own pixels up to this many a side's worth: a paper drawn small is read at a halving of the picture
 * (traced_paper_level), and halving the picture itself keeps its grain where resampling it would blur it. */
static constexpr int GRAIN_MAX_SIZE = 2048;

static fs::path path_from_utf8(const std::string &path)
{
  return fs::path(std::u8string(path.begin(), path.end()));
}

static std::string path_to_utf8(const fs::path &path)
{
  const std::u8string s = path.u8string();
  return std::string(s.begin(), s.end());
}

static std::string lower(std::string s)
{
  std::transform(s.begin(), s.end(), s.begin(), [](unsigned char c) { return char(std::tolower(c)); });
  return s;
}

static bool is_png(const fs::path &p)
{
  return lower(path_to_utf8(p.extension())) == ".png";
}

/* Whether file name `a` comes before `b` as people number pictures: by the name without its extension, numbers by
 * their value. So "Tip.png", "Tip 2.png", ... "Tip 10.png" keep their order (by the whole name "Tip 2.png" would come
 * first, its space before the dot, and "Tip 10.png" before "Tip 2.png"). */
bool picture_name_before(const std::string &a, const std::string &b)
{
  const std::string sa = path_to_utf8(path_from_utf8(a).stem()), sb = path_to_utf8(path_from_utf8(b).stem());
  const auto digit = [](char c) { return c >= '0' && c <= '9'; };
  size_t i = 0, j = 0;
  while (i < sa.size() && j < sb.size()) {
    if (digit(sa[i]) && digit(sb[j])) {
      size_t i1 = i, j1 = j;
      while (i1 < sa.size() && digit(sa[i1])) {
        i1++;
      }
      while (j1 < sb.size() && digit(sb[j1])) {
        j1++;
      }
      /* The numbers' values: without their leading zeros, a longer one is larger. */
      size_t i0 = i, j0 = j;
      while (i0 + 1 < i1 && sa[i0] == '0') {
        i0++;
      }
      while (j0 + 1 < j1 && sb[j0] == '0') {
        j0++;
      }
      const std::string na = sa.substr(i0, i1 - i0), nb = sb.substr(j0, j1 - j0);
      if (na.size() != nb.size()) {
        return na.size() < nb.size();
      }
      if (na != nb) {
        return na < nb;
      }
      i = i1;
      j = j1;
      continue;
    }
    if (sa[i] != sb[j]) {
      return (unsigned char)sa[i] < (unsigned char)sb[j];
    }
    i++;
    j++;
  }
  if (sa.size() - i != sb.size() - j) {
    return sa.size() - i < sb.size() - j;
  }
  return a < b;
}

/* The PNGs of a multi-brush folder, in name order (picture_name_before). */
static std::vector<std::string> folder_pngs(const fs::path &folder)
{
  std::vector<std::string> files;
  std::error_code ec;
  for (const fs::directory_entry &e : fs::directory_iterator(folder, ec)) {
    if (e.is_regular_file(ec) && is_png(e.path())) {
      files.push_back(path_to_utf8(e.path()));
    }
  }
  std::sort(files.begin(), files.end(), picture_name_before);
  return files;
}

/* --- Brush Shapes ------------------------------------------------------------------------- */

void brushes_scan(const std::string &folder, std::vector<Brush> &r_brushes)
{
  const fs::path root = path_from_utf8(folder);
  std::error_code ec;
  if (!fs::is_directory(root, ec)) {
    return;
  }
  std::vector<fs::path> entries;
  for (const fs::directory_entry &e : fs::directory_iterator(root, ec)) {
    entries.push_back(e.path());
  }
  std::sort(entries.begin(), entries.end());
  for (const fs::path &p : entries) {
    Brush brush;
    if (fs::is_regular_file(p, ec) && is_png(p)) {
      brush.name = text_readable(path_to_utf8(p.stem()));
      brush.files.push_back(path_to_utf8(p));
    }
    else if (fs::is_directory(p, ec)) {
      brush.name = text_readable(path_to_utf8(p.filename()));
      brush.files = folder_pngs(p);
    }
    if (brush.files.empty()) {
      continue;
    }
    brush.defaults.name = brush.name;
    r_brushes.push_back(std::move(brush));
  }
}

static std::vector<Brush> &library()
{
  static std::vector<Brush> brushes;
  return brushes;
}

const std::vector<Brush> &brushes()
{
  return library();
}

static std::vector<Brush> &packed()
{
  static std::vector<Brush> brushes;
  return brushes;
}

const Brush *brush_find_in_library(const std::string &name)
{
  if (name.empty()) {
    return nullptr;
  }
  for (const Brush &b : library()) {
    if (b.name == name) {
      return &b;
    }
  }
  return nullptr;
}

static const Brush &round_tip()
{
  static const Brush b = [] {
    Brush r;
    r.name = BRUSH_ROUND_TIP;
    r.round_tip = true;
    r.loaded = true;
    /* A hard round tip: tight spacing, so the line reads as a line. */
    r.defaults.name = BRUSH_ROUND_TIP;
    r.defaults.spacing = 0.1f;
    brush_tip_order_set(r.defaults, int(BrushTipOrder::InTurn));
    return r;
  }();
  return b;
}

std::string brush_display_name(const std::string &name)
{
  return name == BRUSH_ROUND_TIP ? std::string("Round") : name;
}

float brush_falloff_at(const BrushSettings &settings, float t, int seed)
{
  t = std::isfinite(t) ? std::clamp(t, 0.0f, 1.0f) : 1.0f;
  const BrushFalloff falloff = BrushFalloff(std::clamp(settings.falloff, 0, BRUSH_FALLOFF_COUNT - 1));
  ProportionalFalloff shape = ProportionalFalloff::Smooth;
  switch (falloff) {
    case BrushFalloff::Constant:
      return 1.0f;
    case BrushFalloff::Custom:
      if (!settings.falloff_curve.empty()) {
        return std::clamp(timing_progress(settings.falloff_curve, t), 0.0f, 1.0f);
      }
      shape = ProportionalFalloff::Smooth;
      break;
    case BrushFalloff::Smooth:
      shape = ProportionalFalloff::Smooth;
      break;
    case BrushFalloff::Sphere:
      shape = ProportionalFalloff::Sphere;
      break;
    case BrushFalloff::Root:
      shape = ProportionalFalloff::Root;
      break;
    case BrushFalloff::InverseSquare:
      shape = ProportionalFalloff::InverseSquare;
      break;
    case BrushFalloff::Sharp:
      shape = ProportionalFalloff::Sharp;
      break;
    case BrushFalloff::Linear:
      shape = ProportionalFalloff::Linear;
      break;
    case BrushFalloff::Random:
      shape = ProportionalFalloff::Random;
      break;
    case BrushFalloff::Sine:
      /* A quarter of a wave, flat in the middle and steepest at the edge (a taper's Sine read from the edge in). */
      return std::cos(t * PI * 0.5f);
  }
  /* The falloff shapes proportional editing uses. */
  return std::clamp(proportional_weight(shape, t, 1.0f, seed), 0.0f, 1.0f);
}

TimingCurve brush_falloff_curve(BrushFalloff falloff)
{
  /* From the middle at full strength (x 0) to the edge (x 1); the middle's out handle and the edge's in handle. */
  float2 out{1.0f / 3.0f, 0.0f}, in{-1.0f / 3.0f, 0.0f};
  float edge = 0.0f;
  switch (falloff) {
    case BrushFalloff::Constant:
      edge = 1.0f;
      break;
    case BrushFalloff::Smooth:
    case BrushFalloff::Custom:
      break;
    case BrushFalloff::Sphere:
      /* A quarter circle: handles 0.5523 of its radius. */
      out = {0.5523f, 0.0f};
      in = {0.0f, 0.5523f};
      break;
    case BrushFalloff::Root:
      /* Leaving the middle at half the slope down, reaching the edge straight down. */
      out = {1.0f / 3.0f, -1.0f / 6.0f};
      in = {0.0f, 0.47f};
      break;
    case BrushFalloff::InverseSquare:
      in = {-1.0f / 3.0f, 2.0f / 3.0f};
      break;
    case BrushFalloff::Sharp:
      out = {1.0f / 3.0f, -2.0f / 3.0f};
      break;
    case BrushFalloff::Linear:
    case BrushFalloff::Random:
      out = {1.0f / 3.0f, -1.0f / 3.0f};
      in = {-1.0f / 3.0f, 1.0f / 3.0f};
      break;
    case BrushFalloff::Sine:
      /* Leaving the middle flat, reaching the edge at the wave's slope (pi / 2). */
      in = {-1.0f / 3.0f, PI / 6.0f};
      break;
  }
  TimingCurve c;
  c.points.resize(2);
  c.points[0].co = {0.0f, 1.0f};
  c.points[0].out = out;
  c.points[1].co = {1.0f, edge};
  c.points[1].in = in;
  return c;
}

const char *brush_falloff_name(BrushFalloff falloff)
{
  static const char *const names[BRUSH_FALLOFF_COUNT] = {"Constant", "Smooth", "Sphere", "Root",  "Inverse Square",
                                                         "Sharp",    "Linear", "Random", "Custom",
                                                         "Sine"};
  return names[std::clamp(int(falloff), 0, BRUSH_FALLOFF_COUNT - 1)];
}

TimingCurve taper_shape_curve(BrushFalloff shape)
{
  const TimingCurve from = brush_falloff_curve(shape);
  TimingCurve c;
  for (auto it = from.points.rbegin(); it != from.points.rend(); ++it) {
    TimingPoint p = *it;
    p.co.x = 1.0f - it->co.x;
    p.in = {-it->out.x, it->out.y};
    p.out = {-it->in.x, it->in.y};
    c.points.push_back(p);
  }
  return c;
}

std::string brush_falloff_curve_string(const TimingCurve &curve)
{
  std::string text;
  char buf[160];
  for (const TimingPoint &p : curve.points) {
    std::snprintf(buf, sizeof(buf), "%s%.6g,%.6g,%.6g,%.6g,%.6g,%.6g,%d", text.empty() ? "" : ";", p.co.x, p.co.y,
                  p.in.x, p.in.y, p.out.x, p.out.y, p.aligned ? 1 : 0);
    text += buf;
  }
  return text;
}

bool brush_falloff_curve_parse(const std::string &text, TimingCurve &r_curve)
{
  TimingCurve curve;
  size_t at = 0;
  while (at < text.size()) {
    const size_t stop = std::min(text.find(';', at), text.size());
    const std::string piece = text.substr(at, stop - at);
    float v[7];
    int n = 0;
    const char *s = piece.c_str();
    while (n < 7) {
      char *end = nullptr;
      v[n] = std::strtof(s, &end);
      if (end == s) {
        return false;
      }
      n++;
      s = end;
      if (n < 7) {
        if (*s != ',') {
          return false;
        }
        s++;
      }
    }
    if (*s != 0) {
      return false;
    }
    TimingPoint p;
    p.co = {v[0], v[1]};
    p.in = {v[2], v[3]};
    p.out = {v[4], v[5]};
    p.aligned = v[6] != 0.0f;
    curve.points.push_back(p);
    at = stop + 1;
  }
  r_curve = std::move(curve);
  return true;
}

namespace {

/* A falloff as strengths at 1024 steps from a stamp's middle to its edge, or none (Constant, or Random, worked out for
 * each pixel). */
struct FalloffTable {
  std::vector<float> steps;
  bool random = false;
  float at(const BrushSettings &s, float t, int seed) const
  {
    if (random || steps.empty()) {
      return brush_falloff_at(s, t, seed);
    }
    const float f = std::clamp(t, 0.0f, 1.0f) * float(steps.size() - 1);
    const size_t i = std::min(size_t(f), steps.size() - 2);
    return steps[i] + (steps[i + 1] - steps[i]) * (f - float(i));
  }
};

FalloffTable falloff_table(const BrushSettings &s)
{
  FalloffTable table;
  table.random = s.falloff == int(BrushFalloff::Random);
  if (!table.random) {
    table.steps.resize(1025);
    for (size_t i = 0; i < table.steps.size(); i++) {
      table.steps[i] = brush_falloff_at(s, float(i) / 1024.0f, 0);
    }
  }
  return table;
}

/* What a falloff's stamps are told apart by: its kind, and a Custom one's points. */
uint64_t falloff_key(const BrushSettings &s)
{
  uint64_t h = 1469598103934665603ull ^ uint64_t(s.falloff + 1);
  const auto mix = [&h](float v) {
    uint32_t bits;
    std::memcpy(&bits, &v, sizeof(bits));
    h = (h ^ bits) * 1099511628211ull;
  };
  if (s.falloff == int(BrushFalloff::Custom)) {
    for (const TimingPoint &p : s.falloff_curve.points) {
      for (const float v : {p.co.x, p.co.y, p.in.x, p.in.y, p.out.x, p.out.y}) {
        mix(v);
      }
    }
  }
  return h;
}

/* A pixel's number for Random. */
int pixel_seed(int x, int y)
{
  return x * 7919 + y * 104729 + 13;
}

}  // namespace

/* A stamp faded in from its edge by a falloff: each pixel as strong as the falloff is at its depth inside the shape (its
 * edge 1 of the way out, its deepest point the middle). Its shape is its coverage smoothed a little and cut at half the
 * most, so a grainy stamp's holes don't count as edges; inside it the grain stays as it was. */
static BrushImage brush_image_softened(const BrushImage &from, const BrushSettings &settings, const FalloffTable &table)
{
  BrushImage out = from;
  const int w = from.width, h = from.height;
  if (w <= 0 || h <= 0 || from.rgba.size() < size_t(w) * size_t(h) * 4) {
    return out;
  }
  const size_t count = size_t(w) * size_t(h);
  std::vector<float> cover(count), pass(count);
  for (size_t i = 0; i < count; i++) {
    cover[i] = float(from.rgba[i * 4 + 3]) / 255.0f;
  }
  /* Smoothed: a box each way, twice. */
  const int reach = std::max(1, int(std::lround(float(std::max(w, h)) * 0.02f)));
  for (int round = 0; round < 2; round++) {
    for (int y = 0; y < h; y++) {
      for (int x = 0; x < w; x++) {
        float sum = 0.0f;
        for (int k = std::max(0, x - reach); k <= std::min(w - 1, x + reach); k++) {
          sum += cover[size_t(y) * w + k];
        }
        pass[size_t(y) * w + x] = sum / float(2 * reach + 1);
      }
    }
    for (int y = 0; y < h; y++) {
      for (int x = 0; x < w; x++) {
        float sum = 0.0f;
        for (int k = std::max(0, y - reach); k <= std::min(h - 1, y + reach); k++) {
          sum += pass[size_t(k) * w + x];
        }
        cover[size_t(y) * w + x] = sum / float(2 * reach + 1);
      }
    }
  }
  const float most = *std::max_element(cover.begin(), cover.end());
  if (most <= 0.0f) {
    return out;
  }
  /* How far each pixel is inside the shape (past the image's sides is outside), two passes each way. */
  constexpr float BIG = 1e9f, DIAGONAL = 1.41421356f;
  std::vector<float> depth(count);
  for (size_t i = 0; i < count; i++) {
    depth[i] = cover[i] >= most * 0.5f ? BIG : 0.0f;
  }
  const auto at = [&](int x, int y) { return x < 0 || y < 0 || x >= w || y >= h ? 0.0f : depth[size_t(y) * w + x]; };
  for (int y = 0; y < h; y++) {
    for (int x = 0; x < w; x++) {
      float &d = depth[size_t(y) * w + x];
      if (d > 0.0f) {
        d = std::min({d, at(x - 1, y) + 1.0f, at(x, y - 1) + 1.0f, at(x - 1, y - 1) + DIAGONAL, at(x + 1, y - 1) + DIAGONAL});
      }
    }
  }
  for (int y = h - 1; y >= 0; y--) {
    for (int x = w - 1; x >= 0; x--) {
      float &d = depth[size_t(y) * w + x];
      if (d > 0.0f) {
        d = std::min({d, at(x + 1, y) + 1.0f, at(x, y + 1) + 1.0f, at(x + 1, y + 1) + DIAGONAL, at(x - 1, y + 1) + DIAGONAL});
      }
    }
  }
  const float deepest = std::max(*std::max_element(depth.begin(), depth.end()), 1e-3f);
  for (int y = 0; y < h; y++) {
    for (int x = 0; x < w; x++) {
      const size_t i = size_t(y) * w + x;
      const float a = table.at(settings, 1.0f - depth[i] / deepest, pixel_seed(x, y));
      for (int c = 0; c < 4; c++) {
        out.rgba[i * 4 + c] = uint8_t(std::lround(float(from.rgba[i * 4 + c]) * a));
      }
    }
  }
  return out;
}

/* The Round tip faded by a falloff from its middle out: its edge a pixel soft. */
static BrushImage round_tip_image(const BrushSettings &settings, const FalloffTable &table)
{
  BrushImage image;
  const int size = 128;
  image.width = image.height = size;
  image.rgba.resize(size_t(size) * size * 4);
  for (int y = 0; y < size; y++) {
    for (int x = 0; x < size; x++) {
      const float dx = (float(x) + 0.5f) / float(size) * 2.0f - 1.0f, dy = (float(y) + 0.5f) / float(size) * 2.0f - 1.0f;
      const float r = std::sqrt(dx * dx + dy * dy);
      float a = r < 1.0f ? table.at(settings, r, pixel_seed(x, y)) : 0.0f;
      a *= std::clamp((1.0f - r) * float(size) * 0.5f, 0.0f, 1.0f);
      const uint8_t v = uint8_t(std::lround(std::clamp(a, 0.0f, 1.0f) * 255.0f));
      uint8_t *px = &image.rgba[(size_t(y) * size + x) * 4];
      px[0] = px[1] = px[2] = px[3] = v;
    }
  }
  return image;
}

namespace {

struct MadeTips {
  std::vector<BrushImage> images;
  double used = 0.0;
};

std::mutex g_tips_lock;
/* By the brush's first image's id (0 for the Round tip) and the falloff's key. */
std::map<std::pair<uint64_t, uint64_t>, MadeTips> g_tips;
std::vector<uint64_t> g_tips_dropped;
uint64_t g_tips_dropped_base = 0;
uint64_t g_tips_next_id = uint64_t(1) << 50;
/* Kept however long ago they were asked for while there are no more than this many; past it, those not asked for in
 * the last two seconds go, oldest first. */
constexpr size_t TIPS_KEPT = 24;

double seconds_now()
{
  return std::chrono::duration<double>(std::chrono::steady_clock::now().time_since_epoch()).count();
}

}  // namespace

const std::vector<BrushImage> &brush_tip_images(const Brush &brush, const BrushSettings &settings, bool full)
{
  static const std::vector<BrushImage> none;
  const std::vector<BrushImage> *from = nullptr;
  if (!brush.round_tip) {
    /* Without Anti-aliasing a stamp reads the picture texel it falls in (tip_sample's one tap): from the picture at
     * its own size, as the reference reads it. Made smaller to load, a crisp picture (hatching, a stippled tone) is
     * averaged into greys its stamps then lay as greys, where the reference's are solid ink. */
    full = full || !(settings.anti_alias > 0.0f);
    from = &brush_images_read(brush, settings.tip_image_mode, full);
    /* Constant: as drawn. */
    if (settings.falloff == int(BrushFalloff::Constant) || from->empty()) {
      return *from;
    }
  }
  const std::pair<uint64_t, uint64_t> key{from ? from->front().id : 0, falloff_key(settings)};
  const double now = seconds_now();
  const std::lock_guard<std::mutex> hold(g_tips_lock);
  if (auto it = g_tips.find(key); it != g_tips.end()) {
    it->second.used = now;
    return it->second.images;
  }
  if (g_tips.size() >= TIPS_KEPT) {
    std::vector<std::pair<double, std::pair<uint64_t, uint64_t>>> old;
    for (const auto &[k, made] : g_tips) {
      if (made.used < now - 2.0) {
        old.push_back({made.used, k});
      }
    }
    std::sort(old.begin(), old.end());
    for (size_t i = 0; i < old.size() && g_tips.size() >= TIPS_KEPT; i++) {
      for (const BrushImage &image : g_tips[old[i].second].images) {
        g_tips_dropped.push_back(image.id);
      }
      g_tips.erase(old[i].second);
    }
    if (g_tips_dropped.size() > 4096) {
      g_tips_dropped.erase(g_tips_dropped.begin(), g_tips_dropped.begin() + 2048);
      g_tips_dropped_base += 2048;
    }
  }
  MadeTips &made = g_tips[key];
  made.used = now;
  const FalloffTable table = falloff_table(settings);
  if (from) {
    for (const BrushImage &image : *from) {
      made.images.push_back(brush_image_softened(image, settings, table));
    }
  }
  else {
    made.images.push_back(round_tip_image(settings, table));
  }
  for (BrushImage &image : made.images) {
    image.id = g_tips_next_id++;
  }
  return made.images.empty() ? none : made.images;
}

void brush_tip_images_dropped(uint64_t &cursor, std::vector<uint64_t> &r_ids)
{
  const std::lock_guard<std::mutex> hold(g_tips_lock);
  const uint64_t end = g_tips_dropped_base + g_tips_dropped.size();
  for (uint64_t i = std::max(cursor, g_tips_dropped_base); i < end; i++) {
    r_ids.push_back(g_tips_dropped[size_t(i - g_tips_dropped_base)]);
  }
  cursor = end;
}

static uint64_t g_brushes_generation = 1;

uint64_t brushes_generation()
{
  return g_brushes_generation;
}

/* Lists: what points at one stays good as others are added. */
static std::list<Brush> &carried_tips()
{
  static std::list<Brush> list;
  return list;
}

static std::list<Grain> &carried_grains()
{
  static std::list<Grain> list;
  return list;
}

const Brush *brush_carried(const std::string &name)
{
  for (const Brush &b : carried_tips()) {
    if (b.name == name) {
      return &b;
    }
  }
  return nullptr;
}

const Grain *grain_carried(const std::string &name)
{
  for (const Grain &g : carried_grains()) {
    if (g.name == name) {
      return &g;
    }
  }
  return nullptr;
}

void brush_carry(Brush brush)
{
  if (brush.name.empty() || brush_carried(brush.name)) {
    return;
  }
  parallel_background_wait();
  g_brushes_generation++;
  carried_tips().push_back(std::move(brush));
}

void grain_carry(Grain grain)
{
  if (grain.name.empty() || grain_carried(grain.name)) {
    return;
  }
  parallel_background_wait();
  g_brushes_generation++;
  carried_grains().push_back(std::move(grain));
}

static std::vector<Brush> &guest_tips()
{
  static std::vector<Brush> list;
  return list;
}

static std::vector<Grain> &guest_grains()
{
  static std::vector<Grain> list;
  return list;
}

void brushes_set_guests(std::vector<Brush> tips, std::vector<Grain> papers)
{
  if (tips.empty() && papers.empty() && guest_tips().empty() && guest_grains().empty()) {
    return;
  }
  parallel_background_wait();
  g_brushes_generation++;
  guest_tips() = std::move(tips);
  guest_grains() = std::move(papers);
}

const Brush *brush_find(const std::string &name)
{
  if (!name.empty() && name[0] == BRUSH_GUEST) {
    for (const Brush &b : guest_tips()) {
      if (b.name == name) {
        return &b;
      }
    }
    return nullptr;
  }
  if (name == BRUSH_ROUND_TIP) {
    return &round_tip();
  }
  if (const Brush *b = brush_find_in_library(name)) {
    return b;
  }
  for (const Brush &b : packed()) {
    if (b.name == name && !name.empty()) {
      return &b;
    }
  }
  return brush_carried(name);
}

void brushes_set_packed(std::vector<Brush> brushes)
{
  /* Stamps being made in the background read the brushes (SceneRenderer::stamps_ask). */
  parallel_background_wait();
  g_brushes_generation++;
  /* Keep the ones already loaded (their images and GPU textures), by name and bytes. */
  for (Brush &b : brushes) {
    for (Brush &old : packed()) {
      /* (The iPad's engine's brushes carry no bytes: their pictures' names, which hold a hash of them, tell.) */
      if (old.name == b.name && old.data == b.data && old.files == b.files) {
        b = std::move(old);
        break;
      }
    }
  }
  packed() = std::move(brushes);
}

bool brush_shape_bytes(const std::string &name, std::vector<std::string> &r_files, std::vector<std::string> &r_data)
{
  r_files.clear();
  r_data.clear();
  const Brush *brush = brush_find(name);
  if (!brush) {
    return false;
  }
  if (!brush->data.empty()) {
    for (size_t i = 0; i < brush->data.size(); i++) {
      r_files.push_back(std::to_string(i + 1) + ".png");
      r_data.push_back(brush->data[i]);
    }
    return true;
  }
  for (const std::string &file : brush->files) {
    std::ifstream in(path_from_utf8(file), std::ios::binary);
    if (!in) {
      return false;
    }
    r_files.push_back(path_to_utf8(path_from_utf8(file).filename()));
    r_data.emplace_back((std::istreambuf_iterator<char>(in)), std::istreambuf_iterator<char>());
  }
  return true;
}

void brushes_reload()
{
  g_brushes_generation++;
  std::vector<Brush> found;
  brushes_scan(asset_library_shapes_dir(), found);
  std::sort(found.begin(), found.end(), [](const Brush &a, const Brush &b) { return lower(a.name) < lower(b.name); });
  /* Two shapes with one name (a PNG and a folder of the same name): the first wins. */
  found.erase(std::unique(found.begin(), found.end(), [](const Brush &a, const Brush &b) { return a.name == b.name; }),
              found.end());
  /* Then the shapes that come with the app, unless the library has its own by that name. */
  std::vector<Brush> shipped;
  brushes_scan(builtin_shapes_dir(), shipped);
  for (Brush &b : shipped) {
    if (std::none_of(found.begin(), found.end(), [&](const Brush &f) { return f.name == b.name; })) {
      found.push_back(std::move(b));
    }
  }
  std::sort(found.begin(), found.end(), [](const Brush &a, const Brush &b) { return lower(a.name) < lower(b.name); });
  parallel_background_wait();
  library() = std::move(found);
  library_brush_presets_reload();
  sculpt_presets_reload();
  draw_presets_reload();
  grains_reload();
}

static std::vector<Grain> &grain_list()
{
  static std::vector<Grain> list;
  return list;
}

void grains_reload()
{
  std::vector<Grain> found;
  for (const std::string &dir : {asset_library_grains_dir(), builtin_grains_dir()}) {
    std::error_code ec;
    if (dir.empty() || !fs::is_directory(path_from_utf8(dir), ec)) {
      continue;
    }
    for (const fs::directory_entry &e : fs::directory_iterator(path_from_utf8(dir), ec)) {
      if (!e.is_regular_file(ec) || !is_png(e.path())) {
        continue;
      }
      Grain g;
      g.name = text_readable(path_to_utf8(e.path().stem()));
      g.file = path_to_utf8(e.path());
      if (std::none_of(found.begin(), found.end(), [&](const Grain &f) { return f.name == g.name; })) {
        found.push_back(std::move(g));
      }
    }
  }
  std::sort(found.begin(), found.end(), [](const Grain &a, const Grain &b) { return lower(a.name) < lower(b.name); });
  grain_list() = std::move(found);
}

/* Held while a tip's or paper's pictures are looked up, and loaded the first time: drawings are made side by side, and
 * a thread that found them marked as loaded while another was still reading them took the brush to have none, so its
 * line was drawn (and kept) solid. Taken again by the same thread: reading a tip one way reads it as Auto first. */
static std::recursive_mutex g_pictures_lock;

/* `read`: a BrushTipImageMode, how the picture is read (Auto: as colour if a fair share of it is). */
static bool image_load(const std::string &file, const std::string *bytes, BrushImage &r_image, bool *r_color,
                       int max_size = IMAGE_MAX_SIZE, int read = 0, bool *r_reduced = nullptr, bool tip = true);

const std::vector<Grain> &grains()
{
  return grain_list();
}

/* A paper by name: the library's (or the app's), else one an open file carries. */
static const Grain *grain_find(const std::string &name)
{
  for (const Grain &g : !name.empty() && name[0] == BRUSH_GUEST ? guest_grains() : grain_list()) {
    if (g.name == name) {
      return &g;
    }
  }
  return grain_carried(name);
}

bool grain_bytes(const std::string &name, std::string &r_bytes)
{
  const Grain *g = grain_find(name);
  if (!g) {
    return false;
  }
  if (!g->data.empty()) {
    r_bytes = g->data;
    return true;
  }
  std::ifstream in(path_from_utf8(g->file), std::ios::binary);
  r_bytes.assign(std::istreambuf_iterator<char>(in), std::istreambuf_iterator<char>());
  return !r_bytes.empty();
}

const BrushImage *grain_image(const std::string &name)
{
  const std::lock_guard<std::recursive_mutex> hold(g_pictures_lock);
  if (const Grain *found = grain_find(name)) {
    const Grain &g = *found;
    if (!g.loaded) {
      static uint64_t next_id = uint64_t(1) << 48;
      g.loaded = true;
      bool color = false;
      if (image_load(g.file, g.data.empty() ? nullptr : &g.data, g.image, &color, GRAIN_MAX_SIZE, int(BrushTipImageMode::Ink),
                     nullptr, false))
      {
        g.image.id = next_id++;
      }
      else {
        g.image = BrushImage();
      }
    }
    return g.image.rgba.empty() ? nullptr : &g.image;
  }
  return nullptr;
}

bool grain_pixels(const std::string &name, BrushImagePixels &r)
{
  const Grain *g = grain_find(name);
  return g && brush_image_pixels(g->file, g->data.empty() ? nullptr : &g->data, GRAIN_MAX_SIZE, r);
}

#ifdef __EMSCRIPTEN__
void grain_put(const std::string &name, BrushImagePixels pixels)
{
  /* Kept under a file name of its own, read by grain_image as the PC reads the grain's file. Stamps already made
   * without it (it comes after the layers that use it) are made again: kept ones go by the brushes' generation. */
  parallel_background_wait();
  g_brushes_generation++;
  static uint64_t serial = 0;
  const std::string file = "grain/" + std::to_string(++serial) + "/" + name;
  brush_image_pixels_put(file, GRAIN_MAX_SIZE, std::move(pixels));
  std::vector<Grain> &list = grain_list();
  std::erase_if(list, [&](const Grain &g) { return g.name == name; });
  Grain g;
  g.name = name;
  g.file = file;
  list.push_back(std::move(g));
}
#endif

/* Reads one image: ink brushes become white with coverage as alpha (dark ink on white, times
 * the image's own alpha); colour images keep their colours, premultiplied. */
#ifdef __EMSCRIPTEN__
/* The iPad's page decodes no PNGs: the PC's decoded pixels are put here (brush_image_pixels_put), so its stamps are
 * the PC's to the byte. */
static std::map<std::pair<std::string, int>, BrushImagePixels> &web_pixels()
{
  static std::map<std::pair<std::string, int>, BrushImagePixels> pixels;
  return pixels;
}

void brush_image_pixels_put(const std::string &file, int max_size, BrushImagePixels pixels)
{
  web_pixels()[{file, max_size}] = std::move(pixels);
}

bool brush_image_pixels(const std::string &file, const std::string * /*bytes*/, int max_size, BrushImagePixels &r,
                        bool /*tip*/)
{
  const auto it = web_pixels().find({file, max_size});
  if (it == web_pixels().end()) {
    return false;
  }
  r = it->second;
  return true;
}
#else
/* An RGBA32 picture made `w` x `h` (no larger), each new pixel the mean of the old pixels it covers, weighted by how
 * much of each it covers (an area average, one way then the other). A linear filter reads only the four old pixels
 * nearest each new one's middle: shrunk to a quarter, three in four of the old pixels were never read, and a picture
 * of thin lines (hatching) came out with most of its lines missing, or none. */
static SDL_Surface *image_shrunk(SDL_Surface *src, int w, int h)
{
  SDL_Surface *dst = SDL_CreateSurface(w, h, SDL_PIXELFORMAT_RGBA32);
  if (!dst) {
    return nullptr;
  }
  /* For each new column (or row), the old ones it covers and how much of each. */
  struct Span {
    int first = 0;
    std::vector<float> weights;
  };
  const auto spans = [](int from, int to) {
    std::vector<Span> out;
    out.resize(size_t(to));
    const double step = double(from) / double(to);
    for (int i = 0; i < to; i++) {
      const double a = i * step, b = (i + 1) * step;
      Span &s = out[size_t(i)];
      s.first = int(std::floor(a));
      const int last = std::min(from - 1, int(std::ceil(b)) - 1);
      for (int k = s.first; k <= last; k++) {
        s.weights.push_back(float((std::min(b, double(k + 1)) - std::max(a, double(k))) / step));
      }
    }
    return out;
  };
  const std::vector<Span> xs = spans(src->w, w), ys = spans(src->h, h);
  /* Across first, into floats a row of new columns per old row. */
  std::vector<float> across(size_t(src->h) * size_t(w) * 4, 0.0f);
  for (int y = 0; y < src->h; y++) {
    const uint8_t *row = static_cast<const uint8_t *>(src->pixels) + size_t(y) * src->pitch;
    float *out = &across[size_t(y) * size_t(w) * 4];
    for (int x = 0; x < w; x++) {
      const Span &s = xs[size_t(x)];
      for (size_t k = 0; k < s.weights.size(); k++) {
        const uint8_t *px = row + size_t(s.first + int(k)) * 4;
        for (int c = 0; c < 4; c++) {
          out[x * 4 + c] += s.weights[k] * float(px[c]);
        }
      }
    }
  }
  for (int y = 0; y < h; y++) {
    const Span &s = ys[size_t(y)];
    uint8_t *row = static_cast<uint8_t *>(dst->pixels) + size_t(y) * dst->pitch;
    for (int x = 0; x < w; x++) {
      float sum[4] = {0.0f, 0.0f, 0.0f, 0.0f};
      for (size_t k = 0; k < s.weights.size(); k++) {
        const float *px = &across[(size_t(s.first + int(k)) * size_t(w) + size_t(x)) * 4];
        for (int c = 0; c < 4; c++) {
          sum[c] += s.weights[k] * px[c];
        }
      }
      for (int c = 0; c < 4; c++) {
        row[x * 4 + c] = uint8_t(std::clamp(int(std::lround(sum[c])), 0, 255));
      }
    }
  }
  return dst;
}

/* An RGBA32 picture at half its size (an odd last row or column left out), each pixel the mean of four. */
static SDL_Surface *image_halved(SDL_Surface *src)
{
  SDL_Surface *dst = SDL_CreateSurface(std::max(src->w / 2, 1), std::max(src->h / 2, 1), SDL_PIXELFORMAT_RGBA32);
  if (!dst) {
    return nullptr;
  }
  for (int y = 0; y < dst->h; y++) {
    const uint8_t *up = static_cast<const uint8_t *>(src->pixels) + size_t(2 * y) * src->pitch;
    const uint8_t *down = static_cast<const uint8_t *>(src->pixels) + size_t(std::min(2 * y + 1, src->h - 1)) * src->pitch;
    uint8_t *out = static_cast<uint8_t *>(dst->pixels) + size_t(y) * dst->pitch;
    for (int x = 0; x < dst->w; x++) {
      const int l = 2 * x * 4, r = std::min(2 * x + 1, src->w - 1) * 4;
      for (int c = 0; c < 4; c++) {
        out[x * 4 + c] = uint8_t((int(up[l + c]) + int(up[r + c]) + int(down[l + c]) + int(down[r + c]) + 2) / 4);
      }
    }
  }
  return dst;
}

bool brush_image_pixels(const std::string &file, const std::string *bytes, int max_size, BrushImagePixels &r, bool tip)
{
  SDL_Surface *loaded = bytes ? SDL_LoadPNG_IO(SDL_IOFromConstMem(bytes->data(), bytes->size()), true)
                              : SDL_LoadPNG(file.c_str());
  if (!loaded) {
    return false;
  }
  SDL_Surface *rgba = SDL_ConvertSurface(loaded, SDL_PIXELFORMAT_RGBA32);
  SDL_DestroySurface(loaded);
  if (!rgba) {
    return false;
  }
  const int longest = std::max(rgba->w, rgba->h);
  const double pixels = double(rgba->w) * double(rgba->h), most = double(max_size) * double(max_size);
  r.reduced = pixels > most || longest > IMAGE_LONGEST;
  if (r.reduced) {
    /* Shrunk with its colours weighted by their alpha (premultiplied, then back): shrunk as they are, the colour of
     * pixels that show nothing (often white) bled into the faint ones beside them, and a speckled ink tip read as
     * that much lighter laid 0.6 of its ink (Wet wash's second brush against the reference's own stamps). */
    const auto each_pixel = [&](SDL_Surface *s, auto &&fn) {
      for (int y = 0; y < s->h; y++) {
        uint8_t *row = static_cast<uint8_t *>(s->pixels) + size_t(y) * s->pitch;
        for (int x = 0; x < s->w; x++) {
          fn(row + size_t(x) * 4);
        }
      }
    };
    each_pixel(rgba, [](uint8_t *px) {
      for (int c = 0; c < 3; c++) {
        px[c] = uint8_t((int(px[c]) * int(px[3]) + 127) / 255);
      }
    });
    r.halved = 0;
    while (tip && r.halved < BRUSH_PICTURE_HALVINGS && std::min(rgba->w, rgba->h) > 1 &&
           double(rgba->w) * double(rgba->h) > most)
    {
      SDL_Surface *half = image_halved(rgba);
      if (!half) {
        break;
      }
      SDL_DestroySurface(rgba);
      rgba = half;
      r.halved++;
    }
    const double now = double(rgba->w) * double(rgba->h);
    const double least = tip ? std::max(most, double(IMAGE_HALVED_MOST) * double(IMAGE_HALVED_MOST)) : most;
    const float f = std::min({1.0f, float(std::sqrt(least / now)), float(IMAGE_LONGEST) / float(std::max(rgba->w, rgba->h))});
    SDL_Surface *scaled = f < 1.0f ? image_shrunk(rgba, std::max(1, int(std::lround(rgba->w * f))),
                                                  std::max(1, int(std::lround(rgba->h * f)))) :
                                     nullptr;
    if (scaled) {
      SDL_DestroySurface(rgba);
      rgba = scaled;
    }
    each_pixel(rgba, [](uint8_t *px) {
      for (int c = 0; c < 3; c++) {
        px[c] = px[3] ? uint8_t(std::min(255, (int(px[c]) * 255 + int(px[3]) / 2) / int(px[3]))) : 0;
      }
    });
  }
  r.width = rgba->w;
  r.height = rgba->h;
  r.rgba.resize(size_t(rgba->w) * rgba->h * 4);
  for (int y = 0; y < rgba->h; y++) {
    std::memcpy(&r.rgba[size_t(y) * rgba->w * 4], static_cast<const uint8_t *>(rgba->pixels) + size_t(y) * rgba->pitch,
                size_t(rgba->w) * 4);
  }
  SDL_DestroySurface(rgba);
  return true;
}
#endif

static bool image_load(const std::string &file, const std::string *bytes, BrushImage &r_image, bool *r_color,
                       int max_size, int read, bool *r_reduced, bool tip)
{
  BrushImagePixels in;
  if (!brush_image_pixels(file, bytes, max_size, in, tip)) {
    return false;
  }
  if (r_reduced) {
    *r_reduced = in.reduced;
  }
  const size_t count = size_t(in.width) * in.height;
  r_image.width = in.width;
  r_image.height = in.height;
  r_image.halved = in.halved;
  r_image.rgba.resize(count * 4);

  /* Colour if a fair share of the visible pixels aren't grey. */
  int coloured = 0, visible = 0;
  for (size_t i = 0; i < count; i++) {
    const uint8_t *px = &in.rgba[i * 4];
    if (px[3] < 16) {
      continue;
    }
    visible++;
    const int spread = std::max({px[0], px[1], px[2]}) - std::min({px[0], px[1], px[2]});
    coloured += spread > 24 ? 1 : 0;
  }
  const bool color = read == int(BrushTipImageMode::Color) ||
                     (read == int(BrushTipImageMode::Auto) && visible > 0 && coloured * 100 > visible);
  for (size_t i = 0; i < count; i++) {
    const uint8_t *px = &in.rgba[i * 4];
    uint8_t *out = &r_image.rgba[i * 4];
    const float a = px[3] / 255.0f;
    if (color) {
      for (int c = 0; c < 3; c++) {
        out[c] = uint8_t(std::lround(px[c] * a));
      }
      out[3] = px[3];
    }
    else {
      const float lum = (0.299f * px[0] + 0.587f * px[1] + 0.114f * px[2]) / 255.0f;
      const uint8_t cov = uint8_t(std::lround(std::clamp((1.0f - lum) * a, 0.0f, 1.0f) * 255.0f));
      out[0] = out[1] = out[2] = out[3] = cov;
    }
  }
  *r_color = color;
  return true;
}

const std::vector<BrushImage> &brush_images(const Brush &brush)
{
  if (brush.round_tip) {
    return brush_tip_images(brush, brush.defaults);
  }
  const std::lock_guard<std::recursive_mutex> hold(g_pictures_lock);
  if (!brush.loaded) {
    static uint64_t next_id = 1;
    brush.loaded = true;
    const size_t count = brush.data.empty() ? brush.files.size() : brush.data.size();
    for (size_t i = 0; i < count; i++) {
      BrushImage image;
      bool color = false;
      const std::string file = brush.data.empty() ? brush.files[i] : brush.name;
      bool reduced = false;
      if (image_load(file, brush.data.empty() ? nullptr : &brush.data[i], image, &color, IMAGE_MAX_SIZE, 0,
                     &reduced))
      {
        image.id = next_id++;
        brush.reduced = brush.reduced || reduced;
        brush.is_color = brush.is_color || color;
        brush.images.push_back(std::move(image));
      }
      else {
        report(ReportType::Warning, "Can't read brush image " + file);
      }
    }
  }
  return brush.images;
}

int brush_picture_max_size()
{
  return IMAGE_MAX_SIZE;
}

bool brush_pictures_pixels(const Brush &brush, std::vector<BrushImagePixels> &r_pixels,
                           std::vector<std::string> *r_bytes)
{
  r_pixels.clear();
  if (r_bytes) {
    r_bytes->clear();
  }
  if (brush.round_tip) {
    return true;
  }
  const size_t count = brush.data.empty() ? brush.files.size() : brush.data.size();
  for (size_t i = 0; i < count; i++) {
    /* As brush_images reads them. */
    const std::string file = brush.data.empty() ? brush.files[i] : brush.name;
    const std::string *bytes = brush.data.empty() ? nullptr : &brush.data[i];
    BrushImagePixels px;
    if (!brush_image_pixels(file, bytes, IMAGE_MAX_SIZE, px, true)) {
      return false;
    }
    r_pixels.push_back(std::move(px));
    if (r_bytes) {
      if (bytes) {
        r_bytes->push_back(*bytes);
      }
      else {
        std::ifstream in(path_from_utf8(file), std::ios::binary);
        r_bytes->emplace_back(std::istreambuf_iterator<char>(in), std::istreambuf_iterator<char>());
      }
    }
  }
  return true;
}

const std::vector<BrushImage> &brush_images_full(const Brush &brush)
{
  const std::lock_guard<std::recursive_mutex> hold(g_pictures_lock);
  const std::vector<BrushImage> &images = brush_images(brush);
  if (brush.round_tip || !brush.reduced) {
    return images;
  }
  if (!brush.loaded_full) {
    static uint64_t next_id = uint64_t(1) << 46;
    brush.loaded_full = true;
    const size_t count = brush.data.empty() ? brush.files.size() : brush.data.size();
    std::vector<BrushImage> full;
    for (size_t i = 0; i < count; i++) {
      BrushImage image;
      bool color = false;
      const std::string file = brush.data.empty() ? brush.files[i] : brush.name;
      if (!image_load(file, brush.data.empty() ? nullptr : &brush.data[i], image, &color, IMAGE_FULL_SIZE)) {
        break;
      }
      image.id = next_id++;
      full.push_back(std::move(image));
    }
    /* Each in the same place as the document's (a stamp's picture is its place among them). */
    if (full.size() == images.size()) {
      brush.images_full = std::move(full);
    }
  }
  return brush.images_full.empty() ? images : brush.images_full;
}

const std::vector<BrushImage> &brush_images_read(const Brush &brush, int mode, bool full)
{
  const std::lock_guard<std::recursive_mutex> hold(g_pictures_lock);
  if (brush.round_tip || mode <= int(BrushTipImageMode::Auto) || mode >= BRUSH_TIP_IMAGE_MODE_COUNT) {
    return full ? brush_images_full(brush) : brush_images(brush);
  }
  /* Read as Auto first: whether any was made smaller to load (`reduced`) and how many could be read. */
  const std::vector<BrushImage> &plain = brush_images(brush);
  Brush::ReadAs &as = brush.read_as[mode - 1];
  /* Ids of their own, apart from brush_images' (1 up), brush_images_full's (2^46 up), grains' and made tips'. */
  static uint64_t next_id = uint64_t(1) << 44;
  static uint64_t next_full_id = uint64_t(1) << 45;
  const size_t count = brush.data.empty() ? brush.files.size() : brush.data.size();
  auto load = [&](std::vector<BrushImage> &into, int max_size, uint64_t &ids) {
    for (size_t i = 0; i < count; i++) {
      BrushImage image;
      bool color = false;
      const std::string file = brush.data.empty() ? brush.files[i] : brush.name;
      if (!image_load(file, brush.data.empty() ? nullptr : &brush.data[i], image, &color, max_size, mode)) {
        into.clear();
        return;
      }
      image.id = ids++;
      into.push_back(std::move(image));
    }
  };
  if (!as.loaded) {
    as.loaded = true;
    load(as.images, IMAGE_MAX_SIZE, next_id);
    /* Each in the same place as brush_images' (a stamp's picture is its place among them). */
    if (as.images.size() != plain.size()) {
      as.images.clear();
    }
  }
  if (as.images.empty()) {
    return full ? brush_images_full(brush) : plain;
  }
  if (!full || !brush.reduced) {
    return as.images;
  }
  if (!as.loaded_full) {
    as.loaded_full = true;
    load(as.images_full, IMAGE_FULL_SIZE, next_full_id);
    if (as.images_full.size() != as.images.size()) {
      as.images_full.clear();
    }
  }
  return as.images_full.empty() ? as.images : as.images_full;
}

bool brush_tip_is_color(const Brush &brush, const BrushSettings &settings)
{
  if (brush.round_tip) {
    return false;
  }
  switch (BrushTipImageMode(settings.tip_image_mode)) {
    case BrushTipImageMode::Ink: return false;
    case BrushTipImageMode::Color: return !brush_images_read(brush, settings.tip_image_mode).empty();
    default: brush_images(brush); return brush.is_color;
  }
}

}  // namespace oanim
