#include "assets/draw_presets.hh"

#include <algorithm>
#include <cmath>
#include <filesystem>
#include <fstream>
#include <iterator>

#include <nlohmann/json.hpp>

#include "core/app_files.hh"
#include "assets/asset_library.hh"
#include "assets/brush_presets.hh"
#include "assets/brushes.hh"
#include "io/oanim_file.hh"

namespace oanim {

namespace fs = std::filesystem;
using json = nlohmann::json;

static constexpr const char *DRAW_DIR = "Draw Presets";
static constexpr const char *DRAW_EXT = ".oadraw";

static fs::path path_from_utf8(const std::string &path)
{
  return fs::path(std::u8string(path.begin(), path.end()));
}

static std::string path_to_utf8(const fs::path &path)
{
  const std::u8string s = path.u8string();
  return std::string(s.begin(), s.end());
}

/* A name safe as a file name: characters Windows refuses become "_". */
static std::string file_safe(std::string name)
{
  for (char &c : name) {
    if (std::string("\\/:*?\"<>|").find(c) != std::string::npos) {
      c = '_';
    }
  }
  return name.empty() ? std::string("Preset") : name;
}

EraseSettings erase_defaults(DrawMode mode)
{
  EraseSettings erase;
  if (mode == DrawMode::FillEraser) {
    erase.what = EraseWhat::Fills;
  }
  else if (mode == DrawMode::Trimmer) {
    erase.line = EraseLine::ToCrossings;
  }
  return erase;
}

/* The brush that draws as a pen with these settings of its own did. */
static BrushSettings brush_from_ink(const InkSettings &ink)
{
  BrushSettings b;
  ink_settings_to_brush(ink, b);
  /* The Fitted engine's own pressure switches, which brush_from_fitted reads. */
  b.draw_pressure = ink.use_pressure;
  b.draw_opacity_pressure = ink.opacity_pressure;
  brush_from_fitted(b);
  return b;
}

BrushSettings fill_brush_from_ink(const InkSettings &ink)
{
  BrushSettings b = brush_from_ink(ink);
  brush_tip_required(b);
  if (ink.nib_direction > 0.0f) {
    /* Along the nib's edge it lost this much of its width. */
    b.roundness = std::clamp(1.0f - ink.nib_direction, 0.05f, 1.0f);
    b.tip_angle = ink.nib_angle * PI / 180.0f;
  }
  return b;
}

static const char *const ERASE_WHAT_IDS[] = {"LINES", "FILLS", "BOTH"};
static const char *const ERASE_LINE_IDS[] = {"TOUCHED", "WHOLE", "TO_CROSSINGS"};
static const char *const ERASE_ENDS_IDS[] = {"ROUND", "ERASER_EDGE"};

static std::vector<DrawPreset> builtin_presets()
{
  const auto make = [](const char *name, float line_width, auto &&set) {
    DrawPreset p;
    p.name = name;
    p.line_width = line_width;
    p.category = DRAW_CATEGORY_PENS;
    p.builtin = true;
    set(p.ink);
    return p;
  };
  DrawPreset bezier;
  bezier.name = "Bezier Pen";
  bezier.mode = DrawMode::Pen;
  bezier.category = DRAW_CATEGORY_PENS;
  bezier.builtin = true;
  const auto area = [&](const char *name, DrawMode mode, float size, const char *category, auto &&set) {
    DrawPreset p = make(name, size, set);
    p.mode = mode;
    p.category = category;
    return p;
  };
  return {
      area("Fill Pen", DrawMode::FillPen, 0.03f, DRAW_CATEGORY_PENS, [](InkSettings &ink) { ink.min_size = 0.3f; }),
      bezier,
      /* Erasers and the trimmer go where the pen goes: a lag would stop them short of where it lifts. */
      area("Fill Eraser", DrawMode::FillEraser, 0.04f, DRAW_CATEGORY_ERASERS,
           [](InkSettings &ink) {
             ink.use_pressure = false;
             ink.stabilization = 0.0f;
             ink.erase = erase_defaults(DrawMode::FillEraser);
           }),
      area("Stroke Eraser", DrawMode::StrokeEraser, 0.02f, DRAW_CATEGORY_ERASERS,
           [](InkSettings &ink) {
             ink.use_pressure = false;
             ink.stabilization = 0.0f;
           }),
      area("Vector Trimmer", DrawMode::Trimmer, 0.02f, DRAW_CATEGORY_TRIM,
           [](InkSettings &ink) {
             ink.use_pressure = false;
             ink.stabilization = 0.0f;
             ink.erase = erase_defaults(DrawMode::Trimmer);
           }),
  };
}

static std::vector<DrawPreset> &all()
{
  static std::vector<DrawPreset> presets = builtin_presets();
  return presets;
}

static std::string library_dir()
{
  const std::string shapes = asset_library_shapes_dir();
  if (shapes.empty()) {
    return {};
  }
  return path_to_utf8(path_from_utf8(shapes).parent_path() / DRAW_DIR);
}

static const char *mode_id(DrawMode mode)
{
  switch (mode) {
    case DrawMode::FillPen:
      return "FILL_PEN";
    case DrawMode::FillEraser:
      return "FILL_ERASER";
    case DrawMode::StrokeEraser:
      return "STROKE_ERASER";
    case DrawMode::Trimmer:
      return "TRIMMER";
    default:
      return "STROKE_PEN";
  }
}

static json preset_json(const DrawPreset &p)
{
  const InkSettings &ink = p.ink;
  json j = {{"version", 3},
          {"name", p.name},
          {"mode", mode_id(p.mode)},
          {"lineWidth", p.line_width},
          {"stabilizationAmount", ink.stabilization},
          {"fidelity", ink.fidelity},
          {"usePressure", ink.use_pressure},
          {"pressureCurve", {ink.pressure_curve_a.x, ink.pressure_curve_a.y, ink.pressure_curve_b.x, ink.pressure_curve_b.y}},
          {"minSize", ink.min_size},
          {"speedWidth", ink.speed_width},
          {"tiltWidth", ink.tilt_width},
          {"startTaper", ink.taper_start},
          {"endTaper", ink.taper_end},
          {"startOpacityTaper", ink.opacity_taper_start},
          {"endOpacityTaper", ink.opacity_taper_end},
          {"taperSame", ink.taper_same},
          {"taperTime", ink.taper_time},
          {"startTaperShape", ink.taper_start_shape},
          {"endTaperShape", ink.taper_end_shape},
          {"startTaperCurve", brush_falloff_curve_string(ink.taper_start_curve)},
          {"endTaperCurve", brush_falloff_curve_string(ink.taper_end_curve)},
          {"speedOpacity", ink.speed_opacity},
          {"tiltOpacity", ink.tilt_opacity},
          {"followPen", ink.follow_pen},
          {"penAmount", ink.pen_amount},
          {"penOffset", ink.pen_offset},
          {"sizeView", ink.size_view},
          {"viewSize", ink.view_size},
          {"nibAngle", ink.nib_angle},
          {"nibDirection", ink.nib_direction},
          {"opacityPressure", ink.opacity_pressure},
          {"minOpacity", ink.min_opacity},
          {"flowPressure", ink.flow_pressure},
          {"bleedPressure", ink.bleed_pressure}};
  if (draw_mode_brushed(p.mode)) {
    j["brush"] = json::parse(brush_settings_to_json(p.brush), nullptr, false);
  }
  if (p.mode == DrawMode::FillEraser || p.mode == DrawMode::StrokeEraser || p.mode == DrawMode::Trimmer) {
    j["erase"] = {{"what", ERASE_WHAT_IDS[int(ink.erase.what)]},
                  {"line", ERASE_LINE_IDS[int(ink.erase.line)]},
                  {"crossingsAllLayers", ink.erase.crossings_all_layers},
                  {"ends", ERASE_ENDS_IDS[int(ink.erase.ends)]},
                  {"stabilizeWindow", ink.erase.stabilize_window},
                  {"wobbleFilter", ink.erase.wobble_filter},
                  {"wobbleExpression", ink.erase.wobble_expression}};
  }
  return j;
}

/* A saved pen's value by key, or `fallback` where it is missing or not of its kind (a pen file edited by hand or
 * damaged): one bad value costs that setting, not the pen, nor every pen beside it. A number must be finite (one too
 * big for a float reads as inf). */
static float number(const json &j, const char *key, float fallback)
{
  const auto it = j.find(key);
  if (it == j.end() || !it->is_number()) {
    return fallback;
  }
  const double v = it->get<double>();
  return std::isfinite(v) && std::abs(v) <= 1e30 ? float(v) : fallback;
}

static bool flag(const json &j, const char *key, bool fallback)
{
  const auto it = j.find(key);
  return it != j.end() && it->is_boolean() ? it->get<bool>() : fallback;
}

static std::string text(const json &j, const char *key, const std::string &fallback)
{
  const auto it = j.find(key);
  return it != j.end() && it->is_string() ? it->get<std::string>() : fallback;
}

static DrawPreset preset_from_json(const json &j, const std::string &fallback_name)
{
  const InkSettings none;
  DrawPreset p;
  InkSettings &ink = p.ink;
  p.name = text(j, "name", fallback_name);
  const std::string mode = text(j, "mode", "STROKE_PEN");
  for (const DrawMode kind : {DrawMode::FillPen, DrawMode::FillEraser, DrawMode::StrokeEraser, DrawMode::Trimmer}) {
    if (mode == mode_id(kind)) {
      p.mode = kind;
    }
  }
  p.line_width = std::max(number(j, "lineWidth", p.line_width), 0.0f);
  const auto amount = [&](const char *key, float fallback) { return std::clamp(number(j, key, fallback), 0.0f, 1.0f); };
  if (j.contains("stabilizationAmount")) {
    ink.stabilization = amount("stabilizationAmount", none.stabilization);
  }
  else {
    /* Saved before Stabilization was one amount: the stabilizer it had, with about its lag. */
    const std::string stabilizer = text(j, "stabilizer", "SMART");
    ink.stabilization = ink_stabilization_from_old(
        stabilizer == "OFF" ? 0 : stabilizer == "PULLED_STRING" ? 2 : stabilizer == "STREAMLINE" ? 3 : 1,
        amount("smoothing", 0.5f), std::max(number(j, "stringLength", 20.0f), 0.0f), amount("streamline", 0.3f),
        amount("stabilization", 0.0f), amount("motionFiltering", 0.0f));
  }
  ink.fidelity = amount("fidelity", none.fidelity);
  ink.use_pressure = flag(j, "usePressure", none.use_pressure);
  if (const auto it = j.find("pressureCurve"); it != j.end() && it->is_array() && it->size() == 4) {
    const auto at = [&](size_t i) { return std::clamp(it->at(i).is_number() ? it->at(i).get<float>() : 0.0f, 0.0f, 1.0f); };
    ink.pressure_curve_a = {at(0), at(1)};
    ink.pressure_curve_b = {at(2), at(3)};
  }
  ink.min_size = amount("minSize", none.min_size);
  const auto both_ways = [&](const char *key, float fallback) {
    return std::clamp(number(j, key, fallback), -1.0f, 1.0f);
  };
  ink.speed_width = both_ways("speedWidth", none.speed_width);
  ink.tilt_width = amount("tiltWidth", none.tilt_width);
  if (j.contains("startTaper") || j.contains("endTaper")) {
    ink.taper_start = amount("startTaper", 0.0f);
    ink.taper_end = amount("endTaper", 0.0f);
  }
  else {
    /* Saved before tapers went by dabs: the pen's taper (or the touch one where the pen had none) in line widths;
     * before that, as "taperStart" and "taperEnd" in document pixels of a 1080 tall document. */
    float start = 0.0f, end = 0.0f;
    const auto taper_read = [&](const char *key) {
      const auto it = j.find(key);
      if (it == j.end() || !it->is_object()) {
        return false;
      }
      const json &o = *it;
      start = std::clamp(number(o, "start", 0.0f), 0.0f, 1.0f);
      end = flag(o, "link", false) ? start : std::clamp(number(o, "end", 0.0f), 0.0f, 1.0f);
      return start > 0.0f || end > 0.0f;
    };
    if (!taper_read("taperPen")) {
      taper_read("taperTouch");
    }
    if (j.contains("taperStart") || j.contains("taperEnd")) {
      const float width = std::max(p.line_width * 540.0f, 0.5f) * TAPER_WIDTHS_MAX;
      start = std::clamp(number(j, "taperStart", 0.0f) / width, 0.0f, 1.0f);
      end = std::clamp(number(j, "taperEnd", 0.0f) / width, 0.0f, 1.0f);
    }
    ink.taper_start = ink_taper_from_old(start);
    ink.taper_end = ink_taper_from_old(end);
  }
  ink.speed_opacity = both_ways("speedOpacity", none.speed_opacity);
  ink.tilt_opacity = amount("tiltOpacity", none.tilt_opacity);
  ink.follow_pen = flag(j, "followPen", none.follow_pen);
  ink.taper_time = flag(j, "taperTime", none.taper_time);
  const auto whole = [&](const char *key, int fallback) {
    const auto it = j.find(key);
    return it != j.end() && it->is_number_integer() ? it->get<int>() : fallback;
  };
  ink.taper_start_shape = taper_shape_clamp(whole("startTaperShape", none.taper_start_shape));
  ink.taper_end_shape = taper_shape_clamp(whole("endTaperShape", none.taper_end_shape));
  for (auto &[key, curve] : {std::pair<const char *, TimingCurve *>{"startTaperCurve", &ink.taper_start_curve},
                             std::pair<const char *, TimingCurve *>{"endTaperCurve", &ink.taper_end_curve}})
  {
    brush_falloff_curve_parse(text(j, key, ""), *curve);
    brush_falloff_curve_clamp(*curve);
  }
  ink.taper_same = flag(j, "taperSame", none.taper_same);
  const int thins = std::clamp(whole("taperThins", -1), -1, 3);
  ink.pen_amount = amount("penAmount", none.pen_amount);
  ink.pen_offset = number(j, "penOffset", none.pen_offset);
  ink.size_view = flag(j, "sizeView", none.size_view);
  ink.view_size = std::clamp(number(j, "viewSize", none.view_size), 0.0f, 500.0f);
  ink.nib_angle = std::fmod(number(j, "nibAngle", none.nib_angle), 180.0f);
  ink.nib_direction = amount("nibDirection", none.nib_direction);
  ink.opacity_pressure = flag(j, "opacityPressure", none.opacity_pressure);
  ink.min_opacity = amount("minOpacity", none.min_opacity);
  ink.flow_pressure = amount("flowPressure", none.flow_pressure);
  ink.bleed_pressure = amount("bleedPressure", none.bleed_pressure);
  if (j.contains("startOpacityTaper") || j.contains("endOpacityTaper")) {
    ink.opacity_taper_start = amount("startOpacityTaper", 0.0f);
    ink.opacity_taper_end = amount("endOpacityTaper", 0.0f);
  }
  else {
    /* Saved before the opacity had tapers of its own: Thins said what the one taper thinned. */
    ink_tapers_from_thins(thins, ink.use_pressure, ink.opacity_pressure, ink.taper_start, ink.taper_end,
                          ink.opacity_taper_start, ink.opacity_taper_end);
  }
  /* An eraser saved before erasers had settings of their own does as its kind did. */
  ink.erase = erase_defaults(p.mode);
  if (const auto it = j.find("erase"); it != j.end() && it->is_object()) {
    const auto pick = [&](const char *key, const char *const *ids, int count, int fallback) {
      const std::string id = text(*it, key, "");
      for (int i = 0; i < count; i++) {
        if (id == ids[i]) {
          return i;
        }
      }
      return fallback;
    };
    ink.erase.what = EraseWhat(pick("what", ERASE_WHAT_IDS, 3, int(ink.erase.what)));
    ink.erase.line = EraseLine(pick("line", ERASE_LINE_IDS, 3, int(ink.erase.line)));
    ink.erase.crossings_all_layers = flag(*it, "crossingsAllLayers", false);
    ink.erase.ends = EraseEnds(pick("ends", ERASE_ENDS_IDS, 2, int(ink.erase.ends)));
    const auto percent = [&](const char *key, int fallback) {
      return int(std::lround(std::clamp(number(*it, key, float(fallback)), 0.0f, 100.0f)));
    };
    ink.erase.stabilize_window = percent("stabilizeWindow", 0);
    ink.erase.wobble_filter = percent("wobbleFilter", 0);
    ink.erase.wobble_expression = percent("wobbleExpression", ink.erase.wobble_expression);
  }
  if (p.mode == DrawMode::FillEraser) {
    fill_eraser_stabilizer(ink);
  }
  p.category = DRAW_CATEGORY_MINE;
  if (draw_mode_brushed(p.mode)) {
    /* A pen draws as its brush does: one saved before pens kept their brush (a Fill Pen's, before it had one) draws a
     * solid line, or paints, with the pen's own settings. */
    const auto it = j.find("brush");
    if (it == j.end() || !it->is_object() || !brush_settings_from_json(it->dump(), &p.brush)) {
      p.brush = p.mode == DrawMode::FillPen ? fill_brush_from_ink(ink) : brush_from_ink(ink);
    }
    /* Every brush has a tip: one saved without draws with the Round tip. */
    brush_tip_required(p.brush);
    p.brush.preset.clear();
  }
  return p;
}

/* A brush preset as a pen: Pens' brushes in the order they come in, then the rest by name. */
static DrawPreset brush_pen(const BrushPreset &b)
{
  DrawPreset p;
  p.name = b.name;
  p.mode = DrawMode::Freehand;
  p.brush = b.settings;
  brush_tip_required(p.brush);
  p.brush.preset = b.name;
  p.ink = ink_settings_from_brush(p.brush, InkSettings());
  p.line_width = b.settings.draw_size;
  p.category = b.group == DRAW_PENS_GROUP ? DRAW_CATEGORY_PENS : DRAW_CATEGORY_BRUSHES;
  p.builtin = true;
  p.from_brush = true;
  return p;
}

static std::vector<DrawPreset> brush_pens(bool pens_group)
{
  static const char *ORDER[] = {"Ink", "Pencil", "Marker", "Tapered", "Mouse"};
  const auto rank = [](const std::string &name) {
    const auto at = std::find(std::begin(ORDER), std::end(ORDER), name);
    return int(at - std::begin(ORDER));
  };
  std::vector<DrawPreset> out;
  for (const BrushPreset &b : library_brush_presets()) {
    if ((b.group == DRAW_PENS_GROUP) == pens_group) {
      out.push_back(brush_pen(b));
    }
  }
  std::stable_sort(out.begin(), out.end(), [&](const DrawPreset &a, const DrawPreset &b) {
    return rank(a.name) != rank(b.name) ? rank(a.name) < rank(b.name) : a.name < b.name;
  });
  return out;
}

void draw_presets_reload()
{
  std::vector<DrawPreset> presets = brush_pens(true);
  std::vector<DrawPreset> builtin = builtin_presets();
  const std::vector<DrawPreset> brushes = brush_pens(false);
  /* The Fill Pen starts with the pen the Stroke Pen does. */
  for (DrawPreset &p : builtin) {
    if (const BrushPreset *ink = p.mode == DrawMode::FillPen ? library_brush_preset_find("Ink") : nullptr) {
      p.brush = ink->settings;
      p.brush.preset = ink->name;
      p.ink = ink_settings_from_brush(p.brush, InkSettings());
    }
    brush_tip_required(p.brush);
  }
  presets.insert(presets.end(), builtin.begin(), builtin.end());
  presets.insert(presets.end(), brushes.begin(), brushes.end());
  std::vector<DrawPreset> saved;
  const std::string dir = library_dir();
  std::error_code ec;
  if (!dir.empty() && fs::is_directory(path_from_utf8(dir), ec)) {
    for (const fs::directory_entry &entry : fs::directory_iterator(path_from_utf8(dir), ec)) {
      if (entry.path().extension() != DRAW_EXT) {
        continue;
      }
      std::ifstream in(entry.path(), std::ios::binary);
      const json j = json::parse(std::string(std::istreambuf_iterator<char>(in), {}), nullptr, false);
      if (!j.is_discarded() && j.is_object()) {
        try {
          saved.push_back(preset_from_json(j, path_to_utf8(entry.path().stem())));
        }
        catch (const json::exception &) {
          /* Skipped: a pen that can't be read leaves the others. */
        }
      }
    }
  }
  std::sort(saved.begin(), saved.end(), [](const DrawPreset &a, const DrawPreset &b) { return a.name < b.name; });
  presets.insert(presets.end(), saved.begin(), saved.end());
  all() = std::move(presets);
}

const std::vector<DrawPreset> &draw_presets()
{
  static bool loaded = false;
  if (!loaded) {
    loaded = true;
    draw_presets_reload();
  }
  return all();
}

const DrawPreset *draw_preset_find(const std::string &name)
{
  /* A saved pen of a brush's name is the one meant (the brush shows only as itself). */
  const DrawPreset *found = nullptr;
  for (const DrawPreset &p : draw_presets()) {
    if (p.name == name && (!found || found->from_brush)) {
      found = &p;
    }
  }
  return found;
}

std::string draw_preset_save(const DrawPreset &preset, std::string *r_error)
{
  const std::string dir = library_dir();
  if (dir.empty()) {
    *r_error = "No asset library: choose one in Preferences to save pens";
    return {};
  }
  DrawPreset p = preset;
  p.builtin = false;
  p.category = DRAW_CATEGORY_MINE;
  p.name = brush_preset_unique_name(p.name.empty() ? std::string("Pen") : p.name,
                                    [](const std::string &n) { return draw_preset_find(n) != nullptr; });
  std::error_code ec;
  fs::create_directories(path_from_utf8(dir), ec);
  if (!file_replace(path_from_utf8(dir) / path_from_utf8(file_safe(p.name) + DRAW_EXT), preset_json(p).dump(2))) {
    *r_error = "Couldn't write the pen to " + dir;
    return {};
  }
  draw_presets_reload();
  return p.name;
}

bool draw_preset_remove(const std::string &name, std::string *r_error)
{
  const DrawPreset *p = draw_preset_find(name);
  if (!p) {
    *r_error = "No pen named \"" + name + "\"";
    return false;
  }
  if (p->from_brush) {
    *r_error = "\"" + name + "\" is a brush: delete it in Brush Settings";
    return false;
  }
  if (p->builtin) {
    *r_error = "\"" + name + "\" comes with the app and can't be deleted";
    return false;
  }
  std::error_code ec;
  fs::remove(path_from_utf8(library_dir()) / path_from_utf8(file_safe(name) + DRAW_EXT), ec);
  if (ec) {
    *r_error = "Couldn't delete \"" + name + "\": " + ec.message();
    return false;
  }
  draw_presets_reload();
  return true;
}

}  // namespace oanim
