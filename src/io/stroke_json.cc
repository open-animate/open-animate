#include "io/stroke_json.hh"

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <cstdlib>

#include "io/oanim_json.hh"

namespace oanim {

using json = nlohmann::ordered_json;

/* Written as the file writes numbers: the fewest digits that read back as the same float. */
static double num(float value)
{
  char text[32];
  for (int digits = 6; digits < 9; digits++) {
    std::snprintf(text, sizeof(text), "%.*g", digits, double(value));
    if (std::strtof(text, nullptr) == value) {
      return std::strtod(text, nullptr);
    }
  }
  return double(value);
}

static json pair(const float2 &v)
{
  return json::array({num(v.x), num(v.y)});
}

static float number(const json &j, const char *key, float fallback)
{
  const auto it = j.find(key);
  return it != j.end() && it->is_number() ? it->get<float>() : fallback;
}

static bool boolean(const json &j, const char *key, bool fallback)
{
  const auto it = j.find(key);
  return it != j.end() && it->is_boolean() ? it->get<bool>() : fallback;
}

static int integer(const json &j, const char *key, int fallback)
{
  const auto it = j.find(key);
  return it != j.end() && it->is_number_integer() ? it->get<int>() : fallback;
}

static float2 pair_of(const json &j, const char *key, float2 fallback)
{
  const auto it = j.find(key);
  if (it == j.end() || !it->is_array() || it->size() != 2 || !(*it)[0].is_number() || !(*it)[1].is_number()) {
    return fallback;
  }
  return {(*it)[0].get<float>(), (*it)[1].get<float>()};
}

/* Every field, so a pen made on the PC is the page's to the bit: a new InkSettings field goes here, or the
 * stroke_setup test's round trip of every field changed fails. */
json ink_settings_to_json(const InkSettings &k)
{
  return {{"stabilization", num(k.stabilization)},
          {"fidelity", num(k.fidelity)},
          {"use_pressure", k.use_pressure},
          {"pressure_curve_a", pair(k.pressure_curve_a)},
          {"pressure_curve_b", pair(k.pressure_curve_b)},
          {"min_size", num(k.min_size)},
          {"speed_width", num(k.speed_width)},
          {"tilt_width", num(k.tilt_width)},
          {"speed_opacity", num(k.speed_opacity)},
          {"tilt_opacity", num(k.tilt_opacity)},
          {"follow_pen", k.follow_pen},
          {"pen_amount", num(k.pen_amount)},
          {"pen_offset", num(k.pen_offset)},
          {"taper_start", num(k.taper_start)},
          {"taper_end", num(k.taper_end)},
          {"opacity_taper_start", num(k.opacity_taper_start)},
          {"opacity_taper_end", num(k.opacity_taper_end)},
          {"taper_same", k.taper_same},
          {"taper_time", k.taper_time},
          {"taper_start_shape", k.taper_start_shape},
          {"taper_end_shape", k.taper_end_shape},
          {"taper_start_curve", timing_curve_to_json(k.taper_start_curve)},
          {"taper_end_curve", timing_curve_to_json(k.taper_end_curve)},
          {"pen", k.pen},
          {"touch", k.touch},
          {"size_view", k.size_view},
          {"view_size", num(k.view_size)},
          {"nib_angle", num(k.nib_angle)},
          {"nib_direction", num(k.nib_direction)},
          {"opacity_pressure", k.opacity_pressure},
          {"min_opacity", num(k.min_opacity)},
          {"flow_pressure", num(k.flow_pressure)},
          {"bleed_pressure", num(k.bleed_pressure)},
          {"pen_dynamics", k.pen_dynamics},
          {"pressure_off", k.pressure_off},
          {"tool_curve_a", pair(k.tool_curve_a)},
          {"tool_curve_b", pair(k.tool_curve_b)},
          {"mouse_pressure", int(k.mouse_pressure)},
          {"erase_what", int(k.erase.what)},
          {"erase_line", int(k.erase.line)},
          {"erase_crossings_all_layers", k.erase.crossings_all_layers},
          {"erase_ends", int(k.erase.ends)},
          {"erase_stabilize_window", k.erase.stabilize_window},
          {"erase_wobble_filter", k.erase.wobble_filter},
          {"erase_wobble_expression", k.erase.wobble_expression}};
}

InkSettings ink_settings_from_json(const json &j)
{
  InkSettings k;
  if (!j.is_object()) {
    return k;
  }
  k.stabilization = number(j, "stabilization", k.stabilization);
  k.fidelity = number(j, "fidelity", k.fidelity);
  k.use_pressure = boolean(j, "use_pressure", k.use_pressure);
  k.pressure_curve_a = pair_of(j, "pressure_curve_a", k.pressure_curve_a);
  k.pressure_curve_b = pair_of(j, "pressure_curve_b", k.pressure_curve_b);
  k.min_size = number(j, "min_size", k.min_size);
  k.speed_width = number(j, "speed_width", k.speed_width);
  k.tilt_width = number(j, "tilt_width", k.tilt_width);
  k.speed_opacity = number(j, "speed_opacity", k.speed_opacity);
  k.tilt_opacity = number(j, "tilt_opacity", k.tilt_opacity);
  k.follow_pen = boolean(j, "follow_pen", k.follow_pen);
  k.pen_amount = number(j, "pen_amount", k.pen_amount);
  k.pen_offset = number(j, "pen_offset", k.pen_offset);
  k.taper_start = number(j, "taper_start", k.taper_start);
  k.taper_end = number(j, "taper_end", k.taper_end);
  k.opacity_taper_start = number(j, "opacity_taper_start", k.opacity_taper_start);
  k.opacity_taper_end = number(j, "opacity_taper_end", k.opacity_taper_end);
  k.taper_same = boolean(j, "taper_same", k.taper_same);
  k.taper_time = boolean(j, "taper_time", k.taper_time);
  k.taper_start_shape = integer(j, "taper_start_shape", k.taper_start_shape);
  k.taper_end_shape = integer(j, "taper_end_shape", k.taper_end_shape);
  if (const auto it = j.find("taper_start_curve"); it != j.end()) {
    k.taper_start_curve = timing_curve_from_json_value(*it);
  }
  if (const auto it = j.find("taper_end_curve"); it != j.end()) {
    k.taper_end_curve = timing_curve_from_json_value(*it);
  }
  k.pen = boolean(j, "pen", k.pen);
  k.touch = boolean(j, "touch", k.touch);
  k.size_view = boolean(j, "size_view", k.size_view);
  k.view_size = number(j, "view_size", k.view_size);
  k.nib_angle = number(j, "nib_angle", k.nib_angle);
  k.nib_direction = number(j, "nib_direction", k.nib_direction);
  k.opacity_pressure = boolean(j, "opacity_pressure", k.opacity_pressure);
  k.min_opacity = number(j, "min_opacity", k.min_opacity);
  k.flow_pressure = number(j, "flow_pressure", k.flow_pressure);
  k.bleed_pressure = number(j, "bleed_pressure", k.bleed_pressure);
  k.pen_dynamics = boolean(j, "pen_dynamics", k.pen_dynamics);
  k.pressure_off = boolean(j, "pressure_off", k.pressure_off);
  k.tool_curve_a = pair_of(j, "tool_curve_a", k.tool_curve_a);
  k.tool_curve_b = pair_of(j, "tool_curve_b", k.tool_curve_b);
  /* Enums held to their values. */
  const auto pick = [&j](const char *key, int fallback, int count) {
    const int v = integer(j, key, fallback);
    return v >= 0 && v < count ? v : fallback;
  };
  k.mouse_pressure = MousePressure(pick("mouse_pressure", int(k.mouse_pressure), 3));
  k.erase.what = EraseWhat(pick("erase_what", int(k.erase.what), 3));
  k.erase.line = EraseLine(pick("erase_line", int(k.erase.line), 3));
  k.erase.crossings_all_layers = boolean(j, "erase_crossings_all_layers", k.erase.crossings_all_layers);
  k.erase.ends = EraseEnds(pick("erase_ends", int(k.erase.ends), 2));
  k.erase.stabilize_window = pick("erase_stabilize_window", k.erase.stabilize_window, 101);
  k.erase.wobble_filter = pick("erase_wobble_filter", k.erase.wobble_filter, 101);
  k.erase.wobble_expression = pick("erase_wobble_expression", k.erase.wobble_expression, 101);
  return k;
}

json stroke_setup_to_json(const StrokeSetup &s)
{
  return {{"style", style_to_json_value(s.style)},
          {"ink", ink_settings_to_json(s.ink)},
          {"mode", int(s.mode)},
          {"width", num(s.width)},
          {"eraser_width", num(s.eraser_width)},
          {"document_pixel", num(s.document_pixel)},
          {"fill", s.options.fill},
          {"weld", s.options.weld},
          {"trim", s.options.trim},
          {"pressure_curve", timing_curve_to_json(s.pressure_curve)},
          {"eraser_erase",
           {{"what", int(s.eraser_erase.what)},
            {"line", int(s.eraser_erase.line)},
            {"crossings_all_layers", s.eraser_erase.crossings_all_layers},
            {"ends", int(s.eraser_erase.ends)},
            {"stabilize_window", s.eraser_erase.stabilize_window},
            {"wobble_filter", s.eraser_erase.wobble_filter},
            {"wobble_expression", s.eraser_erase.wobble_expression}}},
          {"erase_selected", s.erase_selected},
          {"line_art_trim", s.line_art.on},
          {"line_art_thin", s.line_art.thin},
          {"join_fills", s.join_fills}};
}

StrokeSetup stroke_setup_from_json(const json &j)
{
  StrokeSetup s;
  if (!j.is_object()) {
    return s;
  }
  if (const auto it = j.find("style"); it != j.end()) {
    s.style = style_from_json_value(*it);
  }
  if (const auto it = j.find("ink"); it != j.end()) {
    s.ink = ink_settings_from_json(*it);
  }
  if (const int mode = integer(j, "mode", 0); mode >= 0 && mode <= int(DrawMode::Trimmer)) {
    s.mode = DrawMode(mode);
  }
  s.width = number(j, "width", s.width);
  s.eraser_width = number(j, "eraser_width", s.eraser_width);
  s.document_pixel = number(j, "document_pixel", s.document_pixel);
  s.options.fill = boolean(j, "fill", false);
  s.options.weld = boolean(j, "weld", false);
  s.options.trim = boolean(j, "trim", false);
  if (const auto it = j.find("pressure_curve"); it != j.end()) {
    s.pressure_curve = timing_curve_from_json_value(*it);
  }
  if (const auto it = j.find("eraser_erase"); it != j.end() && it->is_object()) {
    const json &e = *it;
    const auto pick = [&e](const char *key, int fallback, int count) {
      const int v = integer(e, key, fallback);
      return v >= 0 && v < count ? v : fallback;
    };
    s.eraser_erase.what = EraseWhat(pick("what", int(s.eraser_erase.what), 3));
    s.eraser_erase.line = EraseLine(pick("line", int(s.eraser_erase.line), 3));
    s.eraser_erase.crossings_all_layers = boolean(e, "crossings_all_layers", false);
    s.eraser_erase.ends = EraseEnds(pick("ends", int(s.eraser_erase.ends), 2));
    s.eraser_erase.stabilize_window = pick("stabilize_window", s.eraser_erase.stabilize_window, 101);
    s.eraser_erase.wobble_filter = pick("wobble_filter", s.eraser_erase.wobble_filter, 101);
    s.eraser_erase.wobble_expression = pick("wobble_expression", s.eraser_erase.wobble_expression, 101);
  }
  s.erase_selected = boolean(j, "erase_selected", false);
  s.line_art.on = boolean(j, "line_art_trim", false);
  s.line_art.thin = boolean(j, "line_art_thin", false);
  s.join_fills = boolean(j, "join_fills", true);
  return s;
}

StrokeSetup stroke_setup_owned(const StrokeSetup &setup, const std::map<std::string, float> &values)
{
  StrokeSetup s = setup;
  const bool freehand = s.mode == DrawMode::Freehand;
  for (const auto &[id, value] : values) {
    if (!std::isfinite(value)) {
      continue;
    }
    if (id == "draw_size") {
      const float px = std::clamp(value, 0.0f, 500.0f);
      if (s.ink.size_view) {
        s.ink.view_size = px;
        continue;
      }
      /* The document's height back from its pixel (2 / height), whole, so the width is the PC's to the bit. */
      const float height = std::round(2.0f / std::max(s.document_pixel, 1e-9f));
      const float width = px / (std::max(height, 1.0f) * 0.5f);
      s.width = width;
      if (!draw_mode_paints(s.mode)) {
        /* The line's width (draw_width); the Stroke Pen's brush keeps it too (draw_brush_sync). */
        s.style.line_width = width;
        if (freehand) {
          s.style.brush.draw_size = width;
        }
      }
      if (draw_mode_paints(draw_mode_stroke(s.mode, true)) == draw_mode_paints(s.mode)) {
        /* The pen's other end is the same width (it is the pen, or both are fill sizes). */
        s.eraser_width = width;
      }
    }
    else if (id == "opacity") {
      const float a = std::clamp(value, 0.0f, 1.0f);
      if (s.mode == DrawMode::FillPen) {
        s.style.fill.a = a;
      }
      else {
        s.style.line.a = a;
        if (freehand) {
          s.style.brush.draw_opacity = a;
        }
      }
    }
    else if (id == "stabilize_window") {
      const int window = std::clamp(int(std::lround(value)), 0, 100);
      if (s.mode == DrawMode::FillEraser) {
        /* The Fill Eraser's own (smoothing_shown), the pen's other end being it too. */
        s.ink.erase.stabilize_window = s.eraser_erase.stabilize_window = window;
      }
      else {
        s.style.brush.stabilize_window = window;
      }
    }
    else if (id == "stabilize") {
      s.ink.stabilization = std::clamp(value / 100.0f, 0.0f, 1.0f);
      if (freehand) {
        s.style.brush.draw_stabilization = s.ink.stabilization;
      }
    }
  }
  return s;
}

}  // namespace oanim
