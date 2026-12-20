/* The Asset Shelf: a view of its own (as Properties or the Timeline) showing what fits what you are
 * working on: for a layer in a switch, that switch's children as thumbnails,
 * the switches it sits in as rows above; for a bone, the switches its counterparts are in and those it
 * drives through action bone actions. A click picks and keys (Alt: the whole hold); hovering previews in the
 * viewport, nothing keyed; dragging across the tiles scrubs and picks where it lets go (Esc cancels);
 * arrows preview, Enter picks, Ctrl F searches, F2 renames. Pin keeps the rows; All Switches lists every
 * switch. A tile's right-click menu has Duplicate, Duplicate with Keys, Rename, Set as Default, Replace
 * Keys With, Delete, Show in Layers Editor and Pin. A card's header has + (an empty layer of the kind most of its
 * layers are) and Duplicate (of the one shown), each showing and selecting what it made. */

#define IMGUI_DEFINE_MATH_OPERATORS
#include <algorithm>
#include <cctype>
#include <cmath>
#include <string>
#include <vector>

#include "imgui.h"
#include "imgui_internal.h"
#include "imgui_stdlib.h"

#include "anim/bone_family.hh"
#include "anim/draw_order.hh"
#include "anim/switch.hh"
#include "data/bones.hh"
#include "data/document.hh"
#include "editors/editors.hh"
#include "editors/pose_thumbnails.hh"
#include "editors/switch_thumbnails.hh"
#include "editors/ui.hh"
#include "ops/operator.hh"
#include "ops/pose_apply.hh"
#include "ops/pose_library.hh"
#include "ops/undo.hh"
#include "wm/context.hh"
#include "core/profile.hh"
#include "ui/icons.hh"
#include "ui/theme.hh"
#include "ui/ui_colors.hh"

namespace oanim {

namespace {

/* The rows run on to the shelf's right edge, over its padding, and keep a strip there (the padding and as much again)
 * for the scroll bar, drawn in the strip's middle: it never lies on a card, and the cards are one width whether it
 * shows or not. rows_end() after. */
void rows_begin(const char *id)
{
  const ImVec2 at = ImGui::GetCursorScreenPos();
  const ImVec2 wpos = ImGui::GetWindowPos(), wsize = ImGui::GetWindowSize();
  const float right = wpos.x + wsize.x;
  const float pad = std::max(0.0f, right - (at.x + ImGui::GetContentRegionAvail().x));
  const float strip = pad + std::round(ImGui::GetStyle().WindowPadding.x);
  ImGui::PushClipRect(wpos, wpos + wsize, false);
  ImGui::BeginChild(id, ImVec2(right - at.x, 0), ImGuiChildFlags_None, ImGuiWindowFlags_NoScrollbar);
  ui_overlay_scrollbar_y(strip);
  ImGuiWindow *w = ImGui::GetCurrentWindow();
  w->ContentRegionRect.Max.x -= strip;
  w->WorkRect.Max.x -= strip;
}

void rows_end()
{
  ui_overlay_scrollbar_y_draw();
  ImGui::EndChild();
  ImGui::PopClipRect();
}

/* The tile whose preview the shelf set (so it can end it), the tile a drag started on, and the tile the
 * keys move through. */
struct ShelfState {
  bool previewing = false;
  bool dragging = false;
  uint64_t drag_switch = 0;
  uint64_t focus_switch = 0, focus_child = 0;
  /* The tile the right-click menu is for. */
  uint64_t menu_switch = 0, menu_child = 0;
  uint64_t renaming = 0;
  bool focus_rename = false;
  bool rename_here = false;
  std::string rename_text;
};
ShelfState g_shelf;

bool matches(const std::string &name, const std::string &search)
{
  if (search.empty()) {
    return true;
  }
  const auto lower = [](std::string s) {
    std::transform(s.begin(), s.end(), s.begin(), [](unsigned char c) { return char(std::tolower(c)); });
    return s;
  };
  return lower(name).find(lower(search)) != std::string::npos;
}

void all_switches(std::vector<Layer> &layers, std::vector<uint64_t> &r_ids)
{
  for (Layer &l : layers) {
    if (l.is_switch()) {
      r_ids.push_back(l.id);
    }
    all_switches(l.children, r_ids);
  }
}

static void pin_toggle(std::vector<uint64_t> &pins, uint64_t id);
static bool pinned_in(const std::vector<uint64_t> &pins, uint64_t id);

void add_once(std::vector<uint64_t> &ids, uint64_t id)
{
  if (std::find(ids.begin(), ids.end(), id) == ids.end()) {
    ids.push_back(id);
  }
}

/* The switches that fit what is being worked on, outermost first. */
std::vector<uint64_t> context_switches(Document &doc)
{
  std::vector<uint64_t> rows;
  Layer *active = document_active_layer(doc);
  if (!active) {
    return rows;
  }
  for (const Layer *l = active; l; l = layer_parent(doc, l->id)) {
    if (l->is_switch()) {
      rows.insert(rows.begin(), l->id);
    }
  }
  const Bone *bone = active->is_bone_layer() ? bone_find(*active, active->active_bone) : nullptr;
  if (bone && bone->selected) {
    std::vector<uint64_t> all;
    all_switches(doc.layers, all);
    for (const uint64_t id : all) {
      Layer &sw = *layer_find(doc, id);
      for (Layer &child : sw.children) {
        Layer *armature = switch_child_armature(child);
        if (armature && armature->id != active->id && bone_counterpart(doc, active->id, bone->id, *armature)) {
          add_once(rows, id);
        }
      }
      /* Driven by its action bone action: the switch keyed in the action named after the bone. */
      const auto it = sw.switch_keys.actions.find(bone->name);
      if (it != sw.switch_keys.actions.end() && !it->second.empty() && layer_inside(doc, id, active->id)) {
        add_once(rows, id);
      }
    }
  }
  return rows;
}

void pick(Context &C, const Layer &sw, const std::string &child, bool hold)
{
  operator_call(C, "layer.switch_set", {{"layer", std::to_string(sw.id)}, {"child", child}, {"hold", hold ? "1" : "0"}});
}

void tile_menu(Context &C, Area &area, uint64_t sw_id, uint64_t child_id)
{
  Document &doc = *C.document;
  const Layer *sw = layer_find(doc, sw_id);
  const Layer *child = layer_find(doc, child_id);
  if (!sw || !child) {
    return;
  }
  const std::string name = child->name;
  const bool is_default = switch_default_child(doc, *sw) == child_id;
  const int used = switch_keys_showing(doc, *sw, child_id);
  const bool linked = switch_link_of(doc, *sw) != nullptr;

  /* The title: its name (Default tagged), then the switch it is in and how many keys show it. */
  ImGui::TextUnformatted(name.c_str());
  if (is_default) {
    ImGui::SameLine(0.0f, ImGui::GetFontSize() * 0.4f);
    const ImVec2 at = ImGui::GetCursorScreenPos();
    const char *tag = "Default";
    const float pad = ImGui::GetFontSize() * 0.35f, size = ImGui::GetFontSize() * 0.85f;
    const ImVec2 text = ImGui::GetFont()->CalcTextSizeA(size, FLT_MAX, 0.0f, tag);
    const float h = ImGui::GetTextLineHeight();
    const ImVec2 lo(at.x, at.y + (h - text.y) * 0.5f - 1.0f), hi(at.x + text.x + pad * 2.0f, lo.y + text.y + 2.0f);
    ImDrawList *dl = ImGui::GetWindowDrawList();
    dl->AddRectFilled(lo, hi, ui_col(UiColor::AccentFill), 3.0f);
    dl->AddText(ImGui::GetFont(), size, ImVec2(lo.x + pad, lo.y + 1.0f), ui_col(UiColor::AssetShelfTagText), tag);
    ImGui::Dummy(ImVec2(hi.x - lo.x, h));
  }
  const std::string where = "in " + sw->name + " \xC2\xB7 " +
                            (used == 0 ? std::string("shown by no keys")
                                       : "shown by " + std::to_string(used) + (used == 1 ? " key" : " keys"));
  ImGui::TextDisabled("%s", where.c_str());
  ImGui::Separator();

  /* Showing it. */
  if (ui_menu_item("Show for the Whole Hold", "Alt Click")) {
    pick(C, *sw, name, true);
  }
  if (ImGui::IsItemHovered(ImGuiHoveredFlags_DelayNormal)) {
    ImGui::SetTooltip("Show it from this hold's key to the next key");
  }
  if (ui_menu_item("Default (Frame 0)", nullptr, is_default, !is_default)) {
    operator_call(C, "layer.switch_set", {{"layer", std::to_string(sw_id)}, {"child", name}, {"default", "1"}});
  }
  if (ImGui::IsItemHovered(ImGuiHoveredFlags_DelayNormal | ImGuiHoveredFlags_AllowWhenDisabled)) {
    ImGui::SetTooltip(is_default ? "The default: shown on frame 0 and wherever nothing picks another"
                                 : "Show it on frame 0 and wherever nothing picks another");
  }
  ImGui::Separator();

  /* The drawing itself. */
  if (ui_menu_item("Rename", "F2")) {
    g_shelf.renaming = child_id;
    g_shelf.rename_text = name;
    g_shelf.focus_rename = true;
  }
  if (ui_menu_item("Duplicate")) {
    operator_call(C, "layer.switch_duplicate", {{"child", std::to_string(child_id)}});
  }
  if (ImGui::IsItemHovered(ImGuiHoveredFlags_DelayNormal)) {
    ImGui::SetTooltip("A copy without its timeline keys, to change into another drawing");
  }
  if (ui_menu_item("Duplicate with Keys")) {
    operator_call(C, "layer.switch_duplicate", {{"child", std::to_string(child_id)}, {"keys", "1"}});
  }
  ImGui::Separator();

  /* Its keys, and its links. */
  if (ui_submenu_begin("Replace Its Keys With", used > 0)) {
    for (const Layer &other : sw->children) {
      if (other.id != child_id && ui_menu_item(other.name.c_str())) {
        operator_call(C, "layer.switch_replace_keys",
                      {{"layer", std::to_string(sw_id)}, {"from", std::to_string(child_id)}, {"child", other.name}});
        break;
      }
    }
    ImGui::Separator();
    if (ui_menu_item("None")) {
      operator_call(C, "layer.switch_replace_keys",
                    {{"layer", std::to_string(sw_id)}, {"from", std::to_string(child_id)}, {"child", ""}});
    }
    ui_submenu_end();
  }
  if (used == 0 && ImGui::IsItemHovered(ImGuiHoveredFlags_DelayNormal | ImGuiHoveredFlags_AllowWhenDisabled)) {
    ImGui::SetTooltip("No keys show it");
  }
  if (linked && ui_submenu_begin("Linked Switch")) {
    if (ui_submenu_begin("Aliases")) {
      /* The other names it answers to in a linked switch, separated by commas. */
      static std::string text;
      static uint64_t text_for = 0;
      if (text_for != child_id) {
        text.clear();
        for (const std::string &a : child->switch_aliases) {
          text += (text.empty() ? "" : ", ") + a;
        }
        text_for = child_id;
      }
      ImGui::TextDisabled("Other names it answers to (O, Oh):");
      ImGui::SetNextItemWidth(ImGui::GetFontSize() * 14.0f);
      if (ImGui::InputText("##aliases", &text, ImGuiInputTextFlags_EnterReturnsTrue)) {
        operator_call(C, "layer.switch_aliases_set", {{"layer", std::to_string(child_id)}, {"aliases", text}});
        text_for = 0;
        ImGui::CloseCurrentPopup();
      }
      ui_submenu_end();
    }
    if (ui_menu_item("Rename Here Only")) {
      g_shelf.renaming = child_id;
      g_shelf.rename_text = name;
      g_shelf.focus_rename = true;
      g_shelf.rename_here = true;
    }
    if (ImGui::IsItemHovered(ImGuiHoveredFlags_DelayNormal)) {
      ImGui::SetTooltip("Rename it without its partners in linked switches");
    }
    ui_submenu_end();
  }
  ImGui::Separator();

  /* Where it is. */
  if (ui_menu_item("Show in Layers Editor")) {
    doc.active_layer = child_id;
    if (C.wm) {
      C.wm->layers_show_active = child_id;
      C.wm->layers_show_active_serial++;
    }
  }
  if (ui_menu_item("Pin Row", nullptr, pinned_in(area.shelf_pins, sw_id))) {
    pin_toggle(area.shelf_pins, sw_id);
  }
  ImGui::Separator();
  const std::string del = used > 0 ? "Delete (shown by " + std::to_string(used) + (used == 1 ? " key)" : " keys)") : "Delete";
  ImGui::PushStyleColor(ImGuiCol_Text, ui_col(UiColor::MenuDanger));
  const bool deleting = ui_menu_item(del.c_str());
  ImGui::PopStyleColor();
  if (deleting) {
    doc.active_layer = child_id;
    operator_call(C, "layer.delete");
  }
  if (used > 0 && ImGui::IsItemHovered(ImGuiHoveredFlags_DelayNormal)) {
    ImGui::SetTooltip("Its keys will show the default, marked (missing)");
  }
}

}  // namespace

namespace {

std::string trimmed(const std::string &s)
{
  const auto first = s.find_first_not_of(" \t\r\n");
  return first == std::string::npos ? std::string() : s.substr(first, s.find_last_not_of(" \t\r\n") - first + 1);
}

/* The Poses' state: the tile its menu is for, the pose being renamed, and the Save Pose dialog's fields (Save tried:
 * its errors show). */
struct PoseShelf {
  uint64_t menu_pose = 0;
  uint64_t renaming = 0;
  bool focus_rename = false;
  std::string rename_text;
  bool open_save = false;
  bool focus_name = false, focus_new = false;
  std::string name;
  uint64_t collection = 0;
  bool new_collection = false;
  std::string new_name;
  bool tried = false;
};
PoseShelf g_poses;

/* The Save Pose dialog, its collection `collection` (0: the selection's first, else a new one). */
void pose_save_open(Context &C, uint64_t collection)
{
  g_poses.open_save = true;
  g_poses.focus_name = true;
  g_poses.name.clear();
  g_poses.new_name.clear();
  g_poses.tried = false;
  if (!collection || !collection_find(*C.document, collection)) {
    const std::vector<uint64_t> held = pose_selection_collections(C);
    collection = held.empty() ? 0 : held.front();
  }
  g_poses.collection = collection;
  g_poses.new_collection = collection == 0;
}

void pose_save_dialog(Context &C)
{
  if (g_poses.open_save) {
    ImGui::OpenPopup("##pose_save");
    g_poses.open_save = false;
  }
  if (!ImGui::BeginPopup("##pose_save")) {
    return;
  }
  Document &doc = *C.document;
  const ImVec4 red(0.95f, 0.45f, 0.45f, 1.0f);
  const bool selected = pose_anything_selected(C);
  const float label_w = ImGui::CalcTextSize("Collection").x + ImGui::GetStyle().ItemSpacing.x * 2.0f;
  const float field_w = ImGui::GetFontSize() * 14.0f;
  const float left = ImGui::GetCursorPosX();
  ImGui::TextUnformatted("Save Pose");
  ImGui::Separator();
  bool save = false;

  ImGui::AlignTextToFramePadding();
  ImGui::TextUnformatted("Name");
  ImGui::SameLine(left + label_w);
  ImGui::SetNextItemWidth(field_w);
  if (g_poses.focus_name) {
    ImGui::SetKeyboardFocusHere();
    g_poses.focus_name = false;
  }
  save |= ImGui::InputText("##pose_name", &g_poses.name, ImGuiInputTextFlags_EnterReturnsTrue);
  if (g_poses.tried && trimmed(g_poses.name).empty()) {
    ImGui::SetCursorPosX(left + label_w);
    ImGui::TextColored(red, "Enter a name");
  }

  ImGui::AlignTextToFramePadding();
  ImGui::TextUnformatted("Collection");
  ImGui::SameLine(left + label_w);
  ImGui::SetNextItemWidth(field_w);
  const std::string shown = g_poses.new_collection ? "New collection" : collection_name(doc, g_poses.collection);
  if (ImGui::BeginCombo("##pose_collection", shown.c_str())) {
    for (const Collection &c : doc.collections) {
      ImGui::PushID(int(c.id));
      if (ImGui::Selectable(c.name.c_str(), !g_poses.new_collection && g_poses.collection == c.id)) {
        g_poses.collection = c.id;
        g_poses.new_collection = false;
      }
      ImGui::PopID();
    }
    if (!doc.collections.empty()) {
      ImGui::Separator();
    }
    if (ImGui::Selectable("New collection", g_poses.new_collection)) {
      g_poses.new_collection = true;
      g_poses.focus_new = true;
    }
    ImGui::EndCombo();
  }
  if (ImGui::IsItemHovered(ImGuiHoveredFlags_DelayNormal)) {
    ImGui::SetTooltip("The pose shows while anything in this collection is selected");
  }
  if (g_poses.new_collection) {
    ImGui::SetCursorPosX(left + label_w);
    ImGui::SetNextItemWidth(field_w);
    if (g_poses.focus_new) {
      ImGui::SetKeyboardFocusHere();
      g_poses.focus_new = false;
    }
    save |= ui_input_with_hint("##pose_new_collection", "Name", &g_poses.new_name, ImGuiInputTextFlags_EnterReturnsTrue);
    if (g_poses.tried && trimmed(g_poses.new_name).empty()) {
      ImGui::SetCursorPosX(left + label_w);
      ImGui::TextColored(red, "Name the new collection");
    }
  }
  if (!selected) {
    ImGui::TextColored(red, "Select bones or points to save a pose");
  }
  ImGui::Spacing();
  const float buttons_w = ImGui::CalcTextSize("Save").x + ImGui::CalcTextSize("Cancel").x +
                          ImGui::GetStyle().FramePadding.x * 4.0f + ImGui::GetStyle().ItemSpacing.x;
  ImGui::SetCursorPosX(std::max(ImGui::GetCursorPosX(), left + label_w + field_w - buttons_w));
  ImGui::BeginDisabled(!selected);
  save |= ImGui::Button("Save");
  ImGui::EndDisabled();
  ImGui::SameLine();
  bool close = ImGui::Button("Cancel") || ImGui::IsKeyPressed(ImGuiKey_Escape);
  if (!ImGui::GetIO().WantTextInput && (ImGui::IsKeyPressed(ImGuiKey_Enter) || ImGui::IsKeyPressed(ImGuiKey_KeypadEnter))) {
    save = true;
  }
  if (save && !close) {
    g_poses.tried = true;
    if (selected && !trimmed(g_poses.name).empty() && (!g_poses.new_collection || !trimmed(g_poses.new_name).empty())) {
      OpArgs args{{"name", g_poses.name}};
      if (g_poses.new_collection) {
        args["new_collection"] = g_poses.new_name;
      }
      else {
        args["collection"] = collection_name(doc, g_poses.collection);
      }
      close = operator_call(C, "poselib.pose_new", args) == OpStatus::Finished;
    }
  }
  if (close) {
    ImGui::CloseCurrentPopup();
  }
  ImGui::EndPopup();
}

void pose_tile_menu(Context &C, uint64_t id)
{
  Document &doc = *C.document;
  const PoseAsset *pose = pose_asset_find(doc, id);
  if (!pose) {
    return;
  }
  const std::string sid = std::to_string(id);
  const uint64_t in_collection = collection_find(doc, pose->collection) ? pose->collection : 0;
  ImGui::TextDisabled("%s", pose->name.c_str());
  ImGui::Separator();
  if (ui_menu_item("Apply")) {
    operator_call(C, "poselib.apply", {{"pose", sid}});
    return;
  }
  if (ui_menu_item("Apply Flipped")) {
    operator_call(C, "poselib.apply", {{"pose", sid}, {"flipped", "1"}});
    return;
  }
  if (ImGui::IsItemHovered(ImGuiHoveredFlags_DelayNormal)) {
    ImGui::SetTooltip("Apply it mirrored, each _L pose on its _R partner (Ctrl click)");
  }
  if (ui_menu_item("Apply to Selected Only")) {
    operator_call(C, "poselib.apply", {{"pose", sid}, {"selected_only", "1"}});
    return;
  }
  if (ImGui::IsItemHovered(ImGuiHoveredFlags_DelayNormal)) {
    ImGui::SetTooltip("Only onto the pose's bones and points selected now");
  }
  ImGui::Separator();
  if (ui_menu_item("Replace with Current Pose", nullptr, false, pose_anything_selected(C))) {
    operator_call(C, "poselib.replace", {{"pose", sid}});
    return;
  }
  if (ImGui::IsItemHovered(ImGuiHoveredFlags_DelayNormal | ImGuiHoveredFlags_AllowWhenDisabled)) {
    ImGui::SetTooltip("Save the selected bones' and points' pose on this frame over it");
  }
  ImGui::Separator();
  const bool points_picked = [&] {
    for (const Layer *l : pose_drawings(C)) {
      for (const MeshPoint &p : l->drawing.points) {
        if (p.selected) {
          return true;
        }
      }
    }
    return false;
  }();
  if (ui_menu_item("Frame to Selected", nullptr, false, points_picked)) {
    operator_call(C, "poselib.frame_selected", {{"pose", sid}});
    return;
  }
  if (ImGui::IsItemHovered(ImGuiHoveredFlags_DelayNormal | ImGuiHoveredFlags_AllowWhenDisabled)) {
    ImGui::SetTooltip("Its thumbnail shows the selected points, wherever the pose puts them");
  }
  if (in_collection) {
    if (ui_menu_item("Frame Collection to Selected", nullptr, false, points_picked)) {
      operator_call(C, "poselib.frame_selected", {{"pose", sid}, {"collection", "1"}});
      return;
    }
    if (ImGui::IsItemHovered(ImGuiHoveredFlags_DelayNormal | ImGuiHoveredFlags_AllowWhenDisabled)) {
      ImGui::SetTooltip("%s", ("Every pose in " + collection_name(doc, in_collection) +
                               " shows the selected points, so their thumbnails line up").c_str());
    }
  }
  if (ui_menu_item("Frame to Pose", nullptr, false, !pose->frame_points.empty())) {
    operator_call(C, "poselib.frame_pose", {{"pose", sid}});
    return;
  }
  if (ImGui::IsItemHovered(ImGuiHoveredFlags_DelayNormal | ImGuiHoveredFlags_AllowWhenDisabled)) {
    ImGui::SetTooltip("Its thumbnail shows what the pose moves again");
  }
  ImGui::Separator();
  if (ui_menu_item("Rename", "F2")) {
    g_poses.renaming = id;
    g_poses.rename_text = pose->name;
    g_poses.focus_rename = true;
    return;
  }
  if (ui_submenu_begin("Move to Collection")) {
    std::string to;
    bool move = false;
    for (const Collection &c : doc.collections) {
      ImGui::PushID(int(c.id));
      if (ui_menu_item(c.name.c_str(), nullptr, in_collection == c.id) && in_collection != c.id) {
        to = c.name;
        move = true;
      }
      ImGui::PopID();
    }
    if (!doc.collections.empty()) {
      ImGui::Separator();
    }
    if (ui_menu_item("None", nullptr, in_collection == 0) && in_collection != 0) {
      move = true;
    }
    ui_submenu_end();
    if (move) {
      operator_call(C, "poselib.move", {{"pose", sid}, {"collection", to}});
      return;
    }
  }
  if (ui_menu_item("Duplicate")) {
    if (operator_call(C, "poselib.duplicate", {{"pose", sid}}) == OpStatus::Finished) {
      /* The copy's name opens for typing. */
      if (const PoseAsset *copy = pose_asset_find(doc, doc.next_pose_id - 1)) {
        g_poses.renaming = copy->id;
        g_poses.rename_text = copy->name;
        g_poses.focus_rename = true;
      }
    }
    return;
  }
  if (ui_menu_item("Save Flipped Copy")) {
    operator_call(C, "poselib.flip_copy", {{"pose", sid}});
    return;
  }
  if (ImGui::IsItemHovered(ImGuiHoveredFlags_DelayNormal)) {
    ImGui::SetTooltip("A copy mirrored left to right, named after the other side");
  }
  ImGui::Separator();
  if (ui_menu_item("Delete")) {
    operator_call(C, "poselib.delete", {{"pose", sid}});
  }
}

/* A row's pin before its title, no box round it: the pin's outline while the row follows the selection, the pin
 * filled while it is pinned (kept whatever is selected). True when clicked. */
static bool row_pin(bool pinned)
{
  const float h = ImGui::GetTextLineHeight();
  const bool pressed = ImGui::InvisibleButton("##row_pin", ImVec2(h, h));
  const bool hot = ImGui::IsItemHovered();
  ui_icon_centered(ImGui::GetWindowDrawList(), pinned ? "pin" : "pin_outline",
                   (ImGui::GetItemRectMin() + ImGui::GetItemRectMax()) * 0.5f, std::round(ui_space(14.0f)),
                   hot ? ui_col(UiColor::TextBright) : pinned ? ui_col(UiColor::Text) : ui_col(UiColor::TextSoft));
  if (ImGui::IsItemHovered(ImGuiHoveredFlags_DelayNormal)) {
    ImGui::SetTooltip(pinned ? "Pinned: click to follow the selection again"
                             : "Keep this row whatever you select");
  }
  ImGui::SameLine(0, std::round(ui_space(4.0f)));
  return pressed;
}

/* `id` pinned if it wasn't, let go if it was. */
static void pin_toggle(std::vector<uint64_t> &pins, uint64_t id)
{
  const auto it = std::find(pins.begin(), pins.end(), id);
  if (it == pins.end()) {
    pins.push_back(id);
  }
  else {
    pins.erase(it);
  }
}

static bool pinned_in(const std::vector<uint64_t> &pins, uint64_t id)
{
  return std::find(pins.begin(), pins.end(), id) != pins.end();
}

/* The top bar's search and settings button, at its right edge as Properties' search is: where they go (set by
 * asset_shelf_draw on the bar's line, before the section draws its buttons) and whether they stay on the bar. */
struct HeaderPlace {
  float y = 0.0f, search_x = 0.0f, search_w = 0.0f, button_x = 0.0f;
  bool on_bar = true;
};
static HeaderPlace g_header;

static float header_gap()
{
  return std::round(ui_space(8.0f));
}

/* Decided after the section's buttons, before any text of its own: the search and the settings button stay on the
 * bar unless the buttons reach them, when they go to a line under it. The end of the room the section's text has on
 * the bar. */
static float header_text_end()
{
  g_header.on_bar = ImGui::GetCursorScreenPos().x + header_gap() <= g_header.search_x;
  return g_header.on_bar ? g_header.search_x - header_gap() : g_header.button_x + ImGui::GetFrameHeight();
}

/* What the Switches section adds to the settings menu (none in Poses). */
struct SwitchSettings {
  int *tab;
  bool *preview, *switch_name;
};

/* The search at the bar's right and the settings button after it, its menu holding the tile size (and, in Switches,
 * what the shelf shows, Preview and what the rows' titles show). */
void header_right(std::string &search, float &tile_size, const SwitchSettings *sw)
{
  const ImGuiStyle &st = ImGui::GetStyle();
  const float y = g_header.on_bar ? g_header.y : g_header.y + ImGui::GetFrameHeight() + st.ItemSpacing.y;
  ImGui::SetCursorScreenPos(ImVec2(g_header.search_x, y));
  if (ImGui::IsWindowHovered(ImGuiHoveredFlags_ChildWindows) && ImGui::GetIO().KeyCtrl && ImGui::IsKeyPressed(ImGuiKey_F)) {
    ImGui::SetKeyboardFocusHere();
  }
  ui_search_field("##shelf_search", &search, g_header.search_w);
  if (ImGui::IsItemHovered(ImGuiHoveredFlags_DelayNormal)) {
    ImGui::SetTooltip("Only tiles whose name has the text show (Ctrl F)");
  }
  ImGui::SetCursorScreenPos(ImVec2(g_header.button_x, y));
  if (ui_settings_button("##shelf_settings", "Asset shelf settings")) {
    /* Labels in a column of their own, the fields lined up after them. */
    const float field_x = ImGui::GetCursorPosX() + ImGui::CalcTextSize("Tile Size").x + st.ItemSpacing.x;
    if (sw != nullptr) {
      int *tab = sw->tab;
      ImGui::AlignTextToFramePadding();
      ImGui::TextUnformatted("Show");
      ImGui::SameLine(field_x);
      /* A pixel apart, as the shelf's section tabs. */
      for (int t = 0; t < 2; t++) {
        if (t > 0) {
          ImGui::SameLine(0, 1.0f);
        }
        if (ui_joined_text(t == 0 ? "##show_context" : "##show_all", nullptr, t == 0 ? "Context" : "All Switches",
                           ImGui::GetFrameHeight(), t == 0 ? ImDrawFlags_RoundCornersLeft : ImDrawFlags_RoundCornersRight,
                           *tab == t))
        {
          *tab = t;
        }
        if (ImGui::IsItemHovered(ImGuiHoveredFlags_DelayNormal)) {
          ImGui::SetTooltip(t == 0 ? "The switches that fit what is selected" : "Every switch in the document");
        }
      }
    }
    ImGui::AlignTextToFramePadding();
    ImGui::TextUnformatted("Tile Size");
    ImGui::SameLine(field_x);
    ImGui::SetNextItemWidth(std::round(ui_space(110.0f)));
    ui_slider_float("##shelf_tile", &tile_size, 40.0f, 160.0f, "%.0f px", 0, 40.0f, 160.0f);
    if (sw != nullptr) {
      ImGui::Checkbox("Show Hover Preview", sw->preview);
      if (ImGui::IsItemHovered(ImGuiHoveredFlags_DelayNormal)) {
        ImGui::SetTooltip("Hovering a tile shows it in the viewport at once, nothing keyed");
      }
      ImGui::Checkbox("Show Switch Name", sw->switch_name);
      if (ImGui::IsItemHovered(ImGuiHoveredFlags_DelayNormal)) {
        ImGui::SetTooltip("Each tile shows its layer's name under it");
      }
    }
    ImGui::EndPopup();
  }
}

void poses_section(Area &area, Context &C)
{
  Document &doc = *C.document;
  const ImGuiIO &io = ImGui::GetIO();
  const bool selected = pose_anything_selected(C);
  std::vector<PoseShelfRow> rows = pose_shelf_rows(C, area.shelf_pose_search, area.shelf_pose_pins);

  /* Header: Save Pose, pin, search, size. */
  ImGui::SameLine(0, 12.0f);
  if (ImGui::Button("Save Pose")) {
    pose_save_open(C, 0);
  }
  if (ImGui::IsItemHovered(ImGuiHoveredFlags_DelayNormal)) {
    ImGui::SetTooltip("Save the selected bones' and points' pose on this frame");
  }
  pose_save_dialog(C);
  ImGui::SameLine();
  header_text_end();
  header_right(area.shelf_pose_search, area.shelf_tile, nullptr);
  ImGui::Separator();

  rows_begin("##pose_rows");
  ImDrawList *dl = ImGui::GetWindowDrawList();
  const float tile = std::clamp(area.shelf_tile, 40.0f, 160.0f);
  const float name_h = ImGui::GetTextLineHeight() + 4.0f;
  const int tex_size = int(tile * std::max(1.0f, io.DisplayFramebufferScale.x));
  uint64_t over_pose = 0, menu_pose = 0;
  /* Each collection a card as the switch groups are: the pin before the fold arrow, folding (saved), and while
   * pinned (on top) dragged among the pinned ones. Keyed by collection id, 0 Unsorted. */
  static constexpr const char *POSE_CARD_PAYLOAD = "OANIM_SHELF_POSE_CARD";
  uint64_t move_id = 0, move_onto = 0;
  bool move_after = false;
  bool moving = false;
  ui_boxes_begin("AssetShelfPoses/" + std::to_string(area.id));
  int card = 0;
  for (const PoseShelfRow &row : rows) {
    ImGui::PushID(int(row.collection) + 1);
    const uint64_t col_id = row.collection;
    const bool pinned = pinned_in(area.shelf_pose_pins, col_id);
    bool open = !pinned_in(area.shelf_pose_folded, col_id);
    ImRect room, last_rect;
    ui_card_lead_next(ImGui::GetTextLineHeight() + std::round(ui_space(4.0f)));
    if (!ui_card_begin("pose_card_" + std::to_string(card++), row.name.c_str(), &open, &room, &last_rect,
                       pinned ? POSE_CARD_PAYLOAD : nullptr, &col_id, sizeof(col_id),
                       "Drag to move it among the pinned cards"))
    {
      ImGui::PopID();
      continue;
    }
    if (open == pinned_in(area.shelf_pose_folded, col_id)) {
      pin_toggle(area.shelf_pose_folded, col_id);
    }
    const float text_y = room.Min.y + std::round((room.GetHeight() - ImGui::GetTextLineHeight()) * 0.5f);
    ImGui::SetCursorScreenPos(ImVec2(ui_card_lead().Min.x, text_y));
    if (row_pin(pinned)) {
      pin_toggle(area.shelf_pose_pins, col_id);
    }
    ImGui::SetCursorScreenPos(ImVec2(room.Min.x, text_y));
    ImGui::PushClipRect(room.Min, room.Max, true);
    ImGui::TextUnformatted(row.name.c_str());
    ImGui::SameLine();
    ImGui::TextDisabled("%d", int(row.poses.size()));
    ImGui::PopClipRect();
    if (pinned) {
      const ImGuiPayload *dragged = ImGui::GetDragDropPayload();
      if (dragged && dragged->IsDataType(POSE_CARD_PAYLOAD) &&
          ImGui::BeginDragDropTargetCustom(last_rect, ImGui::GetID("##card_drop")))
      {
        const bool upper = ImGui::GetIO().MousePos.y < last_rect.GetCenter().y;
        const float line_y = std::max(upper ? last_rect.Min.y - 3.0f : last_rect.Max.y + 3.0f,
                                      ImGui::GetCurrentWindow()->ClipRect.Min.y + 1.0f);
        ImGui::GetForegroundDrawList(ImGui::GetCurrentWindow())
            ->AddLine(ImVec2(last_rect.Min.x, line_y), ImVec2(last_rect.Max.x, line_y), UI_DROP_LINE_COLOR, 2.0f);
        if (const ImGuiPayload *payload =
                ImGui::AcceptDragDropPayload(POSE_CARD_PAYLOAD, ImGuiDragDropFlags_AcceptNoDrawDefaultRect))
        {
          move_id = *static_cast<const uint64_t *>(payload->Data);
          move_onto = col_id;
          move_after = !upper;
          moving = true;
        }
        ImGui::EndDragDropTarget();
      }
    }
    ui_card_body();
    if (!open) {
      ImGui::PopID();
      continue;
    }
    const float avail = ImGui::GetContentRegionAvail().x;
    float x = 0.0f;
    const ImVec2 row_start = ImGui::GetCursorScreenPos();
    float y = row_start.y;
    const float gap = 6.0f;
    std::vector<uint64_t> ids = row.poses;
    ids.push_back(0); /* the + tile */
    for (const uint64_t id : ids) {
      if (x > 0.0f && x + tile > avail) {
        x = 0.0f;
        y += tile + name_h + gap;
      }
      const ImVec2 at(row_start.x + x, y);
      x += tile + gap;
      ImGui::SetCursorScreenPos(at);
      ImGui::PushID(int(id));
      ImGui::InvisibleButton("##tile", ImVec2(tile, tile + name_h));
      const bool over = ImGui::IsItemHovered();
      const ImVec2 box_max = at + ImVec2(tile, tile);
      dl->AddRectFilled(at, box_max, ui_col(UiColor::ThumbBack), 4.0f);
      if (id == 0) {
        /* The + tile: save the selection's pose here. */
        const ImVec2 c = at + ImVec2(tile * 0.5f, tile * 0.5f);
        const float r = tile * 0.18f;
        const ImU32 col = selected ? ui_col(UiColor::AssetShelfPlusPicked) : ui_col(UiColor::AssetShelfPlus);
        dl->AddLine(c - ImVec2(r, 0), c + ImVec2(r, 0), col, 2.0f);
        dl->AddLine(c - ImVec2(0, r), c + ImVec2(0, r), col, 2.0f);
        if (over) {
          dl->AddRect(at, box_max, ui_col(UiColor::AssetShelfHover), 4.0f);
          ImGui::SetTooltip("Save the selected bones' and points' pose in %s", row.collection ? row.name.c_str()
                                                                                              : "a new collection");
        }
        if (ImGui::IsItemClicked(ImGuiMouseButton_Left)) {
          pose_save_open(C, row.collection);
        }
        ImGui::PopID();
        continue;
      }
      const PoseAsset *pose = pose_asset_find(doc, id);
      if (!pose) {
        ImGui::PopID();
        continue;
      }
      if (const unsigned int tex = pose_thumbnail(doc, *pose, tex_size)) {
        dl->AddImage(ImTextureRef(ImTextureID(intptr_t(tex))), at + ImVec2(2, 2), box_max - ImVec2(2, 2));
      }
      if (over) {
        dl->AddRect(at, box_max, ui_col(UiColor::AssetShelfHover), 4.0f, 0, 1.5f);
      }
      const ImVec2 name_at(at.x, box_max.y + 2.0f);
      if (g_poses.renaming == id) {
        ImGui::SetCursorScreenPos(name_at);
        ImGui::SetNextItemWidth(tile);
        if (g_poses.focus_rename) {
          ImGui::SetKeyboardFocusHere();
          g_poses.focus_rename = false;
        }
        ImGui::InputText("##rename", &g_poses.rename_text, ImGuiInputTextFlags_AutoSelectAll);
        if (ImGui::IsItemDeactivated()) {
          if (!trimmed(g_poses.rename_text).empty() && g_poses.rename_text != pose->name) {
            operator_call(C, "poselib.rename", {{"pose", std::to_string(id)}, {"name", g_poses.rename_text}});
          }
          g_poses.renaming = 0;
        }
      }
      else {
        dl->PushClipRect(name_at, name_at + ImVec2(tile, name_h), true);
        dl->AddText(name_at, ui_col(UiColor::AssetShelfName), pose->name.c_str());
        dl->PopClipRect();
      }
      if (over) {
        over_pose = id;
        ImGui::SetItemTooltip("%s\nClick to apply it (Ctrl: flipped)",
                              pose->name.c_str());
        if (ImGui::IsMouseClicked(ImGuiMouseButton_Right)) {
          menu_pose = id;
        }
      }
      const bool clicked = ImGui::IsItemClicked(ImGuiMouseButton_Left) && g_poses.renaming != id;
      ImGui::PopID();
      if (clicked) {
        operator_call(C, "poselib.apply", {{"pose", std::to_string(id)}, {"flipped", io.KeyCtrl ? "1" : "0"}});
      }
    }
    ImGui::SetCursorScreenPos(ImVec2(row_start.x, y + tile + name_h));
    ImGui::Dummy(ImVec2(1, 2));
    ImGui::PopID();
  }
  ui_boxes_end();
  if (moving) {
    shelf_pin_move(area.shelf_pose_pins, move_id, move_onto, move_after);
  }
  if (rows.empty()) {
    /* Poses show only for what is picked: say so, or a file full of poses looks empty. */
    ImGui::TextDisabled("%s", !area.shelf_pose_search.empty()        ? "No pose has that name"
                              : doc.poses.empty()                    ? "No poses yet"
                              : pose_selection_collections(C).empty() ? "Select bones or layers in a pose's collection "
                                                                        "to see its poses (or search for one)"
                              : selected                             ? "No poses for the selection yet"
                                                                     : "No poses for the selected layers yet");
  }
  if (menu_pose) {
    g_poses.menu_pose = menu_pose;
    ImGui::OpenPopup("##pose_tile_menu");
  }
  if (ui_menu_begin("##pose_tile_menu")) {
    pose_tile_menu(C, g_poses.menu_pose);
    ui_menu_end();
  }
  if (ImGui::IsWindowHovered() && !io.WantTextInput && over_pose && ImGui::IsKeyPressed(ImGuiKey_F2)) {
    if (const PoseAsset *pose = pose_asset_find(doc, over_pose)) {
      g_poses.renaming = over_pose;
      g_poses.rename_text = pose->name;
      g_poses.focus_rename = true;
    }
  }
  rows_end();
}

}  // namespace

std::vector<uint64_t> shelf_rows_pinned_first(const std::vector<uint64_t> &pins, const std::vector<uint64_t> &fits)
{
  std::vector<uint64_t> rows = pins;
  for (const uint64_t id : fits) {
    add_once(rows, id);
  }
  return rows;
}

void shelf_pin_move(std::vector<uint64_t> &pins, uint64_t id, uint64_t onto, bool after)
{
  if (id == onto || !pinned_in(pins, id) || !pinned_in(pins, onto)) {
    return;
  }
  pins.erase(std::find(pins.begin(), pins.end(), id));
  const auto at = std::find(pins.begin(), pins.end(), onto);
  pins.insert(after ? at + 1 : at, id);
}

std::vector<uint64_t> switch_shelf_rows(Document &doc, const std::vector<uint64_t> &pins)
{
  std::vector<uint64_t> rows = shelf_rows_pinned_first(pins, context_switches(doc));
  rows.erase(std::remove_if(rows.begin(), rows.end(),
                            [&](uint64_t id) {
                              const Layer *l = layer_find(doc, id);
                              return !l || !l->is_switch();
                            }),
             rows.end());
  return rows;
}

/* The Switches section: the switches pinned and those that fit the work, or every switch. */
static void switches_section(Area &area, Context &C)
{
  Document &doc = *C.document;
  const ImGuiIO &io = ImGui::GetIO();

  /* Which rows: every switch, or those pinned and then what fits the work. */
  std::vector<uint64_t> rows, fits;
  if (area.shelf_tab == 1) {
    all_switches(doc.layers, rows);
  }
  else {
    /* Finding them looks through the whole document, so it waits for something that could change them
     * (an edit, undo, the active layer or bone, another file): not every frame of a bone being turned. */
    static struct {
      uint64_t changes = 0, active = 0, bone = 0, serial = 0;
      bool bone_selected = false, valid = false;
      std::vector<uint64_t> rows;
    } found;
    const Layer *active = document_active_layer(doc);
    const Bone *bone = active && active->is_bone_layer() ? bone_find(*active, active->active_bone) : nullptr;
    const uint64_t changes = C.undo ? C.undo->change_count() : 0;
    if (!found.valid || found.changes != changes || found.active != doc.active_layer ||
        found.bone != (bone ? bone->id : 0) || found.bone_selected != (bone && bone->selected) ||
        found.serial != doc.view_serial)
    {
      found = {changes, doc.active_layer, bone ? bone->id : 0, doc.view_serial, bone && bone->selected, true,
               context_switches(doc)};
    }
    fits = found.rows;
    if (fits.empty()) {
      /* Nothing fits now: what fitted last. */
      fits = area.shelf_last;
    }
    else {
      area.shelf_last = fits;
    }
    rows = shelf_rows_pinned_first(area.shelf_pins, fits);
  }
  rows.erase(std::remove_if(rows.begin(), rows.end(),
                            [&](uint64_t id) {
                              const Layer *l = layer_find(doc, id);
                              return !l || !l->is_switch();
                            }),
             rows.end());

  fits.erase(std::remove_if(fits.begin(), fits.end(),
                            [&](uint64_t id) {
                              const Layer *l = layer_find(doc, id);
                              return !l || !l->is_switch();
                            }),
             fits.end());

  /* Header: the search and the settings menu (what it shows, size, preview, names). */
  ImGui::SameLine();
  header_text_end();
  /* Search and settings at the bar's right, or on a line of their own when the shelf is narrow. */
  const SwitchSettings settings{&area.shelf_tab, &area.shelf_hover_preview, &area.shelf_show_switch_name};
  header_right(area.shelf_search, area.shelf_tile, &settings);
  ImGui::Separator();

  rows_begin("##shelf_rows");
  ImDrawList *dl = ImGui::GetWindowDrawList();
  const float tile = std::clamp(area.shelf_tile, 40.0f, 160.0f);
  const float name_h = area.shelf_show_switch_name ? ImGui::GetTextLineHeight() + 4.0f : 0.0f;
  const int tex_size = int(tile * std::max(1.0f, io.DisplayFramebufferScale.x));
  const bool hovered_window = ImGui::IsWindowHovered();
  /* Each switch group a card as Properties' panels are: folding, and while pinned (on top) dragged among the pinned
   * ones. Cards are keyed by place, as the list's order is the shelf's own. */
  static constexpr const char *SWITCH_CARD_PAYLOAD = "OANIM_SHELF_SWITCH_CARD";
  uint64_t move_id = 0, move_onto = 0;
  bool move_after = false;
  /* The header's + and Duplicate, run once every card is drawn: adding a layer can move the switches in memory. */
  uint64_t add_to = 0, copy_of = 0;
  ui_boxes_begin("AssetShelf/" + std::to_string(area.id));
  int card = 0;
  /* What the mouse is over this frame (preview and scrub), and the tiles in order (arrow keys). */
  uint64_t over_switch = 0, over_child = 0;
  std::vector<std::pair<uint64_t, uint64_t>> order;
  uint64_t menu_switch = 0, menu_child = 0;

  for (const uint64_t sw_id : rows) {
    Layer *sw = layer_find(doc, sw_id);
    if (!sw) {
      continue;
    }
    ImGui::PushID(int(sw_id));
    const bool pinned = pinned_in(area.shelf_pins, sw_id);
    bool open = !pinned_in(area.shelf_folded, sw_id);
    ImRect room, last_rect;
    /* The pin before the fold arrow. */
    const float pin_w = ImGui::GetTextLineHeight();
    ui_card_lead_next(pin_w + std::round(ui_space(4.0f)));
    if (!ui_card_begin("switch_card_" + std::to_string(card++), sw->name.c_str(), &open, &room, &last_rect,
                       pinned ? SWITCH_CARD_PAYLOAD : nullptr, &sw_id, sizeof(sw_id),
                       "Drag to move it among the pinned cards"))
    {
      ImGui::PopID();
      continue;
    }
    if (open == pinned_in(area.shelf_folded, sw_id)) {
      pin_toggle(area.shelf_folded, sw_id);
    }
    /* At the header's right, joined: + adds an empty layer of the kind most of its layers are, and the copy button
     * duplicates the one shown; each shows what it made and selects it alone. */
    /* Smaller than a row's buttons, so the header keeps room above and below them. */
    const float button_h = std::round(ImGui::GetFrameHeight() * 0.82f);
    const float join = ui_space(UI_JOIN_GAP);
    /* Kept off a pinned card's grip as the title keeps off them. */
    const float buttons_x = room.Max.x - button_h * 2.0f - join - (pinned ? std::round(ui_space(6.0f)) : 0.0f);
    {
      ImGui::SetCursorScreenPos(ImVec2(buttons_x, room.Min.y + std::round((room.GetHeight() - button_h) * 0.5f)));
      ui_join_in_row(0, 2);
      if (ui_icon_button("shelf_add", "plus", button_h, button_h)) {
        add_to = sw_id;
      }
      if (ImGui::IsItemHovered(ImGuiHoveredFlags_DelayNormal)) {
        const LayerType kind = switch_add_kind(doc, *sw);
        ImGui::SetTooltip("Add an empty %s layer to %s",
                          kind == LayerType::Raster ? "raster" : kind == LayerType::Group ? "group" : "vector",
                          sw->name.c_str());
      }
      ImGui::SameLine(0, join);
      ui_join_in_row(1, 2);
      const Layer *shown = layer_find(doc, sw->switch_shown);
      const bool can_copy = shown && layer_parent(doc, shown->id) == sw;
      ImGui::BeginDisabled(!can_copy);
      if (ui_icon_button("shelf_duplicate", "duplicate", button_h, button_h) && can_copy) {
        copy_of = shown->id;
      }
      if (ImGui::IsItemHovered(ImGuiHoveredFlags_DelayNormal | ImGuiHoveredFlags_AllowWhenDisabled)) {
        if (can_copy) {
          ImGui::SetTooltip("Duplicate %s, shown here and selected", shown->name.c_str());
        }
        else {
          ImGui::SetTooltip("%s shows nothing to duplicate", sw->name.c_str());
        }
      }
      ImGui::EndDisabled();
    }
    /* The pin in its room before the arrow; then the switch group's name and whether it is linked. */
    const float text_y = room.Min.y + std::round((room.GetHeight() - ImGui::GetTextLineHeight()) * 0.5f);
    ImGui::SetCursorScreenPos(ImVec2(ui_card_lead().Min.x, text_y));
    if (row_pin(pinned)) {
      pin_toggle(area.shelf_pins, sw_id);
    }
    ImGui::SetCursorScreenPos(ImVec2(room.Min.x, text_y));
    ImGui::PushClipRect(room.Min, ImVec2(std::max(room.Min.x, buttons_x - ui_space(4.0f)), room.Max.y), true);
    ImGui::TextUnformatted(sw->name.c_str());
    ImGui::SameLine();
    if (const SwitchLink *link = switch_link_of(doc, *sw)) {
      ImGui::TextColored(ImGui::ColorConvertU32ToFloat4(ui_col(UiColor::LayersLink)), "(linked: %d)", int(switch_link_members(doc, link->id).size()));
    }
    else {
      ImGui::NewLine();
    }
    ImGui::PopClipRect();
    /* A pinned card dropped on another pinned one goes before it above its middle, after it below. */
    if (pinned) {
      const ImGuiPayload *dragged = ImGui::GetDragDropPayload();
      if (dragged && dragged->IsDataType(SWITCH_CARD_PAYLOAD) &&
          ImGui::BeginDragDropTargetCustom(last_rect, ImGui::GetID("##card_drop")))
      {
        const bool upper = ImGui::GetIO().MousePos.y < last_rect.GetCenter().y;
        /* Kept inside the list: over the first card the line above it would sit under the bar. */
        const float line_y = std::max(upper ? last_rect.Min.y - 3.0f : last_rect.Max.y + 3.0f,
                                      ImGui::GetCurrentWindow()->ClipRect.Min.y + 1.0f);
        ImGui::GetForegroundDrawList(ImGui::GetCurrentWindow())
            ->AddLine(ImVec2(last_rect.Min.x, line_y), ImVec2(last_rect.Max.x, line_y), UI_DROP_LINE_COLOR, 2.0f);
        if (const ImGuiPayload *payload =
                ImGui::AcceptDragDropPayload(SWITCH_CARD_PAYLOAD, ImGuiDragDropFlags_AcceptNoDrawDefaultRect))
        {
          move_id = *static_cast<const uint64_t *>(payload->Data);
          move_onto = sw_id;
          move_after = !upper;
        }
        ImGui::EndDragDropTarget();
      }
    }
    ui_card_body();
    if (!open) {
      ImGui::PopID();
      continue;
    }
    /* Tiles in a row, wrapping. */
    const float avail = ImGui::GetContentRegionAvail().x;
    float x = 0.0f;
    const ImVec2 row_start = ImGui::GetCursorScreenPos();
    float y = row_start.y;
    const float gap = 6.0f;
    std::vector<uint64_t> ids;
    for (const Layer &c : sw->children) {
      if (matches(c.name, area.shelf_search)) {
        ids.push_back(c.id);
      }
    }
    for (const uint64_t child_id : ids) {
      if (x > 0.0f && x + tile > avail) {
        x = 0.0f;
        y += tile + name_h + gap;
      }
      const ImVec2 at(row_start.x + x, y);
      x += tile + gap;
      ImGui::SetCursorScreenPos(at);
      ImGui::PushID(int(child_id));
      ImGui::InvisibleButton("##tile", ImVec2(tile, tile + name_h));
      const bool over = ImGui::IsItemHovered(ImGuiHoveredFlags_AllowWhenBlockedByActiveItem) &&
                        ImGui::IsMouseHoveringRect(at, at + ImVec2(tile, tile + name_h));
      const ImVec2 box_max = at + ImVec2(tile, tile);
      dl->AddRectFilled(at, box_max, ui_col(UiColor::ThumbBack), 4.0f);
      const Layer *child = layer_find(doc, child_id);
      order.push_back({sw_id, child_id});
      if (const unsigned int tex = switch_thumbnail(doc, *sw, *child, tex_size)) {
        dl->AddImage(ImTextureRef(ImTextureID(intptr_t(tex))), at + ImVec2(2, 2), box_max - ImVec2(2, 2));
      }
      const bool picked = sw->switch_shown == child_id;
      uint64_t prev_sw = 0, prev_child = 0;
      const bool previewed = switch_preview_active(&prev_sw, &prev_child) && prev_sw == sw_id && prev_child == child_id;
      const bool focused = g_shelf.focus_switch == sw_id && g_shelf.focus_child == child_id;
      if (picked) {
        dl->AddRect(at, box_max, ui_col(UiColor::AssetShelfPicked), 4.0f, 0, 2.0f);
      }
      else if (previewed || focused) {
        /* A preview, unlike a pick: dashed orange corners. */
        const ImU32 col = ui_col(UiColor::MeaningHighlightLine);
        const float k = tile * 0.25f;
        for (const ImVec2 corner : {at, ImVec2(box_max.x, at.y), box_max, ImVec2(at.x, box_max.y)}) {
          const float sx = corner.x == at.x ? 1.0f : -1.0f, sy = corner.y == at.y ? 1.0f : -1.0f;
          dl->AddLine(corner, corner + ImVec2(sx * k, 0), col, 2.0f);
          dl->AddLine(corner, corner + ImVec2(0, sy * k), col, 2.0f);
        }
      }
      else if (over) {
        dl->AddRect(at, box_max, ui_col(UiColor::AssetShelfHover, 144), 4.0f);
      }
      /* Its name under it, or a field while being renamed. */
      const ImVec2 name_at(at.x, box_max.y + 2.0f);
      if (C.wm && C.wm->shelf_rename == child_id) {
        /* A duplicate just made: its name opens for typing. */
        C.wm->shelf_rename = 0;
        g_shelf.renaming = child_id;
        g_shelf.rename_text = child->name;
        g_shelf.focus_rename = true;
      }
      if (g_shelf.renaming == child_id) {
        ImGui::SetCursorScreenPos(name_at);
        ImGui::SetNextItemWidth(tile);
        if (g_shelf.focus_rename) {
          ImGui::SetKeyboardFocusHere();
          g_shelf.focus_rename = false;
        }
        ImGui::InputText("##rename", &g_shelf.rename_text, ImGuiInputTextFlags_AutoSelectAll);
        if (ImGui::IsItemDeactivated()) {
          if (!g_shelf.rename_text.empty() && g_shelf.rename_text != child->name) {
            if (g_shelf.rename_here) {
              operator_call(C, "layer.rename_here", {{"layer", std::to_string(child_id)}, {"name", g_shelf.rename_text}});
            }
            else {
              layer_find(doc, child_id)->name = g_shelf.rename_text;
              C.undo->push("Rename Layer", doc);
            }
          }
          g_shelf.renaming = 0;
          g_shelf.rename_here = false;
        }
      }
      else if (name_h > 0.0f) {
        dl->PushClipRect(name_at, name_at + ImVec2(tile, name_h), true);
        dl->AddText(name_at, picked ? ui_col(UiColor::AssetShelfChildPicked) : ui_col(UiColor::AssetShelfChildName), child->name.c_str());
        dl->PopClipRect();
      }
      if (over) {
        over_switch = sw_id;
        over_child = child_id;
        if (!g_shelf.dragging) {
          ImGui::SetItemTooltip("%s\nClick to show it, keyed (Alt: the whole hold). Drag to scrub",
                                child->name.c_str());
        }
        if (ImGui::IsMouseClicked(ImGuiMouseButton_Left)) {
          g_shelf.dragging = true;
          g_shelf.drag_switch = sw_id;
        }
        if (ImGui::IsMouseClicked(ImGuiMouseButton_Right)) {
          menu_switch = sw_id;
          menu_child = child_id;
        }
        if (ImGui::IsMouseDoubleClicked(ImGuiMouseButton_Left) && ImGui::IsMouseHoveringRect(name_at, name_at + ImVec2(tile, name_h))) {
          g_shelf.renaming = child_id;
          g_shelf.rename_text = child->name;
          g_shelf.focus_rename = true;
        }
      }
      ImGui::PopID();
    }
    ImGui::SetCursorScreenPos(ImVec2(row_start.x, y + tile + name_h));
    ImGui::Dummy(ImVec2(1, 2));
    ImGui::PopID();
  }
  ui_boxes_end();
  if (move_id != 0) {
    shelf_pin_move(area.shelf_pins, move_id, move_onto, move_after);
  }
  if (add_to != 0) {
    operator_call(C, "layer.switch_add_child", {{"layer", std::to_string(add_to)}, {"pick", "1"}});
  }
  if (copy_of != 0) {
    operator_call(C, "layer.switch_duplicate", {{"child", std::to_string(copy_of)}, {"pick", "1"}});
    /* Not opened for typing, as the menu's Duplicate is: clicking again copies again. */
    if (C.wm) {
      C.wm->shelf_rename = 0;
    }
  }
  if (rows.empty()) {
    ImGui::TextDisabled("Nothing to show. Select a layer inside a switch (Layers editor, + > Switch, or Wrap in "
                        "Switch),\nor a bone whose counterparts are in a switch.");
  }

  /* The tile menu. */
  if (menu_child) {
    g_shelf.menu_switch = menu_switch;
    g_shelf.menu_child = menu_child;
    ImGui::OpenPopup("##shelf_tile_menu");
  }
  if (ui_menu_begin("##shelf_tile_menu")) {
    tile_menu(C, area, g_shelf.menu_switch, g_shelf.menu_child);
    ui_menu_end();
  }

  /* Keys while the mouse is over the shelf: arrows move a preview through the tiles, Enter picks it,
   * F2 renames, Esc ends a scrub or preview. */
  bool key_preview = false;
  if (hovered_window && !ImGui::GetIO().WantTextInput && !order.empty()) {
    int at = -1;
    for (int i = 0; i < int(order.size()); i++) {
      if (order[size_t(i)] == std::pair{g_shelf.focus_switch, g_shelf.focus_child}) {
        at = i;
      }
    }
    const int step = ImGui::IsKeyPressed(ImGuiKey_RightArrow) || ImGui::IsKeyPressed(ImGuiKey_DownArrow) ? 1
                     : ImGui::IsKeyPressed(ImGuiKey_LeftArrow) || ImGui::IsKeyPressed(ImGuiKey_UpArrow) ? -1
                                                                                                        : 0;
    if (step) {
      at = at < 0 ? 0 : std::clamp(at + step, 0, int(order.size()) - 1);
      g_shelf.focus_switch = order[size_t(at)].first;
      g_shelf.focus_child = order[size_t(at)].second;
    }
    if (at >= 0 && (ImGui::IsKeyPressed(ImGuiKey_Enter) || ImGui::IsKeyPressed(ImGuiKey_KeypadEnter))) {
      if (const Layer *sw = layer_find(doc, g_shelf.focus_switch); sw && layer_find(doc, g_shelf.focus_child)) {
        pick(C, *sw, layer_find(doc, g_shelf.focus_child)->name, io.KeyAlt);
      }
      g_shelf.focus_child = 0;
    }
    if (ImGui::IsKeyPressed(ImGuiKey_F2)) {
      const uint64_t target = over_child ? over_child : g_shelf.focus_child;
      if (const Layer *l = target ? layer_find(doc, target) : nullptr) {
        g_shelf.renaming = target;
        g_shelf.rename_text = l->name;
        g_shelf.focus_rename = true;
      }
    }
    if (ImGui::IsKeyPressed(ImGuiKey_Escape)) {
      g_shelf.focus_child = 0;
      g_shelf.dragging = false;
    }
    key_preview = g_shelf.focus_child != 0 && layer_find(doc, g_shelf.focus_child);
  }
  else if (!hovered_window) {
    g_shelf.focus_child = 0;
  }

  /* A drag across the tiles scrubs; letting go on one picks it (Esc cancels). */
  uint64_t want_sw = 0, want_child = 0;
  if (g_shelf.dragging) {
    if (over_switch == g_shelf.drag_switch) {
      want_sw = over_switch;
      want_child = over_child;
    }
    if (!ImGui::IsMouseDown(ImGuiMouseButton_Left)) {
      g_shelf.dragging = false;
      if (want_child) {
        if (const Layer *sw = layer_find(doc, want_sw)) {
          pick(C, *sw, layer_find(doc, want_child)->name, io.KeyAlt);
        }
      }
      want_child = 0;
    }
  }
  else if (key_preview) {
    want_sw = g_shelf.focus_switch;
    want_child = g_shelf.focus_child;
  }
  else if (over_child && area.shelf_hover_preview) {
    /* Hover: at once, so the tile under the mouse is always the one shown. */
    want_sw = over_switch;
    want_child = over_child;
  }
  uint64_t now_sw = 0, now_child = 0;
  const bool active_preview = switch_preview_active(&now_sw, &now_child);
  if (want_child && (!active_preview || now_sw != want_sw || now_child != want_child)) {
    switch_preview_set(want_sw, want_child);
    switches_resolve(doc, doc.frame_current);
    g_shelf.previewing = true;
  }
  else if (!want_child && g_shelf.previewing) {
    switch_preview_clear();
    switches_resolve(doc, doc.frame_current);
    g_shelf.previewing = false;
  }
  rows_end();
}


void asset_shelf_draw(Area &area, Context &C)
{
  OANIM_PROFILE("asset_shelf_draw");
  Document &doc = *C.document;
  area_header_start();
  area_editor_type_menu(area);
  /* The search's place at the bar's right, as Properties' (its width and edge gap), the settings button after it,
   * before the bar fills. */
  {
    const ImVec2 wpos = ImGui::GetWindowPos(), wsize = ImGui::GetWindowSize();
    const float after_type = ImGui::GetItemRectMax().x + header_gap();
    g_header.y = ImGui::GetItemRectMin().y;
    g_header.button_x = std::max(after_type, wpos.x + wsize.x - std::round(ui_space(6.0f)) - ImGui::GetFrameHeight());
    const float right = g_header.button_x - std::round(ui_space(4.0f));
    g_header.search_w = std::min(std::round(ui_space(120.0f)), std::max(ui_space(60.0f), right - after_type));
    g_header.search_x = std::max(after_type, right - g_header.search_w);
  }
  /* Its sections, as tabs: what the switches show, the pose library, actions. */
  ImGui::SameLine();
  static const char *const sections[] = {"Switches", "Poses", "Actions"};
  static const char *const section_ids[] = {"##section_switches", "##section_poses", "##section_actions"};
  for (int s = 0; s < 3; s++) {
    /* A pixel apart, a line of the header between them, as the viewport header's shading buttons: the button's
     * colour, the toggle's on the one shown. */
    ImGui::SameLine(0, s == 0 ? 8.0f : 1.0f);
    const int corners = s == 0 ? ImDrawFlags_RoundCornersLeft : s == 2 ? ImDrawFlags_RoundCornersRight :
                                                                       ImDrawFlags_RoundCornersNone;
    if (ui_joined_text(section_ids[s], nullptr, sections[s], ImGui::GetFrameHeight(), corners,
                       area.shelf_section == s))
    {
      area.shelf_section = s;
    }
  }
  if (area.shelf_section != 0 && g_shelf.previewing) {
    switch_preview_clear();
    switches_resolve(doc, doc.frame_current);
    g_shelf.previewing = false;
    g_shelf.dragging = false;
  }
  if (area.shelf_section == 1) {
    poses_section(area, C);
  }
  else if (area.shelf_section == 2) {
    /* Actions: still to come. */
    ImGui::Separator();
  }
  else {
    switches_section(area, C);
  }
}

}  // namespace oanim
