#include "editors/brush_pack_window.hh"

#include <algorithm>
#include <cmath>
#include <functional>
#include <set>

#include <SDL3/SDL.h>

#define IMGUI_DEFINE_MATH_OPERATORS
#include "imgui.h"

#include <nlohmann/json.hpp>

#include "assets/asset_library.hh"
#include "assets/brush_pack.hh"
#include "assets/brush_presets.hh"
#include "core/log.hh"
#include "data/document.hh"
#include "editors/brush_editor.hh"
#include "editors/ui.hh"
#include "ops/brush_pack_ops.hh"
#include "ops/operator.hh"
#include "ui/theme.hh"
#include "wm/context.hh"
#include "wm/file_dialog.hh"
#include "wm/file_drop.hh"

namespace oanim {

namespace {

enum class Clash { KeepBoth, Replace, Skip };

struct ImportRow {
  bool on = true;
  PackMatch match = PackMatch::New;
  /* The library's one: its name when it's the same, its group when only the name is used. */
  std::string there;
  Clash clash = Clash::KeepBoth;
};

struct ExportWindow {
  bool open = false, raise = false;
  bool library = true;
  std::string group;
  std::string name;
  std::set<std::string> on;
};

struct ImportWindow {
  bool open = false, raise = false;
  BrushPack pack;
  std::vector<ImportRow> rows;
  /* "": each brush where the pack says. */
  std::string group;
};

struct ProjectWindow {
  bool open = false, raise = false;
  std::string path;
  int brushes = 0;
};

struct GroupPlace {
  std::string group;
  ImVec2 a, b;
};

struct State {
  ExportWindow ex;
  ImportWindow im;
  ProjectWindow project;
  /* Dropped since the last frame, and where. */
  std::vector<std::string> dropped;
  ImVec2 dropped_at;
  std::vector<GroupPlace> places;
  /* What's being dragged, read once as it comes in. */
  std::vector<std::string> drag_files;
  BrushPack drag_pack;
  bool drag_project = false;
  std::string drag_text;
};

State g;

std::string file_name(const std::string &path)
{
  const size_t slash = path.find_last_of("/\\");
  return slash == std::string::npos ? path : path.substr(slash + 1);
}

std::string count_text(int n)
{
  return std::to_string(n) + (n == 1 ? " brush" : " brushes");
}

bool is_project(const std::string &path)
{
  return path.size() > 6 && SDL_strcasecmp(path.c_str() + path.size() - 6, ".oanim") == 0;
}

/* Every brush of some files as one pack. What can't be read is reported; false when that's all of them. */
bool files_read(const std::vector<std::string> &paths, BrushPack &r_pack, bool tell)
{
  int read = 0;
  for (const std::string &path : paths) {
    BrushPack pack;
    std::string error;
    if (!brush_pack_read(path, pack, &error)) {
      if (tell) {
        report(ReportType::Error, error);
      }
      continue;
    }
    if (pack.brushes.empty()) {
      continue;
    }
    if (read++ == 0) {
      r_pack = std::move(pack);
    }
    else {
      brush_pack_merge(r_pack, std::move(pack));
    }
  }
  if (read > 1) {
    r_pack.name = std::to_string(read) + " files";
  }
  return read > 0;
}

void text_wrapped(const std::string &text, ImU32 color)
{
  ImGui::PushStyleColor(ImGuiCol_Text, color);
  ImGui::PushTextWrapPos(0.0f);
  ImGui::TextUnformatted(text.c_str());
  ImGui::PopTextWrapPos();
  ImGui::PopStyleColor();
}

float label_width()
{
  return ImGui::GetFrameHeight() * 3.9f;
}

/* A label in the window's label column, and the field after it the width left. */
void label(const char *text)
{
  ImGui::AlignTextToFramePadding();
  ImGui::SetCursorPosX(ImGui::GetCursorPosX() + std::max(0.0f, label_width() - ImGui::CalcTextSize(text).x));
  ImGui::TextUnformatted(text);
  ImGui::SameLine();
  ImGui::SetNextItemWidth(-1.0f);
}

/* `text` with All and None at the row's right: 1 and -1 when pressed. */
int all_none_row(const std::string &text)
{
  ImGui::AlignTextToFramePadding();
  ImGui::TextUnformatted(text.c_str());
  const float pad = ImGui::GetStyle().FramePadding.x * 2.0f, join = ui_space(UI_JOIN_GAP);
  const float all_w = ImGui::CalcTextSize("All").x + pad, none_w = ImGui::CalcTextSize("None").x + pad;
  ImGui::SameLine(0.0f, 0.0f);
  ImGui::SetCursorPosX(ImGui::GetCursorPosX() +
                       std::max(0.0f, ImGui::GetContentRegionAvail().x - all_w - none_w - join));
  ui_join_in_row(0, 2);
  const bool all = ui_button("All", all_w);
  ImGui::SameLine(0.0f, join);
  ui_join_in_row(1, 2);
  const bool none = ui_button("None", none_w);
  return all ? 1 : none ? -1 : 0;
}

/* One brush of a list: its box, a stroke of it, its name over a small note; `right`, if any, is drawn at the row's
 * right, `right_w` wide. */
void brush_list_row(const std::string &key, const BrushSettings &settings, const std::string &name,
                    const std::string &note, bool warn, bool &on, float right_w = 0.0f,
                    const std::function<void()> &right = nullptr)
{
  const float h = ImGui::GetFrameHeight(), gap = ui_space(8.0f);
  const ImVec2 a = ImGui::GetCursorScreenPos();
  const ImVec2 size(ImGui::GetContentRegionAvail().x, std::floor(h * 1.75f));
  ImGui::SetNextItemAllowOverlap();
  if (ImGui::InvisibleButton("##row", size)) {
    on = !on;
  }
  const ImU32 under = ImGui::IsItemHovered() ? ui_col(UiColor::CardHover) : ui_col(UiColor::Card);
  const ImVec2 after = ImGui::GetCursorScreenPos();
  ImDrawList *dl = ImGui::GetWindowDrawList();
  dl->AddRectFilled(a, a + size, under, 3.0f);
  ImGui::SetCursorScreenPos(a + ImVec2(gap, std::floor((size.y - h) * 0.5f)));
  ui_checkbox("##on", &on);
  const float alpha = on ? 1.0f : 0.45f;
  const ImVec2 pa = a + ImVec2(gap + h, 3.0f), pb = pa + ImVec2(std::floor(h * 5.0f), size.y - 6.0f);
  if (ImGui::IsRectVisible(pa, pb)) {
    brush_sample_draw(dl, key, settings, pa, pb, under, alpha);
  }
  const float line = ImGui::GetTextLineHeight();
  const float text_h = note.empty() ? line : line * 2.0f + 2.0f;
  const ImVec2 at(pb.x + gap, std::round(a.y + (size.y - text_h) * 0.5f));
  dl->PushClipRect(at, ImVec2(a.x + size.x - right_w - gap, a.y + size.y), true);
  dl->AddText(at, ui_col(UiColor::BrushSettingsCardText, int(255.0f * alpha)), name.c_str());
  if (!note.empty()) {
    dl->AddText(at + ImVec2(0.0f, line + 2.0f), warn ? ui_col(UiColor::TextNotice) : ui_col(UiColor::TextMissing),
                note.c_str());
  }
  dl->PopClipRect();
  if (right) {
    ImGui::SetCursorScreenPos(ImVec2(a.x + size.x - right_w - ui_space(6.0f), a.y + std::floor((size.y - h) * 0.5f)));
    ImGui::SetNextItemWidth(right_w);
    right();
  }
  /* The row itself last, so the list is as tall as its rows. */
  ImGui::SetCursorScreenPos(after);
  ImGui::Dummy(ImVec2(0.0f, 0.0f));
  ImGui::SetCursorScreenPos(after);
}

/* The list's box: as tall as its rows, up to six of them. */
bool list_begin(size_t rows)
{
  const float row = std::floor(ImGui::GetFrameHeight() * 1.75f) + 2.0f;
  ImGui::PushStyleColor(ImGuiCol_ChildBg, ui_col(UiColor::BrushSettingsGroupsBack));
  ImGui::PushStyleVar(ImGuiStyleVar_WindowPadding, ImVec2(3.0f, 3.0f));
  ImGui::PushStyleVar(ImGuiStyleVar_ItemSpacing, ImVec2(ImGui::GetStyle().ItemSpacing.x, 2.0f));
  return ImGui::BeginChild("##list", ImVec2(0.0f, row * float(std::clamp<size_t>(rows, 1, 6)) + 6.0f),
                           ImGuiChildFlags_AlwaysUseWindowPadding);
}

void list_end()
{
  ImGui::EndChild();
  ImGui::PopStyleVar(2);
  ImGui::PopStyleColor();
}

void group_gap()
{
  ImGui::Dummy(ImVec2(0.0f, std::max(0.0f, ui_space(UI_GROUP_GAP) - ImGui::GetStyle().ItemSpacing.y)));
}

/* A floating window in the middle, as wide as the mockup's. */
bool window_begin(const char *title, bool *open, bool &raise)
{
  const ImGuiViewport *vp = ImGui::GetMainViewport();
  ImGui::SetNextWindowSize(ImVec2(ImGui::GetFrameHeight() * 20.5f, 0.0f), ImGuiCond_Always);
  ImGui::SetNextWindowPos(ImVec2(vp->WorkPos.x + vp->WorkSize.x * 0.5f, vp->WorkPos.y + vp->WorkSize.y * 0.4f),
                          ImGuiCond_Appearing, ImVec2(0.5f, 0.5f));
  if (raise) {
    ImGui::SetNextWindowFocus();
    raise = false;
  }
  return ImGui::Begin(title, open,
                      ImGuiWindowFlags_NoCollapse | ImGuiWindowFlags_NoDocking | ImGuiWindowFlags_NoSavedSettings);
}

/* Moves the cursor so buttons with these names end at the window's right edge. */
void buttons_right(const char *first, const char *second)
{
  const ImGuiStyle &st = ImGui::GetStyle();
  const float w = ImGui::CalcTextSize(first).x + ImGui::CalcTextSize(second).x + st.FramePadding.x * 4.0f + st.ItemSpacing.x;
  ImGui::SetCursorPosX(ImGui::GetCursorPosX() + std::max(0.0f, ImGui::GetContentRegionAvail().x - w));
}

/* ------------------------------------------------------------------------------------------------
 * Export. */

bool held_back(const BrushPreset &p)
{
  return brush_licence_of(p) == BRUSH_LICENCE_OWN;
}

std::vector<const BrushPreset *> export_rows(const Context &C)
{
  std::vector<const BrushPreset *> rows;
  for (const BrushPreset &p : g.ex.library ? library_brush_presets() : C.document->brush_presets) {
    const std::string group = p.group.empty() && !g.ex.library ? std::string(BRUSH_PROJECT_GROUP_DEFAULT) : p.group;
    if (!p.builtin && group == g.ex.group) {
      rows.push_back(&p);
    }
  }
  return rows;
}

void export_draw(Context &C)
{
  ExportWindow &w = g.ex;
  if (!w.open) {
    return;
  }
  bool open = true;
  if (!window_begin("Export Brushes", &open, w.raise)) {
    ImGui::End();
    w.open = open;
    return;
  }
  Preferences &prefs = preferences();
  label("Pack Name");
  ui_input_text("##pack_name", &w.name);
  label("Made By");
  ui_input_text_hint("##made_by", "Your name (optional)", &prefs.brush_author);
  if (ImGui::IsItemDeactivatedAfterEdit()) {
    prefs.brush_author = brush_name_clean(prefs.brush_author, "");
    preferences_save();
  }
  label("Licence");
  if (brush_licence_combo("##licence", &prefs.brush_licence)) {
    preferences_save();
  }
  ImGui::SetCursorPosX(ImGui::GetCursorPosX() + label_width() + ImGui::GetStyle().ItemSpacing.x);
  ImGui::TextDisabled("%s", brush_licence_meaning(prefs.brush_licence).c_str());
  group_gap();

  const std::vector<const BrushPreset *> rows = export_rows(C);
  if (const int set = all_none_row(
          std::to_string(std::count_if(rows.begin(), rows.end(), [&](const auto *p) { return w.on.contains(p->name); })) +
          " of " + count_text(int(rows.size()))))
  {
    w.on.clear();
    for (const BrushPreset *p : rows) {
      if (set > 0) {
        w.on.insert(p->name);
      }
    }
  }
  if (list_begin(rows.size())) {
    for (size_t i = 0; i < rows.size(); i++) {
      const BrushPreset &p = *rows[i];
      const bool held = held_back(p);
      const bool theirs = brush_is_theirs(p.author, brush_licence_of(p)) && !p.author.empty();
      bool on = w.on.contains(p.name);
      ImGui::PushID(int(i));
      brush_list_row("export:" + p.name, p.settings, p.name,
                     held ? "Personal use only" : theirs ? "By " + p.author + ", kept as theirs" : "", held, on);
      ImGui::PopID();
      if (on) {
        w.on.insert(p.name);
      }
      else {
        w.on.erase(p.name);
      }
    }
  }
  list_end();

  int ticked = 0;
  const BrushPreset *held = nullptr;
  for (const BrushPreset *p : rows) {
    if (w.on.contains(p->name)) {
      ticked++;
      held = held || !held_back(*p) ? held : p;
    }
  }
  if (held) {
    const float button_w = ImGui::CalcTextSize("Leave It Out").x + ImGui::GetStyle().FramePadding.x * 2.0f;
    const ImVec2 at = ImGui::GetCursorPos();
    const float right = at.x + ImGui::GetContentRegionAvail().x;
    ImGui::PushStyleColor(ImGuiCol_Text, ui_col(UiColor::TextNotice));
    ImGui::PushTextWrapPos(right - button_w - ui_space(8.0f));
    ImGui::TextUnformatted((held->name + (held->author.empty() ? " came from another app's file."
                                                               : " is " + held->author + "'s, for personal use.") +
                            " Check you may share it.")
                               .c_str());
    ImGui::PopTextWrapPos();
    ImGui::PopStyleColor();
    const float bottom = ImGui::GetCursorPosY();
    ImGui::SetCursorPos(ImVec2(right - button_w, at.y));
    if (ui_button("Leave It Out")) {
      for (const BrushPreset *p : rows) {
        if (held_back(*p)) {
          w.on.erase(p->name);
        }
      }
    }
    ImGui::SetCursorPosY(std::max(bottom, ImGui::GetCursorPosY()));
    ImGui::Dummy(ImVec2(0.0f, 0.0f));
  }
  group_gap();
  ImGui::AlignTextToFramePadding();
  ImGui::TextDisabled("Tips and papers included");
  ImGui::SameLine();
  const std::string go = "Export " + count_text(ticked) + "...";
  buttons_right(go.c_str(), "Cancel");
  ImGui::BeginDisabled(ticked == 0);
  if (ui_button((go + "###go").c_str())) {
    nlohmann::json names = nlohmann::json::array();
    for (const BrushPreset *p : rows) {
      if (w.on.contains(p->name)) {
        names.push_back(p->name);
      }
    }
    const std::string name = brush_name_clean(w.name, "Brushes");
    const OpArgs args = {{"library", w.library ? "1" : "0"},
                         {"presets", names.dump(-1, ' ', false, nlohmann::json::error_handler_t::replace)},
                         {"name", name},
                         {"author", prefs.brush_author},
                         {"licence", prefs.brush_licence}};
    Context *ctx = &C;
    file_dialog_save("Open Animate brushes", BRUSH_PACK_EXT,
                     brush_name_for_file(name, "Brushes") + "." + BRUSH_PACK_EXT,
                     [ctx, args](const std::string &path) {
                       OpArgs with = args;
                       with["filepath"] = path;
                       if (operator_call(*ctx, "brush.export", with) == OpStatus::Finished) {
                         g.ex.open = false;
                       }
                     });
  }
  ImGui::EndDisabled();
  ImGui::SameLine();
  if (ui_button("Cancel")) {
    open = false;
  }
  ImGui::End();
  w.open = open;
}

/* ------------------------------------------------------------------------------------------------
 * Import. */

/* Where the brushes go with no group picked, in words. */
std::string import_own_group(const BrushPack &pack)
{
  std::set<std::string> groups;
  for (const PackBrush &b : pack.brushes) {
    groups.insert(brush_pack_group(pack, b));
  }
  if (groups.size() != 1) {
    return "Each in its own group";
  }
  const std::vector<std::string> there = library_brush_categories();
  return (std::find(there.begin(), there.end(), *groups.begin()) != there.end() ? "" : "New group: ") + *groups.begin();
}

void import_open(BrushPack pack, const std::string &group)
{
  ImportWindow &w = g.im;
  w = {};
  w.open = w.raise = true;
  w.group = group;
  for (const PackBrush &b : pack.brushes) {
    ImportRow row;
    row.match = brush_pack_match(pack, b, &row.there);
    row.on = row.match != PackMatch::Same;
    w.rows.push_back(row);
  }
  w.pack = std::move(pack);
  brush_pack_guests_set(w.pack);
}

void import_close()
{
  g.im = {};
  brush_pack_guests_set({});
}

void import_draw(Context &C)
{
  ImportWindow &w = g.im;
  if (!w.open) {
    return;
  }
  bool open = true;
  if (!window_begin("Import Brushes", &open, w.raise)) {
    ImGui::End();
    if (!open) {
      import_close();
    }
    return;
  }
  ImGui::PushFont(theme_font_bold());
  ImGui::TextUnformatted(w.pack.name.c_str());
  ImGui::PopFont();
  std::string about = w.pack.author.empty() ? "" : "By " + w.pack.author + ", ";
  if (const std::string licence = brush_licence_name(w.pack.licence); !licence.empty()) {
    about += licence + ", ";
  }
  ImGui::TextDisabled("%s%s", about.c_str(), count_text(int(w.rows.size())).c_str());
  group_gap();

  label("Import To");
  const std::string own_group = import_own_group(w.pack);
  if (ImGui::BeginCombo("##into", w.group.empty() ? own_group.c_str() : w.group.c_str(), ImGuiComboFlags_HeightLarge)) {
    if (ImGui::Selectable((own_group + "##own").c_str(), w.group.empty())) {
      w.group.clear();
    }
    ImGui::Separator();
    for (const std::string &name : library_brush_categories()) {
      if (ImGui::Selectable(name.c_str(), w.group == name)) {
        w.group = name;
      }
    }
    ImGui::EndCombo();
  }
  group_gap();

  if (const int set = all_none_row("Brushes")) {
    for (ImportRow &r : w.rows) {
      r.on = set > 0;
    }
  }
  /* The library's brushes that are written over: one the same as such a brush is gone unless it comes in too. */
  std::set<std::string> over;
  for (size_t i = 0; i < w.rows.size(); i++) {
    if (w.rows[i].on && w.rows[i].match == PackMatch::NameUsed && w.rows[i].clash == Clash::Replace) {
      over.insert(w.pack.brushes[i].name);
    }
  }
  if (list_begin(w.rows.size())) {
    for (size_t i = 0; i < w.rows.size(); i++) {
      ImportRow &r = w.rows[i];
      const PackBrush &b = w.pack.brushes[i];
      const bool clash = r.match == PackMatch::NameUsed, pick = clash && r.on;
      /* A maker who isn't the pack's is named here, or their credit would come in unseen. */
      const std::string note = r.match == PackMatch::Same && over.contains(r.there) ? "The same as " + r.there + ", which is replaced"
                               : r.match == PackMatch::Same ? r.there == b.name ? "You have this one"
                                                                                : "You have this one as " + r.there
                               : clash                                          ? "Name used in " + r.there
                               : !b.author.empty() && b.author != w.pack.author ? "By " + b.author
                                                                                : "";
      const auto pick_draw = [&] {
        static const char *const names[] = {"Keep Both", "Replace", "Skip"};
        int how = int(r.clash);
        if (ImGui::Combo("##clash", &how, names, 3)) {
          r.clash = Clash(how);
        }
      };
      ImGui::PushID(int(i));
      const BrushSettings shown = brush_pack_guest_settings(w.pack, b.settings);
      if (pick) {
        brush_list_row("import:" + std::to_string(i), shown, b.name, note, clash, r.on, ImGui::GetFrameHeight() * 4.6f,
                       pick_draw);
      }
      else {
        brush_list_row("import:" + std::to_string(i), shown, b.name, note, clash, r.on);
      }
      ImGui::PopID();
    }
  }
  list_end();
  for (size_t i = 0; i < w.pack.notes.size() && i < 3; i++) {
    text_wrapped(w.pack.notes[i], ui_col(UiColor::TextNotice));
  }
  group_gap();
  std::vector<BrushImportItem> items;
  for (size_t i = 0; i < w.rows.size(); i++) {
    const ImportRow &r = w.rows[i];
    const bool clash = r.match == PackMatch::NameUsed;
    if (r.on && !(clash && r.clash == Clash::Skip)) {
      items.push_back({i, clash && r.clash == Clash::Replace});
    }
  }
  const std::string go = "Import " + count_text(int(items.size()));
  buttons_right(go.c_str(), "Cancel");
  ImGui::BeginDisabled(items.empty());
  if (ui_button((go + "###go").c_str())) {
    open = !brushes_import(C, w.pack, items, w.group);
  }
  ImGui::EndDisabled();
  ImGui::SameLine();
  if (ui_button("Cancel")) {
    open = false;
  }
  ImGui::End();
  if (!open) {
    import_close();
  }
}

/* ------------------------------------------------------------------------------------------------
 * A project dropped: opened, or only its brushes taken. */

void project_draw(Context &C)
{
  ProjectWindow &w = g.project;
  if (!w.open) {
    return;
  }
  bool open = true;
  const std::string path = w.path;
  if (window_begin((file_name(path) + "###project_dropped").c_str(), &open, w.raise)) {
    text_wrapped("Open this project, or only take its " + count_text(w.brushes) + "?", ui_col(UiColor::Text));
    group_gap();
    if (ui_button("Open Project")) {
      open = false;
      operator_call(C, "wm.open_mainfile", {{"filepath", path}});
    }
    ImGui::SameLine();
    if (ui_button("Import Its Brushes...")) {
      open = false;
      if (BrushPack pack; files_read({path}, pack, true)) {
        import_open(std::move(pack), "");
      }
    }
    ImGui::SameLine();
    if (ui_button("Cancel")) {
      open = false;
    }
  }
  ImGui::End();
  w.open = open;
}

/* ------------------------------------------------------------------------------------------------
 * Files dragged in. */

const GroupPlace *place_at(ImVec2 at)
{
  for (const GroupPlace &p : g.places) {
    if (at.x >= p.a.x && at.x < p.b.x && at.y >= p.a.y && at.y < p.b.y) {
      return &p;
    }
  }
  return nullptr;
}

void drag_draw()
{
  const FileDrag &drag = file_drag();
  g.drag_text.clear();
  if (!drag.active) {
    g.drag_files.clear();
    g.drag_pack = {};
    return;
  }
  if (g.drag_files != drag.files) {
    g.drag_files = drag.files;
    g.drag_pack = {};
    std::vector<std::string> ours;
    std::copy_if(drag.files.begin(), drag.files.end(), std::back_inserter(ours), brush_file_is);
    g.drag_project = ours.size() == 1 && is_project(ours[0]);
    files_read(ours, g.drag_pack, false);
  }
  const int n = int(g.drag_pack.brushes.size());
  if (n == 0) {
    return;
  }
  const ImVec2 at(drag.x, drag.y);
  const GroupPlace *into = place_at(at);
  if (g.drag_project) {
    g.drag_text = into ? "Import its brushes into " + into->group
                       : "Open " + g.drag_pack.name + ", or import its brushes";
  }
  else {
    g.drag_text = "Import " + (n == 1 ? g.drag_pack.brushes[0].name : count_text(n)) +
                  (into ? " into " + into->group : n == 1 ? "" : " from " + g.drag_pack.name);
  }
  ImDrawList *dl = ImGui::GetForegroundDrawList();
  const ImU32 line = ui_col(UiColor::AccentFill);
  const ImGuiViewport *vp = ImGui::GetMainViewport();
  if (into) {
    dl->AddRect(into->a, into->b, line, 3.0f, 0, 2.0f);
  }
  else {
    dl->AddRect(vp->Pos + ImVec2(1.0f, 1.0f), vp->Pos + vp->Size - ImVec2(1.0f, 1.0f), line, 0.0f, 0, 2.0f);
  }
  const ImVec2 pad(9.0f, 5.0f), size = ImGui::CalcTextSize(g.drag_text.c_str()) + pad * 2.0f;
  const ImVec2 a(std::min(at.x + 14.0f, vp->Pos.x + vp->Size.x - size.x - 4.0f),
                 std::min(at.y + 18.0f, vp->Pos.y + vp->Size.y - size.y - 4.0f));
  dl->AddRectFilled(a, a + size, ImGui::GetColorU32(ImGuiCol_PopupBg), 4.0f);
  dl->AddRect(a, a + size, line, 4.0f);
  dl->AddText(a + pad, ImGui::GetColorU32(ImGuiCol_Text), g.drag_text.c_str());
}

void dropped_take(Context &C)
{
  if (g.dropped.empty()) {
    return;
  }
  const std::vector<std::string> files = std::move(g.dropped);
  g.dropped.clear();
  const GroupPlace *into = place_at(g.dropped_at);
  if (files.size() == 1 && is_project(files[0]) && !into) {
    BrushPack pack;
    if (files_read(files, pack, true)) {
      g.project = {true, true, files[0], int(pack.brushes.size())};
    }
    return;
  }
  brush_files_take(C, files, into ? into->group : "");
}

}  // namespace

void brush_export_window_open(Context &C, bool library, const std::string &group, const std::string &preset)
{
  ExportWindow &w = g.ex;
  w = {};
  w.library = library;
  w.group = group;
  w.name = preset.empty() ? group : preset;
  const std::vector<const BrushPreset *> rows = export_rows(C);
  if (rows.empty()) {
    report(ReportType::Info, "No brushes to export in " + group);
    return;
  }
  for (const BrushPreset *p : rows) {
    if (preset.empty() ? !held_back(*p) : p->name == preset) {
      w.on.insert(p->name);
    }
  }
  w.open = w.raise = true;
}

bool brush_files_take(Context &C, const std::vector<std::string> &paths, const std::string &group)
{
  if (!asset_library_ready()) {
    report(ReportType::Error, "Set up an asset library first (Edit > Preferences)");
    return false;
  }
  BrushPack pack;
  if (!files_read(paths, pack, true)) {
    if (paths.size() == 1 && is_project(paths[0])) {
      report(ReportType::Info, file_name(paths[0]) + " has no brushes of its own");
    }
    return false;
  }
  if (pack.brushes.size() == 1 && pack.notes.empty() && pack.brushes[0].licence != BRUSH_LICENCE_OWN) {
    std::string there;
    if (brush_pack_match(pack, pack.brushes[0], &there) == PackMatch::New) {
      return brushes_import(C, pack, {{0, false}}, group);
    }
  }
  import_open(std::move(pack), group);
  return false;
}

bool brush_file_dropped(const std::string &path, float x, float y)
{
  if (!brush_file_is(path)) {
    return false;
  }
  if (is_project(path)) {
    /* One without brushes, or that can't be read, opens as any project does. */
    BrushPack pack;
    if (!files_read({path}, pack, false)) {
      return false;
    }
  }
  g.dropped.push_back(path);
  g.dropped_at = ImVec2(x, y);
  return true;
}

void brush_group_place(const std::string &group, ImVec2 a, ImVec2 b)
{
  g.places.push_back({group, a, b});
}

void brush_pack_windows_draw(Context &C)
{
  dropped_take(C);
  export_draw(C);
  import_draw(C);
  project_draw(C);
  drag_draw();
  g.places.clear();
}

std::string brush_pack_window_shown()
{
  return g.ex.open ? "export" : g.im.open ? "import" : g.project.open ? "project" : "";
}

std::string brush_drag_text()
{
  return g.drag_text;
}

void brush_pack_windows_close()
{
  g.ex = {};
  g.project = {};
  import_close();
}

}  // namespace oanim
