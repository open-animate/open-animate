#include "editors/frame_shelf.hh"

#include <algorithm>
#include <climits>
#include <map>
#include <string>
#include <vector>

#define IMGUI_DEFINE_MATH_OPERATORS
#include "imgui.h"
#include "imgui_internal.h"
#include "imgui_stdlib.h"

#include "anim/edit_pose.hh"
#include "anim/frame_by_frame.hh"
#include "core/id_text.hh"
#include "data/document.hh"
#include "editors/switch_thumbnails.hh"
#include "editors/timeline_frames.hh"
#include "editors/ui.hh"
#include "ops/operator.hh"
#include "ui/ui_colors.hh"
#include "wm/context.hh"

namespace oanim {

struct FrameTiles {
  uint64_t owner = 0;
  int menu = 0, renaming = 0, deleting = 0;
  bool focus = false, ask = false;
  std::string name, frames;
};
/* Each shelf open has its own, by its area; `g_tiles_area` is the one being drawn. */
static std::map<int, FrameTiles> g_tiles;
static int g_tiles_area = 0;
static FrameTiles &tiles_state()
{
  return g_tiles[g_tiles_area];
}

static bool has_text(std::string name, std::string search)
{
  const auto lower = [](std::string &s) {
    std::transform(s.begin(), s.end(), s.begin(), [](unsigned char c) { return char(std::tolower(c)); });
  };
  lower(name);
  lower(search);
  return search.empty() || name.find(search) != std::string::npos;
}

/* The frames a drawing is shown on, "frames 5 to 8 and 13 to 16". */
static std::string shown_on(const Layer &owner, int id)
{
  std::string said;
  int n = 0;
  for (const FrameBlock &b : frame_blocks(owner)) {
    if (b.drawing != id) {
      continue;
    }
    if (++n > 4) {
      return said + " and more";
    }
    const int first = std::max(b.start, 1);
    said += (n == 1 ? "" : ", ") + std::to_string(first) +
            (b.end == INT_MAX ? " on" : b.end - first > 1 ? " to " + std::to_string(b.end - 1) : "");
  }
  return said;
}

static void tile_menu(Context &C, const Layer &owner, int id)
{
  const FrameDrawing *drawing = frame_drawing_find(owner, id);
  if (!drawing) {
    return;
  }
  const std::string layer = std::to_string(owner.id), text = id_text(uint64_t(id));
  ImGui::TextUnformatted(frame_drawing_name(owner, id).c_str());
  const std::string frames = shown_on(owner, id);
  ImGui::TextDisabled("%s", frames.empty() ? "Not shown" : ("Shown on " + frames).c_str());
  ImGui::Separator();
  if (ui_menu_item("Rename")) {
    tiles_state().renaming = id;
    tiles_state().name = frame_drawing_name(owner, id);
    tiles_state().focus = true;
  }
  if (ui_submenu_begin("Mark")) {
    static constexpr const char *IDS[] = {"NONE", "KEY", "BREAKDOWN", "IN_BETWEEN"};
    static constexpr const char *NAMES[] = {"None", "Key", "Breakdown", "In-between"};
    const int now = int(drawing->mark);
    for (int i = 0; i < 4; i++) {
      if (ui_menu_item(NAMES[i], nullptr, now == i)) {
        operator_call(C, "fbf.mark_set", {{"layer", layer}, {"drawing", text}, {"mark", IDS[i]}});
        ui_submenu_end();
        return;
      }
    }
    ui_submenu_end();
  }
  if (ui_menu_item("Duplicate")) {
    operator_call(C, "fbf.drawing_duplicate", {{"layer", layer}, {"drawing", text}});
    return;
  }
  ImGui::Separator();
  ImGui::PushStyleColor(ImGuiCol_Text, ui_col(UiColor::MenuDanger));
  const bool deleting = ui_menu_item(frames.empty() ? "Delete" : "Delete...");
  ImGui::PopStyleColor();
  if (deleting) {
    if (frames.empty()) {
      operator_call(C, "fbf.drawing_delete", {{"layer", layer}, {"drawing", text}});
    }
    else {
      tiles_state().deleting = id;
      tiles_state().frames = frames;
      tiles_state().ask = true;
    }
  }
}

void frame_shelf_draw(Context &C, int area, const std::string &search, float tile)
{
  g_tiles_area = area;
  const Document &doc = *C.document;
  const Layer *owner = frames_owner(doc, doc.active_layer);
  if (!owner) {
    return;
  }
  if (tiles_state().owner != owner->id) {
    tiles_state() = {};
    tiles_state().owner = owner->id;
  }
  const std::string layer = std::to_string(owner->id);
  const uint64_t member = owner->id != doc.active_layer ? doc.active_layer : 0;
  const ImGuiIO &io = ImGui::GetIO();
  ImDrawList *dl = ImGui::GetWindowDrawList();
  const int frame = document_frame(doc), shown = frame_drawing_at(*owner, frame);
  const float name_h = ImGui::GetTextLineHeight() + 4.0f, gap = 6.0f, avail = ImGui::GetContentRegionAvail().x;
  const int pixels = int(tile * std::max(1.0f, io.DisplayFramebufferScale.x));
  const ImVec2 start = ImGui::GetCursorScreenPos();
  float x = 0.0f, y = start.y;
  /* What was clicked, run once every tile is drawn: it can change the list. */
  int place = 0;
  bool add = false, menu = false, add_menu = false;
  std::vector<int> ids;
  for (const int id : frame_drawings_in_order(*owner)) {
    if (has_text(frame_drawing_name(*owner, id), search)) {
      ids.push_back(id);
    }
  }
  /* By when they were made, not when they are shown: a tile stays where it is as the timing changes. */
  std::sort(ids.begin(), ids.end());
  /* + last. */
  ids.push_back(0);
  for (const int id : ids) {
    if (x > 0.0f && x + tile > avail) {
      x = 0.0f;
      y += tile + name_h + gap;
    }
    const ImVec2 at(start.x + x, y), end = at + ImVec2(tile, tile), name_at(at.x, end.y + 2.0f);
    x += tile + gap;
    ImGui::SetCursorScreenPos(at);
    ImGui::PushID(id);
    ImGui::InvisibleButton("##tile", ImVec2(tile, tile + (id ? name_h : 0.0f)));
    const bool over = ImGui::IsItemHovered();
    /* On the document's own paper, as lines alone wouldn't show on the panel's. */
    const Color &paper = doc.background;
    dl->AddRectFilled(at, end, id == 0 ? ui_col(UiColor::ThumbBack) : ImGui::ColorConvertFloat4ToU32(ImVec4(paper.r, paper.g, paper.b, 1.0f)), 4.0f);
    if (id == 0) {
      const ImVec2 c = at + ImVec2(tile * 0.5f, tile * 0.5f);
      const float r = tile * 0.18f;
      dl->AddLine(c - ImVec2(r, 0), c + ImVec2(r, 0), ui_col(UiColor::AssetShelfPlusPicked), 2.0f);
      dl->AddLine(c - ImVec2(0, r), c + ImVec2(0, r), ui_col(UiColor::AssetShelfPlusPicked), 2.0f);
      if (over) {
        dl->AddRect(at, end, ui_col(UiColor::AssetShelfHover), 4.0f);
        ImGui::SetItemTooltip("A new drawing after the one shown (right-click: a copy of it, or an empty one as long)");
      }
      add = ImGui::IsItemClicked(ImGuiMouseButton_Left);
      add_menu = ImGui::IsItemClicked(ImGuiMouseButton_Right);
      ImGui::PopID();
      continue;
    }
    const FrameDrawing &drawing = *frame_drawing_find(*owner, id);
    const std::string name = frame_drawing_name(*owner, id);
    const int uses = frame_drawing_uses(*owner, id);
    /* One never shown, a spare, dimmed. */
    const float strength = uses == 0 ? 0.45f : 1.0f;
    if (const unsigned int picture = frame_thumbnail(*C.document, *owner, id, member, pixels)) {
      dl->AddImage(ImTextureRef(ImTextureID(intptr_t(picture))), at + ImVec2(2, 2), end - ImVec2(2, 2), ImVec2(0, 0),
                   ImVec2(1, 1), ImGui::ColorConvertFloat4ToU32(ImVec4(1, 1, 1, strength)));
    }
    if (drawing.mark != FrameMark::None) {
      const float s = tile * 0.2f;
      dl->AddTriangleFilled(ImVec2(end.x - s, at.y), ImVec2(end.x, at.y), ImVec2(end.x, at.y + s), frame_mark_color(int(drawing.mark)));
    }
    if (uses > 1) {
      const std::string times = "\xC3\x97" + std::to_string(uses);
      const ImVec2 size = ImGui::CalcTextSize(times.c_str());
      const ImVec2 corner = end - size - ImVec2(6.0f, 2.0f);
      dl->AddRectFilled(corner, end, ui_col(UiColor::ThumbBack), 4.0f, ImDrawFlags_RoundCornersTopLeft);
      dl->AddText(corner + ImVec2(3.0f, 1.0f), ui_col(UiColor::AssetShelfName), times.c_str());
    }
    if (id == shown) {
      /* (Accent: a pale outline is lost round a pale paper.) */
      dl->AddRect(at - ImVec2(2, 2), end + ImVec2(2, 2), ui_col(UiColor::AccentOutline), 5.0f, 0, 3.0f);
    }
    else if (over) {
      dl->AddRect(at, end, ui_col(UiColor::AssetShelfHover, 144), 4.0f);
    }
    if (tiles_state().renaming == id) {
      ImGui::SetCursorScreenPos(name_at);
      ImGui::SetNextItemWidth(tile);
      if (tiles_state().focus) {
        ImGui::SetKeyboardFocusHere();
        tiles_state().focus = false;
      }
      ImGui::InputText("##rename", &tiles_state().name, ImGuiInputTextFlags_AutoSelectAll);
      if (ImGui::IsItemDeactivated()) {
        tiles_state().renaming = 0;
        if (tiles_state().name != name) {
          operator_call(C, "fbf.drawing_rename",
                        {{"layer", layer}, {"drawing", id_text(uint64_t(id))}, {"name", tiles_state().name}});
          ImGui::PopID();
          break;
        }
      }
    }
    else {
      dl->PushClipRect(name_at, name_at + ImVec2(tile, name_h), true);
      dl->AddText(name_at, ui_col(id == shown ? UiColor::AssetShelfChildPicked : UiColor::AssetShelfChildName), name.c_str());
      dl->PopClipRect();
      if (over) {
        ImGui::SetItemTooltip("%s\n%s\nClick to show it on this frame; drag it onto the timeline", name.c_str(),
                              uses == 0 ? "Not shown anywhere" : ("Shown on " + shown_on(*owner, id)).c_str());
      }
      if (ImGui::IsItemClicked(ImGuiMouseButton_Right)) {
        tiles_state().menu = id;
        menu = true;
      }
      if (over && ImGui::IsMouseReleased(ImGuiMouseButton_Left) && ImGui::IsItemDeactivated() && id != shown &&
          !ImGui::GetDragDropPayload())
      {
        place = id;
      }
      ImGui::SetCursorScreenPos(at);
      if (ImGui::BeginDragDropSource(ImGuiDragDropFlags_SourceAllowNullID)) {
        const FrameDrag drag{owner->id, id};
        ImGui::SetDragDropPayload(FRAME_DRAWING_PAYLOAD, &drag, sizeof(drag));
        ImGui::TextUnformatted(name.c_str());
        ImGui::EndDragDropSource();
      }
    }
    ImGui::PopID();
  }
  ImGui::SetCursorScreenPos(ImVec2(start.x, y + tile + name_h));
  ImGui::Dummy(ImVec2(1, 2));

  if (menu) {
    ImGui::OpenPopup("##frame_tile_menu");
  }
  if (add_menu) {
    ImGui::OpenPopup("##frame_tile_add");
  }
  if (ui_menu_begin("##frame_tile_menu")) {
    tile_menu(C, *owner, tiles_state().menu);
    ui_menu_end();
  }
  if (ui_menu_begin("##frame_tile_add")) {
    for (const auto &[label, mode] : {std::pair{"New", "BLANK"}, std::pair{"Duplicate", "DUPLICATE"}, std::pair{"Duplicate Empty", "EMPTY"}}) {
      if (ui_menu_item(label, nullptr, false, shown != 0 || std::string(mode) == "BLANK")) {
        operator_call(C, "fbf.drawing_new", {{"mode", mode}});
        break;
      }
    }
    ui_menu_end();
  }
  if (tiles_state().ask) {
    tiles_state().ask = false;
    ImGui::OpenPopup("Delete Drawing##frames");
  }
  ImGui::SetNextWindowPos(ImGui::GetMainViewport()->GetCenter(), ImGuiCond_Appearing, ImVec2(0.5f, 0.5f));
  if (ImGui::BeginPopupModal("Delete Drawing##frames", nullptr, ImGuiWindowFlags_AlwaysAutoResize)) {
    const Layer *now = frames_owner(*C.document, C.document->active_layer);
    if (!now || !frame_drawing_find(*now, tiles_state().deleting)) {
      ImGui::CloseCurrentPopup();
    }
    else {
      ImGui::Text("Delete %s? Frames %s will be empty.", frame_drawing_name(*now, tiles_state().deleting).c_str(), tiles_state().frames.c_str());
      ImGui::Spacing();
      const float w = ui_space(90.0f);
      if (ui_button("Delete", w)) {
        operator_call(C, "fbf.drawing_delete", {{"layer", layer}, {"drawing", id_text(uint64_t(tiles_state().deleting))}});
        ImGui::CloseCurrentPopup();
      }
      ImGui::SameLine();
      if (ui_button("Cancel", w) || ImGui::IsKeyPressed(ImGuiKey_Escape)) {
        ImGui::CloseCurrentPopup();
      }
    }
    ImGui::EndPopup();
  }
  if (place != 0) {
    operator_call(C, "fbf.drawing_place", {{"layer", layer}, {"drawing", id_text(uint64_t(place))}});
  }
  else if (add) {
    operator_call(C, "fbf.drawing_new", {{"layer", layer}});
  }
}

}  // namespace oanim
