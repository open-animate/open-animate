/* The Sculpt tool's operators (anim/sculpt.hh, assets/sculpt_presets.hh): a scripted stroke, picking
 * a brush or preset, saving and deleting presets, and F / Shift F to size the brush. */

#include <algorithm>
#include <cstdlib>
#include <sstream>
#include <string>
#include <vector>

#include "anim/animation.hh"
#include "anim/keep_poses.hh"
#include "anim/sculpt.hh"
#include "assets/sculpt_presets.hh"
#include "core/log.hh"
#include "data/document.hh"
#include "ops/edit_ops.hh"
#include "ops/operator.hh"
#include "wm/context.hh"

namespace oanim {

/* Picks a preset, as clicking it on the shelf does: the brush going keeps what it was changed to (for coming
 * back to), and the one coming takes what it was last changed to, else its saved settings. */
static void preset_apply(ToolSettings &ts, const SculptPreset &p)
{
  if (!ts.sculpt_preset.empty()) {
    ts.sculpt_changes[ts.sculpt_preset] = {ts.sculpt_radius, ts.sculpt_strength, ts.sculpt_falloff};
  }
  ts.sculpt_preset = p.name;
  ts.sculpt_brush = p.brush;
  ts.sculpt_radius = p.radius;
  ts.sculpt_strength = p.strength;
  ts.sculpt_falloff = p.falloff;
  if (const auto it = ts.sculpt_changes.find(p.name); it != ts.sculpt_changes.end()) {
    ts.sculpt_radius = it->second.radius;
    ts.sculpt_strength = it->second.strength;
    ts.sculpt_falloff = it->second.falloff;
  }
}

/* "x,y;x,y;...": the stroke's path in document space. */
static std::vector<float2> parse_path(const std::string &text)
{
  std::vector<float2> path;
  std::stringstream points(text);
  std::string item;
  while (std::getline(points, item, ';')) {
    float2 p;
    char comma = 0;
    std::stringstream xy(item);
    if (xy >> p.x >> comma >> p.y && comma == ',') {
      path.push_back(p);
    }
  }
  return path;
}

static OpStatus stroke_exec(Context &C)
{
  Document &doc = *C.document;
  const ToolSettings &ts = C.wm->tool_settings;
  SculptDab dab;
  dab.brush = ts.sculpt_brush;
  if (op_has_arg(C, "brush") && !sculpt_brush_from_id(op_arg(C, "brush"), &dab.brush)) {
    report(ReportType::Error, "brush= is one of GRAB, PUSH, SMOOTH, THICKNESS, PINCH, TWIST, SURFACE_SMOOTH");
    return OpStatus::Cancelled;
  }
  dab.falloff = ts.sculpt_falloff;
  if (op_has_arg(C, "falloff") && !sculpt_falloff_from_id(op_arg(C, "falloff"), &dab.falloff)) {
    report(ReportType::Error, "falloff= is one of SMOOTH, SPHERE, CONSTANT");
    return OpStatus::Cancelled;
  }
  dab.radius = std::max(op_arg_float(C, "radius", 0.1f), 1e-6f);
  dab.strength = op_arg_float(C, "strength", ts.sculpt_strength);
  dab.amount = op_arg_float(C, "amount", 1.0f);
  dab.invert = op_arg_bool(C, "invert");
  dab.selected_only = op_has_arg(C, "selected_only") ? op_arg_bool(C, "selected_only") : ts.sculpt_selected_only;
  dab.selected_edges = dab.selected_only && ts.select_mode == SelectMode::Edge;
  dab.mirror_x = op_has_arg(C, "mirror") ? int(op_arg_bool(C, "mirror")) : -1;
  dab.surface_sensitivity = op_has_arg(C, "sensitivity") ? op_arg_float(C, "sensitivity", 0.25f)
                                                         : ts.sculpt_surface_sensitivity;
  /* Dyntopo: resolution= points per unit of each layer's own space (0 or none: off), decimate= taking out the points
   * the line doesn't need when the stroke ends. */
  dab.resolution = std::max(op_arg_float(C, "resolution", 0.0f), 0.0f);
  dab.decimate = op_has_arg(C, "decimate") ? op_arg_bool(C, "decimate") : ts.sculpt_decimate;
  const std::vector<float2> path = parse_path(op_arg(C, "path"));
  if (path.empty()) {
    report(ReportType::Error, "path= gives the stroke's points: \"x,y;x,y;...\" (document space)");
    return OpStatus::Cancelled;
  }
  for (const float2 &p : path) {
    /* As op_arg_float takes a number: past this the sums overflow, and a point would land nowhere. */
    if (!(std::fabs(p.x) <= 1e7f && std::fabs(p.y) <= 1e7f)) {
      report(ReportType::Error, "path= has a place past ten million");
      return OpStatus::Cancelled;
    }
  }
  std::vector<uint64_t> ids;
  for (const Layer *l : editable_layers(C)) {
    ids.push_back(l->id);
  }
  const SetupSnapshot kept = doc.frame_current == 0 && op_arg_bool(C, "keep_poses") ? setup_snapshot(doc, ids)
                                                                                     : SetupSnapshot();
  dab.center = path.front();
  SculptStroke stroke = sculpt_stroke_begin(doc, ids, dab);
  int changed = 0;
  for (size_t i = 0; i < path.size(); i++) {
    dab.move = i > 0 ? path[i] - path[i - 1] : float2();
    /* Grab keeps to the line it took; the others work where the brush is now. */
    dab.center = path[i];
    if ((dab.brush == SculptBrush::Grab || dab.brush == SculptBrush::Push) && i == 0) {
      continue;
    }
    changed += sculpt_stroke_dab(doc, stroke, dab);
  }
  if (changed > 0) {
    changed += sculpt_stroke_end(doc, stroke, dab);
  }
  if (!kept.empty()) {
    animation_record(doc);
    keep_poses(doc, kept);
  }
  return changed > 0 ? OpStatus::Finished : OpStatus::Cancelled;
}

void sculpt_operators_register()
{
  const auto add = [](const char *idname, const char *name, const char *description, unsigned flag,
                      std::function<bool(Context &)> poll, std::function<OpStatus(Context &)> exec) {
    OperatorType ot;
    ot.idname = idname;
    ot.name = name;
    ot.description = description;
    ot.flag = flag;
    ot.poll = std::move(poll);
    ot.exec = std::move(exec);
    operators().add(std::move(ot));
  };
  const auto has_drawing = [](Context &C) { return C.document && !editable_layers(C).empty(); };
  const auto sculpt_tool = [](Context &C) { return C.wm->tool_settings.tool == Tool::Sculpt; };

  add("sculpt.stroke", "Sculpt",
      "A sculpt stroke over the drawings being edited",
      OPTYPE_REGISTER | OPTYPE_UNDO, has_drawing, stroke_exec);

  add("sculpt.simplify", "Simplify",
      "Remove points the shape doesn't need; only on unanimated drawings", OPTYPE_REGISTER | OPTYPE_UNDO, has_drawing,
      [](Context &C) {
        const float resolution = op_arg_float(C, "resolution", C.wm->tool_settings.sculpt_resolution);
        if (!(resolution > 0.0f)) {
          report(ReportType::Error, "resolution= is points per unit of the layer's own space (more than 0)");
          return OpStatus::Cancelled;
        }
        char used[32];
        std::snprintf(used, sizeof(used), "%g", double(resolution));
        op_arg_used(C, "resolution", used);
        std::vector<uint64_t> ids;
        std::string blocked;
        for (const Layer *l : editable_layers(C)) {
          const std::string why = sculpt_dyntopo_blocked(*C.document, l->id, false);
          if (why.empty()) {
            ids.push_back(l->id);
          }
          else if (blocked.empty()) {
            blocked = l->name + ": " + why;
          }
        }
        if (ids.empty()) {
          report(ReportType::Warning, !blocked.empty() ? "Nothing simplified (" + blocked + ")"
                                                       : std::string("Nothing to simplify"));
          return OpStatus::Cancelled;
        }
        /* Finished even when nothing goes at this Resolution, so dragging it finer in the Adjust Last Operation panel
         * puts back the points a coarser one took out. */
        const int gone = sculpt_simplify(*C.document, ids, resolution);
        const std::string count = std::to_string(gone) + (gone == 1 ? " point" : " points") + " removed";
        op_note(count);
        report(ReportType::Info, "Simplify: " + count);
        return OpStatus::Finished;
      });
  {
    OperatorType &ot = const_cast<OperatorType &>(*operators().find("sculpt.simplify"));
    ot.props = {op_float_property("resolution", "Resolution",
                                  "Points per unit of the layer's space; lower takes out more",
                                  "50", 1.0f, 500.0f, 0.5f)};
  }

  add("mesh.decimate", "Decimate Curve",
      "Thin out the selected points to a density, those the line needs least first; only on unanimated drawings",
      OPTYPE_REGISTER | OPTYPE_UNDO, has_drawing, [](Context &C) {
        ToolSettings &ts = C.wm->tool_settings;
        float density = op_arg_float(C, "density", ts.decimate_density);
        if (op_has_arg(C, "density") && !(density >= 0.0f)) {
          report(ReportType::Error, "density= is the most points to keep per 100 pixels of line, 0 or more");
          return OpStatus::Cancelled;
        }
        std::vector<uint64_t> ids;
        std::string blocked;
        int selected = 0;
        for (const Layer *l : editable_layers(C)) {
          /* A point with only a handle selected is one too, as for the menu. */
          std::vector<bool> picked(l->drawing.points.size(), false);
          for (size_t i = 0; i < picked.size(); i++) {
            picked[i] = l->drawing.points[i].selected;
          }
          for (const Curve &curve : l->drawing.curves) {
            for (const CurvePoint &cp : curve.points) {
              picked[size_t(cp.point)] = picked[size_t(cp.point)] || curve_point_selected(l->drawing, cp);
            }
          }
          const int here = int(std::count(picked.begin(), picked.end(), true));
          if (here == 0) {
            continue;
          }
          const std::string why = sculpt_dyntopo_blocked(*C.document, l->id, false);
          if (why.empty()) {
            ids.push_back(l->id);
            selected += here;
          }
          else if (blocked.empty()) {
            blocked = l->name + ": " + why;
          }
        }
        if (ids.empty()) {
          report(ReportType::Warning, blocked.empty() ? std::string("No points selected")
                                                      : "Nothing decimated (" + blocked + ")");
          return OpStatus::Cancelled;
        }
        /* 100 canvas pixels, in document units (the canvas is 2 tall). */
        const float hundred = 200.0f / float(std::max(C.document->height, 1));
        if (density < 0.0f) {
          /* Never run yet: half what they have now, to two figures. */
          char half[32];
          std::snprintf(half, sizeof(half), "%.2g",
                        double(sculpt_curve_density(*C.document, ids, 0.0f).density() * hundred * 0.5f));
          density = std::strtof(half, nullptr);
        }
        char used[32];
        std::snprintf(used, sizeof(used), "%g", double(density));
        op_arg_used(C, "density", used);
        ts.decimate_density = density;
        const SculptDensity found = sculpt_curve_density(*C.document, ids, density / hundred);
        /* Finished even when nothing goes (a high Density), so raising it in the Adjust Last Operation panel puts back
         * the points a lower one took out. */
        const int gone = sculpt_decimate_curve(*C.document, ids, density / hundred);
        const std::string count = std::to_string(gone) + " of " + std::to_string(selected) +
                                  (selected == 1 ? " point" : " points") + " removed";
        /* (Short enough for the panel; where every point left is one that never goes, what most of them are.) */
        std::string note = count, said = count;
        if (found.over == 0 || (gone == 0 && found.free > 0)) {
          note = said = "Already this sparse";
        }
        else if (gone == 0) {
          const std::pair<int, const char *> held[] = {{found.corners, "corners"},
                                                       {found.joined, "joined lines"},
                                                       {found.ends, "line ends"},
                                                       {found.grouped, "point groups"}};
          const auto most = std::max_element(std::begin(held), std::end(held),
                                             [](const auto &a, const auto &b) { return a.first < b.first; });
          if (most->first > 0) {
            note = std::string("None can go: ") + most->second;
            said.clear();
            for (const auto &[n, what] : held) {
              if (n > 0) {
                said += (said.empty() ? "none of the points can go (" : ", ") + std::to_string(n) + " at " + what;
              }
            }
            said += ")";
          }
        }
        op_note(note);
        report(ReportType::Info, "Decimate Curve: " + said);
        return OpStatus::Finished;
      });
  {
    OperatorType &ot = const_cast<OperatorType &>(*operators().find("mesh.decimate"));
    ot.props = {op_float_property("density", "Density",
                                  "The most points to keep per 100 pixels of line, on the canvas.\n"
                                  "A line with fewer stays as it is",
                                  "", 0.0f, 20.0f, 0.02f)};
  }

  add("sculpt.brush_set", "Set Sculpt Brush",
      "Pick a built-in sculpt brush", 0, nullptr, [](Context &C) {
        SculptBrush brush;
        if (!sculpt_brush_from_id(op_arg(C, "brush"), &brush)) {
          report(ReportType::Error, "brush= is one of GRAB, PUSH, SMOOTH, THICKNESS, PINCH, TWIST, SURFACE_SMOOTH");
          return OpStatus::Cancelled;
        }
        preset_apply(C.wm->tool_settings, sculpt_preset_default(brush));
        return OpStatus::Finished;
      });
  /* One per brush, for the Sculpt keymap (its keys take no arguments). */
  for (int i = 0; i < SCULPT_BRUSH_COUNT; i++) {
    const SculptBrush brush = SculptBrush(i);
    static std::vector<std::string> ids, names;
    ids.push_back(std::string("sculpt.brush_") + sculpt_brush_id(brush));
    for (char &c : ids.back()) {
      c = char(std::tolower(static_cast<unsigned char>(c)));
    }
    names.push_back(std::string("Sculpt Brush: ") + sculpt_brush_name(brush));
    OperatorType ot;
    ot.idname = ids.back();
    ot.name = names.back();
    ot.description = std::string("Pick the built-in ") + sculpt_brush_name(brush) + " brush";
    ot.poll = sculpt_tool;
    ot.exec = [brush](Context &C) {
      preset_apply(C.wm->tool_settings, sculpt_preset_default(brush));
      return OpStatus::Finished;
    };
    operators().add(std::move(ot));
  }

  add("sculpt.preset_load", "Load Sculpt Preset", "Pick a saved sculpt preset", 0,
      nullptr, [](Context &C) {
        const SculptPreset *p = sculpt_preset_find(op_arg(C, "name"));
        if (!p) {
          report(ReportType::Error, "No sculpt brush named \"" + op_arg(C, "name") + "\"");
          return OpStatus::Cancelled;
        }
        preset_apply(C.wm->tool_settings, *p);
        return OpStatus::Finished;
      });
  add("sculpt.preset_save", "Save Sculpt Preset",
      "Save the Sculpt brush and settings to the asset library",
      OPTYPE_REGISTER, nullptr, [](Context &C) {
        ToolSettings &ts = C.wm->tool_settings;
        SculptPreset p;
        p.name = op_arg(C, "name", sculpt_brush_name(ts.sculpt_brush));
        p.brush = ts.sculpt_brush;
        p.radius = ts.sculpt_radius;
        p.strength = ts.sculpt_strength;
        p.falloff = ts.sculpt_falloff;
        std::string error;
        const std::string saved = sculpt_preset_save(p, &error);
        if (saved.empty()) {
          report(ReportType::Error, error);
          return OpStatus::Cancelled;
        }
        ts.sculpt_preset = saved;
        /* Saved as it is: nothing changed from that. */
        ts.sculpt_changes.erase(saved);
        report(ReportType::Info, "Saved sculpt brush \"" + saved + "\"");
        return OpStatus::Finished;
      });
  add("sculpt.preset_remove", "Delete Sculpt Preset", "Delete a saved sculpt preset from the asset library",
      OPTYPE_REGISTER, nullptr, [](Context &C) {
        std::string error;
        if (!sculpt_preset_remove(op_arg(C, "name"), &error)) {
          report(ReportType::Error, error);
          return OpStatus::Cancelled;
        }
        C.wm->tool_settings.sculpt_changes.erase(op_arg(C, "name"));
        return OpStatus::Finished;
      });
  add("sculpt.radius_adjust", "Adjust Sculpt Radius", "Size the sculpt brush with the mouse (F)",
      0, sculpt_tool, [](Context &C) {
        C.wm->sculpt_adjust_request = 'R';
        return OpStatus::Finished;
      });
  add("sculpt.resolution_adjust", "Adjust Dyntopo Resolution",
      "Set Dyntopo's Resolution with the mouse (R)", 0, sculpt_tool, [](Context &C) {
        C.wm->sculpt_adjust_request = 'D';
        return OpStatus::Finished;
      });
  add("sculpt.strength_adjust", "Adjust Sculpt Strength",
      "Set the sculpt brush's strength with the mouse (Shift F)", 0, sculpt_tool, [](Context &C) {
        C.wm->sculpt_adjust_request = 'S';
        return OpStatus::Finished;
      });
}

}  // namespace oanim
