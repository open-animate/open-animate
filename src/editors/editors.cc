#include "editors/header_row.hh"
#include "editors/screen_eyedropper.hh"
#include "editors/editors.hh"

#include <algorithm>
#include <cfloat>
#include <climits>
#include <cctype>
#include <cstring>
#include <cmath>
#include <map>
#include <set>
#include <string>
#include <vector>

#define IMGUI_DEFINE_MATH_OPERATORS
#include "imgui.h"
#include <SDL3/SDL_opengl.h>
#include <SDL3/SDL_properties.h>
#include <SDL3/SDL_video.h>
#include "imgui_internal.h"
#include "imgui_stdlib.h"

#include "anim/bone_family.hh"
#include "anim/animation.hh"
#include "anim/draw_order.hh"
#include "anim/switch.hh"
#include "editors/switch_thumbnails.hh"
#include "assets/asset_library.hh"
#include "core/id_text.hh"
#include "core/log.hh"
#include "editors/statistics.hh"
#include "editors/ui.hh"
#include "editors/color_picker.hh"
#include "ui/icons.hh"
#include "ui/theme.hh"
#include "data/bones.hh"
#include "data/document.hh"
#include "ops/edit_ops.hh"
#include "ops/operator.hh"
#include "ops/undo.hh"
#include "rna/rna.hh"
#include "wm/context.hh"
#include "wm/keymap.hh"
#include "ui/ui_colors.hh"

namespace oanim {

const char *editor_type_label(EditorType type)
{
  switch (type) {
    case EditorType::Viewport:
      return "Viewport";
    case EditorType::Properties:
      return "Properties";
    case EditorType::Layers:
      return "Layers";
    case EditorType::Timeline:
      return "Timeline";
    case EditorType::TextEditor:
      return "Text Editor";
    case EditorType::Console:
      return "Python Console";
    case EditorType::Info:
      return "Info";
    case EditorType::AssetShelf:
      return "Asset Shelf";
    case EditorType::PathTiming:
      return "Path Timing";
  }
  return "Unknown";
}

const char *editor_keymap_name(EditorType type)
{
  return type == EditorType::Console ? "Console" : editor_type_label(type);
}

ImVec2 header_menu_place(ImVec2 button_min, ImVec2 button_max, ImVec2 size, ImVec2 screen_min, ImVec2 screen_max)
{
  const float x = std::max(screen_min.x, std::min(button_min.x, screen_max.x - size.x));
  const bool room_below = button_max.y + size.y <= screen_max.y;
  const bool room_above = button_min.y - size.y >= screen_min.y;
  return ImVec2(x, !room_below && room_above ? button_min.y - size.y : button_max.y);
}

/* Each dropdown's button, as it was when the dropdown opened (by the popup's id). */
static std::map<ImGuiID, ImRect> g_dropdown_buttons;

void ui_dropdown_open(ImGuiID id)
{
  const ImRect button(ImGui::GetItemRectMin(), ImGui::GetItemRectMax());
  ImGui::OpenPopup(id);
  g_dropdown_buttons[id] = button;
  /* Its first frame, while ImGui measures it, already under the button. */
  ImGuiContext &g = *GImGui;
  const int level = g.BeginPopupStack.Size;
  if (level < g.OpenPopupStack.Size && g.OpenPopupStack[level].PopupId == id) {
    g.OpenPopupStack[level].OpenPopupPos = ImVec2(button.Min.x, button.Max.y);
  }
}

bool ui_settings_button(const char *id, const char *tooltip)
{
  const float size = ImGui::GetFrameHeight();
  const std::string popup = std::string(id) + "_popup";
  if (ImGui::InvisibleButton(id, ImVec2(size, size))) {
    ui_dropdown_open(popup.c_str());
  }
  const bool hot = ImGui::IsItemHovered() || ImGui::IsPopupOpen(popup.c_str());
  ui_icon_centered(ImGui::GetWindowDrawList(), "layers_settings",
                   (ImGui::GetItemRectMin() + ImGui::GetItemRectMax()) * 0.5f, std::round(ui_space(14.0f)),
                   ui_col(hot ? UiColor::TextBright : UiColor::AreaIconQuiet));
  if (ImGui::IsItemHovered(ImGuiHoveredFlags_DelayNormal)) {
    ImGui::SetTooltip("%s", tooltip);
  }
  return ImGui::BeginPopup(popup.c_str());
}

void ui_dropdown_open(const char *id)
{
  ui_dropdown_open(ImGui::GetID(id));
}

void ui_dropdowns_place()
{
  ImGuiContext &g = *GImGui;
  std::set<ImGuiID> open;
  for (const ImGuiPopupData &popup : g.OpenPopupStack) {
    open.insert(popup.PopupId);
    const auto it = g_dropdown_buttons.find(popup.PopupId);
    if (it == g_dropdown_buttons.end() || !popup.Window || popup.Window->Size.x <= 0.0f) {
      continue;
    }
    const ImGuiViewport *screen = popup.Window->Viewport ? popup.Window->Viewport : ImGui::GetMainViewport();
    const ImVec2 at = header_menu_place(it->second.Min, it->second.Max, popup.Window->Size, screen->Pos,
                                       screen->Pos + screen->Size);
    if (popup.Window->Pos.x != at.x || popup.Window->Pos.y != at.y) {
      ImGui::SetWindowPos(popup.Window, at);
    }
  }
  std::erase_if(g_dropdown_buttons, [&](const auto &kv) { return !open.contains(kv.first); });
}

/* The header menu open now (its popup's id) and the header it belongs to, for moving onto a neighbour. */
static ImGuiID g_header_menu_open = 0;
static ImGuiID g_header_menu_window = 0;

void header_menu_button(const char *label)
{
  ImGui::PushStyleColor(ImGuiCol_Button, IM_COL32(0, 0, 0, 0));
  const bool clicked = ImGui::Button(label);
  const bool hovered = ImGui::IsItemHovered(ImGuiHoveredFlags_AllowWhenBlockedByPopup);
  ImGui::PopStyleColor();
  const ImGuiID id = ImGui::GetID(label);
  const ImGuiID window = ImGui::GetCurrentWindow()->ID;
  const bool open = ImGui::IsPopupOpen(id, ImGuiPopupFlags_None);
  /* Moving onto another menu of this header while one is open opens it in its place, as a menu bar does. */
  const bool neighbour_open = g_header_menu_open != 0 && g_header_menu_open != id && g_header_menu_window == window &&
                              ImGui::IsPopupOpen(g_header_menu_open, ImGuiPopupFlags_None);
  if (!open && (clicked || (hovered && neighbour_open))) {
    /* The button is the last item still: the menu drops from it (ui_dropdowns_place). */
    ui_dropdown_open(id);
    g_header_menu_open = id;
    g_header_menu_window = window;
  }
}

bool header_menu(const char *label)
{
  header_menu_button(label);
  return ImGui::BeginPopup(label);
}

std::string Area::window_name() const
{
  return std::string(editor_type_label(type)) + "###area" + std::to_string(id);
}

/* ---------------------------------------------------------------------------------
 * Generic property widgets: one RNA description draws
 * any property. Edits made here push an undo step when the widget is released.
 */

/* The window manager whose properties_flash a Properties editor drawing now shows (ui_flash_bind). */
static WindowManager *g_flash_wm = nullptr;

static Document *g_fold_doc = nullptr;
static UndoStack *g_fold_undo = nullptr;
/* Where each open sub-panel's rows start (ui_subpanel_begin). */
static std::vector<float> g_subpanel_tops;

void ui_bind_project(Document *doc, UndoStack *undo)
{
  g_fold_doc = doc;
  g_fold_undo = undo;
}

/* ui_fold_scope_set's: the scope, and the window name it narrows. */
static std::string g_fold_scope_narrow, g_fold_scope_window;

void ui_fold_scope_set(const std::string &scope)
{
  g_fold_scope_narrow = scope;
  g_fold_scope_window = scope.substr(0, scope.find('/'));
}

std::string ui_fold_scope_of(const std::string &window)
{
  /* A popup opened from the window keeps its own name's folds. */
  return !g_fold_scope_narrow.empty() && window == g_fold_scope_window ? g_fold_scope_narrow : window;
}

std::string ui_fold_scope()
{
  const ImGuiWindow *window = ImGui::GetCurrentWindowRead();
  if (!window) {
    return "";
  }
  /* An area's window is "<editor>###area<id>"; a popup's its own name. */
  std::string name = window->RootWindow ? window->RootWindow->Name : window->Name;
  if (const size_t hash = name.find("##"); hash != std::string::npos) {
    name = name.substr(0, hash);
  }
  return ui_fold_scope_of(name);
}

/* The fold `key` was kept under before its window's folds were narrowed ("Properties/Bone/Actions" was
 * "Properties/Actions"): the start of one not kept under the narrower name yet. Empty if `key` isn't narrowed. */
static std::string fold_key_before_narrowing(const std::string &key)
{
  if (g_fold_scope_narrow.empty() || !key.starts_with(g_fold_scope_narrow + "/")) {
    return std::string();
  }
  return g_fold_scope_window + key.substr(g_fold_scope_narrow.size());
}

/* Folds kept apart from the project (ui_fold_store: the Preferences window's). */
static std::map<std::string, bool> *g_fold_map = nullptr;

void ui_fold_store(std::map<std::string, bool> *folds)
{
  g_fold_map = folds;
}

bool ui_fold_state(const std::string &key, bool default_open)
{
  if (g_fold_map) {
    const auto it = g_fold_map->find(key);
    return it == g_fold_map->end() ? default_open : it->second;
  }
  const std::string before = fold_key_before_narrowing(key);
  /* Where the file says nothing, the built-in layout's (panel_defaults.cc). */
  const bool shipped = ui_fold_default(key, before, default_open);
  if (!g_fold_doc) {
    return shipped;
  }
  auto it = g_fold_doc->ui_open.find(key);
  if (it == g_fold_doc->ui_open.end()) {
    it = before.empty() ? it : g_fold_doc->ui_open.find(before);
  }
  return it == g_fold_doc->ui_open.end() ? shipped : it->second;
}

void ui_fold_record(const std::string &key, bool default_open, bool open)
{
  if (g_fold_map) {
    (*g_fold_map)[key] = open;
    return;
  }
  if (!g_fold_doc || ui_fold_state(key, default_open) == open) {
    return;
  }
  /* Back to its default (the built-in layout's) while the old shared fold says otherwise: kept, or that would show
   * again. */
  const std::string before = fold_key_before_narrowing(key);
  if (open == ui_fold_default(key, before, default_open) &&
      (before.empty() || !g_fold_doc->ui_open.contains(before))) {
    g_fold_doc->ui_open.erase(key);
  }
  else {
    g_fold_doc->ui_open[key] = open;
  }
  if (g_fold_undo) {
    g_fold_undo->mark_changed();
  }
}

void ui_fold_next(const std::string &key, bool default_open)
{
  ImGui::SetNextItemOpen(ui_fold_state(key, default_open), ImGuiCond_Always);
}

/* ------------------------------------------------------------------------------------------------
 * Boxes: the Properties panels. Between ui_boxes_begin and ui_boxes_end every panel and
 * collapsing header is a rounded box (its header and body one shade, apart from the editor's
 * background), with a grip at the header's right for dragging it to another place. A box runs from
 * its header to the next box (or the end).
 *
 * The order is kept per scope (Document::ui_panel_order once a box was dragged), without the editors
 * drawing their panels in it: each box is placed where the order puts it, from the heights the boxes
 * before it had (this frame's when drawn already, else the last frame's). */

/* The theme's panel colours: a panel's back and its outline, and the shade over a sub-panel's rows. */
#define BOX_BG ui_col(UiColor::BoxBack)
/* A faint rim, the Contrast Border in a high contrast theme. */
#define BOX_OUTLINE ui_contrast_border_or(ui_col(UiColor::PanelBoxOutline))
#define BOX_BAND ui_col(UiColor::PanelBoxBand)
#define BOX_GRIP ui_col(UiColor::Grip)
static constexpr const char *BOX_PAYLOAD = "OANIM_PANEL";

namespace {

struct BoxScope {
  bool active = false;
  std::string scope;
  bool started = false;
  float x0 = 0.0f, x1 = 0.0f, start_y = 0.0f, bottom = 0.0f;
  /* This frame's boxes, as met, and the one open now. */
  std::vector<std::string> seen;
  std::map<std::string, float> heights;
  bool open = false;
  std::string id;
  float top = 0.0f;
  ImRect header;
  /* The window's lowest content before this box, set aside while the box measures its own. */
  float max_before = 0.0f;
  /* The window's right edges for content before this box, which it narrows to its padding. */
  float region_before = 0.0f, work_before = 0.0f;
  ImDrawListSplitter splitter;
  ImDrawList *dl = nullptr;
  /* A ring round the open box (ui_card_outline), 0 for none; and where a card's body starts. */
  unsigned int outline = 0;
  ImVec2 card_body;
};

BoxScope g_box;
/* Per scope: every box met, in order, and the last frame's boxes and heights. */
std::map<std::string, std::vector<std::string>> g_box_order;
std::map<std::string, std::map<std::string, float>> g_box_last_heights;

}  // namespace

const std::vector<std::string> *ui_panel_order_kept(const Document *doc, const std::string &scope)
{
  /* A dragged order is the project's; else the built-in layout's (panel_defaults.cc). */
  if (doc) {
    if (const auto it = doc->ui_panel_order.find(scope); it != doc->ui_panel_order.end() && !it->second.empty()) {
      return &it->second;
    }
  }
  return ui_panel_order_default(scope);
}

static std::vector<std::string> &box_order()
{
  std::vector<std::string> &order = g_box_order[g_box.scope];
  const std::vector<std::string> *kept = ui_panel_order_kept(g_fold_doc, g_box.scope);
  if (kept) {
    for (const std::string &id : *kept) {
      if (std::find(order.begin(), order.end(), id) == order.end()) {
        order.push_back(id);
      }
    }
    std::vector<std::string> sorted = *kept;
    for (const std::string &id : order) {
      if (std::find(sorted.begin(), sorted.end(), id) == sorted.end()) {
        sorted.push_back(id);
      }
    }
    order = sorted;
  }
  return order;
}

/* The room between a box's edges and what's in it, each side: the same as its header's margin. */
static float box_padding()
{
  return ui_space(8.0f);
}

static float box_body_extra();

static void box_close()
{
  BoxScope &b = g_box;
  if (!b.open) {
    return;
  }
  b.open = false;
  ImGui::Unindent(box_padding());
  ImGuiWindow *box_window = ImGui::GetCurrentWindow();
  box_window->ContentRegionRect.Max.x = b.region_before;
  box_window->WorkRect.Max.x = b.work_before;
  const float pad = ImGui::GetStyle().ItemSpacing.y;
  /* Its content's bottom: the lowest anything in it reached (a list beside short buttons included). */
  ImGuiWindow *window = ImGui::GetCurrentWindow();
  const float last = window->DC.CursorMaxPos.y;
  window->DC.CursorMaxPos.y = std::max(b.max_before, last);
  /* Something under the header worth a row (an empty table isn't): a folded or empty box is its header alone. */
  const bool body = last > b.header.Max.y + pad + box_body_extra() + ImGui::GetFontSize() * 0.5f;
  /* The bottom the same distance under the last row (its table's padding included) as the first is under
   * the header. */
  const float y1 = body ? last + box_body_extra() + pad : b.header.Max.y;
  const ImRect rect(ImVec2(b.x0, b.top), ImVec2(b.x1, y1));
  b.splitter.SetCurrentChannel(b.dl, 0);
  b.dl->AddRectFilled(rect.Min, rect.Max, BOX_BG, ImGui::GetStyle().FrameRounding);
  b.splitter.Merge(b.dl);
  /* The outline over the bands at the edges, a pixel wide. */
  b.dl->AddRect(rect.Min + ImVec2(0.5f, 0.5f), rect.Max - ImVec2(0.5f, 0.5f), BOX_OUTLINE,
                ImGui::GetStyle().FrameRounding, 0, 1.0f);
  if (b.outline != 0) {
    b.dl->AddRect(rect.Min, rect.Max, b.outline, ImGui::GetStyle().FrameRounding, 0, 1.5f);
  }
  b.dl = nullptr;
  const float height = rect.GetHeight() + pad;
  b.heights[b.id] = height;
  b.bottom = std::max(b.bottom, b.top + height);

  /* Dropping a dragged box on this one: above its middle puts it before, below after. */
  ImGuiDragDropFlags flags = ImGuiDragDropFlags_AcceptNoDrawDefaultRect;
  if (ImGui::BeginDragDropTargetCustom(rect, ImGui::GetID((b.id + "##box_drop").c_str()))) {
    const ImGuiPayload *peek = ImGui::GetDragDropPayload();
    const std::string dragged = peek && peek->IsDataType(BOX_PAYLOAD)
                                    ? std::string(static_cast<const char *>(peek->Data), size_t(peek->DataSize))
                                    : std::string();
    if (!dragged.empty() && dragged != b.id) {
      const bool before = ImGui::GetIO().MousePos.y < rect.GetCenter().y;
      const float line_y = before ? rect.Min.y - pad * 0.5f : rect.Max.y + pad * 0.5f;
      ImGui::GetWindowDrawList()->AddLine(ImVec2(rect.Min.x, line_y), ImVec2(rect.Max.x, line_y), UI_DROP_LINE_COLOR,
                                          2.0f);
      if (ImGui::AcceptDragDropPayload(BOX_PAYLOAD, flags)) {
        std::vector<std::string> &order = box_order();
        std::erase(order, dragged);
        auto at = std::find(order.begin(), order.end(), b.id);
        order.insert(before ? at : (at == order.end() ? at : at + 1), dragged);
        if (g_fold_doc) {
          g_fold_doc->ui_panel_order[b.scope] = order;
          if (g_fold_undo) {
            g_fold_undo->mark_changed();
          }
        }
      }
    }
    ImGui::EndDragDropTarget();
  }
  /* Whatever follows comes below every box so far (the next box places itself). */
  ImGui::SetCursorScreenPos(ImVec2(b.x0, b.bottom));
}

/* Starts box `id` (closing the one before) where the order puts it. False outside ui_boxes_begin. */
static bool box_open(const std::string &id)
{
  BoxScope &b = g_box;
  if (!b.active) {
    return false;
  }
  box_close();
  if (!b.started) {
    b.started = true;
    b.x0 = ImGui::GetCursorScreenPos().x;
    b.x1 = b.x0 + ImGui::GetContentRegionAvail().x;
    b.start_y = b.bottom = ImGui::GetCursorScreenPos().y;
  }
  std::vector<std::string> &order = box_order();
  if (std::find(order.begin(), order.end(), id) == order.end()) {
    /* New: after the box met before it, so the editor's order is the default. */
    auto at = b.seen.empty() ? order.begin() : std::find(order.begin(), order.end(), b.seen.back());
    order.insert(at == order.end() ? at : (b.seen.empty() ? at : at + 1), id);
  }
  b.seen.push_back(id);
  const std::map<std::string, float> &last = g_box_last_heights[b.scope];
  float y = b.start_y;
  for (const std::string &other : order) {
    if (other == id) {
      break;
    }
    if (const auto now = b.heights.find(other); now != b.heights.end()) {
      y += now->second;
    }
    else if (const auto was = last.find(other); was != last.end()) {
      y += was->second;
    }
  }
  ImGui::SetCursorScreenPos(ImVec2(b.x0, y));
  /* Its content keeps off the box's edges, both sides: whatever fills the width (a table, a full-width button)
   * stops the padding short of the right one. */
  ImGui::Indent(box_padding());
  {
    ImGuiWindow *w = ImGui::GetCurrentWindow();
    b.region_before = w->ContentRegionRect.Max.x;
    b.work_before = w->WorkRect.Max.x;
    w->ContentRegionRect.Max.x = std::min(b.region_before, b.x1 - box_padding());
    w->WorkRect.Max.x = std::min(b.work_before, b.x1 - box_padding());
  }
  b.open = true;
  b.id = id;
  b.top = y;
  b.outline = 0;
  /* Measure this box's content alone (box_close puts the window's lowest back). */
  ImGuiWindow *window = ImGui::GetCurrentWindow();
  b.max_before = window->DC.CursorMaxPos.y;
  window->DC.CursorMaxPos.y = y;
  b.dl = ImGui::GetWindowDrawList();
  b.splitter.Split(b.dl, 3);
  b.splitter.SetCurrentChannel(b.dl, 2);
  return true;
}

/* A box header's margins: the arrow this far in from the left edge, the grip from the right, and the
 * title centred in a header 1.25 of a row tall. */
static float box_header_margin()
{
  return ui_space(8.0f);
}

static float box_header_height()
{
  return std::round(ImGui::GetFrameHeight() * 1.2f);
}

/* What a box's body adds above its first row and below its last, so they sit the header's margin from it and
 * from the bottom: the line's spacing and a table row's padding are the rest. */
static float box_body_extra()
{
  const ImGuiStyle &st = ImGui::GetStyle();
  return std::max(0.0f, box_header_margin() - st.ItemSpacing.y - st.CellPadding.y);
}

/* Where a box header's title starts, past its arrow. */
static float box_title_x(const ImRect &header)
{
  return header.Min.x + box_header_margin() + ImGui::GetFontSize() + ImGui::GetStyle().ItemInnerSpacing.x + ui_space(2.0f);
}

/* The grip's dots: their size and spacing, and the room they take at the header's right with the margin. */
static float box_grip_dot()
{
  return ImGui::GetFontSize() * 0.12f;
}

static float box_grip_width()
{
  const float s = box_grip_dot();
  return box_header_margin() + s * 11.0f;
}

static bool panel_filtered_out(const char *title, const std::string &header);

/* The grip's 4 x 2 dots, the first column's centre at `x`, the two rows round `cy`: what is dragged to move a box or an
 * area. As wide as box_grip_dot() * 11. */
static void grip_dots(ImDrawList *dl, float x, float cy, ImU32 col)
{
  col = ui_icon_ink(col);
  const float s = box_grip_dot(), step = s * 3.0f;
  /* The theme's Icon Shadow: each dot on a darker one its halo's width bigger. */
  ImU32 rim = 0;
  float r = 0.0f;
  if (ui_icon_halo(col, false, &rim, &r)) {
    for (int col_i = 0; col_i < 4; col_i++) {
      for (int row = 0; row < 2; row++) {
        dl->AddCircleFilled(ImVec2(x + step * float(col_i), cy + (row == 0 ? -step : step) * 0.5f), s + r, rim);
      }
    }
  }
  for (int col_i = 0; col_i < 4; col_i++) {
    for (int row = 0; row < 2; row++) {
      dl->AddCircleFilled(ImVec2(x + step * float(col_i), cy + (row == 0 ? -step : step) * 0.5f), s, col);
    }
  }
}

/* A box header's grip at its right: 4 x 2 dots, its last dot the margin from the right edge; dragged,
 * `payload` with `data` (shown as `label`). */
static void box_grip(const ImRect &h, const std::string &id, const char *payload, const void *data, size_t size,
                     const char *label, const char *tooltip)
{
  ImDrawList *dl = ImGui::GetWindowDrawList();
  const float s = box_grip_dot(), step = s * 3.0f;
  const ImVec2 grip_min(h.Max.x - box_grip_width(), h.Min.y);
  ImGui::SetCursorScreenPos(grip_min);
  ImGui::InvisibleButton((id + "##grip").c_str(), ImVec2(h.Max.x - grip_min.x, h.GetHeight()));
  const bool hot = ImGui::IsItemHovered() || ImGui::IsItemActive();
  const float cy = h.GetCenter().y;
  const float first = h.Max.x - box_header_margin() - s - step * 3.0f;
  grip_dots(dl, first, cy, hot ? ImGui::GetColorU32(ImGuiCol_Text) : BOX_GRIP);
  if (tooltip && ImGui::IsItemHovered(ImGuiHoveredFlags_DelayNormal) && !ImGui::IsItemActive()) {
    ImGui::SetTooltip("%s", tooltip);
  }
  if (ImGui::BeginDragDropSource(ImGuiDragDropFlags_None)) {
    ImGui::SetDragDropPayload(payload, data, size);
    ImGui::TextUnformatted(label);
    ImGui::EndDragDropSource();
  }
}

/* The header of a box, drawn here rather than by ImGui's collapsing header (which runs past the box on
 * both sides and shades on hover): the arrow and title on the box's shade, the grip at
 * its right, the same margin each side. Clicking anywhere but the grip folds it. */
static bool box_header(const char *label, const std::string &id)
{
  ImGuiContext &g = *GImGui;
  /* Its fold, from ui_fold_next. */
  bool open = true;
  if (g.NextItemData.HasFlags & ImGuiNextItemDataFlags_HasOpen) {
    open = g.NextItemData.OpenVal;
    g.NextItemData.HasFlags &= ~ImGuiNextItemDataFlags_HasOpen;
  }
  const float height = box_header_height(), margin = box_header_margin();
  const ImVec2 top(g_box.x0, ImGui::GetCursorScreenPos().y);
  g_box.header = ImRect(top, ImVec2(g_box.x1, top.y + height));
  const ImRect &h = g_box.header;
  ImGui::SetCursorScreenPos(top);
  ImGui::SetNextItemAllowOverlap();
  if (ImGui::InvisibleButton((id + "##fold").c_str(), ImVec2(h.GetWidth() - box_grip_width(), height))) {
    open = !open;
  }
  ImDrawList *dl = ImGui::GetWindowDrawList();
  const ImU32 text = ImGui::GetColorU32(ImGuiCol_Text);
  /* A rounded arrow, open or folded in the same square: the open one's left point the margin in, as the
   * grip's last dot is (it starts an eighth of its square in). */
  const float arrow = std::round(ui_space(12.0f));
  ui_icon(dl, open ? "arrow_down" : "arrow_right",
          ImVec2(h.Min.x + margin - std::round(arrow * 0.12f), h.Min.y + std::round((height - arrow) * 0.5f)), arrow, text);
  const char *end = ImGui::FindRenderedTextEnd(label);
  const ImVec2 text_size = ImGui::CalcTextSize(label, end);
  const ImVec2 text_at(box_title_x(h), h.Min.y + (height - text_size.y) * 0.5f);
  ImGui::RenderTextClipped(text_at, ImVec2(h.Max.x - box_grip_width(), h.Max.y), label, end, &text_size);
  const ImVec2 after = ImGui::GetCursorScreenPos();
  std::string shown = label;
  if (const size_t hash = shown.find("###"); hash != std::string::npos) {
    shown = shown.substr(0, hash);
  }
  box_grip(h, id, BOX_PAYLOAD, id.data(), id.size(), shown.c_str(), "Drag to move the panel");
  /* The rows start the margin under the header (the line's spacing and a table row's padding make the rest). */
  ImGui::SetCursorScreenPos(after + ImVec2(0.0f, box_body_extra()));
  return open;
}

static float g_card_lead_next = 0.0f;
static ImRect g_card_lead;

void ui_card_lead_next(float width)
{
  g_card_lead_next = width;
}

ImRect ui_card_lead()
{
  return g_card_lead;
}

float ui_popover_caret_size()
{
  return ImGui::GetFontSize() * 0.45f;
}

/* The top of the button the popover being placed points at. */
static float g_popover_button_y = 0.0f;

/* Where the top of the one placed by ui_popover_under goes, where there is room. */
static float g_popover_top = 0.0f;

void ui_popover_under(float x, float y, float pivot_x)
{
  g_popover_top = y;
  ImGui::SetNextWindowPos(ImVec2(x, y), ImGuiCond_Appearing, ImVec2(pivot_x, 0.0f));
  const ImGuiViewport *view = ImGui::GetWindowViewport();
  const float room = view->Pos.y + view->Size.y - ImGui::GetStyle().DisplaySafeAreaPadding.y - y;
  ImGui::SetNextWindowSizeConstraints(ImVec2(0.0f, 0.0f),
                                      ImVec2(FLT_MAX, std::floor(std::max(room, view->Size.y / 3.0f))));
}

bool ui_popover_fit()
{
  const ImGuiViewport *view = ImGui::GetWindowViewport();
  const ImVec2 pos = ImGui::GetWindowPos();
  const float bottom = view->Pos.y + view->Size.y - ImGui::GetStyle().DisplaySafeAreaPadding.y;
  const float to = std::floor(std::max(bottom - ImGui::GetWindowSize().y, view->Pos.y));
  if (pos.y <= to + 1.0f) {
    return pos.y >= g_popover_top - 1.0f;
  }
  /* (Drawn from the next frame on: this one is clipped to where it was.) */
  ImGui::SetWindowPos(ImVec2(pos.x, to));
  ImGui::GetCurrentWindow()->Hidden = true;
  return false;
}

void ui_popover_place(float x, float y, float pivot_x, bool below, ImGuiCond cond)
{
  g_popover_button_y = y;
  const float c = ui_popover_caret_size();
  if (below) {
    ui_popover_under(x, y + c, pivot_x);
  }
  else {
    ImGui::SetNextWindowPos(ImVec2(x, y - c), cond, ImVec2(pivot_x, 1.0f));
  }
  /* Opaque, as its caret is: see-through, the two showed what lies behind each (the canvas, the header) and parted. */
  ImGui::SetNextWindowBgAlpha(1.0f);
}

void ui_window_first_place(ImVec2 size)
{
  const ImGuiViewport *main = ImGui::GetMainViewport();
  ImGui::SetNextWindowSize(ImMin(size, main->WorkSize), ImGuiCond_FirstUseEver);
  ImGui::SetNextWindowPos(main->GetWorkCenter(), ImGuiCond_FirstUseEver, ImVec2(0.5f, 0.5f));
}

void ui_popover_escape()
{
  const ImGuiContext &g = *GImGui;
  if (!ImGui::IsKeyPressed(ImGuiKey_Escape) || (g.ActiveId != 0 && g.IO.MouseDown[0])) {
    return;
  }
  const ImGuiWindow *over = g.OpenPopupStack.Size > g.BeginPopupStack.Size ? g.OpenPopupStack.back().Window : nullptr;
  if (!over || !(over->Flags & ImGuiWindowFlags_Modal)) {
    ImGui::CloseCurrentPopup();
  }
}

void ui_popover_caret(float x, bool below)
{
  ImVec2 pos = ImGui::GetWindowPos();
  const ImVec2 size = ImGui::GetWindowSize();
  const float c = ui_popover_caret_size();
  /* One that opens upward with no room there (a tall timeline) opens under its button instead, or where neither has
   * room, from the top of the window. */
  if (!below) {
    const ImGuiViewport *view = ImGui::GetWindowViewport();
    const float top = view->Pos.y, bottom = view->Pos.y + view->Size.y;
    const float under = g_popover_button_y + ImGui::GetFrameHeight() + c;
    if (g_popover_button_y - c - size.y < top) {
      const float to = std::floor(under + size.y <= bottom ? under : top);
      if (std::fabs(pos.y - to) > 0.5f) {
        /* (Drawn from the next frame on: this one is clipped to where it was.) */
        ImGui::SetWindowPos(ImVec2(pos.x, to));
        ImGui::GetCurrentWindow()->Hidden = true;
        pos.y = to;
      }
      if (under + size.y > bottom) {
        return;
      }
      below = true;
    }
  }
  const float r = ImGui::GetStyle().PopupRounding;
  x = std::clamp(x, pos.x + r + c, pos.x + size.x - r - c);
  /* The caret's base on the window's edge, overlapping it a little so its border doesn't cross the caret. */
  const float y = below ? pos.y : pos.y + size.y;
  const float in = below ? 1.0f : -1.0f;
  ImDrawList *dl = ImGui::GetWindowDrawList();
  dl->PushClipRectFullScreen();
  const ImVec2 a(x - c, y + in), b(x + c, y + in), tip(x, below ? y - c : y + c);
  ImVec4 bg = ImGui::GetStyleColorVec4(ImGuiCol_PopupBg);
  bg.w = 1.0f;
  dl->AddTriangleFilled(a, b, tip, ImGui::ColorConvertFloat4ToU32(bg));
  if (ImGui::GetStyle().PopupBorderSize > 0.0f) {
    const ImU32 edge = ImGui::GetColorU32(ImGuiCol_Border);
    dl->AddLine(ImVec2(a.x, y), tip, edge, ImGui::GetStyle().PopupBorderSize);
    dl->AddLine(tip, ImVec2(b.x, y), edge, ImGui::GetStyle().PopupBorderSize);
  }
  dl->PopClipRect();
}

/* A header button (the viewport's, the timeline's) joined to its neighbours: icon `icon` (scripts/icons) on the button's colour, the
 * toggle's blue when `on`, only `corners` rounded (an ImDrawFlags_RoundCorners* value: the group's outer ones), darker
 * when `dim` (a dropdown's arrow). `icon_size`: the icon's size before UI scale, 16 when 0 (a dropdown's arrow 12).
 * True when clicked. */
ImVec4 ui_dropdown_box_color(bool hovered)
{
  /* A dropdown sits darker than the header it is on, 13 steps under it: the theme's area, which the header is drawn
   * in, stepped down, so it shows on any theme's header. A grey between the header and the buttons sank into a theme
   * whose panels sit near its header. */
  const float step = (hovered ? 5.0f : 13.0f) / 255.0f;
  const ImVec4 area = ImGui::GetStyleColorVec4(ImGuiCol_WindowBg);
  return ImVec4(std::max(area.x - step, 0.0f), std::max(area.y - step, 0.0f), std::max(area.z - step, 0.0f), 1.0f);
}

bool ui_joined_button(const char *id, const char *icon, ImVec2 size, int corners, bool on, bool dim, float icon_size)
{
  ImDrawList *dl = ImGui::GetWindowDrawList();
  const ImVec2 at = ImGui::GetCursorScreenPos();
  const bool pressed = ImGui::InvisibleButton(id, size);
  const bool hovered = ImGui::IsItemHovered(), held = ImGui::IsItemActive();
  ImU32 fill;
  if (on) {
    /* Switched on: the buttons' Accent Fill, its hover under the pointer (a picked thing's state layer). */
    fill = ui_col(hovered || held ? UiColor::AccentFillHover : UiColor::AccentButtonsFill);
  }
  else {
    fill = dim && !held ? ImGui::ColorConvertFloat4ToU32(ui_dropdown_box_color(hovered))
                        : ImGui::GetColorU32(held ? ImGuiCol_ButtonActive : hovered ? ImGuiCol_ButtonHovered
                                                                                     : ImGuiCol_Button);
  }
  dl->AddRectFilled(at, at + size, fill, ImGui::GetStyle().FrameRounding, corners);
  /* The dropdown's arrow is the panels' (the Properties fields'): 12 pixels, light grey; the icons 16. No icon: the
   * caller draws its own over the button. */
  if (icon) {
    const float icon_px = icon_size > 0.0f ? std::round(ui_space(icon_size)) :
                                             std::round(std::min(ui_space(16.0f), size.y - 2.0f));
    const IconOnScope icon_on(on ? IconOn::Accent : IconOn::Plain);
    ui_icon_centered(dl, icon, at + size * 0.5f, icon_px, ui_col(UiColor::Text));
  }
  return pressed;
}

/* A joined header button with words, `icon` (or none) before them, as ui_joined_button draws its colours. True
 * when clicked. */
bool ui_joined_text(const char *id, const char *icon, const char *label, float height, int corners, bool on)
{
  const float pad = ui_space(8.0f), icon_px = std::round(std::min(ui_space(16.0f), height - 2.0f));
  const float gap = icon ? icon_px + ui_space(5.0f) : 0.0f;
  const ImVec2 size(std::round(pad * 2.0f + gap + ImGui::CalcTextSize(label).x), height);
  ImDrawList *dl = ImGui::GetWindowDrawList();
  const ImVec2 at = ImGui::GetCursorScreenPos();
  const bool pressed = ImGui::InvisibleButton(id, size);
  const bool hovered = ImGui::IsItemHovered(), held = ImGui::IsItemActive();
  /* Switched on: the buttons' Accent Fill (its hover under the pointer); else the buttons' colours. */
  const ImU32 fill = on ? ui_col(hovered || held ? UiColor::AccentFillHover : UiColor::AccentButtonsFill)
                        : ImGui::GetColorU32(held ? ImGuiCol_ButtonActive : hovered ? ImGuiCol_ButtonHovered
                                                                                     : ImGuiCol_Button);
  dl->AddRectFilled(at, at + size, fill, ImGui::GetStyle().FrameRounding, corners);
  /* The theme's text colour (dark in a light theme), the buttons' On Accent on a switched-on one. */
  const ImU32 ink = ui_col(on ? UiColor::AccentButtonsOn : UiColor::Text);
  if (icon) {
    const IconOnScope icon_on(on ? IconOn::Accent : IconOn::Plain);
    ui_icon_centered(dl, icon, ImVec2(at.x + pad + icon_px * 0.5f, at.y + height * 0.5f), icon_px, ink);
  }
  dl->AddText(ImVec2(std::round(at.x + pad + gap), std::round(at.y + (height - ImGui::GetFontSize()) * 0.5f)), ink,
              label);
  return pressed;
}

bool ui_card_begin(const std::string &id, const char *title, bool *open, ImRect *r_room, ImRect *r_last,
                   const char *payload, const void *data, size_t size, const char *grip_tooltip)
{
  const float lead = std::exchange(g_card_lead_next, 0.0f);
  if (!g_box.active || panel_filtered_out(title, std::string())) {
    return false;
  }
  box_open(id);
  const float height = box_header_height(), margin = box_header_margin();
  const ImVec2 top(g_box.x0, ImGui::GetCursorScreenPos().y);
  g_box.header = ImRect(top, ImVec2(g_box.x1, top.y + height));
  const ImRect h = g_box.header;
  /* The whole box as tall as it was last frame (its header alone the first time). */
  float last_h = height;
  if (const auto now = g_box_last_heights[g_box.scope].find(id); now != g_box_last_heights[g_box.scope].end()) {
    last_h = std::max(height, now->second - ImGui::GetStyle().ItemSpacing.y);
  }
  *r_last = ImRect(h.Min, ImVec2(h.Max.x, h.Min.y + last_h));
  ImGui::SetCursorScreenPos(top);
  ImGui::SetNextItemAllowOverlap();
  const float grip_w = payload ? box_grip_width() : 0.0f;
  if (!open) {
    /* A box that doesn't fold: no arrow, and nothing to click but what its header holds. */
    ImGui::Dummy(ImVec2(h.GetWidth() - grip_w, height));
  }
  else if (ImGui::InvisibleButton((id + "##fold").c_str(), ImVec2(h.GetWidth() - grip_w, height))) {
    *open = !*open;
  }
  g_box.card_body = ImGui::GetCursorScreenPos() + ImVec2(0.0f, box_body_extra());
  ImDrawList *dl = ImGui::GetWindowDrawList();
  const float arrow = std::round(ui_space(12.0f));
  g_card_lead = ImRect(ImVec2(h.Min.x + margin, h.Min.y), ImVec2(h.Min.x + margin + lead, h.Max.y));
  if (open) {
    ui_icon(dl, *open ? "arrow_down" : "arrow_right",
            ImVec2(h.Min.x + margin + lead - std::round(arrow * 0.12f), h.Min.y + std::round((height - arrow) * 0.5f)),
            arrow, ImGui::GetColorU32(ImGuiCol_Text));
  }
  if (payload) {
    box_grip(h, id, payload, data, size, title, grip_tooltip);
  }
  *r_room = ImRect(ImVec2((open ? box_title_x(h) : h.Min.x + margin) + lead, h.Min.y), ImVec2(h.Max.x - (payload ? box_grip_width() : margin), h.Max.y));
  ImGui::SetCursorScreenPos(r_room->Min);
  return true;
}

void ui_card_body()
{
  ImGui::SetCursorScreenPos(g_box.card_body);
}

void ui_card_outline(unsigned int color)
{
  if (g_box.open) {
    g_box.outline = color;
  }
}

static std::string g_panel_filter;

void ui_panel_filter(const std::string &text)
{
  g_panel_filter = text;
}

/* Whether a panel titled `title` (or showing `header`) is left out by the search (ui_panel_filter). */
static bool panel_filtered_out(const char *title, const std::string &header)
{
  if (g_panel_filter.empty()) {
    return false;
  }
  const auto has = [](std::string text) {
    std::string find = g_panel_filter;
    if (const size_t hash = text.find("###"); hash != std::string::npos) {
      text = text.substr(0, hash);
    }
    for (char &c : text) {
      c = char(std::tolower(static_cast<unsigned char>(c)));
    }
    for (char &c : find) {
      c = char(std::tolower(static_cast<unsigned char>(c)));
    }
    return text.find(find) != std::string::npos;
  };
  return !has(title) && (header.empty() || !has(header));
}

void ui_boxes_begin(const std::string &scope)
{
  /* A splitter frees its channels' buffers only here: overwritten with them, every frame's were lost. */
  g_box.splitter.ClearFreeMemory();
  g_box = {};
  g_box.active = true;
  g_box.scope = scope;
}

void ui_boxes_note(const char *text)
{
  BoxScope &b = g_box;
  if (!b.active || !b.open) {
    /* Before the first box: the boxes start under it. */
    ImGui::PushTextWrapPos(0.0f);
    ImGui::TextDisabled("%s", text);
    ImGui::PopTextWrapPos();
    return;
  }
  box_close();
  /* Counted in the box above's height, so the boxes after it are placed under the note. */
  ImGui::SetCursorScreenPos(ImVec2(b.x0 + box_padding(), b.bottom));
  ImGui::PushTextWrapPos(b.x1 - box_padding() - ImGui::GetCurrentWindow()->Pos.x);
  ImGui::TextDisabled("%s", text);
  ImGui::PopTextWrapPos();
  const float used = ImGui::GetCursorScreenPos().y - b.bottom;
  b.heights[b.id] += used;
  b.bottom += used;
}

void ui_boxes_end()
{
  BoxScope &b = g_box;
  if (!b.active) {
    return;
  }
  box_close();
  if (b.started) {
    ImGui::SetCursorScreenPos(ImVec2(b.x0, std::max(b.bottom, ImGui::GetCursorScreenPos().y)));
    ImGui::Dummy(ImVec2(0.0f, 0.0f));
  }
  g_box_last_heights[b.scope] = b.heights;
  g_box.active = false;
}

static bool g_subpanels_open = false;

void ui_subpanels_open(bool open)
{
  g_subpanels_open = open;
}

static bool subpanel_begin(const std::string &key, const std::string &label, bool default_open, bool *check,
                           bool *r_toggled, const char *check_tooltip, ImRect *r_header)
{
  const std::string fold = ui_fold_scope() + "/" + key;
  if (g_subpanels_open) {
    ImGui::SetNextItemOpen(true);
  }
  else {
    ui_fold_next(fold, default_open);
  }
  const bool in_table = ImGui::GetCurrentTable() != nullptr;
  const ImGuiTreeNodeFlags overlap = check ? ImGuiTreeNodeFlags_AllowOverlap : ImGuiTreeNodeFlags_None;
  /* No shade on hover or press: a sub-panel's header stays quiet. */
  ImGui::PushStyleColor(ImGuiCol_Header, IM_COL32(0, 0, 0, 0));
  ImGui::PushStyleColor(ImGuiCol_HeaderHovered, IM_COL32(0, 0, 0, 0));
  ImGui::PushStyleColor(ImGuiCol_HeaderActive, IM_COL32(0, 0, 0, 0));
  /* ImGui's arrow and label drawn clear: our rounded arrow and the label go on after, where ImGui puts them. */
  const ImU32 text = ImGui::GetColorU32(ImGuiCol_Text);
  ImGui::PushStyleColor(ImGuiCol_Text, IM_COL32(0, 0, 0, 0));
  bool open;
  ImVec2 at;
  if (in_table) {
    ImGui::TableNextRow();
    ImGui::TableSetColumnIndex(0);
    at = ImGui::GetCursorScreenPos();
    open = ImGui::TreeNodeEx(label.c_str(), ImGuiTreeNodeFlags_SpanAllColumns | ImGuiTreeNodeFlags_NoTreePushOnOpen |
                                                   ImGuiTreeNodeFlags_FramePadding | overlap);
  }
  else {
    at = ImGui::GetCursorScreenPos();
    open = ImGui::TreeNodeEx(label.c_str(), ImGuiTreeNodeFlags_SpanAvailWidth | ImGuiTreeNodeFlags_NoTreePushOnOpen |
                                                   ImGuiTreeNodeFlags_FramePadding | overlap);
  }
  ImGui::PopStyleColor(4);
  {
    const ImVec2 pad = ImGui::GetStyle().FramePadding;
    const float font = ImGui::GetFontSize(), cy = (ImGui::GetItemRectMin().y + ImGui::GetItemRectMax().y) * 0.5f;
    ImDrawList *dl = ImGui::GetWindowDrawList();
    ui_icon_centered(dl, open ? "arrow_down" : "arrow_right", ImVec2(std::round(at.x + pad.x + font * 0.5f), cy),
                     std::round(ui_space(12.0f)), text);
    const char *end = ImGui::FindRenderedTextEnd(label.c_str());
    float text_x = at.x + font + pad.x * 2.0f;
    const ImRect header(ImGui::GetItemRectMin(), ImGui::GetItemRectMax());
    if (r_header) {
      *r_header = header;
    }
    if (check) {
      /* The header's checkbox, between the arrow and the label. */
      const ImVec2 after = ImGui::GetCursorScreenPos();
      ImGui::SetCursorScreenPos(ImVec2(text_x, header.Min.y));
      ImGui::PushID(key.c_str());
      *r_toggled = ui_checkbox("##subpanel_check", check);
      if (check_tooltip && ImGui::IsItemHovered(ImGuiHoveredFlags_DelayNormal)) {
        ImGui::SetTooltip("%s", check_tooltip);
      }
      ImGui::PopID();
      text_x = ImGui::GetItemRectMax().x + pad.x;
      /* Back under the header as the tree node left it. Not SetCursorScreenPos: a closed sub-panel that is the last
       * row has nothing after it, and ImGui reads a cursor set below everything with no item after as code growing
       * the window by moving it (an error, shown over Wet Paint's closed Watercolor Edge). */
      ImGui::GetCurrentWindow()->DC.CursorPos = after;
    }
    dl->AddText(ImVec2(text_x, std::round(cy - font * 0.5f)), text, label.c_str(), end);
  }
  if (!g_subpanels_open) {
    ui_fold_record(fold, default_open, open);
  }
  if (open) {
    g_subpanel_tops.push_back(ImGui::GetItemRectMax().y);
  }
  return open;
}

bool ui_subpanel_begin(const std::string &key, const std::string &label, bool default_open)
{
  return subpanel_begin(key, label, default_open, nullptr, nullptr, nullptr, nullptr);
}

bool ui_subpanel_begin_check(const std::string &key, const std::string &label, bool default_open, bool *check,
                             bool *r_toggled, const char *check_tooltip, ImRect *r_header)
{
  bool toggled = false;
  const bool open = subpanel_begin(key, label, default_open, check, &toggled, check_tooltip, r_header);
  if (r_toggled) {
    *r_toggled = toggled;
  }
  return open;
}

void ui_subpanel_end()
{
  if (g_subpanel_tops.empty()) {
    return;
  }
  const float top = g_subpanel_tops.back();
  g_subpanel_tops.pop_back();
  /* The rows under an open sub-panel sit on a darker band, the box's width but a little in from its left edge. */
  const float pad = ImGui::GetStyle().ItemSpacing.y * 0.5f;
  const float inset = std::round(ui_space(2.0f));
  if (ImGuiTable *table = ImGui::GetCurrentTable()) {
    /* The last row ends where the next one starts. */
    ImGui::TableNextRow();
    /* A row with a column, which the table's channels go back to after the background. */
    ImGui::TableSetColumnIndex(0);
    const float bottom = table->RowPosY1;
    ImGui::TablePushBackgroundChannel();
    ImDrawList *dl = ImGui::GetWindowDrawList();
    const float x0 = (g_box.open ? g_box.x0 : table->OuterRect.Min.x) + inset;
    const float x1 = g_box.open ? g_box.x1 : table->OuterRect.Max.x;
    /* Not above or below the window: a sub-panel scrolled partly out of view would paint its band over what's there. */
    const ImRect clip = ImGui::GetCurrentWindow()->ClipRect;
    const float y0 = std::max(top, clip.Min.y), y1 = std::min(bottom, clip.Max.y);
    if (y1 > y0) {
      dl->PushClipRect(ImVec2(x0, y0), ImVec2(x1, y1), false);
      dl->AddRectFilled(ImVec2(x0, top + 1.0f), ImVec2(x1, bottom), BOX_BAND);
      dl->PopClipRect();
    }
    ImGui::TablePopBackgroundChannel();
  }
  else if (g_box.open && g_box.dl) {
    ImGui::Dummy(ImVec2(0.0f, pad));
    const float bottom = ImGui::GetCursorScreenPos().y;
    g_box.splitter.SetCurrentChannel(g_box.dl, 1);
    g_box.dl->AddRectFilled(ImVec2(g_box.x0 + inset, top + 1.0f), ImVec2(g_box.x1, bottom), BOX_BAND);
    g_box.splitter.SetCurrentChannel(g_box.dl, 2);
  }
}

bool ui_collapsing_header(const char *label, bool default_open)
{
  /* "Changes (3)###changes": the part after ### is what it's kept by. */
  std::string id = label;
  if (const size_t hash = id.find("###"); hash != std::string::npos) {
    id = id.substr(hash + 3);
  }
  const std::string key = ui_fold_scope() + "/" + id;
  if (g_box.active && panel_filtered_out(label, std::string())) {
    return false;
  }
  /* The box first: closing the one before submits items, which would use up the fold. */
  const bool boxed = box_open(id);
  ui_fold_next(key, default_open);
  const bool open = boxed ? box_header(label, id) : ImGui::CollapsingHeader(label);
  ui_fold_record(key, default_open, open);
  return open;
}

static bool panel_begin(const char *title, const std::string &header, unsigned int color, bool default_open,
                        bool *check, bool *r_toggled, const char *check_tooltip, const char *menu_popup);

bool ui_panel_begin(const char *title, bool default_open)
{
  return panel_begin(title, std::string(), 0u, default_open, nullptr, nullptr, nullptr, nullptr);
}

bool ui_panel_begin(const char *title, const std::string &header, unsigned int color)
{
  return panel_begin(title, header, color, true, nullptr, nullptr, nullptr, nullptr);
}

bool ui_panel_begin_menu(const char *title, const std::string &header, const char *popup, const char *tooltip)
{
  return panel_begin(title, header, 0u, true, nullptr, nullptr, tooltip, popup);
}

bool ui_panel_begin_check(const char *title, bool *check, bool *r_toggled, const char *tooltip, bool default_open)
{
  *r_toggled = false;
  return panel_begin(title, std::string(), 0u, default_open, check, r_toggled, tooltip, nullptr);
}

static bool panel_begin(const char *title, const std::string &header, unsigned int color, bool default_open,
                        bool *check, bool *r_toggled, const char *check_tooltip, const char *menu_popup)
{
  const std::string key = ui_fold_scope() + "/" + title;
  if (g_box.active && panel_filtered_out(title, header)) {
    return false;
  }
  /* A property being shown (ui_flash_bind) opens its panel. */
  if (g_flash_wm && g_flash_wm->properties_flash.layer != 0 && g_flash_wm->properties_flash.start < 0.0 &&
      g_flash_wm->properties_flash.panel == title)
  {
    ui_fold_record(key, default_open, true);
  }
  const bool boxed = box_open(title);
  ui_fold_next(key, default_open);
  if (color != 0) {
    ImGui::PushStyleColor(ImGuiCol_Text, color);
  }
  std::string label = header.empty() ? std::string(title) : header + "###" + title;
  /* A checkbox in the header, between the arrow and the title. */
  /* The checkbox size (ui_checkbox's), 14 of a 20 pixel row. */
  const float check_w = check ? std::round(ImGui::GetFrameHeight() * 14.0f / 20.0f) : 0.0f;
  if (check) {
    const float space = std::max(1.0f, ImGui::CalcTextSize(" ").x);
    label = std::string(size_t(std::ceil((check_w + ImGui::GetStyle().ItemInnerSpacing.x) / space)), ' ') + title +
            "###" + title;
  }
  if ((check || menu_popup) && !boxed) {
    ImGui::SetNextItemAllowOverlap();
  }
  const bool open = boxed ? box_header(label.c_str(), title) : ImGui::CollapsingHeader(label.c_str());
  if (color != 0) {
    ImGui::PopStyleColor();
  }
  if (check) {
    const ImVec2 after = ImGui::GetCursorScreenPos();
    const ImRect h = boxed ? g_box.header : ImRect(ImGui::GetItemRectMin(), ImGui::GetItemRectMax());
    const ImGuiStyle &st = ImGui::GetStyle();
    /* Past the arrow: where the title starts (CollapsingHeader's: after the frame padding, the arrow and the
     * inner spacing). */
    const float x = boxed ? box_title_x(h) : h.Min.x + st.FramePadding.x + ImGui::GetFontSize() + st.ItemInnerSpacing.x;
    ImGui::SetCursorScreenPos(ImVec2(x, h.GetCenter().y - check_w * 0.5f));
    ImGui::PushID(title);
    ImGui::PushStyleVar(ImGuiStyleVar_FramePadding,
                        ImVec2(st.FramePadding.y, (check_w - ImGui::GetFontSize()) * 0.5f));
    *r_toggled = ImGui::Checkbox("##header_check", check);
    if (check_tooltip && ImGui::IsItemHovered(ImGuiHoveredFlags_DelayNormal)) {
      ImGui::SetTooltip("%s", check_tooltip);
    }
    ImGui::PopStyleVar();
    ImGui::PopID();
    ImGui::SetCursorScreenPos(after);
  }
  if (menu_popup) {
    /* The header's menu: a down arrow at the header's right end. */
    const ImVec2 after = ImGui::GetCursorScreenPos();
    const ImRect hr = boxed ? g_box.header : ImRect(ImGui::GetItemRectMin(), ImGui::GetItemRectMax());
    const float hh = hr.GetHeight();
    /* Left of a box's grip. */
    const float grip_w = boxed ? box_grip_width() : 0.0f;
    const ImVec2 at(hr.Max.x - grip_w - hh - 2.0f, hr.Min.y);
    ImGui::SetCursorScreenPos(at);
    ImGui::PushID(title);
    if (ImGui::InvisibleButton("##header_menu", ImVec2(hh, hh))) {
      ImGui::PopID();
      ui_dropdown_open(menu_popup);
      ImGui::PushID(title);
    }
    ImDrawList *dl = ImGui::GetWindowDrawList();
    if (ImGui::IsItemHovered()) {
      dl->AddRectFilled(at, at + ImVec2(hh, hh), ImGui::GetColorU32(ImGuiCol_ButtonHovered), 3.0f);
      if (check_tooltip) {
        ImGui::SetTooltip("%s", check_tooltip);
      }
    }
    ui_icon_centered(dl, "arrow_down", ImVec2(at.x + hh * 0.5f, at.y + hh * 0.5f), std::round(ImGui::GetFontSize() * 0.7f),
                     ImGui::GetColorU32(ImGuiCol_Text));
    ImGui::PopID();
    ImGui::SetCursorScreenPos(after);
  }
  ui_fold_record(key, default_open, open);
  if (!open) {
    return false;
  }
  if (!ImGui::BeginTable(title, 2, ImGuiTableFlags_SizingStretchProp, ImVec2(0.0f, 0.0f))) {
    return false;
  }
  ImGui::TableSetupColumn("label", ImGuiTableColumnFlags_WidthStretch, 0.4f);
  ImGui::TableSetupColumn("value", ImGuiTableColumnFlags_WidthStretch, 0.6f);
  return true;
}

void ui_panel_end()
{
  ImGui::EndTable();
}

/* A key button waiting for the next row (ui_key_next). */
static struct {
  bool pending = false;
  int state = 0;
  std::function<void()> on_click;
  int pin = -1;
  std::function<void()> on_pin;
  uint64_t flash_layer = 0;
  std::string flash_path;
} g_key_next;


void ui_flash_bind(WindowManager *wm)
{
  g_flash_wm = wm;
  if (wm && wm->properties_flash.layer != 0) {
    wm->properties_flash.seen_properties = true;
  }
}

void ui_flash_row(uint64_t layer, const std::string &path)
{
  if (!g_flash_wm) {
    return;
  }
  WindowManager::PropertiesFlash &f = g_flash_wm->properties_flash;
  if (f.layer == 0 || f.layer != layer || f.path != path) {
    return;
  }
  const double now = ImGui::GetTime();
  const ImVec2 lo = ImGui::GetItemRectMin(), hi = ImGui::GetItemRectMax();
  ImGuiWindow *window = ImGui::GetCurrentWindow();
  if (f.start < 0.0) {
    f.start = now;
    ImGui::SetScrollFromPosY(lo.y - window->Pos.y, 0.5f);
  }
  const float fade = 1.0f - std::clamp(float(now - f.start), 0.0f, 1.0f);
  if (fade <= 0.0f) {
    return;
  }
  /* The whole row, across the window (not just the cell it is drawn in). */
  ImDrawList *dl = ImGui::GetWindowDrawList();
  const ImVec2 a(window->InnerClipRect.Min.x + 2.0f, lo.y - 2.0f), b(window->InnerClipRect.Max.x - 2.0f, hi.y + 2.0f);
  dl->PushClipRect(window->InnerClipRect.Min, window->InnerClipRect.Max, false);
  dl->AddRectFilled(a, b, ui_col(UiColor::AccentFlashFill, int(110.0f * fade)), 3.0f);
  dl->AddRect(a, b, ui_col(UiColor::AccentFlashEdge, int(230.0f * fade)), 3.0f, 0, 1.5f);
  dl->PopClipRect();
}

void ui_flash_update(WindowManager &wm)
{
  WindowManager::PropertiesFlash &f = wm.properties_flash;
  if (f.layer == 0) {
    return;
  }
  f.frames++;
  if (f.start >= 0.0 && ImGui::GetTime() - f.start > 1.0) {
    f = {};
  }
  else if (f.start < 0.0 && f.frames > 4) {
    if (!f.seen_properties) {
      report_banner(ReportType::Info, "Open a Properties editor to see this property", "",
                      "No Properties editor open");
    }
    f = {};
  }
}

float ui_key_button_width()
{
  /* One square column after the field, its dot in the middle. */
  return ImGui::GetFrameHeight();
}

void ui_pin_draw(ImDrawList *dl, ImVec2 min, float size, unsigned int color)
{
  /* A push pin, leaning a little: a round head, a collar, and the needle. */
  const ImVec2 c(min.x + size * 0.5f, min.y + size * 0.5f);
  const float r = size * 0.36f;
  const auto at = [&](float x, float y) {
    /* Turned 30 degrees clockwise about the middle. */
    const float s = 0.5f, k = 0.866f;
    return ImVec2(c.x + (x * k - y * s) * r, c.y + (x * s + y * k) * r);
  };
  const ImVec2 head[4] = {at(-0.42f, -1.0f), at(0.42f, -1.0f), at(0.42f, -0.72f), at(-0.42f, -0.72f)};
  const ImVec2 body[4] = {at(-0.24f, -0.72f), at(0.24f, -0.72f), at(0.24f, -0.12f), at(-0.24f, -0.12f)};
  const ImVec2 collar[4] = {at(-0.58f, -0.12f), at(0.58f, -0.12f), at(0.58f, 0.08f), at(-0.58f, 0.08f)};
  dl->AddConvexPolyFilled(head, 4, color);
  dl->AddConvexPolyFilled(body, 4, color);
  dl->AddConvexPolyFilled(collar, 4, color);
  dl->AddLine(at(0.0f, 0.08f), at(0.0f, 1.0f), color, std::max(1.0f, size * 0.07f));
}

bool ui_pin_menu_item(int pin)
{
  const bool pressed = ImGui::MenuItem(pin == 1 ? "Unpin from Timeline" : "Pin to Timeline");
  if (ImGui::IsItemHovered(ImGuiHoveredFlags_DelayNormal)) {
    ImGui::SetTooltip("Pinned, it stays in the timeline whatever is selected");
  }
  return pressed;
}

bool ui_pin_menu(const char *id, int pin)
{
  if (pin < 0) {
    return false;
  }
  if (ImGui::IsItemHovered(ImGuiHoveredFlags_DelayNormal)) {
    /* Under the key button's own. */
    ImGui::BeginTooltip();
    ImGui::TextDisabled("Right-click to %s", pin == 1 ? "unpin it from the timeline" : "pin it to the timeline");
    ImGui::EndTooltip();
  }
  bool pressed = false;
  if (ImGui::BeginPopupContextItem(id)) {
    pressed = ui_pin_menu_item(pin);
    ImGui::EndPopup();
  }
  return pressed;
}

void ui_pinned_row()
{
  const ImU32 tint = ui_col(UiColor::SelectedRowTint);
  if (ImGui::GetCurrentTable()) {
    ImGui::TableSetBgColor(ImGuiTableBgTarget_RowBg1, tint);
    return;
  }
  /* Outside a table: across the row just drawn. */
  const ImVec2 lo = ImGui::GetItemRectMin(), hi = ImGui::GetItemRectMax();
  const float left = ImGui::GetWindowPos().x + ImGui::GetWindowContentRegionMin().x;
  const float right = ImGui::GetWindowPos().x + ImGui::GetWindowContentRegionMax().x;
  ImGui::GetWindowDrawList()->AddRectFilled(ImVec2(left, lo.y - 1.0f), ImVec2(right, hi.y + 1.0f), tint);
}

bool ui_begin_keyed_combo(const char *id, const char *preview, int flags)
{
  ImDrawList *dl = ImGui::GetWindowDrawList();
  const ImU32 words = ImGui::GetColorU32(ImGuiCol_Text), on = ui_contrast_text(ImGui::GetColorU32(ImGuiCol_FrameBg), words);
  const ImVec2 at = ImGui::GetCursorScreenPos() + ImGui::GetStyle().FramePadding;
  const float ends = ImGui::GetCursorScreenPos().x + ImGui::CalcItemWidth() - ImGui::GetFrameHeight();
  const bool open = ImGui::BeginCombo(id, on == words ? preview : "", ImGuiComboFlags(flags));
  if (on != words) {
    dl->PushClipRect(at, ImVec2(ends, at.y + ImGui::GetFrameHeight()), true);
    dl->AddText(at, on, preview);
    dl->PopClipRect();
  }
  return open;
}

int ui_key_tint_push(int state)
{
  /* Only the timeline's own keys: what action bones, knobs and fixes add shows in Affected By (the field's
   * right-click menu and tooltip), not as a colour. */
  state &= 3;
  if (state <= 0) {
    return 0;
  }
  /* Green for animated, yellow for keyed on this frame. */
  const ImVec4 c = ImGui::ColorConvertU32ToFloat4(ui_col(state == 2 ? UiColor::FieldKeyed : UiColor::FieldAnimated));
  const ImVec4 hover(c.x * 1.15f, c.y * 1.15f, c.z * 1.15f, 1.0f);
  ImGui::PushStyleColor(ImGuiCol_FrameBg, c);
  ImGui::PushStyleColor(ImGuiCol_FrameBgHovered, hover);
  ImGui::PushStyleColor(ImGuiCol_FrameBgActive, hover);
  /* A ticked checkbox fills with this instead of the selection blue. */
  ImGui::PushStyleColor(ImGuiCol_CheckboxSelectedBg, ImGui::ColorConvertU32ToFloat4(
                                                      ui_col(state == 2 ? UiColor::FieldKeyedLit : UiColor::FieldAnimatedLit)));
  return 4;
}

bool ui_key_button(const char *id, int state)
{
  state &= 3;
  const float h = ImGui::GetFrameHeight();
  ImGui::SameLine(0.0f, 0.0f);
  const ImVec2 at = ImGui::GetCursorScreenPos();
  const bool pressed = ImGui::InvisibleButton(id, ImVec2(h, h));
  ImDrawList *dl = ImGui::GetWindowDrawList();
  const ImVec2 c(at.x + h * 0.5f, at.y + h * 0.5f);
  const bool hovered = ImGui::IsItemHovered();
  const ImU32 col = hovered ? ui_col(UiColor::IconButtonHover) : ui_col(UiColor::IconButton);
  if (state == 0) {
    dl->AddCircleFilled(c, h * 0.09f, col);
  }
  else {
    const float r = h * 0.28f;
    const ImVec2 d[4] = {ImVec2(c.x, c.y - r), ImVec2(c.x + r, c.y), ImVec2(c.x, c.y + r), ImVec2(c.x - r, c.y)};
    if (state == 2) {
      dl->AddConvexPolyFilled(d, 4, col);
    }
    else {
      dl->AddPolyline(d, 4, col, ImDrawFlags_Closed, 1.4f);
    }
  }
  if (ImGui::IsItemHovered(ImGuiHoveredFlags_DelayNormal)) {
    ImGui::SetTooltip(state == 2 ? "Delete Keyframe" : "Insert Keyframe");
  }
  return pressed;
}

void ui_key_next(int state, std::function<void()> on_click, int pin, std::function<void()> on_pin,
                 uint64_t flash_layer, const std::string &flash_path)
{
  g_key_next = {true, state, std::move(on_click), pin, std::move(on_pin), flash_layer, flash_path};
}

/* Where the rows' key buttons were drawn last, by the channel each keys: x, y, its right end, the row's (tests). */
static std::map<std::string, std::array<float, 4>> g_key_places;
const std::map<std::string, std::array<float, 4>> &ui_key_button_places()
{
  return g_key_places;
}

/* After a row's fields: its key button, if one was asked for. */
static void key_button_finish(int pushed)
{
  if (!g_key_next.pending) {
    return;
  }
  ImGui::PopStyleColor(pushed);
  auto on_click = std::move(g_key_next.on_click);
  auto on_pin = std::move(g_key_next.on_pin);
  const int state = g_key_next.state, pin = g_key_next.pin;
  const uint64_t flash_layer = g_key_next.flash_layer;
  const std::string flash_path = g_key_next.flash_path;
  g_key_next = {};
  /* After a field narrower than its column (a checkbox), the key button still goes at the column's end. */
  ImGui::SameLine(0.0f, 0.0f);
  const float spare = ImGui::GetContentRegionAvail().x - ui_key_button_width();
  if (spare > 1.0f) {
    ImGui::Dummy(ImVec2(spare, 0.0f));
  }
  const float row_right = ImGui::GetCursorScreenPos().x + ImGui::GetContentRegionAvail().x;
  const bool clicked = ui_key_button("##key", state);
  g_key_places[flash_path] =
      {ImGui::GetItemRectMin().x, ImGui::GetItemRectMin().y, ImGui::GetItemRectMax().x, row_right};
  if (clicked && on_click) {
    on_click();
  }
  ui_flash_row(flash_layer, flash_path);
  if (ui_pin_menu("##pin", pin) && on_pin) {
    on_pin();
  }
  if (pin == 1) {
    ui_pinned_row();
  }
}

/* Label in the left column, right-aligned against its field. */
static void ui_label(const char *label, bool quiet = false, float height = 0.0f)
{
  ImGui::TableNextRow();
  ImGui::TableSetColumnIndex(0);
  if (height > ImGui::GetFrameHeight()) {
    ImGui::SetCursorPosY(ImGui::GetCursorPosY() + std::round((height - ImGui::GetFrameHeight()) * 0.5f));
  }
  ImGui::AlignTextToFramePadding();
  const float left = ImGui::GetCursorScreenPos().x;
  const float label_width = ImGui::CalcTextSize(label).x;
  ImGui::SetCursorPosX(ImGui::GetCursorPosX() + std::max(0.0f, ImGui::GetColumnWidth() - label_width));
  if (quiet) {
    ImGui::PushStyleColor(ImGuiCol_Text, ImGui::ColorConvertU32ToFloat4(ui_col(UiColor::LabelQuiet)));
  }
  ImGui::TextUnformatted(label);
  if (quiet) {
    ImGui::PopStyleColor();
  }
  ImGui::TableSetColumnIndex(1);
  if (!label[0]) {
    ui_checkbox_room(left);
  }
  ImGui::SetNextItemWidth(g_key_next.pending ? -ui_key_button_width() : -FLT_MIN);
}

float ui_space(float pixels)
{
  return pixels * ImGui::GetStyle().FontScaleDpi;
}

void ui_row_label(const char *label)
{
  ui_label(label);
}

void ui_row_label_quiet(const char *label, float height)
{
  ui_label(label, true, height);
}

void ui_group_rule()
{
  /* As ui_group_gap, twice as tall, the line through its middle from the panel's edge to edge. */
  const float h = ui_space(UI_GROUP_GAP) * 2.0f;
  ImGui::TableNextRow(ImGuiTableRowFlags_None, std::max(0.0f, h - ImGui::GetStyle().CellPadding.y * 2.0f));
  ImGui::TableSetColumnIndex(0);
  const ImGuiTable *table = ImGui::GetCurrentTable();
  const float y = std::round(ImGui::GetCursorScreenPos().y - ImGui::GetStyle().CellPadding.y + h * 0.5f);
  if (table) {
    ImGui::GetWindowDrawList()->AddLine(ImVec2(table->OuterRect.Min.x, y), ImVec2(table->OuterRect.Max.x, y),
                                        ImGui::GetColorU32(ImGuiCol_Separator), 1.0f);
  }
}

bool ui_eyedropper_key()
{
  const ImGuiIO &io = ImGui::GetIO();
  return ImGui::IsItemHovered(ImGuiHoveredFlags_AllowWhenBlockedByActiveItem) && !io.WantTextInput && !io.KeyCtrl &&
         !io.KeyShift && !io.KeyAlt && ImGui::IsKeyPressed(ImGuiKey_E, false);
}

void ui_group_gap()
{
  /* An empty row: its height counts its cell padding, which the rows around it add again. */
  ImGui::TableNextRow(ImGuiTableRowFlags_None,
                      std::max(0.0f, ui_space(UI_GROUP_GAP) - ImGui::GetStyle().CellPadding.y * 2.0f));
}

void ui_checks_row(const char *heading)
{
  if (heading && heading[0]) {
    ui_label(heading);
    return;
  }
  ImGui::TableNextRow();
  ImGui::TableSetColumnIndex(0);
  const float left = ImGui::GetCursorScreenPos().x;
  ImGui::TableSetColumnIndex(1);
  ui_checkbox_room(left);
}

static int g_join_corners = ImDrawFlags_RoundCornersAll;

void ui_join_next(int corners)
{
  g_join_corners = corners;
}

int ui_join_take()
{
  const int corners = g_join_corners;
  g_join_corners = ImDrawFlags_RoundCornersAll;
  return corners;
}

int ui_corners_and(int a, int b)
{
  /* The corners each names: None is none, no corner flags at all is every corner. */
  const auto corners = [](int flags) {
    const int all = ImDrawFlags_RoundCornersAll;
    return (flags & ImDrawFlags_RoundCornersNone) ? 0 : ((flags & all) ? (flags & all) : all);
  };
  const int both = corners(a) & corners(b);
  return both ? both : ImDrawFlags_RoundCornersNone;
}

void ui_join_in_row(int i, int n)
{
  int corners = ImDrawFlags_RoundCornersAll;
  if (i > 0) {
    corners &= ~ImDrawFlags_RoundCornersLeft;
  }
  if (i < n - 1) {
    corners &= ~ImDrawFlags_RoundCornersRight;
  }
  ui_join_next(corners ? corners : ImDrawFlags_RoundCornersNone);
}

/* A text field: darker than a number field, so typed text reads apart from numbers. */
#define TEXT_FIELD_BG theme_text_field(false)
#define TEXT_FIELD_HOVER theme_text_field(true)

/* Draws a field's background itself, with the joined corners, then has ImGui draw the field over it with
 * no background of its own. */
template<typename Draw> static bool field_with_corners(const char *id, ImU32 bg, ImU32 hover, Draw draw)
{
  const int corners = ui_join_take();
  const ImVec2 at = ImGui::GetCursorScreenPos();
  const ImVec2 size(ImGui::CalcItemWidth(), ImGui::GetFrameHeight());
  const ImGuiContext &g = *GImGui;
  const ImGuiID item = ImGui::GetID(id);
  const bool disabled = (g.CurrentItemFlags & ImGuiItemFlags_Disabled) != 0;
  /* Its own id or, for a widget whose inner field has another, the mouse over it. */
  const bool hot = !disabled && (g.ActiveId == item || g.HoveredIdPreviousFrame == item ||
                                 (ImGui::IsWindowHovered() && ImGui::IsMouseHoveringRect(at, at + size)));
  ImU32 col = hot ? hover : bg;
  if (disabled) {
    col = (col & 0x00ffffffu) | (ImU32(float(col >> 24) * g.Style.DisabledAlpha) << 24);
  }
  ImGui::GetWindowDrawList()->AddRectFilled(at, at + size, col, ImGui::GetStyle().FrameRounding, corners);
  ImGui::PushStyleColor(ImGuiCol_FrameBg, IM_COL32(0, 0, 0, 0));
  ImGui::PushStyleColor(ImGuiCol_FrameBgHovered, IM_COL32(0, 0, 0, 0));
  ImGui::PushStyleColor(ImGuiCol_FrameBgActive, IM_COL32(0, 0, 0, 0));
  const bool result = draw();
  ImGui::PopStyleColor(3);
  return result;
}

bool ui_field_dark(const char *id, const std::function<bool()> &draw)
{
  return field_with_corners(id, TEXT_FIELD_BG, TEXT_FIELD_HOVER, draw);
}

bool ui_input_text(const char *id, std::string *text, int flags)
{
  return field_with_corners(id, TEXT_FIELD_BG, TEXT_FIELD_HOVER,
                            [&] { return ImGui::InputText(id, text, ImGuiInputTextFlags(flags)); });
}

bool ui_input_text_hint(const char *id, const char *hint, std::string *text, int flags)
{
  return field_with_corners(id, TEXT_FIELD_BG, TEXT_FIELD_HOVER,
                            [&] { return ui_input_with_hint(id, hint, text, flags); });
}

unsigned int ui_field_hint_color()
{
  return ui_col(UiColor::TextHint);
}

bool ui_input_with_hint(const char *id, const char *hint, std::string *text, int flags)
{
  ImGui::PushStyleColor(ImGuiCol_TextDisabled, ui_field_hint_color());
  const bool changed = ImGui::InputTextWithHint(id, hint, text, ImGuiInputTextFlags(flags));
  ImGui::PopStyleColor();
  return changed;
}

bool ui_input_with_hint(const char *id, const char *hint, char *buf, size_t size, int flags)
{
  ImGui::PushStyleColor(ImGuiCol_TextDisabled, ui_field_hint_color());
  const bool changed = ImGui::InputTextWithHint(id, hint, buf, size, ImGuiInputTextFlags(flags));
  ImGui::PopStyleColor();
  return changed;
}

bool ui_search_field(const char *id, std::string *text, float width)
{
  /* The field's shade drawn here, the glass on it, and the text typed past the glass on no shade of its own. */
  const ImGuiStyle &st = ImGui::GetStyle();
  const float h = ImGui::GetFrameHeight();
  const ImVec2 at = ImFloor(ImGui::GetCursorScreenPos());
  const ImGuiID input_id = ImGui::GetID(id);
  const ImGuiContext &g = *GImGui;
  const bool hot = g.HoveredIdPreviousFrame == input_id || g.ActiveId == input_id;
  ImDrawList *dl = ImGui::GetWindowDrawList();
  dl->AddRectFilled(at, ImVec2(at.x + width, at.y + h), hot ? TEXT_FIELD_HOVER : TEXT_FIELD_BG, st.FrameRounding);
  const float glass = std::round(ui_space(14.0f)), glass_x = std::round(ui_space(9.0f));
  ui_icon(dl, "search", ImVec2(at.x + glass_x, at.y + std::round((h - glass) * 0.5f)), glass,
          ui_col(UiColor::FieldIcon));
  /* The text starts as far past the glass as the glass is from the edge, less the field's own padding. */
  const float text_x = std::max(0.0f, glass_x + glass + std::round(ui_space(7.0f)) - st.FramePadding.x);
  ImGui::SetCursorScreenPos(ImVec2(at.x + text_x, at.y));
  ImGui::SetNextItemWidth(std::max(1.0f, width - text_x));
  ImGui::PushStyleColor(ImGuiCol_FrameBg, IM_COL32(0, 0, 0, 0));
  ImGui::PushStyleColor(ImGuiCol_FrameBgHovered, IM_COL32(0, 0, 0, 0));
  ImGui::PushStyleColor(ImGuiCol_FrameBgActive, IM_COL32(0, 0, 0, 0));
  const bool changed = ui_input_with_hint(id, "Search", text);
  ImGui::PopStyleColor(3);
  return changed;
}

/* The text of a button drawn with the style's colours as they are now: one switched on (ImGuiCol_Button is the pressed one's)
 * takes the colour made for words on that fill. */
static ImU32 button_text_color()
{
  const ImGuiStyle &st = ImGui::GetStyle();
  const ImU32 text = ImGui::GetColorU32(ImGuiCol_Text);
  const bool on = ImGui::ColorConvertFloat4ToU32(st.Colors[ImGuiCol_Button]) ==
                  ImGui::ColorConvertFloat4ToU32(st.Colors[ImGuiCol_ButtonActive]);
  if (!on || GImGui->CurrentItemFlags & ImGuiItemFlags_Disabled) {
    return text;
  }
  return ui_col(UiColor::AccentButtonsOn);
}

bool ui_button(const char *label, float width, float height)
{
  const int corners = ui_join_take();
  const ImU32 text = button_text_color();
  if (corners == ImDrawFlags_RoundCornersAll) {
    if (text == ImGui::GetColorU32(ImGuiCol_Text)) {
      return ImGui::Button(label, ImVec2(width, height));
    }
    ImGui::PushStyleColor(ImGuiCol_Text, text);
    const bool clicked = ImGui::Button(label, ImVec2(width, height));
    ImGui::PopStyleColor();
    return clicked;
  }
  /* ImGui rounds every corner of a button: its background drawn here first, with the outer corners only
   * (hover and press as of the last frame, as ImGui's own are), and the button over it with none. */
  const ImGuiContext &g = *GImGui;
  const ImGuiStyle &st = g.Style;
  const ImGuiID id = ImGui::GetID(label);
  const ImVec2 label_size = ImGui::CalcTextSize(label, nullptr, true);
  const ImVec2 size = ImGui::CalcItemSize(ImVec2(width, height), label_size.x + st.FramePadding.x * 2.0f,
                                          label_size.y + st.FramePadding.y * 2.0f);
  const ImVec2 at = ImGui::GetCursorScreenPos();
  const ImGuiCol c = g.ActiveId == id ? ImGuiCol_ButtonActive
                     : g.HoveredIdPreviousFrame == id ? ImGuiCol_ButtonHovered
                                                      : ImGuiCol_Button;
  ImU32 col = ImGui::GetColorU32(c);
  if (g.CurrentItemFlags & ImGuiItemFlags_Disabled) {
    col = ImGui::GetColorU32(c, st.DisabledAlpha);
  }
  ImGui::GetWindowDrawList()->AddRectFilled(at, at + size, col, st.FrameRounding, corners);
  ImGui::PushStyleColor(ImGuiCol_Button, IM_COL32(0, 0, 0, 0));
  ImGui::PushStyleColor(ImGuiCol_ButtonHovered, IM_COL32(0, 0, 0, 0));
  ImGui::PushStyleColor(ImGuiCol_ButtonActive, IM_COL32(0, 0, 0, 0));
  const bool other_text = text != ImGui::GetColorU32(ImGuiCol_Text);
  if (other_text) {
    ImGui::PushStyleColor(ImGuiCol_Text, text);
  }
  const bool clicked = ImGui::Button(label, size);
  ImGui::PopStyleColor(other_text ? 4 : 3);
  return clicked;
}

float ui_sign_icon_size()
{
  return std::round(ui_space(14.0f));
}

bool ui_icon_button(const char *id, const char *icon, float width, float height, const char *text)
{
  const ImGuiStyle &st = ImGui::GetStyle();
  const float icon_size = ui_sign_icon_size();
  const float gap = ui_space(2.0f);
  const float text_w = text ? ImGui::CalcTextSize(text).x : 0.0f;
  if (width == 0.0f) {
    width = text ? st.FramePadding.x * 2.0f + icon_size + gap + text_w : ImGui::GetFrameHeight();
  }
  const ImU32 col = button_text_color();
  const bool clicked = ui_button((std::string("##") + id).c_str(), width, height);
  const ImVec2 lo = ImGui::GetItemRectMin(), hi = ImGui::GetItemRectMax();
  ImDrawList *dl = ImGui::GetWindowDrawList();
  const float mid_y = (lo.y + hi.y) * 0.5f;
  if (!text) {
    ui_icon_centered(dl, icon, ImVec2((lo.x + hi.x) * 0.5f, mid_y), icon_size, col);
    return clicked;
  }
  /* Icon and text together in the middle, as ImGui centres a button's text (left-aligned if they don't fit). */
  const float whole = icon_size + gap + text_w;
  const float x = std::max(lo.x + st.FramePadding.x, std::round((lo.x + hi.x - whole) * 0.5f));
  ui_icon_centered(dl, icon, ImVec2(x + icon_size * 0.5f, mid_y), icon_size, col);
  ImGui::PushClipRect(lo, hi, true);
  dl->AddText(ImVec2(x + icon_size + gap, std::round(mid_y - ImGui::GetFontSize() * 0.5f)), col, text);
  ImGui::PopClipRect();
  return clicked;
}

bool ui_icon_selectable(const char *id, const char *icon, const char *text, bool selected)
{
  const float icon_size = ui_sign_icon_size();
  const bool clicked =
      ImGui::Selectable((std::string("##") + id).c_str(), selected, 0, ImVec2(0.0f, ImGui::GetTextLineHeight()));
  const ImVec2 lo = ImGui::GetItemRectMin(), hi = ImGui::GetItemRectMax();
  ImDrawList *dl = ImGui::GetWindowDrawList();
  const ImU32 col = ImGui::GetColorU32(ImGuiCol_Text);
  const float mid_y = (lo.y + hi.y) * 0.5f;
  ui_icon_centered(dl, icon, ImVec2(lo.x + icon_size * 0.5f, mid_y), icon_size, col);
  dl->AddText(ImVec2(lo.x + icon_size + ui_space(3.0f), std::round(mid_y - ImGui::GetFontSize() * 0.5f)), col, text);
  return clicked;
}

/* The room ui_checkbox_room gave, for the line it was given on. */
static struct {
  ImGuiID window = 0;
  int frame = -1;
  float left = 0.0f, y = 0.0f;
} g_check_room;
static std::map<std::string, std::array<float, 4>> g_check_places;

void ui_checkbox_room(float left)
{
  g_check_room = {ImGui::GetCurrentWindow()->ID, ImGui::GetFrameCount(), left, ImGui::GetCursorScreenPos().y};
}

const std::map<std::string, std::array<float, 4>> &ui_checkbox_places()
{
  return g_check_places;
}

/* How far left of the cursor a checkbox `width` wide starts, so its whole name shows, where the row has room for it. */
static float checkbox_slide(const char *label, float width)
{
  const ImVec2 at = ImGui::GetCursorScreenPos();
  const auto room = g_check_room;
  g_check_room.frame = -1;
  if (room.frame != ImGui::GetFrameCount() || room.window != ImGui::GetCurrentWindow()->ID ||
      std::abs(room.y - at.y) > 0.5f)
  {
    return 0.0f;
  }
  const float right =
      at.x + ImGui::GetContentRegionAvail().x - (g_key_next.pending ? ui_key_button_width() : 0.0f);
  const float slide = std::ceil(std::clamp(at.x + width - right, 0.0f, std::max(0.0f, at.x - room.left)));
  g_check_places[std::string(label, ImGui::FindRenderedTextEnd(label))] = {at.x - slide, at.x - slide + width, right, at.x};
  return slide;
}

bool ui_checkbox(const char *label, bool *value)
{
  /* The box is 14 of a 20 pixel row, its text about 3 after it. */
  const float font = ImGui::GetFontSize();
  const float box = std::round(ImGui::GetFrameHeight() * 14.0f / 20.0f);
  const float drop = std::floor((ImGui::GetFrameHeight() - box) * 0.5f);
  const float name = ImGui::CalcTextSize(label, nullptr, true).x;
  const float slide = checkbox_slide(label, box + (name > 0.0f ? ui_space(3.0f) + name : 0.0f));
  const ImVec2 at(ImGui::GetCursorScreenPos().x - slide, ImGui::GetCursorScreenPos().y);
  ImGui::SetCursorScreenPos(ImVec2(at.x, at.y + drop));
  if (slide > 0.0f) {
    /* Into the label column, which a table's value column is clipped off from. */
    const ImRect clip = ImGui::GetCurrentWindow()->ClipRect;
    ImGui::PushClipRect(ImVec2(std::min(clip.Min.x, at.x), clip.Min.y), clip.Max, false);
  }
  /* A frame smaller than the font: ImGui sizes the box by the frame and keeps the text on its line. */
  ImGui::PushStyleVar(ImGuiStyleVar_FramePadding, ImVec2(ImGui::GetStyle().FramePadding.x, (box - font) * 0.5f));
  ImGui::PushStyleVar(ImGuiStyleVar_ItemInnerSpacing, ImVec2(ui_space(3.0f), ImGui::GetStyle().ItemInnerSpacing.y));
  const bool changed = ImGui::Checkbox(label, value);
  ImGui::PopStyleVar(2);
  if (slide > 0.0f) {
    ImGui::PopClipRect();
  }
  /* The box takes a row of fields' height: SameLine goes back to the row's top, not the box's (so the next
   * box drops the same), a line under it starts a field's height down, and a table row is that tall. */
  ImGuiWindow *window = ImGui::GetCurrentWindow();
  const float row = ImGui::GetFrameHeight();
  window->DC.CursorPosPrevLine.y = at.y;
  window->DC.PrevLineSize.y = std::max(window->DC.PrevLineSize.y, row);
  window->DC.CursorPos.y = std::max(window->DC.CursorPos.y, at.y + row + ImGui::GetStyle().ItemSpacing.y);
  window->DC.CursorMaxPos.y = std::max(window->DC.CursorMaxPos.y, at.y + row);
  return changed;
}

void ui_row(const char *label, const std::function<void(float width)> &body)
{
  ui_label(label);
  ImGui::PushID(label);
  const int pushed = g_key_next.pending ? ui_key_tint_push(g_key_next.state) : 0;
  body(ImGui::GetContentRegionAvail().x - (g_key_next.pending ? ui_key_button_width() : 0.0f));
  key_button_finish(pushed);
  ImGui::PopID();
}

/* A property's value field, at the next item width. `prefix` goes inside number fields ("X"). */
/* Developer Extras: the field a right-click menu was opened on. */
static std::string g_dev_path, g_dev_full;

static void dev_menu_items(const std::string &path, const std::string &full)
{
  if (!preferences().developer_extras || path.empty()) {
    return;
  }
  ImGui::Separator();
  if (ui_menu_item("Copy Data Path", "Shift Ctrl C")) {
    ImGui::SetClipboardText(path.c_str());
  }
  if (ui_menu_item("Copy Full Data Path", "Shift Ctrl Alt C")) {
    ImGui::SetClipboardText(full.c_str());
  }
}

void ui_dev_field(const std::string &data_path, const std::string &full_path)
{
  if (!preferences().developer_extras) {
    return;
  }
  const bool hovered = ImGui::IsItemHovered(ImGuiHoveredFlags_AllowWhenDisabled);
  if (hovered) {
    /* Shift Ctrl C and Shift Ctrl Alt C over the field, as the menu's items. */
    const ImGuiIO &io = ImGui::GetIO();
    if (io.KeyCtrl && io.KeyShift && ImGui::IsKeyPressed(ImGuiKey_C, false)) {
      ImGui::SetClipboardText((io.KeyAlt ? full_path : data_path).c_str());
    }
    if (ImGui::IsMouseClicked(ImGuiMouseButton_Right)) {
      g_dev_path = data_path;
      g_dev_full = full_path;
      ImGui::OpenPopup("##dev_menu");
    }
  }
  if (ui_menu_begin("##dev_menu")) {
    ImGui::TextDisabled("%s", g_dev_path.c_str());
    dev_menu_items(g_dev_path, g_dev_full);
    ui_menu_end();
  }
}

void ui_dev_menu_items()
{
  dev_menu_items(g_dev_path, g_dev_full);
}

static void prop_field(Context &C, const rna::PointerRNA &ptr, const rna::PropertyRNA *prop, const char *python_path,
                       const char *prefix)
{
  ImGui::PushID(prop->identifier.c_str());
  const std::string int_format = prefix ? std::string(prefix) + "  %d" : std::string("%d");
  const std::string float_format = prefix ? std::string(prefix) + "  %.3f" : std::string("%.3f");
  ImGui::BeginDisabled(!prop->set);

  rna::Value value = prop->get(ptr.data);
  bool changed = false;
  /* Dragging stays within its soft range (its range when it has none), typing within its range (none: unlimited). */
  const bool ranged = prop->has_range(), soft = prop->soft_min <= prop->soft_max;
  const double soft_min = soft ? prop->soft_min : ranged ? prop->min : 0.0;
  const double soft_max = soft ? prop->soft_max : ranged ? prop->max : 0.0;
  const float hard_min = ranged ? float(prop->min) : -FLT_MAX, hard_max = ranged ? float(prop->max) : FLT_MAX;
  switch (prop->type) {
    case rna::PropType::Bool:
      /* `prefix` is a checkbox's own name, beside the box (no label in the label column). */
      changed = ui_checkbox(prefix ? (std::string(prefix) + "###value").c_str() : "##value", &std::get<bool>(value));
      break;
    case rna::PropType::Int:
      changed = ui_drag_int("##value", &std::get<int>(value), 0.25f, int(soft_min), int(soft_max), int_format.c_str(), 0,
                            hard_min, hard_max);
      break;
    case rna::PropType::Float:
    {
      /* A 0-1 setting (opacity, a strength) is a filled bar, showing how much at a glance. */
      NumberField field;
      field.factor = soft_min == 0.0 && soft_max == 1.0;
      field.soft_min = soft_min;
      field.soft_max = soft_max;
      field.hard_min = hard_min;
      field.hard_max = hard_max;
      field.format = float_format.c_str();
      field.speed = 0.01;
      field.step = 0.1;
      double d = std::get<float>(value);
      changed = ui_number("##value", &d, field);
      if (changed) {
        std::get<float>(value) = float(d);
      }
    }
      break;
    case rna::PropType::String:
      changed = ui_input_text("##value", &std::get<std::string>(value));
      break;
    case rna::PropType::Enum: {
      int &index = std::get<int>(value);
      const char *preview = (index >= 0 && index < int(prop->items.size())) ? prop->items[index].name.c_str() : "";
      if (ui_begin_keyed_combo("##value", preview)) {
        for (int i = 0; i < int(prop->items.size()); i++) {
          if (ImGui::Selectable(prop->items[i].name.c_str(), i == index)) {
            index = i;
            changed = true;
          }
        }
        ImGui::EndCombo();
      }
      /* A combo edit is complete when picked, so it gets its undo step right away. */
      if (changed && prop->set) {
        prop->set(ptr.data, rna::clamp(*prop, value));
        if (C.undo && C.document) {
          C.undo->push("Change " + prop->name, *C.document);
        }
        changed = false;
      }
      break;
    }
  }
  if (changed && prop->set) {
    prop->set(ptr.data, rna::clamp(*prop, value));
  }
  if (ImGui::IsItemDeactivatedAfterEdit() && C.undo && C.document) {
    C.undo->push("Change " + prop->name, *C.document);
  }
  ui_dev_field(prop->identifier, std::string(python_path) + "." + prop->identifier);
  if (ImGui::IsItemHovered(ImGuiHoveredFlags_DelayNormal | ImGuiHoveredFlags_AllowWhenDisabled)) {
    if (preferences().python_tooltips) {
      ImGui::SetTooltip("%s\n\nPython: %s.%s", prop->description.c_str(), python_path, prop->identifier.c_str());
    }
    else {
      ImGui::SetTooltip("%s", prop->description.c_str());
    }
  }

  ImGui::EndDisabled();
  ImGui::PopID();
}

void ui_prop(Context &C, const rna::PointerRNA &ptr, const char *identifier, const char *python_path)
{
  const rna::PropertyRNA *prop = ptr.type->find(identifier);
  if (!prop) {
    return;
  }
  /* A checkbox has its name after the box and nothing in the label column. */
  const bool check = prop->type == rna::PropType::Bool;
  ui_label(check ? "" : prop->name.c_str());
  ImGui::PushID(identifier);
  const int pushed = g_key_next.pending ? ui_key_tint_push(g_key_next.state) : 0;
  uint64_t dl = g_key_next.flash_layer;
  std::string dp = g_key_next.flash_path;
  /* Not keyed: a layer's own setting may still be driven, as any setting can be
   * (anim/drivers.cc says which). */
  if (!g_key_next.pending && ptr.type == &Layer::rna()) {
    dl = static_cast<const Layer *>(ptr.data)->id;
    dp = std::string("props.") + identifier;
  }
  const int driven = ui_driver_field_begin(C, dl, dp, -1);
  prop_field(C, ptr, prop, python_path, check ? prop->name.c_str() : nullptr);
  ui_driver_typed(C, dl, dp, -1);
  ui_driver_field_end(C, dl, dp, -1, driven);
  key_button_finish(pushed);
  ImGui::PopID();
}

void ui_prop_toggles(Context &C, const rna::PointerRNA &ptr, const std::vector<UiPropToggle> &toggles,
                     const char *python_path, const char *keyed)
{
  std::vector<std::pair<const UiPropToggle *, const rna::PropertyRNA *>> shown;
  for (const UiPropToggle &t : toggles) {
    const rna::PropertyRNA *prop = ptr.type->find(t.identifier);
    if (prop && prop->type == rna::PropType::Bool) {
      shown.push_back({&t, prop});
    }
  }
  if (shown.empty()) {
    return;
  }
  ui_label("");
  const float h = ImGui::GetFrameHeight();
  const int key_state = g_key_next.pending ? (g_key_next.state & 3) : 0;
  /* As wide together as the fields under them (Name's), the 1 pixel joins between them. */
  const float field_w = ImGui::GetContentRegionAvail().x - (g_key_next.pending ? ui_key_button_width() : 0.0f);
  const float each = std::max(h, std::floor((field_w - float(shown.size() - 1)) / float(shown.size())));
  for (size_t i = 0; i < shown.size(); i++) {
    const UiPropToggle &t = *shown[i].first;
    const rna::PropertyRNA *prop = shown[i].second;
    if (i > 0) {
      ImGui::SameLine(0.0f, 1.0f);
    }
    ImGui::PushID(t.identifier);
    ImGui::BeginDisabled(!prop->set);
    /* The keyed one green while animated, yellow keyed on this frame, as a keyed field's box. */
    int tinted = 0;
    if (keyed && key_state > 0 && std::string(keyed) == t.identifier) {
      const ImVec4 c = ImGui::ColorConvertU32ToFloat4(ui_col(key_state == 2 ? UiColor::FieldKeyed : UiColor::FieldAnimated));
      const ImVec4 lit =
          ImGui::ColorConvertU32ToFloat4(ui_col(key_state == 2 ? UiColor::FieldKeyedLit : UiColor::FieldAnimatedLit));
      ImGui::PushStyleColor(ImGuiCol_Button, c);
      ImGui::PushStyleColor(ImGuiCol_ButtonHovered, ImVec4(c.x * 1.15f, c.y * 1.15f, c.z * 1.15f, 1.0f));
      ImGui::PushStyleColor(ImGuiCol_ButtonActive, lit);
      tinted = 3;
    }
    uint64_t dl = 0;
    std::string dp;
    if (ptr.type == &Layer::rna()) {
      dl = static_cast<const Layer *>(ptr.data)->id;
      dp = std::string("props.") + t.identifier;
    }
    const int driven = dl ? ui_driver_field_begin(C, dl, dp, -1) : 0;
    bool value = std::get<bool>(prop->get(ptr.data));
    const int corners = shown.size() == 1          ? ImDrawFlags_RoundCornersAll
                        : i == 0                   ? ImDrawFlags_RoundCornersLeft
                        : i + 1 == shown.size()    ? ImDrawFlags_RoundCornersRight
                                                   : ImDrawFlags_RoundCornersNone;
    const float w = i + 1 == shown.size() ? std::max(h, field_w - (each + 1.0f) * float(i)) : each;
    if (ui_joined_button("##toggle", value ? t.icon_on : t.icon_off, ImVec2(w, h), corners, value) && prop->set) {
      value = !value;
      prop->set(ptr.data, value);
      if (C.undo && C.document) {
        C.undo->push("Change " + prop->name, *C.document);
      }
    }
    ui_dev_field(prop->identifier, std::string(python_path) + "." + prop->identifier);
    if (ImGui::IsItemHovered(ImGuiHoveredFlags_DelayNormal | ImGuiHoveredFlags_AllowWhenDisabled)) {
      const std::string state = prop->name + (value ? ": on" : ": off");
      if (preferences().python_tooltips) {
        ImGui::SetTooltip("%s\n%s\n\nPython: %s.%s", state.c_str(), prop->description.c_str(), python_path,
                          prop->identifier.c_str());
      }
      else {
        ImGui::SetTooltip("%s\n%s", state.c_str(), prop->description.c_str());
      }
    }
    if (dl) {
      ui_driver_field_end(C, dl, dp, -1, driven);
    }
    ImGui::PopStyleColor(tinted);
    ImGui::EndDisabled();
    ImGui::PopID();
  }
  key_button_finish(0);
}

void ui_prop_check(Context &C, const rna::PointerRNA &ptr, const char *identifier, const char *python_path,
                   const char *heading)
{
  const rna::PropertyRNA *prop = ptr.type->find(identifier);
  if (!prop || prop->type != rna::PropType::Bool) {
    return;
  }
  ui_label(heading);
  ImGui::PushID(identifier);
  ImGui::BeginDisabled(!prop->set);
  bool value = std::get<bool>(prop->get(ptr.data));
  if (ui_checkbox(prop->name.c_str(), &value) && prop->set) {
    prop->set(ptr.data, value);
    if (C.undo && C.document) {
      C.undo->push("Change " + prop->name, *C.document);
    }
  }
  ui_dev_field(prop->identifier, std::string(python_path) + "." + prop->identifier);
  if (ImGui::IsItemHovered(ImGuiHoveredFlags_DelayNormal | ImGuiHoveredFlags_AllowWhenDisabled)) {
    if (preferences().python_tooltips) {
      ImGui::SetTooltip("%s\n\nPython: %s.%s", prop->description.c_str(), python_path, prop->identifier.c_str());
    }
    else {
      ImGui::SetTooltip("%s", prop->description.c_str());
    }
  }
  ImGui::EndDisabled();
  ImGui::PopID();
}

void ui_prop_pair(Context &C, const rna::PointerRNA &ptr, const char *label, const char *first,
                  const char *first_prefix, const char *second, const char *second_prefix, const char *python_path,
                  const std::function<void()> &between)
{
  const rna::PropertyRNA *a = ptr.type->find(first);
  const rna::PropertyRNA *b = ptr.type->find(second);
  if (!a || !b) {
    return;
  }
  ui_label(label);
  ImGui::PushID(label);
  const bool keyed = g_key_next.pending;
  const int pushed = keyed ? ui_key_tint_push(g_key_next.state) : 0;
  /* Joined in an aligned row: only the outer corners round. */
  const float spacing = ui_space(UI_JOIN_GAP);
  const float middle = between ? ImGui::GetFrameHeight() + spacing : 0.0f;
  const float avail = ImGui::GetContentRegionAvail().x - (keyed ? ui_key_button_width() : 0.0f) - middle;
  const float w = (avail - spacing) * 0.5f;
  const uint64_t dl = g_key_next.flash_layer;
  const std::string dp = g_key_next.flash_path;
  /* Each of the pair is one part of the channel (a position's X and Y), driven on its own. */
  int driven = ui_driver_field_begin(C, dl, dp, 0);
  ImGui::SetNextItemWidth(w);
  ui_join_next(ImDrawFlags_RoundCornersLeft);
  prop_field(C, ptr, a, python_path, first_prefix);
  /* A field that doesn't join (not a number) leaves the corners for nothing after it. */
  ui_join_take();
  ui_driver_typed(C, dl, dp, 0);
  ui_driver_field_end(C, dl, dp, 0, driven);
  ImGui::SameLine(0.0f, spacing);
  if (between) {
    ui_join_next(ImDrawFlags_RoundCornersNone);
    between();
    ui_join_take();
    ImGui::SameLine(0.0f, spacing);
  }
  driven = ui_driver_field_begin(C, dl, dp, 1);
  ImGui::SetNextItemWidth(keyed ? w : -FLT_MIN);
  ui_join_next(ImDrawFlags_RoundCornersRight);
  prop_field(C, ptr, b, python_path, second_prefix);
  ui_join_take();
  ui_driver_typed(C, dl, dp, 1);
  ui_driver_field_end(C, dl, dp, 1, driven);
  key_button_finish(pushed);
  ImGui::PopID();
}

bool ui_color(Context &C, const char *label, float rgba[4], bool *r_finished, bool *r_revert, bool *r_pick,
              bool pick_active, bool alpha)
{
  ui_label(label);
  ImGui::PushID(label);
  bool finished = false;
  /* Swatch, hex, revert and eyedropper joined in one aligned row. */
  const float button_w = ImGui::GetFrameHeight() + ui_space(UI_JOIN_GAP);
  const float revert_w = (r_revert ? button_w : 0.0f) + (r_pick ? button_w : 0.0f);
  uint64_t dl = 0;
  std::string dp;
  ui_driver_next_take(&dl, &dp);
  const int driven = ui_driver_field_begin(C, dl, dp, -1);
  ui_join_next(r_revert || r_pick ? ImDrawFlags_RoundCornersLeft : ImDrawFlags_RoundCornersAll);
  const bool changed = ui_color_edit("##color", rgba, true, &finished, revert_w, 0.0f, alpha);
  ui_driver_field_end(C, dl, dp, -1, driven);
  /* The caller writes the colour, then pushes: a step pushed here would come before the change (and miss it). */
  if (r_finished) {
    *r_finished = finished;
  }
  if (r_revert) {
    ImGui::SameLine(0.0f, ui_space(UI_JOIN_GAP));
    ui_join_next(r_pick ? ImDrawFlags_RoundCornersNone : ImDrawFlags_RoundCornersRight);
    *r_revert = ui_revert_button("##revert", "Revert to the original's colour");
  }
  if (r_pick) {
    ImGui::SameLine(0.0f, ui_space(UI_JOIN_GAP));
    ui_join_next(ImDrawFlags_RoundCornersRight);
    *r_pick = ui_pick_button("##pick",
                             "Pick a colour from the screen (Alt: a shape's stored colour)",
                             pick_active || ui_color_eyedropper_running("##color"));
    if (*r_pick) {
      ui_color_eyedropper_start("##color");
    }
  }
  ImGui::PopID();
  return changed;
}

/* A report's icon: solid `ink` with its mark cut out in `cut` (the box's colour): a
 * rounded square with "i" (info), a triangle with "!" (warning, ICON_ERROR), a disc with an X (error,
 * ICON_CANCEL). */
static void report_icon(ImDrawList *dl, ImVec2 c, float size, ReportType type, ImU32 ink, ImU32 cut)
{
  const float r = size * 0.42f;
  if (type == ReportType::Warning) {
    dl->AddTriangleFilled(ImVec2(c.x, c.y - r * 1.05f), ImVec2(c.x + r * 1.15f, c.y + r * 0.9f),
                          ImVec2(c.x - r * 1.15f, c.y + r * 0.9f), ink);
    dl->AddLine(ImVec2(c.x, c.y - r * 0.4f), ImVec2(c.x, c.y + r * 0.25f), cut, 1.8f);
    dl->AddCircleFilled(ImVec2(c.x, c.y + r * 0.58f), 1.2f, cut);
    return;
  }
  if (type == ReportType::Error) {
    dl->AddCircleFilled(c, r, ink, 24);
    const float x = r * 0.45f;
    dl->AddLine(ImVec2(c.x - x, c.y - x), ImVec2(c.x + x, c.y + x), cut, 1.8f);
    dl->AddLine(ImVec2(c.x - x, c.y + x), ImVec2(c.x + x, c.y - x), cut, 1.8f);
    return;
  }
  dl->AddRectFilled(ImVec2(c.x - r, c.y - r), ImVec2(c.x + r, c.y + r), ink, r * 0.45f);
  dl->AddCircleFilled(ImVec2(c.x, c.y - r * 0.5f), 1.3f, cut);
  dl->AddLine(ImVec2(c.x, c.y - r * 0.15f), ImVec2(c.x, c.y + r * 0.6f), cut, 1.8f);
}

static std::vector<StatusHint> g_status_tool_hints, g_status_hints, g_status_hints_shown;

void ui_status_tool_hints_set(std::vector<StatusHint> hints)
{
  g_status_tool_hints = std::move(hints);
}

void ui_status_hint_add(const std::string &keys, const std::string &text)
{
  g_status_hints.push_back({keys, text});
}

const std::vector<StatusHint> &ui_status_hints_pending()
{
  return g_status_hints;
}

const std::vector<StatusHint> &ui_status_hints_shown()
{
  return g_status_hints_shown;
}

std::vector<std::pair<std::string, std::string>> ui_status_key_icons(const std::string &keys)
{
  /* The keys' icons: the mouse buttons and Shift, Enter and Tab their own pictures;
   * Ctrl, Alt, Esc and the like their names on a wide key, Space on the space bar, a letter or digit on a key. */
  static const std::map<std::string, std::string> own = {
      {"LMB", "mouse_lmb"},          {"RMB", "mouse_rmb"},           {"MMB", "mouse_mmb"},
      {"LMBDrag", "mouse_lmb_drag"}, {"RMBDrag", "mouse_rmb_drag"},  {"MMBDrag", "mouse_mmb_drag"},
      {"LMB2", "mouse_lmb_2x"},      {"Wheel", "mouse_mmb_scroll"}, {"Move", "mouse_move"},
      {"Shift", "key_shift"},        {"Enter", "key_return"},        {"Tab", "key_tab"}};
  std::vector<std::pair<std::string, std::string>> icons;
  size_t start = 0;
  while (start < keys.size()) {
    size_t end = keys.find(' ', start);
    if (end == std::string::npos) {
      end = keys.size();
    }
    const std::string key = keys.substr(start, end - start);
    start = end + 1;
    if (key.empty()) {
      continue;
    }
    if (const auto it = own.find(key); it != own.end()) {
      icons.emplace_back(it->second, "");
    }
    else if (key == "Space") {
      icons.emplace_back("key_empty3", key);
    }
    else {
      icons.emplace_back(key.size() == 1 ? "key_empty1" : "key_empty2", key);
    }
  }
  return icons;
}

/* Draws the key hints at `x` along the status bar (`top`, `h` tall), cut off at `right`: keys close together, a
 * mouse button's narrow picture taking back its empty right side, the text a little after them and a wider gap before
 * the next hint. Spacing and key text ported from Blender's `source/blender/editors/screen/area.cc`
 * (`ed_workspace_status_icon_item`) and `source/blender/editors/interface/interface_icons_event.cc`
 * (`icon_draw_rect_input_text`) (GPL-2.0-or-later). */
static void status_hints_draw(ImDrawList *dl, const std::vector<StatusHint> &hints, float x, float top, float h,
                              float right)
{
  const float icon_h = std::round(ui_space(16.0f));
  const float icon_y = std::round(top + (h - icon_h) * 0.5f);
  const ImU32 ink = ImGui::GetColorU32(ImGuiCol_Text);
  const float fs = ImGui::GetFontSize();
  dl->PushClipRect(ImVec2(x, top), ImVec2(right, top + h), true);
  for (const StatusHint &hint : hints) {
    for (const auto &[icon, text] : ui_status_key_icons(hint.keys)) {
      const float w = ui_icon_wide(dl, icon.c_str(), ImVec2(x, icon_y), icon_h, ink);
      if (!text.empty()) {
        /* The key's name inside its outline: a margin of 0.12 of its height,
         * the text as tall as the rest, smaller where it would be too wide. Font sizes here are line heights, an
         * em and a fifth. */
        const float margin = icon_h * 0.12f;
        float size = (icon_h - 2.0f * margin) * UI_FONT_SIZE / 11.0f;
        ImFont *font = ImGui::GetFont();
        float text_w = font->CalcTextSizeA(size, FLT_MAX, 0.0f, text.c_str()).x;
        if (text_w > w - 2.0f * margin) {
          size *= (w - 2.0f * margin) / text_w;
          text_w = font->CalcTextSizeA(size, FLT_MAX, 0.0f, text.c_str()).x;
        }
        dl->AddText(font, size, ImVec2(std::round(x + (w - text_w) * 0.5f), std::round(icon_y + (icon_h - size) * 0.5f)),
                    ink, text.c_str());
      }
      /* The narrow mice's empty right side is taken back, not the others'. */
      const bool narrow = icon == "mouse_lmb" || icon == "mouse_rmb" || icon == "mouse_mmb" || icon == "mouse_mmb_scroll";
      x += w + ui_space(narrow ? -4.0f : 1.0f);
    }
    if (!hint.text.empty()) {
      x += hint.keys.empty() ? 0.0f : ui_space(2.0f);
      dl->AddText(ImVec2(x, std::round(top + (h - fs) * 0.5f)), ink, hint.text.c_str());
      x += ImGui::CalcTextSize(hint.text.c_str()).x + ui_space(12.0f);
    }
  }
  dl->PopClipRect();
}

static std::vector<std::string> g_status_parts_shown;

const std::vector<std::string> &ui_status_parts_shown()
{
  return g_status_parts_shown;
}

void ui_status_bar_draw(Context &C, const char *version)
{
  /* A button and a margin tall, so the banner's boxes fit with room round them. */
  const float h = ImGui::GetFrameHeight() + 6.0f;
  ImGui::PushStyleColor(ImGuiCol_WindowBg, ui_col(UiColor::Popup));
  ImGui::PushStyleVar(ImGuiStyleVar_WindowPadding, ImVec2(6.0f, 0.0f));
  const bool open = ImGui::BeginViewportSideBar("##status_bar", ImGui::GetMainViewport(), ImGuiDir_Down, h,
                                                ImGuiWindowFlags_NoScrollbar | ImGuiWindowFlags_NoSavedSettings |
                                                    ImGuiWindowFlags_NoTitleBar | ImGuiWindowFlags_NoDocking);
  ImGui::PopStyleVar();
  ImGui::PopStyleColor();
  if (!open) {
    ImGui::End();
    return;
  }
  /* The reports banner: a new report flashes in, stays a while, then fades. */
  static uint64_t seen = 0;
  static double since = -100.0;
  const BannerReport &r = banner_report();
  const double now = ImGui::GetTime();
  if (r.serial != seen) {
    seen = r.serial;
    since = now;
  }
  const double age = now - since;
  const double stay = r.type == ReportType::Info && r.link.empty() ? 4.0 : 8.0, fade = 1.0;
  const float alpha = age < stay ? 1.0f : age < stay + fade ? float(1.0 - (age - stay) / fade) : 0.0f;
  const ImVec2 at = ImGui::GetCursorScreenPos();
  const float bar_right = at.x + ImGui::GetContentRegionAvail().x;
  ImDrawList *dl = ImGui::GetWindowDrawList();
  /* Where the banner ends: the statistics keep to the right of it. */
  float banner_right = at.x;
  float banner_left = bar_right;
  if (r.serial != 0 && alpha > 0.0f) {
    std::string text = r.message;
    if (!r.title.empty()) {
      text = r.hint.empty() ? r.message : r.hint;
    }
    ImFont *bold = theme_font_bold();
    const float fs = ImGui::GetFontSize();
    const float title_w = r.title.empty() ? 0.0f : bold->CalcTextSizeA(fs, FLT_MAX, 0.0f, (r.title + "  ").c_str()).x;
    /* The banner: a box in the report's colour holding its icon, joined to a box of the same
     * colour, faint, holding the message; in the middle of the status bar, at most 800 wide. */
    const float unit = h, icon_w = unit + 6.0f;
    const float text_w = std::min(title_w + ImGui::CalcTextSize(text.c_str()).x, 800.0f);
    /* The report's own link (an import's Undo), else an error's to Report a Bug: where it went wrong is where it's
     * reported. */
    const bool own_link = !r.link.empty();
    const std::string link_text = own_link ? r.link : std::string("Report a Bug");
    const char *link = link_text.c_str();
    const float link_w = own_link || r.type == ReportType::Error ? ImGui::CalcTextSize(link).x + unit * 0.9f : 0.0f;
    const float box_w = icon_w + text_w + link_w + unit * 0.75f;
    const float left = at.x + std::max(0.0f, (ImGui::GetContentRegionAvail().x - box_w) * 0.5f);
    const ImVec2 min(left, at.y + 2.0f), max(left + box_w, at.y + h - 2.0f);
    banner_right = max.x;
    banner_left = min.x;
    const auto a = [&](int v) { return int(float(v) * alpha); };
    /* The colours: the icon's box in the report's colour, the message's the same at a quarter
     * over the bar, a grey outline round both; a new report brightens the icon's box briefly. */
    const uint32_t kind = ui_rgb(r.type == ReportType::Error     ? UiColor::ReportError
                                 : r.type == ReportType::Warning ? UiColor::ReportWarning
                                                                 : UiColor::ReportInfo);
    const int c[3] = {int((kind >> 16) & 0xff), int((kind >> 8) & 0xff), int(kind & 0xff)};
    const int brighten = age < 0.6 ? int(32.0 * (1.0 - age / 0.6)) : 0;
    const auto lit = [&](int v) { return std::min(255, v + brighten); };
    const auto quarter = [&](int v) { return 0x18 + (v - 0x18) / 4; };
    const ImU32 icon_bg = IM_COL32(lit(c[0]), lit(c[1]), lit(c[2]), a(255));
    const ImU32 text_bg = IM_COL32(quarter(c[0]), quarter(c[1]), quarter(c[2]), a(255));
    const ImU32 ink = ui_col(UiColor::ReportInk, a(255));
    const ImU32 text_col = ui_col(UiColor::ReportText, a(255));
    const float round = (max.y - min.y) * 0.2f;
    const float split = min.x + icon_w;
    dl->AddRectFilled(min, ImVec2(split, max.y), icon_bg, round, ImDrawFlags_RoundCornersLeft);
    dl->AddRectFilled(ImVec2(split, min.y), max, text_bg, round, ImDrawFlags_RoundCornersRight);
    dl->AddRect(min, max, ui_col(UiColor::BoxOutline, a(255)), round, 0, 1.0f);
    report_icon(dl, ImVec2(min.x + icon_w * 0.5f, (min.y + max.y) * 0.5f), fs, r.type, ink, icon_bg);
    float x = split + unit * 0.35f;
    const float y = (min.y + max.y - fs) * 0.5f;
    if (!r.title.empty()) {
      dl->AddText(bold, fs, ImVec2(x, y), text_col, r.title.c_str());
      x += title_w;
    }
    dl->PushClipRect(ImVec2(x, min.y), ImVec2(max.x - link_w - unit * 0.3f, max.y), true);
    dl->AddText(ImVec2(x, y), text_col, text.c_str());
    dl->PopClipRect();
    const ImVec2 link_min(max.x - link_w, min.y);
    ImGui::SetCursorScreenPos(min);
    if (ImGui::InvisibleButton("##report_banner", ImVec2(box_w - link_w, max.y - min.y))) {
      ui_dropdown_open("##recent_reports");
    }
    const bool banner_hovered = ImGui::IsItemHovered();
    if (link_w > 0.0f) {
      /* Underlined, more so under the pointer; a thin line between it and the message. */
      ImGui::SetCursorScreenPos(link_min);
      const bool clicked = ImGui::InvisibleButton("##report_banner_bug", ImVec2(link_w, max.y - min.y));
      const bool over = ImGui::IsItemHovered();
      dl->AddLine(ImVec2(link_min.x, min.y + 4.0f), ImVec2(link_min.x, max.y - 4.0f), ui_col(UiColor::ReportText, a(64)));
      const float lx = link_min.x + unit * 0.4f;
      dl->AddText(ImVec2(lx, y), text_col, link);
      const float under = std::round(y + fs + 1.0f);
      dl->AddLine(ImVec2(lx, under), ImVec2(lx + ImGui::CalcTextSize(link).x, under),
                  ui_col(UiColor::ReportText, a(over ? 255 : 110)), 1.0f);
      if (over) {
        since = std::max(since, now - stay + 0.5);
        if (!own_link) {
          ImGui::SetTooltip("Report this error");
        }
      }
      if (clicked) {
        const std::string idname = own_link ? r.link_operator : std::string("wm.report_bug");
        operator_call(C, idname.c_str());
      }
    }
    if (banner_hovered) {
      /* All of it, and it stays while looked at. */
      since = std::max(since, now - stay + 0.5);
      ImGui::SetTooltip("%s%s%s\n\nClick: recent reports", r.title.empty() ? "" : (r.title + "\n").c_str(),
                        r.message.c_str(), r.hint.empty() ? "" : ("\n" + r.hint).c_str());
    }
  }
  /* At the right: "Head_fr  |  Points 12/529  |  ...", the separators fainter. */
  Preferences &prefs = preferences();
  const Statistics stats = document_statistics(C);
  std::vector<std::string> parts = statistics_parts(stats, prefs.status_statistics, prefs.status_frame, nullptr);
  /* Preferences' Developer > Frame Time: how long a frame of the app takes, eased so it can be read. */
  if (prefs.show_frame_time) {
    static float frame_ms = 0.0f;
    const float now_ms = ImGui::GetIO().DeltaTime * 1000.0f;
    frame_ms = frame_ms <= 0.0f ? now_ms : frame_ms + (now_ms - frame_ms) * 0.1f;
    char text[32];
    std::snprintf(text, sizeof(text), "%.1f ms", frame_ms);
    parts.push_back(text);
  }
  /* The version always, last: in the corner whatever else shows. */
  parts.push_back(version);
  g_status_parts_shown = parts;
  float stats_left = bar_right;
  if (!parts.empty()) {
    const char *separator = STATISTICS_SEPARATOR;
    const float separator_w = ImGui::CalcTextSize(separator).x;
    float width = 0.0f;
    for (size_t i = 0; i < parts.size(); i++) {
      width += ImGui::CalcTextSize(parts[i].c_str()).x + (i > 0 ? separator_w : 0.0f);
    }
    const float right = bar_right - 4.0f;
    float x = right - width;
    stats_left = x;
    const float y = at.y + (h - ImGui::GetFontSize()) * 0.5f;
    /* Too long to fit beside the banner: cut off on the left. */
    dl->PushClipRect(ImVec2(std::max(at.x, banner_right + 12.0f), at.y), ImVec2(bar_right, at.y + h), true);
    for (size_t i = 0; i < parts.size(); i++) {
      if (i > 0) {
        dl->AddText(ImVec2(x, y), ui_col(UiColor::TextPathGap), separator);
        x += separator_w;
      }
      dl->AddText(ImVec2(x, y), ui_col(UiColor::TextPath), parts[i].c_str());
      x += ImGui::CalcTextSize(parts[i].c_str()).x;
    }
    dl->PopClipRect();
  }
  /* At the left: what the mouse does, cut off short of the rest. Set by the viewport, which draws
   * after this: a frame late, and gone with it. */
  /* Something going on (an eyedropper) shows its keys in place of the tool's. */
  g_status_hints_shown = std::move(g_status_hints.empty() ? g_status_tool_hints : g_status_hints);
  g_status_hints.clear();
  g_status_tool_hints.clear();
  status_hints_draw(dl, g_status_hints_shown, at.x + 4.0f, at.y, h, std::min(banner_left, stats_left) - 12.0f);
  /* Right-click: what shows at the right (the status bar menu), kept in the preferences. */
  if (ImGui::BeginPopupContextWindow("##status_bar_menu", ImGuiPopupFlags_MouseButtonRight)) {
    bool changed = false;
    changed |= ImGui::MenuItem("Statistics", nullptr, &prefs.status_statistics);
    if (ImGui::IsItemHovered(ImGuiHoveredFlags_DelayNormal)) {
      ImGui::SetTooltip("What is being edited and how much of it is selected");
    }
    changed |= ImGui::MenuItem("Frame", nullptr, &prefs.status_frame);
    if (ImGui::IsItemHovered(ImGuiHoveredFlags_DelayNormal)) {
      ImGui::SetTooltip("The current frame and the last frame of the range");
    }
    if (changed) {
      preferences_save();
    }
    ImGui::EndPopup();
  }
  /* The recent reports, newest first, as the Info editor lists them. */
  if (ImGui::BeginPopup("##recent_reports")) {
    int shown = 0;
    const std::vector<Report> &all = reports();
    for (auto it = all.rbegin(); it != all.rend() && shown < 15; ++it) {
      if (it->type == ReportType::Operator) {
        continue;
      }
      const ImVec4 col = ImGui::ColorConvertU32ToFloat4(ui_col(it->type == ReportType::Error     ? UiColor::MeaningErrorText
                                                               : it->type == ReportType::Warning ? UiColor::MeaningWarningText
                                                                                                 : UiColor::Text));
      ImGui::TextColored(col, "%s", it->message.c_str());
      shown++;
    }
    if (shown == 0) {
      ImGui::TextDisabled("No reports yet");
    }
    ImGui::EndPopup();
  }
  ImGui::End();
}

float ui_revert_button_space()
{
  return ImGui::GetFrameHeight() + ImGui::GetStyle().ItemInnerSpacing.x;
}

bool ui_revert_button(const char *id, const char *tooltip)
{
  const float h = ImGui::GetFrameHeight();
  const ImVec2 at = ImGui::GetCursorScreenPos();
  const bool clicked = ui_button(id, h, h);
  if (tooltip && ImGui::IsItemHovered(ImGuiHoveredFlags_DelayNormal)) {
    ImGui::SetTooltip("%s", tooltip);
  }
  /* A curved arrow turning back. */
  ImDrawList *dl = ImGui::GetWindowDrawList();
  const ImVec2 c(at.x + h * 0.5f, at.y + h * 0.5f);
  const float r = h * 0.26f;
  const ImU32 col = ui_col(UiColor::Text);
  dl->PathArcTo(c, r, -0.4f * 3.14159265f, 1.2f * 3.14159265f, 14);
  dl->PathStroke(col, 0, 1.5f);
  /* The arrowhead at the arc's start, pointing back. */
  const ImVec2 tip(c.x + r * 0.809f, c.y - r * 0.588f);
  dl->AddTriangleFilled(ImVec2(tip.x - r * 0.55f, tip.y - r * 0.15f), ImVec2(tip.x + r * 0.35f, tip.y - r * 0.55f),
                        ImVec2(tip.x + r * 0.2f, tip.y + r * 0.45f), col);
  return clicked;
}

/* --- Colour picker and eyedropper ------------------------------------------------------------- */

namespace {

struct Eyedropper {
  bool active = false;
  /* The colour edit that started it; its result waits for that widget to draw again. */
  ImGuiID owner = 0;
  bool sample_pending = false;
  ImVec2 sample_pos;
  bool has_result = false;
  float rgb[3] = {0, 0, 0};
  /* The result is a shape's colour as stored (Alt): its alpha taken too, in `alpha`. */
  bool alpha_taken = false;
  float alpha = 1.0f;
  /* Picking over the whole screen (any window), not just this one (editors/screen_eyedropper.hh). */
  bool screen = false;
  /* Where the cursor is in this window and whether Alt is held (from the frame before, for the viewports), and the pixel
   * under it. */
  bool in_window = false, alt = false;
  ImVec2 cursor;
  float pixel[3] = {0, 0, 0};
  /* What a viewport found under the cursor with Alt held, this frame (ui_color_eyedropper_shape): a shape's colour, or
   * why there's none. */
  int shape_frame = -10;
  bool shape_found = false;
  Color shape_color;
  std::string shape_label;
  /* What a click would take now, shown in the row's swatch and the cue. */
  bool preview = false, preview_alpha = false;
  float preview_rgba[4] = {0, 0, 0, 1};
  std::string cue;
};
Eyedropper g_eyedropper;
/* The last ui_color_edit's change came from the eyedropper. */
bool g_color_edit_eyedropped = false;
/* Whether an edit began there, and whether its change gave back the colour that began with. */
bool g_color_edit_began = false, g_color_edit_given_back = false, g_color_edit_alpha_only = false;

void eyedropper_start(ImGuiID owner)
{
  g_eyedropper = {};
  g_eyedropper.active = true;
  g_eyedropper.owner = owner;
  /* A private copy (tests: oa_remote's private_env) picks inside its own window: the screen-wide cover would take the
   * focus and every click from the user working beside it. */
#pragma warning(suppress : 4996)
  static const bool private_window = std::getenv("OANIM_PRIVATE_WINDOW") != nullptr;
  g_eyedropper.screen = !private_window && screen_eyedropper_begin();
}

/* The eyedropper's owner for the ui_color_edit of `color_id` drawn in this ID scope. */
ImGuiID eyedropper_owner(const char *color_id)
{
  ImGui::PushID(color_id);
  const ImGuiID owner = ImGui::GetID("##eyedropper");
  ImGui::PopID();
  return owner;
}

/* The eyedropper (scripts/icons/eyedropper.svg) centred on `c`; `s` is about a third of its size, as
 * the callers' button heights give it. A few lines stand in when the icon file is missing. */
void eyedropper_icon(ImDrawList *dl, ImVec2 c, float s, ImU32 col)
{
  if (ui_icon_centered(dl, "eyedropper", c, std::round(s * 2.35f), col)) {
    return;
  }
  const ImVec2 tip(c.x - s * 0.7f, c.y + s * 0.7f), bulb(c.x + s * 0.45f, c.y - s * 0.45f);
  dl->AddLine(tip, bulb, col, std::max(1.5f, s * 0.22f));
  dl->AddCircleFilled(ImVec2(bulb.x + s * 0.2f, bulb.y - s * 0.2f), s * 0.32f, col);
  dl->AddLine(ImVec2(bulb.x - s * 0.35f, bulb.y - s * 0.35f), ImVec2(bulb.x + s * 0.35f, bulb.y + s * 0.35f), col,
              std::max(1.5f, s * 0.2f));
}

}  // namespace

/* Popups said to be menus (by window). */
static std::set<ImGuiID> g_plain_menus;

void ui_popup_is_menu()
{
  g_plain_menus.insert(ImGui::GetCurrentWindow()->ID);
}

bool ui_menu_open()
{
  if (!GImGui) {
    return false;
  }
  for (const ImGuiPopupData &popup : GImGui->OpenPopupStack) {
    const ImGuiWindow *w = popup.Window;
    /* (A popup with rows of a menu has widths for their columns.) */
    if (w && w->WasActive && (w->DC.MenuColumns.TotalWidth > 0 || std::strncmp(w->Name, "##Combo_", 8) == 0 ||
                              g_plain_menus.contains(w->ID)))
    {
      return true;
    }
  }
  return false;
}

/* The frame a field of the panel was last typed in. */
static int g_action_panel_typed = -1;
static std::vector<ImVec4> g_action_panel_fields;

std::vector<ImVec4> ui_action_panel_fields()
{
  return g_action_panel_fields;
}

bool ui_action_panel_typing()
{
  return GImGui && GImGui->ActiveId != 0 && GImGui->IO.WantTextInput && g_action_panel_typed >= ImGui::GetFrameCount() - 1;
}

/* The ViewportActionPanel, Adjust Last Operation: the last operator run in an editor `area`,
 * while it can be adjusted, floats in the bottom-left corner, folded to its name at first; open,
 * its options show under it (labels on the left, values on the right), and changing one runs it
 * again with it. Open or folded stays as last left. Colours and sizes: the menu background
 * (#181818, outlined #242424), fields #282828 outlined #3D3D3D. */
void ui_action_panel_draw(Context &C, const char *area, const char *fold_key, ImVec2 origin, ImVec2 size, float left)
{
  const LastOperation *last = operator_last_redo(C);
  /* F9 folds or opens the panel of the editor the last operation was done in. */
  if (C.wm->action_panel_toggle_request && (!last || last->area == area)) {
    ui_fold_record(fold_key, false, !ui_fold_state(fold_key, false));
    C.wm->action_panel_toggle_request = false;
    /* Folding it is kept with the project, but leaves what it adjusts adjustable. */
    if (last) {
      operator_last_redo_keep(C);
    }
  }
  const bool panel_open = ui_fold_state(fold_key, false);
  if (!last || last->area != area) {
    return;
  }
  const OperatorType *ot = operators().find(last->idname);
  if (!ot) {
    return;
  }
  std::vector<const OpProperty *> shown_props;
  for (const OpProperty &prop : ot->props) {
    if (!prop.visible || prop.visible(last->args)) {
      shown_props.push_back(&prop);
    }
  }
  if (shown_props.empty()) {
    return;
  }
  const float unit = ImGui::GetFrameHeight();
  const float fs = ImGui::GetFontSize();
  const float pad = 6.0f, gap = 3.0f;
  const float header_h = unit + 4.0f;
  const float folded_w = std::max(unit * 7.5f, ImGui::CalcTextSize(ot->name.c_str()).x + unit * 2.5f);
  /* Wide enough that an expanded choice's buttons each show their whole name (values take 60% less 6). */
  float open_w = unit * 14.0f;
  for (const OpProperty *prop : shown_props) {
    if (prop->kind == OpProperty::Kind::Enum && prop->expand && !prop->items.empty()) {
      float widest = 0.0f;
      for (const auto &item : prop->items) {
        widest = std::max(widest, ImGui::CalcTextSize(item.second.c_str()).x);
      }
      const float buttons = float(prop->items.size()) * (widest + ImGui::GetStyle().FramePadding.x * 2.0f + 4.0f) +
                            float(prop->items.size() - 1);
      open_w = std::max(open_w, (buttons + 6.0f) / 0.6f + pad * 2.0f);
    }
  }
  const float w = panel_open ? std::max(folded_w, open_w) : folded_w;
  const size_t rows = shown_props.size() + (last->note.empty() ? 0 : 1);
  const float body_h = panel_open ? float(rows) * (unit + gap) - gap + pad * 2.0f : 0.0f;
  const ImVec2 min(origin.x + left, origin.y + size.y - header_h - body_h - 8.0f);
  const ImVec2 max(min.x + w, min.y + header_h + body_h);
  if (min.y < origin.y + unit * 2.0f || max.x > origin.x + size.x) {
    return;
  }
  ImDrawList *dl = ImGui::GetWindowDrawList();
  const float round = 4.0f;
  dl->AddRectFilled(min, max, ui_col(UiColor::Popup), round);
  dl->AddRect(min, max, ui_col(UiColor::BoxOutlineDark), round, 0, 1.0f);
  /* The panel takes the clicks over it, not the viewport beneath. */
  ImGui::SetCursorScreenPos(min);
  ImGui::SetNextItemAllowOverlap();
  ImGui::InvisibleButton("##action_panel", max - min);

  /* The header: open arrow and the operator's name; clicking anywhere on it folds or opens. */
  ImGui::SetCursorScreenPos(min);
  ImGui::SetNextItemAllowOverlap();
  if (ImGui::InvisibleButton("##action_panel_header", ImVec2(w, header_h))) {
    /* Shown the new way from the next frame. */
    ui_fold_record(fold_key, false, !panel_open);
    operator_last_redo_keep(C);
  }
  const ImU32 text = ui_col(UiColor::ActionPanelText);
  /* Chevrons: > folded, v open. */
  const ImVec2 arrow(min.x + pad + fs * 0.45f, min.y + header_h * 0.5f);
  const float s = fs * 0.22f;
  if (panel_open) {
    const ImVec2 v[3] = {arrow + ImVec2(-s, -s * 0.5f), arrow + ImVec2(0, s * 0.5f), arrow + ImVec2(s, -s * 0.5f)};
    dl->AddPolyline(v, 3, text, 0, 1.5f);
  }
  else {
    const ImVec2 v[3] = {arrow + ImVec2(-s * 0.5f, -s), arrow + ImVec2(s * 0.5f, 0), arrow + ImVec2(-s * 0.5f, s)};
    dl->AddPolyline(v, 3, text, 0, 1.5f);
  }
  dl->AddText(ImVec2(min.x + pad + fs * 1.25f, min.y + (header_h - fs) * 0.5f), text, ot->name.c_str());
  if (!panel_open) {
    return;
  }

  /* The options, labels split off to the left. */
  ImGui::PushStyleColor(ImGuiCol_FrameBg, ui_col(UiColor::FieldDark));
  ImGui::PushStyleColor(ImGuiCol_FrameBgHovered, ui_col(UiColor::FieldDarkHover));
  ImGui::PushStyleColor(ImGuiCol_FrameBgActive, ui_col(UiColor::FieldDarkPressed));
  ImGui::PushStyleColor(ImGuiCol_Button, ui_col(UiColor::FieldDark));
  ImGui::PushStyleColor(ImGuiCol_ButtonHovered, ui_col(UiColor::FieldDarkHover));
  ImGui::PushStyleColor(ImGuiCol_Border, ui_col(UiColor::BoxOutline));
  ImGui::PushStyleColor(ImGuiCol_PopupBg, ui_col(UiColor::Popup));
  ImGui::PushStyleVar(ImGuiStyleVar_FrameBorderSize, 1.0f);
  ImGui::PushStyleVar(ImGuiStyleVar_FrameRounding, round);
  const float inner = w - pad * 2.0f;
  const float label_w = inner * 0.4f;
  const float value_x = min.x + pad + label_w + 6.0f;
  const float value_w = max.x - pad - value_x;
  float y = min.y + header_h + pad - 2.0f;
  OpArgs args = last->args;
  bool changed = false;
  g_action_panel_fields.clear();
  for (const OpProperty *shown_prop : shown_props) {
    g_action_panel_fields.push_back(ImVec4(value_x, y, value_x + value_w, y + unit));
    const OpProperty &prop = *shown_prop;
    ImGui::PushID(prop.name.c_str());
    const bool enabled = (!prop.enabled || prop.enabled(C)) && (!prop.active || prop.active(args));
    ImGui::BeginDisabled(!enabled);
    const std::string value = args[prop.name];
    if (prop.kind != OpProperty::Kind::Bool) {
      const float tw = ImGui::CalcTextSize(prop.label.c_str()).x;
      dl->AddText(ImVec2(value_x - 6.0f - tw, y + (unit - fs) * 0.5f), text, prop.label.c_str());
    }
    ImGui::SetCursorScreenPos(ImVec2(value_x, y));
    if (prop.kind == OpProperty::Kind::Enum && prop.expand) {
      /* Side by side, the one picked lit (an expanded enum). */
      const float button_gap = 1.0f;
      const float bw = (value_w - button_gap * float(prop.items.size() - 1)) / float(prop.items.size());
      for (size_t k = 0; k < prop.items.size(); k++) {
        const auto &[id, label] = prop.items[k];
        if (k > 0) {
          ImGui::SameLine(0.0f, button_gap);
        }
        const bool lit = id == value;
        if (lit) {
          ImGui::PushStyleColor(ImGuiCol_Button, ui_col(UiColor::AccentButtonsFill));
          ImGui::PushStyleColor(ImGuiCol_ButtonHovered, ui_col(UiColor::AccentFillHover));
        }
        ImGui::PushID(int(k));
        if (ImGui::Button(label.c_str(), ImVec2(bw, unit)) && !lit) {
          args[prop.name] = id;
          changed = true;
        }
        if (ImGui::IsItemHovered(ImGuiHoveredFlags_DelayNormal | ImGuiHoveredFlags_AllowWhenDisabled)) {
          ImGui::SetTooltip("%s", k < prop.item_descriptions.size() ? prop.item_descriptions[k].c_str()
                                                                    : prop.description.c_str());
        }
        ImGui::PopID();
        if (lit) {
          ImGui::PopStyleColor(2);
        }
      }
    }
    else if (prop.kind == OpProperty::Kind::Enum) {
      std::string shown = value;
      for (const auto &[id, label] : prop.items) {
        if (id == value) {
          shown = label;
        }
      }
      ImGui::SetNextItemWidth(value_w);
      const bool open = ImGui::BeginCombo("##value", shown.c_str(), ImGuiComboFlags_NoArrowButton);
      {
        /* A dropdown chevron, at the right end of the field. */
        const ImVec2 b = ImGui::GetItemRectMax(), a = ImGui::GetItemRectMin();
        const ImVec2 c(b.x - unit * 0.5f, (a.y + b.y) * 0.5f);
        const float k = fs * 0.2f;
        const ImVec2 v[3] = {c + ImVec2(-k, -k * 0.5f), c + ImVec2(0, k * 0.5f), c + ImVec2(k, -k * 0.5f)};
        dl->AddPolyline(v, 3, text, 0, 1.5f);
      }
      if (open) {
        for (const auto &[id, label] : prop.items) {
          if (ImGui::Selectable(label.c_str(), id == value) && id != value) {
            args[prop.name] = id;
            changed = true;
          }
        }
        ImGui::EndCombo();
      }
    }
    else if (prop.kind == OpProperty::Kind::Float) {
      float v = std::strtof(value.c_str(), nullptr);
      ImGui::SetNextItemWidth(value_w);
      /* Backspace puts back the option's default. */
      NumberField field;
      field.soft_min = prop.min;
      field.soft_max = prop.max;
      float hard_min = UI_LIMIT_AUTO, hard_max = UI_LIMIT_AUTO;
      ui_number_hard_limits(prop.min, prop.max, "%.3f", &hard_min, &hard_max);
      field.hard_min = hard_min;
      field.hard_max = hard_max;
      field.factor = prop.min == 0.0f && prop.max == 1.0f;
      field.speed = prop.step;
      field.step = double(prop.step) * 10.0;
      field.default_value = prop.fallback.empty() ? std::numeric_limits<double>::quiet_NaN() : std::atof(prop.fallback.c_str());
      double d = v;
      if (ui_number("##value", &d, field)) {
        v = float(d);
        char buf[32];
        std::snprintf(buf, sizeof(buf), "%g", v);
        args[prop.name] = buf;
        changed = true;
      }
    }
    else if (prop.kind == OpProperty::Kind::Int) {
      int v = std::atoi(value.c_str());
      ImGui::SetNextItemWidth(value_w);
      NumberField field;
      field.is_int = true;
      field.soft_min = prop.min;
      field.soft_max = prop.max;
      float hard_min = UI_LIMIT_AUTO, hard_max = UI_LIMIT_AUTO;
      ui_number_hard_limits(prop.min, prop.max, "%d", &hard_min, &hard_max);
      field.hard_min = hard_min;
      field.hard_max = hard_max;
      field.format = "%d";
      field.default_value = prop.fallback.empty() ? std::numeric_limits<double>::quiet_NaN() : std::atof(prop.fallback.c_str());
      double d = v;
      if (ui_number("##value", &d, field)) {
        v = int(std::lround(d));
        args[prop.name] = std::to_string(v);
        changed = true;
      }
    }
    else if (prop.kind == OpProperty::Kind::String) {
      /* Typed into a copy kept while the field is in use; run again once it is entered. */
      static std::string typing;
      static ImGuiID typing_id = 0;
      const ImGuiID id = ImGui::GetID("##value");
      if (ImGui::GetActiveID() != id || typing_id != id) {
        typing = value;
      }
      ImGui::SetNextItemWidth(value_w);
      ui_input_text("##value", &typing);
      if (ImGui::IsItemActive()) {
        typing_id = id;
      }
      if (ImGui::IsItemDeactivatedAfterEdit() && typing != value) {
        args[prop.name] = typing;
        changed = true;
      }
    }
    else {
      bool on = value == "1" || value == "true" || value == "True";
      if (ui_checkbox(prop.label.c_str(), &on)) {
        args[prop.name] = on ? "1" : "0";
        changed = true;
      }
    }
    if (ImGui::IsItemActive() && ImGui::GetIO().WantTextInput) {
      g_action_panel_typed = ImGui::GetFrameCount();
    }
    ImGui::EndDisabled();
    if (!prop.description.empty() &&
        ImGui::IsItemHovered(ImGuiHoveredFlags_DelayNormal | ImGuiHoveredFlags_AllowWhenDisabled))
    {
      const std::string tip = enabled || prop.disabled_why.empty() ? prop.description
                                                                   : prop.description + "\n" + prop.disabled_why;
      ImGui::SetTooltip("%s", tip.c_str());
    }
    ImGui::PopID();
    y += unit + gap;
  }
  ImGui::PopStyleVar(2);
  ImGui::PopStyleColor(7);
  /* What the run did, under its options. */
  if (!last->note.empty()) {
    dl->AddText(ImVec2(value_x, y + (unit - fs) * 0.5f), ui_col(UiColor::TextNote), last->note.c_str());
  }
  if (changed) {
    operator_redo_last(C, args);
  }
}

bool ui_color_edit(const char *id, float rgba[4], bool hex, bool *r_finished, float right_space, float swatch_width,
                   bool alpha)
{
  ImGui::PushID(id);
  const ImGuiID owner = ImGui::GetID("##eyedropper");
  bool changed = false, finished = false;
  g_color_edit_eyedropped = g_color_edit_began = g_color_edit_given_back = g_color_edit_alpha_only = false;
  /* A colour the eyedropper picked for this widget: a pixel's RGB, keeping the alpha; a shape's colour
   * (Alt) as it is stored, alpha too. */
  if (g_eyedropper.has_result && g_eyedropper.owner == owner) {
    rgba[0] = g_eyedropper.rgb[0];
    rgba[1] = g_eyedropper.rgb[1];
    rgba[2] = g_eyedropper.rgb[2];
    if (g_eyedropper.alpha_taken) {
      rgba[3] = g_eyedropper.alpha;
    }
    g_eyedropper.has_result = false;
    changed = finished = true;
    g_color_edit_eyedropped = true;
  }
  /* While the eyedropper runs for it, the swatch shows what a click would take. */
  float shown[4] = {rgba[0], rgba[1], rgba[2], rgba[3]};
  if (g_eyedropper.active && g_eyedropper.owner == owner && g_eyedropper.preview) {
    std::copy(g_eyedropper.preview_rgba, g_eyedropper.preview_rgba + (g_eyedropper.preview_alpha ? 4 : 3), shown);
  }

  const float h = ImGui::GetFrameHeight();
  /* The swatch and the hex field are joined (and to whatever ui_join_next joined the whole to). */
  const int join = ui_join_take();
  {
    /* Drawn here rather than by ColorButton, which rounds every corner: half of it shows the alpha over a
     * checkerboard, as AlphaPreviewHalf does. */
    const ImVec2 at = ImGui::GetCursorScreenPos();
    const ImVec2 size(swatch_width > 0.0f ? swatch_width : h * 1.6f, h);
    if (ImGui::InvisibleButton("##swatch", size)) {
      color_picker_open("##picker", rgba, alpha);
      g_color_edit_began = true;
    }
    color_picker_place_add(std::string("swatch:") + id, at, at + size);
    const int corners = hex ? ui_corners_and(join, ImDrawFlags_RoundCornersLeft) : join;
    const float rounding = ImGui::GetStyle().FrameRounding;
    ImDrawList *sdl = ImGui::GetWindowDrawList();
    const ImU32 opaque = ImGui::ColorConvertFloat4ToU32(ImVec4(shown[0], shown[1], shown[2], 1.0f));
    const ImU32 clear = ImGui::ColorConvertFloat4ToU32(ImVec4(shown[0], shown[1], shown[2], shown[3]));
    if (shown[3] < 1.0f) {
      const float mid = std::floor(at.x + size.x * 0.5f);
      sdl->AddRectFilled(at, ImVec2(mid, at.y + size.y), opaque, rounding,
                         ui_corners_and(corners, ImDrawFlags_RoundCornersLeft));
      ImGui::RenderColorRectWithAlphaCheckerboard(sdl, ImVec2(mid, at.y), at + size, clear, size.y / 2.7f,
                                                  ImVec2(0.0f, 0.0f), rounding,
                                                  ui_corners_and(corners, ImDrawFlags_RoundCornersRight));
    }
    else {
      sdl->AddRectFilled(at, at + size, opaque, rounding, corners);
    }
  }
  if (hex) {
    ImGui::SameLine(0.0f, ui_space(UI_JOIN_GAP));
    ImGui::SetNextItemWidth(right_space > 0.0f ? -right_space : -FLT_MIN);
    ui_join_next(ui_corners_and(join, ImDrawFlags_RoundCornersRight));
    /* The colour as the typing began: a code holds it only to a 255th, so Esc puts back what it was. */
    static struct {
      ImGuiID id = 0;
      float rgba[4];
      bool edited = false;
    } typing;
    const float before[4] = {rgba[0], rgba[1], rgba[2], rgba[3]};
    const bool typed = ui_field_dark("##hex", [&] {
      return ImGui::ColorEdit4("##hex", rgba,
                               ImGuiColorEditFlags_DisplayHex | ImGuiColorEditFlags_NoSmallPreview |
                                   ImGuiColorEditFlags_NoPicker | ImGuiColorEditFlags_NoOptions |
                                   ImGuiColorEditFlags_NoLabel | ImGuiColorEditFlags_AlphaBar);
    });
    changed |= typed;
    if (ImGui::IsItemActivated()) {
      typing.edited = false;
      typing.id = owner;
      g_color_edit_began = true;
      std::copy(before, before + 4, typing.rgba);
    }
    typing.edited |= typed && typing.id == owner;
    if (ImGui::IsItemDeactivated() && typing.id == owner && ImGui::IsKeyPressed(ImGuiKey_Escape, false)) {
      /* (The field may have put its own code back already, which is all of some colours, or the code typed be the one it
       * had: what else an edit sets is still to be put back.) */
      changed |= typing.edited || !std::equal(typing.rgba, typing.rgba + 4, rgba);
      g_color_edit_given_back = true;
      std::copy(typing.rgba, typing.rgba + 4, rgba);
    }
    else {
      finished |= ImGui::IsItemDeactivatedAfterEdit();
    }
  }

  const ColorPickerResult picked = color_picker_draw("##picker", rgba, alpha);
  if (picked.eyedropper) {
    eyedropper_start(owner);
  }
  /* Picked another way: with the last colours too. */
  if (finished) {
    color_picker_recent_add(rgba, alpha);
  }
  const bool changed_here = changed;
  changed |= picked.changed;
  finished |= picked.finished;
  g_color_edit_given_back |= picked.given_back;
  g_color_edit_alpha_only = picked.changed && picked.alpha_only && !changed_here;
  g_color_edit_began |= picked.began_again;
  ImGui::PopID();
  if (r_finished) {
    *r_finished = finished;
  }
  return changed;
}

void ui_eyedropper_icon(ImDrawList *dl, ImVec2 center, float size, ImU32 color)
{
  eyedropper_icon(dl, center, size, color);
}

void ui_link_icon(ImDrawList *dl, ImVec2 c, float s, ImU32 col, bool joined)
{
  /* Two rounded links on a slant, a bar across them (the link mark of Tabler's icons, on its 24 grid): apart, the
   * links pulled away from each other and no bar. */
  const float k = s / 9.0f, t = std::max(1.2f, s * 0.2f), apart = joined ? 0.0f : 1.6f;
  const auto at = [&](float x, float y, float shift) {
    return ImVec2(c.x + (x - 12.0f + shift) * k, c.y + (y - 12.0f - shift) * k);
  };
  constexpr float PI_F = 3.14159265f;
  /* Top right: round the far end, from (11, 6) to (18, 13), about (15, 9). */
  dl->PathLineTo(at(11.0f, 6.0f, apart));
  dl->PathArcTo(at(15.0f, 9.0f, apart), 5.0f * k, -0.75f * PI_F, 0.25f * PI_F, 12);
  dl->PathLineTo(at(18.0f, 13.0f, apart));
  dl->PathStroke(col, 0, t);
  /* Bottom left, the same turned round, about (9, 15). */
  dl->PathLineTo(at(13.0f, 18.0f, -apart));
  dl->PathArcTo(at(9.0f, 15.0f, -apart), 5.0f * k, 0.25f * PI_F, 1.25f * PI_F, 12);
  dl->PathLineTo(at(6.0f, 11.0f, -apart));
  dl->PathStroke(col, 0, t);
  if (joined) {
    dl->AddLine(at(9.0f, 15.0f, 0.0f), at(15.0f, 9.0f, 0.0f), col, t);
  }
}

namespace {

struct LayerEyedropper {
  bool active = false;
  uint64_t armature = 0, bone = 0;
  /* Picking for something other than a bone's shape: what to do with the layer clicked (true when
   * done), and what to say at the mouse. */
  std::function<bool(Context &, uint64_t)> pick;
  /* Picking a shape (ui_shape_eyedropper_start) rather than a layer. */
  std::function<bool(Context &, uint64_t, int)> pick_shape;
  /* Picking a bone of `armature` (ui_bone_eyedropper_start). */
  std::function<bool(Context &, uint64_t)> pick_bone;
  /* The bone under the mouse this frame (its name), said at the mouse instead of the cue. */
  std::string hover;
  std::function<std::string()> cue;
  /* What started a shape eyedropper (ui_shape_eyedropper_active(tag)). */
  std::string tag;
  /* A click this frame went to it (a layer, or nothing under the mouse): not a click elsewhere. */
  bool took_click = false;
  /* A layer the shape eyedropper looks past (a Boolean's own layer, drawn over what it merges). */
  uint64_t skip = 0;
  /* The shape under the mouse this frame, "Layer | Shape", said at the mouse as it is. */
  std::string hover_shape;
  /* A shape eyedropper that also takes a row clicked in the Layers editor (the layer, its shape left to it). */
  std::function<bool(Context &, uint64_t)> pick_shape_row;
  /* Picking a point of shape `shape` of layer `armature` (ui_point_eyedropper_start). */
  std::function<bool(Context &, uint64_t)> pick_point;
  uint64_t shape = 0;
  /* Shift picks several layers (`several`): after one picked so it stays out, `held`, till Shift is let go. */
  bool several = false;
  bool held = false;
};
LayerEyedropper g_layer_eyedropper;
/* The document the eyedropper's cue names layers from. */
const Document *g_doc_for_cue = nullptr;

}  // namespace

bool ui_collection_list(const Document &doc, const char *id, const std::function<bool(const Collection &)> &listed,
                        const std::function<bool(const Collection &)> &ticked, const char *new_label,
                        std::string &r_name, bool &r_new)
{
  static std::map<std::string, std::string> searches;
  std::string &search = searches[id];
  if (ImGui::IsWindowAppearing()) {
    search.clear();
    ImGui::SetKeyboardFocusHere();
  }
  ImGui::SetNextItemWidth(ImGui::GetFontSize() * 12.0f);
  const bool entered = ui_input_text_hint("##collection_search", "Search", &search,
                                                ImGuiInputTextFlags_EnterReturnsTrue);
  const auto lower = [](std::string t) {
    for (char &ch : t) {
      ch = char(std::tolower((unsigned char)ch));
    }
    return t;
  };
  const std::string want = lower(search);
  bool picked = false;
  const Collection *exact = nullptr, *first = nullptr;
  for (const Collection &c : doc.collections) {
    if (!listed(c)) {
      continue;
    }
    if (c.name == search) {
      exact = &c;
    }
    if (!want.empty() && lower(c.name).find(want) == std::string::npos) {
      continue;
    }
    if (!first) {
      first = &c;
    }
    if (ImGui::MenuItem(c.name.c_str(), nullptr, ticked && ticked(c))) {
      r_name = c.name;
      r_new = false;
      picked = true;
    }
  }
  /* A name no collection has yet (All is never one). */
  const bool can_new = search.empty() || (!collection_find_by_name(doc, search) && search != BONE_COLLECTION_ALL);
  if (first || can_new) {
    ImGui::Separator();
  }
  if (can_new) {
    const std::string label = search.empty() ? std::string(new_label) : "New \"" + search + "\"";
    if (ImGui::MenuItem(label.c_str())) {
      r_name = search;
      r_new = true;
      picked = true;
    }
  }
  if (entered && !picked) {
    /* Enter: the collection of that name, else the only one found, else a new one of that name. */
    if (exact || first) {
      r_name = (exact ? exact : first)->name;
      r_new = false;
      picked = true;
    }
    else if (can_new && !search.empty()) {
      r_name = search;
      r_new = true;
      picked = true;
    }
    ImGui::CloseCurrentPopup();
  }
  return picked;
}

void ui_bone_collection_menus(Context &C, bool hovered, bool in_layers)
{
  WindowManager &wm = *C.wm;
  if (hovered && wm.menu_request == "collection_toggle") {
    ImGui::OpenPopup("##collection_toggle");
    wm.menu_request.clear();
  }
  if (!ui_menu_begin("##collection_toggle")) {
    return;
  }
  Document &doc = *C.document;
  ImGui::TextDisabled("Collections");
  ImGui::Separator();
  std::vector<Bone *> bones;
  std::vector<Layer *> layers;
  collection_targets(doc, in_layers, bones, layers);
  /* Ticked: all of the selection is in it, so picking it takes it out. */
  const auto ticked = [&](const Collection &c) {
    const auto in = [&](const std::vector<uint64_t> &ids) {
      return std::find(ids.begin(), ids.end(), c.id) != ids.end();
    };
    bool all = !bones.empty() || !layers.empty();
    for (const Bone *b : bones) {
      all &= in(b->collections);
    }
    for (const Layer *l : layers) {
      all &= in(l->collections);
    }
    return all;
  };
  std::string name;
  bool fresh = false;
  if (ui_collection_list(doc, "toggle", [](const Collection &) { return true; }, ticked, "New Collection", name,
                         fresh))
  {
    OpArgs args = fresh ? OpArgs{{"new", "1"}, {"name", name}} : OpArgs{{"collection", name}};
    if (in_layers) {
      args["area"] = "LAYERS";
    }
    operator_call(C, "armature.collection_toggle", args);
  }
  ui_menu_end();
}

void ui_layer_eyedropper_start(uint64_t armature, uint64_t bone)
{
  g_layer_eyedropper = {true, armature, bone, {}, {}, {}, {}, {}, {}, false};
}

void ui_layer_eyedropper_start_with(std::function<bool(Context &, uint64_t)> pick, std::function<std::string()> cue,
                                    bool several)
{
  g_layer_eyedropper = {true, 0, 0, std::move(pick), {}, {}, {}, std::move(cue), {}, false};
  g_layer_eyedropper.several = several;
}

void ui_shape_eyedropper_start(std::function<bool(Context &, uint64_t, int)> pick, std::function<std::string()> cue,
                               const char *tag, uint64_t skip, std::function<bool(Context &, uint64_t)> pick_row)
{
  g_layer_eyedropper = {true, 0, 0, {}, std::move(pick), {}, {}, std::move(cue), tag ? tag : "", false, skip, {},
                        std::move(pick_row)};
}

static float2 g_shape_eyedropper_point;

void ui_shape_eyedropper_point_set(float2 p)
{
  g_shape_eyedropper_point = p;
}

float2 ui_shape_eyedropper_point()
{
  return g_shape_eyedropper_point;
}

uint64_t ui_shape_eyedropper_skip()
{
  return ui_shape_eyedropper_active() ? g_layer_eyedropper.skip : 0;
}

void ui_bone_eyedropper_start(uint64_t armature, std::function<bool(Context &, uint64_t)> pick,
                              std::function<std::string()> cue)
{
  g_layer_eyedropper = {true, armature, 0, {}, {}, std::move(pick), {}, std::move(cue), {}, false};
}

void ui_point_eyedropper_start(uint64_t layer, uint64_t shape, std::function<bool(Context &, uint64_t)> pick,
                               std::function<std::string()> cue, const char *tag)
{
  g_layer_eyedropper = {};
  g_layer_eyedropper.active = true;
  g_layer_eyedropper.armature = layer;
  g_layer_eyedropper.shape = shape;
  g_layer_eyedropper.pick_point = std::move(pick);
  g_layer_eyedropper.cue = std::move(cue);
  g_layer_eyedropper.tag = tag;
}

uint64_t ui_point_eyedropper_layer(uint64_t *r_shape)
{
  const LayerEyedropper &e = g_layer_eyedropper;
  if (r_shape) {
    *r_shape = e.shape;
  }
  return e.active && e.pick_point ? e.armature : 0;
}

bool ui_point_eyedropper_active(const char *tag)
{
  return ui_point_eyedropper_layer() != 0 && g_layer_eyedropper.tag == tag;
}

void ui_point_eyedropper_pick(Context &C, uint64_t point)
{
  LayerEyedropper &e = g_layer_eyedropper;
  if (!e.active || !e.pick_point) {
    return;
  }
  e.took_click = true;
  if (point != 0 && e.pick_point(C, point)) {
    e.active = false;
  }
}

void ui_bone_eyedropper_hover(const std::string &bone_name)
{
  g_layer_eyedropper.hover = bone_name;
}

void ui_shape_eyedropper_hover(const std::string &layer_name, const std::string &shape_name)
{
  g_layer_eyedropper.hover_shape = layer_name + " | " + shape_name;
}

uint64_t ui_bone_eyedropper_armature()
{
  return g_layer_eyedropper.active && g_layer_eyedropper.pick_bone ? g_layer_eyedropper.armature : 0;
}

void ui_bone_eyedropper_pick(Context &C, uint64_t bone)
{
  LayerEyedropper &e = g_layer_eyedropper;
  if (!e.active || !e.pick_bone) {
    return;
  }
  e.took_click = true;
  if (bone != 0 && e.pick_bone(C, bone)) {
    e.active = false;
  }
}

bool ui_shape_eyedropper_active()
{
  return g_layer_eyedropper.active && g_layer_eyedropper.pick_shape != nullptr;
}

bool ui_shape_eyedropper_active(const char *tag)
{
  return ui_shape_eyedropper_active() && g_layer_eyedropper.tag == tag;
}

void ui_style_eyedropper_start(const char *what, const char *what_label)
{
  const std::string setting = what, label = what_label;
  ui_shape_eyedropper_start(
      [setting](Context &C, uint64_t layer, int shape) {
        operator_call(C, "mesh.style_copy_from",
                      {{"layer", std::to_string(layer)}, {"shape", std::to_string(shape)}, {"what", setting}});
        return true;
      },
      [label] { return "Click a shape to take its " + label + ""; }, what);
}

bool ui_pick_button(const char *id, const char *tooltip, bool active)
{
  const float h = ImGui::GetFrameHeight();
  const ImVec2 at = ImGui::GetCursorScreenPos();
  if (active) {
    ImGui::PushStyleColor(ImGuiCol_Button, ImGui::GetStyleColorVec4(ImGuiCol_ButtonActive));
  }
  /* A click while it's on stops it, as any click off a shape does. */
  const bool clicked = ui_button(id, h, h) && !active;
  if (active) {
    ImGui::PopStyleColor();
  }
  if (tooltip && ImGui::IsItemHovered(ImGuiHoveredFlags_DelayNormal)) {
    ImGui::SetTooltip("%s", active ? "Picking: click it in the viewport (Esc stops)" : tooltip);
  }
  const IconOnScope icon_on(active ? IconOn::Accent : IconOn::Plain);
  ui_eyedropper_icon(ImGui::GetWindowDrawList(), ImVec2(at.x + h * 0.5f, at.y + h * 0.5f), h * 0.32f,
                     ImGui::GetColorU32(ImGuiCol_Text));
  return clicked;
}

void ui_shape_eyedropper_pick(Context &C, uint64_t layer, int shape)
{
  LayerEyedropper &e = g_layer_eyedropper;
  if (!e.active || !e.pick_shape) {
    return;
  }
  e.took_click = true;
  if (layer != 0 && shape >= 0 && e.pick_shape(C, layer, shape)) {
    e.active = false;
  }
}

void ui_draw_order_pick_update(Context &C)
{
  WindowManager::DrawOrderPick &pick = C.wm->draw_order_pick;
  if (pick.mode == 0) {
    return;
  }
  if (pick.started) {
    if (!ui_layer_eyedropper_active()) {
      /* Done, or cancelled (Esc, right-click, a click elsewhere). */
      pick = {};
    }
    return;
  }
  pick.started = true;
  WindowManager *wm = C.wm;
  ui_layer_eyedropper_start_with(
      [wm](Context &C, uint64_t target) {
        WindowManager::DrawOrderPick &p = wm->draw_order_pick;
        Document &doc = *C.document;
        for (const uint64_t id : p.layers) {
          if (layer_inside(doc, target, id) || layer_inside(doc, id, target)) {
            report_banner(ReportType::Warning, "Pick a layer outside the one you're moving",
                            "A layer goes in front of or behind a layer outside it", "That's the layer being moved");
            return false;
          }
        }
        const std::string mode = p.mode > 0 ? "FRONT" : "BEHIND";
        for (const uint64_t id : std::vector<uint64_t>(p.layers)) {
          operator_call(C, "layer.draw_order_set",
                        {{"layer", std::to_string(id)}, {"mode", mode}, {"target", std::to_string(target)}});
        }
        p.hover = 0;
        return true;
      },
      [wm]() {
        const WindowManager::DrawOrderPick &p = wm->draw_order_pick;
        std::string text = p.mode > 0 ? "Click the layer to go in front of" : "Click the layer to go behind";
        text += " (its group)";
        ui_status_hint_add("Ctrl", "The Drawing Itself");
        if (p.hover && g_doc_for_cue) {
          if (const Layer *l = layer_find(*g_doc_for_cue, p.hover)) {
            text = std::string(p.mode > 0 ? "In front of " : "Behind ") + l->name + " (click)";
          }
        }
        return text;
      });
}

bool ui_draw_order_preview_begin(Document &doc, std::vector<std::pair<Layer *, float>> &r_saved, uint64_t target,
                                 int mode, const std::vector<uint64_t> &layers)
{
  g_doc_for_cue = &doc;
  if (target == 0 || mode == 0) {
    return false;
  }
  for (const uint64_t id : layers) {
    if (layer_inside(doc, target, id) || layer_inside(doc, id, target)) {
      return false;
    }
  }
  for (const uint64_t id : layers) {
    if (Layer *l = layer_find(doc, id)) {
      r_saved.push_back({l, l->draw_order});
      l->draw_order = mode > 0 ? float(target) : -float(target);
    }
  }
  return !r_saved.empty();
}

void ui_draw_order_preview_end(std::vector<std::pair<Layer *, float>> &saved)
{
  for (const auto &[l, v] : saved) {
    l->draw_order = v;
  }
  saved.clear();
}

void ui_mask_pick_update(Context &C)
{
  WindowManager::MaskPick &pick = C.wm->mask_pick;
  if (!pick.active) {
    return;
  }
  if (pick.started) {
    if (!ui_layer_eyedropper_active()) {
      pick = {};
    }
    return;
  }
  pick.started = true;
  WindowManager *wm = C.wm;
  ui_layer_eyedropper_start_with(
      [wm](Context &C, uint64_t source) {
        WindowManager::MaskPick &p = wm->mask_pick;
        Document &doc = *C.document;
        if (std::find(p.layers.begin(), p.layers.end(), source) != p.layers.end()) {
          report_banner(ReportType::Warning, "Pick another layer: a layer can't be its own mask",
                          "Click the layer whose shape it should show inside or outside", "That's the layer being masked");
          return false;
        }
        for (const uint64_t id : std::vector<uint64_t>(p.layers)) {
          const Layer *layer = layer_find(doc, id);
          if (!layer) {
            continue;
          }
          if (p.clip) {
            operator_call(C, "mask.clip_to_layers", {{"layer", std::to_string(id)}, {"sources", std::to_string(source)}});
            continue;
          }
          int index = p.index;
          std::string verb = p.verb;
          /* Another layer picked with Shift: into the card the first one made. */
          const auto made = std::find_if(p.made.begin(), p.made.end(), [&](const auto &m) { return m.first == id; });
          if (made != p.made.end()) {
            index = made->second;
            verb = p.mode == "SUBTRACT" ? "REMOVE" : "ADD";
          }
          const LayerMask *card = index >= 0 && index < int(layer->masks.size()) ? &layer->masks[size_t(index)] : nullptr;
          if (card && p.step >= 0 && p.step < int(card->steps.size())) {
            /* Becomes that step's layer: a masking area is one layer's shape. */
            operator_call(C, "mask.set",
                          {{"layer", std::to_string(id)}, {"index", std::to_string(p.index)},
                           {"step", std::to_string(p.step)}, {"sources", std::to_string(source)}});
          }
          else {
            OpArgs add = {{"layer", std::to_string(id)}, {"sources", std::to_string(source)}};
            if (!p.mode.empty()) {
              add["mode"] = p.mode;
            }
            if (!p.kind.empty() && !card) {
              add["kind"] = p.kind;
            }
            if (card) {
              add["card"] = std::to_string(index);
              if (!verb.empty()) {
                add["verb"] = verb;
              }
              if (p.group >= 0) {
                add["group"] = std::to_string(p.group);
              }
            }
            const std::vector<LayerMask> before = card ? std::vector<LayerMask>() : layer->masks;
            operator_call(C, "mask.add", add);
            if (const Layer *now = card ? nullptr : layer_find(doc, id); now && now->masks.size() > before.size()) {
              size_t at = 0;
              while (at < before.size() && before[at] == now->masks[at]) {
                at++;
              }
              p.made.emplace_back(id, int(at));
            }
          }
        }
        return true;
      },
      [wm]() {
        const WindowManager::MaskPick &p = wm->mask_pick;
        const char *what = p.clip                     ? "Click the layer or group to clip it to"
                           : p.index >= 0 && p.step >= 0 ? "Click the layer for this masking area"
                           : p.verb == "ADD"         ? "Click the layer to add to the shape"
                           : p.verb == "REMOVE"      ? "Click the layer to take from the shape"
                           : p.verb == "INTERSECT" || p.verb == "KEEP_ONLY" ? "Click the layer to keep only what's inside it"
                           : p.mode == "SUBTRACT"   ? "Click the layer to hide it inside of (Subtract)"
                                                    : "Click the layer to show it inside of (Add)";
        return std::string(what);
      },
      /* (One masking area's own layer is one.) */
      pick.step < 0);
}

void ui_clip_menu_item(Context &C, uint64_t layer_id)
{
  const Document &doc = *C.document;
  std::vector<const Layer *> layers;
  for (const Layer *l : document_layers_flat(doc)) {
    if (layer_id ? l->id == layer_id : l->selected || l->id == doc.active_layer) {
      layers.push_back(l);
    }
  }
  const ClipState state = layers_clip_state(doc, layers);
  const std::string shortcut = keymaps().shortcut_for("mask.clip_to_below");
  if (ImGui::MenuItem("Clip to Below", shortcut.empty() ? nullptr : shortcut.c_str(), state.on, state.can)) {
    OpArgs args;
    if (layer_id) {
      args["layer"] = std::to_string(layer_id);
    }
    operator_call(C, "mask.clip_to_below", args);
  }
  if (ImGui::IsItemHovered(ImGuiHoveredFlags_DelayNormal | ImGuiHoveredFlags_AllowWhenDisabled)) {
    ImGui::SetTooltip(state.can ? "Show it only where the layer below shows" : "No layer below it in its group");
  }
}

void ui_mask_menu_items(Context &C, uint64_t layer_id)
{
  Document &doc = *C.document;
  OpArgs args;
  if (layer_id != 0) {
    args["layer"] = std::to_string(layer_id);
  }
  const Layer *layer = layer_id ? layer_find(doc, layer_id) : document_active_layer(doc);
  if (layer && !layer->masks.empty()) {
    for (const LayerMask &m : layer->masks) {
      const std::string text = mask_label(doc, m) + (m.enabled ? "" : " (off)");
      ImGui::TextDisabled("%s", text.c_str());
    }
    ImGui::Separator();
  }
  const auto item = [&](const char *label, const char *idname, OpArgs extra = {}) {
    const std::string shortcut = keymaps().shortcut_for(idname);
    if (ui_menu_item(label, shortcut.empty() ? nullptr : shortcut.c_str())) {
      for (const auto &[k, v] : args) {
        extra[k] = v;
      }
      operator_call(C, idname, extra);
    }
  };
  ui_clip_menu_item(C, layer_id);
  item("Add Layer...", "mask.pick", {{"mode", "ADD"}});
  if (ImGui::IsItemHovered(ImGuiHoveredFlags_DelayNormal)) {
    ImGui::SetTooltip("Then click the layer to show it inside");
  }
  item("Subtract Layer...", "mask.pick", {{"mode", "SUBTRACT"}});
  if (ImGui::IsItemHovered(ImGuiHoveredFlags_DelayNormal)) {
    ImGui::SetTooltip("Then click the layer to cut out of it");
  }
  item("Clip to Layers...", "mask.pick", {{"clip", "1"}});
  if (ImGui::IsItemHovered(ImGuiHoveredFlags_DelayNormal)) {
    ImGui::SetTooltip("Then click the first layer or group it shows only on");
  }
  {
    int picked = 0;
    for (const Layer *l : document_layers_flat(doc)) {
      picked += l->id == doc.active_layer || l->selected ? 1 : 0;
    }
    if (ui_menu_item("Joint Patch", nullptr, false, picked >= 2)) {
      operator_call(C, "mask.joint_add");
    }
    if (ImGui::IsItemHovered(ImGuiHoveredFlags_DelayNormal | ImGuiHoveredFlags_AllowWhenDisabled)) {
      ImGui::SetTooltip(picked == 2 ? "Draw the two picked layers as one shape, with a crease that grows as they bend" :
                        picked > 2  ? "Draw the picked layers as one shape: a patch for every two that overlap on frame 0" :
                                      "Pick two or more layers that overlap (an upper and a lower arm)");
    }
    if (ui_menu_item("Join Lines", nullptr, false, picked == 2)) {
      operator_call(C, "mask.join_lines");
    }
    if (ImGui::IsItemHovered(ImGuiHoveredFlags_DelayNormal | ImGuiHoveredFlags_AllowWhenDisabled)) {
      ImGui::SetTooltip("Picked layers that meet cut each other's lines, reading as one shape");
    }
  }
  ImGui::Separator();
  if (ui_menu_item("Remove Masks", nullptr, false, layer && !layer->masks.empty())) {
    operator_call(C, "mask.remove", args);
  }
}

/* --- The Link Report: a linked group's names by its switches ------------------------------------ */

static uint64_t g_link_report = 0;
static bool g_link_report_open = false;

void ui_switch_link_report_open(uint64_t link)
{
  g_link_report = link;
  g_link_report_open = true;
}

void ui_switch_link_report_draw(Context &C)
{
  if (!g_link_report_open || !C.document) {
    return;
  }
  Document &doc = *C.document;
  const SwitchLink *link = nullptr;
  for (const SwitchLink &l : doc.switch_links) {
    link = l.id == g_link_report ? &l : link;
  }
  ImGui::SetNextWindowSize(ImVec2(ImGui::GetFontSize() * 30.0f, 0.0f), ImGuiCond_Appearing);
  if (!ImGui::Begin("Link Report###oanim_link_report", &g_link_report_open, ImGuiWindowFlags_NoDocking | ImGuiWindowFlags_NoCollapse)) {
    ImGui::End();
    return;
  }
  if (!link) {
    ImGui::TextDisabled("That link is gone.");
    ImGui::End();
    return;
  }
  const std::vector<Layer *> members = switch_link_members(doc, link->id);
  /* Every name: the group's, then any drawing's not in it. */
  std::vector<std::string> names;
  for (const SwitchLinkName &n : link->names) {
    names.push_back(n.name);
  }
  for (const Layer *m : members) {
    for (const Layer &c : m->children) {
      if (std::find(names.begin(), names.end(), c.name) == names.end()) {
        names.push_back(c.name);
      }
    }
  }
  ImGui::TextWrapped("Names down the side, the linked switches across. A switch lacking a name keeps showing the "
                     "last one it had there; an alias makes a drawing answer to another name.");
  if (ImGui::BeginTable("##link_report", int(members.size()) + 1,
                        ImGuiTableFlags_Borders | ImGuiTableFlags_RowBg | ImGuiTableFlags_SizingStretchSame)) {
    ImGui::TableSetupColumn("Name");
    for (const Layer *m : members) {
      const Layer *p = layer_parent(doc, m->id);
      ImGui::TableSetupColumn(((p ? p->name + " > " : std::string()) + m->name + (m->id == link->lead ? " (keys)" : "")).c_str());
    }
    ImGui::TableHeadersRow();
    for (const std::string &name : names) {
      ImGui::TableNextRow();
      ImGui::TableSetColumnIndex(0);
      ImGui::TextUnformatted(name.c_str());
      for (size_t k = 0; k < members.size(); k++) {
        ImGui::TableSetColumnIndex(int(k) + 1);
        const Layer *by_name = nullptr, *by_alias = nullptr, *nearly = nullptr;
        for (const Layer &c : members[k]->children) {
          if (c.name == name) {
            by_name = &c;
          }
          else if (std::find(c.switch_aliases.begin(), c.switch_aliases.end(), name) != c.switch_aliases.end()) {
            by_alias = &c;
          }
          else if (switch_name_stem(c.name) == switch_name_stem(name)) {
            nearly = &c;
          }
        }
        if (by_name) {
          ImGui::TextColored(ImGui::ColorConvertU32ToFloat4(ui_col(UiColor::MeaningGoodText)), "yes");
        }
        else if (by_alias) {
          ImGui::TextColored(ImGui::ColorConvertU32ToFloat4(ui_col(UiColor::MeaningInfoText)), "alias: %s", by_alias->name.c_str());
        }
        else if (nearly) {
          ImGui::TextColored(ImGui::ColorConvertU32ToFloat4(ui_col(UiColor::MeaningWarningText)), "nearly: %s", nearly->name.c_str());
          if (ImGui::IsItemHovered()) {
            ImGui::SetTooltip("\"%s\" isn't \"%s\": names must match exactly",
                              nearly->name.c_str(), name.c_str());
          }
        }
        else {
          ImGui::TextColored(ImGui::ColorConvertU32ToFloat4(ui_col(UiColor::MeaningErrorText)), "missing");
        }
      }
    }
    ImGui::EndTable();
  }
  ImGui::End();
}

void ui_switch_menu_items(Context &C, uint64_t sw_id)
{
  Document &doc = *C.document;
  const Layer *sw = layer_find(doc, sw_id);
  if (!sw || !sw->is_switch()) {
    return;
  }
  const SwitchSource source = switch_source(doc, *sw, doc.frame_current);
  const std::string now = "Now: " + switch_value_label(*sw, float(sw->switch_shown)) +
                          (source == SwitchSource::Hand  ? " (keyed)"
                           : source == SwitchSource::Rig ? " (from the rig)"
                                                         : " (the default)");
  ImGui::TextDisabled("%s", now.c_str());
  ImGui::Separator();
  const bool hold = ImGui::GetIO().KeyAlt;
  const auto pick = [&](const std::string &child) {
    operator_call(C, "layer.switch_set", {{"layer", std::to_string(sw_id)}, {"child", child}, {"hold", hold ? "1" : "0"}});
  };
  /* Names are copied first: picking changes the document under the menu. */
  std::vector<std::pair<std::string, uint64_t>> children;
  for (const Layer &child : sw->children) {
    children.push_back({child.name, child.id});
  }
  const uint64_t shown = sw->switch_shown;
  /* Each child with its thumbnail (switch_thumbnails.hh): the viewport's picker. */
  const float thumb = ImGui::GetFrameHeight() * 1.6f;
  for (const auto &[name, id] : children) {
    ImGui::PushID(int(id));
    Layer *live_sw = layer_find(doc, sw_id);
    const Layer *child = live_sw ? layer_find(doc, id) : nullptr;
    const unsigned int tex = child ? switch_thumbnail(doc, *live_sw, *child, int(thumb * 2.0f)) : 0;
    const ImVec2 at = ImGui::GetCursorScreenPos();
    ImGui::Dummy(ImVec2(thumb, thumb));
    ImDrawList *mdl = ImGui::GetWindowDrawList();
    mdl->AddRectFilled(at, at + ImVec2(thumb, thumb), ui_col(UiColor::ThumbBack), 3.0f);
    if (tex) {
      mdl->AddImage(ImTextureRef(ImTextureID(intptr_t(tex))), at, at + ImVec2(thumb, thumb));
    }
    ImGui::SameLine();
    ImGui::SetCursorPosY(ImGui::GetCursorPosY() + (thumb - ImGui::GetFrameHeight()) * 0.5f);
    if (ui_menu_item(name.c_str(), nullptr, id == shown)) {
      pick(switch_child_text(*live_sw, id));
    }
    ImGui::PopID();
  }
  if (ui_menu_item("None", nullptr, shown == 0)) {
    pick("");
  }
  if (ui_menu_item("Rig", nullptr, false, doc.frame_current != 0)) {
    pick("RIG");
  }
  if (ImGui::IsItemHovered(ImGuiHoveredFlags_DelayNormal | ImGuiHoveredFlags_AllowWhenDisabled)) {
    ImGui::SetTooltip(doc.frame_current != 0 ? "From this frame, its action bones pick (or the default does)"
                                             : "Frame 0 is the default: there's nothing to hand back");
  }
  ImGui::Separator();
  ImGui::TextDisabled("%s", hold ? "Alt: for the whole hold" : "Keyed at this frame (Alt: the whole hold)");
  /* Replace Keys With: every value its keys hold, then what to show instead. */
  std::vector<float> values;
  const auto gather = [&](float v) {
    if (v > -0.5f && std::find(values.begin(), values.end(), v) == values.end()) {
      values.push_back(v);
    }
  };
  /* A linked switch's keys are its group's, on the lead (names, not its own children). */
  const Layer *keyed = sw;
  if (const SwitchLink *link = switch_link_of(doc, *sw)) {
    if (const Layer *lead = layer_find(doc, link->lead)) {
      keyed = lead;
    }
  }
  gather(switch_default(*keyed));
  for (const Key<float> &k : keyed->switch_keys.keys) {
    gather(k.value);
  }
  for (const auto &[action, keys] : sw->switch_keys.actions) {
    for (const Key<float> &k : keys) {
      gather(k.value);
    }
  }
  ImGui::Separator();
  {
    const Layer *active = document_active_layer(doc);
    const bool posable = active && active->is_bone_layer() && switch_child_holding(doc, *sw, active->id) &&
                         doc.frame_current != 0;
    if (ui_menu_item("Match Pose from Previous Drawing", nullptr, false, posable)) {
      operator_call(C, "armature.match_pose_previous");
    }
    if (ImGui::IsItemHovered(ImGuiHoveredFlags_DelayNormal | ImGuiHoveredFlags_AllowWhenDisabled)) {
      ImGui::SetTooltip(posable ? "Key this drawing's bones in the previous drawing's pose"
                                : "Needs a child's bone group active, after frame 0");
    }
    if (ui_menu_item("Auto-link Bones by Name")) {
      operator_call(C, "armature.swaps_auto_link", {{"layer", std::to_string(sw_id)}});
    }
    if (ImGui::IsItemHovered(ImGuiHoveredFlags_DelayNormal)) {
      ImGui::SetTooltip("Each child's bones stand in for the first child's of the same name");
    }
  }
  if (const SwitchLink *link = switch_link_of(doc, *sw)) {
    ImGui::Separator();
    const size_t members = switch_link_members(doc, link->id).size();
    ImGui::TextDisabled("Linked by name with %d other switch%s", int(members) - 1, members == 2 ? "" : "es");
    if (ui_menu_item("Link Report...")) {
      ui_switch_link_report_open(link->id);
    }
    if (ImGui::IsItemHovered(ImGuiHoveredFlags_DelayNormal)) {
      ImGui::SetTooltip("Which names each linked switch has and lacks");
    }
    if (ui_menu_item("Unlink")) {
      operator_call(C, "layer.switch_unlink", {{"layer", std::to_string(sw_id)}});
    }
    if (ImGui::IsItemHovered(ImGuiHoveredFlags_DelayNormal)) {
      ImGui::SetTooltip("Unlink this switch, keeping what it shows");
    }
  }
  if (ui_submenu_begin("Replace Keys With", !values.empty())) {
    for (const float from : values) {
      const std::string from_label = switch_key_label(doc, *sw, from);
      /* A linked switch's keys name its group's names: passed by name. */
      const std::string from_arg = keyed != sw ? from_label : from >= 0.0f ? id_text(uint64_t(from)) : std::to_string(int64_t(from));
      ImGui::PushID(int(from));
      if (ui_submenu_begin(("Keys Showing " + from_label).c_str())) {
        for (const auto &[name, id] : children) {
          if ((keyed != sw ? name != from_label : float(id) != from) && ui_menu_item(name.c_str())) {
            operator_call(C, "layer.switch_replace_keys", {{"layer", std::to_string(sw_id)}, {"from", from_arg}, {"child", switch_child_text(*sw, id)}});
          }
        }
        if (from != 0.0f && ui_menu_item("None")) {
          operator_call(C, "layer.switch_replace_keys", {{"layer", std::to_string(sw_id)}, {"from", from_arg}, {"child", ""}});
        }
        ui_submenu_end();
      }
      ImGui::PopID();
    }
    ui_submenu_end();
  }
}

void ui_draw_order_menu_items(Context &C, uint64_t layer_id)
{
  Document &doc = *C.document;
  OpArgs args;
  if (layer_id != 0) {
    args["layer"] = std::to_string(layer_id);
  }
  const Layer *layer = layer_id ? layer_find(doc, layer_id) : document_active_layer(doc);
  if (layer) {
    const std::string now = "Now: " + draw_order_label(doc, layer->draw_order);
    ImGui::TextDisabled("%s", now.c_str());
    ImGui::Separator();
  }
  const auto item = [&](const char *label, const char *idname, OpArgs extra = {}) {
    const std::string shortcut = keymaps().shortcut_for(idname);
    if (ui_menu_item(label, shortcut.empty() ? nullptr : shortcut.c_str())) {
      for (const auto &[k, v] : args) {
        extra[k] = v;
      }
      operator_call(C, idname, extra);
    }
  };
  item("Bring to Front", "layer.draw_order_front");
  item("Bring Forward", "layer.draw_order_forward");
  item("Send Backward", "layer.draw_order_backward");
  item("Send to Back", "layer.draw_order_back");
  ImGui::Separator();
  item("In Front Of...", "layer.draw_order_pick", {{"mode", "FRONT"}});
  if (ImGui::IsItemHovered(ImGuiHoveredFlags_DelayNormal)) {
    ImGui::SetTooltip("Then click the layer to go in front of");
  }
  item("Behind...", "layer.draw_order_pick", {{"mode", "BEHIND"}});
  ImGui::Separator();
  const bool ruled = layer && layer->draw_order != 0.0f;
  if (ui_menu_item("Normal", nullptr, false, ruled)) {
    OpArgs extra = args;
    extra["mode"] = "NORMAL";
    operator_call(C, "layer.draw_order_set", extra);
  }
  if (ImGui::IsItemHovered(ImGuiHoveredFlags_DelayNormal | ImGuiHoveredFlags_AllowWhenDisabled)) {
    ImGui::SetTooltip("Back where the Layers editor has it");
  }
}

bool ui_layer_eyedropper_active()
{
  return g_layer_eyedropper.active;
}

void ui_layer_eyedropper_cancel()
{
  g_layer_eyedropper.active = false;
}

void ui_layer_eyedropper_pick(Context &C, uint64_t layer_id, bool shift)
{
  if (!g_layer_eyedropper.active) {
    return;
  }
  g_layer_eyedropper.took_click = true;
  /* A shape eyedropper that takes rows: the layer clicked. */
  if (layer_id != 0 && g_layer_eyedropper.pick_shape && g_layer_eyedropper.pick_shape_row) {
    if (g_layer_eyedropper.pick_shape_row(C, layer_id)) {
      g_layer_eyedropper.active = false;
    }
    return;
  }
  /* A shape, bone or point is picked in the viewport: a layer row says nothing about which. */
  if (layer_id == 0 || g_layer_eyedropper.pick_shape || g_layer_eyedropper.pick_bone || g_layer_eyedropper.pick_point) {
    return;
  }
  if (g_layer_eyedropper.pick) {
    if (g_layer_eyedropper.pick(C, layer_id)) {
      /* Shift: it stays out for the next layer, till Shift is let go. */
      g_layer_eyedropper.held = shift && g_layer_eyedropper.several;
      g_layer_eyedropper.active = g_layer_eyedropper.held;
    }
    return;
  }
  Document &doc = *C.document;
  const Layer *layer = layer_find(doc, layer_id);
  Layer *armature = layer_find(doc, g_layer_eyedropper.armature);
  Bone *bone = armature ? bone_find(*armature, g_layer_eyedropper.bone) : nullptr;
  if (!bone) {
    g_layer_eyedropper.active = false;
    return;
  }
  if (!layer || layer->type != LayerType::Vector) {
    report_banner(ReportType::Warning, "A custom bone shape is a vector layer's drawing", "Pick a vector layer",
                    "Not a vector layer");
    return;
  }
  bone->shape = BoneShape::Custom;
  bone->shape_layer = layer->id;
  g_layer_eyedropper.active = false;
  C.undo->push("Bone Shape Layer", doc);
}

void ui_layer_eyedropper_overlay()
{
  LayerEyedropper &e = g_layer_eyedropper;
  if (!e.active) {
    return;
  }
  const ImGuiIO &io = ImGui::GetIO();
  if (ui_drag_let_go() || (e.held && !io.KeyShift) || (ImGui::IsMouseClicked(ImGuiMouseButton_Left) && !e.took_click))
  {
    e.active = false;
    return;
  }
  e.took_click = false;
  ImDrawList *dl = ImGui::GetForegroundDrawList();
  const ImVec2 m = io.MousePos;
  eyedropper_icon(dl, ImVec2(m.x + 14.0f, m.y - 14.0f), 7.0f, ui_col(UiColor::CursorInk));
  /* Over a shape: its layer and name; over a bone: its name (what a click picks); else what to do. Its keys in the
   * status bar (a cue may add its own between Pick and Cancel). */
  ui_status_hint_add("LMB", "Pick");
  const std::string cue = !e.hover_shape.empty() ? e.hover_shape
                          : !e.hover.empty()     ? e.hover
                          : e.cue                ? e.cue()
                                                 : std::string("Click a layer (viewport or Layers editor)");
  if (e.several) {
    ui_status_hint_add("Shift", "Pick Several");
  }
  ui_status_hint_add("Esc RMB", e.held ? "Done" : "Cancel");
  e.hover.clear();
  e.hover_shape.clear();
  dl->AddText(ImVec2(m.x + 26.0f, m.y - 22.0f), ui_col(UiColor::CursorInk), cue.c_str());
}

void ui_color_eyedropper_start(const char *color_id)
{
  eyedropper_start(eyedropper_owner(color_id));
}

bool ui_color_eyedropper_running(const char *color_id)
{
  return g_eyedropper.active && g_eyedropper.owner == eyedropper_owner(color_id);
}

bool ui_color_edit_eyedropped()
{
  return g_color_edit_eyedropped;
}

bool ui_color_edit_began()
{
  return g_color_edit_began;
}

bool ui_color_edit_given_back()
{
  return g_color_edit_given_back;
}

bool ui_color_edit_alpha_only()
{
  return g_color_edit_alpha_only;
}

bool ui_color_eyedropper_alt(ImVec2 *r_pos)
{
  if (!g_eyedropper.active || !g_eyedropper.alt || !g_eyedropper.in_window) {
    return false;
  }
  *r_pos = g_eyedropper.cursor;
  return true;
}

void ui_color_eyedropper_shape(const Color &color, const std::string &label)
{
  g_eyedropper.shape_frame = ImGui::GetFrameCount();
  g_eyedropper.shape_found = true;
  g_eyedropper.shape_color = color;
  g_eyedropper.shape_label = label;
}

void ui_color_eyedropper_no_shape(const std::string &why)
{
  g_eyedropper.shape_frame = ImGui::GetFrameCount();
  g_eyedropper.shape_found = false;
  g_eyedropper.shape_label = why;
}

static std::string color_hex(const float rgb[3])
{
  char hex[16];
  std::snprintf(hex, sizeof(hex), "#%02X%02X%02X", int(std::lround(std::clamp(rgb[0], 0.0f, 1.0f) * 255.0f)),
                int(std::lround(std::clamp(rgb[1], 0.0f, 1.0f) * 255.0f)),
                int(std::lround(std::clamp(rgb[2], 0.0f, 1.0f) * 255.0f)));
  return hex;
}

/* Each frame it runs: where the cursor is, whether Alt is held, and what a click would take (the swatch at the cursor,
 * the row's own swatch and the cue say it). With Alt over a shape a viewport found this frame, that shape's colour as
 * stored; else the pixel. */
static void eyedropper_track()
{
  Eyedropper &e = g_eyedropper;
  const ImGuiIO &io = ImGui::GetIO();
  if (e.screen) {
    float x = 0.0f, y = 0.0f;
    SDL_Window *window = SDL_GL_GetCurrentWindow();
    void *hwnd = window ? SDL_GetPointerProperty(SDL_GetWindowProperties(window), SDL_PROP_WINDOW_WIN32_HWND_POINTER,
                                                 nullptr)
                        : nullptr;
    e.in_window = screen_eyedropper_cursor(hwnd, &x, &y, &e.alt, e.pixel);
    /* Client pixels to the UI's units. */
    const ImVec2 scale(std::max(io.DisplayFramebufferScale.x, 1e-3f), std::max(io.DisplayFramebufferScale.y, 1e-3f));
    e.cursor = ImGui::GetMainViewport()->Pos + ImVec2(x / scale.x, y / scale.y);
  }
  else {
    e.in_window = true;
    e.alt = io.KeyAlt;
    e.cursor = io.MousePos;
  }
  const bool shape = e.alt && e.shape_frame == ImGui::GetFrameCount() && e.shape_found;
  e.preview_alpha = shape;
  e.preview = shape || e.screen;
  if (shape) {
    const Color &c = e.shape_color;
    const float rgba[4] = {c.r, c.g, c.b, c.a};
    std::copy(rgba, rgba + 4, e.preview_rgba);
  }
  else {
    std::copy(e.pixel, e.pixel + 3, e.preview_rgba);
  }
  if (e.screen) {
    screen_eyedropper_swatch_color(shape ? e.preview_rgba : nullptr);
  }
  /* The cue: what a click takes; the keys are in the status bar. */
  const std::string why = e.shape_frame == ImGui::GetFrameCount() && !e.shape_label.empty() ? e.shape_label : "";
  e.cue = ui_color_eyedropper_cue(e.alt, shape, shape ? e.shape_label : why, shape ? e.preview_rgba : e.pixel, e.screen);
  for (const StatusHint &hint : ui_color_eyedropper_hints(e.alt, shape)) {
    ui_status_hint_add(hint.keys, hint.text);
  }
  if (e.in_window && !e.cue.empty()) {
    ImDrawList *dl = ImGui::GetForegroundDrawList();
    const ImVec2 at = e.cursor + ImVec2(16.0f, -26.0f);
    const ImVec2 size = ImGui::CalcTextSize(e.cue.c_str());
    dl->AddRectFilled(at - ImVec2(4.0f, 2.0f), at + size + ImVec2(4.0f, 2.0f), ui_col(UiColor::LabelBack, 210), 3.0f);
    dl->AddText(at, ui_col(UiColor::CursorText), e.cue.c_str());
  }
}

std::string ui_color_eyedropper_cue(bool alt, bool shape, const std::string &label, const float rgb[3], bool known)
{
  if (shape) {
    return label + "  " + color_hex(rgb);
  }
  if (alt) {
    return "Pixel (" + (label.empty() ? std::string("no shape here") : label) + ")" +
           (known ? "  " + color_hex(rgb) : std::string());
  }
  return known ? color_hex(rgb) : std::string();
}

std::vector<StatusHint> ui_color_eyedropper_hints(bool alt, bool shape)
{
  return {{"LMB", alt && shape ? "Take Its Colour" : "Sample"},
          {"Alt", "Shape's Own Colour"},
          {"Esc RMB", "Cancel"}};
}

/* A shape's colour (Alt held over one at the click) as the result, alpha too: true when it was one. */
static bool eyedropper_take_shape(bool alt)
{
  Eyedropper &e = g_eyedropper;
  if (!alt || !e.preview_alpha) {
    return false;
  }
  std::copy(e.preview_rgba, e.preview_rgba + 3, e.rgb);
  e.alpha = e.preview_rgba[3];
  e.alpha_taken = true;
  e.has_result = true;
  return true;
}

void ui_eyedropper_overlay()
{
  color_picker_frame_end();
  if (!g_eyedropper.active) {
    return;
  }
  if (g_eyedropper.screen) {
    bool picked = false;
    float rgb[3];
    if (screen_eyedropper_update(&picked, rgb)) {
      g_eyedropper.active = false;
      g_eyedropper.screen = false;
      if (picked && !eyedropper_take_shape(screen_eyedropper_alt_at_click())) {
        std::copy(rgb, rgb + 3, g_eyedropper.rgb);
        g_eyedropper.alpha_taken = false;
        g_eyedropper.has_result = true;
      }
      return;
    }
    eyedropper_track();
    return;
  }
  eyedropper_track();
  /* A clear window over everything catches the click, so nothing underneath reacts to it. */
  const ImGuiViewport *viewport = ImGui::GetMainViewport();
  ImGui::SetNextWindowPos(viewport->Pos);
  ImGui::SetNextWindowSize(viewport->Size);
  ImGui::SetNextWindowFocus();
  ImGui::Begin("##eyedropper_overlay", nullptr,
               ImGuiWindowFlags_NoDecoration | ImGuiWindowFlags_NoBackground | ImGuiWindowFlags_NoMove |
                   ImGuiWindowFlags_NoSavedSettings | ImGuiWindowFlags_NoDocking);
  ImGui::InvisibleButton("##catch", viewport->Size, ImGuiButtonFlags_MouseButtonLeft | ImGuiButtonFlags_MouseButtonRight);
  const ImGuiIO &io = ImGui::GetIO();
  if (ImGui::IsItemClicked(ImGuiMouseButton_Left)) {
    if (eyedropper_take_shape(io.KeyAlt)) {
      g_eyedropper.active = false;
    }
    else {
      g_eyedropper.sample_pending = true;
      g_eyedropper.sample_pos = io.MousePos;
    }
  }
  /* (The right button let go of opens no menu of what is under it.) */
  if (ui_drag_let_go()) {
    g_eyedropper.active = false;
  }
  /* A ring around the pixel that will be picked, leaving the pixel itself clear. */
  ImDrawList *dl = ImGui::GetForegroundDrawList();
  const ImVec2 m = io.MousePos;
  dl->AddCircle(m, 9.0f, ui_col(UiColor::CursorShadow), 24, 3.0f);
  dl->AddCircle(m, 9.0f, ui_col(UiColor::CursorInk), 24, 1.5f);
  ImGui::End();
}

void ui_eyedropper_sample(int framebuffer_height)
{
  if (!g_eyedropper.sample_pending) {
    return;
  }
  g_eyedropper.sample_pending = false;
  g_eyedropper.active = false;
  const ImGuiIO &io = ImGui::GetIO();
  const int x = int(g_eyedropper.sample_pos.x * io.DisplayFramebufferScale.x);
  const int y = framebuffer_height - 1 - int(g_eyedropper.sample_pos.y * io.DisplayFramebufferScale.y);
  unsigned char pixel[4] = {0, 0, 0, 0};
  glPixelStorei(GL_PACK_ALIGNMENT, 1);
  glReadPixels(x, y, 1, 1, GL_RGBA, GL_UNSIGNED_BYTE, pixel);
  for (int i = 0; i < 3; i++) {
    g_eyedropper.rgb[i] = float(pixel[i]) / 255.0f;
  }
  g_eyedropper.has_result = true;
}

/* ---------------------------------------------------------------------------------
 * Editors
 */

static void info_draw()
{
  ImGui::BeginChild("reports", ImVec2(0, 0), ImGuiChildFlags_None, ImGuiWindowFlags_HorizontalScrollbar);
  for (const Report &r : reports()) {
    ImVec4 color = ImGui::ColorConvertU32ToFloat4(ui_col(UiColor::Text));
    switch (r.type) {
      case ReportType::Operator:
        color = ImGui::ColorConvertU32ToFloat4(ui_col(UiColor::MeaningInfoText));
        break;
      case ReportType::Warning:
        color = ImGui::ColorConvertU32ToFloat4(ui_col(UiColor::MeaningWarningText));
        break;
      case ReportType::Error:
        color = ImGui::ColorConvertU32ToFloat4(ui_col(UiColor::MeaningErrorText));
        break;
      case ReportType::Info:
        break;
    }
    ImGui::PushStyleColor(ImGuiCol_Text, color);
    ImGui::TextUnformatted(r.message.c_str());
    ImGui::PopStyleColor();
  }
  if (ImGui::GetScrollY() >= ImGui::GetScrollMaxY()) {
    ImGui::SetScrollHereY(1.0f);
  }
  ImGui::EndChild();
}

/* Dragging the grip moves the area, the way dragging a tab does in ImGui: the window is
 * undocked and follows the mouse, and dropping it on a docking target docks it there. */
static void area_grip_drag_start(const ImRect &grip_rect)
{
  ImGuiContext &g = *ImGui::GetCurrentContext();
  ImGuiWindow *window = ImGui::GetCurrentWindow()->RootWindow;
  if (window->DockNode) {
    ImGui::DockContextQueueUndockWindow(&g, window);
    g.MovingWindow = window;
    ImGui::SetActiveID(window->MoveId, window);
    g.ActiveIdClickOffset -= window->Pos - grip_rect.Min;
    g.ActiveIdNoClearOnFocusLoss = true;
    ImGui::SetActiveIdUsingAllKeyboardKeys();
  }
  else {
    ImGui::StartMouseMovingWindow(window);
  }
  /* ImGui only offers docking targets when the window was grabbed within its top strip, where
   * a title bar would be. Areas have no title bar, so keep the grab point inside that strip. */
  g.ActiveIdClickOffset.y = std::min(g.ActiveIdClickOffset.y, ImGui::GetFrameHeight() - 1.0f);
}

/* The dots to grab the area by (the 4 x 2 of a Properties box's grip), with the area options on right-click.
 * The grip starts at the area's left edge and holds equal margins on both sides of the dots,
 * so they sit centred between the edge and the dropdown that follows, and centred vertically
 * on the header row. */
static void area_grip(Area &area)
{
  const float h = ImGui::GetFrameHeight();
  const float margin = std::round(ImGui::GetStyle().ItemSpacing.x);
  const float dot = box_grip_dot();
  const float dots_w = dot * 11.0f;
  const ImVec2 size(std::round(margin * 2.0f + dots_w), h);

  const ImVec2 p(std::round(ImGui::GetWindowPos().x) - header_row_shift(), std::round(ImGui::GetCursorScreenPos().y));
  ImGui::SetCursorScreenPos(p);
  ImGui::InvisibleButton("##area_grip", size);
  const bool hovered = ImGui::IsItemHovered();
  const ImRect rect(ImGui::GetItemRectMin(), ImGui::GetItemRectMax());

  if (ImGui::IsItemActive() && ImGui::IsMouseDragging(ImGuiMouseButton_Left, ImGui::GetFontSize() * 0.3f)) {
    area_grip_drag_start(rect);
  }
  if (hovered) {
    ImGui::SetMouseCursor(ImGuiMouseCursor_ResizeAll);
    if (ImGui::IsMouseReleased(ImGuiMouseButton_Right)) {
      ImGui::OpenPopup("##area_menu");
    }
  }
  if (ImGui::IsItemHovered(ImGuiHoveredFlags_DelayNormal)) {
    ImGui::SetTooltip("Drag to move this area\nRight-click for area options");
  }

  ImDrawList *dl = ImGui::GetWindowDrawList();
  const ImU32 col = hovered || ImGui::IsItemActive() ? ui_col(UiColor::IconRowHover)
                                                     : ui_col(UiColor::TextOff);
  grip_dots(dl, p.x + (size.x - dots_w) * 0.5f + dot, p.y + h * 0.5f, col);

  if (ui_menu_begin("##area_menu")) {
    ImGui::TextDisabled("Area");
    ImGui::Separator();
    if (ui_menu_item("Vertical Split")) {
      area.split_request = AreaSplit::Vertical;
    }
    if (ui_menu_item("Horizontal Split")) {
      area.split_request = AreaSplit::Horizontal;
    }
    ImGui::Separator();
    if (ui_menu_item("Close Area")) {
      area.open = false;
    }
    ui_menu_end();
  }
}

/* Each editor type's icon (scripts/icons). */
static const char *editor_type_icon(EditorType type)
{
  switch (type) {
    case EditorType::Viewport:
      return "editor_viewport";
    case EditorType::Properties:
      return "editor_properties";
    case EditorType::Layers:
      return "editor_layers";
    case EditorType::Timeline:
      return "editor_timeline";
    case EditorType::TextEditor:
      return "editor_texteditor";
    case EditorType::Console:
      return "editor_console";
    case EditorType::Info:
      return "editor_info";
    case EditorType::AssetShelf:
      return "editor_assetshelf";
    case EditorType::PathTiming:
      return "editor_pathtiming";
  }
  return "editor_viewport";
}

void area_header_begin(Area &area)
{
  const ImGuiWindow *window = ImGui::GetCurrentWindow();
  const ImGuiStyle &st = ImGui::GetStyle();
  /* The window's padding is above its first line; the row goes the line spacing below the window's top instead. */
  const float top = window->DC.CursorStartPos.y - st.WindowPadding.y + st.ItemSpacing.y;
  ImGui::SetCursorScreenPos(ImVec2(ImGui::GetCursorScreenPos().x, std::round(top)));
  header_row_begin("header", ImVec2(window->Pos.x, std::round(top)),
                   ImVec2(window->InnerRect.Max.x, std::round(top) + ImGui::GetFrameHeight()),
                   ImGui::GetColorU32(ImGuiCol_WindowBg));
  area_editor_type_menu(area);
}

void area_header_end()
{
  header_row_end(ImGui::GetStyle().WindowPadding.x);
}

/* An editor-type menu at the start of every area header: the editor's icon and a small arrow on a dark
 * button, the name in its tooltip; the menu lists every type with its icon and name. */
void area_editor_type_menu(Area &area)
{
  area_grip(area);
  ImGui::SameLine(0.0f, 0.0f);
  const float h = ImGui::GetFrameHeight();
  const float icon = std::round(ui_space(14.0f)), arrow = std::round(ui_space(8.0f));
  const float pad_l = std::round(ui_space(6.0f)), pad_r = std::round(ui_space(5.0f)), gap = std::round(ui_space(3.0f));
  const ImVec2 at = ImFloor(ImGui::GetCursorScreenPos());
  ImGui::SetCursorScreenPos(at);
  const bool pressed = ImGui::InvisibleButton("##editor_type", ImVec2(pad_l + icon + gap + arrow + pad_r, h));
  const bool hovered = ImGui::IsItemHovered();
  const ImRect r(ImGui::GetItemRectMin(), ImGui::GetItemRectMax());
  if (ImGui::IsItemHovered(ImGuiHoveredFlags_DelayNormal)) {
    ImGui::SetTooltip("%s", editor_type_label(area.type));
  }
  const ImGuiID popup = ImGui::GetID("##editor_type_menu");
  if (pressed) {
    ImGui::OpenPopup(popup);
  }
  const bool open = ImGui::IsPopupOpen(popup, 0);
  ImDrawList *dl = ImGui::GetWindowDrawList();
  dl->AddRectFilled(r.Min, r.Max, open ? ui_col(UiColor::AccentFill) : hovered ? ui_col(UiColor::FieldPickerHover)
                                                                          : ui_col(UiColor::FieldDark),
                    ImGui::GetStyle().FrameRounding);
  const ImU32 text = ui_col(UiColor::Text);
  ui_icon(dl, editor_type_icon(area.type), ImVec2(r.Min.x + pad_l, r.Min.y + std::round((h - icon) * 0.5f)), icon, text);
  ui_icon(dl, "arrow_down", ImVec2(r.Min.x + pad_l + icon + gap, r.Min.y + std::round((h - arrow) * 0.5f)), arrow, text);

  /* The menu: a margin round the rows, each row a field tall with the icon and name set in from its edges. */
  const float menu_pad = std::round(ui_space(5.0f)), row_pad = std::round(ui_space(6.0f));
  const float icon_gap = std::round(ui_space(7.0f));
  ui_popover_under(r.Min.x, r.Max.y, 0.0f);
  ImGui::PushStyleVar(ImGuiStyleVar_WindowPadding, ImVec2(menu_pad, menu_pad));
  const bool menu = ImGui::BeginPopupEx(popup, ImGuiWindowFlags_AlwaysAutoResize | ImGuiWindowFlags_NoTitleBar |
                                                   ImGuiWindowFlags_NoSavedSettings | ImGuiWindowFlags_NoMove);
  ImGui::PopStyleVar();
  if (menu) {
    ui_popup_is_menu();
    ui_popover_fit();
    ImGui::PushStyleVar(ImGuiStyleVar_ItemSpacing, ImVec2(0.0f, 0.0f));
    ImGui::PushStyleVar(ImGuiStyleVar_SelectableTextAlign, ImVec2(0.0f, 0.5f));
    const float row_w = row_pad + icon + icon_gap + ImGui::CalcTextSize("Python Console").x + row_pad;
    for (EditorType type : EDITOR_TYPES) {
      ImGui::PushID(int(type));
      const ImVec2 row = ImGui::GetCursorScreenPos();
      if (ImGui::Selectable("##type", type == area.type, 0, ImVec2(row_w, h))) {
        area.type = type;
      }
      ImDrawList *mdl = ImGui::GetWindowDrawList();
      ui_icon(mdl, editor_type_icon(type), ImVec2(row.x + row_pad, row.y + std::round((h - icon) * 0.5f)), icon, text);
      mdl->AddText(ImVec2(row.x + row_pad + icon + icon_gap, row.y + std::round((h - ImGui::GetFontSize()) * 0.5f)), text,
                   editor_type_label(type));
      ImGui::PopID();
    }
    ImGui::PopStyleVar(2);
    ImGui::EndPopup();
  }
}

void AreasDrawn::add(int id)
{
  if (ui_frame != ImGui::GetFrameCount()) {
    ui_frame = ImGui::GetFrameCount();
    before = std::move(now);
    now.clear();
  }
  now.push_back(id);
}

bool AreasDrawn::elsewhere(int &owner, int id) const
{
  if (owner == id) {
    return false;
  }
  for (const std::vector<int> *drawn : {&now, &before}) {
    if (std::find(drawn->begin(), drawn->end(), owner) != drawn->end()) {
      return true;
    }
  }
  owner = id;
  return false;
}

bool AreasDrawn::last(int id) const
{
  return before.empty() || before.back() == id;
}

bool area_draw(Area &area, Context &C)
{
  /* The viewport, timeline and Properties (its tabs down the left edge) draw edge to edge with their own header
   * layout. */
  const bool full_bleed = area.type == EditorType::Viewport || area.type == EditorType::Timeline ||
                          area.type == EditorType::Properties;
  if (full_bleed) {
    ImGui::PushStyleVar(ImGuiStyleVar_WindowPadding, ImVec2(0, 0));
  }
  /* No tab above the area: the header's grip and editor dropdown do that job.
   * Areas can split one another but never stack in the same spot, since without tabs a
   * stacked area would be hidden. */
  ImGuiWindowClass window_class;
  window_class.DockNodeFlagsOverrideSet = ImGuiDockNodeFlags_NoTabBar | ImGuiDockNodeFlags_NoWindowMenuButton |
                                          ImGuiDockNodeFlags_NoCloseButton | ImGuiDockNodeFlags_NoDockingOverMe |
                                          ImGuiDockNodeFlags_NoDockingOverOther;
  ImGui::SetNextWindowClass(&window_class);
  /* No title bar even while floating: the area is moved by its grip. */
  ImGuiWindowFlags flags = ImGuiWindowFlags_NoTitleBar | ImGuiWindowFlags_NoCollapse;
  /* Path Timing scrolls only when the area is too short for its graph at its least and the settings under it (the
   * wheel over the graph zooms it, which owns the wheel there). */
  if (full_bleed) {
    flags |= ImGuiWindowFlags_NoScrollbar | ImGuiWindowFlags_NoScrollWithMouse;
  }
  if (area.place_w > 0.0f) {
    ImGui::SetNextWindowPos(ImVec2(area.place_x, area.place_y));
    ImGui::SetNextWindowSize(ImVec2(area.place_w, area.place_h));
    area.place_w = area.place_h = 0.0f;
  }
  const bool visible = ImGui::Begin(area.window_name().c_str(), &area.open, flags);
  if (full_bleed) {
    ImGui::PopStyleVar();
  }
  /* Which keymap the keys go to. An item of this area's own being pressed (a click in the viewport, its last frame
   * the one the button comes up in) doesn't take the mouse away from it: G pressed right after clicking a point is
   * the viewport's, not lost to the window's keymap. */
  const ImGuiWindow *active_in = GImGui->ActiveIdWindow;
  const bool own_active = active_in && active_in->RootWindow == ImGui::GetCurrentWindow()->RootWindow;
  const bool hovered = ImGui::IsWindowHovered(ImGuiHoveredFlags_RootAndChildWindows |
                                              (own_active ? ImGuiHoveredFlags_AllowWhenBlockedByActiveItem : 0));

  C.drawing_area = editor_keymap_name(area.type);
  if (visible) {
    switch (area.type) {
      case EditorType::Viewport:
        viewport_draw(area, C);
        break;
      case EditorType::Timeline:
        timeline_draw(area, C);
        break;
      case EditorType::AssetShelf:
        asset_shelf_draw(area, C);
        break;
      case EditorType::PathTiming:
        path_timing_draw(area, C);
        break;
      case EditorType::TextEditor:
        text_editor_draw(area, C);
        break;
      case EditorType::Console:
        console_draw(area, C);
        break;
      case EditorType::Layers:
        layers_draw(area, C);
        break;
      case EditorType::Properties:
        properties_draw(area, C);
        break;
      case EditorType::Info:
        area_header_begin(area);
        area_header_end();
        ImGui::Separator();
        info_draw();
        break;
    }
  }
  C.drawing_area.clear();
  ImGui::End();
  return hovered;
}

}  // namespace oanim

namespace oanim {

/* --- Menus at the mouse, with memory (see ui_menu_begin) -------------------------------------- */

namespace {

struct MenuPlace {
  ImVec2 mouse;
  int frame = 0;
  bool has_pos = false;
  ImVec2 pos;
};

struct OpenMenu {
  std::string key;
  ImGuiID popup = 0;
  ImGuiWindow *window = nullptr;
  /* Where its first item and the remembered one sit, down from the menu's top (-1: not seen). */
  float first_y = -1.0f, last_y = -1.0f;
  /* The submenu open inside it, whose choices count as choosing it. */
  std::string sub;
};

std::map<std::string, std::string> g_menu_last;
std::map<ImGuiID, MenuPlace> g_menu_place;
std::vector<OpenMenu> g_open_menus;

void menu_note(const std::string &label, float center_y)
{
  if (g_open_menus.empty() || ImGui::GetCurrentWindow() != g_open_menus.back().window) {
    return;
  }
  OpenMenu &m = g_open_menus.back();
  const float y = center_y - m.window->Pos.y;
  if (m.first_y < 0.0f) {
    m.first_y = y;
  }
  if (g_menu_last[m.key] == label) {
    m.last_y = y;
  }
}

void menu_choose(const std::string &label)
{
  if (g_open_menus.empty()) {
    return;
  }
  OpenMenu &m = g_open_menus.back();
  g_menu_last[m.key] = ImGui::GetCurrentWindow() == m.window || m.sub.empty() ? label : m.sub;
}

}  // namespace

bool ui_menu_begin(const char *id)
{
  const ImGuiID popup = ImGui::GetID(id);
  /* Once placed, it stays put (ImGui would otherwise place it again as it first shows). */
  if (const auto it = g_menu_place.find(popup); it != g_menu_place.end() && it->second.has_pos && ImGui::IsPopupOpen(id)) {
    ImGui::SetNextWindowPos(it->second.pos);
  }
  if (!ImGui::BeginPopup(id)) {
    return false;
  }
  if (ImGui::IsWindowAppearing()) {
    g_menu_place[popup] = {ImGui::GetIO().MousePos, ImGui::GetFrameCount(), false, {}};
  }
  OpenMenu m;
  m.key = id;
  m.popup = popup;
  m.window = ImGui::GetCurrentWindow();
  g_open_menus.push_back(std::move(m));
  return true;
}

bool ui_menu_item(const char *label, const char *shortcut, bool selected, bool enabled)
{
  const bool chosen = ImGui::MenuItem(label, shortcut, selected, enabled);
  menu_note(label, (ImGui::GetItemRectMin().y + ImGui::GetItemRectMax().y) * 0.5f);
  if (chosen) {
    menu_choose(label);
  }
  return chosen;
}

bool ui_submenu_begin(const char *label, bool enabled)
{
  /* Its row, measured before it opens (once open, the submenu's window is the current one). */
  menu_note(label, ImGui::GetCursorScreenPos().y + ImGui::GetTextLineHeight() * 0.5f);
  const bool open = ImGui::BeginMenu(label, enabled);
  if (open && !g_open_menus.empty()) {
    g_open_menus.back().sub = label;
  }
  return open;
}

void ui_submenu_end()
{
  ImGui::EndMenu();
  if (!g_open_menus.empty()) {
    g_open_menus.back().sub.clear();
  }
}

void ui_menu_end()
{
  if (!g_open_menus.empty()) {
    const OpenMenu m = g_open_menus.back();
    g_open_menus.pop_back();
    MenuPlace &place = g_menu_place[m.popup];
    /* Placed over its first frames (the first is hidden while ImGui sizes it): the remembered item,
     * else the first, under where the mouse was when it opened, a little in from the left. */
    const float y = m.last_y >= 0.0f ? m.last_y : m.first_y;
    /* A dropdown stays against its button (ui_dropdowns_place). */
    if (y >= 0.0f && ImGui::GetFrameCount() <= place.frame + 1 && !g_dropdown_buttons.contains(m.popup)) {
      const ImGuiViewport *vp = ImGui::GetMainViewport();
      const ImVec2 size = m.window->Size;
      ImVec2 pos(place.mouse.x - 24.0f, place.mouse.y - y);
      pos.x = std::clamp(pos.x, vp->WorkPos.x, std::max(vp->WorkPos.x, vp->WorkPos.x + vp->WorkSize.x - size.x));
      pos.y = std::clamp(pos.y, vp->WorkPos.y, std::max(vp->WorkPos.y, vp->WorkPos.y + vp->WorkSize.y - size.y));
      place.pos = pos;
      place.has_pos = true;
      ImGui::SetWindowPos(pos);
    }
  }
  ImGui::EndPopup();
}

/* A scroll bar for panels (Properties, the asset shelf), faded by the mouse's distance: drawn over the right edge so the panels keep their width
 * when it shows (the window is begun with ImGuiWindowFlags_NoScrollbar). Away from it only the thumb shows, thin and
 * faint (#545454 at 40%, no track); as the mouse comes within 26 pixels across it fades in and widens, and over it,
 * or dragging it, it is at full strength and width with its track (#222222 at 25%). Dragging the thumb scrolls; a press beside it brings
 * it there. overlay_scrollbar_y is called first in the window (its scroll range is the last frame's) and puts the
 * cursor back where the content starts; overlay_scrollbar_y_draw last, over the panels. */
struct OverlayScrollbar {
  bool shown = false;
  ImVec2 track_min, track_max, thumb_min, thumb_max;
  float fade = 0.0f;
  bool active = false;
};
static OverlayScrollbar g_overlay_scrollbar; /* one window at a time: begun and drawn in the same window */

void ui_overlay_scrollbar_y(float strip_w)
{
  OverlayScrollbar &bar = g_overlay_scrollbar;
  bar.shown = false;
  const float scroll_max = ImGui::GetScrollMaxY();
  if (scroll_max <= 0.0f) {
    return;
  }
  const ImVec2 wpos = ImGui::GetWindowPos(), wsize = ImGui::GetWindowSize();
  /* V2D_SCROLL_MIN_WIDTH to V2D_SCROLL_WIDTH, less the edge pad. */
  const float edge = std::round(ui_space(2.0f));
  const float least_w = std::round(ui_space(5.0f)) + 2.0f, most_w = std::round(ui_space(9.0f)) + 2.0f;
  const float right = wpos.x + wsize.x;
  const float top = wpos.y + edge, track_h = wsize.y - 2.0f * edge;
  const float thumb_h = std::min(track_h, std::max(std::round(ui_space(30.0f)), track_h * wsize.y / (wsize.y + scroll_max)));
  const float travel = std::max(1.0f, track_h - thumb_h);
  const float thumb_y = top + travel * std::clamp(ImGui::GetScrollY() / scroll_max, 0.0f, 1.0f);
  ImGui::PushClipRect(wpos, ImVec2(right, wpos.y + wsize.y), false);
  const ImVec2 cursor = ImGui::GetCursorScreenPos();
  /* The press zone isn't content: it sits where the view is, so counted it would keep the content reaching the
   * view's bottom (the bar never going once the panels are shorter, and a drag scrolling on past the end). */
  ImGuiWindow *window = ImGui::GetCurrentWindow();
  const ImVec2 content_max = window->DC.CursorMaxPos, ideal_max = window->DC.IdealMaxPos;
  /* In a strip of its own (the asset shelf's), the whole strip takes presses and the bar lies in its middle. */
  const float press_w = strip_w > 0.0f ? strip_w : most_w;
  ImGui::SetCursorScreenPos(ImVec2(right - press_w, top));
  ImGui::InvisibleButton("##overlay_vscroll", ImVec2(press_w, track_h));
  window->DC.CursorMaxPos = content_max;
  window->DC.IdealMaxPos = ideal_max;
  const bool hovered = ImGui::IsItemHovered(ImGuiHoveredFlags_AllowWhenBlockedByActiveItem);
  bar.active = ImGui::IsItemActive();
  static float grab = 0.0f;
  const ImVec2 mouse = ImGui::GetIO().MousePos;
  if (ImGui::IsItemActivated()) {
    const bool on_thumb = mouse.y >= thumb_y && mouse.y <= thumb_y + thumb_h;
    grab = on_thumb ? mouse.y - thumb_y : thumb_h * 0.5f;
  }
  float shown_y = thumb_y;
  if (bar.active) {
    shown_y = std::clamp(mouse.y - grab, top, top + travel);
    ImGui::SetScrollY(std::round((shown_y - top) / travel * scroll_max));
  }
  ImGui::PopClipRect();
  ImGui::SetCursorScreenPos(cursor);
  /* Fades in by the mouse's distance across from the bar, while it's over the editor (V2D_SCROLL_HIDE_HEIGHT). */
  const bool over = ImGui::IsWindowHovered(ImGuiHoveredFlags_ChildWindows | ImGuiHoveredFlags_AllowWhenBlockedByActiveItem);
  float fade = 0.0f;
  if (bar.active || hovered) {
    fade = 1.0f;
  }
  else if (over) {
    fade = 1.0f - std::clamp((right - press_w - mouse.x) / ui_space(26.0f), 0.0f, 1.0f);
  }
  const float w = least_w + (most_w - least_w) * fade - edge;
  bar.shown = true;
  bar.fade = fade;
  const float bar_right = strip_w > 0.0f ? std::round(right - strip_w * 0.5f + w * 0.5f) : right - edge;
  bar.track_min = ImVec2(bar_right - w, top);
  bar.track_max = ImVec2(bar_right, top + track_h);
  bar.thumb_min = ImVec2(bar.track_min.x, shown_y);
  bar.thumb_max = ImVec2(bar.track_max.x, shown_y + thumb_h);
}

void ui_overlay_scrollbar_y_draw()
{
  const OverlayScrollbar &bar = g_overlay_scrollbar;
  if (!bar.shown) {
    return;
  }
  ImDrawList *dl = ImGui::GetWindowDrawList();
  dl->PushClipRect(ImGui::GetWindowPos(), ImGui::GetWindowPos() + ImGui::GetWindowSize(), false);
  const float rad = (bar.track_max.x - bar.track_min.x) * 0.5f;
  if (bar.fade > 0.0f) {
    dl->AddRectFilled(bar.track_min, bar.track_max, ui_col(UiColor::ScrollTrack, int(0.25f * 255.0f * bar.fade)), rad);
  }
  dl->AddRectFilled(bar.thumb_min, bar.thumb_max,
                    ui_col(bar.active ? UiColor::OverlayScrollThumbActive : UiColor::OverlayScrollThumb,
                           int(255.0f * (0.4f + 0.6f * bar.fade))),
                    rad);
  dl->PopClipRect();
}

}  // namespace oanim
