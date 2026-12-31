#include "anim/gradient_shown.hh"
#include "anim/line_align.hh"
#include "anim/bone_curve.hh"
#include "core/app_files.hh"
#include "anim/shape_tree.hh"
#include "python/py_runtime.hh"

#include <cmath>

#include <pybind11/embed.h>
#include <pybind11/functional.h>
#include <pybind11/stl.h>

#include <SDL3/SDL.h>

#include "imgui_internal.h"

#include <algorithm>
#include <array>
#include <atomic>
#include <cstdio>
#include <exception>
#include <cctype>
#include <map>
#include <memory>
#include <optional>
#include <stdexcept>

#include "anim/controller.hh"
#include "anim/controller_preview.hh"
#include "anim/keep_poses.hh"
#include "anim/motion_path.hh"
#include "anim/onion.hh"
#include "gpu/onion_pictures.hh"
#include "anim/sculpt.hh"
#include "assets/draw_presets.hh"
#include "wm/pen_wintab.hh"
#include "wm/bug_report.hh"
#include "wm/splash.hh"
#include "assets/sculpt_presets.hh"
#include "anim/animation.hh"
#include "anim/edit_pose.hh"
#include "anim/frame_by_frame.hh"
#include "anim/follow_point.hh"
#include "anim/deform.hh"
#include "anim/vector_deform.hh"
#include "anim/draw_order.hh"
#include "anim/switch.hh"
#include "anim/bone_family.hh"
#include "anim/dynamics.hh"
#include "anim/reference.hh"
#include "wm/clipboard_image.hh"
#include "wm/cursor.hh"
#include "ui/theme.hh"
#include "assets/theme_import.hh"
#include "ui/colour_sample.hh"
#include "ui/icons.hh"
#include "ui/ui_colors.hh"
#include "data/layer_mirror.hh"
#include "data/bones.hh"
#include "data/camera.hh"
#include "data/color_pick.hh"
#include "data/quick_shape.hh"
#include "data/media_layer.hh"
#include "data/raster_warp.hh"
#include "data/vector_fill.hh"
#include "text/text_layer.hh"
#include "text/text_outline.hh"
#include "media/media.hh"
#include "assets/asset_library.hh"
#include "anim/drivers.hh"
#include "anim/joint_patch.hh"
#include "anim/layer_pick.hh"
#include "assets/brush_import.hh"
#include "assets/brush_pack.hh"
#include "assets/brush_presets.hh"
#include "assets/brushes.hh"
#include "core/crash.hh"
#include "core/log.hh"
#include "gpu/gl.hh"
#include "gpu/camera_image.hh"
#include "gpu/raster_paint.hh"
#include "gpu/traced_line.hh"
#include "gpu/brush_dynamics.hh"
#include "gpu/brush_dabs.hh"
#include "core/parallel.hh"
#include "gpu/scene_renderer.hh"
#include "gpu/tessellate.hh"
#include "data/document.hh"
#include "anim/edit_frame_zero.hh"
#include "ops/edit_ops.hh"
#include "ops/file_ops.hh"
#include "ops/op_options.hh"
#include "ops/operator.hh"
#include "ops/pose_library.hh"
#include <nlohmann/json.hpp>
#include "ops/undo.hh"
#include "ops/user_settings.hh"
#include "rna/rna.hh"
#include "wm/context.hh"
#include "wm/pen_input.hh"
#include "wm/pen_usual.hh"
#include "wm/pointer_track.hh"
#include "wm/input_log.hh"
#include "wm/ipad_link.hh"
#include "wm/ipad_server.hh"
#include "io/oanim_file.hh"
#include "io/oanim_json.hh"
#include "io/stroke_json.hh"
#include "editors/header_row.hh"
#include "editors/box_fit.hh"
#include "editors/camera_view.hh"
#include "editors/draw_header_items.hh"
#include "editors/draw_tile.hh"
#include "editors/number_pen.hh"
#include "wm/event_system.hh"
#include "wm/file_dialog.hh"
#include "wm/file_drop.hh"
#include "wm/keymap.hh"
#include "wm/mac_keys.hh"
#include "wm/remote.hh"
#include "wm/render_animation.hh"
#include "media/video_write.hh"
#include "wm/tool_pie.hh"
#include "wm/trackpad.hh"
#include "editors/brush_editor.hh"
#include "editors/color_picker.hh"
#include "editors/brush_pack_window.hh"
#include "editors/brush_outline.hh"
#include "editors/brush_pad.hh"
#include "editors/overlay_contrast.hh"
#include "editors/preferences_window.hh"
#include "editors/select_box.hh"
#include "editors/editors.hh"
#include "editors/operator_search.hh"
#include "editors/statistics.hh"
#include "editors/timeline_path.hh"
#include "core/profile.hh"

namespace py = pybind11;

namespace oanim {
/* editors/ui.hh (which needs ImGui): the Link Report window. */
void ui_switch_link_report_open(uint64_t link);
/* editors/ui.hh: a layer eyedropper's click, and mask.pick's pick started from it. */
void ui_mask_pick_update(Context &C);
UiColor mask_row_icon_color(bool picked, bool active, bool on, UiColor plain);
unsigned int ui_field_hint_color();
unsigned int brush_preview_line_rgb();
bool ui_layer_eyedropper_active();
void ui_layer_eyedropper_pick(Context &C, uint64_t layer, bool shift);
/* editors/ui.hh: where Properties' key buttons were drawn last. */
const std::map<std::string, std::array<float, 4>> &ui_key_button_places();
/* editors/ui.hh: where checkboxes on rows of their own were drawn last. */
const std::map<std::string, std::array<float, 4>> &ui_checkbox_places();
/* editors/ui.hh: the fold store (Properties' panels open or folded). */
void ui_bind_project(Document *doc, UndoStack *undo);
void ui_fold_scope_set(const std::string &scope);
std::string ui_fold_scope_of(const std::string &window);
bool ui_fold_state(const std::string &key, bool default_open);
void ui_fold_record(const std::string &key, bool default_open, bool open);
/* editors/ui.hh: what the status bar shows at its right. */
const std::vector<std::string> &ui_status_parts_shown();
/* editors/ui.hh: the status bar's key hints and the colour eyedropper's cue; ui/icons.hh: an icon's width. */
std::vector<ImVec4> ui_action_panel_fields();
struct StatusHint {
  std::string keys, text;
};
std::vector<std::pair<std::string, std::string>> ui_status_key_icons(const std::string &keys);
std::string ui_color_eyedropper_cue(bool alt, bool shape, const std::string &label, const float rgb[3], bool known);
std::vector<StatusHint> ui_color_eyedropper_hints(bool alt, bool shape);
std::vector<StatusHint> viewport_tool_hints(Context &C);
float ui_icon_width(const char *name, float height);
/* editors/raster_select.hh */
int64_t fill_bucket_shown();
}  // namespace oanim

namespace oanim::python {

/* See python_runs. */
static uint64_t g_python_runs = 0;
/* motion_paths and motion_path_controls with kept=True keep what they work out while the document stays the same, as
 * the viewport does. */
static MotionPathKept g_hook_kept;

static Context *g_context = nullptr;
static bool g_initialized = false;
static std::filesystem::path g_scripts_dir;

static Context &current_context()
{
  if (!g_context) {
    throw std::runtime_error("Open Animate context is not available");
  }
  return *g_context;
}

static std::string path_to_utf8(const std::filesystem::path &path)
{
  const std::u8string utf8 = path.u8string();
  return std::string(utf8.begin(), utf8.end());
}

static std::string format_exception(py::error_already_set &error)
{
  try {
    py::module_ traceback = py::module_::import("traceback");
    py::list lines = traceback.attr("format_exception")(error.type(), error.value(), error.trace());
    std::string text;
    for (py::handle line : lines) {
      text += line.cast<std::string>();
    }
    return text;
  }
  catch (...) {
    return error.what();
  }
}

/* ---------------------------------------------------------------------------------
 * RNA <-> Python values
 */

static py::object value_to_py(const rna::Value &value)
{
  return std::visit([](const auto &v) -> py::object { return py::cast(v); }, value);
}

static rna::Value value_from_py(const rna::PropertyRNA &prop, py::handle obj)
{
  const auto type_error = [&]() {
    return py::type_error("'" + prop.identifier + "' expects " + rna::prop_type_name(prop.type) + ", got " +
                          std::string(py::str(py::type::handle_of(obj).attr("__name__"))));
  };
  const bool is_bool = py::isinstance<py::bool_>(obj);
  switch (prop.type) {
    case rna::PropType::Bool:
      if (!is_bool) {
        throw type_error();
      }
      return obj.cast<bool>();
    case rna::PropType::Int:
      if (is_bool || !py::isinstance<py::int_>(obj)) {
        throw type_error();
      }
      return obj.cast<int>();
    case rna::PropType::Float: {
      if (is_bool || !(py::isinstance<py::float_>(obj) || py::isinstance<py::int_>(obj))) {
        throw type_error();
      }
      const float v = obj.cast<float>();
      if (!std::isfinite(v)) {
        throw py::value_error(prop.identifier + " takes a finite number");
      }
      return v;
    }
    case rna::PropType::String:
      if (!py::isinstance<py::str>(obj)) {
        throw type_error();
      }
      return obj.cast<std::string>();
    case rna::PropType::Enum: {
      if (!py::isinstance<py::str>(obj)) {
        throw type_error();
      }
      const int index = prop.enum_index(obj.cast<std::string>());
      if (index < 0) {
        std::string options;
        for (const rna::EnumItem &item : prop.items) {
          options += (options.empty() ? "" : ", ") + item.identifier;
        }
        throw py::value_error("'" + prop.identifier + "' must be one of: " + options);
      }
      return index;
    }
  }
  throw type_error();
}

static OpStatus op_status_from_name(const std::string &name)
{
  if (name == "FINISHED") {
    return OpStatus::Finished;
  }
  if (name == "PASS_THROUGH") {
    return OpStatus::PassThrough;
  }
  return OpStatus::Cancelled;
}

static std::string to_upper(std::string text)
{
  std::transform(text.begin(), text.end(), text.begin(), [](unsigned char c) { return char(std::toupper(c)); });
  return text;
}

/* The id of the point numbered `value` on shape `shape` of `target`, as a Follow takes it: 0 for None. */
static uint64_t follow_shape_point(Layer *target, uint64_t shape, const py::handle value)
{
  if (value.is_none()) {
    return 0;
  }
  const int index = target ? drawing_shape_index(target->drawing, shape) : -1;
  if (index < 0) {
    throw py::value_error("Pick its shape first");
  }
  drawing_ensure_ids(target->drawing);
  const int point = value.cast<int>();
  const std::vector<int> on = shape_points(target->drawing, target->drawing.shapes[size_t(index)]);
  if (std::find(on.begin(), on.end(), point) == on.end()) {
    throw py::value_error("point " + std::to_string(point) + " isn't on the shape");
  }
  return target->drawing.points[size_t(point)].id;
}

/* That point's number, None when there's none (or it's gone). */
static py::object follow_shape_point_number(const Layer *target, uint64_t id)
{
  const int at = target && id != 0 ? drawing_point_index(target->drawing, id) : -1;
  return at >= 0 ? py::object(py::int_(at)) : py::object(py::none());
}

static const char *draw_mode_id(DrawMode mode)
{
  return mode == DrawMode::Pen            ? "PEN"
         : mode == DrawMode::FillPen      ? "FILL_PEN"
         : mode == DrawMode::FillEraser   ? "FILL_ERASER"
         : mode == DrawMode::StrokeEraser ? "STROKE_ERASER"
         : mode == DrawMode::Trimmer      ? "TRIMMER"
         : mode == DrawMode::FillBucket   ? "FILL_BUCKET"
                                          : "FREEHAND";
}

/* Puts `live` back as it was when the function it is in is left by an exception: a setter given several values and refusing
 * one changes nothing. */
template<typename T> struct PutBackOnThrow {
  T &live;
  const T was = live;
  const int before = std::uncaught_exceptions();
  explicit PutBackOnThrow(T &l) : live(l) {}
  ~PutBackOnThrow()
  {
    if (std::uncaught_exceptions() > before) {
      live = was;
    }
  }
};

/* The Stroke Pen's settings by name, as oanim.wm.draw_settings gives them. */
static void ink_settings_read(const InkSettings &ink, py::dict &d)
{
  d["use_pressure"] = ink.use_pressure;
  d["stabilization"] = ink.stabilization;
  d["fidelity"] = ink.fidelity;
  d["pressure_curve"] = py::make_tuple(ink.pressure_curve_a.x, ink.pressure_curve_a.y, ink.pressure_curve_b.x,
                                       ink.pressure_curve_b.y);
  d["min_size"] = ink.min_size;
  d["speed_width"] = ink.speed_width;
  d["tilt_width"] = ink.tilt_width;
  d["taper_start"] = ink.taper_start;
  d["taper_end"] = ink.taper_end;
  d["opacity_taper_start"] = ink.opacity_taper_start;
  d["opacity_taper_end"] = ink.opacity_taper_end;
  d["taper_same"] = ink.taper_same;
  d["taper_time"] = ink.taper_time;
  d["taper_start_shape"] = ink.taper_start_shape;
  d["taper_end_shape"] = ink.taper_end_shape;
  d["taper_start_curve"] = brush_falloff_curve_string(ink.taper_start_curve);
  d["taper_end_curve"] = brush_falloff_curve_string(ink.taper_end_curve);
  d["speed_opacity"] = ink.speed_opacity;
  d["tilt_opacity"] = ink.tilt_opacity;
  d["follow_pen"] = ink.follow_pen;
  d["pen_amount"] = ink.pen_amount;
  d["pen_offset"] = ink.pen_offset;
  d["size_view"] = ink.size_view;
  d["view_size"] = ink.view_size;
  d["nib_angle"] = ink.nib_angle;
  d["nib_direction"] = ink.nib_direction;
  d["opacity_pressure"] = ink.opacity_pressure;
  d["min_opacity"] = ink.min_opacity;
  d["flow_pressure"] = ink.flow_pressure;
  d["bleed_pressure"] = ink.bleed_pressure;
}

/* A number, refused unless finite (clamping lets nan through). */
static float finite_number(const py::handle value)
{
  const float v = value.cast<float>();
  if (!std::isfinite(v)) {
    throw py::value_error("takes a finite number");
  }
  return v;
}

/* A Stroke Pen setting by name, as oanim.wm.set_draw takes it; false: no such setting. */
static bool ink_setting(InkSettings &ink, const std::string &key, const py::handle value)
{
  /* A number, refused unless finite (clamping lets nan through, and the next stroke would be nan). */
  const auto finite = [&]() {
    const float v = value.cast<float>();
    if (!std::isfinite(v)) {
      throw py::value_error(key + " takes a finite number");
    }
    return v;
  };
  const auto amount = [&]() { return std::clamp(finite(), 0.0f, 1.0f); };
  const auto both_ways = [&]() { return std::clamp(finite(), -1.0f, 1.0f); };
  if (key == "stabilization") {
    ink.stabilization = amount();
  }
  else if (key == "use_pressure") {
    ink.use_pressure = value.cast<bool>();
  }
  else if (key == "fidelity") {
    ink.fidelity = amount();
  }
  else if (key == "pressure_curve") {
    const auto [x1, y1, x2, y2] = value.cast<std::tuple<float, float, float, float>>();
    if (!std::isfinite(x1) || !std::isfinite(y1) || !std::isfinite(x2) || !std::isfinite(y2)) {
      throw py::value_error("pressure_curve takes finite numbers");
    }
    ink.pressure_curve_a = {std::clamp(x1, 0.0f, 1.0f), std::clamp(y1, 0.0f, 1.0f)};
    ink.pressure_curve_b = {std::clamp(x2, 0.0f, 1.0f), std::clamp(y2, 0.0f, 1.0f)};
  }
  else if (key == "min_size") {
    ink.min_size = amount();
  }
  else if (key == "speed_width") {
    ink.speed_width = both_ways();
  }
  else if (key == "tilt_width") {
    ink.tilt_width = amount();
  }
  else if (key == "taper_start") {
    ink.taper_start = amount();
  }
  else if (key == "taper_end") {
    ink.taper_end = amount();
  }
  else if (key == "opacity_taper_start") {
    ink.opacity_taper_start = amount();
  }
  else if (key == "opacity_taper_end") {
    ink.opacity_taper_end = amount();
  }
  else if (key == "taper_same") {
    ink.taper_same = value.cast<bool>();
  }
  else if (key == "speed_opacity") {
    ink.speed_opacity = both_ways();
  }
  else if (key == "tilt_opacity") {
    ink.tilt_opacity = amount();
  }
  else if (key == "follow_pen") {
    ink.follow_pen = value.cast<bool>();
  }
  else if (key == "taper_time") {
    ink.taper_time = value.cast<bool>();
  }
  else if (key == "taper_start_shape" || key == "taper_end_shape") {
    const int shape = value.cast<int>();
    if (taper_shape_clamp(shape) != shape) {
      throw py::value_error(key + " takes a shape a taper has (1-6, 8 or 9)");
    }
    (key == "taper_start_shape" ? ink.taper_start_shape : ink.taper_end_shape) = shape;
  }
  else if (key == "taper_start_curve" || key == "taper_end_curve") {
    const std::string text = value.cast<std::string>();
    TimingCurve curve;
    brush_falloff_curve_parse(text, curve);
    brush_falloff_curve_clamp(curve);
    if (curve.empty() != text.empty()) {
      throw py::value_error(key + " takes a curve from x 0 to x 1");
    }
    (key == "taper_start_curve" ? ink.taper_start_curve : ink.taper_end_curve) = curve;
  }
  else if (key == "pen_amount") {
    ink.pen_amount = amount();
  }
  else if (key == "pen_offset") {
    ink.pen_offset = finite();
  }
  else if (key == "size_view") {
    ink.size_view = value.cast<bool>();
  }
  else if (key == "view_size") {
    ink.view_size = std::clamp(finite(), 0.0f, 500.0f);
  }
  else if (key == "nib_angle") {
    ink.nib_angle = std::fmod(finite(), 180.0f);
  }
  else if (key == "nib_direction") {
    ink.nib_direction = amount();
  }
  else if (key == "opacity_pressure") {
    ink.opacity_pressure = value.cast<bool>();
  }
  else if (key == "min_opacity") {
    ink.min_opacity = amount();
  }
  else if (key == "flow_pressure") {
    ink.flow_pressure = amount();
  }
  else if (key == "bleed_pressure") {
    ink.bleed_pressure = amount();
  }
  else {
    return false;
  }
  return true;
}

}  // namespace oanim::python

/* ---------------------------------------------------------------------------------
 * The `_oanim` module. Keep it small: the friendly API lives in scripts/modules/oanim.
 */

PYBIND11_EMBEDDED_MODULE(_oanim, m)
{
  using namespace oanim;
  using namespace oanim::python;

  m.doc() = "Low-level Open Animate API. Use the `oanim` package instead.";

  py::class_<rna::PointerRNA>(m, "PointerRNA")
      .def("__getattr__",
           [](const rna::PointerRNA &ptr, const std::string &name) -> py::object {
             const rna::PropertyRNA *prop = ptr.type->find(name);
             if (!prop) {
               throw py::attribute_error("'" + ptr.type->identifier + "' has no property '" + name + "'");
             }
             if (prop->type == rna::PropType::Enum) {
               const int index = std::get<int>(prop->get(ptr.data));
               return py::str(prop->items.at(size_t(index)).identifier);
             }
             return value_to_py(prop->get(ptr.data));
           })
      .def("__setattr__",
           [](rna::PointerRNA &ptr, const std::string &name, py::handle value) {
             const rna::PropertyRNA *prop = ptr.type->find(name);
             if (!prop) {
               throw py::attribute_error("'" + ptr.type->identifier + "' has no property '" + name + "'");
             }
             if (!prop->set) {
               throw py::attribute_error("'" + ptr.type->identifier + "." + name + "' is read-only");
             }
             prop->set(ptr.data, rna::clamp(*prop, value_from_py(*prop, value)));
             /* A text layer's text or layout changed: its letters made again now, for what reads them next. */
             document_sync_text(*current_context().document);
             current_context().undo->mark_changed();
           })
      .def("__dir__",
           [](const rna::PointerRNA &ptr) {
             std::vector<std::string> names;
             for (const rna::PropertyRNA &prop : ptr.type->properties) {
               names.push_back(prop.identifier);
             }
             return names;
           })
      .def("__repr__", [](const rna::PointerRNA &ptr) { return "<oanim " + ptr.type->identifier + ">"; });

  py::class_<Context>(m, "Context")
      .def_property_readonly("document",
                             [](Context &C) { return rna::PointerRNA{C.document, &Document::rna()}; })
      .def_property_readonly("area_type", [](const Context &C) { return C.area_type; })
      .def_property_readonly("is_background", [](const Context &C) { return C.wm && C.wm->background; })
      .def_property_readonly("is_playing", [](const Context &C) { return C.wm && C.wm->playing; })
      /* The status bar's statistics: what is being worked in, counts and the text shown. */
      .def_property_readonly("statistics", [](Context &C) {
        const Statistics s = document_statistics(C, true);
        const char *mode = s.mode == Statistics::Mode::Drawings ? "DRAWINGS"
                           : s.mode == Statistics::Mode::Bones  ? "BONES"
                                                                : "DOCUMENT";
        std::string text;
        for (const std::string &part : statistics_parts(s, true, false, nullptr)) {
          text += (text.empty() ? "" : STATISTICS_SEPARATOR) + part;
        }
        py::dict d;
        d["mode"] = mode;
        d["name"] = s.name;
        d["drawings"] = s.drawings;
        d["points"] = py::make_tuple(s.points_selected, s.points);
        d["curves"] = py::make_tuple(s.curves_selected, s.curves);
        d["segments"] = py::make_tuple(s.segments_selected, s.segments);
        d["shapes"] = py::make_tuple(s.shapes_selected, s.shapes);
        d["bones"] = py::make_tuple(s.bones_selected, s.bones);
        d["layers"] = py::make_tuple(s.layers_selected, s.layers);
        d["text"] = text;
        return d;
      });

  m.def("context", []() -> Context & { return current_context(); }, py::return_value_policy::reference);

  m.def("rna_properties", [](const rna::PointerRNA &ptr) {
    py::list result;
    for (const rna::PropertyRNA &prop : ptr.type->properties) {
      py::dict info;
      info["identifier"] = prop.identifier;
      info["name"] = prop.name;
      info["description"] = prop.description;
      info["type"] = rna::prop_type_name(prop.type);
      info["read_only"] = !prop.set;
      if (prop.has_range()) {
        info["min"] = prop.min;
        info["max"] = prop.max;
      }
      if (prop.type == rna::PropType::Enum) {
        py::list items;
        for (const rna::EnumItem &item : prop.items) {
          items.append(item.identifier);
        }
        info["items"] = items;
      }
      result.append(info);
    }
    return result;
  });

  m.def(
      "ops_call",
      [](const std::string &idname, const OpArgs &args) {
        if (!operators().find(idname)) {
          throw py::key_error("Operator not found: " + idname);
        }
        Context &C = current_context();
        const bool outer = std::exchange(C.by_script, true);
        struct Back {
          Context &C;
          bool outer;
          ~Back() { C.by_script = outer; }
        } back{C, outer};
        return std::string(op_status_name(operator_call(C, idname, args)));
      },
      py::arg("idname"), py::arg("args") = OpArgs{});

  /* Remote control (wm/remote.hh), for tests: start listening, answer what arrived (the main
   * loop does this in the app), answer one request at once, stop. */
  m.def("remote_start", [](int port) { return remote_start(port, false); });
  m.def("remote_token", []() { return remote_token(); });
  m.def("remote_stop", []() { remote_stop(); });
  m.def("remote_port", []() { return remote_port(); });
  /* The splash screen (wm/splash.hh): shown from the next frame, whether it is, and what it lists, given recent files. */
  m.def("splash_open", []() { splash_request(); });
  m.def("splash_is_open", []() { return splash_is_open(); });
  /* True while the splash is a window beside Preferences (blocking nothing) rather than a prompt. */
  m.def("splash_is_beside", []() { return splash_is_beside(); });
  m.def("splash_art_pixels", []() { return splash_art_pixels(); });
  m.def("splash_rect", []() {
    float r[4];
    splash_rect(r);
    return py::make_tuple(r[0], r[1], r[2], r[3]);
  });
  /* This version's settings folder, and the version whose settings the splash offers to bring over ("" for none). */
  m.def("settings_dir", []() { return settings_dir(); });
  m.def("settings_offered", []() { return settings_offered() ? settings_previous_version() : std::string(); });
  m.def("settings_dir_prepare", []() { settings_dir_prepare(); });
  m.def("store_package", []() { return app_store_package(); });
  m.def("store_package_simulate", [](const std::string &family) { app_store_package_simulate(family); });
  m.def("splash_items", [](const std::vector<std::string> &recent) {
    const SplashItems items = splash_items(current_context(), recent);
    py::dict r;
    for (const auto &[name, list] : {std::pair<const char *, const std::vector<SplashRow> *>{"start", &items.start},
                                     {"recent", &items.recent},
                                     {"bottom", &items.bottom}})
    {
      py::list rows;
      for (const SplashRow &row : *list) {
        py::dict d;
        d["label"] = row.label;
        d["icon"] = row.icon;
        d["op"] = row.op;
        d["url"] = row.url;
        d["file"] = row.file;
        d["shortcut"] = row.shortcut;
        d["enabled"] = row.enabled;
        rows.append(d);
      }
      r[name] = rows;
    }
    return r;
  });
  m.def("remote_process", []() { remote_process(current_context()); });
  m.def("remote_dispatch", [](const std::string &request) { return remote_dispatch(current_context(), request); });
  /* Draw on iPad (wm/ipad_server.hh, wm/ipad_link.hh; oanim.ipad handles its messages). */
  m.def("ipad_start", [](int port) {
    const std::u8string root = (oanim::python::scripts_dir() / "ipad").u8string();
    return ipad_server_start(port, std::string(root.begin(), root.end()));
  });
  m.def("ipad_stop", []() {
    ipad_stroke_cancel();
    ipad_server_stop();
  });
  m.def("ipad_running", []() { return ipad_server_running(); });
  m.def("ipad_url", []() { return ipad_server_url(); });
  m.def("ipad_token", []() { return ipad_server_token(); });
  m.def("ipad_port", []() { return ipad_server_port(); });
  m.def("ipad_clients", []() { return ipad_server_clients(); });
  m.def("ipad_take", []() {
    py::list out;
    for (const IpadMessage &m : ipad_server_take()) {
      out.append(py::make_tuple(m.client, py::bytes(m.text)));
    }
    return out;
  });
  m.def("ipad_send", [](int client, const std::string &text) { ipad_server_send(client, text); });
  m.def("ipad_send_binary", [](int client, const py::bytes &data) { ipad_server_send(client, std::string(data), true); });
  m.def("ipad_stroke_cut_canvas", [](int width, int height) {
    return py::bytes(ipad_stroke_cut_canvas(current_context(), std::clamp(width, 1, 8192), std::clamp(height, 1, 8192)));
  });
  m.def("ipad_engine_brush", [](const std::string &name) { return ipad_engine_brush(name); });
  m.def("ipad_engine_scene", []() { return ipad_engine_scene(current_context()); });
  m.def("ipad_engine_view", []() { return ipad_engine_view(current_context()); });
  m.def("ipad_engine_grain", [](const std::string &name) { return ipad_engine_grain(name); });
  /* (message, layers, more): the layers (CBOR, as its "blob" lists them) sent after it as a binary message; `more`
   * true when layers are left for the next (over `budget` bytes). */
  m.def("ipad_engine_view_message", [](int width, int height, size_t budget) {
    bool more = false;
    std::string blob;
    std::string text = ipad_engine_view_message(current_context(), width, height, blob, budget, &more);
    return py::make_tuple(py::bytes(text), py::bytes(blob), more);
  }, py::arg("width"), py::arg("height"), py::arg("budget") = size_t(2) << 20);
  m.def("ipad_view_have", [](const std::vector<std::string> &hashes) { ipad_view_have(hashes); });
  m.def("ipad_view_rect", [](float x0, float y0, float x1, float y1, float scale) {
    ipad_view_rect(x0, y0, x1, y1, scale);
  });
  m.def("ipad_standin_message", [](int width, int height) {
    return py::bytes(ipad_standin_message(current_context(), width, height));
  });
  m.def("ipad_engine_media_messages", []() {
    py::list out;
    for (const std::string &m : ipad_engine_media_messages(current_context())) {
      out.append(py::bytes(m));
    }
    return out;
  });
  m.def("ipad_view_reset", []() { ipad_view_reset(); });
  m.def("ipad_engine_brush_hash", [](const std::string &name) { return ipad_engine_brush_hash(name); });
  m.def("ipad_engine_pens", [](const std::vector<std::string> &names) {
    return ipad_engine_pens(current_context(), names);
  });
  m.def("ipad_engine_selection", []() { return ipad_engine_selection(current_context()); });
  m.def("ipad_selection_serial", []() {
    const Context &C = current_context();
    return C.document && C.document->raster_selection ? C.document->raster_selection->serial : 0;
  });
  m.def("ipad_guides", [](int width, int height) {
    return ipad_guides_message(current_context(), std::clamp(width, 1, 8192), std::clamp(height, 1, 8192));
  });
  m.def("ipad_engine_context", [](int width, int height) {
    return ipad_engine_context(current_context(), std::clamp(width, 1, 8192), std::clamp(height, 1, 8192));
  });
  m.def(
      "ipad_canvas",
      [](int width, int height, bool cached) {
        return py::bytes(
            ipad_canvas_message(current_context(), std::clamp(width, 1, 8192), std::clamp(height, 1, 8192), cached));
      },
      py::arg("width"), py::arg("height"), py::arg("cached") = true);
  /* In the last canvas: (layers' shapes taken from the last, worked out). */
  m.def("ipad_canvas_cache", []() {
    int reused = 0, made = 0;
    ipad_canvas_cache_counts(&reused, &made);
    return py::make_tuple(reused, made);
  });
  /* In the last canvas: (lines' outlines found again, made). */
  m.def("ipad_canvas_lines", []() {
    int reused = 0, made = 0, lines_reused = 0, lines_made = 0;
    ipad_canvas_cache_counts(&reused, &made, &lines_reused, &lines_made);
    return py::make_tuple(lines_reused, lines_made);
  });
  m.def("ipad_draw_refused", []() { return ipad_draw_refused(current_context()); });
  /* The Draw tool's header as the viewport draws it, for the iPad's page (editors/draw_header_items.hh), as JSON. */
  m.def("draw_header", []() { return draw_header_json(draw_header_items(current_context())); });
  /* A change the iPad's header made, as the PC's would make it; refused with ValueError. */
  m.def("draw_header_apply", [](const std::string &id, const std::string &value) {
    const std::string why = draw_header_apply(current_context(), id, value);
    if (!why.empty()) {
      throw py::value_error(why);
    }
  });
  /* What the Draw tool's lines are made from but the pen's samples, as the iPad's page is sent it
   * (io/stroke_json.hh): JSON. */
  m.def("draw_stroke_setup", []() {
    Context &C = current_context();
    return stroke_setup_to_json(draw_stroke_setup(C.wm->tool_settings, *C.document)).dump();
  });
  /* A stroke setup through JSON and back: the same, to the bit (stroke_setup_roundtrip(json) gives the JSON read and
   * written again; the test changes every field). */
  m.def("stroke_setup_roundtrip", [](const std::string &text) {
    const auto j = nlohmann::ordered_json::parse(text, nullptr, false);
    const StrokeSetup setup = stroke_setup_from_json(j);
    return stroke_setup_to_json(setup).dump();
  });
  /* The active layer's own drawing (its setup, as the file writes it, in its layer's space): JSON, or "" when it has
   * none. */
  m.def("layer_drawing_json", []() {
    const Context &C = current_context();
    const Layer *layer = document_active_layer(*C.document);
    return layer && layer->type == LayerType::Vector ? vector_drawing_to_json(layer->drawing).dump() : std::string();
  });
  /* Changes whenever the canvas may have: an edit or selection (onion skins follow it), the frame, the active layer,
   * Python having run. */
  m.def("ipad_canvas_key", []() {
    const Context &C = current_context();
    const Document &doc = *C.document;
    const auto rgba = [](const Color &c) { return py::make_tuple(c.r, c.g, c.b, c.a); };
    return py::make_tuple(C.undo ? C.undo->change_count() : 0, doc.frame_current, doc.active_layer,
                          oanim::python::python_runs(), doc.onion_skin, int(doc.onion_mode), doc.onion_before,
                          doc.onion_after, doc.onion_step, doc.onion_fade, int(doc.onion_style), doc.width, doc.height,
                          C.wm->tool_settings.draw_stay_inside_line_art,
                          py::make_tuple(doc.overlays.show, doc.onion_all_layers, doc.onion_tint, doc.onion_opacity,
                                         rgba(doc.onion_color_before), rgba(doc.onion_color_after)));
  });
  m.def("ipad_stroke_begin", [](int width, int height, float zoom, bool eraser) {
    return ipad_stroke_begin(current_context(), width, height, zoom, eraser);
  });
  m.def("ipad_stroke_add", [](const std::vector<std::tuple<float, float, float, float, float, double>> &samples) {
    std::vector<IpadSample> list;
    for (const auto &[x, y, pressure, tilt_x, tilt_y, time] : samples) {
      list.push_back({x, y, pressure, tilt_x, tilt_y, time});
    }
    return py::bytes(ipad_stroke_add(current_context(), list));
  });
  m.def("ipad_stroke_end", []() { return ipad_stroke_end(current_context()); });
  m.def("ipad_stroke_cancel", []() { ipad_stroke_cancel(); });
  m.def("ipad_stroke_active", []() { return ipad_stroke_active(); });
  m.def("ipad_images_reset", []() { ipad_images_reset(); });
  m.def("ipad_tiles", [](float size) { return py::bytes(ipad_tiles_json(current_context(), size)); });
  /* Test hooks: a brush shape's first stamp with a falloff (BrushFalloff's number; Custom with `curve` as
   * brush.setting_set takes it), as lines draw it (assets/brushes.cc): its width, height and coverage, a byte a pixel;
   * how strong a falloff is `t` of the way out; and a falloff's shape as the points Custom starts from. */
  m.def("brush_falloff_at", [](int falloff, float t, const std::string &curve) {
    BrushSettings settings;
    settings.falloff = std::clamp(falloff, 0, BRUSH_FALLOFF_COUNT - 1);
    brush_falloff_curve_parse(curve, settings.falloff_curve);
    brush_falloff_curve_clamp(settings.falloff_curve);
    return brush_falloff_at(settings, t, 0);
  }, py::arg("falloff"), py::arg("t"), py::arg("curve") = "");
  /* Test hook: how many stamps brush_tip_images has let go so far. */
  m.def("brush_tips_dropped", []() {
    static uint64_t cursor = 0;
    static size_t total = 0;
    std::vector<uint64_t> ids;
    brush_tip_images_dropped(cursor, ids);
    total += ids.size();
    return total;
  });
  m.def("brush_falloff_curve", [](int falloff) {
    return brush_falloff_curve_string(brush_falloff_curve(BrushFalloff(std::clamp(falloff, 0, BRUSH_FALLOFF_COUNT - 1))));
  });
  m.def("brush_tip_coverage", [](const std::string &name, int falloff, const std::string &curve) -> py::object {
    const Brush *brush = brush_find(name);
    if (!brush) {
      return py::none();
    }
    BrushSettings settings = brush->defaults;
    settings.falloff = std::clamp(falloff, 0, BRUSH_FALLOFF_COUNT - 1);
    if (!brush_falloff_curve_parse(curve, settings.falloff_curve)) {
      return py::none();
    }
    brush_falloff_curve_clamp(settings.falloff_curve);
    const std::vector<BrushImage> &images = brush_tip_images(*brush, settings);
    if (images.empty()) {
      return py::none();
    }
    const BrushImage &image = images.front();
    std::string cover(size_t(image.width) * size_t(image.height), '\0');
    for (size_t i = 0; i < cover.size(); i++) {
      cover[i] = char(image.rgba[i * 4 + 3]);
    }
    return py::make_tuple(image.width, image.height, py::bytes(cover));
  }, py::arg("name"), py::arg("falloff"), py::arg("curve") = "");
  /* Test hook: the sizes [(width, height)] of brush `name`'s tip pictures as a line is drawn with them (its defaults'
   * falloff): at the document's size, or `full`, zoomed in (brush_tip_images' `full`). None: no such brush. */
  m.def("brush_tip_sizes", [](const std::string &name, bool full) -> py::object {
    const Brush *brush = brush_find(name);
    if (!brush) {
      return py::none();
    }
    py::list sizes;
    for (const BrushImage &image : brush_tip_images(*brush, brush->defaults, full)) {
      sizes.append(py::make_tuple(image.width, image.height));
    }
    return sizes;
  }, py::arg("name"), py::arg("full") = false);
  /* Test hook: how many pictures each of `threads` threads gets of brush `name`'s tip, read in `mode` (a
   * BrushTipImageMode), all asking at once for a copy not loaded yet; of the paper `name` with `paper` (1 or 0 each).
   * None: not there. */
  m.def("brush_pictures_at_once", [](const std::string &name, int mode, bool paper, int threads) -> py::object {
    const Brush *found = paper ? nullptr : brush_find(name);
    const Grain *grain = nullptr;
    for (const Grain &g : grains()) {
      grain = paper && g.name == name ? &g : grain;
    }
    if (!found && !grain) {
      return py::none();
    }
    Brush brush;
    if (found) {
      brush.name = found->name;
      brush.files = found->files;
      brush.data = found->data;
      brush.defaults = found->defaults;
    }
    else {
      grain->loaded = false;
      grain->image = BrushImage();
    }
    const int count = std::clamp(threads, 1, 64);
    std::vector<int> got(size_t(count), -1);
    std::atomic<int> waiting = count;
    std::vector<std::thread> workers;
    for (int i = 0; i < count; i++) {
      workers.emplace_back([&, i] {
        waiting--;
        while (waiting > 0) {
          std::this_thread::yield();
        }
        got[size_t(i)] = paper ? int(grain_image(name) != nullptr) : int(brush_images_read(brush, mode).size());
      });
    }
    for (std::thread &t : workers) {
      t.join();
    }
    return py::cast(got);
  }, py::arg("name"), py::arg("mode") = 0, py::arg("paper") = false, py::arg("threads") = 8);
  m.def("ipad_brush_preview", [](float width, float height) {
    return py::bytes(ipad_brush_preview_json(current_context(), width, height));
  });
  m.def("ipad_brush_shape_set", [](const std::string &name) { ipad_brush_shape_set(current_context(), name); });
  m.def("ipad_brush_shapes", []() {
    py::list out;
    for (const Brush &b : brushes()) {
      out.append(b.name);
    }
    return out;
  });
  m.def("ipad_brush_name", []() {
    const ToolSettings &ts = current_context().wm->tool_settings;
    return brush_display_name(tool_brush(ts).name);
  });
  /* Every setting of the tool's brush, so the brush button's picture follows any of them. */
  m.def("ipad_brush_key", []() {
    return brush_settings_to_json(tool_brush(current_context().wm->tool_settings));
  });
  m.def("websocket_accept", [](const std::string &key) { return ipad_websocket_accept(key); });
  m.def("websocket_frame", [](const py::bytes &payload, int opcode) {
    return py::bytes(ipad_websocket_frame(std::string(payload), opcode));
  });

  /* The timeline's rows with every row open: (depth, name, red, pinned). */
  m.def("timeline_key_header", []() {
    py::dict d;
    const KeyHeaderFocus focus = timeline_key_header_focus(current_context());
    static const char *const modes[] = {"NEW", "SELECTED", "PATH", "STRETCHES"};
    d["parts"] = timeline_key_header_parts();
    d["editing"] = focus.mode != 0;
    d["mode"] = std::string(modes[focus.mode]);
    d["label"] = focus.label;
    d["span"] = py::make_tuple(focus.start, focus.end);
    d["picked"] = focus.picked;
    d["count"] = timeline_selected_key_count(current_context());
    py::list targets;
    for (const MotionPathTarget &t : focus.targets) {
      targets.append(py::make_tuple(t.layer, t.bone, t.head, t.point));
    }
    d["targets"] = targets;
    const uint32_t c = key_header_color(focus.mode, false);
    d["color"] = py::make_tuple(int(c & 0xff), int((c >> 8) & 0xff), int((c >> 16) & 0xff));
    return d;
  });
  m.def("timeline_key_header_call", [](const std::string &idname, const std::map<std::string, std::string> &args) {
    OpArgs a;
    for (const auto &[k, val] : args) {
      a[k] = val;
    }
    return timeline_key_header_call(current_context(), idname, a);
  });
  m.def("interp_bezier_fit", [](const std::string &interp, const std::string &ease) -> py::object {
    KeySettings s;
    if (!interp_from_identifier(interp, &s.interp) || !ease_from_identifier(ease, &s.ease)) {
      throw py::value_error("unknown interpolation or ease");
    }
    BezierHandles h;
    if (!interp_bezier_fit(s, h)) {
      return py::none();
    }
    return py::make_tuple(h[0], h[1], h[2], h[3]);
  });
  /* A timeline header button's pictures, back to front: (svg name, 0xRRGGBB asked for, drawn as it is). */
  m.def("timeline_header_icon_parts", [](const std::string &button, bool on) {
    theme_shades_apply();
    py::list out;
    for (const TimelineIconPart &p : timeline_header_icon_parts(button, on)) {
      out.append(py::make_tuple(p.name, p.rgb, p.as_is));
    }
    return out;
  }, py::arg("button"), py::arg("on") = false);
  /* The picture a key of interpolation `interp` ("LINEAR") is drawn with in the timeline. */
  m.def("timeline_key_picture", [](const std::string &interp) { return timeline_key_picture(interp); });
  /* The bent stretches of layers `ids` (every channel): (from, start, to, selected) each, as the timeline waves them. */
  m.def("layers_bent_stretches", [](const std::vector<uint64_t> &ids) {
    Context &C = current_context();
    std::vector<Layer *> layers;
    for (const uint64_t id : ids) {
      if (Layer *l = layer_find(*C.document, id)) {
        layers.push_back(l);
      }
    }
    py::list out;
    for (const BentStretch &b : layers_bent_stretches(layers)) {
      out.append(py::make_tuple(b.from, b.start, b.to, b.selected));
    }
    return out;
  });
  /* The points of a bent stretch's wave from x0 to x1 on y, for keys r pixels from middle to top. */
  m.def("timeline_wave_pieces", [](const std::vector<std::array<float, 3>> &spans) {
    py::list out;
    for (const WavePiece &p : timeline_wave_pieces(spans)) {
      out.append(py::make_tuple(p.index, p.x0, p.x1));
    }
    return out;
  });
  m.def("timeline_bent_wave_points", [](float x0, float x1, float y, float r) {
    std::vector<ImVec2> points;
    timeline_bent_wave_points(x0, x1, y, r, points);
    py::list out;
    for (const ImVec2 &p : points) {
      out.append(py::make_tuple(p.x, p.y));
    }
    return out;
  });
  m.def("timeline_key_menu", [](int row, int frame) { return timeline_key_menu_top(current_context(), row, frame); });
  m.def("timeline_key_press", [](int row, int frame, int to_frame, bool ctrl, bool shift, bool double_click,
                                  bool ripple, bool alt, const std::string &typed) {
    return timeline_key_press_simulate(current_context(), row, frame, to_frame, ctrl, shift, double_click, ripple, alt,
                                       typed);
  });
  m.def("timeline_hidden", []() { return timeline_hidden_count(current_context()); });
  m.def("timeline_last_row", []() { return timeline_last_row(); });
  m.def("timeline_rows_scrolled", [](float scroll, float wheel, float row_h, int rows, float rows_h) {
    return timeline_rows_scrolled(scroll, wheel, row_h, rows, rows_h);
  });
  m.def("timeline_scrollbar_drag", [](float start, float end, int part, float frames) {
    return timeline_scrollbar_drag(start, end, part, frames);
  });
  m.def("timeline_row_fold", [](int row, bool open) { return timeline_row_fold_at(current_context(), row, open); });
  m.def("timeline_row_chain", [](int row) { return timeline_row_chain_at(current_context(), row); });
  m.def("timeline_row_path_show", [](int row) { return timeline_row_path_show_at(current_context(), row); });
  m.def("timeline_clear_question", []() { return timeline_clear_question(*current_context().document); });
  m.def("timeline_paste_question", []() { return timeline_paste_question(*current_context().document); });
  m.def("action_menu_rows", [](const std::string &filter) {
    static const char *const arrows[] = {"RIGHT", "LEFT", "UP", "DOWN"};
    py::list out;
    for (const ActionMenuRow &r : action_menu_rows(*current_context().document, filter)) {
      py::dict d;
      d["tab"] = r.tab;
      d["rig"] = r.rig;
      d["rig_heading"] = r.rig_heading;
      d["group"] = r.group;
      d["group_kind"] = r.group_kind;
      d["name"] = r.name;
      d["add"] = r.add;
      d["arrow"] = r.arrow >= 0 && r.arrow < 4 ? py::object(py::str(arrows[r.arrow])) : py::object(py::none());
      d["full_turn"] = r.full_turn;
      d["strength"] = r.strength >= 0.0f ? py::object(py::float_(r.strength)) : py::object(py::none());
      out.append(d);
    }
    return out;
  }, py::arg("filter") = "");
  m.def("action_menu_tab", []() { return action_menu_tab_opening(*current_context().document); });
  m.def("timeline_double_click_keys", [](bool double_click, bool alt) { return timeline_double_click_keys(double_click, alt); });
  /* An Alt click (Shift Alt with shift=True) on `frame` of row `row` of timeline_rows(True). */
  m.def("timeline_row_alt_click", [](int row, int frame, bool shift) {
    return timeline_row_alt_click(current_context(), row, frame, shift);
  }, py::arg("row"), py::arg("frame"), py::arg("shift") = false);
  m.def("timeline_rows", [](bool as_shown) {
    py::list result;
    for (const TimelineRowInfo &row : timeline_rows_list(current_context(), as_shown)) {
      py::dict d;
      d["depth"] = row.depth;
      d["name"] = row.name;
      d["red"] = row.red;
      d["pinned"] = row.pinned;
      d["changed"] = row.changed;
      d["layer"] = row.layer;
      d["fold"] = row.fold;
      d["open"] = row.open;
      d["summary"] = row.summary;
      d["label"] = row.label;
      d["dim"] = row.dim;
      d["holds_pick"] = row.holds_pick;
      d["teal"] = row.teal.second > row.teal.first ? py::object(py::make_tuple(row.teal.first, row.teal.second)) : py::none();
      py::list teal_spans;
      for (const auto &[start, end, active] : row.teal_spans) {
        teal_spans.append(py::make_tuple(start, end, active));
      }
      d["teal_spans"] = teal_spans;
      py::list waves;
      for (const auto &[from, to, look] : row.waves) {
        waves.append(py::make_tuple(from, to, look));
      }
      d["waves"] = waves;
      d["frames"] = row.frames;
      d["chain"] = row.chain;
      d["hollow_frames"] = row.hollow_frames;
      d["stretch_pickable"] = row.stretch_pickable;
      result.append(d);
    }
    return result;
  });
  /* The main loop's live dynamics, for tests: `seconds` of real time. Returns whether it is
   * running, and the active bone layer's dynamic bones' angles as shown (by name). */
  m.def("dynamics_live_tick", [](double seconds) {
    Document &doc = *current_context().document;
    dynamics_live_tick(doc, seconds, true);
    py::dict angles;
    if (const Layer *layer = layer_find(doc, doc.active_layer)) {
      for (const auto &[id, state] : layer->dynamics_now) {
        if (const Bone *b = bone_find(*layer, id)) {
          angles[py::str(b->name)] = state.angle;
        }
      }
    }
    return py::make_tuple(dynamics_live_running(), angles);
  });
  m.def("layer_channel_pinned", [](uint64_t id, const std::string &path) {
    Layer *layer = layer_find(*current_context().document, id);
    if (!layer) {
      throw py::key_error("no layer " + std::to_string(id));
    }
    return layer_channel_pinned(*layer, path);
  });

  m.def("file_state", []() {
    Context &C = current_context();
    return py::make_tuple(C.wm->filepath, document_is_dirty(C));
  });

  m.def("ops_poll", [](const std::string &idname) {
    const OperatorType *ot = operators().find(idname);
    if (!ot) {
      throw py::key_error("Operator not found: " + idname);
    }
    return operator_poll(current_context(), *ot);
  });

  m.def("ops_list", []() {
    py::list result;
    for (const OperatorType &ot : operators().all()) {
      py::dict info;
      info["idname"] = ot.idname;
      info["name"] = ot.name;
      info["description"] = ot.description;
      info["is_python"] = ot.is_python;
      /* Its options (ops/op_options.cc), which of them its panel shows, and whether it needs a mouse. */
      py::list options;
      for (const OpOption &option : operator_options(ot)) {
        py::dict d;
        d["name"] = option.name;
        d["type"] = option.type;
        d["choices"] = option.choices;
        d["description"] = option.description;
        d["internal"] = option.internal;
        options.append(d);
      }
      info["options"] = options;
      py::list panel;
      for (const OpProperty &p : ot.props) {
        panel.append(p.name);
      }
      info["panel"] = panel;
      info["mouse_only"] = operator_mouse_only(ot.idname);
      info["undo"] = (ot.flag & OPTYPE_UNDO) != 0;
      result.append(info);
    }
    return result;
  });
  /* The names an operator's options go by, or None for an operator that isn't there. */
  m.def("ops_option_names", [](const std::string &idname) -> py::object {
    const OperatorType *ot = operators().find(idname);
    if (!ot) {
      return py::none();
    }
    py::list names;
    for (const OpOption &option : operator_options(*ot)) {
      names.append(option.name);
    }
    return names;
  });
  m.def("ops_options_listed", []() { return operator_options_listed(); });

  m.def(
      "register_operator",
      [](const std::string &idname, const std::string &name, const std::string &description,
         const std::vector<std::string> &options, py::object poll, py::object execute) {
        if (!operator_idname_valid(idname)) {
          throw py::value_error("Invalid idname '" + idname + "': use lowercase 'category.name'");
        }
        if (const OperatorType *there = operators().find(idname); there && !there->is_python) {
          throw py::value_error("'" + idname + "' is one of the app's own operators: give yours another idname");
        }
        OperatorType ot;
        ot.idname = idname;
        ot.name = name;
        ot.description = description;
        ot.is_python = true;
        for (const std::string &option : options) {
          if (option == "REGISTER") {
            ot.flag |= OPTYPE_REGISTER;
          }
          else if (option == "UNDO") {
            ot.flag |= OPTYPE_UNDO;
          }
          else {
            throw py::value_error("Unknown bl_options entry '" + option + "'");
          }
        }
        if (!poll.is_none()) {
          ot.poll = [poll, idname](Context &C) {
            try {
              return py::bool_(poll(py::cast(&C, py::return_value_policy::reference))).cast<bool>();
            }
            catch (py::error_already_set &error) {
              report(ReportType::Error, "Error in poll of " + idname + ":\n" + format_exception(error));
              return false;
            }
          };
        }
        ot.exec = [execute, idname](Context &C) {
          g_python_runs++;
          try {
            const std::string status =
                execute(py::cast(&C, py::return_value_policy::reference)).cast<std::string>();
            return op_status_from_name(status);
          }
          catch (py::error_already_set &error) {
            report(ReportType::Error, "Error in " + idname + ":\n" + format_exception(error));
            return OpStatus::Cancelled;
          }
        };
        operators().add(std::move(ot));
      },
      py::arg("idname"), py::arg("name"), py::arg("description"), py::arg("options"), py::arg("poll"),
      py::arg("execute"));

  m.def("unregister_operator", [](const std::string &idname) {
    const OperatorType *there = operators().find(idname);
    return there && there->is_python && operators().remove(idname);
  });

  m.def(
      "keymap_add",
      [](const std::string &keymap, const std::string &idname, const std::string &type, bool ctrl, bool shift,
         bool alt) {
        keymaps().add(keymap, {idname, {to_upper(type), ctrl, shift, alt}});
      },
      py::arg("keymap"), py::arg("idname"), py::arg("type"), py::arg("ctrl") = false, py::arg("shift") = false,
      py::arg("alt") = false);

  m.def("keymap_items", []() {
    py::list result;
    for (const auto &[keymap, items] : keymaps().all()) {
      for (const KeyMapItem &item : items) {
        result.append(py::make_tuple(keymap, item.idname, key_event_label(item.event)));
      }
    }
    return result;
  });

  /* R on the picked bones as the viewport's drag does it, one mouse update per angle (degrees, from
   * where the drag began), then confirmed (for tests: a real drag needs a mouse). */
  m.def("debug_rotate_bones", [](uint64_t id, const std::vector<float> &degrees) {
    Context &C = current_context();
    Layer *armature = layer_find(*C.document, id);
    if (!armature || !armature->is_bone_layer()) {
      throw py::value_error("not a bone layer");
    }
    const std::vector<Bone> original = armature->bones;
    const bool setup = C.document->frame_current == 0;
    for (const float d : degrees) {
      armature_rotate_selected(*armature, original, d * PI / 180.0f, setup);
      animation_refresh_action_bones(*C.document);
      /* The frame after it, as the main loop does. */
      animation_sync(*C.document);
    }
    C.undo->push("Rotate Bones", *C.document);
  });
  /* G on the picked bones as the viewport's drag does it, one mouse update per (dx, dy) (bone layer space, from where
   * the drag began), then confirmed. Returns where bone `watch` (its knob, for a controller) is drawn after each
   * update, in the bone layer's space: in the main loop's order, the frame synced first, then the drag's update, then
   * the drawing, nothing synced in between (for tests: a real drag needs a mouse). With `watch_layer`, where that
   * layer's drawing is drawn instead: the middle of its points. */
  m.def("debug_move_bones", [](uint64_t id, const std::vector<std::pair<float, float>> &deltas, const std::string &watch,
                               uint64_t watch_layer) {
    Context &C = current_context();
    Layer *armature = layer_find(*C.document, id);
    if (!armature || !armature->is_bone_layer()) {
      throw py::value_error("not a bone layer");
    }
    const std::vector<Bone> original = armature->bones;
    const bool setup = C.document->frame_current == 0;
    py::list drawn;
    animation_action_bone_drag_begin(*C.document);
    for (const auto &[dx, dy] : deltas) {
      animation_sync(*C.document);
      armature = layer_find(*C.document, id);
      armature_grab_selected(*armature, original, float2{dx, dy}, setup);
      animation_drag_refresh(*C.document);
      const Bone *b = bone_find_by_name(*armature, watch);
      const std::vector<BonePose> poses = armature_pose(*armature, setup);
      const BonePose *p = b ? bone_pose_find(poses, b->id) : nullptr;
      float2 at = !p ? float2() : bone_is_controller(*b) ? p->knob.apply({0, 0}) : p->head;
      if (const Layer *l = watch_layer ? layer_find(*C.document, watch_layer) : nullptr) {
        const VectorDrawing d = layer_evaluated_drawing(*C.document, *l, false);
        at = float2();
        for (const MeshPoint &mp : d.points) {
          at = at + mp.pos / float(d.points.size());
        }
      }
      drawn.append(py::make_tuple(at.x, at.y));
    }
    animation_action_bone_drag_end();
    C.undo->push("Move Bones", *C.document);
    return drawn;
  }, py::arg("id"), py::arg("deltas"), py::arg("watch"), py::arg("watch_layer") = 0);
  /* Crashes on purpose, to try the crash report (oanim.wm.debug_crash). */
  m.def("debug_crash", []() {
    volatile bool go = true;
    if (go) {
      crash_now();
    }
  });
  /* A file dropped on the window at (x, y), as from Explorer (oanim.wm.drop_simulate): the same SDL
   * event, handled on the next frame. */
  m.def("drop_simulate", [](const std::string &path, float x, float y) {
    /* SDL keeps the pointer until the event is handled. */
    static std::vector<std::unique_ptr<std::string>> paths;
    paths.push_back(std::make_unique<std::string>(path));
    SDL_Event e{};
    e.type = SDL_EVENT_DROP_FILE;
    e.drop.x = x;
    e.drop.y = y;
    e.drop.data = paths.back()->c_str();
    return SDL_PushEvent(&e);
  });
  /* Test hook: the window losing the keyboard's focus, or getting it (another window coming up mid-drag). */
  m.def("focus_simulate", [](bool focused) {
    int count = 0;
    SDL_Window **windows = SDL_GetWindows(&count);
    SDL_Event e{};
    e.type = focused ? SDL_EVENT_WINDOW_FOCUS_GAINED : SDL_EVENT_WINDOW_FOCUS_LOST;
    e.window.windowID = count > 0 ? SDL_GetWindowID(windows[0]) : 0;
    SDL_free(windows);
    return SDL_PushEvent(&e);
  });
  /* Test hook: a key pressed on a Mac with `cmd`, `ctrl`, `shift` and `alt` held, as the app takes it: (its name, ctrl,
   * shift, alt), or None where it is macOS's (wm/mac_keys.hh). */
  m.def("mac_key", [](const std::string &name, bool cmd, bool ctrl, bool shift, bool alt) -> py::object {
    SDL_KeyboardEvent key{};
    key.key = SDL_GetKeyFromName(name.c_str());
    if (key.key == SDLK_UNKNOWN) {
      throw py::value_error("no key named '" + name + "'");
    }
    key.down = true;
    key.mod = SDL_Keymod((cmd ? SDL_KMOD_LGUI : 0) | (ctrl ? SDL_KMOD_LCTRL : 0) | (shift ? SDL_KMOD_LSHIFT : 0) |
                         (alt ? SDL_KMOD_LALT : 0));
    if (!mac_key_event(key)) {
      return py::none();
    }
    return py::make_tuple(std::string(SDL_GetKeyName(key.key)), (key.mod & SDL_KMOD_CTRL) != 0,
                          (key.mod & SDL_KMOD_SHIFT) != 0, (key.mod & SDL_KMOD_ALT) != 0);
  }, py::arg("name"), py::arg("cmd") = false, py::arg("ctrl") = false, py::arg("shift") = false,
     py::arg("alt") = false);
  /* A key pressed and let go as the keyboard sends it (oanim.wm.key_press_simulate): SDL events, so
   * ImGui sees them too, handled on the next frames. `name` is SDL's key name ("Tab", "A"). */
  m.def("key_press_simulate", [](const std::string &name, bool ctrl, bool shift, bool alt) {
    const SDL_Keycode key = SDL_GetKeyFromName(name.c_str());
    if (key == SDLK_UNKNOWN) {
      throw py::value_error("no key named '" + name + "'");
    }
    SDL_Keymod mod = SDL_KMOD_NONE;
    if (ctrl) {
      mod |= SDL_KMOD_LCTRL;
    }
    if (shift) {
      mod |= SDL_KMOD_LSHIFT;
    }
    if (alt) {
      mod |= SDL_KMOD_LALT;
    }
    /* For the main window, as the keyboard's are: ImGui takes only keys for a window of its. */
    int count = 0;
    SDL_Window **windows = SDL_GetWindows(&count);
    const SDL_WindowID window = windows && count > 0 ? SDL_GetWindowID(windows[0]) : 0;
    SDL_free(windows);
    for (const bool down : {true, false}) {
      SDL_Event e{};
      e.type = down ? SDL_EVENT_KEY_DOWN : SDL_EVENT_KEY_UP;
      e.key.windowID = window;
      e.key.key = key;
      e.key.scancode = SDL_GetScancodeFromKey(key, nullptr);
      e.key.mod = mod;
      e.key.down = down;
      SDL_PushEvent(&e);
    }
  });
  /* The project's Viewport Shading (oanim.wm.shading / set_shading). */
  m.def("shading", []() {
    const ViewportShading &sh = current_context().document->shading;
    py::dict d;
    d["layer_caching"] = sh.layer_caching;
    d["frame_cache"] = sh.frame_cache;
    d["mode"] = sh.rendered() ? "RENDERED" : sh.wireframe() ? "WIREFRAME" : "SOLID";
    d["random_wire_colors"] = sh.random_wire_colors;
    d["solid_line_art"] = sh.solid_line_art;
    d["gpu_geometry"] = sh.gpu_geometry;
    d["camera_quality"] = sh.camera_quality == CameraQuality::Fast   ? "FAST"
                          : sh.camera_quality == CameraQuality::High ? "HIGH"
                                                                     : "DEFAULT";
    return d;
  });
  /* set_shading(name, value): True or False, or for "camera_quality" "FAST", "DEFAULT" or "HIGH", for "mode" "WIREFRAME",
   * "SOLID" or "RENDERED" ("camera_detail", True or False, the mode as it was named before: Camera is Rendered). */
  m.def("set_shading", [](const std::string &name, py::object value) {
    Context &C = current_context();
    ViewportShading &sh = C.document->shading;
    if (name == "camera_quality") {
      const std::string q = value.cast<std::string>();
      if (q == "FAST") {
        sh.camera_quality = CameraQuality::Fast;
      }
      else if (q == "DEFAULT") {
        sh.camera_quality = CameraQuality::Default;
      }
      else if (q == "HIGH") {
        sh.camera_quality = CameraQuality::High;
      }
      else {
        throw py::value_error("camera_quality is FAST, DEFAULT or HIGH, not '" + q + "'");
      }
      C.undo->mark_changed();
      return;
    }
    if (name == "mode") {
      const std::string mode = value.cast<std::string>();
      if (mode != "WIREFRAME" && mode != "SOLID" && mode != "RENDERED") {
        throw py::value_error("mode is WIREFRAME, SOLID or RENDERED, not '" + mode + "'");
      }
      sh.mode_set(mode == "WIREFRAME" ? ShadingMode::Wireframe :
                  mode == "SOLID"     ? ShadingMode::Solid :
                                        ShadingMode::Rendered);
      C.undo->mark_changed();
      return;
    }
    const bool on = value.cast<bool>();
    if (name == "layer_caching") {
      sh.layer_caching = on;
    }
    else if (name == "frame_cache") {
      sh.frame_cache = on;
    }
    else if (name == "camera_detail") {
      sh.mode_set(on ? ShadingMode::Rendered : ShadingMode::Solid);
    }
    else if (name == "random_wire_colors") {
      sh.random_wire_colors = on;
    }
    else if (name == "solid_line_art") {
      sh.solid_line_art = on;
    }
    else if (name == "gpu_geometry") {
      sh.gpu_geometry = on;
    }
    else {
      throw py::value_error("no Viewport Shading setting '" + name +
                            "' (mode, random_wire_colors, solid_line_art, layer_caching, frame_cache, camera_quality, gpu_geometry)");
    }
    C.undo->mark_changed();
  });
  /* Render statistics (oanim.wm.set_render_stats / render_stats), for benchmarks. */
  m.def("set_render_stats", [](bool on) { render_stats_set(on); });
  m.def("fill_covers", [](const std::vector<std::pair<float, float>> &outline) {
    std::vector<float2> polygon;
    for (const auto &[x, y] : outline) {
      polygon.emplace_back(x, y);
    }
    std::vector<Vertex> triangles;
    tessellate_fill(polygon, Color{}, 0.0f, triangles);
    double area = 0.0;
    for (size_t i = 0; i + 2 < triangles.size(); i += 3) {
      const Vertex &a = triangles[i], &b = triangles[i + 1], &c = triangles[i + 2];
      area += std::abs((double(b.x) - a.x) * (double(c.y) - a.y) - (double(b.y) - a.y) * (double(c.x) - a.x)) * 0.5;
    }
    return area;
  });
  /* Where the UI's last `frames` frames went (core/profile.hh): [(section, mean ms, slowest ms, calls)], slowest first. */
  m.def("profile", [](int frames) {
    py::list out;
    for (const ProfileSection &p : profile_last(frames)) {
      out.append(py::make_tuple(p.name, p.mean_ms, p.max_ms, p.calls));
    }
    return out;
  });
  m.def("profile_clear", []() { profile_clear(); });
  /* The last `frames` frames one by one, oldest first: [{section: ms}]. */
  m.def("profile_frames", [](int frames) {
    py::list out;
    for (const auto &f : profile_frames(frames)) {
      py::dict d;
      for (const auto &[name, ms] : f) {
        d[py::str(name)] = ms;
      }
      out.append(d);
    }
    return out;
  });
  /* What the deforms' dearest steps cost since the last clear (vector_deform_counts). */
  m.def("deform_counts", []() {
    const VectorDeformCounts c = vector_deform_counts();
    py::dict d;
    d["points"] = c.points;
    d["cell_solves"] = c.cell_solves;
    d["cell_measures"] = c.cell_measures;
    d["side_tests"] = c.side_tests;
    d["builds"] = c.builds;
    d["builds_shared"] = c.builds_shared;
    d["grid_places"] = c.grid_places;
    d["band_places"] = c.band_places;
    d["shape_fits"] = bone_shape_fits_count();
    return d;
  });
  m.def("deform_counts_clear", []() {
    vector_deform_counts_clear();
    bone_shape_fits_count_clear();
  });
  m.def("reference_frames_looked", []() { return reference_frames_looked(); });
  m.def("motion_path_places", []() {
    const MotionPathPlaces c = motion_path_places();
    py::dict d;
    d["places"] = c.places;
    d["threads"] = c.threads;
    d["frames"] = c.frames;
    d["copies"] = c.copies;
    d["fits"] = c.fits;
    d["offsets"] = c.offsets;
    d["drawing_walks"] = c.drawing_walks;
    return d;
  });
  m.def("motion_path_places_clear", []() { motion_path_places_clear(); });
  m.def("motion_path_own_from_keys", [](bool on) { motion_path_own_from_keys(on); });
  /* What the drawings' channels say kept between frames (on), or worked out on every ask (off): for tests comparing
   * the two. */
  m.def("motion_path_drawings_kept", [](bool on) { motion_path_live_document(on ? current_context().document : nullptr); });
  /* Layers' drawings bent side by side as a render bends them (layers_evaluated_drawings): for each its points and its
   * curves' handles where they show (the bones' rigid move put back), and how many threads took part. */
  m.def(
      "layers_evaluated_together",
      [](const std::vector<uint64_t> &ids, bool render) {
        Document &doc = *current_context().document;
        animation_sync(doc);
        std::vector<const Layer *> layers;
        for (const uint64_t id : ids) {
          const Layer *layer = layer_find(doc, id);
          if (!layer) {
            throw py::key_error("no layer " + std::to_string(id));
          }
          layers.push_back(layer);
        }
        int threads = 0;
        const std::vector<EvaluatedDrawing> made = layers_evaluated_drawings(doc, layers, render, &threads);
        py::list out;
        for (const EvaluatedDrawing &e : made) {
          py::list points, handles;
          for (const MeshPoint &p : e.drawing.points) {
            const float2 at = e.rigid.apply(p.pos);
            points.append(py::make_tuple(at.x, at.y));
          }
          for (const Curve &c : e.drawing.curves) {
            for (const CurvePoint &cp : c.points) {
              const float2 a = e.rigid.apply_vector(cp.handle_in), b = e.rigid.apply_vector(cp.handle_out);
              handles.append(py::make_tuple(a.x, a.y, b.x, b.y));
            }
          }
          out.append(py::make_tuple(points, handles));
        }
        return py::make_tuple(out, threads);
      },
      py::arg("ids"), py::arg("render") = false);
  /* The control points the Motion Path tool draws for the paths shown: where each is and where the path is on its
   * nearest frame, and its handles' tips (document space). */
  m.def("motion_path_controls", [](bool kept) {
    Context &C = current_context();
    py::list out;
    std::optional<MotionPathPlacesScope> scope;
    if (kept) {
      g_hook_kept.sync(*C.document, C.undo ? C.undo->content_change_count() : 0);
      scope.emplace(g_hook_kept.places);
    }
    for (const MotionPathTarget &t : motion_path_targets(C)) {
      for (const MotionPathControl &c : motion_path_controls(*C.document, t)) {
        py::dict d;
        d["layer"] = t.layer;
        d["end"] = c.end;
        d["index"] = c.index;
        d["near_frame"] = c.near_frame;
        d["at"] = py::make_tuple(c.at.x, c.at.y);
        d["curve"] = py::make_tuple(c.curve.x, c.curve.y);
        d["in_tip"] = py::make_tuple(c.in_tip.x, c.in_tip.y);
        d["out_tip"] = py::make_tuple(c.out_tip.x, c.out_tip.y);
        out.append(d);
      }
    }
    return out;
  }, py::arg("kept") = false);
  m.def("profile_enable", [](bool on) { profile_enable(on); });
  /* Closes a "frame" of the profile by hand: a background run has no UI frames. */
  m.def("profile_frame_end", []() { profile_frame_end(); });
  /* GPU memory held by kind (gpu::memory_held): {kind: (bytes, images)}. */
  /* Test hook: the spare targets every renderer takes from: [(width, height, samples, half floats, bytes, seconds since
   * let go of)]. */
  m.def("gpu_spares", []() {
    py::list out;
    for (const gpu::SpareHeld &h : gpu::spares_held()) {
      out.append(py::make_tuple(h.width, h.height, h.samples, h.float_color, h.bytes, h.age));
    }
    return out;
  });
  /* Test hook: render targets made new and spares deleted so far (gpu::targets_made). */
  m.def("gpu_targets", []() {
    const gpu::TargetsMade t = gpu::targets_made();
    py::dict out;
    out["made"] = t.made;
    out["made_bytes"] = t.made_bytes;
    out["deleted"] = t.deleted;
    out["deleted_bytes"] = t.deleted_bytes;
    out["slots_grown"] = t.slots_grown;
    out["slots_grown_bytes"] = t.slots_grown_bytes;
    return out;
  });
  /* Measuring hook: what spares may hold, in MB (`most`, `held` while deletes are held), whether new loose images grow
   * over the spares they outgrew (`outgrow`), and what deletes waiting while held may hold, in MB (`waiting`, 0 for no
   * limit), and whether a loose image's spare is measured against the size it would be stored at (`fit_stored`); None
   * leaves each. Returns (most, held, outgrow, waiting, fit_stored). */
  m.def("gpu_spare_budget", [](py::object most, py::object held, py::object outgrow, py::object waiting,
                                 py::object fit_stored) {
    gpu::SpareBudget b = gpu::spare_budget();
    if (!waiting.is_none()) {
      b.waiting_most = waiting.cast<int64_t>() << 20;
    }
    if (!most.is_none()) {
      b.most = most.cast<int64_t>() << 20;
    }
    if (!held.is_none()) {
      b.held_most = held.cast<int64_t>() << 20;
    }
    if (!outgrow.is_none()) {
      b.outgrow = outgrow.cast<bool>();
    }
    if (!fit_stored.is_none()) {
      b.fit_stored = fit_stored.cast<bool>();
    }
    gpu::spare_budget_set(b);
    return py::make_tuple(b.most >> 20, b.held_most >> 20, b.outgrow, b.waiting_most >> 20, b.fit_stored);
  }, py::arg("most") = py::none(), py::arg("held") = py::none(), py::arg("outgrow") = py::none(),
     py::arg("waiting") = py::none(), py::arg("fit_stored") = py::none());
  /* Test hook: render images borrowing shared depth slots (`on`; None leaves it) or each its own (gpu::depth_slots_set),
   * and the slots: (width, height, samples, busy, seconds unused). Images made before a switch keep their way. */
  m.def("gpu_depth_slots", [](py::object on) {
    if (!on.is_none()) {
      gpu::depth_slots_set(on.cast<bool>());
    }
    py::list out;
    for (const gpu::DepthSlotHeld &s : gpu::depth_slots_held()) {
      out.append(py::make_tuple(s.width, s.height, s.samples, s.busy, s.idle));
    }
    return py::make_tuple(gpu::depth_slots_on(), out);
  }, py::arg("on") = py::none());
  /* Test hook: deletes of GPU images held from now (`hold`, as a view moving does: gpu::deletes_hold), spares tidied
   * (`tidy`, as after every frame: a delete that waited done, one a call); how many deletes wait. */
  m.def("gpu_deletes", [](bool hold, bool tidy) {
    if (hold) {
      gpu::deletes_hold();
    }
    if (tidy) {
      gpu::spares_tidy();
    }
    return gpu::deletes_waiting();
  }, py::arg("hold") = false, py::arg("tidy") = false);
  /* Test hook: the bytes the deletes waiting (gpu_deletes) hold. */
  m.def("gpu_deletes_bytes", []() { return gpu::deletes_waiting_bytes(); });
  m.def("gpu_meshes", []() {
    const gpu::MeshesMade m = gpu::meshes_made();
    py::dict out;
    out["meshes"] = m.meshes;
    out["bytes"] = m.bytes;
    out["buffers"] = m.buffers;
    out["color_bytes"] = m.color_bytes;
    out["batch_bytes"] = m.batch_bytes;
    out["brush_bytes"] = m.brush_bytes;
    return out;
  });
  /* A Save As dialog's answer, as if typed in it (wm/file_dialog.hh): saved at once, or held on the Replace prompt when
   * the extension added names a file that is there. */
  m.def("save_dialog_answer", [](const std::string &path, const std::string &idname) {
    file_dialog_save_chosen(
        path, "oanim",
        [idname](const std::string &chosen) {
          OpArgs args;
          args["filepath"] = chosen;
          operator_call(current_context(), idname, args);
        },
        "sky");
  }, py::arg("path"), py::arg("idname") = "wm.save_as_mainfile");
  m.def("file_overwrite_pending", []() { return file_dialog_overwrite_pending(); });
  m.def("file_overwrite_answer", [](bool replace) { file_dialog_overwrite_answer(replace); });
  /* Test hook: where a dialog starts on a Mac. */
  m.def("file_dialog_start", [](const std::string &name, const std::string &document, const std::string &last) {
    return file_dialog_start(name, document, last);
  });
  m.def("file_save_target", [](const std::string &path, const std::string &pattern, const std::string &keep) {
    std::string target;
    const bool ask = file_dialog_save_target(path, pattern.c_str(), &target, keep.c_str());
    return py::make_tuple(target, ask);
  }, py::arg("path"), py::arg("pattern"), py::arg("keep") = "");
  m.def("gpu_memory", []() {
    py::dict out;
    for (const gpu::MemoryHeld &k : gpu::memory_held()) {
      out[py::str(k.kind)] = py::make_tuple(k.bytes, k.count);
    }
    /* NVIDIA's own counts (GL_NVX_gpu_memory_info), in KB: free video memory, and how often and how much the driver
     * has moved off the card since starting. */
    if (SDL_GL_GetCurrentContext()) {
      GLint available = -1, evictions = -1, evicted = -1;
      while (glGetError() != GL_NO_ERROR) {
      }
      glGetIntegerv(0x9049, &available);
      glGetIntegerv(0x904A, &evictions);
      glGetIntegerv(0x904B, &evicted);
      if (glGetError() == GL_NO_ERROR) {
        out["_available_kb"] = available;
        out["_evictions"] = evictions;
        out["_evicted_kb"] = evicted;
      }
    }
    return out;
  });
  m.def("render_stats", []() {
    py::list out;
    for (const RenderStats &r : render_stats_take()) {
      py::dict d;
      d["width"] = r.width;
      d["height"] = r.height;
      d["final"] = r.final_render;
      d["cpu_ms"] = r.cpu_ms;
      d["prepare_ms"] = r.prepare_ms;
      d["evaluate_ms"] = r.evaluate_ms;
      d["make_ms"] = r.make_ms;
      d["mask_make_ms"] = r.mask_make_ms;
      d["outline_ms"] = r.outline_ms;
      d["earcut_ms"] = r.earcut_ms;
      d["fan_ms"] = r.fan_ms;
      d["stroke_ms"] = r.stroke_ms;
      d["drawings_made"] = r.drawings_made;
      d["gpu_ms"] = r.gpu_ms;
      d["redrawn"] = r.partial ? py::object(py::make_tuple(r.partial_box[0], r.partial_box[1], r.partial_box[2],
                                                           r.partial_box[3]))
                               : py::object(py::none());
      d["whole_reason"] = r.whole_reason;
      d["cached"] = r.cached;
      d["frame"] = r.frame;
      d["key"] = r.key;
      d["changed"] = r.changed;
      py::dict gpu, cpu, calls;
      for (const gpu::Timing &t : r.kinds) {
        gpu[py::str(t.kind)] = t.gpu_ms;
        cpu[py::str(t.kind)] = t.cpu_ms;
        calls[py::str(t.kind)] = t.calls;
      }
      d["gpu"] = gpu;
      d["cpu"] = cpu;
      d["calls"] = calls;
      out.append(d);
    }
    return out;
  });
  /* Characters typed (oanim.wm.text_simulate), as the keyboard's text input sends them. */
  m.def("text_simulate", [](const std::string &text) { ImGui::GetIO().AddInputCharactersUTF8(text.c_str()); });
  /* Files being dragged over the window at (x, y) (oanim.wm.file_drag_simulate): the previews show
   * them as for a drag from Explorer. No files: the drag ends. */
  m.def("file_drag_simulate", [](const std::vector<std::string> &files, float x, float y) {
    file_drag_set({!files.empty(), files, x, y});
  });
  /* Queues a mouse move (button -1) or press/release (oanim.wm.mouse_simulate), one per frame. */
  m.def(
      "mouse_simulate",
      [](float x, float y, int button, bool down, bool ctrl, bool alt, bool shift, float wheel, const py::object &pen,
         bool eraser, bool pen_down, std::pair<float, float> scroll, float pinch, bool double_tap, bool natural) {
        WindowManager::SimulatedMouse e{x, y, button, down, ctrl, alt, shift, wheel};
        e.scroll_x = scroll.first;
        e.scroll_y = scroll.second;
        e.scroll_natural = natural;
        e.pinch = pinch;
        e.double_tap = double_tap;
        if (!pen.is_none()) {
          /* (x, y, pressure, tilt_x, tilt_y, time), all but x and y optional. */
          e.has_pen = true;
          e.pen_eraser = eraser;
          e.pen_down = pen_down;
          for (const py::handle item : pen) {
            const py::sequence v = py::reinterpret_borrow<py::sequence>(item);
            PenSample sample;
            sample.x = v[0].cast<float>();
            sample.y = v[1].cast<float>();
            sample.pressure = v.size() > 2 ? std::clamp(v[2].cast<float>(), 0.0f, 1.0f) : 1.0f;
            sample.tilt_x = v.size() > 3 ? v[3].cast<float>() : 0.0f;
            sample.tilt_y = v.size() > 4 ? v[4].cast<float>() : 0.0f;
            sample.time = v.size() > 5 ? v[5].cast<double>() + pen_now() : 0.0;
            e.pen.push_back(sample);
          }
        }
        current_context().wm->mouse_simulated.push_back(std::move(e));
      },
      py::arg("x"), py::arg("y"), py::arg("button"), py::arg("down"), py::arg("ctrl"), py::arg("alt"),
      py::arg("shift"), py::arg("wheel"), py::arg("pen") = py::none(), py::arg("eraser") = false,
      py::arg("pen_down") = false, py::arg("scroll") = std::pair<float, float>(0.0f, 0.0f), py::arg("pinch") = 0.0f,
      py::arg("double_tap") = false, py::arg("natural") = true);
  /* Test hooks: what a trackpad's gestures make of the views (wm/trackpad.hh). */
  m.def("trackpad_view_zoom", [](float pinch, float x, float y, bool natural, float speed, bool invert) {
    return trackpad_view_zoom(pinch, {x, y, natural}, speed, invert);
  }, py::arg("pinch") = 0.0f, py::arg("x") = 0.0f, py::arg("y") = 0.0f, py::arg("natural") = true,
        py::arg("speed") = 1.0f, py::arg("invert") = false);
  m.def("trackpad_span_zoom", [](float pinch, float x, float y, bool natural, bool invert) {
    const ImVec2 by = trackpad_span_zoom(pinch, {x, y, natural}, invert);
    return py::make_tuple(by.x, by.y);
  }, py::arg("pinch") = 0.0f, py::arg("x") = 0.0f, py::arg("y") = 0.0f, py::arg("natural") = true,
        py::arg("invert") = false);
  m.def("trackpad_reach", [](float x, float y) { return trackpad_reach({x, y, true}); });
  m.def("timeline_trackpad", [](float start, float end, float at, float width, float x, float y, float pinch, bool ctrl) {
    timeline_trackpad(start, end, at, width, {x, y, true}, pinch, ctrl, false);
    return py::make_tuple(start, end);
  }, py::arg("start"), py::arg("end"), py::arg("at"), py::arg("width"), py::arg("x") = 0.0f, py::arg("y") = 0.0f,
        py::arg("pinch") = 0.0f, py::arg("ctrl") = false);
  /* Test hooks: where the timelines' keys are, (x0, y0, x1, y1, first frame, frames a unit), and the panels that scroll,
   * (name, x0, y0, x1, y1, scrolled, how far it goes), as last drawn. */
  m.def("timeline_places", []() {
    py::list out;
    for (const WindowManager::TimelineDropArea &a : current_context().wm->timeline_drop_areas) {
      if (!a.media_layer) {
        out.append(py::make_tuple(a.x0, a.y0, a.x1, a.y1, a.first_frame, a.frames_per_unit));
      }
    }
    return out;
  });
  /* Test hook: the headers' rows and the toolbars' columns that slide (editors/header_row.hh), by window and name: (x0, y0,
   * x1, y1, how far it is slid, how long it is). */
  m.def("header_rows", []() {
    py::dict out;
    for (const auto &[name, r] : header_rows_shown()) {
      out[py::str(name)] = py::make_tuple(r.x0, r.y0, r.x1, r.y1, r.scroll, r.content);
    }
    return out;
  });
  /* Test hook: the workspace tabs as last drawn: each one's (x0, y0, x1, y1), and the one whose name is being typed (-1:
   * none). */
  m.def("workspace_tabs", []() {
    const WindowManager &wm = *current_context().wm;
    return py::make_tuple(wm.workspace_tabs, wm.workspace_renaming);
  });
  /* Test hooks: the fields of Adjust Last Operation, (x0, y0, x1, y1) each, and the operator waiting for an answer in the
   * window's prompt ("" for none). */
  m.def("action_panel_fields", []() {
    py::list out;
    for (const ImVec4 &r : ui_action_panel_fields()) {
      out.append(py::make_tuple(r.x, r.y, r.z, r.w));
    }
    return out;
  });
  m.def("confirm_waiting", []() { return current_context().wm->confirm_operator; });
  /* Test hook: where the menu or popover open now is, (x0, y0, x1, y1), or None. */
  m.def("menu_open", []() -> py::object {
    if (!GImGui || GImGui->OpenPopupStack.Size == 0 || !GImGui->OpenPopupStack.back().Window) {
      return py::none();
    }
    const ImGuiWindow *w = GImGui->OpenPopupStack.back().Window;
    return py::make_tuple(w->Pos.x, w->Pos.y, w->Pos.x + w->Size.x, w->Pos.y + w->Size.y);
  });
  m.def("scrolling_panels", []() {
    py::list out;
    if (GImGui) {
      for (const ImGuiWindow *w : GImGui->Windows) {
        if (w->WasActive && !w->Hidden && w->ScrollMax.y > 0.0f) {
          out.append(py::make_tuple(w->Name, w->InnerRect.Min.x, w->InnerRect.Min.y, w->InnerRect.Max.x,
                                    w->InnerRect.Max.y, w->Scroll.y, w->ScrollMax.y));
        }
      }
    }
    return out;
  });
  /* The pen as last heard from, and its current (or last) touch's samples. */
  m.def("pen", [](bool samples) {
    const WindowManager &wm = *current_context().wm;
    const TabletState &state = tablet_state();
    py::dict d;
    d["windows_ink"] = pen_input_seen();
    const TabletApi api = pen_input_api();
    d["api"] = api == TabletApi::Automatic ? "AUTOMATIC" : api == TabletApi::WindowsInk ? "WINDOWS_INK" : "WINTAB";
    d["wintab_installed"] = wintab_installed();
    d["wintab_open"] = wintab_started();
    d["from_wintab"] = pen_input_from_wintab();
    d["near"] = wm.pen_near;
    d["touching"] = state.touching;
    d["eraser"] = wm.pen_eraser;
    d["pressure"] = wm.pen_pressure;
    d["tilt"] = py::make_tuple(state.tilt_x, state.tilt_y);
    d["touch"] = pen_stroke_id();
    d["sample_count"] = pen_stroke().size();
    d["began_ago"] = pen_stroke().empty() ? 0.0 : pen_now() - pen_stroke_began();
    if (samples) {
      py::list list;
      const double began = pen_stroke().empty() ? 0.0 : pen_stroke().front().time;
      for (const PenSample &p : pen_stroke()) {
        list.append(py::make_tuple(p.x, p.y, p.pressure, p.tilt_x, p.tilt_y, p.time - began));
      }
      d["samples"] = list;
    }
    return d;
  });
  /* The Taper panel's bar for the Draw tool's brush, `w` pixels long and `thick` across: (widths, opacities), a
   * column each. */
  m.def("taper_bar", [](float w, float thick) {
    std::vector<float> widths, opacities;
    taper_bar_widths(current_context().wm->tool_settings.style.brush, w, thick, widths, opacities);
    return py::make_tuple(widths, opacities);
  });
  /* The Brush Settings window's scratch pad (editors/brush_pad.hh): its stroke set as drawn on it ((x, y, pressure,
   * seconds), places as brush_pad_default_samples', x not a number a moment the pen waited), reset, read back, and the
   * line the Draw tool's brush draws through it (or the made-up stroke, with `pad` false or none drawn) on a preview
   * `width` x `height` pixels: its points [(x, y, width, opacity), ...], the width the nearest Traced stamp draws there
   * as a share of the line's. */
  m.def("brush_pad_set", [](const std::vector<std::tuple<float, float, float, double>> &samples) {
    std::vector<InkSample> list;
    for (const auto &[x, y, pressure, time] : samples) {
      list.push_back({{x, y}, pressure, {}, time});
    }
    brush_pad_set(std::move(list));
  });
  m.def("brush_pad_reset", []() { brush_pad_reset(); });
  m.def("brush_pad_samples", []() {
    py::list list;
    for (const InkSample &s : brush_pad_samples()) {
      list.append(py::make_tuple(s.pos.x, s.pos.y, s.pressure, s.time));
    }
    return list;
  });
  m.def("brush_pad_revision", []() { return brush_pad_revision(); });
  m.def(
      "brush_pad_points",
      [](int width, int height, bool pad) {
        const ToolSettings &ts = current_context().wm->tool_settings;
        VectorDrawing drawing;
        py::list list;
        if (brush_pad_drawing(ts.style.brush, ts.style,
                              pad && !brush_pad_samples().empty() ? &brush_pad_samples() : nullptr, width, height,
                              drawing)) {
          /* Each stamp's middle and half size, from its two triangles (whatever picture it uses). */
          const Shape &shape = drawing.shapes.front();
          BrushDabs dabs;
          traced_line_dabs(drawing, shape, nullptr, nullptr, shape.style.brush, shape.style.line, shape.style.sub,
                           2.0f / float(std::max(height, 1)), traced_line_seed(shape, 0, 0), false, dabs);
          std::vector<std::pair<float2, float>> stamps;
          for (const std::vector<BrushVertex> &image : dabs.per_image) {
            for (size_t v = 0; v + 6 <= image.size(); v += 6) {
              float2 mid(0.0f, 0.0f);
              for (size_t k = 0; k < 6; k++) {
                mid = mid + float2(image[v + k].x, image[v + k].y) / 6.0f;
              }
              float reach = 0.0f;
              for (size_t k = 0; k < 6; k++) {
                reach = std::max(reach, distance(mid, float2(image[v + k].x, image[v + k].y)));
              }
              stamps.push_back({mid, reach / std::sqrt(2.0f)});
            }
          }
          const float half = std::max(float(shape.style.line_width) * 0.5f, 1e-9f);
          for (const CurvePoint &cp : drawing.curves.front().points) {
            const MeshPoint &m = drawing.points[size_t(cp.point)];
            float drawn = 0.0f, nearest = 1e30f;
            for (const auto &[at, size] : stamps) {
              if (distance(at, m.pos) < nearest) {
                nearest = distance(at, m.pos);
                drawn = size / half;
              }
            }
            list.append(py::make_tuple(m.pos.x, m.pos.y, drawn, m.opacity));
          }
        }
        return list;
      },
      py::arg("width") = 600, py::arg("height") = 92, py::arg("pad") = true);
  /* The pad's line as drawn there with the Draw tool's brush: (line width, grain scale), in its frame's units. */
  m.def(
      "brush_pad_line",
      [](int width, int height) {
        const ToolSettings &ts = current_context().wm->tool_settings;
        VectorDrawing drawing;
        if (!brush_pad_drawing(ts.style.brush, ts.style, nullptr, width, height, drawing)) {
          return py::make_tuple(0.0f, 0.0f);
        }
        const Style &s = drawing.shapes.front().style;
        return py::make_tuple(float(s.line_width), float(s.brush.grain_scale));
      },
      py::arg("width") = 600, py::arg("height") = 92);
  static const std::vector<std::string> ERASE_WHAT_NAMES = {"LINES", "FILLS", "BOTH"};
  static const std::vector<std::string> ERASE_LINE_NAMES = {"TOUCHED", "WHOLE", "TO_CROSSINGS"};
  static const std::vector<std::string> ERASE_ENDS_NAMES = {"ROUND", "ERASER_EDGE"};
  m.def("draw_settings", []() {
    ToolSettings &ts = current_context().wm->tool_settings;
    py::dict d;
    d["mode"] = draw_mode_id(ts.draw_mode);
    d["preset"] = ts.draw_preset;
    d["fill_size"] = ts.fill_size;
    /* The eraser's own (InkSettings::erase): what it takes, how lines go, where their crossings are, how they end. */
    d["erase"] = ERASE_WHAT_NAMES[int(ts.ink.erase.what)];
    d["erase_line"] = ERASE_LINE_NAMES[int(ts.ink.erase.line)];
    d["erase_crossings_all_layers"] = ts.ink.erase.crossings_all_layers;
    d["erase_ends"] = ERASE_ENDS_NAMES[int(ts.ink.erase.ends)];
    d["erase_selected"] = ts.draw_erase_selected;
    d["raster_erase"] = ts.raster_erase;
    d["fill"] = ts.draw_fill;
    d["follow_guides"] = ts.draw_follow_guides;
    d["weld"] = ts.draw_weld;
    d["pen_join"] = ts.pen_join;
    d["trim"] = ts.draw_trim;
    d["join_fills"] = ts.draw_join_fills;
    d["cursor_circle"] = ts.draw_cursor_circle;
    d["prediction"] = preferences().pen_prediction;
    d["hold_shape"] = ts.draw_hold_shape;
    d["stay_inside_line_art"] = ts.draw_stay_inside_line_art;
    d["trim_thin"] = ts.draw_trim_thin;
    d["tool_pressure"] = ts.draw_pressure;
    d["tool_pressure_curve"] = py::make_tuple(ts.draw_pressure_curve_a.x, ts.draw_pressure_curve_a.y,
                                              ts.draw_pressure_curve_b.x, ts.draw_pressure_curve_b.y);
    d["mouse_pressure"] = ts.draw_mouse_pressure == MousePressure::FasterHeavier   ? "FASTER_HEAVIER"
                          : ts.draw_mouse_pressure == MousePressure::FasterLighter ? "FASTER_LIGHTER"
                                                                                   : "NONE";
    py::list recent;
    for (const BrushSettings &b : ts.brush_recent) {
      py::dict r;
      r["name"] = b.name;
      r["preset"] = b.preset;
      recent.append(r);
    }
    d["brush_recent"] = recent;
    d["line_width"] = ts.style.line_width;
    d["line_color"] = py::make_tuple(ts.style.line.r, ts.style.line.g, ts.style.line.b, ts.style.line.a);
    d["fill_color"] = py::make_tuple(ts.style.fill.r, ts.style.fill.g, ts.style.fill.b, ts.style.fill.a);
    d["stabilize_window"] = *smoothing_shown(ts).stabilize_window;
    d["wobble_filter"] = *smoothing_shown(ts).wobble_filter;
    d["wobble_expression"] = *smoothing_shown(ts).wobble_expression;
    ink_settings_read(draw_ink(ts), d);
    return d;
  });
  /* The pens on the shelf (assets/draw_presets.hh). */
  m.def("draw_presets", []() {
    py::list list;
    for (const DrawPreset &p : draw_presets()) {
      py::dict d;
      d["name"] = p.name;
      d["mode"] = draw_mode_id(p.mode);
      d["line_width"] = p.line_width;
      d["category"] = p.category;
      d["builtin"] = p.builtin;
      ink_settings_read(p.ink, d);
      list.append(d);
    }
    return list;
  });
  m.def("draw_shelf", []() {
    const ToolSettings &ts = current_context().wm->tool_settings;
    py::list list;
    for (const DrawShelfTool &tool : draw_shelf_tools()) {
      py::dict d;
      d["name"] = tool.name;
      d["mode"] = draw_mode_id(tool.mode);
      const DrawPreset *pen = draw_shelf_pen(ts, tool.mode);
      d["pen"] = pen ? pen->name : std::string();
      list.append(d);
    }
    return list;
  });
  m.def("set_draw", [](const py::dict &values) {
    ToolSettings &ts = current_context().wm->tool_settings;
    /* The pen's settings (the Stroke Pen's going to its brush), written back once all are read. */
    InkSettings ink = draw_ink(ts);
    const InkSettings ink_before = ink;
    for (const auto &[key_obj, value] : values) {
      const std::string key = py::str(key_obj);
      /* Numbers refused unless finite: a nan width or colour would go into every stroke after (and the file). */
      const auto finite = [&](py::handle v) {
        const float f = v.cast<float>();
        if (!std::isfinite(f)) {
          throw py::value_error(key + " takes finite numbers");
        }
        return f;
      };
      const auto color = [&]() {
        const auto [r, g, b, a] = value.cast<std::tuple<py::object, py::object, py::object, py::object>>();
        return Color{std::clamp(finite(r), 0.0f, 1.0f), std::clamp(finite(g), 0.0f, 1.0f),
                     std::clamp(finite(b), 0.0f, 1.0f), std::clamp(finite(a), 0.0f, 1.0f)};
      };
      if (key == "fill") {
        ts.draw_fill = value.cast<bool>();
      }
      else if (key == "prediction") {
        preferences().pen_prediction = std::clamp(finite(value), 0.0f, 30.0f);
      }
      else if (key == "line_width") {
        ts.style.line_width = std::clamp(finite(value), 0.0f, 100.0f);
      }
      else if (key == "fill_color" || key == "line_color") {
        (key == "fill_color" ? ts.style.fill : ts.style.line) = color();
      }
      else if (key == "sub_color") {
        ts.style.sub = color();
      }
      else if (key == "fill_size") {
        ts.fill_size = std::clamp(finite(value), 0.0f, 100.0f);
      }
      else if (key == "erase" || key == "erase_line" || key == "erase_ends") {
        /* One of the names draw_settings gives. */
        const std::string name = value.cast<std::string>();
        const std::vector<std::string> names = key == "erase"      ? ERASE_WHAT_NAMES :
                                               key == "erase_line" ? ERASE_LINE_NAMES :
                                                                     ERASE_ENDS_NAMES;
        const auto it = std::find(names.begin(), names.end(), name);
        if (it == names.end()) {
          std::string options;
          for (const std::string &n : names) {
            options += (options.empty() ? "" : ", ") + n;
          }
          throw py::value_error(key + " must be one of: " + options);
        }
        const int i = int(it - names.begin());
        for (EraseSettings *erase : {&ink.erase, &ts.ink.erase}) {
          if (key == "erase") {
            erase->what = EraseWhat(i);
          }
          else if (key == "erase_line") {
            erase->line = EraseLine(i);
          }
          else {
            erase->ends = EraseEnds(i);
          }
        }
      }
      else if (key == "erase_crossings_all_layers") {
        ink.erase.crossings_all_layers = ts.ink.erase.crossings_all_layers = value.cast<bool>();
      }
      else if (key == "raster_erase") {
        ts.raster_erase = value.cast<bool>();
      }
      else if (key == "erase_selected") {
        ts.draw_erase_selected = value.cast<bool>();
      }
      else if (key == "follow_guides") {
        ts.draw_follow_guides = value.cast<bool>();
      }
      else if (key == "weld") {
        ts.draw_weld = value.cast<bool>();
      }
      else if (key == "pen_join") {
        ts.pen_join = value.cast<bool>();
      }
      else if (key == "join_fills") {
        ts.draw_join_fills = value.cast<bool>();
      }
      else if (key == "trim") {
        ts.draw_trim = value.cast<bool>();
      }
      else if (key == "cursor_circle") {
        ts.draw_cursor_circle = value.cast<bool>();
      }
      else if (key == "hold_shape") {
        ts.draw_hold_shape = value.cast<bool>();
      }
      else if (key == "stay_inside_line_art") {
        ts.draw_stay_inside_line_art = value.cast<bool>();
        draw_brush_sync(ts);
      }
      else if (key == "trim_thin") {
        ts.draw_trim_thin = value.cast<bool>();
      }
      else if (key == "tool_pressure") {
        ts.draw_pressure = value.cast<bool>();
      }
      else if (key == "tool_pressure_curve") {
        const auto [ax, ay, bx, by] = value.cast<std::tuple<py::object, py::object, py::object, py::object>>();
        ts.draw_pressure_curve_a = {std::clamp(finite(ax), 0.0f, 1.0f), std::clamp(finite(ay), 0.0f, 1.0f)};
        ts.draw_pressure_curve_b = {std::clamp(finite(bx), 0.0f, 1.0f), std::clamp(finite(by), 0.0f, 1.0f)};
      }
      else if (key == "mouse_pressure") {
        const std::string m = value.cast<std::string>();
        if (m == "NONE") {
          ts.draw_mouse_pressure = MousePressure::None;
        }
        else if (m == "FASTER_HEAVIER") {
          ts.draw_mouse_pressure = MousePressure::FasterHeavier;
        }
        else if (m == "FASTER_LIGHTER") {
          ts.draw_mouse_pressure = MousePressure::FasterLighter;
        }
        else {
          throw py::value_error("mouse_pressure is NONE, FASTER_HEAVIER or FASTER_LIGHTER");
        }
      }
      else if (key == "stabilize_window") {
        *smoothing_shown(ts).stabilize_window = std::clamp(value.cast<int>(), 0, 100);
      }
      else if (key == "wobble_filter") {
        *smoothing_shown(ts).wobble_filter = std::clamp(value.cast<int>(), 0, 100);
      }
      else if (key == "wobble_expression") {
        *smoothing_shown(ts).wobble_expression = std::clamp(value.cast<int>(), 0, 100);
      }
      else if (!ink_setting(ink, key, value)) {
        throw py::value_error("no draw setting '" + key + "' (see oanim.wm.draw_settings)");
      }
    }
    if (!(ink == ink_before)) {
      if (ts.draw_mode == DrawMode::FillPen) {
        /* The settings the Fill Pen had before it had a brush, as that brush draws them: those that changed. */
        const BrushSettings as = fill_brush_from_ink(ink);
        if (ink.stabilization != ink_before.stabilization) {
          ts.fill_brush.stabilize_window = as.stabilize_window;
        }
        if (ink.nib_angle != ink_before.nib_angle || ink.nib_direction != ink_before.nib_direction) {
          ts.fill_brush.roundness = as.roundness;
          ts.fill_brush.tip_angle = as.tip_angle;
        }
        InkSettings rest = ink_before;
        rest.stabilization = ink.stabilization;
        rest.nib_angle = ink.nib_angle;
        rest.nib_direction = ink.nib_direction;
        rest.fidelity = ink.fidelity;
        rest.size_view = ink.size_view;
        rest.view_size = ink.view_size;
        rest.erase = ink.erase;
        draw_ink_set(ts, ink);
        if (!(rest == ink)) {
          ts.fill_brush.dynamics[BrushDynamic::Size] = as.dynamics[BrushDynamic::Size];
        }
      }
      else {
        if (ts.draw_mode == DrawMode::FillEraser) {
          ink.erase = ts.ink.erase;
          fill_eraser_stabilizer(ink);
        }
        draw_ink_set(ts, ink);
      }
    }
  });
  /* The window's mouse and pen input as logged (wm/input_log.hh): turned on (cleared) or off, and taken. */
  m.def("input_log", [](bool on) { input_log_set(on); });
  m.def("input_log_add", [](const std::string &what, float x, float y) { input_log_add(what.c_str(), 0, x, y, 0, 0); });
  m.def("input_log_take", []() {
    py::list out;
    for (const InputLogEntry &e : input_log_take()) {
      py::dict d;
      d["time"] = e.time;
      d["what"] = e.what;
      d["which"] = e.which;
      d["x"] = e.x;
      d["y"] = e.y;
      d["button"] = e.button;
      d["extra"] = e.extra;
      d["dropped"] = e.dropped;
      out.append(d);
    }
    return out;
  });
  /* A number field scrubbed with a pen (editors/number_pen.hh): how far it goes before a press is a drag, how much of
   * each pixel across counts at `dy` off the row, and whether a press `after` seconds from lifting off the same field
   * (or another) carries on the drag. */
  m.def("number_pen", [](float field_height, float dy, double after, bool same) {
    const NumberClutch clutch{7, 10.0};
    return py::make_tuple(number_pen_threshold(field_height), number_pen_fineness(dy, field_height),
                          number_clutch_resumes(clutch, same ? 7u : 8u, 10.0 + after));
  });
  /* A number field clicked, typed into and let go without a window (editors/number_pen.hh): per frame (x, y, down,
   * text, enter) in, and what it showed and ImGui's item queries said out. */
  m.def("number_type", [](double start, const std::vector<std::tuple<float, float, bool, std::string, bool>> &inputs) {
    std::vector<NumberTypeInput> in;
    for (const auto &[x, y, down, text, enter] : inputs) {
      in.push_back({x, y, down, text, enter});
    }
    py::list out;
    for (const NumberTypeFrame &f : number_type_test(start, in)) {
      py::dict d;
      d["value"] = f.value;
      d["changed"] = f.changed;
      d["typing"] = f.typing;
      d["activated"] = f.activated;
      d["deactivated"] = f.deactivated;
      d["after_edit"] = f.after_edit;
      d["grab"] = f.grab;
      d["back"] = py::make_tuple(f.back_x, f.back_y);
      d["box"] = py::make_tuple(f.lo_x, f.lo_y, f.hi_x, f.hi_y);
      out.append(d);
    }
    return out;
  });
  /* The next push named as the last step replaces it (ops/undo.hh), as a pen carrying on a field's drag asks. */
  m.def("undo_join_next", []() { undo_join_next(); });
  m.def("undo_join_frame_end", []() { undo_join_frame_end(); });
  /* Which of the pen and the mouse is the pointer (wm/pointer_track.hh), through a list of moves: ("pen", x, y,
   * cursor_x, cursor_y) with where the system cursor is then, or ("mouse", x, y). For each mouse move, whether it is
   * taken (False: the cursor the pen left behind, dropped); and where ImGui's own read of the cursor at (x, y) ends up
   * for a ("read", x, y). The pen put down or lifted, ("touch", down): whether a release held back goes then; a
   * button released, ("up",): whether it is taken (False: held back while the pen is down). */
  m.def("pointer_track", [](const std::vector<py::tuple> &moves) {
    PointerTrack t;
    py::list result;
    for (const py::tuple &move : moves) {
      const std::string kind = move[0].cast<std::string>();
      if (kind == "touch") {
        result.append(pointer_pen_touch(t, move[1].cast<bool>()));
        continue;
      }
      if (kind == "up") {
        result.append(pointer_button_up(t));
        continue;
      }
      const float x = move[1].cast<float>(), y = move[2].cast<float>();
      if (kind == "pen") {
        pointer_pen_moved(t, x, y, move[3].cast<float>(), move[4].cast<float>());
      }
      else if (kind == "mouse") {
        result.append(pointer_mouse_moved(t, x, y));
      }
      else {
        const bool stray = pointer_stray(t, x, y);
        result.append(py::make_tuple(stray ? t.pen_x : x, stray ? t.pen_y : y));
      }
    }
    return result;
  });
  /* What the viewport draws while an eraser or the Trimmer drags (draw_stroke_cut_shown): draw.stroke's `samples` cut
   * from a copy of the document, the document itself left as it is. Each layer's points in the copy as {layer id:
   * [(x, y)]}, or None if it cut nothing; with `setup`, where each rests. */
  m.def("draw_cut_shown", [](const std::string &samples, float pixel, bool erase, bool setup) -> py::object {
    const std::unique_ptr<Document> shown = draw_stroke_shown(current_context(), samples, pixel, erase);
    if (!shown) {
      return py::none();
    }
    py::dict out;
    for (const Layer *layer : document_layers_flat(*shown)) {
      py::list points;
      for (const MeshPoint &p : layer->drawing.points) {
        const float2 at = setup ? p.setup_pos : p.pos;
        points.append(py::make_tuple(at.x, at.y));
      }
      out[py::int_(layer->id)] = points;
    }
    return out;
  }, py::arg("samples"), py::arg("pixel"), py::arg("erase"), py::arg("setup") = false);
  /* The Stroke Pen's engine on samples (x, y, pressure, tilt_x, tilt_y, seconds), without the window: its line as
   * the pen left it and the tail to the last sample, and the finished line. A sample
   * whose x is not a number is a frame's wait for the pen instead (InkStroke::hold at its seconds), as the viewport
   * calls between the samples it is given; the holds after them come after a frame that read the last on time. */
  m.def("ink_stroke", [](const std::vector<std::tuple<float, float, float, float, float, double>> &samples,
                         const py::dict &values, float pixel, float half_width, float document_pixel,
                         const std::vector<double> &holds) {
    InkSettings settings;
    for (const auto &[key_obj, value] : values) {
      const std::string key = py::str(key_obj);
      if (!ink_setting(settings, key, value)) {
        throw py::value_error("no ink setting '" + key + "'");
      }
    }
    InkStroke ink;
    ink.begin(settings, {pixel, half_width, document_pixel});
    for (const auto &[x, y, pressure, tilt_x, tilt_y, time] : samples) {
      if (std::isnan(x)) {
        ink.hold(time);
        continue;
      }
      ink.add({{x, y}, pressure, {tilt_x, tilt_y}, time});
    }
    int held = 0;
    if (!holds.empty() && !samples.empty() && !std::isnan(std::get<0>(samples.back()))) {
      ink.hold(std::get<5>(samples.back()));
    }
    for (const double time : holds) {
      held += ink.hold(time) ? 1 : 0;
    }
    const auto listed = [](const std::vector<InkPoint> &points) {
      py::list list;
      for (const InkPoint &p : points) {
        list.append(py::make_tuple(p.pos.x, p.pos.y, p.radius, p.speed));
      }
      return list;
    };
    /* Each place's moment (InkPoint::time), which a taper by time goes by. */
    const auto timed = [](const std::vector<InkPoint> &points) {
      py::list list;
      for (const InkPoint &p : points) {
        list.append(p.time);
      }
      return list;
    };
    py::dict d;
    d["live"] = listed(ink.points());
    d["live_times"] = timed(ink.points());
    d["tail"] = listed(ink.tail());
    d["held"] = held;
    std::vector<InkPoint> shown = ink.points();
    const std::vector<InkPoint> shown_tail = ink.tail();
    shown.insert(shown.end(), shown_tail.begin(), shown_tail.end());
    d["shown"] = listed(shown);
    ink.finish();
    d["points"] = listed(ink.points());
    d["times"] = timed(ink.points());
    py::list inputs;
    for (const InkSample &s : ink.inputs()) {
      inputs.append(py::make_tuple(s.pos.x, s.pos.y, s.pressure, s.tilt.x, s.tilt.y, s.time));
    }
    d["inputs"] = inputs;
    py::list point_opacity, point_turn;
    for (const InkPoint &p : ink.points()) {
      point_opacity.append(p.opacity);
      point_turn.append(p.turn);
    }
    d["opacity"] = point_opacity;
    d["turn"] = point_turn;
    return d;
  });
  /* The Draw tool's last line (WindowManager::draw_last) as it was given: its settings, view, inputs (holds with x not
   * a number) and finished points (x, y, radius, seconds, opacity), to draw it again through ink_stroke. None before
   * any. */
  m.def("draw_last", []() -> py::object {
    const InkStroke &ink = current_context().wm->draw_last;
    if (ink.empty()) {
      return py::none();
    }
    py::dict d, settings;
    ink_settings_read(ink.settings(), settings);
    d["settings"] = settings;
    const InkView &view = ink.begun_view();
    d["pixel"] = view.pixel;
    d["half_width"] = view.half_width;
    d["document_pixel"] = view.document_pixel;
    d["end_time"] = ink.view().end_time;
    d["closed"] = current_context().wm->draw_last_closed;
    py::list samples, points;
    for (const InkSample &s : ink.inputs()) {
      samples.append(py::make_tuple(s.pos.x, s.pos.y, s.pressure, s.tilt.x, s.tilt.y, s.time));
    }
    for (const InkPoint &p : ink.points()) {
      points.append(py::make_tuple(p.pos.x, p.pos.y, p.radius, p.time, p.opacity));
    }
    d["samples"] = samples;
    d["points"] = points;
    return d;
  });
  /* Hold to Shape's fit (data/quick_shape.hh): what a line of points held at `end` becomes, as draw.quick_shape's
   * options; None when it is too short. */
  m.def("quick_shape_fit", [](const std::vector<std::pair<float, float>> &points, std::pair<float, float> end,
                              float pixel) -> py::object {
    std::vector<float2> line;
    for (const auto &[x, y] : points) {
      line.push_back({x, y});
    }
    QuickShape shape;
    if (!quick_shape_fit(line, {end.first, end.second}, pixel, &shape)) {
      return py::none();
    }
    std::vector<std::pair<std::string, std::string>> args;
    quick_shape_args(shape, args);
    py::dict d;
    for (const auto &[key, value] : args) {
      d[py::str(key)] = value;
    }
    return d;
  });
  /* A WinTab packet as the app reads it: (screen x, screen y, pressure, tilt_x, tilt_y). */
  m.def("wintab_convert", [](long x, long y, unsigned pressure, int azimuth, int altitude, const py::dict &range) {
    WintabRange r;
    r.in_x = range["in_x"].cast<long>();
    r.in_y = range["in_y"].cast<long>();
    r.in_width = range["in_width"].cast<long>();
    r.in_height = range["in_height"].cast<long>();
    r.screen_x = range["screen_x"].cast<int>();
    r.screen_y = range["screen_y"].cast<int>();
    r.screen_width = range["screen_width"].cast<int>();
    r.screen_height = range["screen_height"].cast<int>();
    r.pressure_max = range["pressure_max"].cast<int>();
    r.azimuth_max = range["azimuth_max"].cast<int>();
    r.altitude_max = range["altitude_max"].cast<int>();
    double screen_x = 0.0, screen_y = 0.0;
    PenSample s;
    wintab_convert(r, {x, y, pressure, azimuth, altitude}, &screen_x, &screen_y, &s);
    return py::make_tuple(screen_x, screen_y, s.pressure, s.tilt_x, s.tilt_y);
  });
  /* A pen sample's tilt (degrees, as the screen counts) as a stroke takes it, on the page (pen_tilt_on_page). */
  m.def("pen_tilt_on_page", [](float tilt_x, float tilt_y) {
    PenSample s;
    s.tilt_x = tilt_x;
    s.tilt_y = tilt_y;
    const float2 t = pen_tilt_on_page(s);
    return py::make_tuple(t.x, t.y);
  });
  /* WintabDrift through a run of (packet x, packet y, cursor x, cursor y): the offset after each. */
  m.def("wintab_drift", [](const std::vector<std::tuple<double, double, double, double>> &steps) {
    WintabDrift drift;
    py::list out;
    for (const auto &[x, y, cx, cy] : steps) {
      wintab_drift_update(drift, x, y, cx, cy);
      out.append(py::make_tuple(drift.dx, drift.dy));
    }
    return out;
  });
  /* WintabClock through a run of (newest packet's time in ms, when heard in seconds): its time on the pen's clock. */
  m.def("wintab_clock", [](const std::vector<std::tuple<unsigned long, double>> &steps) {
    WintabClock clock;
    py::list out;
    for (const auto &[newest, now] : steps) {
      out.append(wintab_clock_update(clock, newest, now));
    }
    return out;
  });
  /* WintabTip through a run of packets' (raw pressure, buttons): whether each one's tip is down. */
  m.def("wintab_touching", [](const std::vector<std::pair<unsigned, unsigned long>> &packets) {
    WintabTip tip;
    py::list out;
    for (const auto &[pressure, buttons] : packets) {
      out.append(wintab_touching(tip, pressure, buttons));
    }
    return out;
  });
  /* WinTab packets (screen x, y, raw pressure, buttons, seconds) through the pen's input as the tablet sends them,
   * their tip through a WintabTip of their own; and pen_touch_take's samples for a press following `touch` with
   * `taken` of its samples: (touch, taken, [(x, y, pressure, seconds)]). */
  m.def("wintab_packets", [](const std::vector<std::tuple<double, double, unsigned, unsigned long, double>> &packets) {
    static WintabTip tip;
    for (const auto &[x, y, pressure, buttons, time] : packets) {
      PenSample s;
      s.pressure = std::clamp(float(pressure) / 1024.0f, 0.0f, 1.0f);
      s.time = time;
      pen_input_wintab_sample(x, y, s, wintab_touching(tip, pressure, buttons), true);
    }
  });
  m.def("pen_touch_take", [](uint64_t touch, size_t taken, bool held) {
    std::vector<PenSample> samples;
    pen_touch_take(&touch, &taken, held, samples);
    py::list out;
    for (const PenSample &s : samples) {
      out.append(py::make_tuple(s.x, s.y, s.pressure, s.time));
    }
    return py::make_tuple(touch, taken, out);
  });
  m.def("pen_predict", [](const std::vector<std::tuple<float, float, double>> &samples, double ahead, float max_pixels) {
    std::vector<PenSample> list;
    for (const auto &[x, y, t] : samples) {
      PenSample p;
      p.x = x;
      p.y = y;
      p.time = t;
      list.push_back(p);
    }
    const PenSample p = pen_predict(list, ahead, max_pixels);
    return py::make_tuple(p.x, p.y);
  });
  m.def("edit_mode", []() {
    Document &doc = *current_context().document;
    if (document_edit_mode_settle(doc)) {
      animation_sync(doc);
    }
    return edit_mode_identifier(document_edit_mode(doc));
  });
  m.def("edit_mode_set", [](const std::string &name) {
    Document &doc = *current_context().document;
    EditMode mode;
    if (!edit_mode_from_identifier(name, &mode)) {
      throw py::value_error("Unknown mode '" + name + "' (EDIT, POSE or EDIT_FRAME_0)");
    }
    document_edit_mode_settle(doc);
    if (document_edit_mode(doc) == mode) {
      return;
    }
    animation_record(doc);
    if (!document_edit_mode_set(doc, mode)) {
      throw py::value_error(document_frame(doc) == 0 ? "Frame 0 has EDIT and POSE" :
                                                      "Frames other than 0 have POSE and EDIT_FRAME_0");
    }
    animation_sync(doc);
  });
  m.def("local_view", []() {
    Context &C = current_context();
    py::list names;
    for (const uint64_t id : C.wm->local_view) {
      if (const Layer *l = layer_find(*C.document, id)) {
        names.append(l->name);
      }
    }
    return names;
  });
  m.def("properties_tabs", [] {
    std::vector<std::string> labels;
    for (const PropertiesTabEntry &t : properties_tabs(*current_context().document)) {
      labels.push_back(t.label);
    }
    return labels;
  });
  /* A Layers editor row's name colour (0xRRGGBB): on an Accent fill or not, the picked rows' fill, shown. */
  m.def("layers_symbol_color", [](bool on_accent, bool on) {
    theme_shades_apply();
    return ui_rgb(layers_symbol_color(on_accent, on));
  });
  m.def("layers_row_text", [](bool on_accent, bool picked, bool shown) {
    theme_shades_apply();
    return ui_rgb(layers_row_text(on_accent, picked, shown));
  });
  /* Text on a list's picked row (0xRRGGBB): the active row's or another picked one's, greyed or not. */
  m.def("picked_row_text", [](bool active, bool off) {
    theme_shades_apply();
    return ui_rgb(picked_row_text(active, off));
  });
  /* What a field's hint (Search, Filter, Name) is drawn in, 0xRRGGBB. */
  m.def("field_hint_color", []() {
    theme_shades_apply();
    const unsigned int c = ui_field_hint_color();
    return ((c & 0xFFu) << 16) | (c & 0xFF00u) | ((c >> 16) & 0xFFu);
  });
  /* The colour brush previews draw a brush that follows the drawing colour in, 0xRRGGBB. */
  m.def("brush_preview_line", []() {
    theme_shades_apply();
    return brush_preview_line_rgb();
  });
  /* An icon on a card list's row (0xRRGGBB): picked or not, the active row, on or off, its colour off a picked row. */
  m.def("mask_row_icon", [](bool picked, bool active, bool on, const std::string &plain) {
    UiColor c;
    if (!ui_color_find(plain, &c)) {
      throw py::value_error("no colour named " + plain);
    }
    theme_shades_apply();
    return ui_rgb(mask_row_icon_color(picked, active, on, c));
  });
  /* Each tab's label and icon colour (0xRRGGBB), in order. */
  m.def("properties_tab_colors", [] {
    theme_shades_apply();
    std::vector<std::pair<std::string, unsigned int>> out;
    for (const PropertiesTabEntry &t : properties_tabs(*current_context().document)) {
      out.emplace_back(t.label, properties_tab_rgb(t));
    }
    return out;
  });
  /* The names in Properties' lists as last drawn: (name, where it starts, its width, where it is cut off). */
  m.def("properties_names_drawn", [] {
    py::list out;
    for (const PropertiesNameDrawn &n : properties_names_drawn()) {
      out.append(py::make_tuple(n.name, n.x, n.width, n.end));
    }
    return out;
  });
  /* The Layer tab's Bone Group panel: None where it isn't shown, else the drawings it edits (the active one first) and
   * whether its Bone Color is lit (the active drawing is Editable in Bone Group). */
  m.def("layer_bone_group_panel", []() -> py::object {
    const std::vector<Layer *> drawings = layer_tab_bone_group_drawings(*current_context().document);
    if (drawings.empty()) {
      return py::none();
    }
    py::dict d;
    py::list names;
    for (const Layer *l : drawings) {
      names.append(l->name);
    }
    d["drawings"] = names;
    d["color_active"] = drawings.front()->edit_with_bones;
    return d;
  });
  m.def("properties_tab", [](int tab) {
 current_context().wm->properties_tab_request = std::clamp(tab, 0, 13); });
  /* How long frames take (ms, ImGui's running average), for checking the app's speed. */
  /* The left/right name rule bone Symmetrize and mirror editing pair by (bone_mirror_name). */
  m.def("flip_name", [](const std::string &name) { return bone_mirror_name(name); });
  m.def("frame_ms", []() { return 1000.0f / std::max(ImGui::GetIO().Framerate, 1e-3f); });
  m.def(
      "brush_settings_open",
      [](bool tool, bool presets, int section) {
        brush_window_open(tool ? BrushTarget::Tool : BrushTarget::Shapes, presets, section);
      },
      py::arg("tool"), py::arg("presets") = false, py::arg("section") = -1);
  /* Test hook: the Draw tool's brush as that window names it: its preset's name, "Custom" once changed from it. */
  m.def("brush_shown_name", []() {
    Context &C = current_context();
    return brush_shown_name(*C.document, tool_brush(C.wm->tool_settings));
  });
  /* Test hooks: Edit Brush opened as a brush's right-click does, and what it is on: (name, whether changed). */
  m.def("brush_edit_open", [](const std::string &name, bool library) { brush_edit_open(current_context(), name, library); });
  m.def("brush_edit_state", []() {
    std::string name;
    bool changed = false;
    brush_edit_on(&name, &changed);
    return py::make_tuple(name, changed);
  });
  /* Test hook: where the checkboxes on rows of their own were drawn last (ui_checkbox_places). */
  m.def("checkbox_places", []() { return ui_checkbox_places(); });
  /* Test hook: where Properties' key buttons were drawn last, by channel (ui_key_button_places). */
  m.def("key_button_places", []() {
    py::dict places;
    for (const auto &[path, at] : ui_key_button_places()) {
      places[py::str(path)] = py::make_tuple(at[0], at[1], at[2], at[3]);
    }
    return places;
  });
  /* Test hook: where that window's parts were drawn last, by name (brush_window_places). */
  m.def("brush_window_places", []() {
    py::dict places;
    for (const auto &[name, box] : brush_window_places()) {
      places[py::str(name)] = py::make_tuple(box.x, box.y, box.z, box.w);
    }
    return places;
  });
  /* The Brush Settings window's Advanced button (Preferences, not saved in background runs), the rows its last drawn
   * section drew and hid, and whether a row shows with Advanced off. */
  m.def("brush_settings_advanced", []() { return preferences().brush_settings_advanced; });
  m.def("brush_settings_advanced_set", [](bool on) { preferences().brush_settings_advanced = on; });
  m.def("brush_settings_rows", []() {
    int hidden = 0;
    std::vector<std::string> rows = brush_settings_rows_drawn(&hidden);
    py::dict d;
    d["rows"] = rows;
    d["hidden"] = hidden;
    return d;
  });
  /* Test hooks: a colour picker's colour (data/color_pick.hh) taken through `steps`: ("Hue" and the other channels, 0-1),
   * ("n:Red", its number), ("hex", text); it as {rgb, hsv, lab, alpha, hex, numbers, taken (the last step's)}. The last
   * colours with one more. In a window: where the picker's parts were drawn last, by name, and what it has now. */
  m.def("color_pick", [](std::tuple<double, double, double, double> rgba, const py::list &steps) {
    static const char *const names[] = {"Hue", "Saturation", "Value", "Red", "Green", "Blue", "L", "a", "b", "Alpha"};
    ColorPick c;
    c.rgb_set(std::get<0>(rgba), std::get<1>(rgba), std::get<2>(rgba));
    c.alpha = std::get<3>(rgba);
    bool taken = true;
    for (const py::handle &step : steps) {
      const auto pair = step.cast<py::tuple>();
      const std::string what = pair[0].cast<std::string>();
      if (what == "hex") {
        taken = c.hex_set(pair[1].cast<std::string>());
        continue;
      }
      taken = false;
      for (int i = 0; i < 10; i++) {
        if (what == names[i]) {
          c.channel_set(PickChannel(i), pair[1].cast<double>());
          taken = true;
        }
        else if (what == std::string("n:") + names[i]) {
          c.number_set(PickChannel(i), pair[1].cast<double>());
          taken = true;
        }
      }
    }
    py::dict numbers, d;
    for (int i = 0; i < 10; i++) {
      numbers[names[i]] = c.number(PickChannel(i));
    }
    d["rgb"] = c.rgb;
    d["hsv"] = c.hsv;
    d["lab"] = c.lab;
    d["alpha"] = c.alpha;
    d["hex"] = c.hex();
    d["numbers"] = numbers;
    d["taken"] = taken;
    return d;
  }, py::arg("rgba"), py::arg("steps") = py::list());
  m.def("recent_colors_add", [](std::vector<std::string> recent, const std::string &hex) {
    recent_colors_add(recent, hex);
    return recent;
  });
  /* Test hook: the document's Background colour, as its swatch has it. */
  m.def("document_background", []() {
    const Color c = current_context().document->background;
    return py::make_tuple(c.r, c.g, c.b, c.a);
  });
  m.def("color_picker", []() {
    py::dict d, places;
    for (const auto &[name, box] : color_picker_places()) {
      places[py::str(name)] = py::make_tuple(box.x, box.y, box.z, box.w);
    }
    d["open"] = color_picker_is_open();
    d["page"] = color_picker_page();
    d["recent"] = color_picker_recent();
    d["places"] = places;
    return d;
  });
  /* How many blocks of memory ImGui holds now, and the frames drawn so far: a window left alone holds as many after
   * more frames. */
  m.def("imgui_blocks", []() {
    const ImGuiContext *g = ImGui::GetCurrentContext();
    const int held = g ? g->DebugAllocInfo.TotalAllocCount - g->DebugAllocInfo.TotalFreeCount : 0;
    const int frame = g ? g->FrameCount : 0;
    return py::make_tuple(held, frame);
  });
  /* The Shape panel's fields E reaches, as last drawn in the window. */
  m.def("shape_panel_fields", []() {
    py::dict d;
    for (const auto &[name, x, y, w, h, picking] : shape_panel_fields_drawn()) {
      py::dict f;
      f["rect"] = py::make_tuple(x, y, w, h);
      f["picking"] = picking;
      d[py::str(name)] = f;
    }
    return d;
  });
  m.def("brush_settings_found", [](const std::string &find) { return brush_settings_found(find); });
  m.def("brush_settings_row_simple", [](const std::string &section, const std::string &label) {
    return brush_settings_row_simple(section, label);
  });
  /* The project's viewport overlays: their switches by name, and setting one (unsaved, as in the popover). */
  static const std::pair<const char *, bool ViewportOverlays::*> overlay_switches[] = {
      {"show", &ViewportOverlays::show},
      {"grid", &ViewportOverlays::grid},
      {"cursor", &ViewportOverlays::cursor},
      {"camera_frame", &ViewportOverlays::camera_frame},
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
      {"passepartout", &ViewportOverlays::passepartout},
      {"passepartout_kept", &ViewportOverlays::passepartout_kept},
      {"navigation_bar", &ViewportOverlays::navigation_bar},
  };
  /* For tests: whether the project's overlays darken the canvas outside the camera's frame. */
  m.def("passepartout_shown", [](bool camera_used) {
    return passepartout_shown(current_context().document->overlays, camera_used);
  });
  /* Panels and folding rows open or folded, as the project keeps them ("<editor>/<panel>": open). */
  /* The workspaces (oanim.wm.workspaces), as the file has them. */
  m.def("workspaces", []() { return screen_to_text(current_context().wm->screen); });
  /* For tests: whether ImGui's notes about mistakes in the interface's code show over the window (OANIM_DEV_WARNINGS). */
  m.def("ui_dev_warnings", []() {
    return ImGui::GetCurrentContext() && (ImGui::GetIO().ConfigDebugHighlightIdConflicts ||
                                          ImGui::GetIO().ConfigErrorRecoveryEnableTooltip);
  });
  m.def("ui_open", []() { return current_context().document->ui_open; });
  m.def("set_ui_open", [](const std::string &key, bool open) {
    Context &C = current_context();
    C.document->ui_open[key] = open;
    C.undo->mark_changed();
  });
  /* Panel `title` in Properties' tab `tab` (its label), as drawn: open, and a click leaving it `open`, kept as clicking
   * its header keeps it (ui_fold_record under ui_fold_scope_set). */
  /* The Layers editor's drag and drop (layer_drop_plan): its rows 22 tall from y 0, indented from x 0, every group as
   * opened; where `moving` dragged to (x, y) lands, and with `apply` dropped there. */
  m.def("layers_settings_open", []() { layers_settings_open_request(); });
  m.def("layers_rows", []() {
    Context &C = current_context();
    py::list out;
    for (const LayerShownRow &r : layers_shown_rows(*C.document, 22.0f)) {
      const Layer *l = layer_find(*C.document, r.id);
      out.append(py::make_tuple(l ? l->name : std::string(), r.depth, r.id));
    }
    return out;
  });
  /* The rows as last drawn in the window: (id, left edge, top) each, for a test to click and look at. */
  m.def("layers_rows_drawn", []() {
    py::list out;
    float x = 0.0f;
    for (const LayerShownRow &r : layers_rows_drawn(&x)) {
      out.append(py::make_tuple(r.id, x, r.y));
    }
    return out;
  });
  m.def("layers_drop", [](uint64_t moving, float x, float y, bool apply) {
    Context &C = current_context();
    const LayerDropPlan p = layer_drop_plan(*C.document, layers_shown_rows(*C.document, 22.0f), moving, x, y, 0.0f, 22.0f);
    py::dict d;
    d["target"] = p.target;
    d["where"] = p.where;
    d["into"] = p.box_row >= 0;
    d["line_x"] = p.line_x;
    d["line_y"] = p.line_y;
    d["closed_group"] = p.closed_group;
    d["valid"] = p.valid;
    d["stays"] = p.stays;
    d["leaves"] = p.leaves;
    d["words"] = p.words;
    d["moved"] = apply && layer_drop_apply(C, moving, p);
    return d;
  });
  m.def("properties_panel_open", [](const std::string &tab, const std::string &title, bool default_open) {
    Context &C = current_context();
    ui_bind_project(C.document, C.undo);
    ui_fold_scope_set("Properties/" + tab);
    const bool open = ui_fold_state(ui_fold_scope_of("Properties") + "/" + title, default_open);
    ui_fold_scope_set("");
    return open;
  });
  /* Properties' tab `tab` (its label): its cards' order as kept, the file's or the built-in layout's; [] for none. */
  m.def("properties_panel_order", [](const std::string &tab) {
    const std::vector<std::string> *kept = ui_panel_order_kept(current_context().document, "Properties/" + tab);
    return kept ? *kept : std::vector<std::string>();
  });
  /* Tab `tab`'s cards put in order `names`, as dragging its cards keeps it; [] lets go of it. */
  m.def("set_properties_panel_order", [](const std::string &tab, const std::vector<std::string> &names) {
    Context &C = current_context();
    if (names.empty()) {
      C.document->ui_panel_order.erase("Properties/" + tab);
    }
    else {
      C.document->ui_panel_order["Properties/" + tab] = names;
    }
    C.undo->mark_changed();
  });
  m.def("properties_panel_click", [](const std::string &tab, const std::string &title, bool default_open, bool open) {
    Context &C = current_context();
    ui_bind_project(C.document, C.undo);
    ui_fold_scope_set("Properties/" + tab);
    ui_fold_record(ui_fold_scope_of("Properties") + "/" + title, default_open, open);
    ui_fold_scope_set("");
  });
  /* A layer clicked while a layer eyedropper is on, as a Layers editor row is (mask.pick's started first): whether
   * one was on. */
  m.def("layer_eyedropper_pick", [](uint64_t id, bool shift) {
    Context &C = current_context();
    ui_mask_pick_update(C);
    if (!ui_layer_eyedropper_active()) {
      return false;
    }
    ui_layer_eyedropper_pick(C, id, shift);
    ui_mask_pick_update(C);
    return true;
  }, py::arg("id"), py::arg("shift") = false);
  /* Whether the viewport draws the edited layers' wires now (overlay_wires_shown), out of Wireframe shading or in it. */
  m.def(
      "overlay_wires_shown",
      [](bool wireframe_shading) {
        const Context &C = current_context();
        return overlay_wires_shown(C.document->overlays, C.wm->tool_settings, wireframe_shading);
      },
      py::arg("wireframe_shading") = false);
  m.def("overlays", []() {
    const ViewportOverlays &ov = current_context().document->overlays;
    py::dict d;
    for (const auto &[name, field] : overlay_switches) {
      d[name] = ov.*field;
    }
    static const char *const handles[] = {"NONE", "SELECTED", "SHAPE", "ALL"};
    static const char *const armature[] = {"OFF", "SELECTED", "ON"};
    d["handles"] = handles[int(ov.handles)];
    d["armature"] = armature[int(ov.armature)];
    d["point_size"] = ov.point_size;
    d["handle_size"] = ov.handle_size;
    d["raster_mask_color"] = py::make_tuple(ov.raster_mask_color[0], ov.raster_mask_color[1], ov.raster_mask_color[2]);
    d["raster_mask_opacity"] = ov.raster_mask_opacity;
    return d;
  });
  m.def("set_overlay", [](const std::string &name, py::object value) {
    Context &C = current_context();
    ViewportOverlays &ov = C.document->overlays;
    bool found = false;
    for (const auto &[id, field] : overlay_switches) {
      if (name == id) {
        ov.*field = value.cast<bool>();
        found = true;
      }
    }
    if (name == "point_size" || name == "handle_size") {
      (name == "point_size" ? ov.point_size : ov.handle_size) =
          std::clamp(finite_number(value), OVERLAY_SIZE_MIN, OVERLAY_SIZE_MAX);
      found = true;
    }
    if (name == "raster_mask_opacity") {
      ov.raster_mask_opacity = std::clamp(finite_number(value), RASTER_MASK_OPACITY_MIN, RASTER_MASK_OPACITY_MAX);
      found = true;
    }
    if (name == "raster_mask_color") {
      const py::sequence color = value.cast<py::sequence>();
      for (size_t i = 0; i < 3; i++) {
        ov.raster_mask_color[i] = std::clamp(finite_number(color[i]), 0.0f, 1.0f);
      }
      found = true;
    }
    if (name == "handles" || name == "armature") {
      const std::string v = value.cast<std::string>();
      static const char *const handles[] = {"NONE", "SELECTED", "SHAPE", "ALL"};
      static const char *const armature[] = {"OFF", "SELECTED", "ON"};
      for (int i = 0; i < (name == "handles" ? 4 : 3); i++) {
        if (v == (name == "handles" ? handles[i] : armature[i])) {
          if (name == "handles") {
            ov.handles = HandleDisplay(i);
          }
          else {
            ov.armature = ArmatureDisplay(i);
          }
          found = true;
        }
      }
    }
    if (!found) {
      throw py::value_error("no overlay setting " + name);
    }
    C.undo->mark_view_changed();
  });
  /* The ViewportActionPanel's operator: (idname, args, editor) or None, and running it again. */
  m.def("last_operation", []() -> py::object {
    const LastOperation *last = operator_last_redo(current_context());
    if (!last) {
      return py::none();
    }
    return py::make_tuple(last->idname, last->args, last->area);
  });
  m.def("last_operation_note", []() -> std::string {
    const LastOperation *last = operator_last_redo(current_context());
    return last ? last->note : std::string();
  });
  m.def("redo_last", [](const std::map<std::string, std::string> &args) {
    return std::string(op_status_name(operator_redo_last(current_context(), args)));
  });
  /* What the Properties editor was asked to show and flash: (tab asked for, layer id, path, panel). */
  m.def("properties_flash", [] {
    const WindowManager &wm = *current_context().wm;
    return py::make_tuple(wm.properties_tab_request, wm.properties_flash.layer, wm.properties_flash.path,
                          wm.properties_flash.panel);
  });
  m.def(
      "event_simulate",
      [](const std::string &type, bool ctrl, bool shift, bool alt, const std::string &area, bool typing) {
        Context &C = current_context();
        if (C.wm->modal_running) {
          /* A running G/R/S takes the keys itself, as a real key press goes to it. */
          C.wm->modal_keys.push_back({to_upper(type), ctrl, shift, alt});
          return true;
        }
        const std::string saved_area = C.area_type;
        if (!area.empty()) {
          C.area_type = area;
        }
        /* A key "over the viewport" has the mouse there, as viewport-only operators expect. */
        const bool saved_mouse = C.wm->mouse_in_viewport;
        C.wm->mouse_in_viewport = saved_mouse || area == "Viewport";
        const bool handled = wm_handle_key_event(C, {to_upper(type), ctrl, shift, alt}, typing);
        C.wm->mouse_in_viewport = saved_mouse;
        C.area_type = saved_area;
        return handled;
      },
      py::arg("type"), py::arg("ctrl") = false, py::arg("shift") = false, py::arg("alt") = false,
      py::arg("area") = "", py::arg("typing") = false);

  /* An image (RGBA bytes, rows from the top) onto the system clipboard, as Copy Image does a render. */
  m.def("clipboard_set_image", [](py::bytes rgba, int width, int height) {
    const std::string data = rgba;
    if (width <= 0 || height <= 0 || data.size() != size_t(width) * size_t(height) * 4) {
      throw py::value_error("rgba must hold width * height * 4 bytes");
    }
    std::string error;
    if (!clipboard_set_image(reinterpret_cast<const uint8_t *>(data.data()), width, height, &error)) {
      throw std::runtime_error("Could not copy the image: " + error);
    }
  });

  /* A render of the current frame to a PNG, done by the window on its next frame (none in background
   * runs). */
  m.def("render_png", [](const std::string &path, int width, int height, bool guides, bool transparent) {
    WindowManager &wm = *current_context().wm;
    if (wm.background) {
      throw std::runtime_error("No window to render with in a background run");
    }
    wm.render_file = {true, path, width, height, guides, transparent};
  });

  /* Test hook: the document rendered as the viewport renders it from frame to frame (one renderer kept between calls,
   * its layer runs and partial renders on), width by height pixels, `zoom` pixels per unit around (cx, cy); `fresh`: by
   * a renderer of its own, drawing everything. (premultiplied RGBA bytes, first row the bottom; the part drawn anew
   * (x0, y0, x1, y1), or None if all of it was), or None without OpenGL. */
  /* `cache`: the kept renderer asks a frame cache of the keys of every image it drew whole (SceneRenderer::
   * set_frame_cache), and a third value says whether this one was in it (no pixels then). `touch`: every layer given a
   * new revision first, as the app does when the frame changes. `guides`: guides shown (a setting: changed, the next
   * render draws all of its image). `forget`: the frame cache's keys let go first. `content`: the stamp of everything
   * drawn from but the view (SceneRenderer::set_content, as the viewport gives it; 0: unknown). `renderer`: which of
   * the kept renderers (each its own, as each view has one; they share the spare images between renders). `roomy`: as a
   * view's camera canvas (SceneRenderer::set_roomy), its images kept through a smaller size. `final`: over the background,
   * as an export is drawn. */
  static std::map<int, SceneRenderer *> kepts;
  m.def("render_kept", [](int width, int height, float zoom, float cx, float cy, bool fresh, bool cache,
                          bool touch, bool guides, bool forget, uint64_t content, int renderer_number,
                          bool roomy, bool solid, bool plain, bool final, bool page,
                          const std::vector<uint64_t> &local_view) -> py::object {
    SceneRenderer *&kept = kepts[renderer_number];
    if (!kept) {
      kept = new SceneRenderer();
    }
    static std::set<uint64_t> keys;
    if (forget) {
      keys.clear();
    }
    SceneRenderer own;
    SceneRenderer &renderer = fresh ? own : *kept;
    if (touch) {
      document_touch_all(*current_context().document);
    }
    const Document &doc = *current_context().document;
    renderer.set_interactive(true);
    renderer.set_layer_runs(true);
    renderer.set_roomy(roomy);
    /* `solid`: as the viewport's Solid shading draws (SceneRenderer::set_solid). */
    renderer.set_solid(solid);
    /* `page`: as a viewport's, shown over the background colour (SceneRenderer::set_over_page). */
    renderer.set_over_page(page);
    /* `plain`: a glaze laid by the blend alone, as the viewport's Solid has it too (SceneRenderer::set_glaze_plain). */
    renderer.set_glaze_plain(plain);
    renderer.set_show_guides(guides);
    /* `local_view`: only those layers, as a viewport in Local View (SceneRenderer::set_local_view). */
    renderer.set_local_view(doc, local_view);
    renderer.set_content(content);
    renderer.set_frame_cache(cache ? std::function<bool(uint64_t)>([](uint64_t k) { return keys.count(k) > 0; })
                                   : std::function<bool(uint64_t)>());
    const Transform2D to_pixels{zoom, 0, 0, zoom, width * 0.5f - cx * zoom, height * 0.5f - cy * zoom};
    std::vector<uint8_t> rgba;
    int w = 0, h = 0;
    const unsigned int texture = renderer.render(doc, width, height, to_pixels, preferences().viewport_quality, 4,
                                                 final ? &doc.background : nullptr);
    if (cache && renderer.last_cached()) {
      return py::make_tuple(py::none(), py::none(), true);
    }
    if (texture == 0 || !renderer.read_pixels(rgba, &w, &h)) {
      return py::none();
    }
    if (cache && renderer.complete() && renderer.last_frame_key() != 0) {
      keys.insert(renderer.last_frame_key());
    }
    int box[4];
    const bool partial = renderer.last_partial(box);
    py::object pixels = py::bytes(reinterpret_cast<const char *>(rgba.data()), rgba.size());
    py::object redrawn = partial ? py::object(py::make_tuple(box[0], box[1], box[2], box[3])) : py::object(py::none());
    if (cache) {
      return py::make_tuple(pixels, redrawn, false);
    }
    return py::make_tuple(pixels, redrawn);
  }, py::arg("width"), py::arg("height"), py::arg("zoom"), py::arg("cx"), py::arg("cy"), py::arg("fresh") = false,
     py::arg("cache") = false, py::arg("touch") = false, py::arg("guides") = false,
     py::arg("forget") = false, py::arg("content") = 0, py::arg("renderer") = 0, py::arg("roomy") = false,
     py::arg("solid") = false, py::arg("plain") = false, py::arg("final") = false,
     py::arg("page") = false, py::arg("local_view") = std::vector<uint64_t>());
  /* Test hook: render_kept's kept renderer `renderer` drew everything in its last render but brushed lines whose stamps
   * are still being made in the background (SceneRenderer::stamps_coming); whether it is complete; and whether it stood
   * in only for lines whose stamps were being made (come since or not). */
  m.def("render_kept_state", [](int renderer_number) {
    SceneRenderer *kept = kepts[renderer_number];
    return py::make_tuple(kept && kept->stamps_coming(), kept && kept->complete(), kept && kept->stamps_waited());
  }, py::arg("renderer") = 0);
  /* Test hook: render_kept's kept renderer `renderer`'s images of part of the canvas and sized ones (a zoomed-out
   * Traced line's): (placed count, placed pixels, sized count, sized pixels). */
  /* Measuring hook: render_kept_images summed over every renderer (the views' too). */
  m.def("renderer_images_all", []() {
    const SceneRenderer::ImagesHeld h = SceneRenderer::images_held_all();
    return py::make_tuple(h.placed, h.placed_pixels, h.sized, h.sized_pixels);
  });
  m.def("render_kept_images", [](int renderer_number) {
    SceneRenderer *kept = kepts[renderer_number];
    const SceneRenderer::ImagesHeld h = kept ? kept->images_held() : SceneRenderer::ImagesHeld();
    return py::make_tuple(h.placed, h.placed_pixels, h.sized, h.sized_pixels);
  }, py::arg("renderer") = 0);
  /* Test hook: render_kept's renderer `renderer` makes ahead the images a render at `width` by `height` takes
   * (SceneRenderer::prepare_targets), a call a frame as a view at a zoom's rest does, until they are all there: how many
   * calls that took (64 at most; 1 without OpenGL). */
  m.def("render_prepare_targets", [](int width, int height, int renderer_number) {
    SceneRenderer *&kept = kepts[renderer_number];
    if (!kept) {
      kept = new SceneRenderer();
    }
    int calls = 1;
    while (!kept->prepare_targets(width, height) && calls < 64) {
      calls++;
    }
    return calls;
  }, py::arg("width"), py::arg("height"), py::arg("renderer") = 0);
  /* Test hooks: drawings whose Inside and Outside lines were placed (not found placed by another renderer), and
   * gradient pictures made, so far. */
  m.def("aligned_lines_made", []() { return aligned_lines_made(); });
  m.def("gradient_images_made", []() { return gradient_images_made(); });
  m.def("brushed_lines_made_alone", []() { return brushed_lines_made_alone(); });
  /* Images of part of the canvas (SceneRenderer::acquire_placed_target): on or off, and how many taken so far. */
  m.def("placed_images", [](py::object on) {
    if (!on.is_none()) {
      placed_images_set(on.cast<bool>());
    }
    return placed_images_taken();
  }, py::arg("on") = py::none());
  /* Of those, how many for lines (a brushed line's stamps, a painted line's picture), not counted by placed_images. */
  m.def("placed_line_images", []() { return placed_line_images_taken(); });
  /* A zoomed-out Traced line's images loose (True: any spare as big serves) or exact as before (False); None leaves it.
   * Returns (taken, made new) so far. */
  m.def("sized_line_images", [](py::object loose) {
    const std::pair<int, int> n = sized_line_images(loose.is_none() ? -1 : loose.cast<bool>() ? 1 : 0);
    return py::make_tuple(n.first, n.second);
  }, py::arg("loose") = py::none());
  /* A renderer's layer runs let go of at the same size keep their images (True) or free them as before (False); None
   * leaves it. Returns whether they do. */
  m.def("run_images_kept", [](py::object on) {
    return run_images_kept(on.is_none() ? -1 : on.cast<bool>() ? 1 : 0);
  }, py::arg("on") = py::none());
  /* Alpha Masks of hard layers through the stencil: on or off, and how many cards have gone that way so far. */
  m.def("alpha_masks_stencil", [](py::object on) {
    return alpha_masks_stencil(on.is_none() ? -1 : on.cast<bool>() ? 1 : 0);
  }, py::arg("on") = py::none());
  /* Every layer's world transform worked out alone, and once for all of them (LayerTransformScope): the most any of
   * their numbers are apart, and how many layers. */
  m.def("layer_transforms_kept_check", [] {
    const Document &doc = *current_context().document;
    const std::vector<const Layer *> flat = document_layers_flat(doc);
    std::vector<Transform2D> alone;
    for (const Layer *l : flat) {
      alone.push_back(layer_world_transform(doc, l->id));
    }
    const LayerIndexScope index(doc);
    const LayerTransformScope kept(doc);
    double most = 0.0;
    for (int again = 0; again < 2; again++) {
      for (size_t i = 0; i < flat.size(); i++) {
        const Transform2D t = layer_world_transform(doc, flat[i]->id);
        for (const auto &[a, b] : {std::pair(t.a, alone[i].a), std::pair(t.b, alone[i].b), std::pair(t.c, alone[i].c),
                                   std::pair(t.d, alone[i].d), std::pair(t.tx, alone[i].tx), std::pair(t.ty, alone[i].ty)})
        {
          most = std::max(most, std::abs(double(a) - double(b)));
        }
      }
    }
    return py::make_tuple(most, flat.size());
  });
  /* Alpha Masks read from the image that holds them already: on or off (measuring and tests); returns whether on. */
  m.def("mask_images_taken", [](py::object on) {
    return mask_images_taken(on.is_none() ? -1 : on.cast<bool>() ? 1 : 0);
  }, py::arg("on") = py::none());
  /* What the menu's Symmetrize says it will do with a layer. */
  m.def("symmetrize_tells", [](uint64_t layer) { return layer_symmetrize_tells(*current_context().document, layer); });
  /* Small pictured layers' pictures side by side in one image: on or off (measuring and tests); returns whether on. */
  m.def("picture_slots", [](py::object on) {
    return picture_slots(on.is_none() ? -1 : on.cast<bool>() ? 1 : 0);
  }, py::arg("on") = py::none());
  /* Line: Under through a depth mark: on or off, and how many layers drawn that way so far. */
  m.def("under_lines_marked", [](py::object on) {
    return under_lines_marked(on.is_none() ? -1 : on.cast<bool>() ? 1 : 0);
  }, py::arg("on") = py::none());
  /* A zoom's new stamps made in the background (SceneRenderer::stamps_ask): on or off, and how many lines' asked for so
   * far. stamps_ahead_wait returns once every one asked for is made. */
  m.def("stamps_ahead", [](py::object on) {
    return stamps_ahead(on.is_none() ? -1 : on.cast<bool>() ? 1 : 0);
  }, py::arg("on") = py::none());
  m.def("stamps_upload_most", [](int64_t bytes) { return stamps_upload_most(bytes); }, py::arg("bytes") = -1);
  m.def("stamps_ahead_wait", []() {
    py::gil_scoped_release release;
    parallel_background_wait();
  });

  /* The 2D cursor (document space). */
  m.def("cursor_get", []() {
    const float2 c = current_context().wm->tool_settings.cursor;
    return py::make_tuple(c.x, c.y);
  });
  m.def("cursor_set", [](float x, float y) { current_context().wm->tool_settings.cursor = {x, y}; });
  /* Transform Layer's Show Grid Lines. */
  m.def("layer_grid_lines", []() { return current_context().wm->tool_settings.layer_grid; });
  m.def("layer_grid_lines_set", [](bool on) { current_context().wm->tool_settings.layer_grid = on; });
  m.def("gizmo_mode", []() { return current_context().wm->tool_settings.gizmo_mode; });
  m.def("gizmo_mode_set", [](int mode, int cells) {
    ToolSettings &ts = current_context().wm->tool_settings;
    ts.gizmo_mode = std::clamp(mode, 0, 1);
    if (cells > 0) {
      ts.warp_cells = std::clamp(cells, 1, 8);
    }
  });
  m.def("warp_cells", []() { return current_context().wm->tool_settings.warp_cells; });
  /* The viewport tool, by its Tool order. */
  /* What the viewport's tool bar does each frame: the tool for the active layer's kind (oanim.wm.tool_follow_layer). */
  m.def("tool_follow_layer", []() { tool_follow_active_layer(current_context()); });
  m.def("tool", []() {
    return std::string(tool_identifier(current_context().wm->tool_settings.tool));
  });
  /* The Annotate tool's variant (oanim.wm.annotate_mode), as wm.tool_annotate's mode= names it. */
  m.def("annotate_mode", []() -> std::string {
    switch (current_context().wm->tool_settings.annotate_mode) {
      case AnnotateMode::Draw: return "DRAW";
      case AnnotateMode::Line: return "LINE";
      case AnnotateMode::GuideLine: return "GUIDE_LINE";
      case AnnotateMode::GuidePerspective: return "GUIDE_PERSPECTIVE";
      case AnnotateMode::GuideGrid: return "GUIDE_GRID";
    }
    return "";
  });
  /* The Annotate tool's header (oanim.wm.annotate_settings): the colour and thickness new notes take, the Draw | Erase
   * switch and the eraser's radius (screen pixels). */
  m.def("annotate_settings", []() {
    const ToolSettings &ts = current_context().wm->tool_settings;
    py::dict d;
    d["color"] = py::make_tuple(ts.annotate_color.r, ts.annotate_color.g, ts.annotate_color.b, ts.annotate_color.a);
    d["thickness"] = ts.annotate_thickness;
    d["erase"] = ts.annotate_erase;
    d["radius"] = ts.annotate_eraser_radius;
    return d;
  });
  m.def("annotate_settings_set", [](const py::dict &values) {
    ToolSettings &ts = current_context().wm->tool_settings;
    for (const auto &[k, v] : values) {
      const std::string key = py::str(k);
      if (key == "color") {
        const py::sequence c = py::reinterpret_borrow<py::sequence>(v);
        ts.annotate_color = {std::clamp(c[0].cast<float>(), 0.0f, 1.0f), std::clamp(c[1].cast<float>(), 0.0f, 1.0f),
                             std::clamp(c[2].cast<float>(), 0.0f, 1.0f),
                             c.size() > 3 ? std::clamp(c[3].cast<float>(), 0.0f, 1.0f) : 1.0f};
      }
      else if (key == "thickness") {
        ts.annotate_thickness = std::clamp(v.cast<float>(), ANNOTATION_THICKNESS_MIN, ANNOTATION_THICKNESS_MAX);
      }
      else if (key == "erase") {
        ts.annotate_erase = v.cast<bool>();
      }
      else if (key == "radius") {
        ts.annotate_eraser_radius = std::clamp(v.cast<float>(), 2.0f, 200.0f);
      }
      else {
        throw py::key_error("Unknown annotate setting '" + key + "' (color, thickness, erase, radius)");
      }
    }
  });
  /* The Sculpt tool on a raster layer (oanim.wm.raster_sculpt_settings): its brush and header. */
  m.def("raster_sculpt_settings", []() {
    const ToolSettings &ts = current_context().wm->tool_settings;
    py::dict d;
    d["brush"] = std::string(raster_sculpt_brush_identifier(ts.raster_sculpt_brush));
    d["radius"] = ts.warp_radius;
    d["radius_pen"] = ts.warp_radius_pen;
    d["pressure"] = ts.warp_pressure;
    d["pressure_pen"] = ts.warp_pressure_pen;
    d["falloff"] = std::string(proportional_falloff_identifier(ts.warp_falloff));
    d["rate"] = ts.warp_rate;
    d["twirl_ccw"] = ts.warp_twirl_ccw;
    d["bloat"] = ts.warp_bloat;
    d["pin"] = ts.warp_pin;
    d["mesh"] = ts.warp_mesh;
    return d;
  });
  m.def("raster_sculpt_settings_set", [](const py::dict &values) {
    ToolSettings &ts = current_context().wm->tool_settings;
    for (const auto &[k, v] : values) {
      const std::string key = py::str(k);
      const auto unit = [&]() { return std::clamp(v.cast<float>(), 0.0f, 1.0f); };
      if (key == "brush") {
        const std::string id = py::str(v);
        bool found = false;
        for (int i = 0; i < 5; i++) {
          if (id == raster_sculpt_brush_identifier(RasterSculptBrush(i))) {
            ts.raster_sculpt_brush = RasterSculptBrush(i);
            found = true;
          }
        }
        if (!found) {
          throw py::value_error("brush is PUSH, RECONSTRUCT, SMOOTH, TWIRL or PINCH");
        }
      }
      else if (key == "radius") {
        ts.warp_radius = std::clamp(v.cast<float>(), 1.0f, 2000.0f);
      }
      else if (key == "radius_pen") {
        ts.warp_radius_pen = v.cast<bool>();
      }
      else if (key == "pressure") {
        ts.warp_pressure = unit();
      }
      else if (key == "pressure_pen") {
        ts.warp_pressure_pen = v.cast<bool>();
      }
      else if (key == "falloff") {
        ProportionalFalloff f;
        if (!proportional_falloff_from_identifier(py::str(v), &f) || f == ProportionalFalloff::Random) {
          throw py::value_error("falloff is SMOOTH, SPHERE, ROOT, INVERSE_SQUARE, SHARP, LINEAR or CONSTANT");
        }
        ts.warp_falloff = f;
      }
      else if (key == "rate") {
        ts.warp_rate = unit();
      }
      else if (key == "twirl_ccw") {
        ts.warp_twirl_ccw = v.cast<bool>();
      }
      else if (key == "bloat") {
        ts.warp_bloat = v.cast<bool>();
      }
      else if (key == "pin") {
        ts.warp_pin = v.cast<bool>();
      }
      else if (key == "mesh") {
        ts.warp_mesh = v.cast<bool>();
      }
      else {
        throw py::key_error("Unknown raster sculpt setting '" + key +
                            "' (brush, radius, radius_pen, pressure, pressure_pen, falloff, rate, twirl_ccw, bloat, "
                            "pin, mesh)");
      }
    }
  });
  /* Test hook: the Sculpt tool's live warp on a raster layer, or None: its layer, strokes, tiles of the field and
   * the longest offset (the layer's pixels). */
  m.def("raster_warp_info", []() -> py::object {
    const Document &doc = *current_context().document;
    if (!doc.raster_warp) {
      return py::none();
    }
    const RasterWarp &w = *doc.raster_warp;
    float longest = 0.0f;
    for (const auto &[key, tile] : w.tiles) {
      for (size_t i = 0; i + 1 < tile->size(); i += 2) {
        longest = std::max(longest, std::hypot((*tile)[i], (*tile)[i + 1]));
      }
    }
    py::dict d;
    d["layer"] = w.layer;
    d["strokes"] = w.strokes;
    d["tiles"] = w.tiles.size();
    d["longest"] = longest;
    return d;
  });
  /* Test hook: how many pixels the fill shown by the Fill Bucket's drag covers. */
  m.def("fill_bucket_shown", []() { return fill_bucket_shown(); });
  /* Test hook: what the last Fill Bucket fill from vector line art made (data/vector_fill.hh): segments copied or
   * made, bridges crossed and holes. */
  m.def("vector_fill_last", []() {
    const VectorFillMade made = vector_fill_last();
    py::dict d;
    d["copied"] = made.copied;
    d["bridges"] = made.bridges;
    d["holes"] = made.holes;
    return d;
  });
  /* Ctrl Tab's pie for the active layer (oanim.wm.tool_pie). */
  m.def("tool_pie", []() {
    const ToolPieView pie = tool_pie_view(current_context());
    py::dict d;
    py::list slots;
    for (const ToolPieView::Slot &slot : pie.slots) {
      py::dict s;
      s["tool"] = slot.tool >= 0 ? py::object(py::str(tool_identifier(Tool(slot.tool)))) : py::object(py::none());
      s["label"] = slot.label;
      s["usable"] = slot.usable;
      slots.append(s);
    }
    d["slots"] = slots;
    d["last"] = pie.last >= 0 ? py::object(py::str(tool_identifier(Tool(pie.last)))) : py::object(py::none());
    d["lit"] = pie.lit;
    d["open"] = pie.open;
    d["menu"] = pie.menu;
    d["centre"] = py::make_tuple(pie.centre.x, pie.centre.y);
    return d;
  });
  m.def("pie_let_go", [](bool hold, bool out, bool left_middle, int lit, bool lit_empty, bool centre_picks) {
    const PieLetGo g = pie_let_go(hold, out, left_middle, lit, lit_empty, centre_picks);
    return g == PieLetGo::Pick ? "PICK" : g == PieLetGo::PickMiddle ? "MIDDLE" : g == PieLetGo::Cancel ? "CANCEL" : "";
  });
  m.def("tool_pie_load", [](const std::string &path) { tool_pie_load(path); });
  m.def("tool_pie_save", [](const std::string &path) { return tool_pie_save(path); });

  /* Mirror editing (the viewport header's butterfly X). */
  m.def("mirror_editing", []() {
    const Layer *layer = document_active_layer(*current_context().document);
    return layer && layer->mirror_x;
  });
  m.def("set_mirror_editing", [](bool x) {
    Context &C = current_context();
    const std::vector<const Layer *> layers = document_layers_flat(*C.document);
    if (std::any_of(layers.begin(), layers.end(), [&](const Layer *l) { return l->mirror_x != x; })) {
      layers_mirror_x_set_all(*C.document, x);
      C.undo->push(x ? "Mirror X On" : "Mirror X Off", *C.document);
    }
  });

  /* Snap (the viewport header's magnet) and what it lands on; snap_move_delta is how a move's change lands. */
  m.def("snapping", []() {
    const ToolSettings &ts = current_context().wm->tool_settings;
    py::dict d;
    d["on"] = ts.snap;
    d["points"] = ts.snap_points;
    d["pen_join"] = ts.pen_join;
    return d;
  });
  m.def(
      "set_snapping",
      [](py::object on, py::object points, py::object pen_join) {
        ToolSettings &ts = current_context().wm->tool_settings;
        const ToolSettings was = ts;
        if (!on.is_none()) {
          ts.snap = on.cast<bool>();
        }
        if (!points.is_none()) {
          ts.snap_points = points.cast<bool>();
        }
        if (!pen_join.is_none()) {
          ts.pen_join = pen_join.cast<bool>();
        }
        if (ts.snap != was.snap || ts.snap_points != was.snap_points) {
          current_context().undo->mark_changed(); /* Saved with the file. */
        }
      },
      py::arg("on") = py::none(), py::arg("points") = py::none(), py::arg("pen_join") = py::none());
  m.def("snapping_now", [](bool ctrl) { return current_context().wm->tool_settings.snapping(ctrl); });
  m.def("snap_move_delta", [](std::array<float, 2> base, std::array<float, 2> delta,
                              std::vector<std::array<float, 2>> targets, float reach) {
    std::vector<float2> t;
    for (const auto &p : targets) {
      t.push_back({p[0], p[1]});
    }
    bool point = false;
    const float2 d = snap_move_delta({base[0], base[1]}, {delta[0], delta[1]}, t, reach, &point);
    return py::make_tuple(d.x, d.y, point);
  });

  /* Proportional editing (the viewport header's, O). */
  m.def("proportional_editing", []() {
    const ToolSettings &ts = current_context().wm->tool_settings;
    return py::make_tuple(ts.proportional, proportional_falloff_identifier(ts.proportional_falloff),
                          ts.proportional_connected, ts.proportional_size);
  });
  m.def("set_proportional_editing", [](bool on, const std::string &falloff, bool connected, float size) {
    ToolSettings &ts = current_context().wm->tool_settings;
    if (!proportional_falloff_from_identifier(falloff, &ts.proportional_falloff)) {
      throw py::value_error("unknown falloff '" + falloff + "'");
    }
    ts.proportional = on;
    ts.proportional_connected = connected;
    ts.proportional_size = std::max(size, 1e-6f);
  });
  /* Onion skins (anim/onion.hh): the frames ghosts show on and their wires, for the layers being edited. */
  m.def("onion_frames", []() {
    Context &C = current_context();
    const Document &doc = *C.document;
    py::list out;
    for (const OnionGhost &g : onion_ghosts(doc, onion_layers(doc, editable_layers(C)))) {
      py::dict d;
      d["frame"] = g.frame;
      d["after"] = g.after;
      d["distance"] = g.distance;
      out.append(d);
    }
    return out;
  });
  m.def("onion_wires", []() {
    Context &C = current_context();
    const Document &doc = *C.document;
    const std::vector<uint64_t> layers = onion_layers(doc, editable_layers(C));
    py::list out;
    for (const OnionWires &w : onion_wires(doc, layers, onion_ghosts(doc, layers))) {
      py::list lines;
      for (const std::vector<float2> &line : w.lines) {
        py::list pts;
        for (const float2 p : line) {
          pts.append(py::make_tuple(p.x, p.y));
        }
        lines.append(pts);
      }
      py::dict d;
      d["frame"] = w.ghost.frame;
      d["after"] = w.ghost.after;
      d["lines"] = lines;
      out.append(d);
    }
    return out;
  });
  /* Test hook: the document as a viewport renders it, width by height pixels, `zoom` pixels per unit around (cx, cy),
   * with its faded onion skins under what is edited (gpu/onion_pictures.hh), every ghost made: (premultiplied RGBA
   * bytes, first row the top; the ghosts' pictures drawn for it, not taken from those kept), or None without OpenGL.
   * `alone`: the ghosts' picture by itself. */
  m.def("onion_canvas", [](int width, int height, float zoom, float cx, float cy, bool alone, bool runs) -> py::object {
    static OnionPictures *pictures = new OnionPictures();
    static SceneRenderer *renderer = new SceneRenderer();
    static uint64_t stamp = 0;
    Context &C = current_context();
    const Document &doc = *C.document;
    const Transform2D to_pixels{zoom, 0, 0, zoom, width * 0.5f - cx * zoom, height * 0.5f - cy * zoom};
    const int quality = preferences().viewport_quality;
    const std::vector<uint64_t> layers = doc.onion_style == OnionStyle::Faded ? onion_layers(doc, editable_layers(C)) :
                                                                                std::vector<uint64_t>();
    const int drawn = onion_pictures_drawn();
    stamp++;
    for (int i = 0; i < 2000 && (i == 0 || pictures->pending()); i++) {
      if (i > 0) {
        std::this_thread::sleep_for(std::chrono::milliseconds(2));
      }
      pictures->update(doc, layers, onion_ghosts(doc, layers), stamp,
                       {width, height, to_pixels, quality, 4, false, true, false}, 1000.0, false, false);
    }
    SceneRenderer own;
    SceneRenderer &r = alone ? own : *renderer;
    r.set_interactive(true);
    r.set_layer_runs(runs);
    r.set_show_guides(false);
    r.set_ghosts(pictures->shown());
    const Document empty;
    std::vector<uint8_t> rgba;
    int w = 0, h = 0;
    for (int i = 0; i < 2000 && (i == 0 || !r.complete()); i++) {
      if (r.render(alone ? empty : doc, width, height, to_pixels, quality, 4) == 0) {
        return py::none();
      }
    }
    if (!r.read_pixels(rgba, &w, &h)) {
      return py::none();
    }
    return py::make_tuple(py::bytes(reinterpret_cast<const char *>(rgba.data()), rgba.size()),
                          onion_pictures_drawn() - drawn);
  }, py::arg("width"), py::arg("height"), py::arg("zoom"), py::arg("cx") = 0.0f, py::arg("cy") = 0.0f,
     py::arg("alone") = false, py::arg("runs") = true);
  /* Motion paths (anim/motion_path.hh): what they trace now, over which frames, and where (as drawn). */
  /* Test hook: the colours the wire and point overlay of layer `id`, and the motion paths' lines, take over a canvas
   * that is `left` left of x = `split` and `right` from there on (document space). */
  /* Test hook: whether a path dot is left out under the handle lines ((ax, ay, bx, by) in pixels). */
  m.def("path_dot_under_handles", [](float x, float y, std::vector<std::tuple<float, float, float, float>> lines) {
    std::vector<std::pair<float2, float2>> segments;
    for (const auto &[ax, ay, bx, by] : lines) {
      segments.push_back({{ax, ay}, {bx, by}});
    }
    return path_dot_under_handles({x, y}, segments, 2.5f * 0.5f + 3.0f);
  });
  /* Test hook: Preferences' Click Reach (times the usual reach). */
  m.def("click_reach", []() { return preferences().click_reach; });
  m.def("set_click_reach", [](float f) { preferences().click_reach = std::clamp(f, 0.5f, 3.0f); });
  /* Test hooks: every preference as preferences.json holds it, and loaded from such text (the keymap's changes put
   * to work at once, as the window's loop does), Load Factory Preferences, the keymap's changes, Undo Steps. */
  m.def("preferences_json", []() { return preferences_to_json(); });
  /* For the tests: a small file written whole or not at all (core/app_files.hh). */
  m.def("file_replace", [](const std::string &path, const std::string &text) {
    return file_replace(std::filesystem::path(std::u8string(path.begin(), path.end())), text);
  });
  /* A toolbar picture's colour (0xRRGGBB, as its SVG has it) as the theme draws it: its icon part's named colour, as
   * colourful as Icon Saturation says and kept readable, or a grey in the toolbar's Icon; on the picked tool's tile
   * with `on_accent`. Also the named colours of the parts it used. */
  /* Check Theme: every readability pair as the theme draws it (foreground, background, read against, contrast, the
   * ratio asked, whether an icon's rim was counted, whether it passes). */
  m.def("theme_check", []() {
    theme_shades_apply();
    py::list out;
    for (const ThemeReadable &r : theme_check()) {
      py::dict d;
      d["fore"] = ui_color_name(r.pair->fore);
      d["back"] = r.pair->back;
      d["ratio"] = r.pair->ratio;
      d["icon"] = r.pair->icon;
      d["fore_rgb"] = r.fore;
      d["back_rgb"] = r.back;
      d["against_rgb"] = r.against;
      d["contrast"] = r.contrast;
      d["rim"] = r.rim;
      d["passes"] = r.passes;
      out.append(d);
    }
    return out;
  });
  /* Fix's rule for a named colour (empty when it has no background to read on). */
  m.def("theme_fix_rule", [](const std::string &name) {
    UiColor c;
    if (!ui_color_find(name, &c)) {
      throw py::value_error("no colour named " + name);
    }
    return ui_readable_fix_rule(c, preferences().theme);
  });
  /* All Colours' tree: each named colour's parent (a name, or None at a main colour's root or among the fixed), the
   * main colours its rule names, and how many rules name it. */
  m.def("ui_color_tree", []() {
    const UiColorGraph g = ui_color_graph(preferences().theme);
    py::dict out;
    for (int i = 0; i < UI_COLOR_COUNT; i++) {
      py::dict d;
      d["parent"] = g.parent[size_t(i)] < 0 ? py::object(py::none())
                                             : py::object(py::str(ui_color_name(UiColor(g.parent[size_t(i)]))));
      py::list mains;
      for (const int m2 : g.mains[size_t(i)]) {
        mains.append(ui_main_name(m2));
      }
      d["mains"] = mains;
      d["followers"] = g.followers[size_t(i)];
      out[py::str(ui_color_name(UiColor(i)))] = d;
    }
    return out;
  });
  /* The colours a wildcard name (Set Matching) reaches. */
  m.def("theme_matching", [](const std::string &pattern) { return ui_colors_matching(pattern); });
  /* Whether a colour given a rule would follow itself round (Preferences' Set refuses it). */
  m.def("theme_rule_loops", [](const std::string &name, const std::string &text) {
    UiColor c;
    if (!ui_color_find(name, &c)) {
      throw py::value_error("no colour named " + name);
    }
    return ui_color_rule_loops(c, text, preferences().theme);
  });
  m.def("icon_part_shown", [](unsigned int rgb, bool on_accent) {
    theme_shades_apply();
    std::vector<int> parts;
    const unsigned int shown = icon_part_shown(rgb, on_accent, &parts);
    std::vector<std::string> names;
    for (const int p : parts) {
      names.push_back(p == ICON_PART_MAIN ? "main" : ui_color_name(UiColor(p)));
    }
    return pybind11::make_tuple(shown, names);
  });
  /* A motion path icon's colour (0xRRGGBB) in the hue of the paths' colour in the preferences. */
  m.def("theme_path_hue", [](unsigned int rgb) { return theme_path_hue(rgb); });
  /* An icon's colour (0xRRGGBB) as the theme draws it, with `tint`'s icon colour laid on: "plain" (Icon), "accent"
   * (Icon on Accent), "toolbar" (Toolbar Icon) or "toolbar_picked" (Toolbar Icon Picked). */
  m.def("theme_icon_white", [](unsigned int rgb, const std::string &tint) {
    theme_shades_apply();
    IconTint which = IconTint::Plain;
    if (tint == "accent") {
      which = IconTint::Accent;
    }
    else if (tint == "toolbar") {
      which = IconTint::Toolbar;
    }
    else if (tint == "toolbar_picked") {
      which = IconTint::ToolbarPicked;
    }
    else if (tint != "plain") {
      throw py::value_error("tint is plain, accent, toolbar or toolbar_picked");
    }
    return theme_icon_white(rgb, which);
  },
        py::arg("rgb"), py::arg("tint") = "plain");
  /* The colour an icon's halo is drawn in on `back` (0xRRGGBB, opaque: Icon Rim laid on it), or -1 for no halo. */
  m.def("theme_icon_halo", [](unsigned int icon, unsigned int back) {
    theme_shades_apply();
    ImU32 rim = 0;
    float r = 0.0f;
    {
      const IconBackScope on(back);
      if (!ui_icon_halo(IM_COL32((icon >> 16) & 0xff, (icon >> 8) & 0xff, icon & 0xff, 255), false, &rim, &r)) {
        return -1;
      }
    }
    return int((rim & 0xFF) << 16 | (rim & 0xFF00) | ((rim >> 16) & 0xFF));
  });
  /* A toolbar button's tile (0xRRGGBB): its tool in use, under the pointer, or neither. */
  m.def("toolbar_tile_fill", [](bool active, bool hovered) {
    theme_shades_apply();
    const unsigned int c = toolbar_tile_fill(active, hovered);
    return (c & 0xFF) << 16 | (c & 0xFF00) | ((c >> 16) & 0xFF);
  }, py::arg("active") = false, py::arg("hovered") = false);
  /* `rgb` darker by `percent`, as a rim in a thing's own colour (Own Colour, Darker). */
  m.def("theme_rim_darker", [](unsigned int rgb, float percent) { return theme_rim_darker(rgb, percent); });
  /* A timeline key's rim round `fill` (0xRRGGBB, alpha 0-255) at `fade`: (0xRRGGBB, alpha). */
  m.def("theme_key_rim", [](unsigned int fill, int alpha, float fade) {
    theme_shades_apply();
    const unsigned int c = theme_key_rim(IM_COL32((fill >> 16) & 0xff, (fill >> 8) & 0xff, fill & 0xff,
                                                  std::clamp(alpha, 0, 255)),
                                         fade);
    return py::make_tuple((c & 0xFF) << 16 | (c & 0xFF00) | ((c >> 16) & 0xFF), int(c >> 24));
  }, py::arg("fill"), py::arg("alpha") = 255, py::arg("fade") = 1.0f);
  /* A toolbar picture's pixels and its own-colour rim's (in a window), None without GL. */
  m.def("icon_rim_pixels", [](const std::string &name, int w, int h) -> py::object {
    theme_shades_apply();
    std::vector<unsigned int> icon, rim;
    if (!ui_icon_rim_pixels(name.c_str(), w, h, &icon, &rim)) {
      return py::none();
    }
    return py::make_tuple(icon, rim);
  });
  /* Whether picture icon `name` gets a rim on `back` (0xRRGGBB): by its colour or its white parts'; None without GL. */
  m.def("icon_rim_shown", [](const std::string &name, int w, int h, unsigned int back) -> py::object {
    theme_shades_apply();
    bool shown = false;
    if (!ui_icon_rim_shown(name.c_str(), w, h, back, &shown)) {
      return py::none();
    }
    return py::bool_(shown);
  });
  /* The images drawn for an icon on a display of `density` pixels to a unit (in a window), its rim's first when it has
   * one: (x0, y0, x1, y1, texture width, texture height) each. Empty without GL. */
  m.def("icon_images", [](const std::string &name, float x, float y, float size, float density, bool layered,
                          unsigned int back) {
    theme_shades_apply();
    py::list out;
    for (const IconImageDrawn &i : ui_icon_images(name.c_str(), layered, ImVec2(x, y), size, density, back)) {
      out.append(py::make_tuple(i.min.x, i.min.y, i.max.x, i.max.y, i.w, i.h));
    }
    return out;
  }, py::arg("name"), py::arg("x"), py::arg("y"), py::arg("size"), py::arg("density"), py::arg("layered") = false,
        py::arg("back") = 0x282828);
  /* Whether an icon of colour `icon` on `back` (0xRRGGBB) gets the theme's Icon Shadow. */
  m.def("theme_icon_shadowed", [](unsigned int icon, unsigned int back) { return theme_icon_shadowed(icon, back); });
  m.def("theme_accent_shade", [](unsigned int rgb) {
    const unsigned int c = theme_accent_shade(rgb);
    return (c & 0xFF) << 16 | (c & 0xFF00) | (c >> 16 & 0xFF);
  });
  /* A Font Weight's growth of each stroke side (pixels at the interface's size), and how wide a text is in the
   * interface's font as drawn now (0 in a background run, which has no fonts). */
  m.def("font_weight_pixels", [](int weight) { return font_weight_pixels(weight); });
  m.def("text_width", [](const std::string &text) {
    return ImGui::GetCurrentContext() != nullptr && ImGui::GetIO().Fonts->Fonts.Size > 0 ?
               ImGui::CalcTextSize(text.c_str()).x :
               0.0f;
  });
  /* One letter of a font file as the interface would make it at a weight and spacing (see GlyphProbe). */
  m.def(
      "font_glyph_probe",
      [](const std::string &path, int weight, int spacing, const std::string &letter, int hinting, bool subpixel,
         float gamma, bool snap) {
    py::dict d;
    const GlyphProbe g = font_glyph_probe(path, weight, spacing, letter.empty() ? 0u : unsigned(letter[0]), hinting,
                                          subpixel, gamma, snap);
    d["found"] = g.found;
    d["advance"] = g.advance;
    d["ink"] = g.ink;
    d["solid_share"] = g.solid_share;
    d["weight_axis"] = g.weight_axis;
    d["grown"] = g.grown;
    d["fringe"] = g.fringe;
    return d;
      },
      py::arg("path"), py::arg("weight"), py::arg("spacing"), py::arg("letter"), py::arg("hinting") = 1,
      py::arg("subpixel") = false, py::arg("gamma") = -1.0f, py::arg("snap") = true);
  /* How a font file's letters are fitted to the interface: (scale, shift). */
  m.def("font_fit", [](const std::string &path) {
    const FontFit fit = font_fit(path);
    return std::make_pair(fit.scale, fit.shift);
  });
  m.def("check_icon_rect", [](float x, float y, float size) {
    const CheckIconRect r = check_icon_rect(x, y, size);
    return py::make_tuple(r.x, r.y, r.size);
  });
  /* A named colour (ui/ui_colors_list.hh) as the preferences' theme draws it (0xRRGGBB), worked out first; a name that
   * isn't one raises. */
  m.def("theme_color", [](const std::string &name) {
    UiColor color;
    if (!ui_color_find(name, &color)) {
      throw py::value_error("no colour named " + name);
    }
    theme_shades_apply();
    return ui_rgb(color);
  });
  /* A named colour's opacity (0-255), and its rule in the preferences' theme (its own change or its default). */
  m.def("theme_color_alpha", [](const std::string &name) {
    UiColor color;
    if (!ui_color_find(name, &color)) {
      throw py::value_error("no colour named " + name);
    }
    theme_shades_apply();
    return ui_alpha(color);
  });
  m.def("theme_color_rule", [](const std::string &name) {
    UiColor color;
    if (!ui_color_find(name, &color)) {
      throw py::value_error("no colour named " + name);
    }
    return ui_color_rule(color, preferences().theme);
  });
  m.def("theme_color_rule_default", [](const std::string &name, bool light) {
    UiColor color;
    if (!ui_color_find(name, &color)) {
      throw py::value_error("no colour named " + name);
    }
    return std::string(ui_color_rule_default(color, light));
  });
  /* A rule (ui/color_rules.hh) worked out in the preferences' theme: (0xRRGGBB, opacity); ValueError saying why when
   * it isn't one. */
  m.def("color_rule", [](const std::string &text) {
    RuleColor c;
    std::string error;
    if (!ui_color_rule_eval(text, preferences().theme, &c, &error)) {
      throw py::value_error(error);
    }
    return py::make_tuple(c.rgb, c.alpha);
  });
  /* A rule read and written back (as the theme file keeps it). */
  m.def("color_rule_text", [](const std::string &text) {
    ColorRule r;
    std::string error;
    if (!color_rule_parse(text, &r, &error)) {
      throw py::value_error(error);
    }
    return color_rule_text(r);
  });
  m.def("color_contrast", [](unsigned int a, unsigned int b) { return color_contrast(a, b); });
  /* A named colour as drawn (ImGui's ImU32: alpha in the top byte, red in the lowest), at `alpha`. */
  m.def("theme_color_drawn", [](const std::string &name, int alpha) {
    UiColor color;
    if (!ui_color_find(name, &color)) {
      throw py::value_error("no colour named " + name);
    }
    theme_shades_apply();
    return ui_col(color, alpha);
  });
  /* Every theme preset: the app's own, then the person's (name, builtin, kind). */
  m.def("theme_presets", []() {
    py::list out;
    const auto add = [&](const ThemePreset &t) {
      py::dict d;
      d["name"] = t.name;
      d["builtin"] = t.builtin;
      d["kind"] = THEME_KIND_KEYS[std::clamp(t.colors.kind, 0, 3)];
      out.append(d);
    };
    for (const ThemePreset &t : theme_presets_builtin()) {
      add(t);
    }
    for (const ThemePreset &t : preferences().theme_presets_user) {
      add(t);
    }
    return out;
  });
  /* Import Theme...: the themes in a .json or .vsix made presets, the first picked; a list of what each took (name,
   * kind, matched, total). ValueError with the reason when there were none. */
  m.def("theme_import", [](const std::string &path) {
    const ThemeImport read = theme_import_file(path);
    if (read.themes.empty()) {
      throw py::value_error(read.error);
    }
    theme_import_add(read, path);
    preferences_from_json(preferences_to_json());
    py::list out;
    for (size_t i = 0; i < read.themes.size(); i++) {
      py::dict d;
      d["name"] = preferences().theme_presets_user[preferences().theme_presets_user.size() - read.themes.size() + i].name;
      d["kind"] = THEME_KIND_KEYS[std::clamp(read.themes[i].preset.colors.kind, 0, 3)];
      d["matched"] = read.themes[i].matched;
      d["total"] = read.themes[i].total;
      out.append(d);
    }
    return out;
  });
  /* New Theme from colours: the preset made from a base colour, an accent and a contrast (0-100), added and picked;
   * its name back. */
  m.def("theme_from_colours", [](const std::string &name, unsigned int base, unsigned int accent, float contrast) {
    theme_from_colours_add(theme_from_colours(name, base & 0xFFFFFF, accent & 0xFFFFFF, contrast));
    preferences_from_json(preferences_to_json());
    return preferences().theme_preset;
  });
  /* The theme in use as design tokens (JSON text). */
  m.def("theme_tokens_export", []() { return theme_tokens_text(preferences().theme, preferences().theme_preset); });
  /* Follow Contrast Themes told a contrast theme's state (`on`, and its colours by Windows' names: window,
   * window_text, highlight, highlight_text, gray_text, button_face, button_text, hot_light): true if it changed the
   * theme. */
  m.def("theme_follow_contrast", [](bool on, const py::dict &colours) {
    SystemContrast sys;
    sys.on = on;
    const auto get = [&](const char *key, uint32_t *v) {
      if (colours.contains(key)) {
        *v = colours[key].cast<uint32_t>() & 0xFFFFFF;
      }
    };
    get("window", &sys.window);
    get("window_text", &sys.window_text);
    get("highlight", &sys.highlight);
    get("highlight_text", &sys.highlight_text);
    get("gray_text", &sys.gray_text);
    get("button_face", &sys.button_face);
    get("button_text", &sys.button_text);
    get("hot_light", &sys.hot_light);
    const bool changed = theme_follow_contrast_apply(sys);
    if (changed) {
      preferences_from_json(preferences_to_json());
    }
    return changed;
  });
  /* A code editor theme's text as plain JSON (comments and trailing commas taken out). */
  m.def("json_relaxed", [](const std::string &text) { return json_relaxed(text); });
  /* Follow System told Windows' mode (`dark`): true if it picked another preset. */
  m.def("theme_follow_system", [](bool dark) {
    const bool changed = theme_follow_system_apply(dark);
    if (changed) {
      /* Read back as a whole, so the interface follows (the theme applied again). */
      preferences_from_json(preferences_to_json());
    }
    return changed;
  });
  /* Picks a theme preset as the Preset dropdown does: the one picked keeps its changes for later. */
  m.def("theme_preset_set", [](const std::string &name) {
    theme_preset_switch(name);
    preferences_from_json(preferences_to_json());
  });
  /* The line drawn round buttons, fields and panels by hand (0xRRGGBB), -1 when the theme draws none (not high
   * contrast). */
  m.def("theme_contrast_border", []() {
    theme_shades_apply();
    const unsigned int c = ui_contrast_border_or(0u);
    return c == 0u ? -1 : int((c & 0xFFu) << 16 | (c & 0xFF00u) | ((c >> 16) & 0xFFu));
  });
  /* Every named colour: its name, what it colours, as drawn now and its default in the theme (0xRRGGBB). */
  m.def("theme_colors", []() {
    theme_shades_apply();
    py::list out;
    for (int i = 0; i < UI_COLOR_COUNT; i++) {
      py::dict d;
      d["name"] = ui_color_name(UiColor(i));
      d["description"] = ui_color_description(UiColor(i));
      d["rgb"] = ui_rgb(UiColor(i));
      d["default"] = ui_color_default(UiColor(i), preferences().theme);
      d["alpha"] = ui_alpha(UiColor(i));
      d["rule"] = ui_color_rule(UiColor(i), preferences().theme);
      out.append(d);
    }
    return out;
  });
  m.def("preferences_load_json", [](const std::string &text) {
    if (!preferences_from_json(text)) {
      return false;
    }
    if (!keymaps().changes_load(preferences().keymap_changes.empty() ? "[]" : preferences().keymap_changes)) {
      keymaps().restore_all();
    }
    return true;
  });
  m.def("preferences_factory", []() {
    preferences_factory();
    keymaps().restore_all();
  });
  m.def("keymap_changes", []() { return keymaps().changes_json(); });
  /* An exported keymap's changes, kept in the preferences (Preferences > Keymap > Import... reads the same text). */
  m.def("keymap_load_changes", [](const std::string &text) {
    if (!keymaps().changes_load(text)) {
      return false;
    }
    preferences().keymap_changes = keymaps().changes_json();
    preferences_save();
    return true;
  });
  m.def("undo_steps_max", []() { return int(UndoStack::steps_max()); });
  /* Preferences opened at a section ("themes") and a panel outlined in it ("Viewport Overlays"), as a link to a
   * setting does. */
  m.def(
      "preferences_window_open",
      [](const std::string &section, const std::string &panel) { preferences_window_open(section, panel); },
      py::arg("section") = "", py::arg("panel") = "");
  m.def("preferences_window_close", []() { preferences_window_close(); });
  /* Help > Report a Bug and Suggest a Feature: the pages' links, a report's details, a zip made into `folder` (its
   * path), and whether the window is open (closed by bug_report_close). */
  m.def("bug_report_url", []() { return bug_report_url(); });
  m.def("idea_url", []() { return idea_url(); });
  m.def("bug_report_details", [](const std::string &crash_report) { return bug_report_details(crash_report); },
        py::arg("crash_report") = "");
  m.def("bug_report_system", []() {
    const BugReportSystem &s = bug_report_system();
    py::dict d;
    d["version"] = s.version;
    d["os"] = s.os;
    d["gpu"] = s.gpu;
    return d;
  });
  m.def("bug_report_system_set", [](const std::string &version, const std::string &gpu) {
    bug_report_system_set(version, gpu);
  });
  m.def("url_query_encode", [](const std::string &text) { return url_query_encode(text); });
  m.def(
      "bug_report_make",
      [](const std::string &folder, bool include_file, bool include_screenshot, const std::string &crash_report,
         bool include_dump) {
        std::string error;
        const std::string path = bug_report_make(
            current_context(), folder, {include_file, include_screenshot, crash_report, include_dump}, &error);
        if (path.empty()) {
          throw py::value_error(error);
        }
        return path;
      },
      py::arg("folder"), py::arg("include_file") = false, py::arg("include_screenshot") = false,
      py::arg("crash_report") = "", py::arg("include_dump") = true);
  /* Operator Search's rows as (idname, group, name, shortcut), and what it leaves out. */
  m.def("operator_search_rows", [](const std::string &text, const std::string &area) {
    py::list rows;
    for (const OperatorSearchRow &row : operator_search_rows(current_context(), text, area)) {
      rows.append(py::make_tuple(row.idname, row.group, row.name, row.shortcut));
    }
    return rows;
  }, py::arg("text") = "", py::arg("area") = "Viewport");
  m.def("operator_search_left_out", []() { return operator_search_left_out(); });
  m.def("operator_search_is_open", []() { return operator_search_is_open(); });
  m.def("bug_report_is_open", []() { return bug_report_is_open(); });
  /* After a crash: the offer waiting, shown (as the app does once nothing else is asked) and the crash it holds. */
  m.def("bug_report_crash_offer", [](const std::string &crash_txt) { bug_report_crash_offer(crash_txt); });
  m.def("bug_report_crash_waiting", []() { return bug_report_crash_waiting(); });
  m.def("bug_report_crash_show", []() { bug_report_crash_show(); });
  m.def("bug_report_crash", []() { return bug_report_crash(); });
  m.def("bug_report_has_screenshot", []() { return bug_report_has_screenshot(); });
  m.def("bug_report_close", []() { bug_report_close(); });
  /* Find Colours Under Pointer: started and stopped; a named colour as ui_col hands it out and the source read back
   * from it; the main colours one is worked out from; the things under a point (smallest first) and a pick there; the
   * rows Preferences lists for the pick. */
  m.def("colour_sample_start", []() { colour_sample_start(); });
  m.def("colour_sample_cancel", []() { colour_sample_cancel(); });
  m.def("colour_sample_on", []() { return colour_sample_on(); });
  m.def("colour_sample_mark", [](const std::string &name) {
    UiColor c;
    if (!ui_color_find(name, &c)) {
      throw py::value_error("no colour named " + name);
    }
    const unsigned int col = ui_col(c);
    return py::make_tuple(col, colour_source_name(colour_sample_source(col)));
  });
  m.def("ui_color_from", [](const std::string &name) {
    UiColor c;
    if (!ui_color_find(name, &c)) {
      throw py::value_error("no colour named " + name);
    }
    py::list out;
    for (const int m : ui_color_from(c, preferences().theme)) {
      out.append(ui_main_label(m));
    }
    return out;
  });
  m.def("colour_sample_levels", [](float x, float y) {
    py::list out;
    for (const ColourLevel &l : colour_sample_levels(ImVec2(x, y))) {
      py::dict d;
      d["min"] = py::make_tuple(l.min.x, l.min.y);
      d["max"] = py::make_tuple(l.max.x, l.max.y);
      d["window"] = l.window;
      py::list sources;
      for (const int s : l.sources) {
        sources.append(colour_source_name(s));
      }
      d["sources"] = sources;
      d["fixed"] = l.fixed;
      out.append(d);
    }
    return out;
  });
  /* Test hook: where an ImGui window ("Preferences") was last drawn, (x0, y0, x1, y1), or None. */
  m.def("ui_window_rect", [](const std::string &name) -> py::object {
    const ImGuiWindow *w = GImGui ? ImGui::FindWindowByName(name.c_str()) : nullptr;
    if (w == nullptr || !w->WasActive) {
      return py::none();
    }
    return py::make_tuple(w->Pos.x, w->Pos.y, w->Pos.x + w->Size.x, w->Pos.y + w->Size.y);
  });
  /* Test hook: a window opens at its first place and size again. */
  m.def("ui_window_forget", [](const std::string &name) { ImGui::ClearWindowSettings(name.c_str()); });
  m.def("colour_sample_pick_at", [](float x, float y, int level) { return colour_sample_pick_at(ImVec2(x, y), level); });
  m.def("preferences_colour_tools_show", [](int all_view, const std::string &popup) {
    preferences_colour_tools_show(all_view, popup);
  }, py::arg("all_view") = 0, py::arg("popup") = "");
  m.def("theme_fix", [](const std::string &color) { preferences_theme_fix(current_context(), color); }, py::arg("color") = "");
  m.def("preferences_search_rows",
        [](const std::string &query, const std::string &where) {
          return preferences_search_rows(current_context(), query, where);
        },
        py::arg("query"), py::arg("where") = "all");
  m.def("preferences_pick_rows", []() {
    std::vector<std::string> set, from;
    std::string label;
    preferences_pick_rows(&set, &from, &label);
    return py::make_tuple(set, from, label);
  });
  m.def("preferences_preset_point", [](const std::string &name) { preferences_preset_point(current_context(), name); });
  m.def("preferences_preset_pick",
        [](const std::string &name) { return preferences_preset_pick(current_context(), name); });
  m.def("preferences_pick_other_rows", []() { return preferences_pick_other_rows(); });
  m.def("preferences_pick_settings",
        [](const std::vector<std::string> &colours) { return preferences_pick_settings(colours); });
  /* Test hook: the display's scale as the window manager has it (background runs have no Interface Scale). */
  m.def("set_display_scale", [](float s) { current_context().wm->ui_scale = std::clamp(s, 0.5f, 3.0f); });
  /* Test hooks: the window moved to a display of another scale; the scales, the display's and the interface's. */
  m.def("display_scale_simulate", [](float s) { current_context().wm->display_scale_wanted = std::clamp(s, 0.5f, 3.0f); });
  m.def("window_size", []() { return py::make_tuple(ImGui::GetIO().DisplaySize.x, ImGui::GetIO().DisplaySize.y); });
  m.def("interface_scales", []() {
    return py::make_tuple(current_context().wm->display_scale, current_context().wm->ui_scale);
  });
  /* Test hook: what the overlays key a layer's drawing by. */
  m.def("overlay_drawing_identity", [](uint64_t id) -> uint64_t {
    const Layer *layer = layer_find(*current_context().document, id);
    return layer ? overlay_drawing_identity_test(*layer) : 0;
  });
  m.def("motion_path_press_kind", [](bool on_handle, bool on_path, bool thing_under) {
    static const char *const names[] = {"HANDLE", "PATH", "PICK", "DESELECT"};
    return std::string(names[int(motion_path_press_kind(on_handle, on_path, thing_under))]);
  });
  m.def("motion_path_press_taken", [](const std::string &brush, bool on_key, bool alt) {
    PathBrush b = PathBrush::Edit;
    path_brush_from_id(brush, &b);
    return motion_path_press_taken(b == PathBrush::EditTiming, on_key, alt);
  });
  m.def("motion_path_vector_under", [](float x, float y, float zoom) {
    return motion_path_vector_under_test(current_context(), {x, y}, zoom);
  });
  m.def("path_hover_quiet_update", [](bool moving, float x, float y) {
    path_hover_quiet_update(moving, float2(x, y));
    return path_hover_quiet();
  });
  /* Test hook: the Transform Layer box's drag done, after the layer's transform was changed. */
  m.def("layer_gizmo_finish", [](const std::string &name) { layer_gizmo_finish(current_context(), name.c_str()); });
  m.def("layer_box", []() {
    const LayerBoxValues v = layer_box_test(current_context());
    py::dict d;
    d["layers"] = v.layers;
    d["turn"] = v.turn;
    d["lo"] = py::make_tuple(v.lo.x, v.lo.y);
    d["hi"] = py::make_tuple(v.hi.x, v.hi.y);
    d["pivot"] = py::make_tuple(v.pivot.x, v.pivot.y);
    return d;
  });
  m.def("layer_box_drag", [](const std::string &mode, int handle, float x0, float y0, float x1, float y1, bool shift,
                             bool alt, bool ctrl) {
    return layer_box_drag_test(current_context(), mode.at(0), handle, {x0, y0}, {x1, y1}, shift, alt, ctrl);
  });
  m.def("cursor_wrap", [](float v, float lo, float hi) { return cursor_wrap(v, lo, hi); });
  m.def("modal_cursor", [](const std::string &kind, const std::vector<std::pair<float, float>> &places, bool cancel) {
    std::vector<float2> at;
    for (const auto &[x, y] : places) {
      at.push_back({x, y});
    }
    py::list out;
    for (const ModalCursorShown &s :
         modal_cursor_test(current_context(), kind.empty() ? 'G' : kind[0], at, cancel))
    {
      py::dict d;
      d["grab"] = s.grab;
      d["box"] = py::make_tuple(s.lo_x, s.lo_y, s.hi_x, s.hi_y);
      d["drawn"] = s.drawn;
      d["running"] = s.running;
      out.append(d);
    }
    return out;
  });
  m.def("brush_cursor", [](float half, bool drawn) {
    const BrushCursorShown s = brush_cursor_test(current_context(), half, drawn);
    return py::make_tuple(s.hidden, s.drawn);
  });
  /* Test hook: the way (radians, y up) a brush following the line is shown turned after the mouse has gone through
   * `moves`. */
  m.def("brush_cursor_way", [](const std::vector<std::pair<float, float>> &moves) {
    std::vector<float2> places;
    for (const auto &[x, y] : moves) {
      places.push_back({x, y});
    }
    return brush_cursor_test(current_context(), 10.0f, false, places).way;
  });
  /* Test hooks: the share of its size the Draw tool's brush shows at with this pressure and tilt (0-1); the pressure the
   * user usually presses with, after pen strokes of `strokes` [(x, y, pressure)], a screen pixel `pixel` of their units. */
  m.def("brush_outline_size", [](float pressure, float tilt) {
    BrushInputs in;
    in.pressure = pressure;
    in.tilt = tilt;
    return brush_outline_size(tool_brush(current_context().wm->tool_settings), in);
  }, py::arg("pressure"), py::arg("tilt") = 0.0f);
  m.def("brush_cursor_last", []() { return brush_cursor_last(); });
  m.def("pen_usual_pressure", [](const std::vector<std::vector<std::tuple<float, float, float>>> &strokes, float pixel) {
    for (const auto &stroke : strokes) {
      std::vector<InkSample> samples;
      for (const auto &[x, y, pressure] : stroke) {
        samples.push_back({{x, y}, pressure});
      }
      pen_usual_learn(samples, pixel);
    }
    return pen_usual_pressure();
  }, py::arg("strokes") = std::vector<std::vector<std::tuple<float, float, float>>>(), py::arg("pixel") = 1.0f);
  /* Test hook: the loops [[(x, y)]] of the Draw tool's brush as its cursor shows it, 1 the brush's half size, y up;
   * none for a circle (brush_outline). */
  m.def("brush_outline", [](float dir, std::optional<float> lean) {
    std::vector<std::vector<std::pair<float, float>>> out;
    for (const OutlineLoop &loop :
         brush_outline(current_context().wm->tool_settings.style.brush, dir, lean ? &*lean : nullptr))
    {
      auto &line = out.emplace_back();
      for (const float2 p : loop) {
        line.push_back({p.x, p.y});
      }
    }
    return out;
  }, py::arg("dir") = 0.0f, py::arg("lean") = std::nullopt);
  m.def("box_gizmo", [](const std::vector<std::tuple<float, float, bool, bool, bool, bool, bool, float>> &inputs) {
    std::vector<BoxTestInput> in;
    for (const auto &[x, y, down, ctrl, shift, alt, escape, seconds] : inputs) {
      in.push_back({x, y, down, ctrl, shift, alt, escape, seconds});
    }
    py::list out;
    for (const BoxTestShown &shown : box_gizmo_test(current_context(), in)) {
      py::dict d;
      py::list handles;
      for (const float2 &p : shown.handles) {
        handles.append(py::make_tuple(p.x, p.y));
      }
      d["drawn"] = shown.drawn;
      d["handles"] = handles;
      d["knob"] = py::make_tuple(shown.knob.x, shown.knob.y);
      d["pivot"] = py::make_tuple(shown.pivot.x, shown.pivot.y);
      d["distort"] = shown.distort;
      d["distort_line"] = shown.distort_line;
      d["readout"] = shown.readout;
      d["cursor"] = shown.cursor;
      d["cursor_degrees"] = shown.cursor_degrees;
      d["stop"] = shown.stop;
      out.append(d);
    }
    return out;
  });
  m.def("box_fit_stops", [](const std::vector<std::pair<float, float>> &places) {
    std::vector<float2> in;
    for (const auto &[x, y] : places) {
      in.push_back({x, y});
    }
    py::list out;
    for (const BoxStop &stop : box_fit_stops(in)) {
      py::list at;
      for (const float2 &p : stop.at) {
        at.append(py::make_tuple(p.x, p.y));
      }
      out.append(py::make_tuple(stop.angle * 180.0f / PI, at));
    }
    return out;
  });
  /* Test hook: the sizes a cursor's pictures are given to the system in, its own first (cursor_surface). */
  m.def("cursor_sizes", [](float scale, float density) {
    std::vector<int> sizes;
    if (SDL_Surface *surface = cursor_surface(CursorSign::Move, 0.0f, scale, density)) {
      int count = 0;
      if (SDL_Surface **images = SDL_GetSurfaceImages(surface, &count)) {
        for (int k = 0; k < count; k++) {
          sizes.push_back(images[k]->w);
        }
        SDL_free(images);
      }
      SDL_DestroySurface(surface);
    }
    return sizes;
  });
  m.def("cursor_image", [](const std::string &sign, float degrees, int size) {
    const std::vector<uint8_t> rgba = cursor_image(sign == "turn"    ? CursorSign::Turn
                                                   : sign == "shear" ? CursorSign::Shear
                                                   : sign == "plus"  ? CursorSign::Plus
                                                   : sign == "cross" ? CursorSign::Cross
                                                                     : CursorSign::Move,
                                                   degrees, std::clamp(size, 8, 256));
    return py::bytes(reinterpret_cast<const char *>(rgba.data()), rgba.size());
  });
  m.def("cursor_shown", []() {
    static const char *const names[] = {"", "turn", "shear", "move", "plus", "cross"};
    return cursor_last_hidden() ? std::string("hidden") : std::string(names[int(cursor_last_shown())]);
  });
  m.def("motion_path_pick", [](float x, float y, float zoom, bool extend, bool apply) {
    return motion_path_pick_test(current_context(), {x, y}, zoom, extend, apply);
  });
  m.def("select_press_takes", [](float x, float y, float zoom) {
    return std::string(select_press_takes_test(current_context(), {x, y}, zoom));
  });
  m.def("select_click", [](float x, float y, float zoom, bool shift, bool ctrl) {
    select_click_test(current_context(), {x, y}, zoom, shift, ctrl);
  }, py::arg("x"), py::arg("y"), py::arg("zoom"), py::arg("shift") = false, py::arg("ctrl") = false);
  /* Where a layer is in memory, for checking that an edit refused leaves it there. */
  m.def("layer_address", [](uint64_t id) { return uint64_t(uintptr_t(layer_find(*current_context().document, id))); },
        py::arg("id"));
  m.def("move_menu_rows", [](const std::string &search) { return move_menu_rows_test(current_context(), search); },
        py::arg("search") = "");
  m.def("move_pick_click", [](uint64_t layer, uint64_t bone) { return move_pick_test(current_context(), layer, bone); },
        py::arg("layer"), py::arg("bone") = 0);
  m.def("move_group_rows", [](const std::string &search) { return move_group_rows_test(current_context(), search); },
        py::arg("search") = "");
  m.def("menu_request", []() { return current_context().wm->menu_request; });
  m.def("add_menu_kind", []() { return add_menu_kind_test(current_context()); });
  m.def("add_menu_why", []() { return add_menu_why_test(current_context()); });
  m.def("add_menu_items", []() { return add_menu_labels_test(current_context()); });
  m.def("header_menu_place", [](std::pair<float, float> bmin, std::pair<float, float> bmax, std::pair<float, float> size,
                                std::pair<float, float> smin, std::pair<float, float> smax) {
    const auto v = [](std::pair<float, float> p) { return ImVec2(p.first, p.second); };
    const ImVec2 at = header_menu_place(v(bmin), v(bmax), v(size), v(smin), v(smax));
    return std::make_pair(at.x, at.y);
  });
  m.def("points_panel", []() {
    const PointsPanelValues v = points_panel_values_test(current_context());
    py::dict d;
    if (!v.shown) {
      return py::object(py::none());
    }
    d["label"] = v.label;
    d["median"] = py::make_tuple(v.median.x, v.median.y);
    d["count"] = v.count;
    d["key"] = v.key;
    d["width_key"] = v.width_key;
    d["width"] = v.width;
    d["opacity"] = v.opacity;
    py::list weights;
    for (const auto &[bone, w] : v.weights) {
      weights.append(py::make_tuple(bone, w));
    }
    d["weights"] = v.weights_shown ? py::object(weights) : py::object(py::none());
    return py::object(d);
  });
  /* What the colour eyedropper takes with Alt at a document point (editors/overlay_contrast.hh). */
  m.def(
      "color_under",
      [](float x, float y, float pixel) {
        Context &C = current_context();
        animation_sync(*C.document);
        const ColorUnder under = color_under_point(*C.document, {x, y}, pixel, C.wm->local_view);
        py::dict d;
        d["found"] = under.found;
        d["color"] = py::make_tuple(under.color.r, under.color.g, under.color.b, under.color.a);
        d["label"] = under.label;
        d["why"] = under.why;
        return d;
      },
      py::arg("x"), py::arg("y"), py::arg("pixel") = 0.005f);
  /* The status bar's key icons for `keys` (as ui_status_key_icons): (icon, text on it, width at 16 pixels tall), the
   * width 0 when the icon's file is missing. */
  m.def("status_key_icons", [](const std::string &keys) {
    py::list out;
    for (const auto &[icon, text] : ui_status_key_icons(keys)) {
      out.append(py::make_tuple(icon, text, ui_icon_width(icon.c_str(), 16.0f)));
    }
    return out;
  });
  /* The colour eyedropper's cue by the cursor and its key hints (keys, text). */
  m.def(
      "color_eyedropper_cue",
      [](bool alt, bool shape, const std::string &label, const std::vector<float> &rgb, bool known) {
        const float c[3] = {rgb.size() > 0 ? rgb[0] : 0.0f, rgb.size() > 1 ? rgb[1] : 0.0f, rgb.size() > 2 ? rgb[2] : 0.0f};
        return ui_color_eyedropper_cue(alt, shape, label, c, known);
      },
      py::arg("alt"), py::arg("shape"), py::arg("label") = "", py::arg("rgb") = std::vector<float>{0, 0, 0},
      py::arg("known") = false);
  /* The tool in hand's status bar hints (keys, text), as the viewport shows them. */
  m.def("tool_status_hints", []() {
    py::list out;
    for (const StatusHint &h : viewport_tool_hints(current_context())) {
      out.append(py::make_tuple(h.keys, h.text));
    }
    return out;
  });
  m.def("color_eyedropper_hints", [](bool alt, bool shape) {
    py::list out;
    for (const StatusHint &h : ui_color_eyedropper_hints(alt, shape)) {
      out.append(py::make_tuple(h.keys, h.text));
    }
    return out;
  });
  /* The newest revision given: a view draws again when it moves on (data/document.hh). */
  m.def("revision_latest", []() { return revision_latest(); });
  /* A cancel's copy of the document, as G, R, S and the drags take one at their start, and putting it back as their
   * Esc does (document_restore). */
  static Document g_test_snapshot;
  m.def("snapshot_take", []() { g_test_snapshot = *current_context().document; });
  m.def("snapshot_restore", []() { document_restore(*current_context().document, std::move(g_test_snapshot)); });
  /* For fitting and tests only: Envelope's map of `points` by a shape's segments (each four places: a point, its out
   * handle, the next point's in handle, the next point) at rest and now, by any method on a line or a loop, Blended on
   * an open line too (vector_deform_envelope_test). */
  m.def(
      "envelope_map_test",
      [](const std::vector<std::array<std::array<float, 2>, 4>> &rest,
         const std::vector<std::array<std::array<float, 2>, 4>> &now, const std::vector<std::array<float, 2>> &points,
         bool closed, const std::string &method, float pre_blend, float post_blend) {
        EnvelopeMethod kind;
        if (!envelope_method_from_id(method, kind)) {
          throw py::value_error("method is STANDARD, BLENDED or SEAMLESS");
        }
        const auto segments = [](const std::vector<std::array<std::array<float, 2>, 4>> &in) {
          std::vector<std::array<float2, 4>> out;
          for (const std::array<std::array<float, 2>, 4> &c : in) {
            out.push_back({float2(c[0][0], c[0][1]), float2(c[1][0], c[1][1]), float2(c[2][0], c[2][1]),
                           float2(c[3][0], c[3][1])});
          }
          return out;
        };
        std::vector<float2> at;
        for (const std::array<float, 2> &q : points) {
          at.push_back(float2(q[0], q[1]));
        }
        py::list out;
        for (const float2 q : vector_deform_envelope_test(segments(rest), segments(now), closed, int(kind), pre_blend,
                                                          post_blend, at))
        {
          out.append(py::make_tuple(q.x, q.y));
        }
        return out;
      },
      py::arg("rest"), py::arg("now"), py::arg("points"), py::arg("closed") = false, py::arg("method") = "STANDARD",
      py::arg("pre_blend") = 0.0f, py::arg("post_blend") = 0.0f);
  /* A layer's revision: a new one whenever what is drawn of it may have changed (caches of its drawing go by it). */
  m.def("layer_revision", [](uint64_t id) {
    const Layer *l = layer_find(*current_context().document, id);
    if (!l) {
      throw py::value_error("no such layer");
    }
    return l->revision.value;
  });
  m.def("shape_card_edit", [](uint64_t layer, int shape, const std::string &field, const std::vector<float> &value, bool push) {
    return shape_card_edit_test(current_context(), layer, shape, field, value, push);
  });
  m.def("points_panel_drag", [](const std::string &field, const std::vector<float> &values, py::object during) {
    return points_panel_drag_test(current_context(), field, values, [&]() {
      if (!during.is_none()) {
        during();
      }
    });
  });
  m.def("bone_drag_begin", [](float x, float y, float zoom, bool alt) {
    return bone_drag_begin_test(current_context(), {x, y}, zoom, alt);
  });
  m.def("bone_drag_update", [](float x, float y, bool alt) { return bone_drag_update_test(current_context(), {x, y}, alt); });
  m.def("bone_drag_end", [](float x, float y, bool confirm) { return bone_drag_end_test(current_context(), {x, y}, confirm); });
  /* Its last argument, Ctrl, is kept for older scripts: Ctrl does nothing to the pen since Snap left the grid. */
  m.def("pen_press", [](float x, float y, float zoom, bool alt, bool /*ctrl*/) {
    return pen_press_test(current_context(), {x, y}, zoom, alt);
  });
  m.def("pen_drag", [](float x, float y, bool alt) { pen_drag_test(current_context(), {x, y}, alt); });
  m.def("pen_release", [](bool alt) { pen_release_test(current_context(), alt); });
  m.def("bone_rotate_drag_begin", [](float x, float y) { return bone_rotate_drag_begin_test(current_context(), {x, y}); });
  m.def("bone_rotate_drag_update", [](float degrees) { return bone_rotate_drag_update_test(current_context(), degrees); });
  m.def("bone_rotate_drag_end", [](float degrees, bool confirm) {
    return bone_rotate_drag_end_test(current_context(), degrees, confirm);
  });
  m.def("bone_press", [](float x, float y, float zoom, bool transform_tool, bool shift) {
    return bone_press_test(current_context(), {x, y}, zoom, transform_tool, shift);
  });
  m.def("handle_ends_shown", [](uint64_t id, int curve) {
    Context &C = current_context();
    animation_sync(*C.document);
    const Layer *layer = layer_find(*C.document, id);
    if (!layer) {
      throw py::value_error("no such layer");
    }
    py::list out;
    for (const auto &[in, out_end] : handle_ends_shown_test(C, *layer, curve)) {
      out.append(py::make_tuple(py::make_tuple(in.x, in.y), py::make_tuple(out_end.x, out_end.y)));
    }
    return out;
  });
  m.def("places_shown", [](uint64_t id, int point, const std::vector<std::pair<float, float>> &at) {
    Context &C = current_context();
    animation_sync(*C.document);
    const Layer *layer = layer_find(*C.document, id);
    if (!layer) {
      throw py::value_error("no such layer");
    }
    std::vector<StackPlace> places;
    for (const auto &[x, y] : at) {
      places.push_back({point, float2(x, y)});
    }
    py::list out;
    for (const float2 &p : layer_places_shown(*C.document, *layer, places)) {
      out.append(py::make_tuple(p.x, p.y));
    }
    return out;
  });
  m.def("points_shown", [](uint64_t id) {
    Context &C = current_context();
    animation_sync(*C.document);
    const Layer *layer = layer_find(*C.document, id);
    if (!layer) {
      throw py::value_error("no such layer");
    }
    py::list out;
    for (const float2 &p : points_shown_test(C, *layer)) {
      out.append(py::make_tuple(p.x, p.y));
    }
    return out;
  });
  /* Test hook: what pressing the Select tool at a document point grabs to drag; with drag, the selection after. */
  m.def("select_press_grab", [](float x, float y, float zoom, bool modifier, bool drag) {
    py::list out;
    for (const auto &[layer, points] : select_press_grab_test(current_context(), {x, y}, zoom, modifier, drag)) {
      out.append(py::make_tuple(layer, py::cast(points)));
    }
    return out;
  });
  /* Test hook: canvas_hash of `rgba` (bytes), as the viewport fingerprints a canvas read back. */
  m.def("canvas_hash", [](py::bytes rgba, int width, int height, float bg) {
    const std::string s = rgba;
    return canvas_hash(std::vector<uint8_t>(s.begin(), s.end()), width, height, Transform2D(), Color{bg, bg, bg, 1.0f});
  });
  /* The live viewport's last canvas read back, at a document point: (r, g, b) or None. */
  m.def("canvas_at", [](float x, float y) -> py::object {
    Color c;
    if (!canvas_now_at({x, y}, c)) {
      return py::none();
    }
    return py::make_tuple(c.r, c.g, c.b);
  });
  /* Test hook: a motion path handle line's runs of colour, key (0) to tip (1). */
  m.def("path_handle_colors", [](bool tip_picked, py::object under) {
    py::list out;
    Color seen{0.0f, 0.0f, 0.0f, 1.0f};
    if (!under.is_none()) {
      const py::tuple t = under;
      seen = Color{t[0].cast<float>(), t[1].cast<float>(), t[2].cast<float>(), 1.0f};
    }
    const std::function<bool(float2, Color &)> under_at = [&](float2, Color &c) {
      c = seen;
      return true;
    };
    for (const PathHandleRun &r : path_handle_pieces({0.0f, 0.0f}, {1.0f, 0.0f}, tip_picked, 0.05f,
                                                     under.is_none() ? nullptr : under_at))
    {
      char s[8];
      std::snprintf(s, sizeof(s), "#%02X%02X%02X", r.color & 0xff, (r.color >> 8) & 0xff, (r.color >> 16) & 0xff);
      out.append(py::make_tuple(r.from, r.to, std::string(s)));
    }
    return out;
  });
  m.def("controller_boxes_shown", [](uint64_t id) {
    /* Each 2 Axis Controller of a bone layer: whether its box shows, as it is picked now. */
    py::dict out;
    const Document &doc = *current_context().document;
    if (const Layer *layer = layer_find(doc, id)) {
      for (const Bone &b : layer->bones) {
        if (bone_is_controller(b)) {
          out[py::str(b.name)] = controller_box_shown(doc, b, b.selected || b.select_head || b.select_tail);
        }
      }
    }
    return out;
  });
  m.def("select_box_kind", [](bool shift, bool ctrl, bool alt, bool alt_removes) {
    const SelectBoxKind k = select_box_kind(shift, ctrl, alt, alt_removes);
    return std::string(k == SelectBoxKind::Remove ? "REMOVE" : k == SelectBoxKind::Add ? "ADD" : "SET");
  });
  m.def("area_shading_draw", [](int id, int frame, bool hovered, bool split) {
    /* Test hook: viewport `id` draws in UI frame `frame`: the mode it shows, whether it is the one last used
     * whether it shows its overlays and the grid, and how many layers its Local View shows alone.
     * `split`: it was just split off, starting as a copy of `id` 1. */
    static std::map<int, Area> areas;
    Context &C = current_context();
    Area &area = areas[id];
    if (split) {
      area = areas[1];
    }
    area.id = id;
    const AreaShading was = area_shading_begin(*C.document, *C.wm, area, frame, hovered);
    const ShadingMode shown = C.document->shading.mode;
    const ViewportOverlays overlays = C.document->overlays;
    const size_t local = C.wm->local_view.size();
    area_shading_end(*C.document, *C.wm, area, was);
    return py::make_tuple(shown == ShadingMode::Rendered  ? "RENDERED" :
                          shown == ShadingMode::Wireframe ? "WIREFRAME" :
                                                            "SOLID",
                          was.active, overlays.show, overlays.grid, local);
  });
  m.def("wireframe_test", []() {
    const WireframeTest t = wireframe_test(*current_context().document);
    py::dict d;
    d["layers"] = t.layers;
    d["pictures"] = t.pictures;
    return d;
  });
  m.def("overlay_colors", [](uint64_t id, py::tuple left, py::tuple right, float split, float pixel, bool handles,
                             const std::string &wireframe) {
    Context &C = current_context();
    const Document &doc = *C.document;
    CanvasSample under;
    under.width = 2;
    under.height = 1;
    const auto byte = [](py::handle v) { return uint8_t(std::clamp(int(v.cast<float>() * 255.0f + 0.5f), 0, 255)); };
    under.rgba = {byte(left[0]), byte(left[1]), byte(left[2]), 255, byte(right[0]), byte(right[1]), byte(right[2]), 255};
    /* x below `split` to the first pixel, from it to the second. */
    under.document_to_pixels = {1e-3f, 0.0f, 0.0f, 0.0f, 1.0f - split * 1e-3f, 0.5f};
    const auto hex = [](uint32_t c) {
      char s[8];
      std::snprintf(s, sizeof(s), "#%02X%02X%02X", c & 0xff, (c >> 8) & 0xff, (c >> 16) & 0xff);
      return std::string(s);
    };
    py::dict out;
    py::list wires, points, paths;
    if (const Layer *layer = layer_find(doc, id)) {
      const OverlayColorsTest t = wireframe.empty() ?
                                      overlay_colors_test(doc, *layer, under, pixel, handles,
                                                          C.wm->tool_settings.select_mode == SelectMode::Edge) :
                                      wireframe_colors_test(doc, *layer, under, pixel, wireframe == "RANDOM");
      for (const auto &w : t.wires) {
        py::dict d;
        d["a"] = py::make_tuple(w.a.x, w.a.y);
        d["b"] = py::make_tuple(w.b.x, w.b.y);
        d["color"] = hex(w.color);
        d["color_b"] = w.color_b ? py::object(py::str(hex(w.color_b))) : py::object(py::none());
        d["alpha"] = int(w.color >> 24);
        d["width"] = w.width;
        wires.append(d);
      }
      for (const auto &q : t.points) {
        py::dict d;
        d["at"] = py::make_tuple(q.at.x, q.at.y);
        d["color"] = hex(q.color);
        d["outline"] = q.outline >> 24 ? py::object(py::str(hex(q.outline))) : py::object(py::none());
        d["round"] = q.round > 0.5f;
        points.append(d);
      }
    }
    const std::vector<MotionPathTarget> targets = motion_path_targets(C);
    motion_path_tool_on(C.wm->tool_settings.tool == Tool::MotionPath);
    int first = 0, last = 0;
    if (motion_paths_shown(C) && motion_path_range(doc, targets, first, last)) {
      for (const MotionPath &p : motion_paths_make(doc, targets, first, last)) {
        py::list pieces;
        for (const PathLinePiece &k : motion_path_line_pieces(doc, p, &under, pixel * 6.0f)) {
          py::dict d;
          d["a"] = py::make_tuple(k.a.x, k.a.y);
          d["b"] = py::make_tuple(k.b.x, k.b.y);
          d["color"] = hex(k.color);
          d["alpha"] = int(k.color >> 24);
          d["dashed"] = k.dashed;
          pieces.append(d);
        }
        py::list marks;
        for (const PathQuietMark &k : motion_path_quiet_marks(doc, p, &under)) {
          py::dict m;
          m["frame"] = k.frame;
          m["kind"] = k.kind == PathQuietMark::Key ? "KEY" : k.kind == PathQuietMark::Breakdown ? "BREAKDOWN" : "DOT";
          m["color"] = hex(k.fill);
          m["alpha"] = int(k.fill >> 24);
          m["outline"] = k.outline >> 24 ? py::object(py::str(hex(k.outline))) : py::object(py::none());
          marks.append(m);
        }
        py::dict d;
        d["label"] = motion_path_label(doc, p.target);
        d["pieces"] = pieces;
        d["marks"] = marks;
        paths.append(d);
      }
    }
    out["wires"] = wires;
    out["points"] = points;
    out["paths"] = paths;
    return out;
  });
  /* Every path traced now, shown or not (labels), and the one shown with Show All Paths off (its label, else None). */
  m.def("motion_paths_traced", []() {
    Context &C = current_context();
    py::list out;
    for (const MotionPathTarget &t : motion_path_targets_all(C)) {
      out.append(motion_path_label(*C.document, t));
    }
    return out;
  });
  m.def("motion_path_active", []() -> py::object {
    Context &C = current_context();
    MotionPathTarget t;
    if (!motion_path_active(C, motion_path_targets_all(C), t)) {
      return py::none();
    }
    return py::str(motion_path_label(*C.document, t));
  });
  /* Paths held as drawn, then slid along their lines as a timing drag slides them in the viewport (motion_paths_slide),
   * each slide from the last as there. */
  static std::vector<MotionPath> g_held_paths;
  static std::shared_ptr<Document> g_held_inputs;
  m.def("motion_paths_hold", []() {
    Context &C = current_context();
    const Document &doc = *C.document;
    const std::vector<MotionPathTarget> targets = motion_path_targets(C);
    g_held_paths.clear();
    int first = 0, last = 0;
    if (motion_paths_shown(C) && motion_path_range(doc, targets, first, last)) {
      motion_path_tool_sync(C);
      g_held_paths = motion_paths_make(doc, targets, first, last);
    }
    g_held_inputs = motion_paths_slide_inputs(doc);
    return g_held_paths.size();
  });
  m.def("motion_paths_held_slid", []() -> py::object {
    const Document &doc = *current_context().document;
    if (!g_held_inputs || !motion_paths_slide(doc, *g_held_inputs, g_held_paths)) {
      return py::none();
    }
    py::list out;
    for (const MotionPath &p : g_held_paths) {
      py::dict d;
      d["label"] = motion_path_label(doc, p.target);
      d["first"] = p.first;
      py::list pts, shape;
      for (size_t i = 0; i < p.points.size(); i++) {
        pts.append(py::make_tuple(p.points[i].x, p.points[i].y));
        py::list line;
        if (i < p.shape.size()) {
          for (const float2 &q : p.shape[i]) {
            line.append(py::make_tuple(q.x, q.y));
          }
        }
        shape.append(line);
      }
      d["points"] = pts;
      d["shape"] = shape;
      out.append(d);
    }
    return out;
  });
  /* What the status bar last showed at its right, left to right, and the app's version. */
  m.def("status_parts_shown", []() { return ui_status_parts_shown(); });
  m.def("app_version", []() { return std::string(app_version()); });
  m.def("motion_paths", [](bool kept) {
    Context &C = current_context();
    const Document &doc = *C.document;
    const std::vector<MotionPathTarget> targets = motion_path_targets(C);
    py::list out;
    int first = 0, last = 0;
    if (!motion_paths_shown(C) || !motion_path_range(doc, targets, first, last)) {
      return out;
    }
    motion_path_tool_sync(C);
    std::optional<MotionPathPlacesScope> scope;
    if (kept) {
      g_hook_kept.sync(doc, C.undo ? C.undo->content_change_count() : 0);
      scope.emplace(g_hook_kept.places);
    }
    for (const MotionPath &p : motion_paths_make(doc, targets, first, last, kept ? &g_hook_kept.frames : nullptr)) {
      py::dict d;
      d["label"] = motion_path_label(doc, p.target);
      d["layer"] = p.target.layer;
      d["pinned"] = p.target.pinned;
      d["head"] = p.target.head;
      d["ik"] = p.target.ik;
      d["color"] = py::make_tuple(p.color.r, p.color.g, p.color.b);
      d["first"] = p.first;
      d["own_motion"] = p.own_motion;
      /* None where On Path can't be set (motion_path_on_path_allowed). */
      d["on_path"] = motion_path_on_path_allowed(doc, p.target) ? py::object(py::bool_(motion_path_on_path(doc, p.target)))
                                                                 : py::object(py::none());
      py::list pts, speed;
      for (size_t i = 0; i < p.points.size(); i++) {
        pts.append(py::make_tuple(p.points[i].x, p.points[i].y));
        speed.append(p.speed[i]);
      }
      d["points"] = pts;
      d["speed"] = speed;
      d["keys"] = p.keys;
      /* Each frame's line from the dot before, as drawn (empty where it is straight or not known). */
      py::list shape;
      for (size_t i = 0; i < p.points.size(); i++) {
        py::list line;
        if (i < p.shape.size()) {
          for (const float2 &q : p.shape[i]) {
            line.append(py::make_tuple(q.x, q.y));
          }
        }
        shape.append(line);
      }
      d["shape"] = shape;
      /* The dots as drawn: frames held still make one, which a press takes as its key's frame where it holds one. */
      py::list runs;
      for (const PathRun &r : motion_path_runs(doc, p)) {
        runs.append(py::make_tuple(p.first + r.start, r.end - r.start, r.frame));
      }
      d["runs"] = runs;
      /* The keys picked, as the tool shows them (and their handles once editing): motion_path_frame_picked. */
      bool setup_picked = false;
      {
        const std::map<int, KeyFrameSummary> picked =
            layers_key_summary(motion_path_key_layers(doc, p.target), motion_path_key_filter(doc, p.target));
        py::list keys_picked;
        std::vector<int> keys = p.keys;
        if (p.first <= 0 && motion_path_setup_key(doc, p.target)) {
          keys.insert(keys.begin(), 0);
        }
        for (const int f : keys) {
          if (motion_path_frame_picked(picked, C.wm->path_dots, p.target, f, true)) {
            keys_picked.append(f);
            setup_picked |= f == 0;
          }
        }
        d["keys_picked"] = keys_picked;
      }
      /* The frames past their key or back before their start, drawn dashed. */
      d["overshoot"] = motion_path_overshoot_frames(doc, p.target);
      /* Each key's path handles as the Motion Path tool shows them once it's selected (as drawn; None for a side
       * not shown). */
      py::list handles;
      if (motion_path_has_handles(doc, p.target)) {
        /* Frame 0's too once picked, as the tool shows it: the setup's out handle (motion_path_setup_key). */
        std::vector<int> keys = p.keys;
        if (setup_picked) {
          keys.insert(keys.begin(), 0);
        }
        for (const int f : keys) {
          float2 key, in, out_end;
          bool show_in = false, show_out = false;
          if (f < p.first || f - p.first >= int(p.points.size()) ||
              !motion_path_handles(doc, p.target, f, key, in, out_end, nullptr))
          {
            continue;
          }
          motion_path_handle_sides(p, f, show_in, show_out);
          const Transform2D drawn = motion_path_drawn(p, f, key);
          const auto end = [&](bool shown, float2 at) -> py::object {
            if (!shown || length(at - key) < 1e-7f) {
              return py::none();
            }
            const float2 there = drawn.apply(at);
            return py::make_tuple(there.x, there.y);
          };
          py::dict h;
          h["frame"] = f;
          h["in"] = end(show_in, in);
          h["out"] = end(show_out, out_end);
          /* A side with no length, drawn short along the way the path runs (None otherwise), as the viewport has it. */
          const auto stub = [&](float2 at, bool out) -> py::object {
            float2 way;
            if (!motion_path_handle_stub_shown(p, f, out, key, at, way)) {
              return py::none();
            }
            return py::make_tuple(way.x, way.y);
          };
          h["in_stub"] = stub(in, false);
          h["out_stub"] = stub(out_end, true);
          handles.append(h);
        }
      }
      d["handles"] = handles;
      const std::vector<int> lit_dots = motion_path_lit_dots(doc, p.target, C.wm->path_dots);
      py::list dot_colors;
      const bool path_edit =
          C.wm->tool_settings.tool == Tool::MotionPath && C.wm->tool_settings.path_brush == PathBrush::Edit;
      for (const Color &c : motion_path_dot_colors(doc, p, lit_dots, path_edit)) {
        dot_colors.append(py::make_tuple(c.r, c.g, c.b, c.a));
      }
      d["dot_colors"] = dot_colors;
      const Color fast = motion_path_speed_color(1.0f), still = motion_path_speed_color(0.0f);
      d["speed_colors"] = py::make_tuple(py::make_tuple(still.r, still.g, still.b), py::make_tuple(fast.r, fast.g, fast.b));
      out.append(d);
    }
    return out;
  }, py::arg("kept") = false);
  m.def("motion_path_surface_ghost", []() {
    /* As the Motion Path tool's Surface Smooth shows it: each segment of the paths' line whose fit differs from it. */
    Context &C = current_context();
    py::list out;
    int first = 0, last = 0;
    const std::vector<MotionPathTarget> targets = motion_path_targets(C);
    if (!motion_path_range(*C.document, targets, first, last)) {
      return out;
    }
    const PathSculptStroke fit = motion_path_surface_fit(
        *C.document, targets, first, last, C.wm->tool_settings.path_brush_settings(PathBrush::SurfaceSmooth));
    const SculptStroke *line = motion_path_sculpt_line(fit);
    for (const SculptStroke::Layer &sl : line ? line->layers : std::vector<SculptStroke::Layer>()) {
      for (const SculptStroke::Curve &c : sl.curves) {
        const int n = int(c.points.size());
        if (c.target_pos.size() != size_t(n)) {
          continue;
        }
        for (int s = 0; s + 1 < n; s++) {
          const float2 pa = c.pos[size_t(c.anchor[size_t(s)])], pb = c.pos[size_t(c.anchor[size_t(s + 1)])];
          const float2 now[4] = {pa, pa + c.handle_out[size_t(s)], pb + c.handle_in[size_t(s + 1)], pb};
          const float2 to[4] = {c.target_pos[size_t(s)], c.target_pos[size_t(s)] + c.target_out[size_t(s)],
                                c.target_pos[size_t(s + 1)] + c.target_in[size_t(s + 1)], c.target_pos[size_t(s + 1)]};
          float apart = 0.0f;
          for (int k = 0; k < 4; k++) {
            apart = std::max(apart, length(now[k] - to[k]));
          }
          if (apart < 1e-6f) {
            continue;
          }
          py::list seg;
          for (const float2 p : to) {
            seg.append(py::make_tuple(p.x, p.y));
          }
          py::list was;
          for (const float2 p : now) {
            was.append(py::make_tuple(p.x, p.y));
          }
          py::dict d;
          d["fit"] = seg;
          d["now"] = was;
          out.append(d);
        }
      }
    }
    return out;
  });
  m.def("motion_path_range", []() -> py::object {
    Context &C = current_context();
    int first = 0, last = 0;
    if (!motion_path_range(*C.document, motion_path_targets(C), first, last)) {
      return py::none();
    }
    return py::make_tuple(first, last);
  });
  /* What the panels name a switch's child to its operators by (switch_child_text). */
  m.def("switch_child_text", [](uint64_t sw, uint64_t child) {
    const Layer *layer = layer_find(*current_context().document, sw);
    return layer ? switch_child_text(*layer, child) : std::string();
  });
  /* Whether something waits for a click on a layer: Inside... or Outside..., In Front Of... or Behind..., Pick Layer. */
  m.def("layer_click_waits", []() {
    const WindowManager &wm = *current_context().wm;
    return wm.mask_pick.active || wm.draw_order_pick.mode != 0 || wm.move_pick.active;
  });
  m.def("motion_path_snapshot", []() {
    py::list out;
    for (const std::vector<float2> &line : current_context().wm->path_snapshot) {
      py::list pts;
      for (const float2 p : line) {
        pts.append(py::make_tuple(p.x, p.y));
      }
      out.append(pts);
    }
    return out;
  });
  m.def(
      "playback_next",
      [](int frames, bool reverse, bool loop) {
        const Document &doc = *current_context().document;
        bool stop = false;
        const int frame = playback_frame_step(document_frame(doc), frames, reverse, loop, document_play_first(doc),
                                              document_play_last(doc), stop);
        return py::make_tuple(frame, stop);
      },
      py::arg("frames"), py::arg("reverse") = false, py::arg("loop") = true);
  m.def("play_range", []() {
    const WindowManager &wm = *current_context().wm;
    return py::make_tuple(wm.playing, wm.play_range_first, wm.play_range_last);
  });
  m.def("onion_colors", []() {
    const Document &doc = *current_context().document;
    const auto rgba = [](const Color &c) { return py::make_tuple(c.r, c.g, c.b, c.a); };
    py::dict d;
    d["before"] = rgba(doc.onion_color_before);
    d["after"] = rgba(doc.onion_color_after);
    return d;
  });
  m.def("set_onion_colors", [](py::object before, py::object after) {
    Context &C = current_context();
    const auto set = [](Color &c, py::object v) {
      if (v.is_none()) {
        return;
      }
      const std::vector<float> f = v.cast<std::vector<float>>();
      if (f.size() < 3) {
        throw std::runtime_error("A colour is (r, g, b) or (r, g, b, a), 0-1");
      }
      c = {f[0], f[1], f[2], f.size() > 3 ? f[3] : 1.0f};
    };
    set(C.document->onion_color_before, before);
    set(C.document->onion_color_after, after);
    if (C.undo) {
      C.undo->mark_changed();
    }
  });
  /* Time Together: the channels the selected keys carry along (the timeline's chain marks), as (layer id, path). */
  m.def("time_together_linked", []() {
    Context &C = current_context();
    Document &doc = *C.document;
    const std::set<const void *> linked = time_together_linked(doc, timeline_layers(C));
    py::list out;
    std::function<void(std::vector<Layer> &)> walk = [&](std::vector<Layer> &layers) {
      for (Layer &l : layers) {
        for (const ChannelRef &ref : layer_channels(l)) {
          const void *id = ref.scalar ? static_cast<const void *>(ref.scalar) : static_cast<const void *>(ref.vector);
          if (linked.count(id)) {
            out.append(py::make_tuple(l.id, ref.path));
          }
        }
        walk(l.children);
      }
    };
    walk(doc.layers);
    return out;
  });
  /* The timing chart's stretches for what the paths trace (as motion_path_stretches gives them). */
  m.def("motion_path_timing", []() {
    Context &C = current_context();
    const Document &doc = *C.document;
    py::list out;
    for (const MotionPathTarget &t : motion_path_timing_targets(C)) {
      py::list stretches;
      for (const MotionPathStretch &s : motion_path_stretches(doc, t)) {
        py::dict d;
        d["start"] = s.start;
        d["end"] = s.end;
        py::list progress;
        for (const float u : s.progress) {
          progress.append(u);
        }
        d["progress"] = progress;
        /* On 2s or 3s: what each frame plays (a held frame its step's). */
        py::list played;
        for (int k = 0; k < int(s.progress.size()); k++) {
          played.append(s.played(k));
        }
        d["played"] = played;
        d["interval"] = s.interval;
        py::list breakdowns;
        for (const int f : s.breakdowns) {
          breakdowns.append(f);
        }
        d["breakdowns"] = breakdowns;
        stretches.append(d);
      }
      py::dict d;
      d["label"] = motion_path_label(doc, t);
      d["stretches"] = stretches;
      out.append(d);
    }
    return out;
  });
  /* The timing chart's rows (their labels): one, the picked stretch's path, else none (it is hidden). */
  m.def("timing_chart_rows", []() {
    Context &C = current_context();
    std::vector<std::string> rows;
    for (const MotionPathTarget &t : timeline_path_strip_targets(C)) {
      rows.push_back(motion_path_label(*C.document, t));
    }
    return rows;
  });
  m.def("timing_chart_ticks_editable", []() {
    return timeline_path_strip_ticks_editable(current_context().wm->tool_settings);
  });
  /* The stretch the timeline's Path Timing panel shows (motion_path_timing_shown), or None; with picks in different
   * stretches, which of them ("of": index, count). */
  /* F sizing the timing graph's brush from `radius` frames (`per_frame` pixels each), the mouse starting at (0, 0):
   * the radius at each of `moves`. */
  m.def("timing_resize", [](float radius, float per_frame, const std::vector<std::pair<float, float>> &moves) {
    const ImVec2 center = timing_resize_center(ImVec2(0.0f, 0.0f), radius, per_frame);
    std::vector<float> radii;
    for (const auto &[x, y] : moves) {
      radii.push_back(timing_resize_radius(center, ImVec2(x, y), per_frame));
    }
    return radii;
  });
  /* The Path Timing graph's height for `room` pixels over its controls, `wide` pixels across, at least `least`. */
  m.def("path_timing_graph_height", [](float room, float wide, float least) {
    return path_timing_graph_height(room, wide, least);
  });
  /* The editor types, as the area menu lists them. */
  m.def("editor_types", []() {
    std::vector<std::string> names;
    for (const EditorType type : EDITOR_TYPES) {
      names.push_back(editor_type_label(type));
    }
    return names;
  });
  m.def("motion_path_timing_panel", []() -> py::object {
    Context &C = current_context();
    const Document &doc = *C.document;
    MotionPathTarget t;
    MotionPathStretch s;
    MotionPathPicks picks;
    if (!motion_path_timing_shown(C, t, s, &picks)) {
      return py::none();
    }
    py::dict d;
    d["of"] = picks.spans > 1 ? py::object(py::make_tuple(picks.shown + 1, int(picks.stretches.size()))) : py::none();
    d["bone"] = t.bone;
    d["head"] = t.head;
    d["ik"] = t.ik;
    d["label"] = motion_path_label(doc, t);
    d["layer"] = t.layer;
    d["channel"] = t.channel;
    d["still"] = motion_path_stretch_still(doc, t, s.start, s.end);
    d["start"] = s.start;
    d["end"] = s.end;
    py::list progress;
    for (const float u : s.progress) {
      progress.append(u);
    }
    d["progress"] = progress;
    return d;
  });
  /* The Motion Path tool's Edit: the dots selected between keys. */
  m.def("motion_path_handle_picks", []() {
    py::list out;
    for (const MotionPathHandlePick &p : current_context().wm->path_handle_picks) {
      py::dict d;
      d["layer"] = p.target.layer;
      d["bone"] = p.target.bone;
      d["point"] = p.target.point;
      d["head"] = p.target.head;
      d["ik"] = p.target.ik;
      d["frame"] = p.frame;
      d["out"] = p.out;
      d["control"] = p.control;
      d["control_handle"] = p.control_handle;
      out.append(d);
    }
    return out;
  });
  m.def("motion_path_handles_pivot", []() -> py::object {
    Context &C = current_context();
    const Document &doc = *C.document;
    const std::vector<MotionPathHandlePick> &picks = C.wm->path_handle_picks;
    const std::vector<MotionPathTarget> targets = motion_path_targets(C);
    int first = 0, last = 0;
    if (picks.empty()) {
      return py::none();
    }
    motion_path_tool_sync(C);
    std::vector<MotionPath> paths;
    if (motion_paths_shown(C) && motion_path_range(doc, targets, first, last)) {
      paths = motion_paths_make(doc, targets, first, last);
    }
    /* Control points picked with keys: the middle of them all, as the viewport's G R S has it. */
    std::vector<std::pair<MotionPathTarget, int>> keys;
    if (motion_path_picks_with_keys(picks)) {
      keys = motion_path_selected_keys(doc, targets);
    }
    const float2 at = motion_path_handles_pivot(doc, paths, picks, keys);
    return py::make_tuple(at.x, at.y);
  });
  /* What the viewport would have under the mouse for L, as drawing the paths sets it (a background run draws none). */
  m.def("motion_path_under_set", [](uint64_t layer, uint64_t bone, uint64_t point, bool head, int frame, int end) {
    WindowManager &wm = *current_context().wm;
    wm.path_under = layer != 0;
    wm.path_under_target = MotionPathTarget();
    wm.path_under_target.layer = layer;
    wm.path_under_target.bone = bone;
    wm.path_under_target.point = point;
    wm.path_under_target.head = head;
    wm.path_under_frame = frame;
    wm.path_under_end = end;
  });
  m.def("motion_path_under", []() -> py::object {
    const WindowManager &wm = *current_context().wm;
    if (!wm.path_under) {
      return py::none();
    }
    py::dict d;
    d["layer"] = wm.path_under_target.layer;
    d["bone"] = wm.path_under_target.bone;
    d["point"] = wm.path_under_target.point;
    d["frame"] = wm.path_under_frame;
    d["end"] = wm.path_under_end;
    return d;
  });
  m.def("timing_picks", []() {
    const WindowManager &wm = *current_context().wm;
    py::dict d;
    py::list picks;
    for (const TimingPick &k : wm.path_timing_picks) {
      picks.append(py::make_tuple(k.point, k.part == 0 ? "POINT" : k.part < 0 ? "IN" : "OUT"));
    }
    d["picks"] = picks;
    d["active"] = wm.path_timing_point;
    d["end"] = wm.path_timing_point_end;
    return d;
  });
  m.def("motion_path_dots", []() {
    py::list out;
    for (const auto &[t, frame] : current_context().wm->path_dots) {
      py::dict d;
      d["layer"] = t.layer;
      d["bone"] = t.bone;
      d["point"] = t.point;
      d["head"] = t.head;
      d["channel"] = t.channel;
      d["frame"] = frame;
      out.append(d);
    }
    return out;
  });
  /* The Motion Path tool's brush and its settings (anim/path_brush.hh). */
  m.def("path_brush_settings", []() {
    const ToolSettings &ts = current_context().wm->tool_settings;
    py::dict d;
    d["brush"] = path_brush_id(ts.path_brush);
    const PathBrush sized = path_brush_has_radius(ts.path_brush) ? ts.path_brush : path_brush_shifted(ts.path_brush);
    d["radius"] = ts.path_brush_settings(sized).radius;
    d["strength"] = ts.path_brush_settings(sized).strength;
    py::dict each;
    for (int i = 0; i < PATH_BRUSH_COUNT; i++) {
      if (!path_brush_has_radius(PathBrush(i))) {
        continue;
      }
      const PathBrushSettings &bs = ts.path_brushes[i];
      each[path_brush_id(PathBrush(i))] = py::make_tuple(bs.radius, bs.strength);
    }
    d["brushes"] = each;
    d["proportional"] = ts.proportional;
    d["edit_layer"] = ts.path_edit_layer;
    d["brush_falloff"] = sculpt_falloff_id(ts.path_brush_settings(sized).falloff);
    d["sensitivity"] = ts.path_brush_settings(sized).sensitivity;
    d["proportional_size"] = ts.path_proportional_size;
    d["falloff"] = proportional_falloff_identifier(ts.proportional_falloff);
    d["chart_size"] = ts.path_chart_size;
    d["graph_size"] = ts.path_graph_size;
    d["blend"] = py::make_tuple(ts.path_blend_smoothing, ts.path_blend_repeat, ts.path_blend_radius);
    /* The Path Timing graph's mode and its brushes' (radius in frames, strength). */
    d["graph_mode"] = ts.path_graph_sculpt ? "SCULPT" : "EDIT";
    d["timing_brush"] = ts.path_timing_brush == TimingBrush::Grab ? "GRAB" : "SMOOTH";
    d["timing_brushes"] = py::dict(py::arg("GRAB") = py::make_tuple(ts.path_timing_radius[0], ts.path_timing_strength[0]),
                                   py::arg("SMOOTH") = py::make_tuple(ts.path_timing_radius[1], ts.path_timing_strength[1]));
    d["lock_x"] = ts.path_timing_lock_x;
    d["timing_dyntopo"] = ts.path_timing_dyntopo;
    d["timing_decimate_ratio"] = ts.timing_decimate_ratio;
    return d;
  });
  /* The Sculpt tool's settings, and its presets (assets/sculpt_presets.hh). */
  m.def("sculpt_settings", []() {
    const ToolSettings &ts = current_context().wm->tool_settings;
    py::dict d;
    d["brush"] = sculpt_brush_id(ts.sculpt_brush);
    d["preset"] = ts.sculpt_preset;
    d["radius"] = ts.sculpt_radius;
    d["strength"] = ts.sculpt_strength;
    d["falloff"] = sculpt_falloff_id(ts.sculpt_falloff);
    d["pressure_radius"] = ts.sculpt_pressure_radius;
    d["pressure_strength"] = ts.sculpt_pressure_strength;
    d["selected_only"] = ts.sculpt_selected_only;
    d["surface_sensitivity"] = ts.sculpt_surface_sensitivity;
    d["dyntopo"] = ts.sculpt_dyntopo;
    d["resolution"] = ts.sculpt_resolution;
    d["decimate"] = ts.sculpt_decimate;
    return d;
  });
  m.def("sculpt_dyntopo_cell", [](uint64_t id, float resolution) {
    float2 x, y;
    sculpt_dyntopo_cell(*current_context().document, id, resolution, &x, &y);
    return py::make_tuple(py::make_tuple(x.x, x.y), py::make_tuple(y.x, y.y));
  });
  m.def("sculpt_dyntopo_blocked", [](uint64_t id) {
    const Context &C = current_context();
    return sculpt_dyntopo_blocked(*C.document, id, layer_find(*C.document, id) && layer_find(*C.document, id)->mirror_x);
  });
  m.def("set_sculpt", [](const py::dict &values) {
    ToolSettings &ts = current_context().wm->tool_settings;
    for (const auto &[key_obj, value] : values) {
      const std::string key = py::str(key_obj);
      if (key == "brush") {
        if (!sculpt_brush_from_id(py::str(value), &ts.sculpt_brush)) {
          throw py::value_error("brush is one of GRAB, PUSH, SMOOTH, THICKNESS, PINCH, TWIST, SURFACE_SMOOTH");
        }
      }
      else if (key == "falloff") {
        if (!sculpt_falloff_from_id(py::str(value), &ts.sculpt_falloff)) {
          throw py::value_error("falloff is one of SMOOTH, SPHERE, CONSTANT");
        }
      }
      else if (key == "radius") {
        ts.sculpt_radius = std::clamp(finite_number(value), 2.0f, 1000.0f);
      }
      else if (key == "strength") {
        ts.sculpt_strength = std::max(finite_number(value), 0.0f);
      }
      else if (key == "pressure_radius") {
        ts.sculpt_pressure_radius = value.cast<bool>();
      }
      else if (key == "pressure_strength") {
        ts.sculpt_pressure_strength = value.cast<bool>();
      }
      else if (key == "selected_only") {
        ts.sculpt_selected_only = value.cast<bool>();
      }
      else if (key == "surface_sensitivity") {
        ts.sculpt_surface_sensitivity = std::max(finite_number(value), 0.0f);
      }
      else if (key == "dyntopo") {
        ts.sculpt_dyntopo = value.cast<bool>();
      }
      else if (key == "resolution") {
        ts.sculpt_resolution = std::clamp(finite_number(value), SCULPT_RESOLUTION_MIN, SCULPT_RESOLUTION_MAX);
      }
      else if (key == "decimate") {
        ts.sculpt_decimate = value.cast<bool>();
      }
      else {
        throw py::value_error("no sculpt setting '" + key + "'");
      }
    }
  });
  m.def("sculpt_presets", []() {
    py::list list;
    for (const SculptPreset &p : sculpt_presets()) {
      py::dict d;
      d["name"] = p.name;
      d["brush"] = sculpt_brush_id(p.brush);
      d["radius"] = p.radius;
      d["strength"] = p.strength;
      d["falloff"] = sculpt_falloff_id(p.falloff);
      d["category"] = p.category;
      d["builtin"] = p.builtin;
      list.append(d);
    }
    return list;
  });
  /* How much of a move each point of a layer would get with the proportional settings now (by
   * its stored place). */
  m.def("layer_proportional_weights", [](uint64_t id) {
    const Layer *layer = layer_find(*current_context().document, id);
    if (!layer) {
      throw py::value_error("no layer");
    }
    const ToolSettings &ts = current_context().wm->tool_settings;
    std::vector<float2> positions;
    for (const MeshPoint &p : layer->drawing.points) {
      positions.push_back(p.pos);
    }
    const std::vector<float> dist = drawing_proportional_distances(layer->drawing, positions, ts.proportional_connected);
    std::vector<float> weights;
    for (int i = 0; i < int(dist.size()); i++) {
      weights.push_back(ts.proportional || dist[i] <= 0.0f
                            ? proportional_weight(ts.proportional_falloff, dist[i], ts.proportional_size, i)
                            : 0.0f);
    }
    return weights;
  });

  /* Test hook: the undo stack's counts of every change; of steps, undos and redos alone; and of all but how
   * the viewports show the document. */
  m.def("undo_changes", []() {
    const Context &C = current_context();
    return C.undo ? py::make_tuple(C.undo->change_count(), C.undo->step_changes(), C.undo->data_changes())
                  : py::make_tuple(uint64_t(0), uint64_t(0), uint64_t(0));
  });
  m.def("undo_history", []() {
    UndoStack &undo = *current_context().undo;
    std::vector<std::string> names;
    for (size_t i = 0; i < undo.size(); i++) {
      names.push_back(undo.step_name(i));
    }
    return py::make_tuple(names, undo.active());
  });
  /* The frame each step goes to when undone or redone (UndoStack::step_frame), as undo_history lists them. */
  m.def("undo_frames", []() {
    UndoStack &undo = *current_context().undo;
    std::vector<std::pair<std::optional<int>, std::string>> frames;
    for (size_t i = 0; i < undo.size(); i++) {
      const int frame = undo.step_frame(i);
      if (frame == FRAME_NONE) {
        frames.push_back({std::nullopt, ""});
        continue;
      }
      const EditMode mode = frame == 0                     ? EditMode::Edit :
                            undo.step_edit_frame_zero(i) ? EditMode::EditFrameZero :
                                                           EditMode::Pose;
      frames.push_back({frame_number(frame), edit_mode_identifier(mode)});
    }
    return frames;
  });
  m.def("undo_frame_next", [](int frame) { undo_frame_next(frame); });
  /* Each step's own number (UndoStack::step_serial), as undo_history lists them. */
  m.def("undo_serials", []() {
    UndoStack &undo = *current_context().undo;
    std::vector<uint64_t> serials;
    for (size_t i = 0; i < undo.size(); i++) {
      serials.push_back(undo.step_serial(i));
    }
    return serials;
  });

  /* Text blocks, wrapped by oanim.data.texts. Looked up by name on every call, so Python never
   * holds a pointer into the document. */
  const auto text_or_raise = [](const std::string &name) -> Text & {
    Text *text = document_text_find(*current_context().document, name);
    if (!text) {
      throw py::key_error("No text named '" + name + "'");
    }
    return *text;
  };
  m.def("text_names", []() {
    std::vector<std::string> names;
    for (const Text &text : current_context().document->texts) {
      names.push_back(text.name);
    }
    return names;
  });
  m.def("text_new", [](const std::string &name) {
    Context &C = current_context();
    const std::string added = document_text_add(*C.document, name).name;
    C.undo->mark_changed();
    if (C.text_name.empty()) {
      C.text_name = added;
    }
    return added;
  });
  m.def("text_remove", [](const std::string &name) {
    Context &C = current_context();
    std::erase_if(C.document->texts, [&](const Text &text) { return text.name == name; });
    C.undo->mark_changed();
    if (C.text_name == name) {
      C.text_name = C.document->texts.empty() ? "" : C.document->texts.front().name;
    }
  });
  m.def("text_body", [text_or_raise](const std::string &name) { return text_or_raise(name).body; });
  m.def("text_set_body",
        [text_or_raise](const std::string &name, const std::string &body) {
          text_or_raise(name).body = body;
          current_context().undo->mark_changed();
        });
  m.def("text_filepath", [text_or_raise](const std::string &name) { return text_or_raise(name).filepath; });
  m.def("text_active", []() { return current_context().text_name; });
  m.def("text_set_active", [text_or_raise](const std::string &name) {
    if (!name.empty()) {
      text_or_raise(name);
    }
    current_context().text_name = name;
  });

  /* Layers, wrapped by oanim.data.layers. Looked up by id on every call, like texts. */
  const auto layer_or_raise = [](uint64_t id) -> Layer & {
    Document &doc = *current_context().document;
    Layer *layer = layer_find(doc, id);
    if (!layer) {
      throw py::key_error("No layer with id " + std::to_string(id));
    }
    if (layer->is_reference()) {
      /* As the app does every frame: edits to it become its overrides, and it shows its original
       * as it now is. */
      references_capture(doc);
    }
    return *layer;
  };
  m.def("layer_ids", []() {
    std::vector<uint64_t> ids;
    for (const Layer &layer : current_context().document->layers) {
      ids.push_back(layer.id);
    }
    return ids;
  });
  m.def("layer_posed", [layer_or_raise](uint64_t id) {
    animation_record(*current_context().document);
    return layer_posed(layer_or_raise(id));
  });
  m.def("layer_children", [layer_or_raise](uint64_t id) {
    std::vector<uint64_t> ids;
    for (const Layer &child : layer_or_raise(id).children) {
      ids.push_back(child.id);
    }
    return ids;
  });
  m.def("layer_pointer", [layer_or_raise](uint64_t id) { return rna::PointerRNA{&layer_or_raise(id), &Layer::rna()}; });
  m.def("layer_active", []() { return current_context().document->active_layer; });
  m.def("layer_set_active", [layer_or_raise](uint64_t id) {
    layer_or_raise(id);
    Context &C = current_context();
    Document &doc = *C.document;
    doc.active_layer = id;
    /* Made active is picked again (as a click on it in the Layers editor). */
    doc.active_unpicked = 0;
    /* Edit or Pose is the new one's own at once, as after setting the frame. */
    if (!(C.wm && C.wm->playing) && document_edit_mode_settle(doc)) {
      animation_sync(doc);
    }
  });
  m.def("layer_parent", [](uint64_t id) {
    const Layer *parent = layer_parent(*current_context().document, id);
    return parent ? parent->id : uint64_t(0);
  });
  m.def("layer_reference_source", [layer_or_raise](uint64_t id) { return layer_or_raise(id).reference_source; });
  /* A gradient layer's settings: {on, type, ends, mix, squash, stops: [{point, color, midpoint, falloff}],
   * active_stop, active_span}. */
  m.def("layer_gradient", [layer_or_raise](uint64_t id) {
    const GradientSettings &g = layer_or_raise(id).gradient;
    py::dict d;
    d["on"] = g.on;
    d["type"] = gradient_type_identifier(g.type);
    d["ends"] = gradient_ends_identifier(g.ends);
    d["mix"] = gradient_mix_identifier(g.mix);
    d["squash"] = g.squash;
    py::list stops;
    for (const GradientStop &s : g.stops) {
      py::dict sd;
      sd["point"] = s.point;
      sd["color"] = py::make_tuple(s.color.r, s.color.g, s.color.b, s.color.a);
      sd["midpoint"] = s.midpoint;
      sd["falloff"] = gradient_falloff_identifier(s.falloff);
      stops.append(sd);
    }
    d["stops"] = stops;
    d["active_stop"] = g.active_stop;
    d["active_span"] = g.active_span;
    return d;
  });
  /* A gradient's colour at document point (x, y), straight RGBA, as renders work it out; and how far along its path
   * that is (its length is {"length"}), with each stop's place along it and each tick's in document space. */
  m.def("gradient_sample", [layer_or_raise](uint64_t id, float x, float y) {
    const Layer &layer = layer_or_raise(id);
    const GradientShown shown = gradient_shown(*current_context().document, layer, true);
    const float2 p = shown.to_document.inverted().apply({x, y});
    const Color c = gradient_color_at(shown.field, p);
    py::dict d;
    d["color"] = py::make_tuple(c.r, c.g, c.b, c.a);
    d["along"] = gradient_along(shown.field, p);
    d["length"] = shown.field.total;
    return d;
  });
  /* A tick (span >= 0) or the Squash handle (span -1) dragged to document point (x, y) and let go, as in the
   * viewport (one undo step when it changed). */
  m.def("gradient_handle_drag", [layer_or_raise](uint64_t id, int span, float x, float y) {
    Layer &layer = layer_or_raise(id);
    GradientSettings &g = layer.gradient;
    if (!layer.is_gradient() || span < -1 || span + 1 >= int(g.stops.size())) {
      throw py::value_error("No such tick on that layer");
    }
    Context &C = current_context();
    const float value = gradient_handle_value(*C.document, layer, span, {x, y});
    float &field = span >= 0 ? g.stops[size_t(span)].midpoint : g.squash;
    if (field != value) {
      field = value;
      C.undo->push(span >= 0 ? "Gradient Midpoint" : "Gradient Squash", *C.document);
    }
    return value;
  });
  m.def("gradient_places", [layer_or_raise](uint64_t id) {
    const Layer &layer = layer_or_raise(id);
    const GradientShown shown = gradient_shown(*current_context().document, layer, false);
    py::list stops, ticks;
    const GradientField &f = shown.field;
    for (size_t i = 0; f.valid && i < f.stop_arc.size(); i++) {
      const float2 p = shown.to_document.apply(gradient_place_along(f, f.stop_arc[i]));
      stops.append(py::make_tuple(f.stop_arc[i], p.x, p.y));
      if (i + 1 < f.stop_arc.size()) {
        const float m = std::clamp(layer.gradient.stops[i].midpoint, 0.02f, 0.98f);
        const float a = f.stop_arc[i] + (f.stop_arc[i + 1] - f.stop_arc[i]) * m;
        const float2 t = shown.to_document.apply(gradient_place_along(f, a));
        ticks.append(py::make_tuple(a, t.x, t.y));
      }
    }
    py::dict d;
    d["stops"] = stops;
    d["ticks"] = ticks;
    d["length"] = f.total;
    return d;
  });
  /* The picture a render lays over the camera frame, `width` by `height`, rows from the top: premultiplied RGBA
   * bytes. */
  m.def("gradient_image", [layer_or_raise](uint64_t id, int width, int height) {
    const Layer &layer = layer_or_raise(id);
    const GradientShown shown = gradient_shown(*current_context().document, layer, true);
    std::vector<uint8_t> rgba;
    gradient_image(shown.field, shown.frame, std::clamp(width, 1, 4096), std::clamp(height, 1, 4096), rgba);
    return py::bytes(reinterpret_cast<const char *>(rgba.data()), rgba.size());
  });
  /* A reference's settings: {edit_points, follow_animation, match_original}. */
  m.def("layer_reference", [layer_or_raise](uint64_t id) {
    const ReferenceSettings &rs = layer_or_raise(id).reference;
    py::dict d;
    d["edit_points"] = rs.edit_points;
    d["follow_animation"] = rs.follow_animation;
    d["match_original"] = rs.match_original;
    return d;
  });
  /* A reference's own changes: points {id: (dx, dy, keyed)}, looks {id: {setting: value}}, swaps
   * [(from, to, fill, line)], weights [point ids]. */
  m.def("layer_reference_overrides", [layer_or_raise](uint64_t id) {
    const ReferenceSettings &rs = layer_or_raise(id).reference;
    const auto rgba = [](Color c) { return py::make_tuple(c.r, c.g, c.b, c.a); };
    py::dict points, looks;
    for (const auto &[pid, o] : rs.points) {
      points[py::int_(pid)] = py::make_tuple(o.offset.x, o.offset.y, o.offset_keys.animated());
    }
    for (const auto &[sid, look] : rs.looks) {
      py::dict l;
      if (look.fill_set) {
        l["fill"] = rgba(look.fill);
      }
      if (look.line_set) {
        l["line"] = rgba(look.line);
      }
      if (look.width_set) {
        l["line_width"] = look.line_width;
      }
      if (look.align_set) {
        l["line_align"] = line_align_name(look.line_align);
      }
      if (look.brush_set) {
        l["brush"] = look.brush.name;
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
      looks[py::int_(sid)] = l;
    }
    py::dict handles;
    for (const auto &[key, o] : rs.handles) {
      handles[py::make_tuple(key.point, key.toward, key.in ? "IN" : "OUT")] =
          py::make_tuple(o.offset.x, o.offset.y, o.offset_keys.animated());
    }
    py::list swaps, weights;
    for (const ReferenceSwap &s : rs.swaps) {
      swaps.append(py::make_tuple(rgba(s.from), rgba(s.to), s.fill, s.line));
    }
    for (const auto &[pid, w] : rs.weights) {
      weights.append(pid);
    }
    py::dict d;
    d["points"] = points;
    d["looks"] = looks;
    d["swaps"] = swaps;
    d["weights"] = weights;
    d["handles"] = handles;
    d["channels"] = std::vector<std::string>(rs.own_channels.begin(), rs.own_channels.end());
    return d;
  });
  m.def("layer_point_ids", [layer_or_raise](uint64_t id) {
    std::vector<uint64_t> ids;
    for (const MeshPoint &p : layer_drawing(*current_context().document, layer_or_raise(id)).points) {
      ids.push_back(p.id);
    }
    return ids;
  });
  m.def("layer_active_point", [layer_or_raise](uint64_t id) {
    return drawing_active_point(layer_or_raise(id).drawing);
  });
  m.def("layer_set_active_point", [layer_or_raise](uint64_t id, int index) {
    VectorDrawing &drawing = layer_or_raise(id).drawing;
    if (index >= int(drawing.points.size())) {
      throw py::index_error("point index out of range");
    }
    drawing_ensure_ids(drawing);
    drawing.active_point = index < 0 ? 0 : drawing.points[size_t(index)].id;
  });
  m.def("layer_shape_ids", [layer_or_raise](uint64_t id) {
    std::vector<uint64_t> ids;
    for (const Shape &s : layer_drawing(*current_context().document, layer_or_raise(id)).shapes) {
      ids.push_back(s.id);
    }
    return ids;
  });
  /* A shape's look: {fill, line (r, g, b, a), line_width, has_fill, has_outline, hidden}. */
  /* The active shape (what clicking a shape makes it): the one Link Materials passes on. */
  m.def("layer_active_shape", [layer_or_raise](uint64_t id) {
    const Layer &layer = layer_or_raise(id);
    const Document &doc = *current_context().document;
    return doc.active_shape_layer == layer.id ? drawing_shape_index(layer.drawing, doc.active_shape) : -1;
  });
  m.def("layer_set_active_shape", [layer_or_raise](uint64_t id, int index) {
    Layer &layer = layer_or_raise(id);
    if (index < 0 || index >= int(layer.drawing.shapes.size())) {
      throw py::index_error("no shape " + std::to_string(index));
    }
    Document &doc = *current_context().document;
    doc.active_shape_layer = layer.id;
    doc.active_shape = layer.drawing.shapes[size_t(index)].id;
  });
  m.def("layer_curve_points", [layer_or_raise](uint64_t id, int curve) {
    const VectorDrawing &drawing = layer_or_raise(id).drawing;
    std::vector<int> points;
    for (const CurvePoint &cp : drawing.curves.at(size_t(curve)).points) {
      points.push_back(cp.point);
    }
    return points;
  });
  /* Test hooks: whether curve `curve` is closed; how many handles past an open end the layer's stored drawing holds
   * (an offset, setup, change, key or pick: drawing_open_end_handles_clear would clear them). */
  m.def("layer_curve_closed", [layer_or_raise](uint64_t id, int curve) {
    return layer_or_raise(id).drawing.curves.at(size_t(curve)).closed;
  });
  m.def("layer_open_end_handles", [layer_or_raise](uint64_t id) {
    VectorDrawing copy = layer_or_raise(id).drawing;
    return drawing_open_end_handles_clear(copy);
  });
  /* Test hook: curve `curve`'s points' curvature (0 sharp), in order along it. */
  m.def("layer_curve_curvatures", [layer_or_raise](uint64_t id, int curve) {
    std::vector<float> out;
    for (const CurvePoint &cp : layer_or_raise(id).drawing.curves.at(size_t(curve)).points) {
      out.push_back(cp.curvature);
    }
    return out;
  });
  m.def("layer_shape_contains", [layer_or_raise](uint64_t id, int shape, float x, float y) {
    const VectorDrawing &drawing = layer_or_raise(id).drawing;
    return shape >= 0 && shape < int(drawing.shapes.size()) && shape_fill_contains(drawing, drawing.shapes[shape], {x, y});
  });
  m.def("layer_shape_style", [layer_or_raise](uint64_t id, int index) {
    const VectorDrawing &drawing = layer_drawing(*current_context().document, layer_or_raise(id));
    if (index < 0 || index >= int(drawing.shapes.size())) {
      throw py::index_error("no shape " + std::to_string(index));
    }
    const Shape &s = drawing.shapes[index];
    py::dict d;
    d["fill"] = py::make_tuple(s.style.fill.r, s.style.fill.g, s.style.fill.b, s.style.fill.a);
    d["line"] = py::make_tuple(s.style.line.r, s.style.line.g, s.style.line.b, s.style.line.a);
    d["line_width"] = s.style.line_width;
    d["line_align"] = line_align_name(s.line_align);
    d["has_fill"] = s.has_fill;
    d["has_outline"] = s.has_outline;
    d["hidden"] = s.hidden;
    d["fill_rule"] = s.fill_rule == FillRule::EvenOdd ? "EVEN_ODD" : s.fill_rule == FillRule::NonZero ? "NONZERO" : "LOOPS";
    /* The shape tree: the shape it is under (its index, -1 for none), its Operation, Smoothing and eye. */
    static const char *const OPS[] = {"UNION", "SUBTRACT", "INTERSECT", "EXCLUDE"};
    d["parent"] = s.parent != 0 ? drawing_shape_index(drawing, s.parent) : -1;
    d["op"] = OPS[int(s.op)];
    d["smoothing"] = s.smoothing;
    d["shown"] = s.shown;
    d["use_parent_line"] = s.use_parent_line;
    d["brush"] = s.style.brush.name;
    d["raster_mode"] = s.style.brush.raster_mode;
    d["sub"] = py::make_tuple(s.style.sub.r, s.style.sub.g, s.style.sub.b, s.style.sub.a);
    d["seed"] = s.seed;
    const Material *material = material_find(*current_context().document, s.material);
    d["material"] = material ? material->name : std::string();
    return d;
  });
  /* The document's materials: [{"name", "users", "fill", "line", "line_width", "brush"}]. */
  /* The notes (data/annotations.hh), one set: [{"points": [(x, y)], "start", "end", "color", "thickness"}]. */
  m.def("annotations", []() {
    const Document &doc = *current_context().document;
    py::list list;
    for (const AnnotationStroke &s : doc.annotations) {
      py::dict d;
      py::list points;
      for (const float2 &p : s.points) {
        points.append(py::make_tuple(p.x, p.y));
      }
      d["points"] = points;
      d["start"] = annotation_end_identifier(s.start);
      d["end"] = annotation_end_identifier(s.end);
      d["color"] = py::make_tuple(s.color.r, s.color.g, s.color.b, s.color.a);
      d["thickness"] = s.thickness;
      list.append(d);
    }
    return list;
  });
  /* The drawing guides: [{"type", "points": [(x, y)], "lines", "hidden", "locked"}], and the picked one's
   * index (-1: none). */
  m.def("guides", []() {
    const Document &doc = *current_context().document;
    py::list list;
    for (const DrawingGuide &g : doc.guides) {
      py::dict d;
      d["type"] = guide_type_identifier(g.type);
      py::list points;
      for (const float2 &p : g.points) {
        points.append(py::make_tuple(p.x, p.y));
      }
      d["points"] = points;
      d["lines"] = g.lines;
      d["hidden"] = g.hidden;
      d["locked"] = g.locked;
      list.append(d);
    }
    return py::make_tuple(list, doc.active_guide);
  });
  m.def("guide_settings", []() {
    const GuideSettings &s = current_context().document->guide_settings;
    py::dict d;
    d["show"] = s.show;
    d["hue"] = s.hue;
    d["opacity"] = s.opacity;
    return d;
  });
  m.def("move_options", []() {
    const MoveOptions o = viewport_move_options(*current_context().document);
    py::dict d;
    d["keep_poses"] = o.keep_poses;
    d["only_bones"] = o.only_bones;
    d["without_children"] = o.without_children;
    return d;
  });
  m.def("materials", []() {
    const Document &doc = *current_context().document;
    py::list list;
    for (const Material &mat : doc.materials) {
      py::dict d;
      d["name"] = mat.name;
      d["users"] = material_users(doc, mat.id);
      d["fill"] = py::make_tuple(mat.style.fill.r, mat.style.fill.g, mat.style.fill.b, mat.style.fill.a);
      d["line"] = py::make_tuple(mat.style.line.r, mat.style.line.g, mat.style.line.b, mat.style.line.a);
      d["line_width"] = mat.style.line_width;
      d["brush"] = mat.style.brush.name;
      list.append(d);
    }
    return list;
  });
  /* A text layer's runs: [{text, font, weight, italic, size, has_fill, has_outline, fill, line, line_width,
   * brush, material}]. */
  m.def("layer_text_runs", [layer_or_raise](uint64_t id) {
    const Layer &layer = layer_or_raise(id);
    const Document &doc = *current_context().document;
    py::list list;
    for (const TextRun &run : layer.text.runs) {
      py::dict d;
      d["text"] = run.text;
      d["font"] = run.font;
      d["weight"] = run.weight;
      d["italic"] = run.italic;
      d["size"] = run.size;
      d["has_fill"] = run.has_fill;
      d["has_outline"] = run.has_outline;
      d["fill"] = py::make_tuple(run.style.fill.r, run.style.fill.g, run.style.fill.b, run.style.fill.a);
      d["line"] = py::make_tuple(run.style.line.r, run.style.line.g, run.style.line.b, run.style.line.a);
      d["line_width"] = run.style.line_width;
      d["brush"] = run.style.brush.name;
      const Material *material = material_find(doc, run.material);
      d["material"] = material ? material->name : std::string();
      list.append(d);
    }
    return list;
  });
  /* Replaces a text layer's runs with dicts as layer_text_runs gives (keys left out keep their defaults;
   * material by name, "" for its own look). */
  m.def("layer_set_text_runs", [layer_or_raise](uint64_t id, py::list runs) {
    Layer &layer = layer_or_raise(id);
    if (!layer.is_text()) {
      throw py::value_error("'" + layer.name + "' is not a text layer");
    }
    Document &doc = *current_context().document;
    const auto color = [](py::handle v) {
      const auto t = v.cast<std::vector<float>>();
      return Color{t.at(0), t.at(1), t.at(2), t.size() > 3 ? t[3] : 1.0f};
    };
    std::vector<TextRun> out;
    for (py::handle item : runs) {
      const py::dict d = py::reinterpret_borrow<py::dict>(item);
      TextRun run;
      for (const auto &[k, v] : d) {
        const std::string key = py::str(k);
        if (key == "text") {
          run.text = v.cast<std::string>();
        }
        else if (key == "font") {
          run.font = v.cast<std::string>();
        }
        else if (key == "weight") {
          run.weight = std::clamp(v.cast<int>(), 1, 999);
        }
        else if (key == "italic") {
          run.italic = v.cast<bool>();
        }
        else if (key == "size") {
          run.size = std::max(v.cast<float>(), 1e-4f);
        }
        else if (key == "has_fill") {
          run.has_fill = v.cast<bool>();
        }
        else if (key == "has_outline") {
          run.has_outline = v.cast<bool>();
        }
        else if (key == "fill") {
          run.style.fill = color(v);
        }
        else if (key == "line") {
          run.style.line = color(v);
        }
        else if (key == "line_width") {
          run.style.line_width = std::max(v.cast<float>(), 0.0f);
        }
        else if (key == "brush") {
          run.style.brush.name = v.cast<std::string>();
        }
        else if (key == "material") {
          const std::string name = v.cast<std::string>();
          run.material = 0;
          for (const Material &mat : doc.materials) {
            if (mat.name == name) {
              run.material = mat.id;
            }
          }
          if (!name.empty() && run.material == 0) {
            throw py::value_error("no material '" + name + "'");
          }
        }
        else {
          throw py::key_error("unknown text run setting '" + key + "'");
        }
      }
      out.push_back(std::move(run));
    }
    layer.text.runs = std::move(out);
    text_tidy(layer.text);
    document_sync_text(doc);
    current_context().undo->mark_changed();
  });
  /* The layers drawn at (x, y) (document space), top first, as Select Layer finds them: a fill's hole
   * shows what is under it. */
  /* What the viewports draw, bottom first: each step's layer, and for a piece of one (a mask's Follow Draw Order) what it
   * lies on, (layer, [onto, ...], whether it is what is left in the layer's own place). */
  m.def("draw_order_steps", []() {
    const Document &doc = *current_context().document;
    py::list out;
    for (const DrawStep &step : draw_order_drawings(doc, [](const Layer &l) { return l.shown(); })) {
      py::list pieces;
      for (const MaskPiece &p : step.pieces) {
        pieces.append(py::make_tuple(p.layer, p.onto, p.rest));
      }
      out.append(py::make_tuple(step.layer->id, pieces));
    }
    return out;
  });
  m.def("layers_at", [](float x, float y) {
    return layers_at(*current_context().document, {x, y}, LayerPickOptions());
  });
  /* The installed font families; whether one is; a PostScript name's (family, weight, italic) or None. */
  m.def("text_fonts", []() { return text_font_families(); });
  m.def("text_font_installed", [](const std::string &family) { return text_font_installed(family); });
  m.def("text_font_from_postscript", [](const std::string &name) -> py::object {
    std::string family;
    int weight = 400;
    bool italic = false;
    if (!text_font_from_postscript(name, &family, &weight, &italic)) {
      return py::none();
    }
    return py::make_tuple(family, weight, italic);
  });
  /* A text layer's bounds (layer space): ((min x, min y), (max x, max y)). */
  m.def("layer_text_bounds", [layer_or_raise](uint64_t id) {
    const TextBox box = text_bounds(layer_or_raise(id).text);
    return py::make_tuple(py::make_tuple(box.min.x, box.min.y), py::make_tuple(box.max.x, box.max.y));
  });
  /* Changes a shape's look, as the Shape panel does (on a reference, it becomes its override). */
  m.def("layer_set_shape_style", [layer_or_raise](uint64_t id, int index, py::dict values) {
    Layer &layer = layer_or_raise(id);
    if (index < 0 || index >= int(layer.drawing.shapes.size())) {
      throw py::index_error("no shape " + std::to_string(index));
    }
    Shape &s = layer.drawing.shapes[index];
    const PutBackOnThrow<Shape> whole(s);
    const auto color = [](py::handle v) {
      const auto t = v.cast<std::vector<float>>();
      return Color{t.at(0), t.at(1), t.at(2), t.size() > 3 ? t[3] : 1.0f};
    };
    for (const auto &[k, v] : values) {
      const std::string key = py::str(k);
      if (key == "fill") {
        s.style.fill = color(v);
      }
      else if (key == "line") {
        s.style.line = color(v);
      }
      else if (key == "line_width") {
        s.style.line_width = std::max(0.0f, v.cast<float>());
      }
      else if (key == "line_align") {
        const std::string align = v.cast<std::string>();
        if (align != "INSIDE" && align != "MIDDLE" && align != "OUTSIDE") {
          throw py::value_error("line_align is INSIDE, MIDDLE or OUTSIDE, not '" + align + "'");
        }
        s.line_align = line_align_from_name(align);
      }
      else if (key == "line_fit") {
        /* Taken out with Solid Tip (Auto Scale is how every line fits now): older scripts still run. */
      }
      else if (key == "has_fill") {
        s.has_fill = v.cast<bool>();
      }
      else if (key == "has_outline") {
        s.has_outline = v.cast<bool>();
      }
      else if (key == "use_parent_line") {
        s.use_parent_line = v.cast<bool>();
      }
      else if (key == "fill_rule") {
        const std::string rule = v.cast<std::string>();
        if (rule == "LOOPS") {
          s.fill_rule = FillRule::Loops;
        }
        else if (rule == "EVEN_ODD") {
          s.fill_rule = FillRule::EvenOdd;
        }
        else if (rule == "NONZERO") {
          s.fill_rule = FillRule::NonZero;
        }
        else {
          throw py::value_error("fill_rule is LOOPS, EVEN_ODD or NONZERO, not '" + rule + "'");
        }
      }
      else {
        throw py::key_error("unknown shape setting '" + key + "'");
      }
    }
    /* A linked shape's look is its material's: every shape sharing it changes too. */
    document_sync_materials(*current_context().document);
    current_context().undo->mark_changed();
  });
  m.def(
      "layer_add_curve",
      [layer_or_raise](uint64_t id, const std::vector<std::pair<float, float>> &points, bool closed, bool fill) {
        Context &C = current_context();
        Layer &layer = layer_or_raise(id);
        if (!layer.has_drawing() || layer.is_reference()) {
          throw py::value_error("Curves can only be added to vector layers that are not references");
        }
        if (points.size() < 2) {
          throw py::value_error("A curve needs at least two points");
        }
        VectorDrawing &drawing = layer.drawing;
        C.undo->mark_changed();
        Curve curve;
        for (const auto &[x, y] : points) {
          curve.points.push_back({drawing_add_point(drawing, {x, y})});
        }
        curve.closed = closed && points.size() >= 3;
        drawing.curves.push_back(curve);
        Shape shape;
        shape.style = C.wm->tool_settings.style;
        shape.has_fill = fill && curve.closed;
        shape.name = "Shape " + std::to_string(drawing.shapes.size() + 1);
        for (int s = 0; s < drawing.curves.back().segment_count(); s++) {
          shape.edges.push_back({int(drawing.curves.size()) - 1, s});
        }
        drawing.shapes.push_back(std::move(shape));
        /* Its points and shape numbered now, so a script can name them straight away. */
        drawing_ensure_ids(drawing);
        return int(drawing.curves.size()) - 1;
      },
      py::arg("id"), py::arg("points"), py::arg("closed") = false, py::arg("fill") = false);
  /* Moves one point, as dragging it does (an edit: keyed at the current frame when recorded). */
  m.def("layer_set_point", [layer_or_raise](uint64_t id, int index, std::pair<float, float> pos) {
    Layer &layer = layer_or_raise(id);
    if (layer.is_reference() && !layer.reference.edit_points) {
      throw py::value_error("This copy's points are locked (reference_set edit_points=1 unlocks them)");
    }
    if (index < 0 || index >= int(layer.drawing.points.size())) {
      throw py::index_error("no point " + std::to_string(index));
    }
    layer.drawing.points[index].pos = {pos.first, pos.second};
    /* What is drawn of it changed: caches kept by its revision (the renderer's) see it now, not only after the Python
     * run (when every layer is touched). */
    layer_touch(layer);
    current_context().undo->mark_changed();
  });
  /* The Split tool's click: a new point on segment `segment` of curve `curve`, `t` along it. */
  m.def("layer_split_segment", [layer_or_raise](uint64_t id, int curve, int segment, float t) {
    Layer &layer = layer_or_raise(id);
    if (layer.is_reference()) {
      throw py::value_error("A reference's drawing is its original's");
    }
    if (curve < 0 || curve >= int(layer.drawing.curves.size()) || segment < 0 ||
        segment >= int(layer.drawing.curves[curve].points.size()))
    {
      throw py::index_error("no segment " + std::to_string(segment) + " on curve " + std::to_string(curve));
    }
    const VectorDrawing was = layer.drawing;
    const float at = std::clamp(t, 0.0f, 1.0f);
    const int point = drawing_split_segment(layer.drawing, {curve, segment}, at);
    const Document &doc = *current_context().document;
    drawing_splits_follow(layer.drawing, was, {curve, segment}, {at}, doc.frame_current, edits_go_into_setup(doc));
    drawing_ensure_ids(layer.drawing);
    current_context().undo->mark_changed();
    return point;
  });
  /* G on the selected points by (dx, dy) in the layer's space, with mirror editing as in the
   * viewport (stored positions: where the points are before bones move them). */
  m.def("layer_extrude_align", [layer_or_raise](uint64_t id, int point) {
    drawing_extrude_align(layer_or_raise(id).drawing, point);
  });
  m.def("layer_move_points", [layer_or_raise](uint64_t id, float dx, float dy) {
    Layer &layer = layer_or_raise(id);
    if (layer.is_reference() && !layer.reference.edit_points) {
      throw py::value_error("This copy's points are locked (reference_set edit_points=1 unlocks them)");
    }
    VectorDrawing &drawing = layer.drawing;
    std::vector<int> moving;
    for (int i = 0; i < int(drawing.points.size()); i++) {
      if (drawing.points[i].selected) {
        moving.push_back(i);
      }
    }
    if (moving.empty()) {
      return false;
    }
    Document &doc = *current_context().document;
    const bool self_x = layer_mirror_x_self(doc, layer.id);
    const PartnerMirror partners = layer_mirror_partners_begin(doc, {layer.id});
    const std::vector<MirrorPair> pairs = drawing_mirror_pairs(drawing, moving, self_x);
    for (const int i : moving) {
      drawing.points[i].pos += float2(dx, dy);
    }
    drawing_apply_mirror(drawing, pairs);
    layer_mirror_partners_end(doc, partners);
    current_context().undo->mark_changed();
    return true;
  });
  /* Test hooks: what the pen did at a point and a Traced line's stamps there (MeshPoint's tilt and the rest), and a
   * line's seed and sub colour; no undo step. */
  m.def("layer_point_pen_data", [layer_or_raise](uint64_t id, int index) {
    const VectorDrawing &drawing = layer_drawing(*current_context().document, layer_or_raise(id));
    if (index < 0 || index >= int(drawing.points.size())) {
      throw py::index_error("no point " + std::to_string(index));
    }
    const MeshPoint &p = drawing.points[size_t(index)];
    py::dict d;
    d["pressure"] = p.pressure;
    d["opacity"] = p.opacity;
    d["stamp_turn"] = p.stamp_turn;
    d["tilt"] = p.tilt;
    d["speed"] = p.speed;
    d["azimuth"] = p.azimuth;
    d["taper"] = p.taper;
    d["size_scale"] = p.size_scale;
    d["flow_scale"] = p.flow_scale;
    d["size_fixed"] = p.size_fixed;
    d["flow_fixed"] = p.flow_fixed;
    d["stamp_carry"] = p.stamp_carry;
    d["stamp_random"] = p.stamp_random;
    d["stamp_count"] = p.stamp_count;
    return d;
  });
  m.def("layer_point_pen_data_set", [layer_or_raise](uint64_t id, int index, const py::dict &values) {
    Layer &layer = layer_or_raise(id);
    if (!layer.has_drawing() || index < 0 || index >= int(layer.drawing.points.size())) {
      throw py::index_error("no point " + std::to_string(index));
    }
    MeshPoint &p = layer.drawing.points[size_t(index)];
    for (const auto &[key, value] : values) {
      const std::string k = py::str(key).cast<std::string>();
      if (k == "tilt") p.tilt = value.cast<float>();
      else if (k == "opacity") p.opacity = value.cast<float>();
      else if (k == "speed") p.speed = value.cast<float>();
      else if (k == "azimuth") p.azimuth = value.cast<float>();
      else if (k == "taper") p.taper = value.cast<float>();
      else if (k == "size_scale") p.size_scale = value.cast<float>();
      else if (k == "flow_scale") p.flow_scale = value.cast<float>();
      else if (k == "size_fixed") p.size_fixed = value.cast<bool>();
      else if (k == "flow_fixed") p.flow_fixed = value.cast<bool>();
      else if (k == "stamp_carry") p.stamp_carry = value.cast<float>();
      else if (k == "stamp_random") p.stamp_random = value.cast<uint32_t>();
      else if (k == "stamp_count") p.stamp_count = value.cast<int>();
      else throw py::key_error("no point setting " + k);
    }
    current_context().undo->mark_changed();
  });
  m.def("layer_shape_line_set", [layer_or_raise](uint64_t id, int index, py::object sub, py::object seed) {
    Layer &layer = layer_or_raise(id);
    if (!layer.has_drawing() || index < 0 || index >= int(layer.drawing.shapes.size())) {
      throw py::index_error("no shape " + std::to_string(index));
    }
    Shape &shape = layer.drawing.shapes[size_t(index)];
    if (!sub.is_none()) {
      const std::vector<float> c = sub.cast<std::vector<float>>();
      if (c.size() != 4) {
        throw py::value_error("sub is (r, g, b, a)");
      }
      shape.style.sub = {c[0], c[1], c[2], c[3]};
    }
    if (!seed.is_none()) {
      shape.seed = seed.cast<uint64_t>();
    }
    current_context().undo->mark_changed();
  }, py::arg("id"), py::arg("index"), py::arg("sub") = py::none(), py::arg("seed") = py::none());
  /* Test hook: the last Traced stroke's stamps (raster pixels): (x, y, rx, ry, angle, cap, amount, r, g, b, depth,
   * image, flips, slice0, slice1, slice_axis) each, and the seed its random stream began with. */
  m.def("raster_traced_stamps", []() {
    uint32_t seed = 0;
    py::list out;
    for (const TracedStamp &s : raster_traced_last_stamps(&seed)) {
      out.append(py::make_tuple(s.x, s.y, s.rx, s.ry, s.angle, s.cap, s.amount, s.r, s.g, s.b, s.depth, s.image,
                                s.flips, s.slice0, s.slice1, s.slice_axis));
    }
    return py::make_tuple(out, seed);
  });
  /* Test hook: the last Traced stroke's dual tip stamps, as raster_traced_stamps gives the line's; and how a dual tip's
   * coverage d combines with the line's m by a dual mode. */
  m.def("raster_traced_dual_stamps", []() {
    py::list out;
    for (const TracedStamp &s : raster_traced_last_dual_stamps()) {
      out.append(py::make_tuple(s.x, s.y, s.rx, s.ry, s.angle, s.cap, s.amount, s.r, s.g, s.b, s.depth, s.image,
                                s.flips));
    }
    return out;
  });
  m.def("brush_dual_combine", [](int mode, float line, float dual, float most) {
    return brush_dual_combine(mode, line, dual, most);
  }, py::arg("mode"), py::arg("line"), py::arg("dual"), py::arg("most") = 1.0f);
  m.def("picture_name_before", [](const std::string &a, const std::string &b) { return picture_name_before(a, b); });
  /* Test hook: which of a Traced glaze's stamps the renderer lays on their own (glaze_stamps_alone), from
   * [(x, y, half size, cap)] in their order: [True or False] each, or [] where none is. */
  m.def("glaze_stamps_alone", [](const std::vector<std::tuple<float, float, float, float>> &stamps) {
    std::vector<BrushVertex> list;
    for (const auto &[x, y, h, cap] : stamps) {
      BrushVertex tl{x - h, y + h, 0, 0, 0, 0, 0, cap}, tr{x + h, y + h, 1, 0, 0, 0, 0, cap};
      BrushVertex br{x + h, y - h, 1, 1, 0, 0, 0, cap}, bl{x - h, y - h, 0, 1, 0, 0, 0, cap};
      list.insert(list.end(), {tl, tr, br, tl, br, bl});
    }
    py::list r;
    for (const uint8_t v : glaze_stamps_alone(list)) {
      r.append(v != 0);
    }
    return r;
  });
  /* Test hook: a Traced line's glaze in one draw where the GPU can (on unless turned off), and whether a render found
   * a GPU that can (glaze_ordered_set, glaze_ordered_found): (on, found). */
  m.def("glaze_ordered", [](py::object on) {
    if (!on.is_none()) {
      glaze_ordered_set(on.cast<bool>());
    }
    return py::make_tuple(glaze_ordered_on(), glaze_ordered_found());
  }, py::arg("on") = py::none());
  /* Test hook: where the Layers editor drew the dot of a switch's child (x, y), or None. */
  m.def("layer_switch_dot", [](uint64_t layer) -> py::object {
    float2 at;
    return layers_switch_dot(layer, &at) ? py::object(py::make_tuple(at.x, at.y)) : py::object(py::none());
  });
  /* Test hook: a brush after what changed from one to another is put on it (brush_settings_apply_changes), all as JSON. */
  m.def("brush_changes_apply", [](const std::string &before, const std::string &after, const std::string &target) {
    BrushSettings b, a, t;
    if (!brush_settings_from_json(before, &b) || !brush_settings_from_json(after, &a) || !brush_settings_from_json(target, &t)) {
      return std::string();
    }
    brush_settings_apply_changes(b, a, t);
    return brush_settings_to_json(t);
  });
  /* Test hook: what amount a comes to through a grain mode with the paper taking t away at depth d (flow: the stamp's
   * flow; mean: the grain's mean, for Emphasize). */
  m.def("brush_grain_amount", [](int mode, float a, float t, float d, float flow, bool emphasize, float mean) {
    return brush_grain_amount(mode, a, t, d, flow, emphasize, mean);
  });
  /* Test hook: what the grain takes away where its picture's alpha is `alpha`, through Invert, Contrast and Brightness
   * (brush_grain_taken). */
  m.def("brush_grain_taken", [](float alpha, bool invert, float contrast, float brightness) {
    return brush_grain_taken(alpha, invert, contrast, brightness, true);
  });
  /* Test hook: a layer pixel (premultiplied RGBA) with a stroke put down on it by blend mode `mode` (BrushBlend): its
   * coverage, the line's opacity and its colour (straight RGB); the pixel after (brush_put_down). */
  m.def("brush_put_down", [](int mode, float cover, float opacity, std::array<float, 3> color,
                             std::array<float, 4> px) {
    brush_put_down(BrushBlend(std::clamp(mode, 0, BRUSH_BLEND_COUNT - 1)), cover, opacity, color.data(), px.data());
    return py::make_tuple(px[0], px[1], px[2], px[3]);
  });
  /* Test hook: blend mode `mode`'s colour of base `b` and brush `s` (straight RGB; brush_blend_color). */
  m.def("brush_blend_color", [](int mode, std::array<float, 3> b, std::array<float, 3> s) {
    float out[3];
    brush_blend_color(BrushBlend(std::clamp(mode, 0, BRUSH_BLEND_COUNT - 1)), b.data(), s.data(), out);
    return py::make_tuple(out[0], out[1], out[2]);
  });
  /* Test hook: Anti-aliasing in pixels for a brush saved with an old level, and how many halvings further a picture tip
   * is read with Anti-aliasing `px` (brush_edge_from_level, brush_edge_tip_read). */
  m.def("brush_edge_from_level", [](int level) { return brush_edge_from_level(level); });
  m.def("brush_edge_tip_read", [](float px) { return brush_edge_tip_read(px); });
  /* Test hook: the colour and alpha (a share of its cap) each of the last Traced stroke's stamps laid after mixing with
   * what was under it, [(r, g, b, alpha)]; empty when it didn't mix. */
  m.def("raster_traced_mixes", []() {
    py::list out;
    for (const TracedMix &x : raster_traced_last_mixes()) {
      out.append(py::make_tuple(x.r, x.g, x.b, x.alpha));
    }
    return out;
  });
  /* Test hook: a Traced line's stamps on the frame shown: {"stamps": as laid on its setup line, or on the line shown
   * when its brush's Animation lays them again there (the document's pixels), as raster_traced_stamps gives them;
   * "dabs": [(x, y, half across, half up, cap, amount, tip half across, tip half up, turn, picture)] each shown on
   * the line shown (layer space; the cap times the line's opacity, the amount times its fade; Fill In's, Follow Points' and the frame's Boil step's as the renderer shows them); "middles": [(x, y)] each one's middle as kept with them
   * (BrushDabs::centers); "grain": [(x, y, gx, gy)] each one's first corner and its
   * place on the paper (in pictures, across and down); "grain_level", "grain_snap" and "grain_cell": how the shader
   * reads the paper (BrushDabs'); "seed"; "laid" and "kept": Traced lines stamped and kept so far}. `pixel` (0: the
   * document's): the pixel it is stamped in, as zoomed in on (traced_line_pixel).
   */
  /* The pixel a Traced line is stamped in, seen in pixels of `seen` (traced_line_pixel). */
  m.def(
      "traced_line_pixel",
      [](float doc_pixel, float seen) { return traced_line_pixel(doc_pixel, seen); }, py::arg("doc_pixel"),
      py::arg("seen"));
  /* Test hooks: a Traced line's own image's pixels a screen pixel (traced_line_image_scale), and whether a painted
   * picture shown so large is read pixel by pixel (picture_read_whole). */
  m.def("traced_line_image_scale", [](float tip_pixel) { return traced_line_image_scale(tip_pixel); });
  m.def("picture_read_whole", [](float shown) { return picture_read_whole(shown); });
  /* A layer's lines placed as the renderer places them (drawing_lines_align_pair: each drawing's runs and cuts once,
   * the two side by side) against the same worked out a step at a time (each drawing's cuts, merged, then each moved
   * with its own cuts found again): whether the two agree to the bit, and which shapes' cuts the setup line's merged
   * into (where not, the setup line keeps its own). */
  m.def("line_align_pair_check", [layer_or_raise](uint64_t id, float tolerance) {
    const Document &doc = *current_context().document;
    const Layer &layer = layer_or_raise(id);
    const VectorDrawing drawing = layer_has_modifier_effect(doc, layer, false)
                                      ? layer_evaluated_drawing(doc, layer, false)
                                      : layer_drawing(doc, layer);
    const VectorDrawing setup = layer_setup_drawing_placed(doc, layer, false);
    VectorDrawing pair_shown = drawing, pair_rest = setup;
    drawing_lines_align_pair(pair_shown, &pair_rest, tolerance);
    VectorDrawing step_shown = drawing, step_rest = setup;
    const LineAlignCuts cuts = line_align_cuts_pair(step_shown, step_rest, tolerance);
    py::list merged;
    for (size_t s = 0; s < cuts.shapes.size(); s++) {
      merged.append(!cuts.shapes[s].empty() && cuts.settled[s]);
    }
    drawing_lines_align(step_shown, tolerance, &cuts);
    drawing_lines_align(step_rest, tolerance, &cuts, true);
    const auto same = [](const VectorDrawing &x, const VectorDrawing &y) {
      if (x.points.size() != y.points.size() || x.curves.size() != y.curves.size() ||
          x.shapes.size() != y.shapes.size())
      {
        return false;
      }
      for (size_t i = 0; i < x.points.size(); i++) {
        if (std::memcmp(&x.points[i].pos, &y.points[i].pos, sizeof(float2)) != 0 ||
            x.points[i].radius != y.points[i].radius)
        {
          return false;
        }
      }
      for (size_t i = 0; i < x.curves.size(); i++) {
        if (x.curves[i].points.size() != y.curves[i].points.size()) {
          return false;
        }
        for (size_t k = 0; k < x.curves[i].points.size(); k++) {
          const CurvePoint &u = x.curves[i].points[k], &v = y.curves[i].points[k];
          if (u.point != v.point || std::memcmp(&u.handle_in, &v.handle_in, sizeof(float2)) != 0 ||
              std::memcmp(&u.handle_out, &v.handle_out, sizeof(float2)) != 0 || u.edge_hidden != v.edge_hidden)
          {
            return false;
          }
        }
      }
      for (size_t i = 0; i < x.shapes.size(); i++) {
        if (x.shapes[i].edges.size() != y.shapes[i].edges.size()) {
          return false;
        }
      }
      return true;
    };
    py::dict out;
    out["shown"] = same(pair_shown, step_shown);
    out["setup"] = same(pair_rest, step_rest);
    out["merged"] = merged;
    out["curves"] = int(pair_shown.curves.size() - drawing.curves.size());
    out["setup_curves"] = int(pair_rest.curves.size() - setup.curves.size());
    return out;
  });
  m.def("traced_line_stamps", [layer_or_raise](uint64_t id, int index, float pixel) {
    const Document &doc = *current_context().document;
    const Layer &layer = layer_or_raise(id);
    VectorDrawing drawing = layer_has_modifier_effect(doc, layer, false) ? layer_evaluated_drawing(doc, layer, false)
                                                                         : layer_drawing(doc, layer);
    VectorDrawing setup = layer_setup_drawing_placed(doc, layer, false);
    if (index < 0 || index >= int(drawing.shapes.size())) {
      throw py::index_error("no shape " + std::to_string(index));
    }
    const bool has_rest = setup.shapes.size() == drawing.shapes.size();
    /* Lines placed inside or outside their wireframe as the renderer places them, the setup line alike. */
    if (drawing_has_aligned_lines(drawing)) {
      drawing_lines_align_pair(drawing, has_rest ? &setup : nullptr, line_align_tolerance(doc));
    }
    const Shape &shape = drawing.shapes[size_t(index)];
    const uint32_t seed = traced_line_seed(shape, layer.id, index);
    traced_paper_frame_set(float(doc.width) / float(std::max(doc.height, 1)),
                           2.0f / float(std::max(doc.height, 1)));
    BrushDabs dabs;
    std::vector<TracedStamp> stamps;
    /* End Lines at Edge as the renderer cuts the line. */
    const LineCutter cutter = line_cutter(doc, layer, false);
    const Transform2D to_doc = layer_world_transform(doc, layer.id);
    BrushCut cut;
    cut.shows = [&](float2 p) { return line_cutter_shows(cutter, to_doc.apply(p)); };
    cut.taper = !cutter.flat;
    cut.reach = cutter.reach;
    joint_cut_set(cut, cutter, to_doc);
    if (!traced_line_dabs(drawing, shape, has_rest ? &setup : nullptr, has_rest ? &setup.shapes[size_t(index)] : nullptr,
                          shape.style.brush, shape.style.line, shape.style.sub,
                          pixel > 0.0f ? pixel : 2.0f / std::max(float(doc.height), 1.0f),
                          seed, false, dabs, &stamps, cutter.empty() ? nullptr : &cut, nullptr,
                          brush_boil_step(*current_context().document, layer, shape.style.brush, doc.frame_current)))
    {
      throw py::value_error("shape " + std::to_string(index) + " has no brush tip");
    }
    py::list laid;
    for (const TracedStamp &s : stamps) {
      laid.append(py::make_tuple(s.x, s.y, s.rx, s.ry, s.angle, s.cap, s.amount, s.r, s.g, s.b, s.depth, s.image,
                                 s.flips, s.slice0, s.slice1, s.slice_axis));
    }
    py::list carried, grain;
    for (size_t image = 0; image < dabs.per_image.size(); image++) {
      const std::vector<BrushVertex> &list = dabs.per_image[image];
      for (size_t v = 0; v + 5 < list.size(); v += 6) {
        grain.append(py::make_tuple(list[v].x, list[v].y, list[v].gx, list[v].gy));
        /* tl, tr, br, tl, br, bl: the middle, and the half sizes along each side (up by the last corner). */
        const BrushVertex &tl = list[v], &tr = list[v + 1], &br = list[v + 2], &bl = list[v + 5];
        const float2 mid((tl.x + br.x) * 0.5f, (tl.y + br.y) * 0.5f);
        const float across = 0.5f * length(float2(tr.x - tl.x, tr.y - tl.y));
        const float up = 0.5f * length(float2(bl.x - tl.x, bl.y - tl.y));
        /* Then its turn (its top edge's way) and picture. */
        carried.append(py::make_tuple(mid.x, mid.y, across, up, tl.a, tl.strength, std::abs(tl.tip_rx), std::abs(tl.tip_ry),
                                      std::atan2(tr.y - tl.y, tr.x - tl.x), int(image)));
      }
    }
    const TracedLineCounts counts = traced_line_counts();
    py::dict d;
    d["stamps"] = laid;
    d["dabs"] = carried;
    py::list middles;
    for (int i = 0; i < dabs.count; i++) {
      middles.append(py::make_tuple(dabs.centers[size_t(i)].x, dabs.centers[size_t(i)].y));
    }
    d["middles"] = middles;
    d["grain"] = grain;
    d["grain_level"] = dabs.grain_level;
    d["grain_snap"] = dabs.grain_snap;
    d["grain_cell"] = py::make_tuple(dabs.grain_cell[0], dabs.grain_cell[1], dabs.grain_cell[2], dabs.grain_cell[3]);
    d["seed"] = seed;
    d["laid"] = counts.laid;
    d["kept"] = counts.kept;
    return d;
  }, py::arg("id"), py::arg("index"), py::arg("pixel") = 0.0f);
  /* Test hook: the Traced lines a layer's drawing paints on the CPU (gpu/traced_line.hh), as a render paints them:
   * [{(tile x, tile y): its tile's serial}] in their order, each picture kept for
   * traced_line_picture_pixel. Shapes are kept from the last call as a render keeps them. `every`: every brushed line
   * painted so, not only those a render paints on the CPU (a background run has no GL to draw stamps with). `solid`:
   * as the viewport's Solid shading paints them (SceneRenderer::set_solid), `solid_line_art` its Clip Line Art Lines. */
  static std::vector<std::shared_ptr<const RasterImage>> painted_pictures;
  /* draw_live_pictures' renderer for a line painted a frame at a time (its paint memo handed over by
   * traced_line_pictures' `handover`). */
  static SceneRenderer g_live_growing;
  m.def("traced_line_pictures", [layer_or_raise](uint64_t id, bool every, bool solid, bool solid_line_art,
                                                 bool handover, bool contents, bool fresh) {
    static SceneRenderer plain;
    static SceneRenderer handed;
    /* `fresh`: a renderer that has kept nothing, every line painted as if for the first time. */
    std::unique_ptr<SceneRenderer> made = fresh ? std::make_unique<SceneRenderer>() : nullptr;
    SceneRenderer &renderer = made ? *made : handover ? handed : plain;
    renderer.set_paint_memo_from(handover ? g_live_growing.paint_memo() : nullptr);
    renderer.set_solid(solid, solid_line_art);
    const Document &doc = *current_context().document;
    const Layer &layer = layer_or_raise(id);
    const VectorDrawing drawing = layer_has_modifier_effect(doc, layer, false) ? layer_evaluated_drawing(doc, layer, false)
                                                                               : layer_drawing(doc, layer);
    painted_pictures = renderer.painted_lines(doc, layer, drawing, every);
    renderer.set_paint_memo_from(nullptr);
    py::list out;
    for (const auto &picture : painted_pictures) {
      py::dict tiles;
      for (const auto &[key, tile] : picture->tiles) {
        const py::tuple at = py::make_tuple(raster_tile_x(key), raster_tile_y(key));
        if (contents) {
          tiles[at] = py::bytes(reinterpret_cast<const char *>(tile->rgba.data()),
                                tile->rgba.size() * sizeof(uint16_t));
        }
        else {
          tiles[at] = tile->serial;
        }
      }
      out.append(tiles);
    }
    return out;
  }, py::arg("id"), py::arg("every") = false, py::arg("solid") = false, py::arg("solid_line_art") = true,
        py::arg("handover") = false, py::arg("contents") = false, py::arg("fresh") = false);
  /* Test hook: the next line drawn live is rendered again whole and compared (live_line_check_request); the result
   * is (largest channel difference, pixels differing by more than 2, pixels covered), or None before it is done. */
  m.def("live_line_check", []() { live_line_check_request(); });
  m.def("live_line_check_result", []() -> py::object {
    int most = 0, differ = 0, covered = 0;
    if (!live_line_check_result(&most, &differ, &covered)) {
      return py::none();
    }
    return py::make_tuple(most, differ, covered);
  });
  /* Test hook: what a viewport of width by height pixels, `zoom` pixels per document unit around (cx, cy), renders
   * (viewport_detail_image): (camera pixels, image width, image height, (a, b, c, d, tx, ty) document to image). */
  m.def("viewport_detail_image", [](int width, int height, float zoom, float cx, float cy) {
    const Transform2D to_pixels{zoom, 0, 0, zoom, width * 0.5f - cx * zoom, height * 0.5f - cy * zoom};
    int w = 0, h = 0;
    Transform2D to_image;
    const bool camera = viewport_detail_image(*current_context().document, width, height, to_pixels, &w, &h, &to_image);
    return py::make_tuple(camera, w, h,
                          py::make_tuple(to_image.a, to_image.b, to_image.c, to_image.d, to_image.tx, to_image.ty));
  });
  /* Test hook: the quality such a viewport shows Camera detail's pixels at (viewport_camera_quality): "FAST", "DEFAULT"
   * or "HIGH". */
  m.def("viewport_camera_quality", [](int width, int height, float zoom, float cx, float cy) {
    const Transform2D to_pixels{zoom, 0, 0, zoom, width * 0.5f - cx * zoom, height * 0.5f - cy * zoom};
    const CameraQuality q = viewport_camera_quality(*current_context().document, to_pixels);
    return std::string(q == CameraQuality::Fast ? "FAST" : q == CameraQuality::High ? "HIGH" : "DEFAULT");
  });
  /* Test hook: a premultiplied RGBA picture (`rgba`, width by height, first row its bottom) shown as Camera detail shows
   * it (camera_image_shown) in an image out_width by out_height, `to_view` (a, b, c, d, tx, ty) taking the picture's
   * pixels to the image's, by `quality` ("FAST", "DEFAULT" or "HIGH"): its bytes, premultiplied, first row the
   * bottom; None without OpenGL. */
  m.def("camera_image_shown", [](const py::bytes &rgba, int width, int height,
                                 const std::tuple<float, float, float, float, float, float> &to_view, int out_width,
                                 int out_height, const std::string &quality) -> py::object {
    const std::string bytes = rgba;
    const auto &[a, b, c, d, tx, ty] = to_view;
    const CameraQuality q = quality == "FAST" ? CameraQuality::Fast
                            : quality == "HIGH" ? CameraQuality::High
                                                : CameraQuality::Default;
    std::vector<uint8_t> out;
    if (!camera_image_shown(std::vector<uint8_t>(bytes.begin(), bytes.end()), width, height, {a, b, c, d, tx, ty},
                            out_width, out_height, q, out))
    {
      return py::none();
    }
    return py::bytes(reinterpret_cast<const char *>(out.data()), out.size());
  });
  /* Test hook: what that viewport's canvas renders after `last` (a result of this, or None), with everything drawn in
   * `content` ((lo x, lo y, hi x, hi y) in the document, or None: not known), viewport_canvas_plan: (camera, level, image
   * width, image height, (a, b, c, d, tx, ty) document to image, made with content known). */
  m.def("viewport_canvas_plan", [](int width, int height, float zoom, float cx, float cy, py::object last,
                                   py::object content) {
    const Transform2D to_pixels{zoom, 0, 0, zoom, width * 0.5f - cx * zoom, height * 0.5f - cy * zoom};
    CanvasPlan before;
    if (!last.is_none()) {
      const auto t =
          last.cast<std::tuple<bool, int, int, int, std::tuple<float, float, float, float, float, float>, bool>>();
      const auto &[a, b, c, d, tx, ty] = std::get<4>(t);
      before = {std::get<0>(t), std::get<1>(t), std::get<2>(t), std::get<3>(t), {a, b, c, d, tx, ty}, std::get<5>(t)};
    }
    float2 drawn[2];
    if (!content.is_none()) {
      const auto [x0, y0, x1, y1] = content.cast<std::tuple<float, float, float, float>>();
      drawn[0] = {x0, y0};
      drawn[1] = {x1, y1};
    }
    const CanvasPlan p = viewport_canvas_plan(*current_context().document, width, height, to_pixels, before,
                                              content.is_none() ? nullptr : drawn);
    const Transform2D &m = p.document_to_image;
    return py::make_tuple(p.camera, p.level, p.width, p.height, py::make_tuple(m.a, m.b, m.c, m.d, m.tx, m.ty),
                          p.with_content);
  }, py::arg("width"), py::arg("height"), py::arg("zoom"), py::arg("cx"), py::arg("cy"), py::arg("last") = py::none(),
     py::arg("content") = py::none());
  /* Test hooks: a viewport's Camera View without drawing one (editors/camera_view.hh, the functions the viewport
   * calls). camera_view_reset makes a viewport `width` x `height` framing the camera, as a new one does;
   * camera_view_request carries out what the last view.* operator asked (or `request`: "CAMERA_VIEW", "CAMERA_LOCK",
   * "ALIGN_CAMERA", "FRAME_CAMERA", "FRAME_ALL") at `now` seconds, pushing the undo step the viewport would, with
   * everything drawn in `content` (lo x, lo y, hi x, hi y) or None; camera_view_navigate pans or zooms it from what it
   * shows at `now` to (cx, cy, zoom), as the wheel, a middle drag or the navigation bar would (`end`: the gesture over,
   * the viewport's one undo step for a locked camera's move); camera_view_state says how it stands at `now`. */
  static Area camera_view_area;
  static float2 camera_view_size(800.0f, 600.0f);
  m.def("camera_view_reset", [](float width, float height) {
    camera_view_area = Area{};
    camera_view_size = float2(width, height);
    const ViewPlace fit = camera_view_fit(*current_context().document, camera_view_size);
    camera_view_area.view_center_x = fit.center.x;
    camera_view_area.view_center_y = fit.center.y;
    camera_view_area.view_zoom = fit.zoom;
  }, py::arg("width") = 800.0f, py::arg("height") = 600.0f);
  m.def("camera_view_request", [](const std::string &request, double now, py::object content) -> py::object {
    Context &C = current_context();
    static const std::pair<const char *, ViewRequest> names[] = {
        {"CAMERA_VIEW", ViewRequest::CameraView}, {"CAMERA_LOCK", ViewRequest::CameraLock},
        {"ALIGN_CAMERA", ViewRequest::AlignCamera}, {"FRAME_CAMERA", ViewRequest::FrameCamera},
        {"FRAME_ALL", ViewRequest::FrameAll}};
    ViewRequest asked = ViewRequest::None;
    if (request.empty()) {
      asked = C.wm->view_request;
      C.wm->view_request = ViewRequest::None;
    }
    for (const auto &[name, value] : names) {
      asked = request == name ? value : asked;
    }
    if (!request.empty() && asked == ViewRequest::None) {
      throw py::value_error("request is CAMERA_VIEW, CAMERA_LOCK, ALIGN_CAMERA, FRAME_CAMERA or FRAME_ALL");
    }
    float2 drawn[2];
    if (!content.is_none()) {
      const auto [x0, y0, x1, y1] = content.cast<std::tuple<float, float, float, float>>();
      drawn[0] = {x0, y0};
      drawn[1] = {x1, y1};
    }
    const char *step = area_view_request(camera_view_area, *C.document, camera_view_size, asked, now,
                                         content.is_none() ? nullptr : drawn);
    if (!step) {
      return py::none();
    }
    C.undo->push(step, *C.document);
    return py::str(step);
  }, py::arg("request") = "", py::arg("now") = 0.0, py::arg("content") = py::none());
  m.def("camera_view_navigate", [](float cx, float cy, float zoom, double now, bool end) {
    Context &C = current_context();
    const ViewPlace from = area_view_shown(camera_view_area, *C.document, camera_view_size, now);
    const bool moved = area_view_navigate(camera_view_area, *C.document, camera_view_size, from, {{cx, cy}, zoom});
    if (moved && end) {
      C.undo->push("Move Camera", *C.document);
    }
    return moved;
  }, py::arg("cx"), py::arg("cy"), py::arg("zoom"), py::arg("now") = 0.0, py::arg("end") = true);
  /* Test hook: the mouse wheel turned `clicks` (up: in) with the mouse over document point (x, y), as the viewport
   * does it (area_view_wheel, then area_view_navigate). */
  m.def("camera_view_wheel", [](float x, float y, float clicks, double now, bool end) {
    Context &C = current_context();
    const ViewPlace from = area_view_shown(camera_view_area, *C.document, camera_view_size, now);
    const ViewPlace to = area_view_wheel(from, {x, y}, std::pow(1.15f, clicks));
    const bool moved = area_view_navigate(camera_view_area, *C.document, camera_view_size, from, to);
    if (moved && end) {
      C.undo->push("Move Camera", *C.document);
    }
    return moved;
  }, py::arg("x"), py::arg("y"), py::arg("clicks"), py::arg("now") = 0.0, py::arg("end") = true);
  /* Test hook: a wheel turn as camera_view_wheel, its "Move Camera" step held as the viewport holds it till the
   * wheel rests (viewport_camera_move_held). */
  m.def("camera_view_wheel_held", [](float x, float y, float clicks, double now) {
    Context &C = current_context();
    const ViewPlace from = area_view_shown(camera_view_area, *C.document, camera_view_size, now);
    const ViewPlace to = area_view_wheel(from, {x, y}, std::pow(1.15f, clicks));
    const bool moved = area_view_navigate(camera_view_area, *C.document, camera_view_size, from, to);
    if (moved) {
      viewport_camera_move_held();
    }
    return moved;
  }, py::arg("x"), py::arg("y"), py::arg("clicks"), py::arg("now") = 0.0);
  m.def("camera_view_state", [](double now) {
    const Document &doc = *current_context().document;
    const ViewPlace shown = area_view_shown(camera_view_area, doc, camera_view_size, now);
    const ViewPlace fit = camera_view_fit(doc, camera_view_size);
    py::dict d;
    d["camera_view"] = camera_view_area.camera_view;
    d["camera_lock"] = camera_view_area.camera_lock;
    d["view"] = py::make_tuple(camera_view_area.view_center_x, camera_view_area.view_center_y, camera_view_area.view_zoom);
    d["shown"] = py::make_tuple(shown.center.x, shown.center.y, shown.zoom);
    d["fit"] = py::make_tuple(fit.center.x, fit.center.y, fit.zoom);
    d["gliding"] = area_view_gliding(camera_view_area, now);
    d["view_request"] = int(current_context().wm->view_request);
    return d;
  }, py::arg("now") = 0.0);
  /* Test hook: how many times that plan's picture is halved to show it at that zoom (viewport_canvas_lod). */
  m.def("viewport_canvas_lod", [](float zoom, py::tuple plan) {
    const Transform2D to_pixels{zoom, 0, 0, zoom, 0, 0};
    const auto t =
        plan.cast<std::tuple<bool, int, int, int, std::tuple<float, float, float, float, float, float>, bool>>();
    const auto &[a, b, c, d, tx, ty] = std::get<4>(t);
    const CanvasPlan p{std::get<0>(t), std::get<1>(t), std::get<2>(t), std::get<3>(t), {a, b, c, d, tx, ty},
                       std::get<5>(t)};
    return viewport_canvas_lod(*current_context().document, to_pixels, p);
  }, py::arg("zoom"), py::arg("plan"));
  /* Test hook: a viewport's canvas over `frames` [(seconds, zoom, cx, cy), ...] of a view `width` x `height` with
   * nothing in it changing, as viewport_draw decides each (viewport_canvas_frame, viewport_canvas_kept): "full" (drawn,
   * every drawing made for its size), "stand_in" (drawn while zooming, drawings made for another zoom standing in),
   * "kept" (the last picture shown again) or "held" (the last picture moved and scaled to the view while it zooms,
   * viewport_zoom_held; each picture as its plan, without the renderer's margin), "blank" (kept, though it leaves some
   * of the view empty). With `content` ((lo x, lo y, hi x, hi y), as viewport_canvas_plan's) where
   * everything is drawn. With `cameras` (one x a frame), the camera's x on each frame (as an animated camera playing),
   * put back after; `solid` as in Solid shading. With `sizes`, each frame's (what, width, height): the plan's size. With
   * `views` above 1, that many viewports alike, sharing each frame's rest turn as viewport_draw's do: each frame a list
   * of what each did, "waiting" for one whose last picture is kept while another takes the turn. With `warm`, a stand-in
   * drawn ahead (viewport_stand_in_plan) on each frame a view is kept at rest, and "warm" where it is shown instead.
   * With `prepare`, a new plan's images take that many frames to make (SceneRenderer::prepare_targets, as `ready`), each
   * "preparing" (its turn taken). `quick`: each view's full redraw quicker than VIEWPORT_QUICK_MS. */
  m.def("viewport_canvas_frames", [](int width, int height, const std::vector<std::tuple<double, float, float, float>> &frames,
                                     py::object content, py::object cameras, bool solid, bool sizes, int views,
                                     bool warm, int prepare, bool quick) {
    Document &doc = *current_context().document;
    std::vector<float> camera_x;
    if (!cameras.is_none()) {
      camera_x = cameras.cast<std::vector<float>>();
    }
    const float2 camera_was = doc.camera.position;
    struct View {
      CanvasFrame canvas;
      bool have = false, complete = false;
      Transform2D shown;
      int shown_w = 0, shown_h = 0;
      CanvasPlan stand_in;
      bool stand_in_made = false;
      /* The plan whose images are being made, and how many frames so far. */
      CanvasPlan making;
      int made = 0;
    };
    std::vector<View> all(size_t(std::max(views, 1)));
    for (View &v : all) {
      if (!content.is_none()) {
        const auto [x0, y0, x1, y1] = content.cast<std::tuple<float, float, float, float>>();
        v.canvas.content_known = true;
        v.canvas.content[0] = {x0, y0};
        v.canvas.content[1] = {x1, y1};
      }
    }
    py::list out;
    size_t at = 0;
    for (const auto &[seconds, zoom, cx, cy] : frames) {
      if (at < camera_x.size()) {
        doc.camera.position.x = camera_x[at];
      }
      at++;
      const Transform2D to_pixels{zoom, 0, 0, zoom, width * 0.5f - cx * zoom, height * 0.5f - cy * zoom};
      bool turn_taken = false;
      py::list row;
      for (View &v : all) {
        CanvasFrame &canvas = v.canvas;
        const auto add = [&](const char *what) {
          if (sizes) {
            row.append(py::make_tuple(what, canvas.plan.width, canvas.plan.height));
          }
          else {
            row.append(what);
          }
        };
        const auto ready = [&](const CanvasPlan &next) {
          if (!viewport_canvas_plan_same(next, v.making)) {
            v.making = next;
            v.made = 0;
          }
          return v.made++ >= prepare;
        };
        if (viewport_canvas_frame(doc, width, height, to_pixels, seconds, canvas, solid, !turn_taken,
                                  v.stand_in_made ? &v.stand_in : nullptr,
                                  prepare > 0 ? std::function<bool(const CanvasPlan &)>(ready) : nullptr, quick))
        {
          turn_taken = true;
        }
        if (canvas.preparing > 0) {
          add(canvas.standing_in ? "preparing_warm" : "preparing");
          continue;
        }
        if (canvas.standing_in) {
          add("warm");
          continue;
        }
        const CanvasPlan &p = canvas.plan;
        const bool same_view = v.have && v.shown_w == p.width && v.shown_h == p.height &&
                               std::memcmp(&v.shown, &p.document_to_image, sizeof(Transform2D)) == 0;
        if (viewport_canvas_kept(v.have, same_view, v.complete, canvas)) {
          /* "blank": the picture kept leaves some of the view empty. */
          add(!viewport_canvas_covers_view(p, width, height, to_pixels,
                                           canvas.content_known ? canvas.content : nullptr) ? "blank" :
              canvas.waiting                                                                  ? "waiting" :
                                                                                                "kept");
          /* At rest: the stand-in drawn ahead (as viewport_draw does once the canvas is left alone). */
          if (warm && !canvas.zooming && !canvas.waiting && v.complete) {
            v.stand_in = viewport_stand_in_plan(doc, width, height, to_pixels, v.stand_in,
                                                canvas.content_known ? canvas.content : nullptr);
            v.stand_in_made = v.stand_in.camera;
          }
          continue;
        }
        if (v.have && viewport_zoom_held(v.have, p.camera, canvas, v.shown.inverted(), v.shown_w, v.shown_h, width,
                                         height, to_pixels, quick))
        {
          add("held");
          continue;
        }
        /* Drawn: while zooming, drawings made for another zoom stand in (not all made: incomplete). */
        v.have = true;
        v.complete = !canvas.zooming;
        v.shown = p.document_to_image;
        v.shown_w = p.width;
        v.shown_h = p.height;
        add(canvas.zooming ? "stand_in" : "full");
      }
      if (all.size() > 1) {
        out.append(row);
      }
      else {
        out.append(row[0]);
      }
    }
    doc.camera.position = camera_was;
    return out;
  }, py::arg("width"), py::arg("height"), py::arg("frames"), py::arg("content") = py::none(),
     py::arg("cameras") = py::none(), py::arg("solid") = false, py::arg("sizes") = false, py::arg("views") = 1,
     py::arg("warm") = false, py::arg("prepare") = 0, py::arg("quick") = false);
  /* Test hook: each viewport's canvas as last drawn (viewport_canvases_shown): a dict per viewport with camera, level,
   * width, height, to_image (the plan's document to image: a, b, c, d, tx, ty), lod (the halving shown), content ((lo x, lo y, hi x, hi y) in the document, or None when not known)
   * and renders (how many so far). */
  m.def("viewport_canvas_shared", [](py::object on) {
    if (!on.is_none()) {
      viewport_canvas_shared() = on.cast<bool>();
    }
    return viewport_canvas_shared();
  }, py::arg("on") = py::none());
  /* Test hook: how far apart (document units) any wire Wireframe draws and the same one as an edited layer shows it, the
   * points the deforms placed for the first, and how many more for the second. */
  m.def("wireframe_poses_differ", []() {
    long long points = 0, more = 0;
    const float apart = wireframe_poses_differ(*current_context().document, &points, &more);
    return py::make_tuple(apart, points, more);
  });
  /* Test hook: how many Smooth stretches of positions have been measured along their length. */
  m.def("stretch_smooth_measured", []() { return stretch_smooth_measured(); });
  /* Test hook: the layer's drawing copied, as each evaluation of it is: how many of its points' lists of action keys there
   * are, how many the copy reads from the same place, and how many still do once `change` ("ERASE" by the place found,
   * "WRITE" or "CLEAR") changed the copy's; and how many of the layer's own changed with them (0). */
  m.def("layer_action_keys_shared", [layer_or_raise](uint64_t id, const std::string &change) {
    const VectorDrawing &own = layer_or_raise(id).drawing;
    VectorDrawing copy = own;
    int lists = 0, shared = 0, left = 0, changed = 0;
    for (size_t i = 0; i < own.points.size(); i++) {
      const auto &was = own.points[i].pos_keys.actions;
      auto &now = copy.points[i].pos_keys.actions;
      if (was.empty()) {
        continue;
      }
      const std::map<std::string, std::vector<Key<float2>>> before(was.begin(), was.end());
      lists++;
      shared += now.shares_with(was);
      const auto first = std::as_const(now).begin();
      if (change == "ERASE") {
        now.erase(first);
      }
      else if (change == "WRITE") {
        now[first->first].clear();
      }
      else if (change == "CLEAR") {
        now.clear();
      }
      left += now.shares_with(was);
      changed += before.size() != was.size() || !std::equal(before.begin(), before.end(), was.begin());
      if (!change.empty() && now == was) {
        throw py::value_error("the copy's action keys didn't change");
      }
    }
    return py::make_tuple(lists, shared, left, changed);
  });
  m.def("viewport_canvases_shown", []() {
    py::list out;
    for (const CanvasShown &c : viewport_canvases_shown()) {
      py::dict d;
      d["area"] = c.area;
      d["from"] = c.from;
      d["camera"] = c.plan.camera;
      d["level"] = c.plan.level;
      d["width"] = c.plan.width;
      d["height"] = c.plan.height;
      const Transform2D &t = c.plan.document_to_image;
      d["to_image"] = py::make_tuple(t.a, t.b, t.c, t.d, t.tx, t.ty);
      d["lod"] = c.lod;
      d["content"] = c.content_known ? py::object(py::make_tuple(c.content[0].x, c.content[0].y, c.content[1].x,
                                                                 c.content[1].y))
                                     : py::object(py::none());
      d["renders"] = c.renders;
      d["redrawn"] = c.partial ? py::object(py::make_tuple(c.redrawn[0], c.redrawn[1], c.redrawn[2], c.redrawn[3]))
                               : py::object(py::none());
      d["whole_reason"] = c.whole_reason;
      d["cached"] = c.cached;
      d["standing_in"] = c.standing_in;
      d["stale"] = c.stale;
      d["stand_in_renders"] = c.stand_in_renders;
      d["stand_in"] = py::make_tuple(c.stand_in.level, c.stand_in.width, c.stand_in.height);
      d["cache_frames"] = c.cache_frames;
      d["cache_bytes"] = c.cache_bytes;
      d["mode"] = c.mode == ShadingMode::Rendered ? "RENDERED" : c.mode == ShadingMode::Wireframe ? "WIREFRAME" : "SOLID";
      d["overlays_shown"] = c.overlays.show;
      d["grid"] = c.overlays.grid;
      d["active"] = c.active;
      d["wires"] = c.wires;
      d["wires_made"] = c.wires_made;
      out.append(d);
    }
    return out;
  });
  /* Test hook: where that viewport renders a brushed line still being drawn on a layer placed by `layer` (a, b, c, d,
   * tx, ty: layer to document), viewport_live_line_image: (camera pixels, image width, image height, layer to image,
   * image to view). */
  m.def("viewport_live_line_image", [](int width, int height, float zoom, float cx, float cy,
                                       const std::tuple<float, float, float, float, float, float> &layer) {
    const Transform2D to_pixels{zoom, 0, 0, zoom, width * 0.5f - cx * zoom, height * 0.5f - cy * zoom};
    const auto &[la, lb, lc, ld, ltx, lty] = layer;
    int w = 0, h = 0;
    Transform2D to_image, to_view;
    const bool camera = viewport_live_line_image(*current_context().document, width, height, to_pixels,
                                                 {la, lb, lc, ld, ltx, lty}, &w, &h, &to_image, &to_view);
    const auto t = [](const Transform2D &m) { return py::make_tuple(m.a, m.b, m.c, m.d, m.tx, m.ty); };
    return py::make_tuple(camera, w, h, t(to_image), t(to_view));
  });
  /* Test hook: a Stroke Pen stroke on the active drawing still being drawn, rendered on the GPU a frame at a time as
   * the viewport renders it (one renderer keeping the line's settled stamps from frame to frame, live_kept_draw), with
   * each frame's sample count in `frames` (`fresh`: nothing kept from the call before; else this a stroke drawn after
   * the last call's, in the same renderer). At each
   * frame in `checks` the line is rendered again drawn whole into the same images (live_kept_set's `whole`) and the
   * two compared: [(frame, most, pixels differing, stamps kept, stamps drawn, times begun)], kept and drawn as the
   * frame before the whole one counted them. None without a GPU. */
  m.def("live_line_kept_check",
        [](const std::vector<std::tuple<float, float, float, double>> &samples, float pixel,
           const std::vector<int> &frames, const std::vector<int> &checks, int width, int height, float zoom,
           float cx, float cy, bool fresh) -> py::object {
    if (current_context().wm->background) {
      return py::none();
    }
    static SceneRenderer renderer;
    Context &C = current_context();
    const Document &doc = *C.document;
    ToolSettings &ts = C.wm->tool_settings;
    const Layer *layer = document_active_layer(*C.document);
    if (!layer) {
      throw py::value_error("no active layer");
    }
    draw_brush_sync(ts);
    const Transform2D to_pixels{zoom, 0, 0, zoom, width * 0.5f - cx * zoom, height * 0.5f - cy * zoom};
    const auto render = [&](int count, std::vector<uint8_t> &rgba) {
      InkStroke ink;
      ink.begin(draw_ink(ts),
                {pixel, draw_half_width(ts, ts.draw_mode, pixel), 2.0f / std::max(float(doc.height), 1.0f)});
      for (int i = 0; i < count && i < int(samples.size()); i++) {
        const auto &[x, y, pressure, time] = samples[size_t(i)];
        ink.add({{x, y}, pressure, {}, time});
      }
      VectorDrawing line;
      if (count <= 0 || !draw_live_line(ts, ink, int(layer->drawing.shapes.size()), line)) {
        return false;
      }
      /* The line alone in a document of its own, as the viewport draws it (draw_live_brushed). */
      Document live;
      live.width = doc.width;
      live.height = doc.height;
      live.frame_current = doc.frame_current;
      live.shading = doc.shading;
      Layer drawn;
      drawn.id = layer->id;
      drawn.name = layer->name;
      drawn.opacity = 1.0f;
      drawn.drawing = std::move(line);
      live.layers.push_back(std::move(drawn));
      renderer.set_interactive(false);
      renderer.set_stream_stamps(true);
      renderer.set_overscan(false);
      renderer.set_layer_runs(false);
      int w = 0, h = 0;
      return renderer.render(live, width, height, to_pixels, preferences().viewport_quality, 1) != 0 &&
             renderer.read_pixels(rgba, &w, &h);
    };
    if (fresh) {
      renderer.set_stream_stamps(false);
    }
    live_kept_set(true);
    py::list out;
    std::vector<uint8_t> kept, whole;
    for (const int count : frames) {
      live_kept_stats_clear();
      if (!render(count, kept)) {
        continue;
      }
      if (std::find(checks.begin(), checks.end(), count) == checks.end()) {
        continue;
      }
      const LiveKeptStats stats = live_kept_stats();
      live_kept_set(true, true);
      const bool drawn = render(count, whole);
      live_kept_set(true);
      if (!drawn || whole.size() != kept.size()) {
        throw std::runtime_error("the line drawn whole wasn't rendered");
      }
      int most = 0, differ = 0;
      for (size_t i = 0; i + 3 < kept.size(); i += 4) {
        int d = 0;
        for (size_t c = 0; c < 4; c++) {
          d = std::max(d, std::abs(int(kept[i + c]) - int(whole[i + c])));
        }
        most = std::max(most, d);
        differ += d > 0;
      }
      out.append(py::make_tuple(count, most, differ, stats.kept, stats.drawn, stats.begun));
    }
    return std::move(out);
  }, py::arg("samples"), py::arg("pixel"), py::arg("frames"), py::arg("checks"), py::arg("width"),
     py::arg("height"), py::arg("zoom"), py::arg("cx") = 0.0f, py::arg("cy") = 0.0f, py::arg("fresh") = true);
  /* Test hook: a Stroke Pen stroke on the active drawing still being drawn (samples as draw_live_dabs takes them), as
   * the viewport paints it when it is painted on the CPU: the pictures drawn, as traced_line_pictures gives them (kept
   * for traced_line_picture_pixel), and whether it was painted over the layer's lines as shown (draw_live_mixing).
   * `grow`: painted a frame at a time, every `grow` samples more, by one renderer that keeps the line's paint from frame
   * to frame (set_stream_stamps, traced_paint_memo_new), the pictures its last frame's (all the samples); `frames`: those
   * frames' sample counts, in order (one may have fewer than the one before, as a predicted end drawn back), the pictures
   * the last's. `contents`: each tile's pixels (half floats, as bytes) rather than its serial. */
  m.def("draw_live_pictures",
        [](const std::vector<std::tuple<float, float, float, double>> &samples, float pixel, int grow,
           bool contents, const std::vector<int> &frames) -> py::tuple {
    static SceneRenderer whole_renderer;
    SceneRenderer &growing = g_live_growing;
    std::vector<size_t> counts;
    for (const int count : frames) {
      counts.push_back(size_t(std::max(count, 0)));
    }
    if (counts.empty() && grow > 0) {
      for (size_t count = size_t(grow); count < samples.size(); count += size_t(grow)) {
        counts.push_back(count);
      }
      counts.push_back(samples.size());
    }
    SceneRenderer &renderer = counts.empty() ? whole_renderer : growing;
    Context &C = current_context();
    const Document &doc = *C.document;
    ToolSettings &ts = C.wm->tool_settings;
    const Layer *layer = document_active_layer(*C.document);
    if (!layer) {
      throw py::value_error("no active layer");
    }
    draw_brush_sync(ts);
    /* The line with its first `count` samples, as drawn by then. */
    const auto live_of = [&](size_t count, VectorDrawing &r_live) {
      InkStroke ink;
      ink.begin(draw_ink(ts),
                {pixel, draw_half_width(ts, ts.draw_mode, pixel), 2.0f / std::max(float(doc.height), 1.0f)});
      for (size_t i = 0; i < count && i < samples.size(); i++) {
        const auto &[x, y, pressure, time] = samples[i];
        ink.add({{x, y}, pressure, {}, time});
      }
      return count > 0 && draw_live_line(ts, ink, int(layer->drawing.shapes.size()), r_live);
    };
    painted_pictures.clear();
    const size_t last = counts.empty() ? samples.size() : counts.back();
    if (!counts.empty()) {
      /* A new stroke: nothing kept from the last call's. */
      growing.set_stream_stamps(false);
      growing.set_stream_stamps(true);
      counts.pop_back();
      for (const size_t count : counts) {
        VectorDrawing part;
        if (live_of(count, part)) {
          growing.set_drawn_from(draw_live_mixing(doc, *layer, part));
          growing.painted_lines(doc, *layer, part);
          growing.set_drawn_from(-1);
        }
      }
    }
    VectorDrawing live;
    if (!live_of(last, live)) {
      return py::make_tuple(py::list(), false);
    }
    const int drawn_from = draw_live_mixing(doc, *layer, live);
    renderer.set_drawn_from(drawn_from);
    painted_pictures = renderer.painted_lines(doc, *layer, live);
    renderer.set_drawn_from(-1);
    py::list out;
    for (const auto &picture : painted_pictures) {
      py::dict tiles;
      for (const auto &[key, tile] : picture->tiles) {
        const py::tuple at = py::make_tuple(raster_tile_x(key), raster_tile_y(key));
        if (contents) {
          tiles[at] = py::bytes(reinterpret_cast<const char *>(tile->rgba.data()),
                                tile->rgba.size() * sizeof(uint16_t));
        }
        else {
          tiles[at] = tile->serial;
        }
      }
      out.append(tiles);
    }
    return py::make_tuple(py::list(out), drawn_from >= 0);
    }, py::arg("samples"), py::arg("pixel"), py::arg("grow") = 0, py::arg("contents") = false,
        py::arg("frames") = std::vector<int>());
  /* Test hook: what a viewport shows while the Draw tool's line through `samples` ((x, y, pressure, seconds) in the
   * active layer's space, read at `pixel`) is still being drawn on the active vector layer: its canvas (the document, or
   * draw_live_line_shown's copy where the canvas draws the line itself, draw_live_on_canvas) with the live line's
   * picture laid over it (viewport_live_line_pixels), `width` by `height` pixels, `zoom` pixels per document unit
   * around (cx, cy), as render_kept places them: (premultiplied RGBA bytes, whether the canvas drew the line). */
  m.def("draw_live_view",
        [](const std::vector<std::tuple<float, float, float, double>> &samples, float pixel, int width, int height,
           float zoom, float cx, float cy) -> py::object {
    Context &C = current_context();
    const Document &doc = *C.document;
    ToolSettings &ts = C.wm->tool_settings;
    const Layer *layer = document_active_layer(*C.document);
    if (!layer) {
      throw py::value_error("no active layer");
    }
    draw_brush_sync(ts);
    InkStroke ink;
    ink.begin(draw_ink(ts), {pixel, draw_half_width(ts, ts.draw_mode, pixel), 2.0f / std::max(float(doc.height), 1.0f)});
    for (const auto &[x, y, pressure, time] : samples) {
      ink.add({{x, y}, pressure, {}, time});
    }
    const Transform2D to_pixels{zoom, 0, 0, zoom, width * 0.5f - cx * zoom, height * 0.5f - cy * zoom};
    const bool on_canvas = draw_live_on_canvas(ts);
    std::unique_ptr<Document> shown = on_canvas ? draw_live_line_shown(C, ink) : nullptr;
    std::vector<uint8_t> live;
    VectorDrawing line;
    if (!on_canvas && draw_live_line(ts, ink, int(layer->drawing.shapes.size()), line)) {
      viewport_live_line_pixels(doc, *layer, std::move(line), width, height,
                                to_pixels * layer_world_transform(doc, layer->id), live);
    }
    SceneRenderer canvas;
    std::vector<uint8_t> rgba;
    int w = 0, h = 0;
    if (canvas.render(shown ? *shown : doc, width, height, to_pixels, preferences().viewport_quality, 4) == 0 ||
        !canvas.read_pixels(rgba, &w, &h))
    {
      return py::none();
    }
    if (live.size() == rgba.size()) {
      /* Laid over as the viewport lays it (premultiplied). */
      for (size_t i = 0; i + 3 < rgba.size(); i += 4) {
        const int keep = 255 - live[i + 3];
        for (size_t c = 0; c < 4; c++) {
          rgba[i + c] = uint8_t(std::min(255, int(live[i + c]) + (int(rgba[i + c]) * keep + 127) / 255));
        }
      }
    }
    return py::make_tuple(py::bytes(reinterpret_cast<const char *>(rgba.data()), rgba.size()), on_canvas);
  }, py::arg("samples"), py::arg("pixel"), py::arg("width"), py::arg("height"), py::arg("zoom"), py::arg("cx"),
     py::arg("cy"));
  /* Test hook: how many tiles the last line painted on the CPU (traced_line_paint) painted: all of them, or with a memo
   * only those its changed stamps reach. */
  m.def("traced_line_painted_tiles", []() { return traced_line_painted_tiles(); });
  /* Test hook: how many stamps have been painted into the buffers kept of lines being drawn, a running count. */
  m.def("traced_settled_stamps", []() { return traced_settled_stamps(); });
  /* Test hook: picture `index` of the last traced_line_pictures at pixel (x, y) (the document's pixels from the layer's
   * origin), premultiplied RGBA; index -1: all of them laid over each other in order. */
  m.def("traced_line_picture_pixel", [](int index, int x, int y) {
    RasterImage all;
    const RasterImage *picture = nullptr;
    if (index == -1) {
      for (const auto &p : painted_pictures) {
        all.pixel_size = p->pixel_size;
        traced_picture_over(all, *p);
      }
      picture = &all;
    }
    else if (index >= 0 && index < int(painted_pictures.size())) {
      picture = painted_pictures[size_t(index)].get();
    }
    else {
      throw py::index_error("no picture " + std::to_string(index));
    }
    const int tx = int(std::floor(float(x) / float(RASTER_TILE))), ty = int(std::floor(float(y) / float(RASTER_TILE)));
    const auto it = picture->tiles.find(raster_tile_key(tx, ty));
    if (it == picture->tiles.end()) {
      return py::make_tuple(0.0f, 0.0f, 0.0f, 0.0f);
    }
    const size_t i = (size_t(y - ty * RASTER_TILE) * RASTER_TILE + size_t(x - tx * RASTER_TILE)) * 4;
    const auto &px = it->second->rgba;
    return py::make_tuple(raster_float(px[i]), raster_float(px[i + 1]), raster_float(px[i + 2]),
                          raster_float(px[i + 3]));
  });
  /* Test hook: the last traced_line_pictures laid over each other in order, pixels x0 to x0 + w and y0 to y0 + h (as
   * traced_line_picture_pixel counts them), each row of y from y0 up: premultiplied RGBA, 8 bits each. */
  m.def("traced_line_pictures_image", [](int x0, int y0, int w, int h) {
    if (w <= 0 || h <= 0 || int64_t(w) * int64_t(h) > (int64_t(1) << 26)) {
      throw py::value_error("no such image size");
    }
    RasterImage all;
    for (const auto &p : painted_pictures) {
      all.pixel_size = p->pixel_size;
      traced_picture_over(all, *p);
    }
    std::string out(size_t(w) * size_t(h) * 4, '\0');
    for (const auto &[key, tile] : all.tiles) {
      const int tx = raster_tile_x(key) * RASTER_TILE, ty = raster_tile_y(key) * RASTER_TILE;
      for (int y = std::max(ty, y0); y < std::min(ty + RASTER_TILE, y0 + h); y++) {
        for (int x = std::max(tx, x0); x < std::min(tx + RASTER_TILE, x0 + w); x++) {
          const size_t i = (size_t(y - ty) * RASTER_TILE + size_t(x - tx)) * 4;
          const size_t o = (size_t(y - y0) * size_t(w) + size_t(x - x0)) * 4;
          for (int c = 0; c < 4; c++) {
            out[o + size_t(c)] = char(std::clamp(int(std::lround(raster_float(tile->rgba[i + size_t(c)]) * 255.0f)), 0, 255));
          }
        }
      }
    }
    return py::bytes(out);
  });
  /* Test hook: runs the Traced stabilizer over samples ((x, y, pressure, ms) each, screen pixels): {"outputs" and, not
   * lifted, "tail": [(x, y, pressure, ms)], "windows": the window after each sample}. */
  m.def(
      "traced_stabilize",
      [](const std::vector<std::tuple<double, double, double, double>> &samples, int window, int settle, int by_speed,
         bool pen, double interval, bool lifted) {
        StabilizerSettings ss;
        ss.window = window;
        ss.settle = settle;
        ss.by_speed = by_speed;
        ss.pen = pen;
        ss.interval_ms = interval;
        TracedStabilizer st;
        st.begin(ss);
        py::list windows;
        for (const auto &[x, y, pressure, ms] : samples) {
          StabilizerSample in;
          in.x = x;
          in.y = y;
          in.pressure = pressure;
          in.time_ms = ms;
          st.push(in);
          windows.append(st.window());
        }
        if (lifted) {
          st.lift();
        }
        const auto list = [](const std::vector<StabilizerSample> &v) {
          py::list out;
          for (const StabilizerSample &o : v) {
            out.append(py::make_tuple(o.x, o.y, o.pressure, o.time_ms));
          }
          return out;
        };
        py::dict d;
        d["outputs"] = list(st.outputs());
        d["tail"] = list(st.tail());
        d["windows"] = windows;
        return d;
      },
      py::arg("samples"), py::arg("window") = 0, py::arg("settle") = 0, py::arg("by_speed") = 0, py::arg("pen") = true,
      py::arg("interval") = 0.0, py::arg("lifted") = true);
  /* Preferences' pen pressure curve for Traced brushes: [[x, y, in x, in y, out x, out y, aligned]], [] for none;
   * set, it is kept usable (or none) and saved. */
  m.def("pen_pressure_curve", []() {
    py::list out;
    for (const TimingPoint &p : preferences().pen_pressure_curve.points) {
      out.append(py::make_tuple(p.co.x, p.co.y, p.in.x, p.in.y, p.out.x, p.out.y, p.aligned));
    }
    return out;
  });
  m.def("pen_pressure_curve_set", [](const std::vector<std::vector<double>> &points) {
    TimingCurve curve;
    for (const std::vector<double> &p : points) {
      if (p.size() < 6) {
        throw py::value_error("each point is [x, y, in x, in y, out x, out y, aligned]");
      }
      TimingPoint t;
      t.co = {float(p[0]), float(p[1])};
      t.in = {float(p[2]), float(p[3])};
      t.out = {float(p[4]), float(p[5])};
      t.aligned = p.size() < 7 || p[6] != 0.0;
      curve.points.push_back(t);
    }
    brush_falloff_curve_clamp(curve);
    preferences().pen_pressure_curve = curve;
    preferences_save();
    return !curve.empty() || points.empty();
  });
  m.def("layer_points", [layer_or_raise](uint64_t id) {
    const Document &doc = *current_context().document;
    py::list result;
    for (const MeshPoint &p : layer_drawing(doc, layer_or_raise(id)).points) {
      result.append(py::make_tuple(p.pos.x, p.pos.y, p.selected));
    }
    return result;
  });
  /* Brushes: settings travel as dicts with their saved key names. */
  /* Dynamics as a dict ({"size": {"pressure": {"min", "max", "curve"}}}: brush.setting_set takes its JSON text), the dual
   * tip as a brush dict of its own or None. */
  static const std::function<py::dict(const BrushSettings &)> brush_dict = [](const BrushSettings &b) {
    py::dict d;
    /* A Custom falloff curve as brush.setting_set takes it. */
    const auto value = [](const auto &v) -> py::object {
      using T = std::decay_t<decltype(v)>;
      if constexpr (std::is_same_v<T, TimingCurve>) {
        return py::str(brush_falloff_curve_string(v));
      }
      else if constexpr (std::is_same_v<T, BrushDynamicsSet>) {
        return py::module_::import("json").attr("loads")(brush_dynamics_to_json(v));
      }
      else if constexpr (std::is_same_v<T, BrushDual>) {
        /* As saved: no layers above the base none, one a dict, more a list. */
        if (v.tip.size() <= 1) {
          return v.tip.empty() ? py::object(py::none()) : py::object(brush_dict(v.tip[0]));
        }
        py::list layers;
        for (const BrushSettings &tip : v.tip) {
          layers.append(brush_dict(tip));
        }
        return py::object(layers);
      }
      else {
        return py::cast(v);
      }
    };
#define OANIM_BRUSH_DICT(type, field, key) d[key] = value(b.field);
    OANIM_BRUSH_SETTINGS(OANIM_BRUSH_DICT)
#undef OANIM_BRUSH_DICT
    /* The mark a saved brush carries, so a dict written into a file opens as the Traced brush it is (one without it
     * was saved for the Fitted engine and is converted). */
    d["engine"] = BRUSH_ENGINE_EDGE_APART;
    return d;
  };
  const auto brush_to_dict = [](const BrushSettings &b) { return brush_dict(b); };
  m.def("brushes", []() {
    py::list result;
    for (const Brush &brush : brushes()) {
      py::dict d;
      d["name"] = brush.name;
      d["images"] = int(brush.files.size());
      /* Its pictures' file names in the order its stamps take them. */
      py::list files;
      for (const std::string &f : brush.files) {
        files.append(f.substr(f.find_last_of("/\\") == std::string::npos ? 0 : f.find_last_of("/\\") + 1));
      }
      d["files"] = files;
      result.append(d);
    }
    return result;
  });
  m.def("brush_presets", [brush_to_dict](bool library) {
    py::list result;
    const std::vector<BrushPreset> &presets = library ? library_brush_presets()
                                                      : current_context().document->brush_presets;
    for (const BrushPreset &p : presets) {
      py::dict d;
      d["name"] = p.name;
      d["brush"] = brush_to_dict(p.settings);
      d["shape"] = p.settings.name;
      d["shape_missing"] = !p.settings.name.empty() && !brush_find(p.settings.name);
      d["shape_images"] = int(p.shape_data.size());
      d["group"] = p.group;
      d["builtin"] = p.builtin;
      d["author"] = p.author;
      d["licence"] = brush_licence_of(p);
      d["imported"] = p.imported.empty() ? py::object(py::none())
                                         : py::module_::import("json").attr("loads")(p.imported);
      result.append(d);
    }
    return result;
  });
  /* A brush file as brush.import_file reads it (tests): its name, maker, licence, notes, and each brush with how it
   * stands to the library ("new", "same", "name used") and whether its preview finds every picture it draws with. Raises
   * what the person would be told when it can't be read. */
  m.def("brush_pack_read", [brush_to_dict](const std::string &path) {
    BrushPack pack;
    std::string error;
    if (!brush_pack_read(path, pack, &error)) {
      throw py::value_error(error);
    }
    static const char *const kinds[] = {"pack", "brush", "project", "other"};
    static const char *const matches[] = {"new", "same", "name used"};
    py::dict d;
    d["kind"] = kinds[int(pack.kind)];
    d["name"] = pack.name;
    d["author"] = pack.author;
    d["licence"] = pack.licence;
    d["notes"] = pack.notes;
    py::dict tips, papers;
    for (const PackTip &t : pack.tips) {
      tips[py::str(t.name)] = int(t.pictures.size());
    }
    for (const PackPaper &p : pack.papers) {
      papers[py::str(p.name)] = int(p.picture->size());
    }
    d["tips"] = tips;
    d["papers"] = papers;
    brush_pack_guests_set(pack);
    py::list brushes;
    for (const PackBrush &b : pack.brushes) {
      py::dict bd;
      bd["name"] = b.name;
      bd["author"] = b.author;
      bd["licence"] = b.licence;
      bd["group"] = brush_pack_group(pack, b);
      bd["brush"] = brush_to_dict(b.settings);
      std::string there;
      bd["match"] = matches[int(brush_pack_match(pack, b, &there))];
      bd["there"] = there;
      const BrushSettings shown = brush_pack_guest_settings(pack, b.settings);
      const Brush *tip = brush_find(shown.name);
      bd["preview"] = (shown.name.empty() || (tip && !brush_tip_images(*tip, shown).empty())) &&
                      (shown.grain_name.empty() || grain_image(shown.grain_name) != nullptr);
      brushes.append(bd);
    }
    d["brushes"] = brushes;
    brush_pack_guests_set({});
    return d;
  });
  m.def("brush_name_for_file", [](const std::string &name) { return brush_name_for_file(name, "Brush"); });
  /* The brush sharing window open ("export", "import", "project" or ""), what a drag says by the pointer, and closing
   * them (tests). */
  m.def("brush_pack_window", []() { return brush_pack_window_shown(); });
  m.def("brush_drag_text", []() { return brush_drag_text(); });
  m.def("brush_pack_windows_close", []() { brush_pack_windows_close(); });
  /* The name and licence brushes are shared under (Preferences); None leaves one as it is. */
  m.def(
      "brush_sharing_set",
      [](py::object author, py::object licence) {
        if (!author.is_none()) {
          preferences().brush_author = author.cast<std::string>();
        }
        if (!licence.is_none()) {
          preferences().brush_licence = licence.cast<std::string>();
        }
      },
      py::arg("author") = py::none(), py::arg("licence") = py::none());
  m.def("banner_link", []() {
    const BannerReport &r = banner_report();
    return py::make_tuple(r.message, r.link, r.link_operator);
  });
  m.def("brush_categories", []() { return library_brush_categories(); });
  m.def("brush_project_groups", []() { return current_context().document->brush_groups; });
  /* An importer of other programs' brush files (assets/brush_import.hh): `read(path)` returns {"brushes": [{"name",
   * "category", "brush" (a preset's settings), "shape_files", "shape_data" (PNG bytes), "grains" ([{"name", "png"}]),
   * "imported" (the source settings)}], "notes": [...], "pressure_curve" (a pen pressure curve's points, optional)},
   * or raises when the file can't be read. */
  m.def(
      "brush_importer_register",
      [](const std::string &label, const std::vector<std::string> &extensions, py::object read) {
        BrushImporter importer;
        importer.label = label;
        for (std::string ext : extensions) {
          std::transform(ext.begin(), ext.end(), ext.begin(), [](unsigned char c) { return char(std::tolower(c)); });
          importer.extensions.push_back(ext.starts_with(".") ? ext.substr(1) : ext);
        }
        importer.read = [read](const std::string &path) {
          BrushImportResult result;
          g_python_runs++;
          try {
            const py::object dumps = py::module_::import("json").attr("dumps");
            const py::dict got = read(path).cast<py::dict>();
            /* A file the reader refuses says why in one line; a traceback is kept for its bugs. */
            if (got.contains("error")) {
              result.error = py::str(got["error"]).cast<std::string>();
              return result;
            }
            if (got.contains("notes")) {
              for (const py::handle note : got["notes"]) {
                result.notes.push_back(py::str(note).cast<std::string>());
              }
            }
            if (got.contains("pressure_curve") && !got["pressure_curve"].is_none()) {
              result.pressure_curve = got["pressure_curve"].cast<std::vector<std::vector<double>>>();
            }
            if (got.contains("brushes")) {
              for (const py::handle b : got["brushes"]) {
                const py::dict brush = b.cast<py::dict>();
                ImportedBrush ib;
                ib.name = brush["name"].cast<std::string>();
                ib.category = brush.contains("category") ? brush["category"].cast<std::string>() : std::string();
                ib.settings_json = dumps(brush["brush"]).cast<std::string>();
                if (brush.contains("dual_shape_files")) {
                  ib.dual_shape_files = brush["dual_shape_files"].cast<std::vector<std::string>>();
                  for (const py::handle data : brush["dual_shape_data"]) {
                    ib.dual_shape_data.push_back(data.cast<py::bytes>().cast<std::string>());
                  }
                }
                if (brush.contains("shape_files")) {
                  ib.shape_files = brush["shape_files"].cast<std::vector<std::string>>();
                  for (const py::handle data : brush["shape_data"]) {
                    ib.shape_data.push_back(data.cast<py::bytes>().cast<std::string>());
                  }
                }
                if (brush.contains("grains")) {
                  for (const py::handle g : brush["grains"]) {
                    const py::dict grain = g.cast<py::dict>();
                    ib.grains.push_back({grain["name"].cast<std::string>(), grain["png"].cast<py::bytes>().cast<std::string>()});
                  }
                }
                if (brush.contains("imported")) {
                  ib.imported_json = dumps(brush["imported"]).cast<std::string>();
                }
                result.brushes.push_back(std::move(ib));
              }
            }
          }
          catch (py::error_already_set &error) {
            result.error = format_exception(error);
          }
          catch (const std::exception &error) {
            result.error = error.what();
          }
          return result;
        };
        brush_importer_add(std::move(importer));
      },
      py::arg("label"), py::arg("extensions"), py::arg("read"));
  m.def("grains", []() {
    py::list names;
    for (const Grain &g : grains()) {
      names.append(g.name);
    }
    return names;
  });
  m.def("asset_library", []() { return preferences().asset_library; });
  m.def("drivers", []() {
    Document &doc = *current_context().document;
    const auto ref_dict = [](const DriverRef &r) {
      py::dict d;
      d["layer"] = r.layer;
      d["path"] = r.path;
      d["component"] = r.component;
      return d;
    };
    static const char *const TYPES[] = {"EXPRESSION", "AVERAGE", "SUM", "MIN", "MAX"};
    py::list result;
    for (const Driver &drv : doc.drivers) {
      py::dict d;
      d["target"] = ref_dict(drv.target);
      d["label"] = driver_ref_label(doc, drv.target);
      d["type"] = TYPES[int(drv.type)];
      d["expression"] = drv.expression;
      py::list vars;
      for (const DriverVar &v : drv.vars) {
        py::dict vd;
        vd["name"] = v.name;
        vd["source"] = ref_dict(v.source);
        vars.append(vd);
      }
      d["vars"] = vars;
      d["remap"] = drv.remap;
      d["from"] = py::make_tuple(drv.from_min, drv.from_max);
      d["to"] = py::make_tuple(drv.to_min, drv.to_max);
      d["clamp"] = drv.clamp;
      d["two_way"] = drv.two_way;
      d["factor"] = drv.flip ? -drv.factor : drv.factor;
      d["error"] = drv.error;
      float value = 0.0f;
      d["value"] = driver_ref_read(doc, drv.target, &value) ? py::object(py::float_(value)) : py::object(py::none());
      result.append(d);
    }
    return result;
  });
  /* What was last copied (layers, shapes, a pose), as text; given one, that is put there instead. */
  m.def("copied_text", [](py::object text) {
    if (!text.is_none()) {
      clipboard_text_set(text.cast<std::string>());
    }
    return clipboard_text();
  }, py::arg("text") = py::none());
  m.def("driver_clipboard_size", []() { return int(driver_clipboard().size()); });
  m.def("layer_shape_brush", [layer_or_raise, brush_to_dict](uint64_t id, int index) {
    const VectorDrawing &drawing = layer_drawing(*current_context().document, layer_or_raise(id));
    if (index < 0 || index >= int(drawing.shapes.size())) {
      throw py::index_error("no shape " + std::to_string(index));
    }
    return brush_to_dict(drawing.shapes[index].style.brush);
  });
  /* How many dabs a brush lays along a straight line (for checking spacing). */
  m.def("brush_dab_count", [](const std::string &name, float length, float width) {
    const Brush *brush = brush_find(name);
    if (!brush) {
      throw py::value_error("no brush named '" + name + "'");
    }
    VectorDrawing line;
    Curve curve;
    for (const float x : {0.0f, length}) {
      curve.points.push_back(CurvePoint{drawing_add_point(line, {x, 0.0f})});
    }
    line.curves.push_back(curve);
    Shape shape;
    shape.has_fill = false;
    shape.style.brush = brush->defaults;
    brush_tip_required(shape.style.brush);
    shape.style.line_width = width;
    shape.edges.push_back({0, 0});
    line.shapes.push_back(shape);
    BrushDabs dabs;
    traced_line_dabs(line, line.shapes[0], nullptr, nullptr, shape.style.brush, Color{0, 0, 0, 1},
                     Color{1, 1, 1, 1}, 2.0f / 1080.0f, 1, false, dabs);
    return dabs.count;
  });
  /* A brushed shape's dabs on the frame shown, as drawn: [(x, y, alpha), ...] in layer space, laid in pixels of `pixel`
   * layer units (0: the document's), as a render at that zoom lays them. */
  m.def("layer_shape_dabs", [layer_or_raise](uint64_t id, int index, float pixel) {
    const Document &doc = *current_context().document;
    const Layer &layer = layer_or_raise(id);
    const VectorDrawing drawing = layer_has_modifier_effect(doc, layer, false) ? layer_evaluated_drawing(doc, layer, false)
                                                                               : layer_drawing(doc, layer);
    const VectorDrawing setup = layer_setup_drawing_placed(doc, layer, false);
    if (index < 0 || index >= int(drawing.shapes.size())) {
      throw py::index_error("no shape " + std::to_string(index));
    }
    const Shape &shape = drawing.shapes[index];
    const Brush *brush = brush_find(shape.style.brush.name);
    if (!brush) {
      throw py::value_error("shape " + std::to_string(index) + " has no brush from the library");
    }
    const bool same = setup.shapes.size() == drawing.shapes.size();
    BrushDabs dabs;
    traced_line_dabs(drawing, shape, same ? &setup : nullptr, same ? &setup.shapes[size_t(index)] : nullptr,
                     shape.style.brush, shape.style.line, shape.style.sub,
                     pixel > 0.0f ? pixel : 2.0f / std::max(float(doc.height), 1.0f),
                     traced_line_seed(shape, layer.id, index), false, dabs);
    py::list result;
    for (int i = 0; i < dabs.count; i++) {
      result.append(py::make_tuple(dabs.centers[i].x, dabs.centers[i].y, dabs.alphas[i]));
    }
    return result;
  }, py::arg("id"), py::arg("index"), py::arg("pixel") = 0.0f);
  /* Whether a frame's UI may have changed what nobody said, so every layer is drawn again (editors/editors.hh). */
  m.def("ui_changes_unknown", &ui_changes_unknown, py::arg("item_active"), py::arg("mouse_down"),
        py::arg("modal_running"), py::arg("precise"), py::arg("navigating"), py::arg("stroke"));
  /* Whether the viewport reads its canvas back for the overlays' colours (editors/overlay_contrast.hh). */
  m.def("canvas_read_due", &canvas_read_due);
  /* The Draw shelf's tiles a frame draws (editors/draw_tile.hh): (first, end). */
  m.def("draw_shelf_tiles_seen", [](int count, int per_row, float row_height, float scrolled, float view_height) {
    const ShelfTiles r = shelf_tiles_seen(count, per_row, row_height, scrolled, view_height);
    return py::make_tuple(r.first, r.end);
  });
  /* Traced lines laid since the start (traced_line_counts): all, those kept whole, those laid on from a memo, and the
   * pieces laid. */
  m.def("traced_line_counts", []() {
    const TracedLineCounts c = traced_line_counts();
    py::dict d;
    d["laid"] = c.laid;
    d["kept"] = c.kept;
    d["resumed"] = c.resumed;
    d["pieces"] = c.pieces;
    d["kept_bytes"] = c.kept_bytes;
    return d;
  });
  /* Test hook: a picture begun, the stamps kept held to `most` bytes (traced_lines_redraw_begin). */
  m.def("traced_lines_redraw", [](int64_t most) { traced_lines_redraw_begin(most); });
  /* A Stroke Pen stroke on the active drawing still being drawn, its first `upto` samples (x, y, pressure, seconds; layer
   * space) in, as the viewport draws it with its brush (draw_live_line): its dabs [(x, y, alpha, size), ...], layer
   * space, or None when it is drawn solid. grow: laid on from the call before's stamps, as the viewport lays a line being drawn;
   * carried: laid on its setup line and carried onto the line shown, as the viewport's are; mirror: its Mirror X
   * image's, as shown beside it while it is drawn. */
  m.def("draw_live_dabs", [](const std::vector<std::tuple<float, float, float, double>> &samples, float pixel,
                             int upto, bool grow, bool carried, bool mirror) -> py::object {
    Context &C = current_context();
    Document &doc = *C.document;
    ToolSettings &ts = C.wm->tool_settings;
    const Layer *layer = document_active_layer(doc);
    if (!layer) {
      throw py::value_error("no active layer");
    }
    InkStroke ink;
    draw_brush_sync(ts);
    ink.begin(draw_ink(ts), {pixel, draw_half_width(ts, ts.draw_mode, pixel), 2.0f / std::max(float(doc.height), 1.0f)});
    const int n = std::clamp(upto, 0, int(samples.size()));
    for (int i = 0; i < n; i++) {
      const auto &[x, y, pressure, time] = samples[size_t(i)];
      ink.add({{x, y}, pressure, {}, time});
    }
    VectorDrawing live;
    if (n == 0 || !draw_live_line(ts, ink, int(layer->drawing.shapes.size()), live)) {
      return py::none();
    }
    if (mirror) {
      Transform2D image;
      if (!layer_mirror_line_to(doc, *layer, image)) {
        throw py::value_error("the layer has no Mirror X");
      }
      drawing_shape_mirror_add(live, int(live.shapes.size()) - 1, image);
    }
    const Shape &shape = live.shapes.back();
    const VectorDrawing setup = carried ? drawing_setup_pose(live) : VectorDrawing();
    BrushDabs dabs;
    /* grow: laid on from the call before's stamps, as the viewport lays a line being drawn (set_stream_stamps). */
    static const std::shared_ptr<TracedLineMemo> memo = traced_line_memo_new();
    traced_paper_frame_set(float(doc.width) / float(std::max(doc.height, 1)), 2.0f / float(std::max(doc.height, 1)));
    /* As the viewport stamps it: its dabs' middles, each with its cap times the line's opacity and half its quad's
     * diagonal (its size). */
    traced_line_dabs(live, shape, carried ? &setup : nullptr, carried ? &setup.shapes.back() : nullptr, shape.style.brush,
                     shape.style.line, shape.style.sub, 2.0f / std::max(float(doc.height), 1.0f),
                     traced_line_seed(shape, layer->id, int(live.shapes.size()) - 1), false, dabs,
                     nullptr, nullptr, grow ? memo.get() : nullptr);
    py::list result;
    for (const std::vector<BrushVertex> &list : dabs.per_image) {
      for (size_t v = 0; v + 5 < list.size(); v += 6) {
        result.append(py::make_tuple((list[v].x + list[v + 2].x) * 0.5f, (list[v].y + list[v + 2].y) * 0.5f, list[v].a,
                                     0.5f * std::hypot(list[v + 2].x - list[v].x, list[v + 2].y - list[v].y)));
      }
    }
    return result;
  },
        py::arg("samples"), py::arg("pixel"), py::arg("upto"), py::arg("grow") = false, py::arg("carried") = false,
        py::arg("mirror") = false);
  /* Raster layers (data/raster.hh): a pixel's colour (premultiplied) at a place in the layer's space; its tiles; and
   * its picture's settings and size. */
  m.def("layer_raster_pixel", [layer_or_raise](uint64_t id, float x, float y) {
    const Color c = raster_pixel(layer_or_raise(id).raster, {x, y});
    return py::make_tuple(c.r, c.g, c.b, c.a);
  });
  /* Test hook: fills pixels [x0, x1) x [y0, y1) of a raster layer (pixel numbers, rows up) with a colour (straight
   * alpha), with no undo step. */
  m.def("layer_raster_fill", [layer_or_raise](uint64_t id, int64_t x0, int64_t y0, int64_t x1, int64_t y1, float r,
                                               float g, float b, float a) {
    Layer &layer = layer_or_raise(id);
    if (x1 - x0 > 1 << 14 || y1 - y0 > 1 << 14) {
      throw py::value_error("too big");
    }
    const auto tile = [](int64_t p) { return int(std::floor(double(p) / RASTER_TILE)); };
    std::vector<float> px(size_t(RASTER_TILE) * RASTER_TILE * 4);
    for (int ty = tile(y0); ty <= tile(y1 - 1); ty++) {
      for (int tx = tile(x0); tx <= tile(x1 - 1); tx++) {
        const int64_t key = raster_tile_key(tx, ty);
        const auto it = layer.raster.tiles.find(key);
        if (it != layer.raster.tiles.end() && it->second) {
          raster_tile_floats(*it->second, px.data());
        }
        else {
          std::fill(px.begin(), px.end(), 0.0f);
        }
        for (int y = 0; y < RASTER_TILE; y++) {
          for (int x = 0; x < RASTER_TILE; x++) {
            const int64_t cx = int64_t(tx) * RASTER_TILE + x, cy = int64_t(ty) * RASTER_TILE + y;
            if (cx < x0 || cx >= x1 || cy < y0 || cy >= y1) {
              continue;
            }
            float *o = &px[(size_t(y) * RASTER_TILE + size_t(x)) * 4];
            o[0] = r * a;
            o[1] = g * a;
            o[2] = b * a;
            o[3] = a;
          }
        }
        RasterTilePtr made = raster_tile_make(px.data());
        if (made) {
          layer.raster.tiles[key] = std::move(made);
        }
        else {
          layer.raster.tiles.erase(key);
        }
      }
    }
    layer_touch(layer);
    current_context().undo->mark_changed();
  });
  /* The raster selection (data/raster_mask.hh): how much of the document's pixel (x, y) is selected, 0 to 255 (its
   * pixels counted from the frame's top left, rows down); what is past its window, its window and how many of the
   * window's pixels are selected (none: nothing selected); and the Select tool's settings on a raster layer. */
  m.def("raster_selection_at", [](int64_t x, int64_t y) {
    const Document &doc = *current_context().document;
    const RasterMaskPtr &mask = doc.raster_selection;
    return mask ? int(mask->at(x - doc.width / 2, int64_t(doc.height / 2) - 1 - y)) : 0;
  });
  m.def("raster_selection", []() -> py::object {
    const Document &doc = *current_context().document;
    const RasterMaskPtr &mask = doc.raster_selection;
    if (!mask) {
      return py::none();
    }
    py::dict d;
    d["outside"] = int(mask->outside);
    d["x"] = mask->x0 + doc.width / 2;
    d["y"] = doc.height / 2 - mask->y0 - mask->h;
    d["width"] = mask->w;
    d["height"] = mask->h;
    d["count"] = raster_mask_count(mask);
    d["serial"] = mask->serial;
    return d;
  });
  m.def("raster_select_settings", []() {
    const ToolSettings &ts = current_context().wm->tool_settings;
    static const char *const kinds[] = {"BOX", "LASSO", "WAND"};
    static const char *const samples[] = {"ACTIVE", "ALL", "LINE_ART"};
    py::dict d;
    d["kind"] = kinds[int(ts.raster_select)];
    d["mode"] = raster_mode_identifier(ts.raster_mode);
    d["circle"] = ts.raster_circle;
    d["tolerance"] = ts.raster_wand.tolerance;
    d["expand"] = ts.raster_wand.expand;
    d["contiguous"] = ts.raster_wand.contiguous;
    d["antialias"] = ts.raster_wand.antialias;
    d["sample"] = samples[int(ts.raster_wand.sample)];
    return d;
  });
  m.def("layer_raster_tiles", [layer_or_raise](uint64_t id) {
    py::list out;
    for (const auto &[key, tile] : layer_or_raise(id).raster.tiles) {
      out.append(py::make_tuple(raster_tile_x(key), raster_tile_y(key), tile->serial));
    }
    return out;
  });
  m.def("layer_raster_info", [layer_or_raise](uint64_t id) {
    const Document &doc = *current_context().document;
    const Layer &layer = layer_or_raise(id);
    py::dict d;
    d["pixel_size"] = layer.raster.pixel_size;
    d["resolution"] = raster_resolution(doc, layer.raster);
    d["camera_resolution"] = raster_camera_resolution(doc, layer);
    d["bytes"] = raster_bytes(layer.raster);
    d["strokes"] = layer.raster.strokes;
    d["show_tiles"] = layer.raster.show_tiles;
    return d;
  });
  /* A drawn shape's stamps as the renderer lays them out (traced_line_dabs, in the document's pixels): [(cx, cy, x0, y0,
   * gx, gy, gd), ...] each stamp's middle and its first corner (layer space, which a stamp's turn moves) and that
   * corner's grain place and depth. Empty for a solid line. */
  m.def("shape_dabs", [layer_or_raise](uint64_t id, int shape_index) {
    const Document &doc = *current_context().document;
    const Layer &layer = layer_or_raise(id);
    const VectorDrawing &drawing = layer_drawing(doc, layer);
    if (shape_index < 0 || shape_index >= int(drawing.shapes.size())) {
      throw py::index_error("no such shape");
    }
    const Shape &shape = drawing.shapes[size_t(shape_index)];
    py::list result;
    const Brush *brush = brush_find(shape.style.brush.name);
    if (!brush) {
      return result;
    }
    BrushDabs dabs;
    traced_line_dabs(drawing, shape, nullptr, nullptr, shape.style.brush, shape.style.line, shape.style.sub,
                     2.0f / std::max(float(doc.height), 1.0f),
                     traced_line_seed(shape, layer.id, shape_index), false, dabs);
    for (size_t image = 0; image < dabs.per_image.size(); image++) {
      const std::vector<BrushVertex> &list = dabs.per_image[image];
      for (size_t i = 0; i + 6 <= list.size(); i += 6) {
        float2 c(0.0f, 0.0f);
        for (size_t k = 0; k < 6; k++) {
          c += float2(list[i + k].x, list[i + k].y) / 6.0f;
        }
        const BrushVertex &v = list[i];
        /* Then its colour (premultiplied), which image, its flips (the top left corner's u and v), and its half
         * sizes along and across (tl to tr, tl to bl). */
        const BrushVertex &tr = list[i + 1], &bl = list[i + 5];
        const float hx = 0.5f * std::hypot(tr.x - v.x, tr.y - v.y), hy = 0.5f * std::hypot(bl.x - v.x, bl.y - v.y);
        py::tuple t = py::make_tuple(c.x, c.y, v.x, v.y, v.gx, v.gy, v.gd, v.strength, v.bleed, v.r, v.g, v.b, v.a,
                                     int(image), v.u, v.v, hx, hy);
        result.append(t);
      }
    }
    return result;
  });
  /* The pose library (ops/pose_library.hh): every pose kept in the file, [{id, name, collection, bones, points,
   * layers}]: its collection's name ("" for none), the bones' names saved, how many points, the layers' names. */
  /* The square a pose's thumbnail shows (middle x, y and side, document space), or None. */
  m.def("pose_thumbnail_frame", [](uint64_t id) {
    const Document &doc = *current_context().document;
    const PoseAsset *pose = pose_asset_find(doc, id);
    Document posed;
    float2 lo, hi, center;
    float side = 0.0f;
    std::vector<uint64_t> layers;
    if (!pose || !pose_posed_copy(doc, *pose, posed, &lo, &hi, &layers)) {
      return py::object(py::none());
    }
    pose_thumbnail_square(lo, hi, &center, &side);
    return py::object(py::make_tuple(center.x, center.y, side));
  });
  m.def("poses", [] {
    const Document &doc = *current_context().document;
    py::list out;
    for (const PoseAsset &p : doc.poses) {
      py::dict d;
      d["id"] = p.id;
      d["name"] = p.name;
      d["collection"] = collection_find(doc, p.collection) ? collection_name(doc, p.collection) : std::string();
      d["collection_id"] = p.collection;
      d["frame_points"] = p.frame_points.size();
      py::list bones, layers;
      int points = 0;
      const nlohmann::ordered_json j = nlohmann::ordered_json::parse(p.pose, nullptr, false);
      if (j.is_object() && j.contains("layers") && j["layers"].is_array()) {
        for (const auto &lj : j["layers"]) {
          layers.append(lj.value("name", std::string()));
          if (lj.contains("bones")) {
            for (const auto &bj : lj["bones"]) {
              bones.append(bj.value("name", std::string()));
            }
          }
          if (lj.contains("points")) {
            points += int(lj["points"].size());
          }
        }
      }
      d["bones"] = bones;
      d["points"] = points;
      d["layers"] = layers;
      out.append(d);
    }
    return out;
  });
  /* The Asset Shelf's Poses rows as it would show them now: [(collection name, [pose ids])] ("Unsorted" for poses whose
   * collection is gone), `search` as typed in its search field, `pinned` the collections pinned one by one (0
   * Unsorted). */
  m.def(
      "pose_shelf_rows",
      [](const std::string &search, const std::vector<uint64_t> &pinned) {
        py::list out;
        for (const PoseShelfRow &row : pose_shelf_rows(current_context(), search, pinned)) {
          py::list ids;
          for (const uint64_t id : row.poses) {
            ids.append(id);
          }
          out.append(py::make_tuple(row.name, ids));
        }
        return out;
      },
      py::arg("search") = "", py::arg("pinned") = std::vector<uint64_t>{});
  /* The Asset Shelf's Switches rows in Context as it would show them now (switch ids), `pins` pinned one by one. */
  m.def(
      "switch_shelf_rows",
      [](const std::vector<uint64_t> &pins) { return switch_shelf_rows(*current_context().document, pins); },
      py::arg("pins") = std::vector<uint64_t>{});
  /* A pinned Switches card dragged onto another: the pins after `id` is dropped before `onto` (after it with `after`). */
  m.def(
      "shelf_pin_move",
      [](std::vector<uint64_t> pins, uint64_t id, uint64_t onto, bool after) {
        shelf_pin_move(pins, id, onto, after);
        return pins;
      },
      py::arg("pins"), py::arg("id"), py::arg("onto"), py::arg("after") = false);
  m.def(
      "layers_clip_state",
      [](const std::vector<uint64_t> &ids) {
        const Document &doc = *current_context().document;
        std::vector<const Layer *> layers;
        for (const Layer *l : document_layers_flat(doc)) {
          if (std::find(ids.begin(), ids.end(), l->id) != ids.end()) {
            layers.push_back(l);
          }
        }
        const ClipState state = layers_clip_state(doc, layers);
        return py::make_tuple(state.can, state.on);
      },
      "Clip to Below in the menus for these layers: (not greyed, ticked)");
  /* The Layers editor's rows (layer names, top first) with Only Shown Switch Layers `only_shown`, `all` the switches
   * shown whole; with `hidden=<switch id>` instead, the names that switch's row counts as left out. */
  m.def(
      "layers_editor_rows",
      [](bool only_shown, const std::vector<uint64_t> &all, uint64_t hidden) {
        Document &doc = *current_context().document;
        std::vector<std::string> names;
        if (hidden) {
          if (const Layer *sw = layer_find(doc, hidden)) {
            for (const Layer *l : layers_switch_hidden(doc, *sw, only_shown, all)) {
              names.push_back(l->name);
            }
          }
          return names;
        }
        std::vector<Layer *> rows;
        layers_editor_rows(doc, only_shown, all, rows);
        for (const Layer *l : rows) {
          names.push_back(l->name);
        }
        return names;
      },
      py::arg("only_shown") = false, py::arg("all") = std::vector<uint64_t>{}, py::arg("hidden") = 0);
  m.def("layer_shape_stroke", [layer_or_raise](uint64_t id, int index) {
    const Document &doc = *current_context().document;
    const VectorDrawing &drawing = layer_drawing(doc, layer_or_raise(id));
    if (index < 0 || index >= int(drawing.shapes.size())) {
      throw py::index_error("no shape " + std::to_string(index));
    }
    const Shape &shape = drawing.shapes[index];
    std::vector<float2> outline;
    std::vector<float> radii, opacity;
    std::vector<bool> visible;
    std::vector<StrokeJoin> joins;
    bool closed = false;
    shape_outline(drawing, shape, 12, outline, &radii, &closed, &visible, &joins, 0.0f, &opacity);
    for (float &r : radii) {
      r = std::max(r * shape.style.line_width * 0.5f, 0.0f);
    }
    std::vector<Vertex> vertices;
    line_runs(outline, radii, visible, joins, closed, nullptr, Transform2D(),
              [&](const std::vector<float2> &pts, const std::vector<float> &half, bool is_closed,
                  const std::vector<StrokeJoin> &run_joins, const std::vector<float> &run_opacity) {
                tessellate_stroke(pts, half, is_closed, shape.style.line, 0.0f, vertices, &run_joins,
                                  run_opacity.empty() ? nullptr : &run_opacity);
              },
              &opacity);
    py::list result;
    for (const Vertex &v : vertices) {
      result.append(py::make_tuple(v.x, v.y, float(v.rgba >> 24) / 255.0f));
    }
    return result;
  });
  /* Handles: [(type, (in x, y), (out x, y)), ...] for one curve, in layer space. */
  m.def("layer_curve_handles", [layer_or_raise](uint64_t id, int curve_index) {
    const VectorDrawing &drawing = layer_drawing(*current_context().document, layer_or_raise(id));
    if (curve_index < 0 || curve_index >= int(drawing.curves.size())) {
      throw py::index_error("no curve " + std::to_string(curve_index));
    }
    const Curve &curve = drawing.curves[curve_index];
    py::list result;
    for (int i = 0; i < int(curve.points.size()); i++) {
      const float2 in = curve_handle(drawing, curve, i, true), out = curve_handle(drawing, curve, i, false);
      result.append(py::make_tuple(curve.points[i].aligned ? "ALIGNED" : "FREE", py::make_tuple(in.x, in.y),
                                   py::make_tuple(out.x, out.y)));
    }
    return result;
  });
  /* A curve's handles after the modifiers (layer space), as layer_curve_handles: `shown`, as the viewport shows
   * them while editing (a deform's segments each as one Bezier, without the points Precision adds). */
  m.def(
      "layer_evaluated_handles",
      [layer_or_raise](uint64_t id, int curve_index, bool shown) {
        Document &doc = *current_context().document;
        animation_sync(doc);
        std::optional<VectorDeformWireScope> wire;
        if (shown) {
          wire.emplace();
        }
        const VectorDrawing drawing = layer_evaluated_drawing(doc, layer_or_raise(id), false);
        if (curve_index < 0 || curve_index >= int(drawing.curves.size())) {
          throw py::index_error("no curve " + std::to_string(curve_index));
        }
        const Curve &curve = drawing.curves[curve_index];
        py::list result;
        for (int i = 0; i < int(curve.points.size()); i++) {
          const float2 in = curve_handle(drawing, curve, i, true), out = curve_handle(drawing, curve, i, false);
          result.append(py::make_tuple(curve.points[i].aligned ? "ALIGNED" : "FREE", py::make_tuple(in.x, in.y),
                                       py::make_tuple(out.x, out.y)));
        }
        return result;
      },
      py::arg("id"), py::arg("curve"), py::arg("shown") = false);
  /* Drags one handle to a layer-space position, as in the viewport. */
  m.def("layer_move_handle", [layer_or_raise](uint64_t id, int curve_index, int index, const std::string &side,
                                              std::pair<float, float> pos) {
    Layer &layer = layer_or_raise(id);
    if (layer.is_reference() && !layer.reference.edit_points) {
      throw py::value_error("This copy's points are locked (reference_set edit_points=1 unlocks them)");
    }
    VectorDrawing &drawing = layer.drawing;
    if (curve_index < 0 || curve_index >= int(drawing.curves.size()) || index < 0 ||
        index >= int(drawing.curves[curve_index].points.size())) {
      throw py::index_error("no such curve point");
    }
    if (side != "IN" && side != "OUT") {
      throw py::value_error("side must be 'IN' or 'OUT'");
    }
    curve_point_move_handle(drawing, drawing.curves[curve_index], index, side == "IN", {pos.first, pos.second});
    current_context().undo->mark_changed();
  });
  m.def("camera_to_frame", [](float x, float y) {
    const float2 p = camera_to_frame(*current_context().document).apply({x, y});
    return py::make_tuple(p.x, p.y);
  });
  m.def("layer_is_selected", [layer_or_raise](uint64_t id) { return layer_or_raise(id).selected; });
  m.def("layer_set_selected", [layer_or_raise](uint64_t id, bool selected) {
    layer_or_raise(id).selected = selected;
    current_context().undo->mark_changed();
  });
  m.def("layer_select_handle", [layer_or_raise](uint64_t id, int curve_index, int index, const std::string &side) {
    VectorDrawing &drawing = layer_or_raise(id).drawing;
    if (curve_index < 0 || curve_index >= int(drawing.curves.size()) || index < 0 ||
        index >= int(drawing.curves[curve_index].points.size())) {
      throw py::index_error("no such curve point");
    }
    CurvePoint &cp = drawing.curves[curve_index].points[index];
    (side == "IN" ? cp.select_in : cp.select_out) = true;
  });
  /* Keys. A channel is named by its path ("position", "points[3].pos", ...). */
  const auto channel_or_raise = [layer_or_raise](uint64_t id, const std::string &path) {
    ChannelRef ref;
    if (!layer_channel(layer_or_raise(id), path, &ref)) {
      throw py::key_error("no animated channel '" + path + "' on this layer");
    }
    return ref;
  };
  /* Whether new position keys are corners (Use Handles off): tests of path handles from before corners turn it off. */
  m.def("new_keys_corners_set", [](bool on) { new_keys_corners() = on; });
  /* A shape's colour is four channels keyed together: asked for whole ("shapes[0].fill_color") or by one of them. */
  const auto color_shape_or_raise = [layer_or_raise](uint64_t id, const std::string &path) {
    const Shape *shape = layer_color_shape(layer_or_raise(id), path);
    if (!shape) {
      throw py::key_error("no shape for '" + path + "' on this layer");
    }
    return shape;
  };
  m.def("layer_keyframes", [channel_or_raise, color_shape_or_raise, layer_or_raise](uint64_t id, const std::string &path) {
    animation_sync(*current_context().document);
    const bool color = channel_path_is_color(path);
    const std::vector<std::string> parts = channel_path_parts(path);
    ChannelRef first;
    if (color && (color_shape_or_raise(id, path), !layer_channel(layer_or_raise(id), parts.front(), &first))) {
      return py::list(); /* Not keyed yet. */
    }
    const ChannelRef ref = color && channel_path_whole(path) == path ? first : channel_or_raise(id, path);
    py::list result;
    const auto add = [&](const auto &ch) {
      for (const auto &k : ch.keys) {
        py::dict d;
        d["frame"] = k.frame;
        if constexpr (std::is_same_v<std::decay_t<decltype(k.value)>, float>) {
          d["value"] = k.value;
          if (k.posed) {
            d["rest"] = k.rest;
          }
        }
        else {
          d["value"] = py::make_tuple(k.value.x, k.value.y);
          if (k.posed) {
            d["rest"] = py::make_tuple(k.rest.x, k.rest.y);
          }
          /* Path handles: what shapes the path into and out of the key (the Auto ones until dragged). */
          float2 in, out;
          key_path_handles(ch.keys, size_t(&k - ch.keys.data()), in, out);
          d["path_handles"] = path_handles_identifier(k.path_handles);
          /* Use Handles: the stretch arriving at it ("stretch_handles"), and the key's as a whole, every stretch
           * either side on ("use_handles"). */
          const size_t ki = size_t(&k - ch.keys.data());
          const bool in_on = ki == 0 || k.use_handles;
          const bool out_on = ki + 1 >= ch.keys.size() || ch.keys[ki + 1].use_handles;
          d["stretch_handles"] = k.use_handles;
          d["use_handles"] = ch.keys.size() > 1 && in_on && out_on;
          d["path_in"] = py::make_tuple(in.x, in.y);
          d["path_out"] = py::make_tuple(out.x, out.y);
          /* Control points of the stretch into it, as stored (along, across the line from the key before). */
          py::list controls;
          for (const float2 c : k.path_controls) {
            controls.append(py::make_tuple(c.x, c.y));
          }
          d["path_controls"] = controls;
          /* Their handles as the path runs along them (offsets, the keys' own space), and whether set and aligned. */
          py::list control_handles;
          if (const size_t i = size_t(&k - ch.keys.data()); i > 0) {
            const StretchPoints s = stretch_points(ch.keys, i);
            for (size_t j = 0; j < k.path_controls.size(); j++) {
              const PathControlHandles h = path_control_handles_of(k, j);
              py::dict hd;
              hd["in"] = py::make_tuple(s.in[j + 1].x, s.in[j + 1].y);
              hd["out"] = py::make_tuple(s.out[j + 1].x, s.out[j + 1].y);
              hd["set"] = h.set;
              hd["aligned"] = h.aligned;
              control_handles.append(hd);
            }
          }
          d["path_control_handles"] = control_handles;
          /* On Path: what the actions added there (Key::path_offset). */
          d["path_offset"] = py::make_tuple(k.path_offset.x, k.path_offset.y);
        }
        d["interp"] = interp_identifier(k.interp);
        if (!k.timing.empty()) {
          /* Custom: its timing curve's points, (x, y, in, out, aligned), and how far it goes each frame of the stretch
           * into it by them. */
          py::list timing;
          for (const TimingPoint &p : k.timing.points) {
            timing.append(py::make_tuple(p.co.x, p.co.y, py::make_tuple(p.in.x, p.in.y),
                                         py::make_tuple(p.out.x, p.out.y), p.aligned));
          }
          d["timing"] = timing;
          const size_t i = size_t(&k - ch.keys.data());
          if (i > 0) {
            const auto &a = ch.keys[i - 1];
            const int n = k.frame - std::min(a.frame + std::max(a.hold, 0), k.frame);
            if (n >= 1) {
              py::list speeds;
              for (const float v : timing_speeds(k.timing, n)) {
                speeds.append(v);
              }
              d["speeds"] = speeds;
            }
          }
        }
        d["type"] = key_type_identifier(k.type);
        d["hold"] = k.hold;
        d["selected"] = k.selected;
        d["interval"] = k.interval;
        d["ease"] = ease_identifier(k.ease);
        d["overshoot"] = k.overshoot;
        d["elastic_amplitude"] = k.elastic_amplitude;
        d["elastic_period"] = k.elastic_period;
        d["bezier"] = py::make_tuple(k.bezier[0], k.bezier[1], k.bezier[2], k.bezier[3]);
        d["noise_amplitude"] = k.noise_amplitude;
        d["noise_frequency"] = k.noise_frequency;
        d["cycle_back"] = k.cycle_back;
        result.append(d);
      }
    };
    if (ref.scalar) {
      add(*ref.scalar);
    }
    else {
      add(*ref.vector);
    }
    if (color && channel_path_whole(path) == path) {
      /* The whole colour's: (r, g, b, a). */
      for (size_t i = 0; i < ref.scalar->keys.size(); i++) {
        py::tuple value(COLOR_PARTS), rest(COLOR_PARTS);
        for (size_t p = 0; p < COLOR_PARTS; p++) {
          const ChannelRef part = channel_or_raise(id, parts[p]);
          const Key<float> *k = part.scalar->key_at(ref.scalar->keys[i].frame);
          value[p] = k ? k->value : 0.0f;
          rest[p] = k ? k->rest : 0.0f;
        }
        py::dict d = result[i].cast<py::dict>();
        d["value"] = value;
        if (d.contains("rest")) {
          d["rest"] = rest;
        }
      }
    }
    return result;
  });
  m.def(
      "layer_keyframe_insert",
      [layer_or_raise, channel_or_raise, color_shape_or_raise](uint64_t id, const std::string &path, int frame) {
        Document &doc = *current_context().document;
        animation_sync(doc);
        animation_record(doc);
        const SetupKeysPlain setup_plain(!doc.action.empty());
        if (frame < 0) {
          frame = doc.frame_current;
        }
        if (path.empty()) {
          layer_insert_keys(layer_or_raise(id), frame);
        }
        else if (channel_path_is_color(path)) {
          color_shape_or_raise(id, path);
          if (const std::string why = layer_color_keys_refused(layer_or_raise(id), path); !why.empty()) {
            throw py::value_error(why);
          }
          layer_toggle_keys(layer_or_raise(id), {channel_path_whole(path)}, frame, 1);
        }
        else {
          const ChannelRef ref = channel_or_raise(id, path);
          const auto insert = [&](auto &ch, const auto &value) {
            if (!ch.animated() && frame != 0) {
              ch.set_key(0, value);
            }
            ch.set_key(frame, value);
          };
          if (ref.scalar) {
            insert(*ref.scalar, *ref.scalar_value);
          }
          else {
            insert(*ref.vector, *ref.vector_value);
          }
        }
        animation_evaluate(doc, doc.frame_current);
        current_context().undo->mark_changed();
      },
      py::arg("id"), py::arg("path") = "", py::arg("frame") = -1);
  m.def("layer_keyframe_delete", [channel_or_raise, color_shape_or_raise, layer_or_raise](
                                     uint64_t id, const std::string &path, int frame) {
    Document &doc = *current_context().document;
    animation_sync(doc);
    animation_record(doc);
    bool removed = false;
    for (const std::string &part : channel_path_parts(path)) {
      ChannelRef ref;
      if (channel_path_is_color(path) && (color_shape_or_raise(id, path), !layer_channel(layer_or_raise(id), part, &ref))) {
        continue; /* Not keyed yet. */
      }
      ref = channel_or_raise(id, part);
      const bool posed = frame == 0 && (ref.scalar ? ref.scalar->posed() : ref.vector->posed());
      const int at = posed ? FRAME_POSE : frame;
      /* Frame 0's key (the rest) goes only with the last of the keys, as Alt I and the timeline do. */
      removed |= ref.scalar ? channel_delete_key(*ref.scalar, *ref.scalar_value, at)
                            : channel_delete_key(*ref.vector, *ref.vector_value, at);
    }
    Layer *layer = layer_find(doc, id);
    for (Bone &bone : layer->bones) {
      bone_values_from_changes(bone);
    }
    if (!layer->is_reference()) {
      drawing_values_from_changes(layer->drawing);
    }
    animation_evaluate(doc, doc.frame_current);
    current_context().undo->mark_changed();
    return removed;
  });
  /* Changes one key's interpolation and settings (keyword arguments as in layer_keyframes). */
  m.def("layer_keyframe_set", [channel_or_raise](uint64_t id, const std::string &path, int frame, py::dict settings) {
    Document &doc = *current_context().document;
    animation_sync(doc);
    animation_record(doc);
    const auto apply = [&](auto &ch) {
      auto *key = ch.key_at(frame);
      if (!key) {
        throw py::key_error("no key at frame " + std::to_string(frame));
      }
      for (const auto &[name_obj, value] : settings) {
        const std::string name = py::str(name_obj);
        if (name == "interp") {
          Interp interp;
          if (!interp_from_identifier(value.cast<std::string>(), &interp)) {
            throw py::value_error("unknown interpolation '" + value.cast<std::string>() + "'");
          }
          if (ch.constant && interp != Interp::Step) {
            throw py::value_error("'" + path + "' is a yes/no property: its keys can only be STEP (constant)");
          }
          key->interp = interp;
        }
        else if (name == "type") {
          KeyType type;
          if (!key_type_from_identifier(value.cast<std::string>(), &type)) {
            throw py::value_error("unknown key type '" + value.cast<std::string>() + "' (KEYFRAME or BREAKDOWN)");
          }
          if (frame == 0 && type == KeyType::Breakdown) {
            throw py::value_error("frame 0 is the setup: its keys are never breakdowns");
          }
          key->type = type;
        }
        else if (name == "hold") {
          key->hold = std::max(0, value.cast<int>());
        }
        else if (name == "interval") {
          key->interval = std::max(1, value.cast<int>());
        }
        else if (name == "ease") {
          Ease ease;
          if (!ease_from_identifier(value.cast<std::string>(), &ease)) {
            throw py::value_error("unknown ease strength '" + value.cast<std::string>() + "'");
          }
          key->ease = ease;
        }
        else if (name == "overshoot") {
          key->overshoot = value.cast<float>();
        }
        else if (name == "elastic_amplitude") {
          key->elastic_amplitude = value.cast<float>();
        }
        else if (name == "elastic_period") {
          key->elastic_period = std::max(0.02f, value.cast<float>());
        }
        else if (name == "bezier") {
          const auto h = value.cast<std::vector<float>>();
          if (h.size() != 4) {
            throw py::value_error("bezier takes four numbers: (x1, y1, x2, y2)");
          }
          key->bezier = bezier_clamped({h[0], h[1], h[2], h[3]});
        }
        else if (name == "noise_amplitude") {
          key->noise_amplitude = value.cast<float>();
        }
        else if (name == "noise_frequency") {
          key->noise_frequency = value.cast<float>();
        }
        else if (name == "cycle_back") {
          key->cycle_back = std::max(0, value.cast<int>());
        }
        else if (name == "speeds") {
          std::vector<float> speeds;
          for (const py::handle s : value) {
            /* Signed, as keyframes() gives them: a negative one goes back past the key (overshoot). */
            const float v = s.cast<float>();
            speeds.push_back(std::isfinite(v) ? v : 0.0f);
          }
          key_speeds_set(ch.keys, size_t(key - ch.keys.data()), speeds);
        }
        else if (name == "timing") {
          /* Points as keyframes() gives them: (x, y, (in x, in y), (out x, out y), aligned); none, even. */
          TimingCurve curve;
          for (const py::handle p : value) {
            const py::sequence q = p.cast<py::sequence>();
            if (q.size() < 4) {
              throw py::value_error("a timing point is (x, y, in, out[, aligned])");
            }
            TimingPoint tp;
            tp.co = {q[0].cast<float>(), q[1].cast<float>()};
            const py::sequence in = q[2].cast<py::sequence>(), out = q[3].cast<py::sequence>();
            tp.in = {in[0].cast<float>(), in[1].cast<float>()};
            tp.out = {out[0].cast<float>(), out[1].cast<float>()};
            tp.aligned = q.size() < 5 || q[4].cast<bool>();
            curve.points.push_back(tp);
          }
          if (!curve.points.empty() && !timing_valid(curve)) {
            throw py::value_error("a timing curve goes left to right from (0, 0) to (1, 1)");
          }
          key_timing_set(ch.keys, size_t(key - ch.keys.data()), std::move(curve));
        }
        else if (name == "use_handles" || name == "stretch_handles") {
          if constexpr (std::is_same_v<std::decay_t<decltype(key->value)>, float2>) {
            /* The stretch arriving at it, or (use_handles) both stretches either side, as the Use Handles checkbox
             * does for a selected key. */
            const size_t ki = size_t(key - ch.keys.data());
            const bool on = value.cast<bool>();
            key_use_handles_set(ch.keys, ki, on, name == "stretch_handles", true);
            if (name == "use_handles") {
              key_use_handles_set(ch.keys, ki + 1, on, true, false);
            }
          }
          else {
            throw py::key_error("'" + path + "' has no path handles: only position keys do");
          }
        }
        else if (name == "path_handles" || name == "path_in" || name == "path_out") {
          if constexpr (std::is_same_v<std::decay_t<decltype(key->value)>, float2>) {
            const size_t i = size_t(key - ch.keys.data());
            if (name == "path_handles") {
              PathHandles mode;
              if (!path_handles_from_identifier(value.cast<std::string>(), &mode)) {
                throw py::value_error("path_handles is AUTO, ALIGNED or BROKEN");
              }
              if (mode != PathHandles::Auto && key->path_handles == PathHandles::Auto) {
                key_path_handles_ticked(ch.keys, i, key->path_in, key->path_out);
              }
              key->path_handles = mode;
            }
            else {
              const auto xy = value.cast<std::pair<float, float>>();
              /* Exactly as given: the other handle stays as it is. */
              key_path_handle_set(ch.keys, i, name == "path_out", float2{xy.first, xy.second}, true);
            }
          }
          else {
            throw py::key_error("'" + path + "' has no path handles: only position keys do");
          }
        }
        else {
          throw py::key_error("unknown key setting '" + name + "'");
        }
      }
    };
    for (const std::string &part : channel_path_parts(path)) {
      const ChannelRef ref = channel_or_raise(id, part);
      if (ref.scalar) {
        apply(*ref.scalar);
      }
      else {
        apply(*ref.vector);
      }
    }
    animation_evaluate(doc, doc.frame_current);
    current_context().undo->mark_changed();
  });
  /* Hold bars the timeline draws for the active and selected layers: [(frame, next frame)]. */
  m.def("timeline_hold_spans", []() {
    Context &C = current_context();
    animation_sync(*C.document);
    return layers_hold_spans(keyed_layers(C));
  });
  m.def("layer_key_frames", [layer_or_raise](uint64_t id) {
    animation_sync(*current_context().document);
    return layer_key_frames(layer_or_raise(id));
  });
  /* --- Bones ------------------------------------------------------------------------- */
  const auto bone_or_raise = [layer_or_raise](uint64_t id, const std::string &name) -> Bone & {
    Layer &layer = layer_or_raise(id);
    Bone *bone = const_cast<Bone *>(bone_find_by_name(layer, name));
    if (!bone) {
      throw py::key_error("no bone named '" + name + "'");
    }
    return *bone;
  };
  m.def("layer_bone_pose", [layer_or_raise](uint64_t id, const std::string &name) {
    /* A bone's head and tail as posed now (bone layer space). */
    const Layer &armature = layer_or_raise(id);
    const Bone *b = bone_find_by_name(armature, name);
    if (!b) {
      throw py::value_error("no bone \"" + name + "\"");
    }
    const bool setup = current_context().document->frame_current == 0;
    for (const BonePose &p : armature_pose(armature, setup)) {
      if (p.id == b->id) {
        return py::make_tuple(p.head.x, p.head.y, p.tail.x, p.tail.y);
      }
    }
    throw py::value_error("no pose");
  });
  m.def("layer_bones", [layer_or_raise](uint64_t id, bool keyed) {
    animation_sync(*current_context().document);
    const Layer &layer = layer_or_raise(id);
    const bool setup = current_context().document->frame_current == 0;
    /* `keyed`: where the keys put them, without bone dynamics (what editing works from). */
    const std::vector<BonePose> poses = keyed ? armature_keyed_pose(layer, setup) : armature_pose(layer, setup);
    py::list result;
    for (size_t i = 0; i < layer.bones.size(); i++) {
      const Bone &b = layer.bones[i];
      const Bone *parent = bone_find(layer, b.parent);
      py::dict d;
      d["name"] = b.name;
      d["parent"] = parent ? parent->name : std::string();
      const Layer *outer = b.outer_bone != 0 ? layer_find(*current_context().document, b.outer_layer) : nullptr;
      const Bone *outer_bone = outer ? bone_find(*outer, b.outer_bone) : nullptr;
      d["outer_parent"] = outer_bone ? py::object(py::make_tuple(outer->name, outer_bone->name)) : py::object(py::none());
      d["position"] = py::make_tuple(b.position.x, b.position.y);
      d["angle"] = b.angle;
      d["setup_position"] = py::make_tuple(b.setup_position.x, b.setup_position.y);
      d["setup_angle"] = b.setup_angle;
      /* A pin is one point: no length (kept hidden for converting back) and no tail. */
      if (!bone_is_pin(b)) {
        d["length"] = b.length;
      }
      d["scale"] = py::make_tuple(b.scale.x, b.scale.y);
      d["depth"] = b.depth;
      bone_curve_channels(b, [&](std::string_view name, const float &value, const Channel<float> &) {
        d[py::str(std::string(name))] = value;
      });
      d["strength"] = b.strength;
      d["selected"] = b.selected;
      d["id"] = b.id;
      /* A regular or pin bone's action bone actions each way (the Bone Actions tab's Actions): counterclockwise, clockwise. */
      const BoneTurnSlots turns = bone_turn_slots(*current_context().document, layer, b);
      d["turn_actions"] = py::make_tuple(turns.action[0], turns.action[1]);
      d["full_turn"] = turns.full_turn;
      /* Its Slide X, Slide Y and Size rows: {"SLIDE_X": (forward, back), ...}, and which rows the panel shows. */
      {
        py::dict drives;
        py::list rows;
        for (int row = 0; row < BONE_DRIVES; row++) {
          if (row > 0) {
            const auto &sides = b.drive_actions[size_t(row - 1)];
            drives[bone_drive_id(BoneDrive(row))] = py::make_tuple(sides[0], sides[1]);
          }
          if (bone_drive_row_shown(*current_context().document, layer, b, BoneDrive(row))) {
            rows.append(bone_drive_id(BoneDrive(row)));
          }
        }
        d["drive_actions"] = drives;
        d["drive_rows"] = rows;
        d["slide_loop"] = b.slide_loop;
        d["slide_repeat"] = b.slide_repeat;
      }
      d["select_head"] = bone_head_selected(layer, b);
      d["select_tail"] = bone_tail_selected(layer, b);
      d["connected"] = b.connected;
      d["follow_knob"] = b.follow_knob;
      d["inherit_rotation"] = b.inherit_rotation;
      /* Its swap: (bone layer, bone) it stands in for, or None. */
      {
        const Document &swap_doc = *current_context().document;
        const Layer *swap_layer = b.swap_layer ? layer_find(swap_doc, b.swap_layer) : nullptr;
        const Bone *swap_bone = swap_layer ? bone_find(*swap_layer, b.swap_bone) : nullptr;
        d["stands_in_for"] = swap_bone ? py::object(py::make_tuple(swap_layer->name, swap_bone->name)) : py::object(py::none());
      }
      d["inherit_scale"] = b.inherit_scale == InheritScale::Full      ? "FULL"
                           : b.inherit_scale == InheritScale::Stretch ? "STRETCH"
                           : b.inherit_scale == InheritScale::Uniform ? "UNIFORM"
                                                                      : "NONE";
      d["local_location"] = b.local_location;
      d["keep_end_distance"] = b.keep_end_distance;
      d["bendy"] = b.bendy;
      d["shape"] = b.shape == BoneShape::Custom ? "CUSTOM" : "BONE";
      d["pin_size"] = b.pin_size;
      const Layer *shape_layer = b.shape_layer ? layer_find(*current_context().document, b.shape_layer) : nullptr;
      d["shape_layer"] = shape_layer ? shape_layer->name : std::string();
      d["color_set"] = bone_color_set_identifier(b.color_set);
      py::list in;
      for (const std::string &name : collection_names(*current_context().document, b.collections)) {
        in.append(name);
      }
      d["collections"] = in;
      const BoneColors shades = bone_colors(b);
      d["colors"] = py::make_tuple(py::make_tuple(shades.regular.r, shades.regular.g, shades.regular.b),
                                   py::make_tuple(shades.select.r, shades.select.g, shades.select.b),
                                   py::make_tuple(shades.active.r, shades.active.g, shades.active.b));
      d["active"] = b.id == layer.active_bone;
      d["head"] = py::make_tuple(poses[i].head.x, poses[i].head.y);
      if (!bone_is_pin(b)) {
        d["tail"] = py::make_tuple(poses[i].tail.x, poses[i].tail.y);
      }
      d["type"] = bone_is_controller(b) ? "CONTROLLER_2D" : bone_is_pin(b) ? "PIN" : "REGULAR";
      if (bone_is_controller(b)) {
        /* Where its knob is and which way it points (bone layer space), and which way the box lies. */
        const float2 at = poses[i].knob.apply({0, 0}), dir = poses[i].knob.apply_vector({1, 0});
        d["knob_head"] = py::make_tuple(at.x, at.y);
        d["knob_angle"] = std::atan2(dir.y, dir.x);
        d["controller_box_angle"] = b.controller_box_angle;
        d["knob_independent"] = b.controller_knob_independent;
        d["contain_knob"] = b.controller_contain_knob;
        d["controller_box_show"] = b.controller_box_show == ControllerBoxShow::Selected ? "SELECTED" :
                                   b.controller_box_show == ControllerBoxShow::Never    ? "NEVER" :
                                                                                          "ALWAYS";
        const Bone *knob_parent = bone_find(layer, b.controller_knob_parent);
        d["knob_parent"] = knob_parent ? knob_parent->name : std::string();
      }
      if (bone_is_controller(b)) {
        py::dict actions;
        for (int side = 0; side < CONTROLLER_SIDES; side++) {
          actions[controller_side_id(side)] = b.controller_actions[side];
        }
        float2 lo, hi;
        controller_box(b, lo, hi);
        const float2 knob = controller_knob(b);
        const float2 shown = controller_knob_shown(*current_context().document, layer, b);
        const float2 playing = controller_knob_played(layer, b);
        d["controller_actions"] = actions;
        d["controller_frame_size"] = b.controller_frame_size;
        d["controller_box"] = py::make_tuple(py::make_tuple(lo.x, lo.y), py::make_tuple(hi.x, hi.y));
        d["knob"] = py::make_tuple(knob.x, knob.y);
        d["knob_shown"] = py::make_tuple(shown.x, shown.y);
        d["knob_playing"] = py::make_tuple(playing.x, playing.y);
        py::list fix_lines;
        for (const BoneFixKnobLine &line : bone_fix_knob_lines(*current_context().document, layer, b)) {
          py::dict l;
          py::list points;
          for (const float2 &p : line.points) {
            points.append(py::make_tuple(p.x, p.y));
          }
          l["name"] = line.name;
          l["points"] = points;
          l["now"] = py::make_tuple(line.now.x, line.now.y);
          l["strength"] = line.strength;
          l["edited"] = line.edited;
          fix_lines.append(l);
        }
        d["fix_lines"] = fix_lines;
        py::list spots;
        for (const ControllerSpot &spot : b.controller_spots) {
          spots.append(py::make_tuple(spot.name, py::make_tuple(spot.at.x, spot.at.y)));
        }
        d["controller_spots"] = spots;
      }
      result.append(d);
    }
    return result;
  }, py::arg("id"), py::arg("keyed") = false);
  /* Poses or edits a bone: name, position, angle, scale, length, strength, shape (as edits are, so at
   * frames other than 0 they key with auto-keying). */
  m.def("layer_bone_set", [bone_or_raise](uint64_t id, const std::string &name, py::dict values) {
    Bone &bone = bone_or_raise(id, name);
    /* Frame 0 is the rig at rest: a knob set there would be read as the box's move. */
    if (values.contains("knob") && current_context().document->frame_current == 0) {
      throw py::value_error("On frame 0 a knob is at rest: set it on another frame");
    }
    /* Every number finite before anything is set: refused whole, as the other setters' finite_number. */
    for (const auto &[key_obj, value] : values) {
      const auto finite = [](const py::handle v) {
        /* (As the bone holds it: 1e39 is a number to Python and infinity to a bone.) */
        return !py::isinstance<py::float_>(v) || std::isfinite(float(v.cast<double>()));
      };
      bool ok = finite(value);
      if (py::isinstance<py::tuple>(value) || py::isinstance<py::list>(value)) {
        for (const py::handle item : value) {
          ok = ok && finite(item);
        }
      }
      if (!ok) {
        throw py::value_error(std::string(py::str(key_obj)) + " takes finite numbers");
      }
    }
    for (const auto &[key_obj, value] : values) {
      const std::string key = py::str(key_obj);
      if (key == "position") {
        const auto p = value.cast<std::pair<float, float>>();
        bone.position = {p.first, p.second};
      }
      else if (key == "angle") {
        bone.angle = value.cast<float>();
      }
      else if (key == "depth") {
        bone.depth = std::max(1e-4f, value.cast<float>());
      }
      else if (key.rfind("curve_", 0) == 0) {
        bool found = false;
        bone_curve_channels(bone, [&](std::string_view name, float &v, Channel<float> &) {
          if (name == key) {
            v = value.cast<float>();
            found = true;
          }
        });
        if (!found) {
          throw py::key_error(key);
        }
      }
      else if (key == "scale") {
        /* (x, y), or one number for both. */
        if (py::isinstance<py::float_>(value) || py::isinstance<py::int_>(value)) {
          const float v = value.cast<float>();
          bone.scale = {v, v};
        }
        else {
          const auto s = value.cast<std::pair<float, float>>();
          bone.scale = {s.first, s.second};
        }
      }
      else if (key == "length") {
        if (bone_is_pin(bone)) {
          throw py::value_error("a pin is one point: it has no length");
        }
        bone.length = std::max(0.0f, value.cast<float>());
      }
      else if (key == "contain_knob") {
        if (!bone_is_controller(bone)) {
          throw py::value_error("contain_knob is a 2 Axis Controller's");
        }
        bone.controller_contain_knob = value.cast<bool>();
      }
      else if (key == "controller_box_show") {
        if (!bone_is_controller(bone)) {
          throw py::value_error("controller_box_show is a 2 Axis Controller's");
        }
        const std::string show = value.cast<std::string>();
        if (show != "ALWAYS" && show != "SELECTED" && show != "NEVER") {
          throw py::value_error("controller_box_show is ALWAYS, SELECTED or NEVER");
        }
        bone.controller_box_show = show == "SELECTED" ? ControllerBoxShow::Selected :
                                   show == "NEVER"    ? ControllerBoxShow::Never :
                                                        ControllerBoxShow::Always;
      }
      else if (key == "controller_frame_size") {
        controller_frame_size_set(bone, std::max(value.cast<float>(), 1e-5f));
        bone.controller_size_auto = false;
      }
      else if (key == "knob") {
        const auto s = value.cast<std::pair<float, float>>();
        controller_knob_set(bone, {s.first, s.second});
      }
      else if (key == "knob_snap") {
        /* As Ctrl does while dragging it. */
        if (value.cast<bool>()) {
          armature_knob_snap(*layer_find(*current_context().document, id), bone);
        }
      }
      else if (key == "strength") {
        bone.strength = std::max(0.0f, value.cast<float>());
      }
      else if (key == "bendy") {
        bone.bendy = value.cast<bool>();
      }
      else if (key == "name") {
        const std::string before = bone.name, to = value.cast<std::string>();
        if (const std::string why = bone_rename_refusal(*current_context().document,
                                                        *layer_find(*current_context().document, id), bone, to);
            !why.empty())
        {
          throw py::value_error(why);
        }
        bone.name = to;
        armature_bone_renamed(*current_context().document, id, before, bone.name);
      }
      else if (key == "shape") {
        const std::string shape = value.cast<std::string>();
        if (shape == "PIN") {
          throw py::value_error("a pin is a bone type: oanim.ops.armature.bone_convert(type='PIN')");
        }
        if (shape != "BONE" && shape != "NONE" && shape != "CUSTOM") {
          throw py::value_error("bone shape is 'BONE' or 'CUSTOM'");
        }
        bone.shape = shape == "CUSTOM" ? BoneShape::Custom : BoneShape::None;
      }
      else if (key == "pin_size") {
        bone.pin_size = std::clamp(finite_number(value), 0.1f, 20.0f);
      }
      else if (key == "shape_layer") {
        const std::string layer_name = value.cast<std::string>();
        uint64_t found = 0;
        for (const Layer *l : document_layers_flat(*current_context().document)) {
          if (l->name == layer_name && l->type == LayerType::Vector) {
            found = l->id;
            break;
          }
        }
        if (!layer_name.empty() && !found) {
          throw py::value_error("no vector layer named '" + layer_name + "'");
        }
        bone.shape_layer = found;
      }
      else if (key == "color_set") {
        const int set = bone_color_set_from_identifier(value.cast<std::string>());
        if (set < 0) {
          throw py::value_error("color_set is 'DEFAULT', 'THEME01' to 'THEME15' or 'CUSTOM'");
        }
        bone_set_color_set(bone, set);
      }
      else if (key == "custom_colors") {
        /* ((r, g, b), (r, g, b), (r, g, b)): regular, selected, active; makes the set Custom. */
        const auto shades = value.cast<std::vector<std::tuple<float, float, float>>>();
        if (shades.size() != 3) {
          throw py::value_error("custom_colors is three (r, g, b): regular, selected, active");
        }
        bone_set_color_set(bone, BONE_COLOR_CUSTOM);
        for (size_t k = 0; k < 3; k++) {
          bone.custom_colors[k] = {std::get<0>(shades[k]), std::get<1>(shades[k]), std::get<2>(shades[k]), 1.0f};
        }
      }
      else {
        throw py::key_error("unknown bone setting '" + key + "'");
      }
    }
    /* A knob plays its actions: what they move is worked out from it again now, as dragging it does, not only
     * once the frame is set again. */
    if (values.contains("knob") || values.contains("knob_snap")) {
      animation_refresh_action_bones(*current_context().document);
    }
    current_context().undo->mark_changed();
  });
  m.def("layer_select_bone", [layer_or_raise](uint64_t id, const std::string &name, bool extend,
                                               const std::string &part) {
    Layer &layer = layer_or_raise(id);
    const Bone *picked = bone_find_by_name(layer, name);
    if (!picked && !name.empty()) {
      throw py::key_error("no bone named '" + name + "'");
    }
    if (!extend) {
      armature_deselect_all(layer);
    }
    if (picked) {
      Bone &b = *bone_find(layer, picked->id);
      if (part == "HEAD") {
        b.select_head = true;
      }
      else if (part == "TAIL") {
        b.select_tail = true;
      }
      else {
        bone_select(b, true);
      }
      armature_flush_selection(layer);
    }
    layer.active_bone = picked ? picked->id : 0;
  });
  /* The Transform Bones gizmo: scale (sx, sy) and turn (radians) about (px, py), then move by
   * (dx, dy), all in the bone layer's space. */
  m.def("layer_map_bones", [layer_or_raise](uint64_t id, float dx, float dy, float sx, float sy, float angle,
                                            float px, float py) {
    Layer &layer = layer_or_raise(id);
    if (!armature_any_picked(layer)) {
      return false;
    }
    const bool setup = current_context().document->frame_current == 0;
    const std::vector<Bone> original = layer.bones;
    const Transform2D map = Transform2D::translate(float2(px + dx, py + dy)) * Transform2D::rotate(angle) *
                            Transform2D::scaling({sx, sy}) * Transform2D::translate(float2(-px, -py));
    armature_map_selected(layer, original, map, setup);
    if (layer.mirror_x) {
      armature_mirror_edits(layer, original, setup);
    }
    current_context().undo->mark_changed();
    return true;
  });
  m.def("layer_box_select_bones", [layer_or_raise](uint64_t id, float x0, float y0, float x1, float y1, bool whole,
                                                   bool extend, bool deselect) {
    Layer &layer = layer_or_raise(id);
    const float2 lo(std::min(x0, x1), std::min(y0, y1)), hi(std::max(x0, x1), std::max(y0, y1));
    const auto inside = [&](float2 p) { return p.x >= lo.x && p.x <= hi.x && p.y >= lo.y && p.y <= hi.y; };
    const bool setup = current_context().document->frame_current == 0;
    const std::vector<const Layer *> panels = bone_panels(*current_context().document, layer);
    if (whole) {
      armature_select_bones_in(layer, setup, inside, extend, deselect, &panels);
    }
    else {
      armature_select_joints_in(layer, setup, inside, extend, deselect, &panels);
    }
  });
  m.def("layer_picked_bounds", [layer_or_raise](uint64_t id) -> py::object {
    float2 lo, hi;
    if (!armature_picked_bounds(layer_or_raise(id), current_context().document->frame_current == 0, lo, hi)) {
      return py::none();
    }
    return py::make_tuple(py::make_tuple(lo.x, lo.y), py::make_tuple(hi.x, hi.y));
  });
  /* A bone's constraints, top first: dicts of their settings (target as a bone name). */
  /* The bones an IK End (type "IK_END") or IK Base ("IK_BASE") on bone `name` bends, its point's bone first, up to the
   * nearest IK Base. */
  m.def("layer_bone_ik_chain", [bone_or_raise](uint64_t id, const std::string &name, const std::string &type) {
    const Layer &layer = *layer_find(*current_context().document, id);
    const Bone &bone = bone_or_raise(id, name);
    py::list out;
    for (const size_t j : armature_ik_chain(layer, size_t(&bone - layer.bones.data()),
                                            type == "IK_BASE" ? BoneConstraintType::IKBase : BoneConstraintType::IKEnd))
    {
      out.append(layer.bones[j].name);
    }
    return out;
  });
  m.def("layer_bone_constraints", [bone_or_raise](uint64_t id, const std::string &name) {
    const Layer &layer = *layer_find(*current_context().document, id);
    const Bone &bone = bone_or_raise(id, name);
    py::list result;
    for (const BoneConstraint &c : bone.constraints) {
      const Bone *target = bone_find(layer, c.target);
      const auto spring = [](const BoneSpring &s) {
        py::dict d;
        d["enabled"] = s.enabled;
        d["settle_speed"] = s.settle_speed;
        d["bounce"] = s.bounce;
        d["inertia"] = s.inertia;
        d["stretch"] = s.stretch;
        d["use_limit"] = s.use_limit;
        d["limit"] = s.limit;
        d["use_squash_limit"] = s.use_squash_limit;
        d["squash_limit"] = s.squash_limit;
        return d;
      };
      py::dict d;
      d["type"] = bone_constraint_identifier(c.type);
      d["name"] = c.name;
      d["enabled"] = c.enabled;
      d["influence"] = c.influence;
      d["min_angle"] = c.min_angle;
      d["max_angle"] = c.max_angle;
      d["amount"] = c.amount;
      d["target"] = target ? target->name : std::string();
      d["factor"] = c.factor;
      d["delay"] = c.delay;
      d["target_space"] = bone_space_identifier(c.target_space);
      d["owner_space"] = bone_space_identifier(c.owner_space);
      d["use_x"] = c.use_x;
      d["use_y"] = c.use_y;
      d["invert_x"] = c.invert_x;
      d["invert_y"] = c.invert_y;
      d["invert"] = c.invert;
      d["mix_mode"] = c.mix_add ? "ADD" : "REPLACE";
      d["use_offset"] = c.use_offset;
      d["use_add"] = c.use_add;
      d["power"] = c.power;
      d["use_make_uniform"] = c.make_uniform;
      d["head_tail"] = c.head_tail;
      /* The old Copy Position's Its Move: Local Space for both, Offset. */
      d["follow_move"] = c.type == BoneConstraintType::CopyLocation && bone_constraint_adds_change(c);
      d["ik_head"] = c.ik_head;
      d["keep_angle"] = c.keep_angle;
      d["soft"] = c.soft;
      {
        const Bone *pin_bone = c.pin > 0.0f ? bone_find(layer, uint64_t(c.pin)) : nullptr;
        d["pin"] = c.pin == IK_PIN_SCENE ? std::string("SCENE") : pin_bone ? pin_bone->name : std::string();
      }
      d["shape_layer"] = c.shape_layer;
      d["shape"] = c.shape_id;
      {
        /* An IK End's path as stored (its keys follow its chain's after every edit and frame change). */
        py::list frames;
        for (const auto &k : c.path_keys.keys) {
          frames.append(k.frame);
        }
        d["path_keys"] = frames;
      }
      {
        Layer *owner = nullptr;
        const Modifier *deform = follow_point_modifier(*current_context().document, c, &owner);
        d["follow_layer"] = deform ? owner->name : std::string();
        d["follow_modifier"] = deform ? deform->name : std::string();
        const Layer *follow_shape = deform ? layer_find(*current_context().document, deform->deform_layer) : nullptr;
        d["follow_shape_point"] = follow_shape_point_number(follow_shape, c.follow_point_id);
        d["follow_shape_point2"] = follow_shape_point_number(follow_shape, c.follow_point2_id);
        d["follow_shape_point3"] = follow_shape_point_number(follow_shape, c.follow_point3_id);
      }
      d["follow_point"] = py::make_tuple(c.follow_point.x, c.follow_point.y);
      d["show_follow_point"] = c.follow_show;
      d["follow_offset"] = py::make_tuple(c.follow_offset.x, c.follow_offset.y);
      d["follow_now"] = py::make_tuple(c.follow_now.x, c.follow_now.y);
      d["follow_error"] = c.follow_error;
      d["shape_error"] = c.shape_error;
      d["follow_second"] = c.follow_two;
      d["follow_shift"] = py::make_tuple(c.follow_shift.x, c.follow_shift.y);
      d["follow_shift2"] = py::make_tuple(c.follow_shift2.x, c.follow_shift2.y);
      d["follow_point2"] = py::make_tuple(c.follow_point2.x, c.follow_point2.y);
      d["follow_rotation"] = c.follow_rotation;
      d["follow_scale"] = c.follow_scale;
      d["follow_turn"] = c.follow_turn;
      d["follow_stretch"] = c.follow_stretch;
      d["follow_now2"] = py::make_tuple(c.follow_now2.x, c.follow_now2.y);
      d["follow_points"] = c.follow_count();
      d["follow_shift3"] = py::make_tuple(c.follow_shift3.x, c.follow_shift3.y);
      d["follow_point3"] = py::make_tuple(c.follow_point3.x, c.follow_point3.y);
      d["follow_now3"] = py::make_tuple(c.follow_now3.x, c.follow_now3.y);
      d["follow_scale_mode"] = c.follow_scale_mode == FollowScaleMode::AlongLine ? "ALONG_LINE" : "UNIFORM";
      d["follow_volume"] = c.follow_volume;
      d["follow_shape"] = py::make_tuple(c.follow_shape.a, c.follow_shape.b, c.follow_shape.c, c.follow_shape.d);
      d["fit"] = c.shape_fit == ShapeFit::Whole ? "WHOLE" : "CENTER";
      d["fit_layer"] = c.fit_layer;
      d["overlap"] = c.overlap;
      d["softness"] = c.softness;
      d["affect_transform"] = c.affect_transform;
      d["child_position"] = c.child_position;
      d["child_rotation"] = c.child_rotation;
      d["child_scale"] = c.child_scale;
      d["look_reach"] = py::make_tuple(c.look_reach.x, c.look_reach.y);
      d["shape_region"] = c.shape_region.size();
      d["weight"] = c.weight;
      d["wind_catch"] = c.wind_catch;
      d["push_position"] = c.push_position;
      d["push_rotation"] = c.push_rotation;
      d["own_gravity"] = c.own_gravity;
      d["own_wind"] = c.own_wind;
      d["gravity"] = c.gravity;
      d["wind"] = c.wind;
      d["wind_direction"] = c.wind_direction;
      d["wind_gusts"] = c.wind_gusts;
      d["wind_gust_speed"] = c.wind_gust_speed;
      d["wind_turbulence"] = c.wind_turbulence;
      d["angle_spring"] = spring(c.angle_spring);
      d["position_spring"] = spring(c.position_spring);
      d["scale_spring"] = spring(c.scale_spring);
      result.append(d);
    }
    return result;
  });
  m.def("layer_bone_constraint_set", [bone_or_raise](uint64_t id, const std::string &name, int index, py::dict values) {
    Layer &layer = *layer_find(*current_context().document, id);
    Bone &bone = bone_or_raise(id, name);
    if (index < 0 || index >= int(bone.constraints.size())) {
      throw py::index_error("no constraint " + std::to_string(index));
    }
    BoneConstraint &c = bone.constraints[index];
    const PutBackOnThrow<BoneConstraint> whole(c);
    const auto spring = [](py::handle value, BoneSpring &s) {
      for (const auto &[k, v] : value.cast<py::dict>()) {
        const std::string key = py::str(k);
        if (key == "enabled") {
          s.enabled = v.cast<bool>();
        }
        else if (key == "inertia") {
          s.inertia = std::max(0.0f, v.cast<float>());
        }
        else if (key == "stretch") {
          s.stretch = std::max(0.0f, v.cast<float>());
        }
        else if (key == "use_limit") {
          s.use_limit = v.cast<bool>();
        }
        else if (key == "limit") {
          s.limit = std::max(0.0f, v.cast<float>());
        }
        else if (key == "use_squash_limit") {
          s.use_squash_limit = v.cast<bool>();
        }
        else if (key == "squash_limit") {
          s.squash_limit = std::clamp(v.cast<float>(), 1e-4f, 0.9f);
        }
        else if (key == "settle_speed") {
          s.settle_speed = std::clamp(v.cast<float>(), 0.05f, 20.0f);
        }
        else if (key == "bounce") {
          s.bounce = std::clamp(v.cast<float>(), 0.0f, 0.9f);
        }
        else {
          throw py::key_error("unknown spring setting '" + key + "'");
        }
      }
    };
    for (const auto &[key_obj, value] : values) {
      const std::string key = py::str(key_obj);
      if (key == "enabled") {
        c.enabled = value.cast<bool>();
      }
      else if (key == "influence") {
        c.influence = std::clamp(finite_number(value), 0.0f, 1.0f);
      }
      else if (key == "min_angle") {
        c.min_angle = value.cast<float>();
      }
      else if (key == "max_angle") {
        c.max_angle = value.cast<float>();
      }
      else if (key == "amount") {
        c.amount = value.cast<float>();
      }
      else if (key == "target") {
        const std::string t = value.cast<std::string>();
        const Bone *target = t.empty() ? nullptr : bone_find_by_name(layer, t);
        if (!t.empty() && !target) {
          throw py::key_error("no bone named '" + t + "'");
        }
        c.target = target ? target->id : 0;
      }
      else if (key == "factor") {
        c.factor = value.cast<float>();
      }
      else if (key == "follow_move") {
        /* The old Copy Position's switch: Its Move (Local Space for both, Offset) or To Target (World, replacing). */
        const bool move = value.cast<bool>();
        c.target_space = c.owner_space = move ? BoneSpace::Local : BoneSpace::World;
        c.use_offset = move;
      }
      else if (key == "target_space" || key == "owner_space") {
        BoneSpace space;
        if (!bone_space_from_identifier(value.cast<std::string>(), &space)) {
          throw py::value_error("space must be WORLD, LOCAL_WITH_PARENT or LOCAL");
        }
        (key == "target_space" ? c.target_space : c.owner_space) = space;
      }
      else if (key == "mix_mode") {
        const std::string m = value.cast<std::string>();
        /* Before and After Original add as well in 2D, where turns go one way round. */
        if (m != "REPLACE" && m != "ADD" && m != "BEFORE" && m != "AFTER") {
          throw py::value_error("mix_mode must be REPLACE or ADD");
        }
        c.mix_add = m != "REPLACE";
      }
      else if (key == "use_x" || key == "use_y" || key == "invert_x" || key == "invert_y" || key == "invert" ||
               key == "use_offset" || key == "use_add" || key == "use_make_uniform")
      {
        bool &flag = key == "use_x" ? c.use_x : key == "use_y" ? c.use_y : key == "invert_x" ? c.invert_x :
                     key == "invert_y" ? c.invert_y : key == "invert" ? c.invert : key == "use_offset" ? c.use_offset :
                     key == "use_add" ? c.use_add : c.make_uniform;
        flag = value.cast<bool>();
      }
      else if (key == "power") {
        c.power = std::clamp(finite_number(value), -10.0f, 10.0f);
      }
      else if (key == "head_tail") {
        c.head_tail = std::clamp(finite_number(value), 0.0f, 1.0f);
      }
      else if (key == "delay") {
        c.delay = std::max(0, value.cast<int>());
      }
      else if (key == "ik_head") {
        c.ik_head = value.cast<bool>();
      }
      else if (key == "keep_angle") {
        c.keep_angle = value.cast<bool>();
      }
      else if (key == "soft") {
        c.soft = value.cast<bool>();
      }
      else if (key == "pin") {
        /* "" unpinned, "SCENE", or a bone's name (an IK End then follows that bone). */
        const std::string to = value.cast<std::string>();
        const Bone *t = to.empty() || to == "SCENE" ? nullptr : bone_find_by_name(layer, to);
        if (!to.empty() && to != "SCENE" && !t) {
          throw py::key_error("no bone named '" + to + "'");
        }
        c.pin = to.empty() ? IK_PIN_NONE : t ? float(t->id) : IK_PIN_SCENE;
      }
      else if (key == "shape_layer" || key == "fit_layer") {
        /* A layer by id or name ("" or 0: none). */
        uint64_t found = 0;
        if (py::isinstance<py::str>(value)) {
          const std::string wanted = value.cast<std::string>();
          for (const Layer *l : document_layers_flat(*current_context().document)) {
            if (!wanted.empty() && l->name == wanted) {
              found = l->id;
              break;
            }
          }
          if (!wanted.empty() && !found) {
            throw py::key_error("no layer named '" + wanted + "'");
          }
        }
        else {
          found = value.cast<uint64_t>();
        }
        (key == "shape_layer" ? c.shape_layer : c.fit_layer) = found;
      }
      else if (key == "shape") {
        c.shape_id = value.cast<uint64_t>();
      }
      else if (key == "follow_deform") {
        /* (layer name, modifier name), or None: the point starts at the bone's head. */
        Document &doc = *current_context().document;
        Layer *owner = nullptr;
        Modifier *deform = nullptr;
        if (!value.is_none()) {
          const auto names = value.cast<std::pair<std::string, std::string>>();
          deform = follow_point_find(doc, names.first, names.second, &owner);
          if (!deform) {
            throw py::key_error("no deform '" + names.second + "' on a layer named '" + names.first + "'");
          }
        }
        follow_point_aim(doc, layer, bone, c, owner, deform);
      }
      else if (key == "follow_point") {
        const auto point = value.cast<std::pair<float, float>>();
        Layer *owner = nullptr;
        if (follow_point_modifier(*current_context().document, c, &owner)) {
          follow_point_place(*current_context().document, layer, c, *owner, {point.first, point.second});
        }
      }
      else if (key == "show_follow_point") {
        c.follow_show = value.cast<bool>();
      }
      else if (key == "follow_second") {
        follow_point_count(*current_context().document, layer, bone, c, value.cast<bool>() ? 2 : 1);
      }
      else if (key == "follow_points") {
        const int count = value.cast<int>();
        if (count < 1 || count > 3) {
          throw py::value_error("follow_points is 1, 2 or 3");
        }
        follow_point_count(*current_context().document, layer, bone, c, count);
      }
      else if (key == "follow_point2" || key == "follow_point3") {
        const auto point = value.cast<std::pair<float, float>>();
        Layer *owner = nullptr;
        if (follow_point_modifier(*current_context().document, c, &owner)) {
          follow_point_place(*current_context().document, layer, c, *owner, {point.first, point.second},
                             key == "follow_point3" ? 2 : 1);
        }
      }
      else if (key == "follow_shape_point" || key == "follow_shape_point2" || key == "follow_shape_point3") {
        Document &doc = *current_context().document;
        Layer *owner = nullptr;
        const Modifier *deform = follow_point_modifier(doc, c, &owner);
        const uint64_t point_id = deform ? follow_shape_point(layer_find(doc, deform->deform_layer), deform->deform_shape, value)
                                         : follow_shape_point(nullptr, 0, value);
        follow_point_pick(doc, layer, c, key == "follow_shape_point3" ? 2 : key == "follow_shape_point2" ? 1 : 0, point_id);
      }
      else if (key == "follow_rotation") {
        c.follow_rotation = value.cast<bool>();
      }
      else if (key == "follow_shift" || key == "follow_shift2" || key == "follow_shift3") {
        const auto shift = value.cast<std::pair<float, float>>();
        c.follow_shift_at(key == "follow_shift3" ? 2 : key == "follow_shift2" ? 1 : 0) = {shift.first, shift.second};
      }
      else if (key == "follow_to" || key == "follow_to2" || key == "follow_to3") {
        /* Where it's to show now, in document space: as a drag does. */
        const auto to = value.cast<std::pair<float, float>>();
        const int which = key == "follow_to3" ? 2 : key == "follow_to2" ? 1 : 0;
        c.follow_shift_at(which) =
            follow_point_shift_to(*current_context().document, layer, bone, c, which, {to.first, to.second});
      }
      else if (key == "follow_scale") {
        c.follow_scale = value.cast<bool>();
      }
      else if (key == "follow_scale_mode") {
        const std::string mode = value.cast<std::string>();
        if (mode != "UNIFORM" && mode != "ALONG_LINE") {
          throw py::value_error("follow_scale_mode is UNIFORM or ALONG_LINE");
        }
        c.follow_scale_mode = mode == "ALONG_LINE" ? FollowScaleMode::AlongLine : FollowScaleMode::Uniform;
      }
      else if (key == "follow_volume") {
        c.follow_volume = value.cast<float>();
      }
      else if (key == "fit") {
        const std::string fit = value.cast<std::string>();
        if (fit != "CENTER" && fit != "WHOLE") {
          throw py::value_error("fit is CENTER or WHOLE");
        }
        c.shape_fit = fit == "CENTER" ? ShapeFit::Center : ShapeFit::Whole;
      }
      else if (key == "overlap") {
        c.overlap = std::clamp(finite_number(value), 0.0f, 1.0f);
      }
      else if (key == "softness") {
        c.softness = std::max(0.0f, value.cast<float>());
      }
      else if (key == "affect_transform") {
        c.affect_transform = value.cast<bool>();
      }
      else if (key == "child_position" || key == "child_rotation" || key == "child_scale") {
        (key == "child_position" ? c.child_position : key == "child_rotation" ? c.child_rotation : c.child_scale) =
            value.cast<bool>();
      }
      else if (key == "own_gravity" || key == "own_wind" || key == "own_forces") {
        /* own_forces: both. */
        const Document &doc = *current_context().document;
        if (key != "own_wind") {
          dynamics_use_own_gravity(doc, c, value.cast<bool>());
        }
        if (key != "own_gravity") {
          dynamics_use_own_wind(doc, c, value.cast<bool>());
        }
      }
      else if (key == "weight") {
        c.weight = std::max(0.0f, value.cast<float>());
      }
      else if (key == "wind_catch") {
        c.wind_catch = std::clamp(finite_number(value), 0.0f, 10.0f);
      }
      else if (key == "push_position" || key == "push_rotation") {
        (key == "push_position" ? c.push_position : c.push_rotation) = std::clamp(finite_number(value), -100.0f, 100.0f);
      }
      else if (key == "gravity") {
        c.gravity = value.cast<float>();
        c.own_gravity_set = true;
      }
      else if (key == "wind") {
        c.wind = value.cast<float>();
        c.own_wind_set = true;
      }
      else if (key == "wind_direction") {
        c.wind_direction = value.cast<float>();
        c.own_wind_set = true;
      }
      else if (key == "wind_gusts") {
        c.wind_gusts = std::clamp(finite_number(value), 0.0f, 2.0f);
        c.own_wind_set = true;
      }
      else if (key == "wind_gust_speed") {
        c.wind_gust_speed = std::clamp(finite_number(value), 0.05f, 10.0f);
        c.own_wind_set = true;
      }
      else if (key == "wind_turbulence") {
        c.wind_turbulence = std::clamp(finite_number(value), 0.0f, 2.0f);
        c.own_wind_set = true;
      }
      else if (key == "angle_spring") {
        spring(value, c.angle_spring);
      }
      else if (key == "position_spring") {
        spring(value, c.position_spring);
      }
      else if (key == "scale_spring") {
        spring(value, c.scale_spring);
      }
      else {
        throw py::key_error("unknown constraint setting '" + key + "'");
      }
    }
    /* The change is an edit like any other (keyed when animated), then the frame is worked out
     * again with it. */
    animation_record(*current_context().document);
    animation_evaluate(*current_context().document, current_context().document->frame_current);
    current_context().undo->mark_changed();
  });
  /* R on the selected bones by `angle` radians. */
  m.def("layer_rotate_bones", [layer_or_raise](uint64_t id, float angle) {
    Layer &layer = layer_or_raise(id);
    if (!armature_any_picked(layer)) {
      return false;
    }
    const bool setup = current_context().document->frame_current == 0;
    const std::vector<Bone> original = layer.bones;
    armature_rotate_selected(layer, original, angle, current_context().document->frame_current == 0);
    if (layer.mirror_x) {
      armature_mirror_edits(layer, original, setup);
    }
    current_context().undo->mark_changed();
    return true;
  });
  /* S on the selected bones by `factor` (axis 0, 1 X, 2 Y; squash for S S). */
  m.def("layer_scale_bones", [layer_or_raise](uint64_t id, float factor, int axis, bool squash) {
    Layer &layer = layer_or_raise(id);
    if (!armature_any_picked(layer)) {
      return false;
    }
    const std::vector<Bone> original = layer.bones;
    armature_scale_selected(layer, original, factor, current_context().document->frame_current == 0, axis, squash);
    if (layer.mirror_x) {
      armature_mirror_edits(layer, original, current_context().document->frame_current == 0);
    }
    current_context().undo->mark_changed();
    return true;
  });
  /* G on the selected bones by (dx, dy), in the bone layer's space. */
  m.def("layer_move_bone_ends", [layer_or_raise](uint64_t id, float dx, float dy) {
    Layer &layer = layer_or_raise(id);
    if (!armature_any_picked(layer)) {
      return false;
    }
    const std::vector<Bone> original = layer.bones;
    const bool setup = current_context().document->frame_current == 0;
    armature_grab_selected(layer, original, {dx, dy}, setup);
    if (layer.mirror_x) {
      armature_mirror_edits(layer, original, setup);
    }
    current_context().undo->mark_changed();
    return true;
  });
  /* One G drag through several mouse offsets (each from the drag's start), as the viewport's modal
   * does it: every step starts again from the bones as the drag found them, and action bone actions
   * follow between steps. */
  m.def("layer_drag_bone_ends", [layer_or_raise](uint64_t id, const std::vector<std::pair<float, float>> &offsets) {
    Layer &layer = layer_or_raise(id);
    if (!armature_any_picked(layer)) {
      return false;
    }
    Document &doc = *current_context().document;
    const std::vector<Bone> original = layer.bones;
    const bool setup = doc.frame_current == 0;
    for (const auto &[dx, dy] : offsets) {
      armature_grab_selected(layer, original, {dx, dy}, setup);
      animation_refresh_action_bones(doc);
    }
    current_context().undo->mark_changed();
    return true;
  });
  /* The bone that moves each point of a layer most ("" when none does), and the layer's own bone. */
  m.def("layer_point_bones", [layer_or_raise](uint64_t id) {
    const Document &doc = *current_context().document;
    const Layer &layer = layer_or_raise(id);
    const Layer *armature = layer_armature(doc, layer.id);
    py::list result;
    for (const MeshPoint &p : layer.drawing.points) {
      const BoneWeight *best = nullptr;
      for (const BoneWeight &w : p.weights) {
        if (w.weight > 0.0f && (!best || w.weight > best->weight)) {
          best = &w;
        }
      }
      const Bone *b = armature && best ? bone_find(*armature, best->bone) : nullptr;
      result.append(b ? b->name : std::string());
    }
    return result;
  });
  m.def("layer_parent_bone_deform", [layer_or_raise](uint64_t id) {
    const Layer &l = layer_or_raise(id);
    return std::string(!l.parent_bone_points || l.attached_to_end() ? "LAYER" : "CURVE");
  });
  m.def("layer_parent_bone_ends", [layer_or_raise](uint64_t id) {
    const Layer &l = layer_or_raise(id);
    return py::make_tuple(l.parent_bone_head, l.parent_bone_tail);
  });
  m.def("layer_parent_bone_attach", [layer_or_raise](uint64_t id) {
    const Layer &l = layer_or_raise(id);
    const char *at = l.parent_bone_attach == BoneAttach::Head ? "HEAD" : l.parent_bone_attach == BoneAttach::Tail ? "TAIL" : "BODY";
    const char *turn = l.parent_bone_turn == BoneAttachTurn::Half ? "HALF" : l.parent_bone_turn == BoneAttachTurn::None ? "NONE" : "BONE";
    return py::make_tuple(std::string(at), std::string(turn));
  });
  /* The bones a Deform: Curve drawing bends along, head to tail (empty: one straight bone moves all of it). */
  m.def("layer_parent_bone_chain", [layer_or_raise](uint64_t id) {
    const Document &doc = *current_context().document;
    const Layer &layer = layer_or_raise(id);
    py::list result;
    if (const Layer *armature = layer_armature(doc, layer.id)) {
      for (const size_t i : layer_curve_chain(*armature, layer)) {
        result.append(armature->bones[i].name);
      }
    }
    return result;
  });
  /* A bone's curve as it shows now (bone layer space): head, head handle, tail handle, tail; and as it rests. */
  m.def("bone_curve_controls", [layer_or_raise](uint64_t id, const std::string &name, bool rest) {
    const Document &doc = *current_context().document;
    const Layer &armature = layer_or_raise(id);
    py::list result;
    for (size_t i = 0; i < armature.bones.size(); i++) {
      if (armature.bones[i].name == name) {
        const std::vector<BonePose> poses = armature_pose(armature, doc.frame_current == 0);
        for (const float2 p : bone_curve_controls(armature, poses, i, rest, doc.frame_current == 0)) {
          result.append(py::make_tuple(p.x, p.y));
        }
        return result;
      }
    }
    throw py::key_error(name);
  }, py::arg("id"), py::arg("name"), py::arg("rest") = false);
  m.def("layer_parent_bone", [layer_or_raise](uint64_t id) {
    const Document &doc = *current_context().document;
    const Layer &layer = layer_or_raise(id);
    const Layer *armature = layer_armature(doc, layer.id);
    const Bone *b = armature ? bone_find(*armature, layer.parent_bone) : nullptr;
    return b ? b->name : std::string();
  });
  /* A bone layer's bone collections, in list order. */
  m.def("layer_bone_collections", [layer_or_raise](uint64_t id) {
    const Document &doc = *current_context().document;
    const Layer &armature = layer_or_raise(id);
    py::list result;
    {
      py::list bones, drawings;
      for (const Bone &b : armature.bones) {
        bones.append(b.name);
      }
      for (const Layer *l : document_layers_flat(doc)) {
        const Layer *owner = l->edit_with_bones ? layer_armature(doc, l->id) : nullptr;
        if (owner && owner->id == armature.id) {
          drawings.append(l->name);
        }
      }
      py::dict d;
      d["name"] = BONE_COLLECTION_ALL;
      d["visible"] = armature.all_bones_visible;
      d["solo"] = armature.all_bones_solo;
      d["shown"] = bone_collection_all_shown(armature);
      d["active"] = !bone_collection_find(armature, armature.active_collection);
      d["bones"] = bones;
      d["layers"] = drawings;
      d["fixed"] = true;
      result.append(d);
    }
    for (const BoneCollection &c : armature.bone_collections) {
      py::list bones, drawings;
      for (const Bone &b : armature.bones) {
        if (std::find(b.collections.begin(), b.collections.end(), c.id) != b.collections.end()) {
          bones.append(b.name);
        }
      }
      for (const Layer *l : document_layers_flat(doc)) {
        const Layer *owner = layer_armature(doc, l->id);
        if (owner && owner->id == armature.id && l->edit_with_bones &&
            std::find(l->collections.begin(), l->collections.end(), c.id) != l->collections.end())
        {
          drawings.append(l->name);
        }
      }
      py::dict d;
      d["name"] = collection_name(doc, c.id);
      d["visible"] = c.visible;
      d["solo"] = c.solo;
      d["shown"] = bone_collection_shown(armature, c);
      d["active"] = c.id == armature.active_collection;
      d["bones"] = bones;
      d["layers"] = drawings;
      d["fixed"] = false;
      result.append(d);
    }
    return result;
  });
  /* The collections a layer is in, and whether its points are edited along with the bones now. */
  m.def("layer_collections", [layer_or_raise](uint64_t id) {
    const Document &doc = *current_context().document;
    const Layer &layer = layer_or_raise(id);
    py::list names;
    for (const std::string &name : collection_names(doc, layer.collections)) {
      names.append(name);
    }
    return py::make_tuple(names, layer_edited_with_bones(doc, layer));
  });
  /* The document's collections, by name, in the order made. */
  m.def("document_collections", [] {
    std::vector<std::string> names;
    for (const Collection &c : current_context().document->collections) {
      names.push_back(c.name);
    }
    return names;
  });
  /* The paths of the layer's channels keyed at `frame` (the timeline's Keyed Here list). */
  m.def("layer_keyed_at", [layer_or_raise](uint64_t id, int frame) {
    std::vector<std::string> paths;
    for (const auto &[layer, path] : layers_keyed_at({&layer_or_raise(id)}, KeyFilter(), frame)) {
      paths.push_back(path);
    }
    return paths;
  });
  /* The group whose Parent Bone overrides the layer's ("" when none). */
  m.def("layer_parent_bone_group", [layer_or_raise](uint64_t id) {
    const Layer *group = layer_binding_group(*current_context().document, layer_or_raise(id).id);
    return group ? group->name : std::string();
  });
  /* Where a point of the layer (layer space) shows in the document, bones included. */
  /* Where the layer's points and handles show, bones and parents included (document space): the
   * points, and each curve's [(point, handle in, handle out, aligned, index)] and whether it closes. `index` is the
   * point's place in the curve (what place_handle takes). */
  m.def("layer_shown", [layer_or_raise](uint64_t id) {
    const Document &doc = *current_context().document;
    const Layer &layer = layer_or_raise(id);
    const VectorDrawing &drawing = layer_drawing(doc, layer);
    std::vector<Transform2D> skins = layer_point_skins(doc, layer);
    skins.resize(drawing.points.size());
    const Transform2D world = layer_world_transform(doc, layer.id);
    const auto shown = [&](int point, float2 p) { return world.apply(skins[size_t(point)].apply(p)); };
    const bool fitted = layer_handles_fitted(doc, layer);
    py::list points;
    for (int i = 0; i < int(drawing.points.size()); i++) {
      const float2 q = shown(i, drawing.points[size_t(i)].pos);
      points.append(py::make_tuple(q.x, q.y));
    }
    py::list curves;
    for (size_t c = 0; c < drawing.curves.size(); c++) {
      const Curve &curve = drawing.curves[c];
      py::list cps;
      for (int i = 0; i < int(curve.points.size()); i++) {
        const CurvePoint &cp = curve.points[size_t(i)];
        /* Fitted by a Resample Self, a handle's end shows where the stack puts it, as in the viewport. */
        const auto end = [&](bool pre) {
          const float2 stored_end = curve_handle(drawing, curve, i, pre);
          return fitted ? world.apply(layer_places_shown(doc, layer, {{cp.point, stored_end}})[0]) : shown(cp.point, stored_end);
        };
        const float2 in = end(true), out = end(false);
        cps.append(py::make_tuple(cp.point, py::make_tuple(in.x, in.y), py::make_tuple(out.x, out.y), cp.aligned, i));
      }
      curves.append(py::make_tuple(cps, curve.closed));
    }
    return py::make_tuple(points, curves);
  }, py::arg("id"));
  /* Moves a point (or one handle) so it shows at a document-space place: the bones' bend undone, as
   * a G drag places it. */
  const auto stored_at = [](const Document &doc, const Layer &layer, int point, std::pair<float, float> at) {
    std::vector<Transform2D> skins = layer_point_skins(doc, layer);
    skins.resize(layer.drawing.points.size());
    const float2 in_layer = layer_world_transform(doc, layer.id).inverted().apply({at.first, at.second});
    return skins[size_t(point)].inverted().apply(in_layer);
  };
  m.def("layer_place_point", [layer_or_raise, stored_at](uint64_t id, int index, std::pair<float, float> at) {
    Layer &layer = layer_or_raise(id);
    if (layer.is_reference() && !layer.reference.edit_points) {
      throw py::value_error("This copy's points are locked (reference_set edit_points=1 unlocks them)");
    }
    if (index < 0 || index >= int(layer.drawing.points.size())) {
      throw py::index_error("no point " + std::to_string(index));
    }
    const Document &doc = *current_context().document;
    const float2 was = layer.drawing.points[size_t(index)].pos;
    layer.drawing.points[size_t(index)].pos = stored_at(doc, layer, index, at);
    std::vector<Transform2D> skins = layer_point_skins(doc, layer);
    skins.resize(layer.drawing.points.size());
    const float2 in_layer = layer_world_transform(doc, layer.id).inverted().apply({at.first, at.second});
    layer_points_settle(doc, layer, {{index, in_layer, skins[size_t(index)].inverted(),
                                      length(layer.drawing.points[size_t(index)].pos - was), was, true}});
    current_context().undo->mark_changed();
  });
  m.def("layer_place_handle", [layer_or_raise, stored_at](uint64_t id, int curve_index, int index, const std::string &side,
                                                         std::pair<float, float> at, bool keep_other) {
    Layer &layer = layer_or_raise(id);
    if (layer.is_reference() && !layer.reference.edit_points) {
      throw py::value_error("This copy's points are locked (reference_set edit_points=1 unlocks them)");
    }
    VectorDrawing &drawing = layer.drawing;
    if (curve_index < 0 || curve_index >= int(drawing.curves.size()) || index < 0 ||
        index >= int(drawing.curves[size_t(curve_index)].points.size()))
    {
      throw py::index_error("no such curve point");
    }
    if (side != "IN" && side != "OUT") {
      throw py::value_error("side must be 'IN' or 'OUT'");
    }
    Curve &curve = drawing.curves[size_t(curve_index)];
    const Document &doc = *current_context().document;
    const float2 was = curve_handle(drawing, curve, index, side == "IN");
    float2 stored = stored_at(doc, layer, curve.points[size_t(index)].point, at);
    /* Bent by a deform, it shows as no skin takes back: changed by as much as it is moved, as a drag does. */
    const bool fitted = layer_handles_fitted(doc, layer);
    if (fitted) {
      const float2 in_layer = layer_world_transform(doc, layer.id).inverted().apply({at.first, at.second});
      const StackPlace place{curve.points[size_t(index)].point, was};
      stored = was + layer_place_unskin(doc, layer, place).apply_vector(in_layer - layer_places_shown(doc, layer, {place})[0]);
    }
    else if (doc.frame_current != 0 && layer_has_modifier_effect(doc, layer, false)) {
      const VectorDeformWireScope wire;
      const VectorDrawing shown = layer_evaluated_drawing(doc, layer, false);
      if (curve_index < int(shown.curves.size()) && shown.curves[size_t(curve_index)].points.size() == curve.points.size()) {
        std::vector<Transform2D> skins = layer_point_skins(doc, layer);
        skins.resize(drawing.points.size());
        const float2 in_layer = layer_world_transform(doc, layer.id).inverted().apply({at.first, at.second});
        /* Where it shows: as bent at its point, less the edit wire's fit (CurvePoint::wire_fit_in). */
        const CurvePoint &shown_cp = shown.curves[size_t(curve_index)].points[size_t(index)];
        const float2 from = curve_handle(shown, shown.curves[size_t(curve_index)], index, side == "IN") -
                            (side == "IN" ? shown_cp.wire_fit_in : shown_cp.wire_fit_out);
        stored = curve_handle(drawing, curve, index, side == "IN") +
                 skins[size_t(curve.points[size_t(index)].point)].inverted().apply_vector(in_layer - from);
      }
    }
    curve_point_move_handle(drawing, curve, index, side == "IN", stored, keep_other);
    /* As an Alt drag: the line broken, the point no longer aligned, or the next move would swing the other handle. */
    const CurvePoint &moved = curve.points[size_t(index)];
    if (keep_other && moved.aligned &&
        dot(moved.handle_in, moved.handle_out) > -0.9999f * length(moved.handle_in) * length(moved.handle_out))
    {
      curve.points[size_t(index)].aligned = false;
    }
    {
      std::vector<Transform2D> skins = layer_point_skins(doc, layer);
      skins.resize(drawing.points.size());
      const float2 in_layer = layer_world_transform(doc, layer.id).inverted().apply({at.first, at.second});
      const StackPlace place{curve.points[size_t(index)].point, was};
      layer_handles_settle(doc, layer, {{curve_index, index, side == "IN", keep_other, in_layer,
                                         fitted ? layer_place_unskin(doc, layer, place)
                                                : skins[size_t(curve.points[size_t(index)].point)].inverted(),
                                         length(stored - was)}});
    }
    current_context().undo->mark_changed();
  });

  m.def("layer_to_document", [layer_or_raise](uint64_t id, std::pair<float, float> p) {
    const float2 q = layer_world_transform(*current_context().document, layer_or_raise(id).id).apply({p.first, p.second});
    return py::make_tuple(q.x, q.y);
  });

  /* Point groups: [(name, {point index: weight}, locked)], and the active one's index. */
  m.def("layer_point_groups", [layer_or_raise](uint64_t id) {
    const VectorDrawing &d = layer_or_raise(id).drawing;
    py::list groups;
    for (const PointGroup &g : d.groups) {
      py::dict members;
      for (int i = 0; i < int(d.points.size()); i++) {
        if (const auto it = g.weights.find(d.points[size_t(i)].id); it != g.weights.end()) {
          members[py::int_(i)] = it->second;
        }
      }
      groups.append(py::make_tuple(g.name, members, g.locked));
    }
    return py::make_tuple(groups, d.active_group);
  });

  /* Extrude's first step (E before the move): new points past the selected open ends, or branching from other
   * selected points; they become the selection. Returns their indices. */
  m.def("layer_extrude_selected", [layer_or_raise](uint64_t id) {
    Context &C = current_context();
    Layer &layer = layer_or_raise(id);
    if (!layer.has_drawing() || layer.is_reference()) {
      throw py::value_error("Only a vector layer's own points extrude");
    }
    const std::vector<int> added = drawing_extrude_selected(layer.drawing, C.wm->tool_settings.style);
    C.undo->mark_changed();
    return added;
  });
  /* A shape's runs (its connected pieces, each drawn as a line of its own): [[(curve, segment), ...], ...]. */
  m.def("layer_shape_runs", [layer_or_raise](uint64_t id, int shape) {
    const VectorDrawing &d = layer_or_raise(id).drawing;
    if (shape < 0 || shape >= int(d.shapes.size())) {
      throw py::index_error("Shape index out of range");
    }
    py::list runs;
    for (const Shape &run : shape_runs(d, d.shapes[size_t(shape)])) {
      py::list edges;
      for (const ShapeEdge &e : run.edges) {
        edges.append(py::make_tuple(e.curve, e.segment));
      }
      runs.append(edges);
    }
    return runs;
  });
  /* Grids: [(name, columns, rows, [node point index, row by row from the bottom])]. */
  m.def("layer_grids", [layer_or_raise](uint64_t id) {
    const VectorDrawing &d = layer_or_raise(id).drawing;
    py::list grids;
    for (const DrawingGrid &g : d.grids) {
      py::list nodes;
      for (const uint64_t node : g.nodes) {
        nodes.append(drawing_point_index(d, node));
      }
      grids.append(py::make_tuple(g.name, g.columns, g.rows, nodes));
    }
    return grids;
  });
  /* Where a grid takes a place: from where its setup (frame 0) has it to where the grid shows now. */
  m.def("layer_grid_map", [layer_or_raise](uint64_t id, int grid, float x, float y) {
    const Document &doc = *current_context().document;
    const Layer &layer = layer_or_raise(id);
    if (grid < 0 || grid >= int(layer.drawing.grids.size())) {
      throw py::index_error("Grid index out of range");
    }
    const VectorDrawing rest = layer_setup_drawing_placed(doc, layer, false);
    const VectorDrawing bent = layer_evaluated_drawing(doc, layer, false);
    const float2 q = grid_map(rest, bent, layer.drawing.grids[size_t(grid)], {x, y});
    return py::make_tuple(q.x, q.y);
  });

  /* --- Modifiers and the evaluated drawing ------------------------------------------------ */
  m.def("layer_modifiers", [layer_or_raise](uint64_t id) {
    py::list result;
    for (const Modifier &mod : layer_or_raise(id).modifiers) {
      py::dict d;
      d["type"] = mod.type == ModifierType::Armature    ? "ARMATURE"
                  : mod.type == ModifierType::Boolean   ? "BOOLEAN"
                  : mod.type == ModifierType::Bevel     ? "BEVEL"
                  : mod.type == ModifierType::Resample ? "RESAMPLE"
                                                        : deform_type_id(mod.type);
      if (mod.type == ModifierType::Armature) {
        const Document &doc = *current_context().document;
        const Layer &layer = layer_or_raise(id);
        const Layer *rig = layer_armature(doc, id), *group = rig ? layer_binding_group(doc, id) : nullptr;
        const Bone *bone = rig ? bone_find(*rig, layer.parent_bone) : nullptr;
        d["follow"] = layer.parent_bone != 0 || !layer.has_drawing() ? "BONE" : "WEIGHTS";
        d["bone"] = bone ? bone->name : std::string();
        d["set_aside_by"] = group ? group->name : std::string();
        d["in_bone_group"] = rig != nullptr;
      }
      if (modifier_is_deform(mod.type)) {
        const Document &doc = *current_context().document;
        const Layer *target = layer_find(doc, mod.deform_layer);
        d["layer"] = target ? target->name : std::string();
        std::string shape;
        if (target) {
          if (const int k = drawing_shape_index(target->drawing, mod.deform_shape); k >= 0) {
            shape = target->drawing.shapes[size_t(k)].name;
          }
        }
        d["shape"] = shape;
        d["kind"] = deform_kind_name(vector_deform_kind(doc, layer_or_raise(id), mod));
        d["fits"] = deform_type_id(vector_deform_fitting_type(doc, layer_or_raise(id), mod));
        d["sparse"] = vector_deform_sparse(doc, layer_or_raise(id), mod);
        d["strength"] = mod.deform_strength;
        d["precision"] = mod.deform_precision;
        d["stretch"] = mod.deform_stretch;
        /* Its two ends as point numbers on the shape's layer, None when it has no Part (or they are gone). */
        d["part"] = py::none();
        if (target && mod.deform_part_from != 0) {
          const int from = drawing_point_index(target->drawing, mod.deform_part_from);
          const int to = drawing_point_index(target->drawing, mod.deform_part_to);
          if (from >= 0 && to >= 0) {
            d["part"] = py::make_tuple(from, to);
          }
        }
        d["resample_self"] = mod.deform_resample_self;
        if (mod.type == ModifierType::FollowDeform) {
          const VectorDrawing &own = layer_or_raise(id).drawing;
          const int limit_shape = drawing_shape_index(own, mod.follow_limit_shape);
          d["limit"] = mod.follow_limit == FollowLimit::Shape ? "SHAPE" : mod.follow_limit == FollowLimit::Group ? "GROUP" : "NONE";
          d["limit_shape"] = limit_shape >= 0 ? own.shapes[size_t(limit_shape)].name : std::string();
          d["limit_group"] = mod.follow_limit_group;
          d["limit_invert"] = mod.follow_limit_invert;
        }
        d["split"] = mod.subdiv_by_length ? "LENGTH" : "COUNT";
        d["spacing"] = mod.subdiv_spacing;
        d["pieces"] = mod.subdiv_pieces;
        d["cage_method"] = cage_method_id(mod.deform_cage_method);
        d["mesh_method"] = mesh_method_id(mod.deform_mesh_method);
        d["smooth"] = mod.deform_smooth;
        d["blend"] = mod.deform_blend;
        d["range"] = mod.deform_range;
        d["falloff"] = mod.deform_falloff;
        d["envelope_method"] = envelope_method_id(mod.deform_envelope_method);
        d["pre_blend"] = mod.deform_pre_blend;
        d["post_blend"] = mod.deform_post_blend;
        d["curve_method"] = curve_method_id(mod.deform_curve_method);
        d["even_spacing"] = mod.deform_even_spacing;
        if (mod.type == ModifierType::FollowDeform) {
          const auto pair = [](float2 v) { return py::make_tuple(v.x, v.y); };
          d["point"] = pair(mod.deform_point);
          d["point2"] = pair(mod.deform_point2);
          d["show_point"] = mod.deform_show_point;
          d["second"] = mod.deform_two;
          d["rotation"] = mod.deform_rotation;
          d["scale"] = mod.deform_scale;
          d["shift"] = pair(mod.deform_shift);
          d["shift2"] = pair(mod.deform_shift2);
          /* A point of the shape it sits on, by its number on the shape's layer: None for its own place. */
          d["shape_point"] = follow_shape_point_number(target, mod.deform_point_id);
          d["shape_point2"] = follow_shape_point_number(target, mod.deform_point2_id);
        }
      }
      if (mod.type == ModifierType::Resample) {
        d["split"] = mod.subdiv_by_length ? "LENGTH" : "COUNT";
        d["spacing"] = mod.subdiv_spacing;
        d["render_spacing"] = mod.subdiv_render_spacing;
        d["pieces"] = mod.subdiv_pieces;
        d["max_pieces"] = mod.subdiv_max_pieces;
        d["weights"] = mod.subdiv_from_bones ? "BONES" : "BLEND";
        d["preserve_volume"] = mod.subdiv_preserve_volume;
        d["group"] = mod.subdiv_group;
      }
      if (mod.type == ModifierType::Bevel) {
        d["limit"] = mod.bevel_limit == BevelLimit::Group ? "GROUP" : mod.bevel_limit == BevelLimit::None ? "NONE" : "ANGLE";
        d["width_type"] = mod.bevel_width == BevelWidth::Width   ? "WIDTH"
                          : mod.bevel_width == BevelWidth::Depth   ? "DEPTH"
                          : mod.bevel_width == BevelWidth::Percent ? "PERCENT"
                                                                   : "OFFSET";
        d["angle"] = mod.bevel_angle * 180.0f / 3.1415927f;
        d["group"] = mod.bevel_group;
        d["amount"] = mod.bevel_amount;
        d["profile"] = mod.bevel_profile;
        d["clamp"] = mod.bevel_clamp;
      }
      d["name"] = mod.name;
      d["show"] = mod.show;
      /* The names from before the one eye, for scripts that read them. */
      d["show_viewport"] = mod.show;
      d["show_render"] = mod.show;
      if (modifier_makes_points(mod)) {
        d["show_points"] = mod.show_points;
      }
      if (modifier_bends(mod.type)) {
        d["show_mesh"] = mod.show_mesh;
      }
      if (mod.type == ModifierType::Boolean) {
        const Document &doc = *current_context().document;
        const Layer &self = layer_or_raise(id);
        const auto shape_names = [](const Layer *l, const std::vector<uint64_t> &ids) {
          py::list names;
          for (const uint64_t sid : ids) {
            for (const Shape &s : l ? l->drawing.shapes : std::vector<Shape>()) {
              if (s.id == sid) {
                names.append(s.name);
              }
            }
          }
          return names;
        };
        py::list targets;
        py::dict target_shapes;
        py::list target_settings;
        for (const MergeTarget &t : mod.merge_targets) {
          const Layer *l = layer_find(doc, t.layer);
          targets.append(l ? l->name : std::string());
          if (l) {
            target_shapes[py::str(l->name)] = shape_names(l, t.shapes);
          }
          py::dict ts;
          ts["layer"] = l ? l->name : std::string();
          ts["operation"] = shape_op_id(t.op);
          ts["smoothing"] = t.smoothing;
          ts["show"] = t.show;
          ts["use_parent_line"] = t.use_parent_line;
          target_settings.append(ts);
        }
        d["targets"] = targets;
        d["target_shapes"] = target_shapes;
        /* Each target's Operation, Smoothing, eye and Use Parent Line, in the targets' order. */
        d["target_settings"] = target_settings;
        d["shapes"] = shape_names(&self, mod.merge_shapes);
      }
      result.append(d);
    }
    return result;
  });
  /* A deform modifier's weight for each of the layer's own points, before Strength: 1 once it has a shape to follow. */
  m.def(
      "layer_deform_weights",
      [layer_or_raise](uint64_t id, int index) {
        Layer &layer = layer_or_raise(id);
        if (index < 0 || index >= int(layer.modifiers.size()) ||
            !modifier_is_deform(layer.modifiers[size_t(index)].type))
        {
          throw py::index_error("no deform modifier (Curve, Cage or Mesh Deform) " + std::to_string(index));
        }
        return vector_deform_weights(*current_context().document, layer, layer.modifiers[size_t(index)]);
      },
      py::arg("id"), py::arg("index"));
  m.def("layer_deform_range_view", [layer_or_raise](uint64_t id, int index, const std::string &what) -> py::object {
    Layer &layer = layer_or_raise(id);
    if (index < 0 || index >= int(layer.modifiers.size()) || !modifier_is_deform(layer.modifiers[size_t(index)].type)) {
      throw py::index_error("no deform modifier (Curve, Cage or Mesh Deform) " + std::to_string(index));
    }
    const Document &doc = *current_context().document;
    const Modifier &mod = layer.modifiers[size_t(index)];
    DeformRangeView view;
    const bool made = what == "BLEND"   ? vector_deform_blend_view(doc, layer, mod, view) :
                      what == "FALLOFF" ? vector_deform_falloff_view(doc, layer, mod, view) :
                                          vector_deform_range_view(doc, layer, mod, view);
    if (!made) {
      return py::none();
    }
    py::list at;
    for (size_t k = 0; k < view.at.size(); k++) {
      at.append(py::make_tuple(view.at[k].x, view.at[k].y, view.say[k]));
    }
    return py::make_tuple(at, view.quads.size(), view.limit.size());
  });
  m.def("layer_deform_grid_view", [layer_or_raise](uint64_t id, int index) -> py::object {
    Layer &layer = layer_or_raise(id);
    if (index < 0 || index >= int(layer.modifiers.size()) || !modifier_bends(layer.modifiers[size_t(index)].type)) {
      throw py::index_error("no Curve, Cage or Mesh Deform " + std::to_string(index));
    }
    DeformGridView grid;
    if (!vector_deform_grid_view(*current_context().document, layer, layer.modifiers[size_t(index)], grid)) {
      return py::none();
    }
    py::list lines;
    for (const std::vector<float2> &line : grid.lines) {
      py::list l;
      for (const float2 p : line) {
        l.append(py::make_tuple(p.x, p.y));
      }
      lines.append(l);
    }
    return py::make_tuple(lines, grid.columns, grid.rows, py::make_tuple(grid.start.x, grid.start.y), grid.cell,
                          grid.bent);
  });
  m.def("layer_modifier_set", [layer_or_raise](uint64_t id, int index, py::dict values) {
    Layer &layer = layer_or_raise(id);
    if (index < 0 || index >= int(layer.modifiers.size())) {
      throw py::index_error("no modifier " + std::to_string(index));
    }
    Modifier &mod = layer.modifiers[index];
    const Modifier before = mod;
    const PutBackOnThrow<Modifier> whole(mod);
    bool type_given = false;
    for (const auto &[key_obj, value] : values) {
      const std::string key = py::str(key_obj);
      if (key == "show" || key == "show_viewport" || key == "show_render") {
        mod.show = value.cast<bool>();
      }
      else if (mod.type == ModifierType::FollowDeform && key == "limit") {
        const std::string limit = value.cast<std::string>();
        if (limit != "NONE" && limit != "SHAPE" && limit != "GROUP") {
          throw py::value_error("limit is NONE, SHAPE or GROUP");
        }
        mod.follow_limit = limit == "SHAPE" ? FollowLimit::Shape : limit == "GROUP" ? FollowLimit::Group : FollowLimit::None;
      }
      else if (mod.type == ModifierType::FollowDeform && key == "limit_shape") {
        const std::string name = value.cast<std::string>();
        /* A shape just drawn from Python has no id yet. */
        drawing_ensure_ids(layer.drawing);
        const auto shape = std::find_if(layer.drawing.shapes.begin(), layer.drawing.shapes.end(),
                                        [&](const Shape &s) { return s.name == name; });
        if (!name.empty() && shape == layer.drawing.shapes.end()) {
          throw py::value_error("no shape '" + name + "' on this layer");
        }
        mod.follow_limit_shape = shape == layer.drawing.shapes.end() ? 0 : shape->id;
      }
      else if (mod.type == ModifierType::FollowDeform && key == "limit_group") {
        mod.follow_limit_group = value.cast<std::string>();
      }
      else if (mod.type == ModifierType::FollowDeform && key == "limit_invert") {
        mod.follow_limit_invert = value.cast<bool>();
      }
      else if (key == "show_points" && modifier_makes_points(mod)) {
        mod.show_points = value.cast<bool>();
      }
      else if (key == "show_mesh" && modifier_bends(mod.type)) {
        mod.show_mesh = value.cast<bool>();
      }
      else if (key == "name") {
        mod.name = value.cast<std::string>();
      }
      else if (mod.type == ModifierType::Boolean && key == "smoothing") {
        /* Every target's (each has its own: object.modifier_boolean_set with target= for one). */
        for (MergeTarget &t : mod.merge_targets) {
          t.smoothing = std::clamp(value.cast<float>(), 0.0f, SHAPE_SMOOTHING_MAX);
        }
      }
      else if (mod.type == ModifierType::Bevel && key == "limit") {
        const std::string limit = value.cast<std::string>();
        if (limit != "ANGLE" && limit != "GROUP" && limit != "NONE") {
          throw py::value_error("limit is NONE, ANGLE or GROUP");
        }
        mod.bevel_limit = limit == "GROUP" ? BevelLimit::Group : limit == "NONE" ? BevelLimit::None : BevelLimit::Angle;
      }
      else if (mod.type == ModifierType::Bevel && key == "width_type") {
        const std::string width = value.cast<std::string>();
        if (width == "OFFSET") mod.bevel_width = BevelWidth::Offset;
        else if (width == "WIDTH") mod.bevel_width = BevelWidth::Width;
        else if (width == "DEPTH") mod.bevel_width = BevelWidth::Depth;
        else if (width == "PERCENT") mod.bevel_width = BevelWidth::Percent;
        else throw py::value_error("width_type is OFFSET, WIDTH, DEPTH or PERCENT");
      }
      else if (mod.type == ModifierType::Bevel && key == "angle") {
        mod.bevel_angle = std::clamp(finite_number(value), 0.0f, 180.0f) * 3.1415927f / 180.0f;
      }
      else if (mod.type == ModifierType::Bevel && key == "group") {
        mod.bevel_group = value.cast<std::string>();
      }
      else if (mod.type == ModifierType::Bevel && key == "amount") {
        mod.bevel_amount = std::max(0.0f, value.cast<float>());
      }
      else if (mod.type == ModifierType::Bevel && key == "profile") {
        mod.bevel_profile = std::clamp(finite_number(value), 0.0f, 1.0f);
      }
      else if (mod.type == ModifierType::Bevel && key == "clamp") {
        mod.bevel_clamp = value.cast<bool>();
      }
      else if ((mod.type == ModifierType::Resample || modifier_is_deform(mod.type)) && key == "split") {
        const std::string split = value.cast<std::string>();
        if (split != "LENGTH" && split != "COUNT") {
          throw py::value_error("split is LENGTH or COUNT");
        }
        mod.subdiv_by_length = split == "LENGTH";
      }
      else if ((mod.type == ModifierType::Resample || modifier_is_deform(mod.type)) && key == "spacing") {
        mod.subdiv_spacing = std::max(1e-4f, value.cast<float>());
      }
      else if (mod.type == ModifierType::Resample && key == "render_spacing") {
        mod.subdiv_render_spacing = std::max(0.0f, value.cast<float>());
      }
      else if ((mod.type == ModifierType::Resample || modifier_is_deform(mod.type)) && key == "pieces") {
        mod.subdiv_pieces = std::clamp(value.cast<int>(), 1, 256);
      }
      else if (mod.type == ModifierType::Resample && key == "max_pieces") {
        mod.subdiv_max_pieces = std::clamp(value.cast<int>(), 1, 256);
      }
      else if (mod.type == ModifierType::Resample && key == "weights") {
        const std::string w = value.cast<std::string>();
        if (w != "BLEND" && w != "BONES") {
          throw py::value_error("weights is BLEND or BONES");
        }
        mod.subdiv_from_bones = w == "BONES";
      }
      else if (mod.type == ModifierType::Resample && key == "preserve_volume") {
        mod.subdiv_preserve_volume = value.cast<bool>();
      }
      else if (mod.type == ModifierType::Resample && key == "group") {
        mod.subdiv_group = value.cast<std::string>();
      }
      else if (mod.type == ModifierType::FollowDeform &&
               (key == "point" || key == "point2" || key == "shift" || key == "shift2")) {
        const auto v = value.cast<std::pair<float, float>>();
        (key == "point"    ? mod.deform_point
         : key == "point2" ? mod.deform_point2
         : key == "shift"  ? mod.deform_shift
                           : mod.deform_shift2) = {v.first, v.second};
      }
      else if (mod.type == ModifierType::FollowDeform && (key == "point_to" || key == "point2_to")) {
        /* Where it's to show now, in document space: as a drag does. */
        const auto v = value.cast<std::pair<float, float>>();
        const Document &doc = *current_context().document;
        const Layer &self = layer_or_raise(id);
        const bool second = key == "point2_to";
        const float2 to = layer_world_transform(doc, id).inverted().apply({v.first, v.second});
        (second ? mod.deform_shift2 : mod.deform_shift) = vector_deform_follow_shift(doc, self, mod, second, to);
      }
      else if (mod.type == ModifierType::FollowDeform && (key == "shape_point" || key == "shape_point2")) {
        Document &doc = *current_context().document;
        const uint64_t point_id = follow_shape_point(layer_find(doc, mod.deform_layer), mod.deform_shape, value);
        vector_deform_follow_pick(doc, layer_or_raise(id), mod, key == "shape_point2", point_id);
      }
      else if (mod.type == ModifierType::FollowDeform && key == "show_point") {
        mod.deform_show_point = value.cast<bool>();
      }
      else if (mod.type == ModifierType::FollowDeform && key == "second") {
        vector_deform_follow_two(mod, value.cast<bool>());
      }
      else if (mod.type == ModifierType::FollowDeform && key == "rotation") {
        mod.deform_rotation = value.cast<bool>();
      }
      else if (mod.type == ModifierType::FollowDeform && key == "scale") {
        mod.deform_scale = value.cast<bool>();
      }
      else if (mod.type == ModifierType::FollowDeform && key == "type") {
        throw py::value_error("Follow Deform stays Follow Deform");
      }
      else if (modifier_is_deform(mod.type) && key == "type") {
        /* Change Type: another deform, keeping its settings and painted weights. */
        type_given = true;
        const std::string type = value.cast<std::string>();
        if (type == "ENVELOPE_DEFORM") {
          /* Envelope Deform was a modifier of its own: now Curve or Cage Deform, by the shape, with Envelope. */
          mod.deform_curve_method = CurveMethod::Envelope;
          mod.deform_cage_method = CageMethod::Envelope;
          if (mod.type != ModifierType::CurveDeform && mod.type != ModifierType::CageDeform) {
            deform_type_set(mod, ModifierType::CurveDeform);
          }
          vector_deform_envelope_retype(*current_context().document, layer, mod);
        }
        else {
          if (type != "CURVE_DEFORM" && type != "CAGE_DEFORM" && type != "MESH_DEFORM") {
            throw py::value_error("a deform's type is CURVE_DEFORM, CAGE_DEFORM or MESH_DEFORM (ENVELOPE_DEFORM: "
                                  "Curve or Cage Deform, by the shape, with the Envelope method)");
          }
          deform_type_set(mod, type == "CURVE_DEFORM"  ? ModifierType::CurveDeform
                               : type == "CAGE_DEFORM" ? ModifierType::CageDeform
                                                       : ModifierType::MeshDeform);
        }
      }
      else if (modifier_is_deform(mod.type) && key == "layer") {
        const std::string name = value.cast<std::string>();
        const Layer *target = nullptr;
        for (const Layer *l : document_layers_flat(*current_context().document)) {
          target = !target && l->name == name ? l : target;
        }
        if (!name.empty() && (!target || !target->has_drawing() || target->id == layer.id)) {
          throw py::value_error("A deform's shape is on another drawing layer: no layer '" + name + "'");
        }
        if (target && target->frame_by_frame) {
          throw py::value_error("Frame by Frame drawings can't drive a deform");
        }
        mod.deform_layer = target ? target->id : 0;
        mod.deform_shape = 0;
        mod.deform_part_from = mod.deform_part_to = 0;
        mod.deform_point_id = mod.deform_point2_id = 0;
      }
      else if (modifier_is_deform(mod.type) && key == "shape") {
        const std::string name = value.cast<std::string>();
        Layer *target = layer_find(*current_context().document, mod.deform_layer);
        /* A shape just drawn from Python has no id yet. */
        if (target) {
          drawing_ensure_ids(target->drawing);
        }
        uint64_t found = 0;
        for (const Shape &s : target ? target->drawing.shapes : std::vector<Shape>()) {
          found = !found && s.name == name ? s.id : found;
        }
        if (!found && !name.empty()) {
          throw py::value_error("no shape '" + name + "' on the deform's layer (set layer first)");
        }
        mod.deform_part_from = found == mod.deform_shape ? mod.deform_part_from : 0;
        mod.deform_part_to = found == mod.deform_shape ? mod.deform_part_to : 0;
        mod.deform_point_id = found == mod.deform_shape ? mod.deform_point_id : 0;
        mod.deform_point2_id = found == mod.deform_shape ? mod.deform_point2_id : 0;
        mod.deform_shape = found;
      }
      else if (modifier_is_deform(mod.type) && key == "weights") {
        /* Custom weights were taken out 2026-12-08: every point follows fully. AUTOMATIC is still taken, so older
         * scripts run. */
        if (value.cast<std::string>() != "AUTOMATIC") {
          throw py::value_error("a deform's weights are always AUTOMATIC (Custom weights were taken out)");
        }
      }
      else if (modifier_is_deform(mod.type) && key == "strength") {
        mod.deform_strength = std::clamp(finite_number(value), 0.0f, 1.0f);
      }
      else if (modifier_is_deform(mod.type) && key == "precision") {
        mod.deform_precision = std::max(0.0f, value.cast<float>());
      }
      else if (modifier_is_deform(mod.type) && key == "stretch") {
        mod.deform_stretch = value.cast<bool>();
      }
      else if (mod.type == ModifierType::CurveDeform && key == "part") {
        Document &doc = *current_context().document;
        if (value.is_none()) {
          mod.deform_part_from = mod.deform_part_to = 0;
        }
        else if (py::isinstance<py::str>(value)) {
          if (value.cast<std::string>() != "SELECTED") {
            throw py::value_error("part is (from, to) point numbers, \"SELECTED\" or None");
          }
          if (!vector_deform_part_from_selection(doc, mod)) {
            throw py::value_error("the selected points don't run along the shape end to end");
          }
        }
        else {
          const auto ends = value.cast<std::pair<int, int>>();
          Layer *target = layer_find(doc, mod.deform_layer);
          if (!target || std::min(ends.first, ends.second) < 0 ||
              std::max(ends.first, ends.second) >= int(target->drawing.points.size()))
          {
            throw py::value_error("part's points aren't on the deform's layer (set layer first)");
          }
          drawing_ensure_ids(target->drawing);
          mod.deform_part_from = target->drawing.points[size_t(ends.first)].id;
          mod.deform_part_to = target->drawing.points[size_t(ends.second)].id;
        }
      }
      else if (modifier_is_deform(mod.type) && key == "resample_self") {
        mod.deform_resample_self = value.cast<bool>();
      }
      else if (modifier_is_deform(mod.type) && key == "cage_method") {
        if (!cage_method_from_id(value.cast<std::string>(), mod.deform_cage_method)) {
          throw py::value_error("cage_method is MEAN_VALUE, RIGID, OUTLINE or ENVELOPE");
        }
      }
      else if (modifier_is_deform(mod.type) && key == "smooth") {
        mod.deform_smooth = value.cast<bool>();
      }
      else if (modifier_is_deform(mod.type) && key == "mesh_method") {
        if (!mesh_method_from_id(value.cast<std::string>(), mod.deform_mesh_method)) {
          throw py::value_error("mesh_method is CELLS, OUTLINE or POINTS");
        }
      }
      else if (modifier_is_deform(mod.type) && key == "blend") {
        mod.deform_blend = std::clamp(finite_number(value), 0.0f, 1.0f);
      }
      else if (modifier_is_deform(mod.type) && key == "range") {
        mod.deform_range = std::clamp(finite_number(value), 0.0f, 1.0f);
      }
      else if (modifier_is_deform(mod.type) && key == "falloff") {
        mod.deform_falloff = std::clamp(finite_number(value), 0.0f, 1.0f);
      }
      else if (modifier_is_deform(mod.type) && key == "envelope_method") {
        if (!envelope_method_from_id(value.cast<std::string>(), mod.deform_envelope_method)) {
          throw py::value_error("envelope_method is STANDARD, BLENDED or SEAMLESS");
        }
      }
      else if (modifier_is_deform(mod.type) && key == "pre_blend") {
        mod.deform_pre_blend = std::max(value.cast<float>(), 0.0f);
      }
      else if (modifier_is_deform(mod.type) && key == "post_blend") {
        mod.deform_post_blend = value.cast<float>();
      }
      else if (modifier_is_deform(mod.type) && key == "curve_method") {
        if (!curve_method_from_id(value.cast<std::string>(), mod.deform_curve_method)) {
          throw py::value_error("curve_method is SMOOTH or ENVELOPE");
        }
      }
      else if (modifier_is_deform(mod.type) && key == "even_spacing") {
        mod.deform_even_spacing = value.cast<bool>();
      }
      else {
        throw py::key_error("unknown modifier setting '" + key + "'");
      }
    }
    if (mod.type == ModifierType::FollowDeform) {
      vector_deform_follow_limit_changed(*current_context().document, layer, before, mod);
    }
    /* Envelope takes a line or a loop alike: given a new shape (or just made Envelope), it is the Curve or Cage
     * Deform that takes it, unless the type was given too. */
    if (!type_given && deform_is_envelope(mod) &&
        (mod.deform_shape != before.deform_shape || mod.deform_layer != before.deform_layer || !deform_is_envelope(before)))
    {
      vector_deform_envelope_retype(*current_context().document, layer, mod);
    }
    current_context().undo->mark_changed();
  });
  /* The drawing as it shows: (points [(x, y)], curve count, shapes [(name, closed, connected, merged,
   * area, fill)]). */
  m.def(
      "layer_evaluated",
      [layer_or_raise](uint64_t id, bool render) {
        Document &doc = *current_context().document;
        animation_sync(doc);
        const VectorDrawing d = layer_evaluated_drawing(doc, layer_or_raise(id), render);
        py::list points;
        for (const MeshPoint &p : d.points) {
          points.append(py::make_tuple(p.pos.x, p.pos.y));
        }
        py::list shapes;
        std::vector<float2> outline;
        for (const Shape &shape : d.shapes) {
          bool closed = false;
          const bool connected = shape_outline(d, shape, 16, outline, nullptr, &closed);
          /* The area it fills (0 for an open one). */
          double area = 0.0;
          for (size_t k = 0; closed && k < outline.size(); k++) {
            const float2 a = outline[k], b = outline[(k + 1) % outline.size()];
            area += double(a.x) * b.y - double(b.x) * a.y;
          }
          const char *merged = shape.merged_fill && shape.merged_line ? "ALL"
                               : shape.merged_fill                     ? "FILL"
                               : shape.merged_line                     ? "LINE"
                                                                       : "";
          shapes.append(py::make_tuple(shape.name, closed, connected, merged, std::fabs(area) * 0.5,
                                       py::make_tuple(shape.style.fill.r, shape.style.fill.g, shape.style.fill.b,
                                                      shape.style.fill.a)));
        }
        return py::make_tuple(points, int(d.curves.size()), shapes);
      },
      py::arg("id"), py::arg("render") = false);
  /* What a shape and its sub shapes leave (anim/shape_tree.hh), from the drawing as stored (setup: its setup pose),
   * `upto` its sub shapes up to that index (-1 all): {"empty", "loops": [{"hole", "nodes": [{"pos", "in", "out",
   * "point", "shape", "line_off"}]}]}. */
  m.def(
      "layer_shape_tree",
      [layer_or_raise](uint64_t id, int shape, int upto, bool setup) {
        Document &doc = *current_context().document;
        animation_sync(doc);
        const VectorDrawing &stored = layer_or_raise(id).drawing;
        const VectorDrawing d = setup ? drawing_setup_pose(stored) : stored;
        if (shape < 0 || shape >= int(d.shapes.size())) {
          throw py::index_error("Shape index out of range");
        }
        bool empty = false;
        py::list loops;
        for (const ShapeTreeLoop &loop : shape_tree_solve(d, shape, upto, &empty)) {
          py::list nodes;
          for (const ShapeTreeNode &n : loop.nodes) {
            py::dict node;
            node["pos"] = py::make_tuple(n.pos.x, n.pos.y);
            node["in"] = py::make_tuple(n.handle_in.x, n.handle_in.y);
            node["out"] = py::make_tuple(n.handle_out.x, n.handle_out.y);
            node["point"] = n.point;
            node["shape"] = n.shape;
            node["line_off"] = n.line_off;
            node["radius"] = n.radius;
            nodes.append(node);
          }
          py::dict l;
          l["hole"] = loop.hole;
          l["nodes"] = nodes;
          loops.append(l);
        }
        py::dict out;
        out["empty"] = empty;
        out["loops"] = loops;
        return out;
      },
      py::arg("id"), py::arg("shape"), py::arg("upto") = -1, py::arg("setup") = false);
  /* Whether the evaluated drawing's shape `shape` fills (x, y), and how it shows: {"contains", "hidden", "merged",
   * "tree_empty", "loops"}. */
  m.def("layer_evaluated_shape", [layer_or_raise](uint64_t id, int shape, float x, float y, bool render) {
    Document &doc = *current_context().document;
    animation_sync(doc);
    const VectorDrawing d = layer_evaluated_drawing(doc, layer_or_raise(id), render);
    if (shape < 0 || shape >= int(d.shapes.size())) {
      throw py::index_error("Shape index out of range");
    }
    const Shape &s = d.shapes[size_t(shape)];
    py::dict out;
    out["contains"] = shape_fill_contains(d, s, {x, y});
    out["hidden"] = s.hidden;
    out["merged"] = s.merged_fill && s.merged_line;
    out["tree_empty"] = s.tree_empty;
    std::vector<int> curves;
    for (const ShapeEdge &e : s.edges) {
      if (std::find(curves.begin(), curves.end(), e.curve) == curves.end()) {
        curves.push_back(e.curve);
      }
    }
    out["loops"] = int(curves.size());
    out["edges"] = int(s.edges.size());
    return out;
  }, py::arg("id"), py::arg("shape"), py::arg("x"), py::arg("y"), py::arg("render") = false);
  /* A shape's outline as the evaluated drawing draws it: `steps` samples per curve segment (at least). */
  m.def(
      "layer_evaluated_outline",
      [layer_or_raise](uint64_t id, int shape, int steps, bool render) {
        Document &doc = *current_context().document;
        animation_sync(doc);
        const VectorDrawing d = layer_evaluated_drawing(doc, layer_or_raise(id), render);
        if (shape < 0 || shape >= int(d.shapes.size())) {
          throw py::index_error("Shape index out of range");
        }
        std::vector<float2> outline;
        bool closed = false;
        shape_outline(d, d.shapes[size_t(shape)], std::clamp(steps, 1, 256), outline, nullptr, &closed);
        py::list result;
        for (const float2 &q : outline) {
          result.append(py::make_tuple(q.x, q.y));
        }
        return py::make_tuple(result, closed);
      },
      py::arg("id"), py::arg("shape"), py::arg("steps") = 16, py::arg("render") = false);
  /* The runs of line the evaluated drawing's shape `shape` draws (its hidden edges left out, a sub shape's own line
   * among them): [{"points": [(x, y)], "closed", "flat_start", "flat_end" (the run ends flat there, meeting another
   * look's line), "line" (r, g, b, a), "width"}], and whether it draws a fill. */
  m.def(
      "layer_evaluated_line_runs",
      [layer_or_raise](uint64_t id, int shape, bool render) {
        Document &doc = *current_context().document;
        animation_sync(doc);
        const VectorDrawing d = layer_evaluated_drawing(doc, layer_or_raise(id), render);
        if (shape < 0 || shape >= int(d.shapes.size())) {
          throw py::index_error("Shape index out of range");
        }
        const Shape &sh = d.shapes[size_t(shape)];
        py::list runs;
        const bool draws_line = sh.has_outline && !sh.merged_line && !sh.hidden;
        if (draws_line && !sh.edges.empty()) {
          std::vector<float2> outline;
          std::vector<float> radii;
          std::vector<bool> visible;
          std::vector<StrokeJoin> joins;
          bool closed = false;
          shape_outline(d, sh, 8, outline, &radii, &closed, &visible, &joins);
          line_runs(outline, radii, visible, joins, closed, nullptr, Transform2D(),
                    [&](const std::vector<float2> &pts, const std::vector<float> &, bool is_closed,
                        const std::vector<StrokeJoin> &run_joins, const std::vector<float> &) {
                      py::dict run;
                      py::list points;
                      for (const float2 &q : pts) {
                        points.append(py::make_tuple(q.x, q.y));
                      }
                      run["points"] = points;
                      run["closed"] = is_closed;
                      run["flat_start"] = !is_closed && !run_joins.empty() && run_joins.front() == StrokeJoin::Sharp;
                      run["flat_end"] = !is_closed && !run_joins.empty() && run_joins.back() == StrokeJoin::Sharp;
                      run["line"] = py::make_tuple(sh.style.line.r, sh.style.line.g, sh.style.line.b, sh.style.line.a);
                      run["width"] = sh.style.line_width;
                      runs.append(run);
                    });
        }
        py::dict out;
        out["runs"] = runs;
        out["fill"] = sh.has_fill && !sh.merged_fill && !sh.hidden && !sh.tree_empty;
        return out;
      },
      py::arg("id"), py::arg("shape"), py::arg("render") = false);
  /* A shape's line as Envelope Deform bent it by its edges (Shape::line_edges): its rings, empty when it is drawn by its
   * curves. */
  m.def(
      "layer_evaluated_line_edges",
      [layer_or_raise](uint64_t id, int shape, bool render) {
        Document &doc = *current_context().document;
        animation_sync(doc);
        const VectorDrawing d = layer_evaluated_drawing(doc, layer_or_raise(id), render);
        if (shape < 0 || shape >= int(d.shapes.size())) {
          throw py::index_error("Shape index out of range");
        }
        py::list rings;
        for (const std::vector<float2> &ring : d.shapes[size_t(shape)].line_edges) {
          py::list r;
          for (const float2 &q : ring) {
            r.append(py::make_tuple(q.x, q.y));
          }
          rings.append(r);
        }
        return rings;
      },
      py::arg("id"), py::arg("shape"), py::arg("render") = false);
  /* Weights: how the active bone (or a named one) moves each point, and painting them. */
  m.def("layer_bone_weights", [layer_or_raise](uint64_t id, const std::string &bone_name) {
    Document &doc = *current_context().document;
    animation_sync(doc);
    const Layer &layer = layer_or_raise(id);
    const Layer *armature = layer_armature(doc, layer.id);
    const Bone *bone = armature ? bone_find_by_name(*armature, bone_name) : nullptr;
    if (!bone) {
      throw py::key_error("no bone named '" + bone_name + "' in this layer's bone layer");
    }
    return layer_point_bone_weights(doc, layer, bone->id);
  });
  m.def("layer_painted_weights", [layer_or_raise](uint64_t id) {
    const Document &doc = *current_context().document;
    const Layer &layer = layer_or_raise(id);
    const Layer *armature = layer_armature(doc, layer.id);
    py::list result;
    for (const MeshPoint &p : layer.drawing.points) {
      py::dict d;
      for (const BoneWeight &w : p.weights) {
        const Bone *b = armature ? bone_find(*armature, w.bone) : nullptr;
        if (b) {
          d[py::str(b->name)] = w.weight;
        }
      }
      result.append(d);
    }
    return result;
  });
  m.def("layer_weight_paint", [layer_or_raise](uint64_t id, std::pair<float, float> center, float radius,
                                               const std::string &bone_name, float weight, float strength,
                                               const std::string &mode, bool normalize, bool selected_only,
                                               bool keep_animation) {
    Document &doc = *current_context().document;
    animation_sync(doc);
    Layer &layer = layer_or_raise(id);
    const Layer *armature = layer_armature(doc, layer.id);
    const Bone *bone = armature ? bone_find_by_name(*armature, bone_name) : nullptr;
    if (!bone) {
      throw py::key_error("no bone named '" + bone_name + "' in this layer's bone layer");
    }
    WeightPaintBrush brush;
    brush.center = {center.first, center.second};
    brush.radius = radius;
    brush.bone = bone->id;
    brush.weight = weight;
    brush.strength = strength;
    brush.mode = mode == "ADD" ? WeightPaintMode::Add : mode == "SUBTRACT" ? WeightPaintMode::Subtract : WeightPaintMode::Draw;
    brush.normalize = normalize;
    brush.selected_only = selected_only;
    /* Keep Animation, as the brush in the viewport: every action's keyed frames show it where they did. */
    const DrawingsShownAll kept = keep_animation ? drawings_shown_capture_all(doc, {layer.id}) : DrawingsShownAll();
    const int changed = layer_weight_paint(doc, layer, brush);
    if (changed > 0 && keep_animation) {
      drawings_shown_keep_all(doc, kept);
    }
    current_context().undo->mark_changed();
    return changed;
  });
  /* Mean positions: of the selected points, or of a shape's points. Setting one moves them all. */
  const auto points_of = [layer_or_raise](uint64_t id, int shape) {
    const VectorDrawing &d = layer_or_raise(id).drawing;
    if (shape < 0) {
      return drawing_selected_points(d);
    }
    if (shape >= int(d.shapes.size())) {
      throw py::index_error("no shape " + std::to_string(shape));
    }
    return shape_points(d, d.shapes[shape]);
  };
  m.def("layer_mean_position", [layer_or_raise, points_of](uint64_t id, int shape) -> py::object {
    float2 mean;
    if (!drawing_points_mean(layer_or_raise(id).drawing, points_of(id, shape), &mean)) {
      return py::none();
    }
    return py::make_tuple(mean.x, mean.y);
  });
  m.def("layer_set_mean_position", [layer_or_raise, points_of](uint64_t id, int shape, std::pair<float, float> pos) {
    VectorDrawing &d = layer_or_raise(id).drawing;
    const std::vector<int> points = points_of(id, shape);
    float2 mean;
    if (drawing_points_mean(d, points, &mean)) {
      drawing_points_move(d, points, float2(pos.first, pos.second) - mean);
      current_context().undo->mark_changed();
    }
  });
  m.def("layer_shapes", [layer_or_raise](uint64_t id) {
    /* Bottom first: [(name, [curve indices of its edges]), ...]. */
    py::list result;
    for (const Shape &shape : layer_drawing(*current_context().document, layer_or_raise(id)).shapes) {
      py::list curves;
      for (const ShapeEdge &edge : shape.edges) {
        if (!curves.contains(edge.curve)) {
          curves.append(edge.curve);
        }
      }
      result.append(py::make_tuple(shape.name, curves));
    }
    return result;
  });
  m.def(
      "layer_add_primitive",
      [layer_or_raise](uint64_t id, const std::string &kind_name, const std::vector<std::pair<float, float>> &points,
                       bool fill, int columns, int rows) {
        Context &C = current_context();
        Layer &layer = layer_or_raise(id);
        if (!layer.has_drawing() || layer.is_reference()) {
          throw py::value_error("Shapes can only be added to vector layers that are not references");
        }
        PrimitiveKind kind;
        if (!primitive_from_identifier(kind_name, &kind)) {
          throw py::value_error("add_primitive draws BOX, CIRCLE or GRID; use add_curve for curves");
        }
        std::vector<float2> pts;
        for (const auto &[x, y] : points) {
          pts.push_back({x, y});
        }
        const VectorDrawing shape = primitive_drawing(kind, pts, C.wm->tool_settings.style, fill, columns, rows);
        if (shape.curves.empty()) {
          return false;
        }
        drawing_append_selected(layer.drawing, shape);
        drawing_ensure_ids(layer.drawing);
        C.undo->mark_changed();
        return true;
      },
      py::arg("id"), py::arg("kind"), py::arg("points"), py::arg("fill") = false, py::arg("columns") = 3,
      py::arg("rows") = 3);
  m.def("layer_shape_outline", [layer_or_raise](uint64_t id, int shape, int steps) {
    /* A shape's outline as drawn: steps samples per curve segment. */
    const VectorDrawing &drawing = layer_drawing(*current_context().document, layer_or_raise(id));
    if (shape < 0 || shape >= int(drawing.shapes.size())) {
      throw py::index_error("Shape index out of range");
    }
    std::vector<float2> outline;
    bool closed = false;
    shape_outline(drawing, drawing.shapes[shape], std::clamp(steps, 1, 256), outline, nullptr, &closed);
    py::list result;
    for (const float2 &p : outline) {
      result.append(py::make_tuple(p.x, p.y));
    }
    return py::make_tuple(result, closed);
  });
  /* A shape's runs as drawn with its line placed (anim/line_align.hh): [(points, radii, closed)], moved within
   * `tolerance`, and the pieces each moved segment was cut into. */
  /* Test hook: bezier_fit_handle_lengths, the two handle lengths of the cubic from p0 to p3 along t1 and t2 nearest
   * the samples. */
  m.def("bezier_fit_handle_lengths", [](std::array<float, 2> p0, std::array<float, 2> p3, std::array<float, 2> t1,
                                        std::array<float, 2> t2, const std::vector<std::array<float, 2>> &samples,
                                        bool steady) {
    std::vector<float2> d;
    for (const auto &q : samples) {
      d.emplace_back(q[0], q[1]);
    }
    float a1 = 0.0f, a2 = 0.0f;
    bezier_fit_handle_lengths(float2(p0[0], p0[1]), float2(p3[0], p3[1]), float2(t1[0], t1[1]), float2(t2[0], t2[1]), d,
                              &a1, &a2, steady);
    return py::make_tuple(a1, a2);
  }, py::arg("p0"), py::arg("p3"), py::arg("t1"), py::arg("t2"), py::arg("samples"), py::arg("steady") = false);
  m.def("layer_shape_placed", [layer_or_raise](uint64_t id, int shape, int steps, float tolerance) {
    const Document &doc = *current_context().document;
    const Layer &layer = layer_or_raise(id);
    VectorDrawing drawing = layer_has_modifier_effect(doc, layer, false) ? layer_evaluated_drawing(doc, layer, false)
                                                                         : layer_drawing(doc, layer);
    if (shape < 0 || shape >= int(drawing.shapes.size())) {
      throw py::index_error("Shape index out of range");
    }
    const LineAlignCuts cuts = line_align_cuts(drawing, tolerance);
    drawing_lines_align(drawing, tolerance);
    py::list runs;
    for (const Shape &run : shape_runs(drawing, drawing.shapes[size_t(shape)])) {
      std::vector<float2> outline;
      std::vector<float> radii;
      bool closed = false;
      shape_outline(drawing, run, std::clamp(steps, 1, 256), outline, &radii, &closed);
      py::list pts;
      for (const float2 &p : outline) {
        pts.append(py::make_tuple(p.x, p.y));
      }
      runs.append(py::make_tuple(pts, py::cast(radii), closed));
    }
    /* How many pieces each segment was cut into. */
    py::list pieces;
    for (const std::vector<float> &breaks : cuts.shapes[size_t(shape)]) {
      pieces.append(int(breaks.size()) + 1);
    }
    return py::make_tuple(runs, pieces);
  });
  m.def("layer_shape_widths", [layer_or_raise](uint64_t id, int shape, int steps) {
    /* A shape's outline as drawn, with the line's width (its points' radii, as blended between them) at each place. */
    const VectorDrawing &drawing = layer_drawing(*current_context().document, layer_or_raise(id));
    if (shape < 0 || shape >= int(drawing.shapes.size())) {
      throw py::index_error("Shape index out of range");
    }
    std::vector<float2> outline;
    std::vector<float> radii;
    bool closed = false;
    shape_outline(drawing, drawing.shapes[shape], std::clamp(steps, 1, 256), outline, &radii, &closed);
    py::list result;
    for (size_t i = 0; i < outline.size(); i++) {
      result.append(py::make_tuple(outline[i].x, outline[i].y, radii[i]));
    }
    return result;
  });
  /* The points each curve runs through, in order. */
  m.def("layer_wires", [layer_or_raise](uint64_t id) {
    const VectorDrawing &drawing = layer_or_raise(id).drawing;
    py::list wires;
    for (const Curve &curve : drawing.curves) {
      py::list points;
      for (const CurvePoint &cp : curve.points) {
        points.append(cp.point);
      }
      wires.append(points);
    }
    return wires;
  });
  /* Media layers' clips, as dicts (oanim.Layer.media_clips). */
  m.def("layer_media_clips", [layer_or_raise](uint64_t id) {
    static const char *const ends[] = {"HOLD", "LOOP", "HIDE"};
    static const char *const timings[] = {"REAL_TIME", "FRAME_BY_FRAME"};
    py::list clips;
    for (const MediaClip &c : layer_or_raise(id).media.clips) {
      py::dict d;
      d["id"] = c.id;
      d["filepath"] = c.filepath;
      d["sequence"] = c.sequence;
      d["packed"] = !c.packed.empty();
      d["start"] = c.start;
      d["length"] = c.length;
      d["in_point"] = c.in;
      d["end"] = ends[int(c.end)];
      d["timing"] = timings[int(c.timing)];
      d["missing"] = media_clip_missing(c);
      d["selected"] = c.selected;
      clips.append(d);
    }
    return clips;
  });
  /* What a Media layer shows on a frame: (clip id, seconds into its file), or None. */
  /* How a property's field shows now (oanim layer.field_state): its key state and whether an action bone
   * action plays into it. */
  m.def("layer_field_state", [layer_or_raise](uint64_t id, const std::string &path) {
    Layer &layer = layer_or_raise(id);
    const int key = fields_key_state(*current_context().document, layer, {path});
    static const char *const keys[] = {"NONE", "ANIMATED", "KEYED"};
    return py::make_tuple(std::string(keys[std::clamp(key, 0, 2)]), layer_action_bone_state(layer, {path}) != 0);
  });
  /* A field's Affected By rows (oanim.wm.field_affected_by), and going where one says (field_affected_go). */
  m.def("field_affected_by", [](uint64_t id, const std::string &path, int component) {
    py::list rows;
    for (const AffectedRow &r : ui_affected_rows(*current_context().document, id, path, component)) {
      py::dict d;
      d["kind"] = r.kind;
      d["name"] = r.name;
      d["detail"] = r.detail;
      d["layer"] = r.layer;
      d["bone"] = r.bone;
      d["action"] = r.action;
      rows.append(d);
    }
    return rows;
  });
  m.def("field_driver_look", [](uint64_t id, const std::string &path, int component) {
    bool linked = false;
    static const char *const LOOKS[] = {"NONE", "DRIVEN", "BROKEN"};
    const int look = ui_driver_field_look(*current_context().document, id, path, component, &linked);
    return py::make_tuple(std::string(LOOKS[std::clamp(look, 0, 2)]), linked);
  });
  m.def("field_affected_summary", [](uint64_t id, const std::string &path, int component) {
    return ui_affected_summary(ui_affected_rows(*current_context().document, id, path, component));
  });
  /* The count left of Affected By's arrow, or None where the field has no Affected By (not animatable). */
  m.def("field_affected_count", [](uint64_t id, const std::string &path, int component) -> py::object {
    Document &doc = *current_context().document;
    if (!ui_affected_available(doc, id, path)) {
      return py::none();
    }
    return py::int_(ui_affected_count(ui_affected_rows(doc, id, path, component)));
  });
  /* The line an empty Affected By shows. */
  m.def("field_affected_empty_text", [](const std::string &path) { return ui_affected_empty_text(path); });
  m.def("field_affected_go", [](uint64_t id, const std::string &path, int component, size_t index) {
    Context &C = current_context();
    const std::vector<AffectedRow> rows = ui_affected_rows(*C.document, id, path, component);
    if (index >= rows.size()) {
      throw py::index_error("no such Affected By row");
    }
    ui_affected_go(C, id, path, component, rows[index]);
  });
  /* What a Collections row's Assign Selected (or Unassign Selected) would change, as its menu shows it. */
  m.def("collection_selected_change", [layer_or_raise](uint64_t id, const std::string &name, bool assign) {
    Document &doc = *current_context().document;
    Layer &armature = layer_or_raise(id);
    const Collection *c = collection_find_by_name(doc, name);
    if (!c) {
      throw py::value_error("no collection " + name);
    }
    return collection_row_change_text(doc, armature, c->id, assign);
  });
  /* The same for a Layer tab chip: the layer and the picked layers. */
  m.def("collection_layers_change", [](uint64_t id, const std::string &name, bool assign) {
    Document &doc = *current_context().document;
    const Collection *c = collection_find_by_name(doc, name);
    if (!c) {
      throw py::value_error("no collection " + name);
    }
    return collection_layers_change_text(collection_layers_change(doc, id, c->id, assign));
  });
  /* How the viewport draws a bone (oanim.wm.bone_drawn_as). */
  m.def("bone_drawn_as", [layer_or_raise](uint64_t id, const std::string &name) {
    const Bone *bone = bone_find_by_name(layer_or_raise(id), name);
    if (!bone) {
      throw py::value_error("no bone " + name);
    }
    return std::string(viewport_bone_drawn_as(*current_context().document, *bone));
  });
  /* A pin bone as it is drawn and clicked at a zoom. */
  m.def("pin_shown", [layer_or_raise](uint64_t id, const std::string &name, float zoom, float x, float y) {
    const Layer &armature = layer_or_raise(id);
    const Bone *bone = bone_find_by_name(armature, name);
    if (!bone) {
      throw py::value_error("no bone " + name);
    }
    const PinShown p =
        viewport_pin_shown(*current_context().document, armature, size_t(bone - armature.bones.data()), zoom, {x, y});
    py::dict d;
    d["radii"] = py::make_tuple(p.major, p.minor);
    d["turn"] = p.turn;
    d["points"] = py::make_tuple(p.points.x, p.points.y);
    d["hit"] = p.hit;
    return d;
  });
  /* A bone layer's actions, and what of them plays now. */
  m.def("layer_actions", [layer_or_raise](uint64_t id) {
    Layer &layer = layer_or_raise(id);
    py::list out;
    for (const std::string &name : layer.actions) {
      py::dict d;
      d["name"] = name;
      d["kind"] = action_bone_of(layer, name)                                      ? "ACTION_BONE"
                  : bone_fix_find(layer, name) ? "FIX"
                                                                               : "ACTION";
      d["full_turn"] = action_bone_action_full_turn(layer, name);
      const Bone *holder = nullptr;
      const ActionFrameBy by = action_frame_by(layer, name, &holder);
      d["frame_by"] = by == ActionFrameBy::Own ? "OWN" : by == ActionFrameBy::Bone ? "BONE" : by == ActionFrameBy::Knob ? "KNOB" : "FIX";
      d["holder"] = holder ? holder->name : std::string();
      d["frame"] = action_frame_shown(layer, name);
      const ActionPlay *play = action_play_find(layer, name);
      d["mute"] = action_muted(layer, name);
      d["loop"] = !play || play->loop == ActionLoop::Auto ? "AUTO" : play->loop == ActionLoop::On ? "ON" : "OFF";
      d["loops"] = action_loops(layer, name);
      const Document &doc = *current_context().document;
      d["length"] = action_length(layer, name, doc.action == name && doc.action_layer == layer.id);
      out.append(d);
    }
    return out;
  });
  m.def("layer_action_owners", [layer_or_raise](uint64_t id) {
    layer_or_raise(id);
    py::list out;
    for (const Layer *owner : action_owners(*current_context().document, id)) {
      out.append(owner->id);
    }
    return out;
  });
  m.def("layer_action_bone_actions_playing", [layer_or_raise](uint64_t id) {
    Layer &layer = layer_or_raise(id);
    py::list out;
    for (const auto &[name, t] : action_bone_actions_playing(layer)) {
      const float length = action_bone_action_length(layer, name);
      out.append(py::make_tuple(name, t, length > 0.0f ? std::min(t / length, 1.0f) : 0.0f));
    }
    return out;
  });
  m.def("layer_bone_fixes", [layer_or_raise](uint64_t id) {
    Layer &layer = layer_or_raise(id);
    const Document &doc = *current_context().document;
    py::list out;
    for (const BoneFix &f : layer.bone_fixes) {
      const bool edited = doc.action == f.name && doc.action_layer == layer.id;
      const BoneFixPlay play = bone_fix_play(layer, f, edited);
      py::dict d;
      py::list follows;
      for (const uint64_t b : f.follows) {
        for (const Bone &o : layer.bones) {
          if (o.id == b) {
            follows.append(o.name);
          }
        }
      }
      d["name"] = f.name;
      d["follows"] = follows;
      d["start"] = play.start;
      d["end"] = play.end;
      d["frame"] = play.frame;
      d["strength"] = play.strength;
      d["auto_name"] = f.auto_name;
      d["fade"] = f.fade == BoneFixFade::Smooth ? "SMOOTH" : "LINEAR";
      d["blend"] = f.blend == BoneFixBlend::Replace ? "REPLACE" : "ADD";
      out.append(d);
    }
    return out;
  });
  m.def("layer_media_shown", [layer_or_raise](uint64_t id, int frame) -> py::object {
    const MediaShown shown = media_shown_at(*current_context().document, layer_or_raise(id), frame);
    if (!shown.clip) {
      return py::none();
    }
    return py::make_tuple(shown.clip->id, shown.seconds);
  });
  /* The autosave file's name for a project. */
  m.def("autosave_name", [](const std::string &filepath) { return autosave_name_for(filepath); });
  m.def("media_probe", [](const std::string &path, bool sequence) {
    static const char *const kinds[] = {"NONE", "IMAGE", "SEQUENCE", "VIDEO", "AUDIO"};
    const MediaInfo info = media_probe(path, sequence);
    py::dict d;
    d["kind"] = kinds[int(info.kind)];
    d["width"] = info.width;
    d["height"] = info.height;
    d["source_width"] = info.source_width;
    d["source_height"] = info.source_height;
    d["duration"] = info.duration;
    d["fps"] = info.fps;
    d["frame_count"] = info.frame_count;
    d["has_audio"] = info.has_audio;
    d["error"] = info.error;
    return d;
  });
  m.def("render_animation_status", []() {
    const RenderAnimationStatus s = render_animation_status();
    py::dict d;
    d["running"] = s.running;
    d["done"] = s.done;
    d["total"] = s.total;
    d["saved"] = s.saved;
    d["error"] = s.error;
    return d;
  });
  m.def("render_animation_cancel", []() { render_animation_cancel(); });
  m.def(
      "render_animation_question",
      [](const std::string &folder) { return render_animation_question(current_context(), folder); }, py::arg("folder") = "",
      "Test hook: how many frames Render Animation's window asks to replace, `folder` picked first if given");
  m.def("render_animation_png_path", [](const std::string &path, const std::string &name, int frame) {
    return render_animation_png_path(path, name, frame);
  });
  /* Test hook: an MP4 of plain frames, (r, g, b) each, with the document's sound if `sound`; `finish` off: dropped
   * half made. Its error, empty when it went well. */
  m.def("video_write", [](const std::string &path, int width, int height, double fps,
                          const std::vector<std::array<int, 3>> &colors, bool sound, bool finish) {
    std::string error;
    const std::unique_ptr<VideoWriter> video = VideoWriter::open(path, width, height, fps, sound, &error);
    if (!video) {
      return error;
    }
    std::vector<uint8_t> rgba(size_t(width) * height * 4, 255);
    const auto sample_at = [&](size_t f) { return std::llround(double(f) / fps * MEDIA_AUDIO_RATE); };
    for (size_t f = 0; f < colors.size(); f++) {
      for (size_t i = 0; i < rgba.size(); i++) {
        rgba[i] = i % 4 == 3 ? uint8_t(255) : uint8_t(colors[f][i % 4]);
      }
      const size_t count = size_t(sample_at(f + 1) - sample_at(f));
      std::vector<float> mix(count * 2, 0.0f);
      media_mix(*current_context().document, double(sample_at(f)) / MEDIA_AUDIO_RATE, count, mix.data());
      if (!video->frame(rgba.data(), sound ? mix.data() : nullptr, count, &error)) {
        return error;
      }
    }
    if (finish) {
      video->finish(&error);
    }
    return error;
  });
  /* A decoded picture's pixel (waiting for the exact frame): (width, height, (r, g, b, a), time). */
  m.def("media_pixel", [](const std::string &path, bool sequence, double seconds, int x, int y) -> py::object {
    const MediaFramePtr f = media_frame(path, sequence, seconds, true);
    if (!f || f->rgba.empty()) {
      return py::none();
    }
    const int px = std::clamp(x, 0, f->width - 1), py_ = std::clamp(y, 0, f->height - 1);
    const uint8_t *p = &f->rgba[(size_t(py_) * f->width + px) * 4];
    return py::make_tuple(f->width, f->height, py::make_tuple(p[0], p[1], p[2], p[3]), f->time);
  });
  /* The document's sound at `seconds` for `frames` stereo frames (interleaved), once every source
   * has decoded. */
  m.def("media_mix", [](double seconds, int frames) {
    Document &doc = *current_context().document;
    for (Layer *l : media_layers(doc)) {
      for (const MediaClip &c : l->media.clips) {
        if (media_clip_info(c).has_audio) {
          media_sound(media_clip_file(c), true);
        }
      }
    }
    std::vector<float> out(size_t(std::max(frames, 0)) * 2, 0.0f);
    media_mix(doc, seconds, size_t(std::max(frames, 0)), out.data());
    py::list samples;
    for (const float v : out) {
      samples.append(v);
    }
    return samples;
  });
  m.def("media_missing_count", []() { return media_missing_count(*current_context().document); });
  /* A layer's mask rows: [{"mode", "invert", "layers" (names; "" for one that's gone), "enabled", ...}]. */
  m.def("layer_line_shows", [layer_or_raise](uint64_t id, float x, float y, bool render) {
    Layer &layer = layer_or_raise(id);
    const LineCutter cutter = line_cutter(*current_context().document, layer, render);
    return line_cutter_shows(cutter, float2(x, y));
  });
  /* How much of its width a layer's line has at a place (document space) by Joint Patches, 0 to 1. */
  m.def("layer_line_width", [layer_or_raise](uint64_t id, float x, float y, bool render) {
    return line_cutter_width(line_cutter(*current_context().document, layer_or_raise(id), render), float2(x, y));
  }, py::arg("id"), py::arg("x"), py::arg("y"), py::arg("render") = false);
  m.def("joint_patches", []() {
    const Document &doc = *current_context().document;
    py::list result;
    for (const JointPatch &p : doc.joint_patches) {
      const auto name = [&](uint64_t id) {
        const Layer *l = layer_find(doc, id);
        return l ? l->name : std::string();
      };
      const uint64_t front = joint_patch_front(doc, p);
      py::dict d;
      d["id"] = p.id;
      d["layers"] = py::make_tuple(name(p.a), name(p.b));
      d["front"] = name(front);
      const JointSettings settings = joint_settings(doc, p);
      d["length"] = settings.length;
      d["side"] = settings.side;
      d["ends"] = p.flat ? "FLAT" : "BRUSH";
      d["crease"] = joint_crease_identifier(p.crease);
      d["shape"] = name(p.shape);
      d["enabled"] = p.enabled;
      d["render"] = p.render;
      /* From the corner on, with how much of its width the line has at each place. */
      py::list creases, widths;
      if (const Layer *l = layer_find(doc, front)) {
        for (const LineCutter::Joint::Crease &crease : joint_line_cuts(doc, *l, false).creases) {
          if (crease.patch != p.id) {
            continue;
          }
          py::list points, wide;
          for (size_t i = crease.from; i < crease.points.size(); i++) {
            points.append(py::make_tuple(crease.points[i].x, crease.points[i].y));
            wide.append(crease.widths[i]);
          }
          creases.append(points);
          widths.append(wide);
        }
      }
      d["widths"] = widths;
      d["creases"] = creases;
      result.append(d);
    }
    return result;
  });
  m.def("layer_masks", [layer_or_raise](uint64_t id) {
    Document &doc = *current_context().document;
    const auto step_dict = [&](auto &&self, const MaskStep &s, py::dict &d) -> void {
      d["verb"] = mask_verb_identifier(mask_step_verb(s));
      d["name"] = s.name;
      d["group"] = s.group;
      d["whole"] = s.whole;
      d["global"] = s.global;
      d["users"] = mask_area_users(doc, s.global);
      py::list kids;
      for (const MaskStep &child : s.children) {
        py::dict cd;
        self(self, child, cd);
        kids.append(cd);
      }
      d["children"] = kids;
      d["mode"] = mask_mode_identifier(s.mode);
      d["invert"] = s.invert;
      d["combine"] = mask_combine_identifier(s.combine);
      d["grow"] = s.grow;
      /* As before rows: Outside was a Subtract, Expand a grow. */
      d["outside"] = s.mode == MaskMode::Subtract;
      d["expand"] = s.grow > 0.0f;
      d["fills_only"] = s.fills_only;
      d["strokes_only"] = s.strokes_only;
      d["inside_stroke"] = s.inside_stroke;
      d["under"] = s.under;
      d["line"] = s.inside_stroke ? "INSIDE" : s.under ? "UNDER" : "MIDDLE";
      d["shape"] = s.fills_only ? "FILLS_ONLY" : s.strokes_only ? "STROKES_ONLY" : "AS_DRAWN";
      d["filled"] = s.filled;
      d["extend"] = mask_extend_identifier(s.extend);
      d["hidden_masks"] = s.hidden_masks;
      d["muted"] = s.muted;
      py::list names;
      for (const uint64_t l : s.layers) {
        const Layer *found = layer_find(doc, l);
        names.append(found ? found->name : std::string());
      }
      d["layers"] = names;
    };
    py::list result;
    for (const LayerMask &card : layer_or_raise(id).masks) {
      py::dict d;
      d["name"] = card.name;
      d["start"] = card.start_shown ? "EVERYTHING" : "NOTHING";
      d["enabled"] = card.enabled;
      d["render"] = card.render;
      d["end_lines"] = card.end_lines;
      d["ends"] = card.end_lines_flat ? "FLAT" : "BRUSH";
      d["reach"] = card.line_reach;
      d["follow_order"] = card.follow_order;
      d["cuts"] = mask_cuts_identifier(card.cuts);
      d["lines_only"] = card.cuts == MaskCuts::Lines;
      py::list steps;
      for (const MaskStep &s : card.steps) {
        py::dict sd;
        step_dict(step_dict, s, sd);
        const char *problem = mask_group_problem(card, size_t(&s - card.steps.data()));
        sd["problem"] = problem ? problem : "";
        steps.append(sd);
      }
      d["steps"] = steps;
      /* Its first step's, on the card too (as rows had them). */
      if (!card.steps.empty()) {
        step_dict(step_dict, card.steps.front(), d);
        d["name"] = card.name;
      }
      d["kind"] = mask_kind_identifier(card.kind);
      result.append(d);
    }
    return result;
  });
  m.def("layer_mask_summary", [layer_or_raise](uint64_t id) {
    return mask_summary(*current_context().document, layer_or_raise(id));
  });
  /* A layer's masks as they paint (layer_mask_cards: shut areas out, groups flattened): per card its rows, each
   * {"place": MaskStep::order (its step << 8 | its place in its group, which a held View compares), "layers": names,
   * "children": the same for a group's}. */
  m.def("layer_mask_rows", [layer_or_raise](uint64_t id) {
    Document &doc = *current_context().document;
    const auto rows = [&doc](auto &&self, const std::vector<MaskStep> &steps) -> py::list {
      py::list out;
      for (const MaskStep &s : steps) {
        py::dict d;
        d["place"] = s.order;
        d["grow"] = s.grow;
        py::list names;
        for (const uint64_t l : s.layers) {
          const Layer *found = layer_find(doc, l);
          names.append(found ? found->name : std::string());
        }
        d["layers"] = names;
        d["children"] = self(self, s.children);
        out.append(d);
      }
      return out;
    };
    py::list cards;
    for (const LayerMask &card : layer_mask_cards(doc, layer_or_raise(id))) {
      cards.append(rows(rows, card.steps));
    }
    return cards;
  });
  /* The masking rows picked in Properties (each its step << 8 | its place in its group + 1, 0 for the step itself). */
  m.def("mask_area_rows", []() {
    py::list rows;
    for (const int r : current_context().wm->mask_area_rows) {
      rows.append(r);
    }
    return rows;
  });
  /* The layers whose masks name this one. */
  m.def("layer_masking", [layer_or_raise](uint64_t id) {
    Document &doc = *current_context().document;
    layer_or_raise(id);
    py::list names;
    for (const Layer *l : document_layers_flat(doc)) {
      for (const LayerMask &mask : layer_mask_cards(doc, *l)) {
        const std::vector<uint64_t> named = mask_card_layers(mask);
        if (std::find(named.begin(), named.end(), id) != named.end()) {
          names.append(l->name);
          break;
        }
      }
    }
    return names;
  });
  /* A layer's Draw Order now: ("NORMAL", ""), ("FRONT", target name) or ("BEHIND", target name). */
  m.def("layer_draw_order", [layer_or_raise](uint64_t id) {
    Document &doc = *current_context().document;
    animation_sync(doc);
    const DrawOrderRule rule = draw_order_rule(layer_or_raise(id).draw_order);
    const Layer *target = rule.mode == DrawOrderMode::Normal ? nullptr : layer_find(doc, rule.target);
    return py::make_tuple(draw_order_mode_identifier(rule.mode), target ? target->name : std::string());
  });
  /* The drawing layers as drawn now (rules applied), bottom first, by name; hidden ones left out. */
  /* What a viewport click on `hit` picks for the Draw Order eyedropper moving `moving` (ids). */
  m.def("layer_bone_family", [layer_or_raise](uint64_t id) {
    layer_or_raise(id);
    std::vector<std::string> names;
    for (const Layer *l : armature_family(*current_context().document, id)) {
      names.push_back(l->name);
    }
    return names;
  });
  m.def("layer_switch_link", [layer_or_raise](uint64_t id) {
    /* A linked switch's group: its members' names (the lead first), its names, what it lacks now. */
    const Layer &sw = layer_or_raise(id);
    Document &doc = *current_context().document;
    py::list members, names;
    if (const SwitchLink *link = switch_link_of(doc, sw)) {
      if (const Layer *lead = layer_find(doc, link->lead)) {
        members.append(lead->name);
      }
      for (const Layer *m : switch_link_members(doc, link->id)) {
        if (m->id != link->lead) {
          members.append(m->name);
        }
      }
      for (const SwitchLinkName &n : link->names) {
        names.append(n.name);
      }
    }
    return py::make_tuple(members, names, sw.switch_missing);
  });
  m.def("layer_aliases", [layer_or_raise](uint64_t id) { return layer_or_raise(id).switch_aliases; });
  m.def("switch_link_report", [layer_or_raise](uint64_t id) {
    const SwitchLink *link = switch_link_of(*current_context().document, layer_or_raise(id));
    if (link) {
      ui_switch_link_report_open(link->id);
    }
    return link != nullptr;
  });
  m.def("bone_turn_snap", [](float degrees, bool rotate_key) {
    std::string what;
    const float snapped = viewport_bone_turn_snap(*current_context().document, degrees, rotate_key, &what);
    return py::make_tuple(snapped, what);
  });
  m.def("frame_sync_playing", [](int frame, uint64_t edits) {
    Document &doc = *current_context().document;
    doc.frame_current = frame;
    animation_sync_playing(doc, edits);
  });
  /* The Spots panel's hover: knob `bone` of bone layer `armature` shown at (x, y) frames from a copy ("" clears it). */
  m.def("controller_preview", [](uint64_t armature, const std::string &bone, float x, float y) {
    const Layer *layer = layer_find(*current_context().document, armature);
    const Bone *knob = layer && !bone.empty() ? bone_find_by_name(*layer, bone) : nullptr;
    if (!knob) {
      controller_preview_clear();
      return;
    }
    controller_preview_set(armature, knob->id, {x, y});
  });
  /* Where a layer's points show (document space) in what the viewport draws during a preview; None without one. */
  m.def("controller_preview_points", [](uint64_t id) -> py::object {
    const Document *shown = controller_preview_document(*current_context().document);
    const Layer *layer = shown ? layer_find(*shown, id) : nullptr;
    if (!layer) {
      return py::none();
    }
    const VectorDrawing &drawing = layer_drawing(*shown, *layer);
    std::vector<Transform2D> skins = layer_point_skins(*shown, *layer);
    skins.resize(drawing.points.size());
    const Transform2D world = layer_world_transform(*shown, layer->id);
    py::list points;
    for (size_t i = 0; i < drawing.points.size(); i++) {
      const float2 q = world.apply(skins[i].apply(drawing.points[i].pos));
      points.append(py::make_tuple(q.x, q.y));
    }
    return points;
  });
  m.def("switch_preview", [](uint64_t sw, uint64_t child) {
    if (sw == 0) {
      switch_preview_clear();
    }
    else {
      switch_preview_set(sw, child);
    }
    Document &doc = *current_context().document;
    switches_resolve(doc, doc.frame_current);
  });
  /* A frame-by-frame layer's drawings [(id, name, mark)] and blocks [(start, length or None, drawing id)], a member's its
   * group's, and the Step; None for any other layer. */
  m.def("layer_frames", [layer_or_raise](uint64_t id) -> py::object {
    layer_or_raise(id);
    const Document &doc = *current_context().document;
    const Layer *owner = frames_owner(doc, id);
    if (!owner) {
      return py::none();
    }
    static constexpr const char *MARKS[] = {"NONE", "KEY", "BREAKDOWN", "IN_BETWEEN"};
    const std::map<int, std::string> names = frame_drawing_names(*owner);
    py::list drawings, blocks;
    for (const FrameDrawing &d : owner->frame_drawings) {
      drawings.append(py::make_tuple(d.id, names.at(d.id), MARKS[size_t(d.mark)]));
    }
    for (const FrameBlock &b : frame_blocks(*owner)) {
      blocks.append(py::make_tuple(b.start, b.end == INT_MAX ? py::object(py::none()) : py::object(py::int_(b.end - b.start)),
                                   b.drawing));
    }
    return py::make_tuple(drawings, blocks, owner->frame_step, frame_drawing_now(*owner));
  });
  m.def("layer_switch", [layer_or_raise](uint64_t id) {
    const Layer &sw = layer_or_raise(id);
    if (!sw.is_switch()) {
      throw py::value_error("\"" + sw.name + "\" is not a switch layer");
    }
    const auto name = [&](float value) -> py::object {
      const Layer *child = switch_child(sw, value);
      return child ? py::object(py::str(child->name)) : py::object(py::none());
    };
    return py::make_tuple(name(float(sw.switch_shown)), name(float(switch_default_child(*current_context().document, sw))));
  });
  m.def("draw_order_pick_target", [](uint64_t hit, const std::vector<uint64_t> &moving) {
    return draw_order_pick_target(*current_context().document, hit, moving);
  });
  m.def("draw_order", []() {
    Document &doc = *current_context().document;
    animation_sync(doc);
    py::list names;
    for (const Layer *l : draw_order_layers(doc, [](const Layer &layer) { return layer.shown(); })) {
      names.append(l->name);
    }
    return names;
  });
  m.def("layer_selected_edges", [layer_or_raise](uint64_t id) {
    py::list result;
    for (const ShapeEdge &e : drawing_selected_edges(layer_or_raise(id).drawing)) {
      result.append(py::make_tuple(e.curve, e.segment));
    }
    return result;
  });
  m.def("layer_hidden_edges", [layer_or_raise](uint64_t id) {
    py::list result;
    const VectorDrawing &drawing = layer_drawing(*current_context().document, layer_or_raise(id));
    for (int c = 0; c < int(drawing.curves.size()); c++) {
      for (int s = 0; s < drawing.curves[c].segment_count(); s++) {
        if (drawing.curves[c].points[s].edge_hidden) {
          result.append(py::make_tuple(c, s));
        }
      }
    }
    return result;
  });
  m.def("layer_set_selected_edges_visible", [layer_or_raise](uint64_t id, bool visible) {
    Layer &layer = layer_or_raise(id);
    /* On a reference, the edges shown or hidden are its own (the original's stay as they are). */
    animation_record(*current_context().document);
    const std::vector<ShapeEdge> edges = drawing_selected_edges(layer.drawing);
    drawing_set_edges_hidden(layer.drawing, edges, !visible);
    animation_record(*current_context().document);
    current_context().undo->mark_changed();
    return int(edges.size());
  });
  m.def("layer_radii", [layer_or_raise](uint64_t id) {
    py::list result;
    for (const MeshPoint &p : layer_drawing(*current_context().document, layer_or_raise(id)).points) {
      result.append(p.radius);
    }
    return result;
  });
  /* Each point's stamp turn (MeshPoint::stamp_turn, radians: the pen's direction as it was drawn). */
  m.def("layer_stamp_turns", [layer_or_raise](uint64_t id) {
    py::list result;
    for (const MeshPoint &p : layer_drawing(*current_context().document, layer_or_raise(id)).points) {
      result.append(p.stamp_turn);
    }
    return result;
  });
  m.def("layer_opacities", [layer_or_raise](uint64_t id) {
    py::list result;
    for (const MeshPoint &p : layer_drawing(*current_context().document, layer_or_raise(id)).points) {
      result.append(p.opacity);
    }
    return result;
  });
  m.def("layer_mean_opacity", [layer_or_raise](uint64_t id) {
    const float mean = drawing_selected_mean_opacity(layer_drawing(*current_context().document, layer_or_raise(id)));
    return mean < 0.0f ? py::object(py::none()) : py::object(py::float_(mean));
  });
  m.def("layer_set_mean_opacity", [layer_or_raise](uint64_t id, float mean) {
    Layer &layer = layer_or_raise(id);
    if (layer.is_reference()) {
      throw py::value_error("A reference's points are edited through its original");
    }
    drawing_set_selected_mean_opacity(layer.drawing, mean);
    current_context().undo->mark_changed();
  });
  m.def("layer_mean_radius", [layer_or_raise](uint64_t id) {
    const float mean = drawing_selected_mean_radius(layer_drawing(*current_context().document, layer_or_raise(id)));
    return mean < 0.0f ? py::object(py::none()) : py::object(py::float_(mean));
  });
  m.def("layer_set_mean_radius", [layer_or_raise](uint64_t id, float mean) {
    Layer &layer = layer_or_raise(id);
    if (layer.is_reference()) {
      throw py::value_error("A reference's points are edited through its original");
    }
    drawing_set_selected_mean_radius(layer.drawing, mean);
    current_context().undo->mark_changed();
  });
  m.def("layer_counts", [layer_or_raise](uint64_t id) {
    /* Counts for the drawing the layer shows, which for a reference is its original's. */
    const VectorDrawing &drawing = layer_drawing(*current_context().document, layer_or_raise(id));
    return py::make_tuple(drawing.points.size(), drawing.curves.size(), drawing.shapes.size());
  });
  m.def("layer_select_points", [layer_or_raise](uint64_t id, const std::vector<int> &indices, bool select) {
    VectorDrawing &drawing = layer_or_raise(id).drawing;
    for (const int i : indices) {
      if (i < 0 || i >= int(drawing.points.size())) {
        throw py::index_error("Point index out of range");
      }
      drawing.points[i].selected = select;
    }
    /* Points picked by a script pick their edges as points do: no edge beside them stays left out by Edges mode. */
    std::vector<bool> touched(drawing.points.size(), false);
    for (const int i : indices) {
      touched[size_t(i)] = true;
    }
    for (Curve &curve : drawing.curves) {
      for (int s = 0; s < curve.segment_count(); s++) {
        int a, b;
        curve_segment_points(curve, s, &a, &b);
        if (touched[size_t(a)] || touched[size_t(b)]) {
          curve.points[size_t(s)].edge_deselected = false;
        }
      }
    }
  });

  /* The report the status bar shows: (count shown so far, type, title, message, hint). */
  m.def("banner_report", [] {
    const BannerReport &r = banner_report();
    static const char *const TYPES[] = {"INFO", "OPERATOR", "WARNING", "ERROR"};
    return py::make_tuple(r.serial, TYPES[int(r.type)], r.title, r.message, r.hint);
  });
  m.def("report", [](const std::string &type, const std::string &message) {
    ReportType report_type = ReportType::Info;
    if (type == "ERROR") {
      report_type = ReportType::Error;
    }
    else if (type == "WARNING") {
      report_type = ReportType::Warning;
    }
    report(report_type, message);
  });
}

namespace oanim::python {

bool init(const std::filesystem::path &scripts_dir, Context *C)
{
  g_context = C;
  g_scripts_dir = scripts_dir;

  /* Isolated: ignore PYTHONPATH and user site-packages so the app behaves the same
   * on every machine. Home is the Python packaged with the app, or the installation the build used. */
#ifndef _WIN32
  /* Files' names as UTF-8 whatever the locale: isolated, it would take them as ASCII. */
  PyPreConfig before;
  PyPreConfig_InitIsolatedConfig(&before);
  before.utf8_mode = 1;
  Py_PreInitialize(&before);
#endif
  PyConfig config;
  PyConfig_InitIsolatedConfig(&config);
  const std::wstring home = app_python_home().wstring();
  /* None said (the system's Python, on Linux): it knows its own. */
  PyStatus status = home.empty() ? PyStatus_Ok() : PyConfig_SetString(&config, &config.home, home.c_str());
  if (PyStatus_Exception(status)) {
    PyConfig_Clear(&config);
    report(ReportType::Error, "Could not configure Python");
    return false;
  }

  try {
    py::initialize_interpreter(&config, 0, nullptr, false);
  }
  catch (const std::exception &e) {
    PyConfig_Clear(&config);
    report(ReportType::Error, std::string("Could not start Python: ") + e.what());
    return false;
  }
  PyConfig_Clear(&config);
  g_initialized = true;

  try {
    py::module_ sys = py::module_::import("sys");
    sys.attr("path").attr("insert")(0, path_to_utf8(scripts_dir / "modules"));
#ifndef _WIN32
    /* The app, as on Windows, where Python finds that by itself; here it would name the system's. */
    sys.attr("executable") = path_to_utf8(app_program());
#endif
    py::module_ startup = py::module_::import("oanim._startup");
    bool ok = startup.attr("load_startup_scripts")(path_to_utf8(scripts_dir / "startup")).cast<bool>();
    /* The user's own scripts (%LOCALAPPDATA%\OpenAnimate\<version>\scripts): its modules
     * importable, its startup scripts run after the app's. Background runs (tests) leave them out, as they leave
     * out the preferences. */
    if (!(C && C->wm && C->wm->background)) {
      ok = startup.attr("load_user_scripts")().cast<bool>() && ok;
    }
    return ok;
  }
  catch (py::error_already_set &error) {
    report(ReportType::Error, "Error starting the oanim module:\n" + format_exception(error));
    return false;
  }
}

void shutdown()
{
  if (!g_initialized) {
    return;
  }
  /* Python operators hold Python objects; release them while the interpreter is alive. */
  operators().remove_python();
  brush_importers_clear();
  py::finalize_interpreter();
  g_initialized = false;
  g_context = nullptr;
}

static bool handle_script_error(py::error_already_set &error, const std::string &where)
{
  if (error.matches(PyExc_SystemExit)) {
    py::object code = error.value().attr("code");
    if (code.is_none() || py::isinstance<py::int_>(code)) {
      return code.is_none() || code.cast<int>() == 0;
    }
    /* raise SystemExit("why"): the reason shown, as Python does, and an error. */
    report(ReportType::Error, py::str(code).cast<std::string>());
    return false;
  }
  report(ReportType::Error, "Error in " + where + ":\n" + format_exception(error));
  return false;
}

uint64_t python_runs()
{
  return g_python_runs;
}

bool run_file(const std::filesystem::path &path)
{
  g_python_runs++;
  const std::string path_utf8 = path_to_utf8(path);
  try {
    py::dict globals;
    globals["__name__"] = "__main__";
    globals["__file__"] = path_utf8;
    globals["__builtins__"] = py::module_::import("builtins");
    py::eval_file(path_utf8, globals);
    return true;
  }
  catch (py::error_already_set &error) {
    return handle_script_error(error, path_utf8);
  }
  catch (const std::exception &error) {
    /* (No such file, or one that can't be read.) */
    report(ReportType::Error, path_utf8 + ": " + error.what());
    return false;
  }
}

const std::filesystem::path &scripts_dir()
{
  return g_scripts_dir;
}

/* Calls a method of the console object. Python errors are reported, and give nullopt. */
template<typename... Args> static std::optional<py::object> console_call(const char *method, Args &&...args)
{
  if (!g_initialized) {
    return std::nullopt;
  }
  try {
    py::object console = py::module_::import("oanim._console").attr("get")();
    return console.attr(method)(std::forward<Args>(args)...);
  }
  catch (py::error_already_set &error) {
    report(ReportType::Error, std::string("Console error in ") + method + ":\n" + format_exception(error));
  }
  return std::nullopt;
}

uint64_t console_version()
{
  if (!g_initialized) {
    return 0;
  }
  try {
    return py::module_::import("oanim._console").attr("get")().attr("version").cast<uint64_t>();
  }
  catch (py::error_already_set &error) {
    report(ReportType::Error, "Console error:\n" + format_exception(error));
    return 0;
  }
}

std::vector<ConsoleLine> console_lines()
{
  std::vector<ConsoleLine> lines;
  if (!g_initialized) {
    return lines;
  }
  try {
    py::list items = py::module_::import("oanim._console").attr("get")().attr("lines");
    lines.reserve(items.size());
    for (py::handle item : items) {
      py::tuple pair = item.cast<py::tuple>();
      lines.push_back({pair[0].cast<std::string>(), pair[1].cast<std::string>()});
    }
  }
  catch (py::error_already_set &error) {
    report(ReportType::Error, "Console error:\n" + format_exception(error));
  }
  return lines;
}

std::string console_prompt()
{
  const std::optional<py::object> result = console_call("prompt");
  return result ? result->cast<std::string>() : ">>> ";
}

std::vector<std::string> console_history()
{
  if (!g_initialized) {
    return {};
  }
  try {
    return py::module_::import("oanim._console").attr("get")().attr("history").cast<std::vector<std::string>>();
  }
  catch (py::error_already_set &error) {
    report(ReportType::Error, "Console error:\n" + format_exception(error));
    return {};
  }
}

void console_push(const std::string &line)
{
  g_python_runs++;
  console_call("push", line);
}

std::string console_complete(const std::string &line)
{
  const std::optional<py::object> result = console_call("complete", line);
  return result ? result->cast<std::string>() : line;
}

void console_clear()
{
  console_call("clear");
}

bool text_run(const std::string &name, const std::string &source)
{
  g_python_runs++;
  const std::optional<py::object> result = console_call("run_text", name, source);
  return result && result->cast<bool>();
}

void ipad_tick()
{
  if (!g_initialized) {
    return;
  }
  /* A mistake in it would come every frame: said a few times, then kept quiet. */
  static int errors = 0;
  try {
    const py::module_ ipad = py::module_::import("oanim.ipad");
    const bool changed = ipad.attr("_tick")().cast<bool>();
    if (changed) {
      /* Something besides a stroke (an undo, a setting) ran Python's way: what is drawn is made anew. */
      g_python_runs++;
    }
    ipad.attr("_flush")(changed);
  }
  catch (py::error_already_set &error) {
    if (errors++ < 3) {
      report(ReportType::Error, "Draw on iPad:\n" + format_exception(error));
    }
  }
}

std::string remote_run(const std::string &code)
{
  g_python_runs++;
  try {
    const py::object result = py::module_::import("oanim._remote").attr("run")(code);
    return py::module_::import("json").attr("dumps")(result).cast<std::string>();
  }
  catch (py::error_already_set &error) {
    return py::module_::import("json").attr("dumps")(py::dict(py::arg("error") = std::string(error.what())))
        .cast<std::string>();
  }
}

bool run_string(const std::string &code)
{
  if (!g_initialized) {
    report(ReportType::Error, "Python isn't running, so this can't be done");
    return false;
  }
  g_python_runs++;
  try {
    py::dict globals;
    globals["__name__"] = "__main__";
    globals["__builtins__"] = py::module_::import("builtins");
    py::exec(code, globals);
    return true;
  }
  catch (py::error_already_set &error) {
    return handle_script_error(error, "--python-expr");
  }
}

}  // namespace oanim::python

