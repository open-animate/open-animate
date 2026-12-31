#include "anim/bone_curve.hh"
#include "io/oanim_file.hh"
#include "io/detail_legacy.hh"
#include "io/oanim_json.hh"

#include <numeric>
#ifdef _WIN32
#  include <execution>
#else
#  include <unistd.h>
#endif
#include <algorithm>
#include <tuple>
#include <cctype>
#include <cfloat>
#include <cmath>
#include <cstdio>
#include <filesystem>
#include <fstream>
#include <functional>
#include <iterator>
#include <cstdlib>
#include <atomic>
#include <map>
#include <memory>

#include "assets/brush_carry.hh"
#include "assets/brush_pack.hh"
#include "assets/brush_presets.hh"
#include <set>
#include <thread>
#include <unordered_map>

#include <miniz.h>
#include <cstring>
#include <nlohmann/json.hpp>

#include "anim/controller.hh"
#include "anim/animation.hh"
#include "anim/frame_by_frame.hh"
#include "anim/joint_patch.hh"
#include "data/material.hh"
#include "core/log.hh"
#include "core/parallel.hh"
#include "gpu/brush_dabs.hh"
#include "anim/deform.hh"
#include "anim/switch.hh"
#include "anim/vector_deform.hh"
#include "data/bones.hh"
#include "data/camera.hh"
#include "data/ink_stroke.hh"
#include "data/layer_mirror.hh"
#include "data/media_layer.hh"

namespace oanim {

using json = nlohmann::ordered_json;

static constexpr const char *DOCUMENT_ENTRY = "document.json";
static constexpr const char *MEDIA_ENTRY_PREFIX = "media/";
/* How a frame-by-frame drawing's mark is written. */
static constexpr const char *FRAME_MARKS[] = {"NONE", "KEY", "BREAKDOWN", "IN_BETWEEN"};

/* Raster layers' tiles: raster/<layer id>/<x>_<y> (a frame-by-frame drawing's raster/<layer id>/d<its id>/<x>_<y>), each compressed on its own (data/raster.hh). */
static constexpr const char *RASTER_ENTRY_PREFIX = "raster/";
/* While a file is read: its raster tiles' entries, by name. */
static thread_local const std::map<std::string, std::string> *g_raster_entries = nullptr;
/* While a document is read from its shell (oanim_document_from_shell): its layers, read already. */
static thread_local std::vector<Layer> *g_given_layers = nullptr;

static std::string raster_entries(uint64_t layer_id, int drawing)
{
  return std::string(RASTER_ENTRY_PREFIX) + std::to_string(layer_id) + "/" +
         (drawing != 0 ? "d" + std::to_string(drawing) + "/" : std::string());
}

static std::string raster_entry(uint64_t layer_id, int64_t key, int drawing = 0)
{
  return raster_entries(layer_id, drawing) + std::to_string(raster_tile_x(key)) + "_" + std::to_string(raster_tile_y(key));
}
static constexpr const char *FORMAT_NAME = "OpenAnimate";

/* `fn(i)` for each of `count`, over all the cores: by the standard library where it needs nothing more for it, else on
 * the pool. (One after another in the iPad's page, which has no threads.) */
template<typename F> static void each_side_by_side(size_t count, F &&fn)
{
#ifdef _WIN32
  std::vector<size_t> order(count);
  std::iota(order.begin(), order.end(), size_t(0));
  std::for_each(std::execution::par, order.begin(), order.end(), fn);
#else
  parallel_for(count, 1, [&](size_t begin, size_t end) {
    for (size_t i = begin; i < end; i++) {
      fn(i);
    }
  });
#endif
}
/* What files said before Open Animate was renamed from SkyAnimate: they open as they are. */
static constexpr const char *LEGACY_FORMAT_NAME = "SkyAnimate";

static std::filesystem::path path_from_utf8(const std::string &path)
{
  return std::filesystem::path(std::u8string(path.begin(), path.end()));
}

/* ---------------------------------------------------------------------------------
 * Writing
 */

/* Floats in the fewest digits that read back as the very same float, so 0.3f is written as 0.3
 * rather than 0.30000001192092896 and files stay readable. (Always 7 lost the last bit of most
 * places: each save and open moved points by a hair.) */
static double num(float value)
{
  char text[32];
  for (int digits = 6; digits < 9; digits++) {
    std::snprintf(text, sizeof(text), "%.*g", digits, double(value));
    if (std::strtof(text, nullptr) == value) {
      return std::strtod(text, nullptr);
    }
  }
  std::snprintf(text, sizeof(text), "%.9g", double(value));
  return std::strtod(text, nullptr);
}

static json color_to_json(const Color &c)
{
  return json::array({num(c.r), num(c.g), num(c.b), num(c.a)});
}

static json float2_to_json(const float2 &v)
{
  return json::array({num(v.x), num(v.y)});
}

/* Enums are saved by their RNA identifier ("ADD_INVISIBLE"), the same names Python uses,
 * so reordering an enum never changes what a file means. */
static std::string enum_identifier(const char *prop_id, int value)
{
  const rna::PropertyRNA *prop = Layer::rna().find(prop_id);
  return (value >= 0 && value < int(prop->items.size())) ? prop->items[value].identifier : prop->items[0].identifier;
}

/* Brush settings by their saved names. Only a line with a brush
 * saves them. */
static json brush_value(bool v) { return v; }
static json brush_value(int v) { return v; }
static json brush_value(float v) { return num(v); }
static json brush_value(const std::string &v) { return v; }
/* A curve's points, each [x, y, in x, in y, out x, out y, aligned]. */
static json brush_value(const TimingCurve &c)
{
  json points = json::array();
  for (const TimingPoint &p : c.points) {
    points.push_back({num(p.co.x), num(p.co.y), num(p.in.x), num(p.in.y), num(p.out.x), num(p.out.y), p.aligned});
  }
  return points;
}

/* A curve's points as brush_value(TimingCurve) writes them; any that can't be read leave it empty (straight). */
static TimingCurve timing_curve_from_json(const json &points)
{
  TimingCurve curve;
  if (!points.is_array()) {
    return curve;
  }
  for (const json &p : points) {
    if (!p.is_array() || p.size() < 7) {
      curve.points.clear();
      break;
    }
    const auto at = [&p](size_t i) { return p[i].is_number() ? p[i].get<float>() : NAN; };
    TimingPoint point;
    point.co = {at(0), at(1)};
    point.in = {at(2), at(3)};
    point.out = {at(4), at(5)};
    point.aligned = !p[6].is_boolean() || p[6].get<bool>();
    curve.points.push_back(point);
  }
  return curve;
}

/* Dynamics: {"size": {"pressure": {"min", "max", "curve"}, ...}, ...}, only the inputs that are on; "pickup" said with none
 * on too, as a brush without it is one saved before it (rasterPressure). */
static const char *const BRUSH_DYNAMIC_KEYS[BRUSH_DYNAMIC_COUNT] = {
    "size",       "opacity", "flow",       "spacing", "thickness", "rotation",     "grainDepth",   "subColor",
    "hue",        "saturation", "value",   "scatter", "count", "paintAmount", "paintDensity", "blur",
    "particleSize", "pickup"};
static const char *const BRUSH_INPUT_KEYS[BRUSH_INPUT_COUNT] = {"pressure", "tilt",      "speed", "random",
                                                                 "taper",    "direction", "line",  "distance"};

static json brush_value(const BrushDynamicsSet &set)
{
  json j = json::object();
  for (int w = 0; w < BRUSH_DYNAMIC_COUNT; w++) {
    json inputs = json::object();
    for (int i = 0; i < BRUSH_INPUT_COUNT; i++) {
      const BrushInputDynamics &d = set.of[size_t(w)].inputs[size_t(i)];
      if (!d.on) {
        continue;
      }
      json input = {{"min", num(d.min)}, {"max", num(d.max)}};
      if (!d.curve.empty()) {
        input["curve"] = brush_value(d.curve);
      }
      inputs[BRUSH_INPUT_KEYS[i]] = std::move(input);
    }
    if (!inputs.empty() || w == int(BrushDynamic::Pickup)) {
      j[BRUSH_DYNAMIC_KEYS[w]] = std::move(inputs);
    }
  }
  return j;
}

/* Brush Layers above the base: one as a brush's settings (as a dual tip was saved), several as a list of them, none
 * left out. */
static json brush_to_json(const BrushSettings &b);
static json brush_value(const BrushDual &dual)
{
  if (dual.tip.empty()) {
    return json();
  }
  /* Affects always written, even at its default: a dual tip without it was saved before Brush Layers. */
  const auto layer = [](const BrushSettings &tip) {
    json j = brush_to_json(tip);
    j["layerAffects"] = tip.layer_affects;
    return j;
  };
  if (dual.tip.size() == 1) {
    return layer(dual.tip[0]);
  }
  json layers = json::array();
  for (const BrushSettings &tip : dual.tip) {
    layers.push_back(layer(tip));
  }
  return layers;
}

static json brush_to_json(const BrushSettings &b)
{
  json j = {{"name", b.name},
          {"align", b.align},
          {"jitter", num(b.jitter)},
          {"spacing", num(b.spacing)},
          {"angleDrift", num(b.angle_drift)},
          {"randomOrder", b.random_order},
          {"mergedAlpha", b.merged_alpha},
          {"sizeVariationAmp", num(b.size_variation_amp)},
          {"sizeVariationScale", num(b.size_variation_scale)},
          {"hueDrift", num(b.hue_drift)},
          {"satDrift", num(b.sat_drift)},
          {"valDrift", num(b.val_drift)},
          {"preset", b.preset},
          {"tipAngle", num(b.tip_angle)},
          {"roundness", num(b.roundness)},
          {"flipX", b.flip_x},
          {"flipY", b.flip_y},
          {"shapeDynamics", b.shape_dynamics},
          {"scattering", b.scattering},
          {"colorDynamics", b.color_dynamics},
          {"sizeJitter", num(b.size_jitter)},
          {"sizeMin", num(b.size_min)},
          {"sizeFadeIn", b.size_fade_in},
          {"sizeFadeOut", b.size_fade_out},
          {"roundnessJitter", num(b.roundness_jitter)},
          {"scatter", num(b.scatter)},
          {"scatterBoth", b.scatter_both},
          {"count", b.count},
          {"countJitter", num(b.count_jitter)},
          {"opacityJitter", num(b.opacity_jitter)},
          {"opacityFadeIn", b.opacity_fade_in},
          {"opacityFadeOut", b.opacity_fade_out}};
  /* The Drawing, Grain and Raster Layers settings only where they aren't their defaults. */
  static const BrushSettings defaults;
#define OANIM_BRUSH_WRITE(type, field, key)   if (!(b.field == defaults.field)) {     j[key] = brush_value(b.field);   }
  OANIM_BRUSH_SETTINGS_DRAWING(OANIM_BRUSH_WRITE)
#undef OANIM_BRUSH_WRITE
  /* Color Mixing's switch always, off too: a brush without it reads as one saved before its switch (brush_layer_from_json). */
  j["wetPaint"] = b.wet_paint;
  /* Saved as engine 6: a Traced brush, its taper shapes taken however the tapers are given, its Anti-aliasing in pixels
   * (BRUSH_ENGINE_EDGE_PX), 1.6 when not said (BRUSH_ENGINE_EDGE_1_6), its Watercolor Edge its own switch
   * (BRUSH_ENGINE_EDGE_APART). */
  j["engine"] = BRUSH_ENGINE_EDGE_APART;
  return j;
}

static json materials_to_json(const Document &doc);
static json brush_presets_to_json(const Document &doc);
static json drivers_to_json(const Document &doc);
static json annotations_to_json(const Document &doc);
static json guides_to_json(const Document &doc);
static json style_to_json(const Style &style)
{
  json j = {{"fill", color_to_json(style.fill)}, {"line", color_to_json(style.line)}, {"line_width", num(style.line_width)}};
  /* A solid line's brush too when it isn't the plain one: its Drawing settings (and the rest) go with it. */
  static const json plain = brush_to_json(BrushSettings());
  if (style.sub != Style().sub) {
    j["sub"] = color_to_json(style.sub);
  }
  json brush = brush_to_json(style.brush);
  if (!style.brush.name.empty() || brush != plain) {
    j["brush"] = std::move(brush);
  }
  return j;
}

/* A channel's keys: [{"frame", "value", "interp"} plus any setting that isn't its default]. */
static json value_to_json(float v)
{
  return num(v);
}

static json value_to_json(const float2 &v)
{
  return float2_to_json(v);
}

template<typename T> static json keys_to_json(const Channel<T> &ch)
{
  const Key<T> defaults;
  json keys = json::array();
  for (const Key<T> &k : ch.keys) {
    json key = {{"frame", k.frame}, {"value", value_to_json(k.value)}, {"interp", interp_identifier(k.interp)}};
    if (k.type != KeyType::Key) {
      key["type"] = key_type_identifier(k.type);
    }
    if (k.hold != defaults.hold) {
      key["hold"] = k.hold;
    }
    if (k.interval != defaults.interval) {
      key["interval"] = k.interval;
    }
    if (k.ease != defaults.ease) {
      key["ease"] = ease_identifier(k.ease);
    }
    if (k.overshoot != defaults.overshoot) {
      key["overshoot"] = num(k.overshoot);
    }
    if (k.elastic_amplitude != defaults.elastic_amplitude) {
      key["elastic_amplitude"] = num(k.elastic_amplitude);
    }
    if (k.elastic_period != defaults.elastic_period) {
      key["elastic_period"] = num(k.elastic_period);
    }
    if (k.bezier != defaults.bezier) {
      key["bezier"] = json::array({num(k.bezier[0]), num(k.bezier[1]), num(k.bezier[2]), num(k.bezier[3])});
    }
    if (k.noise_amplitude != defaults.noise_amplitude) {
      key["noise_amplitude"] = num(k.noise_amplitude);
    }
    if (k.noise_frequency != defaults.noise_frequency) {
      key["noise_frequency"] = num(k.noise_frequency);
    }
    if (k.cycle_back != defaults.cycle_back) {
      key["cycle_back"] = k.cycle_back;
    }
    if (k.cycle_absolute) {
      key["cycle_absolute"] = true;
      key["cycle_frame"] = k.cycle_frame;
    }
    if (k.color != 0) {
      key["color"] = k.color;
    }
    if (!k.timing.empty()) {
      /* Each point as [x, y, in x, in y, out x, out y, aligned]. */
      json timing = json::array();
      for (const TimingPoint &p : k.timing.points) {
        timing.push_back(json::array({num(p.co.x), num(p.co.y), num(p.in.x), num(p.in.y), num(p.out.x), num(p.out.y),
                                      p.aligned ? 1 : 0}));
      }
      key["timing"] = std::move(timing);
    }
    if constexpr (std::is_same_v<T, float2>) {
      /* Path handles (the Motion Path tool's), once dragged. */
      if (k.path_handles != PathHandles::Auto) {
        key["path_handles"] = path_handles_identifier(k.path_handles);
        key["path_in"] = float2_to_json(k.path_in);
        key["path_out"] = float2_to_json(k.path_out);
      }
      /* A corner (Use Handles off); a key saved without it, as every key before corners, has them on. */
      if (!k.use_handles) {
        key["use_handles"] = false;
      }
      if (!k.path_controls.empty()) {
        json controls = json::array();
        for (const float2 c : k.path_controls) {
          controls.push_back(float2_to_json(c));
        }
        key["path_controls"] = std::move(controls);
      }
      if (std::any_of(k.path_control_handles.begin(), k.path_control_handles.end(),
                      [](const PathControlHandles &h) { return h.set || !h.aligned; }))
      {
        /* Their handles, once moved or unaligned (as stored, relative to the keys). */
        json handles = json::array();
        for (size_t j = 0; j < k.path_controls.size(); j++) {
          const PathControlHandles h = path_control_handles_of(k, j);
          json one = {{"set", h.set}, {"aligned", h.aligned}};
          if (h.set) {
            one["in"] = float2_to_json(h.in);
            one["out"] = float2_to_json(h.out);
          }
          handles.push_back(std::move(one));
        }
        key["path_control_handles"] = std::move(handles);
      }
      if (!(k.path_offset == float2{0.0f, 0.0f})) {
        /* On Path: what the actions added there (Key::path_offset). */
        key["path_offset"] = float2_to_json(k.path_offset);
      }
    }
    if (k.posed) {
      /* A pose on frame 0, the setup beside it (Key::posed). */
      key["posed"] = true;
      if constexpr (std::is_same_v<T, float2>) {
        key["rest"] = float2_to_json(k.rest);
      }
      else {
        key["rest"] = num(k.rest);
      }
    }
    if (k.selected) {
      key["selected"] = true;
    }
    keys.push_back(std::move(key));
  }
  return keys;
}

/* "fill_color_r_keys": where one number of a shape's colour keeps its keys. */
static std::string color_keys_name(bool fill, size_t part)
{
  return std::string(fill ? "fill_color_" : "line_color_") + COLOR_PART_NAMES[part] + "_keys";
}

/* Adds `name` to `j` when the channel is animated. */
template<typename T> static void put_keys(json &j, const char *name, const Channel<T> &ch)
{
  if (ch.animated()) {
    j[name] = keys_to_json(ch);
  }
  /* Pinned to the timeline: kept even without keys. */
  if (ch.pinned) {
    j[std::string(name) + "_pinned"] = true;
  }
  /* A bone's position On Path (Channel::on_path). */
  if (ch.on_path) {
    j[std::string(name) + "_on_path"] = true;
  }
  if (ch.follow_action) {
    j[std::string(name) + "_follow_action"] = true;
  }
  /* Other timelines' keys: actions by name, and "" for the mainline while an action is edited. */
  if (!ch.actions.empty()) {
    json actions = json::object();
    for (const auto &[action, keys] : ch.actions) {
      Channel<T> other;
      other.keys = keys;
      actions[action] = keys_to_json(other);
    }
    j[std::string(name) + "_actions"] = std::move(actions);
  }
  /* Frame 0's key in each action not being edited, for its path handles. */
  if (!ch.action_setup.empty()) {
    json setup = json::object();
    for (const auto &[action, key] : ch.action_setup) {
      Channel<T> other;
      other.keys = {key};
      setup[action] = keys_to_json(other);
    }
    j[std::string(name) + "_action_setup"] = std::move(setup);
  }
}

/* Whether put_keys has anything to write: keys in any timeline, the open one or an action's, or a mark of its own. */
template<typename T> static bool keys_kept(const Channel<T> &ch)
{
  return ch.animated() || !ch.actions.empty() || !ch.action_setup.empty() || ch.pinned;
}

static json drawing_to_json(const VectorDrawing &drawing);

/* Drawings written ahead of their layers (oanim_document_to_json, in parallel): each layer takes its own. */
struct DrawingAhead {
  json written;
  /* How many places it goes: copies of a frame-by-frame drawing share one till they are changed. */
  int places = 0;
};
static std::unordered_map<const VectorDrawing *, DrawingAhead> *g_drawings_ahead = nullptr;

static json layer_drawing_json(const VectorDrawing &drawing)
{
  if (g_drawings_ahead) {
    if (auto it = g_drawings_ahead->find(&drawing); it != g_drawings_ahead->end()) {
      if (--it->second.places > 0) {
        return it->second.written;
      }
      return std::move(it->second.written);
    }
  }
  return drawing_to_json(drawing);
}

/* `count` items written by `item` into a JSON array, on all the cores when there are many (a large drawing's points
 * and curves). */
template<typename F> static json json_array_of(size_t count, F &&item)
{
  std::vector<json> items(count);
  if (count >= 2048) {
    each_side_by_side(count, [&](size_t i) { items[i] = item(i); });
  }
  else {
    for (size_t i = 0; i < count; i++) {
      items[i] = item(i);
    }
  }
  json out = json::array();
  out.get_ref<json::array_t &>().reserve(count);
  for (json &j : items) {
    out.push_back(std::move(j));
  }
  return out;
}

/* A picture's settings and which tiles it has; the tiles are entries of their own beside the document (raster_entry). With
 * this run's tile serials, so layers copied and pasted (as JSON, with no entries) find them. */
static json raster_to_json(const RasterImage &image, uint64_t layer, int drawing)
{
  json tiles = json::array();
  for (const auto &[key, tile] : image.tiles) {
    tiles.push_back(json::array({raster_tile_x(key), raster_tile_y(key), tile->serial}));
  }
  return {{"pixel_size", num(image.pixel_size)},
          {"session", raster_session()},
          {"show_tiles", image.show_tiles},
          {"strokes", image.strokes},
          {"entries", raster_entries(layer, drawing)},
          {"tiles", std::move(tiles)}};
}

static json drawing_to_json(const VectorDrawing &drawing)
{
  json points = json_array_of(drawing.points.size(), [&](size_t index) {
    const MeshPoint &p = drawing.points[index];
    json point = {{"id", p.id}, {"pos", float2_to_json(p.pos)}};
    if (p.radius != 1.0f) {
      point["radius"] = num(p.radius);
    }
    if (p.pressure != 1.0f) {
      point["pressure"] = num(p.pressure);
    }
    if (p.stamp_turn != 0.0f) {
      point["stampTurn"] = num(p.stamp_turn);
    }
    if (p.opacity != 1.0f) {
      point["opacity"] = num(p.opacity);
    }
    /* What the pen did there and a Traced line's stamps there, only where they say something. */
    const MeshPoint plain;
    for (const auto &[key, value, otherwise] : {std::tuple{"tilt", p.tilt, plain.tilt},
                                                {"speed", p.speed, plain.speed},
                                                {"azimuth", p.azimuth, plain.azimuth},
                                                {"taper", p.taper, plain.taper},
                                                {"sizeScale", p.size_scale, plain.size_scale},
                                                {"flowScale", p.flow_scale, plain.flow_scale},
                                                {"stampCarry", p.stamp_carry, plain.stamp_carry}})
    {
      if (value != otherwise) {
        point[key] = num(value);
      }
    }
    if (p.size_fixed) {
      point["sizeFixed"] = true;
    }
    if (p.flow_fixed) {
      point["flowFixed"] = true;
    }
    if (p.added) {
      point["added"] = true;
    }
    if (p.stamp_random != 0) {
      point["stampRandom"] = p.stamp_random;
    }
    if (p.stamp_count != 0) {
      point["stampCount"] = p.stamp_count;
    }
    if (p.selected) {
      point["selected"] = true;
    }
    if (!p.weights.empty()) {
      json weights = json::array();
      for (const BoneWeight &w : p.weights) {
        weights.push_back(json::array({w.bone, num(w.weight)}));
      }
      point["weights"] = std::move(weights);
    }
    if (p.pos_keys.animated() || !(point_setup_pos(p) == p.pos)) {
      point["setup_pos"] = float2_to_json(point_setup_pos(p));
    }
    put_keys(point, "pos_keys", p.pos_keys);
    put_keys(point, "radius_keys", p.radius_keys);
    return point;
  });
  json curves = json_array_of(drawing.curves.size(), [&](size_t index) {
    const Curve &curve = drawing.curves[index];
    json curve_points = json_array_of(curve.points.size(), [&](size_t k) {
      const CurvePoint &cp = curve.points[k];
      /* Only what isn't the reader's default: most points have none of these, and a large file has many. */
      json point = {{"point", cp.point}};
      if (cp.curvature != CURVATURE_SMOOTH) {
        point["curvature"] = num(cp.curvature);
      }
      if (cp.weight_in != 1.0f) {
        point["weight_in"] = num(cp.weight_in);
      }
      if (cp.weight_out != 1.0f) {
        point["weight_out"] = num(cp.weight_out);
      }
      if (cp.offset_in != 0.0f) {
        point["offset_in"] = num(cp.offset_in);
      }
      if (cp.offset_out != 0.0f) {
        point["offset_out"] = num(cp.offset_out);
      }
      if (cp.select_in) {
        point["select_in"] = true;
      }
      if (cp.select_out) {
        point["select_out"] = true;
      }
      if (cp.edge_hidden) {
        point["edge_hidden"] = true;
      }
      if (cp.edge_deselected) {
        point["edge_deselected"] = true;
      }
      if (cp.aligned) {
        point["aligned"] = true;
      }
      if (cp.handles_set) {
        point["handle_in"] = float2_to_json(cp.handle_in);
        point["handle_out"] = float2_to_json(cp.handle_out);
        for (const bool in : {true, false}) {
          const float2 setup = handle_setup(cp, in);
          if ((in ? cp.handle_in_keys : cp.handle_out_keys).animated() || !(setup == (in ? cp.handle_in : cp.handle_out))) {
            point[in ? "setup_in" : "setup_out"] = float2_to_json(setup);
          }
        }
      }
      put_keys(point, "curvature_keys", cp.curvature_keys);
      put_keys(point, "handle_in_keys", cp.handle_in_keys);
      put_keys(point, "handle_out_keys", cp.handle_out_keys);
      return point;
    });
    return json{{"closed", curve.closed}, {"points", std::move(curve_points)}};
  });
  json shapes = json::array();
  for (const Shape &shape : drawing.shapes) {
    json edges = json::array();
    for (const ShapeEdge &edge : shape.edges) {
      edges.push_back(json::array({edge.curve, edge.segment}));
    }
    shapes.push_back({{"id", shape.id},
                      {"name", shape.name},
                      {"fill", shape.has_fill},
                      {"outline", shape.has_outline},
                      {"style", style_to_json(shape.style)},
                      {"edges", std::move(edges)}});
    if (shape.material != 0) {
      shapes.back()["material"] = shape.material;
    }
    if (shape.line_align != LineAlign::Middle) {
      shapes.back()["line_align"] = line_align_name(shape.line_align);
    }
    if (!shape.material_last.empty()) {
      shapes.back()["material_last"] = shape.material_last;
    }
    /* Left out for Loops: each loop filled on its own, as every shape was before holes. */
    if (shape.fill_rule != FillRule::Loops) {
      shapes.back()["fill_rule"] = shape.fill_rule == FillRule::EvenOdd ? "EVEN_ODD" : "NONZERO";
    }
    /* The shape tree: left out for a shape of the drawing's own, shown. */
    if (shape.parent != 0) {
      static const char *const OPS[] = {"UNION", "SUBTRACT", "INTERSECT", "EXCLUDE"};
      shapes.back()["parent"] = shape.parent;
      shapes.back()["op"] = OPS[int(shape.op)];
    }
    if (shape.smoothing != 0.0f) {
      shapes.back()["smoothing"] = num(shape.smoothing);
    }
    if (!shape.use_parent_line) {
      shapes.back()["use_parent_line"] = false;
    }
    put_keys(shapes.back(), "smoothing_keys", shape.smoothing_keys);
    shape_each_color(shape, [&](const ColorKeys &keys, const Color & /*color*/, bool fill) {
      for (size_t i = 0; i < COLOR_PARTS && !keys.blank(); i++) {
        put_keys(shapes.back(), color_keys_name(fill, i).c_str(), keys[i]);
      }
    });
    if (!shape.shown) {
      shapes.back()["shown"] = false;
    }
    if (shape.seed != 0) {
      shapes.back()["seed"] = shape.seed;
    }
  }
  json out = {{"points", std::move(points)},
              {"curves", std::move(curves)},
              {"shapes", std::move(shapes)},
              {"next_id", drawing.next_id}};
  if (drawing.active_point != 0) {
    out["active_point"] = drawing.active_point;
  }
  if (!drawing.groups.empty()) {
    /* Point groups: each member as [point id, weight]. */
    json groups = json::array();
    for (const PointGroup &g : drawing.groups) {
      json members = json::array();
      for (const auto &[id, w] : g.weights) {
        members.push_back({id, num(w)});
      }
      groups.push_back({{"name", g.name}, {"points", std::move(members)}, {"locked", g.locked}});
    }
    out["groups"] = std::move(groups);
    out["active_group"] = drawing.active_group;
  }
  if (!drawing.grids.empty()) {
    /* Grids: their cells and their nodes' point ids, row by row from the bottom. */
    json grids = json::array();
    for (const DrawingGrid &g : drawing.grids) {
      grids.push_back({{"name", g.name}, {"columns", g.columns}, {"rows", g.rows}, {"nodes", g.nodes}});
    }
    out["grids"] = std::move(grids);
  }
  return out;
}

/* A reference's own changes on top of its original. */
static json reference_to_json(const ReferenceSettings &rs)
{
  json points = json::array();
  for (const auto &[id, o] : rs.points) {
    json p = {{"id", id}, {"offset", float2_to_json(o.offset)}};
    put_keys(p, "offset_keys", o.offset_keys);
    points.push_back(std::move(p));
  }
  json looks = json::array();
  for (const auto &[id, look] : rs.looks) {
    json l = {{"id", id}};
    if (look.fill_set) {
      l["fill"] = color_to_json(look.fill);
    }
    if (look.line_set) {
      l["line"] = color_to_json(look.line);
    }
    if (look.width_set) {
      l["line_width"] = num(look.line_width);
    }
    if (look.align_set) {
      l["line_align"] = line_align_name(look.line_align);
    }
    if (look.brush_set) {
      l["brush"] = brush_to_json(look.brush);
    }
    if (look.has_fill_set) {
      l["has_fill"] = look.has_fill;
    }
    if (look.has_outline_set) {
      l["has_outline"] = look.has_outline;
    }
    if (look.hidden) {
      l["hidden"] = true;
    }
    looks.push_back(std::move(l));
  }
  json swaps = json::array();
  for (const ReferenceSwap &s : rs.swaps) {
    swaps.push_back({{"from", color_to_json(s.from)}, {"to", color_to_json(s.to)}, {"fill", s.fill}, {"line", s.line}});
  }
  json weights = json::array();
  for (const auto &[id, list] : rs.weights) {
    json ws = json::array();
    for (const BoneWeight &w : list) {
      ws.push_back(json::array({w.bone, num(w.weight)}));
    }
    weights.push_back({{"id", id}, {"weights", std::move(ws)}});
  }
  json handles = json::array();
  for (const auto &[key, o] : rs.handles) {
    json h = {{"point", key.point}, {"toward", key.toward}, {"side", key.in ? "IN" : "OUT"},
              {"offset", float2_to_json(o.offset)}};
    put_keys(h, "offset_keys", o.offset_keys);
    handles.push_back(std::move(h));
  }
  json edges = json::array();
  for (const auto &[key, hidden] : rs.edges) {
    edges.push_back({{"from", key.first}, {"to", key.second}, {"hidden", hidden}});
  }
  return {{"edit_points", rs.edit_points},
          {"follow_animation", rs.follow_animation},
          {"match_original", rs.match_original},
          {"own_channels", rs.own_channels},
          {"handles", std::move(handles)},
          {"edges", std::move(edges)},
          {"points", std::move(points)},
          {"looks", std::move(looks)},
          {"swaps", std::move(swaps)},
          {"weights", std::move(weights)}};
}

/* The folder of the .oanim being written or read: media files are saved relative to it as well as
 * absolute, and found from either (the project folder moved, or the drive letter changed). */
/* Per thread: an autosave writes on its own thread while the main one may save or open. */
static thread_local std::filesystem::path g_file_folder;

static const char *const MEDIA_FIT_IDS[] = {"FIT", "FILL", "STRETCH", "ORIGINAL"};
static const char *const MEDIA_TIMING_IDS[] = {"REAL_TIME", "FRAME_BY_FRAME"};
static const char *const MEDIA_END_IDS[] = {"HOLD", "LOOP", "HIDE"};

/* A gradient layer's settings and its stops (by point id, in path order). */
static json gradient_to_json(const GradientSettings &g)
{
  json stops = json::array();
  for (const GradientStop &s : g.stops) {
    stops.push_back({{"point", s.point},
                     {"color", color_to_json(s.color)},
                     {"midpoint", num(s.midpoint)},
                     {"falloff", gradient_falloff_identifier(s.falloff)}});
  }
  return {{"type", gradient_type_identifier(g.type)},
          {"ends", gradient_ends_identifier(g.ends)},
          {"mix", gradient_mix_identifier(g.mix)},
          {"squash", num(g.squash)},
          {"stops", std::move(stops)}};
}

static json text_to_json(const TextSettings &t)
{
  static const char *const ALIGN[] = {"LEFT", "CENTER", "RIGHT", "JUSTIFY"};
  json runs = json::array();
  for (const TextRun &run : t.runs) {
    json r = {{"text", run.text},
              {"font", run.font},
              {"weight", run.weight},
              {"italic", run.italic},
              {"size", run.size},
              {"fill", run.has_fill},
              {"outline", run.has_outline},
              {"style", style_to_json(run.style)}};
    if (run.material != 0) {
      r["material"] = run.material;
    }
    if (!run.material_last.empty()) {
      r["material_last"] = run.material_last;
    }
    runs.push_back(std::move(r));
  }
  return {{"runs", std::move(runs)},
          {"align", ALIGN[std::clamp(int(t.align), 0, 3)]},
          {"line_spacing", t.line_spacing},
          {"letter_spacing", t.letter_spacing},
          {"word_spacing", t.word_spacing},
          {"shear", t.shear},
          {"box_width", t.box_width},
          {"dont_auto_key", t.no_auto_key}};
}

static json media_to_json(const MediaSettings &m)
{
  json clips = json::array();
  for (const MediaClip &c : m.clips) {
    json cj = {{"id", c.id},
               {"filepath", c.filepath},
               {"start", c.start},
               {"length", c.length},
               {"in", c.in},
               {"timing", MEDIA_TIMING_IDS[int(c.timing)]},
               {"end", MEDIA_END_IDS[int(c.end)]}};
    if (c.loop_in >= 0.0) {
      cj["loop_in"] = c.loop_in;
    }
    if (const double rate = media_clip_own_rate(c); rate > 0.0) {
      cj["file_fps"] = rate;
    }
    if (!g_file_folder.empty() && !c.filepath.empty()) {
      std::error_code ec;
      const std::filesystem::path file = path_from_utf8(c.filepath);
      /* (As it is named from the project, a link to somewhere else on the way too. Going up from a project folder that is
       * itself a link lands elsewhere: then by where the two really are.) */
      std::filesystem::path rel = file.lexically_normal().lexically_relative(g_file_folder.lexically_normal());
      if (rel.empty() || (*rel.begin() == ".." && !std::filesystem::equivalent(g_file_folder / rel, file, ec))) {
        rel = std::filesystem::relative(file, g_file_folder, ec);
      }
      if (!c.relative.empty() && c.relative_of == c.filepath &&
          !std::filesystem::is_regular_file(path_from_utf8(c.filepath), ec))
      {
        /* Missing: where the file it was opened from had it beside it, so it is found once put there. */
        cj["relative"] = c.relative;
      }
      else if (!ec && !rel.empty()) {
        const std::u8string text = rel.generic_u8string();
        cj["relative"] = std::string(text.begin(), text.end());
      }
    }
    else if (!c.relative.empty() && c.relative_of == c.filepath) {
      /* Copied while missing: the copy is found where the one copied is. */
      cj["relative"] = c.relative;
    }
    if (c.sequence) {
      cj["sequence"] = true;
    }
    if (!c.packed.empty()) {
      cj["packed"] = c.packed;
    }
    clips.push_back(std::move(cj));
  }
  return {{"fit", MEDIA_FIT_IDS[int(m.fit)]},
          {"greyscale", m.greyscale},
          {"tint", color_to_json(m.tint)},
          {"tint_amount", num(m.tint_amount)},
          {"in_front", m.in_front},
          {"dont_auto_key", m.no_auto_key},
          {"volume", num(m.volume)},
          {"muted", m.muted},
          {"next_clip_id", m.next_clip_id},
          {"clips", std::move(clips)}};
}

/* `children` off: a group without its layers (the iPad's view, sent a layer at a time). */
static json layer_to_json(const Layer &layer, bool children = true)
{
  json j = {
      {"id", layer.id},
      {"name", layer.name},
      {"type", enum_identifier("type", int(layer.type))},
      {"visible", layer.visible},
      {"render_visible", layer.render_visible},
      {"locked", layer.locked},
      {"edit_with_bones", layer.edit_with_bones},
      {"ignore_group_deforms", layer.ignore_group_deforms},
      {"line_art", layer.line_art},
      {"mirror_x", layer.mirror_x},
      {"key_whole_drawing", layer.key_whole_drawing},
      {"edit_descendants", layer.edit_descendants},
      {"sub_bone_group", layer.sub_bone_group},
      {"link_same_named", layer.link_same_named},
      {"expanded", layer.expanded},
      {"selected", layer.selected},
      {"position", float2_to_json(layer.position)},
      {"rotation", num(layer.rotation)},
      {"scale", float2_to_json(layer.scale)},
      {"opacity", num(layer.opacity)},
  };
  if (!layer.selectable) {
    j["selectable"] = false;
  }
  if (layer.patch_shape) {
    j["patch_shape"] = true;
  }
  if (layer.shear.x != 0.0f || layer.shear.y != 0.0f) {
    j["shear"] = float2_to_json(layer.shear);
  }
  if (layer.blend_mode != 0) {
    j["blend_mode"] = layer.blend_mode;
  }
  /* A drawing's colour with its bones, written as a bone's. */
  if (layer.color_set != 0) {
    j["color_set"] = bone_color_set_identifier(layer.color_set);
  }
  if (layer.color_set == BONE_COLOR_CUSTOM) {
    json shades = json::array();
    for (const Color &c : layer.custom_colors) {
      shades.push_back({num(c.r), num(c.g), num(c.b)});
    }
    j["custom_colors"] = shades;
  }
  if (layer.parent_bone != 0) {
    j["parent_bone"] = layer.parent_bone;
  }
  /* Always written: Curve is the default now, and a file without it was saved when Layer was. "POINTS" is what earlier
   * versions read for a drawing that moves with one bone. */
  const bool along = layer.parent_bone_chain_end != 0 || layer.parent_bone_head > 0.0f || layer.parent_bone_tail > 0.0f;
  j["parent_bone_deform"] = !layer.parent_bone_points                ? "LAYER" :
                            along && !layer.attached_to_end()        ? "CURVE" :
                                                                       "POINTS";
  if (layer.parent_bone_head > 0.0f) {
    j["parent_bone_head"] = num(layer.parent_bone_head);
  }
  if (layer.parent_bone_tail > 0.0f) {
    j["parent_bone_tail"] = num(layer.parent_bone_tail);
  }
  if (layer.parent_bone_chain_end != 0) {
    j["parent_bone_chain_end"] = layer.parent_bone_chain_end;
  }
  if (layer.parent_bone_attach != BoneAttach::Body) {
    j["parent_bone_attach"] = layer.parent_bone_attach == BoneAttach::Head ? "HEAD" : "TAIL";
  }
  if (layer.parent_bone_turn != BoneAttachTurn::Bone) {
    j["parent_bone_turn"] = layer.parent_bone_turn == BoneAttachTurn::Half ? "HALF" : "NONE";
  }
  if (layer.armature_removed) {
    j["armature_removed"] = true;
  }
  if (layer.bones_left != 0) {
    j["bones_left"] = layer.bones_left;
  }
  if (layer.clip_to_below) {
    j["clip_to_below"] = true;
  }
  if (layer.clip_exclude_strokes) {
    j["clip_exclude_strokes"] = true;
  }
  if (!layer.clip_show) {
    j["clip_show"] = false;
  }
  if (!layer.masks.empty()) {
    json masks = json::array();
    for (const LayerMask &card : layer.masks) {
      json steps = json::array();
      const auto step_json = [](auto &&self, const MaskStep &m) -> json {
        json s = {{"mode", mask_mode_identifier(m.mode)},
                  {"invert", m.invert},
                  {"layers", m.layers},
                  {"combine", mask_combine_identifier(m.combine)},
                  {"grow", num(m.grow)},
                  {"fills_only", m.fills_only},
                  {"strokes_only", m.strokes_only},
                  {"inside_stroke", m.inside_stroke},
                  {"filled", m.filled},
                  {"extend", mask_extend_identifier(m.extend)},
                  {"show_expanded", m.show_expanded}};
        if (m.under) {
          s["under"] = true;
        }
        if (!m.hidden_masks) {
          s["hidden_masks"] = false;
        }
        if (m.muted) {
          s["muted"] = true;
        }
        if (m.group) {
          json children = json::array();
          for (const MaskStep &child : m.children) {
            children.push_back(self(self, child));
          }
          s["group"] = true;
          s["children"] = std::move(children);
        }
        if (m.whole) {
          s["whole"] = true;
        }
        if (!m.name.empty()) {
          s["name"] = m.name;
        }
        if (m.global != 0) {
          s["global"] = m.global;
        }
        return s;
      };
      for (const MaskStep &m : card.steps) {
        steps.push_back(step_json(step_json, m));
      }
      json mj = {{"name", card.name},
                 {"start", card.start_shown ? "EVERYTHING" : "NOTHING"},
                 {"steps", std::move(steps)},
                 {"enabled", card.enabled},
                 {"render", card.render},
                 {"cuts", mask_cuts_identifier(card.cuts)},
                 {"end_lines", card.end_lines},
                 {"end_lines_flat", card.end_lines_flat},
                 {"line_reach", num(card.line_reach)},
                 {"show_expanded", card.show_expanded}};
      if (card.kind != MaskKind::Shape) {
        mj["kind"] = mask_kind_identifier(card.kind);
      }
      if (card.follow_order) {
        mj["follow_order"] = true;
      }
      put_keys(mj, "line_reach_keys", card.line_reach_keys);
      masks.push_back(std::move(mj));
    }
    j["masks"] = std::move(masks);
  }
  if (!layer.modifiers.empty()) {
    json modifiers = json::array();
    for (const Modifier &m : layer.modifiers) {
      json mj = {{"type", m.type == ModifierType::Armature    ? "ARMATURE"
                          : m.type == ModifierType::Boolean   ? "BOOLEAN"
                          : m.type == ModifierType::Bevel     ? "BEVEL"
                          : m.type == ModifierType::Resample ? "RESAMPLE"
                                                              : deform_type_id(m.type)},
                 {"name", m.name},
                 {"show", m.show},
                 {"show_points", m.show_points},
                 {"show_expanded", m.show_expanded}};
      if (modifier_bends(m.type)) {
        mj["show_mesh"] = m.show_mesh;
      }
      if (m.type == ModifierType::Boolean) {
        mj["shapes"] = m.merge_shapes;
        json targets = json::array();
        for (const MergeTarget &t : m.merge_targets) {
          json tj = {{"layer", t.layer},
                     {"shapes", t.shapes},
                     {"operation", shape_op_id(t.op)},
                     {"smoothing", num(t.smoothing)},
                     {"show", t.show},
                     {"use_parent_line", t.use_parent_line}};
          put_keys(tj, "smoothing_keys", t.smoothing_keys);
          targets.push_back(std::move(tj));
        }
        mj["targets"] = std::move(targets);
      }
      if (m.type == ModifierType::Bevel) {
        mj["limit"] = m.bevel_limit == BevelLimit::Group ? "GROUP" : m.bevel_limit == BevelLimit::None ? "NONE" : "ANGLE";
        mj["width_type"] = m.bevel_width == BevelWidth::Width   ? "WIDTH"
                           : m.bevel_width == BevelWidth::Depth   ? "DEPTH"
                           : m.bevel_width == BevelWidth::Percent ? "PERCENT"
                                                                  : "OFFSET";
        mj["angle"] = num(m.bevel_angle);
        mj["group"] = m.bevel_group;
        mj["amount"] = num(m.bevel_amount);
        put_keys(mj, "amount_keys", m.bevel_amount_keys);
        mj["profile"] = num(m.bevel_profile);
        mj["clamp"] = m.bevel_clamp;
      }
      if (m.type == ModifierType::Resample) {
        mj["split"] = m.subdiv_by_length ? "LENGTH" : "COUNT";
        mj["spacing"] = num(m.subdiv_spacing);
        mj["render_spacing"] = num(m.subdiv_render_spacing);
        mj["pieces"] = m.subdiv_pieces;
        mj["max_pieces"] = m.subdiv_max_pieces;
        mj["weights"] = m.subdiv_from_bones ? "BONES" : "BLEND";
        mj["preserve_volume"] = m.subdiv_preserve_volume;
        mj["group"] = m.subdiv_group;
      }
      if (modifier_is_deform(m.type)) {
        mj["layer"] = m.deform_layer;
        if (m.id != 0) {
          mj["id"] = m.id;
        }
        mj["shape"] = m.deform_shape;
        mj["strength"] = num(m.deform_strength);
        put_keys(mj, "strength_keys", m.deform_strength_keys);
        mj["tolerance"] = num(m.deform_precision);
        mj["stretch"] = m.deform_stretch;
        if (m.deform_part_from != 0) {
          mj["part_from"] = m.deform_part_from;
          mj["part_to"] = m.deform_part_to;
        }
        mj["resample_self"] = m.deform_resample_self;
        if (m.follow_limit != FollowLimit::None) {
          mj["limit"] = m.follow_limit == FollowLimit::Shape ? "SHAPE" : "GROUP";
          mj["limit_shape"] = m.follow_limit_shape;
          mj["limit_group"] = m.follow_limit_group;
          mj["limit_invert"] = m.follow_limit_invert;
        }
        mj["split"] = m.subdiv_by_length ? "LENGTH" : "COUNT";
        mj["spacing"] = num(m.subdiv_spacing);
        mj["pieces"] = m.subdiv_pieces;
        if (m.type == ModifierType::CageDeform || m.type == ModifierType::FollowDeform) {
          mj["cage_method"] = cage_method_id(m.deform_cage_method);
          mj["blend"] = num(m.deform_blend);
          mj["range"] = num(m.deform_range);
        }
        if (m.type == ModifierType::CurveDeform || m.type == ModifierType::CageDeform) {
          mj["envelope_method"] = envelope_method_id(m.deform_envelope_method);
          mj["pre_blend"] = num(m.deform_pre_blend);
          mj["post_blend"] = num(m.deform_post_blend);
        }
        if (m.type == ModifierType::CurveDeform) {
          mj["curve_method"] = curve_method_id(m.deform_curve_method);
        }
        /* (A Cage Deform keeps it, for when its shape is an open line again.) */
        if (m.type == ModifierType::CurveDeform || m.type == ModifierType::CageDeform) {
          mj["even_spacing"] = m.deform_even_spacing;
        }
        if (m.type == ModifierType::FollowDeform) {
          mj["point"] = {num(m.deform_point.x), num(m.deform_point.y)};
          mj["point2"] = {num(m.deform_point2.x), num(m.deform_point2.y)};
          mj["show_point"] = m.deform_show_point;
          mj["two"] = m.deform_two;
          mj["rotation"] = m.deform_rotation;
          mj["scale"] = m.deform_scale;
          mj["shift"] = {num(m.deform_shift.x), num(m.deform_shift.y)};
          mj["shift2"] = {num(m.deform_shift2.x), num(m.deform_shift2.y)};
          put_keys(mj, "shift_keys", m.deform_shift_keys);
          put_keys(mj, "shift2_keys", m.deform_shift2_keys);
          if (m.deform_point_id != 0) {
            mj["point_id"] = m.deform_point_id;
          }
          if (m.deform_point2_id != 0) {
            mj["point2_id"] = m.deform_point2_id;
          }
        }
        if (m.type == ModifierType::MeshDeform || m.type == ModifierType::FollowDeform) {
          mj["mesh_method"] = mesh_method_id(m.deform_mesh_method);
          mj["smooth"] = m.deform_smooth;
          mj["blend"] = num(m.deform_blend);
          mj["falloff"] = num(m.deform_falloff);
        }
      }
      modifiers.push_back(std::move(mj));
    }
    j["modifiers"] = std::move(modifiers);
  }
  if (layer.is_bone_layer()) {
    json bones = json::array();
    for (const Bone &b : layer.bones) {
      json bj = {{"id", b.id},
                 {"name", b.name},
                 {"parent", b.parent},
                 {"position", float2_to_json(b.position)},
                 {"angle", num(b.angle)},
                 {"setup_position", float2_to_json(b.setup_position)},
                 {"setup_angle", num(b.setup_angle)},
                 {"setup_scale", float2_to_json(b.setup_scale)},
                 {"length", num(b.length)},
                 {"scale", float2_to_json(b.scale)},
                 {"strength", num(b.strength)}};
      if (b.color_set != 0) {
        bj["color_set"] = bone_color_set_identifier(b.color_set);
      }
      if (b.color_set == BONE_COLOR_CUSTOM) {
        json shades = json::array();
        for (const Color &c : b.custom_colors) {
          shades.push_back({num(c.r), num(c.g), num(c.b)});
        }
        bj["custom_colors"] = shades;
      }
      if (b.connected) {
        bj["connected"] = true;
      }
      if (b.follow_knob) {
        bj["follow_knob"] = true;
      }
      if (!b.inherit_rotation) {
        bj["inherit_rotation"] = false;
      }
      if (b.swap_layer != 0) {
        bj["swap"] = {b.swap_layer, b.swap_bone};
      }
      if (b.outer_bone != 0) {
        bj["outer_parent"] = {b.outer_layer, b.outer_bone};
        /* Its frame at rest, worked out again each frame, kept so a copy pasted outside that bone layer lets go of
         * it where it rests (its place and length are in that frame). */
        const Transform2D &f = b.outer_setup;
        bj["outer_setup"] = {f.a, f.b, f.c, f.d, f.tx, f.ty};
      }
      if (b.inherit_scale != InheritScale::Full) {
        bj["inherit_scale"] = b.inherit_scale == InheritScale::Stretch ? "STRETCH" :
                              b.inherit_scale == InheritScale::Uniform ? "UNIFORM" : "NONE";
      }
      if (!b.local_location) {
        bj["local_location"] = false;
      }
      if (b.selected || b.select_head || b.select_tail) {
        bj["selected"] = b.selected;
        bj["select_head"] = b.select_head;
        bj["select_tail"] = b.select_tail;
      }
      put_keys(bj, "position_keys", b.position_keys);
      put_keys(bj, "angle_keys", b.angle_keys);
      put_keys(bj, "scale_keys", b.scale_keys);
      if (b.depth != 1.0f || keys_kept(b.depth_keys)) {
        bj["depth"] = num(b.depth);
        put_keys(bj, "depth_keys", b.depth_keys);
      }
      /* Bendy bones' handles, where off their rest or keyed. */
      bone_curve_channels(b, [&](std::string_view name, const float &value, const Channel<float> &keys) {
        if (value != bone_curve_channel_default(name) || keys_kept(keys)) {
          bj[std::string(name)] = num(value);
          put_keys(bj, (std::string(name) + "_keys").c_str(), keys);
        }
      });
      bj["end_distance"] = b.keep_end_distance;
      if (b.bendy) {
        bj["bendy"] = true;
      }
      if (b.shape != BoneShape::None) {
        bj["shape"] = "CUSTOM";
      }
      if (b.type == BoneType::Pin) {
        bj["type"] = "PIN";
      }
      if (b.pin_size != 1.0f) {
        bj["pin_size"] = num(b.pin_size);
      }
      if (b.shape_layer != 0) {
        bj["shape_layer"] = b.shape_layer;
      }
      if (b.full_turn) {
        bj["full_turn"] = true;
      }
      /* Slide X, Slide Y and Size: each row's two sides, by name. */
      {
        json drives = json::object();
        for (size_t row = 0; row < b.drive_actions.size(); row++) {
          json sides = json::array();
          bool any = false;
          for (const std::string &a : b.drive_actions[row]) {
            sides.push_back(a);
            any = any || !a.empty();
          }
          if (any) {
            drives[bone_drive_id(BoneDrive(row + 1))] = std::move(sides);
          }
        }
        if (!drives.empty()) {
          bj["drive_actions"] = std::move(drives);
        }
        if (b.slide_loop) {
          bj["slide_loop"] = true;
        }
        if (b.slide_repeat != 1.0f) {
          bj["slide_repeat"] = num(b.slide_repeat);
        }
        if (b.drive_rows != 1) {
          bj["drive_rows"] = int(b.drive_rows);
        }
      }
      if (!b.collections.empty()) {
        bj["collections"] = b.collections;
      }
      if (b.type == BoneType::Controller2D) {
        bj["type"] = "CONTROLLER_2D";
        json actions = json::object();
        for (int side = 0; side < CONTROLLER_SIDES; side++) {
          if (!b.controller_actions[side].empty()) {
            actions[controller_side_id(side)] = b.controller_actions[side];
          }
        }
        bj["controller_actions"] = std::move(actions);
        bj["controller_frame_size"] = num(b.controller_frame_size);
        if (b.controller_box_angle != 0.0f) {
          bj["controller_box_angle"] = num(b.controller_box_angle);
        }
        if (b.controller_knob_independent) {
          bj["controller_knob_independent"] = true;
        }
        if (!b.controller_contain_knob) {
          bj["controller_contain_knob"] = false;
        }
        if (b.controller_box_show != ControllerBoxShow::Always) {
          bj["controller_box_show"] = b.controller_box_show == ControllerBoxShow::Selected ? "SELECTED" : "NEVER";
        }
        if (b.controller_knob_parent != 0) {
          bj["controller_knob_parent"] = b.controller_knob_parent;
        }
        if (!b.controller_size_auto) {
          bj["controller_size_auto"] = false;
        }
        if (!b.controller_spots.empty()) {
          json spots = json::array();
          for (const ControllerSpot &spot : b.controller_spots) {
            spots.push_back({{"name", spot.name}, {"at", {num(spot.at.x), num(spot.at.y)}}});
          }
          bj["controller_spots"] = std::move(spots);
        }
      }
      if (!b.constraints.empty()) {
        json constraints = json::array();
        for (const BoneConstraint &c : b.constraints) {
          const auto spring = [](const BoneSpring &s) {
            json sj{{"enabled", s.enabled}, {"settle_speed", num(s.settle_speed)},
                    {"bounce", num(s.bounce)},        {"inertia", num(s.inertia)},
                    {"stretch", num(s.stretch)},
                    {"use_limit", s.use_limit},       {"limit", num(s.limit)},
                    {"use_squash_limit", s.use_squash_limit}, {"squash_limit", num(s.squash_limit)}};
            put_keys(sj, "settle_speed_keys", s.settle_speed_keys);
            put_keys(sj, "bounce_keys", s.bounce_keys);
            put_keys(sj, "inertia_keys", s.inertia_keys);
            put_keys(sj, "stretch_keys", s.stretch_keys);
            put_keys(sj, "limit_keys", s.limit_keys);
            put_keys(sj, "squash_limit_keys", s.squash_limit_keys);
            return sj;
          };
          json cj = {{"type", bone_constraint_identifier(c.type)},
                     {"name", c.name},
                     {"enabled", c.enabled},
                     {"expanded", c.expanded},
                     {"influence", num(c.influence)},
                     {"min_turn", num(c.min_angle)},
                     {"max_turn", num(c.max_angle)},
                     {"amount", num(c.amount)},
                     {"target", c.target},
                     {"factor", num(c.factor)},
                     {"delay", c.delay},
                     {"target_space", bone_space_identifier(c.target_space)},
                     {"owner_space", bone_space_identifier(c.owner_space)},
                     {"use_x", c.use_x},
                     {"use_y", c.use_y},
                     {"invert_x", c.invert_x},
                     {"invert_y", c.invert_y},
                     {"invert", c.invert},
                     {"mix_add", c.mix_add},
                     {"use_offset", c.use_offset},
                     {"use_add", c.use_add},
                     {"power", num(c.power)},
                     {"make_uniform", c.make_uniform},
                     {"head_tail", num(c.head_tail)},
                     {"ik_head", c.ik_head},
                     {"keep_angle", c.keep_angle},
                     {"soft", c.soft},
                     {"pin", num(c.pin)},
                     {"shape_layer", c.shape_layer},
                     {"shape", c.shape_id},
                     {"follow_layer", c.follow_layer},
                     {"follow_modifier", c.follow_modifier},
                     {"follow_point", {num(c.follow_point.x), num(c.follow_point.y)}},
                     {"follow_rest", {num(c.follow_rest.x), num(c.follow_rest.y)}},
                     {"follow_show", c.follow_show},
                     {"follow_two", c.follow_two},
                     {"follow_point2", {num(c.follow_point2.x), num(c.follow_point2.y)}},
                     {"follow_rest2", {num(c.follow_rest2.x), num(c.follow_rest2.y)}},
                     {"follow_rotation", c.follow_rotation},
                     {"follow_scale", c.follow_scale},
                     {"follow_shift", {num(c.follow_shift.x), num(c.follow_shift.y)}},
                     {"follow_shift2", {num(c.follow_shift2.x), num(c.follow_shift2.y)}},
                     {"follow_point_id", c.follow_point_id},
                     {"follow_point2_id", c.follow_point2_id},
                     {"follow_three", c.follow_three},
                     {"follow_point3", {num(c.follow_point3.x), num(c.follow_point3.y)}},
                     {"follow_rest3", {num(c.follow_rest3.x), num(c.follow_rest3.y)}},
                     {"follow_shift3", {num(c.follow_shift3.x), num(c.follow_shift3.y)}},
                     {"follow_point3_id", c.follow_point3_id},
                     {"follow_scale_mode", c.follow_scale_mode == FollowScaleMode::AlongLine ? "ALONG_LINE" : "UNIFORM"},
                     {"follow_volume", num(c.follow_volume)},
                     {"fit", c.shape_fit == ShapeFit::Whole ? "WHOLE" : "CENTER"},
                     {"fit_layer", c.fit_layer},
                     {"overlap", num(c.overlap)},
                     {"softness", num(c.softness)},
                     {"affect_transform", c.affect_transform},
                     {"child_position", c.child_position},
                     {"child_rotation", c.child_rotation},
                     {"child_scale", c.child_scale},
                     {"weight", num(c.weight)},
                     {"wind_catch", num(c.wind_catch)},
                     {"push_position", num(c.push_position)},
                     {"push_rotation", num(c.push_rotation)},
                     {"own_gravity", c.own_gravity},
                     {"own_wind", c.own_wind},
                     {"own_gravity_set", c.own_gravity_set},
                     {"own_wind_set", c.own_wind_set},
                     {"gravity", num(c.gravity)},
                     {"wind", num(c.wind)},
                     {"wind_direction", num(c.wind_direction)},
                     {"wind_gusts", num(c.wind_gusts)},
                     {"wind_gust_speed", num(c.wind_gust_speed)},
                     {"wind_turbulence", num(c.wind_turbulence)},
                     {"angle_spring", spring(c.angle_spring)},
                     {"position_spring", spring(c.position_spring)},
                     {"scale_spring", spring(c.scale_spring)}};
          put_keys(cj, "influence_keys", c.influence_keys);
          put_keys(cj, "pin_keys", c.pin_keys);
          put_keys(cj, "path_keys", c.path_keys);
          put_keys(cj, "follow_shift_keys", c.follow_shift_keys);
          put_keys(cj, "follow_shift2_keys", c.follow_shift2_keys);
          put_keys(cj, "follow_shift3_keys", c.follow_shift3_keys);
          put_keys(cj, "weight_keys", c.weight_keys);
          put_keys(cj, "wind_catch_keys", c.wind_catch_keys);
          put_keys(cj, "push_position_keys", c.push_position_keys);
          put_keys(cj, "push_rotation_keys", c.push_rotation_keys);
          put_keys(cj, "gravity_keys", c.gravity_keys);
          put_keys(cj, "wind_keys", c.wind_keys);
          put_keys(cj, "wind_direction_keys", c.wind_direction_keys);
          put_keys(cj, "wind_gusts_keys", c.wind_gusts_keys);
          put_keys(cj, "wind_gust_speed_keys", c.wind_gust_speed_keys);
          put_keys(cj, "wind_turbulence_keys", c.wind_turbulence_keys);
          constraints.push_back(std::move(cj));
        }
        bj["constraints"] = std::move(constraints);
      }
      bones.push_back(std::move(bj));
    }
    j["bones"] = std::move(bones);
    if (!layer.actions.empty()) {
      j["actions"] = layer.actions;
    }
    if (!layer.bone_fixes.empty()) {
      json fixes = json::array();
      for (const BoneFix &f : layer.bone_fixes) {
        json fj = {{"name", f.name}, {"follows", f.follows}, {"auto_name", f.auto_name}};
        if (f.fade == BoneFixFade::Smooth) {
          fj["fade"] = "SMOOTH";
        }
        if (f.blend == BoneFixBlend::Replace) {
          fj["blend"] = "REPLACE";
        }
        fixes.push_back(std::move(fj));
      }
      j["bone_fixes"] = std::move(fixes);
    }
    if (!layer.action_plays.empty()) {
      json plays = json::array();
      for (const ActionPlay &a : layer.action_plays) {
        json pj = {{"name", a.name}, {"frame", num(a.frame)}, {"mute", a.mute},
                   {"loop", a.loop == ActionLoop::On ? "ON" : a.loop == ActionLoop::Off ? "OFF" : "AUTO"}};
        put_keys(pj, "frame_keys", a.frame_keys);
        plays.push_back(std::move(pj));
      }
      j["action_plays"] = std::move(plays);
    }
    j["next_bone_id"] = layer.next_bone_id;
    j["active_bone"] = layer.active_bone;
    if (!layer.bone_collections.empty()) {
      json collections = json::array();
      for (const BoneCollection &c : layer.bone_collections) {
        collections.push_back({{"id", c.id}, {"visible", c.visible}, {"solo", c.solo}});
      }
      j["bone_collections"] = std::move(collections);
      j["active_collection"] = layer.active_collection;
    }
    if (!layer.all_bones_visible || layer.all_bones_solo) {
      j["all_bones"] = {{"visible", layer.all_bones_visible}, {"solo", layer.all_bones_solo}};
    }
  }
  if (!layer.collections.empty()) {
    j["collections"] = layer.collections;
  }
  put_keys(j, "position_keys", layer.position_keys);
  put_keys(j, "rotation_keys", layer.rotation_keys);
  put_keys(j, "scale_keys", layer.scale_keys);
  put_keys(j, "shear_keys", layer.shear_keys);
  put_keys(j, "opacity_keys", layer.opacity_keys);
  put_keys(j, "visible_keys", layer.visible_keys);
  if (layer.draw_order != 0.0f) {
    j["draw_order"] = std::llround(layer.draw_order);
  }
  put_keys(j, "draw_order_keys", layer.draw_order_keys);
  if (!layer.switch_aliases.empty()) {
    j["aliases"] = layer.switch_aliases;
  }
  if (layer.is_switch()) {
    /* The child as a layer id (Rig is -1), as Draw Order names its target. */
    j["switch"] = std::llround(layer.switch_value);
    if (layer.switch_link) {
      j["switch_link"] = layer.switch_link;
    }
    if (layer.switch_own) {
      j["switch_own"] = layer.switch_own;
    }
    if (layer.switch_link_off) {
      j["switch_link_off"] = true;
    }
    put_keys(j, "switch_keys", layer.switch_keys);
  }
  if (layer.frame_by_frame) {
    j["frame_by_frame"] = true;
    /* One in a group: the group's timing, so it can be told and pasted elsewhere. */
    const FrameTiming *group = layer.frame_group.get();
    if (group) {
      j["frame_group"] = true;
    }
    j["frame_next_id"] = group ? group->next_id : layer.frame_next_id;
    j["frame_step"] = group ? group->step : layer.frame_step;
    j["frame_drawing"] = std::llround(group ? group->value : layer.frame_value);
    put_keys(j, "frame_keys", group ? group->keys : layer.frame_keys);
    json list = json::array();
    for (const FrameDrawing &d : group ? group->drawings : layer.frame_drawings) {
      json dj = {{"id", d.id}};
      if (!d.name.empty()) {
        dj["name"] = d.name;
      }
      if (d.mark != FrameMark::None) {
        dj["mark"] = FRAME_MARKS[size_t(d.mark)];
      }
      /* The one shown as it is now. */
      if (const VectorDrawing *art = layer.is_raster() ? nullptr : frame_artwork(layer, d.id)) {
        dj["drawing"] = layer_drawing_json(*art);
      }
      if (const RasterImage *art = layer.is_raster() ? frame_picture(layer, d.id) : nullptr) {
        dj["raster"] = raster_to_json(*art, layer.id, d.id);
      }
      list.push_back(std::move(dj));
    }
    j["frame_drawings"] = std::move(list);
  }
  if (layer.is_reference()) {
    /* A reference's drawing lives in its source; storing a copy would only go stale. */
    j["reference_source"] = layer.reference_source;
    j["reference"] = reference_to_json(layer.reference);
  }
  else if (layer.is_media()) {
    j["media"] = media_to_json(layer.media);
  }
  else if (layer.is_raster()) {
    j["raster"] = layer.frame_by_frame ? raster_to_json(RasterImage{layer.raster.pixel_size, layer.raster.show_tiles}, layer.id, 0) :
                                         raster_to_json(layer.raster, layer.id, 0);
  }
  else if (layer.is_text()) {
    /* The text, and its letters as they were made (so it shows where the font isn't installed). */
    j["text"] = text_to_json(layer.text);
    j["drawing"] = layer_drawing_json(layer.drawing);
  }
  else if (!layer.is_group() && !layer.frame_by_frame) {
    j["drawing"] = layer_drawing_json(layer.drawing);
    if (layer.is_gradient()) {
      j["gradient"] = gradient_to_json(layer.gradient);
    }
  }
  if (layer.is_group() && children) {
    json list = json::array();
    for (const Layer &child : layer.children) {
      list.push_back(layer_to_json(child));
    }
    j["children"] = std::move(list);
  }
  return j;
}

std::string oanim_layer_alone_json(const Layer &layer)
{
  Layer::rna();
  return layer_to_json(layer, false).dump(-1, ' ', false, json::error_handler_t::replace);
}

std::vector<std::string> oanim_layers_alone_json(const std::vector<const Layer *> &layers,
                                                  std::vector<std::string> *r_cbor)
{
  Layer::rna();
  std::vector<std::string> out(layers.size());
  if (r_cbor) {
    r_cbor->assign(layers.size(), std::string());
  }
  each_side_by_side(layers.size(), [&](size_t i) {
    const json j = layer_to_json(*layers[i], false);
    out[i] = j.dump(-1, ' ', false, json::error_handler_t::replace);
    if (r_cbor) {
      json::to_cbor(j, (*r_cbor)[i]);
    }
  });
  return out;
}

static json overlays_to_json(const ViewportOverlays &ov);
static json screen_to_json(const Screen &screen);
static constexpr const char *SHADING_MODES[] = {"WIREFRAME", "SOLID", "RENDERED"};

static json document_root(const Document &doc, bool with_layers)
{
  json texts = json::array();
  for (const Text &text : doc.texts) {
    texts.push_back({{"name", text.name}, {"body", text.body}, {"filepath", text.filepath}});
  }
  /* Every drawing written first, on all the cores at once (they are most of a large file's work, and each
   * stands alone), then the layers in order, each taking its own. */
  bool frames = false;
  std::vector<const VectorDrawing *> drawings;
  std::unordered_map<const VectorDrawing *, DrawingAhead> ahead;
  const auto gather = [&](auto &&self, const std::vector<Layer> &list) -> void {
    if (!with_layers) {
      return;
    }
    for (const Layer &layer : list) {
      frames = frames || layer.frame_by_frame;
      if (layer.is_group()) {
        self(self, layer.children);
      }
      else if (layer.frame_by_frame) {
        for (const FrameDrawing &d : layer.frame_drawings) {
          if (const VectorDrawing *art = layer.is_raster() ? nullptr : frame_artwork(layer, d.id); art && ahead[art].places++ == 0) {
            drawings.push_back(art);
          }
        }
      }
      else if (!layer.is_media()) {
        drawings.push_back(&layer.drawing);
        ahead[&layer.drawing].places++;
      }
    }
  };
  gather(gather, doc.layers);
  std::vector<json> written(drawings.size());
  Layer::rna();
  each_side_by_side(drawings.size(), [&](size_t i) { written[i] = drawing_to_json(*drawings[i]); });
  for (size_t i = 0; i < drawings.size(); i++) {
    ahead[drawings[i]].written = std::move(written[i]);
  }
  g_drawings_ahead = &ahead;
  json layers = json::array();
  for (const Layer &layer : doc.layers) {
    if (with_layers) {
      layers.push_back(layer_to_json(layer));
    }
  }
  g_drawings_ahead = nullptr;
  /* Keys of the animated gravity and wind, by setting. */
  json simulation_keys = json::object();
  for (const CustomChannel &c : doc.simulation.custom_channels) {
    put_keys(simulation_keys, c.path.c_str(), c.keys);
  }
  /* The camera: where it is now, and its keys (the zoom's hold log2 of the zoom, see data/camera.hh). */
  json camera_keys = json::object();
  put_keys(camera_keys, "position", doc.camera.position_keys);
  put_keys(camera_keys, "rotation", doc.camera.rotation_keys);
  for (const CustomChannel &c : doc.camera.custom_channels) {
    put_keys(camera_keys, c.path.c_str(), c.keys);
  }
  json camera = {{"position", float2_to_json(doc.camera.position)},
                 {"roll", num(doc.camera.rotation)},
                 {"zoom", num(camera_zoom(doc))},
                 {"selected", doc.camera.selected},
                 {"passepartout", num(doc.camera_passepartout)},
                 {"keys", std::move(camera_keys)}};
  json root = {
      {"format", FORMAT_NAME},
      {"version", frames ? OANIM_FILE_VERSION : OANIM_FILE_VERSION_NO_FRAMES},
      {"document",
       {
           {"name", doc.name},
           {"frame_start", doc.frame_start},
           {"frame_end", doc.frame_end},
           {"use_preview_range", doc.use_preview_range},
           {"frame_preview_start", doc.frame_preview_start},
           {"frame_preview_end", doc.frame_preview_end},
           {"frame_current", doc.frame_current},
           {"auto_key", doc.auto_key},
           {"auto_key_mode", Document::rna().find("auto_key_mode")->items[size_t(doc.auto_key_mode)].identifier},
           {"auto_freeze_keys", doc.auto_freeze_keys},
           {"time_together", doc.time_together},
           {"timeline_only_selected", doc.timeline_only_selected},
           {"timeline_lock", doc.timeline_lock},
           {"timeline_locked", doc.timeline_locked},
           {"timeline_show", doc.timeline_show},
           {"timeline_kinds", doc.timeline_kinds},
           {"timeline_search", doc.timeline_search},
           {"onion_skin", doc.onion_skin},
           {"onion_mode", Document::rna().find("onion_mode")->items[size_t(doc.onion_mode)].identifier},
           {"onion_style", Document::rna().find("onion_style")->items[size_t(doc.onion_style)].identifier},
           {"onion_tint", doc.onion_tint},
           {"onion_opacity", doc.onion_opacity},
           {"onion_before", doc.onion_before},
           {"onion_after", doc.onion_after},
           {"onion_step", doc.onion_step},
           {"onion_fade", doc.onion_fade},
           {"onion_all_layers", doc.onion_all_layers},
           {"onion_color_before", color_to_json(doc.onion_color_before)},
           {"onion_color_after", color_to_json(doc.onion_color_after)},
           {"motion_paths", doc.motion_paths},
           {"path_before", doc.path_before},
           {"path_after", doc.path_after},
           {"path_all", doc.path_all},
           {"path_step", doc.path_step},
           {"path_lines", doc.path_lines},
           {"path_show_all", doc.path_show_all},
           {"path_own_motion", doc.path_own_motion},
           {"path_dot_colors", Document::rna().find("path_dot_colors")->items[size_t(doc.path_dot_colors)].identifier},
           {"path_relative", Document::rna().find("path_relative")->items[size_t(doc.path_relative)].identifier},
           {"path_relative_layer", doc.path_relative_layer},
           {"path_relative_bone", doc.path_relative_bone},
           {"path_targets", [&] {
              json targets = json::array();
              for (const MotionPathTarget &t : doc.path_targets) {
                json tj = {{"layer", t.layer}, {"bone", t.bone}, {"point", t.point}, {"head", t.head},
                           {"pinned", t.pinned}};
                if (t.has_color) {
                  tj["color"] = color_to_json(t.color);
                }
                if (t.drawing) {
                  tj["drawing"] = true;
                }
                if (t.ik) {
                  tj["ik"] = true;
                }
                targets.push_back(std::move(tj));
              }
              return targets;
            }()},
           {"sync_mode", Document::rna().find("sync_mode")->items[size_t(doc.sync)].identifier},
           {"play_audio", doc.play_audio},
           {"use_audio_scrub", doc.audio_scrub},
           {"fps", num(doc.fps)},
           {"width", doc.width},
           {"height", doc.height},
           {"resolution_linked", doc.resolution_linked},
           {"resolution_aspect", num(doc.resolution_aspect)},
           {"background", color_to_json(doc.background)},
           {"render_transparent", doc.render_transparent},
           {"render_format", Document::rna().find("render_format")->items[size_t(doc.render_format)].identifier},
           {"render_sound", doc.render_sound},
           {"render_samples", doc.render_samples},
           {"viewport_overlays", overlays_to_json(doc.overlays)},
           {"viewport_shading",
            {{"layer_caching", doc.shading.layer_caching},
             {"frame_cache", doc.shading.frame_cache},
             {"mode", SHADING_MODES[int(doc.shading.mode)]},
             {"mode_last", SHADING_MODES[int(doc.shading.mode_last)]},
             {"random_wire_colors", doc.shading.random_wire_colors},
             {"solid_line_art", doc.shading.solid_line_art},
             {"camera_quality", doc.shading.camera_quality == CameraQuality::Fast   ? "FAST"
                                : doc.shading.camera_quality == CameraQuality::High ? "HIGH"
                                                                                     : "DEFAULT"},
             {"renderer", doc.shading.gpu_geometry ? "GPU_GEOMETRY" : "CLASSIC"}}},
           {"snapping",
            {{"on", doc.snap}, {"points", doc.snap_points}}},
           {"ui_open", doc.ui_open},
           {"ui_panel_order", doc.ui_panel_order},
           {"viewport_view", {{"center", {num(doc.view.center_x), num(doc.view.center_y)}}, {"zoom", num(doc.view.zoom)}}},
           {"render_quality", doc.render_quality},
           {"action", doc.action},
           {"gravity", num(doc.gravity)},
           {"wind", num(doc.wind)},
           {"wind_direction", num(doc.wind_direction)},
           {"wind_gusts", num(doc.wind_gusts)},
           {"wind_gust_speed", num(doc.wind_gust_speed)},
           {"wind_turbulence", num(doc.wind_turbulence)},
           {"simulation_start", doc.simulation_start},
           {"simulation_keys", std::move(simulation_keys)},
           {"camera", std::move(camera)},
           {"action_layer", doc.action_layer},
           {"active_layer", doc.active_layer},
           {"next_layer_id", doc.next_layer_id},
           {"layers", std::move(layers)},
           {"texts", std::move(texts)},
           {"materials", materials_to_json(doc)},
           {"collections", [&] {
              json list = json::array();
              for (const Collection &c : doc.collections) {
                list.push_back({{"id", c.id}, {"name", c.name}});
              }
              return list;
            }()},
           {"next_collection_id", doc.next_collection_id},
           {"brush_presets", brush_presets_to_json(doc)},
           {"brush_groups", doc.brush_groups},
           {"drivers", drivers_to_json(doc)},
           {"switch_links", [&] {
              json links = json::array();
              for (const SwitchLink &l : doc.switch_links) {
                json names = json::array();
                for (const SwitchLinkName &n : l.names) {
                  names.push_back({n.id, n.name});
                }
                json lj = {{"id", l.id}, {"lead", l.lead}, {"names", names}, {"next_name", l.next_name}};
                links.push_back(std::move(lj));
              }
              return links;
            }()},
           {"next_switch_link", doc.next_switch_link},
           {"joint_patches", [&] {
              json list = json::array();
              for (const JointPatch &p : doc.joint_patches) {
                const JointSettings s = joint_settings(doc, p);
                json pj = {{"id", p.id},
                           {"layers", {p.a, p.b}},
                           {"crease", joint_crease_identifier(p.crease)},
                           {"length", num(s.length)},
                           {"side", num(s.side)},
                           {"flat", p.flat},
                           {"enabled", p.enabled},
                           {"render", p.render},
                           {"show_expanded", p.show_expanded}};
                if (p.shape) {
                  pj["shape"] = p.shape;
                }
                put_keys(pj, "length_keys", s.length_keys);
                put_keys(pj, "side_keys", s.side_keys);
                list.push_back(std::move(pj));
              }
              return list;
            }()},
           {"next_joint_patch", doc.next_joint_patch},
           {"poses", [&] {
              json list = json::array();
              for (const PoseAsset &p : doc.poses) {
                json pose = json::parse(p.pose, nullptr, false);
                list.push_back({{"id", p.id},
                                {"name", p.name},
                                {"collection", p.collection},
                                {"pose", pose.is_discarded() ? json::object() : pose}});
                if (!p.frame_points.empty()) {
                  json framed = json::array();
                  for (const auto &[layer, point] : p.frame_points) {
                    framed.push_back({layer, point});
                  }
                  list.back()["frame_points"] = std::move(framed);
                }
              }
              return list;
            }()},
           {"next_pose_id", doc.next_pose_id},
           {"notes", annotations_to_json(doc)},
           {"guides", guides_to_json(doc)},
           {"active_guide", doc.active_guide},
           {"guide_settings",
            {{"show", doc.guide_settings.show},
             {"hue", doc.guide_settings.hue},
             {"opacity", doc.guide_settings.opacity}}},
           /* Mask rows take their layers' shapes before those layers' own masks (before this, a mask
            * layer's own masks cut its shape first, one level deep). */
           {"mask_sources", "shapes"},
       }},
  };
  if (!doc.screen.workspaces.empty()) {
    root["document"]["workspaces"] = screen_to_json(doc.screen);
  }
  return root;
}

std::string oanim_document_to_json(const Document &doc)
{
  /* Compact: a large file's indentation and line breaks were two thirds of its text. */
  return document_root(doc, true).dump(-1, ' ', false, json::error_handler_t::replace);
}

std::string oanim_document_shell_json(const Document &doc)
{
  json root = document_root(doc, false);
  json &d = root["document"];
  /* What changes as the PC is used but not what the page draws: left out, so it isn't sent again for them. The
   * frame goes on its own. */
  for (const char *key : {"layers", "frame_current", "viewport_view", "ui_open", "ui_panel_order", "workspaces",
                          "timeline_search", "timeline_locked", "active_guide"})
  {
    d.erase(key);
  }
  return root.dump(-1, ' ', false, json::error_handler_t::replace);
}

static bool file_write_bytes(const std::filesystem::path &path, const void *data, size_t size)
{
  std::ofstream out(path, std::ios::binary | std::ios::trunc);
  out.write(static_cast<const char *>(data), std::streamsize(size));
  out.close();
  return bool(out);
}

/* The tips and papers a file carries (assets/brush_carry.hh): their list, and each picture once beside it. */
static constexpr const char *BRUSH_PICTURES_ENTRY = "brush_pictures.json";
static constexpr const char *BRUSH_PICTURES_PREFIX = "brush_pictures/";
/* As many and as big as a brush pack's may be: a file comes from anybody. */
static constexpr mz_uint64 BRUSH_PICTURE_MOST = mz_uint64(64) << 20;
static constexpr mz_uint64 BRUSH_PICTURES_MOST = mz_uint64(1) << 30;

static std::string brush_picture_entry(size_t n)
{
  return BRUSH_PICTURES_PREFIX + std::to_string(n) + ".png";
}

static bool brush_pictures_write(mz_zip_archive &zip, const std::vector<CarriedPictures> &carried)
{
  if (carried.empty()) {
    return true;
  }
  std::map<std::string_view, size_t> stored;
  json list = json::array();
  for (const CarriedPictures &c : carried) {
    json files = json::array();
    for (const std::shared_ptr<const std::string> &bytes : c.pictures) {
      const auto [it, fresh] = stored.try_emplace(*bytes, stored.size());
      if (fresh && !mz_zip_writer_add_mem(&zip, brush_picture_entry(it->second).c_str(), bytes->data(), bytes->size(),
                                          MZ_NO_COMPRESSION))
      {
        return false;
      }
      files.push_back(it->second);
    }
    json item = {{"kind", c.paper ? "PAPER" : "TIP"}, {"name", c.name}, {"files", std::move(files)}};
    if (!c.author.empty()) {
      item["author"] = c.author;
    }
    if (!c.licence.empty()) {
      item["licence"] = c.licence;
    }
    list.push_back(std::move(item));
  }
  const std::string text = json{{"pictures", std::move(list)}}.dump(-1, ' ', false, json::error_handler_t::replace);
  return mz_zip_writer_add_mem(&zip, BRUSH_PICTURES_ENTRY, text.data(), text.size(), MZ_BEST_SPEED);
}

/* An entry's bytes, up to `room` of them (taken off it). */
static bool zip_entry_read(mz_zip_archive &zip, const std::string &name, mz_uint64 &room, std::string &r_bytes)
{
  const int index = mz_zip_reader_locate_file(&zip, name.c_str(), nullptr, 0);
  mz_zip_archive_file_stat stat;
  if (index < 0 || !mz_zip_reader_file_stat(&zip, mz_uint(index), &stat) ||
      stat.m_uncomp_size > std::min(room, BRUSH_PICTURE_MOST))
  {
    return false;
  }
  r_bytes.resize(size_t(stat.m_uncomp_size));
  room -= stat.m_uncomp_size;
  return mz_zip_reader_extract_to_mem(&zip, mz_uint(index), r_bytes.data(), r_bytes.size(), 0);
}

static std::string get_string(const json &j, const char *key, const std::string &fallback);
static const json &get_array(const json &j, const char *key);

static std::vector<CarriedPictures> brush_pictures_read(mz_zip_archive &zip)
{
  std::vector<CarriedPictures> carried;
  mz_uint64 room = BRUSH_PICTURES_MOST;
  std::string text;
  if (!zip_entry_read(zip, BRUSH_PICTURES_ENTRY, room, text)) {
    return carried;
  }
  const json root = json::parse(text, nullptr, false);
  if (!root.is_object()) {
    return carried;
  }
  std::map<size_t, std::shared_ptr<const std::string>> read;
  for (const json &item : get_array(root, "pictures")) {
    if (!item.is_object()) {
      continue;
    }
    CarriedPictures c;
    c.paper = get_string(item, "kind", "TIP") == "PAPER";
    c.name = get_string(item, "name", "");
    c.author = get_string(item, "author", "");
    c.licence = get_string(item, "licence", "");
    bool whole = !c.name.empty();
    for (const json &f : get_array(item, "files")) {
      if (!f.is_number_unsigned()) {
        whole = false;
        break;
      }
      const auto [it, fresh] = read.try_emplace(f.get<size_t>());
      std::string bytes;
      if (fresh && zip_entry_read(zip, brush_picture_entry(it->first), room, bytes) && brush_picture_ok(bytes)) {
        it->second = std::make_shared<const std::string>(std::move(bytes));
      }
      whole = whole && it->second;
      c.pictures.push_back(it->second);
    }
    if (whole && !c.pictures.empty()) {
      carried.push_back(std::move(c));
    }
  }
  return carried;
}

std::function<bool(std::string *r_error)> oanim_file_writer(const Document &doc, const std::string &path,
                                                            bool personal_brushes)
{
  /* What action bone actions add isn't data: it is worked out again on opening. */
  auto data = std::make_shared<Document>(doc);
  animation_strip_action_bones(*data);
  std::vector<CarriedPictures> carried = brush_pictures_used(*data);
  if (!personal_brushes) {
    for (const CarriedPictures &c : carried) {
      for (BrushPreset &p : data->brush_presets) {
        if (!c.paper && brush_pictures_personal(c) && p.settings.name == c.name) {
          p.shape_files.clear();
          p.shape_data.clear();
        }
      }
    }
    std::erase_if(carried, brush_pictures_personal);
  }
  /* Packed media beside it, as media/<id>/<name>: the bytes are shared, not copied. */
  std::vector<std::pair<std::string, std::shared_ptr<const std::string>>> media;
  for (const std::string &id : media_packed_used(*data)) {
    if (std::shared_ptr<const std::string> bytes = media_packed_shared(id)) {
      media.push_back({std::string(MEDIA_ENTRY_PREFIX) + id + "/" + media_packed_name(id), std::move(bytes)});
    }
  }
  /* Raster tiles: compressed as the file is written (each only once: it keeps what it was saved as). */
  std::vector<std::pair<std::string, RasterTilePtr>> raster;
  for (const Layer *layer : document_layers_flat(*data)) {
    if (layer->is_raster() && !layer->frame_by_frame) {
      for (const auto &[key, tile] : layer->raster.tiles) {
        raster.push_back({raster_entry(layer->id, key), tile});
      }
    }
    for (const FrameDrawing &d : layer->frame_drawings) {
      if (const RasterImage *art = layer->is_raster() ? frame_picture(*layer, d.id) : nullptr) {
        for (const auto &[key, tile] : art->tiles) {
          raster.push_back({raster_entry(layer->id, key, d.id), tile});
        }
      }
    }
  }
  return [data, media = std::move(media), raster = std::move(raster), carried = std::move(carried),
          path](std::string *r_error) {
    g_file_folder = path_from_utf8(path).parent_path();
    const std::string text = oanim_document_to_json(*data);
    g_file_folder.clear();

    /* Build the archive in memory: miniz's file functions can't open non-ASCII Windows paths. */
    mz_zip_archive zip{};
    if (!mz_zip_writer_init_heap(&zip, 0, 0)) {
      *r_error = "Could not start the archive";
      return false;
    }
    void *buffer = nullptr;
    size_t size = 0;
    /* Fast compression: on a large file the default level took several times as long for a few per cent. */
    bool built = mz_zip_writer_add_mem(&zip, DOCUMENT_ENTRY, text.data(), text.size(), MZ_BEST_SPEED);
    /* Video and sound are compressed already: stored. */
    for (const auto &[entry, bytes] : media) {
      if (built) {
        built = mz_zip_writer_add_mem(&zip, entry.c_str(), bytes->data(), bytes->size(), MZ_NO_COMPRESSION);
      }
    }
    /* Compressed already: stored. */
    for (const auto &[entry, tile] : raster) {
      if (built) {
        const std::shared_ptr<const std::string> bytes = raster_tile_pack(*tile);
        built = bytes && mz_zip_writer_add_mem(&zip, entry.c_str(), bytes->data(), bytes->size(), MZ_NO_COMPRESSION);
      }
    }
    /* The shape images file presets carry, as brush_shapes/<preset>/<file> (PNGs: stored). */
    for (size_t p = 0; p < data->brush_presets.size() && built; p++) {
      const BrushPreset &preset = data->brush_presets[p];
      for (size_t f = 0; f < preset.shape_files.size() && f < preset.shape_data.size() && built; f++) {
        const std::string entry = "brush_shapes/" + std::to_string(p) + "/" + preset.shape_files[f];
        built = mz_zip_writer_add_mem(&zip, entry.c_str(), preset.shape_data[f].data(), preset.shape_data[f].size(),
                                      MZ_NO_COMPRESSION);
      }
    }
    built = built && brush_pictures_write(zip, carried);
    built = built && mz_zip_writer_finalize_heap_archive(&zip, &buffer, &size);
    mz_zip_writer_end(&zip);
    if (!built) {
      mz_free(buffer);
      *r_error = "Could not compress the document";
      return false;
    }

    std::filesystem::path target = path_from_utf8(path);
    std::error_code ec;
#ifndef _WIN32
    /* Only a folder's own permissions stop a file in it being replaced here: a read-only one is left alone all the same,
     * one that is a link keeps being one, and who may read it stays as it was. */
    if (std::filesystem::is_symlink(target, ec)) {
      const std::filesystem::path linked = std::filesystem::canonical(target, ec);
      target = ec ? target : linked;
    }
    const std::filesystem::file_status was = std::filesystem::status(target, ec);
    if (std::filesystem::exists(was) && access(target.c_str(), W_OK) != 0) {
      mz_free(buffer);
      *r_error = "Could not replace " + path + ": it is read-only";
      return false;
    }
#endif
    std::filesystem::path temp = target;
    temp += u8"@";
    const bool written = file_write_bytes(temp, buffer, size);
    mz_free(buffer);
    if (!written) {
      std::filesystem::remove(temp, ec);
      *r_error = "Could not write " + path;
      return false;
    }
#ifndef _WIN32
    if (std::filesystem::exists(was)) {
      std::filesystem::permissions(temp, was.permissions(), ec);
    }
#endif
    std::filesystem::rename(temp, target, ec);
    if (ec) {
      *r_error = "Could not replace " + path + ": " + ec.message();
      std::filesystem::remove(temp, ec);
      return false;
    }
    return true;
  };
}

bool oanim_file_write(const Document &doc, const std::string &path, std::string *r_error, bool personal_brushes)
{
  return oanim_file_writer(doc, path, personal_brushes)(r_error);
}

/* ---------------------------------------------------------------------------------
 * Reading
 *
 * Every value has a default, so files written before a property existed still open.
 */

static float get_float(const json &j, const char *key, float fallback)
{
  auto it = j.find(key);
  /* (1e39 is a number there, infinity here.) */
  const float v = (it != j.end() && it->is_number()) ? it->get<float>() : fallback;
  return std::isfinite(v) ? v : fallback;
}

/* A setup value with keys of its own, held to its range; not where an action has keys on it. What is shown there is
 * the setup with the action's change on top, so an edit made under it can leave the setup itself out of range:
 * opened as anything else, it would show differently on every frame. (A damaged file's 1e30 is held to a good many
 * times the range, further than edits take it.) */
static float get_setup_float(const json &j, const char *key, float fallback, float least, float most)
{
  const float v = get_float(j, key, fallback);
  const auto actions = j.find(std::string(key) + "_keys_actions");
  if (actions == j.end() || !actions->is_object() || actions->empty()) {
    return std::clamp(v, least, most);
  }
  const float past = 16.0f * std::min(most - least, 1e6f);
  return std::clamp(v, least - past, std::max(most, most + past));
}

/* What `key` holds, or `fallback` when it isn't there or is of another kind (a damaged file). */
template<typename T> static T get_or(const json &j, const char *key, const T &fallback)
{
  auto it = j.find(key);
  if (it == j.end()) {
    return fallback;
  }
  try {
    return it->template get<T>();
  }
  catch (const json::exception &) {
    return fallback;
  }
}

static int get_int(const json &j, const char *key, int fallback)
{
  auto it = j.find(key);
  return (it != j.end() && it->is_number_integer()) ? it->get<int>() : fallback;
}

static uint64_t get_id(const json &j, const char *key)
{
  auto it = j.find(key);
  return (it != j.end() && it->is_number_unsigned()) ? it->get<uint64_t>() : 0;
}

static bool get_bool(const json &j, const char *key, bool fallback)
{
  auto it = j.find(key);
  return (it != j.end() && it->is_boolean()) ? it->get<bool>() : fallback;
}

static std::string get_string(const json &j, const char *key, const std::string &fallback = "")
{
  auto it = j.find(key);
  return (it != j.end() && it->is_string()) ? it->get<std::string>() : fallback;
}

static float2 get_float2(const json &j, const char *key, float2 fallback)
{
  auto it = j.find(key);
  if (it == j.end() || !it->is_array() || it->size() != 2 || !(*it)[0].is_number() || !(*it)[1].is_number()) {
    return fallback;
  }
  const float2 v((*it)[0].get<float>(), (*it)[1].get<float>());
  return std::isfinite(v.x) && std::isfinite(v.y) ? v : fallback;
}

static Color get_color(const json &j, const char *key, Color fallback)
{
  auto it = j.find(key);
  if (it == j.end() || !it->is_array() || it->size() != 4) {
    return fallback;
  }
  for (const json &v : *it) {
    if (!v.is_number() || !std::isfinite(v.get<float>())) {
      return fallback;
    }
  }
  return {(*it)[0].get<float>(), (*it)[1].get<float>(), (*it)[2].get<float>(), (*it)[3].get<float>()};
}

template<typename E> static E get_enum(const json &j, const char *key, E fallback)
{
  const int index = Layer::rna().find(key)->enum_index(get_string(j, key));
  return index >= 0 ? E(index) : fallback;
}

static const json &get_array(const json &j, const char *key)
{
  static const json empty = json::array();
  auto it = j.find(key);
  return (it != j.end() && it->is_array()) ? *it : empty;
}

/* One setting's dynamics, {"pressure": {"min", "max", "curve"}, ...}. */
static BrushDynamics brush_dynamic_from_json_value(const json &j)
{
  BrushDynamics dyn;
  if (!j.is_object()) {
    return dyn;
  }
  for (int i = 0; i < BRUSH_INPUT_COUNT; i++) {
    const auto in = j.find(BRUSH_INPUT_KEYS[i]);
    if (in == j.end() || !in->is_object()) {
      continue;
    }
    BrushInputDynamics &d = dyn.inputs[size_t(i)];
    d.on = true;
    d.min = get_float(*in, "min", 0.0f);
    d.max = get_float(*in, "max", 1.0f);
    if (const auto c = in->find("curve"); c != in->end()) {
      d.curve = timing_curve_from_json(*c);
    }
  }
  return dyn;
}

/* `pickup`: Color Pickup's where it isn't said (saved, or written by a script, before it was one of them). */
static BrushDynamicsSet brush_dynamics_from_json_value(const json &j, const BrushDynamics &pickup)
{
  BrushDynamicsSet set;
  set[BrushDynamic::Pickup] = pickup;
  if (!j.is_object()) {
    return set;
  }
  for (int w = 0; w < BRUSH_DYNAMIC_COUNT; w++) {
    if (const auto it = j.find(BRUSH_DYNAMIC_KEYS[w]); it != j.end()) {
      set.of[size_t(w)] = brush_dynamic_from_json_value(*it);
    }
  }
  return set;
}

std::string brush_dynamics_to_json(const BrushDynamicsSet &set)
{
  return brush_value(set).dump(-1, ' ', false, json::error_handler_t::replace);
}

bool brush_dynamics_from_json(const std::string &text, BrushDynamicsSet *r_set)
{
  const json j = json::parse(text, nullptr, false);
  if (j.is_discarded() || !j.is_object()) {
    return false;
  }
  *r_set = brush_dynamics_from_json_value(j, (*r_set)[BrushDynamic::Pickup]);
  return true;
}

/* The file being read: its format version. */
static int g_loading_version = OANIM_FILE_VERSION;
/* The layers a file from before format 10 has with Deform: Curve. */
static std::vector<uint64_t> g_loading_curves;

/* A brush saved with Spray (before Scattering took its place, 2026-11-26), read into Scattering's Spray mode as it
 * was: the particles a share of the brush's size (its Follow Size is Percent) or their
 * own (Pixels, the share of the size it was saved at), Density the Particle Density, the particles' and the density's
 * dynamics their own; the circle is the brush's size as before. Nothing measured from the line's width changes, so the
 * size given back is 1. */
static float brush_from_spray(const json &j, BrushSettings &b)
{
  const bool follows = get_bool(j, "spraySizeFollows", true);
  /* A share of the brush's size went up to 4; a size of its own is any share of a small brush's. */
  const float particle = std::clamp(std::isfinite(get_float(j, "spraySize", 0.1f)) ? get_float(j, "spraySize", 0.1f) :
                                                                                       0.1f,
                                    0.001f, follows ? 4.0f : 1000.0f);
  BrushDynamics particle_dyn, density_dyn;
  if (const auto d = j.find("dynamics"); d != j.end() && d->is_object()) {
    if (const auto it = d->find("spraySize"); it != d->end()) {
      particle_dyn = brush_dynamic_from_json_value(*it);
    }
    if (const auto it = d->find("sprayDensity"); it != d->end()) {
      density_dyn = brush_dynamic_from_json_value(*it);
    }
  }
  b.scatter_mode = int(BrushScatterMode::Spray);
  b.particle_unit = int(follows ? BrushParticleUnit::Percent : BrushParticleUnit::Pixels);
  b.particle_size = follows ? particle * std::max(b.given_size, 0.01f) : particle * std::max(b.draw_size, 0.0001f);
  b.dynamics[BrushDynamic::ParticleSize] = particle_dyn;
  /* Its particles face the spray's middle where the brush says so (`particleDirection`, an importer's own word); else
   * they faced the line where its stamps did, or the tip's Angle. */
  if (j.contains("particleDirection") && b.particle_direction == int(BrushParticleDirection::TowardCenter)) {
    b.particle_angle = b.tip_angle;
  }
  else if (brush_aligned(b)) {
    b.particle_direction = int(BrushParticleDirection::Line);
    b.particle_angle = b.tip_angle;
  }
  else {
    b.particle_direction = int(BrushParticleDirection::WholeSpray);
  }
  b.dynamics[BrushDynamic::Count] = density_dyn;
  const float density = get_float(j, "sprayDensity", 10.0f);
  b.count = std::clamp(int(std::lround(std::isfinite(density) ? density : 10.0f)), 1, BRUSH_COUNT_MOST);
  b.count_jitter = 0.0f;
  b.scatter_both = true;
  b.scattering = true;
  return 1.0f;
}

/* One brush layer's settings as saved (brush_from_json takes the whole brush's). */
static BrushSettings brush_layer_from_json(const json &j, float *r_size = nullptr)
{
  BrushSettings b;
  b.name = get_string(j, "name");
  b.align = get_bool(j, "align", b.align);
  b.jitter = get_float(j, "jitter", b.jitter);
  b.spacing = std::max(0.001f, get_float(j, "spacing", b.spacing));
  b.angle_drift = get_float(j, "angleDrift", b.angle_drift);
  b.random_order = get_bool(j, "randomOrder", b.random_order);
  b.merged_alpha = get_bool(j, "mergedAlpha", b.merged_alpha);
  b.size_variation_amp = std::max(0.0f, get_float(j, "sizeVariationAmp", b.size_variation_amp));
  b.size_variation_scale = std::max(0.001f, get_float(j, "sizeVariationScale", b.size_variation_scale));
  b.hue_drift = get_float(j, "hueDrift", b.hue_drift);
  b.sat_drift = get_float(j, "satDrift", b.sat_drift);
  b.val_drift = get_float(j, "valDrift", b.val_drift);
  b.preset = get_string(j, "preset");
  b.tip_angle = get_float(j, "tipAngle", b.tip_angle);
  b.roundness = std::clamp(get_float(j, "roundness", b.roundness), 0.01f, BRUSH_ROUNDNESS_MOST);
  b.flip_x = get_bool(j, "flipX", b.flip_x);
  b.flip_y = get_bool(j, "flipY", b.flip_y);
  b.shape_dynamics = get_bool(j, "shapeDynamics", b.shape_dynamics);
  b.scattering = get_bool(j, "scattering", b.scattering);
  b.color_dynamics = get_bool(j, "colorDynamics", b.color_dynamics);
  b.size_jitter = std::clamp(get_float(j, "sizeJitter", b.size_jitter), 0.0f, 1.0f);
  b.size_min = std::clamp(get_float(j, "sizeMin", b.size_min), 0.0f, 1.0f);
  b.size_fade_in = std::max(0, get_int(j, "sizeFadeIn", b.size_fade_in));
  b.size_fade_out = std::max(0, get_int(j, "sizeFadeOut", b.size_fade_out));
  b.roundness_jitter = std::clamp(get_float(j, "roundnessJitter", b.roundness_jitter), 0.0f, 1.0f);
  b.scatter = std::max(0.0f, get_float(j, "scatter", b.scatter));
  b.scatter_both = get_bool(j, "scatterBoth", b.scatter_both);
  b.count = std::clamp(get_int(j, "count", b.count), 1, BRUSH_COUNT_MOST);
  b.count_jitter = std::clamp(get_float(j, "countJitter", b.count_jitter), 0.0f, 1.0f);
  /* Opacity Jitter was the Transfer section's, off with it. */
  b.opacity_jitter = get_bool(j, "transfer", true) ?
                         std::clamp(get_float(j, "opacityJitter", b.opacity_jitter), 0.0f, 1.0f) :
                         0.0f;
  b.opacity_fade_in = std::max(0, get_int(j, "opacityFadeIn", b.opacity_fade_in));
  b.opacity_fade_out = std::max(0, get_int(j, "opacityFadeOut", b.opacity_fade_out));
  const auto read = [&](const char *key, auto &value) {
    using T = std::decay_t<decltype(value)>;
    if constexpr (std::is_same_v<T, bool>) {
      value = get_bool(j, key, value);
    }
    else if constexpr (std::is_same_v<T, int>) {
      value = get_int(j, key, value);
    }
    else if constexpr (std::is_same_v<T, float>) {
      value = get_float(j, key, value);
    }
    else if constexpr (std::is_same_v<T, TimingCurve>) {
      value = timing_curve_from_json(get_array(j, key));
    }
    else if constexpr (std::is_same_v<T, BrushDynamicsSet>) {
      if (const auto it = j.find(key); it != j.end()) {
        value = brush_dynamics_from_json_value(*it, value[BrushDynamic::Pickup]);
      }
    }
    else if constexpr (std::is_same_v<T, BrushDual>) {
      value.tip.clear();
      if (const auto it = j.find(key); it != j.end() && it->is_object()) {
        value.tip.push_back(brush_layer_from_json(*it));
      }
      else if (it != j.end() && it->is_array()) {
        for (const json &layer : *it) {
          if (layer.is_object()) {
            value.tip.push_back(brush_layer_from_json(layer));
          }
        }
      }
    }
    else {
      value = get_string(j, key, value);
    }
  };
  /* Smudge With Pressure, before Color Pickup had dynamics: their Pressure input (dynamics that say it win). */
  if (j.contains("rasterPressure")) {
    brush_pickup_pressure_set(b.dynamics, get_float(j, "rasterPressure", BRUSH_PICKUP_PRESSURE));
  }
#define OANIM_BRUSH_READ(type, field, key) read(key, b.field);
  OANIM_BRUSH_SETTINGS_DRAWING(OANIM_BRUSH_READ)
#undef OANIM_BRUSH_READ
  /* Saved before Stabilization was one amount: the stabilizer it had (Smart by default), with about its lag. */
  if (!j.contains("drawStabilizationAmount") &&
      (j.contains("drawStabilizer") || j.contains("drawSmoothing") || j.contains("drawStringLength") ||
       j.contains("drawStreamLine") || j.contains("drawStabilization") || j.contains("drawMotionFiltering")))
  {
    b.draw_stabilization = ink_stabilization_from_old(
        get_int(j, "drawStabilizer", 1), get_float(j, "drawSmoothing", 0.5f), get_float(j, "drawStringLength", 20.0f),
        get_float(j, "drawStreamLine", 0.3f), get_float(j, "drawStabilization", 0.0f),
        get_float(j, "drawMotionFiltering", 0.0f));
  }
  /* Tapers saved before they went by dabs (in line widths), as long: the pen's, or the touch one where the pen had
   * none. */
  if (!j.contains("drawStartTaper") && !j.contains("drawEndTaper")) {
    const bool pen = j.contains("drawTaperStart") || j.contains("drawTaperEnd");
    const float start = get_float(j, pen ? "drawTaperStart" : "drawTouchStart", 0.0f);
    const bool link = get_bool(j, pen ? "drawTaperLink" : "drawTouchLink", false);
    const float end = link ? start : get_float(j, pen ? "drawTaperEnd" : "drawTouchEnd", 0.0f);
    b.draw_start_taper = ink_taper_from_old(std::isfinite(start) ? start : 0.0f);
    b.draw_end_taper = ink_taper_from_old(std::isfinite(end) ? end : 0.0f);
  }
  /* Saved before the opacity had tapers of its own: Thins said what the one taper thinned. A brush saved with an engine
   * came after them (they are left out at 0, so their absence says nothing): its tapers stay as they are. */
  if (!j.contains("drawStartOpacityTaper") && !j.contains("drawEndOpacityTaper") && !j.contains("engine")) {
    ink_tapers_from_thins(get_int(j, "drawTaperThins", -1), b.draw_pressure, b.draw_opacity_pressure,
                          b.draw_start_taper, b.draw_end_taper, b.draw_start_opacity_taper, b.draw_end_opacity_taper);
  }
  /* Saved with a Hardness amount, before it was a falloff. */
  if (!j.contains("falloff") && j.contains("hardness")) {
    brush_falloff_from_hardness(b, get_float(j, "hardness", 1.0f));
  }
  /* Saved for the Fitted engine (no engine said: saved before there were two), it becomes Traced; a Traced brush saved
   * before its tapers took their shapes drew them as a quarter sine, whatever its shapes said; one saved before
   * Length, Percentage and Fade took them drew those as before: a quarter sine, and Fade a straight fade (its End
   * Shape). */
  const int saved_engine = get_int(j, "engine", BRUSH_SAVED_FITTED);
  /* Saved before Minimum Width: At Least 1 Pixel on, as the width it kept. */
  if (!j.contains("minWidthPx") && get_bool(j, "atLeastOnePixel", false)) {
    b.min_width = BRUSH_MIN_WIDTH_ONE_PIXEL;
  }
  /* Saved before Anti-aliasing was in pixels: the level it had (2 when not saved), as pixels. */
  if (saved_engine < BRUSH_ENGINE_EDGE_PX && !j.contains("antiAliasPx")) {
    b.anti_alias = brush_edge_from_level(get_int(j, "antiAlias", 2));
  }
  /* Saved when 1 pixel was the default: that, where it didn't say. */
  else if (saved_engine == BRUSH_ENGINE_EDGE_PX && !j.contains("antiAliasPx")) {
    b.anti_alias = BRUSH_EDGE_DEFAULT_4;
  }
  if (saved_engine == BRUSH_SAVED_FITTED) {
    brush_from_fitted(b);
  }
  else if (saved_engine == BRUSH_SAVED_TRACED_UNSHAPED || saved_engine == BRUSH_SAVED_TRACED_SIZES_SHAPED) {
    const BrushTaperKind kind = BrushTaperKind(std::clamp(b.taper_kind, 0, int(BrushTaperKind::Fade)));
    if (saved_engine == BRUSH_SAVED_TRACED_UNSHAPED || kind != BrushTaperKind::Widths) {
      b.draw_start_taper_shape = b.draw_end_taper_shape = int(BrushFalloff::Sine);
    }
    if (kind == BrushTaperKind::Fade) {
      b.draw_end_taper_shape = int(BrushFalloff::Linear);
    }
  }
  /* A dual tip, before Brush Layers (one object, without Affects): its mode and Combine Colour were the brush's own. */
  if (!b.dual.tip.empty()) {
    const auto it = j.find("dual");
    if (it->is_object() && !it->contains("layerAffects")) {
      BrushSettings &tip = b.dual.tip[0];
      tip.dual_mode = get_int(j, "dualMode", int(BrushDualMode::Multiply));
      tip.layer_affects = int(get_bool(j, "dualColors", false) ? BrushLayerAffects::Both : BrushLayerAffects::Shape);
    }
  }
  /* Tint with Line Colour, before Tip Colour: on, the line's colour in the tip's shape. */
  if (!j.contains("tipColor") && get_bool(j, "tint", false)) {
    b.tip_color = int(BrushTipColor::Replace);
  }
  /* Saved with a way for open lines and one for closed shapes, before Middle: the closed shapes' (unless only open lines
   * were laid again along the stroke). Saved with Ends (animEndKind, animEndLength), they are left out: the whole line
   * goes by its Middle. */
  if (!j.contains("animMiddle") && (j.contains("animOpen") || j.contains("animClosed"))) {
    const int along = int(BrushAnimStamps::Along);
    const int open = std::clamp(get_int(j, "animOpen", along), 0, along);
    const int closed = std::clamp(get_int(j, "animClosed", int(BrushAnimStamps::FadeIn)), 0, along);
    const bool from_closed = closed != along || open == along;
    b.anim_middle = from_closed ? closed : open;
    b.anim_follow = get_float(j, from_closed ? "animClosedFollow" : "animOpenFollow", 1.0f);
  }
  /* Saved before colour mixing had its switch (Wet Paint, the water edge's too): on where it painted wet. Engine 4 (BRUSH_ENGINE_EDGE_PX) came after the
   * switch, and until it was always written it was left out when off, so a brush saved with engine 4 or later without
   * it has it off: taking it for an old brush switched it back on wherever Smudge, Blend or the water edge was set. */
  if (!j.contains("wetPaint") && get_int(j, "engine", BRUSH_SAVED_FITTED) < BRUSH_ENGINE_EDGE_PX) {
    b.wet_paint = b.raster_mode != 0 || b.water_edge;
  }
  /* Saved while Wet Paint was a switch over both: off, neither shows; on, each that was set. */
  if (saved_engine < BRUSH_ENGINE_EDGE_APART) {
    b.water_edge = b.water_edge && b.wet_paint;
    b.wet_paint = b.wet_paint && b.raster_mode != 0;
  }
  const float size = get_bool(j, "spray", false) ? brush_from_spray(j, b) : 1.0f;
  if (r_size) {
    *r_size = size;
  }
  brush_settings_clamp(b);
  return b;
}

/* A brush as saved, an older one's Sub Colour taken over as Layer Color toward `sub` (brush_sub_to_layer_colors). */
static BrushSettings brush_from_json(const json &j, float *r_size = nullptr, const Color &sub = Color{1.0f, 1.0f, 1.0f, 1.0f})
{
  BrushSettings b = brush_layer_from_json(j, r_size);
  brush_sub_to_layer_colors(b, sub);
  return b;
}

std::string brush_settings_to_json(const BrushSettings &settings)
{
  return brush_to_json(settings).dump(-1, ' ', false, json::error_handler_t::replace);
}

bool brush_settings_from_json(const std::string &text, BrushSettings *r_settings)
{
  const json j = json::parse(text, nullptr, false);
  if (!j.is_object()) {
    return false;
  }
  /* As saved, nothing taken over: a script's or a preset's Sub Color Mix still mixes toward the tool's sub colour. */
  *r_settings = brush_layer_from_json(j);
  return true;
}

static Style style_from_json(const json &j)
{
  Style style;
  if (!j.is_object()) {
    return style;
  }
  style.fill = get_color(j, "fill", style.fill);
  style.line = get_color(j, "line", style.line);
  style.line_width = std::max(0.0f, get_float(j, "line_width", style.line_width));
  style.sub = get_color(j, "sub", style.sub);
  if (auto it = j.find("brush"); it != j.end() && it->is_object()) {
    float size = 1.0f;
    style.brush = brush_from_json(*it, &size, style.sub);
    /* A Spray line's particles are its stamps now, its width theirs. */
    style.line_width *= size;
  }
  else if (g_loading_version < 15) {
    /* Before format 15 a plain line was the Fitted engine's. */
    brush_from_fitted(style.brush);
  }
  return style;
}

/* Whether a shape's line, saved as `style_json`, was drawn by the Fitted engine (before format 15, or a brush saying
 * so). */
static bool style_was_fitted(const json &style_json)
{
  if (!style_json.is_object()) {
    return g_loading_version < 15;
  }
  const auto it = style_json.find("brush");
  if (it == style_json.end() || !it->is_object()) {
    return g_loading_version < 15;
  }
  return get_int(*it, "engine", BRUSH_SAVED_FITTED) == BRUSH_SAVED_FITTED;
}


/* Drivers: [{"target": {"layer", "path", "component"}, "type", "expression", "vars": [{"name",
 * "source"}], "remap": {...} when on}]. */
/* A file from before mask rows took their layers' shapes as drawn: says which layers mask with a layer
 * that has masks of its own (those masks used to cut the shape first; now they don't), so a changed
 * look isn't a mystery. */
static void report_mask_sources_changed(const Document &doc)
{
  std::vector<std::string> pairs;
  for (const Layer *layer : document_layers_flat(doc)) {
    for (const LayerMask &m : layer->masks) {
      for (const uint64_t id : mask_card_layers(m)) {
        const Layer *source = layer_find(const_cast<Document &>(doc), id);
        if (source && source->id != layer->id && !source->masks.empty()) {
          pairs.push_back(layer->name + " (with " + source->name + ")");
        }
      }
    }
  }
  if (pairs.empty()) {
    return;
  }
  std::string list;
  for (size_t i = 0; i < pairs.size() && i < 6; i++) {
    list += (i ? ", " : "") + pairs[i];
  }
  if (pairs.size() > 6) {
    list += " and " + std::to_string(pairs.size() - 6) + " more";
  }
  report(ReportType::Warning, "Masks now use their layers' shapes before those layers' own masks, so these may look "
                              "different: " + list + ". Add the rows to the masked layer to get the old look");
}

/* A polyline as [x, y, x, y, ...]. */
static json points_to_json(const std::vector<float2> &points)
{
  json flat = json::array();
  for (const float2 &p : points) {
    flat.push_back(num(p.x));
    flat.push_back(num(p.y));
  }
  return flat;
}

static std::vector<float2> points_from_json(const json &j, const char *key)
{
  std::vector<float2> points;
  const json flat = get_or(j, key, json::array());
  if (!flat.is_array()) {
    return points;
  }
  for (size_t i = 0; i + 1 < flat.size(); i += 2) {
    if (flat[i].is_number() && flat[i + 1].is_number()) {
      points.push_back({flat[i].get<float>(), flat[i + 1].get<float>()});
    }
  }
  return points;
}

static json annotations_to_json(const Document &doc)
{
  json list = json::array();
  for (const AnnotationStroke &s : doc.annotations) {
    list.push_back({{"points", points_to_json(s.points)},
                    {"start", annotation_end_identifier(s.start)},
                    {"end", annotation_end_identifier(s.end)},
                    {"color", color_to_json(s.color)},
                    {"thickness", num(s.thickness)}});
  }
  return list;
}

static json guides_to_json(const Document &doc)
{
  json list = json::array();
  for (const DrawingGuide &g : doc.guides) {
    list.push_back({{"type", guide_type_identifier(g.type)},
                    {"points", points_to_json(g.points)},
                    {"lines", g.lines},
                    {"hidden", g.hidden},
                    {"locked", g.locked}});
  }
  return list;
}

static json drivers_to_json(const Document &doc)
{
  const auto ref_json = [](const DriverRef &r) {
    return json{{"layer", r.layer}, {"path", r.path}, {"component", r.component}};
  };
  json list = json::array();
  for (const Driver &d : doc.drivers) {
    static const char *const TYPES[] = {"EXPRESSION", "AVERAGE", "SUM", "MIN", "MAX"};
    json vars = json::array();
    for (const DriverVar &v : d.vars) {
      vars.push_back({{"name", v.name}, {"source", ref_json(v.source)}});
    }
    json dj = {{"target", ref_json(d.target)}, {"type", TYPES[int(d.type)]}, {"expression", d.expression}, {"vars", vars}};
    if (d.remap) {
      dj["remap"] = {{"from_min", num(d.from_min)}, {"from_max", num(d.from_max)}, {"to_min", num(d.to_min)},
                     {"to_max", num(d.to_max)}, {"clamp", d.clamp}};
    }
    if (d.rest_captured && !d.two_way) {
      dj["rest"] = num(d.target_rest);
    }
    if (d.two_way) {
      dj["two_way"] = {{"factor", num(d.factor)}, {"flip", d.flip}, {"source_rest", num(d.source_rest)},
                       {"target_rest", num(d.target_rest)}};
    }
    list.push_back(std::move(dj));
  }
  return list;
}

static json brush_presets_to_json(const Document &doc)
{
  json list = json::array();
  for (const BrushPreset &p : doc.brush_presets) {
    json pj = {{"name", p.name}, {"group", p.group}, {"brush", brush_to_json(p.settings)}, {"shape_files", p.shape_files}};
    if (!p.author.empty()) {
      pj["author"] = p.author;
    }
    if (!p.licence.empty()) {
      pj["licence"] = p.licence;
    }
    list.push_back(std::move(pj));
  }
  return list;
}

int brush_engine_newest()
{
  return BRUSH_ENGINE_EDGE_APART;
}

static BrushPreset brush_preset_from_json(const json &pj)
{
  BrushPreset p;
  p.name = get_string(pj, "name", "Preset");
  p.group = get_string(pj, "group", "");
  p.author = get_string(pj, "author", "");
  p.licence = get_string(pj, "licence", "");
  if (auto it = pj.find("brush"); it != pj.end() && it->is_object()) {
    p.settings = brush_from_json(*it);
  }
  for (const json &f : get_array(pj, "shape_files")) {
    if (f.is_string()) {
      p.shape_files.push_back(f.get<std::string>());
    }
  }
  return p;
}

std::vector<BrushPreset> brush_presets_from_json(const std::string &text)
{
  std::vector<BrushPreset> presets;
  const json j = json::parse(text, nullptr, false);
  if (j.is_array()) {
    for (const json &pj : j) {
      if (pj.is_object()) {
        presets.push_back(brush_preset_from_json(pj));
      }
      else {
        /* Its place kept: the pictures are found by it. */
        presets.emplace_back();
      }
    }
  }
  return presets;
}

static json materials_to_json(const Document &doc)
{
  json list = json::array();
  for (const Material &m : doc.materials) {
    list.push_back({{"id", m.id}, {"name", m.name}, {"style", style_to_json(m.style)}});
  }
  return list;
}

static bool value_from_json(const json &j, float *r)
{
  if (!j.is_number()) {
    return false;
  }
  *r = j.get<float>();
  /* (1e39 is a number in a file and infinity here.) */
  return std::isfinite(*r);
}

static bool value_from_json(const json &j, float2 *r)
{
  /* One number for both (bone scale before X and Y). */
  if (j.is_number()) {
    *r = {j.get<float>(), j.get<float>()};
    return std::isfinite(r->x);
  }
  if (!j.is_array() || j.size() != 2 || !j[0].is_number() || !j[1].is_number()) {
    return false;
  }
  *r = {j[0].get<float>(), j[1].get<float>()};
  return std::isfinite(r->x) && std::isfinite(r->y);
}

/* Before format 9 a 2 Axis Controller's knob was keyed in frames of its actions; now as far as any bone's Transform:
 * every knob's keys (every action's too) and place, and the poses kept in the file, times its Frame Size. */
static void controllers_keys_to_distance(Document &doc)
{
  for (const Layer *flat : document_layers_flat(doc)) {
    if (!flat->is_bone_layer()) {
      continue;
    }
    Layer &owner = *layer_find(doc, flat->id);
    for (Bone &b : owner.bones) {
      if (bone_is_controller(b)) {
        const float size = b.controller_frame_size;
        b.controller_frame_size = 1.0f;
        controller_frame_size_set(b, size);
      }
    }
  }
  for (PoseAsset &p : doc.poses) {
    json pose = json::parse(p.pose, nullptr, false);
    if (!pose.is_object() || !pose.contains("layers") || !pose["layers"].is_array()) {
      continue;
    }
    for (json &lj : pose["layers"]) {
      if (!lj.is_object() || !lj.contains("bones") || !lj["bones"].is_array()) {
        continue;
      }
      const Layer *rig = layer_find(doc, get_or(lj, "id", uint64_t(0)));
      for (const Layer *l : document_layers_flat(doc)) {
        if ((!rig || !rig->is_bone_layer()) && l->is_bone_layer() && l->name == get_or(lj, "name", std::string())) {
          rig = l;
        }
      }
      if (!rig || !rig->is_bone_layer()) {
        continue;
      }
      for (json &bj : lj["bones"]) {
        const std::string name = bj.is_object() ? get_or(bj, "name", std::string()) : std::string();
        const auto b = std::find_if(rig->bones.begin(), rig->bones.end(), [&](const Bone &o) { return o.name == name; });
        if (b == rig->bones.end() || !bone_is_controller(*b)) {
          continue;
        }
        for (const char *key : {"transform", "transform_add"}) {
          if (bj.contains(key) && bj[key].is_array() && bj[key].size() == 2) {
            for (json &v : bj[key]) {
              v = v.get<float>() * b->controller_frame_size;
            }
          }
        }
        bj["frame_size"] = controller_unit(*b);
      }
    }
    p.pose = pose.dump(-1, ' ', false, json::error_handler_t::replace);
  }
  /* Drivers: one reading a knob's place read its frames, and one setting it set frames. Each read is divided back
   * into frames and what sets one multiplied out to its distance, so they drive as they did. */
  const auto knob_size = [&](const DriverRef &r) -> float {
    constexpr const char *HEAD = "bones[\"";
    if (r.path.rfind(HEAD, 0) != 0) {
      return 0.0f;
    }
    const size_t end = bone_path_name_end(r.path);
    const Layer *layer = layer_find(doc, r.layer);
    if (end == std::string::npos || r.path.substr(end + 2) != ".position" || !layer) {
      return 0.0f;
    }
    const Bone *b = bone_find_by_name(*layer, r.path.substr(7, end - 7));
    return b && bone_is_controller(*b) ? controller_unit(*b) : 0.0f;
  };
  const auto number = [](float v) {
    char text[32];
    std::snprintf(text, sizeof(text), "%.9g", double(v));
    return std::string(text);
  };
  /* `name` in `expression`, as a whole word, written `with`. */
  const auto replaced = [](const std::string &expression, const std::string &name, const std::string &with) {
    const auto word = [](char c) { return std::isalnum(static_cast<unsigned char>(c)) || c == '_'; };
    std::string out;
    for (size_t i = 0; i < expression.size();) {
      if (expression.compare(i, name.size(), name) == 0 && (i == 0 || !word(expression[i - 1])) &&
          (i + name.size() >= expression.size() || !word(expression[i + name.size()])))
      {
        out += with;
        i += name.size();
      }
      else {
        out += expression[i++];
      }
    }
    return out;
  };
  for (Driver &d : doc.drivers) {
    const float target = knob_size(d.target);
    if (d.two_way) {
      /* target = target_rest + factor (source - source_rest), each side now its distance. */
      if (d.vars.size() == 1) {
        if (const float source = knob_size(d.vars[0].source); source > 0.0f) {
          d.factor /= source;
          d.source_rest *= source;
        }
      }
      if (target > 0.0f) {
        d.factor *= target;
        d.target_rest *= target;
      }
      continue;
    }
    bool reads = false;
    for (const DriverVar &v : d.vars) {
      reads = reads || knob_size(v.source) > 0.0f;
    }
    if (!reads && target <= 0.0f) {
      continue;
    }
    /* What it works out, as an expression of its variables (an average, sum, smallest or largest written out). */
    std::string expression = d.expression;
    if (d.type != DriverType::Expression) {
      std::string list;
      for (const DriverVar &v : d.vars) {
        list += (list.empty() ? "" : ", ") + v.name;
      }
      std::string sum;
      for (const DriverVar &v : d.vars) {
        sum += (sum.empty() ? "" : " + ") + v.name;
      }
      expression = d.type == DriverType::Sum       ? sum
                   : d.type == DriverType::Average ? "(" + sum + ") / " + std::to_string(std::max<size_t>(d.vars.size(), 1))
                   : d.type == DriverType::Min     ? "min(" + list + ")"
                                                   : "max(" + list + ")";
    }
    for (const DriverVar &v : d.vars) {
      if (const float source = knob_size(v.source); source > 0.0f) {
        expression = replaced(expression, v.name, "(" + v.name + " / " + number(source) + ")");
      }
    }
    if (target > 0.0f) {
      if (d.remap) {
        d.to_min *= target;
        d.to_max *= target;
      }
      else {
        expression = "(" + expression + ") * " + number(target);
      }
    }
    d.type = DriverType::Expression;
    d.expression = expression;
  }
}

/* Before format 6 a control point (Key::path_controls) was kept relative to its stretch's keys, x along the line from
 * the key before to its own, y across it (in that line's length; an offset from them where they were on top of each
 * other), and its handles' offsets the same way: now each is where it is. */
static void keys_controls_from_relative(std::vector<Key<float2>> &keys)
{
  for (size_t i = 1; i < keys.size(); i++) {
    const float2 a = keys[i - 1].value, b = keys[i].value, d = b - a;
    const auto value = [&](float2 stored) {
      return length(d) < 1e-6f ? a + stored : a + d * stored.x + float2{-d.y, d.x} * stored.y;
    };
    for (float2 &c : keys[i].path_controls) {
      c = value(c);
    }
    for (PathControlHandles &h : keys[i].path_control_handles) {
      if (h.set) {
        h.in = value(h.in) - a;
        h.out = value(h.out) - a;
      }
    }
  }
}

/* Keys an older file's Key Together (taken out since) had put in, which no key is now: fillers, holding a channel where
 * it was while another of its layers was keyed (`inside`: within motion it already had), and those edited since. */
struct OldFillers {
  std::set<int> fillers, inside, edited;
  bool any() const { return !fillers.empty() || !edited.empty(); }
};

/* They go wherever the channel plays the same without them; the rest are its own now. An action's keys (`action`) start
 * after frame 0, the setup, so only those that never played go there. */
template<typename T> static void old_fillers_drop(Channel<T> &ch, const OldFillers &old, bool action)
{
  /* Played without: within motion, or after the channel's last own key (frame 0, the setup, always played). */
  bool own_after = false;
  for (size_t i = ch.keys.size(); i-- > 0;) {
    const int frame = ch.keys[i].frame;
    const bool filler = old.fillers.count(frame) > 0;
    if (filler && frame != 0 && (!own_after || old.inside.count(frame))) {
      ch.keys.erase(ch.keys.begin() + std::ptrdiff_t(i));
    }
    own_after = own_after || !filler;
  }
  if (action) {
    return;
  }
  const auto same = [](const T &a, const T &b) {
    if constexpr (std::is_same_v<T, float2>) {
      return std::abs(a.x - b.x) <= 1e-6f && std::abs(a.y - b.y) <= 1e-6f;
    }
    else {
      return std::abs(float(a - b)) <= 1e-6f;
    }
  };
  for (size_t i = ch.keys.size(); i-- > 1;) {
    /* A Cycle plays on past the last key, where nothing is compared: kept. */
    if ((!old.fillers.count(ch.keys[i].frame) && !old.edited.count(ch.keys[i].frame)) ||
        ch.keys[i].interp == Interp::Cycle)
    {
      continue;
    }
    Channel<T> without = ch;
    without.keys.erase(without.keys.begin() + std::ptrdiff_t(i));
    bool plays_same = true;
    for (int f = ch.keys.front().frame; plays_same && f <= ch.keys.back().frame + 1; f++) {
      plays_same = same(ch.evaluate(f), without.evaluate(f));
    }
    if (plays_same) {
      ch.keys = std::move(without.keys);
    }
  }
  /* Only the setup's left: never animated but for them. */
  if (ch.keys.size() == 1 && ch.keys[0].frame == 0 && (old.fillers.count(0) || old.edited.count(0))) {
    ch.keys.clear();
  }
}

template<typename T>
static void get_key_list(const json &j, const char *name, Channel<T> &r_ch, OldFillers *r_old = nullptr)
{
  for (const json &k : get_array(j, name)) {
    if (!k.is_object()) {
      continue;
    }
    Key<T> key;
    auto value = k.find("value");
    if (value == k.end() || !value_from_json(*value, &key.value)) {
      continue;
    }
    key.frame = std::max(0, get_int(k, "frame", 0));
    if (!interp_from_identifier(get_string(k, "interp", "SMOOTH"), &key.interp)) {
      key.interp = Interp::Smooth;
    }
    if (!key_type_from_identifier(get_string(k, "type", "KEYFRAME"), &key.type) || key.frame == 0) {
      key.type = KeyType::Key;
    }
    key.hold = std::max(0, get_int(k, "hold", key.hold));
    key.interval = std::max(1, get_int(k, "interval", key.interval));
    if (!ease_from_identifier(get_string(k, "ease", "QUAD"), &key.ease)) {
      key.ease = Ease::Quad;
    }
    key.overshoot = get_float(k, "overshoot", key.overshoot);
    key.elastic_amplitude = get_float(k, "elastic_amplitude", key.elastic_amplitude);
    key.elastic_period = std::max(0.02f, get_float(k, "elastic_period", key.elastic_period));
    if (auto v = k.find("bezier"); v != k.end() && v->is_array() && v->size() == 4) {
      for (size_t i = 0; i < 4; i++) {
        if ((*v)[i].is_number()) {
          key.bezier[i] = (*v)[i].get<float>();
        }
      }
      key.bezier = bezier_clamped(key.bezier);
    }
    key.noise_amplitude = get_float(k, "noise_amplitude", key.noise_amplitude);
    key.noise_frequency = get_float(k, "noise_frequency", key.noise_frequency);
    key.cycle_back = std::max(0, get_int(k, "cycle_back", key.cycle_back));
    key.cycle_absolute = get_bool(k, "cycle_absolute", false);
    key.cycle_frame = std::max(0, get_int(k, "cycle_frame", 0));
    key.color = get_int(k, "color", 0);
    for (const json &p : get_array(k, "timing")) {
      if (p.is_array() && p.size() >= 6 && std::all_of(p.begin(), p.begin() + 6, [](const json &v) { return v.is_number(); })) {
        TimingPoint tp;
        tp.co = {p[0].get<float>(), p[1].get<float>()};
        tp.in = {p[2].get<float>(), p[3].get<float>()};
        tp.out = {p[4].get<float>(), p[5].get<float>()};
        tp.aligned = p.size() < 7 || !p[6].is_number() || p[6].get<float>() != 0.0f;
        key.timing.points.push_back(tp);
      }
    }
    if (!timing_valid(key.timing)) {
      key.timing = {};
    }
    if (const json &speeds = get_array(k, "speeds"); !speeds.empty() && key.timing.empty()) {
      /* Before format 7: a speed for each frame, kept now as the fewest curve points that time them alike. */
      std::vector<float> s;
      for (const json &v : speeds) {
        if (v.is_number()) {
          s.push_back(v.get<float>());
        }
      }
      key.timing = timing_from_speeds(s);
    }
    if constexpr (std::is_same_v<T, float2>) {
      const auto in = k.find("path_in"), out = k.find("path_out");
      if (path_handles_from_identifier(get_string(k, "path_handles", "AUTO"), &key.path_handles) &&
          key.path_handles != PathHandles::Auto &&
          !(in != k.end() && out != k.end() && value_from_json(*in, &key.path_in) &&
            value_from_json(*out, &key.path_out)))
      {
        key.path_handles = PathHandles::Auto;
      }
      if (const auto u = k.find("use_handles"); u != k.end() && u->is_boolean()) {
        key.use_handles = u->get<bool>();
      }
      for (const json &c : get_array(k, "path_controls")) {
        float2 v;
        if (value_from_json(c, &v)) {
          key.path_controls.push_back(v);
        }
      }
      for (const json &hj : get_array(k, "path_control_handles")) {
        if (key.path_control_handles.size() >= key.path_controls.size()) {
          break;
        }
        PathControlHandles h;
        h.aligned = get_bool(hj, "aligned", true);
        const auto hin = hj.find("in"), hout = hj.find("out");
        h.set = get_bool(hj, "set", false) && hin != hj.end() && hout != hj.end() && value_from_json(*hin, &h.in) &&
                value_from_json(*hout, &h.out);
        if (!h.set) {
          h.in = h.out = float2{0.0f, 0.0f};
        }
        key.path_control_handles.push_back(h);
      }
      if (const auto off = k.find("path_offset"); off != k.end()) {
        value_from_json(*off, &key.path_offset);
      }
    }
    if (const auto rest = k.find("rest"); key.frame == 0 && get_bool(k, "posed", false) && rest != k.end()) {
      key.posed = value_from_json(*rest, &key.rest);
    }
    key.selected = get_bool(k, "selected", false);
    if (!r_ch.key_at(key.frame)) {
      if (r_old && get_bool(k, "filler", false)) {
        r_old->fillers.insert(key.frame);
        if (get_bool(k, "filler_inside", false)) {
          r_old->inside.insert(key.frame);
        }
      }
      else if (r_old && get_bool(k, "filler_edited", false)) {
        r_old->edited.insert(key.frame);
      }
      r_ch.keys.push_back(key);
    }
  }
  std::sort(r_ch.keys.begin(), r_ch.keys.end(), [](const Key<T> &a, const Key<T> &b) { return a.frame < b.frame; });
  /* Before format 4 a key's curve was for the stretch after it: now it's the one arriving at it. */
  if (g_loading_version < 4) {
    keys_curves_to_arriving(r_ch.keys);
  }
  if constexpr (std::is_same_v<T, float2>) {
    if (g_loading_version < 6) {
      keys_controls_from_relative(r_ch.keys);
    }
    /* Before format 17 Use Handles was a key's, both ways, and a stretch ran straight with it off at either end: now
     * it is the stretch's, on where both its keys had it. Backwards, so each key's own is read before it is changed. */
    if (g_loading_version < 17) {
      for (size_t i = r_ch.keys.size(); i-- > 1;) {
        r_ch.keys[i].use_handles = r_ch.keys[i].use_handles && r_ch.keys[i - 1].use_handles;
      }
    }
  }
}

template<typename T> static void get_keys(const json &j, const char *name, Channel<T> &r_ch)
{
  OldFillers old;
  get_key_list(j, name, r_ch, &old);
  if (auto it = j.find(std::string(name) + "_pinned"); it != j.end() && it->is_boolean()) {
    r_ch.pinned = it->get<bool>();
  }
  if (auto it = j.find(std::string(name) + "_on_path"); it != j.end() && it->is_boolean()) {
    r_ch.on_path = it->get<bool>();
  }
  if (auto it = j.find(std::string(name) + "_follow_action"); it != j.end() && it->is_boolean()) {
    r_ch.follow_action = it->get<bool>();
  }
  if (auto s = j.find(std::string(name) + "_action_setup"); s != j.end() && s->is_object()) {
    for (const auto &[action, list] : s->items()) {
      Channel<T> other;
      const json wrapper = {{"keys", list}};
      get_key_list(wrapper, "keys", other);
      if (other.keys.size() == 1) {
        r_ch.action_setup[action] = std::move(other.keys.front());
      }
    }
  }
  if (old.any()) {
    old_fillers_drop(r_ch, old, false);
  }
  auto it = j.find(std::string(name) + "_actions");
  if (it == j.end() || !it->is_object()) {
    return;
  }
  for (const auto &[action, list] : it->items()) {
    Channel<T> other;
    const json wrapper = {{"keys", list}};
    OldFillers other_old;
    get_key_list(wrapper, "keys", other, &other_old);
    if (other_old.any()) {
      old_fillers_drop(other, other_old, true);
    }
    if (!other.keys.empty()) {
      r_ch.actions[action] = std::move(other.keys);
    }
  }
}

/* The viewports' overlays, by name (older files have none: the defaults). */
static constexpr std::pair<const char *, bool ViewportOverlays::*> OVERLAY_SWITCHES[] = {
    {"show", &ViewportOverlays::show},
    {"grid", &ViewportOverlays::grid},
    {"cursor", &ViewportOverlays::cursor},
    {"camera_frame", &ViewportOverlays::camera_frame},
    {"passepartout", &ViewportOverlays::passepartout},
    {"passepartout_kept", &ViewportOverlays::passepartout_kept},
    {"navigation_bar", &ViewportOverlays::navigation_bar},
    {"wireframe", &ViewportOverlays::wireframe},
    {"points", &ViewportOverlays::points},
    {"mask_outlines", &ViewportOverlays::mask_outlines},
    {"relationship_lines", &ViewportOverlays::relationship_lines},
    {"physics_ghosts", &ViewportOverlays::physics_ghosts},
    {"live_physics", &ViewportOverlays::live_physics},
    {"bone_shapes", &ViewportOverlays::bone_shapes},
    {"guides", &ViewportOverlays::guides},
    {"annotations", &ViewportOverlays::annotations},
    {"raster_selection", &ViewportOverlays::raster_selection},
    {"raster_mask", &ViewportOverlays::raster_mask},
};
static constexpr const char *HANDLE_DISPLAYS[] = {"NONE", "SELECTED", "SHAPE", "ALL"};
static constexpr const char *ARMATURE_DISPLAYS[] = {"OFF", "SELECTED", "ON"};

static json overlays_to_json(const ViewportOverlays &ov)
{
  json j = json::object();
  for (const auto &[name, field] : OVERLAY_SWITCHES) {
    j[name] = ov.*field;
  }
  j["handles"] = HANDLE_DISPLAYS[int(ov.handles)];
  j["armature"] = ARMATURE_DISPLAYS[int(ov.armature)];
  j["point_size"] = ov.point_size;
  j["handle_size"] = ov.handle_size;
  j["raster_mask_color"] = ov.raster_mask_color;
  j["raster_mask_opacity"] = ov.raster_mask_opacity;
  return j;
}

static void overlays_from_json(const json &j, ViewportOverlays &r_ov)
{
  if (!j.is_object()) {
    return;
  }
  for (const auto &[name, field] : OVERLAY_SWITCHES) {
    r_ov.*field = get_bool(j, name, r_ov.*field);
  }
  r_ov.point_size = std::clamp(get_float(j, "point_size", r_ov.point_size), OVERLAY_SIZE_MIN, OVERLAY_SIZE_MAX);
  r_ov.handle_size = std::clamp(get_float(j, "handle_size", r_ov.handle_size), OVERLAY_SIZE_MIN, OVERLAY_SIZE_MAX);
  r_ov.raster_mask_opacity = std::clamp(get_float(j, "raster_mask_opacity", r_ov.raster_mask_opacity),
                                        RASTER_MASK_OPACITY_MIN, RASTER_MASK_OPACITY_MAX);
  if (const auto it = j.find("raster_mask_color"); it != j.end() && it->is_array() && it->size() == 3) {
    for (size_t i = 0; i < 3; i++) {
      if ((*it)[i].is_number()) {
        r_ov.raster_mask_color[i] = std::clamp((*it)[i].get<float>(), 0.0f, 1.0f);
      }
    }
  }
  const std::string handles = get_string(j, "handles", HANDLE_DISPLAYS[int(r_ov.handles)]);
  for (int i = 0; i < 4; i++) {
    if (handles == HANDLE_DISPLAYS[i]) {
      r_ov.handles = HandleDisplay(i);
    }
  }
  const std::string armature = get_string(j, "armature", ARMATURE_DISPLAYS[int(r_ov.armature)]);
  for (int i = 0; i < 3; i++) {
    if (armature == ARMATURE_DISPLAYS[i]) {
      r_ov.armature = ArmatureDisplay(i);
    }
  }
}

static ShadingMode shading_mode(const std::string &name, ShadingMode fallback)
{
  for (int i = 0; i < 3; i++) {
    if (name == SHADING_MODES[i]) {
      return ShadingMode(i);
    }
  }
  return fallback;
}

static json screen_node_to_json(const ScreenNode &node)
{
  json j = json::object();
  if (node.children.size() == 2) {
    j["split"] = std::string(1, node.axis);
    j["ratio"] = num(node.ratio);
    j["parts"] = {screen_node_to_json(node.children[0]), screen_node_to_json(node.children[1])};
    return j;
  }
  j["areas"] = node.areas;
  if (node.central) {
    j["central"] = true;
  }
  return j;
}

static json screen_area_to_json(const ScreenArea &a)
{
  json j = {{"id", a.id}, {"type", a.type}};
  if (a.type == "VIEWPORT") {
    j["center"] = {num(a.view_center.x), num(a.view_center.y)};
    j["zoom"] = num(a.view_zoom);
    j["shading"] = SHADING_MODES[int(a.shading)];
    j["shading_last"] = SHADING_MODES[int(a.shading_last)];
    j["overlays"] = overlays_to_json(a.overlays);
    if (!a.local_view.empty()) {
      j["local_view"] = a.local_view;
    }
    if (a.camera_view) {
      j["camera_view"] = true;
      j["camera_lock"] = a.camera_lock;
    }
  }
  else if (a.type == "TIMELINE") {
    if (a.view_end > a.view_start) {
      j["frames"] = {num(a.view_start), num(a.view_end)};
    }
    j["names_width"] = num(a.names_width);
  }
  else if (a.type == "PROPERTIES") {
    j["tab"] = a.tab;
  }
  else if (a.type == "LAYERS") {
    j["draw_order_view"] = a.draw_order_view;
    if (a.only_shown_switch) {
      j["only_shown_switch"] = true;
    }
    if (a.restrict != LAYERS_COLUMNS_ALL) {
      j["restrict"] = a.restrict;
    }
    if (!a.switch_all.empty()) {
      j["switch_all"] = a.switch_all;
    }
  }
  else if (a.type == "ASSET_SHELF") {
    j["section"] = a.shelf_section;
    j["tab"] = a.shelf_tab;
    j["tile"] = num(a.shelf_tile);
    j["preview"] = a.shelf_preview;
    if (!a.shelf_names) {
      j["names"] = false;
    }
    if (!a.shelf_folded.empty()) {
      j["folded"] = a.shelf_folded;
    }
    if (!a.shelf_pins.empty()) {
      j["pins"] = a.shelf_pins;
    }
    if (!a.shelf_pose_pins.empty()) {
      j["pose_pins"] = a.shelf_pose_pins;
    }
    if (!a.shelf_pose_folded.empty()) {
      j["pose_folded"] = a.shelf_pose_folded;
    }
  }
  else if (a.type == "TEXT_EDITOR") {
    j["line_numbers"] = a.line_numbers;
  }
  return j;
}

static json screen_to_json(const Screen &screen)
{
  json list = json::array();
  for (const ScreenWorkspace &ws : screen.workspaces) {
    json w = {{"name", ws.name}, {"kind", ws.kind}};
    json areas = json::array();
    for (const ScreenArea &a : ws.areas) {
      areas.push_back(screen_area_to_json(a));
    }
    w["areas"] = std::move(areas);
    if (ws.has_layout) {
      w["layout"] = screen_node_to_json(ws.layout);
      json floating = json::array();
      for (const ScreenFloat &f : ws.floating) {
        floating.push_back({{"position", {num(f.position.x), num(f.position.y)}},
                            {"size", {num(f.size.x), num(f.size.y)}},
                            {"layout", screen_node_to_json(f.node)}});
      }
      w["floating"] = std::move(floating);
    }
    list.push_back(std::move(w));
  }
  return {{"active", screen.active}, {"viewport", screen.viewport}, {"list", std::move(list)}};
}

std::string screen_to_text(const Screen &screen)
{
  return screen_to_json(screen).dump(-1, ' ', false, json::error_handler_t::replace);
}

/* Each area in `free` once: what a part names that isn't there, or is in another, it goes without. False: nothing left
 * of it. */
static bool screen_node_from_json(const json &j, std::set<int> &free, bool &central_free, int depth, ScreenNode &r_node)
{
  if (!j.is_object() || depth > 32) {
    return false;
  }
  const auto parts = j.find("parts");
  if (parts != j.end() && parts->is_array() && parts->size() == 2) {
    ScreenNode a, b;
    const bool has_a = screen_node_from_json((*parts)[0], free, central_free, depth + 1, a);
    const bool has_b = screen_node_from_json((*parts)[1], free, central_free, depth + 1, b);
    if (!has_a || !has_b) {
      r_node = has_a ? std::move(a) : std::move(b);
      return has_a || has_b;
    }
    r_node.axis = get_string(j, "split") == "Y" ? 'Y' : 'X';
    r_node.ratio = std::clamp(get_float(j, "ratio", 0.5f), 0.02f, 0.98f);
    r_node.children.push_back(std::move(a));
    r_node.children.push_back(std::move(b));
    return true;
  }
  if (const auto it = j.find("areas"); it != j.end() && it->is_array()) {
    for (const json &id : *it) {
      if (id.is_number_integer() && free.erase(id.get<int>()) > 0) {
        r_node.areas.push_back(id.get<int>());
      }
    }
  }
  r_node.central = central_free && get_bool(j, "central", false);
  central_free &= !r_node.central;
  return r_node.central || !r_node.areas.empty();
}

/* A length or place of the screen: none of what a hand-made file could say sends an area out of reach. */
static float screen_number(float value, float least, float most)
{
  return std::isfinite(value) ? std::clamp(value, least, most) : least;
}

static Screen screen_from_json(const json &j, const ViewportOverlays &overlays, ShadingMode shading)
{
  Screen screen;
  std::set<int> ids;
  std::set<std::string> names;
  const auto list = j.find("list");
  if (list == j.end() || !list->is_array()) {
    return screen;
  }
  const int active = get_int(j, "active", 0);
  int read = -1;
  for (const json &w : *list) {
    read++;
    ScreenWorkspace ws;
    ws.name = w.is_object() ? get_string(w, "name") : "";
    const auto areas = w.is_object() ? w.find("areas") : w.end();
    if (ws.name.empty() || areas == w.end() || !areas->is_array() || !names.insert(ws.name).second) {
      continue;
    }
    ws.kind = get_string(w, "kind");
    if (std::find(std::begin(SCREEN_KINDS), std::end(SCREEN_KINDS), ws.kind) == std::end(SCREEN_KINDS)) {
      ws.kind = SCREEN_KINDS[0];
    }
    std::set<int> free;
    for (const json &from : *areas) {
      ScreenArea a;
      a.id = from.is_object() ? get_int(from, "id", 0) : 0;
      a.type = from.is_object() ? get_string(from, "type") : "";
      if (a.id <= 0 ||
          std::find(std::begin(SCREEN_EDITORS), std::end(SCREEN_EDITORS), a.type) == std::end(SCREEN_EDITORS) ||
          !ids.insert(a.id).second)
      {
        continue;
      }
      free.insert(a.id);
      a.view_center = get_float2(from, "center", {});
      a.view_center.x = std::isfinite(a.view_center.x) ? a.view_center.x : 0.0f;
      a.view_center.y = std::isfinite(a.view_center.y) ? a.view_center.y : 0.0f;
      a.view_zoom = screen_number(get_float(from, "zoom", 0.0f), 0.0f, 1e9f);
      a.shading = shading_mode(get_string(from, "shading"), shading);
      a.shading_last = shading_mode(get_string(from, "shading_last"),
                                    a.shading == ShadingMode::Rendered ? ShadingMode::Solid : ShadingMode::Rendered);
      a.overlays = overlays;
      overlays_from_json(get_or(from, "overlays", json::object()), a.overlays);
      a.camera_view = get_bool(from, "camera_view", false);
      a.camera_lock = a.camera_view && get_bool(from, "camera_lock", false);
      if (const auto local = from.find("local_view"); local != from.end() && local->is_array()) {
        for (const json &id : *local) {
          if (id.is_number_unsigned() && id.get<uint64_t>() != 0 && a.local_view.size() < 100000) {
            a.local_view.push_back(id.get<uint64_t>());
          }
        }
      }
      const float2 frames = get_float2(from, "frames", {});
      if (std::abs(frames.x) < 1e7f && std::abs(frames.y) < 1e7f && frames.y >= frames.x + 1.0f) {
        a.view_start = frames.x;
        a.view_end = frames.y;
      }
      a.names_width = screen_number(get_float(from, "names_width", 0.0f), 0.0f, 10000.0f);
      a.tab = std::clamp(get_int(from, "tab", 0), 0, 100);
      a.draw_order_view = get_bool(from, "draw_order_view", false);
      a.shelf_section = std::clamp(get_int(from, "section", 0), 0, 2);
      a.shelf_tab = std::clamp(a.tab, 0, 1);
      a.shelf_tile = screen_number(get_float(from, "tile", 72.0f), 40.0f, 160.0f);
      a.shelf_preview = get_bool(from, "preview", true);
      a.shelf_names = get_bool(from, "names", true);
      /* Ids each once, in order; what isn't one left out (0 too, but for pose collections, where it is Unsorted). */
      const auto ids_of = [&](const char *key, std::vector<uint64_t> &to, bool zero = false) {
        if (const auto list = from.find(key); list != from.end() && list->is_array()) {
          for (const json &id : *list) {
            if (id.is_number_unsigned() && (zero || id.get<uint64_t>() != 0) && to.size() < 100000 &&
                std::find(to.begin(), to.end(), id.get<uint64_t>()) == to.end())
            {
              to.push_back(id.get<uint64_t>());
            }
          }
        }
      };
      ids_of("folded", a.shelf_folded);
      ids_of("pins", a.shelf_pins);
      ids_of("pose_pins", a.shelf_pose_pins, true);
      ids_of("pose_folded", a.shelf_pose_folded, true);
      a.only_shown_switch = get_bool(from, "only_shown_switch", false);
      /* A Layers editor saved with none written showed them all; another editor's area has none to show yet. */
      a.restrict = std::clamp(get_int(from, "restrict", a.type == "LAYERS" ? LAYERS_COLUMNS_ALL : LAYERS_COLUMNS_DEFAULT),
                              0, LAYERS_COLUMNS_ALL);
      ids_of("switch_all", a.switch_all);
      a.line_numbers = get_bool(from, "line_numbers", true);
      ws.areas.push_back(std::move(a));
    }
    bool central_free = true;
    if (const auto it = w.find("layout"); it != w.end()) {
      ws.has_layout = screen_node_from_json(*it, free, central_free, 0, ws.layout);
    }
    if (const auto it = w.find("floating"); ws.has_layout && it != w.end() && it->is_array()) {
      for (const json &from : *it) {
        ScreenFloat f;
        bool no_central = false;
        if (from.is_object() &&
            screen_node_from_json(get_or(from, "layout", json::object()), free, no_central, 0, f.node))
        {
          const float2 position = get_float2(from, "position", {}), size = get_float2(from, "size", {});
          f.position = {screen_number(position.x, 0.0f, 20000.0f), screen_number(position.y, 0.0f, 20000.0f)};
          f.size = {screen_number(size.x, 100.0f, 20000.0f), screen_number(size.y, 100.0f, 20000.0f)};
          ws.floating.push_back(std::move(f));
        }
      }
    }
    if (read == active) {
      screen.active = int(screen.workspaces.size());
    }
    screen.workspaces.push_back(std::move(ws));
  }
  const int viewport = get_int(j, "viewport", 0);
  screen.viewport = ids.contains(viewport) ? viewport : 0;
  return screen;
}

/* The action that was being edited in the file being read. */
static std::string g_loading_action;

template<typename T> static const std::vector<Key<T>> *mainline_keys(const Channel<T> &ch)
{
  if (g_loading_action.empty()) {
    return &ch.keys;
  }
  const auto it = ch.actions.find("");
  return it != ch.actions.end() ? &it->second : nullptr;
}

/* Format 2 and before: a point's or handle's setup is its mainline's frame-0 key, else its value. */
template<typename T> static T old_setup(const Channel<T> &ch, const T &value)
{
  const std::vector<Key<T>> *mainline = mainline_keys(ch);
  if (!mainline || mainline->empty()) {
    return value;
  }
  Channel<T> c;
  c.keys = *mainline;
  return c.evaluate(0);
}

static void migrate_drawing_setups(VectorDrawing &drawing)
{
  for (MeshPoint &p : drawing.points) {
    p.setup_pos = old_setup(p.pos_keys, p.pos);
  }
  for (Curve &curve : drawing.curves) {
    for (CurvePoint &cp : curve.points) {
      cp.setup_in = old_setup(cp.handle_in_keys, cp.handle_in);
      cp.setup_out = old_setup(cp.handle_out_keys, cp.handle_out);
    }
  }
}

static void migrate_drawing_keys(VectorDrawing &drawing)
{
  const auto every = [](auto &ch, auto &&fn) {
    fn(ch.keys);
    for (auto &[name, keys] : ch.actions.writable()) {
      fn(keys);
    }
  };
  for (MeshPoint &p : drawing.points) {
    every(p.pos_keys, [&](std::vector<Key<float2>> &keys) {
      for (Key<float2> &k : keys) {
        k.value -= p.setup_pos;
      }
    });
  }
  for (Curve &curve : drawing.curves) {
    for (CurvePoint &cp : curve.points) {
      for (const bool in : {true, false}) {
        const float2 setup = in ? cp.setup_in : cp.setup_out;
        every(in ? cp.handle_in_keys : cp.handle_out_keys, [&](std::vector<Key<float2>> &keys) {
          /* In frame order, so whole turns carry on from key to key. */
          float turn = 0.0f;
          for (Key<float2> &k : keys) {
            k.value = handle_change(setup, k.value, turn, in);
            turn = k.value.x;
          }
        });
      }
    }
  }
}

/* Before format 8 an in handle with no length in the setup turned from pointing on (angle 0), as an out handle does,
 * so an aligned pair pulled out of nothing turned apart between keys. Now it turns from pointing back: its keys'
 * turns measured again so each key shows the same handle (whole turns between keys as they were; keys with no
 * length, where it starts from, stay as they are). */
static void migrate_zero_in_handles(VectorDrawing &drawing)
{
  const float pi = PI;
  const auto wrap = [pi](float a) {
    a = std::fmod(a + pi, 2.0f * pi);
    return (a < 0.0f ? a + 2.0f * pi : a) - pi;
  };
  for (Curve &curve : drawing.curves) {
    for (CurvePoint &cp : curve.points) {
      if (length(cp.setup_in) > 1e-9f) {
        continue;
      }
      const auto remeasure = [&](std::vector<Key<float2>> &keys) {
        float near = 0.0f, shift = 0.0f;
        bool shifting = false;
        for (Key<float2> &k : keys) {
          if (k.value.y <= 0.0f) {
            shifting = false;
            near = k.value.x;
            continue;
          }
          if (!shifting) {
            shift = near + wrap(k.value.x - pi - near) - k.value.x;
            shifting = true;
          }
          k.value.x += shift;
          near = k.value.x;
        }
      };
      remeasure(cp.handle_in_keys.keys);
      for (auto &[name, keys] : cp.handle_in_keys.actions.writable()) {
        remeasure(keys);
      }
    }
  }
}

static VectorDrawing drawing_from_json(const json &j)
{
  VectorDrawing drawing;
  if (!j.is_object()) {
    return drawing;
  }
  /* Older files' detail points (io/detail_legacy.hh), by point. */
  std::vector<LegacyDetail> legacy_detail;
  for (const json &p : get_array(j, "points")) {
    if (p.is_object()) {
      drawing.points.push_back({get_float2(p, "pos", {}), get_setup_float(p, "radius", 1.0f, 0.0f, POINT_RADIUS_MAX),
                                get_bool(p, "selected", false)});
      drawing.points.back().id = get_id(p, "id");
      drawing.points.back().opacity = std::clamp(get_float(p, "opacity", 1.0f), 0.0f, 1.0f);
      drawing.points.back().pressure = std::clamp(get_float(p, "pressure", 1.0f), 0.0f, 1.0f);
      if (const float turn = get_float(p, "stampTurn", 0.0f); std::isfinite(turn)) {
        drawing.points.back().stamp_turn = turn;
      }
      {
        MeshPoint &q = drawing.points.back();
        const auto read = [&p](const char *key, float otherwise, float lo, float hi) {
          const float v = get_float(p, key, otherwise);
          return std::isfinite(v) ? std::clamp(v, lo, hi) : otherwise;
        };
        q.tilt = read("tilt", 0.0f, 0.0f, 1.0f);
        q.speed = read("speed", 0.0f, 0.0f, 1.0f);
        q.azimuth = read("azimuth", 0.0f, -MESH_POINT_AZIMUTH_MOST, MESH_POINT_AZIMUTH_MOST);
        q.taper = read("taper", 1.0f, 0.0f, 1.0f);
        q.size_scale = read("sizeScale", 1.0f, 0.0f, 100.0f);
        q.flow_scale = read("flowScale", 1.0f, 0.0f, 100.0f);
        q.stamp_carry = read("stampCarry", 0.0f, 0.0f, 1.0e6f);
        q.size_fixed = get_bool(p, "sizeFixed", false);
        q.flow_fixed = get_bool(p, "flowFixed", false);
        q.added = get_bool(p, "added", false);
        if (const auto it = p.find("stampRandom"); it != p.end() && it->is_number_unsigned()) {
          q.stamp_random = uint32_t(it->get<uint64_t>());
        }
        q.stamp_count = std::max(0, get_int(p, "stampCount", 0));
      }
      for (const json &w : get_array(p, "weights")) {
        if (w.is_array() && w.size() == 2 && w[0].is_number_unsigned() && w[1].is_number()) {
          drawing.points.back().weights.push_back({w[0].get<uint64_t>(), std::clamp(w[1].get<float>(), 0.0f, 1.0f)});
        }
      }
      /* Older files: a point bound to one bone (and not painted) follows it alone. */
      if (const uint64_t bone = get_id(p, "bone"); bone != 0 && drawing.points.back().weights.empty()) {
        drawing.points.back().weights.push_back({bone, 1.0f});
      }
      get_keys(p, "pos_keys", drawing.points.back().pos_keys);
      drawing.points.back().setup_pos = get_float2(p, "setup_pos", drawing.points.back().pos);
      get_keys(p, "radius_keys", drawing.points.back().radius_keys);
      legacy_detail.resize(drawing.points.size());
      if (auto it = p.find("detail"); it != p.end() && it->is_object()) {
        LegacyDetail &dt = legacy_detail.back();
        dt.level = std::clamp(get_int(*it, "level", 0), 0, 4);
        dt.t = std::clamp(get_float(*it, "t", 0.5f), 0.0f, 1.0f);
        dt.pos = get_float2(*it, "pos", {});
        dt.in = get_float2(*it, "in", {});
        dt.out = get_float2(*it, "out", {});
        dt.setup_pos = get_float2(*it, "setup_pos", dt.pos);
        dt.setup_in = get_float2(*it, "setup_in", dt.in);
        dt.setup_out = get_float2(*it, "setup_out", dt.out);
      }
    }
  }
  const int point_count = int(drawing.points.size());
  for (const json &c : get_array(j, "curves")) {
    if (!c.is_object()) {
      continue;
    }
    Curve curve;
    curve.closed = get_bool(c, "closed", false);
    for (const json &cp : get_array(c, "points")) {
      if (!cp.is_object()) {
        continue;
      }
      CurvePoint point;
      point.point = get_int(cp, "point", -1);
      if (point.point < 0 || point.point >= point_count) {
        continue;
      }
      point.curvature = get_float(cp, "curvature", CURVATURE_SMOOTH);
      point.weight_in = get_float(cp, "weight_in", 1.0f);
      point.weight_out = get_float(cp, "weight_out", 1.0f);
      point.offset_in = get_float(cp, "offset_in", 0.0f);
      point.offset_out = get_float(cp, "offset_out", 0.0f);
      point.edge_hidden = get_bool(cp, "edge_hidden", false);
      point.edge_deselected = get_bool(cp, "edge_deselected", false);
      point.select_in = get_bool(cp, "select_in", false);
      point.select_out = get_bool(cp, "select_out", false);
      /* Handles are stored when the file has them; older files' Automatic and Vector handles are
       * worked out once from their neighbours (drawing_init_handles), Vector ones straight. */
      const std::string legacy = get_string(cp, "handle_type", "AUTO");
      point.handles_set = cp.contains("handle_in");
      point.aligned = get_bool(cp, "aligned", legacy == "ALIGNED");
      if (legacy == "VECTOR" && !point.handles_set) {
        point.curvature = CURVATURE_PEAKED;
      }
      point.handle_in = get_float2(cp, "handle_in", {});
      point.handle_out = get_float2(cp, "handle_out", {});
      get_keys(cp, "curvature_keys", point.curvature_keys);
      get_keys(cp, "handle_in_keys", point.handle_in_keys);
      get_keys(cp, "handle_out_keys", point.handle_out_keys);
      point.setup_in = get_float2(cp, "setup_in", point.handle_in);
      point.setup_out = get_float2(cp, "setup_out", point.handle_out);
      curve.points.push_back(point);
    }
    /* Keep curve indices stable for the shapes even if a curve came out too short; it then
     * just has no segments for a shape to use. */
    drawing.curves.push_back(std::move(curve));
  }
  /* Which shapes' lines the Fitted engine drew, their points made a Traced line's once all are read. */
  std::vector<char> fitted;
  bool any_fitted = false;
  for (const json &s : get_array(j, "shapes")) {
    if (!s.is_object()) {
      continue;
    }
    Shape shape;
    shape.id = get_id(s, "id");
    shape.name = get_string(s, "name");
    shape.has_fill = get_bool(s, "fill", true);
    shape.has_outline = get_bool(s, "outline", true);
    bool was_fitted = g_loading_version < 15;
    if (auto it = s.find("style"); it != s.end()) {
      shape.style = style_from_json(*it);
      was_fitted = style_was_fitted(*it);
      /* Placement was its style's (its material's, when linked) before it was the shape's own: it keeps what it
       * showed. A Solid Tip fit, gone, reads as Auto Scale, the only one now. */
      if (auto align = it->find("line_align"); it->is_object() && align != it->end() && align->is_string()) {
        shape.line_align = line_align_from_name(align->get<std::string>());
      }
    }
    if (auto it = s.find("line_align"); it != s.end() && it->is_string()) {
      shape.line_align = line_align_from_name(it->get<std::string>());
    }
    else if (was_fitted) {
      brush_from_fitted(shape.style.brush);
    }
    shape.material = get_id(s, "material");
    shape.material_last = get_string(s, "material_last");
    if (const std::string rule = get_string(s, "fill_rule"); rule == "EVEN_ODD") {
      shape.fill_rule = FillRule::EvenOdd;
    }
    else if (rule == "NONZERO") {
      shape.fill_rule = FillRule::NonZero;
    }
    /* Checked against the other shapes once all are read (drawing_shape_tree_mend). */
    shape.parent = get_id(s, "parent");
    if (const std::string op = get_string(s, "op"); op == "SUBTRACT") {
      shape.op = ShapeOp::Subtract;
    }
    else if (op == "INTERSECT") {
      shape.op = ShapeOp::Intersect;
    }
    else if (op == "EXCLUDE") {
      shape.op = ShapeOp::Exclude;
    }
    shape.smoothing = get_setup_float(s, "smoothing", 0.0f, 0.0f, SHAPE_SMOOTHING_MAX);
    shape.use_parent_line = get_bool(s, "use_parent_line", true);
    if (const auto it = s.find("seed"); it != s.end() && it->is_number_unsigned()) {
      shape.seed = it->get<uint64_t>();
    }
    get_keys(s, "smoothing_keys", shape.smoothing_keys);
    for (const bool fill : {true, false}) {
      /* Most shapes have none, told by one look at what the shape holds. */
      const std::string_view start = fill ? "fill_color_" : "line_color_";
      if (std::none_of(s.items().begin(), s.items().end(), [&](const auto &item) { return item.key().starts_with(start); })) {
        continue;
      }
      ColorKeys &keys = fill ? shape.fill_color_keys : shape.line_color_keys;
      keys.make(fill ? shape.style.fill : shape.style.line);
      for (size_t i = 0; i < COLOR_PARTS; i++) {
        get_keys(s, color_keys_name(fill, i).c_str(), keys[i]);
        keys[i].has_last = false;
      }
      if (keys.blank()) {
        keys.clear();
      }
    }
    shape.shown = get_bool(s, "shown", true);
    for (const json &e : get_array(s, "edges")) {
      if (!e.is_array() || e.size() != 2 || !e[0].is_number_integer() || !e[1].is_number_integer()) {
        continue;
      }
      const ShapeEdge edge{e[0].get<int>(), e[1].get<int>()};
      if (edge.curve >= 0 && edge.curve < int(drawing.curves.size()) && edge.segment >= 0 &&
          edge.segment < drawing.curves[edge.curve].segment_count()) {
        shape.edges.push_back(edge);
      }
    }
    if (!shape.edges.empty()) {
      fitted.push_back(char(was_fitted && shape.has_outline));
      any_fitted = any_fitted || fitted.back();
      drawing.shapes.push_back(std::move(shape));
    }
  }
  if (any_fitted) {
    drawing_points_from_fitted(drawing, fitted);
  }
  /* Saved with each fixed size holding its point's width as well: the width taken out, as the stamps are sized by it. */
  if (g_loading_version == 15) {
    for (MeshPoint &p : drawing.points) {
      if (p.size_fixed) {
        p.size_scale = p.radius > 1e-6f ? std::clamp(p.size_scale / p.radius, 0.0f, 100.0f) : 1.0f;
      }
    }
  }
  /* Older files' points and shapes get their ids now. */
  drawing.next_id = std::max<uint64_t>(1, get_id(j, "next_id"));
  drawing.active_point = get_id(j, "active_point");
  for (const json &gj : get_array(j, "groups")) {
    if (!gj.is_object()) {
      continue;
    }
    PointGroup g;
    g.name = get_string(gj, "name", "Group");
    g.locked = get_bool(gj, "locked", false);
    for (const json &m : get_array(gj, "points")) {
      if (m.is_array() && m.size() == 2 && m[0].is_number() && m[1].is_number()) {
        g.weights[m[0].get<uint64_t>()] = std::clamp(m[1].get<float>(), 0.0f, 1.0f);
      }
    }
    drawing.groups.push_back(std::move(g));
  }
  drawing.active_group = std::clamp(get_int(j, "active_group", 0), 0, std::max(0, int(drawing.groups.size()) - 1));
  for (const json &gj : get_array(j, "grids")) {
    if (!gj.is_object()) {
      continue;
    }
    DrawingGrid g;
    g.name = get_string(gj, "name", "Grid");
    g.columns = get_int(gj, "columns", 0);
    g.rows = get_int(gj, "rows", 0);
    for (const json &n : get_array(gj, "nodes")) {
      if (n.is_number_unsigned() || n.is_number_integer()) {
        g.nodes.push_back(n.get<uint64_t>());
      }
    }
    if (grid_valid(drawing, g)) {
      drawing.grids.push_back(std::move(g));
    }
  }
  drawing_ensure_ids(drawing);
  if (g_loading_version < 3) {
    /* Format 2 and before kept points' and handles' own values in their keys: the
     * setup is frame 0's key (the mainline's while an action was being edited); the stale handle
     * keys an old bug left are mended first, then every key becomes the change from the setup. */
    migrate_drawing_setups(drawing);
    drawing_repair_stale_handle_keys(drawing);
    migrate_drawing_setups(drawing);
    migrate_drawing_keys(drawing);
  }
  else if (g_loading_version < 8) {
    migrate_zero_in_handles(drawing);
  }
  /* Detail levels are gone: older files' detail points become ordinary points where they showed. */
  legacy_detail.resize(drawing.points.size());
  drawing_detail_flatten(drawing, legacy_detail);
  /* Older files' Automatic and Vector handles become stored ones now, from the setup pose. */
  drawing_init_handles(drawing);
  /* Files saved before the rule kept handles past an open end where an edit cut a curve. */
  drawing_open_end_handles_clear(drawing);
  drawing_shape_tree_mend(drawing);
  return drawing;
}

static ReferenceSettings reference_from_json(const json &j)
{
  ReferenceSettings rs;
  if (!j.is_object()) {
    return rs;
  }
  rs.edit_points = get_bool(j, "edit_points", false);
  rs.follow_animation = get_bool(j, "follow_animation", true);
  rs.match_original = get_bool(j, "match_original", true);
  for (const json &p : get_array(j, "points")) {
    if (const uint64_t id = get_id(p, "id"); id != 0) {
      ReferencePoint &o = rs.points[id];
      o.offset = get_float2(p, "offset", {});
      get_keys(p, "offset_keys", o.offset_keys);
    }
  }
  for (const json &h : get_array(j, "handles")) {
    const ReferenceHandleKey key{get_id(h, "point"), get_id(h, "toward"), get_string(h, "side") == "IN"};
    if (key.point != 0) {
      ReferencePoint &o = rs.handles[key];
      o.offset = get_float2(h, "offset", {});
      get_keys(h, "offset_keys", o.offset_keys);
    }
  }
  for (const json &e : get_array(j, "edges")) {
    const uint64_t from = get_id(e, "from"), to = get_id(e, "to");
    if (from != 0 && to != 0) {
      rs.edges[{from, to}] = get_bool(e, "hidden", true);
    }
  }
  for (const json &c : get_array(j, "own_channels")) {
    if (c.is_string()) {
      rs.own_channels.insert(c.get<std::string>());
    }
  }
  for (const json &l : get_array(j, "looks")) {
    const uint64_t id = get_id(l, "id");
    if (id == 0) {
      continue;
    }
    ReferenceLook look;
    look.fill_set = l.contains("fill");
    look.fill = get_color(l, "fill", {});
    look.line_set = l.contains("line");
    look.line = get_color(l, "line", {});
    look.width_set = l.contains("line_width");
    look.line_width = get_float(l, "line_width", 0.0f);
    look.align_set = l.contains("line_align") && l["line_align"].is_string();
    if (look.align_set) {
      look.line_align = line_align_from_name(l["line_align"].get<std::string>());
    }
    look.brush_set = l.contains("brush");
    if (look.brush_set) {
      look.brush = brush_from_json(l["brush"]);
    }
    look.has_fill_set = l.contains("has_fill");
    look.has_fill = get_bool(l, "has_fill", true);
    look.has_outline_set = l.contains("has_outline");
    look.has_outline = get_bool(l, "has_outline", true);
    look.hidden = get_bool(l, "hidden", false);
    if (!look.empty()) {
      rs.looks[id] = look;
    }
  }
  for (const json &s : get_array(j, "swaps")) {
    rs.swaps.push_back({get_color(s, "from", {}), get_color(s, "to", {}), get_bool(s, "fill", true),
                        get_bool(s, "line", true)});
  }
  for (const json &w : get_array(j, "weights")) {
    const uint64_t id = get_id(w, "id");
    std::vector<BoneWeight> list;
    for (const json &e : get_array(w, "weights")) {
      if (e.is_array() && e.size() == 2 && e[0].is_number_unsigned() && e[1].is_number()) {
        list.push_back({e[0].get<uint64_t>(), std::clamp(e[1].get<float>(), 0.0f, 1.0f)});
      }
    }
    if (id != 0) {
      rs.weights[id] = std::move(list);
    }
  }
  return rs;
}

/* Group-mode masking read from an older file, by layer id: (mask_mode, group_mask). */
static std::map<uint64_t, std::pair<std::string, std::string>> g_old_masks;
/* Modifiers left out as a file opens (the Mirror, or one not known), by layer id: their places in the file, for the
 * drivers that name the modifiers after them by index ("modifiers[2].amount"). */
static std::map<uint64_t, std::vector<size_t>> g_modifiers_left_out;
/* A mask layer's Expand by a Pixel and Fills Only from an older file, by layer id. */
static std::map<uint64_t, std::pair<bool, bool>> g_old_mask_options;
/* Rows from files before mask cards (by layer id): each a step with the settings that are a card's
 * now, and the layer's Start With (`start`: saved, or from the first row). Old files' fixes below
 * work on these; then they become cards (mask_rows_to_cards). */
struct OldMaskRow {
  MaskStep step;
  bool enabled = true, render = true;
  MaskCuts cuts = MaskCuts::All;
  bool end_lines = false, end_lines_flat = false;
  float line_reach = 0.0f;
  Channel<float> line_reach_keys = Channel<float>::by_hand();
  bool show_expanded = true;
};
struct OldMaskRows {
  std::vector<OldMaskRow> rows;
  bool start_saved = false;
  bool start = false;
};
static std::map<uint64_t, OldMaskRows> g_old_rows;

/* Files from before collections were the document's (no "collections" in it): each bone layer had its own,
 * by name. Same names become one collection of the document's, and the ids the bone layer's bones and the
 * layers inside it carry are mapped to them: the maps of the bone layers being read, nearest last. */
static bool g_old_collections_file = false;
static std::vector<Collection> g_old_collections;
static std::vector<std::map<uint64_t, uint64_t>> g_old_collection_maps;

static uint64_t old_collection_id(const std::string &name)
{
  for (const Collection &c : g_old_collections) {
    if (c.name == name) {
      return c.id;
    }
  }
  g_old_collections.push_back({uint64_t(g_old_collections.size() + 1), name});
  return g_old_collections.back().id;
}

static void old_collections_map(std::vector<uint64_t> &ids, const std::map<uint64_t, uint64_t> *map)
{
  std::vector<uint64_t> mapped;
  for (const uint64_t id : ids) {
    if (!map) {
      break;
    }
    const auto it = map->find(id);
    if (it != map->end() && std::find(mapped.begin(), mapped.end(), it->second) == mapped.end()) {
      mapped.push_back(it->second);
    }
  }
  ids = std::move(mapped);
}

/* Rows from before cards, as cards that show the same: one for the fills (the rows that masked them)
 * and one for the lines (the rows that masked them, ending lines at the card's edge if any row
 * ended them), or one for both when the two are the same rows; a row that was off, a card of its
 * own, off. */
static void mask_rows_to_cards(std::vector<Layer> &layers)
{
  for (Layer &layer : layers) {
    mask_rows_to_cards(layer.children);
    const auto it = g_old_rows.find(layer.id);
    if (it == g_old_rows.end() || it->second.rows.empty()) {
      continue;
    }
    const OldMaskRows &old = it->second;
    const bool start = old.start_saved ? old.start : old.rows.front().step.mode == MaskMode::Subtract;
    const auto card_of = [&](MaskCuts cuts, const std::vector<const OldMaskRow *> &rows, bool ends) {
      LayerMask card;
      card.start_shown = start;
      card.cuts = cuts;
      card.show_expanded = rows.front()->show_expanded;
      for (const OldMaskRow *r : rows) {
        card.steps.push_back(r->step);
        if (ends && r->end_lines && !card.end_lines) {
          card.end_lines = true;
          card.end_lines_flat = r->end_lines_flat;
          card.line_reach = r->line_reach;
          card.line_reach_keys = r->line_reach_keys;
        }
      }
      return card;
    };
    std::vector<const OldMaskRow *> fills, lines;
    for (const OldMaskRow &r : old.rows) {
      if (!r.enabled || !r.render) {
        LayerMask off = card_of(r.cuts, {&r}, true);
        mask_card_start_from_steps(off);
        off.enabled = r.enabled;
        off.render = r.render;
        layer.masks.push_back(std::move(off));
        continue;
      }
      if (r.cuts != MaskCuts::Lines) {
        fills.push_back(&r);
      }
      if (r.cuts != MaskCuts::Fills) {
        lines.push_back(&r);
      }
    }
    std::vector<LayerMask> cards;
    if (!fills.empty() && fills == lines) {
      cards.push_back(card_of(MaskCuts::All, fills, true));
    }
    else {
      if (!fills.empty()) {
        cards.push_back(card_of(MaskCuts::Fills, fills, false));
      }
      if (!lines.empty()) {
        cards.push_back(card_of(MaskCuts::Lines, lines, true));
      }
    }
    layer.masks.insert(layer.masks.begin(), cards.begin(), cards.end());
  }
}

/* The masks naming a layer that had the two options take them. */
static void migrate_old_mask_options(std::vector<Layer> &layers)
{
  for (Layer &layer : layers) {
    for (OldMaskRow &row : g_old_rows[layer.id].rows) {
      MaskStep &m = row.step;
      for (const uint64_t id : m.layers) {
        if (const auto it = g_old_mask_options.find(id); it != g_old_mask_options.end()) {
          m.grow = it->second.first ? std::max(m.grow, 1.0f) : m.grow;
          m.fills_only |= it->second.second;
        }
      }
    }
    migrate_old_mask_options(layer.children);
  }
}

/* Turns a masking group's modes into masks that name layers. Bottom up, as the old modes built the
 * mask: Clear starts it over, Add adds a layer's shape, Subtract cuts one out; each Masked layer
 * then shows inside what was added (if anything was, or the group hides all) and outside what was
 * cut. The masking-only (invisible) layers become hidden layers, which still mask. A Subtract
 * followed by an Add of the same area is the one order this can't say exactly. */
static void migrate_old_masks(std::vector<Layer> &layers)
{
  for (Layer &group : layers) {
    migrate_old_masks(group.children);
    const auto g = g_old_masks.find(group.id);
    const std::string group_mask = g != g_old_masks.end() ? g->second.second : "NONE";
    if (!group.is_group() || group_mask == "NONE") {
      continue;
    }
    bool full = group_mask == "SHOW_ALL";
    std::vector<uint64_t> added, cut;
    for (auto it = group.children.rbegin(); it != group.children.rend(); ++it) {
      Layer &child = *it;
      const auto c = g_old_masks.find(child.id);
      const std::string mode = c != g_old_masks.end() ? c->second.first : "MASKED";
      if (mode == "CLEAR_ADD" || mode == "CLEAR_ADD_INVISIBLE") {
        added.clear();
        cut.clear();
        full = false;
      }
      if (mode == "ADD" || mode == "ADD_INVISIBLE" || mode == "CLEAR_ADD" || mode == "CLEAR_ADD_INVISIBLE") {
        added.push_back(child.id);
      }
      if (mode == "SUBTRACT_INVISIBLE") {
        cut.push_back(child.id);
      }
      if (mode == "ADD_INVISIBLE" || mode == "SUBTRACT_INVISIBLE" || mode == "CLEAR_ADD_INVISIBLE") {
        child.visible = false;
        continue;
      }
      if (mode != "MASKED") {
        continue;
      }
      std::vector<OldMaskRow> masks;
      if (!full && !added.empty()) {
        OldMaskRow add;
        add.step.layers = added;
        masks.push_back(add);
      }
      if (!cut.empty()) {
        OldMaskRow subtract;
        subtract.step.mode = MaskMode::Subtract;
        subtract.step.layers = cut;
        masks.push_back(subtract);
      }
      std::vector<OldMaskRow> &rows = g_old_rows[child.id].rows;
      rows.insert(rows.begin(), masks.begin(), masks.end());
    }
  }
}

template<size_t N> static int id_index(const char *const (&ids)[N], const std::string &id, int fallback)
{
  for (size_t i = 0; i < N; i++) {
    if (id == ids[i]) {
      return int(i);
    }
  }
  return fallback;
}

static TextSettings text_from_json(const json &j)
{
  TextSettings t;
  for (const json &r : get_array(j, "runs")) {
    if (!r.is_object()) {
      continue;
    }
    TextRun run;
    run.text = get_string(r, "text");
    run.font = get_string(r, "font", run.font);
    run.weight = std::clamp(get_int(r, "weight", 400), 1, 999);
    run.italic = get_bool(r, "italic", false);
    run.size = std::max(get_float(r, "size", run.size), 1e-4f);
    run.has_fill = get_bool(r, "fill", true);
    run.has_outline = get_bool(r, "outline", false);
    if (auto it = r.find("style"); it != r.end()) {
      run.style = style_from_json(*it);
    }
    run.material = get_id(r, "material");
    run.material_last = get_string(r, "material_last");
    t.runs.push_back(std::move(run));
  }
  if (t.runs.empty()) {
    t.runs.emplace_back();
  }
  const std::string align = get_string(j, "align", "LEFT");
  t.align = align == "CENTER" ? TextAlign::Center
            : align == "RIGHT" ? TextAlign::Right
            : align == "JUSTIFY" ? TextAlign::Justify
                                 : TextAlign::Left;
  t.line_spacing = get_float(j, "line_spacing", 1.0f);
  t.letter_spacing = get_float(j, "letter_spacing", 0.0f);
  t.word_spacing = get_float(j, "word_spacing", 0.0f);
  t.shear = get_float(j, "shear", 0.0f);
  t.box_width = std::max(get_float(j, "box_width", 0.0f), 0.0f);
  t.no_auto_key = get_bool(j, "dont_auto_key", true);
  return t;
}

static MediaSettings media_from_json(const json &j)
{
  MediaSettings m;
  m.fit = MediaFit(id_index(MEDIA_FIT_IDS, get_string(j, "fit", ""), 0));
  m.greyscale = get_bool(j, "greyscale", false);
  m.tint = get_color(j, "tint", m.tint);
  m.tint_amount = std::clamp(get_float(j, "tint_amount", 0.0f), 0.0f, 1.0f);
  m.in_front = get_bool(j, "in_front", false);
  m.no_auto_key = get_bool(j, "dont_auto_key", true);
  m.volume = std::clamp(get_float(j, "volume", 1.0f), 0.0f, 4.0f);
  m.muted = get_bool(j, "muted", false);
  m.next_clip_id = std::max<uint64_t>(get_id(j, "next_clip_id"), 1);
  std::error_code ec;
  for (const json &cj : get_array(j, "clips")) {
    if (!cj.is_object()) {
      continue;
    }
    MediaClip c;
    c.id = get_id(cj, "id");
    c.filepath = get_string(cj, "filepath", "");
    /* Found where it was, or else beside the file as it was relative to it. */
    const std::string rel = get_string(cj, "relative", "");
    if (!rel.empty() && !g_file_folder.empty() && !std::filesystem::is_regular_file(path_from_utf8(c.filepath), ec)) {
      const std::filesystem::path beside = (g_file_folder / path_from_utf8(rel)).lexically_normal();
      if (std::filesystem::is_regular_file(beside, ec)) {
        const std::u8string text = beside.u8string();
        c.filepath = std::string(text.begin(), text.end());
        c.found_beside = true;
      }
      else {
        c.relative = rel;
        c.relative_of = c.filepath;
      }
    }
    else if (!rel.empty() && g_file_folder.empty()) {
      c.relative = rel;
      c.relative_of = c.filepath;
    }
    c.sequence = get_bool(cj, "sequence", false);
    c.packed = get_string(cj, "packed", "");
    c.start = media_clip_start_held(get_int(cj, "start", 1));
    c.length = std::max(get_int(cj, "length", 1), 1);
    if (auto it = cj.find("in"); it != cj.end() && it->is_number()) {
      c.in = std::max(it->get<double>(), 0.0);
    }
    if (auto it = cj.find("loop_in"); it != cj.end() && it->is_number()) {
      c.loop_in = it->get<double>() >= 0.0 ? it->get<double>() : -1.0;
    }
    if (auto it = cj.find("file_fps"); it != cj.end() && it->is_number()) {
      c.file_fps = std::clamp(it->get<double>(), 0.0, 1000.0);
    }
    c.timing = MediaTiming(id_index(MEDIA_TIMING_IDS, get_string(cj, "timing", ""), 0));
    c.end = MediaEnd(id_index(MEDIA_END_IDS, get_string(cj, "end", ""), 0));
    if (c.id == 0 || std::any_of(m.clips.begin(), m.clips.end(), [&](const MediaClip &o) { return o.id == c.id; })) {
      c.id = m.next_clip_id++;
    }
    m.next_clip_id = std::max(m.next_clip_id, c.id + 1);
    m.clips.push_back(std::move(c));
  }
  std::stable_sort(m.clips.begin(), m.clips.end(), [](const MediaClip &a, const MediaClip &b) { return a.start < b.start; });
  return m;
}

/* Drawings made ahead, on every core, from their JSON (see oanim_document_from_json): layer_from_json takes
 * its drawing from here when it's there. */
static std::unordered_map<const json *, VectorDrawing> g_ready_drawings;

static int g_raster_tiles_lost = 0;

int raster_tiles_lost_take()
{
  return std::exchange(g_raster_tiles_lost, 0);
}

/* A picture's settings and tiles (raster_to_json): a file's from its entries, a pasted one's while they are about. */
static void raster_from_json(const json &rj, RasterImage &image)
{
  const float size = get_float(rj, "pixel_size", image.pixel_size);
  image.pixel_size = std::isfinite(size) && size > 1e-7f && size < 1e3f ? size : image.pixel_size;
  image.show_tiles = get_bool(rj, "show_tiles", false);
  image.strokes = std::max(0, get_int(rj, "strokes", 0));
  const std::string entries = get_string(rj, "entries");
  const bool this_run = rj.contains("session") && rj["session"].is_number_unsigned() &&
                        rj["session"].get<uint64_t>() == raster_session();
  if (auto tiles = rj.find("tiles"); tiles != rj.end() && tiles->is_array()) {
    for (const json &t : *tiles) {
      if (!t.is_array() || t.size() < 2 || !t[0].is_number_integer() || !t[1].is_number_integer()) {
        continue;
      }
      const int64_t key = raster_tile_key(t[0].get<int>(), t[1].get<int>());
      if (g_raster_entries) {
        /* A file: its entries. */
        const auto bytes = g_raster_entries->find(entries + std::to_string(raster_tile_x(key)) + "_" +
                                                  std::to_string(raster_tile_y(key)));
        if (bytes != g_raster_entries->end()) {
          if (RasterTilePtr tile = raster_tile_unpack(bytes->second)) {
            image.tiles[key] = std::move(tile);
          }
        }
      }
      else if (this_run && t.size() >= 3 && t[2].is_number_unsigned()) {
        /* Pasted: the tiles themselves, while they are about. */
        if (RasterTilePtr tile = raster_tile_by_serial(t[2].get<uint64_t>())) {
          image.tiles[key] = std::move(tile);
        }
      }
      g_raster_tiles_lost += image.tiles.contains(key) ? 0 : 1;
    }
  }
}

static Layer layer_from_json(const json &j, int depth)
{
  Layer layer;
  layer.id = get_id(j, "id");
  layer.name = get_string(j, "name", "Layer");
  layer.type = get_enum(j, "type", LayerType::Vector);
  layer.visible = get_bool(j, "visible", true);
  layer.render_visible = get_bool(j, "render_visible", true);
  layer.patch_shape = get_bool(j, "patch_shape", false);
  layer.locked = get_bool(j, "locked", false);
  layer.selectable = get_bool(j, "selectable", true);
  layer.edit_with_bones = get_bool(j, "edit_with_bones", false);
  layer.color_set = std::max(0, bone_color_set_from_identifier(get_or(j, "color_set", std::string("DEFAULT"))));
  if (const json shades = get_or(j, "custom_colors", json()); shades.is_array() && shades.size() == 3) {
    for (size_t k = 0; k < 3; k++) {
      if (shades[k].is_array() && shades[k].size() >= 3 && shades[k][0].is_number() && shades[k][1].is_number() &&
          shades[k][2].is_number())
      {
        layer.custom_colors[k] = {shades[k][0].get<float>(), shades[k][1].get<float>(), shades[k][2].get<float>(), 1.0f};
      }
    }
  }
  layer.ignore_group_deforms = get_bool(j, "ignore_group_deforms", false);
  layer.line_art = get_bool(j, "line_art", false);
  layer.mirror_x = get_bool(j, "mirror_x", false);
  /* Files from before it: each point keyed on its own, as they were made. */
  layer.key_whole_drawing = get_bool(j, "key_whole_drawing", false);
  /* Saved on: its keys were made to agree when it was turned on; matching their timing again on opening would undo
   * timing edits made to one point since. */
  layer.key_whole_settled = layer.key_whole_drawing;
  layer.edit_descendants = get_bool(j, "edit_descendants", layer.type != LayerType::Bone);
  layer.sub_bone_group = get_bool(j, "sub_bone_group", true);
  layer.link_same_named = get_bool(j, "link_same_named", true);
  for (const json &a : get_array(j, "aliases")) {
    if (a.is_string()) {
      layer.switch_aliases.push_back(a.get<std::string>());
    }
  }
  layer.expanded = get_bool(j, "expanded", true);
  layer.selected = get_bool(j, "selected", false);
  layer.position = get_float2(j, "position", {});
  layer.rotation = get_float(j, "rotation", 0.0f);
  layer.scale = get_float2(j, "scale", {1.0f, 1.0f});
  layer.shear = get_float2(j, "shear", {});
  layer.opacity = get_setup_float(j, "opacity", 1.0f, 0.0f, 1.0f);
  layer.blend_mode = std::clamp(get_int(j, "blend_mode", 0), 0, LAYER_BLEND_COUNT - 1);
  layer.parent_bone = get_id(j, "parent_bone");
  /* Older files left it out when it was Layer (then the default): a layer bound to a bone there stays
   * Layer, and one that wasn't takes today's default (Points). */
  const std::string deform = get_string(j, "parent_bone_deform", "");
  layer.parent_bone_points = j.contains("parent_bone_deform") ? deform == "POINTS" || deform == "CURVE"
                                                              : !j.contains("parent_bone");
  /* Before format 11 a group moved as a whole whatever Deform said (and new groups said Points). */
  if (g_loading_version < 11 && layer.is_group()) {
    layer.parent_bone_points = false;
  }
  layer.parent_bone_chain_end = get_id(j, "parent_bone_chain_end");
  const std::string attach = get_string(j, "parent_bone_attach", "BODY");
  layer.parent_bone_attach = attach == "HEAD" ? BoneAttach::Head : attach == "TAIL" ? BoneAttach::Tail : BoneAttach::Body;
  layer.parent_bone_head = get_setup_float(j, "parent_bone_head", 0.0f, 0.0f, 1.0f);
  layer.parent_bone_tail = bone_end_amount_beside(layer.parent_bone_head,
                                                  get_setup_float(j, "parent_bone_tail", 0.0f, 0.0f, 1.0f));
  if (layer.has_drawing() || layer.is_group()) {
    const bool curve = deform == "CURVE" && layer.parent_bone_points;
    /* Points once left a chain set for Curve waiting. */
    if (layer.parent_bone_points && !curve) {
      layer.parent_bone_chain_end = 0;
    }
    /* An end could once be bent along from (Attached To with Deform Curve): all of the bone is that end's now.
     * Points attached to an end moved as a whole there. */
    if (layer.parent_bone_attach != BoneAttach::Body && curve) {
      layer.parent_bone_head = layer.parent_bone_attach == BoneAttach::Head ? 1.0f : 0.0f;
      layer.parent_bone_tail = layer.parent_bone_attach == BoneAttach::Tail ? 1.0f : 0.0f;
      layer.parent_bone_attach = BoneAttach::Body;
    }
    else if (layer.parent_bone_attach != BoneAttach::Body) {
      layer.parent_bone_points = false;
    }
    if (curve && g_loading_version < 10) {
      g_loading_curves.push_back(layer.id);
    }
  }
  const std::string turn = get_string(j, "parent_bone_turn", "BONE");
  layer.parent_bone_turn = turn == "HALF" ? BoneAttachTurn::Half : turn == "NONE" ? BoneAttachTurn::None : BoneAttachTurn::Bone;
  layer.armature_removed = get_bool(j, "armature_removed", false);
  layer.bones_left = get_id(j, "bones_left");
  for (const json &a : get_array(j, "actions")) {
    if (a.is_string() && !a.get<std::string>().empty()) {
      layer.actions.push_back(a.get<std::string>());
    }
  }
  /* "fix_actions", the fixes of drivers, are no more: their actions open as ordinary ones. */
  for (const json &fj : get_array(j, "bone_fixes")) {
    BoneFix f;
    f.name = fj.is_object() ? get_string(fj, "name") : std::string();
    if (f.name.empty() || std::find(layer.actions.begin(), layer.actions.end(), f.name) == layer.actions.end()) {
      continue;
    }
    for (const json &id : get_array(fj, "follows")) {
      if (id.is_number_unsigned()) {
        f.follows.push_back(id.get<uint64_t>());
      }
    }
    f.auto_name = get_bool(fj, "auto_name", true);
    f.fade = get_string(fj, "fade") == "SMOOTH" ? BoneFixFade::Smooth : BoneFixFade::Linear;
    /* (Not said by older files, whose fixes all add.) */
    f.blend = get_string(fj, "blend") == "REPLACE" ? BoneFixBlend::Replace : BoneFixBlend::Add;
    layer.bone_fixes.push_back(std::move(f));
  }
  for (const json &pj : get_array(j, "action_plays")) {
    const std::string name = pj.is_object() ? get_string(pj, "name") : std::string();
    if (name.empty() || std::find(layer.actions.begin(), layer.actions.end(), name) == layer.actions.end()) {
      continue;
    }
    ActionPlay a;
    a.name = name;
    a.frame = get_setup_float(pj, "frame", 0.0f, 0.0f, FLT_MAX);
    a.mute = get_bool(pj, "mute", false);
    const std::string loop = get_string(pj, "loop", "AUTO");
    a.loop = loop == "ON" ? ActionLoop::On : loop == "OFF" ? ActionLoop::Off : ActionLoop::Auto;
    get_keys(pj, "frame_keys", a.frame_keys);
    layer.action_plays.push_back(std::move(a));
  }
  size_t modifier_at = 0;
  for (const json &mj : get_array(j, "modifiers")) {
    const size_t saved_at = modifier_at++;
    if (!mj.is_object()) {
      g_modifiers_left_out[layer.id].push_back(saved_at);
      continue;
    }
    Modifier m;
    const std::string type = get_string(mj, "type", "MIRROR");
    /* The Mirror modifier was taken out (2026-12-07): an older file's is left out (and anything not known). */
    static const char *const KNOWN[] = {"ARMATURE",     "BOOLEAN",     "MERGE",         "BEVEL",         "RESAMPLE",
                                        "SUBDIVIDE",    "CURVE_DEFORM", "CAGE_DEFORM", "ENVELOPE_DEFORM",
                                        "FOLLOW_DEFORM", "MESH_DEFORM", "VECTOR_DEFORM"};
    if (std::find(std::begin(KNOWN), std::end(KNOWN), type) == std::end(KNOWN)) {
      report(ReportType::Warning, "Left out " + layer.name + "'s " + type + " modifier: Open Animate no longer has it");
      g_modifiers_left_out[layer.id].push_back(saved_at);
      continue;
    }
    /* The Boolean modifier was called Merge at first: files saying MERGE open as Boolean. */
    m.type = type == "ARMATURE"                       ? ModifierType::Armature
             : type == "BOOLEAN" || type == "MERGE" ? ModifierType::Boolean
             : type == "BEVEL"                      ? ModifierType::Bevel
             : type == "RESAMPLE" || type == "SUBDIVIDE" ? ModifierType::Resample
             : type == "CURVE_DEFORM"               ? ModifierType::CurveDeform
             : type == "CAGE_DEFORM"                ? ModifierType::CageDeform
             : type == "ENVELOPE_DEFORM"            ? ModifierType::CurveDeform
             : type == "FOLLOW_DEFORM"              ? ModifierType::FollowDeform
                                                    : ModifierType::MeshDeform;
    m.name = get_string(mj, "name", m.type == ModifierType::Armature ? "Armature"
                                    : m.type == ModifierType::Boolean  ? "Boolean"
                                    : m.type == ModifierType::Bevel    ? "Bevel"
                                    : m.type == ModifierType::Resample ? "Resample"
                                                                 : deform_type_name(m.type));
    /* Resample was called Subdivide: a name it was given by default ("Subdivide", "Subdivide.001") follows. */
    if (m.type == ModifierType::Resample && m.name.rfind("Subdivide", 0) == 0 &&
        (m.name.size() == 9 || (m.name[9] == '.' && m.name.find_first_not_of("0123456789", 10) == std::string::npos)))
    {
      m.name = "Resample" + m.name.substr(9);
    }
    if (modifier_is_deform(m.type)) {
      /* The single Vector Deform of before: Curve, Cage or Mesh Deform by its shape, once all is read. */
      m.deform_legacy = type == "VECTOR_DEFORM";
      m.deform_layer = get_id(mj, "layer");
      m.id = get_id(mj, "id");
      if (m.type == ModifierType::FollowDeform) {
        m.deform_point = get_float2(mj, "point", m.deform_point);
        m.deform_point2 = get_float2(mj, "point2", m.deform_point2);
        m.deform_shift = get_float2(mj, "shift", m.deform_shift);
        m.deform_shift2 = get_float2(mj, "shift2", m.deform_shift2);
        m.deform_show_point = get_bool(mj, "show_point", false);
        m.deform_two = get_bool(mj, "two", false);
        m.deform_rotation = get_bool(mj, "rotation", true);
        m.deform_scale = get_bool(mj, "scale", false);
        get_keys(mj, "shift_keys", m.deform_shift_keys);
        get_keys(mj, "shift2_keys", m.deform_shift2_keys);
        m.deform_point_id = get_id(mj, "point_id");
        m.deform_point2_id = get_id(mj, "point2_id");
      }
      m.deform_shape = get_id(mj, "shape");
      /* Custom weights were taken out 2026-12-08: a deform saved with them follows fully, its point group left on the
       * layer as an ordinary one. */
      m.deform_strength = get_setup_float(mj, "strength", 1.0f, 0.0f, 1.0f);
      get_keys(mj, "strength_keys", m.deform_strength_keys);
      /* Precision is how far a bent line may stray ("tolerance"); files from when it was a spacing
       * ("precision") take the default. */
      m.deform_precision = std::max(0.0f, get_float(mj, "tolerance", m.deform_precision));
      m.deform_stretch = get_bool(mj, "stretch", true);
      m.deform_part_from = get_id(mj, "part_from");
      m.deform_part_to = get_id(mj, "part_to");
      m.deform_resample_self = get_bool(mj, "resample_self", false);
      const std::string limit = get_string(mj, "limit", "NONE");
      m.follow_limit = limit == "SHAPE" ? FollowLimit::Shape : limit == "GROUP" ? FollowLimit::Group : FollowLimit::None;
      m.follow_limit_shape = get_id(mj, "limit_shape");
      m.follow_limit_group = get_string(mj, "limit_group", "");
      m.follow_limit_invert = get_bool(mj, "limit_invert", false);
      m.subdiv_by_length = get_string(mj, "split", "COUNT") != "COUNT";
      m.subdiv_spacing = std::max(1e-4f, get_float(mj, "spacing", m.subdiv_spacing));
      m.subdiv_pieces = std::clamp(get_int(mj, "pieces", m.subdiv_pieces), 1, 256);
      /* Before format 5 Cage Deform had no Envelope method: "ENVELOPE" was Outline's first name. */
      const std::string cage_method = get_string(mj, "cage_method", "MEAN_VALUE");
      if (g_loading_version < 5 && cage_method == "ENVELOPE") {
        m.deform_cage_method = CageMethod::Outline;
      }
      else if (!cage_method_from_id(cage_method, m.deform_cage_method)) {
        m.deform_cage_method = CageMethod::MeanValue;
      }
      if (!mesh_method_from_id(get_string(mj, "mesh_method", "CELLS"), m.deform_mesh_method)) {
        m.deform_mesh_method = MeshMethod::Cells;
      }
      m.deform_smooth = get_bool(mj, "smooth", false);
      m.deform_blend = std::clamp(get_float(mj, "blend", 0.5f), 0.0f, 1.0f);
      m.deform_range = std::clamp(get_float(mj, "range", 1.0f), 0.0f, 1.0f);
      m.deform_falloff = std::clamp(get_float(mj, "falloff", 0.25f), 0.0f, 1.0f);
      /* Blended was called Weighted until 2026-11-03. */
      const std::string envelope_method = get_string(mj, "envelope_method", "STANDARD");
      if (envelope_method == "WEIGHTED") {
        m.deform_envelope_method = EnvelopeMethod::Blended;
      }
      else if (!envelope_method_from_id(envelope_method, m.deform_envelope_method)) {
        m.deform_envelope_method = EnvelopeMethod::Standard;
      }
      m.deform_pre_blend = std::max(get_float(mj, "pre_blend", 0.0f), 0.0f);
      m.deform_post_blend = get_float(mj, "post_blend", 0.0f);
      if (!curve_method_from_id(get_string(mj, "curve_method", "SMOOTH"), m.deform_curve_method)) {
        m.deform_curve_method = CurveMethod::Smooth;
      }
      m.deform_even_spacing = get_bool(mj, "even_spacing", false);
      /* Influence's Capsule (and its sizes) was taken out 2026-12-08: a deform saved with it reaches everywhere. */
      /* Envelope Deform, a modifier of its own until 2026-11-03: Curve Deform on an open line, Cage Deform on a
       * closed shape, either with the Envelope method and every setting it had (vector_deform_resolve_legacy picks
       * which once all is read). */
      if (type == "ENVELOPE_DEFORM") {
        m.deform_curve_method = CurveMethod::Envelope;
        m.deform_cage_method = CageMethod::Envelope;
        m.deform_legacy = true;
      }
    }
    if (m.type == ModifierType::Resample) {
      m.subdiv_by_length = get_string(mj, "split", "LENGTH") != "COUNT";
      m.subdiv_spacing = std::max(1e-4f, get_float(mj, "spacing", m.subdiv_spacing));
      m.subdiv_render_spacing = std::max(0.0f, get_float(mj, "render_spacing", 0.0f));
      m.subdiv_pieces = std::clamp(get_int(mj, "pieces", m.subdiv_pieces), 1, 256);
      m.subdiv_max_pieces = std::clamp(get_int(mj, "max_pieces", m.subdiv_max_pieces), 1, 256);
      m.subdiv_from_bones = get_string(mj, "weights", "BLEND") == "BONES";
      m.subdiv_preserve_volume = get_bool(mj, "preserve_volume", true);
      m.subdiv_group = get_string(mj, "group", "");
    }
    if (m.type == ModifierType::Bevel) {
      const std::string limit = get_string(mj, "limit", "ANGLE");
      m.bevel_limit = limit == "GROUP" ? BevelLimit::Group : limit == "NONE" ? BevelLimit::None : BevelLimit::Angle;
      const std::string width = get_string(mj, "width_type", "OFFSET");
      m.bevel_width = width == "WIDTH"     ? BevelWidth::Width
                      : width == "DEPTH"   ? BevelWidth::Depth
                      : width == "PERCENT" ? BevelWidth::Percent
                                           : BevelWidth::Offset;
      m.bevel_angle = std::clamp(get_float(mj, "angle", m.bevel_angle), 0.0f, 3.1415927f);
      m.bevel_group = get_string(mj, "group", "");
      m.bevel_amount = get_setup_float(mj, "amount", m.bevel_amount, 0.0f, FLT_MAX);
      get_keys(mj, "amount_keys", m.bevel_amount_keys);
      m.bevel_profile = std::clamp(get_float(mj, "profile", m.bevel_profile), 0.0f, 1.0f);
      m.bevel_clamp = get_bool(mj, "clamp", true);
    }
    /* Its old default name ("Merge", "Merge.001") goes with it. */
    if (type == "MERGE" && m.name.rfind("Merge", 0) == 0 &&
        (m.name.size() == 5 || (m.name.size() == 9 && m.name[5] == '.')))
    {
      m.name = "Boolean" + m.name.substr(5);
    }
    /* Files from before the one eye kept the viewport's and the render's apart: the viewport's is what was seen. */
    m.show = get_bool(mj, "show", get_bool(mj, "show_viewport", true));
    m.show_points = get_bool(mj, "show_points", false);
    m.show_mesh = get_bool(mj, "show_mesh", false);
    m.show_expanded = get_bool(mj, "show_expanded", true);
    if (m.type == ModifierType::Boolean) {
      const auto ids = [](const json &arr) {
        std::vector<uint64_t> out;
        if (arr.is_array()) {
          for (const json &v : arr) {
            if (v.is_number_unsigned() || v.is_number_integer()) {
              out.push_back(v.get<uint64_t>());
            }
          }
        }
        return out;
      };
      m.merge_shapes = ids(get_or(mj, "shapes", json::array()));
      /* Until 2026-12-08 one Operation and Smoothing (and its keys) went for every target: each takes them. */
      ShapeOp old_op = ShapeOp::Union;
      shape_op_from_id(get_string(mj, "operation", "UNION"), &old_op);
      const float old_smoothing = get_float(mj, "smoothing", 0.0f);
      Channel<float> old_keys = Channel<float>::by_hand();
      get_keys(mj, "smoothing_keys", old_keys);
      for (const json &tj : get_array(mj, "targets")) {
        if (tj.is_object() && tj.contains("layer") && tj["layer"].is_number()) {
          MergeTarget t;
          t.layer = tj["layer"].get<uint64_t>();
          t.shapes = ids(get_or(tj, "shapes", json::array()));
          t.op = old_op;
          if (!shape_op_from_id(get_string(tj, "operation", ""), &t.op)) {
            t.op = old_op;
          }
          t.smoothing = get_setup_float(tj, "smoothing", old_smoothing, 0.0f, SHAPE_SMOOTHING_MAX);
          t.smoothing_keys = old_keys;
          if (tj.contains("smoothing_keys") || tj.contains("smoothing_keys_actions")) {
            t.smoothing_keys = Channel<float>::by_hand();
            get_keys(tj, "smoothing_keys", t.smoothing_keys);
          }
          t.show = get_bool(tj, "show", true);
          t.use_parent_line = get_bool(tj, "use_parent_line", true);
          m.merge_targets.push_back(std::move(t));
        }
      }
      /* Corners Only (the layer's shapes only growing the rounded corners where they met the others) was taken out
       * 2026-12-08: a Boolean on each of a fill layer and an outline layer gives the corners alike. One saved with it
       * opens as a plain Boolean. */
    }
    layer.modifiers.push_back(std::move(m));
  }
  for (const json &bj : get_array(j, "bones")) {
    if (!bj.is_object()) {
      continue;
    }
    Bone b;
    b.id = get_id(bj, "id");
    if (b.id == 0) {
      continue;
    }
    b.name = get_string(bj, "name", "Bone");
    b.parent = get_id(bj, "parent");
    b.position = get_float2(bj, "position", {});
    b.angle = get_float(bj, "angle", 0.0f);
    b.setup_position = get_float2(bj, "setup_position", b.position);
    b.setup_angle = get_float(bj, "setup_angle", b.angle);
    b.length = std::max(0.0f, get_float(bj, "length", 0.5f));
    if (auto it = bj.find("scale"); it == bj.end() || !value_from_json(*it, &b.scale)) {
      b.scale = {1.0f, 1.0f};
    }
    b.strength = std::max(0.0f, get_float(bj, "strength", 1.0f));
    b.color_set = std::max(0, bone_color_set_from_identifier(get_or(bj, "color_set", std::string("DEFAULT"))));
    if (const json shades = get_or(bj, "custom_colors", json()); shades.is_array() && shades.size() == 3) {
      for (size_t k = 0; k < 3; k++) {
        if (shades[k].is_array() && shades[k].size() >= 3 && shades[k][0].is_number() && shades[k][1].is_number() &&
            shades[k][2].is_number())
        {
          b.custom_colors[k] = {shades[k][0].get<float>(), shades[k][1].get<float>(), shades[k][2].get<float>(), 1.0f};
        }
      }
    }
    b.connected = bj.contains("connected") && bj["connected"].is_boolean() && bj["connected"].get<bool>();
    b.inherit_rotation = get_bool(bj, "inherit_rotation", true);
    /* Files from before ride a controller's box, which carried nothing. */
    b.follow_knob = get_bool(bj, "follow_knob", false);
    if (const auto it = bj.find("swap"); it != bj.end() && it->is_array() && it->size() == 2 &&
        (*it)[0].is_number_unsigned() && (*it)[1].is_number_unsigned())
    {
      b.swap_layer = (*it)[0].get<uint64_t>();
      b.swap_bone = (*it)[1].get<uint64_t>();
    }
    if (const auto it = bj.find("outer_parent"); it != bj.end() && it->is_array() && it->size() == 2 &&
        (*it)[0].is_number_unsigned() && (*it)[1].is_number_unsigned())
    {
      b.outer_layer = (*it)[0].get<uint64_t>();
      b.outer_bone = (*it)[1].get<uint64_t>();
      if (const auto f = bj.find("outer_setup"); f != bj.end() && f->is_array() && f->size() == 6 &&
          std::all_of(f->begin(), f->end(), [](const nlohmann::json &v) { return v.is_number(); }))
      {
        Transform2D t{(*f)[0].get<float>(), (*f)[1].get<float>(), (*f)[2].get<float>(),
                      (*f)[3].get<float>(), (*f)[4].get<float>(), (*f)[5].get<float>()};
        if (std::isfinite(t.a) && std::isfinite(t.b) && std::isfinite(t.c) && std::isfinite(t.d) && std::isfinite(t.tx) &&
            std::isfinite(t.ty) && frame_size(t) > 1e-9f)
        {
          b.outer_setup = b.outer_pose = b.outer_carry = t;
        }
      }
    }
    b.local_location = get_bool(bj, "local_location", true);
    if (const auto it = bj.find("inherit_scale"); it != bj.end() && it->is_string()) {
      const std::string s = it->get<std::string>();
      b.inherit_scale = s == "STRETCH" ? InheritScale::Stretch : s == "UNIFORM" ? InheritScale::Uniform : s == "NONE" ? InheritScale::None : InheritScale::Full;
    }
    b.selected = get_bool(bj, "selected", false);
    b.select_head = get_bool(bj, "select_head", false);
    b.select_tail = get_bool(bj, "select_tail", false);
    get_keys(bj, "position_keys", b.position_keys);
    get_keys(bj, "angle_keys", b.angle_keys);
    get_keys(bj, "scale_keys", b.scale_keys);
    /* Files from before it was kept: a bone's size at rest was its key on frame 0, or its size while unkeyed. */
    if (auto it = bj.find("setup_scale"); it == bj.end() || !value_from_json(*it, &b.setup_scale)) {
      b.setup_scale = b.scale_keys.animated() ? b.scale_keys.evaluate(0) : b.scale;
    }
    b.depth = get_setup_float(bj, "depth", 1.0f, 1e-4f, FLT_MAX);
    get_keys(bj, "depth_keys", b.depth_keys);
    bool bent = false;
    bone_curve_channels(b, [&](std::string_view name, float &value, Channel<float> &keys) {
      value = get_float(bj, std::string(name).c_str(), bone_curve_channel_default(name));
      get_keys(bj, (std::string(name) + "_keys").c_str(), keys);
      bent = bent || value != bone_curve_channel_default(name) || keys_kept(keys);
    });
    /* Before Bendy Bones was a setting every regular bone bent: those bent or keyed keep it. */
    b.bendy = g_loading_version < 10 ? bent : get_bool(bj, "bendy", false);
    b.keep_end_distance = get_bool(bj, "end_distance", false);
    const std::string shape = get_or(bj, "shape", std::string());
    b.shape = shape == "CUSTOM" ? BoneShape::Custom : BoneShape::None;
    /* Files from before keep pins as a shape: they are the Pin type now, drawn the same. */
    if (shape == "PIN" || get_or(bj, "type", std::string()) == "PIN") {
      b.type = BoneType::Pin;
    }
    b.pin_size = std::clamp(get_float(bj, "pin_size", 1.0f), 0.1f, 20.0f);
    b.shape_layer = get_or(bj, "shape_layer", uint64_t(0));
    b.full_turn = get_bool(bj, "full_turn", false);
    if (const json drives = get_or(bj, "drive_actions", json()); drives.is_object()) {
      for (size_t row = 0; row < b.drive_actions.size(); row++) {
        const json sides = drives.value(bone_drive_id(BoneDrive(row + 1)), json());
        for (size_t side = 0; sides.is_array() && side < 2 && side < sides.size(); side++) {
          b.drive_actions[row][side] = sides[side].is_string() ? sides[side].get<std::string>() : std::string();
        }
      }
    }
    b.slide_loop = get_bool(bj, "slide_loop", false);
    b.slide_repeat = get_float(bj, "slide_repeat", 1.0f);
    b.slide_repeat = std::isfinite(b.slide_repeat) ? std::clamp(b.slide_repeat, 1e-3f, 1e6f) : 1.0f;
    b.drive_rows = uint8_t(std::clamp(get_or(bj, "drive_rows", 1), 0, (1 << BONE_DRIVES) - 1));
    if (get_or(bj, "type", std::string()) == "CONTROLLER_2D") {
      b.type = BoneType::Controller2D;
      if (const json actions = get_or(bj, "controller_actions", json()); actions.is_object()) {
        for (int side = 0; side < CONTROLLER_SIDES; side++) {
          b.controller_actions[side] = get_or(actions, controller_side_id(side), std::string());
        }
      }
      b.controller_frame_size = std::max(get_float(bj, "controller_frame_size", b.controller_frame_size), 1e-6f);
      b.controller_size_auto = get_bool(bj, "controller_size_auto", true);
      b.controller_box_angle = get_float(bj, "controller_box_angle", 0.0f);
      /* Knob Stays in Place was saved under its first name. */
      b.controller_knob_independent = get_bool(bj, "controller_knob_independent", get_bool(bj, "controller_knob_stays", false));
      b.controller_contain_knob = get_bool(bj, "controller_contain_knob", true);
      {
        const std::string show = get_string(bj, "controller_box_show");
        b.controller_box_show = show == "SELECTED" ? ControllerBoxShow::Selected :
                                show == "NEVER"    ? ControllerBoxShow::Never :
                                                     ControllerBoxShow::Always;
      }
      b.controller_knob_parent = get_or(bj, "controller_knob_parent", uint64_t(0));
      for (const json &sj : get_array(bj, "controller_spots")) {
        const json at = get_or(sj, "at", json());
        if (sj.is_object() && at.is_array() && at.size() == 2 && at[0].is_number() && at[1].is_number()) {
          b.controller_spots.push_back({get_or(sj, "name", std::string("Spot")), {at[0].get<float>(), at[1].get<float>()}});
        }
      }
    }
    for (const json &c : get_array(bj, "collections")) {
      if (c.is_number_unsigned()) {
        b.collections.push_back(c.get<uint64_t>());
      }
    }
    for (const json &cj : get_array(bj, "constraints")) {
      if (!cj.is_object()) {
        continue;
      }
      BoneConstraint c;
      if (!bone_constraint_from_identifier(get_string(cj, "type"), &c.type)) {
        continue;
      }
      /* Saved before the bone's one Weight, each channel had its own (Position's 0 by default). */
      struct OldWeight {
        float weight = 1.0f;
        Channel<float> keys = Channel<float>::by_hand();
      };
      std::map<const BoneSpring *, OldWeight> old_weight;
      const auto spring = [&](const char *name, BoneSpring &s) {
        auto it = cj.find(name);
        if (it == cj.end() || !it->is_object()) {
          return;
        }
        OldWeight &ow = old_weight[&s];
        s.enabled = get_bool(*it, "enabled", s.enabled);
        get_keys(*it, "settle_speed_keys", s.settle_speed_keys);
        get_keys(*it, "bounce_keys", s.bounce_keys);
        get_keys(*it, "weight_keys", ow.keys);
        get_keys(*it, "inertia_keys", s.inertia_keys);
        get_keys(*it, "stretch_keys", s.stretch_keys);
        get_keys(*it, "limit_keys", s.limit_keys);
        if (it->contains("torque")) {
          /* Saved before Weight: Torque bent a bone half as far. */
          ow.weight = get_float(*it, "torque", 2.0f) / 2.0f;
          if (it->contains("spring") && !it->contains("settle_speed")) {
            /* Saved with Spring, Damping and Weight (scaled by 89 and 7.5 a second): the
             * same spring as Settle Speed and Bounce, and the same bend from gravity. */
            const float mass = std::max(0.01f, get_float(*it, "weight", 2.0f));
            const float omega2 = std::max(1e-3f, 89.0f * get_float(*it, "spring", 2.0f) / mass);
            const float decay = 7.5f * get_float(*it, "damping", 1.0f) / mass / 2.0f;
            const float zeta = decay / std::sqrt(omega2);
            s.settle_speed = decay / 8.0f;
            s.bounce = zeta >= 1.0f ? 0.0f : std::exp(-zeta * PI / std::sqrt(1.0f - zeta * zeta));
            ow.weight *= 5.0f / mass / omega2 / 0.028f;
          }
        }
        else {
          ow.weight = get_setup_float(*it, "weight", ow.weight, 0.0f, FLT_MAX);
        }
        s.settle_speed = get_setup_float(*it, "settle_speed", s.settle_speed, 0.05f, 20.0f);
        s.bounce = get_setup_float(*it, "bounce", s.bounce, 0.0f, 0.9f);
        s.inertia = get_setup_float(*it, "inertia", s.inertia, 0.0f, FLT_MAX);
        s.stretch = get_setup_float(*it, "stretch", s.stretch, 0.0f, FLT_MAX);
        /* Saved before Use Limit: a limit of 0 was none. */
        const float limit = get_float(*it, "limit", s.limit);
        s.use_limit = get_bool(*it, "use_limit", limit > 0.0f);
        if (limit > 0.0f || it->contains("limit_keys_actions")) {
          s.limit = get_setup_float(*it, "limit", s.limit, 1e-4f, FLT_MAX);
        }
        if (it->contains("use_squash_limit")) {
          s.use_squash_limit = get_bool(*it, "use_squash_limit", false);
          s.squash_limit = get_setup_float(*it, "squash_limit", s.squash_limit, 1e-4f, 0.9f);
          get_keys(*it, "squash_limit_keys", s.squash_limit_keys);
        }
        else {
          /* Saved before Max Squash: the one limit held both ways. */
          s.use_squash_limit = s.use_limit;
          s.squash_limit = std::min(s.limit, 0.9f);
          s.squash_limit_keys = s.limit_keys;
        }
      };
      c.name = get_string(cj, "name", bone_constraint_name(c.type));
      c.enabled = get_bool(cj, "enabled", true);
      c.expanded = get_bool(cj, "expanded", true);
      c.influence = get_setup_float(cj, "influence", 1.0f, 0.0f, 1.0f);
      if (cj.contains("min_turn") || cj.contains("max_turn")) {
        c.min_angle = get_float(cj, "min_turn", c.min_angle);
        c.max_angle = get_float(cj, "max_turn", c.max_angle);
      }
      else if (cj.contains("min_angle") || cj.contains("max_angle")) {
        /* Saved as angles in the parent's space: now turns from the setup angle. */
        c.min_angle = get_float(cj, "min_angle", c.min_angle + b.setup_angle) - b.setup_angle;
        c.max_angle = get_float(cj, "max_angle", c.max_angle + b.setup_angle) - b.setup_angle;
      }
      c.amount = get_float(cj, "amount", c.amount);
      c.target = get_id(cj, "target");
      c.factor = get_float(cj, "factor", c.factor);
      bone_space_from_identifier(get_string(cj, "target_space", "WORLD"), &c.target_space);
      bone_space_from_identifier(get_string(cj, "owner_space", "WORLD"), &c.owner_space);
      c.use_x = get_bool(cj, "use_x", true);
      c.use_y = get_bool(cj, "use_y", true);
      c.invert_x = get_bool(cj, "invert_x", false);
      c.invert_y = get_bool(cj, "invert_y", false);
      c.invert = get_bool(cj, "invert", false);
      c.mix_add = get_bool(cj, "mix_add", false);
      c.use_offset = get_bool(cj, "use_offset", false);
      c.use_add = get_bool(cj, "use_add", false);
      c.power = std::clamp(get_float(cj, "power", 1.0f), -10.0f, 10.0f);
      c.make_uniform = get_bool(cj, "make_uniform", false);
      c.head_tail = std::clamp(get_float(cj, "head_tail", 0.0f), 0.0f, 1.0f);
      c.delay = std::max(0, get_int(cj, "delay", 0));
      c.ik_head = get_bool(cj, "ik_head", false);
      c.keep_angle = get_bool(cj, "keep_angle", true);
      c.soft = get_bool(cj, "soft", true);
      c.pin = get_float(cj, "pin", IK_PIN_NONE);
      c.shape_layer = get_id(cj, "shape_layer");
      c.shape_id = get_id(cj, "shape");
      c.follow_layer = get_id(cj, "follow_layer");
      c.follow_modifier = get_id(cj, "follow_modifier");
      c.follow_point = get_float2(cj, "follow_point", c.follow_point);
      c.follow_rest = get_float2(cj, "follow_rest", c.follow_rest);
      c.follow_show = get_bool(cj, "follow_show", false);
      c.follow_two = get_bool(cj, "follow_two", false);
      c.follow_point2 = get_float2(cj, "follow_point2", c.follow_point2);
      c.follow_rest2 = get_float2(cj, "follow_rest2", c.follow_rest2);
      c.follow_rotation = get_bool(cj, "follow_rotation", true);
      /* Before one point could turn, Rotation was saved on with nothing to do: such a bone stays still. */
      if (!c.follow_two && !cj.contains("follow_scale_mode")) {
        c.follow_rotation = false;
      }
      c.follow_scale = get_bool(cj, "follow_scale", false);
      c.follow_shift = get_float2(cj, "follow_shift", c.follow_shift);
      c.follow_shift2 = get_float2(cj, "follow_shift2", c.follow_shift2);
      get_keys(cj, "follow_shift_keys", c.follow_shift_keys);
      get_keys(cj, "follow_shift2_keys", c.follow_shift2_keys);
      c.follow_point_id = get_id(cj, "follow_point_id");
      c.follow_point2_id = get_id(cj, "follow_point2_id");
      c.follow_three = c.follow_two && get_bool(cj, "follow_three", false);
      c.follow_point3 = get_float2(cj, "follow_point3", c.follow_point3);
      c.follow_rest3 = get_float2(cj, "follow_rest3", c.follow_rest3);
      c.follow_shift3 = get_float2(cj, "follow_shift3", c.follow_shift3);
      get_keys(cj, "follow_shift3_keys", c.follow_shift3_keys);
      c.follow_point3_id = get_id(cj, "follow_point3_id");
      c.follow_scale_mode =
          get_string(cj, "follow_scale_mode", "UNIFORM") == "ALONG_LINE" ? FollowScaleMode::AlongLine : FollowScaleMode::Uniform;
      c.follow_volume = get_float(cj, "follow_volume", 1.0f);
      c.shape_fit = get_string(cj, "fit", "WHOLE") == "CENTER" ? ShapeFit::Center : ShapeFit::Whole;
      c.fit_layer = get_id(cj, "fit_layer");
      c.overlap = std::clamp(get_float(cj, "overlap", 0.0f), 0.0f, 1.0f);
      c.softness = std::max(0.0f, get_float(cj, "softness", 0.0f));
      c.affect_transform = get_bool(cj, "affect_transform", true);
      c.child_position = get_bool(cj, "child_position", true);
      c.child_rotation = get_bool(cj, "child_rotation", true);
      c.child_scale = get_bool(cj, "child_scale", true);
      /* Saved with one Own Gravity & Wind for both. */
      const bool own_forces = get_bool(cj, "own_forces", false);
      c.own_gravity = get_bool(cj, "own_gravity", own_forces);
      c.own_wind = get_bool(cj, "own_wind", own_forces);
      c.wind_catch = get_setup_float(cj, "wind_catch", 1.0f, 0.0f, 1e6f);
      get_keys(cj, "wind_catch_keys", c.wind_catch_keys);
      c.push_position = get_setup_float(cj, "push_position", 1.0f, -1e6f, 1e6f);
      get_keys(cj, "push_position_keys", c.push_position_keys);
      c.push_rotation = get_setup_float(cj, "push_rotation", 1.0f, -1e6f, 1e6f);
      get_keys(cj, "push_rotation_keys", c.push_rotation_keys);
      c.gravity = get_float(cj, "gravity", 0.0f);
      c.wind = get_float(cj, "wind", 0.0f);
      c.wind_direction = get_float(cj, "wind_direction", 0.0f);
      c.wind_gusts = get_setup_float(cj, "wind_gusts", 0.0f, 0.0f, 1e6f);
      c.wind_gust_speed = get_setup_float(cj, "wind_gust_speed", 1.0f, 0.05f, 1e6f);
      c.wind_turbulence = get_setup_float(cj, "wind_turbulence", 0.0f, 0.0f, 1e6f);
      /* Older files: it had its own if they were ticked. */
      const bool own_set = get_bool(cj, "own_forces_set", own_forces);
      c.own_gravity_set = get_bool(cj, "own_gravity_set", own_set);
      c.own_wind_set = get_bool(cj, "own_wind_set", own_set);
      spring("angle_spring", c.angle_spring);
      spring("position_spring", c.position_spring);
      spring("scale_spring", c.scale_spring);
      if (cj.contains("weight")) {
        c.weight = get_setup_float(cj, "weight", 1.0f, 0.0f, FLT_MAX);
        get_keys(cj, "weight_keys", c.weight_keys);
      }
      else if (c.type == BoneConstraintType::Dynamics) {
        /* The Weight of the channel that mattered most: Angle's, else the first one on. */
        const BoneSpring *from = &c.angle_spring;
        for (const BoneSpring *s : {&c.angle_spring, &c.scale_spring, &c.position_spring}) {
          if (s->enabled) {
            from = s;
            break;
          }
        }
        if (const auto it = old_weight.find(from); it != old_weight.end()) {
          c.weight = it->second.weight;
          c.weight_keys = it->second.keys;
        }
      }
      get_keys(cj, "influence_keys", c.influence_keys);
      get_keys(cj, "pin_keys", c.pin_keys);
      /* (Older files' bent IK paths, "bend_keys", are left out: their stretches open straight.) */
      get_keys(cj, "path_keys", c.path_keys);
      get_keys(cj, "gravity_keys", c.gravity_keys);
      get_keys(cj, "wind_keys", c.wind_keys);
      get_keys(cj, "wind_direction_keys", c.wind_direction_keys);
      get_keys(cj, "wind_gusts_keys", c.wind_gusts_keys);
      get_keys(cj, "wind_gust_speed_keys", c.wind_gust_speed_keys);
      get_keys(cj, "wind_turbulence_keys", c.wind_turbulence_keys);
      /* Saved as Copy Angle, Copy Position or the old Copy Scale (before 2026-12-08): set up to do as they did.
       * Copy Position saved before it could go to its target copied the target's move. */
      const bool copy = c.type == BoneConstraintType::CopyRotation || c.type == BoneConstraintType::CopyLocation ||
                        c.type == BoneConstraintType::CopyScale;
      if (copy && !cj.contains("target_space")) {
        bone_constraint_copy_as_old(c, get_bool(cj, "follow_move", true));
      }
      b.constraints.push_back(std::move(c));
    }
    layer.next_bone_id = std::max(layer.next_bone_id, b.id + 1);
    layer.bones.push_back(std::move(b));
  }
  layer.next_bone_id = std::max<uint64_t>(layer.next_bone_id, get_id(j, "next_bone_id"));
  layer.active_bone = get_id(j, "active_bone");
  std::map<uint64_t, uint64_t> old_map;
  for (const json &cj : get_array(j, "bone_collections")) {
    if (!cj.is_object()) {
      continue;
    }
    BoneCollection c;
    c.id = get_id(cj, "id");
    if (g_old_collections_file) {
      const uint64_t to = old_collection_id(get_string(cj, "name", "Collection"));
      old_map[c.id] = to;
      if (c.id == get_id(j, "active_collection")) {
        layer.active_collection = to;
      }
      c.id = to;
    }
    c.visible = get_bool(cj, "visible", true);
    c.solo = get_bool(cj, "solo", false);
    if (!bone_collection_find(layer, c.id)) {
      layer.bone_collections.push_back(std::move(c));
    }
  }
  if (!g_old_collections_file) {
    layer.active_collection = get_id(j, "active_collection");
  }
  for (const json &c : get_array(j, "collections")) {
    if (c.is_number_unsigned()) {
      layer.collections.push_back(c.get<uint64_t>());
    }
  }
  if (const json all = get_or(j, "all_bones", json()); all.is_object()) {
    layer.all_bones_visible = get_bool(all, "visible", true);
    layer.all_bones_solo = get_bool(all, "solo", false);
  }
  /* Files saved while collections replaced Editable in Bone Group: a drawing in one is editable. */
  if (!j.contains("edit_with_bones") && !layer.collections.empty()) {
    layer.edit_with_bones = true;
  }
  if (g_old_collections_file) {
    /* Its own, in the bone layer around it; its bones', in its own. */
    old_collections_map(layer.collections, g_old_collection_maps.empty() ? nullptr : &g_old_collection_maps.back());
    for (Bone &b : layer.bones) {
      old_collections_map(b.collections, &old_map);
    }
  }
  get_keys(j, "position_keys", layer.position_keys);
  get_keys(j, "rotation_keys", layer.rotation_keys);
  get_keys(j, "scale_keys", layer.scale_keys);
  get_keys(j, "shear_keys", layer.shear_keys);
  get_keys(j, "opacity_keys", layer.opacity_keys);
  get_keys(j, "visible_keys", layer.visible_keys);
  layer.draw_order = float(get_int(j, "draw_order", 0));
  layer.clip_to_below = get_bool(j, "clip_to_below", false);
  layer.clip_exclude_strokes = get_bool(j, "clip_exclude_strokes", false);
  layer.clip_show = get_bool(j, "clip_show", true);
  get_keys(j, "draw_order_keys", layer.draw_order_keys);
  if (layer.type == LayerType::Switch) {
    layer.switch_value = float(get_int(j, "switch", 0));
    if (const auto it = j.find("switch_link"); it != j.end() && it->is_number_unsigned()) {
      layer.switch_link = it->get<uint64_t>();
    }
    layer.switch_own = get_or(j, "switch_own", uint64_t(0));
    layer.switch_link_off = get_bool(j, "switch_link_off", false);
    get_keys(j, "switch_keys", layer.switch_keys);
  }
  const auto read_step = [](auto &&self, const json &sj, MaskStep &m) -> void {
    m.name = get_string(sj, "name");
    m.global = get_id(sj, "global");
    m.group = get_bool(sj, "group", false);
    m.whole = get_bool(sj, "whole", false);
    for (const json &cj : get_array(sj, "children")) {
      if (cj.is_object()) {
        MaskStep child;
        if (!mask_mode_from_identifier(get_string(cj, "mode", "ADD"), &child.mode)) {
          child.mode = MaskMode::Add;
        }
        child.invert = get_bool(cj, "invert", false);
        child.show_expanded = get_bool(cj, "show_expanded", false);
        self(self, cj, child);
        m.children.push_back(std::move(child));
      }
    }
    m.grow = std::clamp(get_float(sj, "grow", get_bool(sj, "expand", false) ? 1.0f : 0.0f), -64.0f, 64.0f);
    m.fills_only = get_bool(sj, "fills_only", false);
    m.strokes_only = !m.fills_only && get_bool(sj, "strokes_only", false);
    m.inside_stroke = get_bool(sj, "inside_stroke", false);
    m.under = !m.inside_stroke && get_bool(sj, "under", false);
    m.hidden_masks = get_bool(sj, "hidden_masks", true);
    m.muted = get_bool(sj, "muted", false);
    m.filled = get_bool(sj, "filled", false);
    if (!mask_extend_from_identifier(get_string(sj, "extend", "NONE"), &m.extend)) {
      m.extend = MaskExtend::None;
    }
    /* Files from before it: Union, which every step was. */
    if (!mask_combine_from_identifier(get_string(sj, "combine", "UNION"), &m.combine)) {
      m.combine = MaskCombine::Union;
    }
    for (const json &id : get_array(sj, "layers")) {
      if (id.is_number_unsigned() || id.is_number_integer()) {
        m.layers.push_back(id.get<uint64_t>());
      }
    }
  };
  for (const json &mj : get_array(j, "masks")) {
    if (!mj.is_object()) {
      continue;
    }
    MaskCuts cuts = MaskCuts::All;
    /* Lines Only came before Cuts. */
    if (!mask_cuts_from_identifier(get_string(mj, "cuts", get_bool(mj, "lines_only", false) ? "LINES" : "ALL"), &cuts)) {
      cuts = MaskCuts::All;
    }
    if (mj.contains("steps")) {
      LayerMask card;
      card.name = get_string(mj, "name");
      if (!mask_kind_from_identifier(get_string(mj, "kind", "SHAPE"), &card.kind)) {
        card.kind = MaskKind::Shape;
      }
      /* Files from before the two kinds: a raster or media layer's masks were drawn by the masking layers' shapes,
       * which their alpha is, near enough. */
      if (!layer_takes_shape_masks(layer)) {
        card.kind = MaskKind::Alpha;
      }
      card.start_shown = get_string(mj, "start", "EVERYTHING") == "EVERYTHING";
      card.enabled = get_bool(mj, "enabled", true);
      card.render = get_bool(mj, "render", true);
      card.cuts = cuts;
      card.end_lines = get_bool(mj, "end_lines", false);
      card.end_lines_flat = get_bool(mj, "end_lines_flat", false);
      card.line_reach = get_setup_float(mj, "line_reach", 0.0f, -2.0f, 2.0f);
      get_keys(mj, "line_reach_keys", card.line_reach_keys);
      card.show_expanded = get_bool(mj, "show_expanded", true);
      card.follow_order = get_bool(mj, "follow_order", false);
      for (const json &sj : get_array(mj, "steps")) {
        if (!sj.is_object()) {
          continue;
        }
        MaskStep step;
        if (!mask_mode_from_identifier(get_string(sj, "mode", "ADD"), &step.mode)) {
          step.mode = MaskMode::Add;
        }
        step.invert = get_bool(sj, "invert", false);
        step.show_expanded = get_bool(sj, "show_expanded", false);
        read_step(read_step, sj, step);
        card.steps.push_back(std::move(step));
      }
      layer.masks.push_back(std::move(card));
      continue;
    }
    /* A row from before cards: its step and card settings, made a card once every row is in. */
    OldMaskRows &old = g_old_rows[layer.id];
    OldMaskRow row;
    row.step.invert = get_bool(mj, "invert", false);
    /* Older modes (Intersect, Difference) and files from before mask rows (Inside/Outside masks that
     * all had to hold), as rows that say so. */
    if (!mask_step_from_old_mode(get_string(mj, "mode", ""), get_bool(mj, "outside", false), old.rows.empty(),
                                 &row.step)) {
      row.step.mode = MaskMode::Add;
    }
    read_step(read_step, mj, row.step);
    row.enabled = get_bool(mj, "enabled", true);
    row.render = get_bool(mj, "render", true);
    row.cuts = cuts;
    row.end_lines = get_bool(mj, "end_lines", false);
    row.end_lines_flat = get_bool(mj, "end_lines_flat", false);
    row.line_reach = get_setup_float(mj, "line_reach", 0.0f, -2.0f, 2.0f);
    get_keys(mj, "line_reach_keys", row.line_reach_keys);
    row.show_expanded = get_bool(mj, "show_expanded", true);
    old.rows.push_back(std::move(row));
  }
  layer_masks_order(layer.masks);
  if (const std::string start = get_string(j, "mask_start"); !start.empty()) {
    OldMaskRows &old = g_old_rows[layer.id];
    old.start_saved = true;
    old.start = start == "EVERYTHING";
  }
  /* Files from before masks named layers: the masking group modes, turned into masks below. */
  if (j.contains("mask_mode") || j.contains("group_mask")) {
    g_old_masks[layer.id] = {get_string(j, "mask_mode", "MASKED"), get_string(j, "group_mask", "NONE")};
  }
  /* Files from before the two options were each mask's: the mask layer's, given to the masks
   * naming it (below). */
  if (get_bool(j, "mask_expand", false) || get_bool(j, "mask_exclude_strokes", false)) {
    g_old_mask_options[layer.id] = {get_bool(j, "mask_expand", false), get_bool(j, "mask_exclude_strokes", false)};
  }
  layer.reference_source = get_id(j, "reference_source");
  if (auto it = j.find("reference"); it != j.end() && layer.reference_source != 0) {
    layer.reference = reference_from_json(*it);
  }
  if (auto it = j.find("drawing"); it != j.end() && layer.has_shapes()) {
    if (auto ready = g_ready_drawings.find(&*it); ready != g_ready_drawings.end()) {
      layer.drawing = std::move(ready->second);
    }
    else {
      layer.drawing = drawing_from_json(*it);
    }
  }
  if (auto it = j.find("gradient"); it != j.end() && it->is_object() && layer.type == LayerType::Vector &&
                                    !layer.is_reference())
  {
    GradientSettings &g = layer.gradient;
    g.on = true;
    gradient_type_from_identifier(get_string(*it, "type").c_str(), &g.type);
    gradient_ends_from_identifier(get_string(*it, "ends").c_str(), &g.ends);
    gradient_mix_from_identifier(get_string(*it, "mix").c_str(), &g.mix);
    g.squash = get_float(*it, "squash", 1.0f);
    g.squash = std::isfinite(g.squash) ? std::clamp(g.squash, 0.01f, 100.0f) : 1.0f;
    if (auto stops = it->find("stops"); stops != it->end() && stops->is_array()) {
      for (const json &sj : *stops) {
        if (!sj.is_object()) {
          continue;
        }
        GradientStop stop;
        stop.point = get_id(sj, "point");
        stop.color = get_color(sj, "color", stop.color);
        stop.midpoint = std::clamp(get_float(sj, "midpoint", 0.5f), 0.02f, 0.98f);
        gradient_falloff_from_identifier(get_string(sj, "falloff").c_str(), &stop.falloff);
        g.stops.push_back(stop);
      }
    }
    /* A file edited by hand or by a script that broke it opens as a working gradient. */
    gradient_layer_repair(layer);
  }
  if (auto it = j.find("raster"); it != j.end() && it->is_object() && layer.is_raster()) {
    raster_from_json(*it, layer.raster);
  }
  if (get_bool(j, "frame_by_frame", false) && (layer.type == LayerType::Vector || layer.is_raster() || layer.type == LayerType::Group)) {
    layer.frame_by_frame = true;
    layer.key_whole_drawing = false;
    layer.frame_next_id = std::clamp(get_int(j, "frame_next_id", 1), 1, FRAME_DRAWING_LAST);
    layer.frame_step = std::clamp(get_int(j, "frame_step", 2), 1, FRAME_STEP_MOST);
    layer.frame_value = float(get_int(j, "frame_drawing", 0));
    get_keys(j, "frame_keys", layer.frame_keys);
    for (const json &dj : get_array(j, "frame_drawings")) {
      FrameDrawing d;
      d.id = dj.is_object() ? get_int(dj, "id", 0) : 0;
      if (d.id <= 0 || d.id >= FRAME_DRAWING_LAST || frame_drawing_find(layer, d.id)) {
        continue;
      }
      layer.frame_next_id = std::max(layer.frame_next_id, d.id + 1);
      d.name = get_string(dj, "name");
      for (size_t m = 0; m < std::size(FRAME_MARKS); m++) {
        d.mark = get_string(dj, "mark") == FRAME_MARKS[m] ? FrameMark(m) : d.mark;
      }
      if (auto art = dj.find("drawing"); art != dj.end() && art->is_object() && layer.type == LayerType::Vector) {
        const auto ready = g_ready_drawings.find(&*art);
        d.vector = std::make_shared<const VectorDrawing>(ready != g_ready_drawings.end() ? std::move(ready->second) :
                                                                                           drawing_from_json(*art));
      }
      if (auto art = dj.find("raster"); art != dj.end() && art->is_object() && layer.is_raster()) {
        RasterImage image;
        raster_from_json(*art, image);
        d.raster = std::make_shared<const RasterImage>(std::move(image));
      }
      layer.frame_drawings.push_back(std::move(d));
    }
    frame_keys_mend(layer);
    if (get_bool(j, "frame_group", false)) {
      auto timing = std::make_shared<FrameTiming>();
      timing->keys = std::exchange(layer.frame_keys, Layer().frame_keys);
      timing->value = std::exchange(layer.frame_value, 0.0f);
      timing->next_id = layer.frame_next_id;
      timing->step = layer.frame_step;
      for (FrameDrawing &d : layer.frame_drawings) {
        FrameDrawing named;
        named.id = d.id;
        named.name = std::exchange(d.name, "");
        named.mark = std::exchange(d.mark, FrameMark::None);
        timing->drawings.push_back(std::move(named));
      }
      layer.frame_group = std::move(timing);
    }
  }
  if (auto it = j.find("text"); it != j.end() && it->is_object() && layer.is_text()) {
    layer.text = text_from_json(*it);
    /* Its letters as saved stand (they show without the font); none saved (a converter's file), they
     * are made when it opens. */
    if (!layer.drawing.shapes.empty()) {
      layer.text_built = layer.text;
    }
  }
  if (auto it = j.find("media"); it != j.end() && it->is_object() && layer.is_media()) {
    layer.media = media_from_json(*it);
    /* Files from before a Media layer's Guide was its Show in Renders. */
    if (get_bool(*it, "guide", false)) {
      layer.render_visible = false;
    }
  }
  /* Older files without flexi-binding: points that weren't bound stayed put, and still do. */
  if (!get_bool(j, "flexi_binding", true)) {
    for (MeshPoint &p : layer.drawing.points) {
      if (p.weights.empty()) {
        p.weights.push_back({0, 0.0f});
      }
    }
  }
  /* Deeper than any real file: stops a crafted file from overflowing the stack. */
  if (layer.is_group() && depth < 256) {
    const bool rig = g_old_collections_file && layer.is_bone_layer();
    if (rig) {
      g_old_collection_maps.push_back(old_map);
    }
    for (const json &child : get_array(j, "children")) {
      if (child.is_object()) {
        layer.children.push_back(layer_from_json(child, depth + 1));
      }
    }
    if (rig) {
      g_old_collection_maps.pop_back();
    }
  }
  /* Before format 13 shapes could share points (a fill and its outline on one curve): a shape is a set of
   * connected points now, so those become one, the fill of the lowest with a fill and the line of the lowest with a
   * line. */
  if (g_loading_version < 13 && layer.has_shapes() && !layer.is_gradient() && !layer.is_reference() &&
      drawing_shapes_join(layer.drawing) > 0)
  {
    drawing_shape_tree_mend(layer.drawing);
  }
  /* A segment an edit left out of its shape (Extrude on a shape with a fill, then closed) is drawn with it again. */
  if (layer.type == LayerType::Vector && !layer.is_gradient() && !layer.is_reference() &&
      drawing_shapes_cover(layer.drawing) > 0)
  {
    drawing_shape_tree_mend(layer.drawing);
  }
  layer_line_seeds_keep(layer);
  return layer;
}

static void layers_visit(std::vector<Layer> &layers, const std::function<void(Layer &)> &fn)
{
  for (Layer &layer : layers) {
    fn(layer);
    layers_visit(layer.children, fn);
  }
}

/* Every bone and layer keeps only collections the document has, each once, as does every panel. */
static void collections_validate(Document &doc)
{
  const auto keep = [&](std::vector<uint64_t> &ids) {
    std::vector<uint64_t> kept;
    for (const uint64_t id : ids) {
      if (collection_find(doc, id) && std::find(kept.begin(), kept.end(), id) == kept.end()) {
        kept.push_back(id);
      }
    }
    ids = std::move(kept);
  };
  layers_visit(doc.layers, [&](Layer &layer) {
    keep(layer.collections);
    for (Bone &b : layer.bones) {
      keep(b.collections);
    }
    std::erase_if(layer.bone_collections, [&](const BoneCollection &c) { return !collection_find(doc, c.id); });
    if (!bone_collection_find(layer, layer.active_collection)) {
      layer.active_collection = 0;
    }
  });
}

/* Gives every layer a unique id, and drops references that point nowhere. */
static void layers_validate(Document &doc)
{
  std::set<uint64_t> seen;
  uint64_t max_id = 0;
  layers_visit(doc.layers, [&](Layer &layer) { max_id = std::max(max_id, layer.id); });
  layers_visit(doc.layers, [&](Layer &layer) {
    if (layer.id == 0 || !seen.insert(layer.id).second) {
      layer.id = ++max_id;
      seen.insert(layer.id);
    }
  });
  layers_visit(doc.layers, [&](Layer &layer) {
    if (layer.reference_source == layer.id || (layer.reference_source && !seen.count(layer.reference_source))) {
      layer.reference_source = 0;
    }
  });
  /* A reference must lead to a real drawing: a reference of a reference follows the chain to the
   * original (references never chain), and a loop of references breaks. */
  layers_visit(doc.layers, [&](Layer &layer) {
    std::set<uint64_t> visited{layer.id};
    uint64_t original = layer.reference_source;
    for (const Layer *source = layer_find(doc, original); source && source->is_reference();
         source = layer_find(doc, original))
    {
      if (!visited.insert(source->id).second) {
        original = 0;
        break;
      }
      original = source->reference_source;
    }
    if (original == layer.id) {
      original = 0;
    }
    layer.reference_source = original;
  });
  doc.next_layer_id = std::max(doc.next_layer_id, max_id + 1);
  if (!layer_find(doc, doc.active_layer)) {
    doc.active_layer = doc.layers.empty() ? 0 : doc.layers.front().id;
  }
}

/* Format 1 kept bones' own position and angle in their keys: the setup pose is frame 0's key (the mainline's, while an action was being
 * edited), and every key, in every timeline, becomes the change from it. */
template<typename T> static void keys_to_changes(Channel<T> &ch, const std::string &action, T *r_setup)
{
  const std::vector<Key<T>> *mainline = &ch.keys;
  if (!action.empty()) {
    const auto it = ch.actions.find("");
    mainline = it != ch.actions.end() ? &it->second : nullptr;
  }
  if (mainline && !mainline->empty()) {
    Channel<T> c;
    c.keys = *mainline;
    *r_setup = c.evaluate(0);
  }
  for (Key<T> &k : ch.keys) {
    k.value -= *r_setup;
  }
  for (auto &[name, keys] : ch.actions.writable()) {
    for (Key<T> &k : keys) {
      k.value -= *r_setup;
    }
  }
}

static void migrate_bone_keys(std::vector<Layer> &layers, const std::string &action)
{
  for (Layer &layer : layers) {
    for (Bone &b : layer.bones) {
      b.setup_position = b.position;
      b.setup_angle = b.angle;
      keys_to_changes(b.angle_keys, action, &b.setup_angle);
      keys_to_changes(b.position_keys, action, &b.setup_position);
      /* A Transform is measured along the bone's rest axes. */
      const auto along_rest = [&](std::vector<Key<float2>> &keys) {
        for (Key<float2> &k : keys) {
          k.value = rotate(k.value, -b.setup_angle);
        }
      };
      along_rest(b.position_keys.keys);
      for (auto &[name, keys] : b.position_keys.actions.writable()) {
        along_rest(keys);
      }
    }
    migrate_bone_keys(layer.children, action);
  }
}

/* Parsing a big document: its drawings are most of it, so they are found by one quick scan (keeping to what
 * is inside strings and what isn't), parsed on every core, and put back where they were in the rest, parsed
 * with each of them a null. A big drawing's points, curves and shapes go in pieces of a few hundred
 * kilobytes, so one huge drawing doesn't keep the others waiting. Small documents, or text the scan can't
 * follow, are parsed whole. */
static json parse_document(const std::string &text)
{
  /* A drawing's list (points, curves, shapes): where it is and where each of its items starts. */
  struct List {
    std::string key;
    size_t start = 0, end = 0;
    std::vector<size_t> commas;
  };
  struct Found {
    size_t start = 0, end = 0;
    std::string pointer;
    std::vector<List> lists;
  };
  std::vector<Found> drawings;
  if (text.size() > (size_t(4) << 20)) {
    struct Level {
      bool object = false;
      std::string key;
      int index = 0;
      /* A drawing being found (its place in `drawings`), or one of its lists (`list`), -1 otherwise. */
      int drawing = -1;
      int list = -1;
    };
    std::vector<Level> stack;
    std::string last_string;
    bool ok = true;
    bool inside = false;
    for (size_t i = 0; i < text.size() && ok; i++) {
      const char c = text[i];
      if (c == '"') {
        const size_t from = i + 1;
        for (i = from; i < text.size() && text[i] != '"'; i++) {
          i += text[i] == '\\' ? 1 : 0;
        }
        last_string.assign(text, from, i - from);
        continue;
      }
      if (c == '{' || c == '[') {
        Level level;
        level.object = c == '{';
        if (level.object && !inside && !stack.empty() && stack.back().object && stack.back().key == "drawing") {
          std::string pointer;
          for (const Level &l : stack) {
            pointer += "/" + (l.object ? l.key : std::to_string(l.index));
          }
          level.drawing = int(drawings.size());
          drawings.push_back({i, 0, pointer, {}});
          inside = true;
        }
        else if (!level.object && !stack.empty() && stack.back().drawing >= 0) {
          const std::string &key = stack.back().key;
          if (key == "points" || key == "curves" || key == "shapes") {
            Found &d = drawings[size_t(stack.back().drawing)];
            level.list = int(d.lists.size());
            level.drawing = -1;
            d.lists.push_back({key, i, 0, {}});
          }
        }
        stack.push_back(std::move(level));
      }
      else if (c == '}' || c == ']') {
        if (stack.empty()) {
          ok = false;
          break;
        }
        const Level &top = stack.back();
        if (top.drawing >= 0) {
          drawings[size_t(top.drawing)].end = i + 1;
          inside = false;
        }
        if (top.list >= 0) {
          drawings.back().lists[size_t(top.list)].end = i + 1;
        }
        stack.pop_back();
      }
      else if (c == ':' && !stack.empty() && stack.back().object) {
        stack.back().key = last_string;
      }
      else if (c == ',' && !stack.empty()) {
        Level &top = stack.back();
        if (top.object) {
          top.key.clear();
        }
        else {
          top.index++;
          if (top.list >= 0) {
            drawings.back().lists[size_t(top.list)].commas.push_back(i);
          }
        }
      }
    }
    if (!ok || !stack.empty() || drawings.size() < 8 ||
        std::any_of(drawings.begin(), drawings.end(), [](const Found &d) { return d.end == 0; }))
    {
      drawings.clear();
    }
  }
  if (drawings.empty()) {
    return json::parse(text, nullptr, false);
  }

  /* The jobs: a small drawing whole; a big one's rest (its lists empty) and its lists in pieces. */
  constexpr size_t BIG = size_t(1) << 20, PIECE = size_t(256) << 10;
  struct Job {
    std::string text;
    size_t start = 0, end = 0;
  };
  struct Piece {
    size_t drawing = 0, list = 0, job = 0;
  };
  std::vector<Job> jobs;
  std::vector<size_t> drawing_job(drawings.size());
  std::vector<Piece> pieces;
  for (size_t k = 0; k < drawings.size(); k++) {
    const Found &d = drawings[k];
    if (d.end - d.start < BIG || d.lists.empty()) {
      drawing_job[k] = jobs.size();
      jobs.push_back({{}, d.start, d.end});
      continue;
    }
    std::string rest;
    size_t at = d.start;
    for (const List &l : d.lists) {
      rest.append(text, at, l.start - at);
      rest += "[]";
      at = l.end;
    }
    rest.append(text, at, d.end - at);
    drawing_job[k] = jobs.size();
    jobs.push_back({std::move(rest), 0, 0});
    for (size_t li = 0; li < d.lists.size(); li++) {
      const List &l = d.lists[li];
      /* Items run from just after '[' (or a comma) to the next comma kept (or ']'). */
      size_t from = l.start + 1;
      size_t ci = 0;
      while (from < l.end - 1) {
        size_t to = l.end - 1;
        while (ci < l.commas.size() && l.commas[ci] < from) {
          ci++;
        }
        size_t cj = ci;
        while (cj < l.commas.size() && l.commas[cj] - from < PIECE) {
          cj++;
        }
        if (cj < l.commas.size()) {
          to = l.commas[cj];
        }
        pieces.push_back({k, li, jobs.size()});
        jobs.push_back({"[" + text.substr(from, to - from) + "]", 0, 0});
        from = to + 1;
        ci = cj + 1;
      }
    }
  }
  /* The rest of the document, each drawing a null. */
  std::string rest;
  rest.reserve(text.size() / 8);
  size_t at = 0;
  for (const Found &d : drawings) {
    rest.append(text, at, d.start - at);
    rest += "null";
    at = d.end;
  }
  rest.append(text, at, std::string::npos);

  std::vector<json> parsed(jobs.size());
  std::atomic<size_t> next = 0;
  const auto work = [&]() {
    for (size_t k = next++; k < jobs.size(); k = next++) {
      const Job &job = jobs[k];
      parsed[k] = job.text.empty() ? json::parse(text.begin() + std::ptrdiff_t(job.start),
                                                 text.begin() + std::ptrdiff_t(job.end), nullptr, false)
                                   : json::parse(job.text, nullptr, false);
    }
  };
  std::vector<std::thread> threads;
  const unsigned count = std::clamp(std::thread::hardware_concurrency(), 1u, 16u);
  for (unsigned t = 1; t < count; t++) {
    threads.emplace_back(work);
  }
  json root = json::parse(rest, nullptr, false);
  work();
  for (std::thread &t : threads) {
    t.join();
  }
  if (root.is_discarded() ||
      std::any_of(parsed.begin(), parsed.end(), [](const json &j) { return j.is_discarded(); }))
  {
    return json::parse(text, nullptr, false);
  }
  /* The pieces back into their lists, in order. */
  for (const Piece &piece : pieces) {
    json &drawing = parsed[drawing_job[piece.drawing]];
    json &list = drawing[drawings[piece.drawing].lists[piece.list].key];
    for (json &item : parsed[piece.job]) {
      list.push_back(std::move(item));
    }
  }
  for (size_t k = 0; k < drawings.size(); k++) {
    const json::json_pointer pointer(drawings[k].pointer);
    if (!root.contains(pointer) || !root[pointer].is_null()) {
      return json::parse(text, nullptr, false);
    }
    root[pointer] = std::move(parsed[drawing_job[k]]);
  }
  return root;
}

bool oanim_document_from_json(const std::string &text, Document &r_doc, std::string *r_error,
                              const std::map<std::string, std::string> *raster_entries)
{
  if (raster_entries) {
    struct EntriesReset {
      ~EntriesReset() { g_raster_entries = nullptr; }
    } reset;
    g_raster_entries = raster_entries;
    return oanim_document_from_json(text, r_doc, r_error, nullptr);
  }
  const json root = parse_document(text);
  if (root.is_discarded() || !root.is_object()) {
    *r_error = "The document is damaged (not valid JSON)";
    return false;
  }
  if (const std::string format = get_string(root, "format"); format != FORMAT_NAME && format != LEGACY_FORMAT_NAME) {
    *r_error = "Not an Open Animate file";
    return false;
  }
  const int version = get_int(root, "version", 0);
  g_loading_version = version;
  /* Keys read after this file (pasted, another file) go by their own format, however it ends. */
  struct VersionReset {
    ~VersionReset()
    {
      g_loading_version = OANIM_FILE_VERSION;
      g_loading_curves.clear();
    }
  } version_reset;
  if (version < 1 || version > OANIM_FILE_VERSION) {
    *r_error = "The file was saved by a newer Open Animate (format " + std::to_string(version) +
               "); this version reads up to format " + std::to_string(OANIM_FILE_VERSION);
    return false;
  }
  auto doc_it = root.find("document");
  if (doc_it == root.end() || !doc_it->is_object()) {
    *r_error = "The file has no document";
    return false;
  }
  const json &j = *doc_it;

  Document doc;
  doc.name = get_string(j, "name", doc.name);
  /* Within the frames there are (a file edited by hand, or saved past them): past the last the next frame wraps.
   * An End before the Start is kept, as it is while editing: whatever plays takes the later of the two. */
  doc.frame_start = std::clamp(get_int(j, "frame_start", doc.frame_start), 0, KEY_FRAME_LAST);
  doc.frame_end = std::clamp(get_int(j, "frame_end", doc.frame_end), 0, KEY_FRAME_LAST);
  doc.use_preview_range = get_bool(j, "use_preview_range", false);
  doc.frame_preview_start = std::clamp(get_int(j, "frame_preview_start", 0), 0, KEY_FRAME_LAST);
  doc.frame_preview_end = std::clamp(get_int(j, "frame_preview_end", 0), 0, KEY_FRAME_LAST);
  doc.frame_current = std::clamp(get_int(j, "frame_current", doc.frame_current), 0, KEY_FRAME_LAST);
  doc.auto_key = get_bool(j, "auto_key", true);
  if (const int mode = Document::rna().find("auto_key_mode")->enum_index(get_string(j, "auto_key_mode", "")); mode >= 0) {
    doc.auto_key_mode = AutoKeyMode(mode);
  }
  doc.auto_freeze_keys = get_bool(j, "auto_freeze_keys", false);
  doc.time_together = get_bool(j, "time_together", false);
  doc.timeline_only_selected = get_bool(j, "timeline_only_selected", true);
  doc.timeline_lock = get_bool(j, "timeline_lock", false);
  doc.timeline_show = std::clamp(get_int(j, "timeline_show", 0), 0, 2);
  doc.timeline_kinds = uint32_t(get_int(j, "timeline_kinds", int(TIMELINE_KIND_ALL))) & TIMELINE_KIND_ALL;
  doc.timeline_search = get_string(j, "timeline_search", "");
  doc.timeline_locked.clear();
  if (const auto it = j.find("timeline_locked"); it != j.end() && it->is_array()) {
    for (const auto &id : *it) {
      if (id.is_number_unsigned()) {
        doc.timeline_locked.push_back(id.get<uint64_t>());
      }
    }
  }
  doc.onion_skin = get_bool(j, "onion_skin", false);
  if (const int mode = Document::rna().find("onion_mode")->enum_index(get_string(j, "onion_mode", "")); mode >= 0) {
    doc.onion_mode = OnionMode(mode);
  }
  if (const int style = Document::rna().find("onion_style")->enum_index(get_string(j, "onion_style", "")); style >= 0) {
    doc.onion_style = OnionStyle(style);
  }
  doc.onion_tint = std::clamp(get_float(j, "onion_tint", 0.5f), 0.0f, 1.0f);
  doc.onion_opacity = std::clamp(get_float(j, "onion_opacity", 0.5f), 0.0f, 1.0f);
  doc.onion_before = std::clamp(get_int(j, "onion_before", 2), 0, 20);
  doc.onion_after = std::clamp(get_int(j, "onion_after", 0), 0, 20);
  doc.onion_step = std::clamp(get_int(j, "onion_step", 1), 1, 100);
  doc.onion_fade = get_bool(j, "onion_fade", true);
  doc.onion_all_layers = get_bool(j, "onion_all_layers", false);
  doc.onion_color_before = get_color(j, "onion_color_before", doc.onion_color_before);
  doc.onion_color_after = get_color(j, "onion_color_after", doc.onion_color_after);
  doc.motion_paths = get_bool(j, "motion_paths", false);
  doc.path_before = std::clamp(get_int(j, "path_before", 1), 0, 20);
  doc.path_after = std::clamp(get_int(j, "path_after", 1), 0, 20);
  doc.path_all = get_bool(j, "path_all", false);
  doc.path_step = std::clamp(get_int(j, "path_step", 1), 1, 100);
  doc.path_lines = get_bool(j, "path_lines", true);
  doc.path_show_all = get_bool(j, "path_show_all", false);
  doc.path_own_motion = get_bool(j, "path_own_motion", true);
  /* Files from before Dot Colour had a Speed Colours switch: off was the path's colour. */
  if (const int dots = Document::rna().find("path_dot_colors")->enum_index(get_string(j, "path_dot_colors", ""));
      dots >= 0)
  {
    doc.path_dot_colors = PathDotColors(dots);
  }
  else {
    doc.path_dot_colors = get_bool(j, "path_speed_colors", true) ? PathDotColors::TimingCurrent : PathDotColors::Path;
  }
  if (const int rel = Document::rna().find("path_relative")->enum_index(get_string(j, "path_relative", "")); rel >= 0) {
    doc.path_relative = PathRelative(rel);
  }
  doc.path_relative_layer = get_id(j, "path_relative_layer");
  doc.path_relative_bone = get_id(j, "path_relative_bone");
  doc.path_targets.clear();
  for (const json &tj : get_array(j, "path_targets")) {
    MotionPathTarget t;
    t.layer = get_id(tj, "layer");
    t.bone = get_id(tj, "bone");
    t.point = get_id(tj, "point");
    t.head = get_bool(tj, "head", false);
    t.drawing = get_bool(tj, "drawing", false);
    t.ik = get_bool(tj, "ik", false);
    t.pinned = get_bool(tj, "pinned", false);
    t.has_color = tj.contains("color");
    t.color = get_color(tj, "color", t.color);
    doc.path_targets.push_back(t);
  }
  if (const int sync = Document::rna().find("sync_mode")->enum_index(get_string(j, "sync_mode", "")); sync >= 0) {
    doc.sync = PlaybackSync(sync);
  }
  doc.play_audio = get_bool(j, "play_audio", doc.play_audio);
  doc.audio_scrub = get_bool(j, "use_audio_scrub", doc.audio_scrub);
  doc.fps =std::clamp(get_float(j, "fps", doc.fps), 1.0f, 1000.0f);
  doc.width = std::clamp(get_int(j, "width", doc.width), 1, 65536);
  doc.height = std::clamp(get_int(j, "height", doc.height), 1, 65536);
  doc.resolution_linked = get_bool(j, "resolution_linked", false);
  doc.resolution_aspect = get_float(j, "resolution_aspect", float(doc.width) / float(std::max(doc.height, 1)));
  if (!(doc.resolution_aspect > 0.0f)) {
    doc.resolution_aspect = float(doc.width) / float(std::max(doc.height, 1));
  }
  doc.background = get_color(j, "background", doc.background);
  doc.render_transparent = get_bool(j, "render_transparent", false);
  if (const int f = Document::rna().find("render_format")->enum_index(get_string(j, "render_format", "")); f >= 0) {
    doc.render_format = RenderFormat(f);
  }
  doc.render_sound = get_bool(j, "render_sound", true);
  /* An older file's viewport_quality and viewport_samples are left unread: the viewport's are the preferences'. */
  doc.render_quality = std::clamp(get_int(j, "render_quality", doc.render_quality), 1, 64);
  doc.render_samples = std::clamp(get_int(j, "render_samples", doc.render_samples), 1, 16);
  overlays_from_json(get_or(j, "viewport_overlays", json::object()), doc.overlays);
  if (const auto it = j.find("viewport_shading"); it != j.end() && it->is_object()) {
    doc.shading.layer_caching = get_bool(*it, "layer_caching", true);
    doc.shading.frame_cache = get_bool(*it, "frame_cache", true);
    /* Files from before Detail have "zoom_preview" instead, gone with the zoom's blurry stand-in: left unread. */
    /* Solid or Rendered; files from before the two have Detail instead, Camera opening as Rendered. */
    if (it->contains("mode")) {
      doc.shading.mode = shading_mode(get_string(*it, "mode"), ShadingMode::Solid);
    }
    else {
      doc.shading.mode = get_string(*it, "detail", "DYNAMIC") == "CAMERA" ? ShadingMode::Rendered : ShadingMode::Solid;
    }
    /* What Shift Z goes back to (files from before it was saved: the other of Solid and Rendered). */
    doc.shading.mode_last = shading_mode(get_string(*it, "mode_last"),
                                         doc.shading.rendered() ? ShadingMode::Solid : ShadingMode::Rendered);
    if (doc.shading.mode_last == doc.shading.mode) {
      doc.shading.mode_last = doc.shading.rendered() ? ShadingMode::Solid : ShadingMode::Rendered;
    }
    doc.shading.random_wire_colors = get_bool(*it, "random_wire_colors", false);
    doc.shading.solid_line_art = get_bool(*it, "solid_line_art", true);
    const std::string quality = get_string(*it, "camera_quality", "DEFAULT");
    doc.shading.camera_quality = quality == "FAST"   ? CameraQuality::Fast
                                 : quality == "HIGH" ? CameraQuality::High
                                                     : CameraQuality::Default;
    /* GPU Geometry unless the file says Classic. (Files saved while Classic was the default have "gpu_geometry":
     * false, the default then rather than a choice; it's left unread.) */
    doc.shading.gpu_geometry = get_string(*it, "renderer", "GPU_GEOMETRY") != "CLASSIC";
  }
  if (const auto it = j.find("snapping"); it != j.end() && it->is_object()) {
    doc.snap = get_bool(*it, "on", false);
    doc.snap_points = get_bool(*it, "points", true);
  }
  if (const auto it = j.find("viewport_view"); it != j.end() && it->is_object()) {
    const float2 center = get_float2(*it, "center", {});
    doc.view.center_x = center.x;
    doc.view.center_y = center.y;
    doc.view.zoom = std::max(0.0f, get_float(*it, "zoom", 0.0f));
  }
  /* The viewports take the file's view (or frame the camera, without one). */
  static uint64_t views_loaded = 0;
  doc.view_serial = ++views_loaded;
  if (const auto it = j.find("ui_open"); it != j.end() && it->is_object()) {
    for (const auto &[key, open] : it->items()) {
      if (open.is_boolean()) {
        doc.ui_open[key] = open.get<bool>();
      }
    }
  }
  if (const auto it = j.find("workspaces"); it != j.end() && it->is_object()) {
    doc.screen = screen_from_json(*it, doc.overlays, doc.shading.mode);
  }
  if (const auto it = j.find("ui_panel_order"); it != j.end() && it->is_object()) {
    for (const auto &[key, order] : it->items()) {
      if (!order.is_array()) {
        continue;
      }
      std::vector<std::string> &names = doc.ui_panel_order[key];
      for (const auto &name : order) {
        if (name.is_string()) {
          names.push_back(name.get<std::string>());
        }
      }
    }
  }
  doc.action = get_string(j, "action");
  doc.gravity = get_float(j, "gravity", 0.0f);
  doc.wind = get_float(j, "wind", 0.0f);
  doc.wind_direction = get_float(j, "wind_direction", 0.0f);
  doc.wind_gusts = std::clamp(get_float(j, "wind_gusts", 0.0f), 0.0f, 2.0f);
  doc.wind_gust_speed = std::clamp(get_float(j, "wind_gust_speed", 1.0f), 0.05f, 10.0f);
  doc.wind_turbulence = std::clamp(get_float(j, "wind_turbulence", 0.0f), 0.0f, 2.0f);
  doc.simulation_start = std::max(1, get_int(j, "simulation_start", 1));
  if (auto it = j.find("simulation_keys"); it != j.end() && it->is_object()) {
    for (CustomChannel &c : document_simulation(doc).custom_channels) {
      get_keys(*it, c.path.c_str(), c.keys);
    }
  }
  /* Files from before the camera get one where the page was: at the origin, zoom 1. */
  Layer &camera = document_camera(doc);
  if (auto it = j.find("camera"); it != j.end() && it->is_object()) {
    const json &cj = *it;
    camera.position = get_float2(cj, "position", {});
    camera.rotation = get_float(cj, "roll", 0.0f);
    camera_set_zoom(doc, get_float(cj, "zoom", 1.0f));
    camera.selected = get_bool(cj, "selected", false);
    doc.camera_passepartout = std::clamp(get_float(cj, "passepartout", 0.6f), 0.0f, 1.0f);
    if (auto keys = cj.find("keys"); keys != cj.end() && keys->is_object()) {
      get_keys(*keys, "position", camera.position_keys);
      get_keys(*keys, "rotation", camera.rotation_keys);
      for (CustomChannel &c : camera.custom_channels) {
        get_keys(*keys, c.path.c_str(), c.keys);
      }
    }
  }
  doc.action_layer = get_id(j, "action_layer");
  doc.active_layer = get_id(j, "active_layer");
  g_loading_action = doc.action;
  doc.next_layer_id = std::max<uint64_t>(1, get_id(j, "next_layer_id"));
  g_old_masks.clear();
  g_old_mask_options.clear();
  g_old_rows.clear();
  g_modifiers_left_out.clear();
  /* Drawings are most of the work: made on every core first. */
  {
    std::vector<const json *> found;
    const auto collect = [&](auto &&self, const json &layers) -> void {
      if (!layers.is_array()) {
        return;
      }
      for (const json &l : layers) {
        if (!l.is_object()) {
          continue;
        }
        if (auto it = l.find("drawing"); it != l.end() && it->is_object()) {
          found.push_back(&*it);
        }
        if (auto it = l.find("frame_drawings"); it != l.end() && it->is_array()) {
          for (const json &d : *it) {
            if (auto art = d.is_object() ? d.find("drawing") : d.end(); art != d.end() && art->is_object()) {
              found.push_back(&*art);
            }
          }
        }
        if (auto it = l.find("children"); it != l.end()) {
          self(self, *it);
        }
      }
    };
    if (auto it = j.find("layers"); it != j.end()) {
      collect(collect, *it);
    }
    if (found.size() >= 8) {
      std::vector<VectorDrawing> made(found.size());
      std::atomic<size_t> next = 0;
      const auto work = [&]() {
        for (size_t k = next++; k < found.size(); k = next++) {
          made[k] = drawing_from_json(*found[k]);
        }
      };
      std::vector<std::thread> threads;
      const unsigned count = std::clamp(std::thread::hardware_concurrency(), 1u, 16u);
      for (unsigned t = 1; t < count; t++) {
        threads.emplace_back(work);
      }
      work();
      for (std::thread &t : threads) {
        t.join();
      }
      for (size_t k = 0; k < found.size(); k++) {
        g_ready_drawings.emplace(found[k], std::move(made[k]));
      }
    }
  }
  g_old_collections_file = !j.contains("collections");
  g_old_collections.clear();
  g_old_collection_maps.clear();
  for (const json &layer : get_array(j, "layers")) {
    if (layer.is_object()) {
      doc.layers.push_back(layer_from_json(layer, 0));
    }
  }
  if (g_given_layers) {
    doc.layers = std::move(*g_given_layers);
  }
  if (g_old_collections_file) {
    doc.collections = std::move(g_old_collections);
  }
  else {
    for (const json &cj : get_array(j, "collections")) {
      const uint64_t id = cj.is_object() ? get_id(cj, "id") : 0;
      const std::string name = cj.is_object() ? get_string(cj, "name", "Collection") : "";
      if (id != 0 && !collection_find(doc, id) && !name.empty() && name != BONE_COLLECTION_ALL &&
          !collection_find_by_name(doc, name))
      {
        doc.collections.push_back({id, name});
      }
    }
  }
  g_old_collections_file = false;
  g_old_collections.clear();
  g_old_collection_maps.clear();
  doc.next_collection_id = get_id(j, "next_collection_id");
  for (const Collection &c : doc.collections) {
    doc.next_collection_id = std::max(doc.next_collection_id, c.id + 1);
  }
  doc.next_collection_id = std::max<uint64_t>(doc.next_collection_id, 1);
  collections_validate(doc);
  if (const auto it = j.find("mirror_editing"); it != j.end() && it->is_object() && get_bool(*it, "x", false)) {
    /* An older file's Mirror X was the whole document's: on for every layer. (Its "y" is left unread: Mirror Y was taken
     * out.) */
    layers_mirror_x_set_all(doc, true);
  }
  migrate_old_masks(doc.layers);
  migrate_old_mask_options(doc.layers);
  mask_rows_to_cards(doc.layers);
  g_old_rows.clear();
  if (version < 2) {
    migrate_bone_keys(doc.layers, doc.action);
  }
  g_old_masks.clear();
  if (get_string(j, "mask_sources") != "shapes") {
    report_mask_sources_changed(doc);
  }
  g_ready_drawings.clear();
  for (const json &t : get_array(j, "texts")) {
    if (t.is_object()) {
      doc.texts.push_back({get_string(t, "name", "Text"), get_string(t, "body"), get_string(t, "filepath")});
    }
  }
  for (const json &lj : get_array(j, "switch_links")) {
    if (!lj.is_object()) {
      continue;
    }
    SwitchLink l;
    l.id = get_or(lj, "id", uint64_t(0));
    l.lead = get_or(lj, "lead", uint64_t(0));
    /* (Older files kept a linked switch's own child in its value, and the lead's here.) */
    for (Layer *m : switch_link_members(doc, l.id)) {
      if (!m->switch_own) {
        m->switch_own = m->id == l.lead ? get_or(lj, "lead_own", uint64_t(0)) : uint64_t(std::max(m->switch_value, 0.0f));
      }
    }
    l.next_name = get_or(lj, "next_name", uint64_t(1));
    for (const json &nj : get_array(lj, "names")) {
      if (nj.is_array() && nj.size() == 2 && nj[0].is_number_unsigned() && nj[1].is_string()) {
        l.names.push_back({nj[0].get<uint64_t>(), nj[1].get<std::string>()});
      }
    }
    if (l.id) {
      doc.switch_links.push_back(std::move(l));
    }
  }
  doc.next_joint_patch = std::max<uint64_t>(get_or(j, "next_joint_patch", uint64_t(1)), 1);
  for (const json &pj : get_array(j, "joint_patches")) {
    const json layers = pj.is_object() ? pj.value("layers", json::array()) : json::array();
    if (!layers.is_array() || layers.size() != 2 || !layers[0].is_number_unsigned() || !layers[1].is_number_unsigned()) {
      continue;
    }
    JointPatch p;
    p.id = get_or(pj, "id", uint64_t(0));
    p.a = layers[0].get<uint64_t>();
    p.b = layers[1].get<uint64_t>();
    /* (STRAND and "overlap": their names before.) */
    const std::string crease = get_string(pj, "crease");
    p.crease = crease == "ALWAYS" || crease == "STRAND" ? JointCrease::Always :
               crease == "SHAPE"                        ? JointCrease::Shape :
                                                          JointCrease::WhenBent;
    p.shape = get_or(pj, "shape", uint64_t(0));
    p.flat = get_bool(pj, "flat", false);
    p.enabled = get_bool(pj, "enabled", true);
    p.render = get_bool(pj, "render", true);
    p.show_expanded = get_bool(pj, "show_expanded", true);
    if (p.id && p.a != p.b) {
      doc.next_joint_patch = std::max(doc.next_joint_patch, p.id + 1);
      doc.joint_patches.push_back(p);
      if (JointSettings *s = joint_settings_of(doc, p)) {
        s->length = std::clamp(get_setup_float(pj, "length", get_float(pj, "overlap", 1.0f), 0.0f, 1.0f), 0.0f, 1.0f);
        s->side = get_setup_float(pj, "side", 0.5f, 0.0f, 1.0f);
        get_keys(pj, "length_keys", s->length_keys);
        get_keys(pj, "side_keys", s->side_keys);
      }
    }
  }
  doc.next_switch_link = std::max<uint64_t>(get_or(j, "next_switch_link", uint64_t(1)), 1);
  for (const SwitchLink &l : doc.switch_links) {
    doc.next_switch_link = std::max(doc.next_switch_link, l.id + 1);
  }
  doc.next_pose_id = std::max<uint64_t>(get_or(j, "next_pose_id", uint64_t(1)), 1);
  for (const json &pj : get_array(j, "poses")) {
    if (!pj.is_object() || !pj.contains("pose") || !pj["pose"].is_object()) {
      continue;
    }
    PoseAsset p;
    p.id = get_or(pj, "id", uint64_t(0));
    p.name = get_string(pj, "name", "Pose");
    p.collection = get_or(pj, "collection", uint64_t(0));
    p.pose = pj["pose"].dump(-1, ' ', false, json::error_handler_t::replace);
    if (const auto f = pj.find("frame_points"); f != pj.end() && f->is_array()) {
      for (const json &e : *f) {
        if (e.is_array() && e.size() == 2 && e[0].is_number_unsigned() && e[1].is_number_unsigned()) {
          p.frame_points.emplace_back(e[0].get<uint64_t>(), e[1].get<uint64_t>());
        }
      }
    }
    /* An id missing or taken (a file edited by hand): a new one. */
    if (!p.id || std::any_of(doc.poses.begin(), doc.poses.end(), [&](const PoseAsset &o) { return o.id == p.id; })) {
      p.id = 0;
    }
    doc.poses.push_back(std::move(p));
  }
  for (const PoseAsset &p : doc.poses) {
    doc.next_pose_id = std::max(doc.next_pose_id, p.id + 1);
  }
  for (PoseAsset &p : doc.poses) {
    if (!p.id) {
      p.id = doc.next_pose_id++;
    }
  }
  for (const json &dj : get_array(j, "drivers")) {
    if (!dj.is_object()) {
      continue;
    }
    const auto ref_from = [](const json &r) {
      DriverRef ref;
      if (r.is_object()) {
        ref.layer = get_id(r, "layer");
        ref.path = get_string(r, "path");
        ref.component = get_int(r, "component", -1);
      }
      /* A modifier left out as the file opened: one naming it names nothing (its driver goes), one naming a modifier
       * after it moves down with it. */
      constexpr const char *PREFIX = "modifiers[";
      const auto out = g_modifiers_left_out.find(ref.layer);
      if (out != g_modifiers_left_out.end() && ref.path.rfind(PREFIX, 0) == 0) {
        const size_t close = ref.path.find(']');
        char *end = nullptr;
        const unsigned long long at = std::strtoull(ref.path.c_str() + std::strlen(PREFIX), &end, 10);
        if (close != std::string::npos && end == ref.path.c_str() + close) {
          const std::vector<size_t> &gone = out->second;
          if (std::find(gone.begin(), gone.end(), size_t(at)) != gone.end()) {
            ref.path.clear();
          }
          else {
            const size_t before = size_t(std::count_if(gone.begin(), gone.end(), [&](size_t g) { return g < at; }));
            ref.path = PREFIX + std::to_string(at - before) + ref.path.substr(close);
          }
        }
      }
      return ref;
    };
    Driver d;
    d.target = ref_from(get_or(dj, "target", json::object()));
    const std::string type = get_string(dj, "type", "EXPRESSION");
    d.type = type == "AVERAGE" ? DriverType::Average : type == "SUM" ? DriverType::Sum
             : type == "MIN"   ? DriverType::Min   : type == "MAX" ? DriverType::Max
                                                                     : DriverType::Expression;
    d.expression = get_string(dj, "expression", "var");
    for (const json &vj : get_array(dj, "vars")) {
      if (vj.is_object()) {
        d.vars.push_back({get_string(vj, "name", "var"), ref_from(get_or(vj, "source", json::object()))});
      }
    }
    if (auto it = dj.find("remap"); it != dj.end() && it->is_object()) {
      d.remap = true;
      d.from_min = get_float(*it, "from_min", 0.0f);
      d.from_max = get_float(*it, "from_max", 1.0f);
      d.to_min = get_float(*it, "to_min", 0.0f);
      d.to_max = get_float(*it, "to_max", 1.0f);
      d.clamp = get_bool(*it, "clamp", true);
    }
    if (auto it = dj.find("rest"); it != dj.end() && it->is_number()) {
      d.target_rest = it->get<float>();
      d.rest_captured = true;
    }
    if (auto it = dj.find("two_way"); it != dj.end() && it->is_object()) {
      d.two_way = true;
      d.factor = get_float(*it, "factor", 1.0f);
      d.flip = get_bool(*it, "flip", false);
      d.source_rest = get_float(*it, "source_rest", 0.0f);
      d.target_rest = get_float(*it, "target_rest", 0.0f);
    }
    if (!d.target.path.empty()) {
      doc.drivers.push_back(std::move(d));
    }
  }
  g_modifiers_left_out.clear();
  for (const json &pj : get_array(j, "brush_presets")) {
    if (!pj.is_object()) {
      continue;
    }
    doc.brush_presets.push_back(brush_preset_from_json(pj));
  }
  for (const json &g : get_array(j, "brush_groups")) {
    if (g.is_string() && !g.get<std::string>().empty()) {
      doc.brush_groups.push_back(g.get<std::string>());
    }
  }
  /* Older files' presets had no groups: they go into the first. */
  document_brush_groups_mend(doc);
  for (const json &mj : get_array(j, "materials")) {
    if (!mj.is_object()) {
      continue;
    }
    Material m;
    m.id = get_id(mj, "id");
    m.name = get_string(mj, "name", "Material");
    if (auto it = mj.find("style"); it != mj.end()) {
      m.style = style_from_json(*it);
    }
    if (m.id != 0 && !material_find(doc, m.id)) {
      doc.next_material_id = std::max(doc.next_material_id, m.id + 1);
      doc.materials.push_back(std::move(m));
    }
  }
  /* A note (data/annotations.hh), in its own look or, from an older file's annotation layer, the layer's. */
  const auto note_from_json = [](const json &sj, Color color, float thickness, AnnotationStroke &s) {
    s.points = points_from_json(sj, "points");
    if (!annotation_end_from_identifier(get_string(sj, "start", "NONE"), &s.start)) {
      s.start = AnnotationEnd::None;
    }
    if (!annotation_end_from_identifier(get_string(sj, "end", "NONE"), &s.end)) {
      s.end = AnnotationEnd::None;
    }
    s.color = get_color(sj, "color", color);
    s.thickness = std::clamp(get_float(sj, "thickness", thickness), ANNOTATION_THICKNESS_MIN, ANNOTATION_THICKNESS_MAX);
    return s.points.size() >= 2;
  };
  for (const json &sj : get_array(j, "notes")) {
    AnnotationStroke s;
    if (sj.is_object() && note_from_json(sj, ANNOTATION_COLOR, 3.0f, s)) {
      doc.annotations.push_back(std::move(s));
    }
  }
  /* Older files' annotation layers, merged into the one set (hidden ones too, so nothing is lost). */
  for (const json &aj : get_array(j, "annotations")) {
    if (!aj.is_object()) {
      continue;
    }
    const Color color = get_color(aj, "color", ANNOTATION_COLOR);
    const float thickness = get_float(aj, "thickness", 3.0f);
    for (const json &sj : get_array(aj, "strokes")) {
      AnnotationStroke s;
      if (sj.is_object() && note_from_json(sj, color, thickness, s)) {
        doc.annotations.push_back(std::move(s));
      }
    }
  }
  for (const json &gj : get_array(j, "guides")) {
    if (!gj.is_object()) {
      continue;
    }
    DrawingGuide g;
    if (!guide_type_from_identifier(get_string(gj, "type", "LINE"), &g.type)) {
      continue;
    }
    g.points = points_from_json(gj, "points");
    g.lines = get_int(gj, "lines", 24);
    g.hidden = get_bool(gj, "hidden", false);
    g.locked = get_bool(gj, "locked", false);
    guide_validate(g);
    doc.guides.push_back(std::move(g));
  }
  doc.active_guide = std::clamp(get_int(j, "active_guide", -1), -1, int(doc.guides.size()) - 1);
  if (const auto it = j.find("guide_settings"); it != j.end() && it->is_object()) {
    doc.guide_settings.show = get_bool(*it, "show", true);
    doc.guide_settings.hue = std::clamp(get_int(*it, "hue", 0), 0, 360);
    doc.guide_settings.opacity = std::clamp(get_int(*it, "opacity", 100), 0, 100);
  }
  layers_validate(doc);
  switches_held_find(doc);
  /* Older files' flexi-binding becomes the same weights, kept. */
  document_weight_new_points(doc, true);
  /* Older files' Vector Deforms become the deform their shape fits. */
  vector_deform_resolve_legacy(doc);
  if (g_loading_version < 9) {
    controllers_keys_to_distance(doc);
  }
  if (g_loading_version < 10) {
    /* And the bones drawings bend along with Deform: Curve. */
    for (const uint64_t id : g_loading_curves) {
      const Layer *layer = layer_find(doc, id);
      if (const Layer *armature = layer ? layer_armature(doc, id) : nullptr) {
        layer_curve_bones_bendy(*layer_find(doc, armature->id), *layer);
      }
    }
  }
  if (g_loading_version < 18) {
    document_armature_modifiers_upgrade(doc);
  }
  /* Older files' controller sides linked to a bone's own action get ordinary actions of their own. */
  controller_links_undo(doc);
  bone_fix_names_follow(doc);
  controller_spots_tidy(doc);
  action_ik_ends_mark(doc);

  r_doc = std::move(doc);
  return true;
}

bool oanim_file_read(const std::string &path, Document &r_doc, std::string *r_error)
{
  /* (A folder opens as a file does here on some systems, and throws only once it is read.) */
  std::error_code ec;
  std::ifstream in;
  if (!std::filesystem::is_directory(path_from_utf8(path), ec)) {
    in.open(path_from_utf8(path), std::ios::binary);
  }
  if (!in.is_open()) {
    *r_error = "Could not open " + path;
    return false;
  }
  const std::string bytes((std::istreambuf_iterator<char>(in)), std::istreambuf_iterator<char>());

  mz_zip_archive zip{};
  if (!mz_zip_reader_init_mem(&zip, bytes.data(), bytes.size(), 0)) {
    *r_error = "Not an Open Animate file (not a zip archive): " + path;
    return false;
  }
  size_t size = 0;
  void *data = mz_zip_reader_extract_file_to_heap(&zip, DOCUMENT_ENTRY, &size, 0);
  /* Packed media: media/<id>/<name>. */
  const std::string prefix = MEDIA_ENTRY_PREFIX;
  for (mz_uint i = 0; data && i < mz_zip_reader_get_num_files(&zip); i++) {
    char name[1024];
    mz_zip_reader_get_filename(&zip, i, name, sizeof(name));
    const std::string entry = name;
    const size_t slash = entry.find('/', prefix.size());
    if (entry.compare(0, prefix.size(), prefix) != 0 || slash == std::string::npos || slash + 1 >= entry.size()) {
      continue;
    }
    const std::string id = entry.substr(prefix.size(), slash - prefix.size());
    /* An id is hex digits and nothing else: it names a folder the file is put in. */
    if (media_packed_has(id) || id.empty() ||
        !std::all_of(id.begin(), id.end(), [](unsigned char c) { return std::isxdigit(c) != 0; }))
    {
      continue;
    }
    size_t bytes_size = 0;
    if (void *packed = mz_zip_reader_extract_to_heap(&zip, i, &bytes_size, 0)) {
      media_packed_add(id, entry.substr(slash + 1), std::string(static_cast<const char *>(packed), bytes_size));
      mz_free(packed);
    }
  }
  /* Raster tiles: raster/<layer id>/<x>_<y>. */
  std::map<std::string, std::string> raster_bytes;
  for (mz_uint i = 0; data && i < mz_zip_reader_get_num_files(&zip); i++) {
    char name[1024];
    mz_zip_reader_get_filename(&zip, i, name, sizeof(name));
    if (std::strncmp(name, RASTER_ENTRY_PREFIX, std::strlen(RASTER_ENTRY_PREFIX)) != 0) {
      continue;
    }
    size_t bytes_size = 0;
    if (void *packed = mz_zip_reader_extract_to_heap(&zip, i, &bytes_size, 0)) {
      raster_bytes[name] = std::string(static_cast<const char *>(packed), bytes_size);
      mz_free(packed);
    }
  }
  /* File presets' shape images: brush_shapes/<preset>/<file>. */
  std::map<std::pair<size_t, std::string>, std::string> shape_bytes;
  for (mz_uint i = 0; data && i < mz_zip_reader_get_num_files(&zip); i++) {
    char name[1024];
    mz_zip_reader_get_filename(&zip, i, name, sizeof(name));
    const std::string entry = name;
    static const std::string shapes_prefix = "brush_shapes/";
    const size_t slash = entry.find('/', shapes_prefix.size());
    if (entry.compare(0, shapes_prefix.size(), shapes_prefix) != 0 || slash == std::string::npos) {
      continue;
    }
    size_t bytes_size = 0;
    if (void *packed = mz_zip_reader_extract_to_heap(&zip, i, &bytes_size, 0)) {
      const size_t index = size_t(std::strtoul(entry.substr(shapes_prefix.size(), slash - shapes_prefix.size()).c_str(), nullptr, 10));
      shape_bytes[{index, entry.substr(slash + 1)}] = std::string(static_cast<const char *>(packed), bytes_size);
      mz_free(packed);
    }
  }
  const std::vector<CarriedPictures> carried = data ? brush_pictures_read(zip) : std::vector<CarriedPictures>();
  mz_zip_reader_end(&zip);
  if (!data) {
    *r_error = std::string("The file has no ") + DOCUMENT_ENTRY + ": " + path;
    return false;
  }
  const std::string text(static_cast<const char *>(data), size);
  mz_free(data);
  g_file_folder = path_from_utf8(path).parent_path();
  g_raster_entries = &raster_bytes;
  const bool read = oanim_document_from_json(text, r_doc, r_error);
  g_raster_entries = nullptr;
  g_file_folder.clear();
  if (read) {
    for (size_t p = 0; p < r_doc.brush_presets.size(); p++) {
      BrushPreset &preset = r_doc.brush_presets[p];
      std::vector<std::string> files;
      for (const std::string &f : preset.shape_files) {
        if (auto it = shape_bytes.find({p, f}); it != shape_bytes.end()) {
          files.push_back(f);
          preset.shape_data.push_back(it->second);
        }
      }
      preset.shape_files = files;
    }
    brush_presets_register_shapes(r_doc);
    brush_pictures_take(r_doc, carried);
    /* (A linked switch's drawing renamed first of all is renamed in its partners too.) */
    for (const Layer *layer : document_layers_flat(std::as_const(r_doc))) {
      if (layer->is_switch()) {
        for (Layer &child : const_cast<Layer *>(layer)->children) {
          child.link_name_seen = child.name;
        }
      }
    }
  }
  return read;
}

bool oanim_document_from_shell(const std::string &shell, std::vector<Layer> layers, Document &r_doc,
                               std::string *r_error)
{
  struct Reset {
    ~Reset() { g_given_layers = nullptr; }
  } reset;
  g_given_layers = &layers;
  return oanim_document_from_json(shell, r_doc, r_error);
}

bool oanim_layer_from_json(const std::string &text, Layer &r_layer, const std::map<std::string, std::string> *raster_entries)
{
  return oanim_layer_from_json_value(json::parse(text, nullptr, false), r_layer, raster_entries);
}

bool oanim_layer_from_json_value(const json &j, Layer &r_layer, const std::map<std::string, std::string> *raster_entries)
{
  if (!j.is_object()) {
    return false;
  }
  struct Reset {
    int was = g_loading_version;
    ~Reset()
    {
      g_loading_version = was;
      g_raster_entries = nullptr;
    }
  } reset;
  g_loading_version = OANIM_FILE_VERSION;
  g_raster_entries = raster_entries;
  r_layer = layer_from_json(j, 0);
  return true;
}

nlohmann::ordered_json vector_drawing_to_json(const VectorDrawing &drawing)
{
  return drawing_to_json(drawing);
}

VectorDrawing vector_drawing_from_json(const json &j)
{
  const int was = g_loading_version;
  g_loading_version = OANIM_FILE_VERSION;
  VectorDrawing drawing = drawing_from_json(j);
  g_loading_version = was;
  return drawing;
}

nlohmann::ordered_json style_to_json_value(const Style &style)
{
  return style_to_json(style);
}

Style style_from_json_value(const json &j)
{
  const int was = g_loading_version;
  g_loading_version = OANIM_FILE_VERSION;
  Style style = style_from_json(j);
  g_loading_version = was;
  return style;
}

nlohmann::ordered_json timing_curve_to_json(const TimingCurve &curve)
{
  return brush_value(curve);
}

TimingCurve timing_curve_from_json_value(const json &j)
{
  return timing_curve_from_json(j);
}

}  // namespace oanim
