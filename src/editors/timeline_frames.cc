#include "editors/timeline_frames.hh"

#include <algorithm>
#include <climits>
#include <cmath>
#include <cstring>
#include <map>
#include <string>
#include <vector>

#include "imgui_internal.h"

#include "anim/animation.hh"
#include "anim/frame_by_frame.hh"
#include "core/id_text.hh"
#include "data/document.hh"
#include "editors/frame_shelf.hh"
#include "editors/timeline_media.hh"
#include "editors/ui.hh"
#include "ops/operator.hh"
#include "ui/ui_colors.hh"
#include "wm/context.hh"

namespace oanim {

/* How near a block's end the mouse takes hold of it, in pixels. */
static constexpr float END_PX = 9.0f;

/* A hold being dragged: whose, the block's first frame and how long it is held now. */
static struct {
  bool active = false;
  uint64_t owner = 0;
  int start = 0, was = 0, length = 0;
  float from_x = 0.0f;
  bool push = true;
} g_hold;

static struct {
  uint64_t layer = 0;
  int frame = 0;
  std::string name;
} g_menu;

static float block_left(const TimelineMediaView &v, const FrameBlock &b)
{
  return v.x_of(float(b.start));
}
static float block_right(const TimelineMediaView &v, const FrameBlock &b)
{
  return b.end == INT_MAX ? v.x1 : v.x_of(float(b.end));
}

static int block_first(const FrameBlock &b)
{
  return std::max(b.start, 1);
}

/* The owner's blocks as the drag going on has them. */
static std::vector<FrameBlock> blocks_shown(const Layer &owner)
{
  std::vector<FrameBlock> blocks = frame_blocks(owner);
  if (g_hold.active && g_hold.owner == owner.id && g_hold.length != g_hold.was) {
    frame_blocks_hold(blocks, g_hold.start, g_hold.length, g_hold.push);
  }
  return blocks;
}

/* The block whose end is under the mouse. */
static const FrameBlock *end_under(const TimelineMediaView &v, const std::vector<FrameBlock> &blocks, float x, float key_r)
{
  for (const FrameBlock &b : blocks) {
    const float right = block_right(v, b) - key_r;
    /* (A block only a few pixels wide keeps half of itself for its key.) */
    const float reach = std::min(END_PX, (right - block_left(v, b)) * 0.5f);
    if (b.end != INT_MAX && x < right && x >= right - reach) {
      return &b;
    }
  }
  return nullptr;
}

static std::string block_frames(const FrameBlock &b)
{
  const int first = block_first(b);
  return b.end == INT_MAX    ? "from frame " + std::to_string(first) + " on" :
         b.end - first == 1 ? "frame " + std::to_string(first) :
                              "frames " + std::to_string(first) + " to " + std::to_string(b.end - 1);
}

static ImU32 faded(ImU32 color, float by)
{
  ImVec4 c = ImGui::ColorConvertU32ToFloat4(color);
  c.w *= by;
  return ImGui::ColorConvertFloat4ToU32(c);
}

static const char *mark_name(FrameMark mark)
{
  return mark == FrameMark::Key ? "Key" : mark == FrameMark::Breakdown ? "Breakdown" : mark == FrameMark::InBetween ? "In-between" : "";
}

unsigned int frame_mark_color(int mark)
{
  /* The colours those keys have. */
  return ui_col(mark == int(FrameMark::Key)         ? UiColor::TimelineKeySelected
                : mark == int(FrameMark::Breakdown) ? UiColor::TimelineKeyBreakdown
                                                    : UiColor::TimelineKey);
}

void timeline_frames_drop(Context &C, const TimelineMediaView &v, ImVec2 lo, ImVec2 hi)
{
  if (!ImGui::BeginDragDropTargetCustom(ImRect(lo, hi), ImGui::GetID("##frame_drawing_drop"))) {
    return;
  }
  const int frame = std::max(1, int(std::floor(v.frame_of(ImGui::GetIO().MousePos.x))));
  if (const ImGuiPayload *payload = ImGui::AcceptDragDropPayload(FRAME_DRAWING_PAYLOAD, ImGuiDragDropFlags_AcceptBeforeDelivery | ImGuiDragDropFlags_AcceptNoDrawDefaultRect)) {
    const FrameDrag drag = *static_cast<const FrameDrag *>(payload->Data);
    const float x = v.x_of(float(frame));
    ImGui::GetWindowDrawList()->AddLine(ImVec2(x, lo.y), ImVec2(x, hi.y), UI_DROP_LINE_COLOR, 2.0f);
    ImGui::SetTooltip("Show it on frame %d", frame);
    if (payload->IsDelivery()) {
      operator_call(C, "fbf.drawing_place",
                    {{"layer", std::to_string(drag.owner)}, {"drawing", id_text(uint64_t(drag.drawing))}, {"frame", std::to_string(frame)}});
    }
  }
  ImGui::EndDragDropTarget();
}

void timeline_frames_draw(Context &C, ImDrawList *dl, const TimelineMediaView &v, const Layer &layer, float y, float row_h,
                          float key_r, bool hovered)
{
  const Document &doc = *C.document;
  const Layer *owner = frames_owner(doc, layer.id);
  if (!owner) {
    return;
  }
  const ImVec2 mouse = ImGui::GetIO().MousePos;
  const bool theirs = owner->id != layer.id;
  const float fade = theirs ? 0.4f : 1.0f, half = row_h * 0.36f, font = ImGui::GetFontSize();
  const std::vector<FrameBlock> blocks = blocks_shown(*owner);
  const std::map<int, std::string> names = frame_drawing_names(*owner);
  const bool on_row = hovered && mouse.x >= v.x0 && mouse.x < v.x1 && mouse.y >= y - half && mouse.y < y + half;
  const FrameBlock *end = on_row && !theirs && !g_hold.active ? end_under(v, blocks, mouse.x, key_r) : nullptr;
  for (const FrameBlock &b : blocks) {
    const float xa = block_left(v, b) + 0.5f, xb = std::max(block_right(v, b) - 0.5f, xa + 1.0f);
    if (xb < v.x0 || xa > v.x1) {
      continue;
    }
    const ImVec2 a(xa, y - half), c(xb, y + half);
    const FrameDrawing *drawing = frame_drawing_find(*owner, b.drawing);
    dl->AddRectFilled(a, c, faded(ui_col(drawing ? UiColor::TimelineClipSequence : UiColor::TimelineBarMissing, 220), fade), 3.0f);
    /* (An edge, so blocks side by side read as blocks on any row's colour.) */
    dl->AddRect(a, c, faded(ui_col(UiColor::TimelineClipShadowEdge), fade), 3.0f);
    if (drawing && drawing->mark != FrameMark::None) {
      /* The mark: a corner. */
      const float s = std::min(half * 0.9f, (xb - xa) * 0.5f);
      const ImU32 color = frame_mark_color(int(drawing->mark));
      dl->AddTriangleFilled(ImVec2(xb - s, a.y), ImVec2(xb, a.y), ImVec2(xb, a.y + s), faded(color, fade));
    }
    const auto name = names.find(b.drawing);
    const float text_x = std::max(xa, v.x0) + (theirs ? 4.0f : key_r + 4.0f);
    /* Where "Drawing 3" doesn't fit, its number. */
    const char *text = name != names.end() ? name->second.c_str() : "?";
    if (ImGui::CalcTextSize(text).x > c.x - text_x - 2.0f && drawing && drawing->name.empty()) {
      if (const char *number = std::strrchr(text, ' ')) {
        text = number + 1;
      }
    }
    dl->PushClipRect(a, ImVec2(c.x - 2.0f, c.y), true);
    dl->AddText(ImVec2(text_x, y - font * 0.5f), faded(ui_col(UiColor::TimelineBarText), theirs ? 0.7f : 1.0f), text);
    dl->PopClipRect();
    if (on_row && !g_hold.active && mouse.x >= xa && mouse.x < xb && ImGui::IsItemHovered(ImGuiHoveredFlags_DelayNormal)) {
      const int uses = frame_drawing_uses(*owner, b.drawing);
      std::string tip = (name != names.end() ? name->second : std::string("A drawing that is gone")) + ", " + block_frames(b);
      if (drawing && drawing->mark != FrameMark::None) {
        tip += std::string("\n") + mark_name(drawing->mark);
      }
      if (uses > 1) {
        tip += "\nShown " + std::to_string(uses) + " times: a change to it shows in each";
      }
      tip += theirs     ? "\nTimed by " + owner->name
             : end == &b ? "\nDrag to hold it longer or shorter, the later ones moving along (Ctrl: only the next one gives way)"
                         : "\nDrag its key to move its start, its end to hold it longer";
      ImGui::SetTooltip("%s", tip.c_str());
    }
  }
  if (end) {
    ImGui::SetMouseCursor(ImGuiMouseCursor_ResizeEW);
  }
}

bool timeline_frames_press(Context &C, const TimelineMediaView &v, const Layer &layer, float key_r)
{
  const Layer *owner = frames_owner(*C.document, layer.id);
  if (!owner || owner->id != layer.id) {
    return false;
  }
  const std::vector<FrameBlock> blocks = frame_blocks(*owner);
  const float x = ImGui::GetIO().MousePos.x;
  const FrameBlock *b = end_under(v, blocks, x, key_r);
  if (!b) {
    return false;
  }
  const int length = b->end - block_first(*b);
  g_hold = {true, owner->id, b->start, length, length, x, true};
  return true;
}

int timeline_frames_block_at(Context &C, const TimelineMediaView &v, const Layer &layer)
{
  const Layer *owner = frames_owner(*C.document, layer.id);
  if (!owner || owner->id != layer.id || !owner->frame_keys.animated()) {
    return -1;
  }
  const std::vector<FrameBlock> blocks = frame_blocks(*owner);
  const FrameBlock *b = frame_block_at(blocks, int(std::floor(v.frame_of(ImGui::GetIO().MousePos.x))));
  return b ? b->start : -1;
}

bool timeline_frames_drag_update(Context &C, const TimelineMediaView &v)
{
  if (!g_hold.active) {
    return false;
  }
  const ImGuiIO &io = ImGui::GetIO();
  /* (Undone meanwhile, the block may be gone or held otherwise.) */
  const Layer *owner = layer_find(*C.document, g_hold.owner);
  const std::vector<FrameBlock> blocks = owner ? frame_blocks(*owner) : std::vector<FrameBlock>();
  const FrameBlock *b = frame_block_at(blocks, g_hold.start);
  if (ui_drag_let_go() || !b ||
      b->start != g_hold.start || b->end - block_first(*b) != g_hold.was)
  {
    g_hold = {};
    /* (The click is the drag's still: it opens no menu.) */
    return true;
  }
  g_hold.push = !io.KeyCtrl;
  g_hold.length = std::max(1, g_hold.was + int(std::lround((io.MousePos.x - g_hold.from_x) / v.px_per_frame())));
  ImGui::SetMouseCursor(ImGuiMouseCursor_ResizeEW);
  ImGui::SetTooltip("Held %d frame%s", g_hold.length, g_hold.length == 1 ? "" : "s");
  if (!ImGui::IsMouseDown(ImGuiMouseButton_Left)) {
    const auto held = g_hold;
    g_hold = {};
    if (held.length != held.was) {
      operator_call(C, "fbf.hold_set",
                    {{"layer", std::to_string(held.owner)},
                     {"frame", std::to_string(held.start)},
                     {"length", std::to_string(held.length)},
                     {"push", held.push ? "1" : "0"}});
    }
    return false;
  }
  return true;
}

void timeline_frames_menu_open(Context &C, const TimelineMediaView &v, const Layer &layer)
{
  const Layer *owner = frames_owner(*C.document, layer.id);
  if (!owner) {
    return;
  }
  g_menu.layer = owner->id;
  g_menu.frame = std::max(1, int(std::floor(v.frame_of(ImGui::GetIO().MousePos.x))));
  g_menu.name = frame_drawing_name(*owner, frame_drawing_at(*owner, g_menu.frame));
  ImGui::OpenPopup("##frame_block");
}

/* The blocks' own items: a new drawing, holds and marks. */
void timeline_frames_menu(Context &C)
{
  if (!ui_menu_begin("##frame_block")) {
    return;
  }
  const Layer *owner = C.document ? layer_find(*C.document, g_menu.layer) : nullptr;
  if (owner && owner->frame_by_frame) {
    const std::vector<FrameBlock> blocks = frame_blocks(*owner);
    const FrameBlock *found = frame_block_at(blocks, g_menu.frame);
    const std::string layer = std::to_string(owner->id), frame = std::to_string(g_menu.frame);
    const OpArgs at = {{"layer", layer}, {"frame", frame}};
    const auto with = [&](const char *key, const std::string &value) {
      OpArgs args = at;
      args[key] = value;
      return args;
    };
    if (ui_menu_item(("New Drawing at Frame " + frame).c_str())) {
      operator_call(C, "fbf.drawing_new", with("here", "1"));
    }
    if (found) {
      const FrameBlock block = *found;
      const FrameDrawing *drawing = frame_drawing_find(*owner, block.drawing);
      const FrameMark mark = drawing ? drawing->mark : FrameMark::None;
      if (ui_menu_item("Duplicate Drawing")) {
        operator_call(C, "fbf.drawing_new", with("mode", "DUPLICATE"));
      }
      if (ui_menu_item("Duplicate Empty")) {
        operator_call(C, "fbf.drawing_new", with("mode", "EMPTY"));
      }
      ImGui::Separator();
      if (ui_submenu_begin("Hold")) {
        for (int n = 1; n <= 6; n++) {
          const int held = block.end == INT_MAX ? 0 : block.end - block_first(block);
          if (ui_menu_item((std::to_string(n) + (n == 1 ? " Frame" : " Frames")).c_str(), nullptr, held == n)) {
            operator_call(C, "fbf.hold_set", with("length", std::to_string(n)));
          }
        }
        ui_submenu_end();
      }
      if (ui_submenu_begin("Mark")) {
        static constexpr const char *IDS[] = {"NONE", "KEY", "BREAKDOWN", "IN_BETWEEN"};
        for (int i = 0; i < 4; i++) {
          if (ui_menu_item(i == 0 ? "None" : mark_name(FrameMark(i)), nullptr, int(mark) == i)) {
            OpArgs args = with("mark", IDS[i]);
            args["drawing"] = std::to_string(block.drawing);
            operator_call(C, "fbf.mark_set", args);
          }
        }
        ui_submenu_end();
      }
      if (ui_submenu_begin("Rename")) {
        ImGui::SetNextItemWidth(ImGui::GetFontSize() * 10.0f);
        if (ui_input_text("##drawing_name", &g_menu.name, ImGuiInputTextFlags_EnterReturnsTrue)) {
          OpArgs args = with("name", g_menu.name);
          args["drawing"] = std::to_string(block.drawing);
          operator_call(C, "fbf.drawing_rename", args);
          ImGui::CloseCurrentPopup();
        }
        ui_submenu_end();
      }
      if (ui_submenu_begin("Show Drawing")) {
        for (const int id : frame_drawings_in_order(*owner)) {
          if (ui_menu_item(frame_drawing_name(*owner, id).c_str(), nullptr, id == block.drawing)) {
            operator_call(C, "fbf.drawing_place", with("drawing", id_text(uint64_t(id))));
          }
        }
        ui_submenu_end();
      }
      ImGui::Separator();
      if (ui_menu_item("Clear Block")) {
        operator_call(C, "fbf.block_clear", at);
      }
      if (ui_menu_item("Delete Drawing")) {
        operator_call(C, "fbf.drawing_delete", with("drawing", id_text(uint64_t(block.drawing))));
      }
    }
  }
  ui_menu_end();
}

void timeline_frames_header(Context &C)
{
  const Layer *owner = C.document ? frames_owner(*C.document, C.document->active_layer) : nullptr;
  if (!owner) {
    return;
  }
  const float h = ImGui::GetFrameHeight();
  const char *label = "New Drawing";
  ImGui::SameLine(0.0f, ImGui::GetStyle().ItemSpacing.x * 2.0f);
  if (ui_button(label, ImGui::CalcTextSize(label).x + h)) {
    operator_call(C, "fbf.drawing_new");
  }
  if (ImGui::IsItemHovered(ImGuiHoveredFlags_DelayNormal)) {
    ImGui::SetTooltip("A blank drawing after the one shown, held %d frame%s", owner->frame_step, owner->frame_step == 1 ? "" : "s");
  }
  ImGui::SameLine(0.0f, 1.0f);
  if (ui_joined_button("##frame_drawing_more", "arrow_down", ImVec2(h * 0.75f, h), ImDrawFlags_RoundCornersRight,
                       ImGui::IsPopupOpen("##frame_drawings"), true, 12.0f))
  {
    ImGui::OpenPopup("##frame_drawings");
  }
  if (ImGui::IsItemHovered(ImGuiHoveredFlags_DelayNormal)) {
    ImGui::SetTooltip("Duplicate the drawing, or how long new ones are held");
  }
  if (ui_menu_begin("##frame_drawings")) {
    const bool shown = frame_drawing_now(*owner) != 0;
    const int step = owner->frame_step;
    if (ui_menu_item("Duplicate Drawing", nullptr, false, shown)) {
      operator_call(C, "fbf.drawing_new", {{"mode", "DUPLICATE"}});
    }
    else if (ui_menu_item("Duplicate Empty", nullptr, false, shown)) {
      operator_call(C, "fbf.drawing_new", {{"mode", "EMPTY"}});
    }
    else if (ui_menu_item("New Drawing Here", nullptr, false, true)) {
      operator_call(C, "fbf.drawing_new", {{"here", "1"}});
    }
    ImGui::Separator();
    for (int n = 1; n <= 6; n++) {
      if (ui_menu_item(("Hold New Drawings " + std::to_string(n) + (n == 1 ? " Frame" : " Frames")).c_str(), nullptr, step == n)) {
        operator_call(C, "fbf.step_set", {{"step", std::to_string(n)}});
        break;
      }
    }
    ui_menu_end();
  }
}

}  // namespace oanim
