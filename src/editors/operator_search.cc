/* Operator Search: see operator_search.hh. */

#include "editors/operator_search.hh"

#include <algorithm>
#include <cctype>
#include <set>
#include <sstream>
#include <string_view>
#include <tuple>

#define IMGUI_DEFINE_MATH_OPERATORS
#include <imgui.h>
#include <imgui_internal.h>

#include "assets/asset_library.hh"
#include "editors/ui.hh"
#include "ops/op_options.hh"
#include "ops/operator.hh"
#include "ui/icons.hh"
#include "ui/theme.hh"
#include "wm/keymap.hh"
#include "wm/trackpad.hh"

namespace oanim {

/* Left out: run by name alone these do nothing, as they need a value, a place or a thing in a list given to them. */
static const char *const NEEDS_MORE[] = {
    "screen.workspace_rename", "screen.workspace_move",
    "view.shading_set", "raster.resolution_set", "fbf.hold_set", "fbf.step_set", "fbf.drawing_place", "fbf.drawing_rename",
    "fbf.mark_set", "layer.switch_set", "layer.switch_aliases_set", "layer.rename_here",
    "layer.switch_replace_keys", "layer.move_to_group", "layer.reference_set", "layer.reference_revert",
    "layer.reference_apply", "layer.reference_sync", "layer.reference_hide_shape", "layer.reference_swap_color",
    "layer.draw_order_set", "layer.color_set", "layer.edit_with_bones_set", "layer.collection_rename",
    "layer.collection_select", "layer.collection_link", "layer.bone_collection_toggle",
    "mesh.move_to_layer", "mesh.points_keyframe", "mesh.points_mean_set", "mesh.point_group_set",
    "mesh.point_group_move", "mesh.delete_points", "mesh.delete_shapes", "mesh.translate", "mesh.rotate", "mesh.resize",
    "mesh.radius_scale", "mesh.slide", "mesh.transform_selected", "mesh.cage_transform", "mesh.brush_set",
    "mesh.style_copy_from", "mesh.shape_parent_set", "mesh.shape_move", "mesh.shape_op_set", "mesh.shape_smoothing_set",
    "mesh.shape_show_set", "poselib.rename", "poselib.move", "wm.tool_pie_pick", "wm.tool_pie_assign",
    "wm.recover_auto_save", "wm.search_operator", "preferences.asset_library_set", "preferences.tablet_api_set",
    "brush.import_file", "brush.preset_load", "brush.setting_set", "brush.copy_from", "brush.preset_remove",
    "brush.preset_replace", "brush.preset_edit", "brush.preset_duplicate", "brush.group_add", "brush.group_move", "brush.preset_move",
    "brush.preset_save_to_library", "brush.recent_pick", "sculpt.stroke", "sculpt.brush_set", "sculpt.preset_load",
    "sculpt.preset_save", "sculpt.preset_remove", "draw.stroke", "draw.stroke_finish", "draw.preset_load", "draw.preset_save",
    "draw.preset_reset", "draw.preset_remove", "draw.quick_shape", "draw.fill_bucket",
    "anim.keys_interpolation_set", "anim.action_rename", "anim.action_set", "anim.action_play_set", "anim.action_move",
    "anim.keyframe_toggle", "anim.keys_insert", "anim.timeline_stretch_pick", "anim.keys_select", "anim.channel_pin",
    "anim.keys_offset", "anim.keys_scale", "anim.keys_duplicate", "anim.span_frames_add", "anim.timeline_filter",
    "anim.previewrange_set", "anim.key_whole_drawing_set", "anim.keyed_go", "anim.motion_path_active_set",
    "anim.motion_path_style", "anim.motion_path_relative", "anim.motion_path_select", "anim.motion_path_handle_select",
    "anim.motion_path_select_linked", "anim.motion_path_control_add", "anim.motion_path_control_move",
    "anim.motion_path_control_handle_move", "anim.motion_path_move", "anim.motion_path_handle",
    "anim.motion_path_breakdown", "anim.motion_path_key_to_control", "anim.motion_path_control_to_key",
    "anim.motion_path_brush_set", "anim.motion_path_stroke", "anim.motion_path_slide", "anim.motion_path_dots_slide",
    "anim.motion_path_select_box", "anim.motion_path_stretch_shape", "anim.motion_path_key_interp",
    "anim.motion_path_key_delete", "anim.motion_path_timing_blend", "anim.motion_path_dot_speed",
    "anim.motion_path_timing_step", "anim.motion_path_scale_spacing", "anim.motion_path_keys_transform",
    "anim.motion_path_handles_type", "anim.motion_path_key_add", "anim.timing_interpolation_copy",
    "anim.timing_interpolation_paste", "anim.timing_point_move", "anim.timing_handle_move", "anim.timing_point_add",
    "anim.timing_point_delete", "anim.timing_decimate", "anim.timing_select", "anim.timing_transform",
    "anim.timing_handles_type", "anim.timing_sculpt", "anim.timing_graph_set", "anim.driver_add", "anim.driver_set",
    "anim.driver_two_way", "anim.driver_unlink", "anim.driver_select_linked", "anim.driver_remove",
    "anim.driver_copy_new", "anim.driver_copy", "anim.driver_paste", "mask.add", "mask.remove", "mask.set", "mask.move",
    "mask.duplicate", "mask.convert", "mask.copy", "mask.join_lines", "mask.joint_set", "mask.joint_remove", "mask.group", "mask.area_move",
    "mask.areas_delete", "mask.areas_duplicate", "mask.areas_set", "mask.areas_group", "mask.area_global", "mask.clip_to_layers",
    "material.assign", "material.rename", "material.remove", "annotation.draw", "annotation.erase", "guide.add",
    "guide.set", "guide.move_point", "guide.settings", "guide.mirror", "armature.translate", "armature.rotate",
    "armature.resize", "armature.cage_transform", "armature.transform", "armature.move_to_group",
    "armature.bone_swap_set", "armature.bone_link_all", "armature.bone_add", "armature.bone_parent_set",
    "armature.constraint_add", "armature.constraint_remove", "armature.constraint_move", "armature.constraint_move_to",
    "armature.bone_relations_set", "armature.limit_angle_set_current", "armature.limit_angle_end_set",
    "armature.curve_handle_set", "armature.bendy_set", "armature.ik_pin_set", "armature.ik_drag",
    "armature.bone_convert", "armature.controller_side", "armature.controller_action_new", "armature.controller_mirror",
    "armature.bone_turn_action_new", "armature.bone_turn_action", "armature.bone_turn_mirror", "armature.bone_turns",
    "armature.bone_drive_action_new", "armature.bone_drive_action", "armature.bone_drive_mirror",
    "armature.bone_drive_loop", "armature.bone_drive_row", "armature.bone_slide_repeat", "armature.bone_fix_set",
    "armature.bone_fix_follow", "armature.controller_spot_remove", "armature.controller_spot_rename",
    "armature.controller_spot_order", "armature.controller_spot_go", "armature.controller_spot_move",
    "armature.parent_set", "armature.parent_clear", "armature.collection_remove", "armature.collection_delete",
    "armature.collection_unassign_all", "armature.collection_move", "armature.collection_set",
    "armature.collection_toggle", "armature.move_to_collection", "armature.assign_to_collection", "armature.bone_go",
    "armature.bone_collection_link", "weight.point_set", "object.modifier_add", "object.modifier_remove",
    "object.modifier_move_to", "object.modifier_boolean_set", "object.modifier_apply", "object.modifier_duplicate",
    "object.modifier_move", "raster.select_box", "raster.select_lasso", "raster.select_wand", "raster.move_pixels",
    "raster.transform_move", "raster.transform_rotate", "raster.transform_scale", "raster.transform_shear",
    "raster.transform_distort", "raster.transform_warp", "raster.transform_pivot", "raster.transform_turn_box",
    "raster.transform_interpolation", "raster.warp_stroke", "media.clip_set", "text.style_set", "gradient.stop_set",
    "gradient.span_set", "gradient.stop_move", "gradient.pick",
};

/* Of the operators that need the mouse (operator_mouse_only), those that start the same way from here as from their
 * key, and the editor the mouse must be over. */
struct MouseOperator {
  const char *idname;
  const char *area;
};
static constexpr MouseOperator WITH_MOUSE[] = {
    {"transform.translate", "Viewport"},         {"transform.rotate", "Viewport"},
    {"transform.resize", "Viewport"},            {"transform.radius", "Viewport"},
    {"mesh.knife", "Viewport"},                  {"mesh.add_menu", "Viewport"},
    {"view.select_box", "Viewport"},             {"anim.keys_select_box", "Timeline"},
    {"mesh.move_to_layer_menu", "Viewport"},     {"armature.add_menu", "Viewport"},
    {"armature.parent_set_menu", "Viewport"},    {"armature.parent_clear_menu", "Viewport"},
    {"anim.keys_transform_move", "Timeline"},    {"anim.keys_transform_scale", "Timeline"},
    {"anim.keys_duplicate_move", "Timeline"},    {"anim.interpolation_menu", "Timeline"},
};

/* As if the mouse were over `area`, which the list covers while it is open. */
struct OverArea {
  Context &C;
  const std::string area;
  const bool in_viewport;
  OverArea(Context &context, const std::string &over)
      : C(context), area(context.area_type), in_viewport(context.wm && context.wm->mouse_in_viewport)
  {
    C.area_type = over;
    set(over == "Viewport");
  }
  ~OverArea()
  {
    C.area_type = area;
    set(in_viewport);
  }
  void set(bool in) const
  {
    if (C.wm) {
      C.wm->mouse_in_viewport = in;
    }
  }
};

static std::string lowered(std::string text)
{
  std::transform(text.begin(), text.end(), text.begin(), [](unsigned char c) { return char(std::tolower(c)); });
  return text;
}

/* "mesh" as "Mesh"; the short ones spelled out. */
static std::string group_label(const std::string &idname)
{
  static constexpr const char *NAMES[][2] = {{"anim", "Animation"}, {"ed", "Edit"},      {"object", "Modifier"},
                                             {"poselib", "Poses"},  {"screen", "Frame"}, {"wm", "Window"}};
  if (idname.starts_with("wm.tool_")) {
    return "Tool";
  }
  std::string group = idname.substr(0, idname.find('.'));
  for (const auto &name : NAMES) {
    if (group == name[0]) {
      return name[1];
    }
  }
  std::replace(group.begin(), group.end(), '_', ' ');
  if (!group.empty()) {
    group[0] = char(std::toupper(static_cast<unsigned char>(group[0])));
  }
  return group;
}

static bool searchable(const OperatorType &ot, const std::string &area)
{
  static const std::set<std::string_view> left_out(std::begin(NEEDS_MORE), std::end(NEEDS_MORE));
  if (left_out.contains(ot.idname)) {
    return false;
  }
  if (!operator_mouse_only(ot.idname)) {
    return true;
  }
  return std::any_of(std::begin(WITH_MOUSE), std::end(WITH_MOUSE),
                     [&](const MouseOperator &m) { return ot.idname == m.idname && area == m.area; });
}

/* 0: the name starts with the text, 1: a word of it does, or each word typed starts one of the group's or the name's,
 * 2: the name only holds the text, -1: no match. */
static int match_rank(const OperatorSearchRow &row, const std::string &text, const std::vector<std::string> &words)
{
  const std::string name = lowered(row.name);
  if (name.starts_with(text)) {
    return 0;
  }
  const std::string all = " " + lowered(row.group) + " " + name;
  if (std::all_of(words.begin(), words.end(),
                  [&](const std::string &word) { return all.find(" " + word) != std::string::npos; }))
  {
    return 1;
  }
  return name.find(text) != std::string::npos ? 2 : -1;
}

std::vector<OperatorSearchRow> operator_search_rows(Context &C, const std::string &text, const std::string &area)
{
  std::vector<std::string> words;
  std::istringstream in(lowered(text));
  for (std::string word; in >> word;) {
    words.push_back(word);
  }
  std::string query;
  for (const std::string &word : words) {
    query += (query.empty() ? "" : " ") + word;
  }

  const OverArea over(C, area);
  std::vector<std::pair<int, OperatorSearchRow>> found;
  for (const OperatorType &ot : operators().all()) {
    if (!searchable(ot, area)) {
      continue;
    }
    OperatorSearchRow row{ot.idname, group_label(ot.idname), ot.name, {}};
    const int rank = match_rank(row, query, words);
    if (rank < 0 || !operator_poll(C, ot)) {
      continue;
    }
    row.shortcut = keymaps().shortcut_for(ot.idname);
    found.emplace_back(query.empty() ? 0 : rank, std::move(row));
  }

  /* With nothing typed, group by group; else the closest names first. */
  std::stable_sort(found.begin(), found.end(), [&](const auto &a, const auto &b) {
    if (a.first != b.first) {
      return a.first < b.first;
    }
    return query.empty() ? std::tie(a.second.group, a.second.name) < std::tie(b.second.group, b.second.name) :
                           std::tie(a.second.name, a.second.group) < std::tie(b.second.name, b.second.group);
  });
  std::vector<OperatorSearchRow> rows;
  for (auto &[rank, row] : found) {
    rows.push_back(std::move(row));
  }
  return rows;
}

std::vector<std::string> operator_search_left_out()
{
  std::vector<std::string> names(std::begin(NEEDS_MORE), std::end(NEEDS_MORE));
  for (const MouseOperator &m : WITH_MOUSE) {
    names.push_back(m.idname);
  }
  return names;
}

static constexpr const char *POPUP = "##operator_search";
static constexpr int ROWS_SHOWN = 10;
/* Frames. */
static constexpr int PICKED_WAIT = 10;

static struct {
  bool open_wanted = false;
  bool open = false;
  /* The editor the mouse was over. */
  std::string area;
  std::string text, rows_text;
  std::vector<OperatorSearchRow> rows;
  int active = 0, first = 0;
  ImVec2 at, mouse;
  /* The one picked, run once the list is gone from under the mouse. */
  std::string picked;
  int picked_frame = 0;
} g;

void operator_search_open(Context &C)
{
  g.open_wanted = true;
  /* From the Edit menu: as over the viewport. */
  g.area = C.area_type == "Window" ? "Viewport" : C.area_type;
}

bool operator_search_is_open()
{
  return g.open_wanted || g.open;
}

void operator_search_run_picked(Context &C)
{
  /* Once the mouse is over the editor again (the last redraw's), so that a drag or a menu starts there as from its key;
   * soon enough all the same with the mouse elsewhere. */
  const int since = ImGui::GetFrameCount() - g.picked_frame;
  if (g.picked.empty() || since < 2 || (C.area_type != g.area && since < PICKED_WAIT)) {
    return;
  }
  const std::string idname = std::move(g.picked);
  g.picked.clear();
  const OverArea over(C, g.area);
  operator_call(C, idname);
}

static void rows_update(Context &C)
{
  g.rows = operator_search_rows(C, g.text, g.area);
  g.rows_text = g.text;
  g.active = g.first = 0;
}

static void active_move(int by)
{
  g.active = std::clamp(g.active + by, 0, std::max(0, int(g.rows.size()) - 1));
  g.first = std::clamp(g.first, std::max(0, g.active - ROWS_SHOWN + 1), g.active);
}

/* One row: the group faded in its first quarter, the name, and the shortcut at the right. */
static void row_draw(const OperatorSearchRow &row, const ImRect &r, bool active)
{
  ImDrawList *dl = ImGui::GetWindowDrawList();
  if (active) {
    dl->AddRectFilled(r.Min, r.Max, ui_col(UiColor::AccentListsFill), ImGui::GetStyle().FrameRounding);
  }
  const ImU32 text = active ? ui_col(UiColor::AccentListsOn) : ImGui::GetColorU32(ImGuiCol_Text);
  const ImU32 faded = active ? ImGui::GetColorU32(text, 0.75f) : ImGui::GetColorU32(ImGuiCol_TextDisabled);
  const float pad = std::round(ui_space(8.0f));
  const float y = r.Min.y + std::round((r.GetHeight() - ImGui::GetFontSize()) * 0.5f);
  const float name_x = r.Min.x + std::round(r.GetWidth() * 0.25f);
  float right = r.Max.x - pad;
  dl->AddText(ImVec2(r.Min.x + pad, y), faded, (row.group + ":").c_str());
  if (!row.shortcut.empty()) {
    right -= ImGui::CalcTextSize(row.shortcut.c_str()).x;
    dl->AddText(ImVec2(right, y), faded, row.shortcut.c_str());
    right -= pad;
  }
  ImGui::PushStyleColor(ImGuiCol_Text, text);
  ImGui::RenderTextClipped(ImVec2(name_x, y), ImVec2(right, r.Max.y), row.name.c_str(), nullptr, nullptr);
  ImGui::PopStyleColor();
}

void operator_search_draw(Context &C)
{
  const float unit = ImGui::GetFrameHeight();
  const float pad = std::round(ui_space(6.0f)), more_h = std::round(ui_space(12.0f));
  const float width = std::round(ui_space(480.0f));
  if (g.open_wanted) {
    g.open_wanted = false;
    g.text.clear();
    rows_update(C);
    g.mouse = ImGui::GetMousePos();
    ImGui::OpenPopup(POPUP);
    /* The search field under the mouse, all of the list on the window. */
    const ImGuiViewport *screen = ImGui::GetMainViewport();
    const ImVec2 size(width + pad * 2.0f, pad * 2.0f + unit * float(ROWS_SHOWN + 1) + more_h * 2.0f);
    const ImVec2 at = ImGui::IsMousePosValid() ? g.mouse - ImVec2(pad + unit, pad + unit * 0.5f) :
                                                 screen->GetCenter() - size * 0.5f;
    const ImVec2 most = screen->Pos + screen->Size - size;
    g.at = ImFloor(ImMax(screen->Pos, ImMin(at, most)));
  }
  /* Every redraw: left to itself, a popup is placed anew once its size is known. */
  if (ImGui::IsPopupOpen(POPUP)) {
    ImGui::SetNextWindowPos(g.at);
  }
  ImGui::PushStyleVar(ImGuiStyleVar_WindowPadding, ImVec2(pad, pad));
  const bool shown = ImGui::BeginPopup(POPUP, ImGuiWindowFlags_NoMove | ImGuiWindowFlags_NoScrollbar |
                                                  ImGuiWindowFlags_NoScrollWithMouse | ImGuiWindowFlags_NoSavedSettings);
  ImGui::PopStyleVar();
  g.open = shown;
  if (!shown) {
    return;
  }

  /* Typing always goes to the field: again once nothing has it, but for the frame after, and while a button is down. A press
   * on a row ends the typing a frame before the row has it (App::press_waits_for_typing), and found the field taken up
   * again. */
  static bool unheld = false;
  const bool held = ImGui::GetActiveID() != 0;
  if (ImGui::IsWindowAppearing() || (!held && unheld && !ImGui::IsAnyMouseDown())) {
    ImGui::SetKeyboardFocusHere();
  }
  unheld = !held;
  ui_search_field("##search", &g.text, width);
  if (g.text != g.rows_text) {
    rows_update(C);
  }
  if (ImGui::IsKeyPressed(ImGuiKey_DownArrow)) {
    active_move(1);
  }
  if (ImGui::IsKeyPressed(ImGuiKey_UpArrow)) {
    active_move(-1);
  }
  if (ImGui::IsKeyPressed(ImGuiKey_PageDown)) {
    active_move(ROWS_SHOWN);
  }
  if (ImGui::IsKeyPressed(ImGuiKey_PageUp)) {
    active_move(-ROWS_SHOWN);
  }
  const float wheel = ImGui::GetIO().MouseWheel + float(trackpad_notch(true));
  if (wheel != 0.0f) {
    active_move(wheel > 0.0f ? -1 : 1);
  }

  const ImVec2 top(ImGui::GetWindowPos().x + pad, ImGui::GetWindowPos().y + pad + unit);
  ImGui::SetCursorScreenPos(top);
  ImGui::Dummy(ImVec2(width, unit * float(ROWS_SHOWN) + more_h * 2.0f));
  ImDrawList *dl = ImGui::GetWindowDrawList();
  const ImU32 more = ImGui::GetColorU32(ImGuiCol_TextDisabled);
  const int last = std::min(int(g.rows.size()), g.first + ROWS_SHOWN);
  if (g.first > 0) {
    ui_icon_centered(dl, "arrow_up", ImVec2(top.x + width * 0.5f, top.y + more_h * 0.5f), more_h, more);
  }
  if (last < int(g.rows.size())) {
    ui_icon_centered(dl, "arrow_down",
                     ImVec2(top.x + width * 0.5f, top.y + more_h * 1.5f + unit * float(ROWS_SHOWN)), more_h, more);
  }
  bool run = ImGui::IsKeyPressed(ImGuiKey_Enter, false) || ImGui::IsKeyPressed(ImGuiKey_KeypadEnter, false);
  /* The mouse picks a row only once it has moved, so the first stays picked under a still one. */
  const ImVec2 mouse = ImGui::GetMousePos();
  const bool mouse_moved = mouse.x != g.mouse.x || mouse.y != g.mouse.y;
  g.mouse = mouse;
  for (int i = g.first; i < last; i++) {
    const OperatorSearchRow &row = g.rows[size_t(i)];
    const ImVec2 at(top.x, top.y + more_h + unit * float(i - g.first));
    ImGui::SetCursorScreenPos(at);
    ImGui::PushID(i);
    if (ImGui::InvisibleButton("##row", ImVec2(width, unit))) {
      g.active = i;
      run = true;
    }
    if (ImGui::IsItemHovered() && mouse_moved) {
      g.active = i;
    }
    const OperatorType *ot = operators().find(row.idname);
    if (ot && !ot->description.empty() && ImGui::IsItemHovered(ImGuiHoveredFlags_DelayNormal)) {
      if (preferences().python_tooltips) {
        ImGui::SetTooltip("%s\n\nPython: oanim.ops.%s()", ot->description.c_str(), row.idname.c_str());
      }
      else {
        ImGui::SetTooltip("%s", ot->description.c_str());
      }
    }
    ImGui::PopID();
    row_draw(row, ImRect(at, at + ImVec2(width, unit)), i == g.active);
  }
  if (run && g.active < int(g.rows.size())) {
    g.picked = g.rows[size_t(g.active)].idname;
    g.picked_frame = ImGui::GetFrameCount();
  }
  if ((run && !g.rows.empty()) || ImGui::IsKeyPressed(ImGuiKey_Escape, false)) {
    ImGui::CloseCurrentPopup();
  }
  ImGui::EndPopup();
}

}  // namespace oanim
