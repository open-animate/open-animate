/* Headers that slide when they don't fit (header_row.hh). */

#include "editors/header_row.hh"

#include <algorithm>
#include <cmath>
#include <unordered_map>

#define IMGUI_DEFINE_MATH_OPERATORS
#include "imgui.h"
#include "imgui_internal.h"

#include "wm/trackpad.hh"

namespace oanim {

namespace {

struct Slide {
  std::string name;
  ImRect room;
  /* How far it is slid, and how long it was when last drawn. */
  float scroll = 0.0f, content = 0.0f;
  /* A middle-button drag that began on it. */
  bool drag = false;
  int frame = -1;

  float most(ImGuiAxis axis) const { return std::max(0.0f, std::ceil(content - room.GetSize()[axis] - 0.5f)); }
};

std::unordered_map<ImGuiID, Slide> g_slides;

/* The row and the column being drawn. */
struct Drawing {
  Slide *slide = nullptr;
  ImGuiID id = 0;
  ImU32 back = 0;
  float shift = 0.0f;
  ImVec2 cursor_max, ideal_max;
  bool reveal = false;
  ImRect reveal_rect;
};
Drawing g_row, g_column;

/* The mouse on a slide that is longer than its room; then how far it is slid, in whole pixels. */
float slide_input(Slide &s, ImGuiID id, ImGuiAxis axis, bool input, bool cover)
{
  const ImGuiIO &io = ImGui::GetIO();
  const float most = s.most(axis);
  if (most <= 0.0f || !ImGui::IsMouseDown(ImGuiMouseButton_Middle)) {
    s.drag = false;
  }
  if (most > 0.0f) {
    if (cover) {
      /* Under its items, which lie over it: what is behind the header doesn't get the mouse between them. */
      ImGui::ItemAdd(s.room, id, nullptr, ImGuiItemFlags_AllowOverlap);
      bool hovered = false, held = false;
      ImGui::ButtonBehavior(s.room, id, &hovered, &held, ImGuiButtonFlags_AllowOverlap);
    }
    if (input && ImGui::IsWindowHovered() && ImGui::IsMouseHoveringRect(s.room.Min, s.room.Max, false)) {
      if (!io.KeyCtrl) {
        /* A window that scrolls leaves the wheel to its header. */
        ImGui::SetKeyOwner(ImGuiKey_MouseWheelX, id);
        ImGui::SetKeyOwner(ImGuiKey_MouseWheelY, id);
        /* Down the wheel, on along the row. */
        s.scroll -= (io.MouseWheel + io.MouseWheelH) * (ImGui::GetFrameHeight() + 8.0f) * 2.0f;
        const TrackpadScroll fingers = trackpad_scroll_take();
        s.scroll -= axis == ImGuiAxis_X ? fingers.x : fingers.y;
      }
      s.drag = s.drag || ImGui::IsMouseClicked(ImGuiMouseButton_Middle);
    }
    if (s.drag) {
      s.scroll -= io.MouseDelta[axis];
    }
  }
  s.scroll = std::clamp(s.scroll, 0.0f, most);
  return std::round(s.scroll);
}

Slide &slide_find(const char *name, ImGuiID id, ImVec2 min, ImVec2 max)
{
  Slide &s = g_slides[id];
  if (s.name.empty()) {
    s.name = std::string(ImGui::GetCurrentWindow()->Name) + "/" + name;
  }
  s.room = ImRect(min, max);
  s.frame = ImGui::GetFrameCount();
  return s;
}

/* Where there is more past an edge, the slide fades into what is behind it. */
void slide_fades(const Slide &s, ImRect room, float shift, ImGuiAxis axis, ImU32 back)
{
  ImDrawList *dl = ImGui::GetWindowDrawList();
  const ImU32 full = back | IM_COL32_A_MASK, none = back & ~IM_COL32_A_MASK;
  const float w = std::min(std::round(ImGui::GetFrameHeight() * 0.9f), room.GetSize()[axis] * 0.25f);
  const float most = s.most(axis);
  ImRect first = room, last = room;
  first.Max[axis] = first.Min[axis] + w;
  last.Min[axis] = last.Max[axis] - w;
  const bool x = axis == ImGuiAxis_X;
  if (shift > 0.0f) {
    dl->AddRectFilledMultiColor(first.Min, first.Max, full, x ? none : full, none, x ? full : none);
  }
  if (shift < most) {
    dl->AddRectFilledMultiColor(last.Min, last.Max, none, x ? full : none, full, x ? none : full);
  }
}

}  // namespace

HeaderRow header_row_begin(const char *name, ImVec2 min, ImVec2 max, ImU32 back, bool input, bool cover)
{
  IM_ASSERT(!g_row.slide);
  ImGuiWindow *window = ImGui::GetCurrentWindow();
  max.x = std::max(max.x, min.x + 1.0f);
  g_row = {};
  g_row.id = window->GetID(name);
  g_row.slide = &slide_find(name, g_row.id, min, max);
  g_row.back = back;
  const ImVec2 cursor = ImGui::GetCursorScreenPos();
  g_row.shift = slide_input(*g_row.slide, g_row.id, ImGuiAxis_X, input, cover);
  /* (A pixel or two of room above and below, for the outline of a field typed in.) */
  ImGui::PushClipRect(ImVec2(min.x, min.y - 2.0f), ImVec2(max.x, max.y + 2.0f), true);
  /* The row's length is where its items reach, measured apart from the window's own. */
  g_row.cursor_max = window->DC.CursorMaxPos;
  g_row.ideal_max = window->DC.IdealMaxPos;
  HeaderRow row;
  row.x = min.x - g_row.shift;
  row.right = max.x - g_row.shift;
  row.over = g_row.slide->most(ImGuiAxis_X) > 0.0f;
  ImGui::SetCursorScreenPos(ImVec2(row.x, cursor.y));
  window->DC.CursorMaxPos.x = row.x;
  return row;
}

void header_row_end(float pad)
{
  ImGuiWindow *window = ImGui::GetCurrentWindow();
  Slide &s = *g_row.slide;
  const float x = s.room.Min.x - g_row.shift;
  s.content = window->DC.CursorMaxPos.x - x;
  s.content += s.content > 0.0f ? pad : 0.0f;
  /* A header slid makes its window no wider. */
  window->DC.CursorMaxPos.x = g_row.cursor_max.x;
  window->DC.IdealMaxPos.x = g_row.ideal_max.x;
  slide_fades(s, s.room, g_row.shift, ImGuiAxis_X, g_row.back);
  ImGui::PopClipRect();
  if (g_row.reveal) {
    const float margin = ImGui::GetFrameHeight();
    s.scroll = std::min(s.scroll, g_row.reveal_rect.Min.x - x - margin);
    s.scroll = std::max(s.scroll, g_row.reveal_rect.Max.x - x + margin - s.room.GetWidth());
  }
  s.scroll = std::clamp(s.scroll, 0.0f, s.most(ImGuiAxis_X));
  g_row = {};
}

float header_row_shift()
{
  return g_row.slide ? g_row.shift : 0.0f;
}

void header_row_right(float width, float pad)
{
  const ImVec2 at = ImGui::GetCursorScreenPos();
  const float x = g_row.slide->room.Max.x - g_row.shift - pad - width;
  ImGui::SetCursorScreenPos(ImVec2(std::max(at.x, x), at.y));
}

float header_row_room(float pad)
{
  return g_row.slide->room.Max.x - g_row.shift - pad - ImGui::GetCursorScreenPos().x;
}

void header_row_reveal()
{
  g_row.reveal = true;
  g_row.reveal_rect = ImRect(ImGui::GetItemRectMin(), ImGui::GetItemRectMax());
}

float header_column_begin(const char *name, ImVec2 min, ImVec2 max, float content, bool input)
{
  g_column = {};
  g_column.id = ImGui::GetCurrentWindow()->GetID(name);
  Slide &s = slide_find(name, g_column.id, min, max);
  s.content = content;
  g_column.slide = &s;
  g_column.shift = slide_input(s, g_column.id, ImGuiAxis_Y, input, true);
  if (s.most(ImGuiAxis_Y) > 0.0f) {
    ImGui::PushClipRect(min, max, true);
  }
  return g_column.shift;
}

void header_column_end(ImU32 back, float width, float gap)
{
  Slide &s = *g_column.slide;
  if (s.most(ImGuiAxis_Y) > 0.0f) {
    for (float x = s.room.Min.x; x < s.room.Max.x - 1.0f; x += width + gap) {
      slide_fades(s, ImRect(x, s.room.Min.y, x + width, s.room.Max.y), g_column.shift, ImGuiAxis_Y, back);
    }
    ImGui::PopClipRect();
  }
  g_column = {};
}

std::map<std::string, HeaderRowPlace> header_rows_shown()
{
  std::map<std::string, HeaderRowPlace> out;
  for (const auto &[id, s] : g_slides) {
    if (s.frame >= ImGui::GetFrameCount() - 1) {
      out[s.name] = {s.room.Min.x, s.room.Min.y, s.room.Max.x, s.room.Max.y, s.scroll, s.content};
    }
  }
  return out;
}

}  // namespace oanim
