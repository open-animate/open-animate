/* Dragging items of a list to another place, as panels are dragged: the item taken follows the mouse over the
 * others, which slide out of its way, eased; let go, it eases into its place and the caller moves it there. The brush
 * panel's groups and brushes use it (Properties keeps its blue drop line).
 *
 * Items are drawn in the caller's order, each placed where it shows (the cursor put there), so the lists' own drawing
 * stays as it was. Items named by their place (a mask card's index) are positional: once the caller has moved one, the
 * names have moved under the items, so where each showed and its height go with it.
 *
 * The one taken is lifted over the rest by moving its draw commands, and its child windows' (a mask card's lists), into
 * the viewport's foreground list: over the others' child windows too, which draw after their window's own list. Each
 * item's commands are fenced off by empty callbacks, so ImGui never merges them with a neighbour's. */

#define IMGUI_DEFINE_MATH_OPERATORS
#include <algorithm>
#include <cmath>
#include <map>
#include <string>
#include <utility>
#include <vector>

#include "imgui.h"
#include "imgui_internal.h"

#include "editors/ui.hh"
#include "ui/ui_colors.hh"

namespace oanim {

namespace {

struct ReorderList {
  /* Kept between frames: the items in their order, each one's kind (an item moves among its own kind) and height as
   * last drawn, and where each shows (below the list's top, eased toward its place). */
  std::vector<std::string> order;
  std::map<std::string, std::string> kinds;
  std::map<std::string, bool> positional;
  std::map<std::string, float> heights;
  std::map<std::string, float> shown;
  /* The item taken, and how far below its top it was taken. */
  std::string drag;
  float grab = 0.0f;
  /* Let go: still easing into its place, drawn over the rest till it's there. */
  std::string settling;
  /* This frame's drop, its place among its kind (once out of the list), and the frame it was. */
  std::string dropped;
  int dropped_to = -1;
  int dropped_frame = -1;
  int ended_frame = -1;
  /* A positional drop waiting for its caller's move: the items of its kind by name, as they were and as they went. */
  std::vector<std::string> names_were, names_went;

  /* This frame. */
  float top = 0.0f, x0 = 0.0f, x1 = 0.0f, gap = 0.0f;
  int drag_to = 0;
  std::vector<std::string> met;
  std::map<std::string, float> heights_now;
  bool moving = false;
  std::string open;
  float open_top = 0.0f;
  int open_cmd = -1;
  ImDrawList *dl = nullptr;
  /* The lifted item's draw commands, [begin, end), and its box. */
  int lift_begin = -1, lift_end = -1;
  float lift_top = 0.0f, lift_height = 0.0f;
};

std::map<std::string, ReorderList> g_lists;
std::vector<ReorderList *> g_stack;

void fence(const ImDrawList *, const ImDrawCmd *) {}

/* Commands [b, e) of `from` drawn again into `to`, each triangle's corners copied (in pieces small enough for 16 bit
 * indices). */
void commands_copy(ImDrawList *to, const ImDrawList *from, int b, int e)
{
  for (int k = b; k < e; k++) {
    const ImDrawCmd &c = from->CmdBuffer[k];
    if (c.UserCallback) {
      if (c.UserCallback != fence) {
        to->AddCallback(c.UserCallback, c.UserCallbackData);
      }
      continue;
    }
    if (c.ElemCount == 0) {
      continue;
    }
    to->PushClipRect(ImVec2(c.ClipRect.x, c.ClipRect.y), ImVec2(c.ClipRect.z, c.ClipRect.w), false);
    to->PushTexture(c.TexRef);
    for (unsigned int done = 0; done < c.ElemCount;) {
      const unsigned int n = std::min(c.ElemCount - done, 30000u);
      to->PrimReserve(int(n), int(n));
      for (unsigned int i = 0; i < n; i++) {
        const ImDrawVert &v = from->VtxBuffer[int(c.VtxOffset + from->IdxBuffer[int(c.IdxOffset + done + i)])];
        to->PrimWriteIdx(ImDrawIdx(to->_VtxCurrentIdx));
        to->PrimWriteVtx(v.pos, v.uv, v.col);
      }
      done += n;
    }
    to->PopTexture();
    to->PopClipRect();
  }
}

bool window_inside(const ImGuiWindow *w, const ImGuiWindow *parent)
{
  for (const ImGuiWindow *p = w->ParentWindow; p; p = p->ParentWindow) {
    if (p == parent) {
      return true;
    }
    if (!(p->Flags & ImGuiWindowFlags_ChildWindow)) {
      break;
    }
  }
  return false;
}

ReorderList *current()
{
  return g_stack.empty() ? nullptr : g_stack.back();
}

float height_of(const ReorderList &L, const std::string &id)
{
  if (const auto now = L.heights_now.find(id); now != L.heights_now.end()) {
    return now->second;
  }
  if (const auto was = L.heights.find(id); was != L.heights.end()) {
    return was->second;
  }
  return 0.0f;
}

std::string kind_of(const ReorderList &L, const std::string &id)
{
  const auto it = L.kinds.find(id);
  return it == L.kinds.end() ? std::string() : it->second;
}

/* `order` with `id` taken out and put back `to` places along among its kind: before the one of its kind at `to`, or
 * after the last of its kind. */
std::vector<std::string> order_with(const ReorderList &L, const std::vector<std::string> &order, const std::string &id,
                                    int to)
{
  std::vector<std::string> out;
  for (const std::string &other : order) {
    if (other != id) {
      out.push_back(other);
    }
  }
  const std::string kind = kind_of(L, id);
  int seen = 0;
  int after_last = -1;
  for (int k = 0; k < int(out.size()); k++) {
    if (kind_of(L, out[size_t(k)]) != kind) {
      continue;
    }
    if (seen == to) {
      out.insert(out.begin() + k, id);
      return out;
    }
    seen++;
    after_last = k + 1;
  }
  out.insert(after_last < 0 ? out.end() : out.begin() + after_last, id);
  return out;
}

/* Where the item taken would drop: how many of its kind its middle is past, the list closed up without it. */
int drop_place(const ReorderList &L)
{
  const std::string kind = kind_of(L, L.drag);
  const float middle = ImGui::GetIO().MousePos.y - L.top - L.grab + height_of(L, L.drag) * 0.5f;
  float y = 0.0f;
  int to = 0;
  for (const std::string &id : L.order) {
    if (id == L.drag) {
      continue;
    }
    const float h = height_of(L, id);
    if (kind_of(L, id) == kind && middle > y + h * 0.5f) {
      to++;
    }
    y += h;
  }
  return to;
}

/* The place of `id` among its kind in the order. */
int place_of(const ReorderList &L, const std::string &id)
{
  const std::string kind = kind_of(L, id);
  int k = 0;
  for (const std::string &other : L.order) {
    if (other == id) {
      return k;
    }
    k += kind_of(L, other) == kind ? 1 : 0;
  }
  return -1;
}

}  // namespace

void ui_reorder_begin(const std::string &scope, const std::vector<std::string> *order)
{
  ReorderList &L = g_lists[scope];
  g_stack.push_back(&L);
  if (order) {
    L.order = *order;
  }
  if (!L.names_were.empty()) {
    /* The caller moved it: slot k is named names_were[k] now and holds what names_went[k] named. */
    std::map<std::string, float> shown = L.shown, heights = L.heights;
    for (size_t k = 0; k < L.names_were.size() && k < L.names_went.size(); k++) {
      const std::string &now = L.names_were[k], &was = L.names_went[k];
      if (const auto it = shown.find(was); it != shown.end()) {
        L.shown[now] = it->second;
      }
      if (const auto it = heights.find(was); it != heights.end()) {
        L.heights[now] = it->second;
      }
      if (L.settling == was) {
        L.settling = now;
      }
    }
    if (!order) {
      /* Its own order: back to the names in their places. */
      size_t k = 0;
      for (std::string &id : L.order) {
        if (std::find(L.names_went.begin(), L.names_went.end(), id) != L.names_went.end() && k < L.names_were.size()) {
          id = L.names_were[k++];
        }
      }
    }
    L.names_were.clear();
    L.names_went.clear();
  }
  L.top = ImGui::GetCursorScreenPos().y;
  L.x0 = ImGui::GetCursorScreenPos().x;
  L.x1 = L.x0 + ImGui::GetContentRegionAvail().x;
  L.gap = ImGui::GetStyle().ItemSpacing.y;
  L.met.clear();
  L.heights_now.clear();
  L.moving = false;
  L.open.clear();
  L.lift_begin = L.lift_end = -1;
  if (!L.drag.empty() && std::find(L.order.begin(), L.order.end(), L.drag) == L.order.end()) {
    L.drag.clear();
  }
  if (L.drag.empty()) {
    return;
  }
  if (ui_drag_let_go()) {
    /* Back to its place. */
    L.ended_frame = ImGui::GetFrameCount();
    L.settling = std::exchange(L.drag, {});
    ImGui::ClearActiveID();
    return;
  }
  L.drag_to = drop_place(L);
  if (!ImGui::IsMouseDown(ImGuiMouseButton_Left)) {
    /* Let go: moved when somewhere new. */
    const int from = place_of(L, L.drag);
    if (L.drag_to != from) {
      L.dropped = L.drag;
      L.dropped_to = L.drag_to;
      L.dropped_frame = ImGui::GetFrameCount();
    }
    L.ended_frame = ImGui::GetFrameCount();
    L.settling = L.drag;
    /* Drawn in its new place from now, before its caller has moved it. */
    const std::vector<std::string> went = order_with(L, L.order, L.drag, L.drag_to);
    if (L.drag_to != from && L.positional[kind_of(L, L.drag)]) {
      const std::string kind = kind_of(L, L.drag);
      for (const std::string &id : L.order) {
        if (kind_of(L, id) == kind) {
          L.names_were.push_back(id);
        }
      }
      for (const std::string &id : went) {
        if (kind_of(L, id) == kind) {
          L.names_went.push_back(id);
        }
      }
    }
    L.order = went;
    L.drag.clear();
  }
}

void ui_reorder_order(const std::vector<std::string> &order)
{
  if (ReorderList *L = current()) {
    L->order = order;
  }
}

float ui_reorder_item(const std::string &id, const std::string &kind, bool positional)
{
  ReorderList *L = current();
  if (!L) {
    return ImGui::GetCursorScreenPos().y;
  }
  L->kinds[id] = kind;
  L->positional[kind] = positional;
  if (std::find(L->order.begin(), L->order.end(), id) == L->order.end()) {
    /* New: after the item drawn before it. */
    auto at = L->met.empty() ? L->order.begin() : std::find(L->order.begin(), L->order.end(), L->met.back());
    L->order.insert(L->met.empty() || at == L->order.end() ? at : at + 1, id);
  }
  L->met.push_back(id);
  const std::vector<std::string> shown = L->drag.empty() ? L->order : order_with(*L, L->order, L->drag, L->drag_to);
  float goal = 0.0f;
  if (id == L->drag) {
    float total = 0.0f;
    for (const std::string &other : shown) {
      total += height_of(*L, other);
    }
    goal = std::clamp(ImGui::GetIO().MousePos.y - L->top - L->grab, 0.0f,
                      std::max(0.0f, total - height_of(*L, id)));
  }
  else {
    for (const std::string &other : shown) {
      if (other == id) {
        break;
      }
      goal += height_of(*L, other);
    }
  }
  const auto [it, added] = L->shown.try_emplace(id, goal);
  float &y = it->second;
  const bool easing = !L->drag.empty() || !L->settling.empty();
  if (added || id == L->drag || !easing || std::abs(goal - y) < 0.5f) {
    y = goal;
  }
  else {
    y += (goal - y) * (1.0f - std::exp(-ImGui::GetIO().DeltaTime * 16.0f));
    L->moving = true;
  }
  L->dl = ImGui::GetWindowDrawList();
  L->dl->AddCallback(fence, nullptr);
  L->open = id;
  /* On a whole pixel: ImGui snaps text to one, so an item easing through fractions would have its text jump about in
   * it, and its edges and pictures shimmer. */
  L->open_top = std::round(L->top + y);
  L->open_cmd = L->dl->CmdBuffer.Size - 1;
  ImGui::SetCursorScreenPos(ImVec2(L->x0, L->open_top));
  return L->open_top;
}

void ui_reorder_item_end(float height)
{
  ReorderList *L = current();
  if (!L || L->open.empty()) {
    return;
  }
  const float h = height >= 0.0f ? height : ImGui::GetCursorScreenPos().y - L->open_top;
  L->heights_now[L->open] = h;
  L->dl->AddCallback(fence, nullptr);
  const std::string &lifted = L->drag.empty() ? L->settling : L->drag;
  if (L->open == lifted) {
    L->lift_begin = L->open_cmd;
    L->lift_end = L->dl->CmdBuffer.Size - 2;
    L->lift_top = L->open_top;
    L->lift_height = h;
  }
  L->open.clear();
}

bool ui_reorder_grip(const std::string &id)
{
  ReorderList *L = current();
  if (!L) {
    return false;
  }
  if (L->drag.empty() && ImGui::IsItemActive() && ImGui::IsMouseDragging(ImGuiMouseButton_Left, 4.0f)) {
    L->drag = id;
    L->settling.clear();
    const auto it = L->shown.find(id);
    L->grab = ImGui::GetIO().MouseClickedPos[0].y - (L->top + (it == L->shown.end() ? 0.0f : it->second));
    L->drag_to = place_of(*L, id);
  }
  return L->drag == id;
}

bool ui_reorder_lifted(const std::string &id)
{
  const ReorderList *L = current();
  return L && !id.empty() && (L->drag == id || L->settling == id);
}

bool ui_reorder_busy()
{
  const ReorderList *L = current();
  return L && (!L->drag.empty() || L->ended_frame == ImGui::GetFrameCount());
}

float ui_reorder_bottom()
{
  const ReorderList *L = current();
  if (!L) {
    return ImGui::GetCursorScreenPos().y;
  }
  float total = 0.0f;
  for (const auto &[id, h] : L->heights_now) {
    total += h;
  }
  return L->top + total;
}

void ui_reorder_end(bool place_cursor)
{
  ReorderList *L = current();
  if (!L) {
    return;
  }
  g_stack.pop_back();
  ImGuiWindow *window = ImGui::GetCurrentWindow();
  if (L->lift_begin >= 0 && L->dl == window->DrawList && L->lift_end > L->lift_begin &&
      L->lift_end <= L->dl->CmdBuffer.Size)
  {
    /* A shadow under it, then it and its child windows over everything, clipped as they were. */
    ImDrawList *dl = L->dl;
    ImDrawList *top = ImGui::GetForegroundDrawList(window->Viewport);
    const ImVec2 a(L->x0, L->lift_top), b(L->x1, L->lift_top + L->lift_height - L->gap);
    top->PushClipRect(window->ClipRect.Min, window->ClipRect.Max, false);
    top->AddRectFilled(a + ImVec2(1.0f, 3.0f), b + ImVec2(1.0f, 4.0f), ui_col(UiColor::DragShadow), 5.0f);
    top->PopClipRect();
    commands_copy(top, dl, L->lift_begin, L->lift_end);
    dl->CmdBuffer.erase(dl->CmdBuffer.Data + L->lift_begin, dl->CmdBuffer.Data + L->lift_end);
    for (ImGuiWindow *child : GImGui->Windows) {
      if (child->Active && child->DrawList != dl && window_inside(child, window) && child->Pos.y >= L->lift_top - 1.0f &&
          child->Pos.y < L->lift_top + L->lift_height)
      {
        ImDrawList *cl = child->DrawList;
        commands_copy(top, cl, 0, cl->CmdBuffer.Size);
        /* Drawn once: an empty list is left out. */
        cl->CmdBuffer.resize(1);
        cl->CmdBuffer[0].ElemCount = 0;
        cl->CmdBuffer[0].UserCallback = nullptr;
      }
    }
  }
  if (!L->drag.empty()) {
    /* Near the window's top or bottom edge, it scrolls. */
    const float edge = ImGui::GetFrameHeight() * 1.5f, mouse = ImGui::GetIO().MousePos.y;
    const ImRect clip = window->InnerClipRect;
    const float speed = ImGui::GetIO().DeltaTime * 600.0f;
    if (mouse < clip.Min.y + edge && window->Scroll.y > 0.0f) {
      ImGui::SetScrollY(std::max(0.0f, window->Scroll.y - speed));
    }
    else if (mouse > clip.Max.y - edge && window->Scroll.y < window->ScrollMax.y) {
      ImGui::SetScrollY(std::min(window->ScrollMax.y, window->Scroll.y + speed));
    }
  }
  if (!L->moving && !L->settling.empty() && L->drag.empty()) {
    L->settling.clear();
  }
  L->heights = L->heights_now;
  if (place_cursor) {
    float total = 0.0f;
    for (const auto &[id, h] : L->heights_now) {
      total += h;
    }
    ImGui::SetCursorScreenPos(ImVec2(L->x0, L->top + total - ImGui::GetStyle().ItemSpacing.y));
    ImGui::Dummy(ImVec2(0.0f, 0.0f));
  }
}

bool ui_reorder_dropped(const std::string &scope, std::string *r_id, int *r_to, std::string *r_kind)
{
  const auto it = g_lists.find(scope);
  if (it == g_lists.end() || it->second.dropped_frame != ImGui::GetFrameCount() || it->second.dropped.empty()) {
    return false;
  }
  *r_id = it->second.dropped;
  *r_to = it->second.dropped_to;
  if (r_kind) {
    *r_kind = kind_of(it->second, it->second.dropped);
  }
  return true;
}

std::vector<std::string> ui_reorder_dropped_order(const std::string &scope, const std::vector<std::string> &order)
{
  const auto it = g_lists.find(scope);
  if (it == g_lists.end() || it->second.dropped_frame != ImGui::GetFrameCount() || it->second.dropped.empty()) {
    return order;
  }
  return order_with(it->second, order, it->second.dropped, it->second.dropped_to);
}

}  // namespace oanim
