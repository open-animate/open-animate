/* Operators for the asset library (Preferences), for giving shapes a brush and for brush presets. */

#include <algorithm>
#include <cstdlib>
#include <string>

#include <nlohmann/json.hpp>

#include "anim/deform.hh"
#include "assets/asset_library.hh"
#include "wm/pen_input.hh"
#include "assets/brush_import.hh"
#include "assets/brush_carry.hh"
#include "assets/brush_presets.hh"
#include "assets/brushes.hh"
#include "assets/draw_presets.hh"
#include "core/log.hh"
#include "data/document.hh"
#include "data/material.hh"
#include "io/oanim_file.hh"
#include "ops/brush_pack_ops.hh"
#include "ops/edit_ops.hh"
#include "ops/operator.hh"
#include "ops/undo.hh"
#include "wm/context.hh"
#include "wm/file_dialog.hh"

namespace oanim {

int shapes_set_brush(Context &C, const BrushSettings &brush)
{
  int changed = 0;
  for (Layer *layer : editable_layers(C)) {
    VectorDrawing &drawing = layer->drawing;
    const std::vector<bool> selected = drawing_selected_shapes(drawing);
    for (size_t s = 0; s < drawing.shapes.size(); s++) {
      /* Stay Inside Line Art is each line's record of the Draw tool's, never a brush's: the line keeps its own. */
      BrushSettings next = brush;
      next.stay_inside_line_art = drawing.shapes[s].style.brush.stay_inside_line_art;
      if (selected[s] && drawing.shapes[s].style.brush != next) {
        drawing.shapes[s].style.brush = next;
        changed++;
      }
    }
  }
  return changed;
}

Shape *shown_shape(Context &C)
{
  const Document &doc = *C.document;
  const std::vector<Layer *> layers = editable_layers(C);
  for (Layer *layer : layers) {
    if (layer->id != doc.active_shape_layer) {
      continue;
    }
    const int s = drawing_shape_index(layer->drawing, doc.active_shape);
    if (s >= 0 && drawing_selected_shapes(layer->drawing)[size_t(s)]) {
      return &layer->drawing.shapes[size_t(s)];
    }
  }
  for (Layer *layer : layers) {
    const std::vector<bool> selected = drawing_selected_shapes(layer->drawing);
    for (int s = int(selected.size()) - 1; s >= 0; s--) {
      if (selected[size_t(s)]) {
        return &layer->drawing.shapes[size_t(s)];
      }
    }
  }
  return nullptr;
}

bool shown_shape_brush(Context &C, BrushSettings *r_brush)
{
  if (const Shape *shape = shown_shape(C)) {
    *r_brush = shape->style.brush;
    return true;
  }
  return false;
}

/* A brush layer's Layer Color given whole where any of it changed: by its parts, a line of another colour got a mix of both. */
static void layer_color_take(const BrushSettings &before, const BrushSettings &after, BrushSettings &target)
{
  const auto rgb = [](const BrushSettings &b) { return std::array{b.layer_color_r, b.layer_color_g, b.layer_color_b}; };
  if (rgb(before) != rgb(after)) {
    target.layer_color_r = after.layer_color_r;
    target.layer_color_g = after.layer_color_g;
    target.layer_color_b = after.layer_color_b;
  }
}

int shapes_change_brush(Context &C, const BrushSettings &before, const BrushSettings &after, bool whole_colors)
{
  int changed = 0;
  for (Layer *layer : editable_layers(C)) {
    VectorDrawing &drawing = layer->drawing;
    const std::vector<bool> selected = drawing_selected_shapes(drawing);
    for (size_t s = 0; s < drawing.shapes.size(); s++) {
      if (selected[s]) {
        BrushSettings &b = drawing.shapes[s].style.brush;
        const BrushSettings was = b;
        brush_settings_apply_changes(before, after, b);
        if (whole_colors) {
          layer_color_take(before, after, b);
          if (before.dual.tip.size() == after.dual.tip.size()) {
            for (size_t i = 0; i < std::min(after.dual.tip.size(), b.dual.tip.size()); i++) {
              layer_color_take(before.dual.tip[i], after.dual.tip[i], b.dual.tip[i]);
            }
          }
        }
        changed += b == was ? 0 : 1;
      }
    }
  }
  return changed;
}

/* One setting from its text (a typed operator argument). */
static bool setting_parse(const std::string &text, std::string &r) { r = text; return true; }
static bool setting_parse(const std::string &text, bool &r)
{
  r = text == "1" || text == "True" || text == "true";
  return r || text == "0" || text == "False" || text == "false";
}
static bool setting_parse(const std::string &text, float &r)
{
  char *end = nullptr;
  r = std::strtof(text.c_str(), &end);
  return end && end != text.c_str() && std::isfinite(r);
}
static bool setting_parse(const std::string &text, int &r)
{
  char *end = nullptr;
  r = int(std::strtol(text.c_str(), &end, 10));
  return end && end != text.c_str();
}
/* A Custom falloff curve: "x,y,in_x,in_y,out_x,out_y,aligned;..." (brush_falloff_curve_parse), kept usable. */
static bool setting_parse(const std::string &text, TimingCurve &r)
{
  if (!brush_falloff_curve_parse(text, r)) {
    return false;
  }
  brush_falloff_curve_clamp(r);
  return r.points.empty() == text.empty();
}
/* Dynamics as their JSON text ({"size": {"pressure": {"min", "max", "curve"}}}, brush_dynamics_to_json). */
static bool setting_parse(const std::string &text, BrushDynamicsSet &r)
{
  return brush_dynamics_from_json(text.empty() ? "{}" : text, &r);
}
/* Brush Layers above the base: one as a brush's settings in JSON text, several as a JSON list of them, or empty text
 * for none. */
static bool setting_parse(const std::string &text, BrushDual &r)
{
  r.tip.clear();
  if (text.empty() || text == "null" || text == "None") {
    return true;
  }
  BrushSettings tip;
  if (brush_settings_from_json(text, &tip)) {
    r.tip.push_back(tip);
    return true;
  }
  const nlohmann::json layers = nlohmann::json::parse(text, nullptr, false);
  if (!layers.is_array()) {
    return false;
  }
  for (const nlohmann::json &layer : layers) {
    if (!layer.is_object() || !brush_settings_from_json(layer.dump(), &tip)) {
      return false;
    }
    r.tip.push_back(tip);
  }
  return true;
}

/* The brush a preset operator works on: the Draw tool's (target TOOL) or the selected shapes'. */
static bool target_is_tool(Context &C)
{
  return op_arg(C, "target") == "TOOL";
}

/* The material eyedropper: the selected shapes take shape `from`'s material (linked to it) or, where its look is its
 * own, that look as theirs. Not a reference's shapes (their looks are the copy's own changes) or sub shapes (no look of
 * their own); the Draw tool takes the look. */
static OpStatus material_copy_from(Context &C, const Shape &from, const std::string &from_layer)
{
  Document &doc = *C.document;
  const Material *m = material_find(doc, from.material);
  const Style look = m ? m->style : from.style;
  if (target_is_tool(C)) {
    C.wm->tool_settings.style = look;
    C.undo_name = "Take Look";
    report(ReportType::Info, "The Draw tool took the look of " + (from.name.empty() ? std::string("a shape") : from.name));
    return OpStatus::Finished;
  }
  int picked = 0, changed = 0;
  for (Layer *l : editable_layers(C)) {
    if (l->is_reference() || !l->has_drawing()) {
      continue;
    }
    const std::vector<bool> selected = drawing_selected_shapes(l->drawing);
    for (size_t s = 0; s < selected.size(); s++) {
      Shape &to = l->drawing.shapes[s];
      if (!selected[s] || to.parent != 0) {
        continue;
      }
      picked++;
      const uint64_t material = m ? m->id : 0;
      if (to.material == material && to.style == look) {
        continue;
      }
      /* Unlinked by it: the material it had is remembered, as Unlink Material does. */
      if (material == 0 && to.material != 0) {
        if (const Material *was = material_find(doc, to.material)) {
          to.material_last = was->name;
        }
      }
      to.material = material;
      if (material != 0) {
        to.material_last.clear();
      }
      to.style = look;
      changed++;
    }
  }
  if (picked == 0) {
    report(ReportType::Warning, "Select a shape to give it that material");
    return OpStatus::Cancelled;
  }
  if (changed == 0) {
    report(ReportType::Info, "The selected shapes have that material already");
    return OpStatus::Cancelled;
  }
  C.undo_name = m ? "Link " + m->name : std::string("Take Look");
  report(ReportType::Info, (m ? "Linked " + m->name + " to " : std::string("Gave the look of ") +
                                    (from.name.empty() ? std::string("a shape") : from.name) + " in " + from_layer +
                                    " to ") +
                               std::to_string(changed) + (changed == 1 ? " shape" : " shapes"));
  return OpStatus::Finished;
}

/* mesh.style_copy_from: one look setting of a shape (`what`: FILL, LINE, WIDTH or BRUSH) onto the
 * selected shapes or the Draw tool; MATERIAL its whole material (material_copy_from). */
static OpStatus style_copy_from(Context &C, const std::string &what)
{
  const Layer *layer = layer_find(*C.document, std::strtoull(op_arg(C, "layer").c_str(), nullptr, 10));
  /* Only a whole number names a shape ("1e6", "2abc", "nan" and "" name none). */
  const int index = op_arg_int(C, "shape", -1);
  if (what != "FILL" && what != "LINE" && what != "WIDTH" && what != "BRUSH" && what != "MATERIAL") {
    report(ReportType::Error, "`what` is FILL, LINE, WIDTH, BRUSH or MATERIAL, not '" + what + "'");
    return OpStatus::Cancelled;
  }
  if (!layer || !layer->has_drawing()) {
    report(ReportType::Error, "No drawing layer to take it from");
    return OpStatus::Cancelled;
  }
  /* As it shows on the frame looked at (Edit Frame 0 has the document on frame 0 meanwhile). */
  const Document &there = C.document->placed_from && layer_find(*C.document->placed_from, layer->id) ?
                              *C.document->placed_from :
                              *C.document;
  const Layer &seen = *layer_find(there, layer->id);
  const bool modified = layer_has_modifier_effect(there, seen, false);
  const VectorDrawing shown = modified ? layer_evaluated_drawing(there, seen, false) : layer_drawing(there, seen);
  if (index < 0 || index >= int(shown.shapes.size())) {
    report(ReportType::Error, "No shape " + op_arg(C, "shape") + " in " + layer->name);
    return OpStatus::Cancelled;
  }
  if (what == "MATERIAL") {
    const Shape from = shown.shapes[size_t(index)];
    return material_copy_from(C, from, layer->name);
  }
  const Style &from = shown.shapes[size_t(index)].style;
  const auto take = [&](Style &to) {
    if (what == "FILL") {
      to.fill = from.fill;
    }
    else if (what == "LINE") {
      to.line = from.line;
    }
    else if (what == "WIDTH") {
      to.line_width = from.line_width;
    }
    else {
      to.brush = from.brush;
    }
  };
  if (target_is_tool(C)) {
    take(C.wm->tool_settings.style);
  }
  else {
    int shapes = 0;
    for (Layer *l : editable_layers(C)) {
      const std::vector<bool> selected = drawing_selected_shapes(l->drawing);
      for (size_t s = 0; s < selected.size(); s++) {
        if (selected[s]) {
          take(l->drawing.shapes[s].style);
          shapes++;
        }
      }
    }
    if (shapes == 0) {
      report(ReportType::Warning, "Select a shape to give it that");
      return OpStatus::Cancelled;
    }
  }
  const Shape &source = shown.shapes[size_t(index)];
  const char *names[] = {"fill colour", "line colour", "line width", "brush"};
  const int n = what == "FILL" ? 0 : what == "LINE" ? 1 : what == "WIDTH" ? 2 : 3;
  report(ReportType::Info, std::string("Took the ") + names[n] + " of " +
                               (source.name.empty() ? std::string("a shape") : source.name) + " in " + layer->name);
  return OpStatus::Finished;
}

/* A preset saved from a brush that somebody else's preset was loaded into stays theirs: their name and licence go with
 * it, however it was changed since. */
static void brush_credit_keep(Context &C, const BrushSettings &brush, BrushPreset &to)
{
  to.author.clear();
  to.licence.clear();
  if (brush.preset.empty()) {
    return;
  }
  const BrushPreset *in_library = library_brush_preset_find(brush.preset);
  const BrushPreset *in_file = document_brush_preset_find(*C.document, brush.preset);
  const bool library_first = target_is_tool(C) && tool_brush_library(C.wm->tool_settings);
  const BrushPreset *from = library_first ? (in_library ? in_library : in_file) : (in_file ? in_file : in_library);
  if (from && brush_is_theirs(from->author, brush_licence_of(*from))) {
    to.author = from->author;
    to.licence = brush_licence_of(*from);
  }
  else if (!from) {
    /* A line from a file made elsewhere: its pictures say whose they are. */
    brush_carried_credit(brush.name, &to.author, &to.licence);
  }
}

/* The Draw tool's brush written over the preset it is an edit of, which keeps whose it is and its place, and takes the
 * new name it's given. */
static OpStatus preset_edit(Context &C)
{
  ToolSettings &ts = C.wm->tool_settings;
  const std::string name = op_arg(C, "preset");
  const bool library = op_arg_bool(C, "library");
  std::string to = op_arg(C, "name");
  to.erase(0, std::min(to.find_first_not_of(" \t"), to.size()));
  to.erase(to.find_last_not_of(" \t") + 1);
  if (to.empty()) {
    to = name;
  }
  const BrushPreset *old = library ? library_brush_preset_find(name) : document_brush_preset_find(*C.document, name);
  if (!old) {
    report(ReportType::Error, "No brush preset named '" + name + "' in " + (library ? "the asset library" : "this file"));
    return OpStatus::Cancelled;
  }
  if (!library && to != name && document_brush_preset_find(*C.document, to)) {
    report(ReportType::Error, "This file has a brush named " + to + " already");
    return OpStatus::Cancelled;
  }
  draw_brush_sync(ts);
  const BrushSettings brush = tool_brush(ts);
  BrushPreset with = *old;
  with.builtin = false;
  with.name = to;
  with.settings = brush_settings_unnamed(brush);
  with.shape_files.clear();
  with.shape_data.clear();
  if (!brush.name.empty()) {
    brush_shape_bytes(brush.name, with.shape_files, with.shape_data);
  }
  if (library) {
    std::string error;
    if (to == name ? !library_brush_preset_replace(name, with, &error) :
                     !library_brush_preset_rename(name, to, with, &error))
    {
      report(ReportType::Error, error);
      return OpStatus::Cancelled;
    }
  }
  else {
    *document_brush_preset_find(*C.document, name) = with;
    if (to != name && !library_brush_preset_find(name)) {
      /* The lines drawn with it still name it. */
      document_for_each_shape(*C.document, [&](Layer &, Shape &shape) {
        if (shape.style.brush.preset == name) {
          shape.style.brush.preset = to;
        }
      });
    }
    brush_presets_register_shapes(*C.document);
  }
  report(ReportType::Info, "Saved brush " + to + (library ? " in the asset library" : " in this file"));
  for (BrushSettings &recent : ts.brush_recent) {
    if (recent.preset == name) {
      recent.preset = to;
    }
  }
  /* The pens not in use that have this brush, and what they were changed to, go on naming it. */
  const auto renamed = [&](BrushSettings &b, bool in_library) {
    if (b.preset == name && in_library == library) {
      b.preset = to;
    }
  };
  renamed(ts.style.brush, ts.brush_preset_library);
  renamed(ts.fill_brush, ts.fill_brush_library);
  for (auto &[pen, change] : ts.draw_changes) {
    renamed(change.brush, change.library);
  }
  if (library) {
    for (auto &[mode, pen] : ts.draw_kind_preset) {
      if (pen == name && draw_preset_find(to)) {
        pen = to;
      }
    }
  }
  /* What is drawn with now is that brush, as saved; the shelf shows its pen picked, unchanged. */
  if (const BrushPreset *read = library ? library_brush_preset_find(to) : nullptr) {
    /* As the file gives it back: its numbers rounded, its tip under the name the library has it by. */
    tool_brush(ts) = read->settings;
    draw_brush_sync(ts);
  }
  tool_brush(ts).preset = to;
  tool_brush_library(ts) = library;
  if (library) {
    ts.draw_changes.erase(name);
    const DrawPreset *pen = draw_preset_find(to);
    if (pen && pen->from_brush && ts.draw_mode == DrawMode::Freehand) {
      ts.draw_preset = pen->name;
      ts.draw_kind_preset[int(DrawMode::Freehand)] = pen->name;
      ts.draw_changes.erase(pen->name);
    }
  }
  return OpStatus::Finished;
}

static void asset_operator_add(const char *idname, const char *name, const char *description, unsigned flag,
                               std::function<OpStatus(Context &C)> exec)
{
  OperatorType ot;
  ot.idname = idname;
  ot.name = name;
  ot.description = description;
  ot.flag = flag;
  ot.exec = std::move(exec);
  operators().add(std::move(ot));
}

void asset_operators_register()
{
  asset_operator_add(
      "brush.import_file", "Import Brushes",
      "Import brushes from a file into the asset library",
      OPTYPE_REGISTER, [](Context &C) {
        const std::string path = op_arg(C, "filepath");
        if (path.empty()) {
          if (C.wm->background) {
            report(ReportType::Error, "brush.import_file needs a filepath without a window");
            return OpStatus::Cancelled;
          }
          return operator_call(C, "brush.import_open", {{"group", op_arg(C, "category")}});
        }
        const BrushImporter *importer = brush_importer_for(path);
        if (!importer) {
          /* A pack, a brush or a project. */
          return brushes_import_all(C, path, op_arg(C, "category"), op_arg_bool(C, "replace")) ? OpStatus::Finished
                                                                                              : OpStatus::Cancelled;
        }
        const BrushImportResult result = importer->read(path);
        if (!result.error.empty()) {
          report(ReportType::Error, "Couldn't read " + path + ":\n" + result.error);
          return OpStatus::Cancelled;
        }
        for (const std::string &note : result.notes) {
          report(ReportType::Warning, note);
        }
        std::string error;
        const std::vector<std::string> saved = brush_import_save(result, op_arg(C, "category"), &error);
        if (!error.empty()) {
          report(ReportType::Error, error);
        }
        if (saved.empty()) {
          return OpStatus::Cancelled;
        }
        std::string names;
        for (const std::string &name : saved) {
          names += (names.empty() ? "" : ", ") + name;
        }
        report(ReportType::Info, "Imported " + std::to_string(saved.size()) + (saved.size() == 1 ? " brush: " : " brushes: ") +
                                     names);
        brush_pressure_curve_take(result.pressure_curve);
        /* The asset library changed, not the file: no undo step. */
        return OpStatus::Finished;
      });

  asset_operator_add("preferences.asset_library_set", "Set Asset Library",
                     "Choose the folder that holds Open Animate's brushes, and set it up there", OPTYPE_REGISTER,
                     [](Context &C) {
                       const std::string directory = op_arg(C, "directory");
                       if (directory.empty()) {
                         if (C.wm->background) {
                           report(ReportType::Error, "preferences.asset_library_set needs a directory");
                           return OpStatus::Cancelled;
                         }
                         Context *ctx = &C;
                         file_dialog_folder([ctx](const std::string &path) {
                           operator_call(*ctx, "preferences.asset_library_set", {{"directory", path}});
                         });
                         return OpStatus::Cancelled;
                       }
                       return asset_library_set(directory) ? OpStatus::Finished : OpStatus::Cancelled;
                     });

  asset_operator_add("preferences.tablet_api_set", "Set Tablet API",
                     "Pick how pens are read: Automatic, Windows Ink or WinTab",
                     OPTYPE_REGISTER, [](Context &C) {
                       const std::string api = op_arg(C, "api");
                       if (api != "AUTOMATIC" && api != "WINDOWS_INK" && api != "WINTAB") {
                         report(ReportType::Error, "Unknown tablet API '" + api + "': use AUTOMATIC, WINDOWS_INK or WINTAB");
                         return OpStatus::Cancelled;
                       }
                       preferences().tablet_api = api == "AUTOMATIC" ? 0 : api == "WINDOWS_INK" ? 1 : 2;
                       preferences_save();
                       pen_input_set_api(TabletApi(preferences().tablet_api));
                       return OpStatus::Finished;
                     });

  asset_operator_add("preferences.brushes_reload", "Reload Brushes",
                     "Read the asset library's Brush Shapes and Brush Presets folders again", OPTYPE_REGISTER,
                     [](Context &) {
                       brushes_reload();
                       return OpStatus::Finished;
                     });

  asset_operator_add("mesh.brush_set", "Set Brush Shape",
                     "Paint the selected shapes' lines with a brush shape",
                     OPTYPE_REGISTER | OPTYPE_UNDO | OPTYPE_MIRROR, [](Context &C) {
                       const std::string name = op_arg(C, "brush");
                       if (!name.empty() && !brush_find(name)) {
                         report(ReportType::Error, "No brush shape named '" + name + "' in the asset library");
                         return OpStatus::Cancelled;
                       }
                       int shapes = 0;
                       for (Layer *layer : editable_layers(C)) {
                         const std::vector<bool> selected = drawing_selected_shapes(layer->drawing);
                         for (size_t s = 0; s < selected.size(); s++) {
                           if (selected[s]) {
                             layer->drawing.shapes[s].style.brush.name = name;
                             shapes++;
                           }
                         }
                       }
                       if (shapes == 0) {
                         report(ReportType::Warning, "Select a point of a shape to give it a brush");
                         return OpStatus::Cancelled;
                       }
                       return OpStatus::Finished;
                     });

  /* Brush presets (assets/brush_presets.hh). */
  asset_operator_add("brush.preset_add", "Add Brush Preset",
                     "Save the brush as a preset, in the project or the asset library",
                     OPTYPE_REGISTER | OPTYPE_UNDO, [](Context &C) {
                       BrushSettings brush;
                       if (target_is_tool(C)) {
                         /* With the size and opacity it draws at. */
                         draw_brush_sync(C.wm->tool_settings);
                         brush = tool_brush(C.wm->tool_settings);
                       }
                       else if (!shown_shape_brush(C, &brush)) {
                         report(ReportType::Warning, "Select a shape to keep its brush as a preset");
                         return OpStatus::Cancelled;
                       }
                       std::string name = op_arg(C, "name");
                       if (name.empty()) {
                         name = brush.name.empty() ? std::string("Solid") : brush.name;
                       }
                       std::string added_name;
                       if (op_arg(C, "library") == "1") {
                         BrushPreset preset;
                         preset.name = name;
                         preset.settings = brush_settings_unnamed(brush);
                         brush_credit_keep(C, brush, preset);
                         if (!brush.name.empty()) {
                           brush_shape_bytes(brush.name, preset.shape_files, preset.shape_data);
                         }
                         std::string error;
                         bool copied = false;
                         added_name = library_brush_preset_save(preset, op_arg(C, "category"), &error, &copied);
                         if (added_name.empty()) {
                           report(ReportType::Error, error);
                           return OpStatus::Cancelled;
                         }
                         const BrushPreset *saved = library_brush_preset_find(added_name);
                         report(ReportType::Info, "Saved brush " + added_name + " to Library / " +
                                                      (saved ? saved->group : std::string()) +
                                                      (copied ? " (its shape copied into Brush Shapes)" : ""));
                       }
                       else {
                         BrushPreset credit;
                         brush_credit_keep(C, brush, credit);
                         BrushPreset &added =
                             document_brush_preset_add(*C.document, name, brush_settings_unnamed(brush), op_arg(C, "category"));
                         added.author = credit.author;
                         added.licence = credit.licence;
                         added_name = added.name;
                         report(ReportType::Info, "Added brush preset " + added_name + " to the project");
                       }
                       const std::string added = added_name;
                       /* The brush is now that preset's. */
                       BrushSettings named = brush;
                       named.preset = added;
                       if (target_is_tool(C)) {
                         tool_brush(C.wm->tool_settings).preset = added;
                         tool_brush_library(C.wm->tool_settings) = op_arg(C, "library") == "1";
                       }
                       else {
                         shapes_change_brush(C, brush, named);
                       }
                       brush_presets_register_shapes(*C.document);
                       return OpStatus::Finished;
                     });

  asset_operator_add("brush.preset_load", "Load Brush Preset",
                     "Give the selected shapes or the Draw tool a copy of a preset's brush",
                     OPTYPE_REGISTER | OPTYPE_UNDO, [](Context &C) {
                       const std::string name = op_arg(C, "preset");
                       const bool library = op_arg(C, "library") == "1";
                       const BrushPreset *preset = library ? library_brush_preset_find(name)
                                                           : document_brush_preset_find(*C.document, name);
                       if (!preset) {
                         report(ReportType::Error, std::string("No brush preset named '") + name + "' in " +
                                                       (library ? "the asset library" : "this file"));
                         return OpStatus::Cancelled;
                       }
                       const bool tool = target_is_tool(C);
                       BrushSettings current;
                       if (tool) {
                         current = tool_brush(C.wm->tool_settings);
                       }
                       else if (!shown_shape_brush(C, &current)) {
                         report(ReportType::Warning, "Select a shape to give it the preset's brush");
                         return OpStatus::Cancelled;
                       }
                       BrushSettings settings = preset->settings;
                       settings.preset = preset->name;
                       const bool missing = !settings.name.empty() && !brush_find(settings.name);
                       if (missing) {
                         /* The rest of the preset still applies; the shape stays what it was. */
                         settings.name = current.name;
                         report(ReportType::Warning, "Preset " + preset->name + ": its shape \"" +
                                                         preset->settings.name +
                                                         "\" isn't in the asset library, so the shape stayed");
                       }
                       if (tool) {
                         ToolSettings &ts = C.wm->tool_settings;
                         tool_brush(ts) = settings;
                         tool_brush_library(ts) = library;
                         /* It draws at its own width, if it has one; a library brush is the Stroke Pen's pen of its
                          * name, which the shelf then shows picked. */
                         if (settings.draw_size > 0.0f && !tool_brush_is_fill(ts)) {
                           ts.style.line_width = settings.draw_size;
                         }
                         const DrawPreset *pen = library ? draw_preset_find(preset->name) : nullptr;
                         if (pen && pen->from_brush && ts.draw_mode == DrawMode::Freehand) {
                           ts.draw_preset = pen->name;
                           ts.draw_kind_preset[int(DrawMode::Freehand)] = pen->name;
                           ts.draw_changes.erase(pen->name);
                         }
                         /* Its size, opacity and stabilization come with it. */
                         draw_brush_sync(ts);
                       }
                       else {
                         shapes_set_brush(C, settings);
                       }
                       return OpStatus::Finished;
                     });

  asset_operator_add("brush.setting_set", "Set Brush Setting",
                     "Change one brush setting on the selected shapes or the Draw tool",
                     OPTYPE_REGISTER | OPTYPE_UNDO, [](Context &C) {
                       const std::string key = op_arg(C, "setting"), value = op_arg(C, "value");
                       /* The setting read into `b`: 0 no such setting, 1 unreadable, 2 set. */
                       const auto set_on = [&](BrushSettings &b) {
                         int result = 0;
                         const int was_kind = b.taper_kind;
#define OANIM_BRUSH_SET(type, field, name)   if (key == name || key == #field) {     result = setting_parse(value, b.field) ? 2 : 1;   }
                         OANIM_BRUSH_SETTINGS(OANIM_BRUSH_SET)
#undef OANIM_BRUSH_SET
                         /* What Smudge With Pressure was: Color Pickup's Pressure input. */
                         if (key == "rasterPressure" || key == "raster_pressure") {
                           float amount = 0.0f;
                           result = setting_parse(value, amount) ? 2 : 1;
                           if (result == 2) {
                             brush_pickup_pressure_set(b.dynamics, amount);
                           }
                         }
                         if (result != 2) {
                           return result;
                         }
                         /* The settings that carry others with them. */
                         if (key == "tipOrder" || key == "tip_order") {
                           brush_tip_order_set(b, b.tip_order);
                         }
                         if ((key == "taperKind" || key == "taper_kind") && b.taper_kind != was_kind) {
                           brush_taper_kind_set(b, std::clamp(b.taper_kind, 0, int(BrushTaperKind::Fade)), was_kind);
                         }
                         /* Smudge, Blend or Carry set: Color Mixing on, so they mix. */
                         if ((key == "rasterMode" || key == "raster_mode") && b.raster_mode != 0) {
                           b.wet_paint = true;
                         }
                         if (key == "flipXMode" || key == "flip_x_mode") {
                           brush_flip_set(b, 0, b.flip_x_mode);
                         }
                         if (key == "flipYMode" || key == "flip_y_mode") {
                           brush_flip_set(b, 1, b.flip_y_mode);
                         }
                         /* The older settings pick the order or mode they say. */
                         if (key == "randomOrder" || key == "random_order") {
                           brush_tip_order_set(b, int(b.random_order ? BrushTipOrder::Random : BrushTipOrder::InTurn));
                         }
                         if (key == "flipX" || key == "flip_x") {
                           brush_flip_set(b, 0, int(b.flip_x ? BrushFlip::Always : BrushFlip::Off));
                         }
                         if (key == "flipY" || key == "flip_y") {
                           brush_flip_set(b, 1, int(b.flip_y ? BrushFlip::Always : BrushFlip::Off));
                         }
                         brush_settings_clamp(b);
                         return result;
                       };
                       BrushSettings probe;
                       const int known = set_on(probe);
                       if (known != 2) {
                         report(ReportType::Error, known == 1 ? "Can't read '" + value + "' for " + key
                                                              : "No brush setting called '" + key + "'");
                         return OpStatus::Cancelled;
                       }
                       if (target_is_tool(C)) {
                         ToolSettings &ts = C.wm->tool_settings;
                         set_on(tool_brush(ts));
                         /* Not the brush's but the Draw tool's own (its Options), which lines take as they're drawn. */
                         if (key == "stayInsideLineArt" || key == "stay_inside_line_art") {
                           ts.draw_stay_inside_line_art = std::exchange(tool_brush(ts).stay_inside_line_art, false);
                         }
                         return OpStatus::Finished;
                       }
                       int shapes = 0;
                       for (Layer *layer : editable_layers(C)) {
                         const std::vector<bool> selected = drawing_selected_shapes(layer->drawing);
                         for (size_t s = 0; s < selected.size(); s++) {
                           if (selected[s]) {
                             set_on(layer->drawing.shapes[s].style.brush);
                             shapes++;
                           }
                         }
                       }
                       if (shapes == 0) {
                         report(ReportType::Warning, "Select a shape to change its brush");
                         return OpStatus::Cancelled;
                       }
                       return OpStatus::Finished;
                     });

  asset_operator_add(
      "brush.preset_update", "Keep in Brush Preset",
      "Save the brush's Size, Opacity and Stabilization into its preset",
      OPTYPE_REGISTER | OPTYPE_UNDO, [](Context &C) {
        ToolSettings &ts = C.wm->tool_settings;
        if (ts.draw_mode != DrawMode::Freehand) {
          return OpStatus::Cancelled;
        }
        draw_brush_sync(ts);
        const std::string name = tool_brush(ts).preset;
        if (name.empty()) {
          /* A brush of no preset: nothing to keep it in. */
          return OpStatus::Cancelled;
        }
        if (name == ts.brush_editing) {
          /* Its Save keeps them, or its Cancel drops them. */
          return OpStatus::Cancelled;
        }
        /* Where it came from; the other if that has none of its name now. */
        bool library = tool_brush_library(ts);
        const BrushPreset *old = library ? library_brush_preset_find(name) : document_brush_preset_find(*C.document, name);
        if (!old) {
          library = !library;
          old = library ? library_brush_preset_find(name) : document_brush_preset_find(*C.document, name);
        }
        if (!old) {
          return OpStatus::Cancelled;
        }
        BrushSettings kept = old->settings;
        const BrushSettings &b = tool_brush(ts);
        if (op_arg_bool(C, "size")) {
          kept.draw_size = ts.style.line_width;
        }
        if (op_arg_bool(C, "opacity")) {
          kept.draw_opacity = b.draw_opacity;
        }
        if (op_arg_bool(C, "stabilize")) {
          kept.stabilize_window = b.stabilize_window;
        }
        if (op_arg_bool(C, "wobble")) {
          kept.wobble_filter = b.wobble_filter;
          kept.wobble_expression = b.wobble_expression;
        }
        if (kept == old->settings) {
          return OpStatus::Cancelled;
        }
        if (library) {
          BrushPreset with = *old;
          with.settings = kept;
          if (!kept.name.empty()) {
            brush_shape_bytes(kept.name, with.shape_files, with.shape_data);
          }
          std::string error;
          if (!library_brush_preset_replace(name, with, &error, nullptr)) {
            report(ReportType::Warning, "Brush " + name + " keeps its saved settings: " + error);
            return OpStatus::Cancelled;
          }
          /* The shelf's pen of its name, as now saved: no longer a change of this session's. */
          ts.draw_changes.erase(name);
          /* Nothing in the file changed: no undo step. */
          return OpStatus::Cancelled;
        }
        document_brush_preset_find(*C.document, name)->settings = kept;
        return OpStatus::Finished;
      });

  asset_operator_add("mesh.style_copy_from", "Copy Look From Shape",
                     "Copy one look setting from a shape onto the selected shapes",
                     OPTYPE_REGISTER | OPTYPE_UNDO, [](Context &C) { return style_copy_from(C, op_arg(C, "what")); });
  asset_operator_add("brush.copy_from", "Copy Brush From Shape",
                     "Copy a shape's whole brush onto the selected shapes",
                     OPTYPE_REGISTER | OPTYPE_UNDO, [](Context &C) { return style_copy_from(C, "BRUSH"); });

  asset_operator_add("brush.preset_remove", "Remove Brush Preset",
                     "Delete a preset; from the asset library it can't be undone",
                     OPTYPE_REGISTER | OPTYPE_UNDO, [](Context &C) {
                       const std::string name = op_arg(C, "preset");
                       if (op_arg(C, "library") == "1") {
                         std::string error;
                         if (!library_brush_preset_remove(name, &error)) {
                           report(ReportType::Error, error);
                           return OpStatus::Cancelled;
                         }
                         report(ReportType::Info, "Deleted brush preset " + name + " from the asset library");
                         /* Nothing in the file changed: no undo step. */
                         return OpStatus::Cancelled;
                       }
                       std::vector<BrushPreset> &presets = C.document->brush_presets;
                       const size_t before = presets.size();
                       std::erase_if(presets, [&](const BrushPreset &p) { return p.name == name; });
                       if (presets.size() == before) {
                         report(ReportType::Error, "No brush preset named '" + name + "' in this file");
                         return OpStatus::Cancelled;
                       }
                       brush_presets_register_shapes(*C.document);
                       return OpStatus::Finished;
                     });

  asset_operator_add("brush.preset_replace", "Replace with Current Brush",
                     "Replace the preset with the current brush; in the library, can't be undone",
                     OPTYPE_REGISTER | OPTYPE_UNDO, [](Context &C) {
                       const std::string name = op_arg(C, "preset");
                       const bool library = op_arg(C, "library") == "1";
                       const BrushPreset *old = library ? library_brush_preset_find(name)
                                                        : document_brush_preset_find(*C.document, name);
                       if (!old) {
                         report(ReportType::Error, std::string("No brush preset named '") + name + "' in " +
                                                       (library ? "the asset library" : "this file"));
                         return OpStatus::Cancelled;
                       }
                       const bool tool = target_is_tool(C);
                       BrushSettings brush;
                       float width = 0.0f;
                       if (tool) {
                         draw_brush_sync(C.wm->tool_settings);
                         brush = tool_brush(C.wm->tool_settings);
                         /* (The Fill Pen's size is no brush's: the brush keeps its own.) */
                         width = tool_brush_is_fill(C.wm->tool_settings) ? 0.0f : C.wm->tool_settings.style.line_width;
                       }
                       else if (const Shape *shape = shown_shape(C)) {
                         brush = shape->style.brush;
                         width = shape->style.line_width;
                       }
                       else {
                         report(ReportType::Warning, "Select a shape to put its brush in the preset");
                         return OpStatus::Cancelled;
                       }
                       BrushPreset with;
                       with.name = name;
                       with.settings = brush_settings_unnamed(brush);
                       brush_credit_keep(C, brush, with);
                       /* It draws at the width it has now. */
                       if (width > 0.0f) {
                         with.settings.draw_size = width;
                       }
                       if (!brush.name.empty()) {
                         brush_shape_bytes(brush.name, with.shape_files, with.shape_data);
                       }
                       if (library) {
                         std::string error;
                         bool copied = false;
                         if (!library_brush_preset_replace(name, with, &error, &copied)) {
                           report(ReportType::Error, error);
                           return OpStatus::Cancelled;
                         }
                         report(ReportType::Info, "Replaced brush " + name + " in the asset library with the current brush" +
                                                      (copied ? " (its shape copied into Brush Shapes)" : ""));
                       }
                       else {
                         BrushPreset *in_file = document_brush_preset_find(*C.document, name);
                         in_file->settings = with.settings;
                         in_file->author = with.author;
                         in_file->licence = with.licence;
                         in_file->shape_files = with.shape_files;
                         in_file->shape_data = with.shape_data;
                         brush_presets_register_shapes(*C.document);
                         report(ReportType::Info, "Replaced brush preset " + name + " with the current brush");
                       }
                       /* The brush is now that preset's, as saved. */
                       BrushSettings as_saved = brush;
                       as_saved.preset = name;
                       if (tool) {
                         ToolSettings &ts = C.wm->tool_settings;
                         tool_brush(ts).preset = name;
                         tool_brush_library(ts) = library;
                         /* The shelf shows that pen picked, unchanged. */
                         const DrawPreset *shelf_pen = library ? draw_preset_find(name) : nullptr;
                         if (shelf_pen && shelf_pen->from_brush && ts.draw_mode == DrawMode::Freehand) {
                           ts.draw_preset = shelf_pen->name;
                           ts.draw_kind_preset[int(DrawMode::Freehand)] = shelf_pen->name;
                           ts.draw_changes.erase(shelf_pen->name);
                         }
                       }
                       else {
                         shapes_change_brush(C, brush, as_saved);
                       }
                       return OpStatus::Finished;
                     });

  asset_operator_add("brush.preset_edit", "Edit Brush",
                     "Save the Draw tool's brush as the preset, under a new name if given one; in the library, can't be undone",
                     OPTYPE_REGISTER | OPTYPE_UNDO, [](Context &C) { return preset_edit(C); });

  asset_operator_add("brush.preset_duplicate", "Duplicate Brush Preset",
                     "Duplicate the preset under a new name",
                     OPTYPE_REGISTER | OPTYPE_UNDO, [](Context &C) {
                       const std::string name = op_arg(C, "preset");
                       if (op_arg(C, "library") == "1") {
                         const BrushPreset *preset = library_brush_preset_find(name);
                         if (!preset) {
                           report(ReportType::Error, "No brush preset named '" + name + "' in the asset library");
                           return OpStatus::Cancelled;
                         }
                         /* A copy: the reload in Save moves what `preset` points at. */
                         const BrushPreset copy = *preset;
                         std::string error;
                         const std::string saved = library_brush_preset_save(copy, copy.group, &error);
                         if (saved.empty()) {
                           report(ReportType::Error, error);
                           return OpStatus::Cancelled;
                         }
                         report(ReportType::Info, "Duplicated brush " + name + " as " + saved);
                         /* Nothing in the file changed: no undo step. */
                         return OpStatus::Cancelled;
                       }
                       const BrushPreset *preset = document_brush_preset_find(*C.document, name);
                       if (!preset) {
                         report(ReportType::Error, "No brush preset named '" + name + "' in this file");
                         return OpStatus::Cancelled;
                       }
                       /* The whole preset, its shape's copies too (the library may not have that shape). */
                       BrushPreset copy = *preset;
                       copy.name = brush_preset_unique_name(
                           name, [&](const std::string &n) { return document_brush_preset_find(*C.document, n) != nullptr; });
                       copy.builtin = false;
                       const std::string added = copy.name;
                       std::vector<BrushPreset> &presets = C.document->brush_presets;
                       /* Beside the original. */
                       const auto at = std::find_if(presets.begin(), presets.end(),
                                                    [&](const BrushPreset &p) { return p.name == name; });
                       presets.insert(at + 1, std::move(copy));
                       brush_presets_register_shapes(*C.document);
                       report(ReportType::Info, "Duplicated brush preset " + name + " as " + added);
                       return OpStatus::Finished;
                     });

  asset_operator_add("brush.group_add", "New Brush Group",
                     "Make an empty brush group",
                     OPTYPE_REGISTER | OPTYPE_UNDO, [](Context &C) {
                       std::string error;
                       const bool library = op_arg(C, "library") == "1";
                       const std::string added = library ? library_brush_category_add(op_arg(C, "name"), &error)
                                                         : document_brush_group_add(*C.document, op_arg(C, "name"), &error);
                       if (added.empty()) {
                         report(ReportType::Error, error);
                         return OpStatus::Cancelled;
                       }
                       report(ReportType::Info, "Made brush group " + added + (library ? " in the asset library" : ""));
                       /* A library folder changes nothing in the file: no undo step. */
                       return library ? OpStatus::Cancelled : OpStatus::Finished;
                     });

  asset_operator_add("brush.group_move", "Move Brush Group",
                     "Move the brush group to a new place in its list",
                     OPTYPE_REGISTER | OPTYPE_UNDO, [](Context &C) {
                       const std::string name = op_arg(C, "name");
                       const bool library = op_arg(C, "library") == "1";
                       int index = 0;
                       try {
                         index = std::stoi(op_arg(C, "index"));
                       }
                       catch (const std::exception &) {
                         report(ReportType::Error, "Give the place to move the group to (index)");
                         return OpStatus::Cancelled;
                       }
                       if (library) {
                         std::string error;
                         if (!library_brush_category_move(name, index, &error)) {
                           report(ReportType::Error, error);
                         }
                         /* The library's order isn't in the file: no undo step. */
                         return OpStatus::Cancelled;
                       }
                       if (!document_brush_group_move(*C.document, name, index)) {
                         report(ReportType::Error, "The project has no brush group named " + name);
                         return OpStatus::Cancelled;
                       }
                       return OpStatus::Finished;
                     });

  asset_operator_add("brush.preset_move", "Move Brush",
                     "Move the brush to a new place in its group",
                     OPTYPE_REGISTER | OPTYPE_UNDO, [](Context &C) {
                       const std::string name = op_arg(C, "preset");
                       const bool library = op_arg(C, "library") == "1";
                       int index = 0;
                       try {
                         index = std::stoi(op_arg(C, "index"));
                       }
                       catch (const std::exception &) {
                         report(ReportType::Error, "Give the place to move the brush to (index)");
                         return OpStatus::Cancelled;
                       }
                       if (library) {
                         std::string error;
                         if (!library_brush_preset_move(name, index, &error)) {
                           report(ReportType::Error, error);
                         }
                         /* The library's order isn't in the file: no undo step. */
                         return OpStatus::Cancelled;
                       }
                       if (!document_brush_preset_move(*C.document, name, index)) {
                         report(ReportType::Error, "No brush preset named '" + name + "' in the project");
                         return OpStatus::Cancelled;
                       }
                       return OpStatus::Finished;
                     });

  asset_operator_add("brush.preset_save_to_library", "Save Brush Preset to Library",
                     "Copy a project preset into the asset library, for every project",
                     OPTYPE_REGISTER, [](Context &C) {
                       const std::string name = op_arg(C, "preset");
                       const BrushPreset *preset = document_brush_preset_find(*C.document, name);
                       if (!preset) {
                         report(ReportType::Error, "No brush preset named '" + name + "' in the project");
                         return OpStatus::Cancelled;
                       }
                       std::string error;
                       bool copied = false;
                       const std::string saved = library_brush_preset_save(*preset, op_arg(C, "category"), &error, &copied);
                       if (saved.empty()) {
                         report(ReportType::Error, error);
                         return OpStatus::Cancelled;
                       }
                       const BrushPreset *in_library = library_brush_preset_find(saved);
                       report(ReportType::Info, "Saved brush " + saved + " to Library / " +
                                                    (in_library ? in_library->group : std::string()) +
                                                    (copied ? " (its shape copied into Brush Shapes)" : ""));
                       return OpStatus::Finished;
                     });
}

}  // namespace oanim
