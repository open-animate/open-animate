/* Sharing brushes: packs written and read (assets/brush_pack.hh), and an import taken back. */

#include "ops/brush_pack_ops.hh"

#include <algorithm>
#include <map>
#include <set>

#include <nlohmann/json.hpp>

#include "assets/asset_library.hh"
#include "assets/brush_presets.hh"
#include "core/log.hh"
#include "data/document.hh"
#include "editors/brush_editor.hh"
#include "editors/brush_pack_window.hh"
#include "ops/operator.hh"
#include "wm/context.hh"
#include "wm/file_dialog.hh"

namespace oanim {

/* The last import, for its Undo. The library isn't in any file, so this is no step of the file's undo. */
static BrushImportDone g_last_import;

void brush_pressure_curve_take(const std::vector<std::vector<double>> &points)
{
  TimingCurve curve;
  for (const std::vector<double> &p : points) {
    if (p.size() >= 6) {
      TimingPoint t;
      t.co = {float(p[0]), float(p[1])};
      t.in = {float(p[2]), float(p[3])};
      t.out = {float(p[4]), float(p[5])};
      t.aligned = p.size() < 7 || p[6] != 0.0;
      curve.points.push_back(t);
    }
  }
  brush_falloff_curve_clamp(curve);
  if (!curve.empty()) {
    preferences().pen_pressure_curve = curve;
    preferences_save();
    report(ReportType::Info, "The pen pressure curve that came with them is in Preferences (Tablet)");
  }
}

bool brushes_import(Context &C, const BrushPack &pack, const std::vector<BrushImportItem> &items,
                    const std::string &group)
{
  (void)C;
  BrushImportDone done;
  std::string error;
  if (!brush_pack_import(pack, items, group, done, &error)) {
    report(ReportType::Error, error);
    return false;
  }
  for (const std::string &note : pack.notes) {
    report(ReportType::Warning, note);
  }
  brush_pressure_curve_take(pack.pressure_curve);
  const std::string what = done.names.size() == 1 ? done.names[0] : std::to_string(done.names.size()) + " brushes";
  const std::string where = done.groups.size() == 1 ? done.groups[0] : std::to_string(done.groups.size()) + " groups";
  report(ReportType::Info, "Imported " + what + " into " + where);
  report_link("Undo", "brush.import_undo");
  brush_panel_groups_changed(done.groups.empty() ? std::string() : done.groups[0]);
  g_last_import = std::move(done);
  return true;
}

bool brushes_import_all(Context &C, const std::string &path, const std::string &group, bool replace)
{
  BrushPack pack;
  std::string error;
  if (!brush_pack_read(path, pack, &error)) {
    report(ReportType::Error, error);
    return false;
  }
  std::vector<BrushImportItem> items;
  /* The pack's brushes the library has already, by the name each has there; and the library's that are written over. */
  std::map<size_t, std::string> same;
  std::set<std::string> over;
  for (size_t i = 0; i < pack.brushes.size(); i++) {
    std::string where;
    const PackMatch match = brush_pack_match(pack, pack.brushes[i], &where);
    if (match == PackMatch::Same) {
      same[i] = where;
      continue;
    }
    items.push_back({i, replace && match == PackMatch::NameUsed});
    if (items.back().replace) {
      over.insert(pack.brushes[i].name);
    }
  }
  /* One the library has under a name that is written over comes in too, or it would be gone. */
  for (bool again = true; again;) {
    again = false;
    for (auto it = same.begin(); it != same.end();) {
      if (!over.contains(it->second)) {
        ++it;
        continue;
      }
      const std::string &name = pack.brushes[it->first].name;
      const bool used = library_brush_preset_find(name) != nullptr;
      items.push_back({it->first, used});
      again = (used && over.insert(name).second) || again;
      it = same.erase(it);
    }
  }
  std::sort(items.begin(), items.end(), [](const BrushImportItem &a, const BrushImportItem &b) { return a.brush < b.brush; });
  if (items.empty()) {
    report(ReportType::Info, pack.brushes.empty() ? pack.name + " has no brushes of its own"
                                                  : "You have every brush in " + pack.name + " already");
    return false;
  }
  return brushes_import(C, pack, items, group);
}

static void operator_add(const char *idname, const char *name, const char *description,
                         std::function<OpStatus(Context &C)> exec)
{
  OperatorType ot;
  ot.idname = idname;
  ot.name = name;
  ot.description = description;
  ot.flag = OPTYPE_REGISTER;
  ot.exec = std::move(exec);
  operators().add(std::move(ot));
}

/* The brushes `brush.export` was asked for: `presets`, a JSON list of names, else the whole group's. Those that come
 * with the app are left out: everyone has them. */
static std::vector<BrushPreset> presets_to_export(Context &C, bool library, const std::string &group)
{
  std::vector<BrushPreset> found;
  const nlohmann::json names = nlohmann::json::parse(op_arg(C, "presets"), nullptr, false);
  for (const BrushPreset &p : library ? library_brush_presets() : C.document->brush_presets) {
    const bool wanted = names.is_array() ? std::find(names.begin(), names.end(), nlohmann::json(p.name)) != names.end()
                                         : !group.empty() && p.group == group;
    if (wanted && !p.builtin) {
      found.push_back(p);
    }
  }
  return found;
}

void brush_pack_operators_register()
{
  operator_add("brush.export", "Export Brushes", "Save brushes as a file to share", [](Context &C) {
    const bool library = op_arg(C, "library") != "0";
    const std::string group = op_arg(C, "group"), path = op_arg(C, "filepath");
    if (path.empty()) {
      if (C.wm->background) {
        report(ReportType::Error, "brush.export needs a filepath without a window");
        return OpStatus::Cancelled;
      }
      brush_export_window_open(C, library, group, op_arg(C, "preset"));
      return OpStatus::Cancelled;
    }
    const std::vector<BrushPreset> presets = presets_to_export(C, library, group);
    if (presets.empty()) {
      report(ReportType::Error, "No brushes to export");
      return OpStatus::Cancelled;
    }
    std::string name = op_arg(C, "name");
    if (name.empty()) {
      name = presets.size() == 1 || group.empty() ? presets[0].name : group;
    }
    const BrushPack pack =
        brush_pack_make(presets, name, op_has_arg(C, "author") ? op_arg(C, "author") : preferences().brush_author,
                        op_has_arg(C, "licence") ? op_arg(C, "licence") : preferences().brush_licence);
    std::string error;
    if (!brush_pack_write(pack, path, &error)) {
      report(ReportType::Error, error);
      return OpStatus::Cancelled;
    }
    for (const std::string &note : pack.notes) {
      report(ReportType::Warning, note);
    }
    report(ReportType::Info, "Exported " +
                                 (presets.size() == 1 ? presets[0].name : std::to_string(presets.size()) + " brushes") +
                                 " to " + path.substr(path.find_last_of("/\\") == std::string::npos
                                                          ? 0
                                                          : path.find_last_of("/\\") + 1));
    return OpStatus::Finished;
  });

  operator_add("brush.import_open", "Import Brushes...", "Choose brushes from a file to add to the library",
               [](Context &C) {
                 const std::string path = op_arg(C, "filepath"), group = op_arg(C, "group");
                 if (C.wm->background) {
                   report(ReportType::Error, "brush.import_open needs a window: use brush.import_file");
                   return OpStatus::Cancelled;
                 }
                 if (path.empty()) {
                   Context *ctx = &C;
                   file_dialog_open("Brushes", brush_file_pattern().c_str(), [ctx, group](const std::string &chosen) {
                     operator_call(*ctx, "brush.import_open", {{"filepath", chosen}, {"group", group}});
                   });
                   return OpStatus::Cancelled;
                 }
                 return brush_files_take(C, {path}, group) ? OpStatus::Finished : OpStatus::Cancelled;
               });

  operator_add("brush.import_undo", "Undo Brush Import", "Take the last imported brushes out of the library again",
               [](Context &C) {
                 if (g_last_import.files.empty()) {
                   report(ReportType::Warning, "No brush import to undo");
                   return OpStatus::Cancelled;
                 }
                 const BrushImportDone done = std::move(g_last_import);
                 g_last_import = {};
                 /* What's being drawn with keeps its tip. */
                 std::vector<BrushSettings> in_use = C.wm->tool_settings.brush_recent;
                 in_use.push_back(C.wm->tool_settings.style.brush);
                 in_use.push_back(C.wm->tool_settings.fill_brush);
                 brush_pack_import_undo(done, *C.document, in_use);
                 brush_panel_groups_changed("");
                 report(ReportType::Info, "Took " +
                                              (done.names.size() == 1 ? done.names[0]
                                                                      : std::to_string(done.names.size()) + " brushes") +
                                              " back out of the library");
                 return OpStatus::Finished;
               });
}

}  // namespace oanim
