/* The Properties editor: tabs for the document, the active layer and its
 * drawing (shapes and their styles). A Modifiers tab arrives with the modifier stack. */

#define IMGUI_DEFINE_MATH_OPERATORS
#include "anim/bone_curve.hh"
#include "imgui.h"
#include "imgui_internal.h"
#include "imgui_stdlib.h"

#include <SDL3/SDL_opengl.h>

#include <algorithm>
#include <array>
#include <cctype>
#include <climits>
#include <cstring>
#include <filesystem>
#include <functional>
#include <map>
#include <cmath>
#include <set>
#include <string>

#include "anim/controller.hh"
#include "anim/controller_preview.hh"
#include "anim/animation.hh"
#include "anim/edit_pose.hh"
#include "anim/frame_by_frame.hh"
#include "anim/follow_point.hh"
#include "anim/deform.hh"
#include "anim/vector_deform.hh"
#include "anim/drivers.hh"
#include "anim/draw_order.hh"
#include "anim/joint_patch.hh"
#include "anim/switch.hh"
#include "anim/bone_family.hh"
#include "anim/merge.hh"
#include "anim/shape_tree.hh"
#include "anim/dynamics.hh"
#include "anim/reference.hh"
#include "core/log.hh"
#include "ui/icons.hh"
#include "data/camera.hh"
#include "data/bones.hh"
#include "data/color_pick.hh"
#include "data/document.hh"
#include "data/fill_area.hh"
#include "data/media_layer.hh"
#include "editors/header_row.hh"
#include "editors/editors.hh"
#include "assets/brush_presets.hh"
#include "assets/brushes.hh"
#include "core/id_text.hh"
#include "editors/brush_editor.hh"
#include "editors/color_picker.hh"
#include "editors/controller_thumbnails.hh"
#include "editors/overlay_contrast.hh"
#include "editors/ui.hh"
#include "editors/gradient_panel.hh"
#include "editors/text_panel.hh"
#include "ops/edit_ops.hh"
#include "ops/media_ops.hh"
#include "ops/operator.hh"
#include "ops/undo.hh"
#include "wm/context.hh"
#include "core/profile.hh"
#include "ui/theme.hh"
#include "ui/ui_colors.hh"

namespace oanim {

enum PropertiesTab {
  TAB_DOCUMENT = 0,
  TAB_LAYER = 1,
  TAB_DRAWING = 2,
  TAB_MODIFIERS = 3,
  TAB_CONSTRAINTS = 4,
  TAB_REFERENCE = 5,
  TAB_MASKING = 6,
  TAB_CAMERA = 7,
  TAB_MEDIA = 8,
  TAB_TEXT = 9,
  TAB_SHAPE = 10,
  TAB_BONE = 11,
  TAB_GRADIENT = 12,
  TAB_BONE_ACTIONS = 13
};

static void key_next(Context &C, Layer &layer, std::vector<std::string> paths);
static int pin_state(Layer &layer, const std::vector<std::string> &paths, int key_state);
static void pin_toggle(Context &C, uint64_t layer, const std::string &paths, int pin);

static void document_tab(Context &C)
{
  const rna::PointerRNA ptr{C.document, &Document::rna()};
  const char *path = "oanim.data.document";
  if (ui_panel_begin("Document")) {
    ui_prop(C, ptr, "name", path);
    ui_panel_end();
  }
  if (ui_panel_begin("Format")) {
    /* The link between them: on, changing one side changes the other, keeping the shape. */
    ui_prop_pair(C, ptr, "Resolution", "width", "W", "height", "H", path, [&C] {
      Document &doc = *C.document;
      const float h = ImGui::GetFrameHeight();
      const ImVec2 at = ImGui::GetCursorScreenPos();
      const bool on = doc.resolution_linked;
      if (on) {
        ImGui::PushStyleColor(ImGuiCol_Button, ImGui::GetStyleColorVec4(ImGuiCol_ButtonActive));
      }
      const bool clicked = ImGui::Button("##link", ImVec2(h, h));
      if (on) {
        ImGui::PopStyleColor();
      }
      /* A padlock: shut when linked, open when not. */
      ui_icon_centered(ImGui::GetWindowDrawList(), on ? "lock_on" : "lock_off",
                       ImVec2(at.x + h * 0.5f, at.y + h * 0.5f), std::round(ui_space(16.0f)),
                       on ? ui_col(UiColor::AccentButtonsOn) :
                            ImGui::GetColorU32(ImGuiCol_Text));
      if (ImGui::IsItemHovered(ImGuiHoveredFlags_DelayNormal)) {
        ImGui::SetTooltip(on ? "Linked: width and height keep their ratio (click to unlink)"
                             : "Link width and height, keeping the ratio");
      }
      if (clicked) {
        const rna::PointerRNA doc_ptr{C.document, &Document::rna()};
        doc_ptr.type->find("resolution_linked")->set(C.document, !on);
        C.undo->push(on ? "Unlink Resolution" : "Link Resolution", doc);
      }
    });
    ui_prop(C, ptr, "fps", path);
    ui_group_gap();
    float rgba[4] = {C.document->background.r, C.document->background.g, C.document->background.b, 1.0f};
    ui_driver_next(0, "background");
    bool finished = false;
    if (ui_color(C, "Background", rgba, &finished, nullptr, nullptr, false, false)) {
      C.document->background = {rgba[0], rgba[1], rgba[2], 1.0f};
    }
    if (finished) {
      C.undo->push("Background Color", *C.document);
    }
    ui_prop(C, ptr, "render_transparent", path);
    ui_panel_end();
  }
  /* Quality, Frame Range and Simulation start folded: set once, rarely looked at again. */
  if (ui_panel_begin("Quality", false)) {
    /* The viewport's are this computer's: Preferences > System > Viewport. */
    ui_prop(C, ptr, "render_quality", path);
    ui_prop(C, ptr, "render_samples", path);
    ui_panel_end();
  }
  if (ui_panel_begin("Frame Range", false)) {
    ui_prop(C, ptr, "frame_start", path);
    ui_prop(C, ptr, "frame_end", path);
    ui_prop(C, ptr, "frame_current", path);
    ui_panel_end();
  }
  /* Bone dynamics for the whole document. */
  if (ui_panel_begin("Simulation", false)) {
    /* Each animatable, with its key button. */
    for (const char *setting : {"gravity", "wind", "wind_direction", "wind_gusts", "wind_gust_speed", "wind_turbulence"}) {
      key_next(C, document_simulation(*C.document), {setting});
      ui_prop(C, ptr, setting, path);
    }
    ui_group_gap();
    ui_prop(C, ptr, "simulation_start", path);
    ImGui::TableNextRow();
    ImGui::TableSetColumnIndex(1);
    const float half = (ImGui::GetContentRegionAvail().x - ImGui::GetStyle().ItemSpacing.x) * 0.5f;
    if (ImGui::Button("Bake All Dynamics", ImVec2(half, 0))) {
      operator_call(C, "armature.dynamics_bake", {{"all", "1"}});
    }
    ImGui::SameLine();
    if (ImGui::Button("Clear Cache", ImVec2(half, 0))) {
      operator_call(C, "armature.dynamics_clear_cache");
    }
    ui_panel_end();
  }
}

/* An eye (open, or shut: a line with lashes), the visibility toggle. */
static void eye_icon(ImDrawList *dl, ImVec2 c, float s, bool open, ImU32 col)
{
  if (open) {
    const int n = 16;
    ImVec2 pts[2 * n];
    for (int i = 0; i < n; i++) {
      const float t = float(i) / float(n - 1);
      const float x = c.x - s + 2.0f * s * t, y = s * 0.62f * std::sin(t * PI);
      pts[i] = ImVec2(x, c.y - y);
      pts[2 * n - 1 - i] = ImVec2(x, c.y + y);
    }
    dl->AddPolyline(pts, 2 * n, col, ImDrawFlags_Closed, 1.3f);
    dl->AddCircleFilled(c, s * 0.34f, col);
  }
  else {
    dl->AddBezierQuadratic(ImVec2(c.x - s, c.y - s * 0.1f), ImVec2(c.x, c.y + s * 0.7f), ImVec2(c.x + s, c.y - s * 0.1f),
                           col, 1.3f);
    for (const float k : {-0.55f, 0.0f, 0.55f}) {
      dl->AddLine(ImVec2(c.x + s * k, c.y + s * 0.3f), ImVec2(c.x + s * k * 1.25f, c.y + s * 0.7f), col, 1.2f);
    }
  }
}

/* A five-pointed star, filled when on: the solo toggle. */
static void star_icon(ImDrawList *dl, ImVec2 c, float s, bool on, ImU32 col)
{
  ImVec2 pts[10];
  for (int i = 0; i < 10; i++) {
    const float a = -PI * 0.5f + float(i) * PI / 5.0f;
    const float r = (i % 2 == 0) ? s : s * 0.45f;
    pts[i] = ImVec2(c.x + std::cos(a) * r, c.y + std::sin(a) * r);
  }
  if (on) {
    dl->AddConcavePolyFilled(pts, 10, col);
  }
  else {
    dl->AddPolyline(pts, 10, col, ImDrawFlags_Closed, 1.2f);
  }
}

/* The Armature tab's Collections panel (bone collections): the collections the bone layer works
 * with, All first, each with a dot (filled: something of it is selected; hollow: it has bones or drawings),
 * its eye and its star; + (a collection put on the panel, or a new one) and - (taken off) beside, and a
 * menu. */
static void bone_collections_panel(Context &C, Layer &armature)
{
  Document &doc = *C.document;
  if (!ui_collapsing_header("Collections", true)) {
    return;
  }
  const ImGuiStyle &style = ImGui::GetStyle();
  const float h = ImGui::GetFrameHeight();
  const float row_h = ImGui::GetTextLineHeightWithSpacing() + 2.0f;
  /* Per bone layer: the list's height in rows, its name filter and whether the filter shows. */
  struct ListState {
    float rows = 5.0f;
    bool filter_open = false;
    std::string filter;
    uint64_t renaming = 0;
    std::string rename_text;
  };
  static std::map<uint64_t, ListState> states;
  ListState &st = states[armature.id];
  const auto picked = [](const Bone &b) { return b.selected || b.select_head || b.select_tail; };
  const auto has = [](const std::vector<uint64_t> &ids, uint64_t id) {
    return std::find(ids.begin(), ids.end(), id) != ids.end();
  };
  std::vector<const Layer *> drawings;
  for (const Layer *l : document_layers_flat(doc)) {
    const Layer *owner = l->type == LayerType::Vector ? layer_armature(doc, l->id) : nullptr;
    if (owner && owner->id == armature.id) {
      drawings.push_back(l);
    }
  }

  const float side = h + style.ItemSpacing.x;
  const float list_w = ImGui::GetContentRegionAvail().x - side;
  const ImVec2 list_min = ImGui::GetCursorScreenPos();
  ImGui::BeginChild("##collections", ImVec2(list_w, st.rows * row_h + style.WindowPadding.y), ImGuiChildFlags_Borders);
  ImDrawList *dl = ImGui::GetWindowDrawList();
  const ImU32 icon = ui_col(UiColor::Text), dim = ui_col(UiColor::Text, 110);
  /* All first: every bone and editable drawing, nothing assigned to it; it can't be renamed or removed. */
  BoneCollection all_row;
  all_row.id = 0;
  all_row.visible = armature.all_bones_visible;
  all_row.solo = armature.all_bones_solo;
  std::vector<const BoneCollection *> rows = {&all_row};
  for (const BoneCollection &c : armature.bone_collections) {
    rows.push_back(&c);
  }
  const bool all_active = !bone_collection_find(armature, armature.active_collection);
  /* An operator a row's right-click menu chose, run after the list. */
  std::string row_op, row_op_collection;
  for (const BoneCollection *row_c : rows) {
    const BoneCollection &c = *row_c;
    const bool is_all = &c == &all_row;
    const std::string name = is_all ? std::string(BONE_COLLECTION_ALL) : collection_name(doc, c.id);
    if (!st.filter.empty() && name.find(st.filter) == std::string::npos) {
      continue;
    }
    ImGui::PushID(int(c.id) + (is_all ? 0 : 1));
    const ImVec2 row = ImGui::GetCursorScreenPos();
    const float w = ImGui::GetContentRegionAvail().x;
    const float icons_w = row_h * 3.4f;
    if (!is_all && st.renaming == c.id) {
      ImGui::SetNextItemWidth(w - icons_w);
      if (ImGui::IsWindowAppearing() || !ImGui::IsAnyItemActive()) {
        ImGui::SetKeyboardFocusHere();
      }
      ui_input_text("##rename", &st.rename_text, ImGuiInputTextFlags_AutoSelectAll);
      if (ImGui::IsItemDeactivated()) {
        if (!st.rename_text.empty() && st.rename_text != name) {
          operator_call(C, "armature.collection_set", {{"collection", name}, {"name", st.rename_text}});
        }
        st.renaming = 0;
      }
    }
    else {
      ImGui::SetNextItemAllowOverlap();
      const bool is_active = is_all ? all_active : c.id == armature.active_collection;
      if (ImGui::Selectable("##row", is_active, ImGuiSelectableFlags_AllowDoubleClick, ImVec2(w - icons_w, row_h - 2.0f))) {
        if (ImGui::IsMouseDoubleClicked(ImGuiMouseButton_Left) && !is_all) {
          st.renaming = c.id;
          st.rename_text = name;
        }
        else if (!is_active) {
          operator_call(C, "armature.collection_set", {{"collection", name}, {"active", "1"}});
        }
      }
      if (ImGui::IsItemHovered(ImGuiHoveredFlags_DelayNormal)) {
        ImGui::SetTooltip(is_all ? "All: every bone and editable drawing. Nothing is assigned to it"
                                 : "Click to make it active; double-click to rename; right-click for more");
      }
      /* Right-click: rename it (everywhere), select or deselect its bones, or delete it (from everything). */
      if (!is_all && ImGui::BeginPopupContextItem("##collection_menu")) {
        ImGui::TextDisabled("%s", name.c_str());
        ImGui::Separator();
        if (ImGui::MenuItem("Rename")) {
          st.renaming = c.id;
          st.rename_text = name;
        }
        if (ImGui::MenuItem("Select")) {
          row_op = "armature.collection_select";
          row_op_collection = name;
        }
        if (ImGui::MenuItem("Deselect")) {
          row_op = "armature.collection_deselect";
          row_op_collection = name;
        }
        ImGui::Separator();
        /* Assign / Unassign Selected: what they would change on the right ("2 bones, 1 drawing"), greyed when
         * nothing. */
        for (const bool assign : {true, false}) {
          const std::string count = collection_row_change_text(doc, armature, c.id, assign);
          if (ImGui::MenuItem(assign ? "Assign Selected" : "Unassign Selected", count.c_str(), false, !count.empty())) {
            row_op = assign ? "armature.collection_assign" : "armature.collection_unassign";
            row_op_collection = name;
          }
          if (ImGui::IsItemHovered(ImGuiHoveredFlags_DelayNormal | ImGuiHoveredFlags_AllowWhenDisabled)) {
            const std::string what = "the selection";
            const std::string tip = count.empty() ? (assign ? "Nothing selected is outside " : "Nothing selected is in ") + name
                                    : assign      ? "Put " + what + " in " + name
                                                  : "Take " + what + " out of " + name;
            ImGui::SetTooltip("%s", tip.c_str());
          }
        }
        ImGui::Separator();
        if (ImGui::MenuItem("Unassign")) {
          row_op = "armature.collection_unassign_all";
          row_op_collection = name;
        }
        if (ImGui::IsItemHovered(ImGuiHoveredFlags_DelayNormal)) {
          ImGui::SetTooltip("Take every bone and layer out of it");
        }
        ImGui::EndPopup();
      }
      const bool shown = is_all ? bone_collection_all_shown(armature) : bone_collection_shown(armature, c);
      dl->AddText(ImVec2(row.x + style.FramePadding.x, row.y + 1.0f),
                  shown ? ImGui::GetColorU32(ImGuiCol_Text) : ImGui::GetColorU32(ImGuiCol_TextDisabled),
                  name.c_str());
    }
    /* The dot: filled while something of it is selected, hollow while it has members. */
    bool members = false, selected = false;
    for (const Bone &b : armature.bones) {
      if (is_all || has(b.collections, c.id)) {
        members = true;
        selected |= picked(b);
      }
    }
    for (const Layer *d : drawings) {
      if (d->edit_with_bones && (is_all || has(d->collections, c.id))) {
        members = true;
        selected |= std::any_of(d->drawing.points.begin(), d->drawing.points.end(),
                                [](const MeshPoint &p) { return p.selected; });
      }
    }
    const float cy = row.y + (row_h - 2.0f) * 0.5f;
    const ImVec2 dot(row.x + w - row_h * 2.65f, cy);
    if (selected) {
      dl->AddCircleFilled(dot, row_h * 0.16f, icon);
    }
    else if (members) {
      dl->AddCircle(dot, row_h * 0.16f, dim, 0, 1.2f);
    }
    /* The eye and the star. */
    ImGui::SameLine(w - row_h * 2.0f);
    const ImVec2 eye_at = ImGui::GetCursorScreenPos();
    if (ImGui::InvisibleButton("##eye", ImVec2(row_h, row_h - 2.0f))) {
      operator_call(C, "armature.collection_set", {{"collection", name}, {"visible", c.visible ? "0" : "1"}});
    }
    if (ImGui::IsItemHovered(ImGuiHoveredFlags_DelayNormal)) {
      ImGui::SetTooltip("Show or hide its bones and drawing wires (artwork still renders)");
    }
    eye_icon(dl, ImVec2(eye_at.x + row_h * 0.5f, cy), row_h * 0.32f, c.visible, ImGui::IsItemHovered() ? icon : dim);
    ImGui::SameLine(0.0f, 0.0f);
    const ImVec2 star_at = ImGui::GetCursorScreenPos();
    if (ImGui::InvisibleButton("##solo", ImVec2(row_h, row_h - 2.0f))) {
      operator_call(C, "armature.collection_set", {{"collection", name}, {"solo", c.solo ? "0" : "1"}});
    }
    if (ImGui::IsItemHovered(ImGuiHoveredFlags_DelayNormal)) {
      ImGui::SetTooltip("Solo: while any collection is soloed, only soloed ones show");
    }
    star_icon(dl, ImVec2(star_at.x + row_h * 0.5f, cy), row_h * 0.32f, c.solo,
              c.solo || ImGui::IsItemHovered() ? icon : dim);
    ImGui::PopID();
  }
  ImGui::EndChild();
  if (!row_op.empty()) {
    operator_call(C, row_op, {{"collection", row_op_collection}});
    return;
  }
  const ImVec2 list_max = ImGui::GetItemRectMax();

  /* Beside the list: +, - and the menu. */
  ImGui::SetCursorScreenPos(ImVec2(list_min.x + list_w + style.ItemSpacing.x, list_min.y));
  ImGui::BeginGroup();
  if (ui_icon_button("+", "plus", h, h)) {
    ui_dropdown_open("##collection_put");
  }
  if (ImGui::IsItemHovered(ImGuiHoveredFlags_DelayNormal)) {
    ImGui::SetTooltip("Put a collection on this panel, or make a new one");
  }
  if (ImGui::BeginPopup("##collection_put")) {
    ui_popup_is_menu();
    std::string put;
    bool fresh = false;
    if (ui_collection_list(doc, "put",
                           [&](const Collection &c) { return bone_collection_find(armature, c.id) == nullptr; },
                           nullptr, "New Collection", put, fresh))
    {
      operator_call(C, "armature.collection_add", fresh ? OpArgs{{"name", put}} : OpArgs{{"collection", put}});
    }
    ImGui::EndPopup();
  }
  ImGui::BeginDisabled(all_active);
  if (ui_icon_button("-", "minus", h, h)) {
    operator_call(C, "armature.collection_remove");
  }
  ImGui::EndDisabled();
  if (ImGui::IsItemHovered(ImGuiHoveredFlags_DelayNormal | ImGuiHoveredFlags_AllowWhenDisabled)) {
    ImGui::SetTooltip(all_active ? "All can't be removed"
                                 : "Take the active collection off this panel");
  }
  ImGui::Dummy(ImVec2(h, 4.0f));
  if (ImGui::ArrowButton("##specials", ImGuiDir_Down)) {
    ui_dropdown_open("##collection_specials");
  }
  if (ui_menu_begin("##collection_specials")) {
    if (ui_menu_item("Move Up")) {
      operator_call(C, "armature.collection_move", {{"direction", "UP"}});
    }
    if (ui_menu_item("Move Down")) {
      operator_call(C, "armature.collection_move", {{"direction", "DOWN"}});
    }
    ImGui::Separator();
    if (ui_menu_item("Show All")) {
      operator_call(C, "armature.collection_show_all");
    }
    if (ui_menu_item("Unsolo All")) {
      operator_call(C, "armature.collection_unsolo_all");
    }
    ImGui::Separator();
    if (ui_menu_item("Select All in Collection")) {
      operator_call(C, "armature.collection_select");
    }
    if (ui_menu_item("Remove Unused Collections")) {
      operator_call(C, "armature.collection_remove_unused");
    }
    ui_menu_end();
  }
  ImGui::EndGroup();

  /* Under the list: the filter toggle (left) and the grip that sizes it (middle). */
  ImGui::SetCursorScreenPos(ImVec2(list_min.x, list_max.y + 1.0f));
  if (ImGui::ArrowButton("##filter", st.filter_open ? ImGuiDir_Down : ImGuiDir_Right)) {
    st.filter_open = !st.filter_open;
  }
  if (ImGui::IsItemHovered(ImGuiHoveredFlags_DelayNormal)) {
    ImGui::SetTooltip("Filter the list by name");
  }
  ImGui::SameLine();
  const ImVec2 grip(list_min.x + list_w * 0.5f - h, ImGui::GetCursorScreenPos().y);
  ImGui::SetCursorScreenPos(grip);
  ImGui::InvisibleButton("##grip", ImVec2(h * 2.0f, h * 0.6f));
  if (ImGui::IsItemActive()) {
    st.rows = std::clamp(st.rows + ImGui::GetIO().MouseDelta.y / row_h, 2.0f, 30.0f);
  }
  if (ImGui::IsItemHovered() || ImGui::IsItemActive()) {
    ImGui::SetMouseCursor(ImGuiMouseCursor_ResizeNS);
  }
  for (int i = 0; i < 4; i++) {
    for (int j = 0; j < 2; j++) {
      ImGui::GetWindowDrawList()->AddCircleFilled(ImVec2(grip.x + h * 0.55f + float(i) * h * 0.3f, grip.y + h * 0.15f + float(j) * h * 0.25f),
                                                  1.2f, ui_col(UiColor::GripDots));
    }
  }
  if (st.filter_open) {
    ImGui::SetNextItemWidth(list_w);
    ui_input_text_hint("##filter_text", "Filter by name", &st.filter);
  }

  ImGui::Spacing();
}

/* Relations' Keep Animation: off by default, kept while Open Animate is open (as Parent Bone's). */
static bool *relations_set_keep_flag()
{
  static bool keep = false;
  return &keep;
}

/* A pencil, for a button that opens something to edit (the app has no icon font). */
static void pencil_icon(ImDrawList *dl, ImVec2 center, float size, ImU32 color)
{
  /* Slanted up to the right: the body, a band at the top end, the tip at the bottom left. */
  const ImVec2 dir(0.7071f, -0.7071f), across(0.7071f, 0.7071f);
  const float half = size * 0.30f, len = size * 1.05f, tip = size * 0.42f;
  const auto at = [&](float along, float side) {
    return ImVec2(center.x + dir.x * along + across.x * side, center.y + dir.y * along + across.y * side);
  };
  const float back = len * 0.5f, front = -len * 0.5f + tip;
  dl->AddQuadFilled(at(back, -half), at(back, half), at(front, half), at(front, -half), color);
  dl->AddTriangleFilled(at(front, -half), at(front, half), at(-len * 0.5f, 0.0f), color);
  /* A gap between the band and the body, as a pencil's ferrule. */
  dl->AddLine(at(back - size * 0.22f, -half), at(back - size * 0.22f, half), ImGui::GetColorU32(ImGuiCol_Button),
              std::max(1.0f, size * 0.10f));
}

/* A bone's own action in a row (a knob's side, a way a bone turns): its name, and buttons. Empty, + makes one (and M
 * mirrors the other side's, where `mirror` is given); else the pencil opens it (pressed while it is open; again, back
 * to the mainline) and x deletes it. Nothing is picked from a list: the action is the bone's alone. */
static void own_action_row(Context &C, Layer &armature, const std::string &now, const char *field_tip,
                           const std::function<void()> &add, const char *add_tip, const std::function<void()> &mirror,
                           const char *mirror_tip, const std::function<void()> &let_go = {})
{
  const float h = ImGui::GetFrameHeight();
  const float spacing = ImGui::GetStyle().ItemSpacing.x;
  const int buttons = now.empty() ? (mirror ? 2 : 1) : 2;
  ImGui::SetNextItemWidth(-(h + spacing) * float(buttons));
  std::string shown = now;
  ui_input_text_hint("##action", "None", &shown, ImGuiInputTextFlags_ReadOnly);
  if (ImGui::IsItemHovered(ImGuiHoveredFlags_DelayNormal)) {
    ImGui::SetTooltip("%s", field_tip);
  }
  ImGui::SameLine();
  if (now.empty()) {
    if (ui_icon_button("+", "plus", h)) {
      add();
    }
    if (ImGui::IsItemHovered(ImGuiHoveredFlags_DelayNormal)) {
      ImGui::SetTooltip("%s", add_tip);
    }
    if (mirror) {
      ImGui::SameLine();
      if (ImGui::Button("M", ImVec2(h, 0))) {
        mirror();
      }
      if (ImGui::IsItemHovered(ImGuiHoveredFlags_DelayNormal)) {
        ImGui::SetTooltip("%s", mirror_tip);
      }
    }
    return;
  }
  const Document &doc = *C.document;
  const bool open = doc.action == now && doc.action_layer == armature.id;
  const ImVec2 at = ImGui::GetCursorScreenPos();
  if (open) {
    ImGui::PushStyleColor(ImGuiCol_Button, ImGui::GetStyleColorVec4(ImGuiCol_ButtonActive));
  }
  const bool clicked = ImGui::Button("##edit", ImVec2(h, h));
  if (open) {
    ImGui::PopStyleColor();
  }
  pencil_icon(ImGui::GetWindowDrawList(), ImVec2(at.x + h * 0.5f, at.y + h * 0.5f), h * 0.5f,
              open ? ui_col(UiColor::AccentButtonsOn) :
                     ImGui::GetColorU32(ImGuiCol_Text));
  if (clicked) {
    operator_call(C, "anim.action_set", {{"layer", std::to_string(armature.id)}, {"name", open ? std::string() : now}});
  }
  if (ImGui::IsItemHovered(ImGuiHoveredFlags_DelayNormal)) {
    if (open) {
      ImGui::SetTooltip("Editing %s: click to go back to the mainline", now.c_str());
    }
    else {
      ImGui::SetTooltip("Edit %s", now.c_str());
    }
  }
  ImGui::SameLine();
  if (ui_icon_button("x##delete", "remove", h, h)) {
    if (let_go) {
      let_go();
    }
    else {
      operator_call(C, "anim.action_delete", {{"layer", std::to_string(armature.id)}, {"name", now}});
    }
  }
  if (ImGui::IsItemHovered(ImGuiHoveredFlags_DelayNormal)) {
    if (let_go) {
      ImGui::SetTooltip("Let go of %s: it stays in the list, an ordinary action", now.c_str());
    }
    else {
      ImGui::SetTooltip("Delete %s and its keys", now.c_str());
    }
  }
}

/* A side of a 2 Axis Controller: its own action, made, edited and deleted here (own_action_row); Left and Right can be
 * made from each other. */
static void controller_side_row(Context &C, Layer &armature, const Bone &knob, int side)
{
  const std::string now = knob.controller_actions[side];
  const char *id = controller_side_id(side);
  ImGui::PushID(id);
  const bool can_mirror = (side == CONTROLLER_LEFT || side == CONTROLLER_RIGHT) && now.empty() &&
                          !knob.controller_actions[controller_side_opposite(side)].empty();
  own_action_row(
      C, armature, now, "The action the knob plays on this side",
      [&] { operator_call(C, "armature.controller_action_new", {{"side", id}}); },
      "Make a new action for this side and open it",
      can_mirror ? std::function<void()>([&] { operator_call(C, "armature.controller_mirror", {{"side", id}}); })
                 : std::function<void()>(),
      "Make this side from the other, as a mirrored action");
  ImGui::PopID();
}

std::string collection_row_change_text(Document &doc, Layer &armature, uint64_t id, bool assign)
{
  /* The operators work on the rig worked on (active_armature): a sub bone group whose bone is picked. */
  Layer *worked = armature_worked_on(doc, armature.id);
  int bones = 0, drawings = 0;
  collection_selected_change(doc, worked ? *worked : armature, id, assign, &bones, &drawings);
  return collection_change_text(bones, drawings);
}

/* What a chip's Assign Selected (`assign`) or Unassign Selected would change, as its menu shows it: in the Bone tab
 * (`armature`) the selected bones and the drawings shown with them (as the Collections list's rows), in the Layer tab
 * the layer and the picked layers. */
static std::string chip_change_text(Document &doc, Layer *armature, const Layer *layer, uint64_t id, bool assign)
{
  if (armature) {
    int bones = 0, drawings = 0;
    collection_selected_change(doc, *armature, id, assign, &bones, &drawings);
    return collection_change_text(bones, drawings);
  }
  return collection_layers_change_text(collection_layers_change(doc, layer ? layer->id : 0, id, assign));
}

/* How many layers and bones a collection holds, as its row says it ("4 layers · 6 bones"). */
static std::string collection_members_text(const Document &doc, uint64_t id, std::vector<uint64_t> *r_layers = nullptr)
{
  const auto has = [id](const std::vector<uint64_t> &ids) { return std::find(ids.begin(), ids.end(), id) != ids.end(); };
  int layers = 0, bones = 0;
  for (const Layer *l : document_layers_flat(doc)) {
    if (has(l->collections)) {
      layers++;
      if (r_layers) {
        r_layers->push_back(l->id);
      }
    }
    for (const Bone &b : l->bones) {
      bones += has(b.collections) ? 1 : 0;
    }
  }
  const auto count = [](int n, const char *one) { return std::to_string(n) + " " + one + (n == 1 ? "" : "s"); };
  if (layers && bones) {
    return count(layers, "layer") + " \xC2\xB7 " + count(bones, "bone");
  }
  return layers ? count(layers, "layer") : bones ? count(bones, "bone") : "empty";
}

/* A tag, the collection rows' icon. */
static void icon_collection_tag(ImDrawList *dl, ImVec2 c, float s, ImU32 col)
{
  const ImVec2 tag[5] = {ImVec2(c.x - s, c.y - s), ImVec2(c.x, c.y - s), ImVec2(c.x + s, c.y), ImVec2(c.x, c.y + s),
                         ImVec2(c.x - s, c.y)};
  dl->AddPolyline(tag, 5, col, ImDrawFlags_Closed, 1.2f);
  dl->AddCircleFilled(ImVec2(c.x - s * 0.45f, c.y - s * 0.45f), std::max(1.0f, s * 0.18f), col);
}

/* A bone's or layer's Collections: Add to Collection on top (a searchable
 * list of the others, or a new one), then the collections it is in, one row each with its name in full, how many
 * layers and bones it holds and an x that takes it out, in a list a grip under it makes taller or shorter. Alt with
 * Add or x: every selected bone (or picked layer) too. `op` puts it in or takes it out, given `args` and
 * `collection`, `on` and `all`. A row hovered outlines its layers in the viewport; double-click (or F2) renames it;
 * right-click for Select Its Members, Rename, Assign Selected, Unassign Selected and Unassign All: `armature` in the
 * Bone tab, `layer` in the Layer tab. */
static void collection_chips(Context &C, const std::vector<uint64_t> &ids, const char *op, const OpArgs &args,
                             const char *alt_what, Layer *armature, const Layer *layer)
{
  Document &doc = *C.document;
  const ImGuiStyle &style = ImGui::GetStyle();
  const float h = ImGui::GetFrameHeight();
  const float avail = ImGui::GetContentRegionAvail().x;
  ImDrawList *dl = ImGui::GetWindowDrawList();
  const ImU32 text = ImGui::GetColorU32(ImGuiCol_Text), dim = ImGui::GetColorU32(ImGuiCol_TextDisabled);
  /* The list's height in rows and the row being renamed, per tab (Bone, Layer), kept while Open Animate runs. */
  struct ListState {
    float rows = 4.0f;
    uint64_t renaming = 0;
    std::string typed;
  };
  static ListState states[2];
  ListState &st = states[armature ? 0 : 1];

  /* Add to Collection: the whole width, a + before, the dropdown's arrow after. */
  {
    const ImVec2 at = ImGui::GetCursorScreenPos();
    if (ImGui::InvisibleButton("##collection_add", ImVec2(avail, h))) {
      ui_dropdown_open("##collection_chip_add");
    }
    const bool hovered = ImGui::IsItemHovered();
    if (ImGui::IsItemHovered(ImGuiHoveredFlags_DelayNormal)) {
      ImGui::SetTooltip("Put it in a collection, or a new one (Alt: %s too)", alt_what);
    }
    dl->AddRectFilled(at, ImVec2(at.x + avail, at.y + h),
                      ImGui::GetColorU32(ImGui::IsPopupOpen("##collection_chip_add") ? ImGuiCol_ButtonActive
                                         : hovered                                  ? ImGuiCol_ButtonHovered
                                                                                    : ImGuiCol_Button),
                      style.FrameRounding);
    const float pad = style.FramePadding.x;
    const ImVec2 pc(at.x + pad + h * 0.25f, at.y + h * 0.5f);
    const float r = h * 0.2f;
    dl->AddLine(ImVec2(pc.x - r, pc.y), ImVec2(pc.x + r, pc.y), text, 1.4f);
    dl->AddLine(ImVec2(pc.x, pc.y - r), ImVec2(pc.x, pc.y + r), text, 1.4f);
    dl->AddText(ImVec2(pc.x + r + pad, at.y + (h - ImGui::GetTextLineHeight()) * 0.5f), text, "Add to Collection");
    ImGui::RenderArrow(dl, ImVec2(at.x + avail - pad - h * 0.45f, at.y + h * 0.28f), text, ImGuiDir_Down, 0.7f);
  }
  if (ImGui::BeginPopup("##collection_chip_add")) {
    ui_popup_is_menu();
    std::string name;
    bool fresh = false;
    if (ui_collection_list(doc, "chip",
                           [&](const Collection &c) { return std::find(ids.begin(), ids.end(), c.id) == ids.end(); },
                           nullptr, "New Collection", name, fresh))
    {
      OpArgs put = args;
      put["collection"] = fresh ? collection_unique_name(doc, name) : name;
      put["on"] = "1";
      put["all"] = ImGui::GetIO().KeyAlt ? "1" : "0";
      operator_call(C, op, put);
    }
    ImGui::EndPopup();
  }

  /* The list. */
  const float row_h = ImGui::GetTextLineHeightWithSpacing() + 2.0f;
  const float bar_h = h * 0.6f;
  ImGui::Dummy(ImVec2(0.0f, 2.0f));
  const ImVec2 box_min = ImGui::GetCursorScreenPos();
  const ImVec2 box_max(box_min.x + avail, box_min.y + st.rows * row_h + 4.0f + bar_h);
  dl->AddRectFilled(box_min, box_max, ui_col(UiColor::ListBack), 4.0f);
  dl->AddRect(box_min, box_max, ui_col(UiColor::BoxInset), 4.0f);

  std::string take_off, menu_op, rename_to, rename_from;
  bool take_all = false;
  OpArgs menu_args;
  ImGui::PushStyleColor(ImGuiCol_ChildBg, IM_COL32(0, 0, 0, 0));
  if (ImGui::BeginChild("##collection_rows", ImVec2(avail, st.rows * row_h + 4.0f), ImGuiChildFlags_None)) {
    ImDrawList *list_dl = ImGui::GetWindowDrawList();
    ImGui::PushStyleVar(ImGuiStyleVar_ItemSpacing, ImVec2(style.ItemSpacing.x, 2.0f));
    ImGui::SetCursorPos(ImVec2(4.0f, 4.0f));
    ImGui::Dummy(ImVec2(0.0f, 0.0f));
    int shown = 0;
    for (const uint64_t id : ids) {
      const Collection *found = collection_find(doc, id);
      if (!found) {
        continue;
      }
      const Collection &c = *found;
      shown++;
      ImGui::PushID(int(c.id));
      ImGui::SetCursorPosX(4.0f);
      const ImVec2 r0 = ImGui::GetCursorScreenPos();
      const float row_w = ImGui::GetContentRegionAvail().x - 4.0f;
      const float icon = row_h * 0.3f;
      const ImVec2 icon_c(r0.x + row_h * 0.5f, r0.y + (row_h - 2.0f) * 0.5f);
      if (st.renaming == c.id) {
        ImGui::SetCursorScreenPos(ImVec2(r0.x + row_h, r0.y));
        ImGui::SetNextItemWidth(row_w - row_h);
        if (!ImGui::IsAnyItemActive()) {
          ImGui::SetKeyboardFocusHere();
        }
        ui_input_text("##rename", &st.typed, ImGuiInputTextFlags_AutoSelectAll);
        if (ImGui::IsItemDeactivated()) {
          if (!ImGui::IsKeyPressed(ImGuiKey_Escape) && st.typed != c.name) {
            rename_from = c.name;
            rename_to = st.typed;
          }
          st.renaming = 0;
        }
        icon_collection_tag(list_dl, icon_c, icon, dim);
        ImGui::PopID();
        continue;
      }
      /* Every other row a shade lighter, so a row's name, count and x read as one line. */
      if (shown % 2 == 0) {
        list_dl->AddRectFilled(ImVec2(r0.x, r0.y), ImVec2(r0.x + row_w, r0.y + row_h - 2.0f), ui_col(UiColor::ListRowSpot),
                               3.0f);
      }
      std::vector<uint64_t> member_layers;
      const std::string members = collection_members_text(doc, c.id, &member_layers);
      ImGui::PushStyleColor(ImGuiCol_Header, ui_col(UiColor::ListRowPicked));
      ImGui::PushStyleColor(ImGuiCol_HeaderHovered, ui_col(UiColor::ListRowPicked));
      const bool clicked = ImGui::Selectable("##row", false,
                                             ImGuiSelectableFlags_AllowDoubleClick | ImGuiSelectableFlags_AllowOverlap,
                                             ImVec2(row_w, row_h - 2.0f));
      ImGui::PopStyleColor(2);
      const bool row_hovered = ImGui::IsItemHovered();
      const bool row_tip = ImGui::IsItemHovered(ImGuiHoveredFlags_DelayNormal);
      const bool start_rename = (clicked && ImGui::IsMouseDoubleClicked(ImGuiMouseButton_Left)) ||
                                (row_hovered && ImGui::IsKeyPressed(ImGuiKey_F2, false));
      if (row_hovered) {
        /* Its layers outlined in the viewport, as a mask's are. */
        C.wm->mask_hover = member_layers;
        C.wm->mask_hover_plain = true;
      }
      if (ImGui::BeginPopupContextItem("##row_menu")) {
        ImGui::TextDisabled("%s", c.name.c_str());
        ImGui::Separator();
        if (ImGui::MenuItem("Select Its Members", nullptr, false, members != "empty")) {
          menu_op = "layer.collection_select";
          menu_args = {{"collection", c.name}};
        }
        if (ImGui::IsItemHovered(ImGuiHoveredFlags_DelayNormal | ImGuiHoveredFlags_AllowWhenDisabled)) {
          ImGui::SetTooltip("Select its bones and layers, replacing the selection");
        }
        if (ImGui::MenuItem("Rename", "F2")) {
          st.renaming = c.id;
          st.typed = c.name;
        }
        ImGui::Separator();
        for (const bool assign : {true, false}) {
          const std::string count = chip_change_text(doc, armature, layer, c.id, assign);
          if (ImGui::MenuItem(assign ? "Assign Selected" : "Unassign Selected", count.c_str(), false, !count.empty())) {
            if (armature) {
              menu_op = assign ? "armature.collection_assign" : "armature.collection_unassign";
              menu_args = {{"collection", c.name}};
            }
            else {
              menu_op = op;
              menu_args = args;
              menu_args["collection"] = c.name;
              menu_args["on"] = assign ? "1" : "0";
              menu_args["all"] = "1";
            }
          }
          if (ImGui::IsItemHovered(ImGuiHoveredFlags_DelayNormal | ImGuiHoveredFlags_AllowWhenDisabled)) {
            const std::string what = armature ? "the selection"
                                              : "this layer and the layers picked in the Layers editor";
            const std::string tip = count.empty() ? (assign ? "Nothing selected is outside " : "Nothing selected is in ") + c.name
                                    : assign      ? "Put " + what + " in " + c.name
                                                  : "Take " + what + " out of " + c.name;
            ImGui::SetTooltip("%s", tip.c_str());
          }
        }
        if (ImGui::MenuItem("Unassign All")) {
          menu_op = "armature.collection_unassign_all";
          menu_args = {{"collection", c.name}};
        }
        if (ImGui::IsItemHovered(ImGuiHoveredFlags_DelayNormal)) {
          ImGui::SetTooltip("Take every bone and layer out of it");
        }
        ImGui::EndPopup();
      }
      if (start_rename) {
        st.renaming = c.id;
        st.typed = c.name;
      }
      /* The x, at the row's right. */
      const float x_w = row_h - 2.0f;
      const ImVec2 x_at(r0.x + row_w - x_w, r0.y);
      ImGui::SetCursorScreenPos(x_at);
      if (ImGui::InvisibleButton("##x", ImVec2(x_w, x_w))) {
        take_off = c.name;
        take_all = ImGui::GetIO().KeyAlt;
      }
      const bool x_hovered = ImGui::IsItemHovered();
      if (x_hovered) {
        list_dl->AddRectFilled(x_at, ImVec2(x_at.x + x_w, x_at.y + x_w), ui_col(UiColor::ListRemove), 3.0f);
        if (ImGui::IsItemHovered(ImGuiHoveredFlags_DelayNormal)) {
          ImGui::SetTooltip("Take it out of %s (Alt: %s too)", c.name.c_str(), alt_what);
        }
      }
      else if (row_tip) {
        ImGui::SetTooltip("%s: %s. Double-click to rename it, right-click for more", c.name.c_str(), members.c_str());
      }
      const ImVec2 xc(x_at.x + x_w * 0.5f, x_at.y + x_w * 0.5f);
      const float r = x_w * 0.17f;
      const ImU32 xcol = x_hovered ? text : dim;
      list_dl->AddLine(ImVec2(xc.x - r, xc.y - r), ImVec2(xc.x + r, xc.y + r), xcol, 1.4f);
      list_dl->AddLine(ImVec2(xc.x - r, xc.y + r), ImVec2(xc.x + r, xc.y - r), xcol, 1.4f);
      /* The tag, the name, and the count right-aligned before the x (left out when the name needs the room). */
      icon_collection_tag(list_dl, icon_c, icon, row_hovered ? text : dim);
      const float name_x = r0.x + row_h + 2.0f, text_y = r0.y + (row_h - 2.0f - ImGui::GetTextLineHeight()) * 0.5f;
      const float count_w = ImGui::CalcTextSize(members.c_str()).x;
      const float name_w = ImGui::CalcTextSize(c.name.c_str()).x;
      const float count_x = x_at.x - style.ItemSpacing.x - count_w;
      const bool count_fits = name_x + name_w + style.ItemSpacing.x * 2.0f <= count_x;
      if (count_fits) {
        list_dl->AddText(ImVec2(count_x, text_y), dim, members.c_str());
      }
      list_dl->PushClipRect(ImVec2(name_x, r0.y), ImVec2(x_at.x - 2.0f, r0.y + row_h), true);
      list_dl->AddText(ImVec2(name_x, text_y), text, c.name.c_str());
      list_dl->PopClipRect();
      /* The next row under this one (the Dummy's spacing makes up the 2 pixels). */
      ImGui::SetCursorScreenPos(ImVec2(r0.x, r0.y + row_h - 2.0f));
      ImGui::Dummy(ImVec2(0.0f, 0.0f));
      ImGui::PopID();
    }
    if (!shown) {
      ImGui::SetCursorPosX(10.0f);
      ImGui::TextDisabled("In no collection");
    }
    ImGui::PopStyleVar();
  }
  ImGui::EndChild();
  ImGui::PopStyleColor();

  /* Under the list, the grip that makes it taller or shorter, as the Point Groups list's. */
  const ImVec2 bar = ImGui::GetCursorScreenPos();
  ImGui::SetCursorScreenPos(ImVec2(bar.x + avail * 0.5f - h * 0.5f, bar.y));
  ImGui::InvisibleButton("##collection_grip", ImVec2(h, bar_h));
  const bool grip = ImGui::IsItemHovered() || ImGui::IsItemActive();
  if (ImGui::IsItemActive()) {
    st.rows = std::clamp(st.rows + ImGui::GetIO().MouseDelta.y / row_h, 1.0f, 30.0f);
  }
  if (grip) {
    ImGui::SetMouseCursor(ImGuiMouseCursor_ResizeNS);
  }
  for (int k = 0; k < 3; k++) {
    for (int r = 0; r < 2; r++) {
      dl->AddCircleFilled(ImVec2(bar.x + avail * 0.5f - h * 0.18f + k * h * 0.18f, bar.y + bar_h * 0.3f + r * h * 0.16f),
                          1.1f, ui_col(grip ? UiColor::GripHover : UiColor::Grip));
    }
  }
  ImGui::SetCursorScreenPos(ImVec2(box_min.x, box_max.y));
  ImGui::Dummy(ImVec2(avail, 0.0f));

  if (!rename_to.empty()) {
    operator_call(C, "layer.collection_rename", {{"collection", rename_from}, {"name", rename_to}});
  }
  if (!menu_op.empty()) {
    operator_call(C, menu_op, menu_args);
  }
  if (!take_off.empty()) {
    OpArgs off = args;
    off["collection"] = take_off;
    off["on"] = "0";
    off["all"] = take_all ? "1" : "0";
    operator_call(C, op, off);
  }
}

/* The Bone tab's Collections: the active bone's. A box of its own, not a panel's two columns, so the chips
 * have its whole width. */
static void bone_collections_chips_panel(Context &C, Layer &armature)
{
  const Bone *active = bone_find(armature, armature.active_bone);
  if (!active || !ui_collapsing_header("Collections", true)) {
    return;
  }
  const std::vector<uint64_t> ids = active->collections;
  collection_chips(C, ids, "armature.bone_collection_link",
                   {{"armature", std::to_string(armature.id)}, {"bone", active->name}}, "every selected bone",
                   &armature, nullptr);
}

/* The Layer tab's Collections: the active layer's. */
static void layer_collections_chips_panel(Context &C, Layer &layer)
{
  if (!ui_collapsing_header("Collections", true)) {
    return;
  }
  const std::vector<uint64_t> ids = layer.collections;
  collection_chips(C, ids, "layer.collection_link", {{"layer", std::to_string(layer.id)}}, "every picked layer",
                   nullptr, &layer);
}

/* The bone's Relations, for the active bone: its parent (a searchable list and an eyedropper; on the
 * setup frame), Connected, Local Location, Inherit Rotation and Inherit Scale (with Keep Animation). */
static void bone_relations_panel(Context &C, Layer &armature)
{
  Document &doc = *C.document;
  Bone *active = bone_find(armature, armature.active_bone);
  if (!active || !ui_panel_begin("Relations")) {
    return;
  }
  const bool setup = doc.frame_current == 0;
  const std::string bone_name = active->name;
  const auto relations_set = [&](const char *key, const std::string &value) {
    OpArgs args{{"bone", bone_name}, {key, value}};
    if (std::string(key) == "inherit_rotation" || std::string(key) == "inherit_scale") {
      args["keep_animation"] = *relations_set_keep_flag() ? "1" : "0";
    }
    operator_call(C, "armature.bone_relations_set", args);
    return relations_set_keep_flag();
  };

  /* Parent: hanging it from another bone keeps it where it is. */
  const Bone *parent = bone_find(armature, active->parent);
  const Layer *outer = active->outer_bone != 0 ? layer_find(doc, active->outer_layer) : nullptr;
  const Bone *outer_parent = outer ? bone_find(*outer, active->outer_bone) : nullptr;
  const std::string parent_shown = outer_parent ? outer->name + ": " + outer_parent->name
                                   : parent     ? parent->name
                                                : std::string("None");
  /* A controller's parent carries its box. */
  ui_row_label(bone_is_controller(*active) ? "Box Parent" : "Parent");
  ImGui::BeginDisabled(!setup);
  ImGui::SetNextItemWidth(ImGui::GetContentRegionAvail().x - ImGui::GetFrameHeight() - 2.0f);
  if (ImGui::BeginCombo("##bone_parent", parent_shown.c_str(), ImGuiComboFlags_HeightLarge)) {
    static std::string search;
    if (ImGui::IsWindowAppearing()) {
      search.clear();
      ImGui::SetKeyboardFocusHere();
    }
    ImGui::SetNextItemWidth(-1);
    const bool entered = ui_input_text_hint("##search", "Search bones", &search, ImGuiInputTextFlags_EnterReturnsTrue);
    std::string needle = search;
    std::transform(needle.begin(), needle.end(), needle.begin(), [](unsigned char ch) { return char(std::tolower(ch)); });
    const auto matches = [&](const std::string &name) {
      std::string lower = name;
      std::transform(lower.begin(), lower.end(), lower.begin(), [](unsigned char ch) { return char(std::tolower(ch)); });
      return lower.find(needle) != std::string::npos;
    };
    if (needle.empty() && ImGui::Selectable("None", parent == nullptr && outer_parent == nullptr)) {
      operator_call(C, "armature.bone_parent_set", {{"bone", bone_name}, {"parent", ""}});
    }
    const Bone *first = nullptr;
    for (const Bone &b : armature.bones) {
      /* Not itself, nor anything hanging from it. */
      if (bone_is_descendant(armature, b.id, active->id) || !matches(b.name)) {
        continue;
      }
      first = first ? first : &b;
      if (ImGui::Selectable(b.name.c_str(), parent && parent->id == b.id)) {
        operator_call(C, "armature.bone_parent_set", {{"bone", bone_name}, {"parent", b.name}});
      }
    }
    /* The bone layers around this one, each under its name. */
    bool any_around = false;
    for (const Layer *up = layer_parent(doc, armature.id); up; up = layer_parent(doc, up->id)) {
      if (!up->is_bone_layer()) {
        continue;
      }
      bool heading = false;
      ImGui::PushID(int(up->id));
      for (const Bone &b : up->bones) {
        if (!matches(b.name)) {
          continue;
        }
        if (!heading) {
          ImGui::SeparatorText(up->name.c_str());
          heading = any_around = true;
        }
        if (ImGui::Selectable(b.name.c_str(), outer_parent && outer->id == up->id && outer_parent->id == b.id)) {
          operator_call(C, "armature.bone_parent_set",
                        {{"bone", bone_name}, {"parent", b.name}, {"parent_layer", std::to_string(up->id)}});
        }
      }
      ImGui::PopID();
    }
    if (!first && !any_around && !needle.empty()) {
      ImGui::TextDisabled("No bone named like that");
    }
    if (entered && first) {
      operator_call(C, "armature.bone_parent_set", {{"bone", bone_name}, {"parent", first->name}});
      ImGui::CloseCurrentPopup();
    }
    ImGui::EndCombo();
  }
  if (ImGui::IsItemHovered(ImGuiHoveredFlags_DelayNormal | ImGuiHoveredFlags_AllowWhenDisabled)) {
    ImGui::SetTooltip(setup ? "The bone this one hangs from. It stays where it is, set here or as that bone is moved in Edit"
                            : setup_only_text(*C.document, "change the parent").c_str());
  }
  ImGui::SameLine(0, 2);
  const uint64_t rig_id = armature.id, own = active->id;
  if (ui_pick_button("##pick_parent", "Eyedropper: click the parent bone in the viewport",
                     ui_bone_eyedropper_armature() == rig_id))
  {
    ui_bone_eyedropper_start(
        rig_id,
        [rig_id, own](Context &C, uint64_t picked) {
          Layer *rig = layer_find(*C.document, rig_id);
          const Bone *b = rig ? bone_find(*rig, own) : nullptr;
          const Bone *up = rig ? bone_find(*rig, picked) : nullptr;
          if (!b || !up) {
            return true;
          }
          if (bone_is_descendant(*rig, up->id, b->id)) {
            return false;
          }
          operator_call(C, "armature.bone_parent_set", {{"bone", b->name}, {"parent", up->name}});
          return true;
        },
        [] { return std::string("Click the parent bone"); });
  }
  ImGui::EndDisabled();
  active = bone_find(armature, own);
  if (!active) {
    ui_panel_end();
    return;
  }
  parent = bone_find(armature, active->parent);

  ui_checks_row();
  ImGui::BeginDisabled(!setup || !parent);
  bool connected = active->connected;
  if (ui_checkbox("Connected", &connected)) {
    relations_set("connected", connected ? "1" : "0");
  }
  if (ImGui::IsItemHovered(ImGuiHoveredFlags_DelayNormal | ImGuiHoveredFlags_AllowWhenDisabled)) {
    ImGui::SetTooltip(!parent  ? "Connected needs a parent"
                      : !setup ? setup_only_text(*C.document, "connect it").c_str()
                               : "Its head sits on the parent's tail and moves with it");
  }
  ImGui::EndDisabled();

  /* A 2 Axis Controller's knob: riding the box, or independent, keeping its place or riding its Knob Parent. */
  if (bone_is_controller(*active)) {
    active = bone_find(armature, own);
    ui_group_gap();
    ui_checks_row();
    ImGui::BeginDisabled(!setup);
    bool independent = active->controller_knob_independent;
    if (ui_checkbox("Knob Is Independent", &independent)) {
      relations_set("knob_independent", independent ? "1" : "0");
    }
    if (ImGui::IsItemHovered(ImGuiHoveredFlags_DelayNormal | ImGuiHoveredFlags_AllowWhenDisabled)) {
      ImGui::SetTooltip(!setup ? setup_only_text(*C.document, "change it").c_str()
                               : "What carries the box; the knob stays put or rides its Knob Parent");
    }
    ImGui::EndDisabled();
    active = bone_find(armature, own);
    if (active && active->controller_knob_independent) {
      const Bone *knob_parent = bone_find(armature, active->controller_knob_parent);
      ui_row_label("Knob Parent");
      ImGui::BeginDisabled(!setup);
      ImGui::SetNextItemWidth(ImGui::GetContentRegionAvail().x - ImGui::GetFrameHeight() - 2.0f);
      if (ImGui::BeginCombo("##knob_parent", knob_parent ? knob_parent->name.c_str() : "None", ImGuiComboFlags_HeightLarge)) {
        static std::string search;
        if (ImGui::IsWindowAppearing()) {
          search.clear();
          ImGui::SetKeyboardFocusHere();
        }
        ImGui::SetNextItemWidth(-1);
        const bool entered = ui_input_text_hint("##search", "Search bones", &search, ImGuiInputTextFlags_EnterReturnsTrue);
        std::string needle = search;
        std::transform(needle.begin(), needle.end(), needle.begin(), [](unsigned char ch) { return char(std::tolower(ch)); });
        if (needle.empty() && ImGui::Selectable("None", knob_parent == nullptr)) {
          relations_set("knob_parent", "");
        }
        const Bone *first = nullptr;
        for (const Bone &b : armature.bones) {
          std::string lower = b.name;
          std::transform(lower.begin(), lower.end(), lower.begin(), [](unsigned char ch) { return char(std::tolower(ch)); });
          /* Not itself, nor anything hanging from it. */
          if (b.id == own || bone_is_descendant(armature, b.id, own) || lower.find(needle) == std::string::npos) {
            continue;
          }
          first = first ? first : &b;
          if (ImGui::Selectable(b.name.c_str(), knob_parent && knob_parent->id == b.id)) {
            relations_set("knob_parent", b.name);
          }
        }
        if (entered && first) {
          relations_set("knob_parent", first->name);
          ImGui::CloseCurrentPopup();
        }
        ImGui::EndCombo();
      }
      if (ImGui::IsItemHovered(ImGuiHoveredFlags_DelayNormal | ImGuiHoveredFlags_AllowWhenDisabled)) {
        ImGui::SetTooltip(!setup ? setup_only_text(*C.document, "change it").c_str()
                                 : "What carries the knob; None keeps it in place");
      }
      ImGui::SameLine(0, 2);
      if (ui_pick_button("##pick_knob_parent", "Eyedropper: click the Knob Parent in the viewport",
                         ui_bone_eyedropper_armature() == rig_id))
      {
        ui_bone_eyedropper_start(
            rig_id,
            [rig_id, own](Context &C, uint64_t picked) {
              Layer *rig = layer_find(*C.document, rig_id);
              const Bone *b = rig ? bone_find(*rig, own) : nullptr;
              const Bone *up = rig ? bone_find(*rig, picked) : nullptr;
              if (!b || !up) {
                return true;
              }
              if (up->id == b->id || bone_is_descendant(*rig, up->id, b->id)) {
                return false;
              }
              operator_call(C, "armature.bone_relations_set", {{"bone", b->name}, {"knob_parent", up->name}});
              return true;
            },
            [] { return std::string("Click the Knob Parent"); });
      }
      ImGui::EndDisabled();
    }
    active = bone_find(armature, own);
    if (!active) {
      ui_panel_end();
      return;
    }
  }

  ui_group_gap();
  /* Under a 2 Axis Controller, one of a bone layer around it too: from its knob (moving and turning with it), or riding
   * the box. */
  active = bone_find(armature, own);
  const Layer *around = active->outer_bone != 0 ? layer_find(*C.document, active->outer_layer) : nullptr;
  const Bone *hung = around ? bone_find(*around, active->outer_bone) : parent;
  if (hung && bone_is_controller(*hung)) {
    ui_checks_row();
    bool follow = active->follow_knob;
    if (ui_checkbox("Follow Knob", &follow)) {
      relations_set("follow_knob", follow ? "1" : "0");
    }
    if (ImGui::IsItemHovered(ImGuiHoveredFlags_DelayNormal)) {
      ImGui::SetTooltip("Hang from the controller's knob; off, from its box");
    }
  }

  /* Its parent stretched (Alt, or scaled along its length): it keeps its distance from the parent's nearer end. */
  active = bone_find(armature, own);
  if (parent && !bone_is_controller(*parent)) {
    ui_checks_row();
    const bool spreads = active->inherit_scale == InheritScale::Stretch;
    ImGui::BeginDisabled(spreads);
    bool keep_end = active->keep_end_distance;
    if (ui_checkbox("Keep End Distance", &keep_end)) {
      relations_set("keep_end_distance", keep_end ? "1" : "0");
    }
    if (ImGui::IsItemHovered(ImGuiHoveredFlags_DelayNormal | ImGuiHoveredFlags_AllowWhenDisabled)) {
      ImGui::SetTooltip("%s", spreads ? "Spreads with the parent: Inherit Scale is Squash & Stretch" :
                                        "Keep its distance from the parent's nearer end as it stretches");
    }
    ImGui::EndDisabled();
  }

  active = bone_find(armature, own);
  ui_checks_row();
  bool local_location = active->local_location;
  if (ui_checkbox("Local Location", &local_location)) {
    relations_set("local_location", local_location ? "1" : "0");
  }
  if (ImGui::IsItemHovered(ImGuiHoveredFlags_DelayNormal)) {
    ImGui::SetTooltip("Show its Transform along the bone's own axes; off, its parent's");
  }

  active = bone_find(armature, own);
  ui_checks_row();
  ImGui::BeginDisabled(!parent);
  bool inherit_rotation = active->inherit_rotation;
  bool *keep = nullptr;
  if (ui_checkbox("Inherit Rotation", &inherit_rotation)) {
    keep = relations_set("inherit_rotation", inherit_rotation ? "1" : "0");
  }
  if (ImGui::IsItemHovered(ImGuiHoveredFlags_DelayNormal | ImGuiHoveredFlags_AllowWhenDisabled)) {
    ImGui::SetTooltip("Turn with its parent; off, keep its own angle");
  }
  active = bone_find(armature, own);
  ui_row_label("Inherit Scale");
  const char *scales[] = {"Full", "Squash & Stretch", "Uniform", "None"};
  const char *scale_ids[] = {"FULL", "STRETCH", "UNIFORM", "NONE"};
  const int scale = int(active->inherit_scale);
  if (ImGui::BeginCombo("##inherit_scale", scales[scale])) {
    for (int k = 0; k < 4; k++) {
      if (ImGui::Selectable(scales[k], k == scale) && k != scale) {
        keep = relations_set("inherit_scale", scale_ids[k]);
      }
    }
    ImGui::EndCombo();
  }
  if (ImGui::IsItemHovered(ImGuiHoveredFlags_DelayNormal | ImGuiHoveredFlags_AllowWhenDisabled)) {
    ImGui::SetTooltip("How much of its parent's scale it takes:\nFull: its change in size, never squashed or skewed (arms and legs)\n"
                      "Squash & Stretch: squashed and stretched with it (a face on a head)\nUniform: only its overall size\nNone");
  }
  ImGui::EndDisabled();
  (void)keep;
  /* Keep Animation for the two above: off by default, kept while Open Animate is open. */
  bool *keep_animation = relations_set_keep_flag();
  ui_checks_row();
  ImGui::BeginDisabled(!parent);
  ui_checkbox("Keep Animation##relations", keep_animation);
  if (ImGui::IsItemHovered(ImGuiHoveredFlags_DelayNormal | ImGuiHoveredFlags_AllowWhenDisabled)) {
    ImGui::SetTooltip("Changing Inherit Rotation or Scale keeps keyed frames looking the same");
  }
  ImGui::EndDisabled();

  /* In a child of a switch: the bone it stands in for in another child (a bone swap,
   * anim/bone_family.hh), which carries the selection across a pick and guides Match Pose. */
  if (Layer *sw = switch_of(doc, armature.id); sw && switch_child_holding(doc, *sw, armature.id)) {
    active = bone_find(armature, own);
    const Layer *own_child = switch_child_holding(doc, *sw, armature.id);
    const Layer *swap_layer = active->swap_layer ? layer_find(doc, active->swap_layer) : nullptr;
    const Bone *swap_bone = swap_layer ? bone_find(*swap_layer, active->swap_bone) : nullptr;
    const std::string now = swap_bone ? swap_layer->name + ": " + swap_bone->name : "None";
    ui_group_gap();
    ui_row_label("Stands In For");
    std::string pick_layer, pick_bone;
    bool picked = false;
    if (ImGui::BeginCombo("##stands_in_for", now.c_str(), ImGuiComboFlags_HeightLarge)) {
      if (ImGui::Selectable("None", !swap_bone)) {
        picked = true;
      }
      for (Layer &child : sw->children) {
        Layer *other = &child == own_child ? nullptr : switch_child_armature(child);
        if (!other || other->id == armature.id) {
          continue;
        }
        for (const Bone &b : other->bones) {
          const std::string item = other->name + ": " + b.name;
          if (ImGui::Selectable(item.c_str(), swap_bone && swap_layer->id == other->id && swap_bone->id == b.id)) {
            picked = true;
            pick_layer = std::to_string(other->id);
            pick_bone = b.name;
          }
        }
      }
      ImGui::EndCombo();
    }
    if (ImGui::IsItemHovered(ImGuiHoveredFlags_DelayNormal)) {
      ImGui::SetTooltip("Its counterpart in another of the switch's drawings (poses aren't shared)");
    }
    if (picked) {
      operator_call(C, "armature.bone_swap_set", {{"bone", bone_name}, {"layer", pick_layer}, {"target", pick_bone}});
    }
    if (swap_bone) {
      ui_row_label("");
      if (ImGui::Button("Link All Channels")) {
        operator_call(C, "armature.bone_link_all", {{"bone", bone_name}});
      }
      if (ImGui::IsItemHovered(ImGuiHoveredFlags_DelayNormal)) {
        ImGui::SetTooltip("Share keys with the bone it stands in for, both ways");
      }
    }
  }

  ui_panel_end();
}

/* "turn_r 30 · look_up 10": where a knob place is, as it is kept (each side's action and its frame); "rest" at rest. */
static std::string controller_place_label(const Bone &knob, float2 at)
{
  std::string label;
  for (const int axis : {0, 1}) {
    const float v = axis == 0 ? at.x : at.y;
    if (std::fabs(v) < 1e-3f) {
      continue;
    }
    const int side = axis * 2 + (v > 0.0f ? 0 : 1);
    const std::string &action = knob.controller_actions[side];
    label += (label.empty() ? "" : " \xC2\xB7 ") + (action.empty() ? std::string(controller_side_name(side)) : action) +
             " " + action_frame_text(controller_side_frame(knob, side, std::fabs(v)));
  }
  return label.empty() ? "rest" : label;
}

/* A 2 Axis Controller's spots (the Bone Actions tab): its box drawn small, a square at each spot, a violet dot at each fix
 * pose and a cross where the knob is. Click a square to put the knob there (Shift: keyed held there); click or drag
 * elsewhere to move the knob (Ctrl: onto the nearest spot). Hover a square for its
 * name and a picture of its pose, the viewport showing it; right-click for Move Here, Fix This Pose Here, Rename and
 * Delete. Beside the box: + saves where the knob is, - removes the spot the knob is on, the menu's Add Corners. Under
 * it, the spot the knob is on (its name, to rename it) or where the knob is. */
static void controller_spots_panel_body(Context &C, Layer &armature, const Bone &knob);

/* The UI frame the spots were last drawn in, and whether one of them is shown in the viewports. */
static int g_spots_drawn = -1;
static bool g_spots_previewing = false;

void controller_spots_preview_check()
{
  if (g_spots_previewing && g_spots_drawn != ImGui::GetFrameCount()) {
    controller_preview_clear();
    g_spots_previewing = false;
  }
}

static void controller_spots_panel(Context &C, Layer &armature, const Bone &knob)
{
  if (!ui_collapsing_header("Spots", true)) {
    controller_preview_clear();
    return;
  }
  ImGui::PushID("##controller_spots_panel");
  g_spots_drawn = ImGui::GetFrameCount();
  controller_spots_panel_body(C, armature, knob);
  ImGui::PopID();
}

static void controller_spots_panel_body(Context &C, Layer &armature, const Bone &knob_in)
{
  Document &doc = *C.document;
  const ImGuiStyle &style = ImGui::GetStyle();
  const ImGuiIO &io = ImGui::GetIO();
  const float h = ImGui::GetFrameHeight(), font = ImGui::GetFontSize();
  const uint64_t knob_id = knob_in.id;
  const auto tip = [](const char *text) {
    if (ImGui::IsItemHovered(ImGuiHoveredFlags_DelayNormal | ImGuiHoveredFlags_AllowWhenDisabled)) {
      ImGui::SetTooltip("%s", text);
    }
  };
  const OpArgs::value_type bone_arg = {"bone", knob_in.name};
  struct SpotsState {
    std::string hovering;
    double hover_since = 0.0;
    bool dragging = false;
    /* The bones as the drag began. */
    std::vector<Bone> was;
    /* The spot a right-click menu is for, and Move Here asking about the fix pose on it. */
    std::string menu, moving;
    std::string rename_text;
    std::string name_text, name_of;
    bool editing_name = false;
  };
  static std::map<std::pair<uint64_t, uint64_t>, SpotsState> states;
  SpotsState &st = states[{armature.id, knob_id}];
  const bool can_move = doc.frame_current != 0 && !(!doc.action.empty() && doc.action_layer == armature.id &&
                                                    action_adds(armature, doc.action));
  const std::vector<ControllerSpot> spots = knob_in.controller_spots;
  const float2 knob_at = controller_knob_shown(doc, armature, knob_in);
  /* The spot the knob is on, if any. */
  std::string on;
  for (const ControllerSpot &spot : spots) {
    if (std::fabs(spot.at.x - knob_at.x) < 0.05f && std::fabs(spot.at.y - knob_at.y) < 0.05f) {
      on = spot.name;
      break;
    }
  }

  /* The box, its frames the same both ways (as in the viewport), as big as fits. */
  float2 lo, hi;
  controller_box(knob_in, lo, hi);
  const float side_w = h + style.ItemSpacing.x;
  const float avail = ImGui::GetContentRegionAvail().x - side_w;
  const float pad = font * 0.7f;
  const float2 span(std::max(hi.x - lo.x, 1e-3f), std::max(hi.y - lo.y, 1e-3f));
  const float max_h = font * 12.0f;
  float scale = (avail - pad * 2.0f) / span.x;
  scale = std::min(scale, (max_h - pad * 2.0f) / span.y);
  const ImVec2 size(avail, std::max(span.y * scale + pad * 2.0f, h * 2.0f));
  const ImVec2 p0 = ImGui::GetCursorScreenPos();
  /* Centred across, the rest point where the box puts it. */
  const float x0 = p0.x + (avail - span.x * scale) * 0.5f, y0 = p0.y + pad;
  const auto to_screen = [&](float2 f) { return ImVec2(x0 + (f.x - lo.x) * scale, y0 + (hi.y - f.y) * scale); };
  const auto to_frames = [&](ImVec2 m) { return float2(lo.x + (m.x - x0) / scale, hi.y - (m.y - y0) / scale); };

  ImGui::InvisibleButton("##spots_box", size, ImGuiButtonFlags_MouseButtonLeft | ImGuiButtonFlags_MouseButtonRight);
  const bool hovered = ImGui::IsItemHovered();
  ImDrawList *dl = ImGui::GetWindowDrawList();
  dl->AddRectFilled(p0, p0 + size, ImGui::GetColorU32(ImGuiCol_FrameBg), 4.0f);
  const ImVec2 b0 = to_screen({lo.x, hi.y}), b1 = to_screen({hi.x, lo.y});
  dl->AddRectFilled(b0, b1, ui_col(UiColor::ControllerBoxBack));
  dl->AddRect(b0, b1, ImGui::GetColorU32(ImGuiCol_Border), 0.0f, 0, 1.2f);
  const ImU32 guide = ui_col(UiColor::ControllerBoxGuide);
  dl->AddLine(to_screen({lo.x, 0.0f}), to_screen({hi.x, 0.0f}), guide);
  dl->AddLine(to_screen({0.0f, lo.y}), to_screen({0.0f, hi.y}), guide);
  /* The sides' actions along the edges they reach. */
  const ImU32 dim = ImGui::GetColorU32(ImGuiCol_TextDisabled);
  for (int side = 0; side < CONTROLLER_SIDES; side++) {
    const std::string &action = knob_in.controller_actions[side];
    if (action.empty()) {
      continue;
    }
    const ImVec2 ts = ImGui::CalcTextSize(action.c_str());
    /* Inside the box, above the rest line (below it where the box has no room above). */
    const float rest_y = to_screen({0, 0}).y;
    const float across_y = rest_y - font - 2.0f >= b0.y ? rest_y - font - 2.0f : rest_y + 2.0f;
    ImVec2 at = side == CONTROLLER_RIGHT ? ImVec2(b1.x - ts.x - 3.0f, across_y)
                : side == CONTROLLER_LEFT ? ImVec2(b0.x + 3.0f, across_y)
                : side == CONTROLLER_UP   ? ImVec2(to_screen({0, 0}).x + 3.0f, b0.y + 2.0f)
                                          : ImVec2(to_screen({0, 0}).x + 3.0f, b1.y - font - 2.0f);
    dl->AddText(at, dim, action.c_str());
  }
  /* The square under the mouse. */
  const ImVec2 mouse = io.MousePos;
  std::string under;
  float under_d = 7.0f;
  for (const ControllerSpot &spot : spots) {
    const ImVec2 s = to_screen(spot.at);
    const float d = std::max(std::fabs(s.x - mouse.x), std::fabs(s.y - mouse.y));
    if (hovered && !st.dragging && d < under_d) {
      under = spot.name;
      under_d = d;
    }
  }
  bone_fix_lines_draw(dl, bone_fix_knob_lines(doc, armature, knob_in), to_screen);
  /* Where the knob is. */
  const ImVec2 k = to_screen(knob_at);
  const ImU32 knob_col = ui_col(UiColor::ControllerKnob);
  dl->AddLine(ImVec2(k.x - 7.0f, k.y), ImVec2(k.x + 7.0f, k.y), knob_col, 1.5f);
  dl->AddLine(ImVec2(k.x, k.y - 7.0f), ImVec2(k.x, k.y + 7.0f), knob_col, 1.5f);
  for (const ControllerSpot &spot : spots) {
    const ImVec2 s = to_screen(spot.at);
    const float r = font * 0.32f;
    const bool lit = spot.name == under || spot.name == on;
    dl->AddRectFilled(s - ImVec2(r, r), s + ImVec2(r, r),
                      spot.name == on ? ui_col(UiColor::AccentFill) : ui_col(UiColor::ThumbBack), 2.0f);
    dl->AddRect(s - ImVec2(r, r), s + ImVec2(r, r), lit ? ui_col(UiColor::ControllerSpotLit) : ui_col(UiColor::ControllerSpot),
                2.0f, 0, lit ? 2.0f : 1.2f);
  }

  /* Hovering a square: its name and pose in a tooltip, the viewport showing it a moment later. */
  if (!under.empty()) {
    const ControllerSpot *spot = controller_spot_find(knob_in, under);
    ImGui::BeginTooltip();
    ImGui::TextUnformatted(spot->name.c_str());
    ImGui::TextDisabled("%s", controller_place_label(knob_in, spot->at).c_str());
    const float thumb = std::round(font * 7.0f);
    if (const unsigned int texture = controller_spot_thumbnail(doc, armature, knob_in, *spot, int(thumb))) {
      ImGui::Image(ImTextureID(uintptr_t(texture)), ImVec2(thumb, thumb));
    }
    ImGui::TextDisabled(can_move ? "Click: the knob here (Shift: held)  |  right-click: more" : "Right-click: more");
    ImGui::EndTooltip();
  }
  if (under != st.hovering) {
    st.hovering = under;
    st.hover_since = ImGui::GetTime();
  }
  if (const ControllerSpot *shown = controller_spot_find(knob_in, st.hovering);
      shown && ImGui::GetTime() - st.hover_since > 0.3)
  {
    controller_preview_set(armature.id, knob_id, shown->at);
    g_spots_previewing = true;
  }
  else {
    uint64_t prev_armature = 0, prev_bone = 0;
    if (controller_preview_active(&prev_armature, &prev_bone) && prev_armature == armature.id && prev_bone == knob_id) {
      controller_preview_clear();
    }
  }
  if (hovered && under.empty() && !st.dragging) {
    if (!can_move) {
      ImGui::SetTooltip(doc.frame_current == 0 ? "Nothing plays on frame 0: go to another frame to move the knob"
                                               : "Go back to the mainline (or an ordinary action) to move the knob");
    }
    else if (ImGui::IsMouseDown(ImGuiMouseButton_Left) == false) {
      ImGui::SetTooltip("Click or drag to move the knob (Ctrl: snap to spots, fixes, keys)");
    }
  }

  /* Clicking a square goes there; clicking or dragging elsewhere moves the knob, one undo step. */
  if (ImGui::IsItemClicked(ImGuiMouseButton_Left) && can_move) {
    controller_preview_clear();
    if (!under.empty()) {
      operator_call(C, "armature.controller_spot_go", {bone_arg, {"name", under}, {"hold", io.KeyShift ? "1" : "0"}});
    }
    else {
      st.dragging = true;
      st.was = armature.bones;
    }
  }
  if (st.dragging) {
    if (ui_drag_let_go() && st.was.size() == armature.bones.size()) {
      armature.bones = st.was;
      st.dragging = false;
      animation_refresh_action_bones(doc);
    }
    else if (Bone *knob = bone_find(armature, knob_id); knob && ImGui::IsMouseDown(ImGuiMouseButton_Left) && can_move) {
      controller_knob_put(*knob, to_frames(mouse));
      if (io.KeyCtrl) {
        armature_knob_snap(armature, *knob);
      }
      animation_refresh_action_bones(doc);
    }
    else {
      st.dragging = false;
      C.undo->push("Move Knob", doc);
    }
  }
  if (ImGui::IsItemClicked(ImGuiMouseButton_Right) && !under.empty()) {
    st.menu = under;
    st.rename_text = under;
    ImGui::OpenPopup("##spot_menu");
  }
  std::string move_here;
  if (ImGui::BeginPopup("##spot_menu")) {
    ImGui::TextDisabled("%s", st.menu.c_str());
    ImGui::Separator();
    if (ImGui::MenuItem("Move Here")) {
      move_here = st.menu;
    }
    if (ImGui::IsItemHovered()) {
      ImGui::SetTooltip("Move the spot to where the knob is");
    }
    if (ImGui::BeginMenu("Rename")) {
      if (ImGui::IsWindowAppearing()) {
        ImGui::SetKeyboardFocusHere();
      }
      if (ui_input_text("##rename", &st.rename_text, ImGuiInputTextFlags_EnterReturnsTrue | ImGuiInputTextFlags_AutoSelectAll)) {
        operator_call(C, "armature.controller_spot_rename", {bone_arg, {"name", st.menu}, {"to", st.rename_text}});
        ImGui::CloseCurrentPopup();
      }
      ImGui::EndMenu();
    }
    if (ImGui::MenuItem("Delete")) {
      operator_call(C, "armature.controller_spot_remove", {bone_arg, {"name", st.menu}});
    }
    ImGui::EndPopup();
  }
  if (!move_here.empty()) {
    operator_call(C, "armature.controller_spot_move", {bone_arg, {"name", move_here}});
  }
  const ImVec2 box_max = p0 + size;

  /* Under the box: the spot the knob is on, its name to rename it; else where the knob is. */
  ImGui::SetNextItemWidth(avail);
  if (!on.empty()) {
    if (!st.editing_name || st.name_of != on) {
      st.name_text = on;
      st.name_of = on;
    }
    ui_input_text("##spot_name", &st.name_text);
    st.editing_name = ImGui::IsItemActive();
    if (ImGui::IsItemDeactivatedAfterEdit() && st.name_text != on) {
      operator_call(C, "armature.controller_spot_rename", {bone_arg, {"name", on}, {"to", st.name_text}});
    }
    tip("The spot the knob is on: type to rename it");
  }
  else {
    st.name_of.clear();
    ImGui::AlignTextToFramePadding();
    ImGui::TextDisabled("%s", spots.empty() ? "No spots yet: + saves where the knob is"
                                            : ("Knob: " + controller_place_label(knob_in, knob_at)).c_str());
  }
  const ImVec2 below = ImGui::GetItemRectMax();

  /* Beside the box: +, - and the menu. */
  ImGui::SetCursorScreenPos(ImVec2(p0.x + avail + style.ItemSpacing.x, p0.y));
  ImGui::BeginGroup();
  if (ui_icon_button("+", "plus", h, h)) {
    operator_call(C, "armature.controller_spot_add", {bone_arg});
  }
  tip("Save where the knob is as a spot");
  ImGui::BeginDisabled(on.empty());
  if (ui_icon_button("-", "minus", h, h)) {
    operator_call(C, "armature.controller_spot_remove", {bone_arg, {"name", on}});
  }
  ImGui::EndDisabled();
  tip(on.empty() ? "Put the knob on a spot to remove it" : "Remove the spot the knob is on");
  if (ImGui::ArrowButton("##spots_menu", ImGuiDir_Down)) {
    ui_dropdown_open("##spots_more");
  }
  tip("More: Add Corners");
  if (ui_menu_begin("##spots_more")) {
    if (ui_menu_item("Add Corners")) {
      operator_call(C, "armature.controller_spots_corners", {bone_arg});
    }
    if (ImGui::IsItemHovered()) {
      ImGui::SetTooltip("Add spots at the rest point, side ends and corners");
    }
    ui_menu_end();
  }
  ImGui::EndGroup();
  ImGui::SetCursorScreenPos(ImVec2(p0.x, std::max({box_max.y, below.y, ImGui::GetItemRectMax().y}) + 1.0f));
  ImGui::Dummy(ImVec2(0.0f, 0.0f));
}

/* A bone layer's skeleton (as a tree, active bone highlighted) and the active bone. */
static void bones_panel(Context &C, Layer &armature)
{
  Document &doc = *C.document;
  if (!ui_panel_begin("Bones")) {
    return;
  }
  ImGui::TableNextRow();
  ImGui::TableSetColumnIndex(0);
  ImGui::TableSetColumnIndex(1);
  if (armature.bones.empty()) {
    ImGui::TextWrapped("No bones yet. Pick Add Bone in the tool bar and drag in the viewport (Setup frame).");
  }
  else {
    const float list_h = std::min(float(armature.bones.size()) + 0.5f, 8.0f) * ImGui::GetTextLineHeightWithSpacing();
    if (ImGui::BeginChild("##bones", ImVec2(0, list_h), ImGuiChildFlags_Borders)) {
      const auto row = [&](auto &&self, uint64_t parent, int depth) -> void {
        for (Bone &b : armature.bones) {
          if (b.parent != parent || depth > 64) {
            continue;
          }
          ImGui::PushID(int(b.id));
          ImGui::SetCursorPosX(ImGui::GetCursorPosX() + float(depth) * ImGui::GetFontSize());
          if (ImGui::Selectable(b.name.c_str(), b.selected)) {
            if (!ImGui::GetIO().KeyShift) {
              armature_deselect_all(armature);
            }
            bone_select(b, true);
            armature.active_bone = b.id;
            C.undo->push("Select Bone", doc);
          }
          ImGui::PopID();
          self(self, b.id, depth + 1);
        }
      };
      row(row, 0, 0);
    }
    ImGui::EndChild();
  }
  ui_panel_end();
}

/* The Bone tab: the active bone's own settings (its name, where it is on the setup frame or how
 * it is posed on others, its IK). */
/* A way a regular or pin bone turns (slot 0 counterclockwise, 1 clockwise): its own action, made, edited and let go
 * of here (own_action_row); an empty way can be mirrored from the other. */
static void bone_turn_row(Context &C, Layer &armature, const BoneTurnSlots &slots, int slot)
{
  const std::string now = slots.action[size_t(slot)];
  const OpArgs::value_type way = {"direction", slot == 0 ? "CCW" : "CW"};
  ImGui::PushID(slot);
  const bool can_mirror = !slots.full_turn && now.empty() && !slots.action[size_t(1 - slot)].empty();
  own_action_row(
      C, armature, now,
      slots.full_turn ? "The action the bone plays each whole turn"
                      : "The action the bone plays as it turns this way",
      [&] { operator_call(C, "armature.bone_turn_action_new", {way}); },
      "Make a new action turning the bone this way and open it",
      can_mirror ? std::function<void()>([&] { operator_call(C, "armature.bone_turn_mirror", {way}); })
                 : std::function<void()>(),
      "Make this way from the other, as a mirrored action",
      [&] { operator_call(C, "armature.bone_turn_action", {way, {"action", ""}}); });
  ImGui::PopID();
}

/* A side of a bone's Slide X, Slide Y or Size row: its action, made, edited and let go of here. */
static void bone_drive_side_row(Context &C, Layer &armature, const Bone &bone, BoneDrive drive, int side)
{
  const std::string now = bone.drive_actions[size_t(drive) - 1][size_t(side)];
  const OpArgs args = {{"drive", bone_drive_id(drive)}, {"side", std::to_string(side)}};
  ImGui::PushID(side);
  const bool loop = drive == BoneDrive::SlideX && bone.slide_loop;
  /* Only Slide Y's sides are mirror images of each other (Left and Right across the bone); Forward and Back, Grow and
   * Shrink are different poses. */
  const bool can_mirror = drive == BoneDrive::SlideY && now.empty() &&
                          !bone.drive_actions[size_t(drive) - 1][size_t(1 - side)].empty();
  own_action_row(
      C, armature, now,
      loop ? "The action the bone plays each Repeat Every it slides"
           : drive == BoneDrive::Size ? "The action the bone plays as it sizes this way, as far as it goes"
                                      : "The action the bone plays as it slides this way, as far as it goes",
      [&] { operator_call(C, "armature.bone_drive_action_new", args); },
      loop ? "Make a new action for the bone's slide and open it"
           : "Make a new action taking the bone this way and open it",
      can_mirror ? std::function<void()>([&] {
        operator_call(C, "armature.bone_drive_mirror", {{"side", std::to_string(side)}});
      })
                 : std::function<void()>(),
      "Make this side from the other, as a mirrored action",
      [&] {
        OpArgs go = args;
        go["action"] = "";
        operator_call(C, "armature.bone_drive_action", go);
      });
  ImGui::PopID();
}

/* A row's heading: its name, Each Way | Looping (greyed for rows that can't loop), and an x taking it away (only once
 * it holds no action). */
static void bone_drive_heading(Context &C, BoneDrive drive, bool loops, bool can_loop, bool both, bool empty)
{
  const float h = ImGui::GetFrameHeight();
  const float spacing = ImGui::GetStyle().ItemSpacing.x;
  ui_row_label(bone_drive_name(drive));
  ImGui::PushID(int(drive));
  ImGui::SetNextItemWidth(-(h + spacing));
  ImGui::BeginDisabled(!can_loop);
  if (ImGui::BeginCombo("##mode", loops ? "Looping" : "Each Way")) {
    if (ImGui::Selectable("Each Way", !loops)) {
      operator_call(C, "armature.bone_drive_loop", {{"drive", bone_drive_id(drive)}, {"mode", "EACH"}});
    }
    if (ImGui::IsItemHovered(ImGuiHoveredFlags_DelayNormal)) {
      ImGui::SetTooltip("An action each way, each played as far as the bone goes");
    }
    if (ImGui::Selectable("Looping", loops, both ? ImGuiSelectableFlags_Disabled : 0)) {
      operator_call(C, "armature.bone_drive_loop", {{"drive", bone_drive_id(drive)}, {"mode", "LOOP"}});
    }
    if (ImGui::IsItemHovered(ImGuiHoveredFlags_DelayNormal | ImGuiHoveredFlags_AllowWhenDisabled)) {
      ImGui::SetTooltip("%s", both ? "Looping plays one action: let go of one of the two first"
                              : drive == BoneDrive::Turn
                                  ? "One action, repeating every whole turn"
                                  : "One action, repeating each Repeat Every, either way");
    }
    ImGui::EndCombo();
  }
  ImGui::EndDisabled();
  if (!can_loop && ImGui::IsItemHovered(ImGuiHoveredFlags_DelayNormal | ImGuiHoveredFlags_AllowWhenDisabled)) {
    ImGui::SetTooltip("%s doesn't loop", bone_drive_name(drive));
  }
  ImGui::SameLine();
  ImGui::BeginDisabled(!empty);
  if (ui_icon_button("x##row", "remove", h, h)) {
    operator_call(C, "armature.bone_drive_row", {{"drive", bone_drive_id(drive)}, {"show", "0"}});
  }
  ImGui::EndDisabled();
  if (ImGui::IsItemHovered(ImGuiHoveredFlags_DelayNormal | ImGuiHoveredFlags_AllowWhenDisabled)) {
    ImGui::SetTooltip("%s", empty ? "Take this row away" : "Let go of its actions to take this row away");
  }
  ImGui::PopID();
}

/* The active bone's actions: a 2 Axis Controller's four sides; a regular or pin bone's rows, each played by how the bone
 * moves (Turn, Slide X, Slide Y, Size), with an action each way or (Turn, Slide X) one looping. How far one goes is its
 * last key. + Add puts in a row not shown. */
static void bone_actions_panel(Context &C, Layer &armature)
{
  Bone *active = bone_find(armature, armature.active_bone);
  if (!active || !ui_panel_begin("Actions")) {
    return;
  }
  if (bone_is_controller(*active)) {
    for (int side = 0; side < CONTROLLER_SIDES; side++) {
      ui_row_label(controller_side_name(side));
      controller_side_row(C, armature, *active, side);
    }
    ui_panel_end();
    return;
  }
  Document &doc = *C.document;
  bool first = true;
  std::vector<BoneDrive> missing;
  for (int d = 0; d < BONE_DRIVES; d++) {
    const BoneDrive drive = BoneDrive(d);
    if (!bone_drive_row_shown(doc, armature, *active, drive)) {
      missing.push_back(drive);
      continue;
    }
    if (!first) {
      ui_group_gap();
    }
    first = false;
    if (drive == BoneDrive::Turn) {
      const BoneTurnSlots slots = bone_turn_slots(doc, armature, *active);
      const bool both = !slots.action[0].empty() && !slots.action[1].empty();
      bone_drive_heading(C, drive, slots.full_turn, true, both, slots.action[0].empty() && slots.action[1].empty());
      for (int slot = 0; slot < (slots.full_turn ? 1 : 2); slot++) {
        ui_row_label(slots.full_turn ? "Each Turn" : bone_drive_side_name(drive, slot));
        bone_turn_row(C, armature, slots, slot);
      }
      continue;
    }
    const auto &sides = active->drive_actions[size_t(drive) - 1];
    const bool loops = drive == BoneDrive::SlideX && active->slide_loop;
    bone_drive_heading(C, drive, loops, drive == BoneDrive::SlideX, !sides[0].empty() && !sides[1].empty(),
                       sides[0].empty() && sides[1].empty());
    ImGui::PushID(int(drive) + 16);
    for (int side = 0; side < (loops ? 1 : 2); side++) {
      ui_row_label(loops ? "Each Step" : bone_drive_side_name(drive, side));
      bone_drive_side_row(C, armature, *active, drive, side);
    }
    if (loops) {
      ui_row_label("Repeat Every");
      ImGui::SetNextItemWidth(-1.0f);
      float every = active->slide_repeat;
      if (ui_drag_float("##repeat", &every, 0.01f, 0.001f, 1e6f, "%.2f", ImGuiSliderFlags_AlwaysClamp) &&
          std::isfinite(every) && every > 0.0f)
      {
        active->slide_repeat = every;
        animation_evaluate(doc, doc.frame_current);
      }
      if (ImGui::IsItemDeactivatedAfterEdit()) {
        C.undo->push("Repeat Every", doc);
      }
      if (ImGui::IsItemHovered(ImGuiHoveredFlags_DelayNormal)) {
        ImGui::SetTooltip("How far the bone slides along its X for its action to play once");
      }
    }
    ImGui::PopID();
  }
  if (!missing.empty()) {
    /* In the value column, under the rows' fields: a bare item here would land in the gap row's label column. */
    ui_group_gap();
    ui_row_label("");
    if (ImGui::Button("+ Add", ImVec2(-1.0f, 0.0f))) {
      ImGui::OpenPopup("##drive_add");
    }
    if (ImGui::IsItemHovered(ImGuiHoveredFlags_DelayNormal)) {
      ImGui::SetTooltip("Add a row of actions played by turning, sliding or sizing");
    }
    if (ImGui::BeginPopup("##drive_add")) {
      ui_popup_is_menu();
      for (const BoneDrive drive : missing) {
        if (ImGui::Selectable(bone_drive_name(drive))) {
          operator_call(C, "armature.bone_drive_row", {{"drive", bone_drive_id(drive)}, {"show", "1"}});
        }
      }
      ImGui::EndPopup();
    }
  }
  ui_panel_end();
}

/* The fix actions that follow the active bone (BoneFix): each with how much of it plays now, a pencil that opens it and
 * whether it plays; + makes one following the selected bones, - deletes the one picked. Under the list the picked one's
 * bones (x lets go of one, Add Selected Bones), and where it starts and ends (a click opens it there). */
/* The Fix Actions list of each bone layer: the fix picked, one renamed. */
struct BoneFixListState {
  std::string picked, renaming, rename_text;
};
static std::map<uint64_t, BoneFixListState> g_bone_fix_lists;

/* What the rows' names were given last, for tests: each name drawn, where it starts and where it is cut off. */
static std::vector<PropertiesNameDrawn> g_names_drawn;
static int g_names_drawn_frame = -1;

const std::vector<PropertiesNameDrawn> &properties_names_drawn()
{
  return g_names_drawn;
}

/* A name in a row, cut off at `end`, where what stands at the row's right starts. Returns whether all of it shows. */
static bool row_name(ImDrawList *dl, ImVec2 at, float end, ImU32 color, const std::string &name)
{
  if (g_names_drawn_frame != ImGui::GetFrameCount()) {
    g_names_drawn_frame = ImGui::GetFrameCount();
    g_names_drawn.clear();
  }
  const float w = ImGui::CalcTextSize(name.c_str()).x;
  g_names_drawn.push_back({name, at.x, w, end});
  if (end > at.x) {
    dl->PushClipRect(ImVec2(at.x - 1.0f, at.y - 4.0f), ImVec2(end, at.y + ImGui::GetFontSize() + 4.0f), true);
    dl->AddText(at, color, name.c_str());
    dl->PopClipRect();
  }
  return at.x + w <= end;
}

static void bone_fixes_panel(Context &C, Layer &armature)
{
  const Bone *active = bone_find(armature, armature.active_bone);
  if (!active || !ui_collapsing_header("Fix Actions", true)) {
    return;
  }
  ImGui::PushID("##bone_fixes_panel");
  Document &doc = *C.document;
  const ImGuiStyle &style = ImGui::GetStyle();
  const float h = ImGui::GetFrameHeight();
  const float row_h = h + 2.0f;
  const OpArgs::value_type layer_arg = {"layer", std::to_string(armature.id)};
  const auto tip = [](const char *text) {
    if (ImGui::IsItemHovered(ImGuiHoveredFlags_DelayNormal | ImGuiHoveredFlags_AllowWhenDisabled)) {
      ImGui::SetTooltip("%s", text);
    }
  };
  BoneFixListState &st = g_bone_fix_lists[armature.id];
  std::vector<std::string> fixes;
  for (const BoneFix &f : armature.bone_fixes) {
    if (std::find(f.follows.begin(), f.follows.end(), active->id) != f.follows.end()) {
      fixes.push_back(f.name);
    }
  }
  const bool editing_here = !doc.action.empty() && doc.action_layer == armature.id;
  const auto listed = [&](const std::string &n) { return std::find(fixes.begin(), fixes.end(), n) != fixes.end(); };
  /* The one edited is the one picked; else the last picked, or the first. */
  if (editing_here && listed(doc.action)) {
    st.picked = doc.action;
  }
  if (!listed(st.picked)) {
    st.picked = fixes.empty() ? std::string() : fixes.front();
  }

  const float side = h + style.ItemSpacing.x;
  const float list_w = ImGui::GetContentRegionAvail().x - side;
  const ImVec2 list_min = ImGui::GetCursorScreenPos();
  const float rows = std::max(3.0f, float(fixes.size()) + 1.0f);
  ImGui::BeginChild("##fixes", ImVec2(list_w, rows * row_h + style.WindowPadding.y), ImGuiChildFlags_Borders);
  ImDrawList *dl = ImGui::GetWindowDrawList();
  std::string doomed;
  for (const std::string &name : fixes) {
    const BoneFix *fix = bone_fix_find(armature, name);
    const bool open = editing_here && doc.action == name;
    ImGui::PushID(name.c_str());
    const ImVec2 row = ImGui::GetCursorScreenPos();
    const float w = ImGui::GetContentRegionAvail().x;
    /* (No wider than it has to be: the names want the room.) */
    const float amount_w = ImGui::CalcTextSize("100%").x + style.FramePadding.x;
    const float gap = ui_space(3.0f);
    const float right_w = amount_w + h * 2.0f + gap * 3.0f;
    const float icon_x = row.x + style.FramePadding.x;
    const float text_x = icon_x + h * 0.8f;
    const float cy = row.y + (row_h - 2.0f) * 0.5f;
    if (st.renaming == name) {
      ImGui::SetCursorScreenPos(ImVec2(text_x, row.y));
      ImGui::SetNextItemWidth(w - right_w - (text_x - row.x));
      if (ImGui::IsWindowAppearing() || !ImGui::IsAnyItemActive()) {
        ImGui::SetKeyboardFocusHere();
      }
      ui_input_text("##rename", &st.rename_text, ImGuiInputTextFlags_AutoSelectAll);
      if (ImGui::IsItemDeactivated()) {
        if (!st.rename_text.empty() && st.rename_text != name) {
          operator_call(C, "anim.action_rename", {layer_arg, {"name", name}, {"to", st.rename_text}});
          st.picked = st.rename_text;
        }
        st.renaming.clear();
      }
    }
    else {
      if (name == st.picked) {
        dl->AddRectFilled(row, ImVec2(row.x + w, row.y + row_h - 2.0f), ui_col(UiColor::AccentListsFill), 3.0f);
      }
      ImGui::SetNextItemAllowOverlap();
      if (ImGui::Selectable("##row", false, ImGuiSelectableFlags_AllowDoubleClick, ImVec2(w - right_w, row_h - 2.0f)))
      {
        if (ImGui::IsMouseDoubleClicked(ImGuiMouseButton_Left)) {
          st.renaming = name;
          st.rename_text = name;
        }
        st.picked = name;
      }
      const bool cut = text_x + ImGui::CalcTextSize(name.c_str()).x > row.x + w - right_w;
      tip(((cut ? name + "\n" : std::string()) + "A fix action. Double-click to rename, right-click for more").c_str());
      if (ImGui::BeginPopupContextItem("##fix_menu")) {
        ImGui::TextDisabled("%s", name.c_str());
        ImGui::Separator();
        if (ImGui::MenuItem("Rename")) {
          st.renaming = name;
          st.rename_text = name;
        }
        if (ImGui::MenuItem("Delete")) {
          doomed = name;
        }
        ImGui::EndPopup();
      }
      row_name(dl, ImVec2(text_x, row.y + style.FramePadding.y), row.x + w - right_w,
               ImGui::GetColorU32(action_muted(armature, name) ? ImGuiCol_TextDisabled : ImGuiCol_Text), name);
    }
    const ImVec2 ic(icon_x + h * 0.3f, cy);
    const float r = h * 0.22f;
    dl->AddQuad(ImVec2(ic.x, ic.y - r), ImVec2(ic.x + r, ic.y), ImVec2(ic.x, ic.y + r), ImVec2(ic.x - r, ic.y),
                UI_FIX_COLOR, 1.3f);
    /* How much plays now, the pencil, and whether it plays. */
    ImGui::SameLine(w - right_w + gap);
    const BoneFixPlay play = fix ? bone_fix_play(armature, *fix, open) : BoneFixPlay();
    const std::string amount = std::to_string(int(std::lround(play.strength * 100.0f))) + "%";
    ImGui::BeginDisabled();
    ImGui::PushStyleVar(ImGuiStyleVar_FramePadding, ImVec2(0.0f, style.FramePadding.y));
    ImGui::Button(amount.c_str(), ImVec2(amount_w, 0.0f));
    ImGui::PopStyleVar();
    ImGui::EndDisabled();
    tip("How much of it plays now, as its bones are");
    ImGui::SameLine(0.0f, gap);
    const ImVec2 at = ImGui::GetCursorScreenPos();
    if (open) {
      ImGui::PushStyleColor(ImGuiCol_Button, ImGui::GetStyleColorVec4(ImGuiCol_ButtonActive));
    }
    const bool edit = ImGui::Button("##edit", ImVec2(h, h));
    if (open) {
      ImGui::PopStyleColor();
    }
    pencil_icon(dl, ImVec2(at.x + h * 0.5f, at.y + h * 0.5f), h * 0.5f,
                open ? ui_col(UiColor::AccentButtonsOn) :
                       ImGui::GetColorU32(ImGuiCol_Text));
    if (edit) {
      operator_call(C, "anim.action_set", {layer_arg, {"name", open ? std::string() : name}});
    }
    tip(open ? "Editing it: click to go back to the mainline" : "Edit it");
    ImGui::SameLine(0.0f, gap);
    bool plays = !action_muted(armature, name);
    if (ImGui::Checkbox("##plays", &plays)) {
      operator_call(C, "anim.action_play_set", {layer_arg, {"name", name}, {"mute", plays ? "0" : "1"}});
    }
    tip("Unchecked: muted, it doesn't play, its keys kept");
    ImGui::SetCursorScreenPos(ImVec2(row.x, row.y + row_h));
    ImGui::PopID();
  }
  ImGui::Dummy(ImVec2(0.0f, 0.0f));
  ImGui::EndChild();
  const ImVec2 list_max = ImGui::GetItemRectMax();
  if (!doomed.empty()) {
    operator_call(C, "anim.action_delete", {layer_arg, {"name", doomed}});
    ImGui::PopID();
    return;
  }

  /* Beside the list: + and -. */
  ImGui::SetCursorScreenPos(ImVec2(list_min.x + list_w + style.ItemSpacing.x, list_min.y));
  ImGui::BeginGroup();
  int ways = 0;
  std::vector<uint64_t> selected;
  for (const Bone &b : armature.bones) {
    if (b.selected) {
      ways += bone_fix_ways(b);
      selected.push_back(b.id);
    }
  }
  ImGui::BeginDisabled(ways < 2);
  if (ui_icon_button("+", "plus", h, h)) {
    operator_call(C, "armature.bone_fix_new");
  }
  ImGui::EndDisabled();
  tip(ways < 2 ? "Select 2 bones or a 2 Axis Controller first"
               : "New fix action following the selected bones");
  ImGui::BeginDisabled(st.picked.empty());
  if (ui_icon_button("-", "minus", h, h)) {
    operator_call(C, "anim.action_delete", {layer_arg, {"name", st.picked}});
  }
  ImGui::EndDisabled();
  tip("Delete the picked fix action, with its keys");
  ImGui::EndGroup();
  ImGui::SetCursorScreenPos(ImVec2(list_min.x, list_max.y + style.ItemSpacing.y));

  const BoneFix *fix = st.picked.empty() ? nullptr : bone_fix_find(armature, st.picked);
  if (fix && ImGui::BeginTable("##fix_details", 2)) {
    const bool open = editing_here && doc.action == fix->name;
    const std::string name = fix->name;
    ImGui::TableSetupColumn("label", ImGuiTableColumnFlags_WidthFixed, h * 3.6f);
    ImGui::TableSetupColumn("value", ImGuiTableColumnFlags_WidthStretch);
    /* The bones it follows, each with the ways it goes; x lets go of one. */
    const std::vector<uint64_t> follows = fix->follows;
    bool first = true;
    for (const uint64_t id : follows) {
      const Bone *b = bone_find(armature, id);
      if (!b) {
        continue;
      }
      ui_row_label(first ? "Follows" : "");
      first = false;
      ImGui::PushID(int(id));
      const ImVec2 p = ImGui::GetCursorScreenPos();
      const float w = ImGui::GetContentRegionAvail().x - h - style.ItemSpacing.x;
      ImDrawList *tdl = ImGui::GetWindowDrawList();
      tdl->AddRectFilled(p, ImVec2(p.x + w, p.y + h), ImGui::GetColorU32(ImGuiCol_FrameBg), style.FrameRounding);
      const std::string goes = bone_fix_bone_ways(armature, *fix, id, open);
      const float gw = ImGui::CalcTextSize(goes.c_str()).x;
      const bool whole = row_name(tdl, ImVec2(p.x + style.FramePadding.x, p.y + style.FramePadding.y),
                                  p.x + w - gw - style.FramePadding.x - (goes.empty() ? 0.0f : style.ItemSpacing.x),
                                  ImGui::GetColorU32(ImGuiCol_Text), b->name);
      tdl->AddText(ImVec2(p.x + w - gw - style.FramePadding.x, p.y + style.FramePadding.y),
                   ImGui::GetColorU32(ImGuiCol_TextDisabled), goes.c_str());
      ImGui::Dummy(ImVec2(w, h));
      tip(((whole ? std::string() : b->name + "\n") +
           (bone_is_controller(*b) ? "Its knob's place traces the fix's line: keyed in the fix"
                                   : "Its turn traces the fix's line: keyed in the fix"))
              .c_str());
      ImGui::SameLine();
      ImGui::BeginDisabled(follows.size() < 2);
      if (ui_icon_button("x", "remove", h, h)) {
        operator_call(C, "armature.bone_fix_follow", {{"name", name}, {"bones", b->name}, {"follow", "0"}});
      }
      ImGui::EndDisabled();
      tip(follows.size() < 2 ? "A fix follows one bone at least: delete it instead"
                             : "Stop following it (its keys in the fix go with it)");
      ImGui::PopID();
    }
    ui_row_label(first ? "Follows" : "");
    const bool can_add = std::any_of(selected.begin(), selected.end(), [&](uint64_t id) {
      return std::find(follows.begin(), follows.end(), id) == follows.end();
    });
    ImGui::BeginDisabled(!can_add);
    if (ui_icon_button("+ Add Selected Bones", "plus", -1.0f, 0.0f, "Add Selected Bones")) {
      operator_call(C, "armature.bone_fix_follow", {{"name", name}});
    }
    ImGui::EndDisabled();
    tip(can_add ? "It follows the selected bones too" : "Select bones it doesn't follow yet");
    /* Where it starts and ends: a click opens it there. */
    const BoneFixPlay play = bone_fix_play(armature, *fix, open);
    for (const bool start : {true, false}) {
      ui_row_label(start ? "Starts" : "Ends");
      const float frame = start ? play.start : play.end;
      const std::string pose = bone_fix_pose_label(armature, *fix, open, frame);
      const std::string on = "frame " + std::to_string(int(std::lround(frame)));
      ImGui::PushID(start ? "start" : "end");
      ImGui::PushStyleVar(ImGuiStyleVar_ButtonTextAlign, ImVec2(0.0f, 0.5f));
      const ImVec2 p = ImGui::GetCursorScreenPos();
      if (ImGui::Button(pose.c_str(), ImVec2(-1.0f, 0.0f))) {
        operator_call(C, "anim.action_set", {layer_arg, {"name", name}, {"frame", std::to_string(int(std::lround(frame)))}});
      }
      ImGui::PopStyleVar();
      const float on_x = ImGui::GetItemRectMax().x - ImGui::CalcTextSize(on.c_str()).x - style.FramePadding.x;
      const float pose_end = p.x + style.FramePadding.x + ImGui::CalcTextSize(pose.c_str()).x;
      /* (The frame only where the pose leaves it room: the tooltip has it too.) */
      if (pose_end + style.ItemSpacing.x <= on_x) {
        ImGui::GetWindowDrawList()->AddText(ImVec2(on_x, p.y + style.FramePadding.y),
                                            ImGui::GetColorU32(ImGuiCol_TextDisabled), on.c_str());
      }
      tip((pose + ", " + on + "\n" +
           (start ? "Where its bones are on frame 1: click to open it there"
                  : "Its bones' pose on their last key: click to open it there"))
              .c_str());
      ImGui::PopID();
    }
    /* What it does with the main actions along its line. */
    ui_row_label("Blend");
    const bool replaces = fix->blend == BoneFixBlend::Replace;
    if (ImGui::BeginCombo("##blend", replaces ? "Replace" : "Add")) {
      if (ImGui::Selectable("Replace", replaces)) {
        operator_call(C, "armature.bone_fix_set", {{"name", name}, {"blend", "REPLACE"}});
      }
      tip("What you key goes straight from pose to pose, ignoring what the main actions do in between");
      if (ImGui::Selectable("Add", !replaces)) {
        operator_call(C, "armature.bone_fix_set", {{"name", name}, {"blend", "ADD"}});
      }
      tip("Your keys go on top of the main actions, which keep moving in between");
      ImGui::EndCombo();
    }
    tip("Whether what you key takes over from the main actions between its poses, or goes on top of them");
    /* How it fades as its bones leave its line. */
    ui_row_label("Fade");
    const bool smooth = fix->fade == BoneFixFade::Smooth;
    if (ImGui::BeginCombo("##fade", smooth ? "Smooth" : "Linear")) {
      if (ImGui::Selectable("Linear", !smooth)) {
        operator_call(C, "armature.bone_fix_set", {{"name", name}, {"fade", "LINEAR"}});
      }
      tip("Fades evenly as its bones move back to rest");
      if (ImGui::Selectable("Smooth", smooth)) {
        operator_call(C, "armature.bone_fix_set", {{"name", name}, {"fade", "SMOOTH"}});
      }
      tip("Eases in and out; overlapping fixes blend more softly");
      ImGui::EndCombo();
    }
    tip("How it fades as its bones leave its line");
    ImGui::EndTable();
  }
  ImGui::PopID();
}

/* Bendy Bones: its header's checkbox turns the bone's curve on (armature.bendy_set); on, how far
 * the curve leans along the bone at its head and at its tail (each handle's reach, 1 an arc's; the handles themselves
 * are dragged in the viewport), and Reset Curve. The tail's reach, where a connected child shares the joint, is kept on
 * the child. */
static void bone_bendy_panel(Context &C, Layer &armature)
{
  Document &doc = *C.document;
  Bone *active = bone_find(armature, armature.active_bone);
  if (!active || active->type != BoneType::Regular) {
    return;
  }
  bool on = active->bendy, toggled = false;
  const bool open = ui_panel_begin_check("Bendy Bones", &on, &toggled,
                                         "Bend the bone along a curve with a handle at each end");
  if (toggled) {
    operator_call(C, "armature.bendy_set", {{"bone", active->name}, {"bendy", on ? "1" : "0"}});
    active = bone_find(armature, armature.active_bone);
  }
  if (!open) {
    return;
  }
  const std::string bone_path = "bones[\"" + active->name + "\"].";
  if (bone_curve_has(*active)) {
    const size_t ai = size_t(active - armature.bones.data());
    const int kid = bone_curve_kid(armature, ai);
    Bone *tail_owner = kid >= 0 ? &armature.bones[size_t(kid)] : active;
    const std::string tail_path = "bones[\"" + tail_owner->name + "\"]." +
                                  (kid >= 0 ? "curve_parent_reach" : "curve_tail_reach");
    float *tail_reach = kid >= 0 ? &tail_owner->curve_parent_reach : &tail_owner->curve_tail_reach;
    const auto reach_field = [&](const char *name, const std::string &path, float *value, const char *id) {
      const int state = fields_key_state(doc, armature, {path});
      ui_row_label(name);
      ImGui::SetNextItemWidth(-ui_key_button_width());
      const int pushed = ui_key_tint_push(state);
      ui_drag_float(id, value, 0.01f, 0.0f, 3.0f, "%.2f", ImGuiSliderFlags_AlwaysClamp);
      if (ImGui::IsItemHovered(ImGuiHoveredFlags_DelayNormal)) {
        ImGui::SetTooltip("This end's handle reach (1: an arc, 0: a sharp joint)");
      }
      if (ImGui::IsItemDeactivatedAfterEdit()) {
        C.undo->push("Curve Reach", doc);
      }
      ImGui::PopStyleColor(pushed);
      ImGui::PushID(id);
      if (ui_key_button("##key", state)) {
        operator_call(C, "anim.keyframe_toggle", {{"layer", std::to_string(armature.id)}, {"paths", path}});
      }
      ImGui::PopID();
    };
    reach_field("Curve Head", bone_path + "curve_head_reach", &active->curve_head_reach, "##curve_head_reach");
    reach_field("Curve Tail", tail_path, tail_reach, "##curve_tail_reach");
    ui_row_label("");
    if (ImGui::Button("Reset Curve", ImVec2(-1, 0))) {
      operator_call(C, "armature.curve_reset", {{"bone", active->name}});
    }
    if (ImGui::IsItemHovered(ImGuiHoveredFlags_DelayNormal)) {
      ImGui::SetTooltip("Reset the curve to run smoothly through each joint");
    }
  }
  ui_panel_end();
}

static void bone_panel(Context &C, Layer &armature)
{
  Document &doc = *C.document;
  Bone *active = bone_find(armature, armature.active_bone);
  if (!active || !ui_panel_begin("Bone")) {
    return;
  }
  if (active) {
    ui_row_label("Name");
    /* Its action bone actions are named after it: they (and the fixes they drive) follow a rename. */
    static std::string renaming_from;
    const std::string name_before = active->name;
    ui_input_text("##bone_name", &active->name);
    if (ImGui::IsItemActivated()) {
      renaming_from = name_before;
    }
    if (ImGui::IsItemDeactivatedAfterEdit()) {
      /* Asked with the name it had: another bone's, or an action that would become this bone's own, is refused. */
      const std::string typed = active->name;
      active->name = renaming_from;
      const std::string why = bone_rename_refusal(doc, armature, *active, typed);
      active->name = why.empty() ? typed : renaming_from;
      if (!why.empty()) {
        active->name = renaming_from;
        report(ReportType::Warning, why);
      }
      else {
        armature_bone_renamed(doc, armature.id, renaming_from, active->name);
        C.undo->push("Rename Bone", doc);
      }
    }
    active = bone_find(armature, armature.active_bone);
    if (!active) {
      ui_panel_end();
      return;
    }
    ui_row_label("Type");
    const bool pin = bone_is_pin(*active), controller = bone_is_controller(*active);
    if (ImGui::BeginCombo("##bone_type", controller ? "2 Axis Controller" : pin ? "Pin" : "Regular")) {
      if (ImGui::Selectable("Regular", !controller && !pin)) {
        operator_call(C, "armature.bone_convert", {{"type", "REGULAR"}});
      }
      if (ImGui::Selectable("2 Axis Controller", controller)) {
        operator_call(C, "armature.bone_convert", {{"type", "CONTROLLER_2D"}});
      }
      if (ImGui::Selectable("Pin", pin)) {
        operator_call(C, "armature.bone_convert", {{"type", "PIN"}});
      }
      ImGui::EndCombo();
    }
    if (ImGui::IsItemHovered(ImGuiHoveredFlags_DelayNormal)) {
      ImGui::SetTooltip("Regular, 2 Axis Controller (a box with a knob) or Pin. Setup pose only");
    }
    active = bone_find(armature, armature.active_bone);
    if (!active) {
      ui_panel_end();
      return;
    }
    ui_group_gap();
    float degrees = active->angle * 180.0f / PI;
    const std::string bone_path = "bones[\"" + active->name + "\"].";
    /* A bone field with its keyframe button. */
    const auto keyed_field = [&](const char *name, const std::string &channel, auto &&field) {
      const int state = fields_key_state(doc, armature, {bone_path + channel});
      ui_row_label(name);
      ImGui::SetNextItemWidth(-ui_key_button_width());
      const int pushed = ui_key_tint_push(state);
      const int driven = ui_driver_field_begin(C, armature.id, bone_path + channel, -1);
      field();
      ui_driver_typed(C, armature.id, bone_path + channel, -1);
      ui_driver_field_end(C, armature.id, bone_path + channel, -1, driven);
      ImGui::PopStyleColor(pushed);
      ImGui::PushID(name);
      if (ui_key_button("##key", state)) {
        operator_call(C, "anim.keyframe_toggle",
                      {{"layer", std::to_string(armature.id)}, {"paths", bone_path + channel}});
      }
      const int pin = pin_state(armature, {bone_path + channel}, state);
      if (ui_pin_menu("##pin", pin)) {
        pin_toggle(C, armature.id, bone_path + channel, pin);
      }
      if (pin == 1) {
        ui_pinned_row();
      }
      ImGui::PopID();
    };
    if (bone_is_controller(*active)) {
      if (doc.frame_current != 0) {
        keyed_field("Knob", "position", [&] {
          /* As far as a bone's Transform: what its keys hold. Its actions' frames are that over its Frame Size. */
          const float2 frames = controller_knob(*active);
          float2 moved = controller_transform_of(*active, frames);
          if (ui_drag_float2("##knob", &moved.x, 0.005f, -100000.0f, 100000.0f, "%.3f")) {
            controller_knob_set(*active, controller_frames_of(*active, moved));
          }
          ui_number_keeps("##knob", &active->position.x, 2);
          ui_number_keeps("##knob_change", &active->transform.x, 2);
          if (ImGui::IsItemHovered(ImGuiHoveredFlags_DelayNormal)) {
            ImGui::SetTooltip("The knob's distance from rest. Action frames: %.1f, %.1f",
                              double(frames.x), double(frames.y));
          }
          if (ImGui::IsItemDeactivatedAfterEdit()) {
            C.undo->push("Move Knob", doc);
          }
        });
        /* Its turn, as a pin's (R): it plays no action, turning what hangs from the knob. */
        keyed_field("Knob Angle", "angle", [&] {
          const float setup_angle = bone_setup_angle(*active);
          float turned = (active->angle - setup_angle) * 180.0f / PI;
          if (ui_drag_float("##knob_angle", &turned, 0.5f, -36000.0f, 36000.0f, "%.1f\xC2\xB0")) {
            active->angle = setup_angle + turned * PI / 180.0f;
          }
          ui_number_keeps("##knob_angle", &active->angle);
          ui_number_keeps("##knob_turn", &active->turn);
          if (ImGui::IsItemHovered(ImGuiHoveredFlags_DelayNormal)) {
            ImGui::SetTooltip("How far the knob has turned from rest");
          }
          if (ImGui::IsItemDeactivatedAfterEdit()) {
            C.undo->push("Knob Angle", doc);
          }
        });
      }
      ui_checks_row();
      if (ui_checkbox("Contain Knob in Box", &active->controller_contain_knob)) {
        C.undo->push("Contain Knob in Box", doc);
      }
      if (ImGui::IsItemHovered(ImGuiHoveredFlags_DelayNormal)) {
        ImGui::SetTooltip("Keep the knob inside the box; off, it can go past the edge");
      }
      ui_panel_end();
      return;
    }
    if (doc.frame_current == 0) {
      /* The setup frame edits the rig, as an edit mode: where the bone's ends are (in the
       * bone layer's space). A connected bone's head is its parent's tail, so it moves that too. */
      const std::vector<BonePose> poses = armature_pose(armature, true);
      const BonePose *pose = bone_pose_find(poses, active->id);
      float2 head = pose ? pose->head : active->position, tail = pose ? pose->tail : active->position;
      const Bone *above = active->connected ? bone_find(armature, active->parent) : nullptr;
      const BonePose *above_pose = above ? bone_pose_find(poses, above->id) : nullptr;
      /* The bones as an end's field was pressed, and that end: back at it (Esc), they are those, not worked out from the
       * ends again, which rounds. */
      static std::vector<Bone> bones_pressed;
      static float2 end_pressed;
      const auto pressed = [&](float2 end) {
        if (ImGui::IsItemActivated()) {
          bones_pressed = armature.bones;
          end_pressed = end;
        }
      };
      const auto put_back = [&](float2 end) {
        if (length(end - end_pressed) > 2e-6f || bones_pressed.size() != armature.bones.size() ||
            !bone_find(armature, armature.active_bone))
        {
          return false;
        }
        for (size_t i = 0; i < bones_pressed.size(); i++) {
          if (bones_pressed[i].id != armature.bones[i].id) {
            return false;
          }
        }
        armature.bones = bones_pressed;
        return true;
      };
      const float2 head_was = head, tail_was = tail;
      ui_row_label("Head");
      const bool head_moved = ui_drag_float2("##bone_head", &head.x, 0.005f, -10000.0f, 10000.0f, "%.3f");
      pressed(head_was);
      if (head_moved && !put_back(head)) {
        std::map<uint64_t, std::pair<float2, float2>> targets{{active->id, {head, tail}}};
        if (above_pose) {
          targets[above->id] = {above_pose->head, head};
        }
        armature_set_joints(armature, targets);
      }
      if (ImGui::IsItemHovered(ImGuiHoveredFlags_DelayNormal)) {
        ImGui::SetTooltip(above ? "Where the bone starts; connected, it is the parent's tail"
                                : "Where the bone starts (the bone layer's space)");
      }
      if (ImGui::IsItemDeactivatedAfterEdit()) {
        C.undo->push("Bone Head", doc);
      }
      /* A pin is one point: no tail and no length to show (its length is kept, hidden, for converting back). */
      if (!bone_is_pin(*active)) {
      ui_row_label("Tail");
      const bool tail_moved = ui_drag_float2("##bone_tail", &tail.x, 0.005f, -10000.0f, 10000.0f, "%.3f");
      pressed(tail_was);
      if (tail_moved && !put_back(tail)) {
        armature_set_joints(armature, {{active->id, {head, tail}}});
      }
      if (ImGui::IsItemHovered(ImGuiHoveredFlags_DelayNormal)) {
        ImGui::SetTooltip("Where the bone ends; connected children's heads follow it");
      }
      if (ImGui::IsItemDeactivatedAfterEdit()) {
        C.undo->push("Bone Tail", doc);
      }
      active = bone_find(armature, armature.active_bone);
      ui_row_label("Length");
      ui_drag_float("##bone_length", &active->length, 0.005f, 0.0f, 1000.0f, "%.3f");
      if (ImGui::IsItemDeactivatedAfterEdit()) {
        C.undo->push("Bone Length", doc);
      }
      }
    }
    else {
      /* Any other frame poses it, as a pose mode: Transform and Angle are the change from
       * the setup pose (0 at rest), Scale its scale; the keys keep the bone's own values. */
      const float setup_angle = bone_setup_angle(*active);
      keyed_field("Transform", "position", [&] {
        /* Local Location (Relations): along the bone as it rests; off, along its parent. */
        const bool local = active->local_location;
        float2 moved = local ? bone_transform_from_position(*active, active->position)
                             : active->position - active->setup_position;
        if (ui_drag_float2("##bone_position", &moved.x, 0.005f, -10000.0f, 10000.0f, "%.3f")) {
          active->position = local ? bone_position_from_transform(*active, moved) : active->setup_position + moved;
        }
        /* (What its keys hold too: worked out again from where it is, it comes out a hair off, which reads as an edit.) */
        ui_number_keeps("##bone_position", &active->position.x, 2);
        ui_number_keeps("##bone_change", &active->transform.x, 2);
        if (ImGui::IsItemHovered(ImGuiHoveredFlags_DelayNormal)) {
          ImGui::SetTooltip(local ? "How far its base has moved from setup, along the bone (X) and across (Y)"
                                  : "How far its base has moved from setup, along its parent's axes");
        }
        if (ImGui::IsItemDeactivatedAfterEdit()) {
          C.undo->push("Bone Transform", doc);
        }
      });
      keyed_field("Angle", "angle", [&] {
        degrees = (active->angle - setup_angle) * 180.0f / PI;
        if (ui_drag_float("##bone_angle", &degrees, 0.5f, -36000.0f, 36000.0f, "%.1f\xC2\xB0")) {
          active->angle = setup_angle + degrees * PI / 180.0f;
        }
        ui_number_keeps("##bone_angle", &active->angle);
        ui_number_keeps("##bone_turn", &active->turn);
        if (ImGui::IsItemHovered(ImGuiHoveredFlags_DelayNormal)) {
          ImGui::SetTooltip("How far it has turned from the setup pose");
        }
        if (ImGui::IsItemDeactivatedAfterEdit()) {
          C.undo->push("Bone Angle", doc);
        }
      });
      keyed_field("Scale", "scale", [&] {
        /* X across the bone, Y along it, the bone's own axes. */
        ui_drag_float2("##bone_scale", &active->scale.x, 0.01f, -100.0f, 100.0f, "%.3f");
        if (ImGui::IsItemHovered(ImGuiHoveredFlags_DelayNormal)) {
          ImGui::SetTooltip(pin ? "X: across the pin. Y: the way its tick points"
                                : "X: across the bone (its thickness). Y: along it (its length)");
        }
        if (ImGui::IsItemDeactivatedAfterEdit()) {
          C.undo->push("Bone Scale", doc);
        }
      });
    }
    /* A look target's Depth (Look At constraints aim at it): how far in front of the face it stands. */
    bool look_target = false;
    for (const Bone &b : armature.bones) {
      for (const BoneConstraint &bc : b.constraints) {
        look_target = look_target || (bc.type == BoneConstraintType::LookAt && bc.target == active->id);
      }
    }
    if (look_target) {
      keyed_field("Depth", "depth", [&] {
        if (ui_drag_float("##bone_depth", &active->depth, 0.005f, 0.001f, 10000.0f, "%.3f",
                             ImGuiSliderFlags_AlwaysClamp))
        {
          active->depth = std::max(active->depth, 0.001f);
        }
        if (ImGui::IsItemHovered(ImGuiHoveredFlags_DelayNormal)) {
          ImGui::SetTooltip("How far in front of the face this look target is (near: eyes cross)");
        }
        if (ImGui::IsItemDeactivatedAfterEdit()) {
          C.undo->push("Look Depth", doc);
        }
      });
    }
    ui_group_gap();
    ImGui::BeginDisabled(doc.frame_current != 0);
    ui_row_label("Strength");
    ui_drag_float("##bone_strength", &active->strength, 0.01f, 0.0f, 100.0f, "%.2f");
    if (ImGui::IsItemHovered(ImGuiHoveredFlags_DelayNormal | ImGuiHoveredFlags_AllowWhenDisabled)) {
      ImGui::SetTooltip("Reach for automatic weights (Setup frame only)");
    }
    if (ImGui::IsItemDeactivatedAfterEdit()) {
      C.undo->push("Bone Strength", doc);
    }
    ImGui::EndDisabled();
  }
  ui_panel_end();
}

static void props_label(const char *text)
{
  ui_row_label(text);
}

/* Three small swatches of a bone colour set's shades, from `at`, each `w` wide. */
static void color_set_swatches(ImDrawList *dl, ImVec2 at, float w, float h, const BoneColors &c)
{
  const Color shades[3] = {c.regular, c.select, c.active};
  for (int k = 0; k < 3; k++) {
    const Color &s = shades[k];
    dl->AddRectFilled(ImVec2(at.x + w * float(k), at.y), ImVec2(at.x + w * float(k + 1), at.y + h),
                      IM_COL32(int(s.r * 255.0f), int(s.g * 255.0f), int(s.b * 255.0f), 255));
  }
}

/* Bone Color (the colour sets, each with its regular, selected and active shades) and, for a custom set, its three
 * colours: rows of Viewport Display. */
/* A frame-high button drawn as two overlapping squares: copy. */
static bool copy_icon_button(const char *id, const char *tooltip)
{
  const float h = ImGui::GetFrameHeight();
  const ImVec2 at = ImGui::GetCursorScreenPos();
  const bool pressed = ImGui::Button(id, ImVec2(h, h));
  ImDrawList *dl = ImGui::GetWindowDrawList();
  const ImU32 icon = ui_col(UiColor::Text);
  const float s = h * 0.24f;
  const ImVec2 c(at.x + h * 0.5f, at.y + h * 0.5f);
  dl->AddRect(ImVec2(c.x - s, c.y - s * 0.4f), ImVec2(c.x + s * 0.6f, c.y + s * 1.2f), icon, 1.0f, 0, 1.2f);
  dl->AddRect(ImVec2(c.x - s * 0.4f, c.y - s * 1.2f), ImVec2(c.x + s * 1.2f, c.y + s * 0.4f), icon, 1.0f, 0, 1.2f);
  if (ImGui::IsItemHovered(ImGuiHoveredFlags_DelayNormal)) {
    ImGui::SetTooltip("%s", tooltip);
  }
  return pressed;
}

static void bone_color_rows(Context &C, Bone &bone)
{
  Document &doc = *C.document;
  Bone *active = &bone;
  const ImGuiStyle &style = ImGui::GetStyle();
  const float h = ImGui::GetFrameHeight();
  props_label("Bone Color");
  {
    const float copy_w = h + style.ItemInnerSpacing.x;
    ImGui::SetNextItemWidth(-copy_w);
    const float sw = h * 0.42f;
    const char *current = bone_color_set_name(active->color_set);
    if (ImGui::BeginCombo("##bone_color", "", ImGuiComboFlags_CustomPreview)) {
      for (int set = 0; set <= BONE_COLOR_CUSTOM; set++) {
        ImGui::PushID(set);
        const ImVec2 row = ImGui::GetCursorScreenPos();
        const bool chosen = ImGui::Selectable("##set", set == active->color_set, 0, ImVec2(0, ImGui::GetTextLineHeight()));
        const float text_x = row.x + (set > 0 && set < BONE_COLOR_CUSTOM ? sw * 3.0f + style.ItemInnerSpacing.x : 0.0f);
        if (set > 0 && set < BONE_COLOR_CUSTOM) {
          color_set_swatches(ImGui::GetWindowDrawList(), row, sw, ImGui::GetTextLineHeight(), bone_color_set(set));
        }
        ImGui::GetWindowDrawList()->AddText(ImVec2(text_x, row.y), ImGui::GetColorU32(ImGuiCol_Text),
                                            bone_color_set_name(set));
        if (chosen && set != active->color_set) {
          bone_set_color_set(*active, set);
          C.undo->push("Bone Color", doc);
        }
        ImGui::PopID();
      }
      ImGui::EndCombo();
    }
    if (ImGui::BeginComboPreview()) {
      float x = ImGui::GetCursorScreenPos().x;
      if (active->color_set > 0) {
        color_set_swatches(ImGui::GetWindowDrawList(), ImGui::GetCursorScreenPos(), sw, ImGui::GetTextLineHeight(),
                           bone_colors(*active));
        x += sw * 3.0f + style.ItemInnerSpacing.x;
      }
      ImGui::GetWindowDrawList()->AddText(ImVec2(x, ImGui::GetCursorScreenPos().y), ImGui::GetColorU32(ImGuiCol_Text),
                                          current);
      ImGui::EndComboPreview();
    }
    if (ImGui::IsItemHovered(ImGuiHoveredFlags_DelayNormal)) {
      ImGui::SetTooltip("The bone's colours: regular, selected and active");
    }
    ImGui::SameLine(0.0f, style.ItemInnerSpacing.x);
    if (copy_icon_button("##copy_bone_color",
                         "Copy Bone Color to Selected bones and drawings"))
    {
      operator_call(C, "armature.copy_bone_color_to_selected");
    }
  }
  if (active->color_set == BONE_COLOR_CUSTOM) {
    props_label("Custom Colors");
    static const char *const shade_names[] = {"Regular", "Select", "Active"};
    const float gap = 1.0f;
    const float w = (ImGui::GetContentRegionAvail().x - 2.0f * gap) / 3.0f;
    for (int k = 0; k < 3; k++) {
      if (k > 0) {
        ImGui::SameLine(0.0f, gap);
      }
      Color &c = active->custom_colors[size_t(k)];
      float rgba[4] = {c.r, c.g, c.b, 1.0f};
      bool finished = false;
      if (ui_color_edit(shade_names[k], rgba, false, &finished, 0.0f, w, false)) {
        c = {rgba[0], rgba[1], rgba[2], 1.0f};
      }
      if (ImGui::IsItemHovered(ImGuiHoveredFlags_DelayNormal)) {
        ImGui::SetTooltip("%s", k == 0 ? "Regular: the bone as it is drawn" : k == 1 ? "Select: when it is selected"
                                                                                    : "Active: when it is the active bone");
      }
      if (finished) {
        C.undo->push("Bone Custom Color", doc);
      }
    }
  }
}

/* A drawing's colour with its bones (Color, and Custom's shades), set on every one of `drawings` (the first's shown):
 * the Bone tab's Drawing panel and the Layer tab's Bone Group panel. `where` ends its tooltip, saying which drawings
 * it goes to; `copy_button`: Copy Color to Selected beside it. */
static void drawing_color_rows(Context &C, const std::vector<Layer *> &drawings, const char *label, const char *where,
                               bool copy_button, bool layer_tab = false)
{
  /* The Layer tab's rows, as its properties' (ui_row); the Bone tab's as its other rows (props_label). */
  const auto row = [&](const char *text, const std::function<void(float)> &body) {
    if (layer_tab) {
      ui_row(text, body);
    }
    else {
      props_label(text);
      body(ImGui::GetContentRegionAvail().x);
    }
  };
  Document &doc = *C.document;
  Layer &first = *drawings.front();
  std::string ids;
  for (const Layer *l : drawings) {
    ids += (ids.empty() ? "" : ",") + std::to_string(l->id);
  }
  const ImGuiStyle &style = ImGui::GetStyle();
  const float sw = ImGui::GetFrameHeight() * 0.42f;
  row(label, [&](float width) {
    ImGui::SetNextItemWidth(copy_button ? width - (ImGui::GetFrameHeight() + style.ItemInnerSpacing.x) : width);
    if (ImGui::BeginCombo("##drawing_color", "", ImGuiComboFlags_CustomPreview)) {
      for (int set = 0; set <= BONE_COLOR_CUSTOM; set++) {
        ImGui::PushID(set);
        const ImVec2 row = ImGui::GetCursorScreenPos();
        const bool chosen = ImGui::Selectable("##set", set == first.color_set, 0, ImVec2(0, ImGui::GetTextLineHeight()));
        const bool theme = set > 0 && set < BONE_COLOR_CUSTOM;
        if (theme) {
          color_set_swatches(ImGui::GetWindowDrawList(), row, sw, ImGui::GetTextLineHeight(), bone_color_set(set));
        }
        ImGui::GetWindowDrawList()->AddText(ImVec2(row.x + (theme ? sw * 3.0f + style.ItemInnerSpacing.x : 0.0f), row.y),
                                            ImGui::GetColorU32(ImGuiCol_Text), bone_color_set_name(set));
        if (chosen) {
          operator_call(C, "layer.color_set", {{"color_set", bone_color_set_identifier(set)}, {"layers", ids}});
        }
        ImGui::PopID();
      }
      ImGui::EndCombo();
    }
    if (ImGui::BeginComboPreview()) {
      float x = ImGui::GetCursorScreenPos().x;
      if (first.color_set > 0) {
        color_set_swatches(ImGui::GetWindowDrawList(), ImGui::GetCursorScreenPos(), sw, ImGui::GetTextLineHeight(),
                           layer_colors(first));
        x += sw * 3.0f + style.ItemInnerSpacing.x;
      }
      ImGui::GetWindowDrawList()->AddText(ImVec2(x, ImGui::GetCursorScreenPos().y), ImGui::GetColorU32(ImGuiCol_Text),
                                          bone_color_set_name(first.color_set));
      ImGui::EndComboPreview();
    }
    if (ImGui::IsItemHovered(ImGuiHoveredFlags_DelayNormal)) {
      ImGui::SetTooltip("The colours its wires and points are drawn in.\n%s", where);
    }
    if (copy_button) {
      ImGui::SameLine(0.0f, style.ItemInnerSpacing.x);
      if (copy_icon_button("##copy_drawing_color",
                           "Copy Color to Selected bones and drawings"))
      {
        operator_call(C, "layer.copy_color_to_selected", {{"layer", std::to_string(first.id)}});
      }
    }
  });
  if (first.color_set == BONE_COLOR_CUSTOM) {
    row("Custom Colors", [&](float width) {
      static const char *const shade_names[] = {"Regular", "Select", "Active"};
      const float gap = 1.0f;
      const float w = (width - 2.0f * gap) / 3.0f;
      for (int k = 0; k < 3; k++) {
        if (k > 0) {
          ImGui::SameLine(0.0f, gap);
        }
        const Color c = first.custom_colors[size_t(k)];
        float rgba[4] = {c.r, c.g, c.b, 1.0f};
        bool finished = false;
        /* Each drawing's own as the edit began, by layer: given up, they go back to those. */
        static std::map<uint64_t, Color> was;
        const bool changed = ui_color_edit(shade_names[k], rgba, false, &finished, 0.0f, w, false);
        if (ui_color_edit_began()) {
          was.clear();
          for (const Layer *l : drawings) {
            was[l->id] = l->custom_colors[size_t(k)];
          }
        }
        if (changed) {
          for (Layer *l : drawings) {
            if (l->color_set == BONE_COLOR_CUSTOM) {
              const auto own = ui_color_edit_given_back() ? was.find(l->id) : was.end();
              l->custom_colors[size_t(k)] = own != was.end() ? own->second : Color{rgba[0], rgba[1], rgba[2], 1.0f};
            }
          }
        }
        if (ImGui::IsItemHovered(ImGuiHoveredFlags_DelayNormal)) {
          ImGui::SetTooltip("%s", k == 0   ? "Regular: its wires and points as they are drawn"
                                  : k == 1 ? "Select: where picked"
                                           : "Active: kept for bones it is copied to");
        }
        if (finished) {
          C.undo->push("Drawing Custom Color", doc);
        }
      }
    });
  }
}

/* The Bone tab as Drawing: with a bone layer worked in and only points of the drawings edited with its bones picked, those
 * drawings' colour with the bones and their collections (the first's shown; edits go to them all). */
static void selected_points_panel(Context &C, const std::vector<Layer *> &layers);

static void bone_tab_drawing_panels(Context &C, const std::vector<Layer *> &drawings)
{
  Layer &first = *drawings.front();
  std::string others;
  for (const Layer *l : drawings) {
    if (l != &first) {
      others += (others.empty() ? "" : ",") + std::to_string(l->id);
    }
  }
  const std::string header = drawings.size() > 1 ? first.name + " +" + std::to_string(drawings.size() - 1) : first.name;
  if (ui_panel_begin("Drawing", header, 0u)) {
    drawing_color_rows(C, drawings, "Color", "Set on every drawing with points picked", true);
    ui_panel_end();
  }
  selected_points_panel(C, drawings);
  if (ui_collapsing_header("Collections", true)) {
    collection_chips(C, first.collections, "layer.collection_link",
                     {{"layer", std::to_string(first.id)}, {"layers", others}}, "every picked layer", nullptr, &first);
  }
}

/* Bone > Viewport Display: what the bone is drawn as (Bone, Pin or another layer's
 * drawing) and its colour set. Only how it looks, so any frame. */
static void bone_display_panel(Context &C, Layer &armature)
{
  Document &doc = *C.document;
  Bone *active = bone_find(armature, armature.active_bone);
  if (!active || !ui_panel_begin("Viewport Display")) {
    return;
  }
  const ImGuiStyle &style = ImGui::GetStyle();
  const float h = ImGui::GetFrameHeight();
  const bool controller = bone_is_controller(*active);
  /* Colour first, on every bone type: it colours the bone, pin or knob and box whatever its shape. */
  bone_color_rows(C, *active);

  ui_group_gap();
  /* Shape: Bone | Custom, as tabs (on a pin, Bone is its pin). */
  props_label("Shape");
  {
    const bool pin = bone_is_pin(*active);
    const char *const names[] = {pin ? "Pin" : "Bone", "Custom"};
    const char *const tips[] = {pin ? "Drawn as a pin" : "Drawn as a bone",
                                "Drawn as a vector layer's drawing, where that layer sits at rest"};
    const float gap = 1.0f;
    const float w = (ImGui::GetContentRegionAvail().x - gap) / 2.0f;
    ImGui::PushStyleVar(ImGuiStyleVar_ItemSpacing, ImVec2(gap, style.ItemSpacing.y));
    for (int k = 0; k < 2; k++) {
      if (k > 0) {
        ImGui::SameLine();
      }
      const bool on = int(active->shape) == k;
      if (on) {
        const ImVec4 blue = ImGui::GetStyleColorVec4(ImGuiCol_ButtonActive);
        ImGui::PushStyleColor(ImGuiCol_Button, blue);
        ImGui::PushStyleColor(ImGuiCol_ButtonHovered, ImVec4(blue.x * 1.15f, blue.y * 1.15f, blue.z * 1.15f, blue.w));
      }
      if (ImGui::Button(names[k], ImVec2(w, 0.0f)) && !on) {
        active->shape = BoneShape(k);
        C.undo->push("Bone Shape", doc);
      }
      if (on) {
        ImGui::PopStyleColor(2);
      }
      if (ImGui::IsItemHovered(ImGuiHoveredFlags_DelayNormal)) {
        ImGui::SetTooltip("%s\n(Shown with Overlays > Custom Bone Shapes on)", tips[k]);
      }
    }
    ImGui::PopStyleVar();
  }
  if (bone_is_pin(*active) && active->shape != BoneShape::Custom) {
    props_label("Pin Size");
    ui_drag_float("##pin_size", &active->pin_size, 0.01f, 0.1f, 20.0f, "%.2f", ImGuiSliderFlags_AlwaysClamp);
    if (ImGui::IsItemHovered(ImGuiHoveredFlags_DelayNormal)) {
      ImGui::SetTooltip("Size at scale 1 against the standard pin, the same at any zoom");
    }
    if (ImGui::IsItemDeactivatedAfterEdit()) {
      C.undo->push("Pin Size", doc);
    }
  }
  if (active->shape == BoneShape::Custom) {
    /* The layer: a list to pick from (or drop a layer from the Layers editor), the eyedropper,
     * and a button that clears it. */
    props_label("Layer");
    const Layer *shape_layer = active->shape_layer ? layer_find(doc, active->shape_layer) : nullptr;
    const bool missing = active->shape_layer != 0 && !shape_layer;
    const float buttons = h * (active->shape_layer ? 2.0f : 1.0f) + style.ItemInnerSpacing.x * (active->shape_layer ? 2.0f : 1.0f);
    ImGui::SetNextItemWidth(-buttons);
    if (missing) {
      ImGui::PushStyleColor(ImGuiCol_Text, ui_col(UiColor::MeaningErrorText));
    }
    const std::string preview = shape_layer ? shape_layer->name : missing ? "(missing layer)" : "";
    const bool open = ImGui::BeginCombo("##shape_layer", preview.c_str());
    if (missing) {
      ImGui::PopStyleColor();
    }
    if (preview.empty() && !open) {
      /* A placeholder, as an empty object field shows. */
      const ImVec2 min = ImGui::GetItemRectMin();
      ImGui::GetWindowDrawList()->AddText(ImVec2(min.x + style.FramePadding.x, min.y + style.FramePadding.y),
                                          ImGui::GetColorU32(ImGuiCol_TextDisabled), "Layer");
    }
    if (open) {
      for (const Layer *l : document_layers_flat(doc)) {
        if (l->type != LayerType::Vector) {
          continue;
        }
        if (ImGui::Selectable(l->name.c_str(), l->id == active->shape_layer)) {
          active->shape_layer = l->id;
          C.undo->push("Bone Shape Layer", doc);
        }
      }
      ImGui::EndCombo();
    }
    if (ImGui::BeginDragDropTarget()) {
      if (const ImGuiPayload *payload = ImGui::AcceptDragDropPayload("OANIM_LAYER")) {
        uint64_t id = 0;
        std::memcpy(&id, payload->Data, sizeof(id));
        const Layer *dropped = layer_find(doc, id);
        if (dropped && dropped->type == LayerType::Vector) {
          active->shape_layer = id;
          C.undo->push("Bone Shape Layer", doc);
        }
      }
      ImGui::EndDragDropTarget();
    }
    if (ImGui::IsItemHovered(ImGuiHoveredFlags_DelayNormal)) {
      ImGui::SetTooltip("The vector layer drawn as the bone (pick, drop or eyedropper)");
    }
    ImGui::SameLine(0.0f, style.ItemInnerSpacing.x);
    const ImVec2 at = ImGui::GetCursorScreenPos();
    if (ImGui::Button("##shape_eyedropper", ImVec2(h, h))) {
      ui_layer_eyedropper_start(armature.id, active->id);
    }
    ui_eyedropper_icon(ImGui::GetWindowDrawList(), ImVec2(at.x + h * 0.5f, at.y + h * 0.5f), h * 0.32f,
                       ui_col(UiColor::Text));
    if (ImGui::IsItemHovered(ImGuiHoveredFlags_DelayNormal)) {
      ImGui::SetTooltip("Eyedropper: click a layer (Esc cancels)");
    }
    if (active->shape_layer) {
      ImGui::SameLine(0.0f, style.ItemInnerSpacing.x);
      if (ui_icon_button("X##clear_shape_layer", "remove", h, h)) {
        active->shape_layer = 0;
        C.undo->push("Bone Shape Layer", doc);
      }
      if (ImGui::IsItemHovered(ImGuiHoveredFlags_DelayNormal)) {
        ImGui::SetTooltip("Clear: drawn as a bone until a layer is picked");
      }
    }
  }

  if (controller) {
    /* The box: when it shows (the knob always does; only how it looks, so any frame) and how big a frame is. */
    ui_group_gap();
    ImGui::TableNextRow();
    ImGui::TableSetColumnIndex(0);
    ImGui::AlignTextToFramePadding();
    ImGui::TextDisabled("Box");
    props_label("Show");
    static const char *const shows[] = {"Always", "When Selected", "Never"};
    const int show = int(active->controller_box_show);
    if (ImGui::BeginCombo("##controller_box_show", shows[show])) {
      for (int k = 0; k < 3; k++) {
        if (ImGui::Selectable(shows[k], k == show) && k != show) {
          active->controller_box_show = ControllerBoxShow(k);
          C.undo->push("Show Box", doc);
        }
      }
      ImGui::EndCombo();
    }
    if (ImGui::IsItemHovered(ImGuiHoveredFlags_DelayNormal)) {
      ImGui::SetTooltip("When the box shows: always, when selected, or never");
    }
  }
  ui_panel_end();
}

/* The keyframe button for some of a layer's channels, on the next row. */
/* Some channels' pin, for the key button's menu: -1 none (not animated and not pinned), 0 not pinned, 1 pinned. */
static int pin_state(Layer &layer, const std::vector<std::string> &paths, int key_state)
{
  bool pinned = false;
  for (const std::string &p : paths) {
    pinned = pinned || layer_channel_pinned(layer, p);
  }
  return pinned ? 1 : key_state > 0 ? 0 : -1;
}

/* Pins or unpins channels (from their key button's menu). */
static void pin_toggle(Context &C, uint64_t layer, const std::string &paths, int pin)
{
  operator_call(C, "anim.channel_pin", {{"layer", std::to_string(layer)}, {"paths", paths}, {"pinned", pin == 1 ? "0" : "1"}});
}

static void key_next(Context &C, Layer &layer, std::vector<std::string> paths)
{
  const int state = fields_key_state(*C.document, layer, paths);
  const int pin = pin_state(layer, paths, state);
  std::string joined;
  for (const std::string &p : paths) {
    joined += (joined.empty() ? "" : "|") + p;
  }
  const uint64_t id = layer.id;
  ui_key_next(
      state,
      [&C, id, joined]() {
        operator_call(C, "anim.keyframe_toggle", {{"layer", std::to_string(id)}, {"paths", joined}});
      },
      pin, [&C, id, joined, pin]() { pin_toggle(C, id, joined, pin); }, id, paths.empty() ? std::string() : paths.front());
}

/* For a layer inside a bone layer: a bone it follows as a whole (Parent to Bone), or, for a
 * drawing, how its points are weighted to the bones. */
/* --- Changed on a reference ----------------------------------------------------------------------
 * A value a reference has changed from its original shows teal (overridden), and
 * right-clicking its row offers Reset to Original and Push to Original. The same
 * two words are used everywhere: Reset (back to the original) and Push (written into it). */

static const ImVec4 CHANGED_BG(0.09f, 0.31f, 0.32f, 1.0f), CHANGED_HOVER(0.12f, 0.40f, 0.41f, 1.0f),
    CHANGED_ACTIVE(0.15f, 0.48f, 0.49f, 1.0f);
static const ImVec4 CHANGED_TEXT(0.42f, 0.86f, 0.82f, 1.0f);

/* Tints the widgets after it teal while `on`. */
static bool changed_begin(bool on)
{
  if (on) {
    ImGui::PushStyleColor(ImGuiCol_FrameBg, CHANGED_BG);
    ImGui::PushStyleColor(ImGuiCol_FrameBgHovered, CHANGED_HOVER);
    ImGui::PushStyleColor(ImGuiCol_FrameBgActive, CHANGED_ACTIVE);
    ImGui::PushStyleColor(ImGuiCol_Button, CHANGED_BG);
    ImGui::PushStyleColor(ImGuiCol_ButtonHovered, CHANGED_HOVER);
    ImGui::PushStyleColor(ImGuiCol_ButtonActive, CHANGED_ACTIVE);
  }
  return on;
}

/* Ends the tint, and offers Reset and Push on a right-click anywhere on the row (in a panel's
 * table). `reset` and `push` are the operator calls for this change (`push` empty: it can't go
 * to the original). */
static void changed_end(Context &C, bool on, const char *id, const std::vector<OpArgs> &reset,
                        const std::vector<OpArgs> &push = {})
{
  if (!on) {
    return;
  }
  ImGui::PopStyleColor(6);
  const bool row_hovered = ImGui::GetCurrentTable() && ImGui::TableGetHoveredRow() == ImGui::TableGetRowIndex();
  if (row_hovered && ImGui::IsMouseClicked(ImGuiMouseButton_Right) && !ui_driver_menu_opened_this_frame()) {
    ImGui::OpenPopup(id);
  }
  if (row_hovered && !ImGui::IsPopupOpen(id) && ImGui::IsMouseHoveringRect(ImGui::GetItemRectMin(), ImGui::GetItemRectMax())) {
    ImGui::SetItemTooltip("Changed on this copy (right-click to reset or push it)");
  }
  if (ui_menu_begin(id)) {
    ImGui::TextDisabled("Changed on this copy");
    if (ui_menu_item("Reset to Original")) {
      for (const OpArgs &args : reset) {
        operator_call(C, "layer.reference_revert", args);
      }
    }
    if (ImGui::IsItemHovered(ImGuiHoveredFlags_DelayNormal)) {
      ImGui::SetTooltip("Drop this change: it follows the original again");
    }
    ImGui::BeginDisabled(push.empty());
    if (ui_menu_item("Push to Original")) {
      for (const OpArgs &args : push) {
        operator_call(C, "layer.reference_apply", args);
      }
    }
    ImGui::EndDisabled();
    if (ImGui::IsItemHovered(ImGuiHoveredFlags_DelayNormal | ImGuiHoveredFlags_AllowWhenDisabled)) {
      ImGui::SetTooltip(push.empty() ? "This stays the copy's own" : "Write it into the original, so it and every copy get it");
    }
    ui_menu_end();
  }
}

/* The Actions panel, laid out as a list of shape keys: Mainline, then every action of the bone layer, each with what kind it
 * is, its Frame (0: not playing) and its checkbox (unchecked: muted); fixes indented under the action bone action
 * that drives them last. The row being edited is the one picked. Under the list, the picked action's Loop, length
 * and what it is linked to. */
static void actions_panel_body(Context &C, Layer &armature);

static void actions_panel(Context &C, Layer &armature)
{
  if (!ui_collapsing_header("Actions", true)) {
    return;
  }
  /* Its list's widgets are named as Bone Collections' are, in the same window. */
  ImGui::PushID("##actions_panel");
  actions_panel_body(C, armature);
  ImGui::PopID();
}

static void actions_panel_body(Context &C, Layer &armature)
{
  Document &doc = *C.document;
  const ImGuiStyle &style = ImGui::GetStyle();
  const float h = ImGui::GetFrameHeight();
  const float row_h = h + 2.0f;
  struct ListState {
    float rows = 6.0f;
    bool filter_open = false;
    std::string filter;
    std::string renaming;
    std::string rename_text;
  };
  static std::map<uint64_t, ListState> states;
  ListState &st = states[armature.id];
  const bool editing_here = !doc.action.empty() && doc.action_layer == armature.id;
  const std::string picked = editing_here ? doc.action : std::string();
  /* Frames are set on the mainline: inside an action every Frame channel holds that action's keys. */
  const bool frames_editable = doc.action.empty() && doc.frame_current != 0;
  const auto tip = [](const char *text) {
    if (ImGui::IsItemHovered(ImGuiHoveredFlags_DelayNormal | ImGuiHoveredFlags_AllowWhenDisabled)) {
      ImGui::SetTooltip("%s", text);
    }
  };
  const OpArgs::value_type layer_arg = {"layer", std::to_string(armature.id)};

  std::vector<std::pair<std::string, int>> rows = {{"", 0}};
  for (const std::string &name : armature.actions) {
    rows.push_back({name, 0});
  }

  const float side = h + style.ItemSpacing.x;
  const float list_w = ImGui::GetContentRegionAvail().x - side;
  const ImVec2 list_min = ImGui::GetCursorScreenPos();
  ImGui::BeginChild("##actions", ImVec2(list_w, st.rows * row_h + style.WindowPadding.y), ImGuiChildFlags_Borders);
  ImDrawList *dl = ImGui::GetWindowDrawList();
  const ImU32 icon_col = ui_col(UiColor::Text, 200);
  const ImU32 linked_col = ImGui::ColorConvertFloat4ToU32(CHANGED_TEXT);
  std::string doomed;
  for (const auto &[name, indent] : rows) {
    if (!st.filter.empty() && !name.empty() && name.find(st.filter) == std::string::npos) {
      continue;
    }
    ImGui::PushID(name.empty() ? "##mainline" : name.c_str());
    const ImVec2 row = ImGui::GetCursorScreenPos();
    const float w = ImGui::GetContentRegionAvail().x;
    const float frame_w = name.empty() ? 0.0f : h * 2.6f;
    const float right_w = name.empty() ? 0.0f : frame_w + ui_key_button_width() + h + style.ItemSpacing.x;
    const float icon_x = row.x + style.FramePadding.x + float(indent) * h * 0.8f;
    const float text_x = icon_x + h * 0.8f;
    const float cy = row.y + (row_h - 2.0f) * 0.5f;
    const Bone *holder = nullptr;
    const ActionFrameBy by = name.empty() ? ActionFrameBy::Own : action_frame_by(armature, name, &holder);
    if (!name.empty() && st.renaming == name) {
      ImGui::SetCursorScreenPos(ImVec2(text_x, row.y));
      ImGui::SetNextItemWidth(w - right_w - (text_x - row.x));
      if (ImGui::IsWindowAppearing() || !ImGui::IsAnyItemActive()) {
        ImGui::SetKeyboardFocusHere();
      }
      ui_input_text("##rename", &st.rename_text, ImGuiInputTextFlags_AutoSelectAll);
      if (ImGui::IsItemDeactivated()) {
        if (!st.rename_text.empty() && st.rename_text != name) {
          operator_call(C, "anim.action_rename", {layer_arg, {"name", name}, {"to", st.rename_text}});
        }
        st.renaming.clear();
      }
    }
    else {
      /* The one being edited, in the lists' blue (the theme's selected rows are near the background). */
      if (name == picked) {
        dl->AddRectFilled(row, ImVec2(row.x + w, row.y + row_h - 2.0f), ui_col(UiColor::AccentListsFill), 3.0f);
      }
      ImGui::SetNextItemAllowOverlap();
      if (ImGui::Selectable("##row", false, ImGuiSelectableFlags_AllowDoubleClick, ImVec2(w - right_w, row_h - 2.0f)))
      {
        if (ImGui::IsMouseDoubleClicked(ImGuiMouseButton_Left) && !name.empty() && by != ActionFrameBy::Bone) {
          st.renaming = name;
          st.rename_text = name;
        }
        else if (name != picked) {
          operator_call(C, "anim.action_set", {layer_arg, {"name", name}});
        }
      }
      if (ImGui::IsItemHovered(ImGuiHoveredFlags_DelayNormal)) {
        const char *kind = name.empty()               ? "The bone layer's own animation: no action edited"
                           : by == ActionFrameBy::Own  ? "An action. It plays at its Frame, keyable on the mainline"
                           : by == ActionFrameBy::Bone ? "An action bone action, played by how its bone moves"
                           : by == ActionFrameBy::Knob ? "A controller's action, played by its knob"
                                                       : "A fix: it plays by itself as its action bones turn together";
        /* (The whole name first, where the row cuts it off.) */
        const bool cut = text_x + ImGui::CalcTextSize(name.c_str()).x > row.x + w - right_w;
        ImGui::SetTooltip("%s%s%s\nClick to edit it in the timeline%s; right-click for more", cut ? name.c_str() : "",
                          cut ? "\n" : "", kind,
                          name.empty() || by == ActionFrameBy::Bone ? "" : ", double-click to rename");
      }
      if (!name.empty() && ImGui::BeginPopupContextItem("##action_menu")) {
        ImGui::TextDisabled("%s", name.c_str());
        ImGui::Separator();
        if (by != ActionFrameBy::Bone && ImGui::MenuItem("Rename")) {
          st.renaming = name;
          st.rename_text = name;
        }
        if (ImGui::MenuItem("Delete")) {
          doomed = name;
        }
        ImGui::EndPopup();
      }
      const bool muted = !name.empty() && action_muted(armature, name);
      if (!name.empty()) {
        /* Posed on frame 0: marked, as an action measured from there adds it even at rest. */
        static std::map<std::pair<uint64_t, std::string>, std::pair<uint64_t, bool>> posed;
        auto &[revision, on] = posed[{armature.id, name}];
        if (revision != revision_latest()) {
          revision = revision_latest();
          on = action_posed(doc, armature, name);
        }
        if (on) {
          const char *mark = "posed on frame 0";
          const float mark_w = ImGui::CalcTextSize(mark).x;
          const float mark_x = row.x + w - right_w - mark_w - style.ItemSpacing.x;
          if (mark_x > text_x + ImGui::CalcTextSize(name.c_str()).x + style.ItemSpacing.x) {
            dl->AddText(ImVec2(mark_x, row.y + style.FramePadding.y), ui_col(UiColor::CanvasPoseFrame), mark);
          }
        }
      }
      row_name(dl, ImVec2(text_x, row.y + style.FramePadding.y), row.x + w - right_w,
               ImGui::GetColorU32(muted ? ImGuiCol_TextDisabled : ImGuiCol_Text), name.empty() ? "Mainline" : name);
    }
    /* What kind it is: a dot for its own Frame, a dial for a bone, a box with its knob for a controller, a diamond
     * for a fix; the mainline a line. */
    const ImVec2 ic(icon_x + h * 0.3f, cy);
    const float r = h * 0.22f;
    if (name.empty()) {
      dl->AddLine(ImVec2(ic.x - r, ic.y), ImVec2(ic.x + r, ic.y), icon_col, 1.5f);
    }
    else if (by == ActionFrameBy::Own) {
      dl->AddCircleFilled(ic, r * 0.6f, icon_col);
    }
    else if (by == ActionFrameBy::Bone) {
      dl->AddCircle(ic, r, linked_col, 0, 1.3f);
      dl->AddLine(ic, ImVec2(ic.x + r * 0.7f, ic.y - r * 0.7f), linked_col, 1.3f);
    }
    else if (by == ActionFrameBy::Knob) {
      dl->AddRect(ImVec2(ic.x - r, ic.y - r), ImVec2(ic.x + r, ic.y + r), linked_col, 0.0f, 0, 1.3f);
      dl->AddCircleFilled(ic, r * 0.35f, linked_col);
    }
    else {
      dl->AddQuad(ImVec2(ic.x, ic.y - r), ImVec2(ic.x + r, ic.y), ImVec2(ic.x, ic.y + r), ImVec2(ic.x - r, ic.y),
                  ImGui::ColorConvertFloat4ToU32(ImGui::ColorConvertU32ToFloat4(UI_FIX_COLOR)), 1.3f);
    }
    if (!name.empty()) {
      /* Its Frame, the key button, and whether it plays. */
      ImGui::SameLine(w - right_w + style.ItemSpacing.x);
      std::string path = action_frame_path(name);
      const BoneDrive drive = by == ActionFrameBy::Bone ? action_bone_drive(armature, name) : BoneDrive::Turn;
      const bool slides = by == ActionFrameBy::Knob || drive == BoneDrive::SlideX || drive == BoneDrive::SlideY;
      if (holder) {
        path = "bones[\"" + holder->name + "\"]." +
               (slides ? "position" : drive == BoneDrive::Size ? "scale" : "angle");
      }
      const int state = by == ActionFrameBy::Fix ? 0 : fields_key_state(doc, armature, {path});
      ImGui::SetNextItemWidth(frame_w);
      if (by == ActionFrameBy::Fix) {
        const std::string text = std::to_string(int(std::lround(action_frame_shown(armature, name) * 100.0f))) + "%";
        ImGui::BeginDisabled();
        ImGui::Button(text.c_str(), ImVec2(frame_w, 0.0f));
        ImGui::EndDisabled();
        tip("How much of the fix plays now: it follows its action bones");
      }
      else {
        /* What a drag let go of with Esc or a right click puts back: a bone can't always be put where it was by a Frame, and
         * an action never given one has none. */
        static std::vector<ActionPlay> plays_before;
        static std::vector<Bone> bones_before;
        const int pushed = ui_key_tint_push(state);
        float frame = action_frame_shown(armature, name);
        ImGui::BeginDisabled(!frames_editable);
        const bool dragged = ui_drag_float("##frame", &frame, 0.1f, 0.0f, 100000.0f, "%.1f", ImGuiSliderFlags_AlwaysClamp);
        if (ImGui::IsItemActivated()) {
          plays_before = armature.action_plays;
          bones_before = armature.bones;
        }
        const bool let_go = ImGui::IsItemDeactivated() &&
                            (ImGui::IsKeyPressed(ImGuiKey_Escape) || ImGui::IsMouseClicked(ImGuiMouseButton_Right));
        if (let_go && bones_before.size() == armature.bones.size()) {
          armature.action_plays = plays_before;
          armature.bones = bones_before;
        }
        else if (dragged) {
          action_frame_set(armature, name, frame);
        }
        ImGui::EndDisabled();
        ImGui::PopStyleColor(pushed);
        if (ImGui::IsItemDeactivatedAfterEdit() && !let_go) {
          C.undo->push("Action Frame", doc);
        }
        tip(!doc.action.empty()         ? "Frames are set on the mainline"
            : doc.frame_current == 0     ? "Nothing plays on frame 0, the setup pose: go to another frame"
            : by == ActionFrameBy::Own   ? "The frame it plays (0: not playing); keyable"
            : by == ActionFrameBy::Bone  ? (drive == BoneDrive::Size ? "Set by its bone's size; changing it sizes the bone"
                                           : slides ? "Set by its bone's slide; changing it slides the bone"
                                                    : "Set by its bone's turn; changing it turns the bone")
                                         : "Set by its knob; changing it moves the knob");
        ImGui::SameLine(0.0f, 2.0f);
        ImGui::BeginDisabled(!frames_editable);
        if (ui_key_button("##key", state)) {
          if (by == ActionFrameBy::Own) {
            /* (One never given a Frame has nothing to key yet.) */
            action_play_ensure(armature, name);
          }
          operator_call(C, "anim.keyframe_toggle", {layer_arg, {"paths", path}});
        }
        ImGui::EndDisabled();
      }
      ImGui::SameLine(w - h + style.FramePadding.x);
      bool plays = !action_muted(armature, name);
      if (ImGui::Checkbox("##plays", &plays)) {
        operator_call(C, "anim.action_play_set", {layer_arg, {"name", name}, {"mute", plays ? "0" : "1"}});
      }
      tip("Unchecked: muted (its keys are kept)");
    }
    else {
      ImGui::Dummy(ImVec2(0.0f, 0.0f));
    }
    ImGui::SetCursorScreenPos(ImVec2(row.x, row.y + row_h));
    ImGui::PopID();
  }
  if (armature.actions.empty()) {
    ImGui::TextDisabled("No actions yet: + adds one");
  }
  ImGui::Dummy(ImVec2(0.0f, 0.0f));
  ImGui::EndChild();
  if (!doomed.empty()) {
    operator_call(C, "anim.action_delete", {layer_arg, {"name", doomed}});
    return;
  }
  const ImVec2 list_max = ImGui::GetItemRectMax();

  /* Beside the list: +, -, the menu, and up and down. */
  ImGui::SetCursorScreenPos(ImVec2(list_min.x + list_w + style.ItemSpacing.x, list_min.y));
  ImGui::BeginGroup();
  if (ui_icon_button("+", "plus", h, h)) {
    operator_call(C, "anim.action_new", {layer_arg});
  }
  tip("Add an action and start editing it");
  ImGui::BeginDisabled(picked.empty());
  if (ui_icon_button("-", "minus", h, h)) {
    operator_call(C, "anim.action_delete", {layer_arg, {"name", picked}});
  }
  ImGui::EndDisabled();
  tip(picked.empty() ? "The mainline can't be deleted" : "Delete the action being edited, with its keys");
  ImGui::Dummy(ImVec2(h, 4.0f));
  if (ImGui::ArrowButton("##specials", ImGuiDir_Down)) {
    ui_dropdown_open("##action_specials");
  }
  if (ui_menu_begin("##action_specials")) {
    if (ui_menu_item("Mirror Action Bone Actions")) {
      operator_call(C, "armature.symmetrize", {{"action_bone_actions", "1"}});
    }
    ImGui::Separator();
    if (ui_menu_item("Clear Frames", nullptr, false, frames_editable)) {
      operator_call(C, "anim.action_frames_clear", {layer_arg});
    }
    ui_menu_end();
  }
  ImGui::Dummy(ImVec2(h, 4.0f));
  ImGui::BeginDisabled(picked.empty());
  if (ImGui::ArrowButton("##up", ImGuiDir_Up)) {
    operator_call(C, "anim.action_move", {layer_arg, {"name", picked}, {"direction", "UP"}});
  }
  tip("Move it up: earlier actions win on a switch");
  if (ImGui::ArrowButton("##down", ImGuiDir_Down)) {
    operator_call(C, "anim.action_move", {layer_arg, {"name", picked}, {"direction", "DOWN"}});
  }
  tip("Move it down");
  ImGui::EndDisabled();
  ImGui::EndGroup();

  /* Under the list: the filter toggle and the grip that sizes it. */
  ImGui::SetCursorScreenPos(ImVec2(list_min.x, list_max.y + 1.0f));
  if (ImGui::ArrowButton("##filter", st.filter_open ? ImGuiDir_Down : ImGuiDir_Right)) {
    st.filter_open = !st.filter_open;
  }
  tip("Filter the list by name");
  ImGui::SameLine();
  const ImVec2 grip(list_min.x + list_w * 0.5f - h, ImGui::GetCursorScreenPos().y);
  ImGui::SetCursorScreenPos(grip);
  ImGui::InvisibleButton("##grip", ImVec2(h * 2.0f, h * 0.6f));
  if (ImGui::IsItemActive()) {
    st.rows = std::clamp(st.rows + ImGui::GetIO().MouseDelta.y / row_h, 2.0f, 30.0f);
  }
  if (ImGui::IsItemHovered() || ImGui::IsItemActive()) {
    ImGui::SetMouseCursor(ImGuiMouseCursor_ResizeNS);
  }
  for (int i = 0; i < 4; i++) {
    for (int j = 0; j < 2; j++) {
      ImGui::GetWindowDrawList()->AddCircleFilled(
          ImVec2(grip.x + h * 0.55f + float(i) * h * 0.3f, grip.y + h * 0.15f + float(j) * h * 0.25f), 1.2f,
          ui_col(UiColor::GripDots));
    }
  }
  if (st.filter_open) {
    ImGui::SetNextItemWidth(list_w);
    ui_input_text_hint("##filter_text", "Filter by name", &st.filter);
  }

  /* The action being edited: Loop, how long it is, what plays it. */
  if (picked.empty()) {
    ImGui::Spacing();
    return;
  }
  const Bone *holder = nullptr;
  const ActionFrameBy by = action_frame_by(armature, picked, &holder);
  if (ImGui::BeginTable("##action_details", 2, ImGuiTableFlags_SizingStretchProp)) {
    ImGui::TableSetupColumn("label", ImGuiTableColumnFlags_WidthStretch, 0.4f);
    ImGui::TableSetupColumn("value", ImGuiTableColumnFlags_WidthStretch, 0.6f);
    if (by == ActionFrameBy::Own || by == ActionFrameBy::Bone) {
      ui_checks_row();
      bool loops = action_loops(armature, picked);
      if (ui_checkbox("Loop", &loops)) {
        /* Back to Auto when it matches what Auto gives. */
        const bool automatic = action_bone_action_full_turn(armature, picked);
        operator_call(C, "anim.action_play_set",
                      {layer_arg, {"name", picked}, {"loop", loops == automatic ? "AUTO" : loops ? "ON" : "OFF"}});
      }
      tip(by == ActionFrameBy::Bone ? "Past its last key it starts over (automatic for a full turn)"
                                    : "Past its last frame it starts over");
    }
    ui_row_label("Length");
    ImGui::Text("%d frames", int(std::lround(action_length(armature, picked, true))));
    if (holder) {
      ui_row_label("Linked To");
      if (ImGui::Button(holder->name.c_str(), ImVec2(-1, 0))) {
        Bone &b = *bone_find(armature, holder->id);
        if (!ImGui::GetIO().KeyShift) {
          armature_deselect_all(armature);
        }
        bone_select(b, true);
        armature.active_bone = b.id;
        C.undo->push("Select Bone", doc);
      }
      tip(by == ActionFrameBy::Knob ? "The controller whose knob plays it: click to select it"
                                    : "The bone whose turn plays it: click to select it");
    }
    ImGui::EndTable();
  }
  ImGui::Spacing();
}

/* The settings a look changes, as a list ("Fill Color, Line Width"). */
static std::string look_settings(const ReferenceLook &look)
{
  std::string s;
  const auto add = [&](bool on, const char *name) {
    if (on) {
      s += (s.empty() ? "" : ", ") + std::string(name);
    }
  };
  add(look.fill_set, "Fill Color");
  add(look.line_set, "Line Color");
  add(look.width_set, "Line Width");
  add(look.align_set, "Line Placement");
  add(look.brush_set, "Brush");
  add(look.has_fill_set, "Fill");
  add(look.has_outline_set, "Outline");
  add(look.hidden, "Hidden");
  return s;
}

static bool same_color(Color a, Color b)
{
  return std::fabs(a.r - b.r) < 1e-4f && std::fabs(a.g - b.g) < 1e-4f && std::fabs(a.b - b.b) < 1e-4f &&
         std::fabs(a.a - b.a) < 1e-4f;
}

/* Two buttons, one lit: a choice between two ways (Pose, Points). Returns the one clicked, or -1. */
static int choice_buttons(const char *a, const char *b, int current, const char *tip_a, const char *tip_b)
{
  int clicked = -1;
  const float half = (ImGui::GetContentRegionAvail().x - ImGui::GetStyle().ItemSpacing.x) * 0.5f;
  for (int i = 0; i < 2; i++) {
    if (i > 0) {
      ImGui::SameLine();
    }
    if (i == current) {
      ImGui::PushStyleColor(ImGuiCol_Button, ImGui::GetStyleColorVec4(ImGuiCol_ButtonActive));
    }
    if (ui_button(i == 0 ? a : b, half) && i != current) {
      clicked = i;
    }
    if (i == current) {
      ImGui::PopStyleColor();
    }
    if (ImGui::IsItemHovered(ImGuiHoveredFlags_DelayNormal)) {
      ImGui::SetTooltip("%s", i == 0 ? tip_a : tip_b);
    }
  }
  return clicked;
}

/* How wide a Reset / Push pair is. */
static float reset_push_width()
{
  return ImGui::CalcTextSize("Reset").x + ImGui::CalcTextSize("Push").x + ImGui::GetStyle().FramePadding.x * 4.0f +
         ImGui::GetStyle().ItemSpacing.x;
}

/* A small Reset / Push pair, at the right end of the line (`right`), or where the cursor is. */
static void reset_push(Context &C, const char *id, const OpArgs &args, bool can_push, bool right = true)
{
  ImGui::PushID(id);
  if (right) {
    ImGui::SameLine(std::max(ImGui::GetCursorPosX(), ImGui::GetContentRegionMax().x - reset_push_width()));
  }
  if (ImGui::SmallButton("Reset")) {
    operator_call(C, "layer.reference_revert", args);
  }
  if (ImGui::IsItemHovered(ImGuiHoveredFlags_DelayNormal)) {
    ImGui::SetTooltip("Reset to Original: drop this, it follows the original again");
  }
  ImGui::SameLine();
  ImGui::BeginDisabled(!can_push);
  if (ImGui::SmallButton("Push")) {
    operator_call(C, "layer.reference_apply", args);
  }
  ImGui::EndDisabled();
  if (ImGui::IsItemHovered(ImGuiHoveredFlags_DelayNormal | ImGuiHoveredFlags_AllowWhenDisabled)) {
    ImGui::SetTooltip(can_push ? "Push to Original: write it into the original and every copy"
                               : "This stays the copy's own");
  }
  ImGui::PopID();
}

/* Picks points of a reference (making it the active layer), so a change in the list shows where it is. */
static void reference_select(Context &C, Layer &ref, const std::vector<int> &points)
{
  for (MeshPoint &p : ref.drawing.points) {
    p.selected = false;
  }
  for (const int i : points) {
    if (i >= 0 && i < int(ref.drawing.points.size())) {
      ref.drawing.points[i].selected = true;
    }
  }
  C.document->active_layer = ref.id;
  C.undo->push("Select", *C.document);
}

static const char *channel_title(const std::string &name)
{
  return name == "position" ? "Location" : name == "rotation" ? "Rotation" : name == "scale" ? "Scale" : "Opacity";
}

/* Recolor: every style change at once (colours, line widths, brushes, fill and outline), back to
 * the original's or pushed into it. Each colour changed in the Shape tab has its own revert beside
 * it. */
static void reference_recolor(Context &C, Layer &ref)
{
  int styles = int(ref.reference.swaps.size());
  for (const auto &[id, look] : ref.reference.looks) {
    ReferenceLook rest = look;
    rest.hidden = false;
    styles += !rest.empty();
  }
  ImGui::BeginDisabled(styles == 0);
  const float half = (ImGui::GetContentRegionAvail().x - ImGui::GetStyle().ItemSpacing.x) * 0.5f;
  if (ImGui::Button("Reset All Shape Styles", ImVec2(half, 0))) {
    operator_call(C, "layer.reference_revert", {{"kind", "STYLES"}});
  }
  if (ImGui::IsItemHovered(ImGuiHoveredFlags_DelayNormal | ImGuiHoveredFlags_AllowWhenDisabled)) {
    ImGui::SetTooltip("Reset every style changed on this copy to the original's");
  }
  ImGui::SameLine();
  if (ImGui::Button("Push All Shape Styles", ImVec2(half, 0))) {
    operator_call(C, "layer.reference_apply", {{"kind", "STYLES"}});
  }
  if (ImGui::IsItemHovered(ImGuiHoveredFlags_DelayNormal | ImGuiHoveredFlags_AllowWhenDisabled)) {
    ImGui::SetTooltip("Write every changed style into the original and every copy");
  }
  ImGui::EndDisabled();
  ImGui::TextDisabled(styles ? "%d style change%s on this copy." : "Styles match the original.", styles, styles == 1 ? "" : "s");
}

/* The changes a copy has, grouped, each group folding open to its items: clicking an item picks it
 * in the viewport; each has Reset and Push, and so does each group. */
static void reference_changes(Context &C, Layer &ref, const Layer *source)
{
  ReferenceSettings &rs = ref.reference;
  const auto group = [&](const char *title, int count, const OpArgs &args, bool can_push) {
    if (count == 0) {
      return false;
    }
    ImGui::AlignTextToFramePadding();
    const bool open = ui_subpanel_begin(std::string("Changes/") + title,
                                        std::string(title) + " (" + std::to_string(count) + ")###" + title, true);
    reset_push(C, title, args, can_push);
    if (open) {
      /* Its rows are indented under it, as a tree node's. */
      ImGui::Indent();
    }
    return open;
  };
  if (group("Colors", int(rs.swaps.size()), {{"kind", "SWAPS"}}, true)) {
    for (size_t i = 0; i < rs.swaps.size(); i++) {
      const ReferenceSwap &sw = rs.swaps[i];
      ImGui::PushID(int(i));
      const float h = ImGui::GetTextLineHeight();
      ImGui::ColorButton("##from", ImVec4(sw.from.r, sw.from.g, sw.from.b, sw.from.a), ImGuiColorEditFlags_NoTooltip, ImVec2(h * 1.6f, h));
      ImGui::SameLine();
      ImGui::TextUnformatted("->");
      ImGui::SameLine();
      ImGui::ColorButton("##to", ImVec4(sw.to.r, sw.to.g, sw.to.b, sw.to.a), ImGuiColorEditFlags_NoTooltip, ImVec2(h * 1.6f, h));
      reset_push(C, "##rp", {{"kind", "SWAP"}, {"id", std::to_string(i)}}, true);
      ImGui::PopID();
    }
    ImGui::Unindent();
    ui_subpanel_end();
  }
  if (group("Shapes", int(rs.looks.size()), {{"kind", "LOOKS"}}, true)) {
    for (const auto &[id, look] : rs.looks) {
      const int si = drawing_shape_index(ref.drawing, id);
      const std::string name = si >= 0 ? ref.drawing.shapes[si].name : std::string("(gone from the original)");
      ImGui::PushID(int(id));
      if (ImGui::Selectable((name + ": " + look_settings(look)).c_str(), false, ImGuiSelectableFlags_AllowOverlap) && si >= 0) {
        reference_select(C, ref, shape_points(ref.drawing, ref.drawing.shapes[si]));
      }
      ReferenceLook rest = look;
      rest.hidden = false;
      reset_push(C, "##rp", {{"kind", "LOOK"}, {"id", std::to_string(id)}}, si >= 0 && !rest.empty());
      ImGui::PopID();
    }
    ImGui::Unindent();
    ui_subpanel_end();
  }
  /* Points, with their handles. */
  std::set<uint64_t> moved;
  for (const auto &[id, o] : rs.points) {
    moved.insert(id);
  }
  for (const auto &[key, o] : rs.handles) {
    moved.insert(key.point);
  }
  if (group("Points", int(moved.size()), {{"kind", "POINTS"}}, true)) {
    int shown = 0;
    for (const uint64_t id : moved) {
      if (++shown > 30) {
        ImGui::TextDisabled("and %d more", int(moved.size()) - 30);
        break;
      }
      const int pi = drawing_point_index(ref.drawing, id);
      const bool point = rs.points.count(id) > 0;
      const bool handles = std::any_of(rs.handles.begin(), rs.handles.end(), [&](const auto &e) { return e.first.point == id; });
      bool keyed = point && rs.points.at(id).offset_keys.animated();
      for (const auto &[key, o] : rs.handles) {
        keyed |= key.point == id && o.offset_keys.animated();
      }
      const std::string label = (pi >= 0 ? "Point " + std::to_string(pi + 1) : std::string("(gone from the original)")) +
                                (point && handles ? ": moved, handles" : point ? ": moved" : ": handles") +
                                (keyed ? " (keyed)" : "");
      ImGui::PushID(int(id));
      if (ImGui::Selectable(label.c_str(), false, ImGuiSelectableFlags_AllowOverlap) && pi >= 0) {
        reference_select(C, ref, {pi});
      }
      reset_push(C, "##rp", {{"kind", "POINT"}, {"id", std::to_string(id)}}, pi >= 0);
      ImGui::PopID();
    }
    ImGui::Unindent();
    ui_subpanel_end();
  }
  if (group("Layer Animation", int(rs.own_channels.size()), {{"kind", "CHANNELS"}}, source != nullptr)) {
    for (const std::string &name : rs.own_channels) {
      ImGui::PushID(name.c_str());
      ImGui::AlignTextToFramePadding();
      ImGui::TextUnformatted(channel_title(name));
      reset_push(C, "##rp", {{"kind", "CHANNEL"}, {"path", name}}, source != nullptr);
      ImGui::PopID();
    }
    ImGui::Unindent();
    ui_subpanel_end();
  }
  if (group("Bone Weights", rs.weights.empty() ? 0 : 1, {{"kind", "WEIGHTS"}}, false)) {
    ImGui::TextDisabled("%d points move by this copy's own weights", int(rs.weights.size()));
    ImGui::Unindent();
    ui_subpanel_end();
  }
}

/* The Reference tab: everything about a copy's link to its original in one place. */
static void reference_tab(Context &C)
{
  Document &doc = *C.document;
  Layer *ref = document_active_layer(doc);
  if (!ref || !ref->is_reference()) {
    ImGui::TextDisabled("Select a reference layer.");
    return;
  }
  const Layer *source = layer_find(doc, ref->reference_source);
  /* Whose copy, and how much it differs. */
  ImGui::AlignTextToFramePadding();
  ImGui::TextDisabled("Copy of");
  ImGui::SameLine();
  ImGui::TextUnformatted(source ? source->name.c_str() : "(a deleted layer)");
  if (source) {
    ImGui::SameLine();
    if (ImGui::SmallButton("Go to Original")) {
      doc.active_layer = source->id;
      C.undo->push("Active Layer", doc);
      return;
    }
  }
  const int changes = reference_change_count(*ref);
  if (changes == 0) {
    ImGui::TextDisabled("No changes: it matches the original.");
  }
  else {
    ImGui::TextColored(CHANGED_TEXT, "%d change%s on this copy", changes, changes == 1 ? "" : "s");
  }
  if (ref->is_group()) {
    ImGui::TextWrapped("Each layer inside is a copy of its own: select one to change it.");
  }
  ReferenceSettings &rs = ref->reference;
  if (!ref->is_group()) {
    if (ui_collapsing_header("Pose", true)) {
      const int pose = choice_buttons("Same as Original", "Own Bones", rs.match_original ? 0 : 1,
                                      "Posed by the original's bones",
                                      "Posed by this copy's own bone layer and weights");
      if (pose >= 0) {
        operator_call(C, "layer.reference_set", {{"match_original", pose == 0 ? "1" : "0"}});
      }
      ImGui::TextDisabled(rs.match_original ? "It moves exactly like the original, wherever it is."
                                            : "It moves with the bones of the bone layer it's in.");
    }
    if (ui_collapsing_header("Points", true)) {
      const int points = choice_buttons("Locked", "Editable", rs.edit_points ? 1 : 0,
                                        "Points stay as the original has them; only looks can change",
                                        "Its points can move here, on top of the original's motion");
      if (points >= 0) {
        operator_call(C, "layer.reference_set", {{"edit_points", points == 1 ? "1" : "0"}});
      }
      ImGui::TextDisabled(rs.edit_points ? "Moves made here are kept on top of the original's."
                                         : "Unlock to move its points (also the lock in the viewport header).");
    }
    if (source) {
      if (ui_collapsing_header("Recolor", true)) {
        reference_recolor(C, *ref);
      }
    }
  }

  const std::string changes_title = changes ? "Changes on This Copy (" + std::to_string(changes) + ")###changes"
                                              : std::string("Changes on This Copy (none)###changes");
  if (ui_collapsing_header(changes_title.c_str(), false)) {
    /* Each group has its own Reset and Push (no all-at-once pair below them). */
    reference_changes(C, *ref, source);
    if (!changes) {
      ImGui::TextDisabled("Everything matches the original.");
    }
  }
  if (ui_collapsing_header("More", false)) {
    if (!ref->is_group()) {
      bool follow = rs.follow_animation;
      if (ui_checkbox("Follow Original's Animation", &follow)) {
        operator_call(C, "layer.reference_set", {{"follow_animation", follow ? "1" : "0"}});
      }
      if (ImGui::IsItemHovered(ImGuiHoveredFlags_DelayNormal)) {
        ImGui::SetTooltip("Follow the original's animation; off, only its setup shape.");
      }
    }
    if (ImGui::Button("Remove Unused Changes")) {
      operator_call(C, "layer.reference_remove_unused");
    }
    if (ImGui::IsItemHovered(ImGuiHoveredFlags_DelayNormal)) {
      ImGui::SetTooltip("Drop changes to points and shapes the original no longer has");
    }
  }
  ImGui::Spacing();
  ImGui::Separator();
  ImGui::TextColored(ImGui::ColorConvertU32ToFloat4(ui_col(UiColor::MeaningWarningText)), "Break Reference");
  ImGui::TextWrapped("Makes it an ordinary layer showing what it shows now; it stops following the original.");
  if (ImGui::Button("Break Reference")) {
    operator_call(C, "layer.break_reference");
  }
}

/* --- Modifiers tab ------------------------------------------------------------------------ */

#define COL_MOD_BOX ui_col(UiColor::BoxBack)
#define COL_MOD_ICON ui_col(UiColor::PanelIconQuiet)
static constexpr const char *MODIFIER_PAYLOAD = "OANIM_MODIFIER";

/* A small square toggle with a drawn icon, blue when on, as header toggles are. */
/* `driven`: wrapped in ui_driver_field_begin / _end and driven, so it takes the driven field's colour
 * (on dimmed when off) and leaves its tooltip to the driver's, and a click changes nothing: the
 * driver would put it back. */
/* `corners`: which corners are round, for toggles joined in a row. */
static bool icon_toggle(const char *id, bool on, const char *tooltip, void (*icon)(ImDrawList *, ImVec2, float),
                        bool driven = false, int corners = ImDrawFlags_RoundCornersAll)
{
  const float h = ImGui::GetFrameHeight();
  const ImVec2 at = ImGui::GetCursorScreenPos();
  const bool pressed = ImGui::InvisibleButton(id, ImVec2(h, h));
  ImDrawList *dl = ImGui::GetWindowDrawList();
  ImU32 back = on ? ImGui::GetColorU32(ImGuiCol_ButtonActive)
                  : ImGui::GetColorU32(ImGui::IsItemHovered() ? ImGuiCol_ButtonHovered : ImGuiCol_Button);
  if (driven) {
    back = ImGui::GetColorU32(ImGui::IsItemHovered() ? ImGuiCol_FrameBgHovered : ImGuiCol_FrameBg, on ? 1.0f : 0.45f);
  }
  dl->AddRectFilled(at, ImVec2(at.x + h, at.y + h), back, 3.0f, corners);
  icon(dl, ImVec2(at.x + h * 0.5f, at.y + h * 0.5f), h * 0.32f);
  if (!driven && ImGui::IsItemHovered(ImGuiHoveredFlags_DelayNormal)) {
    ImGui::SetTooltip("%s", tooltip);
  }
  return pressed && !driven;
}

static void icon_monitor(ImDrawList *dl, ImVec2 c, float s)
{
  dl->AddRect(ImVec2(c.x - s, c.y - s * 0.8f), ImVec2(c.x + s, c.y + s * 0.45f), COL_MOD_ICON, 1.0f, 0, 1.3f);
  dl->AddLine(ImVec2(c.x, c.y + s * 0.45f), ImVec2(c.x, c.y + s * 0.85f), COL_MOD_ICON, 1.3f);
  dl->AddLine(ImVec2(c.x - s * 0.5f, c.y + s * 0.9f), ImVec2(c.x + s * 0.5f, c.y + s * 0.9f), COL_MOD_ICON, 1.3f);
}

/* Show Points: a line with hollow points on it, in the teal the viewport marks them with. */
static void icon_points(ImDrawList *dl, ImVec2 c, float s)
{
  const ImU32 teal = ui_col(UiColor::PointsMark);
  dl->AddBezierCubic(ImVec2(c.x - s, c.y + s * 0.6f), ImVec2(c.x - s * 0.4f, c.y - s * 0.9f),
                     ImVec2(c.x + s * 0.4f, c.y + s * 0.9f), ImVec2(c.x + s, c.y - s * 0.6f), COL_MOD_ICON, 1.0f);
  for (const float t : {0.0f, 0.5f, 1.0f}) {
    const float u = 1.0f - t;
    const ImVec2 p(c.x - s * u * u * u - s * 0.4f * 3.0f * u * u * t + s * 0.4f * 3.0f * u * t * t + s * t * t * t,
                   c.y + s * 0.6f * u * u * u - s * 0.9f * 3.0f * u * u * t + s * 0.9f * 3.0f * u * t * t -
                       s * 0.6f * t * t * t);
    dl->AddCircle(p, s * 0.32f, teal, 0, 1.4f);
  }
}

/* Show Mesh: a grid bent sideways, in the orange the viewport draws it in. */
static void icon_grid(ImDrawList *dl, ImVec2 c, float s)
{
  const ImU32 orange = ui_col(UiColor::MeshMark);
  const auto at = [&](float u, float v) {
    /* u, v in -1..1; the middle bows to the right. */
    return ImVec2(c.x + s * (u + 0.35f * (1.0f - v * v)), c.y + s * v);
  };
  for (const float u : {-1.0f, 0.0f, 1.0f}) {
    ImVec2 pts[7];
    for (int k = 0; k < 7; k++) {
      pts[k] = at(u, -1.0f + float(k) / 3.0f);
    }
    dl->AddPolyline(pts, 7, orange, ImDrawFlags_None, 1.2f);
  }
  for (const float v : {-1.0f, 0.0f, 1.0f}) {
    dl->AddLine(at(-1.0f, v), at(1.0f, v), orange, 1.2f);
  }
}

/* The modifier's type icon. */
static void modifier_type_icon(ImDrawList *dl, ImVec2 c, float s, ModifierType type)
{
  if (type == ModifierType::Armature) {
    /* The Layers editor's bone (its bone layers' icon). */
    ui_icon_centered(dl, "tab_bone", c, std::round(ui_space(16.0f)), COL_MOD_ICON);
  }
  else if (type == ModifierType::CurveDeform) {
    /* A line bent along a curve, its points on it. */
    ImVec2 pts[9];
    for (int k = 0; k < 9; k++) {
      const float t = float(k) / 8.0f;
      pts[k] = ImVec2(c.x - s + 2.0f * s * t, c.y + s * 0.7f - std::sin(t * 3.1415927f) * s * 1.2f);
    }
    dl->AddPolyline(pts, 9, COL_MOD_ICON, 0, 1.3f);
    for (const int k : {0, 4, 8}) {
      dl->AddCircleFilled(pts[k], s * 0.2f, COL_MOD_ICON);
    }
  }
  else if (type == ModifierType::FollowDeform) {
    /* A curve, and a point riding it. */
    dl->AddBezierCubic(ImVec2(c.x - s, c.y + s * 0.6f), ImVec2(c.x - s * 0.4f, c.y - s * 0.9f), ImVec2(c.x + s * 0.4f, c.y + s * 0.9f),
                       ImVec2(c.x + s, c.y - s * 0.6f), COL_MOD_ICON, 1.3f);
    dl->AddCircleFilled(c, s * 0.38f, COL_MOD_ICON);
  }
  else if (type == ModifierType::CageDeform) {
    /* A closed, pulled outline, its points on it. */
    ImVec2 pts[16];
    for (int k = 0; k < 16; k++) {
      const float a = float(k) / 16.0f * 6.2831853f;
      const float r = s * (0.8f + 0.2f * std::cos(a * 2.0f));
      pts[k] = ImVec2(c.x + std::cos(a) * r, c.y + std::sin(a) * r * 0.8f);
    }
    dl->AddPolyline(pts, 16, COL_MOD_ICON, ImDrawFlags_Closed, 1.3f);
    for (const int k : {0, 4, 8, 12}) {
      dl->AddCircleFilled(pts[k], s * 0.2f, COL_MOD_ICON);
    }
  }
  else if (modifier_is_deform(type)) {
    /* A grid bowed upward in the middle, as a pull bends it. */
    const auto at = [&](float x, float y) { return ImVec2(c.x + x * s, c.y + y * s - (1.0f - x * x) * 0.3f * s); };
    for (int k = 0; k < 3; k++) {
      const float y = float(k - 1) * 0.75f;
      ImVec2 row[7];
      for (int q = 0; q < 7; q++) {
        row[q] = at(float(q - 3) / 3.0f, y);
      }
      dl->AddPolyline(row, 7, COL_MOD_ICON, 0, 1.2f);
    }
    for (int k = 0; k < 3; k++) {
      const float x = float(k - 1) * 0.75f;
      dl->AddLine(at(x, -0.75f), at(x, 0.75f), COL_MOD_ICON, 1.2f);
    }
  }
  else if (type == ModifierType::Resample) {
    /* A curve with points along it. */
    ImVec2 pts[7];
    for (int k = 0; k < 7; k++) {
      const float t = float(k) / 6.0f;
      pts[k] = ImVec2(c.x - s + 2.0f * s * t, c.y + s * 0.6f * std::sin(t * 6.2831853f));
    }
    dl->AddPolyline(pts, 7, COL_MOD_ICON, 0, 1.3f);
    for (int k = 0; k < 7; k += 2) {
      dl->AddCircleFilled(pts[k], s * 0.18f, COL_MOD_ICON);
    }
  }
  else if (type == ModifierType::Bevel) {
    /* A square with its corner cut off. */
    const ImVec2 pts[5] = {ImVec2(c.x - s, c.y + s), ImVec2(c.x - s, c.y - s), ImVec2(c.x + s * 0.2f, c.y - s),
                           ImVec2(c.x + s, c.y - s * 0.2f), ImVec2(c.x + s, c.y + s)};
    dl->AddPolyline(pts, 5, COL_MOD_ICON, ImDrawFlags_Closed, 1.3f);
  }
  else if (type == ModifierType::Boolean) {
    dl->AddCircle(ImVec2(c.x - s * 0.35f, c.y), s * 0.65f, COL_MOD_ICON, 0, 1.3f);
    dl->AddCircleFilled(ImVec2(c.x + s * 0.35f, c.y), s * 0.65f, COL_MOD_ICON);
  }
}

/* One row of a modifier's body: a right-aligned label, then the value from the middle. */
static void modifier_row_label(const char *label, float column, const char *tip = nullptr)
{
  const float x = ImGui::GetCursorPosX();
  const float left = ImGui::GetCursorScreenPos().x;
  const float w = ImGui::CalcTextSize(label).x;
  ImGui::SetCursorPosX(x + std::max(0.0f, column - w - ImGui::GetStyle().ItemSpacing.x));
  ImGui::AlignTextToFramePadding();
  ImGui::TextUnformatted(label);
  /* Hovering the name explains the setting. */
  if (tip && ImGui::IsItemHovered(ImGuiHoveredFlags_DelayNormal)) {
    ImGui::SetTooltip("%s", tip);
  }
  ImGui::SameLine(x + column);
  if (!label[0]) {
    ui_checkbox_room(left);
  }
}

using SegmentIcon = std::function<void(ImDrawList *, ImVec2, float, int, ImU32)>;
static int segmented(const char *id, int value, int count, const char *const *names, const char *const *tips,
                     const SegmentIcon &icon = {});

/* A list's rows as the Layers editor's: on a dark ground, every other one a little lighter,
 * the picked ones in its selection blues, square. */
#define COL_LIST_BG ui_col(UiColor::ListBack)
#define COL_LIST_ALT ui_col(UiColor::ListRowAlt)
#define COL_LIST_ACTIVE ui_col(UiColor::AccentListsFill)
/* The other rows picked: a darker shade of the Accent Color than the active row's. */
#define COL_LIST_PICKED ui_col(UiColor::AccentListsPicked)
#define COL_LIST_HOVER ui_col(UiColor::ListRowGlow, 14)

/* An icon on a card list's row: off a picked row its own colour, `plain`; on one, the row's names' colour when it is
 * on (an eye masking, a linked chain) and its greyed names' when off, so icons and names dim together and read on the
 * active row's fill and the darker picked rows' alike. */
UiColor mask_row_icon_color(bool picked, bool active, bool on, UiColor plain)
{
  return picked ? picked_row_text(active, !on) : plain;
}

static const char *const SHAPE_OP_NAMES[] = {"Union", "Subtract", "Intersect", "Exclude"};
static const char *const SHAPE_OP_IDS[] = {"UNION", "SUBTRACT", "INTERSECT", "EXCLUDE"};
static const char *const SHAPE_OP_TIPS[] = {
    "Adds its area to the shape it is under", "Cuts its area out of the shape it is under",
    "Keeps only where it and the shape it is under overlap", "Keeps where only one of them is, not where both are"};

/* A sub shape's Operation as a picture (scripts/icons): the shape it is under (the square) and it (the circle), what
 * is left solid. */
static const char *const SHAPE_OP_ICONS[] = {"shape_op_union", "shape_op_subtract", "shape_op_intersect",
                                             "shape_op_exclude"};

/* "|" between ids, as the Boolean operator takes shapes and layers. */
static std::string id_list(const std::vector<uint64_t> &ids)
{
  std::string out;
  for (const uint64_t id : ids) {
    out += (out.empty() ? "" : "|") + std::to_string(id);
  }
  return out;
}

/* The same for shapes, which go by their names too. */
static std::string shape_id_list(const std::vector<uint64_t> &ids)
{
  std::string out;
  for (const uint64_t id : ids) {
    out += (out.empty() ? "" : "|") + id_text(id);
  }
  return out;
}

static bool search_matches(const std::string &name, const std::string &needle);

/* Which shapes of `drawing` a Boolean takes, picked in a popup of checkboxes ("All shapes" for every
 * one going all the way round). Returns true, with the new picks, when they change. */
static bool merge_shape_picker(const char *id, const VectorDrawing &drawing, const std::vector<uint64_t> &picked,
                               std::vector<uint64_t> *r_picked)
{
  std::string label;
  if (picked.empty()) {
    label = "All shapes";
  }
  else {
    for (const Shape &s : drawing.shapes) {
      if (std::find(picked.begin(), picked.end(), s.id) != picked.end()) {
        label += (label.empty() ? "" : ", ") + s.name;
      }
    }
  }
  bool changed = false;
  ImGui::PushID(id);
  const float width = ImGui::CalcItemWidth();
  if (ImGui::Button((label + "##pick").c_str(), ImVec2(width, 0))) {
    ui_dropdown_open("##shapes");
  }
  if (ImGui::IsItemHovered(ImGuiHoveredFlags_DelayNormal)) {
    ImGui::SetTooltip("Which shapes merge: all closed ones, or the ones ticked");
  }
  if (ImGui::BeginPopup("##shapes")) {
    static std::string search;
    if (ImGui::IsWindowAppearing()) {
      search.clear();
      ImGui::SetKeyboardFocusHere();
    }
    ImGui::SetNextItemWidth(std::max(ImGui::CalcItemWidth(), 160.0f));
    ui_input_text_hint("##search", "Search shapes", &search);
    std::string needle = search;
    std::transform(needle.begin(), needle.end(), needle.begin(), [](unsigned char ch) { return char(std::tolower(ch)); });
    bool all = picked.empty();
    if (ui_checkbox("All shapes", &all) && all) {
      r_picked->clear();
      changed = true;
    }
    ImGui::Separator();
    for (const Shape &s : drawing.shapes) {
      if (!merge_takes_shape(drawing, s, {}) || !search_matches(s.name, needle)) {
        continue;
      }
      bool on = std::find(picked.begin(), picked.end(), s.id) != picked.end();
      ImGui::PushID(int(s.id));
      if (ui_checkbox(s.name.c_str(), &on)) {
        *r_picked = picked;
        if (on) {
          r_picked->push_back(s.id);
        }
        else {
          std::erase(*r_picked, s.id);
        }
        changed = true;
      }
      ImGui::PopID();
    }
    ImGui::EndPopup();
  }
  ImGui::PopID();
  return changed;
}

/* Whether `name` holds `needle` (already lower case), any case: the dropdowns' search. */
static bool search_matches(const std::string &name, const std::string &needle)
{
  std::string lower = name;
  std::transform(lower.begin(), lower.end(), lower.begin(), [](unsigned char ch) { return char(std::tolower(ch)); });
  return lower.find(needle) != std::string::npos;
}

/* A dropdown of layers as Parent Bone's is of bones: a search field on top, focused as it opens
 * (any part of the name, any case); Enter takes the first layer left. Returns the layer picked, or 0. */
static uint64_t layer_search_combo(const char *id, const char *preview, const std::vector<const Layer *> &choices,
                                   uint64_t current)
{
  uint64_t picked = 0;
  if (ImGui::BeginCombo(id, preview, ImGuiComboFlags_HeightLarge)) {
    static std::string search;
    if (ImGui::IsWindowAppearing()) {
      search.clear();
      ImGui::SetKeyboardFocusHere();
    }
    ImGui::SetNextItemWidth(-1);
    const bool entered = ui_input_text_hint("##search", "Search layers", &search,
                                            ImGuiInputTextFlags_EnterReturnsTrue);
    std::string needle = search;
    std::transform(needle.begin(), needle.end(), needle.begin(), [](unsigned char ch) { return char(std::tolower(ch)); });
    const Layer *first = nullptr;
    for (const Layer *l : choices) {
      if (!search_matches(l->name, needle)) {
        continue;
      }
      first = first ? first : l;
      ImGui::PushID(int(l->id));
      if (ImGui::Selectable(l->name.c_str(), l->id == current) && l->id != current) {
        picked = l->id;
      }
      ImGui::PopID();
    }
    if (!first) {
      ImGui::TextDisabled(needle.empty() ? "No other drawing layers" : "No layer named like that");
    }
    if (entered && first) {
      picked = first->id != current ? first->id : 0;
      ImGui::CloseCurrentPopup();
    }
    ImGui::EndCombo();
  }
  return picked;
}

/* The Boolean eyedropper: a shape clicked in the viewport, and its layer, go into Boolean `index` of
 * layer `owner`, in place of layer `replace` (0: as a new one). It looks past the owner, which may
 * be drawn over what it merges; a shape not going all the way round can't merge, so it waits for
 * another click. */
static void merge_eyedropper_start(uint64_t owner, int index, uint64_t replace, const std::string &tag)
{
  ui_shape_eyedropper_start(
      [owner, index, replace](Context &C, uint64_t layer_id, int shape_index) {
        Document &doc = *C.document;
        Layer *own = layer_find(doc, owner);
        const Layer *clicked = layer_find(doc, layer_id);
        if (!own || index >= int(own->modifiers.size()) || own->modifiers[size_t(index)].type != ModifierType::Boolean) {
          return true;
        }
        if (!clicked || clicked->id == owner || clicked->type != LayerType::Vector) {
          return false;
        }
        const VectorDrawing shown = layer_evaluated_drawing(doc, *clicked, false);
        if (shape_index < 0 || shape_index >= int(shown.shapes.size())) {
          return false;
        }
        const Shape &shape = shown.shapes[size_t(shape_index)];
        /* The Boolean's layer is the one the operator changes. */
        doc.active_layer = owner;
        OpArgs args{{"index", std::to_string(index)},
                    {"pick", std::to_string(clicked->id)},
                    {"pick_shape", id_text(shape.id)}};
        if (replace != 0) {
          args["replace"] = std::to_string(replace);
        }
        /* A shape that can't merge (not going all the way round) waits for another click. */
        return operator_call(C, "object.modifier_boolean_set", args) == OpStatus::Finished;
      },
      [owner] { return std::string("Click a shape to merge it in"); }, tag.c_str(), owner);
}

/* The Boolean's own Shapes eyedropper: a shape of layer `owner` clicked in the viewport joins Boolean `index`'s own
 * shapes. Its result covers the shapes joined into it, so the click is looked at closer: the joined shape under it
 * (hidden in what is drawn) is the one taken. Another layer's shape, or one not going all the way round, waits for
 * another click. */
static void merge_own_eyedropper_start(uint64_t owner, int index, const std::string &tag)
{
  ui_shape_eyedropper_start(
      [owner, index](Context &C, uint64_t layer_id, int shape_index) {
        Document &doc = *C.document;
        Layer *own = layer_find(doc, owner);
        if (!own || index >= int(own->modifiers.size()) || own->modifiers[size_t(index)].type != ModifierType::Boolean) {
          return true;
        }
        if (layer_id != owner) {
          return false;
        }
        const VectorDrawing shown = layer_evaluated_drawing(doc, *own, false);
        if (shape_index < 0 || shape_index >= int(shown.shapes.size())) {
          return false;
        }
        uint64_t id = shown.shapes[size_t(shape_index)].id;
        const float2 at = layer_world_transform(doc, owner).inverted().apply(ui_shape_eyedropper_point());
        for (const Shape &s : shown.shapes) {
          if (s.hidden && s.parent == 0 && s.merged_fill && s.merged_line &&
              drawing_shape_index(own->drawing, s.id) >= 0 && shape_fill_contains(shown, s, at))
          {
            id = s.id;
          }
        }
        if (drawing_shape_index(own->drawing, id) < 0) {
          return false;
        }
        doc.active_layer = owner;
        return operator_call(C, "object.modifier_boolean_set",
                             {{"index", std::to_string(index)}, {"pick_own", id_text(id)}}) ==
               OpStatus::Finished;
      },
      [] { return std::string("Click one of this layer's shapes to merge it"); }, tag.c_str(), 0);
}

static void merge_drawing_layers(const std::vector<Layer> &list, std::vector<const Layer *> &r)
{
  for (const Layer &l : list) {
    if (l.type == LayerType::Vector) {
      r.push_back(&l);
    }
    merge_drawing_layers(l.children, r);
  }
}

/* A Boolean modifier's body: the layer's own shapes, then the layers merged in as the Shapes list's rows (top first, as
 * sub shapes are: the bottom one acts first), each its Operation (click it: a menu of the four), name and eye; + beside
 * the list adds a layer (or the eyedropper's), the menu under it moves or removes the picked one; under them the picked
 * one's own settings, as a mask card's masking layer: its layer and shapes, Operation, Smoothing (keyable) and Use
 * Parent Line. Apply is the header menu's (Ctrl A). */
static void merge_modifier_body(Context &C, Layer &layer, Modifier &m, int index, float column)
{
  Document &doc = *C.document;
  const ImGuiStyle &style = ImGui::GetStyle();
  const std::string idx = std::to_string(index);
  const auto set = [&](OpArgs a) {
    a["index"] = idx;
    operator_call(C, "object.modifier_boolean_set", a);
  };
  std::vector<uint64_t> picks;
  modifier_row_label("Shapes", column,
                     "This layer's shapes the others act on");
  const float pick_h = ImGui::GetFrameHeight();
  ImGui::SetNextItemWidth(ImGui::GetContentRegionAvail().x - pick_h - 2.0f);
  if (merge_shape_picker("##own", layer.drawing, m.merge_shapes, &picks)) {
    set({{"shapes", shape_id_list(picks)}});
  }
  ImGui::SameLine(0, 2);
  {
    const std::string tag = "BOOLEAN_OWN:" + std::to_string(layer.id) + ":" + idx;
    if (ui_pick_button("##pick_own", "Eyedropper: click one of this layer's shapes to merge",
                       ui_shape_eyedropper_active(tag.c_str())))
    {
      merge_own_eyedropper_start(layer.id, index, tag);
    }
  }
  ImGui::Spacing();

  std::vector<uint64_t> ids;
  for (const MergeTarget &t : m.merge_targets) {
    ids.push_back(t.layer);
  }
  std::vector<const Layer *> drawings;
  merge_drawing_layers(doc.layers, drawings);
  /* Layers it can take: drawings other than this one and the ones already in (but `keep`). */
  const auto choices_for = [&](uint64_t keep) {
    std::vector<const Layer *> out;
    for (const Layer *d : drawings) {
      if (d->id != layer.id && (d->id == keep || std::find(ids.begin(), ids.end(), d->id) == ids.end())) {
        out.push_back(d);
      }
    }
    return out;
  };
  /* The row picked, for this session, by its layer: the top one until another is clicked. */
  static std::map<std::pair<uint64_t, int>, uint64_t> picked_rows;
  uint64_t &picked_layer = picked_rows[{layer.id, index}];
  if (std::find(ids.begin(), ids.end(), picked_layer) == ids.end()) {
    picked_layer = ids.empty() ? 0 : ids.back();
  }
  const int picked = int(std::find(ids.begin(), ids.end(), picked_layer) - ids.begin());

  const float h = ImGui::GetFrameHeight();
  const float side_gap = std::round(ui_space(6.0f));
  const float icon_size = std::round(ui_space(16.0f));
  const int rows = int(m.merge_targets.size());
  const float shown_h = std::round(float(std::max(rows + 1, 3)) * h);
  const float list_outer_w = std::max(h * 4.0f, ImGui::GetContentRegionAvail().x - h - side_gap);
  const ImVec2 list_min = ImGui::GetCursorScreenPos();
  OpArgs call;
  int move = 0;
  ImGui::PushStyleColor(ImGuiCol_ChildBg, COL_LIST_BG);
  ImGui::BeginChild("##targets", ImVec2(list_outer_w, shown_h), ImGuiChildFlags_None,
                    ImGuiWindowFlags_NoScrollbar | ImGuiWindowFlags_NoScrollWithMouse);
  ImGui::PopStyleColor();
  ImDrawList *rows_dl = ImGui::GetWindowDrawList();
  const float list_w = ImGui::GetContentRegionAvail().x;
  int stripe = 0;
  for (int t = rows - 1; t >= 0; t--) {
    const MergeTarget &target = m.merge_targets[size_t(t)];
    const Layer *l = layer_find(doc, target.layer);
    const ImVec2 row_at = ImGui::GetCursorScreenPos();
    const ImVec2 row_end = row_at + ImVec2(list_w, h);
    const float cy = row_at.y + h * 0.5f;
    rows_dl->AddRectFilled(row_at, row_end, stripe++ % 2 == 0 ? COL_LIST_BG : COL_LIST_ALT);
    ImGui::PushID(t);
    ImGui::PushStyleColor(ImGuiCol_Header, 0u);
    ImGui::PushStyleColor(ImGuiCol_HeaderHovered, 0u);
    ImGui::PushStyleColor(ImGuiCol_HeaderActive, 0u);
    ImGui::SetNextItemAllowOverlap();
    ImGui::Selectable("##target", t == picked,
                      int(ImGuiSelectableFlags_AllowOverlap) | int(ImGuiSelectableFlags_NoPadWithHalfSpacing),
                      ImVec2(list_w, h));
    if (ImGui::IsItemClicked(ImGuiMouseButton_Left)) {
      picked_layer = target.layer;
    }
    if (t == picked) {
      rows_dl->AddRectFilled(row_at, row_end, COL_LIST_ACTIVE);
    }
    else if (ImGui::IsItemHovered()) {
      rows_dl->AddRectFilled(row_at, row_end, COL_LIST_HOVER);
    }
    const bool acts = l && merge_target_acts(doc, target);
    if (ImGui::IsItemHovered(ImGuiHoveredFlags_DelayNormal)) {
      ImGui::SetTooltip(!l ? "Its layer is gone"
                        : !target.show ? "Off: it does nothing, and its shapes draw on their own layer"
                        : !acts ? "Hidden: not joined while its layer is hidden (cuts still cut)"
                                : "Click to show its settings; right-click for its menu");
    }
    if (ImGui::BeginPopupContextItem("##target_menu")) {
      picked_layer = target.layer;
      if (ImGui::MenuItem("Move Up", nullptr, false, t + 1 < rows)) {
        move = 1;
      }
      if (ImGui::MenuItem("Move Down", nullptr, false, t > 0)) {
        move = -1;
      }
      ImGui::Separator();
      if (ImGui::MenuItem("Remove")) {
        std::vector<uint64_t> rest = ids;
        rest.erase(rest.begin() + t);
        call = {{"targets", id_list(rest)}};
      }
      ImGui::EndPopup();
    }
    const std::string who = std::to_string(target.layer);
    /* Its Operation, where a sub shape's is: click for a menu of the four. */
    const ImVec2 icon_c(row_at.x + 8.0f + h * 0.5f, cy);
    ImGui::SetCursorScreenPos(ImVec2(icon_c.x - h * 0.5f, row_at.y));
    if (ImGui::InvisibleButton("##op", ImVec2(h, h))) {
      ui_dropdown_open("##op_menu");
    }
    const bool op_hovered = ImGui::IsItemHovered();
    if (ImGui::IsItemHovered(ImGuiHoveredFlags_DelayNormal)) {
      ImGui::SetTooltip("%s: %s\nClick to change it", SHAPE_OP_NAMES[int(target.op)], SHAPE_OP_TIPS[int(target.op)]);
    }
    ui_icon_centered(rows_dl, SHAPE_OP_ICONS[int(target.op)], icon_c, icon_size,
                     op_hovered ? ui_col(UiColor::IconRowHover) : ui_col(UiColor::ListIconQuiet));
    if (ImGui::BeginPopup("##op_menu")) {
      ui_popup_is_menu();
      for (int k = 0; k < 4; k++) {
        if (ImGui::Selectable((std::string("      ") + SHAPE_OP_NAMES[k]).c_str(), int(target.op) == k) &&
            int(target.op) != k)
        {
          call = {{"target", who}, {"operation", SHAPE_OP_IDS[k]}};
        }
        if (ImGui::IsItemHovered(ImGuiHoveredFlags_DelayNormal)) {
          ImGui::SetTooltip("%s", SHAPE_OP_TIPS[k]);
        }
        const ImVec2 lo = ImGui::GetItemRectMin();
        ui_icon_centered(ImGui::GetWindowDrawList(), SHAPE_OP_ICONS[k],
                         ImVec2(lo.x + h * 0.4f, lo.y + ImGui::GetItemRectSize().y * 0.5f), icon_size,
                         ui_col(UiColor::ListIconQuiet));
      }
      ImGui::EndPopup();
    }
    /* Its eye, at the right end. */
    const ImVec2 eye_c(std::round(row_end.x - 6.0f - h * 0.5f), cy);
    ImGui::SetCursorScreenPos(ImVec2(eye_c.x - h * 0.5f, row_at.y));
    if (ImGui::InvisibleButton("##eye", ImVec2(h, h))) {
      call = {{"target", who}, {"show", target.show ? "0" : "1"}};
    }
    const bool eye_hovered = ImGui::IsItemHovered();
    if (ImGui::IsItemHovered(ImGuiHoveredFlags_DelayNormal)) {
      ImGui::SetTooltip("Off: it does nothing, its shapes drawing on their own layer");
    }
    ui_icon_centered(rows_dl, target.show ? "eye_open" : "eye_closed", eye_c, icon_size,
                     eye_hovered   ? ui_col(UiColor::IconRowHover)
                     : target.show ? ui_col(UiColor::ListIconQuiet)
                                   : ui_col(UiColor::ListIconFaint));
    /* Its layer's name, and the shapes it takes when not all. */
    std::string name = l ? l->name : std::string("(gone)");
    if (l && !target.shapes.empty()) {
      std::string shapes;
      for (const Shape &s : l->drawing.shapes) {
        if (std::find(target.shapes.begin(), target.shapes.end(), s.id) != target.shapes.end()) {
          shapes += (shapes.empty() ? "" : ", ") + s.name;
        }
      }
      name += "  (" + shapes + ")";
    }
    const ImU32 text_col = !acts ? ui_col(UiColor::TextHidden)
                           : t == picked ? ui_contrast_or(UiColor::AccentListsOn, ui_col(UiColor::TextPicked))
                                         : ui_col(UiColor::Text);
    rows_dl->PushClipRect(row_at, ImVec2(eye_c.x - h * 0.5f, row_end.y), true);
    rows_dl->AddText(ImVec2(icon_c.x + h * 0.6f, row_at.y + style.FramePadding.y), text_col, name.c_str());
    rows_dl->PopClipRect();
    ImGui::PopStyleColor(3);
    ImGui::PopID();
    ImGui::SetCursorScreenPos(ImVec2(row_at.x, row_end.y));
  }
  if (rows == 0) {
    const ImVec2 at = ImGui::GetCursorScreenPos();
    rows_dl->AddRectFilled(at, at + ImVec2(list_w, h), stripe++ % 2 == 0 ? COL_LIST_BG : COL_LIST_ALT);
    rows_dl->AddText(ImVec2(at.x + 8.0f, at.y + style.FramePadding.y), ImGui::GetColorU32(ImGuiCol_TextDisabled),
                     "No layers yet: + adds one");
    ImGui::SetCursorScreenPos(ImVec2(at.x, at.y + h));
  }
  {
    /* Empty rows striped on to the list's bottom. */
    const ImVec2 rest_at = ImGui::GetCursorScreenPos();
    const float list_bottom = ImGui::GetCurrentWindow()->Rect().Max.y;
    for (float y = rest_at.y; y < list_bottom; y += h) {
      rows_dl->AddRectFilled(ImVec2(rest_at.x, y), ImVec2(rest_at.x + list_w, y + h),
                             stripe++ % 2 == 0 ? COL_LIST_BG : COL_LIST_ALT);
    }
  }
  /* An item where the rows' cursor ended, as ImGui wants after SetCursorScreenPos. */
  ImGui::Dummy(ImVec2(0.0f, 0.0f));
  ImGui::EndChild();

  /* Beside it: + (a layer to merge in, or the eyedropper's), then the picked one's menu. */
  {
    const float sx = list_min.x + list_outer_w + side_gap;
    float y = list_min.y;
    ImDrawList *side_dl = ImGui::GetWindowDrawList();
    const ImU32 mark = ui_col(UiColor::Text);
    const float arm = std::round(h * 0.24f), thick = std::max(1.5f, ui_space(1.6f));
    ImGui::SetCursorScreenPos(ImVec2(sx, y));
    if (ui_button("##target_add", h, h)) {
      ImGui::OpenPopup("##target_add_menu");
    }
    if (ImGui::IsItemHovered(ImGuiHoveredFlags_DelayNormal)) {
      ImGui::SetTooltip("Merge in another layer, picked or with the eyedropper");
    }
    const ImVec2 pc(sx + h * 0.5f, y + h * 0.5f);
    side_dl->AddLine(ImVec2(pc.x - arm, pc.y), ImVec2(pc.x + arm, pc.y), mark, thick);
    side_dl->AddLine(ImVec2(pc.x, pc.y - arm), ImVec2(pc.x, pc.y + arm), mark, thick);
    if (ImGui::BeginPopup("##target_add_menu")) {
      ui_popup_is_menu();
      static std::string search;
      if (ImGui::IsWindowAppearing()) {
        search.clear();
        ImGui::SetKeyboardFocusHere();
      }
      ImGui::SetNextItemWidth(std::max(ImGui::CalcItemWidth(), 180.0f));
      const bool entered = ui_input_text_hint("##search", "Search layers", &search,
                                              ImGuiInputTextFlags_EnterReturnsTrue);
      std::string needle = search;
      std::transform(needle.begin(), needle.end(), needle.begin(), [](unsigned char ch) { return char(std::tolower(ch)); });
      const std::string tag = "BOOLEAN:" + std::to_string(layer.id) + ":" + idx + ":0";
      if (ImGui::Selectable("Eyedropper...")) {
        merge_eyedropper_start(layer.id, index, 0, tag);
      }
      if (ImGui::IsItemHovered(ImGuiHoveredFlags_DelayNormal)) {
        ImGui::SetTooltip("Click a shape in the viewport: it and its layer merge in");
      }
      ImGui::Separator();
      const Layer *first = nullptr;
      for (const Layer *d : choices_for(0)) {
        if (!search_matches(d->name, needle)) {
          continue;
        }
        first = first ? first : d;
        ImGui::PushID(int(d->id));
        if (ImGui::Selectable(d->name.c_str())) {
          std::vector<uint64_t> next = ids;
          next.push_back(d->id);
          call = {{"targets", id_list(next)}};
          picked_layer = d->id;
        }
        ImGui::PopID();
      }
      if (!first) {
        ImGui::TextDisabled(needle.empty() ? "No other drawing layers" : "No layer named like that");
      }
      else if (entered) {
        std::vector<uint64_t> next = ids;
        next.push_back(first->id);
        call = {{"targets", id_list(next)}};
        picked_layer = first->id;
        ImGui::CloseCurrentPopup();
      }
      ImGui::EndPopup();
    }
    y += h + side_gap;
    ImGui::SetCursorScreenPos(ImVec2(sx, y));
    ImGui::BeginDisabled(picked >= rows);
    if (ui_button("##target_more", h, h)) {
      ui_dropdown_open("##target_more_menu");
    }
    ImGui::EndDisabled();
    if (ImGui::IsItemHovered(ImGuiHoveredFlags_DelayNormal | ImGuiHoveredFlags_AllowWhenDisabled)) {
      ImGui::SetTooltip("Move the picked layer up or down the list, or stop merging it");
    }
    ui_icon_centered(side_dl, "arrow_down", ImVec2(sx + h * 0.5f, y + h * 0.5f), std::round(ui_space(12.0f)),
                     picked < rows ? mark : ui_col(UiColor::TextHidden));
    if (ImGui::BeginPopup("##target_more_menu")) {
      if (ImGui::MenuItem("Move Up", nullptr, false, picked + 1 < rows)) {
        move = 1;
      }
      if (ImGui::MenuItem("Move Down", nullptr, false, picked > 0)) {
        move = -1;
      }
      ImGui::Separator();
      if (ImGui::MenuItem("Remove", nullptr, false, picked < rows)) {
        std::vector<uint64_t> rest = ids;
        rest.erase(rest.begin() + picked);
        call = {{"targets", id_list(rest)}};
      }
      ImGui::EndPopup();
    }
    y += h;
    ImGui::SetCursorScreenPos(ImVec2(list_min.x, std::max(list_min.y + shown_h, y) + style.ItemSpacing.y));
    ImGui::Dummy(ImVec2(0.0f, 0.0f));
  }
  if (move != 0) {
    const int at = int(std::find(ids.begin(), ids.end(), picked_layer) - ids.begin());
    if (at + move >= 0 && at + move < rows) {
      std::vector<uint64_t> next = ids;
      std::swap(next[size_t(at)], next[size_t(at + move)]);
      call = {{"targets", id_list(next)}};
    }
  }

  /* The picked layer's own settings, as a mask card's masking layer. */
  const MergeTarget *target = picked < rows ? &m.merge_targets[size_t(picked)] : nullptr;
  const Layer *l = target ? layer_find(doc, target->layer) : nullptr;
  const std::string title = (l ? "Layer: " + l->name : std::string("Layer")) + "###boolean_target";
  if (ui_subpanel_begin("boolean_" + idx + "_target", title, true)) {
    if (!target) {
      const char *text = "No layer selected";
      const float w = ImGui::CalcTextSize(text).x;
      ImGui::SetCursorPosX(ImGui::GetCursorPosX() + std::max(0.0f, (ImGui::GetContentRegionAvail().x - w) * 0.5f));
      ImGui::AlignTextToFramePadding();
      ImGui::TextDisabled("%s", text);
    }
    else {
      const std::string who = std::to_string(target->layer);
      modifier_row_label("Layer", column, "The layer merged in (picking another keeps its settings)");
      ImGui::SetNextItemWidth(ImGui::GetContentRegionAvail().x - h - 2.0f);
      const uint64_t other = layer_search_combo("##layer", l ? l->name.c_str() : "(gone)", choices_for(target->layer),
                                                target->layer);
      if (other != 0) {
        std::vector<uint64_t> next = ids;
        next[size_t(picked)] = other;
        call = {{"targets", id_list(next)}};
        picked_layer = other;
      }
      ImGui::SameLine(0, 2);
      const std::string tag = "BOOLEAN:" + std::to_string(layer.id) + ":" + idx + ":" + who;
      if (ui_pick_button("##pick", "Eyedropper: click a shape to merge in its place",
                         ui_shape_eyedropper_active(tag.c_str())))
      {
        merge_eyedropper_start(layer.id, index, target->layer, tag);
      }
      modifier_row_label("Shapes", column, "Which of its shapes merge: all closed ones, or the ones ticked");
      std::vector<uint64_t> target_picks;
      if (l && merge_shape_picker("##target_shapes", l->drawing, target->shapes, &target_picks)) {
        call = {{"target", who}, {"target_shapes", shape_id_list(target_picks)}};
      }

      ImGui::Spacing();
      modifier_row_label("Operation", column, "What it does to this layer's shape as it is so far");
      static const std::string OP_TIP_TEXT[] = {
          std::string(SHAPE_OP_NAMES[0]) + ": " + SHAPE_OP_TIPS[0], std::string(SHAPE_OP_NAMES[1]) + ": " + SHAPE_OP_TIPS[1],
          std::string(SHAPE_OP_NAMES[2]) + ": " + SHAPE_OP_TIPS[2], std::string(SHAPE_OP_NAMES[3]) + ": " + SHAPE_OP_TIPS[3]};
      static const char *const OP_TIPS[] = {OP_TIP_TEXT[0].c_str(), OP_TIP_TEXT[1].c_str(), OP_TIP_TEXT[2].c_str(),
                                            OP_TIP_TEXT[3].c_str()};
      const auto op_icon = [](ImDrawList *dl, ImVec2 c, float, int k, ImU32 col) {
        ui_icon_centered(dl, SHAPE_OP_ICONS[k], c, std::round(ImGui::GetFrameHeight() * 0.76f), col);
      };
      const int op = segmented("##operation", int(target->op), 4, nullptr, OP_TIPS, op_icon);
      if (op >= 0 && op != int(target->op)) {
        call = {{"target", who}, {"operation", SHAPE_OP_IDS[op]}};
      }

      /* Smoothing: keyable, with its key button. Shown as it is dragged; one undo step when let go. */
      const std::string path = "modifiers[" + idx + "].targets[" + std::to_string(picked) + "].smoothing";
      const int key_state = fields_key_state(doc, layer, {path});
      modifier_row_label("Smoothing", column,
                         "Rounds the corners where its outline crosses this layer's");
      ImGui::SetNextItemWidth(ImGui::GetContentRegionAvail().x - ui_key_button_width());
      const int tint = ui_key_tint_push(key_state);
      const int driven = ui_driver_field_begin(C, layer.id, path, -1);
      MergeTarget &live = m.merge_targets[size_t(picked)];
      static float drag_from = 0.0f;
      float smoothing = live.smoothing;
      if (ui_drag_float("##smoothing", &smoothing, 0.001f, 0.0f, SHAPE_SMOOTHING_MAX, "%.3f",
                        ImGuiSliderFlags_AlwaysClamp))
      {
        live.smoothing = smoothing;
      }
      if (ImGui::IsItemActivated()) {
        drag_from = live.smoothing;
      }
      ui_driver_typed(C, layer.id, path, -1);
      ui_driver_field_end(C, layer.id, path, -1, driven);
      ImGui::PopStyleColor(tint);
      if (std::string value; ui_number_kept(live.smoothing, &value)) {
        live.smoothing = drag_from;
        call = {{"target", who}, {"smoothing", value}};
      }
      if (ui_key_button("##smoothing_key", key_state)) {
        operator_call(C, "anim.keyframe_toggle", {{"layer", std::to_string(layer.id)}, {"paths", path}});
      }
      ui_flash_row(layer.id, path);

      modifier_row_label("", column);
      bool parent_line = target->use_parent_line;
      if (ui_checkbox("Use Parent Line", &parent_line)) {
        call = {{"target", who}, {"use_parent_line", parent_line ? "1" : "0"}};
      }
      if (ImGui::IsItemHovered(ImGuiHoveredFlags_DelayNormal)) {
        ImGui::SetTooltip("Use this layer's line where its outline is the result's; off, its own");
      }
    }
    ui_subpanel_end();
  }

  if (!call.empty()) {
    set(call);
  }
}

static bool factor_slider(const char *id, float *value);

/* A dropdown of `layer`'s point groups, with a search on top, for a modifier's `name`. True when it changed. */
static bool point_group_combo(const Layer &layer, std::string &name)
{
  bool changed = false;
  const bool known = std::any_of(layer.drawing.groups.begin(), layer.drawing.groups.end(),
                                 [&](const PointGroup &g) { return g.name == name; });
  if (ImGui::BeginCombo("##group", name.empty() ? "" : name.c_str(), ImGuiComboFlags_HeightLarge)) {
    /* A search field on top, as Parent Bone's. */
    static std::string search;
    if (ImGui::IsWindowAppearing()) {
      search.clear();
      ImGui::SetKeyboardFocusHere();
    }
    ImGui::SetNextItemWidth(-1);
    const bool entered = ui_input_text_hint("##search", "Search point groups", &search,
                                            ImGuiInputTextFlags_EnterReturnsTrue);
    std::string needle = search;
    std::transform(needle.begin(), needle.end(), needle.begin(), [](unsigned char ch) { return char(std::tolower(ch)); });
    const PointGroup *first = nullptr;
    for (const PointGroup &g : layer.drawing.groups) {
      if (!search_matches(g.name, needle)) {
        continue;
      }
      first = first ? first : &g;
      if (ImGui::Selectable(g.name.c_str(), g.name == name)) {
        name = g.name;
        changed = true;
      }
    }
    if (!first) {
      ImGui::TextDisabled(layer.drawing.groups.empty() ? "No point groups: add one in the Shape tab"
                                                       : "No point group named like that");
    }
    if (entered && first) {
      name = first->name;
      changed = true;
      ImGui::CloseCurrentPopup();
    }
    ImGui::EndCombo();
  }
  if (!name.empty() && !known && ImGui::IsItemHovered(ImGuiHoveredFlags_DelayNormal)) {
    ImGui::SetTooltip("This layer has no point group \"%s\"", name.c_str());
  }
  return changed;
}

/* The Bevel modifier panel, the parts that fit curves: Width Type, Amount (keyable), Limit Method
 * with its Angle or Point Group, then Profile and Geometry folded. */
static void bevel_modifier_body(Context &C, Layer &layer, Modifier &m, int index, float column)
{
  Document &doc = *C.document;
  const std::string idx = std::to_string(index);
  bool changed = false, done = false;
  const auto combo = [&](const char *id, int value, const char *const *names, int count, const char *const *tips) {
    int picked = value;
    ImGui::SetNextItemWidth(ImGui::GetContentRegionAvail().x - ui_key_button_width());
    if (ImGui::BeginCombo(id, names[value])) {
      for (int k = 0; k < count; k++) {
        if (ImGui::Selectable(names[k], k == value)) {
          picked = k;
        }
        if (tips && ImGui::IsItemHovered(ImGuiHoveredFlags_DelayNormal)) {
          ImGui::SetTooltip("%s", tips[k]);
        }
      }
      ImGui::EndCombo();
    }
    return picked;
  };

  static const char *const WIDTH_NAMES[] = {"Offset", "Width", "Depth", "Percent"};
  static const char *const WIDTH_TIPS[] = {
      "Amount is how far along each side from the corner the cut starts",
      "Amount is how long the cut is, from one side to the other",
      "Amount is how far the cut is from the corner",
      "Amount is how much of each side the cut takes, in percent"};
  modifier_row_label("Width Type", column, "What Amount measures");
  if (const int w = combo("##width_type", int(m.bevel_width), WIDTH_NAMES, 4, WIDTH_TIPS); w != int(m.bevel_width)) {
    m.bevel_width = BevelWidth(w);
    done = true;
  }

  /* Amount: keyable, with its key button. */
  const std::string path = "modifiers[" + idx + "].amount";
  const int key_state = fields_key_state(doc, layer, {path});
  modifier_row_label("Amount", column, "How big the cuts are, measured by Width Type");
  ImGui::SetNextItemWidth(ImGui::GetContentRegionAvail().x - ui_key_button_width());
  const int tint = ui_key_tint_push(key_state);
  const int driven = ui_driver_field_begin(C, layer.id, path, -1);
  const bool percent = m.bevel_width == BevelWidth::Percent;
  float amount = m.bevel_amount;
  if (ui_drag_float("##amount", &amount, percent ? 0.2f : 0.001f, 0.0f, percent ? 100.0f : 100.0f,
                       percent ? "%.1f%%" : "%.3f", ImGuiSliderFlags_AlwaysClamp))
  {
    m.bevel_amount = amount;
  }
  done |= ImGui::IsItemDeactivatedAfterEdit();
  ui_driver_typed(C, layer.id, path, -1);
  ui_driver_field_end(C, layer.id, path, -1, driven);
  ImGui::PopStyleColor(tint);
  if (ui_key_button("##amount_key", key_state)) {
    operator_call(C, "anim.keyframe_toggle", {{"layer", std::to_string(layer.id)}, {"paths", path}});
  }
  ui_flash_row(layer.id, path);
  ImGui::Spacing();

  static const char *const LIMIT_NAMES[] = {"None", "Angle", "Point Group"};
  static const char *const LIMIT_TIPS[] = {
      "Every corner point (not line ends or welds)",
      "Only the corners where the outline turns more than the Angle",
      "Only the points of a point group, each cut by its weight"};
  modifier_row_label("Limit Method", column, "Which corners it cuts");
  if (const int l = combo("##limit", int(m.bevel_limit), LIMIT_NAMES, 3, LIMIT_TIPS); l != int(m.bevel_limit)) {
    m.bevel_limit = BevelLimit(l);
    done = true;
  }
  if (m.bevel_limit == BevelLimit::Angle) {
    modifier_row_label("Angle", column, "Cut corners that turn more than this (never smooth points)");
    ImGui::SetNextItemWidth(ImGui::GetContentRegionAvail().x - ui_key_button_width());
    float degrees = m.bevel_angle * 180.0f / PI;
    if (ui_drag_float("##angle", &degrees, 0.5f, 0.0f, 180.0f, "%.0f\xC2\xB0", ImGuiSliderFlags_AlwaysClamp)) {
      m.bevel_angle = degrees * PI / 180.0f;
    }
    ui_number_keeps("##angle", &m.bevel_angle);
    done |= ImGui::IsItemDeactivatedAfterEdit();
  }
  else if (m.bevel_limit == BevelLimit::Group) {
    modifier_row_label("Point Group", column, "The point group whose points are cut (Shape tab > Point Groups)");
    ImGui::SetNextItemWidth(ImGui::GetContentRegionAvail().x - ui_key_button_width());
    done |= point_group_combo(layer, m.bevel_group);
  }
  ImGui::Spacing();

  /* Profile and Geometry, folded, as subpanels. */
  ImGui::PushStyleColor(ImGuiCol_Header, IM_COL32(0, 0, 0, 0));
  const std::string profile_key = ui_fold_scope() + "/Bevel/Profile";
  ui_fold_next(profile_key, false);
  const bool profile_open = ImGui::TreeNodeEx("Profile", ImGuiTreeNodeFlags_SpanAvailWidth);
  ui_fold_record(profile_key, false, profile_open);
  if (profile_open) {
    modifier_row_label("Shape", column,
                       "0.5 round, 0.25 straight, 1 square, below 0.25 scooped");
    ImGui::SetNextItemWidth(ImGui::GetContentRegionAvail().x - ui_key_button_width());
    if (factor_slider("##profile", &m.bevel_profile)) {
      changed = true;
    }
    done |= ImGui::IsItemDeactivatedAfterEdit();
    ImGui::TreePop();
  }
  const std::string geometry_key = ui_fold_scope() + "/Bevel/Geometry";
  ui_fold_next(geometry_key, false);
  const bool geometry_open = ImGui::TreeNodeEx("Geometry", ImGuiTreeNodeFlags_SpanAvailWidth);
  ui_fold_record(geometry_key, false, geometry_open);
  if (geometry_open) {
    modifier_row_label("", column);
    if (ui_checkbox("Clamp Overlap", &m.bevel_clamp)) {
      done = true;
    }
    if (ImGui::IsItemHovered(ImGuiHoveredFlags_DelayNormal)) {
      ImGui::SetTooltip("Keep cuts on one segment from crossing");
    }
    ImGui::TreePop();
  }
  ImGui::PopStyleColor();
  (void)changed;
  if (done) {
    C.undo->push("Bevel Settings", doc);
  }
}

/* Two or three joined buttons, the picked one blue, as the bone Shape selector (Bone | Pin | Custom).
 * Returns the one clicked, or -1. */
static int segmented_choice(const char *id, int picked, const char *const *names, const char *const *tips, int count,
                            float width)
{
  ImGui::PushID(id);
  const float gap = 1.0f;
  const float w = (width - float(count - 1) * gap) / float(count);
  ImGui::PushStyleVar(ImGuiStyleVar_ItemSpacing, ImVec2(gap, ImGui::GetStyle().ItemSpacing.y));
  int clicked = -1;
  for (int k = 0; k < count; k++) {
    if (k > 0) {
      ImGui::SameLine();
    }
    const bool on = picked == k;
    if (on) {
      const ImVec4 blue = ImGui::GetStyleColorVec4(ImGuiCol_ButtonActive);
      ImGui::PushStyleColor(ImGuiCol_Button, blue);
      ImGui::PushStyleColor(ImGuiCol_ButtonHovered, ImVec4(blue.x * 1.15f, blue.y * 1.15f, blue.z * 1.15f, blue.w));
    }
    if (ImGui::Button(names[k], ImVec2(w, 0.0f)) && !on) {
      clicked = k;
    }
    if (on) {
      ImGui::PopStyleColor(2);
    }
    if (tips && ImGui::IsItemHovered(ImGuiHoveredFlags_DelayNormal)) {
      ImGui::SetTooltip("%s", tips[k]);
    }
  }
  ImGui::PopStyleVar();
  ImGui::PopID();
  return clicked;
}

/* How many points modifier `index` of `layer` adds: counted in the drawing as the whole stack leaves it, worked out
 * once a frame per layer. -1 while it is hidden in the viewport. */
static int modifier_added_points(const Document &doc, const Layer &layer, size_t index)
{
  static int frame = -1;
  static std::map<uint64_t, std::vector<int>> counts;
  if (frame != ImGui::GetFrameCount()) {
    frame = ImGui::GetFrameCount();
    /* A group's count takes all the drawings in it, so it is left a while. */
    for (auto it = counts.begin(); it != counts.end();) {
      const Layer *group = layer_find(doc, it->first);
      it = !group || !group->is_group() || frame % 20 == 0 ? counts.erase(it) : std::next(it);
    }
  }
  auto it = counts.find(layer.id);
  if (it == counts.end()) {
    std::vector<int> made(layer.modifiers.size(), 0);
    const auto count = [&](const Layer &drawn) {
      const VectorDrawing shown = layer_evaluated_drawing(doc, drawn, false);
      for (const MeshPoint &p : shown.points) {
        if (p.made_by >= 0 && size_t(p.made_by) < made.size() &&
            p.made_by_layer == (layer.is_group() ? layer.id : uint64_t(0)))
        {
          made[size_t(p.made_by)]++;
        }
      }
    };
    if (layer.is_group()) {
      for (const Layer *l : document_layers_flat(doc)) {
        if (l->type == LayerType::Vector && layer_inside(doc, l->id, layer.id)) {
          count(*l);
        }
      }
    }
    else {
      count(layer);
    }
    it = counts.emplace(layer.id, std::move(made)).first;
  }
  if (index >= it->second.size() || index >= layer.modifiers.size()) {
    return 0;
  }
  return layer.modifiers[index].show ? it->second[index] : -1;
}

/* How many points go between yours (Per Segment or By Length) and how many that makes, for the Resample modifier and
 * a deform's Resample Self. True when a setting was finished changing. */
static bool resample_rows(Context &C, const Layer &layer, Modifier &m, int index, float column)
{
  Document &doc = *C.document;
  bool done = false;
  /* The value column's width, from where the row's label left the cursor. */
  const auto width = []() { return ImGui::GetContentRegionAvail().x - ui_key_button_width(); };
  /* Held: the points it adds show meanwhile, Show Points or not. */
  const auto scrubbed = [&]() {
    if (ImGui::IsItemActive()) {
      C.wm->scrub_layer = layer.id;
      C.wm->scrub_modifier = index;
      C.wm->scrub_frame = ImGui::GetFrameCount();
    }
  };

  static const char *const MODE_NAMES[] = {"Per Segment", "By Length"};
  static const char *const MODE_TIPS[] = {
      "Split each segment into the same number of pieces",
      "A point at least every Spacing, so bends are equally smooth"};
  modifier_row_label("Mode", column, "How the added points are spaced");
  if (const int k = segmented_choice("##mode", m.subdiv_by_length ? 1 : 0, MODE_NAMES, MODE_TIPS, 2, width()); k >= 0)
  {
    m.subdiv_by_length = k == 1;
    done = true;
  }
  if (m.subdiv_by_length) {
    modifier_row_label("Spacing", column, "The longest a piece may be (measured in the setup pose)");
    ImGui::SetNextItemWidth(width());
    ui_drag_float("##spacing", &m.subdiv_spacing, 0.001f, 0.001f, 100.0f, "%.3f", ImGuiSliderFlags_AlwaysClamp);
    done |= ImGui::IsItemDeactivatedAfterEdit();
    scrubbed();
  }
  else {
    modifier_row_label("Pieces", column, "How many pieces each segment becomes");
    ImGui::SetNextItemWidth(width());
    ui_drag_int("##pieces", &m.subdiv_pieces, 0.1f, 1, 256, "%d", ImGuiSliderFlags_AlwaysClamp);
    done |= ImGui::IsItemDeactivatedAfterEdit();
    scrubbed();
  }

  /* What it adds, and why when it adds none. */
  modifier_row_label("", column);
  const int added = modifier_added_points(doc, layer, size_t(index));
  const ImVec4 warn(1.0f, 0.6f, 0.3f, 1.0f);
  if (added < 0) {
    ImGui::TextDisabled("Hidden in the viewport");
  }
  else if (added > 0) {
    ImGui::TextDisabled("Adds %d point%s", added, added == 1 ? "" : "s");
  }
  else if (!m.subdiv_by_length && m.subdiv_pieces <= 1) {
    ImGui::TextColored(warn, "Adds no points: Pieces is 1");
  }
  else if (m.subdiv_by_length) {
    ImGui::TextColored(warn, "Adds no points: every segment is shorter than Spacing");
  }
  else if (!m.subdiv_group.empty()) {
    ImGui::TextColored(warn, "Adds no points: no segment touches %s", m.subdiv_group.c_str());
  }
  else {
    ImGui::TextColored(warn, "Adds no points");
  }
  return done;
}

/* Resample: resample_rows, and the rest folded under More. */
static void resample_modifier_body(Context &C, Layer &layer, Modifier &m, int index, float column)
{
  Document &doc = *C.document;
  bool done = resample_rows(C, layer, m, index, column);
  /* The value column's width, from where the row's label left the cursor. */
  const auto width = []() { return ImGui::GetContentRegionAvail().x - ui_key_button_width(); };

  /* The rest, folded as subpanels. */
  ImGui::PushStyleColor(ImGuiCol_Header, IM_COL32(0, 0, 0, 0));
  const std::string more_key = ui_fold_scope() + "/Resample/More";
  ui_fold_next(more_key, false);
  const bool more_open = ImGui::TreeNodeEx("More", ImGuiTreeNodeFlags_SpanAvailWidth);
  ui_fold_record(more_key, false, more_open);
  if (more_open) {
    static const char *const WEIGHT_NAMES[] = {"Blend", "From Bones"};
    static const char *const WEIGHT_TIPS[] = {
        "New points mix their neighbours' weights: a smooth bend",
        "New points weighted from the nearest bones, to bend at joints"};
    modifier_row_label("Weights", column, "How the new points follow the bones");
    if (const int k = segmented_choice("##weights", m.subdiv_from_bones ? 1 : 0, WEIGHT_NAMES, WEIGHT_TIPS, 2,
                                       width());
        k >= 0)
    {
      m.subdiv_from_bones = k == 1;
      done = true;
    }

    modifier_row_label("", column);
    if (ui_checkbox("Preserve Volume", &m.subdiv_preserve_volume)) {
      done = true;
    }
    if (ImGui::IsItemHovered(ImGuiHoveredFlags_DelayNormal)) {
      ImGui::SetTooltip("Keep added points from pinching where bones turn far apart");
    }

    if (m.subdiv_by_length) {
      modifier_row_label("Render", column, "Spacing for renders (0: same as Spacing)");
      ImGui::SetNextItemWidth(width());
      ui_drag_float("##render_spacing", &m.subdiv_render_spacing, 0.001f, 0.0f, 100.0f,
                    m.subdiv_render_spacing > 0.0f ? "%.3f" : "Same", ImGuiSliderFlags_AlwaysClamp);
      done |= ImGui::IsItemDeactivatedAfterEdit();
    }

    modifier_row_label("Max Pieces", column, "No segment becomes more pieces than this, however long");
    ImGui::SetNextItemWidth(width());
    ui_drag_int("##max_pieces", &m.subdiv_max_pieces, 0.2f, 1, 256, "%d", ImGuiSliderFlags_AlwaysClamp);
    done |= ImGui::IsItemDeactivatedAfterEdit();

    modifier_row_label("Point Group", column, "Only the segments touching this point group's points (none: all)");
    ImGui::SetNextItemWidth(width());
    if (ImGui::BeginCombo("##subdiv_group", m.subdiv_group.empty() ? "All" : m.subdiv_group.c_str())) {
      if (ImGui::Selectable("All", m.subdiv_group.empty()) && !m.subdiv_group.empty()) {
        m.subdiv_group.clear();
        done = true;
      }
      for (const PointGroup &g : layer.drawing.groups) {
        if (ImGui::Selectable(g.name.c_str(), g.name == m.subdiv_group) && g.name != m.subdiv_group) {
          m.subdiv_group = g.name;
          done = true;
        }
      }
      ImGui::EndCombo();
    }
    ImGui::TreePop();
  }
  ImGui::PopStyleColor();

  /* Below the Armature modifier it only adds points to the bent drawing: say so. */
  bool below = false, armature_seen = false;
  for (int k = 0; k < int(layer.modifiers.size()); k++) {
    armature_seen = armature_seen || layer.modifiers[size_t(k)].type == ModifierType::Armature;
    below = below || (k == index && armature_seen);
  }
  if (below) {
    modifier_row_label("", column);
    ImGui::TextDisabled("Drag it above Armature to bend through the bones");
  }
  if (done) {
    C.undo->push("Resample Settings", doc);
  }
}

/* A deform modifier's body (Curve, Cage or Mesh Deform): the shape that bends the layer (a layer, then one of its shapes), what kind
 * of deform that makes, the weights (Automatic: every point; or Custom, painted in Weight Paint), Strength
 * (keyable) and Precision. */
/* The deform eyedropper: a shape clicked in the viewport, and its layer, become what deform modifier `index` of
 * layer `owner` bends it by. It looks past the owner (drawn over the shape it follows); a click on no drawing's
 * shape waits for another. A shape this deform doesn't take still goes in, and the modifier says which does. A
 * layer clicked in the Layers editor goes in with the first of its shapes this deform takes (else its only one). */
static void deform_eyedropper_start(uint64_t owner, int index, const std::string &tag)
{
  ui_shape_eyedropper_start(
      [owner, index](Context &C, uint64_t layer_id, int shape_index) {
        Document &doc = *C.document;
        Layer *own = layer_find(doc, owner);
        if (!own || index >= int(own->modifiers.size()) || !modifier_is_deform(own->modifiers[size_t(index)].type)) {
          return true;
        }
        const Layer *clicked = layer_find(doc, layer_id);
        if (!clicked || clicked->id == owner || clicked->type != LayerType::Vector) {
          return false;
        }
        const VectorDrawing shown = layer_evaluated_drawing(doc, *clicked, false);
        if (shape_index < 0 || shape_index >= int(shown.shapes.size()) ||
            drawing_shape_index(clicked->drawing, shown.shapes[size_t(shape_index)].id) < 0)
        {
          return false;
        }
        Modifier &m = own->modifiers[size_t(index)];
        if (m.deform_layer != clicked->id || m.deform_shape != shown.shapes[size_t(shape_index)].id) {
          m.deform_point_id = m.deform_point2_id = 0;
        }
        m.deform_layer = clicked->id;
        m.deform_shape = shown.shapes[size_t(shape_index)].id;
        C.undo->push(std::string(deform_type_name(m.type)) + " Shape", doc);
        return true;
      },
      [] { return std::string("Click the shape that bends this layer, or its layer"); }, tag.c_str(),
      owner,
      [owner, index](Context &C, uint64_t layer_id) {
        Document &doc = *C.document;
        Layer *own = layer_find(doc, owner);
        if (!own || index >= int(own->modifiers.size()) || !modifier_is_deform(own->modifiers[size_t(index)].type)) {
          return true;
        }
        const Layer *clicked = layer_find(doc, layer_id);
        if (!clicked || clicked->id == owner || clicked->type != LayerType::Vector) {
          return false;
        }
        Modifier &m = own->modifiers[size_t(index)];
        Modifier test = m;
        test.deform_layer = clicked->id;
        uint64_t shape = clicked->drawing.shapes.size() == 1 ? clicked->drawing.shapes[0].id : 0;
        test.deform_part_from = test.deform_part_to = 0;
        for (const Shape &s : clicked->drawing.shapes) {
          test.deform_shape = s.id;
          Modifier as = test;
          if (vector_deform_kind(doc, *own, test) != DeformKind::None ||
              vector_deform_envelope_retype(doc, *own, as) ||
              (m.type == ModifierType::CurveDeform && vector_deform_takes_part(doc, test)))
          {
            shape = s.id;
            break;
          }
        }
        if (m.deform_layer != clicked->id || m.deform_shape != shape) {
          m.deform_part_from = m.deform_part_to = 0;
          m.deform_point_id = m.deform_point2_id = 0;
        }
        m.deform_layer = clicked->id;
        m.deform_shape = shape;
        /* Envelope takes a line or a loop alike: the Curve or Cage Deform that takes this one. */
        vector_deform_envelope_retype(doc, *own, m);
        C.undo->push(std::string(deform_type_name(m.type)) + " Shape", doc);
        return true;
      });
}

/* A Follow Deform's or Follow Point's point, past its label: Own Place or a point of `shape` on `shape_layer`, from the list
 * or with the eyedropper. `pick` takes the point's id (0: its own place) and finds what it's for by itself, as the
 * eyedropper calls it later. `id`, what it is now; `tag` says who's asking. */
static void follow_point_row(Context &C, Layer *shape_layer, uint64_t shape, uint64_t id, float width, const std::string &tag,
                             const std::function<bool(Context &, uint64_t)> &pick)
{
  const int on_shape = shape_layer ? drawing_shape_index(shape_layer->drawing, shape) : -1;
  const int picked = shape_layer && id != 0 ? drawing_point_index(shape_layer->drawing, id) : -1;
  const std::string name = id == 0 ? "Own Place" : picked >= 0 ? "Point " + std::to_string(picked) : "Point gone";
  ImGui::PushID(tag.c_str());
  ImGui::SetNextItemWidth(width - ImGui::GetFrameHeight() - 2.0f);
  ImGui::BeginDisabled(on_shape < 0);
  if (ImGui::BeginCombo("##follow_point", name.c_str())) {
    if (ImGui::Selectable("Own Place", id == 0) && id != 0) {
      pick(C, 0);
    }
    drawing_ensure_ids(shape_layer->drawing);
    for (const int p : shape_points(shape_layer->drawing, shape_layer->drawing.shapes[size_t(on_shape)])) {
      const uint64_t point = shape_layer->drawing.points[size_t(p)].id;
      if (ImGui::Selectable(("Point " + std::to_string(p)).c_str(), point == id) && point != id) {
        pick(C, point);
      }
    }
    ImGui::EndCombo();
  }
  ImGui::SameLine(0, 2);
  if (ui_pick_button("##follow_pick", "Eyedropper: click a point of the shape in the viewport",
                     ui_point_eyedropper_active(tag.c_str())))
  {
    drawing_ensure_ids(shape_layer->drawing);
    ui_point_eyedropper_start(shape_layer->id, shape, pick, [] { return std::string("Click a point of the shape"); },
                              tag.c_str());
  }
  ImGui::EndDisabled();
  ImGui::PopID();
}

static void vector_deform_modifier_body(Context &C, Layer &layer, Modifier &m, int index, float column)
{
  Document &doc = *C.document;
  bool done = false;
  const auto width = []() { return ImGui::GetContentRegionAvail().x - ui_key_button_width(); };

  /* The layer: any other drawing layer. */
  std::vector<const Layer *> drawings;
  merge_drawing_layers(doc.layers, drawings);
  /* (A frame-by-frame one has no one shape to bind to.) */
  std::erase_if(drawings, [&](const Layer *l) { return l->id == layer.id || l->frame_by_frame; });
  const Layer *target = layer_find(doc, m.deform_layer);
  const bool follows = m.type == ModifierType::FollowDeform;
  modifier_row_label("Layer", column, follows ? "The layer whose shape carries this one\nFrame by Frame drawings can't drive a deform"
                                              : "The layer whose shape bends this one\nFrame by Frame drawings can't drive a deform");
  ImGui::SetNextItemWidth(width());
  if (const uint64_t picked = layer_search_combo("##deform_layer", target ? target->name.c_str() : "Pick a layer",
                                                 drawings, m.deform_layer))
  {
    m.deform_layer = picked;
    target = layer_find(doc, picked);
    /* Its only shape, or its first grid's, picked for you. */
    m.deform_shape = target && target->drawing.shapes.size() == 1 ? target->drawing.shapes[0].id : 0;
    m.deform_part_from = m.deform_part_to = 0;
    m.deform_point_id = m.deform_point2_id = 0;
    done = true;
  }

  /* The shape: one of that layer's. */
  modifier_row_label("Shape", column, follows ? "The line, closed shape, grid or mesh that carries it"
                                       : m.type == ModifierType::CurveDeform ? "The line that bends it, or the shape with "
                                                                              "the Part of it that does"
                                       : m.type == ModifierType::CageDeform ? "The closed shape (a cage) that bends it"
                                                                             : "The grid, hand-drawn mesh or line "
                                                                               "that bends it");
  const float pick_w = ImGui::GetFrameHeight();
  ImGui::SetNextItemWidth(width() - pick_w - 2.0f);
  const int shape_index = target ? drawing_shape_index(target->drawing, m.deform_shape) : -1;
  ImGui::BeginDisabled(!target);
  if (ImGui::BeginCombo("##deform_shape",
                        shape_index >= 0 ? target->drawing.shapes[size_t(shape_index)].name.c_str() : "Pick a shape"))
  {
    for (const Shape &s : target->drawing.shapes) {
      /* Only the shapes this deform takes; the others say which one does. */
      Modifier test = m;
      test.deform_shape = s.id;
      test.deform_part_from = test.deform_part_to = 0;
      Modifier as = test;
      const bool fits = vector_deform_kind(doc, layer, test) != DeformKind::None ||
                        vector_deform_envelope_retype(doc, layer, as) ||
                        (m.type == ModifierType::CurveDeform && vector_deform_takes_part(doc, test));
      const ModifierType other = fits ? m.type : vector_deform_fitting_type(doc, layer, test);
      const std::string label = fits || other == m.type ? s.name
                                                        : s.name + "  (" + deform_type_name(other) + ")";
      ImGui::PushID(int(s.id));
      ImGui::BeginDisabled(!fits);
      if (ImGui::Selectable(label.c_str(), s.id == m.deform_shape) && s.id != m.deform_shape) {
        m.deform_shape = s.id;
        m.deform_part_from = m.deform_part_to = 0;
        m.deform_point_id = m.deform_point2_id = 0;
        vector_deform_envelope_retype(doc, layer, m);
        done = true;
      }
      ImGui::EndDisabled();
      ImGui::PopID();
    }
    ImGui::EndCombo();
  }
  ImGui::EndDisabled();
  /* Or click it in the viewport (its layer comes with it), as Boolean's eyedropper. */
  ImGui::SameLine(0, 2);
  const std::string pick_tag = "DEFORM:" + std::to_string(layer.id) + ":" + std::to_string(index);
  if (ui_pick_button("##deform_pick", "Eyedropper: click the shape that bends this layer",
                     ui_shape_eyedropper_active(pick_tag.c_str())))
  {
    deform_eyedropper_start(layer.id, index, pick_tag);
  }

  /* A Curve Deform's Part: one stretch of its shape, as the points selected on it say. */
  const auto part_row = [&](bool closed) {
    modifier_row_label("Part", column, "Follow only the stretch of points selected on the shape's layer");
    if (ImGui::Button("Use Selected Points")) {
      if (vector_deform_part_from_selection(doc, m)) {
        done = true;
      }
      else {
        report(ReportType::Warning, "Select the points along the part you want on the shape's layer, end to end: two at "
                                    "least, and not all the way round");
      }
    }
    if (m.deform_part_from != 0) {
      modifier_row_label("", column);
      if (closed && ImGui::Button("Other Side")) {
        std::swap(m.deform_part_from, m.deform_part_to);
        done = true;
      }
      if (closed) {
        ImGui::SameLine();
      }
      if (ImGui::Button("Clear")) {
        m.deform_part_from = m.deform_part_to = 0;
        done = true;
      }
    }
  };

  /* A mesh's Method, and its settings: Outline only where every cell has four sides. */
  const auto mesh_method_rows = [&](bool outline) {
    static const char *const METHOD_NAMES[] = {"Cells", "Outline", "Points"};
    static const char *const METHOD_TIPS[] = {
        "Each cell bends what is in it, fitting the mesh exactly",
        "Lines along the edge keep their width",
        "Each mesh line acts as a bone; weights are set at rest"};
    modifier_row_label("Method", column, "How what is in the mesh follows it");
    ImGui::SetNextItemWidth(ImGui::GetContentRegionAvail().x - ui_key_button_width());
    const int method = int(m.deform_mesh_method);
    if (ImGui::BeginCombo("##mesh_method", METHOD_NAMES[method])) {
      for (int k = 0; k < 3; k++) {
        if (k == int(MeshMethod::Outline) && !outline) {
          continue;
        }
        if (ImGui::Selectable(METHOD_NAMES[k], k == method) && k != method) {
          m.deform_mesh_method = MeshMethod(k);
          done = true;
        }
        if (ImGui::IsItemHovered(ImGuiHoveredFlags_DelayNormal)) {
          ImGui::SetTooltip("%s", METHOD_TIPS[k]);
        }
      }
      ImGui::EndCombo();
    }
    if (m.deform_mesh_method == MeshMethod::Points) {
      modifier_row_label("Falloff", column, "How far each mesh line's pull reaches past the nearest line");
      ImGui::SetNextItemWidth(ImGui::GetContentRegionAvail().x - ui_key_button_width());
      factor_slider("##mesh_falloff", &m.deform_falloff);
      if (ImGui::IsItemActive()) {
        C.wm->deform_range_preview = {layer.id, index, ImGui::GetFrameCount(),
                                      WindowManager::DeformRangePreview::What::Falloff};
      }
      done |= ImGui::IsItemDeactivatedAfterEdit();
    }
    if (m.deform_mesh_method == MeshMethod::Outline || m.deform_mesh_method == MeshMethod::Points) {
      modifier_row_label("Blend", column, "How evenly sides share what lies between them, as at corners");
      ImGui::SetNextItemWidth(ImGui::GetContentRegionAvail().x - ui_key_button_width());
      factor_slider("##mesh_blend", &m.deform_blend);
      if (ImGui::IsItemActive() && m.deform_mesh_method == MeshMethod::Points) {
        C.wm->deform_range_preview = {layer.id, index, ImGui::GetFrameCount(),
                                      WindowManager::DeformRangePreview::What::Blend};
      }
      done |= ImGui::IsItemDeactivatedAfterEdit();
    }
  };

  /* Cage Deform's Envelope's own Method and what goes with it (Curve Deform's Envelope is always Standard). */
  const auto envelope_rows = [&](const bool weighted) {
    static const char *const METHOD_NAMES[] = {"Standard", "Blended", "Seamless"};
    static const char *const METHOD_TIPS[] = {
        "Each point keeps its distance from its nearest place; can tear",
        "Points follow a smooth blend of the shape, never turning; no tears",
        "Like Standard, but blends where two places are equally near"};
    modifier_row_label("Envelope", column, "How what is around the shape follows it");
    ImGui::SetNextItemWidth(ImGui::GetContentRegionAvail().x - ui_key_button_width());
    const int method = int(m.deform_envelope_method);
    if (ImGui::BeginCombo("##envelope_method", METHOD_NAMES[method])) {
      for (int k = 0; k < 3; k++) {
        if (ImGui::Selectable(METHOD_NAMES[k], k == method) && k != method) {
          m.deform_envelope_method = EnvelopeMethod(k);
          done = true;
        }
        if (ImGui::IsItemHovered(ImGuiHoveredFlags_DelayNormal)) {
          ImGui::SetTooltip("%s", METHOD_TIPS[k]);
        }
      }
      ImGui::EndCombo();
    }
    if (weighted) {
      modifier_row_label("Pre-Blend", column, "Evens out how nearby places share a point");
      ImGui::SetNextItemWidth(ImGui::GetContentRegionAvail().x - ui_key_button_width());
      if (ui_drag_float("##pre_blend", &m.deform_pre_blend, 0.01f, 0.0f, 100.0f, "%.2f")) {
        m.deform_pre_blend = std::max(m.deform_pre_blend, 0.0f);
      }
      done |= ImGui::IsItemDeactivatedAfterEdit();
      modifier_row_label("Post-Blend", column, "Above 0 the nearest places lead more; below 0, it spreads further");
      ImGui::SetNextItemWidth(ImGui::GetContentRegionAvail().x - ui_key_button_width());
      ui_drag_float("##post_blend", &m.deform_post_blend, 0.01f, -10.0f, 10.0f, "%.2f");
      done |= ImGui::IsItemDeactivatedAfterEdit();
    }
  };

  /* What it makes of the shape. */
  const DeformKind kind = vector_deform_kind(doc, layer, m);
  /* The Envelope method bends a line (Curve Deform's) or a loop (Cage Deform's); a Follow Deform takes its shape as
   * the first of them that does. */
  const bool envelope_line = kind == DeformKind::Envelope && [&] {
    if (m.type != ModifierType::FollowDeform) {
      return m.type == ModifierType::CurveDeform;
    }
    Modifier as = m;
    as.type = ModifierType::CurveDeform;
    return vector_deform_kind(doc, layer, as) == DeformKind::Envelope;
  }();
  const bool envelope_cage = kind == DeformKind::Envelope && !envelope_line;
  modifier_row_label("", column);
  if (vector_deform_loops(doc, layer, m)) {
    ImGui::TextColored(ImGui::ColorConvertU32ToFloat4(ui_col(UiColor::MeaningWarningText)), "A loop: this layer bends that shape, so neither bends");
  }
  else if (kind == DeformKind::Grid) {
    ImGui::TextDisabled(follows ? "Grid: the point goes as its cell does" : "Grid: each cell bends what is in it");
    mesh_method_rows(true);
    if (vector_deform_drawn_grid(doc, layer, m)) {
      modifier_row_label("", column);
      if (ui_checkbox("Smooth", &m.deform_smooth)) {
        done = true;
      }
      if (ImGui::IsItemHovered(ImGuiHoveredFlags_DelayNormal)) {
        ImGui::SetTooltip("Bend through smooth lines across the grid's nodes, with no corners");
      }
    }
  }
  else if (kind == DeformKind::Cage || envelope_cage) {
    ImGui::TextDisabled(follows         ? "Cage: the point goes as the shape does"
                        : envelope_cage ? "Cage: each point follows its nearest place on the outline"
                                        : "Cage: what is in the shape bends with it");
    static const char *const METHOD_NAMES[] = {"Mean Value", "Rigid", "Outline", "Envelope"};
    static const char *const METHOD_TIPS[] = {
        "Smooth; the outline stays on the cage but the inside can squash",
        "Keeps the inside's shape as far as it can (a little slower)",
        "Each side carries what lies near it; lines keep their width",
        "Each point follows its nearest place on the outline"};
    modifier_row_label("Method", column, "How what is in the cage follows it");
    ImGui::SetNextItemWidth(ImGui::GetContentRegionAvail().x - ui_key_button_width());
    const int method = int(m.deform_cage_method);
    if (ImGui::BeginCombo("##cage_method", METHOD_NAMES[method])) {
      for (int k = 0; k < 4; k++) {
        if (ImGui::Selectable(METHOD_NAMES[k], k == method) && k != method) {
          m.deform_cage_method = CageMethod(k);
          done = true;
        }
        if (ImGui::IsItemHovered(ImGuiHoveredFlags_DelayNormal)) {
          ImGui::SetTooltip("%s", METHOD_TIPS[k]);
        }
      }
      ImGui::EndCombo();
    }
    if (envelope_cage && !follows) {
      envelope_rows(m.deform_envelope_method == EnvelopeMethod::Blended);
    }
    if (m.deform_cage_method == CageMethod::Outline) {
      modifier_row_label("Blend", column, "How evenly sides share what lies between them, as at corners");
      ImGui::SetNextItemWidth(ImGui::GetContentRegionAvail().x - ui_key_button_width());
      factor_slider("##deform_blend", &m.deform_blend);
      if (ImGui::IsItemActive() && !follows) {
        C.wm->deform_range_preview = {layer.id, index, ImGui::GetFrameCount(),
                                      WindowManager::DeformRangePreview::What::Blend};
      }
      done |= ImGui::IsItemDeactivatedAfterEdit();
      if (!follows) {
        modifier_row_label("Range", column, "How far into the cage a moved side bends things");
        ImGui::SetNextItemWidth(ImGui::GetContentRegionAvail().x - ui_key_button_width());
        factor_slider("##deform_range", &m.deform_range);
        if (ImGui::IsItemActive()) {
          C.wm->deform_range_preview = {layer.id, index, ImGui::GetFrameCount(),
                                        WindowManager::DeformRangePreview::What::Range};
        }
        done |= ImGui::IsItemDeactivatedAfterEdit();
      }
    }
  }
  else if (kind == DeformKind::Mesh) {
    ImGui::TextDisabled(follows ? "Mesh: the point goes as its cell does" : "Mesh: each cell bends what is in it");
    mesh_method_rows(false);
  }
  else if (kind == DeformKind::Wire) {
    ImGui::TextDisabled(follows ? "Wire: the point is pinned to the line" : "Wire: everything moves with the line, pinned to it (a bendy bone)");
  }
  else if (kind == DeformKind::Line || envelope_line) {
    const bool envelope = envelope_line;
    ImGui::TextDisabled(follows     ? "Line: the point goes along it"
                        : envelope ? "Line: each point follows its nearest place on the line"
                                   : "Line: what lies along it bends with it");
    static const char *const METHOD_NAMES[] = {"Smooth", "Envelope"};
    static const char *const METHOD_TIPS[] = {
        "Blends nearby places so sharp bends stay gentle; nothing tears",
        "Each point follows its nearest place on the line; may crease"};
    modifier_row_label("Method", column, "How what is around the line follows it");
    ImGui::SetNextItemWidth(ImGui::GetContentRegionAvail().x - ui_key_button_width());
    const int method = int(m.deform_curve_method);
    if (ImGui::BeginCombo("##curve_method", METHOD_NAMES[method])) {
      for (int k = 0; k < 2; k++) {
        if (ImGui::Selectable(METHOD_NAMES[k], k == method) && k != method) {
          m.deform_curve_method = CurveMethod(k);
          done = true;
        }
        if (ImGui::IsItemHovered(ImGuiHoveredFlags_DelayNormal)) {
          ImGui::SetTooltip("%s", METHOD_TIPS[k]);
        }
      }
      ImGui::EndCombo();
    }
    if (!envelope) {
      modifier_row_label("", column);
      if (ui_checkbox("Stretch", &m.deform_stretch)) {
        done = true;
      }
      if (ImGui::IsItemHovered(ImGuiHoveredFlags_DelayNormal)) {
        ImGui::SetTooltip("Stretch what lies along it as the line grows or shrinks");
      }
    }
    else {
      modifier_row_label("", column);
      if (ui_checkbox("Even Spacing", &m.deform_even_spacing)) {
        done = true;
      }
      if (ImGui::IsItemHovered(ImGuiHoveredFlags_DelayNormal)) {
        ImGui::SetTooltip("Follow only the curve's shape between its points;\nlonger handles don't slide the drawing along it");
      }
    }
    if (!follows && vector_deform_takes_part(doc, m)) {
      Modifier whole = m;
      whole.deform_part_from = whole.deform_part_to = 0;
      const DeformKind whole_kind = vector_deform_kind(doc, layer, whole);
      part_row(whole_kind != DeformKind::Line && whole_kind != DeformKind::Envelope);
    }
  }
  else if (m.type == ModifierType::CurveDeform && vector_deform_takes_part(doc, m)) {
    /* A closed shape with no Part, or one whose points have gone. */
    ImGui::TextDisabled("Closed shape: pick the Part of it to follow");
    part_row(true);
  }
  else if (target && drawing_shape_index(target->drawing, m.deform_shape) >= 0 &&
           vector_deform_fitting_type(doc, layer, m) != m.type)
  {
    /* The shape no longer fits (joined into cells, closed, opened): say which deform takes it, and switch. */
    const ModifierType fit = vector_deform_fitting_type(doc, layer, m);
    ImGui::TextColored(ImGui::ColorConvertU32ToFloat4(ui_col(UiColor::MeaningWarningText)), "This shape needs %s", deform_type_name(fit));
    modifier_row_label("", column);
    if (ImGui::Button((std::string("Switch to ") + deform_type_name(fit)).c_str())) {
      deform_type_set(m, fit);
      done = true;
    }
    if (ImGui::IsItemHovered(ImGuiHoveredFlags_DelayNormal)) {
      ImGui::SetTooltip("Make this modifier a %s, keeping its settings and painted weights", deform_type_name(fit));
    }
  }
  else {
    ImGui::TextDisabled(!target ? "Pick a layer, then its shape" : follows ? "Pick the shape it follows" : "Pick the shape that bends it");
  }
  /* Few points on a Points mesh: each side is a bone, a long stretch of it. */
  if (target && kind != DeformKind::None && vector_deform_sparse(doc, layer, m)) {
    ImGui::PushTextWrapPos(0.0f);
    ImGui::TextColored(ImGui::ColorConvertU32ToFloat4(ui_col(UiColor::MeaningWarningText)),
                       "Warning: %s has low point density. A Resample modifier on it will bend this more evenly",
                       target->name.c_str());
    ImGui::PopTextWrapPos();
    if (ImGui::IsItemHovered(ImGuiHoveredFlags_DelayNormal)) {
      ImGui::SetTooltip("A side is longer than half the shape's width or height");
    }
  }

  /* Strength: keyable, with its key button. */
  const std::string path = "modifiers[" + std::to_string(index) + "].strength";
  const int key_state = fields_key_state(doc, layer, {path});
  modifier_row_label("Strength", column, follows ? "How much of the shape's move it takes (0-1)"
                                                  : "How much of the deform shows (0-1)");
  ImGui::SetNextItemWidth(width());
  const int tint = ui_key_tint_push(key_state);
  const int driven = ui_driver_field_begin(C, layer.id, path, -1);
  float strength = m.deform_strength;
  if (ui_slider_float("##deform_strength", &strength, 0.0f, 1.0f, "%.3f")) {
    m.deform_strength = strength;
  }
  done |= ImGui::IsItemDeactivatedAfterEdit();
  ui_driver_typed(C, layer.id, path, -1);
  ui_driver_field_end(C, layer.id, path, -1, driven);
  ImGui::PopStyleColor(tint);
  if (ui_key_button("##deform_strength_key", key_state)) {
    operator_call(C, "anim.keyframe_toggle", {{"layer", std::to_string(layer.id)}, {"paths", path}});
  }
  ui_flash_row(layer.id, path);

  if (follows) {
    /* What it moves. A change leaves its point at the middle of what it now moves, if it was at the middle before. */
    const Modifier before_limit = m;
    static const char *const LIMIT_NAMES[] = {"None", "Shape", "Point Group"};
    static const char *const LIMIT_TIPS[] = {"The whole drawing follows", "Only one shape of this drawing follows",
                                             "Only the points of a point group follow, each by its weight"};
    modifier_row_label("Limit Method", column, "What it moves. The rest of the drawing stays as it is");
    ImGui::SetNextItemWidth(width());
    if (ImGui::BeginCombo("##follow_limit", LIMIT_NAMES[int(m.follow_limit)])) {
      for (int k = 0; k < 3; k++) {
        if (ImGui::Selectable(LIMIT_NAMES[k], k == int(m.follow_limit)) && k != int(m.follow_limit)) {
          m.follow_limit = FollowLimit(k);
          done = true;
        }
        if (ImGui::IsItemHovered(ImGuiHoveredFlags_DelayNormal)) {
          ImGui::SetTooltip("%s", LIMIT_TIPS[k]);
        }
      }
      ImGui::EndCombo();
    }
    if (m.follow_limit == FollowLimit::Shape) {
      modifier_row_label("Limit Shape", column, "The shape of this drawing that follows");
      ImGui::SetNextItemWidth(width() - pick_w - 2.0f);
      const int limit_index = drawing_shape_index(layer.drawing, m.follow_limit_shape);
      if (ImGui::BeginCombo("##follow_limit_shape",
                            limit_index >= 0 ? layer.drawing.shapes[size_t(limit_index)].name.c_str() : "Pick a shape"))
      {
        for (const Shape &s : layer.drawing.shapes) {
          ImGui::PushID(int(s.id));
          if (ImGui::Selectable(s.name.c_str(), s.id == m.follow_limit_shape) && s.id != m.follow_limit_shape) {
            m.follow_limit_shape = s.id;
            done = true;
          }
          ImGui::PopID();
        }
        ImGui::EndCombo();
      }
      ImGui::SameLine(0, 2);
      const std::string limit_tag = "FOLLOW_LIMIT:" + std::to_string(layer.id) + ":" + std::to_string(index);
      if (ui_pick_button("##follow_limit_pick", "Eyedropper: click the shape of this drawing that follows",
                         ui_shape_eyedropper_active(limit_tag.c_str())))
      {
        const uint64_t owner = layer.id;
        ui_shape_eyedropper_start(
            [owner, index](Context &C, uint64_t layer_id, int shape_index) {
              Document &doc = *C.document;
              Layer *own = layer_find(doc, owner);
              if (!own || index >= int(own->modifiers.size()) ||
                  own->modifiers[size_t(index)].type != ModifierType::FollowDeform)
              {
                return true;
              }
              const VectorDrawing shown = layer_evaluated_drawing(doc, *own, false);
              if (layer_id != owner || shape_index < 0 || shape_index >= int(shown.shapes.size()) ||
                  drawing_shape_index(own->drawing, shown.shapes[size_t(shape_index)].id) < 0)
              {
                return false;
              }
              Modifier &follow = own->modifiers[size_t(index)];
              const Modifier was = follow;
              follow.follow_limit_shape = shown.shapes[size_t(shape_index)].id;
              vector_deform_follow_limit_changed(doc, *own, was, follow);
              C.undo->push("Follow Deform", doc);
              return true;
            },
            [] { return std::string("Click the shape of this drawing that follows"); }, limit_tag.c_str());
      }
    }
    else if (m.follow_limit == FollowLimit::Group) {
      modifier_row_label("Point Group", column, "The points that follow, each by its weight (Shape tab > Point Groups)");
      ImGui::SetNextItemWidth(width());
      done |= point_group_combo(layer, m.follow_limit_group);
    }
    if (m.follow_limit != FollowLimit::None) {
      modifier_row_label("", column);
      if (ui_checkbox("Invert", &m.follow_limit_invert)) {
        done = true;
      }
      if (ImGui::IsItemHovered(ImGuiHoveredFlags_DelayNormal)) {
        ImGui::SetTooltip("Everything but those points follows");
      }
      /* Said rather than moving the whole drawing, so nothing jumps. */
      const ImVec4 warn(1.0f, 0.6f, 0.3f, 1.0f);
      if (m.follow_limit == FollowLimit::Shape && drawing_shape_index(layer.drawing, m.follow_limit_shape) < 0) {
        modifier_row_label("", column);
        ImGui::TextColored(warn, m.follow_limit_shape == 0 ? "Moves nothing: pick a shape" : "Moves nothing: its shape is gone");
      }
      else if (m.follow_limit == FollowLimit::Group &&
               std::none_of(layer.drawing.groups.begin(), layer.drawing.groups.end(),
                            [&](const PointGroup &g) { return g.name == m.follow_limit_group; }))
      {
        modifier_row_label("", column);
        if (m.follow_limit_group.empty()) {
          ImGui::TextColored(warn, "Moves nothing: pick a point group");
        }
        else {
          ImGui::TextColored(warn, "Moves nothing: no point group %s", m.follow_limit_group.c_str());
        }
      }
    }
    if (done) {
      vector_deform_follow_limit_changed(doc, layer, before_limit, m);
    }
    /* Its own place, or a point the shape already has. */
    const auto point_row = [&](bool second) {
      modifier_row_label(second ? "Second" : "Point", column,
                         "Own Place: a point of its own; or a point the shape already has");
      const uint64_t owner = layer.id;
      follow_point_row(C, layer_find(doc, m.deform_layer), m.deform_shape, second ? m.deform_point2_id : m.deform_point_id,
                       width(), "FOLLOW:" + std::to_string(owner) + ":" + std::to_string(index) + (second ? ":2" : ":1"),
                       [owner, index, second](Context &C, uint64_t point) {
                         Document &doc = *C.document;
                         Layer *own = layer_find(doc, owner);
                         if (own && index < int(own->modifiers.size()) &&
                             own->modifiers[size_t(index)].type == ModifierType::FollowDeform)
                         {
                           vector_deform_follow_pick(doc, *own, own->modifiers[size_t(index)], second, point);
                           C.undo->push("Follow Deform", doc);
                         }
                         return true;
                       });
    };
    point_row(false);
    modifier_row_label("", column);
    if (ui_checkbox("Show Point", &m.deform_show_point)) {
      done = true;
    }
    if (ImGui::IsItemHovered(ImGuiHoveredFlags_DelayNormal)) {
      ImGui::SetTooltip("Show the point in the viewport (drag on frame 0 to place it)");
    }
    modifier_row_label("", column);
    bool two = m.deform_two;
    if (ui_checkbox("Second Point", &two)) {
      vector_deform_follow_two(m, two);
      done = true;
    }
    if (ImGui::IsItemHovered(ImGuiHoveredFlags_DelayNormal)) {
      ImGui::SetTooltip("A second place on the shape, to turn and scale the drawing");
    }
    if (m.deform_two) {
      point_row(true);
    }
    ImGui::BeginDisabled(doc.frame_current == 0);
    for (const bool second : {false, true}) {
      /* A point of the shape goes as it does: there's nothing to shift. */
      if ((second && !m.deform_two) || (second ? m.deform_point2_id : m.deform_point_id) != 0) {
        continue;
      }
      const std::string shift_path = "modifiers[" + std::to_string(index) + (second ? "].shift2" : "].shift");
      const int shift_state = fields_key_state(doc, layer, {shift_path});
      modifier_row_label(second ? "Second Shift" : "Shift", column,
                         "How far the point slides along the shape on this frame");
      ImGui::SetNextItemWidth(width());
      const int shift_tint = ui_key_tint_push(shift_state);
      float2 &shift = second ? m.deform_shift2 : m.deform_shift;
      float values[2] = {shift.x, shift.y};
      if (ui_drag_float2(second ? "##deform_shift2" : "##deform_shift", values, 0.001f, -100.0f, 100.0f, "%.3f")) {
        shift = {values[0], values[1]};
      }
      done |= ImGui::IsItemDeactivatedAfterEdit();
      ImGui::PopStyleColor(shift_tint);
      if (ui_key_button(second ? "##deform_shift2_key" : "##deform_shift_key", shift_state)) {
        operator_call(C, "anim.keyframe_toggle", {{"layer", std::to_string(layer.id)}, {"paths", shift_path}});
      }
      ui_flash_row(layer.id, shift_path);
    }
    ImGui::EndDisabled();
    if (m.deform_two) {
      modifier_row_label("", column);
      if (ui_checkbox("Rotation", &m.deform_rotation)) {
        done = true;
      }
      ImGui::SameLine(0.0f, ui_space(UI_CHECK_GAP));
      if (ui_checkbox("Scale", &m.deform_scale)) {
        done = true;
      }
    }
    if (done) {
      C.undo->push("Follow Deform", doc);
    }
    return;
  }

  modifier_row_label("Precision", column, "How far a bent line may stray before points are added (Off: never)");
  ImGui::SetNextItemWidth(width());
  /* Resample Self has cut the segments already, so Precision has nothing to do with it on. */
  ImGui::BeginDisabled(m.deform_resample_self);
  ui_drag_float("##deform_precision", &m.deform_precision, 0.0002f, 0.0f, 1.0f,
                m.deform_precision > 0.0f && !m.deform_resample_self ? "%.4f" : "Off", ImGuiSliderFlags_AlwaysClamp);
  done |= ImGui::IsItemDeactivatedAfterEdit();
  ImGui::EndDisabled();
  modifier_row_label("", column);
  if (ui_checkbox("Resample Self", &m.deform_resample_self)) {
    done = true;
  }
  if (ImGui::IsItemHovered(ImGuiHoveredFlags_DelayNormal)) {
    ImGui::SetTooltip("Split segments as Resample does so lines follow the bend");
  }
  if (m.deform_resample_self) {
    done |= resample_rows(C, layer, m, index, column);
  }

  if (done) {
    C.undo->push(std::string(deform_type_name(m.type)) + " Settings", doc);
  }
}

/* A row with nothing but a note in its value column, wrapped: quiet, or in the warning colour. */
static void modifier_row_note(const std::string &text, float column, bool warning = false)
{
  modifier_row_label("", column);
  ImGui::PushStyleColor(ImGuiCol_Text, warning ? ImGui::ColorConvertU32ToFloat4(ui_col(UiColor::MeaningWarningText))
                                               : ImGui::GetStyleColorVec4(ImGuiCol_TextDisabled));
  ImGui::TextWrapped("%s", text.c_str());
  ImGui::PopStyleColor();
}

static void modifier_row_gap()
{
  ImGui::Dummy(ImVec2(1.0f, std::max(0.0f, ui_space(UI_GROUP_GAP) - ImGui::GetStyle().ItemSpacing.y)));
}

/* The layer whose Head or Tail row is held, and the frame it last said so on (the viewports may be drawn before it). */
static struct {
  uint64_t layer = 0;
  int frame = -2;
} g_bone_ends;

void ui_bone_ends_changing(uint64_t layer)
{
  g_bone_ends = {layer, ImGui::GetFrameCount()};
}

uint64_t ui_bone_ends_layer()
{
  return ImGui::GetFrameCount() - g_bone_ends.frame <= 1 ? g_bone_ends.layer : 0;
}

/* The Head (else Tail) row of Deform: Curve: how much of the bone by that end keeps the drawing's size. Shown as it changes, one
 * undo step when let go; one end pushed into the other moves it back, which comes again as the drag goes back. */
static void armature_end_row(Context &C, Layer &layer, bool head, float column, bool usable)
{
  /* The amounts before the drag under way, by this row (0: none is). */
  static struct {
    uint64_t layer = 0;
    bool by_head = false;
    float head = 0.0f, tail = 0.0f;
  } before;
  Document &doc = *C.document;
  modifier_row_label(head ? "Head" : "Tail", column);
  ImGui::PushID(head ? "bone_head" : "bone_tail");
  ImGui::BeginDisabled(!usable);
  ImGui::SetNextItemWidth(ImGui::CalcItemWidth());
  float percent = (head ? layer.parent_bone_head : layer.parent_bone_tail) * 100.0f;
  const bool changed = ui_drag_float("##amount", &percent, 0.5f, 0.0f, 100.0f, "%.0f%%", ImGuiSliderFlags_AlwaysClamp);
  ImGui::EndDisabled();
  const bool ended = ImGui::IsItemDeactivatedAfterEdit(), active = ImGui::IsItemActive();
  if (active) {
    ui_bone_ends_changing(layer.id);
  }
  const auto dragging = [&] { return before.layer == layer.id && before.by_head == head; };
  if (changed) {
    if (!dragging()) {
      before = {layer.id, head, layer.parent_bone_head, layer.parent_bone_tail};
    }
    const float amount = std::clamp(percent * 0.01f, 0.0f, 1.0f);
    (head ? layer.parent_bone_head : layer.parent_bone_tail) = amount;
    (head ? layer.parent_bone_tail : layer.parent_bone_head) =
        bone_end_amount_beside(amount, head ? before.tail : before.head);
    layer_touch(layer);
    /* (On a group, what it bends.) */
    if (layer.is_group()) {
      for (const Layer *l : document_layers_flat(doc)) {
        if (layer_inside(doc, l->id, layer.id)) {
          layer_touch(*layer_find(doc, l->id));
        }
      }
    }
  }
  if (ImGui::IsItemHovered(ImGuiHoveredFlags_DelayNormal | ImGuiHoveredFlags_AllowWhenDisabled)) {
    ImGui::SetTooltip("%s", head ? "How much of the bone, from its head, keeps the drawing's size as the bone stretches" :
                                   "How much of the bone, from its tail, keeps the drawing's size as the bone stretches");
  }
  ImGui::PopID();
  if (ended && dragging()) {
    char amounts[2][32];
    std::snprintf(amounts[0], sizeof(amounts[0]), "%g", double(layer.parent_bone_head));
    std::snprintf(amounts[1], sizeof(amounts[1]), "%g", double(layer.parent_bone_tail));
    layer.parent_bone_head = before.head;
    layer.parent_bone_tail = before.tail;
    before.layer = 0;
    operator_call(C, "layer.parent_bone_set", {{"head", amounts[0]}, {"tail", amounts[1]}});
  }
  else if (!active && !changed && dragging()) {
    before.layer = 0;
  }
}

/* The Armature modifier's body: what the bones of the bone group it is in do to the layer. A drawing follows them by its
 * points' weights or by one bone, its Parent Bone; a picture, a text or a group only by a bone. The same on every frame, and
 * set on any. */
static void armature_modifier_body(Context &C, Layer &layer, float column)
{
  Document &doc = *C.document;
  const Layer *inside = layer_armature(doc, layer.id);
  const Layer *group = inside ? layer_binding_group(doc, layer.id) : nullptr;
  if (!inside) {
    modifier_row_note("Not in a bone group", column, true);
    modifier_row_note("Move the layer back into one and it works again.", column);
    modifier_row_gap();
  }
  else if (group) {
    modifier_row_note("Set aside by " + group->name, column, true);
    modifier_row_label("", column);
    const uint64_t group_id = group->id;
    const std::string group_name = group->name;
    if (ui_button(("Go to " + group_name).c_str(), ImGui::CalcItemWidth())) {
      operator_call(C, "layer.select_at", {{"layer", std::to_string(group_id)}, {"mode", "SET"}});
      return;
    }
    if (ImGui::IsItemHovered(ImGuiHoveredFlags_DelayNormal)) {
      ImGui::SetTooltip("Select the group that moves this layer");
    }
    modifier_row_gap();
  }
  /* Taken out of its bone group it still names that one's bones. */
  static const Layer NO_BONES;
  const Layer *left = inside ? inside : layer_find(doc, layer.bones_left);
  const Layer &armature = left ? *left : NO_BONES;
  /* A copy posed Same as Original moves with its original's bones until it is given Own Bones (the Reference tab). */
  const bool same_as_original = layer.is_reference() && layer.reference.match_original;
  if (same_as_original && inside && !group) {
    modifier_row_note("Moves with its original's bones. Choose Own Bones in the Reference tab to give it its own.", column);
    modifier_row_gap();
  }
  const bool off = !inside || group || same_as_original;
  const bool usable = !off;
  const bool drawing = layer.has_drawing(), points = drawing || layer.is_group();
  const Bone *parent = bone_find(armature, layer.parent_bone);
  const std::string parent_name = parent ? parent->name : std::string();
  /* A choice of a few, with what each does, or where to go to set it. */
  const auto choice_row = [&](const char *label, const char *id, int now, int count, const char *const *names,
                              const char *const *tips, bool on) {
    modifier_row_label(label, column);
    ImGui::BeginDisabled(!on);
    const int picked = segmented(id, now, count, names, tips);
    ImGui::EndDisabled();
    return on ? picked : -1;
  };
  const auto set = [&](const char *key, const char *value) {
    operator_call(C, "layer.parent_bone_set", {{key, value}});
  };

  if (drawing) {
    static const char *const NAMES[] = {"Bone", "Weights"};
    static const char *const TIPS[] = {"The whole drawing follows one bone", "Each point follows bones by its weights"};
    static const char *const ARGS[] = {"BONE", "WEIGHTS"};
    const int k = choice_row("Follow", "##follow", layer.parent_bone != 0 ? 0 : 1, 2, NAMES, TIPS, usable);
    modifier_row_gap();
    if (k >= 0) {
      set("follow", ARGS[k]);
      return;
    }
  }
  if (drawing && layer.parent_bone == 0) {
    /* The bones its points are weighted to, in the armature's order. */
    std::set<uint64_t> weighted;
    for (const MeshPoint &p : layer.drawing.points) {
      for (const BoneWeight &w : p.weights) {
        if (w.bone != 0 && w.weight > 0.0f) {
          weighted.insert(w.bone);
        }
      }
    }
    std::string names;
    for (const Bone &b : armature.bones) {
      if (weighted.count(b.id)) {
        names += (names.empty() ? "" : ", ") + b.name;
      }
    }
    if (!names.empty()) {
      modifier_row_label("Bones", column);
      ImGui::PushStyleColor(ImGuiCol_Text, ImGui::GetStyleColorVec4(ImGuiCol_TextDisabled));
      ImGui::TextWrapped("%s", names.c_str());
      ImGui::PopStyleColor();
      return;
    }
    modifier_row_note("No weights yet", column);
    modifier_row_label("", column);
    ImGui::BeginDisabled(!usable);
    const bool automatic = ui_button("Automatic Weights", ImGui::CalcItemWidth());
    ImGui::EndDisabled();
    if (ImGui::IsItemHovered(ImGuiHoveredFlags_DelayNormal | ImGuiHoveredFlags_AllowWhenDisabled)) {
      ImGui::SetTooltip("Weight its points to the nearest bones");
    }
    if (automatic) {
      operator_call(C, "weight.automatic", {{"points", "ALL"}});
    }
    return;
  }

  modifier_row_label("Parent Bone", column);
  ImGui::BeginDisabled(!usable);
  /* Keep Animation (the checkbox under it): a change of bone keys the layer where it showed. */
  static bool keep_animation = false;
  const std::string keep_arg = keep_animation ? "1" : "0";
  ImGui::SetNextItemWidth(ImGui::CalcItemWidth() - ImGui::GetFrameHeight() - 2.0f);
  if (!parent && !off) {
    ImGui::PushStyleColor(ImGuiCol_Text, ui_col(UiColor::MeaningWarningText));
  }
  const bool open = ImGui::BeginCombo("##parent_bone", parent ? parent_name.c_str() : "Pick a bone",
                                      ImGuiComboFlags_HeightLarge);
  if (!parent && !off) {
    ImGui::PopStyleColor();
  }
  const bool combo_hovered = ImGui::IsItemHovered(ImGuiHoveredFlags_DelayNormal | ImGuiHoveredFlags_AllowWhenDisabled);
  if (open) {
    /* A search field on top, focused as it opens: typing narrows the list (any part of the name, any
     * case); Enter takes the first bone left. */
    static std::string search;
    if (ImGui::IsWindowAppearing()) {
      search.clear();
      ImGui::SetKeyboardFocusHere();
    }
    ImGui::SetNextItemWidth(-1);
    const bool entered = ui_input_text_hint("##search", "Search bones", &search,
                                            ImGuiInputTextFlags_EnterReturnsTrue);
    std::string needle = search;
    std::transform(needle.begin(), needle.end(), needle.begin(), [](unsigned char ch) { return char(std::tolower(ch)); });
    const auto matches = [&](const std::string &name) {
      std::string lower = name;
      std::transform(lower.begin(), lower.end(), lower.begin(), [](unsigned char ch) { return char(std::tolower(ch)); });
      return lower.find(needle) != std::string::npos;
    };
    const Bone *first = nullptr;
    for (const Bone &b : armature.bones) {
      if (!matches(b.name)) {
        continue;
      }
      first = first ? first : &b;
      if (ImGui::Selectable(b.name.c_str(), parent && b.id == parent->id)) {
        operator_call(C, "layer.parent_bone_set", {{"bone", b.name}, {"keep_animation", keep_arg}});
      }
    }
    if (!first && !needle.empty()) {
      ImGui::TextDisabled("No bone named like that");
    }
    if (entered && first) {
      operator_call(C, "layer.parent_bone_set", {{"bone", first->name}, {"keep_animation", keep_arg}});
      ImGui::CloseCurrentPopup();
    }
    ImGui::EndCombo();
  }
  ImGui::SameLine(0, 2);
  /* The eyedropper beside it: click the bone in the viewport. */
  const bool picking = inside && ui_bone_eyedropper_armature() == armature.id;
  if (ui_pick_button("##pick_parent_bone", "Click a bone in the viewport", picking)) {
    const uint64_t layer_id = layer.id;
    const std::string layer_name = layer.name;
    ui_bone_eyedropper_start(
        armature.id,
        [layer_id, keep_arg](Context &C, uint64_t bone_id) {
          const Layer *rig = layer_armature(*C.document, layer_id);
          const Bone *bone = rig ? bone_find(*rig, bone_id) : nullptr;
          if (bone) {
            /* As the dropdown: the active and selected layers. */
            operator_call(C, "layer.parent_bone_set", {{"bone", bone->name}, {"keep_animation", keep_arg}});
          }
          return true;
        },
        [layer_name] { return "Click the bone " + layer_name + " follows"; });
  }
  ImGui::EndDisabled();
  if (combo_hovered && !open) {
    ImGui::SetTooltip("%s", layer.is_group() ? "The bone everything in the group follows" : "The bone the layer follows");
  }
  /* Keep Animation: changing the bone leaves the layer where it showed on every keyed frame (Keep
   * Poses' reverse: the setup frame is left alone, the poses are kept). */
  modifier_row_label("", column);
  ImGui::BeginDisabled(!usable || (points && layer.points_follow_bone()));
  ui_checkbox("Keep Animation##parent_keep", &keep_animation);
  ImGui::EndDisabled();
  if (ImGui::IsItemHovered(ImGuiHoveredFlags_DelayNormal | ImGuiHoveredFlags_AllowWhenDisabled)) {
    ImGui::SetTooltip("Keep keyed frames looking the same when the bone changes");
  }
  modifier_row_gap();

  /* Deform: what the bone moves, the layer as a whole or its points (on a group, every drawing's inside). A picture, a video
   * or a text has no points to bend. */
  const bool bone_usable = usable && parent;
  const bool group_layer = layer.is_group();
  const bool regular = !parent || parent->type == BoneType::Regular;
  const bool curve = points && layer.parent_bone_points && !layer.attached_to_end();
  if (points) {
    static const char *const NAMES[] = {"Layer", "Curve"};
    static const char *const TIPS[] = {"Moves as a whole, squashing lines and stamps too",
                                       "Moves the points, bending with a bendy bone; lines keep their width"};
    static const char *const ARGS[] = {"LAYER", "CURVE"};
    const int k = choice_row("Deform", "##deform", curve ? 1 : 0, 2, NAMES, TIPS, bone_usable);
    if (k >= 0) {
      set("deform", ARGS[k]);
      return;
    }
  }
  /* Attached To (Layer, a regular bone): its whole move, or only its head's or tail's (a joint's round cap that never
   * squashes), with how it turns there. */
  if (!curve && regular) {
    static const char *const NAMES[] = {"Body", "Head", "Tail"};
    static const char *const TIPS[] = {"Follows the whole bone: turn, move, squash and stretch",
                                       "Follows only the bone's head: turned over as the bone is flipped, never squashed or stretched",
                                       "Follows only the bone's tip: turned over as the bone is flipped, never squashed or stretched"};
    static const char *const ARGS[] = {"BODY", "HEAD", "TAIL"};
    const int k = choice_row("Attached To", "##attached_to", int(layer.parent_bone_attach), 3, NAMES, TIPS, bone_usable);
    if (k >= 0) {
      set("attached_to", ARGS[k]);
      return;
    }
  }
  /* Head and Tail (Curve, a regular bone): how much by each end keeps the drawing's size. */
  if (curve && regular) {
    armature_end_row(C, layer, true, column, bone_usable);
    armature_end_row(C, layer, false, column, bone_usable);
  }
  /* Chain To (Deform: Curve): the points bend along the curves from the Parent Bone on through its connected
   * children to this bone. */
  if (curve && parent && regular) {
    const std::vector<size_t> chain = layer_curve_chain(armature, layer);
    /* Bendy Bones, of the bones it follows: straight ones bend nothing. */
    modifier_row_label("", column);
    ImGui::BeginDisabled(!bone_usable);
    bool bendy = parent->bendy;
    for (const size_t i : chain) {
      bendy = bendy && armature.bones[i].bendy;
    }
    if (ui_checkbox("Bendy Bones##parent_bendy", &bendy)) {
      std::string bones = parent_name;
      for (const size_t i : chain) {
        bones += armature.bones[i].id != parent->id ? "|" + armature.bones[i].name : "";
      }
      operator_call(C, "armature.bendy_set", {{"bones", bones}, {"bendy", bendy ? "1" : "0"}});
      ImGui::EndDisabled();
      return;
    }
    ImGui::EndDisabled();
    if (ImGui::IsItemHovered(ImGuiHoveredFlags_DelayNormal | ImGuiHoveredFlags_AllowWhenDisabled)) {
      ImGui::SetTooltip("Let the bones it follows bend, and the drawing with them");
    }
    modifier_row_label("Chain To", column);
    ImGui::BeginDisabled(!bone_usable);
    const std::string end_name = chain.size() > 1 ? armature.bones[chain.back()].name : parent_name;
    if (ImGui::BeginCombo("##chain_to", end_name.c_str())) {
      for (const Bone &b : armature.bones) {
        if (!bone_curve_chain_reaches(armature, layer.parent_bone, b.id)) {
          continue;
        }
        if (ImGui::Selectable(b.name.c_str(), b.name == end_name)) {
          operator_call(C, "layer.parent_bone_set", {{"chain_end", b.id == layer.parent_bone ? std::string() : b.name}});
        }
      }
      ImGui::EndCombo();
    }
    ImGui::EndDisabled();
    if (ImGui::IsItemHovered(ImGuiHoveredFlags_DelayNormal | ImGuiHoveredFlags_AllowWhenDisabled)) {
      ImGui::SetTooltip("The last bone of the chain it bends along");
    }
    /* Add Resample: a drawing bends, or keeps an end's size, only at points, so a long straight segment stays straight across
     * the bend until points are added along it. */
    if (drawing && !chain.empty() && std::none_of(layer.modifiers.begin(), layer.modifiers.end(),
                                [](const Modifier &m) { return m.type == ModifierType::Resample; }))
    {
      modifier_row_label("", column);
      ImGui::BeginDisabled(!bone_usable);
      const bool add = ui_button("Add Resample", ImGui::CalcItemWidth());
      ImGui::EndDisabled();
      if (ImGui::IsItemHovered(ImGuiHoveredFlags_DelayNormal | ImGuiHoveredFlags_AllowWhenDisabled)) {
        ImGui::SetTooltip("Add a Resample modifier so long straight segments can bend and stretch in parts");
      }
      if (add) {
        operator_call(C, "object.modifier_add", {{"type", "RESAMPLE"}, {"split", "LENGTH"}, {"spacing", "0.01"}});
        return;
      }
    }
  }
  /* Turn (attached to an end): how it turns there. */
  if (layer.attached_to_end()) {
    /* "With Bone" where there is room for it. */
    const bool room = ImGui::CalcTextSize("With Bone Halfway Never").x + 12.0f <= ImGui::CalcItemWidth() - column;
    const char *const NAMES[] = {room ? "With Bone" : "Bone", "Halfway", "Never"};
    static const char *const TIPS[] = {"Turns as the bone turns",
                                       "Turns halfway between the bone and the connected one, like a knee cap",
                                       "Keeps its angle and only moves"};
    static const char *const ARGS[] = {"BONE", "HALF", "NONE"};
    const int k = choice_row("Turn", "##attach_turn", int(layer.parent_bone_turn), 3, NAMES, TIPS, bone_usable);
    if (k >= 0) {
      set("turn", ARGS[k]);
      return;
    }
  }
  /* Where it comes after everything, whatever its place in the stack. */
  if (parent && !curve) {
    modifier_row_note(std::string("Moves the whole ") + (group_layer ? "group" : "layer") +
                          (points ? ", after the other modifiers" : ""), column);
  }
}

/* The modifier stack: Add Modifier, then a box per modifier, top first. Drag a box by
 * its handle (the dots on the right) to change the order. */
static void modifiers_panel(Context &C, Layer &layer)
{
  Document &doc = *C.document;
  const ImGuiStyle &style = ImGui::GetStyle();
  if (ImGui::Button("+  Add Modifier", ImVec2(-1, 0))) {
    ui_dropdown_open("##add_modifier");
  }
  if (ImGui::BeginPopup("##add_modifier")) {
    /* Pictures, video, text and raster layers have no points for the others to work on. */
    const bool others = layer.has_drawing() || layer.is_group();
    if (!layer.is_bone_layer()) {
      const char *why = layer_armature_add_refused(doc, layer);
      if (ImGui::MenuItem("Armature", nullptr, false, !why)) {
        operator_call(C, "object.modifier_add", {{"type", "ARMATURE"}});
      }
      if (ImGui::IsItemHovered(ImGuiHoveredFlags_DelayNormal | ImGuiHoveredFlags_AllowWhenDisabled)) {
        ImGui::SetTooltip("%s", why                 ? why
                                : layer.is_group() ? "Move everything in the group with a bone"
                                                   : "Move the layer with the bones of its bone group");
      }
      if (why && !layer_armature(doc, layer.id)) {
        ImGui::TextDisabled("%s", why);
      }
      if (others) {
        ImGui::Separator();
      }
    }
    if (layer.has_drawing()) {
      ImGui::TextDisabled("Generate");
      if (ImGui::MenuItem("Bevel")) {
        operator_call(C, "object.modifier_add", {{"type", "BEVEL"}});
      }
      if (ImGui::IsItemHovered(ImGuiHoveredFlags_DelayNormal)) {
        ImGui::SetTooltip("Round off the drawing's corners");
      }
      if (ImGui::MenuItem("Resample")) {
        operator_call(C, "object.modifier_add", {{"type", "RESAMPLE"}});
      }
      if (ImGui::IsItemHovered(ImGuiHoveredFlags_DelayNormal)) {
        ImGui::SetTooltip("Split segments into smaller pieces for smoother bends");
      }
      if (ImGui::MenuItem("Boolean")) {
        operator_call(C, "object.modifier_add", {{"type", "BOOLEAN"}});
      }
      if (ImGui::IsItemHovered(ImGuiHoveredFlags_DelayNormal)) {
        ImGui::SetTooltip("Join this layer's shapes with other layers' into one outline");
      }
      ImGui::Separator();
    }
    if (others) {
      ImGui::TextDisabled(layer.is_group() ? "Deform every drawing inside" : "Deform");
    }
    if (others && ImGui::MenuItem("Curve Deform")) {
      operator_call(C, "object.modifier_add", {{"type", "CURVE_DEFORM"}});
    }
    if (others && ImGui::IsItemHovered(ImGuiHoveredFlags_DelayNormal)) {
      ImGui::SetTooltip("Bend the drawing along an open line on another layer");
    }
    if (others && ImGui::MenuItem("Cage Deform")) {
      operator_call(C, "object.modifier_add", {{"type", "CAGE_DEFORM"}});
    }
    if (others && ImGui::IsItemHovered(ImGuiHoveredFlags_DelayNormal)) {
      ImGui::SetTooltip("Bend the drawing with a closed shape on another layer");
    }
    if (others && ImGui::MenuItem("Mesh Deform")) {
      operator_call(C, "object.modifier_add", {{"type", "MESH_DEFORM"}});
    }
    if (others && ImGui::IsItemHovered(ImGuiHoveredFlags_DelayNormal)) {
      ImGui::SetTooltip("Bend the drawing with a grid or mesh on another layer");
    }
    /* No Envelope Deform item (taken out 2026-12-08): Envelope is a Method of Curve and Cage Deform. */
    if (layer.has_drawing()) {
      if (ImGui::MenuItem("Follow Deform")) {
        operator_call(C, "object.modifier_add", {{"type", "FOLLOW_DEFORM"}});
      }
      if (ImGui::IsItemHovered(ImGuiHoveredFlags_DelayNormal)) {
        ImGui::SetTooltip("Keep the drawing on a shape on another layer without bending it");
      }
    }
    ImGui::EndPopup();
  }
  ImGui::Spacing();

  int remove = -1, drag_from = -1, drag_to = -1, apply = -1, duplicate = -1;
  const float h = ImGui::GetFrameHeight();
  const float join = ui_space(UI_JOIN_GAP);
  /* Apply needs the setup frame, as the rig's changes do. */
  const bool setup = doc.frame_current == 0;
  /* The most view buttons (Show Points, Show Mesh) a card here has: each card keeps room for that many, so the eyes
   * line up. */
  int view_slots = 0;
  for (const Modifier &m : layer.modifiers) {
    view_slots = std::max(view_slots, int(modifier_makes_points(m)) + int(modifier_bends(m.type)));
  }
  for (int i = 0; i < int(layer.modifiers.size()); i++) {
    Modifier &m = layer.modifiers[i];
    const bool armature = m.type == ModifierType::Armature;
    const bool can_apply = modifier_can_apply(m) && setup;
    ImGui::PushID(i);
    /* A box as the other panels' (the mask cards'): its header the arrow, its kind, its name, Show Points and Show
     * Mesh where it has them, its eye and menu joined, and x; the grip drags it to another place in the stack. */
    bool expanded = m.show_expanded;
    ImRect room, last_rect;
    if (!ui_card_begin("modifier_card_" + std::to_string(i), m.name.c_str(), &expanded, &room, &last_rect,
                       MODIFIER_PAYLOAD, &i, sizeof(int), "Drag to reorder"))
    {
      ImGui::PopID();
      continue;
    }
    if (expanded != m.show_expanded) {
      m.show_expanded = expanded;
    }
    ImDrawList *dl = ImGui::GetWindowDrawList();
    const float row_y = room.Min.y + std::round((room.GetHeight() - h) * 0.5f);
    ImGui::SetCursorScreenPos(ImVec2(room.Min.x, row_y));
    const float menu_w = std::round(h * 0.8f);
    const float views_w = view_slots > 0 ? float(view_slots) * h + float(view_slots - 1) * join + 4.0f : 0.0f;
    const float right_w = 4.0f + views_w + h + join + menu_w + 2.0f + h;
    const float title_w = std::max(40.0f, room.GetWidth() - h - right_w);
    /* Its kind. */
    {
      const ImVec2 kind_at = ImGui::GetCursorScreenPos();
      ImGui::Dummy(ImVec2(h, h));
      modifier_type_icon(dl, kind_at + ImVec2(h * 0.5f, h * 0.5f), h * 0.3f, m.type);
      ImGui::SameLine(0, 0);
    }
    ImGui::SetNextItemWidth(title_w);
    ui_input_text("##name", &m.name);
    if (ImGui::IsItemDeactivatedAfterEdit()) {
      C.undo->push("Rename Modifier", doc);
    }
    ImGui::SameLine(0, 4);
    /* Show Points (on the modifiers that add points) and Show Mesh (on the deforms that bend), joined. */
    const float views_x = ImGui::GetCursorScreenPos().x;
    {
      const bool points = modifier_makes_points(m), mesh = modifier_bends(m.type);
      ImGui::BeginDisabled(!m.show);
      if (points) {
        const int added = modifier_added_points(doc, layer, size_t(i));
        const std::string tip = "Show the points this modifier adds: " +
                                (added > 0 ? std::to_string(added) + (added == 1 ? " point" : " points") + " now"
                                           : std::string("it adds none now"));
        if (icon_toggle("##points", m.show_points && m.show, tip.c_str(), icon_points, false,
                        mesh ? ImDrawFlags_RoundCornersLeft : ImDrawFlags_RoundCornersAll))
        {
          m.show_points = !m.show_points;
          C.undo->push("Modifier Show Points", doc);
        }
        if (mesh) {
          ImGui::SameLine(0, join);
        }
      }
      if (mesh) {
        if (icon_toggle("##mesh", m.show_mesh && m.show,
                        "Show Mesh: a grid showing how this deform bends space",
                        icon_grid, false, points ? ImDrawFlags_RoundCornersRight : ImDrawFlags_RoundCornersAll))
        {
          m.show_mesh = !m.show_mesh;
          C.undo->push("Modifier Show Mesh", doc);
        }
      }
      ImGui::EndDisabled();
    }
    /* Its eye (the Layers editor's), in the viewport and in renders at once, and the menu's arrow, joined. */
    ImGui::SetCursorScreenPos(ImVec2(views_x + views_w, row_y));
    {
      const ImVec2 eye_at = ImGui::GetCursorScreenPos();
      ui_join_next(ImDrawFlags_RoundCornersLeft);
      if (ui_button("##eye", h, h)) {
        m.show = !m.show;
        C.undo->push(m.show ? "Show Modifier" : "Hide Modifier", doc);
      }
      if (ImGui::IsItemHovered(ImGuiHoveredFlags_DelayNormal)) {
        ImGui::SetTooltip(m.show ? "Visible: the modifier works. Click to turn it off"
                                 : "Hidden: the modifier does nothing. Click to turn it on");
      }
      ui_icon_centered(dl, m.show ? "eye_open" : "eye_closed", eye_at + ImVec2(h * 0.5f, h * 0.5f),
                       std::round(ui_space(16.0f)), ui_col(UiColor::Text));
    }
    /* The header menu: Apply, Duplicate, Change Type, Move to First / Last. */
    ImGui::SameLine(0, join);
    const ImVec2 menu_at = ImGui::GetCursorScreenPos();
    ui_join_next(ImDrawFlags_RoundCornersRight);
    if (ui_button("##menu", menu_w, h)) {
      ImGui::OpenPopup("##modifier_menu");
    }
    ui_icon_centered(dl, "arrow_down", menu_at + ImVec2(menu_w * 0.5f, h * 0.5f), std::round(ui_space(12.0f)),
                     ui_col(UiColor::Text));
    if (ImGui::IsItemHovered(ImGuiHoveredFlags_DelayNormal)) {
      ImGui::SetTooltip("Apply, duplicate or move the modifier");
    }
    if (ImGui::BeginPopup("##modifier_menu")) {
      if (ImGui::MenuItem("Apply", "Ctrl A", false, can_apply)) {
        apply = i;
      }
      if (ImGui::IsItemHovered(ImGuiHoveredFlags_DelayNormal | ImGuiHoveredFlags_AllowWhenDisabled)) {
        ImGui::SetTooltip(armature ? "Armature can't be applied: on Setup it changes nothing"
                          : !setup ? setup_only_text(*C.document, "make it part of the drawing").c_str()
                                   : "Make it part of the drawing, and remove it");
      }
      if (ImGui::MenuItem("Duplicate", "Shift D", false, !armature)) {
        duplicate = i;
      }
      /* The parent bone keyed onto the selection on each of its keyed frames. */
      if (armature && layer.parent_bone != 0 && (layer.has_drawing() || layer.is_group())) {
        const bool matched = layer.is_reference() && layer.reference.match_original;
        if (ImGui::MenuItem("Bone Follows Selection", nullptr, false,
                            !matched && (doc.frame_current != 0 || !doc.action.empty())))
        {
          operator_call(C, "layer.bone_follow_selection");
        }
        if (ImGui::IsItemHovered(ImGuiHoveredFlags_DelayNormal | ImGuiHoveredFlags_AllowWhenDisabled)) {
          ImGui::SetTooltip("Key the parent bone to follow the selected points on each keyed frame");
        }
      }
      if (modifier_bends(m.type) && ImGui::BeginMenu("Change Type")) {
        /* Another deform, keeping its settings and painted weights. */
        for (const ModifierType type :
             {ModifierType::CurveDeform, ModifierType::CageDeform, ModifierType::MeshDeform})
        {
          if (ImGui::MenuItem(deform_type_name(type), nullptr, type == m.type) && type != m.type) {
            deform_type_set(m, type);
            C.undo->push("Change Modifier Type", doc);
          }
        }
        ImGui::EndMenu();
      }
      ImGui::Separator();
      if (ImGui::MenuItem("Move to First", nullptr, false, i > 0)) {
        drag_from = i;
        drag_to = 0;
      }
      if (ImGui::MenuItem("Move to Last", nullptr, false, i + 1 < int(layer.modifiers.size()))) {
        drag_from = i;
        drag_to = int(layer.modifiers.size());
      }
      ImGui::EndPopup();
    }
    /* Delete, one click away. */
    ImGui::SameLine(0, 2);
    const ImVec2 x_at = ImGui::GetCursorScreenPos();
    if (ImGui::InvisibleButton("##delete", ImVec2(h, h))) {
      remove = i;
    }
    if (ImGui::IsItemHovered()) {
      dl->AddRectFilled(x_at, x_at + ImVec2(h, h), ImGui::GetColorU32(ImGuiCol_ButtonHovered), 3.0f);
    }
    {
      const ImVec2 xc(x_at.x + h * 0.5f, x_at.y + h * 0.5f);
      const float xs = h * 0.2f;
      dl->AddLine(ImVec2(xc.x - xs, xc.y - xs), ImVec2(xc.x + xs, xc.y + xs), COL_MOD_ICON, 1.5f);
      dl->AddLine(ImVec2(xc.x - xs, xc.y + xs), ImVec2(xc.x + xs, xc.y - xs), COL_MOD_ICON, 1.5f);
    }
    if (ImGui::IsItemHovered(ImGuiHoveredFlags_DelayNormal)) {
      ImGui::SetTooltip(armature ? "Delete modifier (weights are kept)" : "Delete modifier");
    }
    ui_card_body();
    const float inner_w = ImGui::GetContentRegionAvail().x;

    /* Body: faded while its eye is shut, as a mask card's is. */
    if (m.show_expanded) {
      ImGui::PushStyleVar(ImGuiStyleVar_Alpha, style.Alpha * (m.show ? 1.0f : 0.5f));
      const float column = inner_w * 0.38f;
      ImGui::PushItemWidth(-4.0f);
      if (armature) {
        armature_modifier_body(C, layer, column);
      }
      else if (m.type == ModifierType::Boolean) {
        merge_modifier_body(C, layer, m, i, column);
      }
      else if (m.type == ModifierType::Bevel) {
        bevel_modifier_body(C, layer, m, i, column);
      }
      else if (m.type == ModifierType::Resample) {
        resample_modifier_body(C, layer, m, i, column);
      }
      else if (modifier_is_deform(m.type)) {
        vector_deform_modifier_body(C, layer, m, i, column);
      }
      ImGui::PopItemWidth();
      ImGui::PopStyleVar();
    }
    /* Over its card: Ctrl A applies it (not the Armature modifier, and only on Setup), Shift D
     * duplicates it. */
    if (ImGui::IsWindowHovered(ImGuiHoveredFlags_ChildWindows) &&
        ImGui::IsMouseHoveringRect(last_rect.Min, last_rect.Max) && !ImGui::GetIO().WantTextInput &&
        !ImGui::IsAnyItemActive())
    {
      if (ImGui::IsKeyChordPressed(ImGuiMod_Ctrl | ImGuiKey_A, ImGuiInputFlags_None, ImGuiKeyOwner_Any)) {
        if (can_apply) {
          apply = i;
        }
        else {
          report(ReportType::Warning, armature ? "The Armature modifier can't be applied"
                                               : setup_only_text(*C.document, "apply it"));
        }
      }
      if (!armature && ImGui::IsKeyChordPressed(ImGuiMod_Shift | ImGuiKey_D, ImGuiInputFlags_None, ImGuiKeyOwner_Any)) {
        duplicate = i;
      }
    }
    /* A modifier dropped on the card goes before it above its middle, after it below. */
    const ImGuiPayload *dragged = ImGui::GetDragDropPayload();
    if (dragged && dragged->IsDataType(MODIFIER_PAYLOAD) &&
        ImGui::BeginDragDropTargetCustom(last_rect, ImGui::GetID("##card_drop")))
    {
      const bool upper = ImGui::GetIO().MousePos.y < last_rect.GetCenter().y;
      const float line_y = upper ? last_rect.Min.y - 3.0f : last_rect.Max.y + 3.0f;
      ImGui::GetWindowDrawList()->AddLine(ImVec2(last_rect.Min.x, line_y), ImVec2(last_rect.Max.x, line_y),
                                          UI_DROP_LINE_COLOR, 2.0f);
      if (const ImGuiPayload *payload =
              ImGui::AcceptDragDropPayload(MODIFIER_PAYLOAD, ImGuiDragDropFlags_AcceptNoDrawDefaultRect)) {
        drag_from = *static_cast<const int *>(payload->Data);
        drag_to = upper ? i : i + 1;
      }
      ImGui::EndDragDropTarget();
    }
    ImGui::PopID();
  }
  /* In a bone group with no Armature: what moves it, or that nothing does. */
  if (!layer.is_bone_layer() && layer_armature_index(layer) < 0 && layer_armature(doc, layer.id)) {
    const Layer *group = layer_binding_group(doc, layer.id);
    const bool matched = layer.is_reference() && layer.reference.match_original;
    std::string note = group     ? group->name + " moves this layer"
                       : matched ? "Moves with its original's bones"
                                 : std::string("Bones don't move this ") + (layer.is_group() ? "group" : "layer");
    if (!group && !matched && layer.has_drawing() && layer_weighted(layer)) {
      note += ". Its weights are kept for when Armature is added again";
    }
    ui_boxes_note(note.c_str());
  }
  if (remove >= 0) {
    operator_call(C, "object.modifier_remove", {{"index", std::to_string(remove)}});
  }
  if (apply >= 0) {
    operator_call(C, "object.modifier_apply", {{"index", std::to_string(apply)}});
  }
  if (duplicate >= 0) {
    operator_call(C, "object.modifier_duplicate", {{"index", std::to_string(duplicate)}});
  }
  if (drag_from >= 0) {
    /* Index the modifier ends up at, after taking it out of its place. */
    const int to = drag_to > drag_from ? drag_to - 1 : drag_to;
    if (to != drag_from) {
      operator_call(C, "object.modifier_move_to", {{"index", std::to_string(drag_from)}, {"to", std::to_string(to)}});
    }
  }
}

/* --- Bone Constraints tab: the Modifiers tab's boxes, for the active bone's constraints ------- */

static constexpr const char *CONSTRAINT_PAYLOAD = "OANIM_BONE_CONSTRAINT";

/* A constraint's icon: a spring for Dynamics, the link icon for IK (a chain), two linked rings for the rest. */
static void constraint_type_icon(ImDrawList *dl, ImVec2 c, float s, BoneConstraintType type)
{
  if (type == BoneConstraintType::Dynamics) {
    ImVec2 pts[7];
    for (int i = 0; i < 7; i++) {
      pts[i] = ImVec2(c.x - s + float(i) * s / 3.0f, c.y + (i % 2 == 0 ? -s * 0.5f : s * 0.5f));
    }
    dl->AddPolyline(pts, 7, COL_MOD_ICON, 0, 1.3f);
  }
  else {
    dl->AddCircle(ImVec2(c.x - s * 0.35f, c.y), s * 0.55f, COL_MOD_ICON, 0, 1.3f);
    dl->AddCircle(ImVec2(c.x + s * 0.35f, c.y), s * 0.55f, COL_MOD_ICON, 0, 1.3f);
  }
}

/* The Bone Constraints tab: Add Bone Constraint, then a box per constraint, top first, laid
 * out as the Modifiers tab. Drag a box by its handle to change the order; Dynamics stays last. */
static void constraints_panel(Context &C, Layer &armature)
{
  Document &doc = *C.document;
  const ImGuiStyle &style = ImGui::GetStyle();
  /* Only the active bone's, and only while it is selected: with nothing selected there is no bone
   * to give constraints to (the active bone stays remembered after deselecting). */
  Bone *bone = bone_find(armature, armature.active_bone);
  if (!bone || !(bone->selected || bone->select_head || bone->select_tail)) {
    ImGui::TextWrapped("Select a bone to give it constraints.");
    return;
  }
  const std::string bone_name = bone->name;
  if (ImGui::Button("+  Add Bone Constraint", ImVec2(-1, 0))) {
    ui_dropdown_open("##add_constraint");
  }
  if (ImGui::BeginPopup("##add_constraint")) {
    /* Grouped by what they do. */
    static const std::pair<const char *, std::vector<BoneConstraintType>> groups[] = {
        {"Transform",
         {BoneConstraintType::CopyLocation, BoneConstraintType::CopyRotation, BoneConstraintType::CopyScale,
          BoneConstraintType::LimitAngle}},
        {"Tracking", {BoneConstraintType::TrackTo, BoneConstraintType::StretchTo, BoneConstraintType::IKEnd, BoneConstraintType::IKBase, BoneConstraintType::LookAt}},
        {"Limit", {BoneConstraintType::LimitShape}},
        {"Relationship", {BoneConstraintType::ChildOf, BoneConstraintType::FollowPoint,
                          BoneConstraintType::IndependentAngle, BoneConstraintType::MaintainVolume}},
        {"Physics", {BoneConstraintType::Dynamics}},
    };
    for (const auto &[group, types] : groups) {
      ImGui::TextDisabled("%s", group);
      for (const BoneConstraintType type : types) {
        /* A controller lists only what works on it (its knob or its box). */
        if (bone_is_controller(*bone) && !controller_constraint_works(type)) {
          continue;
        }
        if (ImGui::MenuItem(bone_constraint_name(type))) {
          operator_call(C, "armature.constraint_add",
                        {{"type", bone_constraint_identifier(type)}, {"bone", bone_name}});
        }
      }
    }
    ImGui::EndPopup();
  }
  ImGui::Spacing();
  if (bone->constraints.empty()) {
    ImGui::TextDisabled("%s has no constraints. They act on posed frames, never on the setup frame (0).",
                        bone_name.c_str());
    return;
  }

  int remove = -1, drag_from = -1, drag_to = -1;
  const float h = ImGui::GetFrameHeight();
  for (int i = 0; i < int(bone->constraints.size()); i++) {
    BoneConstraint &c = bone->constraints[i];
    const bool dynamics = c.type == BoneConstraintType::Dynamics;
    ImGui::PushID(i);
    ImDrawList *dl = ImGui::GetWindowDrawList();
    dl->ChannelsSplit(2);
    dl->ChannelsSetCurrent(1);
    const ImVec2 box_min = ImGui::GetCursorScreenPos();
    const float box_w = ImGui::GetContentRegionAvail().x;
    ImGui::SetCursorScreenPos(ImVec2(box_min.x + 4.0f, box_min.y + 4.0f));
    ImGui::BeginGroup();

    /* Header: collapse arrow, icon, name, on/off, X, drag handle. */
    const float inner_w = box_w - 8.0f;
    if (ImGui::ArrowButtonEx("##expand", c.expanded ? ImGuiDir_Down : ImGuiDir_Right, ImVec2(h * 0.8f, h),
                             ImGuiButtonFlags_None)) {
      c.expanded = !c.expanded;
    }
    ImGui::SameLine(0, 2);
    const ImVec2 icon_at = ImGui::GetCursorScreenPos();
    ImGui::Dummy(ImVec2(h, h));
    constraint_type_icon(dl, ImVec2(icon_at.x + h * 0.5f, icon_at.y + h * 0.5f), h * 0.3f, c.type);
    if (ImGui::IsItemHovered(ImGuiHoveredFlags_DelayNormal)) {
      ImGui::SetTooltip("%s", bone_constraint_name(c.type));
    }
    ImGui::SameLine(0, 2);
    const float right_w = h * 2.0f + h * 0.8f + style.ItemSpacing.x * 2.0f + 6.0f;
    ImGui::SetNextItemWidth(std::max(40.0f, inner_w - (ImGui::GetCursorScreenPos().x - box_min.x) - right_w));
    if (c.name.empty()) {
      c.name = bone_constraint_name(c.type);
    }
    ui_input_text("##name", &c.name);
    if (ImGui::IsItemDeactivatedAfterEdit()) {
      C.undo->push("Rename Constraint", doc);
    }
    ImGui::SameLine(0, 4);
    {
      /* Drivable, as the constraint toggle: purple and naming its driver while driven. */
      const std::string enabled_path = "bones[\"" + bone_name + "\"].constraints[" + std::to_string(i) + "].enabled";
      const int driven = ui_driver_field_begin(C, armature.id, enabled_path, -1);
      if (icon_toggle("##enabled", c.enabled, "Enable or disable the constraint", icon_monitor, driven > 0)) {
        c.enabled = !c.enabled;
        C.undo->push("Constraint On/Off", doc);
      }
      ui_driver_field_end(C, armature.id, enabled_path, -1, driven);
    }
    ImGui::SameLine(0, 4);
    ImGui::PushStyleColor(ImGuiCol_Button, IM_COL32(0, 0, 0, 0));
    if (ui_icon_button("X", "remove", h, h)) {
      remove = i;
    }
    ImGui::PopStyleColor();
    if (ImGui::IsItemHovered(ImGuiHoveredFlags_DelayNormal)) {
      ImGui::SetTooltip("Delete constraint");
    }
    ImGui::SameLine(0, 2);
    /* The drag handle (Dynamics stays last: it has none). */
    const ImVec2 grip = ImGui::GetCursorScreenPos();
    ImGui::BeginDisabled(dynamics);
    ImGui::InvisibleButton("##grip", ImVec2(h * 0.8f, h));
    const bool grip_hovered = !dynamics && (ImGui::IsItemHovered() || ImGui::IsItemActive());
    ImGui::EndDisabled();
    for (int r = 0; r < 3 && !dynamics; r++) {
      for (int k = 0; k < 2; k++) {
        dl->AddCircleFilled(ImVec2(grip.x + h * 0.25f + k * h * 0.3f, grip.y + h * 0.3f + r * h * 0.2f), 1.4f,
                            grip_hovered ? COL_MOD_ICON : ui_col(UiColor::IconRowDim));
      }
    }
    if (grip_hovered) {
      ImGui::SetMouseCursor(ImGuiMouseCursor_ResizeAll);
    }
    if (!dynamics && ImGui::BeginDragDropSource()) {
      ImGui::SetDragDropPayload(CONSTRAINT_PAYLOAD, &i, sizeof(int));
      ImGui::TextUnformatted(c.name.c_str());
      ImGui::EndDragDropSource();
    }

    /* Body. */
    if (c.expanded) {
      ImGui::Spacing();
      const float column = inner_w * 0.38f;
      ImGui::PushItemWidth(-4.0f);
      const auto done = [&](const char *what) {
        if (ImGui::IsItemDeactivatedAfterEdit()) {
          C.undo->push(what, doc);
        }
      };
      /* As Parent Bone's: a search field on top of the list, and an eyedropper to click the bone. */
      /* A bone the constraint uses (its Target, Look At's Pupil Center): a list with a search field and
       * an eyedropper, as Parent Bone's. */
      const auto bone_row = [&](const char *label, const char *tip, uint64_t BoneConstraint::*field, const char *id,
                                const char *prompt) {
        modifier_row_label(label, column, tip);
        ImGui::PushID(id);
        const Bone *target = bone_find(armature, c.*field);
        ImGui::SetNextItemWidth(ImGui::GetContentRegionAvail().x - 4.0f - ImGui::GetFrameHeight() - 2.0f);
        if (ImGui::BeginCombo("##target", target ? target->name.c_str() : "None", ImGuiComboFlags_HeightLarge)) {
          static std::string search;
          if (ImGui::IsWindowAppearing()) {
            search.clear();
            ImGui::SetKeyboardFocusHere();
          }
          ImGui::SetNextItemWidth(-1);
          const bool entered = ui_input_text_hint("##search", "Search bones", &search,
                                                  ImGuiInputTextFlags_EnterReturnsTrue);
          std::string needle = search;
          std::transform(needle.begin(), needle.end(), needle.begin(), [](unsigned char ch) { return char(std::tolower(ch)); });
          const auto matches = [&](const std::string &name) {
            std::string lower = name;
            std::transform(lower.begin(), lower.end(), lower.begin(), [](unsigned char ch) { return char(std::tolower(ch)); });
            return lower.find(needle) != std::string::npos;
          };
          if (needle.empty() && ImGui::Selectable("None", !target)) {
            c.*field = 0;
            C.undo->push("Constraint Target", doc);
          }
          const Bone *first = nullptr;
          for (const Bone &b : armature.bones) {
            if (b.id == bone->id || !matches(b.name)) {
              continue;
            }
            first = first ? first : &b;
            if (ImGui::Selectable(b.name.c_str(), target && b.id == target->id)) {
              c.*field = b.id;
              C.undo->push("Constraint Target", doc);
            }
          }
          if (!first && !needle.empty()) {
            ImGui::TextDisabled("No bone named like that");
          }
          if (entered && first) {
            c.*field = first->id;
            C.undo->push("Constraint Target", doc);
            ImGui::CloseCurrentPopup();
          }
          ImGui::EndCombo();
        }
        ImGui::SameLine(0, 2);
        const uint64_t rig_id = armature.id, own = bone->id;
        const size_t at = size_t(i);
        if (ui_pick_button("##pick_target", "Eyedropper: click the bone in the viewport",
                           ui_bone_eyedropper_armature() == rig_id))
        {
          ui_bone_eyedropper_start(
              rig_id,
              [rig_id, own, at, field](Context &C, uint64_t picked) {
                Layer *rig = layer_find(*C.document, rig_id);
                Bone *b = rig ? bone_find(*rig, own) : nullptr;
                if (!b || at >= b->constraints.size()) {
                  return true;
                }
                if (picked == own) {
                  return false;
                }
                b->constraints[at].*field = picked;
                C.undo->push("Constraint Target", *C.document);
                return true;
              },
              [prompt] { return std::string(prompt); });
        }
        ImGui::PopID();
      };
      const auto target_row = [&] {
        bone_row("Target", "The bone this constraint follows, copies or reaches for", &BoneConstraint::target,
                 "target", "Click the target bone");
      };
      /* A keyable number of this constraint: its field leaves room for the key button after it. */
      const std::string constraint_path = "bones[\"" + bone_name + "\"].constraints[" + std::to_string(i) + "].";
      const auto keyed_begin = [&](const std::string &p) {
        const int state = fields_key_state(doc, armature, {p});
        ImGui::SetNextItemWidth(ImGui::GetContentRegionAvail().x - ui_key_button_width());
        const int tint = ui_key_tint_push(state);
        /* The driver tint over the key's: pushed last, popped first. */
        return std::pair<int, int>(state, tint | (ui_driver_field_begin(C, armature.id, p, -1) << 8));
      };
      const auto keyed_end = [&](const std::string &p, std::pair<int, int> s) {
        ui_driver_typed(C, armature.id, p, -1);
        ui_driver_field_end(C, armature.id, p, -1, s.second >> 8);
        ImGui::PopStyleColor(s.second & 0xff);
        ImGui::PushID(p.c_str());
        if (ui_key_button("##key", s.first)) {
          operator_call(C, "anim.keyframe_toggle", {{"layer", std::to_string(armature.id)}, {"paths", p}});
        }
        ui_flash_row(armature.id, p);
        const int pin = pin_state(armature, {p}, s.first);
        if (ui_pin_menu("##pin", pin)) {
          pin_toggle(C, armature.id, p, pin);
        }
        if (pin == 1) {
          ui_pinned_row();
        }
        ImGui::PopID();
      };
      /* A channel: a checkbox, and its settings under it, one labelled row each, while it is on. */
      const auto spring_rows = [&](const char *label, BoneSpring &sp) {
        ImGui::PushID(label);
        modifier_row_label("", column);
        const std::string driven_spring_path = constraint_path + (&sp == &c.angle_spring ? "angle_spring." : &sp == &c.position_spring ? "position_spring." : "scale_spring.") + "enabled";
        const int driven_spring = ui_driver_field_begin(C, armature.id, driven_spring_path, -1);
        if (ui_checkbox(label, &sp.enabled)) {
          C.undo->push("Dynamics", doc);
        }
        ui_driver_typed(C, armature.id, driven_spring_path, -1);
        ui_driver_field_end(C, armature.id, driven_spring_path, -1, driven_spring);
        const bool is_angle = &sp == &c.angle_spring, is_position = &sp == &c.position_spring;
        const std::string spring_path =
            constraint_path + (is_angle ? "angle_spring." : is_position ? "position_spring." : "scale_spring.");
        if (ImGui::IsItemHovered(ImGuiHoveredFlags_DelayNormal)) {
          ImGui::SetTooltip("%s", is_angle    ? "Swing: its tip lags behind and springs back"
                                  : is_position ? "Jiggle: its head lags behind and springs back"
                                                : "Squash & Stretch: it stretches or squashes and springs back");
        }
        if (sp.enabled) {
          /* `shown`: what one of the value shows as (100 for a percentage, degrees for radians). */
          const auto field = [&](const char *name, const char *id, float *value, float shown, float speed, float lo,
                                 float hi, const char *fmt, const char *tip) {
            modifier_row_label(name, column, tip);
            /* The setting's path: its id without the ##. */
            const std::string p = spring_path + (std::string(id) == "##settle" ? "settle_speed" : std::string(id + 2));
            const auto k = keyed_begin(p);
            float v = *value * shown;
            if (ui_drag_float(id, &v, speed, lo, hi, fmt, ImGuiSliderFlags_AlwaysClamp)) {
              *value = v / shown;
            }
            ui_number_keeps(id, value);
            done("Dynamics");
            keyed_end(p, k);
          };
          field("Settle Speed", "##settle", &sp.settle_speed, 1.0f, 0.01f, 0.05f, 20.0f, "%.2f",
                "How quickly the swinging dies down once motion stops.");
          field("Bounce", "##bounce", &sp.bounce, 100.0f, 0.5f, 0.0f, 90.0f, "%.0f%%",
                "How far past its keys it swings (0%: no overshoot).");
          if (is_angle || is_position) {
            field("Inertia", "##inertia", &sp.inertia, 100.0f, 0.5f, 0.0f, 200.0f, "%.0f%%",
                  is_angle ? "How much movement swings it (100% natural, 0% rigid)."
                           : "How much movement jiggles it (100% natural, 0% rigid).");
          }
          else {
            field("Stretch", "##stretch", &sp.stretch, 100.0f, 0.5f, 0.0f, 200.0f, "%.0f%%",
                  "How stretchy it is (0%: only its keyed scale).");
          }
          /* The limit: a checkbox, then its value, greyed out while it is off. */
          const auto limit_row = [&](const char *name, float shown, float speed, float hi, const char *fmt,
                                     const char *tip) {
            modifier_row_label(name, column, tip);
            const std::string driven_use_limit_path = spring_path + "use_limit";
            const int driven_use_limit = ui_driver_field_begin(C, armature.id, driven_use_limit_path, -1);
            if (ui_checkbox("##use_limit", &sp.use_limit)) {
              C.undo->push("Dynamics", doc);
            }
            ui_driver_typed(C, armature.id, driven_use_limit_path, -1);
            ui_driver_field_end(C, armature.id, driven_use_limit_path, -1, driven_use_limit);
            if (ImGui::IsItemHovered(ImGuiHoveredFlags_DelayNormal)) {
              ImGui::SetTooltip("%s", tip);
            }
            ImGui::SameLine(0, 4);
            ImGui::BeginDisabled(!sp.use_limit);
            const auto k = keyed_begin(spring_path + "limit");
            float v = sp.limit * shown;
            if (ui_drag_float("##limit", &v, speed, speed, hi, fmt, ImGuiSliderFlags_AlwaysClamp)) {
              sp.limit = v / shown;
            }
            ui_number_keeps("##limit", &sp.limit);
            done("Dynamics");
            ImGui::EndDisabled();
            keyed_end(spring_path + "limit", k);
          };
          if (is_angle) {
            limit_row("Max Swing", 180.0f / PI, 0.5f, 180.0f, "%.0f\xC2\xB0",
                      "The furthest it can swing from its keys. Unticked: no limit.");
          }
          else if (is_position) {
            limit_row("Max Distance", 1.0f, 0.005f, 1000.0f, "%.3f",
                      "The furthest the head can drift. Unticked: no limit.");
          }
          else {
            /* Shown as times its length: Max Stretch 1 + limit, Max Squash 1 - squash_limit. */
            const auto factor_row = [&](const char *name, const char *field_name, bool *use, float *value, float sign,
                                        float lo, float hi, const char *tip) {
              const std::string use_name = std::string("use_") + field_name;
              const std::string value_path = spring_path + field_name;
              modifier_row_label(name, column, tip);
              const std::string driven_path = spring_path + use_name;
              const int driven = ui_driver_field_begin(C, armature.id, driven_path, -1);
              if (ui_checkbox(("##" + use_name).c_str(), use)) {
                C.undo->push("Dynamics", doc);
              }
              ui_driver_typed(C, armature.id, driven_path, -1);
              ui_driver_field_end(C, armature.id, driven_path, -1, driven);
              if (ImGui::IsItemHovered(ImGuiHoveredFlags_DelayNormal)) {
                ImGui::SetTooltip("%s", tip);
              }
              ImGui::SameLine(0, 4);
              ImGui::BeginDisabled(!*use);
              const auto k = keyed_begin(value_path);
              float v = 1.0f + sign * *value;
              if (ui_drag_float(("##" + std::string(field_name)).c_str(), &v, 0.005f, lo, hi, "%.2f\xC3\x97",
                                   ImGuiSliderFlags_AlwaysClamp))
              {
                *value = (v - 1.0f) * sign;
              }
              ui_number_keeps(("##" + std::string(field_name)).c_str(), value);
              done("Dynamics");
              ImGui::EndDisabled();
              keyed_end(value_path, k);
            };
            factor_row("Max Stretch", "limit", &sp.use_limit, &sp.limit, 1.0f, 1.01f, 6.0f,
                       "The longest it can stretch, as times its length. Unticked: no limit.");
            factor_row("Max Squash", "squash_limit", &sp.use_squash_limit, &sp.squash_limit, -1.0f, 0.1f, 0.99f,
                       "The shortest it can squash, as times its length. Unticked: no limit.");
          }
        }
        ImGui::PopID();
      };
      /* Limit to Shape's rows, which Look At has too (its eye shape): the layer (searchable, with an
       * eyedropper), which of its shapes, what stays inside, Overlap and Softness. */
      const auto shape_rows = [&] {
            /* The layer, as Parent Bone's list (a search field on top), with an eyedropper that takes a shape
             * clicked in the viewport; then which of its closed shapes. */
            modifier_row_label("Layer", column, "The layer whose closed shape the bone stays inside");
            const Layer *target = layer_find(doc, c.shape_layer);
            ImGui::SetNextItemWidth(ImGui::GetContentRegionAvail().x - 4.0f - ImGui::GetFrameHeight() - 2.0f);
            if (ImGui::BeginCombo("##shape_layer", target ? target->name.c_str() : "None", ImGuiComboFlags_HeightLarge)) {
              static std::string search;
              if (ImGui::IsWindowAppearing()) {
                search.clear();
                ImGui::SetKeyboardFocusHere();
              }
              ImGui::SetNextItemWidth(-1);
              const bool entered = ui_input_text_hint("##search", "Search layers", &search,
                                                      ImGuiInputTextFlags_EnterReturnsTrue);
              std::string needle = search;
              std::transform(needle.begin(), needle.end(), needle.begin(), [](unsigned char ch) { return char(std::tolower(ch)); });
              const auto matches = [&](const std::string &name) {
                std::string lower = name;
                std::transform(lower.begin(), lower.end(), lower.begin(), [](unsigned char ch) { return char(std::tolower(ch)); });
                return lower.find(needle) != std::string::npos;
              };
              if (needle.empty() && ImGui::Selectable("None", !target)) {
                c.shape_layer = 0;
                c.shape_id = 0;
                C.undo->push("Limit to Shape", doc);
              }
              const Layer *first = nullptr;
              for (const Layer *l : document_layers_flat(doc)) {
                if (!l->has_drawing() || l->drawing.shapes.empty() || !matches(l->name)) {
                  continue;
                }
                first = first ? first : l;
                ImGui::PushID(int(l->id));
                if (ImGui::Selectable(l->name.c_str(), target && target->id == l->id)) {
                  c.shape_layer = l->id;
                  c.shape_id = 0;
                  C.undo->push("Limit to Shape", doc);
                }
                ImGui::PopID();
              }
              if (!first && !needle.empty()) {
                ImGui::TextDisabled("No layer named like that");
              }
              if (entered && first) {
                c.shape_layer = first->id;
                c.shape_id = 0;
                C.undo->push("Limit to Shape", doc);
                ImGui::CloseCurrentPopup();
              }
              ImGui::EndCombo();
            }
            ImGui::SameLine(0, 2);
            {
              const uint64_t rig_id = armature.id, bone_id = bone->id, uid_index = uint64_t(i);
              const char *tag = "LIMIT_SHAPE";
              if (ui_pick_button("##pick_limit_shape", "Eyedropper: click the shape in the viewport",
                                 ui_shape_eyedropper_active(tag)))
              {
                ui_shape_eyedropper_start(
                    [rig_id, bone_id, uid_index](Context &C, uint64_t layer_id, int shape_index) {
                      Document &d = *C.document;
                      Layer *rig = layer_find(d, rig_id);
                      Bone *b = rig ? bone_find(*rig, bone_id) : nullptr;
                      if (!b || uid_index >= b->constraints.size() ||
                          (b->constraints[uid_index].type != BoneConstraintType::LimitShape &&
                           b->constraints[uid_index].type != BoneConstraintType::LookAt))
                      {
                        return true;
                      }
                      const Layer *clicked = layer_find(d, layer_id);
                      if (!clicked || !clicked->has_drawing()) {
                        return false;
                      }
                      const VectorDrawing shown = layer_evaluated_drawing(d, *clicked, false);
                      if (shape_index < 0 || shape_index >= int(shown.shapes.size())) {
                        return false;
                      }
                      BoneConstraint &lc = b->constraints[uid_index];
                      lc.shape_layer = clicked->id;
                      lc.shape_id = shown.shapes[size_t(shape_index)].id;
                      C.undo->push("Limit to Shape", d);
                      return true;
                    },
                    [] { return std::string("Click the shape to stay inside"); }, tag);
              }
            }
            modifier_row_label("Shape", column, "Which of the layer's closed shapes");
            ImGui::BeginDisabled(!target);
            const Shape *picked = nullptr;
            if (target) {
              for (const Shape &s : target->drawing.shapes) {
                if (s.id == c.shape_id) {
                  picked = &s;
                }
              }
            }
            if (ImGui::BeginCombo("##shape_id", picked ? (picked->name.empty() ? "Shape" : picked->name.c_str()) : "First Closed")) {
              if (ImGui::Selectable("First Closed", !picked)) {
                c.shape_id = 0;
                C.undo->push("Limit to Shape", doc);
              }
              for (size_t k = 0; target && k < target->drawing.shapes.size(); k++) {
                const Shape &s = target->drawing.shapes[k];
                const std::string label = (s.name.empty() ? "Shape " + std::to_string(k + 1) : s.name) + "##" + std::to_string(s.id);
                if (ImGui::Selectable(label.c_str(), picked == &s)) {
                  c.shape_id = s.id;
                  C.undo->push("Limit to Shape", doc);
                }
              }
              ImGui::EndCombo();
            }
            ImGui::EndDisabled();
            if (target && c.shape_region.empty() && c.enabled) {
              modifier_row_label("", column);
              ImGui::TextDisabled("No closed shape there");
            }
            /* What stays inside: the head, or the drawings the bone carries. */
            modifier_row_label("Keep Inside", column,
                               "Keep its head inside (Center) or all it carries (Whole Drawing).");
            {
              const float w = (ImGui::GetContentRegionAvail().x - 4.0f - 1.0f) * 0.5f;
              ImGui::PushStyleVar(ImGuiStyleVar_ItemSpacing, ImVec2(1.0f, style.ItemSpacing.y));
              static const char *const FITS[] = {"Center", "Whole Drawing"};
              for (int k = 0; k < 2; k++) {
                if (k > 0) {
                  ImGui::SameLine();
                }
                const bool on = int(c.shape_fit) == k;
                if (on) {
                  ImGui::PushStyleColor(ImGuiCol_Button, ImGui::GetStyleColorVec4(ImGuiCol_ButtonActive));
                }
                if (ui_button(FITS[k], w) && !on) {
                  c.shape_fit = ShapeFit(k);
                  C.undo->push("Limit to Shape", doc);
                }
                if (on) {
                  ImGui::PopStyleColor();
                }
              }
              ImGui::PopStyleVar();
            }
            if (c.shape_fit == ShapeFit::Whole) {
              modifier_row_label("Drawing", column, "What must fit inside: a layer, or (Auto) the bone's layers");
              const Layer *fit = layer_find(doc, c.fit_layer);
              if (ImGui::BeginCombo("##fit_layer", fit ? fit->name.c_str() : "Auto", ImGuiComboFlags_HeightLarge)) {
                if (ImGui::Selectable("Auto", !fit)) {
                  c.fit_layer = 0;
                  C.undo->push("Limit to Shape", doc);
                }
                for (const Layer *l : document_layers_flat(doc)) {
                  if (!l->has_drawing()) {
                    continue;
                  }
                  ImGui::PushID(int(l->id));
                  if (ImGui::Selectable(l->name.c_str(), fit && fit->id == l->id)) {
                    c.fit_layer = l->id;
                    C.undo->push("Limit to Shape", doc);
                  }
                  ImGui::PopID();
                }
                ImGui::EndCombo();
              }
              modifier_row_label("Overlap", column, "How far it may go past the edge, as a part of its size.");
              float percent = c.overlap * 100.0f;
              const std::string overlap_path = constraint_path + "overlap";
              const int driven_overlap = ui_driver_field_begin(C, armature.id, overlap_path, -1);
              if (ui_drag_float("##overlap", &percent, 0.5f, 0.0f, 100.0f, "%.0f%%", ImGuiSliderFlags_AlwaysClamp)) {
                c.overlap = percent / 100.0f;
              }
              done("Limit to Shape");
              ui_driver_typed(C, armature.id, overlap_path, -1);
              ui_driver_field_end(C, armature.id, overlap_path, -1, driven_overlap);
            }
            modifier_row_label("Softness", column, "How far from the edge it starts slowing (0: a hard stop)");
            const std::string softness_path = constraint_path + "softness";
            const int driven_softness = ui_driver_field_begin(C, armature.id, softness_path, -1);
            ui_drag_float("##softness", &c.softness, 0.0005f, 0.0f, 1000.0f, "%.4f", ImGuiSliderFlags_AlwaysClamp);
            done("Limit to Shape");
            ui_driver_typed(C, armature.id, softness_path, -1);
            ui_driver_field_end(C, armature.id, softness_path, -1, driven_softness);
            if (!c.shape_error.empty()) {
              modifier_row_label("", column);
              ImGui::PushTextWrapPos(0.0f);
              ImGui::TextColored(ImGui::ColorConvertU32ToFloat4(ui_col(UiColor::MeaningErrorText)), "%s", c.shape_error.c_str());
              ImGui::PopTextWrapPos();
            }
      };
      switch (c.type) {
        case BoneConstraintType::LimitAngle: {
          /* Min and Max, each with a button that takes the bone's angle now: pose it to the end you want,
           * then click. */
          for (const bool max : {false, true}) {
            modifier_row_label(max ? "Max" : "Min", column,
                               max ? "The furthest the bone can turn counter-clockwise from setup"
                                   : "The furthest the bone can turn clockwise from setup");
            const float bh = ImGui::GetFrameHeight();
            float &value = max ? c.max_angle : c.min_angle;
            float shown = value * 180.0f / PI;
            ImGui::SetNextItemWidth(std::max(1.0f, ImGui::GetContentRegionAvail().x - bh - style.ItemInnerSpacing.x));
            if (ui_drag_float(max ? "##max_angle" : "##min_angle", &shown, 0.5f, -360.0f, 360.0f, "%.1f\xC2\xB0")) {
              value = shown * PI / 180.0f;
            }
            ui_number_keeps(max ? "##max_angle" : "##min_angle", &value);
            done("Limit Angle");
            ImGui::SameLine(0.0f, style.ItemInnerSpacing.x);
            const ImVec2 at = ImGui::GetCursorScreenPos();
            if (ImGui::Button(max ? "##max_current" : "##min_current", ImVec2(bh, bh))) {
              operator_call(C, "armature.limit_angle_set_current",
                            {{"bone", bone_name}, {"index", std::to_string(i)}, {"end", max ? "MAX" : "MIN"}});
            }
            /* An angle: two arms from a corner, the moving one with a dot at its tip (the bone now). */
            ImDrawList *idl = ImGui::GetWindowDrawList();
            const ImU32 icon = ui_col(UiColor::Text);
            const float s = bh * 0.3f;
            const ImVec2 o(at.x + bh * 0.5f - s * 0.8f, at.y + bh * 0.5f + s * 0.7f);
            const ImVec2 tip(o.x + s * 1.3f, o.y - s * 1.3f);
            idl->AddLine(o, ImVec2(o.x + s * 1.8f, o.y), icon, 1.3f);
            idl->AddLine(o, tip, icon, 1.3f);
            idl->AddCircleFilled(tip, 1.8f, icon);
            if (ImGui::IsItemHovered(ImGuiHoveredFlags_DelayNormal)) {
              ImGui::SetTooltip(max ? "Set to Current Angle: the bone's Angle now becomes its Max"
                                    : "Set to Current Angle: the bone's Angle now becomes its Min");
            }
          }
          break;
        }
        case BoneConstraintType::IndependentAngle:
          modifier_row_label("", column);
          ImGui::TextDisabled("Keeps its angle when its parent turns.");
          break;
        case BoneConstraintType::IKEnd:
        case BoneConstraintType::IKBase: {
          const bool end = c.type == BoneConstraintType::IKEnd;
          /* Where it is (the point the IK dot or ring sits on) is part of the rig: set on frame 0. */
          modifier_row_label("Point", column,
                             end ? "Which end the chain reaches with: its tip, or its head"
                                 : "Which end of the bone the chain stops at: its tail, or a root's head");
          ImGui::BeginDisabled(doc.frame_current != 0);
          bool point_changed = ImGui::RadioButton("Head", c.ik_head);
          if (point_changed) {
            c.ik_head = true;
          }
          ImGui::SameLine();
          if (ImGui::RadioButton("Tail", !c.ik_head)) {
            c.ik_head = false;
            point_changed = true;
          }
          ImGui::EndDisabled();
          if (point_changed) {
            C.undo->push(end ? "IK End Point" : "IK Base Point", doc);
          }
          modifier_row_label(end ? "Pinned To" : "", column,
                             "Keyed. Pinned, the end stays put (or follows its bone) as the rig moves");
          const std::string end_bone = bone_name;
          const auto pin_to = [&](const std::string &to) {
            OpArgs args = {{"bone", end_bone}, {"to", to}};
            if (!end) {
              args["type"] = "IK_BASE";
            }
            operator_call(C, "armature.ik_pin_set", args);
          };
          if (end) {
            const Bone *pin_bone = c.pin > 0.0f ? bone_find(armature, uint64_t(c.pin)) : nullptr;
            const char *shown = c.pin == IK_PIN_SCENE ? "Scene" : pin_bone ? pin_bone->name.c_str() : "None (FK)";
            if (ui_begin_keyed_combo("##pin", shown, ImGuiComboFlags_HeightLarge)) {
              if (ImGui::Selectable("None (FK)", c.pin == IK_PIN_NONE)) {
                pin_to("");
              }
              if (ImGui::IsItemHovered()) {
                ImGui::SetTooltip("Not pinned: the point follows the bones' keys (FK)");
              }
              if (ImGui::Selectable("Scene", c.pin == IK_PIN_SCENE)) {
                pin_to("SCENE");
              }
              ImGui::Separator();
              for (const Bone &b : armature.bones) {
                if (&b == bone) {
                  continue;
                }
                ImGui::PushID(int(b.id));
                if (ImGui::Selectable(b.name.c_str(), pin_bone == &b)) {
                  pin_to(b.name);
                }
                ImGui::PopID();
              }
              ImGui::EndCombo();
            }
            modifier_row_label("", column);
            if (ui_checkbox("Keep Angle", &c.keep_angle)) {
              C.undo->push("IK End", doc);
            }
            if (ImGui::IsItemHovered()) {
              ImGui::SetTooltip("The end bone's children keep their angle as the chain bends, in bone groups of their own too");
            }
            ImGui::SameLine(0.0f, ui_space(UI_CHECK_GAP));
            if (ui_checkbox("Soft", &c.soft)) {
              C.undo->push("IK End", doc);
            }
            if (ImGui::IsItemHovered()) {
              ImGui::SetTooltip("Eases the chain into its full reach, so a leg doesn't snap straight");
            }
          }
          else {
            bool pinned = c.pin != IK_PIN_NONE;
            ImGui::BeginDisabled(!bone_find(armature, bone->parent));
            if (ui_checkbox("Pinned", &pinned)) {
              pin_to(pinned ? "SCENE" : "");
            }
            if (ImGui::IsItemHovered(ImGuiHoveredFlags_DelayNormal)) {
              ImGui::SetTooltip("Keyed. Pinned, the point stays put as the rig moves");
            }
            ImGui::EndDisabled();
          }
          break;
        }
        case BoneConstraintType::LimitShape: {
          shape_rows();
          modifier_row_label("", column);
          if (ui_checkbox("Affect Transform", &c.affect_transform)) {
            C.undo->push("Limit to Shape", doc);
          }
          if (ImGui::IsItemHovered(ImGuiHoveredFlags_DelayNormal)) {
            ImGui::SetTooltip("Stop its position at the edge too, so keys hold where it shows");
          }
          break;
        }
        case BoneConstraintType::FollowPoint: {
          modifier_row_label("Deform", column, "The Curve, Cage or Mesh Deform to follow (the bone doesn't bend)");
          Layer *owner = nullptr;
          const Modifier *followed = follow_point_modifier(doc, c, &owner);
          const std::string shown = followed ? owner->name + ": " + followed->name : std::string("None");
          if (ImGui::BeginCombo("##follow_deform", shown.c_str(), ImGuiComboFlags_HeightLarge)) {
            if (ImGui::Selectable("None", !followed)) {
              follow_point_aim(doc, armature, *bone, c, nullptr, nullptr);
              C.undo->push("Follow Point", doc);
            }
            for (const Layer *l : document_layers_flat(doc)) {
              Layer &candidate = *layer_find(doc, l->id);
              for (Modifier &m : candidate.modifiers) {
                if (!modifier_is_deform(m.type)) {
                  continue;
                }
                const std::string label = candidate.name + ": " + m.name;
                ImGui::PushID(&m);
                if (ImGui::Selectable(label.c_str(), &m == followed)) {
                  follow_point_aim(doc, armature, *bone, c, &candidate, &m);
                  C.undo->push("Follow Point", doc);
                }
                ImGui::PopID();
              }
            }
            ImGui::EndCombo();
          }
          /* Its own place, or a point the shape already has. */
          const char *const point_names[3] = {"Point", "Second", "Third"};
          const auto point_row = [&](int which) {
            modifier_row_label(point_names[which], column,
                               "Own Place, or a point of the shape (Ctrl snaps Own Place on frame 0)");
            const uint64_t rig_id = armature.id, bone_id = bone->id;
            const int index = i;
            follow_point_row(C, followed ? layer_find(doc, followed->deform_layer) : nullptr, followed ? followed->deform_shape : 0,
                             c.follow_id_at(which), ImGui::GetContentRegionAvail().x - 4.0f,
                             "FOLLOWBONE:" + std::to_string(rig_id) + ":" + std::to_string(bone_id) + ":" + std::to_string(i) +
                                 ":" + std::to_string(which + 1),
                             [rig_id, bone_id, index, which](Context &C, uint64_t point) {
                               Document &doc = *C.document;
                               Layer *rig = layer_find(doc, rig_id);
                               Bone *b = rig ? bone_find(*rig, bone_id) : nullptr;
                               if (b && index < int(b->constraints.size()) &&
                                   b->constraints[size_t(index)].type == BoneConstraintType::FollowPoint)
                               {
                                 follow_point_pick(doc, *rig, b->constraints[size_t(index)], which, point);
                                 C.undo->push("Follow Point", doc);
                               }
                               return true;
                             });
          };
          const int count = c.follow_count();
          modifier_row_label("Points", column,
                             "Places it follows: 1 moves, 2 turn and scale, 3 skew too");
          {
            const char *const counts[3] = {"One Point", "Two Points", "Three Points"};
            if (ImGui::BeginCombo("##follow_points", counts[count - 1])) {
              for (int k = 1; k <= 3; k++) {
                if (ImGui::Selectable(counts[k - 1], k == count)) {
                  follow_point_count(doc, armature, *bone, c, k);
                  C.undo->push("Follow Point", doc);
                }
              }
              ImGui::EndCombo();
            }
          }
          for (int k = 0; k < count; k++) {
            point_row(k);
          }
          modifier_row_label("", column);
          if (ui_checkbox("Show Follow Point", &c.follow_show)) {
            C.undo->push("Follow Point", doc);
          }
          if (ImGui::IsItemHovered(ImGuiHoveredFlags_DelayNormal)) {
            ImGui::SetTooltip("Show the points in the viewport (drag on frame 0 to place, Ctrl snaps)");
          }
          ImGui::BeginDisabled(doc.frame_current == 0);
          for (int k = 0; k < count; k++) {
            /* A point of the shape goes as it does: there's nothing to shift. */
            if (c.follow_id_at(k) != 0) {
              continue;
            }
            const char *const shift_names[3] = {"Shift", "Second Shift", "Third Shift"};
            modifier_row_label(shift_names[k], column,
                               "How far the point slides along the shape on this frame");
            const char *const shift_fields[3] = {"follow_shift", "follow_shift2", "follow_shift3"};
            const std::string shift_path = constraint_path + shift_fields[k];
            const auto keyed = keyed_begin(shift_path);
            float2 &shift = c.follow_shift_at(k);
            float values[2] = {shift.x, shift.y};
            ImGui::PushID(k);
            if (ui_drag_float2("##follow_shift", values, 0.001f, -100.0f, 100.0f, "%.3f")) {
              shift = {values[0], values[1]};
            }
            ImGui::PopID();
            done("Follow Point");
            keyed_end(shift_path, keyed);
          }
          ImGui::EndDisabled();
          modifier_row_label("", column);
          /* Three points always turn and scale it. */
          ImGui::BeginDisabled(count == 3);
          bool rotation = c.follow_rotation || count == 3;
          if (ui_checkbox("Rotation", &rotation)) {
            c.follow_rotation = rotation;
            C.undo->push("Follow Point", doc);
          }
          if (ImGui::IsItemHovered(ImGuiHoveredFlags_DelayNormal | ImGuiHoveredFlags_AllowWhenDisabled)) {
            ImGui::SetTooltip(count == 1 ? "Turns the bone as the shape turns at its point"
                                         : count == 2 ? "Turns the bone as the way from the first point to the second turns"
                                                      : "Three points always turn the bone");
          }
          ImGui::SameLine(0.0f, ui_space(UI_CHECK_GAP));
          ImGui::BeginDisabled(count == 1);
          bool scale = c.follow_scale || count == 3;
          if (ui_checkbox("Scale", &scale)) {
            c.follow_scale = scale;
            C.undo->push("Follow Point", doc);
          }
          if (ImGui::IsItemHovered(ImGuiHoveredFlags_DelayNormal | ImGuiHoveredFlags_AllowWhenDisabled)) {
            ImGui::SetTooltip(count == 1 ? "Scale needs a second point" : count == 2 ? "Scales the bone as the two points grow apart"
                                                                             : "Three points always scale the bone");
          }
          ImGui::EndDisabled();
          ImGui::EndDisabled();
          if (count == 2 && c.follow_scale) {
            modifier_row_label("Scale", column,
                               "Uniform, or Along Line: stretched along the line, squashed by Volume");
            const char *const modes[2] = {"Uniform", "Along Line"};
            const int mode = c.follow_scale_mode == FollowScaleMode::AlongLine ? 1 : 0;
            if (ImGui::BeginCombo("##follow_scale_mode", modes[mode])) {
              for (int k = 0; k < 2; k++) {
                if (ImGui::Selectable(modes[k], k == mode)) {
                  c.follow_scale_mode = k == 1 ? FollowScaleMode::AlongLine : FollowScaleMode::Uniform;
                  C.undo->push("Follow Point", doc);
                }
              }
              ImGui::EndCombo();
            }
            if (c.follow_scale_mode == FollowScaleMode::AlongLine) {
              modifier_row_label("Volume", column,
                                 "How much it squashes across as it stretches (1 keeps its area)");
              ui_drag_float("##follow_volume", &c.follow_volume, 0.01f, 0.0f, 10.0f, "%.2f");
              done("Follow Point");
            }
          }
          if (count == 3) {
            /* Three points: on a line it doesn't follow at all, nearly on one it skews a lot. */
            const float2 v = c.follow_rest2 - c.follow_rest, v2 = c.follow_rest3 - c.follow_rest;
            const float cross = std::abs(v.x * v2.y - v.y * v2.x);
            if (cross <= 0.02f * length(v) * length(v2)) {
              modifier_row_label("", column);
              ImGui::PushTextWrapPos(0.0f);
              ImGui::TextColored(ImGui::ColorConvertU32ToFloat4(ui_col(UiColor::MeaningWarningText)), "%s",
                                 cross == 0.0f ? "The three points are on a line: the bone doesn't follow them at all."
                                               : "The three points are nearly on a line: a small bend skews the bone a "
                                                 "lot.");
              ImGui::PopTextWrapPos();
            }
          }
          modifier_row_label("", column);
          ImGui::PushTextWrapPos(0.0f);
          if (!c.follow_error.empty()) {
            ImGui::TextColored(ImGui::ColorConvertU32ToFloat4(ui_col(UiColor::MeaningErrorText)), "%s", c.follow_error.c_str());
          }
          else {
            ImGui::TextDisabled("Action bone actions, drivers, Dynamics and Delay don't see this move.");
          }
          ImGui::PopTextWrapPos();
          break;
        }
        case BoneConstraintType::ChildOf: {
          target_row();
          modifier_row_label("Follow", column, "Which of the target's change it takes: move, turn, size.");
          bool changed = ui_checkbox("Position", &c.child_position);
          ImGui::SameLine(0.0f, ui_space(UI_CHECK_GAP));
          changed |= ui_checkbox("Rotation", &c.child_rotation);
          ImGui::SameLine(0.0f, ui_space(UI_CHECK_GAP));
          changed |= ui_checkbox("Scale", &c.child_scale);
          if (changed) {
            C.undo->push("Child Of", doc);
          }
          break;
        }
        case BoneConstraintType::LookAt: {
          target_row();
          if (const Bone *target = bone_find(armature, c.target)) {
            modifier_row_label("", column);
            ImGui::TextDisabled("Depth: %.3f (the target's, in its Bone panel)", target->depth);
          }
          /* The eye: the shape the pupil stays inside, which also says how big the eye is. */
          ImGui::Spacing();
          modifier_row_label("", column);
          ImGui::TextDisabled("Eye Shape");
          shape_rows();
          if (bone_is_controller(*bone) && c.shape_layer == 0) {
            modifier_row_label("", column);
            ImGui::TextDisabled("No Eye Shape: the box is the eye, looking all the way to a side takes the knob to its edge");
          }
          else if (c.enabled && c.shape_layer == 0) {
            modifier_row_label("", column);
            ImGui::TextDisabled("Pick the eye's shape: Look At needs it");
          }
          break;
        }
        case BoneConstraintType::MaintainVolume: {
          modifier_row_label("Volume", column,
                             "How much the width follows the length (100% keeps its area).");
          float percent = c.amount * 100.0f;
          const std::string driven_amount_path = constraint_path + "amount";
          const int driven_amount = ui_driver_field_begin(C, armature.id, driven_amount_path, -1);
          if (ui_drag_float("##amount", &percent, 0.5f, 0.0f, 400.0f, "%.0f%%", ImGuiSliderFlags_AlwaysClamp)) {
            c.amount = percent / 100.0f;
          }
          done("Maintain Volume");
          ui_driver_typed(C, armature.id, driven_amount_path, -1);
          ui_driver_field_end(C, armature.id, driven_amount_path, -1, driven_amount);
          break;
        }
        case BoneConstraintType::CopyRotation:
        case BoneConstraintType::CopyLocation:
        case BoneConstraintType::CopyScale: {
          /* As the other cards: Target, what it copies, how it mixes with the bone's own, then the spaces. */
          const bool location = c.type == BoneConstraintType::CopyLocation;
          const bool rotation = c.type == BoneConstraintType::CopyRotation;
          const char *undo_name = bone_constraint_name(c.type);
          target_row();
          /* A number that drivers can drive. */
          const auto driven_drag = [&](const char *label, const char *tip, const char *field, float *value, float speed,
                                       float lo, float hi, const char *fmt) {
            modifier_row_label(label, column, tip);
            const std::string path = constraint_path + field;
            const int driven = ui_driver_field_begin(C, armature.id, path, -1);
            ui_drag_float((std::string("##") + field).c_str(), value, speed, lo, hi, fmt, ImGuiSliderFlags_AlwaysClamp);
            done(undo_name);
            ui_driver_typed(C, armature.id, path, -1);
            ui_driver_field_end(C, armature.id, path, -1, driven);
          };
          /* X and Y as two joined toggle buttons, for the Axis and Invert rows. */
          const auto axis_pair = [&](const char *label, const char *tip, bool *x, bool *y) {
            modifier_row_label(label, column, tip);
            ImGui::PushID(label);
            const float half = (ImGui::GetContentRegionAvail().x - 4.0f - UI_JOIN_GAP) * 0.5f;
            for (int k = 0; k < 2; k++) {
              if (k > 0) {
                ImGui::SameLine(0.0f, UI_JOIN_GAP);
              }
              bool *flag = k == 0 ? x : y;
              if (*flag) {
                ImGui::PushStyleColor(ImGuiCol_Button, ImGui::GetStyleColorVec4(ImGuiCol_ButtonActive));
              }
              ui_join_in_row(k, 2);
              if (ui_button(k == 0 ? "X" : "Y", half)) {
                *flag = !*flag;
                C.undo->push(undo_name, doc);
              }
              if (*flag) {
                ImGui::PopStyleColor();
              }
            }
            ImGui::PopID();
          };
          const auto check_row = [&](const char *label, const char *tip, bool *value) {
            modifier_row_label("", column);
            if (ui_checkbox(label, value)) {
              C.undo->push(undo_name, doc);
            }
            if (tip && ImGui::IsItemHovered(ImGuiHoveredFlags_DelayNormal)) {
              ImGui::SetTooltip("%s", tip);
            }
          };
          const char *factor_tip = location ? "How much of the target's place it adds (-1: the other way)"
                                            : "How much of the target's angle it adds (-1: the other way)";
          if (location) {
            driven_drag("Head/Tail", "Where along the target its place is read: 0 its head, 1 its tail", "head_tail",
                        &c.head_tail, 0.005f, 0.0f, 1.0f, "%.3f");
            ImGui::Dummy(ImVec2(0.0f, ui_space(UI_GROUP_GAP)));
            axis_pair("Axis", "The axes it copies", &c.use_x, &c.use_y);
            axis_pair("Invert", "Copy that axis the other way", &c.invert_x, &c.invert_y);
            check_row("Offset",
                      "Add the target's place to the bone's own instead of replacing it",
                      &c.use_offset);
            if (c.use_offset) {
              driven_drag("Factor", factor_tip, "factor", &c.factor, 0.01f, -10.0f, 10.0f, "%.2f");
            }
          }
          else if (rotation) {
            ImGui::Dummy(ImVec2(0.0f, ui_space(UI_GROUP_GAP)));
            check_row("Invert", "Copy the turn the other way", &c.invert);
            modifier_row_label("Mix", column,
                               "Replace the bone's angle with the target's, or Add to it.");
            static const char *const MIXES[] = {"Replace", "Add"};
            if (ImGui::BeginCombo("##mix", MIXES[c.mix_add ? 1 : 0])) {
              for (int k = 0; k < 2; k++) {
                if (ImGui::Selectable(MIXES[k], int(c.mix_add) == k) && int(c.mix_add) != k) {
                  c.mix_add = k == 1;
                  C.undo->push(undo_name, doc);
                }
              }
              ImGui::EndCombo();
            }
            if (c.mix_add) {
              driven_drag("Factor", factor_tip, "factor", &c.factor, 0.01f, -10.0f, 10.0f, "%.2f");
            }
          }
          else {
            ImGui::Dummy(ImVec2(0.0f, ui_space(UI_GROUP_GAP)));
            ImGui::BeginDisabled(c.make_uniform);
            axis_pair("Axis", "The axes it copies: Y along the bone, X across it", &c.use_x, &c.use_y);
            ImGui::EndDisabled();
            driven_drag("Power", "The target's scale raised to this power", "power",
                        &c.power, 0.01f, -10.0f, 10.0f, "%.3f");
            check_row("Make Uniform", "Both axes take the mean of the target's two", &c.make_uniform);
            check_row("Offset",
                      "Combine with the bone's own scale instead of replacing it",
                      &c.use_offset);
            ImGui::BeginDisabled(!c.use_offset);
            check_row("Additive", "With Offset: add the scales instead of multiplying them", &c.use_add);
            ImGui::EndDisabled();
          }
          {
            modifier_row_label("Delay", column, "How many frames behind the target it copies, for follow-through");
            const std::string path = constraint_path + "delay";
            const int driven = ui_driver_field_begin(C, armature.id, path, -1);
            ui_drag_int("##delay", &c.delay, 0.2f, 0, 1000, "%d fr");
            done(undo_name);
            ui_driver_typed(C, armature.id, path, -1);
            ui_driver_field_end(C, armature.id, path, -1, driven);
          }
          ImGui::Dummy(ImVec2(0.0f, ui_space(UI_GROUP_GAP)));
          const auto space_row = [&](const char *label, const char *id, const char *tip, BoneSpace *value) {
            modifier_row_label(label, column, tip);
            if (ImGui::BeginCombo(id, bone_space_name(*value))) {
              for (const BoneSpace space : {BoneSpace::World, BoneSpace::LocalWithParent, BoneSpace::Local}) {
                if (ImGui::Selectable(bone_space_name(space), space == *value) && space != *value) {
                  *value = space;
                  C.undo->push(undo_name, doc);
                }
                if (ImGui::IsItemHovered(ImGuiHoveredFlags_DelayNormal)) {
                  ImGui::SetTooltip("%s", space == BoneSpace::World ? "As the bone layer shows it"
                                          : space == BoneSpace::LocalWithParent ? "Measured from the bone's parent"
                                                                                : "Measured from the parent and the "
                                                                                  "setup pose: the change since frame 0");
                }
              }
              ImGui::EndCombo();
            }
          };
          space_row("Target", "##target_space", "The space the target's value is read in", &c.target_space);
          space_row("Owner", "##owner_space", "The space the bone takes it in", &c.owner_space);
          break;
        }
        case BoneConstraintType::TrackTo:
        case BoneConstraintType::StretchTo:
          target_row();
          break;
        case BoneConstraintType::Dynamics: {
          /* Between its sections (each channel, the bone's Weight and Wind Catch, its own gravity,
           * its own wind, baking): a gap, a faint line across the box, and a gap. */
          const auto divider = [] {
            ImGui::Dummy(ImVec2(0.0f, 2.0f));
            const ImVec2 a = ImGui::GetCursorScreenPos();
            const float w = ImGui::GetContentRegionAvail().x;
            ImGui::GetWindowDrawList()->AddLine(a, ImVec2(a.x + w, a.y), ImGui::GetColorU32(ImGuiCol_Separator, 0.6f));
            ImGui::Dummy(ImVec2(0.0f, 3.0f));
          };
          spring_rows("Angle", c.angle_spring);
          divider();
          spring_rows("Position", c.position_spring);
          divider();
          spring_rows("Squash & Stretch", c.scale_spring);
          divider();
          bone_row("Push Bone",
                   "A bone or controller whose own movement also swings this one, such as a head turn's slider.",
                   &BoneConstraint::target, "push_bone", "Click the bone that pushes it");
          {
            /* For the whole bone, each keyable, with its key button. */
            const auto setting = [&](const char *name, const char *id, float *value, float shown, float speed,
                                     float lo, float hi, const char *fmt, const char *tip) {
              modifier_row_label(name, column, tip);
              const std::string p = constraint_path + id;
              const auto k = keyed_begin(p);
              float v = *value * shown;
              if (ui_drag_float((std::string("##") + id).c_str(), &v, speed, lo, hi, fmt,
                                   ImGuiSliderFlags_AlwaysClamp))
              {
                *value = v / shown;
              }
              ui_number_keeps((std::string("##") + id).c_str(), value);
              done(name);
              keyed_end(p, k);
            };
            /* An Own checkbox: the first time, its settings start as the document's. */
            const auto own_box = [&](const char *label, bool own, bool gravity, const char *tip) {
              modifier_row_label("", column);
              if (ui_checkbox(label, &own)) {
                if (gravity) {
                  dynamics_use_own_gravity(doc, c, own);
                }
                else {
                  dynamics_use_own_wind(doc, c, own);
                }
                C.undo->push(label, doc);
              }
              if (ImGui::IsItemHovered(ImGuiHoveredFlags_DelayNormal)) {
                ImGui::SetTooltip("%s", tip);
              }
            };
            if (bone_find(armature, c.target)) {
              setting("Push Position", "push_position", &c.push_position, 1.0f, 0.01f, -100.0f, 100.0f, "%.2f",
                      "How strongly its moves are felt (1: as if this bone's base moved as far, 0: not at all, "
                      "below 0: the other way).");
              setting("Push Rotation", "push_rotation", &c.push_rotation, 1.0f, 0.01f, -100.0f, 100.0f, "%.2f",
                      "How strongly its turns are felt (1: as if this bone's parent turned as far, 0: not at all, "
                      "below 0: the other way).");
            }
            divider();
            setting("Weight", "weight", &c.weight, 1.0f, 0.01f, 0.0f, 10.0f, "%.2f",
                    "How hard gravity pulls the bone (0 floats).");
            setting("Wind Catch", "wind_catch", &c.wind_catch, 100.0f, 0.5f, 0.0f, 1000.0f, "%.0f%%",
                    "How much the wind catches this bone (0%: none).");
            divider();
            own_box("Own Gravity", c.own_gravity, true,
                    "Give this bone its own gravity in place of the document's.");
            if (c.own_gravity) {
              setting("Gravity", "gravity", &c.gravity, 1.0f, 0.05f, -100.0f, 100.0f, "%.2f",
                      "How hard gravity pulls down here (by the bone's Weight)");
            }
            divider();
            own_box("Own Wind", c.own_wind, false,
                    "Give this bone its own wind in place of the document's.");
            if (c.own_wind) {
              setting("Wind", "wind", &c.wind, 1.0f, 0.05f, -100.0f, 100.0f, "%.2f",
                      "How hard the wind blows here (by the bone's Wind Catch)");
              setting("Wind Direction", "wind_direction", &c.wind_direction, 180.0f / PI, 0.5f, -360.0f, 360.0f,
                      "%.0f\xC2\xB0", "The way the wind blows (0\xC2\xB0: to the right)");
              setting("Gusts", "wind_gusts", &c.wind_gusts, 1.0f, 0.01f, 0.0f, 2.0f, "%.2f",
                      "How much gusts vary the wind's strength (0: steady)");
              setting("Gust Speed", "wind_gust_speed", &c.wind_gust_speed, 1.0f, 0.01f, 0.05f, 10.0f, "%.2f",
                      "How often gusts come (1: about every two seconds)");
              setting("Turbulence", "wind_turbulence", &c.wind_turbulence, 1.0f, 0.01f, 0.0f, 2.0f, "%.2f",
                      "A small, fast flutter on top of the wind, along it and across it");
            }
          }
          divider();
          modifier_row_label("", column);
          if (ImGui::Button("Bake to Keys")) {
            operator_call(C, "armature.dynamics_bake");
          }
          break;
        }
      }
      ImGui::Spacing();
      /* Influence, animatable, with its keyframe button, ending the box. */
      const std::string path = "bones[\"" + bone_name + "\"].constraints[" + std::to_string(i) + "].influence";
      const int state = fields_key_state(doc, armature, {path});
      modifier_row_label("Influence", column, "How much of the constraint's effect is used (0-1)");
      ImGui::SetNextItemWidth(ImGui::GetContentRegionAvail().x - ui_key_button_width());
      const int tint = ui_key_tint_push(state);
      const int driven = ui_driver_field_begin(C, armature.id, path, -1);
      ui_slider_float("##influence", &c.influence, 0.0f, 1.0f, "%.3f");
      ui_driver_typed(C, armature.id, path, -1);
      ui_driver_field_end(C, armature.id, path, -1, driven);
      ImGui::PopStyleColor(tint);
      done("Influence");
      if (ui_key_button("##key", state)) {
        operator_call(C, "anim.keyframe_toggle", {{"layer", std::to_string(armature.id)}, {"paths", path}});
      }
      ui_flash_row(armature.id, path);
      const int pin = pin_state(armature, {path}, state);
      if (ui_pin_menu("##pin", pin)) {
        pin_toggle(C, armature.id, path, pin);
      }
      if (pin == 1) {
        ui_pinned_row();
      }
      ImGui::PopItemWidth();
    }
    ImGui::EndGroup();
    const ImVec2 box_max(box_min.x + box_w, ImGui::GetItemRectMax().y + 6.0f);
    dl->ChannelsSetCurrent(0);
    dl->AddRectFilled(box_min, box_max, COL_MOD_BOX, 5.0f);
    dl->AddRect(box_min, box_max, ui_col(UiColor::BoxEdge), 5.0f, 0, 1.0f);
    dl->ChannelsMerge();
    ImGui::SetCursorScreenPos(box_min);
    ImGui::Dummy(ImVec2(box_w, box_max.y - box_min.y));
    /* Dropping a constraint on this box puts it here (above or below by the half). */
    if (ImGui::BeginDragDropTarget()) {
      const bool upper = dynamics || ImGui::GetIO().MousePos.y < (box_min.y + box_max.y) * 0.5f;
      const float line_y = upper ? box_min.y - 3.0f : box_max.y + 3.0f;
      ImGui::GetWindowDrawList()->AddLine(ImVec2(box_min.x, line_y), ImVec2(box_max.x, line_y), UI_DROP_LINE_COLOR,
                                          2.0f);
      if (const ImGuiPayload *payload =
              ImGui::AcceptDragDropPayload(CONSTRAINT_PAYLOAD, ImGuiDragDropFlags_AcceptNoDrawDefaultRect)) {
        drag_from = *static_cast<const int *>(payload->Data);
        drag_to = upper ? i : i + 1;
      }
      ImGui::EndDragDropTarget();
    }
    ImGui::Spacing();
    ImGui::PopID();
  }
  if (remove >= 0) {
    operator_call(C, "armature.constraint_remove", {{"index", std::to_string(remove)}, {"bone", bone_name}});
  }
  if (drag_from >= 0) {
    /* Index the constraint ends up at, after taking it out of its place. */
    const int to = drag_to > drag_from ? drag_to - 1 : drag_to;
    if (to != drag_from) {
      operator_call(C, "armature.constraint_move_to",
                    {{"index", std::to_string(drag_from)}, {"to", std::to_string(to)}, {"bone", bone_name}});
    }
  }
}

/* Draw Order: Normal, In Front Of or Behind a layer (picked from a list or with the eyedropper),
 * with its key button; keyed on frames other than 0. */
static void draw_order_row(Context &C, Layer &layer)
{
  Document &doc = *C.document;
  const DrawOrderRule rule = draw_order_rule(layer.draw_order);
  const Layer *target = rule.mode == DrawOrderMode::Normal ? nullptr : layer_find(doc, rule.target);
  key_next(C, layer, {"draw_order"});
  ui_row("Draw Order", [&](float width) {
    const float h = ImGui::GetFrameHeight();
    const float spacing = 2.0f;
    /* Normal is the whole row: the layer and the eyedropper only show where they do something. */
    const bool normal = rule.mode == DrawOrderMode::Normal;
    /* The mode as wide as "In Front Of" while the layer keeps two buttons' room, else the two share it evenly, so the
     * three always fit beside the key button. */
    const float half = (width - h - spacing * 2.0f) * 0.5f;
    const float mode_w =
        normal ? width
               : std::max(half, std::min(ImGui::CalcTextSize("In Front Of").x + h * 1.3f, width - h * 3.0f - spacing * 2.0f));
    const float target_w = std::max(h, width - mode_w - h - spacing * 2.0f);
    const char *modes[] = {"Normal", "In Front Of", "Behind"};
    const char *mode_ids[] = {"NORMAL", "FRONT", "BEHIND"};
    const int current = int(rule.mode);
    ImGui::SetNextItemWidth(mode_w);
    if (ui_begin_keyed_combo("##draw_order_mode", modes[current])) {
      for (int i = 0; i < 3; i++) {
        if (ImGui::Selectable(modes[i], i == current) && i != current) {
          if (i == 0 || target) {
            OpArgs args{{"layer", std::to_string(layer.id)}, {"mode", mode_ids[i]}};
            if (target) {
              args["target"] = std::to_string(target->id);
            }
            operator_call(C, "layer.draw_order_set", args);
          }
          else {
            /* No layer to go in front of or behind yet: pick one. */
            operator_call(C, "layer.draw_order_pick", {{"layer", std::to_string(layer.id)}, {"mode", mode_ids[i]}});
          }
        }
      }
      ImGui::EndCombo();
    }
    if (ImGui::IsItemHovered(ImGuiHoveredFlags_DelayNormal)) {
      ImGui::SetTooltip("Normal, or in front of or behind another layer (Ctrl ] and Ctrl [ step it)");
    }
    if (normal) {
      return;
    }
    ImGui::SameLine(0.0f, spacing);
    const std::string name = rule.mode == DrawOrderMode::Normal ? std::string("-")
                              : target                          ? target->name
                                                                : std::string("(missing)");
    ImGui::SetNextItemWidth(target_w);
    if (ui_begin_keyed_combo("##draw_order_target", name.c_str())) {
      const std::string mode = rule.mode == DrawOrderMode::Behind ? "BEHIND" : "FRONT";
      for (const Layer *l : document_layers_flat(doc)) {
        if (l->id == layer.id || layer_inside(doc, l->id, layer.id) || layer_inside(doc, layer.id, l->id)) {
          continue;
        }
        if (ImGui::Selectable(l->name.c_str(), target && target->id == l->id)) {
          operator_call(C, "layer.draw_order_set",
                        {{"layer", std::to_string(layer.id)}, {"mode", mode}, {"target", std::to_string(l->id)}});
        }
      }
      ImGui::EndCombo();
    }
    if (ImGui::IsItemHovered(ImGuiHoveredFlags_DelayNormal)) {
      ImGui::SetTooltip("The layer it's drawn in front of or behind");
    }
    ImGui::SameLine(0.0f, spacing);
    const ImVec2 at = ImGui::GetCursorScreenPos();
    if (ImGui::Button("##draw_order_pick", ImVec2(h, h))) {
      operator_call(C, "layer.draw_order_pick",
                    {{"layer", std::to_string(layer.id)}, {"mode", rule.mode == DrawOrderMode::Behind ? "BEHIND" : "FRONT"}});
    }
    ui_eyedropper_icon(ImGui::GetWindowDrawList(), at + ImVec2(h * 0.5f, h * 0.5f), h * 0.28f, ui_col(UiColor::Text));
    if (ImGui::IsItemHovered(ImGuiHoveredFlags_DelayNormal)) {
      ImGui::SetTooltip("Click the layer to go in front of or behind");
    }
  });
  if (target) {
    if (const Layer *faded = draw_order_faded_group(doc, layer.id); faded && !layer_inside(doc, target->id, faded->id)) {
      ImGui::TableNextRow();
      ImGui::TableSetColumnIndex(1);
      ImGui::TextColored(ImGui::ColorConvertU32ToFloat4(ui_col(UiColor::MeaningWarningText)), "Moves \"%s\" as a whole: it's %s,\nso it's drawn as one image",
                         faded->name.c_str(), faded->blend_mode != 0 ? "blended" : "faded");
    }
  }
}

/* Mask: each card builds a shape from nothing, step by step, and shows or hides the layer by it (however it
 * is saved: see MaskVerb), and Clip to Below; then which layers use this one as a mask. */
static constexpr const char *MASK_PAYLOAD = "OANIM_MASK";

/* What a step does to the card's shape, in MaskVerb's order. */
static const char *const MASK_VERB_TIPS[] = {"+ Add: paint this area white, so it shows",
                                             "- Subtract: paint this area black, so it's hidden",
                                             "Intersect: hide everything outside this area"};

static const char *const MASK_COMBINE_TIPS[] = {
    "Union: the layers' shapes together make the shape",
    "Difference: the first layer's shape, minus the others",
    "Intersection: only where all the layers' shapes overlap"};

/* Two overlapping rings, the part a Union (0), Difference (1) or Intersection (2) keeps filled. */
static void mask_combine_icon(ImDrawList *dl, ImVec2 c, float s, int combine, ImU32 col)
{
  const float r = s * 0.62f, d = s * 0.38f;
  const ImVec2 a(c.x - d, c.y), b(c.x + d, c.y);
  const ImU32 fill = ui_col(UiColor::MaskSwatchFill);
  if (combine == 0) {
    dl->AddCircleFilled(a, r, fill);
    dl->AddCircleFilled(b, r, fill);
  }
  else if (combine == 1) {
    /* The left ring with the right one bitten out of it. */
    const float t = std::acos(d / r);
    dl->PathArcTo(a, r, t, 2.0f * IM_PI - t, 24);
    dl->PathArcTo(b, r, IM_PI + t, IM_PI - t, 12);
    dl->PathFillConcave(fill);
  }
  else {
    const float t = std::acos(d / r);
    dl->PathArcTo(a, r, -t, t, 12);
    dl->PathArcTo(b, r, IM_PI - t, IM_PI + t, 12);
    dl->PathFillConvex(fill);
  }
  dl->AddCircle(a, r, col, 0, 1.2f);
  dl->AddCircle(b, r, col, 0, 1.2f);
}

/* What a masking area paints, on its button: white with a plus, black with a minus, or grey with the overlap of two
 * rings for Intersect. */
static void mask_verb_icon(ImDrawList *dl, ImVec2 c, float s, int verb, ImU32 /*col*/)
{
  const bool white = verb == int(MaskVerb::Add), black = verb == int(MaskVerb::Remove);
  const ImU32 back = white ? ui_col(UiColor::MaskSwatchWhite) : black ? ui_col(UiColor::MaskSwatchBlack) : ui_col(UiColor::MaskSwatchGrey);
  const ImU32 mark = white ? ui_col(UiColor::MaskSwatchBlack) : ui_col(UiColor::MaskSwatchWhite);
  dl->AddRectFilled(ImVec2(c.x - s, c.y - s), ImVec2(c.x + s, c.y + s), back, 2.0f);
  dl->AddRect(ImVec2(c.x - s, c.y - s), ImVec2(c.x + s, c.y + s), ui_col(UiColor::MaskSwatchEdge), 2.0f);
  if (verb == int(MaskVerb::KeepOnly)) {
    mask_combine_icon(dl, c, s * 0.62f, int(MaskCombine::Intersection), mark);
    return;
  }
  const float r = s * 0.6f;
  dl->AddLine(ImVec2(c.x - r, c.y), ImVec2(c.x + r, c.y), mark, 1.6f);
  if (white) {
    dl->AddLine(ImVec2(c.x, c.y - r), ImVec2(c.x, c.y + r), mark, 1.6f);
  }
}

/* Whether an area has shapes to choose parts of: a vector layer, or one in a group (or in one of a group of areas). */
static bool mask_step_has_shapes(const Document &doc, const MaskStep &step)
{
  const auto has = [](auto &&self, const Layer &l) -> bool {
    return l.is_group() ? std::any_of(l.children.begin(), l.children.end(), [&](const Layer &c) { return self(self, c); })
                        : l.has_shapes() && !l.is_gradient();
  };
  return std::any_of(step.layers.begin(), step.layers.end(),
                     [&](const uint64_t id) {
                       const Layer *l = layer_find(doc, id);
                       return l && has(has, *l);
                     }) ||
         std::any_of(step.children.begin(), step.children.end(),
                     [&](const MaskStep &child) { return mask_step_has_shapes(doc, child); });
}

/* The layer a step takes only an outline from without meaning to (none: nullptr): closed shapes, none filled, so
 * As Drawn masks a thin ring along the line. An extended outline is used for its edge, on purpose. */
static const Layer *mask_step_outline_layer(const Document &doc, const MaskStep &step)
{
  if (step.filled || step.strokes_only || step.extend != MaskExtend::None) {
    return nullptr;
  }
  for (const uint64_t id : step.layers) {
    const Layer *l = layer_find(doc, id);
    if (!l || l->type != LayerType::Vector) {
      continue;
    }
    const VectorDrawing &drawing = layer_drawing(doc, *l);
    bool closed_outline = false, filled = false;
    for (const Shape &s : drawing.shapes) {
      std::vector<OrientedEdge> chain;
      bool closed = false;
      shape_chain(drawing, s, chain, &closed);
      closed_outline = closed_outline || (closed && !s.hidden);
      filled = filled || (s.has_fill && !s.hidden);
    }
    if (closed_outline && !filled) {
      return l;
    }
  }
  return nullptr;
}

/* The paint a mode lays on the mask, as a swatch: white (Add, and Start With Everything) or black
 * (Subtract, Nothing), outlined in `col`. */
static void mask_paint_icon(ImDrawList *dl, ImVec2 c, float s, bool white, ImU32 col)
{
  const ImVec2 lo(c.x - s, c.y - s), hi(c.x + s, c.y + s);
  dl->AddRectFilled(lo, hi, white ? ui_col(UiColor::MaskSwatchWhite) : ui_col(UiColor::MaskSwatchBlack), s * 0.25f);
  dl->AddRect(lo, hi, col, s * 0.25f, 0, 1.2f);
}

/* Which part of a shape: 0 fill and line, 1 the fill, 2 the line (Cuts and Use draw these). */
static void shape_part_icon(ImDrawList *dl, ImVec2 c, float s, int part, ImU32 col)
{
  if (part != 2) {
    dl->AddCircleFilled(c, part == 0 ? s * 0.62f : s * 0.85f, part == 0 ? (col & 0x00ffffff) | 0x99000000 : col, 20);
  }
  if (part != 1) {
    dl->AddCircle(c, s * 0.8f, col, 20, part == 0 ? 2.0f : 1.6f);
  }
}

/* Extend's directions: 0 none, then up, down, left and right. */
static void extend_icon(ImDrawList *dl, ImVec2 c, float s, int dir, ImU32 col)
{
  if (dir == 0) {
    dl->AddCircle(c, s * 0.55f, col, 16, 1.3f);
    dl->AddLine(ImVec2(c.x - s * 0.4f, c.y + s * 0.4f), ImVec2(c.x + s * 0.4f, c.y - s * 0.4f), col, 1.3f);
    return;
  }
  static const ImVec2 DIRS[] = {{0, -1}, {0, 1}, {-1, 0}, {1, 0}};
  const ImVec2 v = DIRS[dir - 1], n(-v.y, v.x);
  const ImVec2 tip(c.x + v.x * s, c.y + v.y * s), tail(c.x - v.x * s, c.y - v.y * s);
  dl->AddLine(tail, tip, col, 1.5f);
  dl->AddTriangleFilled(tip, ImVec2(tip.x - v.x * s * 0.6f + n.x * s * 0.5f, tip.y - v.y * s * 0.6f + n.y * s * 0.5f),
                        ImVec2(tip.x - v.x * s * 0.6f - n.x * s * 0.5f, tip.y - v.y * s * 0.6f - n.y * s * 0.5f), col);
}

/* An expanded enum: joined buttons, the chosen one blue. The others take the frame colour, so a
 * driven setting's tint shows. A segment too narrow for its name shows just its icon (the tooltip names
 * it). Returns the segment clicked (not the chosen one), or -1. */
static int segmented(const char *id, int value, int count, const char *const *names, const char *const *tips,
                     const SegmentIcon &icon)
{
  const ImGuiStyle &style = ImGui::GetStyle();
  const float h = ImGui::GetFrameHeight();
  const float total = ImGui::CalcItemWidth();
  const float w = std::floor((total - float(count - 1)) / float(count));
  /* Names with no icon to stand for them: where one doesn't fit an even share, each gets a share by its length. */
  float names_w = 0.0f;
  bool tight = false;
  for (int k = 0; k < count && names && !icon; k++) {
    const float text_w = ImGui::CalcTextSize(names[k]).x;
    names_w += text_w;
    tight = tight || text_w + 8.0f > w;
  }
  const float spare = (total - float(count - 1) - names_w) / float(count);
  float used = 0.0f;
  int clicked = -1;
  ImGui::PushID(id);
  ImGui::BeginGroup();
  ImDrawList *dl = ImGui::GetWindowDrawList();
  for (int k = 0; k < count; k++) {
    if (k > 0) {
      ImGui::SameLine(0, 1);
    }
    const float share = tight ? std::max(8.0f, std::floor(ImGui::CalcTextSize(names[k]).x + spare)) : w;
    const float seg_w = k == count - 1 ? std::max(8.0f, total - used) : share;
    used += seg_w + 1.0f;
    const ImVec2 at = ImGui::GetCursorScreenPos();
    ImGui::PushID(k);
    if (ImGui::InvisibleButton("##segment", ImVec2(seg_w, h)) && k != value) {
      clicked = k;
    }
    const bool on = k == value, hovered = ImGui::IsItemHovered();
    const ImU32 back = ImGui::GetColorU32(on        ? ImGuiCol_ButtonActive
                                          : hovered ? ImGuiCol_FrameBgHovered
                                                    : ImGuiCol_FrameBg);
    const ImDrawFlags corners = count == 1       ? ImDrawFlags_RoundCornersAll
                                : k == 0         ? ImDrawFlags_RoundCornersLeft
                                : k == count - 1 ? ImDrawFlags_RoundCornersRight
                                                 : ImDrawFlags_RoundCornersNone;
    dl->AddRectFilled(at, ImVec2(at.x + seg_w, at.y + h), back, style.FrameRounding, corners);
    const ImU32 col = on ? ui_col(UiColor::AccentButtonsOn) : ImGui::GetColorU32(ImGuiCol_Text);
    const char *name = names ? names[k] : nullptr;
    const float text_w = name && *name ? ImGui::CalcTextSize(name).x : 0.0f;
    const float icon_w = icon ? h * 0.75f : 0.0f;
    const bool show_text = text_w > 0.0f && (!icon || text_w + icon_w + 8.0f <= seg_w);
    const float content = (show_text ? text_w : 0.0f) + icon_w + (show_text && icon ? 2.0f : 0.0f);
    float x = at.x + std::floor((seg_w - content) * 0.5f);
    if (icon) {
      icon(dl, ImVec2(x + icon_w * 0.5f, at.y + h * 0.5f), h * 0.32f, k, col);
      x += icon_w + 2.0f;
    }
    if (show_text) {
      ImGui::PushClipRect(at, ImVec2(at.x + seg_w, at.y + h), true);
      dl->AddText(ImVec2(std::max(x, at.x + 2.0f), at.y + style.FramePadding.y), col, name);
      ImGui::PopClipRect();
    }
    if (ImGui::IsItemHovered(ImGuiHoveredFlags_DelayNormal | ImGuiHoveredFlags_AllowWhenDisabled)) {
      if (tips && tips[k]) {
        ImGui::SetTooltip("%s", tips[k]);
      }
      else if (name) {
        ImGui::SetTooltip("%s", name);
      }
    }
    ImGui::PopID();
  }
  ImGui::EndGroup();
  ImGui::PopID();
  return clicked;
}

/* A layer's kind as a small icon, in the Layers editor's colours (green drawn layers, red pixels, white holders, blue
 * references). */
static void mask_layer_icon(ImDrawList *dl, ImVec2 c, float size, const Layer &l)
{
  const char *name = l.is_media()       ? "tab_media"
                     : l.is_gradient()  ? "tab_gradient"
                     : l.is_text()      ? "tab_text"
                     : l.is_bone_layer() ? "tab_bone"
                     : l.is_switch()    ? "layer_switch"
                     : l.is_group()     ? "layer_group"
                                        : "tab_vector";
  const ImU32 col = l.is_reference() ? ICON_COL_LAYER
                    : l.is_media() || l.is_raster() ? ui_col(UiColor::LayerRaster)
                    : l.is_bone_layer() ? ui_col(UiColor::LayerBone)
                    : l.is_group()   ? ui_col(UiColor::Text)
                                     : ICON_COL_DATA;
  ui_icon_centered(dl, name, c, size, col);
  if (l.is_switch()) {
    /* The swatch on top, the layer shown, in a light shade of the Accent Color (the Layers editor's switch icon). */
    ui_icon_centered(dl, "layer_switch_shown", c, size, l.is_reference() ? col : ui_col(UiColor::AccentShown));
  }
}

/* The hold-to-view mark: a square half white, half black. */
static void mask_view_mark(ImDrawList *dl, ImVec2 c, float s)
{
  dl->AddRectFilled(ImVec2(c.x - s, c.y - s), ImVec2(c.x, c.y + s), ui_col(UiColor::MaskSwatchWhite));
  dl->AddRectFilled(ImVec2(c.x, c.y - s), ImVec2(c.x + s, c.y + s), ui_col(UiColor::MaskSwatchBlack));
  dl->AddRect(ImVec2(c.x - s, c.y - s), ImVec2(c.x + s, c.y + s), ui_col(UiColor::MaskSwatchEdge));
}

/* A masking area's layers by name ("Ear"; an older area of several, "Ear, Head"). */
static std::string mask_step_layer_names(const Document &doc, const MaskStep &step)
{
  std::string names;
  for (const uint64_t l : step.layers) {
    const Layer *source = layer_find(doc, l);
    names += (names.empty() ? "" : ", ") + (source ? source->name : std::string("(missing)"));
  }
  return names;
}

/* Masking Layer: the picked masking area of card `index`, a sub-panel of the card under its list; "No layer selected"
 * while the pick is in another card. `column`: where the values start. */
static void mask_layer_panel(Context &C, Layer &layer, int index, const WindowManager::MaskAreaPick &pick, float column)
{
  Document &doc = *C.document;
  const ImGuiStyle &style = ImGui::GetStyle();
  const float h = ImGui::GetFrameHeight();
  if (index >= int(layer.masks.size())) {
    return;
  }
  const LayerMask &card = layer.masks[size_t(index)];
  bool here = pick.layer == layer.id && pick.card == index && pick.step < int(card.steps.size());
  const MaskStep *picked = nullptr;
  if (here && pick.step >= 0) {
    const MaskStep &above = card.steps[size_t(pick.step)];
    if (pick.child >= int(above.children.size())) {
      here = false;
    }
    else {
      picked = pick.child >= 0 ? &above.children[size_t(pick.child)] : &above;
    }
  }
  std::string name;
  if (here) {
    if (!picked || picked->whole) {
      name = (picked ? picked->mode == MaskMode::Add : card.start_shown) ? "Show All" : "Hide All";
    }
    else {
      name = picked->name;
      if (!picked->group && name.empty()) {
        name = mask_step_layer_names(doc, *picked);
      }
    }
  }
  /* Several rows picked: what is changed here changes in them all. */
  std::vector<MaskStep> all;
  std::string rows;
  if (here && picked && !picked->whole) {
    for (const int row : C.wm->mask_area_rows) {
      const int step = row >> 8, child = (row & 0xff) - 1;
      if (step < 0 || step >= int(card.steps.size()) || child >= int(card.steps[size_t(step)].children.size())) {
        continue;
      }
      const MaskStep &top = card.steps[size_t(step)];
      const MaskStep &s = child >= 0 ? top.children[size_t(child)] : top;
      if (!s.whole) {
        all.push_back(s);
        rows += (rows.empty() ? "" : "|") + std::to_string(row);
      }
    }
  }
  const bool many = all.size() > 1;
  const std::string title = (many         ? "Masking Layers: " + std::to_string(all.size()) + " picked, set together" :
                             name.empty() ? std::string("Masking Layer") :
                                            "Masking Layer: " + name) +
                            "###mask_layer";
  if (!ui_subpanel_begin("mask_" + std::to_string(index) + "_layer", title, true)) {
    return;
  }
  const auto centered = [&](const char *text) {
    const float w = ImGui::CalcTextSize(text).x;
    ImGui::SetCursorPosX(ImGui::GetCursorPosX() + std::max(0.0f, (ImGui::GetContentRegionAvail().x - w) * 0.5f));
    ImGui::AlignTextToFramePadding();
    ImGui::TextDisabled("%s", text);
  };
  if (!here) {
    centered("No layer selected");
    ui_subpanel_end();
    return;
  }
  if (!picked || picked->whole) {
    centered("The whole canvas");
    ui_subpanel_end();
    return;
  }
  MaskStep st = *picked;
  if (many) {
    /* Shown as the first with a shape of its own, a group only where they all are; a switch on where all have it on. */
    const auto shaped = std::find_if(all.begin(), all.end(), [](const MaskStep &s) { return !s.group; });
    st = shaped != all.end() ? *shaped : st;
    st.invert = std::all_of(all.begin(), all.end(), [](const MaskStep &s) { return s.invert; });
    st.filled = std::all_of(all.begin(), all.end(), [](const MaskStep &s) { return s.group || s.filled; });
  }
  const std::string id = std::to_string(layer.id);
  OpArgs at{{"layer", id}, {"index", std::to_string(index)}, {"step", std::to_string(pick.step)}};
  if (pick.child >= 0) {
    at["child"] = std::to_string(pick.child);
  }
  const auto with_step = [&](const char *key, const std::string &value) {
    OpArgs args = at;
    args[key] = value;
    return args;
  };
  const auto set_step = [&](const char *key, const std::string &value) {
    if (many) {
      operator_call(C, "mask.areas_set", {{"layer", id}, {"index", std::to_string(index)}, {"rows", rows}, {key, value}});
    }
    else {
      operator_call(C, "mask.set", with_step(key, value));
    }
  };
  const std::string step_path = "masks[" + std::to_string(index) + "].steps[" + std::to_string(pick.step) + "].";
  /* Drivers name a card's own steps; what's inside a group has none. */
  const auto driven_begin = [&](const std::string &path) {
    return pick.child >= 0 || many ? 0 : ui_driver_field_begin(C, layer.id, path, -1);
  };
  const auto driven_end = [&](const std::string &path, int driven) {
    if (pick.child < 0 && !many) {
      ui_driver_field_end(C, layer.id, path, -1, driven);
    }
  };
  ImDrawList *dl = ImGui::GetWindowDrawList();
  const float gap = ui_space(UI_JOIN_GAP);
  const float bw = std::round(h * 1.15f);
  const ImU32 icon_col = ui_col(UiColor::Text);
  const float arrow = std::round(ui_space(12.0f));
  ImGui::PushItemWidth(-FLT_MIN);

  /* A group's gap between the sub-panel's bar and its first row. */
  ImGui::Dummy(ImVec2(0.0f, std::max(0.0f, ui_space(UI_GROUP_GAP) - style.ItemSpacing.y)));
  const bool alpha = card.kind == MaskKind::Alpha;

  /* Inverse: the outside of the shape. On a - area that's Intersect, which the row then is. */
  const auto inverse_row = [&] {
    modifier_row_label("", column);
    const std::string driven_invert_path = step_path + "invert";
    const int driven_invert = driven_begin(driven_invert_path);
    bool invert = st.invert;
    if (ui_checkbox("Inverse", &invert)) {
      set_step("invert", invert ? "1" : "0");
    }
    driven_end(driven_invert_path, driven_invert);
    if (ImGui::IsItemHovered(ImGuiHoveredFlags_DelayNormal)) {
      ImGui::SetTooltip(alpha ? "Use where the layer isn't instead of where it is"
                              : st.group ? "Use what's outside the group's shape instead of what's inside"
                                         : "Use what's outside the shape instead of what's inside");
    }
  };
  /* Grow, a row of its own: on a group, its combined shape grown as one (before Inverse turns it round). */
  const auto grow_row = [&] {
    ImGui::Dummy(ImVec2(0.0f, std::max(0.0f, ui_space(UI_GROUP_GAP) - style.ItemSpacing.y)));
    modifier_row_label("Grow", column,
                       st.group ? "Grow the group's combined shape by pixels (negative shrinks it)"
                                : "Grow the shape by pixels (negative shrinks it)");
    float grow = st.grow;
    const std::string driven_grow_path = step_path + "grow";
    const int driven_grow = driven_begin(driven_grow_path);
    if (ui_drag_float("##grow", &grow, 0.1f, -64.0f, 64.0f, "%.1f px", ImGuiSliderFlags_AlwaysClamp)) {
      /* Shown as it changes; one undo step when let go. */
      const auto live = [&](int step, int child) -> MaskStep & {
        MaskStep &top = layer.masks[size_t(index)].steps[size_t(step)];
        return child >= 0 ? top.children[size_t(child)] : top;
      };
      if (many) {
        for (const int row : C.wm->mask_area_rows) {
          const int step = row >> 8, child = (row & 0xff) - 1;
          if (step < int(card.steps.size()) && child < int(card.steps[size_t(step)].children.size())) {
            live(step, child).grow = live(step, child).whole ? 0.0f : grow;
          }
        }
      }
      else {
        live(pick.step, pick.child).grow = grow;
      }
    }
    if (many) {
      /* Given up, each area gets its own back. */
      std::vector<float *> grows;
      std::vector<float> kept;
      for (const int row : C.wm->mask_area_rows) {
        std::vector<MaskStep> &steps = layer.masks[size_t(index)].steps;
        const int step = row >> 8, child = (row & 0xff) - 1;
        if (step < int(steps.size()) && child < int(steps[size_t(step)].children.size())) {
          grows.push_back(child >= 0 ? &steps[size_t(step)].children[size_t(child)].grow : &steps[size_t(step)].grow);
          kept.push_back(*grows.back());
        }
      }
      ui_number_keeps("##grow", kept.data(), int(kept.size()));
      for (size_t i = 0; i < grows.size(); i++) {
        *grows[i] = kept[i];
      }
    }
    if (pick.child < 0 && !many) {
      ui_driver_typed(C, layer.id, driven_grow_path, -1);
    }
    driven_end(driven_grow_path, driven_grow);
    if (std::string value; ui_number_kept(grow, &value)) {
      set_step("grow", value);
    }
  };
  if (st.group) {
    if (st.global == 0 && !many) {
      modifier_row_label("Name", column, "The group's name");
      std::string edited = st.name;
      ui_input_text("##group_name", &edited);
      if (ImGui::IsItemDeactivatedAfterEdit()) {
        operator_call(C, "mask.set", with_step("area_name", edited));
      }
    }
    inverse_row();
    if (!alpha || mask_step_has_shapes(doc, st)) {
      grow_row();
    }
    ImGui::PopItemWidth();
    ui_subpanel_end();
    return;
  }

  /* Layer: the one layer whose shape this is, picked from the list or with the eyedropper. */
  if (!many) {
    modifier_row_label("Layer", column,
                       alpha ? "The layer whose picture (its alpha, as it renders) makes this area"
                             : "The layer whose shape makes this area");
    const float field_w = std::max(h, ImGui::GetContentRegionAvail().x - (bw + gap));
    const ImVec2 field_at = ImGui::GetCursorScreenPos();
    ui_join_next(ImDrawFlags_RoundCornersLeft);
    if (ui_button("##layer_field", field_w, h)) {
      ImGui::OpenPopup("##layer_list");
    }
    if (ImGui::IsItemHovered()) {
      C.wm->layers_hover = st.layers;
      C.wm->layers_hover_frame = ImGui::GetFrameCount();
      C.wm->mask_hover = st.layers;
    }
    if (ImGui::IsItemHovered(ImGuiHoveredFlags_DelayNormal)) {
      ImGui::SetTooltip("Choose the layer that makes this area");
    }
    const float icon = std::round(ui_space(16.0f));
    float text_x = field_at.x + style.FramePadding.x;
    const Layer *first = st.layers.empty() ? nullptr : layer_find(doc, st.layers[0]);
    if (first) {
      mask_layer_icon(dl, ImVec2(text_x + icon * 0.5f, field_at.y + h * 0.5f), icon, *first);
      text_x += icon + ui_space(4.0f);
    }
    const std::string names = mask_step_layer_names(doc, st);
    const float text_right = field_at.x + field_w - arrow - style.FramePadding.x * 2.0f;
    /* Its text in the text colour, which an empty one dims. */
    if (names.empty()) {
      ImGui::PushStyleColor(ImGuiCol_Text, ImGui::GetColorU32(ImGuiCol_TextDisabled));
    }
    ImGui::RenderTextEllipsis(dl, ImVec2(text_x, field_at.y + style.FramePadding.y), ImVec2(text_right, field_at.y + h),
                              text_right, names.empty() ? "Pick a layer" : names.c_str(), nullptr, nullptr);
    if (names.empty()) {
      ImGui::PopStyleColor();
    }
    ui_icon_centered(dl, "arrow_down", ImVec2(field_at.x + field_w - style.FramePadding.x - arrow * 0.5f, field_at.y + h * 0.5f),
                     arrow, ui_col(UiColor::DropdownArrow));
    /* The list drops down from the field, as wide as it at least, a search at its top. */
    ImGui::SetNextWindowPos(ImVec2(field_at.x, field_at.y + h));
    ImGui::SetNextWindowSizeConstraints(ImVec2(field_w, 0.0f), ImVec2(FLT_MAX, std::round(ui_space(420.0f))));
    if (ImGui::BeginPopup("##layer_list")) {
      ui_popup_is_menu();
      static std::string search;
      if (ImGui::IsWindowAppearing()) {
        search.clear();
        ImGui::SetKeyboardFocusHere();
      }
      ui_search_field("##layer_search", &search, std::max(field_w - style.WindowPadding.x * 2.0f, ImGui::GetContentRegionAvail().x));
      const auto lower = [](std::string t) {
        for (char &ch : t) {
          ch = char(std::tolower((unsigned char)ch));
        }
        return t;
      };
      const std::string want = lower(search);
      for (const Layer *l : document_layers_flat(doc)) {
        if (l->id == layer.id || (!want.empty() && lower(l->name).find(want) == std::string::npos)) {
          continue;
        }
        ImGui::PushID(int(l->id));
        const bool on = std::find(st.layers.begin(), st.layers.end(), l->id) != st.layers.end();
        /* A Shape Mask masks with vector layers only. */
        const bool no_shapes = !alpha && !layer_takes_shape_masks(*l);
        if (ImGui::Selectable(("      " + l->name).c_str(), on,
                              no_shapes ? ImGuiSelectableFlags_Disabled : ImGuiSelectableFlags_None) &&
            !(on && st.layers.size() == 1))
        {
          operator_call(C, "mask.set", with_step("sources", std::to_string(l->id)));
        }
        if (no_shapes && ImGui::IsItemHovered(ImGuiHoveredFlags_AllowWhenDisabled)) {
          ImGui::SetTooltip("%s is a raster layer: use an Alpha Mask",
                            l->name.c_str());
        }
        const ImVec2 lo = ImGui::GetItemRectMin();
        mask_layer_icon(ImGui::GetWindowDrawList(), ImVec2(lo.x + icon * 0.5f + 2.0f, lo.y + ImGui::GetItemRectSize().y * 0.5f),
                        icon, *l);
        if (ImGui::IsItemHovered()) {
          C.wm->layers_hover = {l->id};
          C.wm->layers_hover_frame = ImGui::GetFrameCount();
          C.wm->mask_hover = {l->id};
        }
        ImGui::PopID();
      }
      ImGui::EndPopup();
    }
    ImGui::SameLine(0, gap);
    const ImVec2 pick_at = ImGui::GetCursorScreenPos();
    ImGui::BeginDisabled(pick.child >= 0);
    ui_join_next(ImDrawFlags_RoundCornersRight);
    if (ui_button("##pick", bw, h)) {
      operator_call(C, "mask.pick", {{"layer", id}, {"index", std::to_string(index)}, {"step", std::to_string(pick.step)}});
    }
    ImGui::EndDisabled();
    if (ImGui::IsItemHovered(ImGuiHoveredFlags_DelayNormal | ImGuiHoveredFlags_AllowWhenDisabled)) {
      ImGui::SetTooltip(pick.child >= 0 ? "Choose the layer from the list for an area inside a group"
                                        : "Click the layer for this area, in the viewport or the Layers editor");
    }
    ui_eyedropper_icon(dl, pick_at + ImVec2(bw * 0.5f, h * 0.5f), h * 0.28f, icon_col);
  }
  /* An Alpha Mask's area by raster or media layers alone, and a media layer's, is its pixels: no shapes to choose parts
   * of, fill or grow, only Inverse. */
  const bool shapeless = alpha && (many ? std::none_of(all.begin(), all.end(), [&](const MaskStep &s) { return mask_step_has_shapes(doc, s); })
                                        : !mask_step_has_shapes(doc, st));
  if (shapeless || (!st.layers.empty() && std::all_of(st.layers.begin(), st.layers.end(), [&](const uint64_t l) {
        const Layer *found = layer_find(doc, l);
        return found && found->is_media();
      })))
  {
    inverse_row();
    ImGui::PopItemWidth();
    ui_subpanel_end();
    return;
  }
  /* Which parts of the layer's shapes count. */
  static const char *const SHAPE_IDS[] = {"AS_DRAWN", "FILLS_ONLY", "STROKES_ONLY"};
  static const char *const SHAPE_NAMES[] = {"Drawn", "Fills", "Strokes"};
  static const char *const SHAPE_TIPS[] = {"Drawn: their fills and strokes, as they're drawn",
                                           "Fills Only: their fills, not their strokes",
                                           "Strokes Only: their strokes, not their fills"};
  const auto shape_of = [](const MaskStep &s) { return s.fills_only ? 1 : s.strokes_only ? 2 : 0; };
  const auto line_of = [](const MaskStep &s) { return s.inside_stroke ? 1 : s.under ? 2 : 0; };
  /* A button is lit only where every picked row has it. */
  int shape = shape_of(st), line = line_of(st);
  bool any_fills = st.fills_only;
  if (many) {
    bool line_found = st.fills_only;
    for (const MaskStep &s : all) {
      if (s.group) {
        continue;
      }
      shape = shape == shape_of(s) ? shape : -1;
      if (s.fills_only) {
        any_fills = true;
        line = !line_found || line == line_of(s) ? line_of(s) : -1;
        line_found = true;
      }
    }
  }
  modifier_row_label("Mask With", column, "Which parts of the layer's shapes make this area");
  const std::string driven_shape_path = step_path + "shape";
  const int driven_shape = driven_begin(driven_shape_path);
  static const char *const ALPHA_TIPS[] = {SHAPE_TIPS[0], "Fills Only: their fills, up to the inner edge of their strokes",
                                           SHAPE_TIPS[2]};
  const int shape_clicked = segmented("##shape", shape, 3, SHAPE_NAMES, alpha ? ALPHA_TIPS : SHAPE_TIPS, shape_part_icon);
  if (shape_clicked >= 0) {
    set_step("shape", SHAPE_IDS[shape_clicked]);
  }
  driven_end(driven_shape_path, driven_shape);
  /* Line, with Mask With Fills: where the area ends at the masking layer's line (an Alpha Mask's always inside it). */
  if (any_fills && !alpha) {
    static const char *const LINE_IDS[] = {"MIDDLE", "INSIDE", "UNDER"};
    static const char *const LINE_NAMES[] = {"Middle", "Inside", "Under"};
    static const char *const LINE_TIPS[] = {
        "Middle: this layer covers the line's inner half",
        "Inside: the area ends at the line's inner edge (for hidden shapes)",
        "Under: this layer sits under the line, as a fill does"};
    modifier_row_label("Line", column, "Where the area ends at the masking layer's line");
    const std::string driven_inside_path = step_path + "inside_stroke";
    const int driven_inside = driven_begin(driven_inside_path);
    const int line_clicked = segmented("##line", line, 3, LINE_NAMES, LINE_TIPS);
    if (line_clicked >= 0 && line_clicked != line) {
      set_step("line", LINE_IDS[line_clicked]);
    }
    driven_end(driven_inside_path, driven_inside);
  }
  /* Rows that don't apply are left out: Fill Every Shape not with Strokes. */
  if (many ? shape != 2 : !st.strokes_only) {
    modifier_row_label("", column);
    const std::string driven_filled_path = step_path + "filled";
    const int driven_filled = driven_begin(driven_filled_path);
    bool filled = st.filled;
    if (ui_checkbox("Fill Every Shape", &filled)) {
      set_step("filled", filled ? "1" : "0");
    }
    driven_end(driven_filled_path, driven_filled);
    if (ImGui::IsItemHovered(ImGuiHoveredFlags_DelayNormal)) {
      ImGui::SetTooltip("Mask with the inside of every shape, as if filled");
    }
  }
  inverse_row();
  /* An outline-only layer masks with just its line, which is seldom what's wanted. */
  if (const Layer *outline = many || alpha ? nullptr : mask_step_outline_layer(doc, st)) {
    modifier_row_label("", column);
    ImGui::PushTextWrapPos(0.0f);
    ImGui::TextColored(ImGui::ColorConvertU32ToFloat4(ui_col(UiColor::MeaningWarningText)), "%s is only an outline, so just its line masks",
                       outline->name.c_str());
    ImGui::PopTextWrapPos();
    modifier_row_label("", column);
    if (ImGui::SmallButton("Fill It")) {
      operator_call(C, "mask.set", with_step("filled", "1"));
    }
    if (ImGui::IsItemHovered(ImGuiHoveredFlags_DelayNormal)) {
      ImGui::SetTooltip("Turn on Fill Every Shape so the inside masks too");
    }
  }
  grow_row();
  /* Extend is gone: an older file's, while it's set, can still be seen and turned off. */
  if (st.extend != MaskExtend::None && !many) {
    static const char *const EXTEND_IDS[] = {"NONE", "UP", "DOWN", "LEFT", "RIGHT"};
    static const char *const EXTEND_TIPS[] = {"None: the shape as it is (Extend then goes from this panel)",
                                              "Up: stretched to the top edge", "Down: stretched to the bottom edge",
                                              "Left: stretched to the left edge", "Right: stretched to the right edge"};
    modifier_row_label("Extend", column,
                       "Stretched to one edge (from an older file); None takes it away");
    const std::string driven_extend_path = step_path + "extend";
    const int driven_extend = driven_begin(driven_extend_path);
    const int extend_clicked = segmented("##extend", int(st.extend), 5, nullptr, EXTEND_TIPS, extend_icon);
    if (extend_clicked >= 0) {
      operator_call(C, "mask.set", with_step("extend", EXTEND_IDS[extend_clicked]));
    }
    driven_end(driven_extend_path, driven_extend);
  }
  ImGui::PopItemWidth();
  ui_subpanel_end();
}

/* Clip to Below's card, always the last: no arrow, grip or name, and nothing to add. Its eye, a menu and x; what it
 * clips to, a press to select it; Fills Only. */
static void mask_clip_card(Context &C, Layer &layer, float h)
{
  Document &doc = *C.document;
  const Layer *base = layer_clip_base(doc, layer);
  const uint64_t base_id = base ? base->id : 0;
  const OpArgs at{{"layer", std::to_string(layer.id)}};
  const auto with = [&](const char *key, const char *value) {
    OpArgs args = at;
    args[key] = value;
    return args;
  };
  ImRect room, last_rect;
  if (!ui_card_begin("mask_clip", "Clip to Below", nullptr, &room, &last_rect, nullptr, nullptr, 0, nullptr)) {
    return;
  }
  ImGui::PushID("clip_card");
  ImDrawList *dl = ImGui::GetWindowDrawList();
  const ImGuiStyle &style = ImGui::GetStyle();
  ui_card_outline(ui_col(UiColor::MeaningHighlightLine, 70));
  const float join = ui_space(UI_JOIN_GAP), menu_w = std::round(h * 0.8f);
  const float right_w = h + menu_w + join + 2.0f + h;
  const float y = room.Min.y + std::round((room.GetHeight() - h) * 0.5f);
  const bool works = base && layer.clip_show;
  ui_icon_centered(dl, "clip_to_below", ImVec2(room.Min.x + h * 0.5f, y + h * 0.5f), std::round(ui_space(16.0f)),
                   ui_col(works ? UiColor::MeaningHighlightLine : UiColor::TextHidden));
  const float text_x = room.Min.x + h * 1.15f, text_end = room.Max.x - right_w - 4.0f;
  ImGui::SetCursorScreenPos(ImVec2(text_x, y));
  ImGui::InvisibleButton("##title", ImVec2(std::max(text_end - text_x, 1.0f), h));
  if (ImGui::IsItemHovered()) {
    if (base) {
      C.wm->mask_hover.push_back(base_id);
    }
    if (ImGui::IsItemHovered(ImGuiHoveredFlags_DelayNormal)) {
      if (base) {
        ImGui::SetTooltip("Shows only where %s does, and follows whatever is below", base->name.c_str());
      }
      else {
        ImGui::SetTooltip("Does nothing until there is a layer below it in its group");
      }
    }
  }
  ImGui::PushStyleColor(ImGuiCol_Text, ui_col(works ? UiColor::Text : UiColor::TextHidden));
  ImGui::RenderTextEllipsis(dl, ImVec2(text_x, y + style.FramePadding.y), ImVec2(text_end, y + h), text_end,
                            "Clip to Below", nullptr, nullptr);
  ImGui::PopStyleColor();

  ImGui::SetCursorScreenPos(ImVec2(room.Max.x - right_w, y));
  {
    const ImVec2 p = ImGui::GetCursorScreenPos();
    ui_join_next(ImDrawFlags_RoundCornersLeft);
    if (ui_button("##clip_eye", h, h)) {
      operator_call(C, "mask.clip_to_below", with("show", layer.clip_show ? "0" : "1"));
    }
    if (ImGui::IsItemHovered(ImGuiHoveredFlags_DelayNormal)) {
      ImGui::SetTooltip(layer.clip_show ? "The clip works. Click to turn it off" : "The clip is off. Click to turn it on");
    }
    ui_icon_centered(dl, layer.clip_show ? "eye_open" : "eye_closed", p + ImVec2(h * 0.5f, h * 0.5f),
                     std::round(ui_space(16.0f)), ui_col(UiColor::Text));
  }
  ImGui::SameLine(0, join);
  {
    const ImVec2 p = ImGui::GetCursorScreenPos();
    ui_join_next(ImDrawFlags_RoundCornersRight);
    if (ui_button("##menu", menu_w, h)) {
      ImGui::OpenPopup("##clip_menu");
    }
    ui_icon_centered(dl, "arrow_down", p + ImVec2(menu_w * 0.5f, h * 0.5f), std::round(ui_space(12.0f)),
                     ui_col(UiColor::Text));
    if (ImGui::BeginPopup("##clip_menu")) {
      if (ImGui::MenuItem("Convert to Alpha Mask", nullptr, false, base != nullptr)) {
        operator_call(C, "mask.clip_convert", at);
      }
      if (ImGui::IsItemHovered(ImGuiHoveredFlags_DelayNormal)) {
        ImGui::SetTooltip("An editable mask that stays on this layer, wherever either goes");
      }
      ImGui::EndPopup();
    }
  }
  ImGui::SameLine(0, 2);
  {
    const ImVec2 p = ImGui::GetCursorScreenPos();
    if (ImGui::InvisibleButton("##release", ImVec2(h, h))) {
      operator_call(C, "mask.clip_to_below", with("set", "0"));
    }
    if (ImGui::IsItemHovered()) {
      dl->AddRectFilled(p, p + ImVec2(h, h), ImGui::GetColorU32(ImGuiCol_ButtonHovered), 3.0f);
    }
    const ImVec2 c(p.x + h * 0.5f, p.y + h * 0.5f);
    const float s = h * 0.2f;
    dl->AddLine(ImVec2(c.x - s, c.y - s), ImVec2(c.x + s, c.y + s), COL_MOD_ICON, 1.5f);
    dl->AddLine(ImVec2(c.x - s, c.y + s), ImVec2(c.x + s, c.y - s), COL_MOD_ICON, 1.5f);
    if (ImGui::IsItemHovered(ImGuiHoveredFlags_DelayNormal)) {
      ImGui::SetTooltip("Release the clip");
    }
  }
  ui_card_body();
  ImGui::PushStyleVar(ImGuiStyleVar_Alpha, style.Alpha * (works ? 1.0f : 0.5f));
  /* What it clips to: a press selects it. */
  ImGui::BeginDisabled(!base);
  const std::string name = (base ? base->name : std::string("No layer below")) + "##base";
  if (ui_button(name.c_str(), ImGui::GetContentRegionAvail().x)) {
    for (const Layer *l : document_layers_flat(doc)) {
      layer_find(doc, l->id)->selected = l->id == base_id;
    }
    doc.active_layer = base_id;
    C.undo->push("Active Layer", doc);
  }
  ImGui::EndDisabled();
  if (base && ImGui::IsItemHovered()) {
    C.wm->mask_hover.push_back(base_id);
    if (ImGui::IsItemHovered(ImGuiHoveredFlags_DelayNormal)) {
      ImGui::SetTooltip("Select %s", base->name.c_str());
    }
  }
  bool fills = layer.clip_exclude_strokes;
  if (ui_checkbox("Fills Only", &fills)) {
    operator_call(C, "mask.clip_to_below", with("exclude_strokes", fills ? "1" : "0"));
  }
  if (ImGui::IsItemHovered(ImGuiHoveredFlags_DelayNormal)) {
    ImGui::SetTooltip("Stop inside the outline: the lines of the layer below don't count");
  }
  ImGui::PopStyleVar();
  ImGui::PopID();
}

/* What is in a Clip to Layers card: Line, over the layers' lines or under them, for all of them, and the list of layers,
 * the topmost first, each with an x, and + beside it, which starts the eyedropper. */
static void mask_clip_layers_body(Context &C, const Layer &layer, int index, const LayerMask &m, float column, float h)
{
  const Document &doc = *C.document;
  const ImGuiStyle &style = ImGui::GetStyle();
  const std::string id = std::to_string(layer.id);
  const auto is_under = [](const MaskStep &s) { return s.under; };
  const bool any = std::any_of(m.steps.begin(), m.steps.end(), is_under);
  const bool every = std::all_of(m.steps.begin(), m.steps.end(), is_under);
  std::vector<uint64_t> onto = mask_card_layers(m);
  const auto no_shapes = [&](const uint64_t l) {
    const Layer *found = layer_find(doc, l);
    return found && !layer_takes_shape_masks(*found);
  };
  const bool pixels = !layer_takes_shape_masks(layer) || std::any_of(onto.begin(), onto.end(), no_shapes);
  static const char *const LINE_NAMES[] = {"Over", "Under"};
  static const char *const LINE_TIPS[] = {"Over the layers' lines, covering them", "Under the layers' lines, as a fill is"};
  modifier_row_label("Line", column, "Whether it goes over the layers' lines or under them");
  ImGui::BeginDisabled(pixels || m.steps.empty());
  const int clicked = segmented("##clip_line", any && !every ? -1 : any ? 1 : 0, 2, LINE_NAMES, LINE_TIPS);
  ImGui::EndDisabled();
  if (pixels && ImGui::IsItemHovered(ImGuiHoveredFlags_DelayNormal | ImGuiHoveredFlags_AllowWhenDisabled)) {
    ImGui::SetTooltip("With a raster layer it can only go over the lines");
  }
  if (clicked >= 0) {
    operator_call(C, "mask.clip_to_layers", {{"layer", id}, {"line", clicked == 1 ? "UNDER" : "OVER"}});
  }
  ImGui::Dummy(ImVec2(0.0f, std::max(0.0f, ui_space(UI_GROUP_GAP) - style.ItemSpacing.y)));

  /* Its rows, as the Layers editor has them: the topmost layer first (what isn't there any more last). */
  std::vector<std::pair<const Layer *, int>> rows;
  const std::vector<const Layer *> flat = document_layers_flat(doc);
  for (int k = 0; k < int(m.steps.size()); k++) {
    const MaskStep &s = m.steps[size_t(k)];
    rows.emplace_back(s.layers.empty() ? nullptr : layer_find(doc, s.layers.front()), k);
  }
  std::stable_sort(rows.begin(), rows.end(), [&](const auto &a, const auto &b) {
    return std::find(flat.begin(), flat.end(), a.first) < std::find(flat.begin(), flat.end(), b.first);
  });
  const float gap = std::round(ui_space(6.0f));
  const float list_w = std::max(h * 4.0f, ImGui::GetContentRegionAvail().x - h - gap);
  const float list_h = h * float(std::max<size_t>(rows.size(), 1));
  const ImVec2 at = ImGui::GetCursorScreenPos();
  ImDrawList *dl = ImGui::GetWindowDrawList();
  if (rows.empty()) {
    dl->AddRectFilled(at, at + ImVec2(list_w, h), COL_LIST_BG);
    dl->AddText(at + ImVec2(style.FramePadding.x, style.FramePadding.y), ImGui::GetColorU32(ImGuiCol_TextDisabled),
                "No layers: press +");
  }
  int gone = -1;
  for (int k = 0; k < int(rows.size()); k++) {
    const auto &[source, step] = rows[size_t(k)];
    const ImVec2 row(at.x, at.y + h * float(k)), row_end = row + ImVec2(list_w, h);
    ImGui::PushID(step);
    dl->AddRectFilled(row, row_end, k % 2 == 0 ? COL_LIST_BG : COL_LIST_ALT);
    ImGui::SetCursorScreenPos(row);
    ImGui::SetNextItemAllowOverlap();
    ImGui::InvisibleButton("##clip_row", ImVec2(list_w - h, h));
    const std::string name = source ? source->name : mask_step_layer_names(doc, m.steps[size_t(step)]);
    if (ImGui::IsItemHovered(ImGuiHoveredFlags_DelayNormal)) {
      ImGui::SetTooltip("%s", name.c_str());
    }
    if (ImGui::IsWindowHovered(ImGuiHoveredFlags_AllowWhenBlockedByActiveItem) && ImGui::IsMouseHoveringRect(row, row_end)) {
      dl->AddRectFilled(row, row_end, COL_LIST_HOVER);
      /* Shown in the viewport; X or Delete over it takes it out, as in a mask's list. */
      if (source) {
        C.wm->mask_hover = {source->id};
      }
      C.wm->mask_area_hover = {layer.id, index, step, -1};
    }
    float x = row.x + style.FramePadding.x;
    if (source) {
      const float icon = std::round(ui_space(16.0f));
      mask_layer_icon(dl, ImVec2(x + icon * 0.5f, row.y + h * 0.5f), icon, *source);
      x += icon + 5.0f;
    }
    ImGui::RenderTextEllipsis(dl, ImVec2(x, row.y + style.FramePadding.y), ImVec2(row_end.x - h, row_end.y), row_end.x - h,
                              name.c_str(), nullptr, nullptr);
    const ImVec2 x_at(row_end.x - h, row.y);
    ImGui::SetCursorScreenPos(x_at);
    if (ImGui::InvisibleButton("##clip_out", ImVec2(h, h))) {
      gone = step;
    }
    const ImU32 cross = ImGui::IsItemHovered() ? ui_col(UiColor::IconRowHover) : COL_MOD_ICON;
    if (ImGui::IsItemHovered(ImGuiHoveredFlags_DelayNormal)) {
      ImGui::SetTooltip(rows.size() == 1 ? "Take it out, and the clip with it: it's the last one" : "Take it out of the clip");
    }
    const ImVec2 c(x_at.x + h * 0.5f, x_at.y + h * 0.5f);
    const float arm = h * 0.17f;
    dl->AddLine(ImVec2(c.x - arm, c.y - arm), ImVec2(c.x + arm, c.y + arm), cross, 1.5f);
    dl->AddLine(ImVec2(c.x - arm, c.y + arm), ImVec2(c.x + arm, c.y - arm), cross, 1.5f);
    ImGui::PopID();
  }
  const ImVec2 add_at(at.x + list_w + gap, at.y);
  ImGui::SetCursorScreenPos(add_at);
  if (ui_button("##clip_add", h, h)) {
    operator_call(C, "mask.pick", {{"layer", id}, {"clip", "1"}});
  }
  if (ImGui::IsItemHovered(ImGuiHoveredFlags_DelayNormal)) {
    ImGui::SetTooltip("Click another layer or group to clip it to\nHold Shift to click several");
  }
  const ImVec2 pc = add_at + ImVec2(h * 0.5f, h * 0.5f);
  const float arm = std::round(h * 0.24f), thick = std::max(1.5f, ui_space(1.6f));
  dl->AddLine(ImVec2(pc.x - arm, pc.y), ImVec2(pc.x + arm, pc.y), ui_col(UiColor::Text), thick);
  dl->AddLine(ImVec2(pc.x, pc.y - arm), ImVec2(pc.x, pc.y + arm), ui_col(UiColor::Text), thick);
  ImGui::SetCursorScreenPos(ImVec2(at.x, at.y + list_h));
  ImGui::Dummy(ImVec2(0.0f, 0.0f));
  if (gone >= 0) {
    operator_call(C, "mask.remove", {{"layer", id}, {"index", std::to_string(index)}, {"step", std::to_string(gone)}});
  }
}

/* The Masking tab's cards, as the Modifiers tab's boxes: each a mask of its own, and the layer shows
 * only where all of them show it. The result in words comes first, a card to a line (hovering one
 * points at its card). Each card's header has the open arrow, its name (folded: the card in words),
 * viewport and render switches, a menu, an x and a grip to reorder; inside, sub-panels: Cut (by the layer's pixels or
 * its lines' ends, and what of it), Masking Layers (a stack as the Layers editor's: the base at the bottom, the top
 * painted last, with + and - beside it, the menu of the rest and View) and Masking Layer, the picked one's settings.
 * Hovering a card outlines its layers in the viewport. */
static void mask_cards(Context &C, Layer &layer)
{
  Document &doc = *C.document;
  const ImGuiStyle &style = ImGui::GetStyle();
  const float h = ImGui::GetFrameHeight();
  const std::string id = std::to_string(layer.id);
  /* The picked Masking Area: what it was if that's still there, else the top of the first mask. */
  WindowManager::MaskAreaPick &area = C.wm->mask_area_pick;
  std::vector<int> &picked_rows = C.wm->mask_area_rows;
  C.wm->mask_tab_shown = true;
  {
    const bool card_ok = area.layer == layer.id && area.card >= 0 && area.card < int(layer.masks.size());
    const std::vector<MaskStep> *steps = card_ok ? &layer.masks[size_t(area.card)].steps : nullptr;
    const bool step_ok = steps && (area.step == -1 || (area.step >= 0 && area.step < int(steps->size())));
    const bool child_ok = step_ok && (area.child < 0 || (area.step >= 0 && area.child < int((*steps)[size_t(area.step)].children.size())));
    if (!child_ok) {
      area = {layer.id, 0, layer.masks.empty() ? -1 : int(layer.masks[0].steps.size()) - 1, -1};
      picked_rows.clear();
    }
    /* What's picked is what's still there, the active one among it. */
    if (!layer.masks.empty()) {
      const std::vector<MaskStep> &now = layer.masks[size_t(area.card)].steps;
      std::erase_if(picked_rows, [&](int row) {
        const int at = row >> 8, inside = (row & 0xff) - 1;
        return at >= int(now.size()) || inside >= int(now[size_t(at)].children.size());
      });
      const int active = (area.step << 8) | (area.child + 1);
      if (area.step >= 0 && std::find(picked_rows.begin(), picked_rows.end(), active) == picked_rows.end()) {
        picked_rows.push_back(active);
      }
    }
  }
  /* A plain press on a picked row keeps them all for a drag, and narrows to it if the button comes up without one. */
  static int narrow_row = -1;
  /* A row dragged onto another, moved once the stacks are drawn. */
  OpArgs area_drop;

  /* The result in words, a card to a line ("Shows:", "everything but head", "lines: ..."). */
  const std::vector<std::string> phrases = mask_row_phrases(doc, layer);
  int summary_hover = -1;
  /* The card a summary line was clicked for (its uid, or index + 1), scrolled to when drawn. */
  static uint64_t scroll_to = 0;
  const ImVec4 summary_color = ImGui::ColorConvertU32ToFloat4(ui_col(UiColor::TextNotice));
  ImGui::PushTextWrapPos(0.0f);
  if (std::all_of(phrases.begin(), phrases.end(), [](const std::string &p) { return p.empty(); })) {
    ImGui::TextColored(summary_color, "Shows everything");
  }
  else {
    ImGui::TextColored(summary_color, "Shows:");
    ImGui::Indent(h * 0.7f);
    for (size_t k = 0; k < phrases.size(); k++) {
      if (phrases[k].empty()) {
        continue;
      }
      ImGui::TextColored(summary_color, "%s", phrases[k].c_str());
      /* Hovering a line points at its card (and its layers in the viewport); clicking opens the card. */
      if (k < layer.masks.size() && ImGui::IsItemHovered()) {
        summary_hover = int(k);
        C.wm->mask_hover = mask_card_layers(layer.masks[k]);
        if (ImGui::IsMouseClicked(ImGuiMouseButton_Left)) {
          layer.masks[k].show_expanded = true;
          scroll_to = layer.masks[k].uid ? layer.masks[k].uid : k + 1;
        }
      }
    }
    ImGui::Unindent(h * 0.7f);
  }
  ImGui::PopTextWrapPos();
  ImGui::Spacing();

  /* Add Mask: a menu of the clips, both kinds of mask, a patch mask on two layers, and Paste. */
  {
    const ImVec2 add_at = ImGui::GetCursorScreenPos();
    const float add_w = ImGui::GetContentRegionAvail().x;
    if (ui_button("Add Mask##add_mask_button", add_w)) {
      ImGui::OpenPopup("##add_mask");
    }
    if (ImGui::IsItemHovered(ImGuiHoveredFlags_DelayNormal)) {
      ImGui::SetTooltip("Add, make or paste a mask (Alt-drag a layer onto this one; Shift hides)");
    }
    const float tw = ImGui::CalcTextSize("Add Mask").x, arrow = std::round(ui_space(12.0f));
    ui_icon_centered(ImGui::GetWindowDrawList(), "arrow_down",
                     ImVec2(add_at.x + (add_w + tw) * 0.5f + arrow * 0.5f + 4.0f, add_at.y + h * 0.5f), arrow,
                     ImGui::GetColorU32(ImGuiCol_Text));
    ImGui::SetNextWindowPos(ImVec2(add_at.x, add_at.y + h));
    ImGui::SetNextWindowSizeConstraints(ImVec2(add_w, 0.0f), ImVec2(FLT_MAX, FLT_MAX));
  }
  if (ImGui::BeginPopup("##add_mask")) {
    ui_popup_is_menu();
    const bool shapes_ok = layer_takes_shape_masks(layer);
    static const char *const ADD_LABELS[] = {"      Show Inside Layer", "      Hide Inside Layer"};
    const bool can_clip = !layer.clip_to_below && layer_clip_base(doc, layer);
    if (ImGui::Selectable("      Clip to Below", false,
                          can_clip ? ImGuiSelectableFlags_None : ImGuiSelectableFlags_Disabled))
    {
      operator_call(C, "mask.clip_to_below", {{"layer", id}, {"set", "1"}});
    }
    {
      const ImVec2 lo = ImGui::GetItemRectMin();
      ui_icon_centered(ImGui::GetWindowDrawList(), "clip_to_below",
                       ImVec2(lo.x + h * 0.4f, lo.y + ImGui::GetItemRectSize().y * 0.5f), std::round(ui_space(14.0f)),
                       ImGui::GetColorU32(can_clip ? ImGuiCol_Text : ImGuiCol_TextDisabled));
    }
    if (ImGui::IsItemHovered(ImGuiHoveredFlags_DelayNormal | ImGuiHoveredFlags_AllowWhenDisabled)) {
      ImGui::SetTooltip(can_clip              ? "Show this layer only where the layer below shows"
                        : layer.clip_to_below ? "Clipped already: its card is the last one"
                                              : "No layer below it in its group");
    }
    if (ImGui::Selectable("      Clip to Layers")) {
      operator_call(C, "mask.pick", {{"layer", id}, {"clip", "1"}});
    }
    {
      const ImVec2 lo = ImGui::GetItemRectMin();
      ui_icon_centered(ImGui::GetWindowDrawList(), "clip_to_layers",
                       ImVec2(lo.x + h * 0.4f, lo.y + ImGui::GetItemRectSize().y * 0.5f), std::round(ui_space(14.0f)),
                       ImGui::GetColorU32(ImGuiCol_Text));
    }
    if (ImGui::IsItemHovered(ImGuiHoveredFlags_DelayNormal)) {
      ImGui::SetTooltip("Click a layer or group: this one shows only on it, each piece in that layer's place\n"
                        "Hold Shift to click several, or add more with + on its card");
    }
    ImGui::Separator();
    /* Both kinds of mask, each in a submenu: empty, or made with a click on a layer. */
    for (const bool alpha : {true, false}) {
      /* The row's place and window, taken before it opens: an open submenu's window is the current one. */
      ImDrawList *row = ImGui::GetWindowDrawList();
      const ImVec2 at = ImGui::GetCursorScreenPos();
      const bool open = ImGui::BeginMenu(alpha ? "      Alpha Mask" : "      Shape Mask (unstable)");
      ui_icon_centered(row, alpha ? "mask_alpha" : "mask_shape",
                       ImVec2(at.x + h * 0.4f, at.y + ImGui::GetTextLineHeight() * 0.5f), std::round(ui_space(14.0f)),
                       ImGui::GetColorU32(ImGuiCol_Text));
      if (!open) {
        continue;
      }
      const bool usable = alpha || shapes_ok;
      const char *kind_id = alpha ? "ALPHA" : "SHAPE";
      if (ImGui::Selectable("      Empty", false, usable ? ImGuiSelectableFlags_None : ImGuiSelectableFlags_Disabled)) {
        const size_t before = layer.masks.size();
        const std::vector<uint64_t> uids_before = [&] {
          std::vector<uint64_t> u;
          for (const LayerMask &m : layer.masks) {
            u.push_back(m.uid);
          }
          return u;
        }();
        operator_call(C, "mask.add", {{"layer", id}, {"empty", "1"}, {"kind", kind_id}});
        if (layer.masks.size() > before) {
          /* The new card is the one whose uid wasn't there (each kind goes in its own place). */
          int made = int(layer.masks.size()) - 1;
          for (int k = 0; k < int(layer.masks.size()); k++) {
            if (std::find(uids_before.begin(), uids_before.end(), layer.masks[size_t(k)].uid) == uids_before.end()) {
              made = k;
            }
          }
          area = {layer.id, made, -1, -1};
          picked_rows.clear();
        }
      }
      if (ImGui::IsItemHovered(ImGuiHoveredFlags_DelayNormal | ImGuiHoveredFlags_AllowWhenDisabled)) {
        ImGui::SetTooltip(usable ? "A new %s with nothing on it yet, for its masking layers"
                                 : "%s is a raster layer: it takes Alpha Masks only",
                          usable ? (alpha ? "Alpha Mask" : "Shape Mask") : layer.name.c_str());
      }
      for (int k = 0; k < 2; k++) {
        if (ImGui::Selectable(ADD_LABELS[k], false, usable ? ImGuiSelectableFlags_None : ImGuiSelectableFlags_Disabled)) {
          operator_call(C, "mask.pick", {{"layer", id}, {"mode", mask_mode_identifier(MaskMode(k))}, {"kind", kind_id}});
        }
        const ImVec2 lo = ImGui::GetItemRectMin();
        /* What it starts on: black for Show Inside, white for Hide Inside. */
        mask_paint_icon(ImGui::GetWindowDrawList(), ImVec2(lo.x + h * 0.4f, lo.y + ImGui::GetItemRectSize().y * 0.5f),
                        h * 0.22f, k == 1, ui_col(UiColor::IconRowDim));
        if (ImGui::IsItemHovered(ImGuiHoveredFlags_DelayNormal | ImGuiHoveredFlags_AllowWhenDisabled)) {
          if (!usable) {
            ImGui::SetTooltip("%s is a raster layer: it takes Alpha Masks only", layer.name.c_str());
          }
          else if (alpha) {
            ImGui::SetTooltip(k == 0 ? "Click a layer: this one shows only where it is, as faint as it is"
                                     : "Click a layer: this one fades out where it is, as strongly as it is");
          }
          else {
            ImGui::SetTooltip(k == 0 ? "Click a vector layer: this one shows only inside it (+ on Hide All)"
                                     : "Click a vector layer: this one is hidden inside it (- on Show All)");
          }
        }
      }
      ImGui::EndMenu();
    }
    ImGui::Separator();
    int picked = 0;
    for (const Layer *l : document_layers_flat(doc)) {
      picked += l->id == doc.active_layer || l->selected ? 1 : 0;
    }
    if (ImGui::Selectable("      Joint Patch on Both Layers", false,
                          picked == 2 ? ImGuiSelectableFlags_None : ImGuiSelectableFlags_Disabled))
    {
      operator_call(C, "mask.joint_add");
    }
    {
      const ImVec2 lo = ImGui::GetItemRectMin();
      ui_icon_centered(ImGui::GetWindowDrawList(), "patch", ImVec2(lo.x + h * 0.4f, lo.y + ImGui::GetItemRectSize().y * 0.5f),
                       std::round(ui_space(16.0f)), ImGui::GetColorU32(picked == 2 ? ImGuiCol_Text : ImGuiCol_TextDisabled));
    }
    if (ImGui::IsItemHovered(ImGuiHoveredFlags_DelayNormal | ImGuiHoveredFlags_AllowWhenDisabled)) {
      ImGui::SetTooltip(picked != 2 ? "Pick two layers that overlap (an upper and a lower arm)"
                                    : "Draw the two picked layers as one shape, with a crease that grows as they bend");
    }
    ImGui::Separator();
    {
      const std::vector<LayerMask> &clip = C.wm->mask_clipboard;
      const bool have = !clip.empty();
      const bool fits = have && layer_mask_fits(doc, layer, clip.front());
      if (ImGui::Selectable("      Paste Mask", false, fits ? ImGuiSelectableFlags_None : ImGuiSelectableFlags_Disabled)) {
        operator_call(C, "mask.paste", {{"layer", id}});
      }
      const ImVec2 lo = ImGui::GetItemRectMin();
      ui_icon_centered(ImGui::GetWindowDrawList(), "paste", ImVec2(lo.x + h * 0.4f, lo.y + ImGui::GetItemRectSize().y * 0.5f),
                       std::round(ui_space(14.0f)), ImGui::GetColorU32(fits ? ImGuiCol_Text : ImGuiCol_TextDisabled));
      if (ImGui::IsItemHovered(ImGuiHoveredFlags_DelayNormal | ImGuiHoveredFlags_AllowWhenDisabled)) {
        if (!have) {
          ImGui::SetTooltip("Copy a mask first, from the menu beside its name");
        }
        else if (!fits) {
          ImGui::SetTooltip(!layer_takes_shape_masks(layer)
                                ? "The copied Shape Mask can't go on %s (a raster layer)"
                                : "A Shape Mask can't mask with a raster layer (%s)",
                            layer.name.c_str());
        }
        else {
          const std::string what = mask_label(doc, clip.front());
          ImGui::SetTooltip("Paste the copied %s: %s", clip.front().kind == MaskKind::Alpha ? "Alpha Mask" : "Shape Mask",
                            what.empty() ? "nothing on it yet" : what.c_str());
        }
      }
    }
    ImGui::EndPopup();
  }
  ImGui::Spacing();

  enum class RowAction { None, Copy, Duplicate, Convert, Clip, First, Last, Delete };
  struct {
    int index = -1;
    RowAction action = RowAction::None;
  } row_action;
  int drag_from = -1, drag_to = -1;
  for (int i = 0; i < int(layer.masks.size()); i++) {
    const LayerMask m = layer.masks[size_t(i)];
    const OpArgs at{{"layer", id}, {"index", std::to_string(i)}};
    const auto with = [&](const char *key, const std::string &value) {
      OpArgs args = at;
      args[key] = value;
      return args;
    };
    /* Where the Alpha Masks start: they fade what the Shape Masks above leave, or with none, the whole layer. */
    if (m.kind == MaskKind::Alpha && (i == 0 || layer.masks[size_t(i - 1)].kind == MaskKind::Shape)) {
      ui_boxes_note(i > 0 ? "then, over what the Shape Masks leave" : "No Shape Masks: these fade the whole layer");
    }
    ImGui::PushID(i);
    /* A box as the other panels': its header the arrow, its kind, its name, View, its eye, menu and x, and the grip,
     * which drags the mask to another place among its kind. */
    bool expanded = m.show_expanded;
    ImRect room, last_rect;
    const std::string card_name = mask_card_name(m, i);
    if (!ui_card_begin("mask_card_" + std::to_string(i), card_name.c_str(), &expanded, &room, &last_rect,
                       MASK_PAYLOAD, &i, sizeof(int), "Drag to reorder"))
    {
      ImGui::PopID();
      continue;
    }
    if (expanded != m.show_expanded) {
      layer.masks[size_t(i)].show_expanded = expanded;
    }
    ImDrawList *dl = ImGui::GetWindowDrawList();
    ImGui::SetCursorScreenPos(ImVec2(room.Min.x, room.Min.y + std::round((room.GetHeight() - h) * 0.5f)));
    const float join = ui_space(UI_JOIN_GAP);
    const float menu_w = std::round(h * 0.8f);
    const float right_w = h * 2.0f + menu_w + join * 2.0f + 6.0f + h + 15.0f;
    const float title_w = std::max(40.0f, room.GetWidth() - right_w - h);
    const bool alpha = m.kind == MaskKind::Alpha;
    const bool clips = mask_card_is_clip(m);
    /* Its kind: a curve for a Shape Mask, a fade for an Alpha Mask; Clip to Layers has its own. */
    {
      const ImVec2 kind_at = ImGui::GetCursorScreenPos();
      ImGui::Dummy(ImVec2(h, h));
      ui_icon_centered(dl, clips ? "clip_to_layers" : alpha ? "mask_alpha" : "mask_shape", kind_at + ImVec2(h * 0.5f, h * 0.5f),
                       std::round(ui_space(16.0f)), ui_col(UiColor::ListIconQuiet));
      if (ImGui::IsItemHovered(ImGuiHoveredFlags_DelayNormal)) {
        ImGui::SetTooltip(clips   ? "Clip to Layers: shows only on its layers, each piece in that layer's place"
                          : alpha ? "Alpha Mask: fades this layer by its masking layers' alpha"
                                : "Shape Mask: cuts this layer by its masking layers' vector shapes");
      }
      ImGui::SameLine(0, 0);
    }
    /* Its name, edited in place as a modifier's is; empty, it reads "Mask 2" by its place. */
    const std::string phrase = size_t(i) < phrases.size() ? phrases[size_t(i)] : std::string();
    const std::string hint = clips ? std::string("Clip to Layers") : "Mask " + std::to_string(i + 1);
    ImGui::SetNextItemWidth(title_w);
    ui_input_text_hint("##name", hint.c_str(), &layer.masks[size_t(i)].name);
    if (ImGui::IsItemDeactivatedAfterEdit()) {
      C.undo->push("Rename Mask", doc);
    }
    if (ImGui::IsItemHovered(ImGuiHoveredFlags_DelayNormal) && !phrase.empty() && !ImGui::IsItemActive()) {
      ImGui::SetTooltip("%s", phrase.c_str());
    }
    /* Held to see the mask, its eye (in the viewport and renders at once) and the menu's arrow, joined in one row. */
    ImGui::SameLine(0, 4);
    {
      const ImVec2 view_at = ImGui::GetCursorScreenPos();
      ui_join_next(ImDrawFlags_RoundCornersLeft);
      ui_button("##card_view", h, h);
      if (ImGui::IsItemActive()) {
        C.wm->mask_preview = {layer.id, m.cuts == MaskCuts::Lines, i, ImGui::GetFrameCount()};
      }
      if (ImGui::IsItemHovered(ImGuiHoveredFlags_DelayNormal)) {
        ImGui::SetTooltip("Hold to see this mask in the viewport: white shows, black is hidden");
      }
      mask_view_mark(dl, view_at + ImVec2(h * 0.5f, h * 0.5f), h * 0.24f);
    }
    ImGui::SameLine(0, join);
    {
      const ImVec2 eye_at = ImGui::GetCursorScreenPos();
      ui_join_next(ImDrawFlags_RoundCornersNone);
      if (ui_button("##card_eye", h, h)) {
        const std::string on = m.enabled ? "0" : "1";
        OpArgs both = with("enabled", on);
        both["render"] = on;
        operator_call(C, "mask.set", both);
      }
      if (ImGui::IsItemHovered(ImGuiHoveredFlags_DelayNormal)) {
        ImGui::SetTooltip(m.enabled ? "Visible: the mask works. Click to turn it off"
                                    : "Hidden: the mask does nothing. Click to turn it on");
      }
      ui_icon_centered(dl, m.enabled ? "eye_open" : "eye_closed", eye_at + ImVec2(h * 0.5f, h * 0.5f),
                       std::round(ui_space(16.0f)), ui_col(UiColor::Text));
    }
    /* The card's menu, as the modifier headers have: Copy, Duplicate, Convert To, Move to First / Last (among its
     * kind), Delete. */
    ImGui::SameLine(0, join);
    const ImVec2 menu_at = ImGui::GetCursorScreenPos();
    ui_join_next(ImDrawFlags_RoundCornersRight);
    if (ui_button("##menu", menu_w, h)) {
      ImGui::OpenPopup("##row_menu");
    }
    ui_icon_centered(dl, "arrow_down", menu_at + ImVec2(menu_w * 0.5f, h * 0.5f), std::round(ui_space(12.0f)),
                     ui_col(UiColor::Text));
    if (ImGui::IsItemHovered(ImGuiHoveredFlags_DelayNormal)) {
      ImGui::SetTooltip("Copy, duplicate, convert, move or delete the mask");
    }
    if (ImGui::BeginPopup("##row_menu")) {
      int first_of_kind = i, last_of_kind = i;
      while (first_of_kind > 0 && layer.masks[size_t(first_of_kind - 1)].kind == m.kind) {
        first_of_kind--;
      }
      while (last_of_kind + 1 < int(layer.masks.size()) && layer.masks[size_t(last_of_kind + 1)].kind == m.kind) {
        last_of_kind++;
      }
      if (ImGui::MenuItem("Copy Mask")) {
        row_action = {i, RowAction::Copy};
      }
      if (ImGui::IsItemHovered(ImGuiHoveredFlags_DelayNormal)) {
        ImGui::SetTooltip("Copy this mask, to paste with Add Mask > Paste Mask");
      }
      /* (A layer has one Clip to Layers.) */
      if (!clips && ImGui::MenuItem("Duplicate")) {
        row_action = {i, RowAction::Duplicate};
      }
      LayerMask converted = m;
      converted.kind = alpha ? MaskKind::Shape : MaskKind::Alpha;
      const bool convert_ok = layer_mask_fits(doc, layer, converted);
      if (clips) {
        if (ImGui::MenuItem("Convert To Mask")) {
          row_action = {i, RowAction::Clip};
        }
        if (ImGui::IsItemHovered(ImGuiHoveredFlags_DelayNormal)) {
          ImGui::SetTooltip("A mask with every setting, drawn all in this layer's own place");
        }
      }
      else if (ImGui::MenuItem(alpha ? "Convert To Shape Mask" : "Convert To Alpha Mask", nullptr, false, convert_ok)) {
        row_action = {i, RowAction::Convert};
      }
      if (!clips && !convert_ok && ImGui::IsItemHovered(ImGuiHoveredFlags_AllowWhenDisabled)) {
        ImGui::SetTooltip(!layer_takes_shape_masks(layer)
                              ? "%s is a raster layer: it takes Alpha Masks only"
                              : "A raster layer masks in it: Shape Masks mask with vector layers only",
                          layer.name.c_str());
      }
      if (!clips) {
        const bool can = mask_card_can_follow(m);
        const bool another = std::any_of(layer.masks.begin(), layer.masks.end(), mask_card_is_clip);
        if (ImGui::MenuItem("Convert To Clip to Layers", nullptr, false, can && !another)) {
          row_action = {i, RowAction::Clip};
        }
        if (ImGui::IsItemHovered(ImGuiHoveredFlags_DelayNormal | ImGuiHoveredFlags_AllowWhenDisabled)) {
          ImGui::SetTooltip(another ? "This layer is clipped to layers already"
                            : can   ? "Draw each piece of this layer right after the masking layer it is on"
                                    : "For a mask that starts from Hide All and adds layers to it");
        }
      }
      if (ImGui::MenuItem("Move to First", nullptr, false, i > first_of_kind)) {
        row_action = {i, RowAction::First};
      }
      if (alpha && i == first_of_kind && i > 0 && ImGui::IsItemHovered(ImGuiHoveredFlags_AllowWhenDisabled)) {
        ImGui::SetTooltip("Alpha Masks apply after Shape Masks");
      }
      if (ImGui::MenuItem("Move to Last", nullptr, false, i < last_of_kind)) {
        row_action = {i, RowAction::Last};
      }
      if (!alpha && i == last_of_kind && i + 1 < int(layer.masks.size()) &&
          ImGui::IsItemHovered(ImGuiHoveredFlags_AllowWhenDisabled))
      {
        ImGui::SetTooltip("Shape Masks apply before Alpha Masks");
      }
      ImGui::Separator();
      if (ImGui::MenuItem("Delete")) {
        row_action = {i, RowAction::Delete};
      }
      ImGui::EndPopup();
    }
    /* Delete, one click away (as the modifier headers have it). */
    ImGui::SameLine(0, 2);
    const ImVec2 x_at = ImGui::GetCursorScreenPos();
    if (ImGui::InvisibleButton("##delete", ImVec2(h, h))) {
      row_action = {i, RowAction::Delete};
    }
    if (ImGui::IsItemHovered()) {
      dl->AddRectFilled(x_at, x_at + ImVec2(h, h), ImGui::GetColorU32(ImGuiCol_ButtonHovered), 3.0f);
    }
    {
      const ImVec2 xc(x_at.x + h * 0.5f, x_at.y + h * 0.5f);
      const float xs = h * 0.2f;
      dl->AddLine(ImVec2(xc.x - xs, xc.y - xs), ImVec2(xc.x + xs, xc.y + xs), COL_MOD_ICON, 1.5f);
      dl->AddLine(ImVec2(xc.x - xs, xc.y + xs), ImVec2(xc.x + xs, xc.y - xs), COL_MOD_ICON, 1.5f);
    }
    if (ImGui::IsItemHovered(ImGuiHoveredFlags_DelayNormal)) {
      ImGui::SetTooltip("Delete the mask");
    }
    ui_card_body();
    const float inner_w = ImGui::GetContentRegionAvail().x;

    /* Body: Start With, the steps (each + or - Shape, its layers, Invert and Shape), + Shape and
     * - Shape, Affects with View, then Line Ends, as the modifier panels group theirs. */
    if (scroll_to != 0 && (scroll_to == m.uid || scroll_to == uint64_t(i) + 1)) {
      ImGui::SetScrollHereY(0.0f);
      scroll_to = 0;
    }
    if (expanded && clips) {
      ImGui::PushStyleVar(ImGuiStyleVar_Alpha, style.Alpha * (m.enabled ? 1.0f : 0.5f));
      ImGui::PushItemWidth(-FLT_MIN);
      mask_clip_layers_body(C, layer, i, m, inner_w * 0.38f, h);
      ImGui::PopItemWidth();
      ImGui::PopStyleVar();
    }
    else if (expanded) {
      /* A row that's off in the viewport is kept, faded, until it's switched back on. */
      ImGui::PushStyleVar(ImGuiStyleVar_Alpha, style.Alpha * (m.enabled ? 1.0f : 0.5f));
      const float column = inner_w * 0.38f;
      ImGui::PushItemWidth(-FLT_MIN);
      /* Cut: what of this layer the mask masks, and on a Shape Mask how its lines end at the edge: Sliced (its pixels
       * cut), or Brush or Flat (ended as if drawn to there). An Alpha Mask fades the whole layer, and a raster layer has
       * no lines: no Cut. */
      const bool lines_cut = m.cuts != MaskCuts::Fills;
      if (!alpha && layer_takes_shape_masks(layer) &&
          ui_subpanel_begin("mask_" + std::to_string(i) + "_cut", "Cut", false))
      {
        /* Affects: what of this layer the card masks. */
        static const char *const CUTS_NAMES[] = {"All", "Fills", "Lines"};
        static const char *const CUTS_TIPS[] = {
            "All of this layer: its fills and its lines",
            "Only this layer's fills; its lines show as if the mask weren't there",
            "Only this layer's lines; its fills show unmasked"};
        const int cuts = int(m.cuts);
        modifier_row_label("Affects", column, "What the mask masks: all of it, only fills, or only lines");
        const std::string driven_cuts_path = "masks[" + std::to_string(i) + "].cuts";
        const int driven_cuts = ui_driver_field_begin(C, layer.id, driven_cuts_path, -1);
        const int cuts_clicked = segmented("##cuts", cuts, 3, CUTS_NAMES, CUTS_TIPS, shape_part_icon);
        if (cuts_clicked >= 0) {
          operator_call(C, "mask.set", with("cuts", mask_cuts_identifier(MaskCuts(cuts_clicked))));
        }
        ui_driver_field_end(C, layer.id, driven_cuts_path, -1, driven_cuts);
        /* Line Ends: Sliced is end_lines off; Brush and Flat end them, with their ends. Left out with Affects: Fills. */
        if (lines_cut) {
          static const char *const LINE_ENDS_NAMES[] = {"Sliced", "Brush", "Flat"};
          static const char *const LINE_ENDS_TIPS[] = {
              "The lines are cut at the edge, as the mask cuts the pixels",
              "The lines end at the edge, tapering as the brush's own ends do",
              "The lines end at the edge without tapering"};
          const int line_ends = !m.end_lines ? 0 : m.end_lines_flat ? 2 : 1;
          modifier_row_label("Line Ends", column, "How this layer's lines end where the edge cuts them");
          const std::string driven_end_path = "masks[" + std::to_string(i) + "].end_lines";
          const int driven_end = ui_driver_field_begin(C, layer.id, driven_end_path, -1);
          const int ends_clicked = segmented("##line_ends", line_ends, 3, LINE_ENDS_NAMES, LINE_ENDS_TIPS);
          if (ends_clicked >= 0 && ends_clicked != line_ends) {
            OpArgs args = with("end_lines", ends_clicked == 0 ? "0" : "1");
            if (ends_clicked > 0) {
              args["ends"] = ends_clicked == 2 ? "FLAT" : "BRUSH";
            }
            operator_call(C, "mask.set", args);
          }
          ui_driver_field_end(C, layer.id, driven_end_path, -1, driven_end);
        }
        /* Reach: how far Brush ends go past the edge, in line widths; animatable, with its key button. Only with Line
         * Ends: Brush. */
        if (lines_cut && m.end_lines && !m.end_lines_flat) {
          ImGui::BeginDisabled(false);
          const std::string reach_path = "masks[" + std::to_string(i) + "].reach";
          const int reach_state = fields_key_state(doc, layer, {reach_path});
          modifier_row_label("Reach", column,
                             "How far the lines go past the edge, in line widths");
          ImGui::BeginDisabled(false);
          ImGui::SetNextItemWidth(ImGui::GetContentRegionAvail().x - ui_key_button_width());
          const int reach_tint = ui_key_tint_push(reach_state);
          const int driven_reach = ui_driver_field_begin(C, layer.id, reach_path, -1);
          float reach = m.line_reach;
          if (ui_drag_float("##reach", &reach, 0.01f, -2.0f, 2.0f, "%.2f line widths",
                               ImGuiSliderFlags_AlwaysClamp))
          {
            /* Shown as it changes; one undo step when let go. */
            layer.masks[size_t(i)].line_reach = reach;
          }
          ui_driver_typed(C, layer.id, reach_path, -1);
          ui_driver_field_end(C, layer.id, reach_path, -1, driven_reach);
          ImGui::PopStyleColor(reach_tint);
          if (std::string value; ui_number_kept(layer.masks[size_t(i)].line_reach, &value)) {
            operator_call(C, "mask.set", with("reach", value));
          }
          if (ui_key_button("##reach_key", reach_state)) {
            operator_call(C, "anim.keyframe_toggle", {{"layer", id}, {"paths", reach_path}});
          }
          ImGui::EndDisabled();
          ui_flash_row(layer.id, reach_path);
          const int reach_pin = pin_state(layer, {reach_path}, reach_state);
          if (ui_pin_menu("##reach_pin", reach_pin)) {
            pin_toggle(C, layer.id, reach_path, reach_pin);
          }
          if (reach_pin == 1) {
            ui_pinned_row();
          }
          ImGui::EndDisabled();
        }
        ui_subpanel_end();
      }
      /* Masking Layers: a stack, as the Layers editor's, painted from the bottom up on Show All or Hide All. */
      if (ui_subpanel_begin("mask_" + std::to_string(i) + "_layers", "Masking Layers", true)) {
        /* What each row does here, from the base up: a row that changes nothing is dimmed and says why. */
        std::vector<const char *> notes(m.steps.size(), nullptr);
        std::vector<bool> dims(m.steps.size(), false);
        {
          bool nothing_yet = true;
          for (size_t k = 0; k < m.steps.size(); k++) {
            const MaskStep &s = m.steps[k];
            const MaskVerb verb = mask_step_verb(s);
            if (const char *problem = mask_group_problem(m, k)) {
              notes[k] = problem;
            }
            else if (verb == MaskVerb::KeepOnly && !s.group) {
              notes[k] = "Hides everything outside this layer. To intersect part of a shape, put this in a group";
            }
            else if (nothing_yet && verb == MaskVerb::Add && !s.invert && m.start_shown) {
              notes[k] = "Adds nothing: Show All already shows everything";
              dims[k] = true;
            }
            else if (nothing_yet && verb == MaskVerb::Remove && !m.start_shown) {
              notes[k] = "Removes nothing: Hide All already hides everything";
              dims[k] = true;
            }
            nothing_yet = nothing_yet && dims[k];
          }
          /* Show All or Hide All paints over everything below it. */
          for (size_t k = m.steps.size(); k-- > 1;) {
            if (m.steps[k].whole) {
              for (size_t below = 0; below < k; below++) {
                notes[below] = m.steps[k].mode == MaskMode::Add ? "Covered by the Show All above it" : "Covered by the Hide All above it";
                dims[below] = true;
              }
              break;
            }
          }
        }
        /* The list's own width and drawing, set once it is begun. */
        float list_w = 0.0f;
        ImDrawList *rows_dl = nullptr;
        /* Each row's shade, every other one lighter, counted down the list. */
        int stripe = 0;
        /* The rows as they're listed, for Shift's range. */
        std::vector<int> row_order;
        for (int si = int(m.steps.size()) - 1; si >= 0; si--) {
          row_order.push_back(si << 8);
          if (m.steps[size_t(si)].group && m.steps[size_t(si)].show_expanded) {
            for (int ci = int(m.steps[size_t(si)].children.size()) - 1; ci >= 0; ci--) {
              row_order.push_back((si << 8) | (ci + 1));
            }
          }
        }
        /* A row dragged that's one of several picked, in the stack, takes the others with it. */
        const auto moved_rows = [&](int step, int child) {
          const int row = (step << 8) | (child + 1);
          std::string rows;
          if (picked_rows.size() > 1 && child < 0 && std::find(picked_rows.begin(), picked_rows.end(), row) != picked_rows.end() &&
              std::all_of(picked_rows.begin(), picked_rows.end(), [](int r) { return (r & 0xff) == 0; }))
          {
            for (const int r : picked_rows) {
              rows += (rows.empty() ? "" : "|") + std::to_string(r);
            }
          }
          return rows;
        };
        const auto area_row = [&](const MaskStep &s, int si, int ci) {
          ImGui::PushID(si * 1024 + ci + 1);
          const float indent = ci >= 0 ? h * 1.2f : 0.0f;
          const ImVec2 row_at = ImGui::GetCursorScreenPos();
          const int this_row = (si << 8) | (ci + 1);
          const bool active_here = area.card == i && area.step == si && area.child == ci;
          const bool picked_here = area.card == i && std::find(picked_rows.begin(), picked_rows.end(), this_row) != picked_rows.end();
          /* Its shade, under its note too (a row that changes nothing says why under it). */
          const char *note = ci < 0 ? notes[size_t(si)] : nullptr;
          const float note_x = row_at.x + h * 2.1f;
          const float note_w = std::max(h, row_at.x + list_w - note_x - 4.0f);
          const float note_h = note ? ImGui::CalcTextSize(note, nullptr, false, note_w).y + style.FramePadding.y * 2.0f : 0.0f;
          rows_dl->AddRectFilled(row_at, row_at + ImVec2(list_w, h + note_h), stripe++ % 2 == 0 ? COL_LIST_BG : COL_LIST_ALT);
          ImGui::SetNextItemAllowOverlap();
          ImGui::PushStyleColor(ImGuiCol_Header, 0u);
          ImGui::PushStyleColor(ImGuiCol_HeaderHovered, 0u);
          ImGui::PushStyleColor(ImGuiCol_HeaderActive, 0u);
          const bool released = ImGui::Selectable("##row", picked_here,
                                                  int(ImGuiSelectableFlags_AllowOverlap) | int(ImGuiSelectableFlags_NoPadWithHalfSpacing),
                                                  ImVec2(list_w, h));
          ImGui::PopStyleColor(3);
          const bool row_hovered = ImGui::IsItemHovered();
          /* As the Layers editor's rows: Shift picks from the active one to here and it stays active, Ctrl adds or takes
           * out this one, and a plain press picks just this one. */
          if (ImGui::IsItemClicked(ImGuiMouseButton_Left)) {
            const ImGuiIO &io = ImGui::GetIO();
            if (io.KeyShift && !io.KeyCtrl && area.card == i && area.step >= 0) {
              const int active = (area.step << 8) | (area.child + 1);
              const size_t a = size_t(std::find(row_order.begin(), row_order.end(), active) - row_order.begin());
              const size_t b = size_t(std::find(row_order.begin(), row_order.end(), this_row) - row_order.begin());
              if (a < row_order.size() && b < row_order.size()) {
                picked_rows.assign(row_order.begin() + std::ptrdiff_t(std::min(a, b)), row_order.begin() + std::ptrdiff_t(std::max(a, b) + 1));
              }
            }
            else if (io.KeyCtrl && area.card == i && picked_here) {
              std::erase(picked_rows, this_row);
              if (active_here && !picked_rows.empty()) {
                area = {layer.id, i, picked_rows.back() >> 8, (picked_rows.back() & 0xff) - 1};
              }
              else if (active_here) {
                /* The only one picked: it stays. */
                picked_rows.push_back(this_row);
              }
            }
            else if (io.KeyCtrl && area.card == i && area.step >= 0) {
              picked_rows.push_back(this_row);
              area = {layer.id, i, si, ci};
            }
            else if (picked_here) {
              narrow_row = this_row;
              area = {layer.id, i, si, ci};
            }
            else {
              picked_rows = {this_row};
              area = {layer.id, i, si, ci};
            }
          }
          if (released && narrow_row == this_row && area.card == i) {
            const ImGuiIO &io = ImGui::GetIO();
            if (io.MouseDragMaxDistanceSqr[0] <= io.MouseDragThreshold * io.MouseDragThreshold) {
              picked_rows = {this_row};
            }
            narrow_row = -1;
          }
          if (ImGui::BeginDragDropSource()) {
            const int moved[3] = {i, si, ci};
            ImGui::SetDragDropPayload("OANIM_MASK_AREA", moved, sizeof(moved));
            ImGui::TextUnformatted(picked_here && picked_rows.size() > 1 ? "Masking areas"
                                   : s.group                             ? s.name.c_str()
                                                                         : "Masking area");
            ImGui::EndDragDropSource();
          }
          if (ImGui::BeginDragDropTarget()) {
            const float top_y = ImGui::GetItemRectMin().y, bottom_y = ImGui::GetItemRectMax().y;
            const float y = ImGui::GetIO().MousePos.y;
            const bool onto = s.group && ci < 0 && y > top_y + h * 0.25f && y < bottom_y - h * 0.25f;
            const bool upper = y < (top_y + bottom_y) * 0.5f;
            ImDrawList *wdl = ImGui::GetWindowDrawList();
            if (onto) {
              wdl->AddRect(ImGui::GetItemRectMin(), ImGui::GetItemRectMax(), UI_DROP_LINE_COLOR, 3.0f, 0, 2.0f);
            }
            else {
              const float line_y = upper ? top_y : bottom_y;
              wdl->AddLine(ImVec2(row_at.x + indent, line_y), ImVec2(row_at.x + list_w, line_y), UI_DROP_LINE_COLOR, 2.0f);
            }
            if (const ImGuiPayload *payload = ImGui::AcceptDragDropPayload("OANIM_MASK_AREA", ImGuiDragDropFlags_AcceptNoDrawDefaultRect)) {
              const int *moved = static_cast<const int *>(payload->Data);
              if (moved[0] == i) {
                /* The list runs top to bottom, the steps bottom to top. */
                area_drop = {{"layer", id}, {"index", std::to_string(i)}, {"step", std::to_string(moved[1])}};
                if (moved[2] >= 0) {
                  area_drop["child"] = std::to_string(moved[2]);
                }
                if (const std::string rows = moved_rows(moved[1], moved[2]); !rows.empty()) {
                  area_drop["rows"] = rows;
                }
                if (onto) {
                  area_drop["group"] = std::to_string(si);
                  area_drop["to"] = std::to_string(s.children.size());
                }
                else if (ci >= 0) {
                  area_drop["group"] = std::to_string(si);
                  area_drop["to"] = std::to_string(upper ? ci + 1 : ci);
                }
                else {
                  area_drop["to"] = std::to_string(upper ? si + 1 : si);
                }
              }
            }
            ImGui::EndDragDropTarget();
          }
          if (picked_here) {
            rows_dl->AddRectFilled(row_at, row_at + ImVec2(list_w, h), active_here ? COL_LIST_ACTIVE : COL_LIST_PICKED);
          }
          else if (row_hovered) {
            rows_dl->AddRectFilled(row_at, row_at + ImVec2(list_w, h), COL_LIST_HOVER);
          }
          const bool dimmed = ci < 0 && dims[size_t(si)];
          /* On a picked row the names take the colours made for its Accent fill. */
          const ImU32 off_col = picked_here ? ui_col(picked_row_text(active_here, true))
                                            : ImGui::GetColorU32(ImGuiCol_TextDisabled);
          const ImU32 text_col = dimmed        ? off_col
                                 : picked_here ? ui_col(picked_row_text(active_here, false))
                                               : ImGui::GetColorU32(ImGuiCol_Text);
          float x = row_at.x + indent + 2.0f;
          if (s.group) {
            /* A rounded arrow folds the group. */
            ImGui::SetCursorScreenPos(ImVec2(x, row_at.y));
            if (ImGui::InvisibleButton("##fold", ImVec2(h * 0.8f, h))) {
              layer.masks[size_t(i)].steps[size_t(si)].show_expanded = !s.show_expanded;
            }
            ui_icon_centered(rows_dl, s.show_expanded ? "arrow_down" : "arrow_right", ImVec2(x + h * 0.4f, row_at.y + h * 0.5f),
                             std::round(ui_space(12.0f)), ui_col(UiColor::DropdownArrow));
          }
          x += h * 0.85f;
          /* Its +, - or Intersect: clicking goes on to the next. */
          ImGui::SetCursorScreenPos(ImVec2(x, row_at.y));
          const MaskVerb verb = mask_step_verb(s);
          if (ImGui::InvisibleButton("##verb", ImVec2(h, h))) {
            OpArgs args = at;
            args["step"] = std::to_string(si);
            if (ci >= 0) {
              args["child"] = std::to_string(ci);
            }
            args["verb"] = mask_verb_identifier(MaskVerb((int(verb) + 1) % (s.whole ? 2 : 3)));
            operator_call(C, "mask.set", args);
          }
          if (ImGui::IsItemHovered(ImGuiHoveredFlags_DelayNormal)) {
            if (s.whole) {
              ImGui::SetTooltip("%s\nClick to swap Show All and Hide All", s.mode == MaskMode::Add ? "Paints the whole canvas white" : "Paints the whole canvas black");
            }
            else {
              ImGui::SetTooltip("%s\nClick for the next one", MASK_VERB_TIPS[int(verb)]);
            }
          }
          if (s.whole) {
            mask_paint_icon(rows_dl, ImVec2(x + h * 0.5f, row_at.y + h * 0.5f), h * 0.24f, s.mode == MaskMode::Add,
                            ui_col(mask_row_icon_color(picked_here, active_here, false, UiColor::IconRowDim)));
          }
          else {
            mask_verb_icon(rows_dl, ImVec2(x + h * 0.5f, row_at.y + h * 0.5f), h * 0.3f, int(verb), 0);
          }
          x += h + 4.0f;
          std::string label = s.whole ? std::string(s.mode == MaskMode::Add ? "Show All" : "Hide All") : s.name;
          if (!s.group && label.empty()) {
            for (const uint64_t l : s.layers) {
              const Layer *source = layer_find(doc, l);
              label += (label.empty() ? "" : ", ") + (source ? source->name : std::string("(missing)"));
            }
          }
          label += s.invert && verb == MaskVerb::Add ? " (outside)" : "";
          if (s.group) {
            /* A folder, as the Layers editor's. */
            const ImU32 folder = ui_col(UiColor::ListIconQuiet);
            const float fy = row_at.y + h * 0.5f, fw = h * 0.36f, fh = h * 0.24f;
            rows_dl->AddRectFilled(ImVec2(x, fy - fh), ImVec2(x + fw * 0.9f, fy), folder, 1.0f);
            rows_dl->AddRectFilled(ImVec2(x, fy - fh * 0.6f), ImVec2(x + fw * 2.0f, fy + fh), folder, 1.5f);
            x += fw * 2.0f + 5.0f;
          }
          /* At the right end its eye and, left of it, its link: unlinked (new rows), the eye is the row's own, open
           * masking and shut masking nothing; linked, the eye is greyed and follows its layer's own eye, masking only
           * while the layer is shown. A group has the eye only; Show All and Hide All neither. */
          float right = row_at.x + list_w - 6.0f;
          bool masking_now = !s.muted;
          if (!s.whole) {
            const float eye = std::round(ui_space(16.0f));
            const bool linked = !s.group && !s.hidden_masks;
            OpArgs args = at;
            args["step"] = std::to_string(si);
            if (ci >= 0) {
              args["child"] = std::to_string(ci);
            }
            /* Linked: what its layers' eyes (and the groups and switches around them) say now. */
            bool layer_shown = true;
            if (linked) {
              for (const uint64_t l : s.layers) {
                for (const Layer *up = layer_find(doc, l); up; up = layer_parent(doc, up->id)) {
                  if (!up->visible || up->switched_out) {
                    layer_shown = false;
                    break;
                  }
                }
              }
              masking_now = layer_shown;
            }
            const ImVec2 eye_c(std::round(right - h * 0.5f), row_at.y + h * 0.5f);
            ImGui::SetCursorScreenPos(ImVec2(eye_c.x - h * 0.5f, row_at.y));
            ImGui::BeginDisabled(linked);
            if (ImGui::InvisibleButton("##eye", ImVec2(h, h))) {
              args["muted"] = s.muted ? "0" : "1";
              operator_call(C, "mask.set", args);
              args.erase("muted");
            }
            ImGui::EndDisabled();
            const bool eye_hovered = ImGui::IsItemHovered() && !linked;
            if (ImGui::IsItemHovered(ImGuiHoveredFlags_DelayNormal | ImGuiHoveredFlags_AllowWhenDisabled)) {
              const std::string layer_names = mask_step_layer_names(doc, s);
              if (linked) {
                ImGui::SetTooltip(layer_shown ? "%s is shown, so this masks (linked to its eye)"
                                              : "%s is hidden, so this masks nothing (linked to its eye)",
                                  layer_names.c_str());
              }
              else {
                ImGui::SetTooltip(s.muted ? "Masks nothing. Click to have it mask" : "Masks. Click to have it mask nothing");
              }
            }
            const ImU32 eye_col =
                eye_hovered && !linked ? ui_col(UiColor::IconRowHover)
                : linked ? ui_col(mask_row_icon_color(picked_here, active_here, false, UiColor::IconRowLinked))
                         : ui_col(mask_row_icon_color(picked_here, active_here, masking_now,
                                                      masking_now ? UiColor::ListIconQuiet : UiColor::ListIconFaint));
            ui_icon_centered(rows_dl, (linked ? layer_shown : !s.muted) ? "eye_open" : "eye_closed", eye_c, eye, eye_col);
            right -= h;
            if (!s.group) {
              const ImVec2 link_c(std::round(right - h * 0.4f), row_at.y + h * 0.5f);
              ImGui::SetCursorScreenPos(ImVec2(link_c.x - h * 0.4f, row_at.y));
              if (ImGui::InvisibleButton("##link", ImVec2(h * 0.8f, h))) {
                args["hidden_masks"] = linked ? "1" : "0";
                if (!linked) {
                  /* Linked, its own eye no longer says: the layer's does. */
                  args["muted"] = "0";
                }
                operator_call(C, "mask.set", args);
              }
              const bool link_hovered = ImGui::IsItemHovered();
              if (ImGui::IsItemHovered(ImGuiHoveredFlags_DelayNormal)) {
                const std::string layer_names = mask_step_layer_names(doc, s);
                ImGui::SetTooltip(linked ? "Linked to %s's eye: masks while the layer is shown. Click to unlink"
                                         : "Link to %s's eye: mask only while the layer is shown",
                                  layer_names.c_str());
              }
              const ImU32 link_col =
                  link_hovered ? ui_col(UiColor::IconRowHover)
                               : ui_col(mask_row_icon_color(picked_here, active_here, linked,
                                                            linked ? UiColor::AccentShown : UiColor::IconRowLinked));
              ui_icon_centered(rows_dl, "chain", link_c, std::round(ui_space(14.0f)), link_col);
              right -= h * 0.8f;
            }
          }
          rows_dl->AddText(ImVec2(x, row_at.y + style.FramePadding.y),
                           masking_now ? text_col : off_col, label.c_str());
          if (s.global != 0) {
            const std::string count = std::to_string(mask_area_users(doc, s.global));
            right -= ImGui::CalcTextSize(count.c_str()).x;
            rows_dl->AddText(ImVec2(right, row_at.y + style.FramePadding.y), ui_col(UiColor::AffectedCount), count.c_str());
            right -= h * 0.8f;
            rows_dl->AddCircle(ImVec2(right + h * 0.2f, row_at.y + h * 0.5f), h * 0.14f, ui_col(UiColor::AffectedCount), 0, 1.3f);
            rows_dl->AddCircle(ImVec2(right + h * 0.42f, row_at.y + h * 0.5f), h * 0.14f, ui_col(UiColor::AffectedCount), 0, 1.3f);
          }
          if (!s.group && mask_step_outline_layer(doc, s)) {
            right -= h * 0.7f;
            rows_dl->AddText(ImVec2(right, row_at.y + style.FramePadding.y), ui_col(UiColor::PropertiesNote), "!");
          }
          /* X or Delete over it deletes it (mask.area_delete_hovered). */
          if (ImGui::IsWindowHovered(ImGuiHoveredFlags_AllowWhenBlockedByActiveItem) &&
              ImGui::IsMouseHoveringRect(row_at, row_at + ImVec2(list_w, h)))
          {
            C.wm->mask_area_hover = {layer.id, i, si, ci};
          }
          /* Right-click, anywhere on the row: what to turn it into, and Delete. */
          if (ImGui::IsWindowHovered(ImGuiHoveredFlags_AllowWhenBlockedByActiveItem) &&
              ImGui::IsMouseHoveringRect(row_at, row_at + ImVec2(list_w, h)) && ImGui::IsMouseClicked(ImGuiMouseButton_Right))
          {
            /* On one of the picked, for all of them; else just this one. */
            if (!picked_here || area.card != i) {
              picked_rows = {this_row};
              area = {layer.id, i, si, ci};
            }
            ImGui::OpenPopup("##area_row_menu");
          }
          if (ImGui::BeginPopup("##area_row_menu")) {
            std::string row_list;
            bool in_stack = true;
            for (const int row : picked_rows) {
              row_list += (row_list.empty() ? "" : "|") + std::to_string(row);
              in_stack = in_stack && (row & 0xff) == 0 && (row >> 8) < int(m.steps.size()) && !m.steps[size_t(row >> 8)].group;
            }
            OpArgs args = at;
            args["rows"] = row_list;
            if (ImGui::BeginMenu("Convert To")) {
              static const char *const VERB_NAMES[] = {"Add", "Subtract", "Intersect"};
              static const char *const WHOLE_NAMES[] = {"Show All", "Hide All"};
              for (int k = 0; k < (s.whole ? 2 : 3); k++) {
                if (ImGui::MenuItem((s.whole ? WHOLE_NAMES : VERB_NAMES)[k], nullptr, int(verb) == k) &&
                    (int(verb) != k || picked_rows.size() > 1))
                {
                  OpArgs convert = args;
                  convert["verb"] = mask_verb_identifier(MaskVerb(k));
                  operator_call(C, "mask.areas_set", convert);
                }
              }
              ImGui::EndMenu();
            }
            if (ImGui::MenuItem("Duplicate", "Shift D")) {
              operator_call(C, "mask.areas_duplicate", args);
            }
            if (ImGui::IsItemHovered(ImGuiHoveredFlags_DelayNormal)) {
              ImGui::SetTooltip(s.group ? "A copy of this group and what's in it, just above it"
                                        : "A copy of this masking layer with its settings, just above it");
            }
            if (ImGui::MenuItem("Join as Group", "Ctrl G", false, in_stack)) {
              operator_call(C, "mask.areas_group", args);
            }
            if (!in_stack && ImGui::IsItemHovered(ImGuiHoveredFlags_AllowWhenDisabled)) {
              ImGui::SetTooltip("Groups can't go inside groups: pick areas not in a group");
            }
            ImGui::Separator();
            if (ImGui::MenuItem("Delete", "X")) {
              operator_call(C, "mask.areas_delete", args);
            }
            if (ImGui::IsItemHovered(ImGuiHoveredFlags_DelayNormal)) {
              ImGui::SetTooltip(ci < 0 && m.steps.size() == 1 ? "Delete this masking layer, and the mask with it: it's the last one"
                                : s.group                        ? "Delete this group and what's in it"
                                                                 : "Delete this masking layer (the layer itself stays)");
            }
            ImGui::EndPopup();
          }
          if (note) {
            rows_dl->AddText(ImGui::GetFont(), ImGui::GetFontSize(), ImVec2(note_x, row_at.y + h + style.FramePadding.y),
                        ui_col(UiColor::PropertiesNote), note, nullptr, note_w);
          }
          /* The next row right under it, as the Layers editor's. */
          ImGui::SetCursorScreenPos(ImVec2(row_at.x, row_at.y + h + note_h));
          ImGui::PopID();
        };
        /* The list as tall as its rows, up to the height its grip gives it (four rows to start), then scrolled, with a row
         * to spare past the last so the grip never covers it; never shorter than the buttons beside it (+ and -, the
         * menu, View). */
        const float side_gap = std::round(ui_space(6.0f));
        const float column_h = h * 2.0f + side_gap;
        const float list_outer_w = std::max(h * 4.0f, ImGui::GetContentRegionAvail().x - h - side_gap);
        /* The base row and one to spare. */
        float content_h = h * 2.0f;
        for (const int row : row_order) {
          content_h += h;
          if ((row & 0xff) == 0 && notes[size_t(row >> 8)]) {
            const float note_w = std::max(h, list_outer_w - h * 2.1f - 4.0f);
            content_h += ImGui::CalcTextSize(notes[size_t(row >> 8)], nullptr, false, note_w).y + style.FramePadding.y * 2.0f;
          }
        }
        /* Until its grip is dragged (0), as tall as its rows up to four; dragged, the height it was given, its rows or
         * not (empty ones striped on below them). */
        static std::map<std::pair<uint64_t, int>, float> list_heights;
        float &chosen_h = list_heights[{layer.id, i}];
        const float max_h = chosen_h > 0.0f ? chosen_h : std::max(h * 5.0f, column_h);
        const bool scrolls = content_h > max_h + 0.5f;
        const float shown_h = std::round(scrolls || chosen_h > 0.0f ? max_h : std::max(content_h, column_h));
        const ImVec2 list_min = ImGui::GetCursorScreenPos();
        ImGui::PushStyleColor(ImGuiCol_ChildBg, COL_LIST_BG);
        ImGui::BeginChild("##areas", ImVec2(list_outer_w, shown_h), ImGuiChildFlags_None,
                          scrolls ? ImGuiWindowFlags_None : ImGuiWindowFlags_NoScrollbar | ImGuiWindowFlags_NoScrollWithMouse);
        ImGui::PopStyleColor();
        rows_dl = ImGui::GetWindowDrawList();
        list_w = ImGui::GetContentRegionAvail().x;
        for (int si = int(m.steps.size()) - 1; si >= 0; si--) {
          const MaskStep &s = m.steps[size_t(si)];
          area_row(s, si, -1);
          if (s.group && s.show_expanded) {
            for (int ci = int(s.children.size()) - 1; ci >= 0; ci--) {
              area_row(s.children[size_t(ci)], si, ci);
            }
          }
        }
        /* The base: Show All or Hide All, always at the bottom. */
        {
          const ImVec2 base_at = ImGui::GetCursorScreenPos();
          rows_dl->AddRectFilled(base_at, base_at + ImVec2(list_w, h), stripe++ % 2 == 0 ? COL_LIST_BG : COL_LIST_ALT);
          ImGui::PushStyleColor(ImGuiCol_Header, 0u);
          ImGui::PushStyleColor(ImGuiCol_HeaderHovered, 0u);
          ImGui::PushStyleColor(ImGuiCol_HeaderActive, 0u);
          if (ImGui::Selectable("##base", area.card == i && area.step == -1,
                                int(ImGuiSelectableFlags_NoPadWithHalfSpacing) | int(ImGuiSelectableFlags_AllowOverlap),
                                ImVec2(list_w, h)))
          {
            area = {layer.id, i, -1, -1};
            picked_rows.clear();
          }
          ImGui::PopStyleColor(3);
          if (area.card == i && area.step == -1) {
            rows_dl->AddRectFilled(base_at, base_at + ImVec2(list_w, h), COL_LIST_ACTIVE);
          }
          else if (ImGui::IsItemHovered()) {
            rows_dl->AddRectFilled(base_at, base_at + ImVec2(list_w, h), COL_LIST_HOVER);
          }
          if (ImGui::BeginDragDropTarget()) {
            ImGui::GetWindowDrawList()->AddLine(ImVec2(base_at.x, base_at.y), ImVec2(base_at.x + list_w, base_at.y),
                                                UI_DROP_LINE_COLOR, 2.0f);
            if (const ImGuiPayload *payload = ImGui::AcceptDragDropPayload("OANIM_MASK_AREA", ImGuiDragDropFlags_AcceptNoDrawDefaultRect)) {
              const int *moved = static_cast<const int *>(payload->Data);
              if (moved[0] == i) {
                area_drop = {{"layer", id}, {"index", std::to_string(i)}, {"step", std::to_string(moved[1])}, {"to", "0"}};
                if (moved[2] >= 0) {
                  area_drop["child"] = std::to_string(moved[2]);
                }
                if (const std::string rows = moved_rows(moved[1], moved[2]); !rows.empty()) {
                  area_drop["rows"] = rows;
                }
              }
            }
            ImGui::EndDragDropTarget();
          }
          if (ImGui::IsItemHovered(ImGuiHoveredFlags_DelayNormal)) {
            ImGui::SetTooltip("What the areas above paint on. Right-click to change it");
          }
          if (ImGui::IsItemHovered() && ImGui::IsMouseClicked(ImGuiMouseButton_Right)) {
            ImGui::OpenPopup("##base_menu");
          }
          if (ImGui::BeginPopup("##base_menu")) {
            if (ImGui::BeginMenu("Convert To")) {
              if (ImGui::MenuItem("Show All", nullptr, m.start_shown) && !m.start_shown) {
                operator_call(C, "mask.set", with("start", "EVERYTHING"));
              }
              if (ImGui::MenuItem("Hide All", nullptr, !m.start_shown) && m.start_shown) {
                operator_call(C, "mask.set", with("start", "NOTHING"));
              }
              ImGui::EndMenu();
            }
            ImGui::EndPopup();
          }
          mask_paint_icon(rows_dl, ImVec2(base_at.x + h * 1.35f, base_at.y + h * 0.5f), h * 0.24f, m.start_shown,
                          ui_col(UiColor::IconRowDim));
          rows_dl->AddText(ImVec2(base_at.x + h * 1.9f, base_at.y + style.FramePadding.y), ImGui::GetColorU32(ImGuiCol_TextDisabled),
                      m.start_shown ? "Show All" : "Hide All");
        }
        /* Empty rows striped on to the list's bottom (it reaches the View button beside it at least). */
        {
          const ImVec2 rest_at = ImGui::GetCursorScreenPos();
          const float list_bottom = ImGui::GetCurrentWindow()->Rect().Max.y;
          for (float y = rest_at.y; y < list_bottom; y += h) {
            rows_dl->AddRectFilled(ImVec2(rest_at.x, y), ImVec2(rest_at.x + list_w, y + h),
                                   stripe++ % 2 == 0 ? COL_LIST_BG : COL_LIST_ALT);
          }
        }
        if (scrolls) {
          ImGui::Dummy(ImVec2(list_w, h));
        }
        else {
          ImGui::Dummy(ImVec2(0.0f, 0.0f));
        }
        /* The grip, centred on the list's bottom edge whatever its scroll: dragged, the list's height. */
        {
          ImGuiWindow *list_window = ImGui::GetCurrentWindow();
          const ImRect inner = list_window->InnerRect;
          const float dot = std::max(1.0f, std::round(ui_space(2.0f))), pitch = dot * 2.0f;
          const float grip_w = pitch * 3.0f + dot, grip_h = pitch + dot;
          const ImVec2 grip_min(std::round((inner.Min.x + inner.Max.x - grip_w) * 0.5f),
                                std::round(list_window->Rect().Max.y - ui_space(8.0f) - grip_h));
          const ImVec2 hit_pad(std::round(ui_space(6.0f)), std::round(ui_space(4.0f)));
          ImGui::SetCursorScreenPos(grip_min - hit_pad);
          ImGui::InvisibleButton("##grip", ImVec2(grip_w, grip_h) + hit_pad * 2.0f);
          static float drag_from_h = 0.0f;
          if (ImGui::IsItemActivated()) {
            drag_from_h = shown_h;
          }
          if (ImGui::IsItemActive()) {
            chosen_h = std::clamp(drag_from_h + ImGui::GetMouseDragDelta(ImGuiMouseButton_Left, 0.0f).y, column_h,
                                  std::max(column_h, h * 40.0f));
          }
          if (ImGui::IsItemHovered() || ImGui::IsItemActive()) {
            ImGui::SetMouseCursor(ImGuiMouseCursor_ResizeNS);
          }
          for (int gx = 0; gx < 4; gx++) {
            for (int gy = 0; gy < 2; gy++) {
              const ImVec2 d(grip_min.x + float(gx) * pitch, grip_min.y + float(gy) * pitch);
              rows_dl->AddRectFilled(d, d + ImVec2(dot, dot), ui_col(UiColor::TextNote), dot * 0.5f);
            }
          }
        }
        ImGui::EndChild();
        /* Beside it: + (its menu adds a masking layer, a group, Show All or Hide All), then View. */
        {
          const float sx = list_min.x + list_outer_w + side_gap;
          float y = list_min.y;
          ImDrawList *side_dl = ImGui::GetWindowDrawList();
          const ImU32 mark = ui_col(UiColor::Text);
          const float arm = std::round(h * 0.24f), thick = std::max(1.5f, ui_space(1.6f));
          ImGui::SetCursorScreenPos(ImVec2(sx, y));
          if (ui_button("##area_add", h, h)) {
            ImGui::OpenPopup("##area_menu");
          }
          if (ImGui::IsItemHovered(ImGuiHoveredFlags_DelayNormal)) {
            ImGui::SetTooltip("Add a masking layer, group, Show All or Hide All");
          }
          const ImVec2 pc(sx + h * 0.5f, y + h * 0.5f);
          side_dl->AddLine(ImVec2(pc.x - arm, pc.y), ImVec2(pc.x + arm, pc.y), mark, thick);
          side_dl->AddLine(ImVec2(pc.x, pc.y - arm), ImVec2(pc.x, pc.y + arm), mark, thick);
          y += h + side_gap;
          /* View: held, the viewport shows this mask in black and white as far as the picked masking layer. */
          ImGui::SetCursorScreenPos(ImVec2(sx, y));
          const bool area_picked = area.card == i && area.step >= 0 && area.step < int(m.steps.size());
          ImGui::BeginDisabled(!area_picked);
          ui_button("##area_view", h, h);
          if (ImGui::IsItemActive() && area_picked) {
            const MaskStep &st = m.steps[size_t(area.step)];
            const int order = (area.step << 8) | (st.group && area.child < 0 ? 0xff : area.child + 1);
            C.wm->mask_preview = {layer.id, m.cuts == MaskCuts::Lines, i, ImGui::GetFrameCount(), order};
          }
          ImGui::EndDisabled();
          if (ImGui::IsItemHovered(ImGuiHoveredFlags_DelayNormal | ImGuiHoveredFlags_AllowWhenDisabled)) {
            ImGui::SetTooltip(area_picked ? "Hold to see this mask up to the picked masking layer"
                                          : "Pick a masking layer, then hold to see this mask as far as it");
          }
          mask_view_mark(side_dl, ImVec2(sx + h * 0.5f, y + h * 0.5f), h * 0.24f);
          y += h;
          ImGui::SetCursorScreenPos(ImVec2(list_min.x, std::max(list_min.y + shown_h, y)));
          ImGui::Dummy(ImVec2(0.0f, 0.0f));
        }
        if (ImGui::BeginPopup("##area_menu")) {
          ui_popup_is_menu();
          const bool here = area.card == i && area.step >= 0 && area.step < int(m.steps.size());
          const int into = here && m.steps[size_t(area.step)].group ? area.step : -1;
          static const char *const ADD_AREA[] = {"      Add Area...", "      Subtract Area...", "      Intersect Area..."};
          static const char *const ADD_AREA_TIPS[] = {"Paint another layer's shape white, then click it",
                                                      "Paint another layer's shape black, then click it",
                                                      "Keep only what's inside another layer's shape, then click it"};
          for (int k = 0; k < 3; k++) {
            if (ImGui::Selectable(ADD_AREA[k])) {
              OpArgs pick = at;
              pick["verb"] = mask_verb_identifier(MaskVerb(k));
              if (into >= 0) {
                pick["group"] = std::to_string(into);
              }
              operator_call(C, "mask.pick", pick);
            }
            const ImVec2 lo = ImGui::GetItemRectMin();
            mask_verb_icon(ImGui::GetWindowDrawList(), ImVec2(lo.x + h * 0.4f, lo.y + ImGui::GetItemRectSize().y * 0.5f),
                           h * 0.24f, k, 0);
            if (ImGui::IsItemHovered(ImGuiHoveredFlags_DelayNormal)) {
              ImGui::SetTooltip("%s", ADD_AREA_TIPS[k]);
            }
          }
          ImGui::Separator();
          if (ImGui::Selectable("      Group")) {
            operator_call(C, "mask.group", at);
            area = {layer.id, i, int(m.steps.size()), -1};
          }
          {
            const ImVec2 lo = ImGui::GetItemRectMin();
            ui_icon_centered(ImGui::GetWindowDrawList(), "layer_group",
                             ImVec2(lo.x + h * 0.4f, lo.y + ImGui::GetItemRectSize().y * 0.5f), std::round(ui_space(14.0f)),
                             ui_col(UiColor::ListIconQuiet));
          }
          if (ImGui::IsItemHovered(ImGuiHoveredFlags_DelayNormal)) {
            ImGui::SetTooltip("A group of masking layers, combined and then used as one");
          }
          for (int k = 0; k < 2; k++) {
            if (ImGui::Selectable(k == 0 ? "      Show All" : "      Hide All")) {
              OpArgs add_all{{"layer", id}, {"card", std::to_string(i)}, {"whole", k == 0 ? "SHOW" : "HIDE"}};
              if (into >= 0) {
                add_all["group"] = std::to_string(into);
              }
              operator_call(C, "mask.add", add_all);
            }
            if (ImGui::IsItemHovered(ImGuiHoveredFlags_DelayNormal)) {
              ImGui::SetTooltip(k == 0 ? "Show everything, over the rows under it" : "Hide everything, over the rows under it");
            }
            const ImVec2 lo = ImGui::GetItemRectMin();
            mask_paint_icon(ImGui::GetWindowDrawList(), ImVec2(lo.x + h * 0.4f, lo.y + ImGui::GetItemRectSize().y * 0.5f),
                            h * 0.22f, k == 0, ui_col(UiColor::IconRowDim));
          }
          ImGui::EndPopup();
        }
        ui_subpanel_end();
      }
      mask_layer_panel(C, layer, i, area, column);
      ImGui::PopItemWidth();
      ImGui::PopStyleVar();
    }
    /* Hovering the card outlines its layers in the viewport, and rings the card. */
    const bool box_hovered = ImGui::IsMouseHoveringRect(last_rect.Min, last_rect.Max) &&
                             ImGui::IsWindowHovered(ImGuiHoveredFlags_AllowWhenBlockedByActiveItem);
    if (box_hovered && C.wm->mask_hover.empty()) {
      C.wm->mask_hover = mask_card_layers(m);
    }
    if (box_hovered || summary_hover == i) {
      ui_card_outline(ui_col(UiColor::MeaningHighlightLine, 160));
    }
    /* A whole mask dragged, not one of its areas: above the card's middle puts it before, below after. */
    const ImGuiPayload *dragged = ImGui::GetDragDropPayload();
    if (dragged && dragged->IsDataType(MASK_PAYLOAD) &&
        ImGui::BeginDragDropTargetCustom(last_rect, ImGui::GetID("##card_drop")))
    {
      const bool upper = ImGui::GetIO().MousePos.y < last_rect.GetCenter().y;
      const float line_y = upper ? last_rect.Min.y - 3.0f : last_rect.Max.y + 3.0f;
      ImGui::GetWindowDrawList()->AddLine(ImVec2(last_rect.Min.x, line_y), ImVec2(last_rect.Max.x, line_y),
                                          UI_DROP_LINE_COLOR, 2.0f);
      if (const ImGuiPayload *payload = ImGui::AcceptDragDropPayload(MASK_PAYLOAD, ImGuiDragDropFlags_AcceptNoDrawDefaultRect)) {
        drag_from = *static_cast<const int *>(payload->Data);
        drag_to = upper ? i : i + 1;
      }
      ImGui::EndDragDropTarget();
    }
    ImGui::PopID();
  }
  if (layer.clip_to_below) {
    mask_clip_card(C, layer, h);
  }
  if (!area_drop.empty()) {
    operator_call(C, "mask.area_move", area_drop);
  }
  if (layer.masks.empty() && !layer.clip_to_below) {
    ImGui::TextDisabled("No masks: the layer shows everywhere.");
    ImGui::PushTextWrapPos(0.0f);
    ImGui::TextDisabled("Add Mask, or Alt-drag a layer onto this one in the Layers editor (Shift to hide it).");
    ImGui::PopTextWrapPos();
  }
  if (row_action.index >= 0) {
    const std::string index = std::to_string(row_action.index);
    switch (row_action.action) {
      case RowAction::Copy:
        operator_call(C, "mask.copy", {{"layer", id}, {"index", index}});
        break;
      case RowAction::Duplicate:
        operator_call(C, "mask.duplicate", {{"layer", id}, {"index", index}});
        break;
      case RowAction::Convert:
        operator_call(C, "mask.convert", {{"layer", id}, {"index", index}});
        break;
      case RowAction::Clip:
        operator_call(C, "mask.set",
                      {{"layer", id}, {"index", index},
                       {"follow_order", mask_card_is_clip(layer.masks[size_t(row_action.index)]) ? "0" : "1"}});
        break;
      case RowAction::First:
      case RowAction::Last: {
        /* Within its own kind: Shape Masks stay above, Alpha Masks below. */
        const MaskKind kind = layer.masks[size_t(row_action.index)].kind;
        int to = row_action.index;
        const int step = row_action.action == RowAction::First ? -1 : 1;
        while (to + step >= 0 && to + step < int(layer.masks.size()) && layer.masks[size_t(to + step)].kind == kind) {
          to += step;
        }
        operator_call(C, "mask.move", {{"layer", id}, {"index", index}, {"to", std::to_string(to)}});
        break;
      }
      case RowAction::Delete:
        operator_call(C, "mask.remove", {{"layer", id}, {"index", index}});
        break;
      case RowAction::None:
        break;
    }
  }
  if (drag_from >= 0) {
    const int to = drag_to > drag_from ? drag_to - 1 : drag_to;
    if (to != drag_from) {
      operator_call(C, "mask.move", {{"layer", id}, {"index", std::to_string(drag_from)}, {"to", std::to_string(to)}});
    }
  }
}

/* Used as a Mask: which layers use this one as a mask (clicking one selects it). Only on layers
 * something masks with. */
static void used_as_mask_panel(Context &C, Layer &layer)
{
  Document &doc = *C.document;
  std::vector<const Layer *> users;
  for (const Layer *l : document_layers_flat(doc)) {
    for (const LayerMask &m : l->masks) {
      const std::vector<uint64_t> named = mask_card_layers(m);
      if (std::find(named.begin(), named.end(), layer.id) != named.end()) {
        users.push_back(l);
        break;
      }
    }
  }
  if (users.empty() || !ui_panel_begin("Used as a Mask")) {
    return;
  }
  ui_row_label("Masking");
  for (size_t i = 0; i < users.size(); i++) {
    if (i > 0) {
      ImGui::SameLine(0, 4);
      if (ImGui::GetContentRegionAvail().x < ImGui::CalcTextSize(users[i]->name.c_str()).x + 16.0f) {
        ImGui::NewLine();
      }
    }
    ImGui::PushID(int(i));
    if (ImGui::SmallButton(users[i]->name.c_str())) {
      doc.active_layer = users[i]->id;
      C.undo->push("Active Layer", doc);
    }
    if (ImGui::IsItemHovered(ImGuiHoveredFlags_DelayNormal)) {
      ImGui::SetTooltip("Uses this layer as a mask; click to select it");
    }
    ImGui::PopID();
  }
  ui_panel_end();
}

/* The Camera tab: where the camera is, its zoom and roll (each keyable), and how the viewport shows it. */
static void camera_tab(Context &C)
{
  Document &doc = *C.document;
  Layer &camera = document_camera(doc);
  const rna::PointerRNA ptr{&camera, &Layer::rna()};
  const rna::PointerRNA doc_ptr{&doc, &Document::rna()};
  const char *path = "oanim.data.camera";
  if (ui_panel_begin("Camera")) {
    key_next(C, camera, {"position"});
    ui_prop_pair(C, ptr, "Position", "location_x", "X", "location_y", "Y", path);
    key_next(C, camera, {"zoom"});
    ui_prop(C, doc_ptr, "camera_zoom", "oanim.data.document");
    key_next(C, camera, {"rotation"});
    ui_prop(C, doc_ptr, "camera_roll", "oanim.data.document");
    ui_panel_end();
  }
  if (ui_panel_begin("Viewport Display")) {
    ui_prop(C, doc_ptr, "camera_passepartout", "oanim.data.document");
    ui_panel_end();
  }
}

/* A Joint Patch's Length (else Side) row, with its key button: a setting of its first layer's. */
static void joint_setting_row(Context &C, const JointPatch &p, bool length, float column)
{
  Document &doc = *C.document;
  Layer *layer = layer_find(doc, p.a);
  JointSettings *settings = joint_settings_of(doc, p);
  if (!layer || !settings) {
    return;
  }
  const char *what = length ? "length" : "side";
  const std::string path = joint_patch_path(p.id, what);
  const int state = fields_key_state(doc, *layer, {path});
  modifier_row_label(length ? "Length" : "Side", column,
                     !length ? "Which corner the crease grows from: 0 the left one, 1 the right one, 0.5 both the same" :
                     p.crease == JointCrease::WhenBent ? "How far the crease goes. 100% reaches the joint" :
                                                         "How far the crease goes on frame 0. 100% goes all the way across");
  ImGui::PushID(what);
  ImGui::SetNextItemWidth(ImGui::GetContentRegionAvail().x - ui_key_button_width());
  const int tint = ui_key_tint_push(state);
  const int driven = ui_driver_field_begin(C, layer->id, path, -1);
  float value = length ? settings->length * 100.0f : settings->side;
  if (length ? ui_drag_float("##value", &value, 0.5f, 0.0f, 100.0f, "%.0f%%", ImGuiSliderFlags_AlwaysClamp) :
               ui_drag_float("##value", &value, 0.005f, 0.0f, 1.0f, "%.2f", ImGuiSliderFlags_AlwaysClamp))
  {
    /* Shown as it changes; one undo step when let go. Side holds on the middle a little as it is dragged; typed, it is
     * what was typed. */
    value = !length && ui_number_dragged() && std::abs(value - 0.5f) < 0.02f ? 0.5f : value;
    (length ? settings->length : settings->side) = std::clamp(length ? value * 0.01f : value, 0.0f, 1.0f);
    for (const uint64_t id : {p.a, p.b}) {
      if (Layer *l = layer_find(doc, id)) {
        layer_touch(*l);
      }
    }
  }
  ui_number_keeps("##value", length ? &settings->length : &settings->side);
  ui_driver_typed(C, layer->id, path, -1);
  ui_driver_field_end(C, layer->id, path, -1, driven);
  ImGui::PopStyleColor(tint);
  if (std::string text; ui_number_kept(length ? settings->length : settings->side, &text)) {
    operator_call(C, "mask.joint_set", {{"patch", std::to_string(p.id)}, {what, text}});
  }
  if (ui_key_button("##key", state)) {
    operator_call(C, "anim.keyframe_toggle", {{"layer", std::to_string(p.a)}, {"paths", path}});
  }
  ui_flash_row(p.a, path);
  if (Layer *now = layer_find(doc, p.a)) {
    const int pin = pin_state(*now, {path}, state);
    if (ui_pin_menu("##pin", pin)) {
      pin_toggle(C, p.a, path, pin);
    }
    if (pin == 1) {
      ui_pinned_row();
    }
  }
  ImGui::PopID();
}

/* The Masking tab's Joint Patch cards: each patch of the layer's, the same card on both its layers. */
static void joint_patch_cards(Context &C, const Layer &layer)
{
  Document &doc = *C.document;
  const float h = ImGui::GetFrameHeight();
  for (size_t k = 0; k < doc.joint_patches.size(); k++) {
    const JointPatch p = doc.joint_patches[k];
    if (p.a != layer.id && p.b != layer.id) {
      continue;
    }
    const Layer *other = layer_find(doc, p.a == layer.id ? p.b : p.a);
    if (!other) {
      continue;
    }
    const std::string patch = std::to_string(p.id);
    const auto with = [&](const char *key, const std::string &value) { return OpArgs{{"patch", patch}, {key, value}}; };
    bool open = p.show_expanded;
    ImRect room, last;
    ImGui::PushID(("joint_patch" + patch).c_str());
    if (!ui_card_begin("joint_patch_" + patch, "Joint Patch", &open, &room, &last, nullptr, nullptr, 0, nullptr)) {
      ImGui::PopID();
      continue;
    }
    doc.joint_patches[k].show_expanded = open;
    ImDrawList *dl = ImGui::GetWindowDrawList();
    ImGui::SetCursorScreenPos(ImVec2(room.Min.x, room.Min.y + std::round((room.GetHeight() - h) * 0.5f)));
    {
      const ImVec2 at = ImGui::GetCursorScreenPos();
      ImGui::Dummy(ImVec2(h, h));
      ui_icon_centered(dl, "patch", at + ImVec2(h * 0.5f, h * 0.5f), std::round(ui_space(16.0f)),
                       ui_col(UiColor::ListIconQuiet));
      ImGui::SameLine(0, 0);
    }
    ImGui::AlignTextToFramePadding();
    ImGui::TextUnformatted("Joint Patch");
    if (ImGui::IsItemHovered(ImGuiHoveredFlags_DelayNormal)) {
      ImGui::SetTooltip("%s and %s are drawn as one shape. The same patch is on both", layer.name.c_str(),
                        other->name.c_str());
    }
    ImGui::SetCursorScreenPos(ImVec2(room.Max.x - h * 2.0f - 2.0f, room.Min.y + std::round((room.GetHeight() - h) * 0.5f)));
    {
      const ImVec2 at = ImGui::GetCursorScreenPos();
      if (ui_button("##eye", h, h)) {
        OpArgs both = with("enabled", p.enabled ? "0" : "1");
        both["render"] = p.enabled ? "0" : "1";
        operator_call(C, "mask.joint_set", both);
      }
      if (ImGui::IsItemHovered(ImGuiHoveredFlags_DelayNormal)) {
        ImGui::SetTooltip(p.enabled ? "Visible: the patch works. Click to turn it off, on both layers"
                                    : "Hidden: the patch does nothing. Click to turn it on, on both layers");
      }
      ui_icon_centered(dl, p.enabled ? "eye_open" : "eye_closed", at + ImVec2(h * 0.5f, h * 0.5f),
                       std::round(ui_space(16.0f)), ui_col(UiColor::Text));
    }
    ImGui::SameLine(0, 2);
    bool remove = false;
    {
      const ImVec2 at = ImGui::GetCursorScreenPos();
      remove = ImGui::InvisibleButton("##delete", ImVec2(h, h));
      if (ImGui::IsItemHovered()) {
        dl->AddRectFilled(at, at + ImVec2(h, h), ImGui::GetColorU32(ImGuiCol_ButtonHovered), 3.0f);
      }
      const ImVec2 c = at + ImVec2(h * 0.5f, h * 0.5f);
      const float s = h * 0.2f;
      dl->AddLine(ImVec2(c.x - s, c.y - s), ImVec2(c.x + s, c.y + s), COL_MOD_ICON, 1.5f);
      dl->AddLine(ImVec2(c.x - s, c.y + s), ImVec2(c.x + s, c.y - s), COL_MOD_ICON, 1.5f);
      if (ImGui::IsItemHovered(ImGuiHoveredFlags_DelayNormal)) {
        ImGui::SetTooltip("Delete the patch, from both layers");
      }
    }
    ui_card_body();
    if (open) {
      ImGui::PushStyleVar(ImGuiStyleVar_Alpha, ImGui::GetStyle().Alpha * (p.enabled ? 1.0f : 0.5f));
      const float column = ImGui::GetContentRegionAvail().x * 0.38f;
      ImGui::PushItemWidth(-FLT_MIN);
      modifier_row_label("Shared With", column, "The other layer: the same patch is on both");
      if (ui_button((other->name + "##shared").c_str(), ImGui::GetContentRegionAvail().x)) {
        operator_call(C, "layer.select_at", {{"layer", std::to_string(other->id)}});
      }
      if (ImGui::IsItemHovered(ImGuiHoveredFlags_DelayNormal)) {
        ImGui::SetTooltip("Go to %s", other->name.c_str());
      }
      static const char *const CREASE_NAMES[] = {"When Bent", "Always", "Shape"};
      static const char *const CREASE_TIPS[] = {
          "None on frame 0: it appears and grows as the two bend, as an elbow's",
          "Always there, running on from the corners between the two, as between locks of hair",
          "Joined only inside a shape of its own, and drawn as usual outside it"};
      float names_w = 0.0f;
      for (const char *name : CREASE_NAMES) {
        names_w += ImGui::CalcTextSize(name).x + ui_space(8.0f);
      }
      /* In a narrow panel the three get the whole width under their label, or their names would be cut off. */
      const float across = ImGui::GetContentRegionAvail().x;
      const bool under = across - column < names_w + 2.0f;
      modifier_row_label("Crease", column, "When the line inside the joined shape shows");
      if (under) {
        ImGui::NewLine();
        ImGui::SetNextItemWidth(across);
      }
      if (const int pick = segmented("##crease", int(p.crease), 3, CREASE_NAMES, CREASE_TIPS); pick >= 0) {
        operator_call(C, "mask.joint_set", with("crease", joint_crease_identifier(JointCrease(pick))));
      }
      if (p.crease == JointCrease::Shape) {
        const Layer *shape = layer_find(doc, p.shape);
        modifier_row_label("Shape", column, "The two are joined inside it. A layer of its own, never part of the drawing");
        if (ui_button(((shape ? shape->name : std::string("None")) + "##patch_shape").c_str(), ImGui::GetContentRegionAvail().x) &&
            shape)
        {
          operator_call(C, "layer.select_at", {{"layer", std::to_string(shape->id)}});
        }
        if (shape && ImGui::IsItemHovered(ImGuiHoveredFlags_DelayNormal)) {
          ImGui::SetTooltip("Go to %s, to edit, move or key it as any layer", shape->name.c_str());
        }
      }
      else {
        joint_setting_row(C, p, true, column);
        joint_setting_row(C, p, false, column);
      }
      static const char *const ENDS_NAMES[] = {"Brush", "Flat"};
      const Layer *front = layer_find(doc, joint_patch_front(doc, p));
      const std::string by_brush = "As " + (front ? front->name : std::string("the front layer")) +
                                   "'s brush ends its lines: tapered with its Taper on, else round";
      const char *const ends_tips[] = {by_brush.c_str(), "Cut straight across"};
      modifier_row_label("Ends", column, "How the crease ends");
      if (const int pick = segmented("##ends", p.flat ? 1 : 0, 2, ENDS_NAMES, ends_tips); pick >= 0) {
        operator_call(C, "mask.joint_set", with("ends", pick == 1 ? "FLAT" : "BRUSH"));
      }
      ImGui::PopItemWidth();
      ImGui::PopStyleVar();
    }
    ImGui::PopID();
    if (remove) {
      operator_call(C, "mask.joint_remove", {{"patch", patch}});
      return;
    }
  }
}

/* The Masking tab: the active layer's masks, and how it masks other layers. */
static void masking_tab(Context &C)
{
  Layer *layer = document_active_layer(*C.document);
  if (!layer) {
    ImGui::TextDisabled("No active layer.");
    return;
  }
  mask_cards(C, *layer);
  joint_patch_cards(C, *layer);
  ImGui::Spacing();
  used_as_mask_panel(C, *layer);
}

/* The Layer tab's Bone Group panel, on a drawing inside a bone layer: Editable in Bone Group (edited along with its
 * bone layer's bones, and so in its All collection, shown or hidden by its collections there) and Bone Color, what its
 * wires and points are drawn in then: greyed while it is off, as a setting that does nothing is, but still
 * set, and kept. Both go to the active drawing and the others inside a bone layer picked in the Layers editor. */
static void layer_bone_group_panel(Context &C)
{
  const std::vector<Layer *> drawings = layer_tab_bone_group_drawings(*C.document);
  if (drawings.empty() || !ui_panel_begin("Bone Group")) {
    return;
  }
  std::string ids;
  for (const Layer *l : drawings) {
    ids += (ids.empty() ? "" : ",") + std::to_string(l->id);
  }
  bool on = drawings.front()->edit_with_bones;
  ui_checks_row();
  if (ui_checkbox("Editable in Bone Group##edit_with_bones", &on)) {
    operator_call(C, "layer.edit_with_bones_set", {{"on", on ? "1" : "0"}, {"layers", ids}});
  }
  if (ImGui::IsItemHovered(ImGuiHoveredFlags_DelayNormal)) {
    ImGui::SetTooltip("Edit this drawing's points with the bones while the bone group is active");
  }
  if (!on) {
    ImGui::PushStyleVar(ImGuiStyleVar_Alpha, ImGui::GetStyle().Alpha * ImGui::GetStyle().DisabledAlpha);
  }
  drawing_color_rows(C, drawings, "Bone Color",
                     on ? "Set on this drawing and others in the picked bone group"
                        : "Shown while Editable in Bone Group is on.\n"
                          "Set on this drawing and others in the picked bone group",
                     false, true);
  if (!on) {
    ImGui::PopStyleVar();
  }
  ui_panel_end();
}

/* A raster layer's picture (data/raster.hh): its Resolution with Match Camera joined to it, its tiles' outlines, and
 * how many tiles there are and the memory they take. A new Resolution resamples the picture once let go. */
/* A frame-by-frame layer's or group's drawings: the one shown, how long it is held, and making more. */
static void frames_panel(Context &C, const Layer &layer)
{
  const Document &doc = *C.document;
  const Layer *owner = frames_owner(doc, layer.id);
  if (!owner || !ui_panel_begin("Frame by Frame")) {
    return;
  }
  const int frame = document_frame(doc), shown = frame_drawing_at(*owner, frame);
  const std::vector<FrameBlock> blocks = frame_blocks(*owner);
  const FrameBlock *block = frame_block_at(blocks, frame);
  ui_row_label("Drawing");
  ImGui::SetNextItemWidth(ImGui::GetContentRegionAvail().x);
  if (ui_begin_keyed_combo("##frame_drawing", shown ? frame_drawing_name(*owner, shown).c_str() : "None here")) {
    for (const int id : frame_drawings_in_order(*owner)) {
      if (ImGui::Selectable((frame_drawing_name(*owner, id) + "##" + std::to_string(id)).c_str(), id == shown) && id != shown) {
        operator_call(C, "fbf.drawing_place", {{"drawing", id_text(uint64_t(id))}});
      }
    }
    ImGui::EndCombo();
  }
  static int held = 0;
  static uint64_t held_of = 0;
  if (block && block->end != INT_MAX) {
    ui_row_label("Hold");
    int length = held_of == owner->id && held > 0 ? held : block->end - std::max(block->start, 1);
    ImGui::SetNextItemWidth(ImGui::GetContentRegionAvail().x);
    if (ui_drag_int("##frame_hold", &length, 0.1f, 1, 0, "%d", 0, 1.0f)) {
      held = length;
      held_of = owner->id;
    }
    if (ImGui::IsItemDeactivated() && held > 0) {
      operator_call(C, "fbf.hold_set", {{"length", std::to_string(held)}, {"frame", std::to_string(block->start)}});
      held = 0;
    }
  }
  ui_row_label("Step");
  int step = owner->frame_step;
  static const char *const STEPS[] = {"1", "2", "3", "4", "5", "6"};
  static const char *const TIPS[] = {"New drawings are held 1 frame",  "New drawings are held 2 frames", "New drawings are held 3 frames",
                                     "New drawings are held 4 frames", "New drawings are held 5 frames", "New drawings are held 6 frames"};
  if (const int picked = segmented_choice("##frame_step", step - 1, STEPS, TIPS, 6, ImGui::GetContentRegionAvail().x); picked >= 0) {
    operator_call(C, "fbf.step_set", {{"step", std::to_string(picked + 1)}});
  }
  ImGui::Spacing();
  /* Two to a row, so each word fits. */
  const float w = ImGui::GetContentRegionAvail().x, gap = ui_space(UI_JOIN_GAP), each = std::floor((w - gap) * 0.5f);
  struct Made {
    const char *label, *arg, *value, *tip;
  };
  static const Made made[] = {
      {"New", "mode", "BLANK", "A blank drawing after the one shown"},
      {"Duplicate", "mode", "DUPLICATE", "A copy of the drawing shown, after it"},
      {"Empty", "mode", "EMPTY", "A blank drawing after the one shown, held as long as it is"},
      {"New Here", "here", "1", "A blank drawing on this frame, the one shown ending before it"},
  };
  for (int i = 0; i < 4; i++) {
    if (i % 2) {
      ImGui::SameLine(0.0f, gap);
    }
    ui_join_next(i % 2 ? ImDrawFlags_RoundCornersRight : ImDrawFlags_RoundCornersLeft);
    ImGui::BeginDisabled((i == 1 || i == 2) && shown == 0);
    if (ui_button(made[i].label, i % 2 ? w - each - gap : each)) {
      operator_call(C, "fbf.drawing_new", {{made[i].arg, made[i].value}});
    }
    ImGui::EndDisabled();
    if (ImGui::IsItemHovered(ImGuiHoveredFlags_DelayNormal | ImGuiHoveredFlags_AllowWhenDisabled)) {
      ImGui::SetTooltip("%s", made[i].tip);
    }
  }
  ui_panel_end();
}

static void raster_panel(Context &C, Layer &layer)
{
  static uint64_t editing = 0;
  static float edited = 100.0f;
  Document &doc = *C.document;
  if (!ui_panel_begin("Raster")) {
    return;
  }
  const rna::PointerRNA ptr{&layer, &Layer::rna()};
  const std::string id = std::to_string(layer.id);
  const float gap = ui_space(UI_JOIN_GAP);
  const float now = raster_resolution(doc, layer.raster);
  const float matched = raster_camera_resolution(doc, layer);
  const bool matches = std::abs(now - matched) <= std::max(matched, 1.0f) * 1e-3f;
  ui_row_label("Resolution");
  const float button_w = std::round(ImGui::CalcTextSize("Match Camera").x + ui_space(16.0f));
  float percent = editing == layer.id ? edited : now;
  ImGui::SetNextItemWidth(std::max(ImGui::GetContentRegionAvail().x - button_w - gap, ui_space(40.0f)));
  ui_join_next(ImDrawFlags_RoundCornersLeft);
  if (ui_drag_float("##raster_resolution", &percent, 1.0f, RASTER_RESOLUTION_MIN, RASTER_RESOLUTION_MAX, "%.0f%%", 0,
                    RASTER_RESOLUTION_MIN, RASTER_RESOLUTION_MAX))
  {
    editing = layer.id;
    edited = percent;
  }
  if (ImGui::IsItemDeactivated() && editing == layer.id) {
    editing = 0;
    if (std::string value; ui_number_kept(edited, &value)) {
      operator_call(C, "raster.resolution_set", {{"layer", id}, {"percent", value}});
    }
  }
  if (ImGui::IsItemHovered(ImGuiHoveredFlags_DelayNormal)) {
    ImGui::SetTooltip("How fine its pixels are, as a share of the render's (100%%: one to one).");
  }
  ImGui::SameLine(0.0f, gap);
  ui_join_next(ImDrawFlags_RoundCornersRight);
  if (ui_button("Match Camera", button_w)) {
    operator_call(C, "raster.match_camera", {{"layer", id}});
  }
  if (ImGui::IsItemHovered(ImGuiHoveredFlags_DelayNormal)) {
    if (matches) {
      ImGui::SetTooltip("Match the layer's pixels to the render's.\nIt matches the camera now.");
    }
    else {
      ImGui::SetTooltip("Match the layer's pixels to the render's.\n"
                        "It no longer matches the camera: that would be %.0f%%.",
                        matched);
    }
  }
  ui_group_gap();
  ui_prop_check(C, ptr, "raster_show_tiles", "oanim.data.layers.active");
  ui_row_label("Tiles");
  const double mb = double(raster_bytes(layer.raster)) / (1024.0 * 1024.0);
  ImGui::Text("%d \xC2\xB7 %.1f MB", int(layer.raster.tiles.size()), mb);
  ui_panel_end();
}

static void layer_tab(Context &C)
{
  Document &doc = *C.document;
  Layer *layer = document_active_layer(doc);
  if (!layer) {
    ImGui::TextDisabled("No active layer.");
    return;
  }
  const rna::PointerRNA ptr{layer, &Layer::rna()};
  const char *path = "oanim.data.layers.active";
  if (ui_panel_begin("Layer")) {
    /* Line Art, Selectable, Show in Renders and Locked as the Layers editor's toggles show them: one row of icons. */
    std::vector<UiPropToggle> toggles;
    if (layer->type == LayerType::Vector || layer->is_raster()) {
      toggles.push_back({"line_art", "line_art_on", "line_art_off"});
    }
    toggles.push_back({"selectable", "select_on", "select_off"});
    toggles.push_back({"render_visible", "render_on", "render_off"});
    toggles.push_back({"locked", "lock_on", "lock_off"});
    ui_prop_toggles(C, ptr, toggles, path);
    {
      /* Name with the layer's kind icon at its left, as the Layers editor draws it. */
      const float icon = std::round(ui_space(16.0f)), pad = ImGui::GetStyle().FramePadding.x;
      ImGui::PushStyleVar(ImGuiStyleVar_FramePadding, ImVec2(pad + icon + pad * 0.5f, ImGui::GetStyle().FramePadding.y));
      ui_prop(C, ptr, "name", path);
      ImGui::PopStyleVar();
      const ImVec2 lo = ImGui::GetItemRectMin(), hi = ImGui::GetItemRectMax();
      ui_layer_kind_icon(ImGui::GetWindowDrawList(), ImVec2(lo.x + pad + icon * 0.5f, (lo.y + hi.y) * 0.5f), icon, *layer);
    }
    ui_group_gap();
    const float keying_from = ImGui::GetCursorPosY();
    if (layer->type == LayerType::Vector && (layer->ignore_group_deforms || layer_has_group_deforms(doc, *layer, false))) {
      ui_prop(C, ptr, "ignore_group_deforms", path);
    }
    if (layer->type == LayerType::Vector) {
      ui_prop(C, ptr, "key_whole_drawing", path);
    }
    if (layer->is_group()) {
      /* Picking the group edits what's inside it. */
      ui_prop(C, ptr, "edit_descendants", path);
    }
    if (layer->is_bone_layer() && layer_parent(doc, layer->id) && layer_armature(doc, layer_parent(doc, layer->id)->id)) {
      /* A bone group inside another: its bones show with the outer one's. */
      ui_prop(C, ptr, "sub_bone_group", path);
    }
    if (ImGui::GetCursorPosY() > keying_from) {
      ui_group_gap();
    }
    draw_order_row(C, *layer);
    key_next(C, *layer, {"visible"});
    ui_prop(C, ptr, "visible", path);
    ui_panel_end();
  }
  if (layer->is_raster()) {
    raster_panel(C, *layer);
  }
  frames_panel(C, *layer);
  layer_bone_group_panel(C);
  /* On a reference, a channel it took over from its original shows teal. */
  const auto own = [&](const char *name) { return layer->is_reference() && layer->reference.own_channels.count(name) > 0; };
  const auto channel_args = [](const char *name) { return std::vector<OpArgs>{{{"kind", "CHANNEL"}, {"path", name}}}; };
  if (ui_panel_begin("Transform")) {
    const bool unseen = reference_place_unseen(doc, *layer);
    ImGui::BeginDisabled(unseen);
    bool on = changed_begin(own("position"));
    key_next(C, *layer, {"position"});
    ui_prop_pair(C, ptr, "Location", "location_x", "X", "location_y", "Y", path);
    changed_end(C, on, "##changed_position", channel_args("position"), channel_args("position"));
    on = changed_begin(own("rotation"));
    key_next(C, *layer, {"rotation"});
    ui_prop(C, ptr, "rotation", path);
    changed_end(C, on, "##changed_rotation", channel_args("rotation"), channel_args("rotation"));
    on = changed_begin(own("scale"));
    key_next(C, *layer, {"scale"});
    ui_prop_pair(C, ptr, "Scale", "scale_x", "X", "scale_y", "Y", path);
    changed_end(C, on, "##changed_scale", channel_args("scale"), channel_args("scale"));
    on = changed_begin(own("shear"));
    key_next(C, *layer, {"shear"});
    ui_prop_pair(C, ptr, "Shear", "shear_x", "X", "shear_y", "Y", path);
    changed_end(C, on, "##changed_shear", channel_args("shear"), channel_args("shear"));
    ImGui::EndDisabled();
    ui_panel_end();
    if (unseen) {
      /* (Under the rows, over the panel's whole width: they are a table.) */
      ImGui::PushTextWrapPos(0.0f);
      ImGui::TextDisabled("%s", REFERENCE_PLACE_UNSEEN);
      ImGui::PopTextWrapPos();
    }
  }
  if (ui_panel_begin("Compositing")) {
    ui_prop(C, ptr, "blend_mode", path);
    const bool on = changed_begin(own("opacity"));
    key_next(C, *layer, {"opacity"});
    ui_prop(C, ptr, "opacity", path);
    changed_end(C, on, "##changed_opacity", channel_args("opacity"), channel_args("opacity"));
    ui_panel_end();
  }
  layer_collections_chips_panel(C, *layer);
}

/* The Media tab's picture of the current frame: a small texture per Media layer, refilled when the
 * frame it shows changes. */
static unsigned int media_thumbnail(const Layer &layer, const MediaFrame &frame)
{
  struct Thumb {
    unsigned int texture = 0;
    uint64_t serial = 0;
  };
  static std::map<uint64_t, Thumb> thumbs;
  Thumb &t = thumbs[layer.id];
  if (!t.texture) {
    glGenTextures(1, &t.texture);
  }
  if (t.serial != frame.serial) {
    glBindTexture(GL_TEXTURE_2D, t.texture);
    glPixelStorei(GL_UNPACK_ALIGNMENT, 1);
    glTexImage2D(GL_TEXTURE_2D, 0, GL_RGBA8, frame.width, frame.height, 0, GL_RGBA, GL_UNSIGNED_BYTE, frame.rgba.data());
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_LINEAR);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, GL_LINEAR);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_S, GL_CLAMP_TO_EDGE);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_T, GL_CLAMP_TO_EDGE);
    t.serial = frame.serial;
  }
  return t.texture;
}

/* How a clip's timing reads in words: "30 fps video in a 24 fps scene: plays in real time". */
static std::string media_timing_text(const Document &doc, const MediaClip &clip, const MediaInfo &info)
{
  char text[200];
  if (info.kind == MediaKind::Sequence) {
    std::snprintf(text, sizeof(text), "One image per frame (%d images)", info.frame_count);
  }
  else if (info.kind == MediaKind::Video && clip.timing == MediaTiming::FrameByFrame) {
    std::snprintf(text, sizeof(text), "%.3g fps video in a %.3g fps scene: one video frame per frame (%.2gx speed)",
                  info.fps, double(doc.fps), double(doc.fps) / std::max(info.fps, 1.0));
  }
  else if (info.kind == MediaKind::Video) {
    std::snprintf(text, sizeof(text), "%.3g fps video in a %.3g fps scene: plays in real time", info.fps,
                  double(doc.fps));
  }
  else {
    return {};
  }
  return text;
}

/* A clip setting changed in the tab: overwrite what it now covers, and the undo step. */
static void media_clip_changed(Context &C, Layer &layer, MediaClip *&clip, const char *undo_name)
{
  const uint64_t id = clip->id;
  media_clips_tidy(*C.document, layer, id);
  /* (The clips are a new list now.) */
  for (MediaClip &c : layer.media.clips) {
    clip = c.id == id ? &c : clip;
  }
  C.undo->push(undo_name, *C.document);
}

/* The Media tab: the file (what it is, Replace, Reload, Pack; Locate when it is missing), the clip at
 * the current frame (Start, Length, In, After End, Timing), how it looks, and its sound. */
static void media_tab(Context &C)
{
  Document &doc = *C.document;
  Layer *layer = document_active_layer(doc);
  if (!layer || !layer->is_media()) {
    ImGui::TextDisabled("Select a Media layer.");
    return;
  }
  const rna::PointerRNA ptr{layer, &Layer::rna()};
  const char *path = "oanim.data.layers.active";
  /* The clip on this frame; else the one picked in the timeline, else the nearest. */
  MediaClip *clip = media_clip_at(*layer, doc.frame_current);
  const bool found = clip != nullptr;
  for (MediaClip &c : layer->media.clips) {
    if (!clip && c.selected) {
      clip = &c;
    }
  }
  int nearest = INT32_MAX;
  for (MediaClip &c : layer->media.clips) {
    const int away = std::min(std::abs(c.start - document_frame(doc)), std::abs(c.start + c.length - 1 - document_frame(doc)));
    if (!found && !std::any_of(layer->media.clips.begin(), layer->media.clips.end(),
                                  [](const MediaClip &k) { return k.selected; }) && away < nearest)
    {
      nearest = away;
      clip = &c;
    }
  }
  /* While one of its fields is dragged or typed in, the clip it was: it may leave the current frame on the way. */
  static struct {
    ImGuiID field = 0;
    uint64_t layer = 0, clip = 0;
  } editing;
  if (editing.field != 0 && ImGui::GetActiveID() == editing.field && editing.layer == layer->id) {
    for (MediaClip &c : layer->media.clips) {
      clip = c.id == editing.clip ? &c : clip;
    }
  }
  else {
    editing = {};
  }
  const bool on_frame = clip && clip == media_clip_at(*layer, doc.frame_current);
  const auto field_done = [&](const char *undo_name) {
    if (ImGui::IsItemActive()) {
      editing = {ImGui::GetItemID(), layer->id, clip->id};
    }
    if (!undo_name || !ImGui::IsItemDeactivatedAfterEdit()) {
      return;
    }
    media_clip_changed(C, *layer, clip, undo_name);
  };
  const float h = ImGui::GetFrameHeight();
  const float spacing = ImGui::GetStyle().ItemSpacing.x;
  const std::string id = std::to_string(layer->id);

  if (ui_panel_begin("Media")) {
    ImGui::TableNextRow();
    ImGui::TableSetColumnIndex(0);
    ImGui::TableSetColumnIndex(1);
    if (!clip) {
      ImGui::TextDisabled("No clips: Replace from Current Frame adds one");
    }
    else {
      if (!on_frame) {
        ImGui::TextDisabled("Not on this frame: shows on frames %d to %d", clip->start, clip->start + clip->length - 1);
      }
      const MediaInfo info = media_clip_info(*clip);
      const bool missing = media_clip_missing(*clip);
      /* The frame showing, small (the clip's first, when it isn't on this frame). */
      const MediaShown shown = media_shown_at(doc, *layer, doc.frame_current);
      const double seconds = on_frame ? (shown.clip ? shown.seconds : -1.0)
                                      : media_clip_seconds(doc, *clip, double(clip->start));
      if (MediaFramePtr frame = seconds >= 0.0 ? media_frame(media_clip_file(*clip), clip->sequence, seconds, false)
                                               : nullptr)
      {
        const float w = std::min(ImGui::GetContentRegionAvail().x, h * 9.0f);
        const float th = w * float(frame->height) / float(std::max(frame->width, 1));
        ImGui::Image(ImTextureRef(ImTextureID(intptr_t(media_thumbnail(*layer, *frame)))), ImVec2(w, std::min(th, w)));
      }
      const std::u8string name = std::filesystem::path(std::u8string(clip->filepath.begin(), clip->filepath.end()))
                                     .filename()
                                     .u8string();
      ImGui::TextUnformatted(std::string(name.begin(), name.end()).c_str());
      if (ImGui::IsItemHovered(ImGuiHoveredFlags_DelayNormal)) {
        ImGui::SetTooltip("%s", clip->filepath.c_str());
      }
      if (missing) {
        ImGui::PushStyleColor(ImGuiCol_Text, ui_col(UiColor::MeaningErrorText));
        ImGui::TextWrapped("Missing: the file isn't where it was");
        ImGui::PopStyleColor();
        if (ImGui::Button("Locate...", ImVec2(-FLT_MIN, 0))) {
          operator_call(C, "media.locate", {{"layer", id}, {"clip", std::to_string(clip->id)}});
        }
        if (ImGui::IsItemHovered(ImGuiHoveredFlags_DelayNormal)) {
          ImGui::SetTooltip("Point it at the file's new place (finds others in that folder too)");
        }
      }
      else {
        ImGui::TextDisabled("%s%s", media_info_text(info).c_str(), clip->packed.empty() ? "" : " (packed)");
      }
    }
    ImGui::TableNextRow();
    ImGui::TableSetColumnIndex(1);
    const float third = (ImGui::GetContentRegionAvail().x - spacing * 2.0f) / 3.0f;
    if (ImGui::Button("Replace...", ImVec2(third, 0))) {
      operator_call(C, "media.replace", {{"layer", id}});
    }
    if (ImGui::IsItemHovered(ImGuiHoveredFlags_DelayNormal)) {
      ImGui::SetTooltip("Show another file in this clip, keeping its timing");
    }
    ImGui::SameLine();
    if (ImGui::Button("Reload", ImVec2(third, 0))) {
      operator_call(C, "media.reload", {{"layer", id}});
    }
    if (ImGui::IsItemHovered(ImGuiHoveredFlags_DelayNormal)) {
      ImGui::SetTooltip("Read the files again, after changing them in another program");
    }
    ImGui::SameLine();
    const bool packed = clip && !clip->packed.empty();
    if (ImGui::Button(packed ? "Unpack" : "Pack", ImVec2(-FLT_MIN, 0))) {
      operator_call(C, packed ? "media.unpack" : "media.pack", {{"layer", id}});
    }
    if (ImGui::IsItemHovered(ImGuiHoveredFlags_DelayNormal)) {
      ImGui::SetTooltip(packed ? "Use the files on disk again instead of the copies inside the .oanim"
                               : "Keep copies of the files inside the .oanim (a bigger file)");
    }
    ImGui::TableNextRow();
    ImGui::TableSetColumnIndex(1);
    if (ImGui::Button("Replace from Current Frame...", ImVec2(-FLT_MIN, 0))) {
      operator_call(C, "media.replace_from_frame", {{"layer", id}});
    }
    if (ImGui::IsItemHovered(ImGuiHoveredFlags_DelayNormal)) {
      ImGui::SetTooltip("Start a new clip with another file from this frame");
    }
    ui_panel_end();
  }

  if (clip && ui_panel_begin("Clip")) {
    const MediaInfo info = media_clip_info(*clip);
    ui_row("Start", [&](float w) {
      ImGui::SetNextItemWidth(w);
      /* Before frame 1 too: a clip has no setup pose to wait for. */
      ui_drag_int("##start", &clip->start, 0.25f, MEDIA_CLIP_EARLIEST, 1048574, "%d", ImGuiSliderFlags_AlwaysClamp,
                  float(MEDIA_CLIP_EARLIEST), 1048574.0f);
      field_done("Move Clip");
    });
    ui_row("Length", [&](float w) {
      ImGui::SetNextItemWidth(w);
      ui_drag_int("##length", &clip->length, 0.25f, 1, 1048574, "%d frames", ImGuiSliderFlags_AlwaysClamp);
      field_done("Trim Clip");
    });
    if (info.kind != MediaKind::Image) {
      ui_row("In", [&](float w) {
        ImGui::SetNextItemWidth(w);
        float in = float(clip->in);
        const double limit = std::max(info.duration, 0.0);
        if (ui_drag_float("##in", &in, 0.01f, 0.0f, float(limit), "%.2f s into the file",
                             ImGuiSliderFlags_AlwaysClamp))
        {
          clip->in = double(in);
          clip->loop_in = -1.0;
        }
        field_done("Slip Clip");
        if (ImGui::IsItemHovered(ImGuiHoveredFlags_DelayNormal)) {
          ImGui::SetTooltip("Where in the file the clip starts (Alt-drag it in the timeline)");
        }
      });
      ui_row("After End", [&](float w) {
        static const char *const ends[] = {"Hold Last Frame", "Loop", "Hide"};
        int end = int(clip->end);
        ImGui::SetNextItemWidth(w);
        if (ImGui::Combo("##end", &end, ends, 3)) {
          clip->end = MediaEnd(end);
          media_clip_changed(C, *layer, clip, "Change Clip");
        }
        if (ImGui::IsItemHovered(ImGuiHoveredFlags_DelayNormal)) {
          ImGui::SetTooltip("What the clip shows once its file runs out, until its Length ends");
        }
      });
    }
    if (info.kind == MediaKind::Video) {
      ui_row("Timing", [&](float w) {
        static const char *const timings[] = {"Real Time", "Frame by Frame"};
        int timing = int(clip->timing);
        ImGui::SetNextItemWidth(w);
        if (ImGui::Combo("##timing", &timing, timings, 2)) {
          /* Keep it covering the same part of the file: its length follows the new speed. */
          const double before = media_clip_file_frames(doc, *clip);
          clip->timing = MediaTiming(timing);
          const double after = media_clip_file_frames(doc, *clip);
          if (before > 0.0) {
            clip->length = std::max(1, int(std::lround(double(clip->length) * after / before)));
          }
          media_clip_changed(C, *layer, clip, "Change Clip Timing");
        }
      });
    }
    const std::string timing = media_timing_text(doc, *clip, info);
    if (!timing.empty()) {
      ImGui::TableNextRow();
      ImGui::TableSetColumnIndex(1);
      ImGui::TextDisabled("%s", timing.c_str());
    }
    ui_panel_end();
  }

  if (ui_panel_begin("Look")) {
    ui_prop(C, ptr, "media_guide", path);
    ui_prop(C, ptr, "media_fit", path);
    ui_group_gap();
    ui_prop(C, ptr, "blend_mode", path);
    key_next(C, *layer, {"opacity"});
    ui_prop(C, ptr, "opacity", path);
    ui_prop(C, ptr, "media_greyscale", path);
    float rgba[4] = {layer->media.tint.r, layer->media.tint.g, layer->media.tint.b, 1.0f};
    ui_driver_next(layer->id, "media.tint");
    bool finished = false;
    if (ui_color(C, "Tint Color", rgba, &finished, nullptr, nullptr, false, false)) {
      layer->media.tint = {rgba[0], rgba[1], rgba[2], 1.0f};
    }
    if (finished) {
      C.undo->push("Change Tint Color", *C.document);
    }
    ui_prop(C, ptr, "media_tint_amount", path);
    ui_group_gap();
    ui_prop(C, ptr, "media_in_front", path);
    ui_prop(C, ptr, "media_dont_auto_key", path);
    ui_panel_end();
  }

  const bool sound = std::any_of(layer->media.clips.begin(), layer->media.clips.end(),
                                 [](const MediaClip &c) { return media_clip_info(c).has_audio; });
  if (sound && ui_panel_begin("Sound")) {
    ui_prop(C, ptr, "media_volume", path);
    ui_prop(C, ptr, "media_muted", path);
    ImGui::TableNextRow();
    ImGui::TableSetColumnIndex(1);
    ImGui::TextDisabled("Playback > Play Audio and Scrubbing (timeline)");
    ui_panel_end();
  }
}

static void shape_panel(Context &C, Layer &owner_layer, VectorDrawing &drawing, Shape &shape);

/* A brush's Layer Colors, the base's and each layer's above it. */
using ShapeLayerColors = std::array<std::array<float, 3>, size_t(BRUSH_LAYERS_MOST)>;

static ShapeLayerColors shape_layer_colors(const BrushSettings &brush)
{
  ShapeLayerColors colors{};
  for (size_t i = 0; i < std::min(colors.size(), brush.dual.tip.size() + 1); i++) {
    const BrushSettings &b = i == 0 ? brush : brush.dual.tip[i - 1];
    colors[i] = {b.layer_color_r, b.layer_color_g, b.layer_color_b};
  }
  return colors;
}

/* Several shapes picked: what the Shape card changes on the shape it shows (its look: Fill and Outline, Placement, Fill Rule, its
 * colours, Line Width, its brush's Layer Colors), every other picked shape takes too, in every layer being edited (not its
 * name; sub shapes have no look). Copied as it changes, and once more just before each undo push made while the card is
 * drawn, so the step holds them all. Material links go through the material operators, which take every picked shape already. */
struct ShapeCardLook {
  uint64_t layer = 0, shape = 0;
  Color fill, line;
  float line_width = 0.0f;
  ShapeLayerColors layer_colors;
};
/* The colours and widths of the card's shape and the others before the drag or the colour picker now open: Esc and a right
 * click put the card's back, and with it each other shape's own. */
static std::vector<ShapeCardLook> g_card_rest;

struct ShapeCardSpread {
  uint64_t layer = 0, shape = 0;
  Shape before;
  std::vector<std::pair<uint64_t, uint64_t>> others;
  void (*hook)(Document &, const std::function<const Document &()> &, void *) = nullptr;
  void *hook_data = nullptr;
};

/* Takes them: the card's shape as before the card was drawn, the others as they are. */
static void card_rest_take(const Document &doc, const ShapeCardSpread &spread)
{
  const Style &first = spread.before.style;
  g_card_rest = {{spread.layer, spread.shape, first.fill, first.line, first.line_width, shape_layer_colors(first.brush)}};
  for (const auto &[layer_id, shape_id] : spread.others) {
    const Layer *l = layer_find(doc, layer_id);
    const int i = l ? drawing_shape_index(l->drawing, shape_id) : -1;
    if (i >= 0) {
      const Style &look = l->drawing.shapes[size_t(i)].style;
      g_card_rest.push_back(
          {layer_id, shape_id, look.fill, look.line, look.line_width, shape_layer_colors(look.brush)});
    }
  }
}

static const ShapeCardLook *card_rest_find(uint64_t layer, uint64_t shape)
{
  const auto it = std::find_if(g_card_rest.begin(), g_card_rest.end(),
                               [&](const ShapeCardLook &l) { return l.layer == layer && l.shape == shape; });
  return it == g_card_rest.end() ? nullptr : &*it;
}

/* What the card did this frame that its shape's values alone don't tell: a colour given though the shape had it already (the
 * others take it all the same), one given back with Esc (each gets its own), and Layer Color's Reset (each to its own brush's). */
enum class CardColor { Unsaid, Given, Back };
static CardColor g_card_fill = CardColor::Unsaid, g_card_line = CardColor::Unsaid;
static bool g_card_layer_reset = false;
static const ShapeCardSpread *g_card_spread = nullptr;

static void shape_card_spread_apply(Document &doc, const ShapeCardSpread &spread)
{
  const Layer *layer = layer_find(doc, spread.layer);
  const int si = layer ? drawing_shape_index(layer->drawing, spread.shape) : -1;
  if (si < 0) {
    return;
  }
  const Shape now = layer->drawing.shapes[size_t(si)];
  const Shape &was = spread.before;
  const ShapeCardLook *back = card_rest_find(spread.layer, spread.shape);
  for (const auto &[layer_id, shape_id] : spread.others) {
    Layer *other = layer_find(doc, layer_id);
    const int oi = other ? drawing_shape_index(other->drawing, shape_id) : -1;
    if (oi < 0) {
      continue;
    }
    Shape &to = other->drawing.shapes[size_t(oi)];
    if (now.has_fill != was.has_fill) {
      to.has_fill = now.has_fill;
    }
    if (now.has_outline != was.has_outline) {
      to.has_outline = now.has_outline;
    }
    if (now.fill_rule != was.fill_rule) {
      to.fill_rule = now.fill_rule;
    }
    if (now.line_align != was.line_align) {
      to.line_align = now.line_align;
    }
    if (now.use_parent_line != was.use_parent_line && to.parent != 0) {
      to.use_parent_line = now.use_parent_line;
    }
    const ShapeCardLook *own = back ? card_rest_find(layer_id, shape_id) : nullptr;
    const auto color = [&](Color &c, const Color &from, const Color &at, CardColor said, const Color *own_color) {
      if (said == CardColor::Back && own_color) {
        c = *own_color;
      }
      else if (!(at == from) || said == CardColor::Given) {
        c = color_taken(c, from, at);
      }
    };
    color(to.style.fill, was.style.fill, now.style.fill, g_card_fill, own ? &own->fill : nullptr);
    color(to.style.line, was.style.line, now.style.line, g_card_line, own ? &own->line : nullptr);
    if (now.style.line_width != was.style.line_width) {
      to.style.line_width = own && now.style.line_width == back->line_width ? own->line_width : now.style.line_width;
    }
    if (g_card_layer_reset) {
      if (const BrushSettings *saved = brush_preset_settings_find(doc, to.style.brush.preset)) {
        brush_layer_color_rgbs_copy(*saved, to.style.brush);
      }
    }
    else if (!(now.style.brush == was.style.brush)) {
      /* Only what changed: each keeps the rest of its own brush. A layer's colour is taken whole, not by its parts. */
      BrushSettings &brush = to.style.brush;
      brush_settings_apply_changes(was.style.brush, now.style.brush, brush);
      const ShapeLayerColors from = shape_layer_colors(was.style.brush), at = shape_layer_colors(now.style.brush);
      for (size_t i = 0; i < std::min(at.size(), brush.dual.tip.size() + 1); i++) {
        if (at[i] == from[i]) {
          continue;
        }
        const std::array<float, 3> &c = own && at[i] == back->layer_colors[i] ? own->layer_colors[i] : at[i];
        BrushSettings &b = i == 0 ? brush : brush.dual.tip[i - 1];
        b.layer_color_r = c[0];
        b.layer_color_g = c[1];
        b.layer_color_b = c[2];
      }
    }
  }
}

/* Before the card is drawn for `shape`: the other picked shapes, and the hook that copies its changes before a push. */
static void shape_card_spread_begin(Context &C, const Layer &layer, const Shape &shape, ShapeCardSpread &spread)
{
  spread.layer = layer.id;
  spread.shape = shape.id;
  spread.before = shape;
  g_card_fill = g_card_line = CardColor::Unsaid;
  g_card_layer_reset = false;
  g_card_spread = &spread;
  if (shape.parent != 0 || !C.undo) {
    return;
  }
  for (const Layer *l : editable_layers(C)) {
    if (!l->has_drawing()) {
      continue;
    }
    const std::vector<bool> picked = drawing_selected_shapes(l->drawing);
    for (size_t s = 0; s < picked.size(); s++) {
      const Shape &other = l->drawing.shapes[s];
      if (picked[s] && other.parent == 0 && !(l->id == layer.id && other.id == shape.id)) {
        spread.others.push_back({l->id, other.id});
      }
    }
  }
  if (spread.others.empty()) {
    return;
  }
  /* (A script's edit comes here with no window drawn.) */
  if (GImGui && GImGui->WithinFrameScope && GImGui->ActiveId == 0 && GImGui->OpenPopupStack.empty()) {
    card_rest_take(*C.document, spread);
  }
  spread.hook = C.undo->before_push;
  spread.hook_data = C.undo->before_push_data;
  C.undo->before_push = [](Document &doc, const std::function<const Document &()> &previous, void *data) {
    const ShapeCardSpread &s = *static_cast<const ShapeCardSpread *>(data);
    shape_card_spread_apply(doc, s);
    if (s.hook) {
      s.hook(doc, previous, s.hook_data);
    }
  };
  C.undo->before_push_data = &spread;
}

/* After the card: what changed since it began copied (a colour dragged shows on them all as it moves), the hook put back. */
static void shape_card_spread_end(Context &C, ShapeCardSpread &spread)
{
  g_card_spread = nullptr;
  if (spread.others.empty() || !C.undo) {
    return;
  }
  /* The picker going on from a colour something else set (undo): Esc now gives each shape the one it has. */
  if (GImGui && GImGui->WithinFrameScope && color_picker_began_again()) {
    card_rest_take(*C.document, spread);
  }
  shape_card_spread_apply(*C.document, spread);
  C.undo->before_push = spread.hook;
  C.undo->before_push_data = spread.hook_data;
}

/* What a sub shape is: its name, Operation and Smoothing (keyable); no look of its own, the shape it is under covers
 * the result. Its header's menu: Apply, Take Out of Parent. */
static void sub_shape_panel(Context &C, Layer &owner, VectorDrawing &drawing, Shape &shape)
{
  Document &doc = *C.document;
  const int s = drawing_shape_index(drawing, shape.id);
  const int p = drawing_shape_index(drawing, shape.parent);
  const std::string under = p >= 0 ? drawing.shapes[size_t(p)].name : std::string();
  const std::string header = "Sub Shape: " + (shape.name.empty() ? std::string("(unnamed)") : shape.name) + "  under " +
                             under;
  const OpArgs who = {{"layer", std::to_string(owner.id)}, {"shape", id_text(shape.id)}};
  std::string call;
  OpArgs args = who;
  const float panel_top = ImGui::GetCursorScreenPos().y;
  const bool open = ui_panel_begin_menu("Shape", header, "##sub_shape_menu", "Apply, or take it out of its parent");
  if (ImGui::BeginPopup("##sub_shape_menu")) {
    if (ImGui::MenuItem("Apply", "Ctrl A", false, !owner.is_reference())) {
      call = "mesh.shape_apply";
    }
    if (ImGui::IsItemHovered(ImGuiHoveredFlags_DelayNormal)) {
      ImGui::SetTooltip("Make it and the sub shapes below it part of the shape they are under");
    }
    if (ImGui::MenuItem("Take Out of Parent", nullptr, false, !owner.is_reference())) {
      call = "mesh.shape_parent_set";
    }
    ImGui::EndPopup();
  }
  if (open) {
    ui_row_label("Name");
    ImGui::BeginDisabled(owner.is_reference());
    ui_input_text("##name", &shape.name);
    ImGui::EndDisabled();
    if (ImGui::IsItemDeactivatedAfterEdit()) {
      C.undo->push("Rename Shape", doc);
    }

    ui_group_gap();
    ui_row_label("Operation");
    /* Its four pictures (the list's), each named in its tooltip. */
    static const std::string OP_TIP_TEXT[] = {
        std::string(SHAPE_OP_NAMES[0]) + ": " + SHAPE_OP_TIPS[0], std::string(SHAPE_OP_NAMES[1]) + ": " + SHAPE_OP_TIPS[1],
        std::string(SHAPE_OP_NAMES[2]) + ": " + SHAPE_OP_TIPS[2], std::string(SHAPE_OP_NAMES[3]) + ": " + SHAPE_OP_TIPS[3]};
    static const char *const OP_TIPS[] = {OP_TIP_TEXT[0].c_str(), OP_TIP_TEXT[1].c_str(), OP_TIP_TEXT[2].c_str(),
                                          OP_TIP_TEXT[3].c_str()};
    const auto op_icon = [](ImDrawList *dl, ImVec2 c, float, int k, ImU32 col) {
      ui_icon_centered(dl, SHAPE_OP_ICONS[k], c, std::round(ImGui::GetFrameHeight() * 0.76f), col);
    };
    ImGui::BeginDisabled(owner.is_reference());
    const int op = segmented("##operation", int(shape.op), 4, nullptr, OP_TIPS, op_icon);
    ImGui::EndDisabled();
    if (op >= 0 && op != int(shape.op)) {
      call = "mesh.shape_op_set";
      args["op"] = SHAPE_OP_IDS[op];
    }

    /* Smoothing: keyable, with its key button. Shown as it is dragged; one undo step when let go. */
    ImGui::TableNextRow();
    ImGui::TableSetColumnIndex(0);
    ImGui::AlignTextToFramePadding();
    ImGui::SetCursorPosX(ImGui::GetCursorPosX() + std::max(0.0f, ImGui::GetColumnWidth() - ImGui::CalcTextSize("Smoothing").x));
    ImGui::TextUnformatted("Smoothing");
    if (ImGui::IsItemHovered(ImGuiHoveredFlags_DelayNormal)) {
      ImGui::SetTooltip("Rounds the corners where its outline crosses the shape's");
    }
    ImGui::TableSetColumnIndex(1);
    const std::string path = "shapes[" + std::to_string(s) + "].smoothing";
    const int key_state = fields_key_state(doc, owner, {path});
    ImGui::SetNextItemWidth(ImGui::GetContentRegionAvail().x - ui_key_button_width());
    const int tint = ui_key_tint_push(key_state);
    static float drag_from = 0.0f;
    float smoothing = shape.smoothing;
    ImGui::BeginDisabled(owner.is_reference());
    if (ui_drag_float("##smoothing", &smoothing, 0.001f, 0.0f, SHAPE_SMOOTHING_MAX, "%.3f",
                      ImGuiSliderFlags_AlwaysClamp))
    {
      shape.smoothing = smoothing;
    }
    if (ImGui::IsItemActivated()) {
      drag_from = shape.smoothing;
    }
    ImGui::EndDisabled();
    ImGui::PopStyleColor(tint);
    if (std::string value; ui_number_kept(shape.smoothing, &value)) {
      shape.smoothing = drag_from;
      call = "mesh.shape_smoothing_set";
      args["value"] = value;
    }
    if (ui_key_button("##smoothing_key", key_state)) {
      call = "anim.keyframe_toggle";
      args = {{"layer", std::to_string(owner.id)}, {"paths", path}};
    }
    ui_flash_row(owner.id, path);
    ui_panel_end();
  }
  /* Over the panel, as over a modifier's box: Ctrl A applies it. */
  const ImVec2 wmin = ImGui::GetWindowPos();
  if (call.empty() && ImGui::IsWindowHovered(ImGuiHoveredFlags_ChildWindows) &&
      ImGui::IsMouseHoveringRect(ImVec2(wmin.x, panel_top),
                                 ImVec2(wmin.x + ImGui::GetWindowWidth(), ImGui::GetCursorScreenPos().y)) &&
      !ImGui::GetIO().WantTextInput && !ImGui::IsAnyItemActive() &&
      ImGui::IsKeyChordPressed(ImGuiMod_Ctrl | ImGuiKey_A, ImGuiInputFlags_None, ImGuiKeyOwner_Any))
  {
    call = "mesh.shape_apply";
  }
  if (!call.empty()) {
    operator_call(C, call, args);
  }
}

static void shared_mark(ImDrawList *dl, ImVec2 corner, float s);

/* A shape's look in the Shapes list: a disc of its fill ringed with its line colour, the disc or the ring left out when
 * it has no fill or no outline; `shared`, the shared material's mark. */
static void shape_swatch(ImDrawList *dl, ImVec2 c, float r, const Shape &shape, bool shared)
{
  const float ring = std::max(1.5f, r * 0.45f);
  const Color &f = shape.style.fill, &l = shape.style.line;
  if (shape.has_fill) {
    dl->AddCircleFilled(c, shape.has_outline ? r : r + ring * 0.5f, ImGui::ColorConvertFloat4ToU32(ImVec4(f.r, f.g, f.b, 1.0f)), 20);
  }
  if (shape.has_outline) {
    dl->AddCircle(c, r, ImGui::ColorConvertFloat4ToU32(ImVec4(l.r, l.g, l.b, 1.0f)), 20, ring);
  }
  if (shared) {
    shared_mark(dl, c + ImVec2(r * 1.05f, r * 1.05f), r * 0.95f);
  }
}
static std::vector<Layer *> layers_points_picked(Context &C, Layer *first);
static void points_mean_rows(Context &C, const std::vector<Layer *> &layers);
static void edge_panel(Context &C, VectorDrawing &drawing);

/* `driver_layer`, `driver_path`: what drives the row's X and Y (a shape's "shapes[<id>].position"), if
 * it can be driven. */
static void mean_position_row(Context &C, const char *label, VectorDrawing &drawing, const std::vector<int> &points,
                              const char *tooltip, const char *undo_name, bool posed = false,
                              uint64_t driver_layer = 0, const std::string &driver_path = std::string());

/* A factor slider: a bar filled as far as its value (0-1), the number in its middle; click or
 * drag to set it. True while it changes. */
static bool factor_slider(const char *id, float *value)
{
  return ui_slider_float(id, value, 0.0f, 1.0f, "%.3f");
}

/* The point group icon: a little grid of points, one corner lit. */
static void icon_point_group(ImDrawList *dl, ImVec2 c, float s)
{
  for (int y = -1; y <= 1; y++) {
    for (int x = -1; x <= 1; x++) {
      const bool lit = x == -1 && y == -1;
      dl->AddRectFilled(ImVec2(c.x + x * s * 0.62f - s * 0.2f, c.y + y * s * 0.62f - s * 0.2f),
                        ImVec2(c.x + x * s * 0.62f + s * 0.2f, c.y + y * s * 0.62f + s * 0.2f),
                        lit ? ui_col(UiColor::IconRowHover) : ui_col(UiColor::TextNote));
    }
  }
}

/* A padlock, shut when `locked` (the Layers editor's). */
static void icon_padlock(ImDrawList *dl, ImVec2 c, float s, bool locked)
{
  const ImU32 col = locked ? COL_MOD_ICON : ui_col(UiColor::PanelIconFaint);
  dl->AddRectFilled(c + ImVec2(-s * 0.6f, -s * 0.1f), c + ImVec2(s * 0.6f, s * 0.75f), col, 1.0f);
  const float shift = locked ? 0.0f : s * 0.45f;
  dl->PathArcTo(c + ImVec2(shift, -s * 0.15f), s * 0.38f, PI, 2.0f * PI, 8);
  dl->PathStroke(col, 0, 1.3f);
}

/* Point Groups, laid out as vertex groups are: the list (each row the group's icon, its name and
 * its lock; the active one lit; double-click a name to rename it; under it, the filter's arrow and the
 * grip that resizes it), beside it + and -, the specials menu and the up and down arrows; then Assign |
 * Remove and Select | Deselect, and the Weight Assign gives. */
static void point_groups_panel(Context &C, VectorDrawing &drawing)
{
  if (!ui_collapsing_header("Point Groups", true)) {
    return;
  }
  const ImGuiStyle &style = ImGui::GetStyle();
  const float h = ImGui::GetFrameHeight();
  const int n = int(drawing.groups.size());
  const int active = n ? std::clamp(drawing.active_group, 0, n - 1) : -1;
  /* The group being renamed and its name as typed; the list's height (rows) and its filter, kept
   * while Open Animate runs. */
  static int renaming = -1;
  static std::string typed;
  static float rows = 5.0f;
  static bool filter_open = false, sort_by_name = false;
  static std::string filter;

  const float row_h = ImGui::GetTextLineHeightWithSpacing() + 2.0f;
  const float bar_h = h * 0.75f;
  const float list_w = ImGui::GetContentRegionAvail().x - h - 6.0f;
  const ImVec2 box_min = ImGui::GetCursorScreenPos();
  ImDrawList *dl = ImGui::GetWindowDrawList();
  dl->ChannelsSplit(2);
  dl->ChannelsSetCurrent(1);
  ImGui::BeginGroup();
  /* The rows, filtered (any part of the name, any case) and, with the filter's sort, by name. */
  std::vector<int> order;
  std::string needle = filter;
  std::transform(needle.begin(), needle.end(), needle.begin(), [](unsigned char ch) { return char(std::tolower(ch)); });
  for (int i = 0; i < n; i++) {
    if (needle.empty() || search_matches(drawing.groups[size_t(i)].name, needle)) {
      order.push_back(i);
    }
  }
  if (sort_by_name) {
    std::stable_sort(order.begin(), order.end(),
                     [&](int a, int b) { return drawing.groups[size_t(a)].name < drawing.groups[size_t(b)].name; });
  }
  ImGui::PushStyleColor(ImGuiCol_ChildBg, IM_COL32(0, 0, 0, 0));
  if (ImGui::BeginChild("##point_groups", ImVec2(list_w, rows * row_h + 4.0f), ImGuiChildFlags_None)) {
    /* The rows' icons and names go on the list's own drawing, over its highlight. */
    ImDrawList *list_dl = ImGui::GetWindowDrawList();
    ImGui::PushStyleVar(ImGuiStyleVar_ItemSpacing, ImVec2(style.ItemSpacing.x, 2.0f));
    ImGui::SetCursorPos(ImVec2(4.0f, 4.0f));
    ImGui::Dummy(ImVec2(0.0f, 0.0f));
    for (const int i : order) {
      const PointGroup &g = drawing.groups[size_t(i)];
      ImGui::PushID(i);
      ImGui::SetCursorPosX(4.0f);
      const ImVec2 r0 = ImGui::GetCursorScreenPos();
      const float row_w = ImGui::GetContentRegionAvail().x - 4.0f;
      const float icon = row_h * 0.32f;
      if (renaming == i) {
        ImGui::SetCursorScreenPos(ImVec2(r0.x + row_h, r0.y));
        ImGui::SetNextItemWidth(row_w - row_h * 2.0f);
        if (!ImGui::IsAnyItemActive()) {
          ImGui::SetKeyboardFocusHere();
        }
        ui_input_text("##rename", &typed, ImGuiInputTextFlags_AutoSelectAll);
        if (ImGui::IsItemDeactivated()) {
          if (!ImGui::IsKeyPressed(ImGuiKey_Escape) && typed != g.name) {
            operator_call(C, "mesh.point_group_set", {{"index", std::to_string(i)}, {"name", typed}});
          }
          renaming = -1;
        }
        icon_point_group(list_dl, ImVec2(r0.x + row_h * 0.5f, r0.y + row_h * 0.5f), icon);
      }
      else {
        ImGui::PushStyleColor(ImGuiCol_Header, ui_col(UiColor::AccentFill));
        ImGui::PushStyleColor(ImGuiCol_HeaderHovered, ui_col(UiColor::ListRowPicked));
        const bool clicked = ImGui::Selectable("##group", i == active,
                                               ImGuiSelectableFlags_AllowDoubleClick | ImGuiSelectableFlags_AllowOverlap,
                                               ImVec2(row_w, row_h - 2.0f));
        ImGui::PopStyleColor(2);
        if (clicked) {
          if (ImGui::IsMouseDoubleClicked(ImGuiMouseButton_Left)) {
            renaming = i;
            typed = g.name;
          }
          else if (i != active) {
            operator_call(C, "mesh.point_group_set", {{"index", std::to_string(i)}, {"active", "1"}});
          }
        }
        const bool row_hovered = ImGui::IsItemHovered(ImGuiHoveredFlags_DelayNormal);
        icon_point_group(list_dl, ImVec2(r0.x + row_h * 0.5f, r0.y + (row_h - 2.0f) * 0.5f), icon);
        list_dl->AddText(ImVec2(r0.x + row_h + 2.0f, r0.y + (row_h - 2.0f - ImGui::GetTextLineHeight()) * 0.5f),
                         ImGui::GetColorU32(ImGuiCol_Text), g.name.c_str());
        /* The lock, at the row's right: click it to lock or unlock the group. */
        const ImVec2 lock_at(r0.x + row_w - row_h, r0.y);
        ImGui::SetCursorScreenPos(lock_at);
        if (ImGui::InvisibleButton("##lock", ImVec2(row_h, row_h - 2.0f))) {
          operator_call(C, "mesh.point_group_set", {{"index", std::to_string(i)}, {"lock", g.locked ? "0" : "1"}});
        }
        const bool lock_hovered = ImGui::IsItemHovered();
        icon_padlock(list_dl, ImVec2(lock_at.x + row_h * 0.5f, lock_at.y + (row_h - 2.0f) * 0.5f), row_h * 0.3f,
                     g.locked);
        if (lock_hovered) {
          ImGui::SetTooltip(g.locked ? "Locked: Assign and Remove leave it alone. Click to unlock it"
                                     : "Lock it, so Assign and Remove leave it alone");
        }
        else if (row_hovered) {
          ImGui::SetTooltip("%s: %d points. Double-click to rename",
                            g.name.c_str(), int(g.weights.size()));
        }
      }
      ImGui::PopID();
    }
    ImGui::PopStyleVar();
  }
  ImGui::EndChild();
  ImGui::PopStyleColor();
  /* Under the list: the filter's arrow at the left, the grip that resizes the list in the middle. */
  const ImVec2 bar = ImGui::GetCursorScreenPos();
  if (ImGui::InvisibleButton("##filter", ImVec2(bar_h, bar_h))) {
    filter_open = !filter_open;
  }
  if (ImGui::IsItemHovered(ImGuiHoveredFlags_DelayNormal)) {
    ImGui::SetTooltip("Filter the list");
  }
  ImGui::RenderArrow(dl, ImVec2(bar.x + bar_h * 0.25f, bar.y + bar_h * 0.15f), ui_col(UiColor::PanelArrow),
                     filter_open ? ImGuiDir_Down : ImGuiDir_Right, 0.6f);
  ImGui::SameLine(0, 0);
  ImGui::SetCursorScreenPos(ImVec2(bar.x + list_w * 0.5f - h * 0.5f, bar.y));
  ImGui::InvisibleButton("##grip", ImVec2(h, bar_h));
  const bool grip = ImGui::IsItemHovered() || ImGui::IsItemActive();
  if (ImGui::IsItemActive()) {
    rows = std::clamp(rows + ImGui::GetIO().MouseDelta.y / row_h, 2.0f, 30.0f);
  }
  if (grip) {
    ImGui::SetMouseCursor(ImGuiMouseCursor_ResizeNS);
  }
  for (int k = 0; k < 3; k++) {
    for (int r = 0; r < 2; r++) {
      dl->AddCircleFilled(ImVec2(bar.x + list_w * 0.5f - h * 0.18f + k * h * 0.18f, bar.y + bar_h * 0.38f + r * h * 0.16f),
                          1.1f, grip ? COL_MOD_ICON : ui_col(UiColor::Grip));
    }
  }
  if (filter_open) {
    ImGui::SetCursorScreenPos(ImVec2(bar.x + 4.0f, bar.y + bar_h));
    ImGui::SetNextItemWidth(list_w - h * 2.0f - 12.0f);
    ui_input_text_hint("##filter_text", "Filter by name", &filter);
    ImGui::SameLine(0, 2);
    if (sort_by_name) {
      ImGui::PushStyleColor(ImGuiCol_Button, ImGui::GetStyleColorVec4(ImGuiCol_ButtonActive));
    }
    if (ui_button("A-Z", h * 2.0f)) {
      sort_by_name = !sort_by_name;
    }
    if (sort_by_name) {
      ImGui::PopStyleColor();
    }
    if (ImGui::IsItemHovered(ImGuiHoveredFlags_DelayNormal)) {
      ImGui::SetTooltip("Sort the list by name");
    }
  }
  ImGui::EndGroup();
  const ImVec2 box_max(box_min.x + list_w, ImGui::GetItemRectMax().y + 3.0f);
  dl->ChannelsSetCurrent(0);
  dl->AddRectFilled(box_min, box_max, ui_col(UiColor::ListBack), 4.0f);
  dl->AddRect(box_min, box_max, ui_col(UiColor::BoxInset), 4.0f);
  dl->ChannelsMerge();

  /* Beside it: +, -, the menu, then up and down. */
  ImGui::SetCursorScreenPos(ImVec2(box_min.x + list_w + 6.0f, box_min.y));
  ImGui::BeginGroup();
  ImGui::PushStyleVar(ImGuiStyleVar_ItemSpacing, ImVec2(style.ItemSpacing.x, 1.0f));
  if (ui_icon_button("+##add_group", "plus", h, h)) {
    operator_call(C, "mesh.point_group_add");
  }
  if (ImGui::IsItemHovered(ImGuiHoveredFlags_DelayNormal)) {
    ImGui::SetTooltip("Add a point group");
  }
  ImGui::BeginDisabled(n == 0);
  if (ui_icon_button("-##remove_group", "minus", h, h)) {
    operator_call(C, "mesh.point_group_remove");
  }
  if (ImGui::IsItemHovered(ImGuiHoveredFlags_DelayNormal | ImGuiHoveredFlags_AllowWhenDisabled)) {
    ImGui::SetTooltip("Remove the active point group (its points stay)");
  }
  ImGui::Dummy(ImVec2(h, h * 0.3f));
  const ImVec2 menu_at = ImGui::GetCursorScreenPos();
  if (ImGui::Button("##group_menu", ImVec2(h, h))) {
    ui_dropdown_open("##point_group_menu");
  }
  ImGui::RenderArrow(dl, ImVec2(menu_at.x + h * 0.25f, menu_at.y + h * 0.25f), COL_MOD_ICON, ImGuiDir_Down, 0.75f);
  if (ImGui::IsItemHovered(ImGuiHoveredFlags_DelayNormal | ImGuiHoveredFlags_AllowWhenDisabled)) {
    ImGui::SetTooltip("Point group specials");
  }
  ImGui::Dummy(ImVec2(h, h * 0.3f));
  const ImVec2 up_at = ImGui::GetCursorScreenPos();
  ImGui::BeginDisabled(active <= 0);
  if (ImGui::Button("##group_up", ImVec2(h, h))) {
    operator_call(C, "mesh.point_group_move", {{"direction", "-1"}});
  }
  ImGui::EndDisabled();
  ImGui::RenderArrow(dl, ImVec2(up_at.x + h * 0.25f, up_at.y + h * 0.22f), COL_MOD_ICON, ImGuiDir_Up, 0.75f);
  const ImVec2 down_at = ImGui::GetCursorScreenPos();
  ImGui::BeginDisabled(active < 0 || active >= n - 1);
  if (ImGui::Button("##group_down", ImVec2(h, h))) {
    operator_call(C, "mesh.point_group_move", {{"direction", "1"}});
  }
  ImGui::EndDisabled();
  ImGui::RenderArrow(dl, ImVec2(down_at.x + h * 0.25f, down_at.y + h * 0.28f), COL_MOD_ICON, ImGuiDir_Down, 0.75f);
  ImGui::EndDisabled();
  ImGui::PopStyleVar();
  ImGui::EndGroup();
  if (ImGui::BeginPopup("##point_group_menu")) {
    const bool any_selected = std::any_of(drawing.points.begin(), drawing.points.end(),
                                          [](const MeshPoint &p) { return p.selected; });
    if (ImGui::MenuItem("Sort by Name")) {
      operator_call(C, "mesh.point_group_sort");
    }
    if (ImGui::MenuItem("Copy Point Group")) {
      operator_call(C, "mesh.point_group_copy");
    }
    ImGui::Separator();
    if (ImGui::MenuItem("Remove from All Groups", nullptr, false, any_selected)) {
      operator_call(C, "mesh.point_group_unassign_all");
    }
    if (ImGui::MenuItem("Delete All Unlocked Groups")) {
      operator_call(C, "mesh.point_group_remove_all", {{"unlocked", "1"}});
    }
    if (ImGui::MenuItem("Delete All Groups")) {
      operator_call(C, "mesh.point_group_remove_all");
    }
    ImGui::Separator();
    if (ImGui::MenuItem("Lock All")) {
      operator_call(C, "mesh.point_group_lock_all", {{"lock", "1"}});
    }
    if (ImGui::MenuItem("Unlock All")) {
      operator_call(C, "mesh.point_group_lock_all", {{"lock", "0"}});
    }
    ImGui::EndPopup();
  }
  ImGui::SetCursorScreenPos(ImVec2(box_min.x, std::max(box_max.y, ImGui::GetItemRectMax().y) + style.ItemSpacing.y));
  ImGui::Dummy(ImVec2(0.0f, 0.0f));
  if (n == 0) {
    return;
  }

  /* Assign | Remove, then Select | Deselect: two joined pairs on one row. */
  static float weight = 1.0f;
  const bool any_selected = std::any_of(drawing.points.begin(), drawing.points.end(),
                                        [](const MeshPoint &p) { return p.selected; });
  const bool locked = drawing.groups[size_t(active)].locked;
  const float gap = 8.0f;
  const float w = (ImGui::GetContentRegionAvail().x - gap - 2.0f) * 0.25f;
  ImGui::PushStyleVar(ImGuiStyleVar_ItemSpacing, ImVec2(1.0f, style.ItemSpacing.y));
  ImGui::BeginDisabled(!any_selected || locked);
  if (ImGui::Button("Assign", ImVec2(w, 0))) {
    char text[32];
    std::snprintf(text, sizeof(text), "%g", double(weight));
    operator_call(C, "mesh.point_group_assign", {{"weight", text}});
  }
  if (ImGui::IsItemHovered(ImGuiHoveredFlags_DelayNormal | ImGuiHoveredFlags_AllowWhenDisabled)) {
    ImGui::SetTooltip(locked ? "The active group is locked" : any_selected ? "Put the selected points in the active group, with the Weight below"
                                                                          : "Select points to put them in the group");
  }
  ImGui::SameLine();
  if (ImGui::Button("Remove", ImVec2(w, 0))) {
    operator_call(C, "mesh.point_group_unassign");
  }
  if (ImGui::IsItemHovered(ImGuiHoveredFlags_DelayNormal | ImGuiHoveredFlags_AllowWhenDisabled)) {
    ImGui::SetTooltip(locked ? "The active group is locked" : "Take the selected points out of the active group");
  }
  ImGui::EndDisabled();
  ImGui::SameLine(0, gap);
  if (ImGui::Button("Select", ImVec2(w, 0))) {
    operator_call(C, "mesh.point_group_select");
  }
  if (ImGui::IsItemHovered(ImGuiHoveredFlags_DelayNormal)) {
    ImGui::SetTooltip("Select the active group's points (adding to the selection)");
  }
  ImGui::SameLine();
  if (ImGui::Button("Deselect", ImVec2(w, 0))) {
    operator_call(C, "mesh.point_group_deselect");
  }
  if (ImGui::IsItemHovered(ImGuiHoveredFlags_DelayNormal)) {
    ImGui::SetTooltip("Deselect the active group's points");
  }
  ImGui::PopStyleVar();
  /* Weight: a label on the left, a filled bar on the right. */
  ImGui::Spacing();
  const float column = ImGui::GetContentRegionAvail().x * 0.4f;
  const float label_w = ImGui::CalcTextSize("Weight").x;
  ImGui::SetCursorPosX(ImGui::GetCursorPosX() + column - label_w - style.ItemSpacing.x);
  ImGui::AlignTextToFramePadding();
  ImGui::TextUnformatted("Weight");
  ImGui::SameLine(0, style.ItemSpacing.x);
  ImGui::SetNextItemWidth(-1);
  factor_slider("##weight", &weight);
  if (ImGui::IsItemHovered(ImGuiHoveredFlags_DelayNormal)) {
    ImGui::SetTooltip("The weight Assign gives the points (0-1). Shift drags finely");
  }
}

static void drawing_tab(Context &C, bool shapes_tab)
{
  Document &doc = *C.document;
  Layer *active = document_active_layer(doc);
  if (!active || !active->has_drawing()) {
    ImGui::TextDisabled("Select a vector layer to see its shapes.");
    return;
  }
  Layer *layer = nullptr;
  VectorDrawing *drawing = editable_drawing(C, &layer);
  const VectorDrawing &shown = layer_drawing(doc, *active);
  if (!shapes_tab) {
    ImGui::TextDisabled("%d points, %d curves, %d shapes", int(shown.points.size()), int(shown.curves.size()),
                        int(shown.shapes.size()));
  }
  if (!drawing) {
    ImGui::TextDisabled("The layer is locked.");
    return;
  }
  /* A reference (a copy): its looks change here as on any layer; changes show teal. */
  const bool reference = active->is_reference();
  if (!shapes_tab) {
    if (reference) {
      /* Only where its points are (with Points: Editable); widths, corners and handle types follow the
       * original. */
      std::vector<int> picked;
      bool moved = false;
      for (int i = 0; i < int(drawing->points.size()); i++) {
        if (drawing->points[i].selected) {
          picked.push_back(i);
          const uint64_t id = drawing->points[i].id;
          moved |= active->reference.points.count(id) > 0 ||
                   std::any_of(active->reference.handles.begin(), active->reference.handles.end(),
                               [&](const auto &e) { return e.first.point == id; });
        }
      }
      if (active->reference.edit_points && !picked.empty() && ui_panel_begin("Selected Points")) {
        const bool on = changed_begin(moved);
        mean_position_row(C, "Mean Position", *drawing, picked, "The middle of the selected points; changing it moves them all",
                          "Move Points");
        changed_end(C, on, "##changed_points", {{{"kind", "SELECTED"}}}, {{{"kind", "SELECTED"}}});
        ui_panel_end();
      }
      return;
    }
    point_groups_panel(C, *drawing);
    selected_points_panel(C, layers_points_picked(C, layer));
    return;
  }

  /* Shapes of every picked layer being edited (multi-layer editing), each layer's top first like the
   * layer list, under its name when there are several. The highlight follows the viewport: a shape
   * is selected when any of its points is, and clicking one here selects its points. Dragging a
   * shape onto another of its layer moves it, with the others picked there when it is picked, to that place in the
   * stacking order. */
  std::vector<Layer *> listed = editable_layers(C);
  std::erase_if(listed, [](const Layer *l) { return !l->has_drawing(); });
  struct ShapeRef {
    int layer = -1;
    int shape = -1;
  };
  /* A shape clicked in the list, picked after the list is drawn: the undo step it makes rebuilds a
   * reference's drawing, which would pull the shapes out from under the rows still being drawn. */
  ShapeRef clicked;
  /* How it was clicked, as a layer in the Layers editor: plain picks just it, Ctrl adds it (or, picked, unpicks it),
   * Shift picks the rows from the active shape to it. A plain press on one of several picked may start dragging them
   * all: it only makes it the active one (Keep), and picks just it if the button comes up without a drag. */
  enum class ClickHow { Only, Toggle, Range, Keep };
  static uint64_t only_on_release_layer = 0, only_on_release_shape = 0;
  ClickHow clicked_how = ClickHow::Only;
  /* The shape rows in the order the list shows them, for Shift's range. */
  std::vector<ShapeRef> row_order;
  /* A shape deleted from its row's right-click menu (its layer and id), after the list. */
  uint64_t delete_layer = 0, delete_shape = 0;
  uint64_t make_active = 0;
  /* A tree operator a row asked for (its eye, its Operation, a drop, its menu), after the list. */
  std::string tree_call;
  OpArgs tree_args;
  /* The shape the panels below show: the active shape (the last clicked) while it's selected, else the
   * topmost selected one, in the first listed layer that has one (the active layer comes first). Its
   * row is marked as the active one. */
  ShapeRef shown_shape;
  for (int li = 0; li < int(listed.size()) && shown_shape.layer < 0; li++) {
    if (listed[size_t(li)]->id != doc.active_shape_layer) {
      continue;
    }
    const VectorDrawing &d = listed[size_t(li)]->drawing;
    const int s = drawing_shape_index(d, doc.active_shape);
    if (s >= 0 && drawing_selected_shapes(d)[size_t(s)]) {
      shown_shape = {li, s};
    }
  }
  for (int li = 0; li < int(listed.size()) && shown_shape.layer < 0; li++) {
    const std::vector<bool> picked_shapes = drawing_selected_shapes(listed[size_t(li)]->drawing);
    for (int s = 0; s < int(picked_shapes.size()); s++) {
      if (picked_shapes[s]) {
        shown_shape = {li, s};
      }
    }
  }
  if (ui_collapsing_header("Shapes", true)) {
    /* As the Layers editor's tree: each row's fold arrow, icon and name a step in from its parent's,
     * a line from under an open row's arrow down beside what is under it. With several layers picked, each layer's
     * row holds its shapes; a shape's sub shapes are under it. Striped and sized by its grip, as Masking Layers. */
    const ImGuiStyle &style = ImGui::GetStyle();
    const float h = ImGui::GetFrameHeight();
    const bool several = listed.size() > 1;
    /* What is folded, for this session: a layer's shapes, a shape's sub shapes. */
    static std::set<uint64_t> folded_layers;
    static std::set<std::pair<uint64_t, uint64_t>> folded_shapes;
    struct ListRow {
      int layer = -1;
      /* -1: the layer's own row. */
      int shape = -1;
      int depth = 0;
    };
    std::vector<ListRow> list_rows;
    std::vector<std::vector<bool>> picked_by_layer(listed.size());
    for (int li = 0; li < int(listed.size()); li++) {
      const Layer &owner = *listed[size_t(li)];
      const VectorDrawing &d = owner.drawing;
      picked_by_layer[size_t(li)] = drawing_selected_shapes(d);
      if (several) {
        list_rows.push_back({li, -1, 0});
        if (folded_layers.count(owner.id)) {
          continue;
        }
      }
      std::vector<bool> seen(d.shapes.size(), false);
      const std::function<void(int, int)> add = [&](int s, int depth) {
        if (seen[size_t(s)]) {
          return;
        }
        seen[size_t(s)] = true;
        list_rows.push_back({li, s, depth});
        if (folded_shapes.count({owner.id, d.shapes[size_t(s)].id})) {
          return;
        }
        /* The top one first, as the stacking order runs. */
        const std::vector<int> kids = shape_children(d, d.shapes[size_t(s)].id);
        for (auto it = kids.rbegin(); it != kids.rend(); ++it) {
          add(*it, depth + 1);
        }
      };
      for (int s = int(d.shapes.size()) - 1; s >= 0; s--) {
        if (d.shapes[size_t(s)].parent == 0) {
          add(s, several ? 1 : 0);
        }
      }
    }
    for (const ListRow &row : list_rows) {
      if (row.shape >= 0) {
        row_order.push_back({row.layer, row.shape});
      }
    }
    int picked_count = 0;
    for (const std::vector<bool> &of_layer : picked_by_layer) {
      picked_count += int(std::count(of_layer.begin(), of_layer.end(), true));
    }
    /* What dragging row `s` of listed layer `li` moves: every picked shape of that layer when it is picked itself, a
     * sub shape along with the picked one it is under. */
    const auto dragged_shapes = [&](int li, int s) {
      const std::vector<bool> &of_layer = picked_by_layer[size_t(li)];
      std::vector<int> moving;
      for (int i = 0; i < int(of_layer.size()); i++) {
        if (i == s || (of_layer[size_t(i)] && of_layer[size_t(s)])) {
          moving.push_back(i);
        }
      }
      return shapes_topmost(listed[size_t(li)]->drawing, std::move(moving));
    };
    const bool none_yet = !several && !listed.empty() && listed[0]->drawing.shapes.empty();
    /* As tall as its rows (a spare one under them for the grip) up to the height its grip gives it, then scrolled. */
    static float chosen_h = 0.0f;
    const float side_gap = std::round(ui_space(6.0f));
    const float min_h = h * 3.0f;
    const float content_h = float(list_rows.size() + (none_yet ? 1 : 0) + 1) * h;
    const float max_h = chosen_h > 0.0f ? chosen_h : h * (several ? 14.0f : 10.0f);
    const bool scrolls = content_h > max_h + 0.5f;
    const float shown_h = std::round(scrolls || chosen_h > 0.0f ? max_h : std::max(content_h, min_h));
    const float list_outer_w = std::max(h * 4.0f, ImGui::GetContentRegionAvail().x - h - side_gap);
    const ImVec2 list_min = ImGui::GetCursorScreenPos();
    ImGui::PushStyleColor(ImGuiCol_ChildBg, COL_LIST_BG);
    ImGui::BeginChild("##shapes", ImVec2(list_outer_w, shown_h), ImGuiChildFlags_None,
                      scrolls ? ImGuiWindowFlags_None : ImGuiWindowFlags_NoScrollbar | ImGuiWindowFlags_NoScrollWithMouse);
    ImGui::PopStyleColor();
    ImDrawList *rows_dl = ImGui::GetWindowDrawList();
    const float list_w = ImGui::GetContentRegionAvail().x;
    const ImU32 arrow_col = ui_col(UiColor::ListIconQuiet);
    const float arrow_size = std::round(ui_space(12.0f)), icon_size = std::round(ui_space(16.0f));
    int stripe = 0;
    /* Each row's top, for the tree's lines drawn over the shades once all are down. */
    std::vector<float> row_tops;
    /* The line where a drag would drop, drawn over the rows too (the next row's shade would cover it). */
    ImVec2 drop_line_from, drop_line_to;
    bool drop_line = false;
    const float rows_left = ImGui::GetCursorScreenPos().x;
    /* Where a row's fold arrow, icon and name go (the Layers editor's steps). */
    const auto row_x = [&](float left, int depth) { return left + 8.0f + float(depth) * h * 0.8f; };
    for (size_t i = 0; i < list_rows.size(); i++) {
      const ListRow &r = list_rows[i];
      Layer &owner = *listed[size_t(r.layer)];
      VectorDrawing &shapes_of = owner.drawing;
      const ImVec2 row_at = ImGui::GetCursorScreenPos();
      row_tops.push_back(row_at.y);
      const ImVec2 row_end = row_at + ImVec2(list_w, h);
      rows_dl->AddRectFilled(row_at, row_end, stripe++ % 2 == 0 ? COL_LIST_BG : COL_LIST_ALT);
      const float x = row_x(row_at.x, r.depth);
      const float cy = row_at.y + h * 0.5f;
      const float arrow_x = std::floor(x + h * 0.35f) + 0.5f;
      const ImVec2 icon_c(x + h * 1.1f, cy);
      const float name_x = x + h * 1.6f;
      ImGui::PushID(int(owner.id));
      ImGui::PushStyleColor(ImGuiCol_Header, 0u);
      ImGui::PushStyleColor(ImGuiCol_HeaderHovered, 0u);
      ImGui::PushStyleColor(ImGuiCol_HeaderActive, 0u);
      if (r.shape < 0) {
        /* The layer: clicking it makes it the active layer; its arrow folds its shapes. */
        ImGui::PushID("##layer_row");
        const bool is_active = owner.id == doc.active_layer;
        ImGui::SetNextItemAllowOverlap();
        if (ImGui::Selectable("##layer", false, int(ImGuiSelectableFlags_AllowOverlap) | int(ImGuiSelectableFlags_NoPadWithHalfSpacing),
                              ImVec2(list_w, h)))
        {
          make_active = owner.id;
        }
        if (ImGui::IsItemHovered()) {
          rows_dl->AddRectFilled(row_at, row_end, COL_LIST_HOVER);
        }
        if (ImGui::IsItemHovered(ImGuiHoveredFlags_DelayNormal)) {
          ImGui::SetTooltip(is_active ? "The active layer" : "Click: make %s the active layer", owner.name.c_str());
        }
        const bool folded = folded_layers.count(owner.id) > 0;
        if (!owner.drawing.shapes.empty()) {
          ImGui::SetCursorScreenPos(ImVec2(x, row_at.y));
          if (ImGui::InvisibleButton("##fold", ImVec2(h * 0.7f, h))) {
            if (folded) {
              folded_layers.erase(owner.id);
            }
            else {
              folded_layers.insert(owner.id);
            }
          }
          ui_icon_centered(rows_dl, folded ? "arrow_right" : "arrow_down", ImVec2(arrow_x, cy), arrow_size, arrow_col);
        }
        ui_icon_centered(rows_dl, owner.is_gradient() ? "tab_gradient" : owner.is_text() ? "tab_text" : "tab_vector", icon_c,
                         icon_size, owner.is_reference() ? ICON_COL_LAYER : ICON_COL_DATA);
        rows_dl->AddText(ImVec2(name_x, row_at.y + style.FramePadding.y),
                         is_active ? ui_col(UiColor::TextPicked) : ui_col(UiColor::TextPath), owner.name.c_str());
        ImGui::PopID();
      }
      else {
        const int s = r.shape;
        Shape &shape = shapes_of.shapes[size_t(s)];
        ImGui::PushID(int(shape.id));
        const bool sub = shape.parent != 0;
        const bool has_kids = !shape_children(shapes_of, shape.id).empty();
        const bool picked = picked_by_layer[size_t(r.layer)][size_t(s)];
        const bool is_shown = r.layer == shown_shape.layer && s == shown_shape.shape;
        ImGui::SetNextItemAllowOverlap();
        ImGui::Selectable("##shape", picked, int(ImGuiSelectableFlags_AllowOverlap) | int(ImGuiSelectableFlags_NoPadWithHalfSpacing),
                          ImVec2(list_w, h));
        /* On the press, as the Layers editor's rows. */
        if (ImGui::IsItemClicked(ImGuiMouseButton_Left)) {
          clicked = {r.layer, s};
          const ImGuiIO &io = ImGui::GetIO();
          clicked_how = io.KeyShift && !io.KeyCtrl      ? ClickHow::Range
                        : io.KeyCtrl                      ? ClickHow::Toggle
                        : picked && picked_count > 1 ? ClickHow::Keep
                                                          : ClickHow::Only;
          only_on_release_layer = clicked_how == ClickHow::Keep ? owner.id : 0;
          only_on_release_shape = clicked_how == ClickHow::Keep ? shape.id : 0;
        }
        if (only_on_release_shape == shape.id && only_on_release_layer == owner.id && ImGui::IsItemDeactivated()) {
          const ImGuiIO &io = ImGui::GetIO();
          const bool dragged = io.MouseDragMaxDistanceSqr[0] > io.MouseDragThreshold * io.MouseDragThreshold;
          if (!dragged && !ImGui::GetDragDropPayload()) {
            clicked = {r.layer, s};
            clicked_how = ClickHow::Only;
          }
          only_on_release_layer = only_on_release_shape = 0;
        }
        const bool row_hovered = ImGui::IsItemHovered();
        /* Icons on a picked row, in a high contrast theme in the colours made for its fill. */
        const auto on_row = [&](ImU32 otherwise) {
          return is_shown || picked ? ui_contrast_or(picked_row_text(is_shown, false), otherwise) : otherwise;
        };
        /* The one the card below shows is the active row; the others selected are picked. */
        if (is_shown || picked) {
          rows_dl->AddRectFilled(row_at, row_end, is_shown ? COL_LIST_ACTIVE : COL_LIST_PICKED);
        }
        else if (row_hovered) {
          rows_dl->AddRectFilled(row_at, row_end, COL_LIST_HOVER);
        }
        if (ImGui::IsItemHovered(ImGuiHoveredFlags_DelayNormal)) {
          ImGui::SetTooltip(is_shown ? "Shown in the card below (right-click: its menu)"
                                     : "Click to select (Ctrl toggles, Shift extends); drag onto a shape to nest it");
        }
        const OpArgs who = {{"layer", std::to_string(owner.id)}, {"shape", id_text(shape.id)}};
        if (sub && ImGui::IsWindowHovered() && ImGui::IsMouseHoveringRect(row_at, row_end) &&
            !ImGui::GetIO().WantTextInput && !ImGui::IsAnyItemActive() &&
            ImGui::IsKeyChordPressed(ImGuiMod_Ctrl | ImGuiKey_A, ImGuiInputFlags_None, ImGuiKeyOwner_Any))
        {
          tree_call = "mesh.shape_apply";
          tree_args = who;
        }
        /* Right-click: delete just this shape (its curve and points stay for the others on them); a sub shape's
         * Apply and Take Out of Parent. */
        if (ImGui::BeginPopupContextItem("##shape_menu")) {
          ImGui::TextDisabled("%s", shape.name.empty() ? "Shape" : shape.name.c_str());
          ImGui::Separator();
          if (sub) {
            if (ImGui::MenuItem("Apply", "Ctrl A", false, !owner.is_reference())) {
              tree_call = "mesh.shape_apply";
              tree_args = who;
            }
            if (ImGui::MenuItem("Take Out of Parent", nullptr, false, !owner.is_reference())) {
              tree_call = "mesh.shape_parent_set";
              tree_args = who;
            }
          }
          if (ImGui::MenuItem("Delete Shape", nullptr, false, !owner.is_reference())) {
            delete_layer = owner.id;
            delete_shape = shape.id;
          }
          if (owner.is_reference() && ImGui::IsItemHovered(ImGuiHoveredFlags_AllowWhenDisabled)) {
            ImGui::SetTooltip("A copy keeps its original's shapes: hide them in the Reference tab");
          }
          ImGui::EndPopup();
        }
        if (ImGui::BeginDragDropSource()) {
          const int payload[2] = {r.layer, s};
          ImGui::SetDragDropPayload("OANIM_SHAPE", payload, sizeof(payload));
          if (const size_t count = dragged_shapes(r.layer, s).size(); count > 1) {
            ImGui::Text("%d shapes", int(count));
          }
          else {
            ImGui::TextUnformatted(shape.name.empty() ? "Shape" : shape.name.c_str());
          }
          ImGui::EndDragDropSource();
        }
        if (ImGui::BeginDragDropTarget()) {
          /* The list is top first: the upper part drops above this shape (stacked over it), the lower part below
           * it, the middle under it as a sub shape (both closed). A row showing sub shapes under it takes all but
           * its upper part as a drop into it. Only within its own layer, and never by or into what is dragged. */
          const ImGuiPayload *peek = ImGui::GetDragDropPayload();
          const bool same_layer = peek && peek->IsDataType("OANIM_SHAPE") && static_cast<const int *>(peek->Data)[0] == r.layer;
          const int from = same_layer ? static_cast<const int *>(peek->Data)[1] : -1;
          const std::vector<int> moving = from >= 0 && from < int(shapes_of.shapes.size()) ? dragged_shapes(r.layer, from) :
                                                                                             std::vector<int>();
          const bool onto_itself = std::any_of(moving.begin(), moving.end(), [&](int m) {
            return m == s || shape_is_under(shapes_of, s, shapes_of.shapes[size_t(m)].id);
          });
          if (!moving.empty() && !onto_itself && !owner.is_reference()) {
            const bool can_into = shape_closed_all(shapes_of, shape) && std::all_of(moving.begin(), moving.end(), [&](int m) {
              return shape_closed_all(shapes_of, shapes_of.shapes[size_t(m)]);
            });
            const float y = (ImGui::GetIO().MousePos.y - row_at.y) / std::max(1.0f, h);
            const bool open_kids = has_kids && !folded_shapes.count({owner.id, shape.id});
            const char *place = can_into ? (y < 0.3f ? "ABOVE" : (y > 0.7f && !open_kids) ? "BELOW" : "INTO")
                                         : (y < 0.5f ? "ABOVE" : "BELOW");
            if (std::string(place) == "INTO") {
              ImGui::GetWindowDrawList()->AddRect(row_at, row_end, UI_DROP_LINE_COLOR, 3.0f, 0, 2.0f);
            }
            else {
              const float line_y = std::string(place) == "ABOVE" ? row_at.y : row_end.y;
              drop_line_from = ImVec2(x, line_y);
              drop_line_to = ImVec2(row_end.x, line_y);
              drop_line = true;
            }
            if (ImGui::AcceptDragDropPayload("OANIM_SHAPE", ImGuiDragDropFlags_AcceptNoDrawDefaultRect)) {
              std::string names;
              for (const int m : moving) {
                names += (names.empty() ? "" : ",") + id_text(shapes_of.shapes[size_t(m)].id);
              }
              tree_call = "mesh.shape_move";
              tree_args = {{"layer", std::to_string(owner.id)},
                           {moving.size() > 1 ? "shapes" : "shape", names},
                           {"target", id_text(shape.id)},
                           {"place", place}};
            }
          }
          ImGui::EndDragDropTarget();
        }
        /* Its fold arrow, when it has sub shapes. */
        if (has_kids) {
          const bool folded = folded_shapes.count({owner.id, shape.id}) > 0;
          ImGui::SetCursorScreenPos(ImVec2(x, row_at.y));
          if (ImGui::InvisibleButton("##fold", ImVec2(h * 0.7f, h))) {
            if (folded) {
              folded_shapes.erase({owner.id, shape.id});
            }
            else {
              folded_shapes.insert({owner.id, shape.id});
            }
          }
          ui_icon_centered(rows_dl, folded ? "arrow_right" : "arrow_down", ImVec2(arrow_x, cy), arrow_size, arrow_col);
        }
        /* Its eye, at the right end, as Masking Layers'. */
        const ImVec2 eye_c(std::round(row_end.x - 6.0f - h * 0.5f), cy);
        ImGui::SetCursorScreenPos(ImVec2(eye_c.x - h * 0.5f, row_at.y));
        if (ImGui::InvisibleButton("##eye", ImVec2(h, h)) && !owner.is_reference()) {
          tree_call = "mesh.shape_show_set";
          tree_args = who;
        }
        const bool eye_hovered = ImGui::IsItemHovered();
        if (ImGui::IsItemHovered(ImGuiHoveredFlags_DelayNormal)) {
          ImGui::SetTooltip(sub ? "Show or hide it: hidden, it doesn't act on the shape it is under"
                                : "Show or hide it: hidden, it isn't drawn or picked");
        }
        ui_icon_centered(rows_dl, shape.shown ? "eye_open" : "eye_closed", eye_c, icon_size,
                         eye_hovered    ? ui_col(UiColor::IconRowHover)
                         : shape.shown ? on_row(ui_col(UiColor::ListIconQuiet))
                                       : on_row(ui_col(UiColor::ListIconFaint)));
        if (sub) {
          /* Its Operation: click for a menu of the four. */
          ImGui::SetCursorScreenPos(ImVec2(icon_c.x - h * 0.5f, row_at.y));
          if (ImGui::InvisibleButton("##op", ImVec2(h, h)) && !owner.is_reference()) {
            ui_dropdown_open("##op_menu");
          }
          const bool op_hovered = ImGui::IsItemHovered();
          if (ImGui::IsItemHovered(ImGuiHoveredFlags_DelayNormal)) {
            ImGui::SetTooltip("%s: %s\nClick to change it", SHAPE_OP_NAMES[int(shape.op)], SHAPE_OP_TIPS[int(shape.op)]);
          }
          ui_icon_centered(rows_dl, SHAPE_OP_ICONS[int(shape.op)], icon_c, icon_size,
                           op_hovered ? ui_col(UiColor::IconRowHover) : on_row(ui_col(UiColor::ListIconQuiet)));
          if (ImGui::BeginPopup("##op_menu")) {
            ui_popup_is_menu();
            for (int k = 0; k < 4; k++) {
              if (ImGui::Selectable((std::string("      ") + SHAPE_OP_NAMES[k]).c_str(), int(shape.op) == k) &&
                  int(shape.op) != k)
              {
                tree_call = "mesh.shape_op_set";
                tree_args = who;
                tree_args["op"] = SHAPE_OP_IDS[k];
              }
              if (ImGui::IsItemHovered(ImGuiHoveredFlags_DelayNormal)) {
                ImGui::SetTooltip("%s", SHAPE_OP_TIPS[k]);
              }
              const ImVec2 lo = ImGui::GetItemRectMin();
              ui_icon_centered(ImGui::GetWindowDrawList(), SHAPE_OP_ICONS[k],
                               ImVec2(lo.x + h * 0.4f, lo.y + ImGui::GetItemRectSize().y * 0.5f), icon_size,
                               ui_col(UiColor::ListIconQuiet));
            }
            ImGui::EndPopup();
          }
        }
        else {
          /* Its look: a disc of its fill ringed with its line colour, each left out when it has none. */
          shape_swatch(rows_dl, icon_c, h * 0.26f, shape, !owner.is_reference() && material_find(doc, shape.material));
        }
        const ImU32 text_col = !shape.shown || shape.tree_empty ? ui_col(UiColor::TextHidden)
                               : is_shown ? ui_contrast_or(UiColor::AccentListsOn, ui_col(UiColor::TextPicked))
                               : picked   ? ui_contrast_or(UiColor::AccentListsPickedOn, ui_col(UiColor::Text))
                                          : ui_col(UiColor::Text);
        rows_dl->PushClipRect(row_at, ImVec2(eye_c.x - h * 0.5f, row_end.y), true);
        rows_dl->AddText(ImVec2(name_x, row_at.y + style.FramePadding.y), text_col, shape.name.c_str());
        rows_dl->PopClipRect();
        ImGui::PopID();
      }
      ImGui::PopStyleColor(3);
      ImGui::PopID();
      /* The next row right under it. */
      ImGui::SetCursorScreenPos(ImVec2(row_at.x, row_end.y));
    }
    if (none_yet) {
      const ImVec2 at = ImGui::GetCursorScreenPos();
      rows_dl->AddRectFilled(at, at + ImVec2(list_w, h), stripe++ % 2 == 0 ? COL_LIST_BG : COL_LIST_ALT);
      rows_dl->AddText(ImVec2(at.x + 8.0f, at.y + style.FramePadding.y), ImGui::GetColorU32(ImGuiCol_TextDisabled),
                       "No shapes yet. Draw, or select points and press F.");
      ImGui::SetCursorScreenPos(ImVec2(at.x, at.y + h));
    }
    if (listed.empty()) {
      const ImVec2 at = ImGui::GetCursorScreenPos();
      rows_dl->AddText(ImVec2(at.x + 8.0f, at.y + style.FramePadding.y), ImGui::GetColorU32(ImGuiCol_TextDisabled),
                       "The layer is locked.");
      ImGui::SetCursorScreenPos(ImVec2(at.x, at.y + h));
    }
    /* The tree's lines, over the rows' shades: from under an open row's arrow down beside the
     * rows under it. */
    {
      const float inset = std::round(h * 0.2f);
      for (size_t i = 0; i < list_rows.size(); i++) {
        size_t last = i;
        while (last + 1 < list_rows.size() && list_rows[last + 1].layer == list_rows[i].layer &&
               list_rows[last + 1].depth > list_rows[i].depth)
        {
          last++;
        }
        if (last == i) {
          continue;
        }
        const float line_x = std::floor(row_x(rows_left, list_rows[i].depth) + h * 0.35f) + 0.5f;
        rows_dl->AddLine(ImVec2(line_x, row_tops[i] + h + inset), ImVec2(line_x, row_tops[last] + h - inset),
                         ui_col(UiColor::PropertiesTreeLine), 1.0f);
      }
    }
    /* Empty rows striped on to the list's bottom. */
    {
      const ImVec2 rest_at = ImGui::GetCursorScreenPos();
      const float list_bottom = ImGui::GetCurrentWindow()->Rect().Max.y;
      for (float y = rest_at.y; y < list_bottom; y += h) {
        rows_dl->AddRectFilled(ImVec2(rest_at.x, y), ImVec2(rest_at.x + list_w, y + h), stripe++ % 2 == 0 ? COL_LIST_BG : COL_LIST_ALT);
      }
    }
    if (drop_line) {
      rows_dl->AddLine(drop_line_from, drop_line_to, UI_DROP_LINE_COLOR, 2.0f);
    }
    ImGui::Dummy(ImVec2(scrolls ? list_w : 0.0f, scrolls ? h : 0.0f));
    /* The grip, centred on the list's bottom edge whatever its scroll: dragged, the list's height. */
    {
      ImGuiWindow *list_window = ImGui::GetCurrentWindow();
      const ImRect inner = list_window->InnerRect;
      const float dot = std::max(1.0f, std::round(ui_space(2.0f))), pitch = dot * 2.0f;
      const float grip_w = pitch * 3.0f + dot, grip_h = pitch + dot;
      const ImVec2 grip_min(std::round((inner.Min.x + inner.Max.x - grip_w) * 0.5f),
                            std::round(list_window->Rect().Max.y - ui_space(8.0f) - grip_h));
      const ImVec2 hit_pad(std::round(ui_space(6.0f)), std::round(ui_space(4.0f)));
      ImGui::SetCursorScreenPos(grip_min - hit_pad);
      ImGui::InvisibleButton("##grip", ImVec2(grip_w, grip_h) + hit_pad * 2.0f);
      static float drag_from_h = 0.0f;
      if (ImGui::IsItemActivated()) {
        drag_from_h = shown_h;
      }
      if (ImGui::IsItemActive()) {
        chosen_h = std::clamp(drag_from_h + ImGui::GetMouseDragDelta(ImGuiMouseButton_Left, 0.0f).y, min_h, h * 40.0f);
      }
      if (ImGui::IsItemHovered() || ImGui::IsItemActive()) {
        ImGui::SetMouseCursor(ImGuiMouseCursor_ResizeNS);
      }
      for (int gx = 0; gx < 4; gx++) {
        for (int gy = 0; gy < 2; gy++) {
          const ImVec2 d(grip_min.x + float(gx) * pitch, grip_min.y + float(gy) * pitch);
          rows_dl->AddRectFilled(d, d + ImVec2(dot, dot), ui_col(UiColor::TextNote), dot * 0.5f);
        }
      }
    }
    ImGui::EndChild();
    /* Beside it: the menu of the rest (Arrange, a sub shape's Apply and Take Out of Parent). */
    {
      const float sx = list_min.x + list_outer_w + side_gap;
      ImGui::SetCursorScreenPos(ImVec2(sx, list_min.y));
      if (ui_button("##shapes_more", h, h)) {
        ui_dropdown_open("##shapes_more_menu");
      }
      if (ImGui::IsItemHovered(ImGuiHoveredFlags_DelayNormal)) {
        ImGui::SetTooltip("Arrange, apply or unparent the selected shapes");
      }
      ui_icon_centered(ImGui::GetWindowDrawList(), "arrow_down", ImVec2(sx + h * 0.5f, list_min.y + h * 0.5f),
                       std::round(ui_space(12.0f)), ui_col(UiColor::Text));
      if (ImGui::BeginPopup("##shapes_more_menu")) {
        static const char *const ARRANGE[][2] = {{"Bring to Front", "mesh.shape_raise_to_front"},
                                                 {"Bring Forward", "mesh.shape_raise"},
                                                 {"Send Backward", "mesh.shape_lower"},
                                                 {"Send to Back", "mesh.shape_lower_to_back"}};
        for (const auto &item : ARRANGE) {
          if (ImGui::MenuItem(item[0])) {
            tree_call = item[1];
            tree_args = {};
          }
        }
        ImGui::Separator();
        const Shape *shown_sub = nullptr;
        uint64_t shown_layer = 0;
        if (shown_shape.layer >= 0) {
          const Layer &l = *listed[size_t(shown_shape.layer)];
          if (shown_shape.shape < int(l.drawing.shapes.size()) && l.drawing.shapes[size_t(shown_shape.shape)].parent != 0) {
            shown_sub = &l.drawing.shapes[size_t(shown_shape.shape)];
            shown_layer = l.is_reference() ? 0 : l.id;
          }
        }
        const bool can_tree = shown_sub && shown_layer != 0;
        if (ImGui::MenuItem("Apply Sub Shape", "Ctrl A", false, can_tree)) {
          tree_call = "mesh.shape_apply";
          tree_args = {{"layer", std::to_string(shown_layer)}, {"shape", id_text(shown_sub->id)}};
        }
        if (ImGui::MenuItem("Take Out of Parent", nullptr, false, can_tree)) {
          tree_call = "mesh.shape_parent_set";
          tree_args = {{"layer", std::to_string(shown_layer)}, {"shape", id_text(shown_sub->id)}};
        }
        ImGui::EndPopup();
      }
      ImGui::SetCursorScreenPos(ImVec2(list_min.x, std::max(list_min.y + shown_h, list_min.y + h)));
      ImGui::Dummy(ImVec2(0.0f, 0.0f));
    }
  }
  if (!tree_call.empty()) {
    operator_call(C, tree_call, tree_args);
    return;
  }
  if (delete_shape != 0) {
    operator_call(C, "mesh.delete_shapes",
                  {{"layer", std::to_string(delete_layer)}, {"shapes", id_text(delete_shape)}});
    return;
  }
  if (make_active != 0) {
    /* The layer becomes active; the others stay picked. */
    const uint64_t previous = doc.active_layer;
    if (Layer *was = layer_find(doc, previous); was && previous != make_active) {
      was->selected = true;
    }
    doc.active_layer = make_active;
    C.undo->push("Select", doc);
    return;
  }
  if (clicked.layer >= 0 && clicked.layer < int(listed.size()) &&
      clicked.shape < int(listed[size_t(clicked.layer)]->drawing.shapes.size()))
  {
    /* A shape is picked when any point on its edges is: picking one selects them all, unpicking deselects them. */
    const auto shape_points_set = [&](const ShapeRef &ref, bool on) {
      VectorDrawing &d = listed[size_t(ref.layer)]->drawing;
      for (const ShapeEdge &e : d.shapes[size_t(ref.shape)].edges) {
        int pa, pb;
        curve_segment_points(d.curves[e.curve], e.segment, &pa, &pb);
        d.points[pa].selected = d.points[pb].selected = on;
      }
    };
    const auto deselect_all = [&]() {
      for (Layer *l : listed) {
        for (MeshPoint &pt : l->drawing.points) {
          pt.selected = false;
        }
      }
    };
    const auto active_set = [&](const ShapeRef &ref) {
      doc.active_shape_layer = listed[size_t(ref.layer)]->id;
      doc.active_shape = listed[size_t(ref.layer)]->drawing.shapes[size_t(ref.shape)].id;
    };
    const auto same = [](const ShapeRef &a, const ShapeRef &b) { return a.layer == b.layer && a.shape == b.shape; };
    VectorDrawing &d = listed[size_t(clicked.layer)]->drawing;
    const bool was_picked = drawing_selected_shapes(d)[size_t(clicked.shape)];
    if (clicked_how == ClickHow::Range) {
      /* From the active shape to this one, as the list shows them; the active one stays, so the next Shift click ranges
       * from it too. With no active shape in the list, just this one, made active. */
      const auto at = [&](uint64_t layer_id, uint64_t shape_id) {
        for (size_t i = 0; i < row_order.size(); i++) {
          const Layer &l = *listed[size_t(row_order[i].layer)];
          if (l.id == layer_id && l.drawing.shapes[size_t(row_order[i].shape)].id == shape_id) {
            return int(i);
          }
        }
        return -1;
      };
      const int from = at(doc.active_shape_layer, doc.active_shape);
      const int to = at(listed[size_t(clicked.layer)]->id, d.shapes[size_t(clicked.shape)].id);
      deselect_all();
      if (from >= 0 && to >= 0) {
        for (int i = std::min(from, to); i <= std::max(from, to); i++) {
          shape_points_set(row_order[size_t(i)], true);
        }
      }
      else {
        shape_points_set(clicked, true);
        active_set(clicked);
      }
    }
    else if (clicked_how == ClickHow::Keep) {
      active_set(clicked);
    }
    else if (clicked_how == ClickHow::Toggle && was_picked) {
      /* Unpick just it: its points that the other picked shapes don't use. Where it shares every one, all of them go
       * (a shape is picked by any of its points). */
      const std::vector<bool> before = drawing_selected_shapes(d);
      std::vector<bool> kept(d.points.size(), false);
      for (int s = 0; s < int(before.size()); s++) {
        if (s == clicked.shape || !before[size_t(s)]) {
          continue;
        }
        for (const ShapeEdge &e : d.shapes[size_t(s)].edges) {
          int pa, pb;
          curve_segment_points(d.curves[e.curve], e.segment, &pa, &pb);
          kept[size_t(pa)] = kept[size_t(pa)] || d.points[size_t(pa)].selected;
          kept[size_t(pb)] = kept[size_t(pb)] || d.points[size_t(pb)].selected;
        }
      }
      for (const ShapeEdge &e : d.shapes[size_t(clicked.shape)].edges) {
        int pa, pb;
        curve_segment_points(d.curves[e.curve], e.segment, &pa, &pb);
        for (const int p : {pa, pb}) {
          d.points[size_t(p)].selected = d.points[size_t(p)].selected && kept[size_t(p)];
        }
      }
      if (drawing_selected_shapes(d)[size_t(clicked.shape)]) {
        shape_points_set(clicked, false);
      }
      /* The active one hands that to another picked shape, if there is one. */
      if (doc.active_shape_layer == listed[size_t(clicked.layer)]->id && doc.active_shape == d.shapes[size_t(clicked.shape)].id) {
        for (const ShapeRef &ref : row_order) {
          if (!same(ref, clicked) && drawing_selected_shapes(listed[size_t(ref.layer)]->drawing)[size_t(ref.shape)]) {
            active_set(ref);
            break;
          }
        }
      }
    }
    else {
      if (clicked_how == ClickHow::Only) {
        deselect_all();
      }
      shape_points_set(clicked, true);
      active_set(clicked);
    }
    C.undo->push("Select Shape", doc);
  }
  if (shown_shape.layer >= 0) {
    Layer &l = *listed[size_t(shown_shape.layer)];
    if (shown_shape.shape < int(l.drawing.shapes.size())) {
      Shape &card = l.drawing.shapes[size_t(shown_shape.shape)];
      ShapeCardSpread spread;
      shape_card_spread_begin(C, l, card, spread);
      shape_panel(C, l, l.drawing, card);
      shape_card_spread_end(C, spread);
    }
  }
  /* The selected points' Width and Opacity, as the Points tab's (a copy's widths follow its original: not there). */
  if (!reference) {
    const std::vector<Layer *> picked_layers = layers_points_picked(C, layer);
    if (!picked_layers.empty() && points_mean(picked_layers, true) >= 0.0f && ui_panel_begin("Selected Points")) {
      points_mean_rows(C, picked_layers);
      ui_panel_end();
    }
  }
  /* The selected edges' Visible (Hide Edge; on a copy, the copy's own whatever its points' lock). */
  edge_panel(C, *drawing);
}

/* The topmost selected shape's name, fill, outline and line width. */
/* One handle shown in the Point panel. */
struct HandleRow {
  CurvePoint *cp;
  bool in;
};

/* The handles the Point panel shows: one picked on its own, or else the selected point's (one point,
 * on each curve it is on; not the In of an open curve's first point nor the Out of its last). */
static std::vector<HandleRow> point_panel_handles(VectorDrawing &drawing)
{
  std::vector<HandleRow> lone;
  for (Curve &curve : drawing.curves) {
    for (CurvePoint &cp : curve.points) {
      for (const bool in : {true, false}) {
        if (cp.handles_set && (in ? cp.select_in : cp.select_out)) {
          lone.push_back({&cp, in});
        }
      }
    }
  }
  if (!lone.empty()) {
    return lone.size() == 1 ? lone : std::vector<HandleRow>{};
  }
  const std::vector<int> picked = drawing_selected_points(drawing);
  if (picked.size() != 1) {
    return {};
  }
  std::vector<HandleRow> rows;
  for (Curve &curve : drawing.curves) {
    const int n = int(curve.points.size());
    for (int i = 0; i < n; i++) {
      CurvePoint &cp = curve.points[i];
      if (cp.point != picked[0] || !cp.handles_set) {
        continue;
      }
      if (curve.closed || i > 0) {
        rows.push_back({&cp, true});
      }
      if (curve.closed || i < n - 1) {
        rows.push_back({&cp, false});
      }
    }
  }
  return rows;
}

/* "Handle In  [Angle 135.0°] [Length 0.120]": a handle's direction (degrees, counter-clockwise from
 * the layer's x axis) and length. Away from frame 0, how far it has
 * turned and grown from the setup pose instead (what its keys hold), 0 at rest. An aligned partner
 * turns with it. `suffix` tells the curves apart when the point is on several. */
static void handle_row(Context &C, const HandleRow &row, const char *suffix)
{
  CurvePoint &cp = *row.cp;
  float2 &handle = row.in ? cp.handle_in : cp.handle_out;
  const bool posed = C.document->frame_current != 0;
  const float2 setup = handle_setup(cp, row.in);
  float2 value = posed ? handle_change(setup, handle, (row.in ? cp.change_in : cp.change_out).x, row.in) :
                         float2(std::atan2(handle.y, handle.x), length(handle));
  const std::string label = std::string(row.in ? "Handle In" : "Handle Out") + suffix;
  ImGui::PushID(label.c_str());
  ui_row_label(label.c_str());
  const float w = (ImGui::GetContentRegionAvail().x - 2.0f) * 0.5f;
  float degrees = value.x * 180.0f / PI;
  bool edited = false, done = false;
  ImGui::SetNextItemWidth(w);
  if (ui_drag_float("##angle", &degrees, 0.5f, -36000.0f, 36000.0f, "Angle  %.1f\xC2\xB0")) {
    value.x = degrees * PI / 180.0f;
    edited = true;
  }
  if (ImGui::IsItemHovered(ImGuiHoveredFlags_DelayNormal)) {
    ImGui::SetTooltip(posed ? "How far the handle has turned from the setup pose (frame 0)" :
                              "Which way the handle points (degrees, counter-clockwise)");
  }
  done |= ImGui::IsItemDeactivatedAfterEdit();
  ImGui::SameLine(0.0f, 2.0f);
  ImGui::SetNextItemWidth(-FLT_MIN);
  if (posed ? ui_drag_float("##length", &value.y, 0.002f, -10000.0f, 10000.0f, "Length  %+.3f") :
              ui_drag_float("##length", &value.y, 0.002f, 0.0f, 10000.0f, "Length  %.3f",
                               ImGuiSliderFlags_AlwaysClamp))
  {
    edited = true;
  }
  if (ImGui::IsItemHovered(ImGuiHoveredFlags_DelayNormal)) {
    ImGui::SetTooltip(posed ? "How much longer the handle is than in the setup pose (frame 0)" :
                              "How far the handle reaches from its point");
  }
  done |= ImGui::IsItemDeactivatedAfterEdit();
  ImGui::PopID();
  if (edited) {
    const float2 before = handle;
    handle = posed ? handle_from_change(setup, value, row.in) : float2(std::cos(value.x), std::sin(value.x)) * value.y;
    if (cp.aligned && length(before) > 1e-9f && length(handle) > 1e-9f) {
      /* Its partner stays in line: it turns by as much. */
      float2 &other = row.in ? cp.handle_out : cp.handle_in;
      other = rotate(other, std::atan2(handle.y, handle.x) - std::atan2(before.y, before.x));
    }
  }
  float both[4] = {cp.handle_in.x, cp.handle_in.y, cp.handle_out.x, cp.handle_out.y};
  ui_number_keeps(label.c_str(), both, 4);
  cp.handle_in = float2(both[0], both[1]);
  cp.handle_out = float2(both[2], both[3]);
  if (done) {
    C.undo->push("Move Handle", *C.document);
  }
}

static void handle_rows(Context &C, VectorDrawing &drawing)
{
  const std::vector<HandleRow> rows = point_panel_handles(drawing);
  /* The point on two curves (welded): the second curve's handles are told apart. */
  const CurvePoint *first = rows.empty() ? nullptr : rows[0].cp;
  int curve = 1;
  for (size_t i = 0; i < rows.size(); i++) {
    if (i > 0 && rows[i].cp != rows[i - 1].cp) {
      curve++;
    }
    const std::string suffix = (rows.back().cp == first) ? "" : " (" + std::to_string(curve) + ")";
    handle_row(C, rows[i], suffix.c_str());
  }
}

/* "Label  [X 0.000] [Y 0.000]": the average position of some points; dragging moves them all
 * (layer space). `posed`: away from frame 0 it is their Transform, the average change from the setup
 * pose (what their keys hold), (0, 0) at rest. */
static void mean_position_row(Context &C, const char *label, VectorDrawing &drawing, const std::vector<int> &points,
                              const char *tooltip, const char *undo_name, bool posed, uint64_t driver_layer,
                              const std::string &driver_path)
{
  float2 mean;
  if (!drawing_points_mean(drawing, points, &mean)) {
    return;
  }
  if (posed && C.document->frame_current != 0) {
    float2 setup;
    for (const int i : points) {
      setup += point_setup_pos(drawing.points[i]);
    }
    mean -= setup / float(points.size());
    label = "Transform";
    tooltip = "How far they have moved from the setup pose, on average";
  }
  ImGui::TableNextRow();
  ImGui::TableSetColumnIndex(0);
  ImGui::AlignTextToFramePadding();
  const float label_w = ImGui::CalcTextSize(label).x;
  ImGui::SetCursorPosX(ImGui::GetCursorPosX() + std::max(0.0f, ImGui::GetColumnWidth() - label_w));
  ImGui::TextUnformatted(label);
  ImGui::TableSetColumnIndex(1);
  ImGui::PushID(label);
  /* X and Y joined, an aligned row. */
  const float spacing = ui_space(UI_JOIN_GAP);
  const float w = (ImGui::GetContentRegionAvail().x - spacing) * 0.5f;
  bool done = false;
  for (int axis = 0; axis < 2; axis++) {
    if (axis > 0) {
      ImGui::SameLine(0.0f, spacing);
    }
    const int driven = ui_driver_field_begin(C, driver_layer, driver_path, axis);
    ImGui::SetNextItemWidth(axis == 0 ? w : -FLT_MIN);
    ui_join_in_row(axis, 2);
    float value = axis == 0 ? mean.x : mean.y;
    if (ui_drag_float(axis == 0 ? "##x" : "##y", &value, 0.005f, -100000.0f, 100000.0f,
                         axis == 0 ? "X  %.3f" : "Y  %.3f")) {
      drawing_points_move(drawing, points, axis == 0 ? float2(value - mean.x, 0.0f) : float2(0.0f, value - mean.y));
    }
    if (ImGui::IsItemHovered(ImGuiHoveredFlags_DelayNormal)) {
      ImGui::SetTooltip("%s", tooltip);
    }
    done |= ImGui::IsItemDeactivatedAfterEdit();
    ui_driver_typed(C, driver_layer, driver_path, axis);
    ui_driver_field_end(C, driver_layer, driver_path, axis, driven);
  }
  ImGui::PopID();
  if (done) {
    C.undo->push(undo_name, *C.document);
  }
}


/* The shared mark (a global swatch's triangle): a small triangle in a swatch's lower right. */
static void shared_mark(ImDrawList *dl, ImVec2 corner, float s)
{
  dl->AddTriangleFilled(corner, corner - ImVec2(s, 0), corner - ImVec2(0, s), ui_col(UiColor::PropertiesCornerMark));
  dl->AddTriangle(corner, corner - ImVec2(s, 0), corner - ImVec2(0, s), ui_col(UiColor::SharedMarkEdge), 1.0f);
}

/* A material's preview: a disc in its fill colour ringed in its line colour; `shared` adds the mark. */
static void material_swatch(ImDrawList *dl, ImVec2 c, float r, const Style &style, bool shared = false)
{
  dl->AddCircleFilled(c, r, ImGui::ColorConvertFloat4ToU32(ImVec4(style.fill.r, style.fill.g, style.fill.b, 1.0f)), 20);
  dl->AddCircle(c, r, ImGui::ColorConvertFloat4ToU32(ImVec4(style.line.r, style.line.g, style.line.b, 1.0f)), 20,
                std::max(1.5f, r * 0.28f));
  if (shared) {
    shared_mark(dl, c + ImVec2(r * 1.05f, r * 1.05f), r * 0.95f);
  }
}

/* While a shared material's field is under the mouse or being changed: its shapes outlined in the viewport. */
static void material_field_reach(Context &C, const Material *shared)
{
  if (!shared) {
    return;
  }
  if (ImGui::IsItemHovered() || ImGui::IsItemActive()) {
    C.wm->material_hover = shared->id;
    C.wm->material_hover_frame = ImGui::GetFrameCount();
  }
}

/* The Shape panel's fields an eyedropper reaches with E, as last drawn (for tests): where each is and whether its
 * eyedropper runs. */
struct ShapePanelField {
  ImVec2 min, max;
  bool picking = false;
  int frame = -1;
};
static std::map<std::string, ShapePanelField> g_shape_panel_fields;
static void shape_panel_field_note(const char *name, bool picking)
{
  g_shape_panel_fields[name] = {ImGui::GetItemRectMin(), ImGui::GetItemRectMax(), picking, ImGui::GetFrameCount()};
}

std::vector<std::tuple<std::string, float, float, float, float, bool>> shape_panel_fields_drawn()
{
  std::vector<std::tuple<std::string, float, float, float, float, bool>> out;
  const int last = ImGui::GetCurrentContext() ? ImGui::GetFrameCount() - 2 : 0;
  for (const auto &[name, f] : g_shape_panel_fields) {
    if (f.frame >= last) {
      out.emplace_back(name, f.min.x, f.min.y, f.max.x - f.min.x, f.max.y - f.min.y, f.picking);
    }
  }
  return out;
}

/* A data-block selector for the shape's material: browse (the shared materials, with a search),
 * the material's name (rename it here) and how many shapes use it (click: this shape keeps the look as
 * its own). With the shape's own look: browse and New (make it a shared material). */
static void material_row(Context &C, Shape &shape, bool reference)
{
  Document &doc = *C.document;
  const float h = ImGui::GetFrameHeight();
  Material *material = material_find(doc, shape.material);
  ui_row_label("Material");
  /* A copy's looks are its own changes on its original's: materials are set on the original. */
  ImGui::BeginDisabled(reference);

  /* Browse. */
  const ImVec2 at = ImGui::GetCursorScreenPos();
  ui_join_next(ImDrawFlags_RoundCornersLeft);
  if (ui_button("##browse", h * 1.5f, h)) {
    ui_dropdown_open("##materials");
  }
  if (ImGui::IsItemHovered(ImGuiHoveredFlags_DelayNormal | ImGuiHoveredFlags_AllowWhenDisabled)) {
    ImGui::SetTooltip(reference ? "A copy's shapes take their material from the original"
                                : "Link the shape to a shared material");
  }
  ImDrawList *dl = ImGui::GetWindowDrawList();
  material_swatch(dl, at + ImVec2(h * 0.55f, h * 0.5f), h * 0.28f, shape.style, material && !reference);
  const ImVec2 arrow = at + ImVec2(h * 1.15f, h * 0.45f);
  dl->AddTriangleFilled(arrow + ImVec2(-h * 0.12f, -h * 0.06f), arrow + ImVec2(h * 0.12f, -h * 0.06f),
                        arrow + ImVec2(0, h * 0.1f), ui_col(UiColor::ListIconQuiet));
  ImGui::SameLine(0, ui_space(UI_JOIN_GAP));

  /* The material eyedropper last, after the count (or Make Shared). */
  const float pick_w = h + ui_space(UI_JOIN_GAP);
  const float rest = ImGui::GetContentRegionAvail().x - pick_w;
  if (!material) {
    ui_join_next(ImDrawFlags_RoundCornersNone);
    if (ui_button("Make Shared", rest)) {
      operator_call(C, "material.new");
    }
    if (ImGui::IsItemHovered(ImGuiHoveredFlags_DelayNormal)) {
      ImGui::SetTooltip("Make this look a shared material other shapes can use");
    }
  }
  else {
    const int users = material_users(doc, material->id);
    char count[16];
    std::snprintf(count, sizeof(count), "%d", users);
    const float count_w = ImGui::CalcTextSize(count).x + ImGui::GetStyle().FramePadding.x * 2.0f + 4.0f;
    std::string name = material->name;
    ImGui::SetNextItemWidth(rest - count_w - ui_space(UI_JOIN_GAP));
    ui_join_next(ImDrawFlags_RoundCornersNone);
    ui_input_text("##material_name", &name);
    if (ImGui::IsItemDeactivatedAfterEdit() && !name.empty() && name != material->name) {
      operator_call(C, "material.rename", {{"material", id_text(material->id)}, {"name", name}});
    }
    ImGui::SameLine(0, ui_space(UI_JOIN_GAP));
    ui_join_next(ImDrawFlags_RoundCornersNone);
    if (ui_button(count, count_w)) {
      operator_call(C, "material.unlink");
    }
    if (ImGui::IsItemHovered(ImGuiHoveredFlags_DelayNormal)) {
      ImGui::SetTooltip("%d shape%s use%s %s. Click to give this shape its own look", users,
                        users == 1 ? "" : "s", users == 1 ? "s" : "", material->name.c_str());
    }
  }
  ImGui::SameLine(0, ui_space(UI_JOIN_GAP));
  ui_join_next(ImDrawFlags_RoundCornersRight);
  if (ui_pick_button("##pick_material",
                     "Eyedropper: click a shape to take its whole material",
                     ui_shape_eyedropper_active("MATERIAL")))
  {
    ui_style_eyedropper_start("MATERIAL", "material");
  }
  ImGui::EndDisabled();

  /* The list: every material with its preview and users, searched by name. Hovering one outlines its
   * shapes in the viewport; right-click deletes it. */
  if (ImGui::BeginPopup("##materials")) {
    static std::string search;
    if (ImGui::IsWindowAppearing()) {
      search.clear();
    }
    std::string lower_search = search;
    for (char &c : lower_search) {
      c = char(std::tolower(static_cast<unsigned char>(c)));
    }
    ImGui::BeginChild("##material_list", ImVec2(h * 10.0f, std::min(float(doc.materials.size()) + 1.0f, 12.0f) * h));
    if (doc.materials.empty()) {
      ImGui::TextDisabled("No materials yet: New makes one from a shape's look");
    }
    uint64_t remove = 0;
    for (const Material &m : doc.materials) {
      std::string lower = m.name;
      for (char &c : lower) {
        c = char(std::tolower(static_cast<unsigned char>(c)));
      }
      if (!lower_search.empty() && lower.find(lower_search) == std::string::npos) {
        continue;
      }
      ImGui::PushID(int(m.id));
      const int users = material_users(doc, m.id);
      const ImVec2 p = ImGui::GetCursorScreenPos();
      const bool picked = ImGui::Selectable("##m", m.id == shape.material, 0, ImVec2(0, h));
      if (ImGui::IsItemHovered()) {
        C.wm->material_hover = m.id;
        C.wm->material_hover_frame = ImGui::GetFrameCount();
      }
      ImDrawList *ldl = ImGui::GetWindowDrawList();
      material_swatch(ldl, p + ImVec2(h * 0.5f, h * 0.5f), h * 0.3f, m.style, true);
      const ImU32 text = users > 0 ? ui_col(UiColor::Text) : ui_col(UiColor::TextHidden);
      char count[16];
      std::snprintf(count, sizeof(count), "%d", users);
      const float count_x = p.x + ImGui::GetContentRegionAvail().x - ImGui::CalcTextSize(count).x - 4.0f;
      row_name(ldl, p + ImVec2(h * 1.1f, (h - ImGui::GetFontSize()) * 0.5f), count_x - 4.0f, text, m.name);
      ldl->AddText(ImVec2(count_x, p.y + (h - ImGui::GetFontSize()) * 0.5f), ui_col(UiColor::TextMissing), count);
      if (picked && m.id != shape.material) {
        operator_call(C, "material.assign", {{"material", id_text(m.id)}});
      }
      if (ImGui::BeginPopupContextItem("##material_menu")) {
        if (ImGui::MenuItem("Delete Material")) {
          remove = m.id;
        }
        if (ImGui::IsItemHovered(ImGuiHoveredFlags_DelayNormal)) {
          ImGui::SetTooltip("The shapes using it keep its look as their own");
        }
        ImGui::EndPopup();
      }
      ImGui::PopID();
    }
    ImGui::EndChild();
    if (remove != 0) {
      operator_call(C, "material.remove", {{"material", id_text(remove)}});
    }
    /* The search, at the bottom, typed into as soon as the list opens. */
    if (ImGui::IsWindowAppearing()) {
      ImGui::SetKeyboardFocusHere();
    }
    ImGui::SetNextItemWidth(h * 10.0f - h * 4.6f);
    ui_input_with_hint("##search", "Search", &search);
    ImGui::SameLine(0, 2);
    bool unused = false;
    for (const Material &m : doc.materials) {
      unused |= material_users(doc, m.id) == 0;
    }
    ImGui::BeginDisabled(!unused);
    if (ImGui::Button("Remove Unused", ImVec2(-FLT_MIN, 0))) {
      operator_call(C, "material.remove_unused");
    }
    ImGui::EndDisabled();
    if (ImGui::IsItemHovered(ImGuiHoveredFlags_DelayNormal | ImGuiHoveredFlags_AllowWhenDisabled)) {
      ImGui::SetTooltip("Delete the materials no shape uses (greyed out in the list)");
    }
    ImGui::EndPopup();
  }

}

/* One of the two colours on the Shape card's Line and Fill row: its swatch (opening the colour picker), `width` wide with
 * its buttons, joined to a revert button (with `r_revert`) and its eyedropper (a pixel; with Alt, a shape's line or fill
 * colour as stored). True while the colour changes; `r_finished` when the edit ends (shape_card_color_take then). */
static bool color_half(Context &C, const char *id, const char *what, float rgba[4], float width, bool *r_finished,
                       bool *r_revert)
{
  ImGui::PushID(id);
  bool finished = false;
  const float join = ui_space(UI_JOIN_GAP);
  const float button_w = ImGui::GetFrameHeight() + join;
  const float swatch_w = std::max(ImGui::GetFrameHeight(), width - (r_revert ? button_w : 0.0f));
  uint64_t dl = 0;
  std::string dp;
  ui_driver_next_take(&dl, &dp);
  const int driven = ui_driver_field_begin(C, dl, dp, -1);
  ui_join_next(r_revert ? ImDrawFlags_RoundCornersLeft : ImDrawFlags_RoundCornersAll);
  const bool changed = ui_color_edit("##color", rgba, false, &finished, 0.0f, swatch_w);
  if (ImGui::IsItemHovered(ImGuiHoveredFlags_DelayNormal) && !ImGui::IsPopupOpen("##picker")) {
    ImGui::SetTooltip("#%02X%02X%02X%02X: click to change the %s. E: eyedropper (Alt: a shape's stored colour)",
                      int(std::lround(rgba[0] * 255.0f)), int(std::lround(rgba[1] * 255.0f)),
                      int(std::lround(rgba[2] * 255.0f)), int(std::lround(rgba[3] * 255.0f)), what);
  }
  /* E over it: the eyedropper its button used to start. */
  if (ui_eyedropper_key()) {
    ui_color_eyedropper_start("##color");
  }
  shape_panel_field_note(id + 2, ui_color_eyedropper_running("##color"));
  ui_driver_field_end(C, dl, dp, -1, driven);
  *r_finished = finished;
  if (r_revert) {
    ImGui::SameLine(0.0f, join);
    ui_join_next(ImDrawFlags_RoundCornersRight);
    *r_revert = ui_revert_button("##revert", "Revert to the original's colour");
  }
  ImGui::PopID();
  return changed;
}

/* The Shape card's Line or Fill colour as changed: written to the shape, then, once the edit ends, its undo step (after
 * the write, so the step holds it and the layer is drawn again), named after the eyedropper when that picked it. The
 * other picked shapes take it as the step is pushed (ShapeCardSpread). */
static void shape_card_color_take(Context &C, Color &c, const float rgba[4], bool changed, bool finished, bool fill,
                                  bool eyedropped)
{
  if (changed) {
    const Color was = std::exchange(c, Color{rgba[0], rgba[1], rgba[2], rgba[3]});
    (fill ? g_card_fill : g_card_line) = !eyedropped && ui_color_edit_given_back()              ? CardColor::Back :
                                         was == c && (eyedropped || !ui_color_edit_alpha_only()) ? CardColor::Given :
                                                                                                   CardColor::Unsaid;
  }
  if (finished && C.undo && C.document) {
    C.undo->push(eyedropped ? (fill ? "Eyedropper Fill Color" : "Eyedropper Line Color")
                            : (fill ? "Fill Color" : "Line Color"),
                 *C.document);
  }
}

/* A line's own Layer Colors (kept in its brush's copy) and Reset to its brush's, where it has any to show. */
static void layer_colors_rows(Context &C, Document &doc, BrushSettings &brush, const char *undo_name)
{
  if (!brush_layer_colors_shown(doc, brush)) {
    return;
  }
  ui_group_gap();
  bool finished = false;
  /* Several lines picked: Reset gives each its own brush's, so it is there while any of them has others. */
  const bool several = g_card_spread && !g_card_spread->others.empty();
  const bool others_changed = several && std::any_of(
      g_card_spread->others.begin(), g_card_spread->others.end(), [&](const std::pair<uint64_t, uint64_t> &other) {
        const Layer *l = layer_find(doc, other.first);
        const int i = l ? drawing_shape_index(l->drawing, other.second) : -1;
        const BrushSettings *b = i >= 0 ? &l->drawing.shapes[size_t(i)].style.brush : nullptr;
        const BrushSettings *saved = b ? brush_preset_settings_find(doc, b->preset) : nullptr;
        return saved && !brush_layer_color_rgbs_same(*saved, *b);
      });
  brush_layer_colors_rows(doc, brush, &finished, "##line_layer_colors", several, others_changed, &g_card_layer_reset);
  if (finished) {
    C.undo->push(undo_name, doc);
  }
}

static void shape_panel(Context &C, Layer &owner_layer, VectorDrawing &drawing, Shape &shape)
{
  /* A sub shape: its Operation and Smoothing, then its line (its fill is always its parent's). */
  const bool sub = shape.parent != 0;
  if (sub) {
    sub_shape_panel(C, owner_layer, drawing, shape);
  }
  Document &doc = *C.document;
  Layer *owner = &owner_layer;
  const bool reference = owner->is_reference();
  const int parent_index = sub ? drawing_shape_index(drawing, shape.parent) : -1;
  const std::string parent_name = parent_index >= 0 ? drawing.shapes[size_t(parent_index)].name : std::string();
  const std::string shape_header =
      sub ? "Sub Shape Line: " + std::string(shape.use_parent_line ? "its parent's" : "its own")
          : std::string("Shape");
  /* On a reference: what this copy changed of this shape (teal), and what a recolour changed. */
  const ReferenceLook *look = nullptr;
  const Shape *original = nullptr;
  if (reference) {
    if (const auto it = owner->reference.looks.find(shape.id); it != owner->reference.looks.end()) {
      look = &it->second;
    }
    if (const Layer *source = layer_find(doc, owner->reference_source)) {
      const int si = drawing_shape_index(source->drawing, shape.id);
      original = si >= 0 ? &source->drawing.shapes[si] : nullptr;
    }
  }
  const std::string sid = std::to_string(shape.id);
  const auto setting = [&](const char *name) {
    return std::vector<OpArgs>{{{"kind", "LOOK"}, {"id", sid}, {"setting", name}}};
  };
  /* A colour changed by Recolor: its swap's index, or -1. */
  const auto swapped = [&](bool fill) {
    if (!reference || !original) {
      return -1;
    }
    const Color from = shape_setup_color(*original, fill);
    for (size_t i = 0; i < owner->reference.swaps.size(); i++) {
      const ReferenceSwap &sw = owner->reference.swaps[i];
      if ((fill ? sw.fill : sw.line) && same_color(sw.from, from)) {
        return int(i);
      }
    }
    return -1;
  };
  const auto color_change = [&](bool fill, bool set) {
    if (set) {
      return setting(fill ? "fill" : "line");
    }
    const int s = swapped(fill);
    return s >= 0 ? std::vector<OpArgs>{{{"kind", "SWAP"}, {"id", std::to_string(s)}}} : std::vector<OpArgs>{};
  };

  if (ui_panel_begin(sub ? "Sub Shape Line" : "Shape", shape_header, 0u)) {
    if (!sub) {
      ui_row_label("Name");
      /* A reference's shapes are named by its original. */
      ImGui::BeginDisabled(reference);
      ui_input_text("##name", &shape.name);
      ImGui::EndDisabled();
      if (ImGui::IsItemDeactivatedAfterEdit()) {
        C.undo->push("Rename Shape", doc);
      }
      ui_group_gap();
    }
    ui_checks_row();
    bool on = changed_begin(look && (look->has_fill_set || look->has_outline_set));
    const std::string shape_path = "shapes[" + std::to_string(shape.id) + "].";
    int driven = 0;
    if (sub) {
      /* Its edges in the result drawn with the parent's line, or with its own (the rows below). */
      ImGui::BeginDisabled(reference);
      if (ui_checkbox("Use Parent Line", &shape.use_parent_line)) {
        C.undo->push("Use Parent Line", doc);
      }
      ImGui::EndDisabled();
      if (ImGui::IsItemHovered(ImGuiHoveredFlags_DelayNormal | ImGuiHoveredFlags_AllowWhenDisabled)) {
        ImGui::SetTooltip("Its edges take %s's line; off, this sub shape's own line",
                          parent_name.empty() ? "the parent" : parent_name.c_str());
      }
    }
    else {
      driven = ui_driver_field_begin(C, owner_layer.id, shape_path + "has_fill", -1);
      if (ui_checkbox("Fill", &shape.has_fill)) {
        C.undo->push("Shape Fill", doc);
      }
      ui_driver_field_end(C, owner_layer.id, shape_path + "has_fill", -1, driven);
    }
    if (!sub || !shape.use_parent_line) {
      ImGui::SameLine(0.0f, ui_space(UI_CHECK_GAP));
      driven = ui_driver_field_begin(C, owner_layer.id, shape_path + "has_outline", -1);
      if (ui_checkbox("Outline", &shape.has_outline)) {
        C.undo->push("Shape Outline", doc);
      }
      ui_driver_field_end(C, owner_layer.id, shape_path + "has_outline", -1, driven);
    }
    {
      std::vector<OpArgs> both;
      if (look && look->has_fill_set) {
        both.push_back(setting("has_fill")[0]);
      }
      if (look && look->has_outline_set) {
        both.push_back(setting("has_outline")[0]);
      }
      changed_end(C, on, "##changed_flags", both, both);
    }
    /* Where the line sits on the wireframe (anim/line_align.hh): the shape's own, not its material's, and only with
     * its outline on (off, nothing is moved and no room is kept for a line). A sub shape's line goes where its root's
     * does. */
    if (shape.has_outline && !sub) {
      on = changed_begin(look && look->align_set);
      ui_row_label("Placement");
      static const char *const NAMES[] = {"Inside", "Middle", "Outside"};
      static const LineAlign ALIGNS[] = {LineAlign::Inside, LineAlign::Middle, LineAlign::Outside};
      static const char *const TIPS[] = {
          "The line drawn inside the wireframe, narrowing where it can't fit",
          "The line drawn over the wireframe, half on each side",
          "The line drawn outside the wireframe, narrowing where it can't fit"};
      const float bw = (ImGui::GetContentRegionAvail().x - ui_space(UI_JOIN_GAP) * 2.0f) / 3.0f;
      for (int k = 0; k < 3; k++) {
        if (k > 0) {
          ImGui::SameLine(0.0f, ui_space(UI_JOIN_GAP));
        }
        const bool picked = shape.line_align == ALIGNS[k];
        if (picked) {
          ImGui::PushStyleColor(ImGuiCol_Button, ImGui::GetStyleColorVec4(ImGuiCol_ButtonActive));
        }
        ImGui::PushID(k);
        ui_join_in_row(k, 3);
        if (ui_button(NAMES[k], bw) && !picked) {
          shape.line_align = ALIGNS[k];
          C.undo->push("Line Placement", doc);
        }
        ImGui::PopID();
        if (picked) {
          ImGui::PopStyleColor();
        }
        if (ImGui::IsItemHovered(ImGuiHoveredFlags_DelayNormal)) {
          ImGui::SetTooltip("%s", TIPS[k]);
        }
      }
      changed_end(C, on, "##changed_align", setting("line_align"), setting("line_align"));
    }
    if (sub && shape.use_parent_line) {
      ui_panel_end();
      return;
    }
    /* A shape of several loops: how they fill together (Join Fills sets Even-Odd). */
    if (!sub && (shape_runs(drawing, shape).size() > 1 || shape.fill_rule != FillRule::Loops)) {
      ui_row_label("Fill Rule");
      static const char *const RULES[] = {"Each Loop", "Even-Odd", "Nonzero"};
      static const char *const TIPS[] = {"Each loop filled on its own, holes filled over",
                                         "A loop inside another is a hole, whichever way it was drawn",
                                         "A loop drawn the other way round is a hole"};
      int rule = int(shape.fill_rule);
      ImGui::BeginDisabled(reference);
      ImGui::SetNextItemWidth(-FLT_MIN);
      if (ImGui::BeginCombo("##fill_rule", RULES[rule])) {
        for (int k = 0; k < 3; k++) {
          if (ImGui::Selectable(RULES[k], k == rule)) {
            shape.fill_rule = FillRule(k);
            C.undo->push("Fill Rule", doc);
          }
          if (ImGui::IsItemHovered()) {
            ImGui::SetTooltip("%s", TIPS[k]);
          }
        }
        ImGui::EndCombo();
      }
      ImGui::EndDisabled();
    }
    /* Its look, shared or its own: below a line, the material row heading everything a material holds (the colours,
     * width and brush, their labels quieter), the shape's own settings above it. */
    const Material *shared = reference ? nullptr : material_find(doc, shape.material);
    ui_group_rule();
    {
      material_row(C, shape, reference);

      /* Line, then Fill, on one row: each a swatch (and, changed on a copy, a revert button), showing its colour as it
       * is whether or not its tick is on; E over one is its eyedropper. A linked shape's look is its material's: drivers go on the material, so
       * every shape sharing it shows them (drivers_onto_materials moves ones made on a shape there). */
      const uint64_t look_layer = shape.material ? 0 : owner_layer.id;
      const auto look_path = [&](const char *what) {
        return shape.material ? "materials[" + std::to_string(shape.material) + "]." + what
                              : "shapes[" + std::to_string(shape.id) + "]." + what;
      };
      ui_row_label_quiet("Line");
      const float fill_lead = std::round(ui_space(12.0f)), fill_tail = std::round(ui_space(8.0f));
      /* A sub shape's fill is its parent's: its line alone, the whole row. */
      const float half_w =
          sub ? ImGui::GetContentRegionAvail().x
              : std::floor((ImGui::GetContentRegionAvail().x - ImGui::CalcTextSize("Fill").x - fill_lead - fill_tail) *
                           0.5f);
      for (const bool fill_side : {false, true}) {
        if (fill_side && sub) {
          break;
        }
        if (fill_side) {
          ImGui::SameLine(0.0f, fill_lead);
          ImGui::AlignTextToFramePadding();
          ImGui::PushStyleColor(ImGuiCol_Text, ImGui::ColorConvertU32ToFloat4(ui_col(UiColor::LabelQuiet)));
          ImGui::TextUnformatted("Fill");
          ImGui::PopStyleColor();
          ImGui::SameLine(0.0f, fill_tail);
        }
        Color &c = fill_side ? shape.style.fill : shape.style.line;
        float rgba[4] = {c.r, c.g, c.b, c.a};
        /* Keyable, with its key button (a copy's follows its original): a ring round the swatch while it has keys. */
        const std::string key_path = "shapes[" + std::to_string(drawing_shape_index(drawing, shape.id)) + "]." +
                                     (fill_side ? "fill_color" : "line_color");
        const int key_state = reference ? 0 : fields_key_state(doc, owner_layer, {key_path});
        const float key_w = reference ? 0.0f : ui_key_button_width();
        const float swatch_w = (fill_side ? ImGui::GetContentRegionAvail().x : half_w) - key_w;
        const ImVec2 swatch_at = ImGui::GetCursorScreenPos();
        bool revert = false, finished = false;
        const bool color_on = changed_begin((look && (fill_side ? look->fill_set : look->line_set)) || swapped(fill_side) >= 0);
        ui_driver_next(look_layer, look_path(fill_side ? "fill" : "line"));
        const bool color_changed = color_half(C, fill_side ? "##fill" : "##line",
                                              fill_side ? "fill colour" : "line colour", rgba,
                                              swatch_w, &finished, color_on ? &revert : nullptr);
        shape_card_color_take(C, c, rgba, color_changed, finished, fill_side, ui_color_edit_eyedropped());
        material_field_reach(C, shared);
        const std::vector<OpArgs> change = color_change(fill_side, look && (fill_side ? look->fill_set : look->line_set));
        changed_end(C, color_on, fill_side ? "##changed_fill" : "##changed_line", change, change);
        if (!reference) {
          if (key_state > 0) {
            const float in = std::round(ui_space(1.0f));
            ImGui::GetWindowDrawList()->AddRect(
                ImVec2(swatch_at.x + in, swatch_at.y + in),
                ImVec2(swatch_at.x + swatch_w - in, swatch_at.y + ImGui::GetFrameHeight() - in),
                ui_col(key_state == 2 ? UiColor::FieldKeyedLit : UiColor::FieldAnimatedLit), ImGui::GetStyle().FrameRounding, 0,
                std::max(2.0f, ui_space(2.0f)));
          }
          ImGui::PushID(key_path.c_str());
          if (ui_key_button("##key", key_state)) {
            operator_call(C, "anim.keyframe_toggle", {{"layer", std::to_string(owner_layer.id)}, {"paths", key_path}});
          }
          ui_flash_row(owner_layer.id, key_path);
          const int pin = pin_state(owner_layer, {key_path}, key_state);
          if (ui_pin_menu("##pin", pin)) {
            pin_toggle(C, owner_layer.id, key_path, pin);
          }
          ImGui::PopID();
        }
        if (revert) {
          for (const OpArgs &args : change) {
            operator_call(C, "layer.reference_revert", args);
          }
        }
      }
      /* The line's own Layer Colors (its brush's copy), where any layer has one, and Reset to its brush's. */
      layer_colors_rows(C, doc, shape.style.brush, "Layer Color");
      ui_group_gap();
      on = changed_begin(look && look->width_set);
      ui_row_label_quiet("Line Width");
      /* Changed on a copy: a revert button joined beside it, as beside a changed colour. E over it is its eyedropper. */
      const float button_w = ImGui::GetFrameHeight() + ui_space(UI_JOIN_GAP);
      ImGui::SetNextItemWidth(on ? -button_w : -FLT_MIN);
      ui_join_next(on ? ImDrawFlags_RoundCornersLeft : ImDrawFlags_RoundCornersAll);
      const float units_to_pixels = float(doc.height) * 0.5f;
      float pixels = shape.style.line_width * units_to_pixels;
      /* Driven in pixels, as shown. */
      const std::string width_path = look_path("line_width");
      const int driven_width = ui_driver_field_begin(C, look_layer, width_path, -1);
      if (ui_drag_float("##width", &pixels, 0.1f, 0.0f, 500.0f, "%.1f px", ImGuiSliderFlags_AlwaysClamp)) {
        shape.style.line_width = pixels / units_to_pixels;
      }
      /* Let go of by Esc or a right click: as it was to the last bit. */
      ui_number_keeps("##width_kept", &shape.style.line_width, 1);
      if (ImGui::IsItemHovered(ImGuiHoveredFlags_DelayNormal) && !ImGui::IsItemActive()) {
        ImGui::SetTooltip("The line's width. E: eyedropper, take a shape's line width");
      }
      if (ui_eyedropper_key()) {
        ui_style_eyedropper_start("WIDTH", "line width");
      }
      shape_panel_field_note("width", ui_shape_eyedropper_active("WIDTH"));
      material_field_reach(C, shared);
      if (ImGui::IsItemDeactivatedAfterEdit()) {
        C.undo->push("Line Width", doc);
      }
      ui_driver_typed(C, look_layer, width_path, -1);
      ui_driver_field_end(C, look_layer, width_path, -1, driven_width);
      if (on) {
        ImGui::SameLine(0.0f, ui_space(UI_JOIN_GAP));
        ui_join_next(ImDrawFlags_RoundCornersRight);
        if (ui_revert_button("##revert_width", "Revert to the original's line width")) {
          operator_call(C, "layer.reference_revert", setting("line_width")[0]);
        }
      }
      changed_end(C, on, "##changed_width", setting("line_width"), setting("line_width"));

      /* The brush (editors/brush_editor.hh): its preview, opening the presets, with Brush Settings' button in it; E
       * over it is the brush eyedropper. */
      on = changed_begin(look && look->brush_set);
      const bool brush_revert = brush_row(C, shape.style.brush, shape.style, on ? "Revert to the original's brush" : nullptr);
      material_field_reach(C, shared);
      if (const BrushRowPlace place = brush_row_place(); place.drawn) {
        g_shape_panel_fields["brush"] = {place.min, place.max, ui_shape_eyedropper_active("BRUSH"), ImGui::GetFrameCount()};
      }
      if (brush_revert) {
        operator_call(C, "layer.reference_revert", setting("brush")[0]);
      }
      changed_end(C, on, "##changed_brush", setting("brush"), setting("brush"));
      if (sub) {
        ui_group_gap();
        ui_row_label("");
        ImGui::TextDisabled("Fill: %s's", parent_name.empty() ? "the parent" : parent_name.c_str());
        if (ImGui::IsItemHovered(ImGuiHoveredFlags_DelayNormal)) {
          ImGui::SetTooltip("A sub shape's fill is always its parent's: only its line is its own");
        }
      }
    }
    ui_panel_end();
  }
}

/* The selected edges (segments with both points selected). Visible is Hide Edge: off,
 * the outline isn't drawn along them, though fills still use them as a boundary. */
static void edge_panel(Context &C, VectorDrawing &drawing)
{
  const std::vector<ShapeEdge> edges = drawing_selected_edges(drawing);
  if (edges.empty() || !ui_panel_begin("Selected Edges")) {
    return;
  }
  bool visible = true;
  for (const ShapeEdge &e : edges) {
    visible = visible && !drawing.curves[e.curve].points[e.segment].edge_hidden;
  }
  ui_row_label(edges.size() == 1 ? "1 edge" : (std::to_string(edges.size()) + " edges").c_str());
  if (ui_checkbox("Visible", &visible)) {
    drawing_set_edges_hidden(drawing, edges, !visible);
    C.undo->push(visible ? "Show Edge" : "Hide Edge", *C.document);
  }
  if (ImGui::IsItemHovered(ImGuiHoveredFlags_DelayNormal)) {
    ImGui::SetTooltip("Draw the outline along the selected edges");
  }
  ui_panel_end();
}

/* What a Transform field of the Selected Points panel is dragging: the drawings as the drag began (each update starts
 * again from them, so nothing builds on the last), where it turns and scales about, and the average place then. */
struct PointsPanelDrag {
  std::string field;
  std::vector<Layer> kept;
  float2 pivot;
  float2 start;
  float value = 0.0f;
};
static PointsPanelDrag g_points_drag;

static void points_drag_restore(Context &C)
{
  for (const Layer &kept : g_points_drag.kept) {
    if (Layer *layer = layer_find(*C.document, kept.id)) {
      *layer = kept;
    }
  }
}

static void points_drag_begin(Context &C, const char *field, float2 average)
{
  PointsPanelDrag &d = g_points_drag;
  d = {};
  d.field = field;
  d.pivot = d.start = average;
  d.value = std::string(field).rfind("scale", 0) == 0 ? 1.0f : 0.0f;
  for (Layer *layer : editable_layers(C)) {
    d.kept.push_back(*layer);
  }
}

/* The change so far, from the drawings as the drag began; with `done`, as one undo step, and the drag over. */
static void points_drag_update(Context &C, float2 move, float2 scale, float degrees, bool done)
{
  points_drag_restore(C);
  const float2 pivot = g_points_drag.pivot;
  if (done) {
    g_points_drag = {};
    points_transform_apply(C, pivot, move, scale, degrees);
  }
  else {
    points_transform_preview(C, pivot, move, scale, degrees);
  }
}

/* After a Transform field: begins its drag, shows the change made so far live and makes it one undo step when let
 * go (mesh.transform_selected). `map` gives the move, scale and turn for the field's value. */
static void points_field_after(Context &C, const char *field, bool changed, float2 average,
                               const std::function<void(float2 &move, float2 &scale, float &degrees)> &map)
{
  if (ImGui::IsItemActivated()) {
    points_drag_begin(C, field, average);
  }
  if (g_points_drag.field != field) {
    return;
  }
  const bool done = ImGui::IsItemDeactivatedAfterEdit();
  if (changed || done) {
    float2 move, scale(1.0f, 1.0f);
    float degrees = 0.0f;
    map(move, scale, degrees);
    points_drag_update(C, move, scale, degrees, done);
  }
  if (ImGui::IsItemDeactivated()) {
    g_points_drag = {};
  }
}

/* The picked points' keys of their position (or width) on this frame: 2 every one keyed here (yellow), 1 some of them
 * animated (green), 0 none. */
static int points_key_state(const std::vector<Layer *> &layers, bool width, int frame)
{
  bool all = true, animated = false, any = false;
  for (const Layer *layer : layers) {
    for (const MeshPoint &p : layer->drawing.points) {
      if (p.selected) {
        any = true;
        animated |= width ? p.radius_keys.animated() : p.pos_keys.animated();
        all &= (width ? p.radius_keys.key_at(frame) != nullptr : p.pos_keys.key_at(frame) != nullptr);
      }
    }
  }
  return !any ? 0 : (all && animated) ? 2 : animated ? 1 : 0;
}

/* Right-click on a keyed field of the panel: Insert Keyframe / Delete Keyframe on the picked points. */
static void points_key_menu(Context &C, const char *id, const char *what, int state)
{
  if (ImGui::BeginPopupContextItem(id)) {
    if (ImGui::MenuItem("Insert Keyframe")) {
      operator_call(C, "mesh.points_keyframe", {{"what", what}, {"mode", "INSERT"}});
    }
    if (ImGui::MenuItem("Delete Keyframe", nullptr, false, state == 2)) {
      operator_call(C, "mesh.points_keyframe", {{"what", what}, {"mode", "DELETE"}});
    }
    ImGui::EndPopup();
  }
}

static void points_key_button(Context &C, const char *id, const char *what, int state)
{
  if (ui_key_button(id, state)) {
    operator_call(C, "mesh.points_keyframe", {{"what", what}, {"mode", state == 2 ? "DELETE" : "INSERT"}});
  }
}

static void points_row_label(const char *label)
{
  ui_row_label(label);
}

/* Position (the average of the picked points), Rotation and Scale, as a Transform panel in edit mode: where the
 * picked points show (bent by the bones), in the active layer's space; a turn and a scale about their average place,
 * resting at 0 and 1. */
static void points_transform_rows(Context &C, const std::vector<Layer *> &layers)
{
  float2 average;
  int count = 0;
  if (!points_picked_average(C, average, count)) {
    return;
  }
  const PointsPanelDrag &d = g_points_drag;
  const float spacing = 2.0f;
  const float key_w = ui_key_button_width();
  const int pos_state = points_key_state(layers, false, C.document->frame_current);
  points_row_label("Position");
  ImGui::PushID("points_median");
  {
    const float w = (ImGui::GetContentRegionAvail().x - key_w - spacing) * 0.5f;
    const int tint = ui_key_tint_push(pos_state);
    for (int axis = 0; axis < 2; axis++) {
      if (axis > 0) {
        ImGui::SameLine(0.0f, spacing);
      }
      ImGui::SetNextItemWidth(w);
      float value = axis == 0 ? average.x : average.y;
      const bool changed = ui_drag_float(axis == 0 ? "##x" : "##y", &value, 0.005f, -100000.0f, 100000.0f,
                                         axis == 0 ? "X  %.3f" : "Y  %.3f");
      if (ImGui::IsItemHovered(ImGuiHoveredFlags_DelayNormal)) {
        ImGui::SetTooltip(count == 1 ? "Where the point shows, bent by the bones (the active layer's space)" :
                                       "The selected points' average position, bent by the bones");
      }
      points_field_after(C, axis == 0 ? "x" : "y", changed, average, [&](float2 &move, float2 &, float &) {
        move = axis == 0 ? float2(value - g_points_drag.start.x, 0.0f) : float2(0.0f, value - g_points_drag.start.y);
      });
      points_key_menu(C, axis == 0 ? "##x_menu" : "##y_menu", "POSITION", pos_state);
    }
    ImGui::PopStyleColor(tint);
    points_key_button(C, "##median_key", "POSITION", pos_state);
  }
  ImGui::PopID();

  points_row_label("Rotation");
  ImGui::PushID("points_rotation");
  {
    ImGui::SetNextItemWidth(ImGui::GetContentRegionAvail().x - key_w);
    float degrees = d.field == "rotation" ? d.value : 0.0f;
    const bool changed = ui_drag_float("##rotation", &degrees, 0.5f, -36000.0f, 36000.0f, "%.1f\xC2\xB0");
    if (ImGui::IsItemHovered(ImGuiHoveredFlags_DelayNormal)) {
      ImGui::SetTooltip("Turn the selected points about their average place");
    }
    points_field_after(C, "rotation", changed, average, [&](float2 &, float2 &, float &turn) {
      g_points_drag.value = degrees;
      turn = degrees;
    });
  }
  ImGui::PopID();

  points_row_label("Scale");
  ImGui::PushID("points_scale");
  {
    const float w = (ImGui::GetContentRegionAvail().x - key_w - spacing) * 0.5f;
    for (int axis = 0; axis < 2; axis++) {
      if (axis > 0) {
        ImGui::SameLine(0.0f, spacing);
      }
      const char *field = axis == 0 ? "scale_x" : "scale_y";
      ImGui::SetNextItemWidth(w);
      float value = d.field == field ? d.value : 1.0f;
      const bool changed = ui_drag_float(axis == 0 ? "##x" : "##y", &value, 0.005f, -1000.0f, 1000.0f,
                                         axis == 0 ? "X  %.3f" : "Y  %.3f");
      if (ImGui::IsItemHovered(ImGuiHoveredFlags_DelayNormal)) {
        ImGui::SetTooltip("Scale the selected points about their average place");
      }
      points_field_after(C, field, changed, average, [&](float2 &, float2 &scale, float &) {
        g_points_drag.value = value;
        scale = axis == 0 ? float2(value, 1.0f) : float2(1.0f, value);
      });
    }
  }
  ImGui::PopID();
}

/* The picked points' widths or opacities as their field's drag began, for Esc and a right click to put back: a point held
 * at the most one can be on the way has lost its difference from the rest. */
static struct {
  bool width = false;
  float mean = 0.0f;
  std::vector<std::pair<uint64_t, std::vector<float>>> was;
} g_points_mean_drag;

/* After the Width or Opacity field: `value` taken, where it `changed`. */
static void points_mean_field(const std::vector<Layer *> &layers, bool width, float mean, float value, bool changed)
{
  auto &drag = g_points_mean_drag;
  if (ImGui::IsItemActivated()) {
    drag = {width, mean, {}};
    for (const Layer *l : layers) {
      std::vector<float> values;
      for (const MeshPoint &p : l->drawing.points) {
        values.push_back(width ? p.radius : p.opacity);
      }
      drag.was.emplace_back(l->id, std::move(values));
    }
  }
  if (!changed) {
    return;
  }
  bool same = value == drag.mean && drag.width == width && drag.was.size() == layers.size();
  for (size_t i = 0; same && i < layers.size(); i++) {
    same = drag.was[i].first == layers[i]->id && drag.was[i].second.size() == layers[i]->drawing.points.size();
  }
  for (size_t i = 0; same && i < layers.size(); i++) {
    std::vector<MeshPoint> &points = layers[i]->drawing.points;
    for (size_t p = 0; p < points.size(); p++) {
      if (points[p].selected) {
        (width ? points[p].radius : points[p].opacity) = drag.was[i].second[p];
      }
    }
  }
  if (!same) {
    points_mean_set(layers, width, value);
  }
}

/* Width and Opacity: the picked points' means over every drawing; Width scales the widths, Opacity moves each by as
 * much (mesh.points_mean_set). Width can be keyed. */
static void points_mean_rows(Context &C, const std::vector<Layer *> &layers)
{
  const float key_w = ui_key_button_width();
  const int width_state = points_key_state(layers, true, C.document->frame_current);
  points_row_label("Width");
  ImGui::SetNextItemWidth(ImGui::GetContentRegionAvail().x - key_w);
  const int tint = ui_key_tint_push(width_state);
  float width = points_mean(layers, true);
  const float width_was = width;
  const bool widened = ui_drag_float("##points_width", &width, 0.005f, 0.0f, POINT_RADIUS_MAX, "%.3f",
                                     ImGuiSliderFlags_AlwaysClamp);
  points_mean_field(layers, true, width_was, width, widened);
  ImGui::PopStyleColor(tint);
  if (ImGui::IsItemHovered(ImGuiHoveredFlags_DelayNormal)) {
    ImGui::SetTooltip("The selected points' width, as a multiple of the line width (Alt S)");
  }
  if (ImGui::IsItemDeactivatedAfterEdit()) {
    C.undo->push("Point Width", *C.document);
  }
  points_key_menu(C, "##width_menu", "WIDTH", width_state);
  points_key_button(C, "##width_key", "WIDTH", width_state);

  points_row_label("Opacity");
  ImGui::SetNextItemWidth(ImGui::GetContentRegionAvail().x - key_w);
  float opacity = points_mean(layers, false);
  const float opacity_was = opacity;
  const bool faded = ui_drag_float("##points_opacity", &opacity, 0.005f, 0.0f, 1.0f, "%.3f", ImGuiSliderFlags_AlwaysClamp);
  points_mean_field(layers, false, opacity_was, opacity, faded);
  if (ImGui::IsItemHovered(ImGuiHoveredFlags_DelayNormal)) {
    ImGui::SetTooltip("How solid the line is at the selected points, on average");
  }
  if (ImGui::IsItemDeactivatedAfterEdit()) {
    C.undo->push("Point Opacity", *C.document);
  }
}

/* The one point picked (over every drawing), when there is just one. */
static bool points_lone(const std::vector<Layer *> &layers, Layer **r_layer, int *r_point)
{
  int count = 0;
  for (Layer *layer : layers) {
    for (int i = 0; i < int(layer->drawing.points.size()); i++) {
      if (layer->drawing.points[size_t(i)].selected && count++ == 0) {
        *r_layer = layer;
        *r_point = i;
      }
    }
  }
  return count == 1;
}

/* Vertex Weights: the bones the one picked point follows and how strongly, each changed by dragging
 * (weight.point_set, one undo step when let go) or taken off with x. */
static void point_weights_panel(Context &C, const std::vector<Layer *> &layers)
{
  Layer *layer = nullptr;
  int index = -1;
  if (!points_lone(layers, &layer, &index)) {
    return;
  }
  const Layer *armature = layer_armature(*C.document, layer->id);
  if (!armature || armature->bones.empty() || !ui_panel_begin("Point Weights")) {
    return;
  }
  static float started = 0.0f;
  const std::vector<BoneWeight> weights = layer->drawing.points[size_t(index)].weights;
  bool any = false;
  for (const BoneWeight &w : weights) {
    const Bone *bone = bone_find(*armature, w.bone);
    if (!bone) {
      continue;
    }
    any = true;
    ImGui::PushID(int(w.bone));
    points_row_label(bone->name.c_str());
    const float x_w = ImGui::GetFrameHeight();
    ImGui::SetNextItemWidth(ImGui::GetContentRegionAvail().x - x_w - 4.0f);
    float value = w.weight;
    if (ui_drag_float("##weight", &value, 0.005f, 0.0f, 1.0f, "%.3f", ImGuiSliderFlags_AlwaysClamp)) {
      for (BoneWeight &own : layer->drawing.points[size_t(index)].weights) {
        if (own.bone == w.bone) {
          own.weight = value;
        }
      }
    }
    if (ImGui::IsItemActivated()) {
      started = w.weight;
    }
    if (ImGui::IsItemHovered(ImGuiHoveredFlags_DelayNormal)) {
      ImGui::SetTooltip("How strongly %s moves the point (0-1)", bone->name.c_str());
    }
    const auto set = [&](const OpArgs &extra) {
      OpArgs args = {{"layer", std::to_string(layer->id)}, {"point", std::to_string(index)},
                     {"bone", std::to_string(w.bone)}};
      args.insert(extra.begin(), extra.end());
      operator_call(C, "weight.point_set", args);
    };
    if (std::string text; ui_number_kept(value, &text)) {
      /* One undo step from the weight as the drag began. */
      for (BoneWeight &own : layer->drawing.points[size_t(index)].weights) {
        if (own.bone == w.bone) {
          own.weight = started;
        }
      }
      set({{"weight", text}});
    }
    ImGui::SameLine(0, 4);
    if (ui_icon_button("x", "remove", x_w)) {
      set({{"remove", "1"}});
    }
    if (ImGui::IsItemHovered(ImGuiHoveredFlags_DelayNormal)) {
      ImGui::SetTooltip("Take %s off the point", bone->name.c_str());
    }
    ImGui::PopID();
  }
  if (!any) {
    points_row_label("");
    ImGui::TextDisabled("No bones");
  }
  ui_panel_end();
}

/* The selected points of every drawing being edited (`layers`, the one whose handles show first): their Transform
 * (Position, Rotation, Scale), Width and Opacity, the handles' alignment and the first drawing's handle rows; then the
 * one picked point's weights. */
static void selected_points_panel(Context &C, const std::vector<Layer *> &layers)
{
  if (layers.empty()) {
    return;
  }
  VectorDrawing &first = layers.front()->drawing;
  if (points_mean(layers, true) < 0.0f) {
    /* Only a handle picked on its own: just its row. */
    if (!point_panel_handles(first).empty() && ui_panel_begin("Selected Points")) {
      handle_rows(C, first);
      ui_panel_end();
    }
    return;
  }
  if (ui_panel_begin("Selected Points")) {
    points_transform_rows(C, layers);
    ui_group_gap();
    points_mean_rows(C, layers);
    ui_group_gap();
    /* Align: the handles stay in line (moving one turns the other); a mix shows a dash. */
    points_row_label("Handles");
    const int alignment = drawing_selected_alignment(first);
    bool aligned = alignment == 1;
    if (alignment == -2) {
      ImGui::PushItemFlag(ImGuiItemFlags_MixedValue, true);
    }
    if (ui_checkbox("Aligned", &aligned)) {
      operator_call(C, aligned ? "mesh.handles_align" : "mesh.handles_unalign");
    }
    if (alignment == -2) {
      ImGui::PopItemFlag();
    }
    if (ImGui::IsItemHovered(ImGuiHoveredFlags_DelayNormal)) {
      ImGui::SetTooltip("Keep each point's handles in line (Alt moves one alone)");
    }
    handle_rows(C, first);
    ui_panel_end();
  }
  point_weights_panel(C, layers);
}

/* The drawings being edited with points or handles picked, `first` first. */
static std::vector<Layer *> layers_points_picked(Context &C, Layer *first)
{
  std::vector<Layer *> out;
  for (Layer *layer : editable_layers(C)) {
    bool picked = std::any_of(layer->drawing.points.begin(), layer->drawing.points.end(),
                              [](const MeshPoint &p) { return p.selected; });
    for (const Curve &c : layer->drawing.curves) {
      for (const CurvePoint &cp : c.points) {
        picked = picked || cp.select_in || cp.select_out;
      }
    }
    if (picked) {
      out.insert(layer == first ? out.begin() : out.end(), layer);
    }
  }
  return out;
}

/* What the Selected Points panel shows over: the Drawing tab's drawings with a bone layer worked in, else the drawings
 * being edited with points picked, the active one first. */
static std::vector<Layer *> points_panel_layers(Context &C)
{
  Layer *active = document_active_layer(*C.document);
  if (active && active->is_bone_layer()) {
    return bone_tab_drawings(*C.document);
  }
  Layer *layer = nullptr;
  editable_drawing(C, &layer);
  return layers_points_picked(C, layer);
}

PointsPanelValues points_panel_values_test(Context &C)
{
  PointsPanelValues v;
  const std::vector<Layer *> layers = points_panel_layers(C);
  if (layers.empty() || !points_picked_average(C, v.median, v.count)) {
    return v;
  }
  v.shown = true;
  v.label = "Position";
  v.key = points_key_state(layers, false, C.document->frame_current);
  v.width_key = points_key_state(layers, true, C.document->frame_current);
  v.width = points_mean(layers, true);
  v.opacity = points_mean(layers, false);
  Layer *layer = nullptr;
  int index = -1;
  if (points_lone(layers, &layer, &index)) {
    if (const Layer *armature = layer_armature(*C.document, layer->id)) {
      v.weights_shown = !armature->bones.empty();
      for (const BoneWeight &w : layer->drawing.points[size_t(index)].weights) {
        if (const Bone *bone = bone_find(*armature, w.bone)) {
          v.weights.emplace_back(bone->name, w.weight);
        }
      }
    }
  }
  return v;
}

bool shape_card_edit_test(Context &C, uint64_t layer_id, int shape_index, const std::string &field,
                          const std::vector<float> &value, bool push)
{
  Layer *layer = layer_find(*C.document, layer_id);
  if (!layer || shape_index < 0 || shape_index >= int(layer->drawing.shapes.size()) || value.empty()) {
    return false;
  }
  Shape &shape = layer->drawing.shapes[size_t(shape_index)];
  ShapeCardSpread spread;
  shape_card_spread_begin(C, *layer, shape, spread);
  std::string name;
  const auto rgba = [&](Color &c) {
    if (value.size() >= 4) {
      c = {value[0], value[1], value[2], value[3]};
    }
  };
  if (field == "has_fill") {
    shape.has_fill = value[0] != 0.0f;
    name = "Shape Fill";
  }
  else if (field == "has_outline") {
    shape.has_outline = value[0] != 0.0f;
    name = "Shape Outline";
  }
  else if (field == "fill_rule") {
    shape.fill_rule = FillRule(std::clamp(int(value[0]), 0, 2));
    name = "Fill Rule";
  }
  else if (field == "fill") {
    rgba(shape.style.fill);
    name = "Fill Color";
  }
  else if (field == "line") {
    rgba(shape.style.line);
    name = "Line Color";
  }
  else if (field == "line_width") {
    shape.style.line_width = value[0];
    name = "Line Width";
  }
  /* As the Line or Fill row takes an eyedropper's pick: written, then pushed (shape_card_color_take). */
  else if ((field == "fill_eyedropper" || field == "line_eyedropper") && value.size() >= 4) {
    const bool fill = field == "fill_eyedropper";
    shape_card_color_take(C, fill ? shape.style.fill : shape.style.line, value.data(), true, push, fill, true);
    shape_card_spread_end(C, spread);
    return true;
  }
  if (!name.empty() && push && C.undo) {
    C.undo->push(name, *C.document);
  }
  shape_card_spread_end(C, spread);
  return !name.empty();
}

bool points_panel_drag_test(Context &C, const std::string &field, const std::vector<float> &values,
                            const std::function<void()> &during)
{
  float2 average;
  int count = 0;
  if (values.empty() || points_panel_layers(C).empty() || !points_picked_average(C, average, count)) {
    return false;
  }
  points_drag_begin(C, field.c_str(), average);
  for (size_t i = 0; i < values.size(); i++) {
    const float value = values[i];
    float2 move, scale(1.0f, 1.0f);
    float degrees = 0.0f;
    if (field == "x" || field == "y") {
      move = field == "x" ? float2(value - g_points_drag.start.x, 0.0f) : float2(0.0f, value - g_points_drag.start.y);
    }
    else if (field == "rotation") {
      degrees = value;
    }
    else if (field == "scale_x" || field == "scale_y") {
      scale = field == "scale_x" ? float2(value, 1.0f) : float2(1.0f, value);
    }
    else {
      g_points_drag = {};
      return false;
    }
    const bool done = i + 1 == values.size();
    points_drag_update(C, move, scale, degrees, done);
    if (during && !done) {
      during();
    }
  }
  return true;
}

void properties_show_bone(Context &C, uint64_t armature, bool bone, const std::string &fix)
{
  if (!fix.empty()) {
    g_bone_fix_lists[armature].picked = fix;
  }
  if (C.wm) {
    C.wm->properties_tab_request = !bone ? TAB_DRAWING : fix.empty() ? TAB_BONE : TAB_BONE_ACTIONS;
  }
}

std::vector<PropertiesTabEntry> properties_tabs(Document &doc)
{
  const Layer *active_layer = document_active_layer(doc);
  const bool bones = active_layer && active_layer->is_bone_layer();
  /* Every layer has a Modifiers tab, left of its data tab: groups for the deforms that bend what is in them, pictures,
   * video and text for Armature alone. */
  const bool modifiers = active_layer != nullptr;
  /* One order always (Object, Modifiers, Data, Bone, Bone Constraints, Material): the
   * layer's own settings, then its kind's data tab (Vector, Armature, Media, Text), then a drawing's
   * Shape or a bone layer's Bone, Bone Actions and Bone Constraints, then a reference's link. */
  std::vector<PropertiesTabEntry> tabs = {{"Document", TAB_DOCUMENT}};
  const bool camera = doc.camera.selected;
  const bool vector = active_layer && active_layer->has_drawing();
  const bool reference = active_layer && active_layer->is_reference();
  const bool media = active_layer && active_layer->is_media();
  const bool text = active_layer && active_layer->is_text();
  if (camera) {
    /* The picked camera is what Properties shows, beside Document, as an active
     * object's tabs would be: it has no layer, masking, modifier or drawing settings. */
    tabs.push_back({"Camera", TAB_CAMERA});
  }
  else {
    tabs.push_back({"Layer", TAB_LAYER});
    if (active_layer) {
      tabs.push_back({"Masking", TAB_MASKING});
    }
    if (modifiers) {
      tabs.push_back({"Modifiers", TAB_MODIFIERS});
    }
    if (vector || bones) {
      tabs.push_back({bones ? "Armature" : "Points", TAB_DRAWING});
    }
    if (media) {
      tabs.push_back({"Media", TAB_MEDIA});
    }
    if (text) {
      tabs.push_back({"Text", TAB_TEXT});
    }
    if (active_layer && active_layer->is_gradient()) {
      /* A gradient has no shapes: its stops instead. */
      tabs.push_back({"Gradient", TAB_GRADIENT});
    }
    else if (vector) {
      tabs.push_back({"Shapes", TAB_SHAPE});
    }
    if (bones) {
      /* With only the points of drawings edited with the bones picked, the tab is theirs: Drawing, and no actions or
       * constraints (a drawing has none). */
      const bool drawing = !bone_tab_drawings(doc).empty();
      tabs.push_back({drawing ? "Drawing" : "Bone", TAB_BONE});
      if (!drawing) {
        tabs.push_back({"Bone Actions", TAB_BONE_ACTIONS});
        /* A controller's too: its knob takes what places a bone, its box what turns one. */
        tabs.push_back({"Bone Constraints", TAB_CONSTRAINTS});
      }
    }
    if (reference) {
      tabs.push_back({"Reference", TAB_REFERENCE});
    }
  }
  return tabs;
}

/* A tab's icon (scripts/icons), by what it shows. */
static const char *tab_icon(const PropertiesTabEntry &tab)
{
  switch (tab.id) {
    case TAB_DOCUMENT:
      return "tab_document";
    case TAB_CAMERA:
      return "tab_camera";
    case TAB_LAYER:
      return "tab_layer";
    case TAB_MASKING:
      return "tab_masking";
    case TAB_MODIFIERS:
      return "tab_modifiers";
    case TAB_DRAWING:
      return std::strcmp(tab.label, "Armature") == 0 ? "tab_armature" : "tab_vector";
    case TAB_MEDIA:
      return "tab_media";
    case TAB_TEXT:
      return "tab_text";
    case TAB_GRADIENT:
      return "tab_gradient";
    case TAB_SHAPE:
      return "tab_shape";
    case TAB_BONE:
      return std::strcmp(tab.label, "Drawing") == 0 ? "tab_drawing" : "tab_bone";
    case TAB_BONE_ACTIONS:
      return "tab_bone_actions";
    case TAB_CONSTRAINTS:
      return "tab_constraints";
    case TAB_REFERENCE:
      return "tab_reference";
  }
  return "tab_document";
}

/* A tab's colour: the document's grey, blue for what every layer has (Layer, Masking, Modifiers), green
 * for what its kind has, a bone layer's every tab of its own (Armature, Bone, Bone Actions, Bone Constraints) in
 * the bone groups' colour. Tabs of one colour stand together, set apart from the next. */
static ImU32 tab_color(const PropertiesTabEntry &tab)
{
  if (tab.id == TAB_DRAWING && std::strcmp(tab.label, "Armature") == 0) {
    return ui_col(UiColor::LayerBone);
  }
  switch (tab.id) {
    case TAB_DOCUMENT:
    case TAB_CAMERA:
      return ICON_COL_DOCUMENT;
    case TAB_LAYER:
    case TAB_MASKING:
    case TAB_MODIFIERS:
      return ICON_COL_LAYER;
    /* Kinds with a colour of their own in the theme (Layer Types). */
    case TAB_MEDIA:
      return ui_col(UiColor::LayerRaster);
    case TAB_BONE:
    case TAB_BONE_ACTIONS:
    case TAB_CONSTRAINTS:
      return ui_col(UiColor::LayerBone);
    default:
      return ICON_COL_DATA;
  }
}

unsigned int properties_tab_rgb(const PropertiesTabEntry &tab)
{
  const ImU32 c = tab_color(tab);
  return ((c & 0xFF) << 16) | (c & 0xFF00) | ((c >> 16) & 0xFF);
}

/* The tabs down the editor's left side: a dark strip of icons from `top` to the bottom, grouped by
 * colour, the shown one in the panels' shade and joined to them. Returns the strip's width. */
static float properties_tab_strip(const std::vector<PropertiesTabEntry> &tabs, int &shown, Area &area, float top)
{
  const ImVec2 wpos = ImGui::GetWindowPos(), wsize = ImGui::GetWindowSize();
  const float strip_w = std::round(ui_space(30.0f)), side = std::round(ui_space(2.0f));
  const float tab_h = std::round(ui_space(24.0f)), tab_gap = std::max(1.0f, std::round(ui_space(1.0f)));
  const float group_gap = std::round(ui_space(16.0f)), icon = std::round(ui_space(14.0f));
  const float rounding = std::round(ui_space(4.0f));
  ImDrawList *dl = ImGui::GetWindowDrawList();
  dl->AddRectFilled(ImVec2(wpos.x, top), ImVec2(wpos.x + strip_w, wpos.y + wsize.y), ui_col(UiColor::TabStrip));
  float y = top + std::round(ui_space(6.0f));
  for (size_t i = 0; i < tabs.size(); i++) {
    if (i > 0) {
      y += tab_color(tabs[i]) == tab_color(tabs[i - 1]) ? tab_gap : group_gap;
    }
    const ImVec2 min(wpos.x + side, y);
    ImGui::SetCursorScreenPos(min);
    ImGui::PushID(tabs[i].id);
    if (ImGui::InvisibleButton("##tab", ImVec2(strip_w - side * 2.0f, tab_h))) {
      area.properties_tab = shown = tabs[i].id;
    }
    const bool hovered = ImGui::IsItemHovered();
    if (ImGui::IsItemHovered(ImGuiHoveredFlags_DelayNormal)) {
      ImGui::SetTooltip("%s", tabs[i].label);
    }
    ImGui::PopID();
    if (shown == tabs[i].id) {
      /* Out to the strip's edge, where the panels start: one piece with them. */
      dl->AddRectFilled(min, ImVec2(wpos.x + strip_w, y + tab_h), ImGui::GetColorU32(ImGuiCol_WindowBg), rounding,
                        ImDrawFlags_RoundCornersLeft);
    }
    else if (hovered) {
      dl->AddRectFilled(min, ImVec2(wpos.x + strip_w - side, y + tab_h), ui_col(UiColor::TabStripTab), rounding);
    }
    ui_icon_centered(dl, tab_icon(tabs[i]), ImVec2(min.x + (strip_w - side * 2.0f) * 0.5f, y + tab_h * 0.5f), icon,
                     tab_color(tabs[i]));
    y += tab_h;
  }
  return strip_w;
}

void properties_draw(Area &area, Context &C)
{
  OANIM_PROFILE("properties_draw");
  C.wm->mask_area_hover = {};
  C.wm->mask_tab_shown = false;
  /* A property shown from the timeline: its panel opens and its row flashes (see ui_flash_bind). */
  struct FlashBinding {
    explicit FlashBinding(WindowManager *wm) { ui_flash_bind(wm); }
    ~FlashBinding() { ui_flash_bind(nullptr); }
  } flash_binding(C.wm);
  /* The area draws edge to edge (area_draw): the header has half the window's padding above and below it, the tabs
   * run down the left edge, and the panels keep the padding inside their own child. */
  const ImGuiStyle &st = ImGui::GetStyle();
  const ImVec2 wpos = ImGui::GetWindowPos(), wsize = ImGui::GetWindowSize();
  const float header_pad = std::round(st.WindowPadding.y * 0.5f);
  ImGui::SetCursorScreenPos(ImVec2(wpos.x, wpos.y + header_pad));
  header_row_begin("header", ImGui::GetCursorScreenPos(),
                   ImVec2(wpos.x + wsize.x, wpos.y + header_pad + ImGui::GetFrameHeight()),
                   ImGui::GetColorU32(ImGuiCol_WindowBg));
  area_editor_type_menu(area);
  /* Where the shown tab's name goes, past the editor-type button (drawn once the tab is known). */
  const ImVec2 name_at(ImGui::GetItemRectMax().x + std::round(ui_space(10.0f)), ImGui::GetItemRectMin().y);
  /* A search box at the header's right: only the panels whose name has the text show. */
  static std::map<int, std::string> searches;
  std::string &search = searches[area.id];
  const float header_bottom = std::round(wpos.y + header_pad * 2.0f + ImGui::GetFrameHeight());
  ImGui::GetWindowDrawList()->AddLine(ImVec2(wpos.x, header_bottom + 0.5f), ImVec2(wpos.x + wsize.x, header_bottom + 0.5f),
                                      ui_col(UiColor::TabStripLine));
  if (C.wm->properties_tab_request >= 0) {
    area.properties_tab = C.wm->properties_tab_request;
    C.wm->properties_tab_request = -1;
  }
  const Layer *active_layer = document_active_layer(*C.document);
  const bool camera = C.document->camera.selected;
  const std::vector<PropertiesTabEntry> tabs = properties_tabs(*C.document);
  const bool bones = active_layer && active_layer->is_bone_layer();
  /* The tab picked shows when it applies; otherwise Layer (the camera's own with the camera picked),
   * the pick kept for when it applies again. */
  int shown = area.properties_tab;
  if (camera && shown != TAB_DOCUMENT) {
    shown = TAB_CAMERA;
  }
  if (std::none_of(tabs.begin(), tabs.end(), [&](const PropertiesTabEntry &t) { return t.id == shown; })) {
    shown = TAB_LAYER;
  }
  for (const PropertiesTabEntry &t : tabs) {
    if (t.id == shown) {
      /* The shown tab's name in the header, as the tabs carry only icons. */
      const float y = name_at.y + std::round((ImGui::GetFrameHeight() - ImGui::GetFontSize()) * 0.5f);
      ImGui::GetWindowDrawList()->AddText(ImVec2(name_at.x, y), ui_col(UiColor::Text), t.label);
      ImGui::SetCursorScreenPos(name_at);
      ImGui::Dummy(ImVec2(ImGui::CalcTextSize(t.label).x, ImGui::GetFrameHeight()));
      break;
    }
  }
  {
    /* As wide as there is room for up to 120, and no less than 60. */
    const float edge = std::round(ui_space(6.0f));
    ImGui::SameLine(0.0f, std::round(ui_space(7.0f)));
    const float search_w = std::clamp(header_row_room(edge), ui_space(60.0f), std::round(ui_space(120.0f)));
    header_row_right(search_w, edge);
    ui_search_field("##properties_search", &search, search_w);
    header_row_end(edge);
  }
  const float body_top = header_bottom + 1.0f;
  const float strip_w = properties_tab_strip(tabs, shown, area, body_top);
  ImGui::SetCursorScreenPos(ImVec2(wpos.x + strip_w, body_top));
  ui_panel_filter(search);
  if (ImGui::BeginChild("##properties", ImVec2(0, 0), ImGuiChildFlags_AlwaysUseWindowPadding, ImGuiWindowFlags_NoScrollbar)) {
    ui_overlay_scrollbar_y();
    /* Each tab's panels in boxes, in the order kept for that tab. */
    std::string tab_name = "Document";
    for (const PropertiesTabEntry &t : tabs) {
      if (t.id == shown) {
        tab_name = t.label;
      }
    }
    ui_boxes_begin("Properties/" + tab_name);
    /* Each tab's panels open and fold on their own, as they are ordered on their own. */
    ui_fold_scope_set("Properties/" + tab_name);
    switch (shown) {
      case TAB_LAYER:
        layer_tab(C);
        break;
      case TAB_CAMERA:
        camera_tab(C);
        break;
      case TAB_MASKING:
        masking_tab(C);
        break;
      case TAB_MODIFIERS:
        modifiers_panel(C, *document_active_layer(*C.document));
        break;
      case TAB_REFERENCE:
        reference_tab(C);
        break;
      case TAB_MEDIA:
        media_tab(C);
        break;
      case TAB_TEXT:
        properties_text_tab(C);
        break;
      case TAB_GRADIENT:
        properties_gradient_tab(C);
        break;
      case TAB_CONSTRAINTS:
        constraints_panel(C, *armature_worked_on(*C.document, C.document->active_layer));
        break;
      case TAB_DRAWING:
        if (bones) {
          /* The skeleton as a whole: its collections, every bone. */
          bone_collections_panel(C, *document_active_layer(*C.document));
          actions_panel(C, *document_active_layer(*C.document));
          bones_panel(C, *document_active_layer(*C.document));
        }
        else {
          drawing_tab(C, false);
        }
        break;
      case TAB_SHAPE:
        drawing_tab(C, true);
        break;
      case TAB_BONE: {
        /* Only drawings' points picked: those drawings (the tab is Drawing). */
        if (const std::vector<Layer *> drawings = bone_tab_drawings(*C.document); !drawings.empty()) {
          controller_preview_clear();
          bone_tab_drawing_panels(C, drawings);
          break;
        }
        /* The active bone alone; with none, the tab stays and says how to get one. */
        Layer &armature = *armature_worked_on(*C.document, C.document->active_layer);
        if (!bone_find(armature, armature.active_bone)) {
          ImGui::TextDisabled("No active bone: click a bone to edit it.");
          break;
        }
        bone_panel(C, armature);
        bone_bendy_panel(C, armature);
        bone_relations_panel(C, armature);
        bone_collections_chips_panel(C, armature);
        bone_display_panel(C, armature);
        break;
      }
      case TAB_BONE_ACTIONS: {
        /* What the active bone plays: its actions, the fixes that follow it, a knob's spots. */
        Layer &armature = *armature_worked_on(*C.document, C.document->active_layer);
        const Bone *active = bone_find(armature, armature.active_bone);
        if (!active) {
          controller_preview_clear();
          ImGui::TextDisabled("No active bone: click a bone to see its actions.");
          break;
        }
        bone_actions_panel(C, armature);
        bone_fixes_panel(C, armature);
        /* (Found again: a panel above may have changed the bones.) */
        active = bone_find(armature, armature.active_bone);
        if (active && bone_is_controller(*active)) {
          controller_spots_panel(C, armature, *active);
        }
        else {
          controller_preview_clear();
        }
        break;
      }
      default:
        document_tab(C);
        break;
    }
    ui_boxes_end();
    ui_fold_scope_set("");
    ui_overlay_scrollbar_y_draw();
  }
  ImGui::EndChild();
  ui_panel_filter(std::string());
}

}  // namespace oanim
