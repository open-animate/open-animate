#include "editors/text_tool.hh"

#include <algorithm>
#include <cmath>
#include <string>
#include <vector>

#include "core/log.hh"
#include "data/document.hh"
#include "data/text.hh"
#include "editors/text_panel.hh"
#include "ops/undo.hh"
#include "text/text_layer.hh"
#include "text/text_outline.hh"
#include "wm/context.hh"
#include "ui/theme.hh"
#include "ui/ui_colors.hh"

#include "imgui_internal.h"

namespace oanim {

namespace {

struct Editing {
  uint64_t layer = 0;
  /* The viewport it began in (viewport_here), which has the caret and the keyboard: each viewport open comes by here. */
  ImGuiID viewport = 0;
  /* The caret, and where the selection began (the same: nothing selected). */
  int cursor = 0;
  int anchor = 0;
  /* The text when typing began, and before each change since, with the caret and what was selected (Ctrl Z steps back through
   * them), and what it stepped back from (Ctrl Shift Z). */
  TextSettings before;
  struct Step {
    TextSettings text;
    int cursor = 0, anchor = 0;
  };
  std::vector<Step> history, undone;
  /* The undo steps made when `before` was taken: a step made since (a style set in the Text tab) holds the text. */
  uint64_t steps = 0;
  bool focus = false;
  int focus_wait = 0;
  /* The Text tab has the mouse or the keyboard (its fields, a list or colour picker of theirs, the eyedropper): what is
   * picked here stays, for the style to be set on, and the keyboard comes back once it is done. */
  bool in_panel = false;
  /* Nothing there had them a frame ago either: a field left by a click writes its value only after this is drawn. */
  bool panel_idle = false;
  /* The text as that began: what Ctrl Z here goes back to from a style set there. */
  TextSettings panel_before;
  bool selecting = false;
  double blink_from = 0.0;
};

Editing g_edit;

/* The viewport being drawn: its window's id. */
ImGuiID viewport_here()
{
  return ImGui::GetCurrentWindow()->RootWindow->ID;
}

}  // namespace

bool text_tool_editing(uint64_t *r_layer, int *r_from, int *r_to)
{
  if (g_edit.layer == 0) {
    return false;
  }
  if (r_layer) {
    *r_layer = g_edit.layer;
  }
  if (r_from) {
    *r_from = std::min(g_edit.cursor, g_edit.anchor);
  }
  if (r_to) {
    *r_to = std::max(g_edit.cursor, g_edit.anchor);
  }
  return true;
}

void text_tool_finish(Context &C)
{
  if (g_edit.layer == 0) {
    return;
  }
  Document &doc = *C.document;
  const uint64_t id = g_edit.layer;
  const TextSettings before = g_edit.before;
  g_edit = {};
  C.wm->text_editing = false;
  const Layer *layer = layer_find(doc, id);
  if (layer && layer->is_text() && !(layer->text == before)) {
    document_sync_text(doc);
    C.undo->push("Edit Text", doc);
  }
}

void text_tool_record(Context &C)
{
  const Layer *layer = g_edit.layer ? layer_find(*C.document, g_edit.layer) : nullptr;
  if (layer && layer->is_text() && !(layer->text == g_edit.before)) {
    document_sync_text(*C.document);
    C.undo->push("Edit Text", *C.document);
    g_edit.before = layer->text;
    g_edit.steps = C.undo->step_changes();
  }
}

/* Typing ended by a press elsewhere. What a field of the Text tab has changed so far is no typing: the same press leaves
 * the field, which makes its own step. */
static void finish_pressed_away(Context &C)
{
  if (const Layer *layer = g_edit.in_panel ? layer_find(*C.document, g_edit.layer) : nullptr; layer && layer->is_text()) {
    g_edit.before = layer->text;
  }
  text_tool_finish(C);
}

static bool is_space(char16_t c)
{
  return c == u' ' || c == u'\n' || c == u'\t';
}

/* Positions a step left or right: a letter (a surrogate pair whole), or with `word` to the start or end
 * of a word. */
static int step(const std::u16string &s, int pos, int dir, bool word)
{
  const int n = int(s.size());
  if (!word) {
    pos += dir;
    if (pos > 0 && pos < n && s[size_t(pos)] >= 0xDC00 && s[size_t(pos)] <= 0xDFFF) {
      pos += dir;
    }
    return std::clamp(pos, 0, n);
  }
  if (dir < 0) {
    while (pos > 0 && is_space(s[size_t(pos - 1)])) {
      pos--;
    }
    while (pos > 0 && !is_space(s[size_t(pos - 1)])) {
      pos--;
    }
  }
  else {
    while (pos < n && !is_space(s[size_t(pos)])) {
      pos++;
    }
    while (pos < n && is_space(s[size_t(pos)])) {
      pos++;
    }
  }
  return pos;
}

static void begin(Context &C, Layer &layer, int pos)
{
  if (g_edit.layer != layer.id) {
    text_tool_finish(C);
    g_edit = {};
    g_edit.layer = layer.id;
    g_edit.before = layer.text;
    g_edit.steps = C.undo->step_changes();
  }
  g_edit.viewport = viewport_here();
  g_edit.cursor = g_edit.anchor = pos;
  g_edit.focus = true;
  g_edit.blink_from = ImGui::GetTime();
  C.wm->text_editing = true;
}

/* The active layer when it is text the mouse is over (its lines' box, a few pixels wider), and the
 * mouse in its space. */
static Layer *active_text_under(Document &doc, float2 p, float slack, float2 *r_local)
{
  Layer *layer = document_active_layer(doc);
  if (!layer || !layer->is_text() || layer->locked || !layer->shown()) {
    return nullptr;
  }
  const Transform2D to_layer = layer_world_transform(doc, layer->id).inverted();
  const float2 q = to_layer.apply(p);
  const float s = slack * to_layer.scale();
  const TextBox box = text_bounds(layer->text);
  if (q.x >= box.min.x - s && q.x <= box.max.x + s && q.y >= box.min.y - s && q.y <= box.max.y + s) {
    *r_local = q;
    return layer;
  }
  return nullptr;
}

bool text_editing_wanted(Context &C, const TextToolView &, bool)
{
  /* Typing goes on until it's finished; the Edit Text tool has the viewport while a text layer is active. */
  const Layer *active = document_active_layer(*C.document);
  return g_edit.layer != 0 || (C.wm->tool_settings.tool == Tool::EditText && active && active->is_text());
}

void text_editing_begin_at(Context &C, const TextToolView &view, ImVec2 mouse)
{
  Layer *layer = document_active_layer(*C.document);
  if (!layer || !layer->is_text() || layer->locked) {
    return;
  }
  const float2 local = layer_world_transform(*C.document, layer->id).inverted().apply(view.to_document(mouse));
  begin(C, *layer, text_hit(layer->text, local));
}

namespace {

/* A side handle of the Edit Text tool being dragged: the text's lines wrap where it is. */
struct WrapDrag {
  bool active = false;
  /* Past a click's few pixels: only then does anything change. */
  bool moved = false;
  int side = 0;
  uint64_t layer = 0;
  /* The viewport it began in: another shows the same place elsewhere under the mouse. */
  ImGuiID viewport = 0;
  float2 position;
  float box_width = 0.0f;
  Transform2D parent, world;
  float2 lo, hi;
  /* Where its edges are now (the layer's space as the drag began). */
  float left = 0.0f, right = 0.0f;
};
WrapDrag g_wrap;

}  // namespace

ImGuiID text_tool_viewport()
{
  return g_edit.layer != 0 ? g_edit.viewport : g_wrap.active ? g_wrap.viewport : 0;
}

void text_tool_viewport_gone(Context &C)
{
  text_tool_finish(C);
  if (g_wrap.active) {
    const bool moved = g_wrap.moved;
    g_wrap = {};
    if (moved) {
      C.undo->push("Text Box Width", *C.document);
    }
  }
}

/* The handles: bars a text box's edges are, dots on point text's ends. */
static void wrap_handles_draw(const TextToolView &view, ImDrawList *dl, const Transform2D &world, float left, float right,
                              float mid, int lit)
{
  for (const int side : {-1, 1}) {
    const ImVec2 p = view.to_screen(world.apply({side < 0 ? left : right, mid}));
    const ImU32 fill = lit == side ? ui_col(UiColor::CanvasTextHandleLit) : ui_col(UiColor::CanvasTextHandle);
    dl->AddRectFilled(ImVec2(p.x - 3.5f, p.y - 8.5f), ImVec2(p.x + 3.5f, p.y + 8.5f), ui_col(UiColor::CanvasTextHandleBack), 2.0f);
    dl->AddRectFilled(ImVec2(p.x - 2.5f, p.y - 7.5f), ImVec2(p.x + 2.5f, p.y + 7.5f), fill, 1.5f);
  }
}

/* The Edit Text tool's handles: one each side of the text, halfway up. Dragging one wraps the lines at
 * that width (point text becomes a text box, its left edge where the text's was), double-clicking one
 * makes it point text again; Esc or a right click puts back a drag. True while one has the mouse. */
static bool wrap_handles(Context &C, Layer &layer, const TextToolView &view, bool hovered, ImDrawList *dl)
{
  Document &doc = *C.document;
  ImGuiIO &io = ImGui::GetIO();
  if (g_wrap.active && g_wrap.viewport != viewport_here()) {
    /* Dragged in another viewport. */
    if (doc.overlays.show) {
      const TextBox box = text_bounds(layer.text);
      wrap_handles_draw(view, dl, layer_world_transform(doc, layer.id), box.min.x, box.max.x,
                        (box.min.y + box.max.y) * 0.5f, 0);
    }
    return false;
  }
  const Transform2D world = g_wrap.active ? g_wrap.world : layer_world_transform(doc, layer.id);
  const TextBox box = text_bounds(layer.text);
  const float2 lo = g_wrap.active ? g_wrap.lo : box.min, hi = g_wrap.active ? g_wrap.hi : box.max;
  const float mid = (lo.y + hi.y) * 0.5f;
  int over = 0;
  for (const int side : {-1, 1}) {
    const ImVec2 p = view.to_screen(world.apply({side < 0 ? lo.x : hi.x, mid}));
    if (std::fabs(io.MousePos.x - p.x) <= 7.0f && std::fabs(io.MousePos.y - p.y) <= 9.0f) {
      over = side;
    }
  }
  if (hovered && over != 0 && !g_wrap.active) {
    ImGui::SetMouseCursor(ImGuiMouseCursor_ResizeEW);
    if (layer.reference_source != 0) {
      /* A live copy's box is its original's: nothing to drag here (its place alone would move). */
      if (ImGui::IsMouseClicked(ImGuiMouseButton_Left)) {
        report_banner(ReportType::Warning, "\"" + layer.name + "\": a copy's text box follows its original (Break Reference to "
                                           "change it)");
      }
      return true;
    }
    if (ImGui::IsMouseDoubleClicked(ImGuiMouseButton_Left)) {
      /* Point text again: no wrapping, its left edge kept where it is. */
      if (layer.text.box_width > 0.0f) {
        text_tool_record(C);
        const Transform2D parent = world * layer.local_transform().inverted();
        layer.text.box_width = 0.0f;
        const float new_left = text_bounds(layer.text).min.x;
        layer.position = parent.inverted().apply(world.apply({lo.x - new_left, 0.0f}));
        document_sync_text(doc);
        C.undo->push("Point Text", doc);
      }
      return true;
    }
    if (ImGui::IsMouseClicked(ImGuiMouseButton_Left)) {
      g_wrap = {true, false, over, layer.id, viewport_here(), layer.position, layer.text.box_width,
                world * layer.local_transform().inverted(), world, lo, hi, lo.x, hi.x};
    }
  }
  const bool put_back = ImGui::IsKeyPressed(ImGuiKey_Escape, false) || ImGui::IsMouseClicked(ImGuiMouseButton_Right);
  if (g_wrap.active && (g_wrap.layer != layer.id || put_back)) {
    if (g_wrap.moved && g_wrap.layer == layer.id) {
      layer.text.box_width = g_wrap.box_width;
      layer.position = g_wrap.position;
      document_sync_text(doc);
    }
    g_wrap = {};
    return true;
  }
  if (g_wrap.active && !g_wrap.moved) {
    g_wrap.moved = ImGui::IsMouseDragPastThreshold(ImGuiMouseButton_Left);
    if (g_wrap.moved) {
      /* What was typed is a step of its own, before the width's. */
      text_tool_record(C);
    }
    if (!g_wrap.moved && !ImGui::IsMouseDown(ImGuiMouseButton_Left)) {
      g_wrap = {};
    }
  }
  if (g_wrap.active && g_wrap.moved) {
    /* The edge dragged follows the mouse, the other stays; the box starts at its left edge. */
    const float2 m = g_wrap.world.inverted().apply(view.to_document(io.MousePos));
    const float least = 0.02f;
    const float left = g_wrap.side < 0 ? std::min(m.x, g_wrap.hi.x - least) : g_wrap.lo.x;
    const float right = g_wrap.side > 0 ? std::max(m.x, g_wrap.lo.x + least) : g_wrap.hi.x;
    layer.text.box_width = right - left;
    g_wrap.left = left;
    g_wrap.right = right;
    layer.position = g_wrap.parent.inverted().apply(g_wrap.world.apply({left, 0.0f}));
    document_sync_text(doc);
    if (!ImGui::IsMouseDown(ImGuiMouseButton_Left)) {
      g_wrap = {};
      C.undo->push("Text Box Width", doc);
    }
  }
  if (doc.overlays.show) {
    wrap_handles_draw(view, dl, world, g_wrap.active ? g_wrap.left : lo.x, g_wrap.active ? g_wrap.right : hi.x, mid,
                      g_wrap.active ? g_wrap.side : over);
  }
  return g_wrap.active || (hovered && over != 0);
}

static int typed_filter(ImGuiInputTextCallbackData *data)
{
  auto *typed = static_cast<std::u16string *>(data->UserData);
  const ImWchar c = data->EventChar;
  if (c == '\r' || c == '\n') {
    typed->push_back(u'\n');
  }
  else if (c >= 32 && c != 127) {
    /* (An emoji is two in UTF-16.) */
    if (c >= 0x10000) {
      typed->push_back(char16_t(0xD800 + ((c - 0x10000) >> 10)));
      typed->push_back(char16_t(0xDC00 + ((c - 0x10000) & 0x3FF)));
    }
    else {
      typed->push_back(char16_t(c));
    }
  }
  /* Taken here: the hidden field only collects what is typed. */
  return 1;
}

void text_editing_input(Context &C, const TextToolView &view, bool hovered, ImDrawList *dl)
{
  Document &doc = *C.document;
  ImGuiIO &io = ImGui::GetIO();
  const float2 mouse = view.to_document(io.MousePos);
  const float slack = 6.0f / std::max(view.zoom, 1e-6f);

  /* Typing ends when its layer goes or stops being the active one. */
  Layer *editing = g_edit.layer ? layer_find(doc, g_edit.layer) : nullptr;
  if (g_edit.layer && (!editing || !editing->is_text() || editing->id != doc.active_layer)) {
    text_tool_finish(C);
    editing = nullptr;
  }
  if (editing && C.undo->step_changes() != g_edit.steps) {
    /* A step made meanwhile holds the text as it is. */
    g_edit.before = editing->text;
    g_edit.steps = C.undo->step_changes();
  }

  if (editing && g_edit.viewport != viewport_here()) {
    /* Typed in another viewport, which has the caret and the keys. A press here ends that, then does what it does. */
    if (hovered && ImGui::IsMouseClicked(ImGuiMouseButton_Left)) {
      finish_pressed_away(C);
    }
    editing = nullptr;
  }

  /* --- The mouse. --- */
  /* The wrap handles first (the Edit Text tool's own). */
  if (C.wm->tool_settings.tool == Tool::EditText) {
    if (Layer *active = document_active_layer(doc);
        active && active->is_text() && !active->locked && (doc.overlays.show || g_wrap.active) &&
        wrap_handles(C, *active, view, hovered, dl))
    {
      if (!editing || g_wrap.active) {
        return;
      }
      /* The mouse only rests on one: typing goes on. */
      hovered = false;
    }
  }
  float2 local;
  Layer *under = hovered ? active_text_under(doc, mouse, slack, &local) : nullptr;
  if (under) {
    ImGui::SetMouseCursor(ImGuiMouseCursor_TextInput);
  }
  if (hovered && ImGui::IsMouseClicked(ImGuiMouseButton_Left)) {
    if (editing && under) {
      const int pos = text_hit(editing->text, local);
      if (ImGui::IsMouseDoubleClicked(ImGuiMouseButton_Left)) {
        const std::u16string s = utf8_to_utf16(text_string(editing->text));
        g_edit.anchor = step(s, std::min(pos + 1, int(s.size())), -1, true);
        g_edit.cursor = step(s, g_edit.anchor, 1, true);
        while (g_edit.cursor > g_edit.anchor && is_space(s[size_t(g_edit.cursor - 1)])) {
          g_edit.cursor--;
        }
      }
      else {
        g_edit.cursor = pos;
        if (!io.KeyShift) {
          g_edit.anchor = pos;
        }
        g_edit.selecting = true;
      }
      g_edit.focus = true;
      g_edit.blink_from = ImGui::GetTime();
    }
    else if (under) {
      begin(C, *under, text_hit(under->text, local));
      g_edit.selecting = true;
      editing = under;
    }
    else {
      /* A click away: typing is done. */
      finish_pressed_away(C);
      return;
    }
  }
  if (g_edit.selecting && editing) {
    if (ImGui::IsMouseDown(ImGuiMouseButton_Left)) {
      const Transform2D to_layer = layer_world_transform(doc, editing->id).inverted();
      g_edit.cursor = text_hit(editing->text, to_layer.apply(mouse));
    }
    else {
      g_edit.selecting = false;
    }
  }
  if (!editing) {
    if (under && doc.overlays.show) {
      /* What a click would type in: its lines' box, faint. */
      const Transform2D to_document = layer_world_transform(doc, under->id);
      const TextBox b = text_bounds(under->text);
      const ImVec2 q[4] = {view.to_screen(to_document.apply(b.min)),
                           view.to_screen(to_document.apply({b.max.x, b.min.y})),
                           view.to_screen(to_document.apply(b.max)),
                           view.to_screen(to_document.apply({b.min.x, b.max.y}))};
      dl->AddPolyline(q, 4, ui_col(UiColor::CanvasTextBoxOther), ImDrawFlags_Closed, 1.0f);
    }
    return;
  }

  /* --- The keys, through a hidden field that has the keyboard while typing (so the viewport's
   * shortcuts are letters, and an input method can show its candidates at the caret). --- */
  Layer &layer = *editing;
  const Transform2D to_document = layer_world_transform(doc, layer.id);
  const ImVec2 caret_top = view.to_screen(to_document.apply(text_caret(layer.text, g_edit.cursor).top));

  std::u16string typed;
  ImGui::PushStyleVar(ImGuiStyleVar_Alpha, 0.0f);
  const ImVec2 keep = ImGui::GetCursorScreenPos();
  ImGui::SetCursorScreenPos(caret_top);
  if (g_edit.focus) {
    ImGui::SetKeyboardFocusHere();
    g_edit.focus = false;
    /* The field has the keyboard from the next frame: until then it isn't lost. */
    g_edit.focus_wait = 3;
  }
  else if (g_edit.focus_wait > 0) {
    g_edit.focus_wait--;
  }
  static char sink[8] = {};
  sink[0] = '\0';
  ImGui::InputTextMultiline("##text_tool", sink, sizeof(sink), ImVec2(1.0f, 1.0f),
                            ImGuiInputTextFlags_CallbackCharFilter | ImGuiInputTextFlags_NoHorizontalScroll,
                            typed_filter, &typed);
  const bool has_keys = ImGui::IsItemActive();
  const bool menu_open = !ImGui::GetCurrentContext()->OpenPopupStack.empty();
  if (!text_panel_eyedropper() &&
      (ImGui::IsMouseClicked(ImGuiMouseButton_Left) || ImGui::IsMouseClicked(ImGuiMouseButton_Right) ||
       ImGui::IsMouseClicked(ImGuiMouseButton_Middle)))
  {
    if (text_panel_hovered()) {
      if (!g_edit.in_panel) {
        /* What was typed is a step of its own, before the style's (which the tab makes once it is settled: a press there
         * later, as each drag in the colour picker, would keep a colour half way). */
        text_tool_record(C);
        g_edit.in_panel = true;
        g_edit.panel_before = layer.text;
      }
    }
    else if (!hovered && !(g_edit.in_panel && menu_open)) {
      /* Pressed elsewhere: done now, before what is there acts and makes a step of its own. (A click that only closes the
       * Text tab's own list is still its; one on the text leaves the tab once its field has taken what was typed.) */
      finish_pressed_away(C);
      ImGui::SetCursorScreenPos(keep);
      ImGui::PopStyleVar();
      return;
    }
  }
  if (properties_words_typed()) {
    /* Its words are typed there now. */
    text_tool_finish(C);
    ImGui::SetCursorScreenPos(keep);
    ImGui::PopStyleVar();
    return;
  }
  const bool in_panel = g_edit.in_panel;
  const bool idle = in_panel && (ImGui::GetActiveID() == 0 || has_keys) && !menu_open && !text_panel_eyedropper() &&
                    !ImGui::IsAnyMouseDown() && !ImGui::IsMouseReleased(ImGuiMouseButton_Left);
  const bool settled = idle && g_edit.panel_idle;
  g_edit.panel_idle = idle && !settled;
  if (settled) {
    g_edit.in_panel = false;
    if (!(layer.text == g_edit.panel_before)) {
      g_edit.history.push_back({g_edit.panel_before, g_edit.cursor, g_edit.anchor});
      g_edit.undone.clear();
    }
    g_edit.focus = true;
    g_edit.focus_wait = 3;
  }
  ImGui::SetCursorScreenPos(keep);
  ImGui::PopStyleVar();

  const std::u16string s = utf8_to_utf16(text_string(layer.text));
  const int n = int(s.size());
  g_edit.cursor = std::clamp(g_edit.cursor, 0, n);
  g_edit.anchor = std::clamp(g_edit.anchor, 0, n);
  const int from = std::min(g_edit.cursor, g_edit.anchor), to = std::max(g_edit.cursor, g_edit.anchor);
  const bool shift = io.KeyShift, ctrl = io.KeyCtrl;
  const auto changed = [&]() {
    /* Unsaved from the first letter; its step comes as typing ends. */
    C.undo->mark_changed();
    g_edit.history.push_back({layer.text, g_edit.cursor, g_edit.anchor});
    g_edit.undone.clear();
    if (g_edit.history.size() > 200) {
      g_edit.history.erase(g_edit.history.begin());
    }
  };
  const auto replace = [&](int a, int b, const std::u16string &with) {
    changed();
    text_replace(layer.text, a, b, utf16_to_utf8(with));
    g_edit.cursor = g_edit.anchor = a + int(with.size());
    g_edit.blink_from = ImGui::GetTime();
  };
  const auto move = [&](int pos) {
    g_edit.cursor = std::clamp(pos, 0, n);
    if (!shift) {
      g_edit.anchor = g_edit.cursor;
    }
    g_edit.blink_from = ImGui::GetTime();
  };
  const auto pressed = [](ImGuiKey key) { return ImGui::IsKeyPressed(key, true); };

  if (in_panel) {
    /* The keys are the Text tab's. */
  }
  else if (!typed.empty()) {
    replace(from, to, typed);
  }
  else if (pressed(ImGuiKey_Escape) || ImGui::IsKeyPressed(ImGuiKey_Tab, false)) {
    /* Esc: done typing, back to moving the layer (as double-clicking it began typing). */
    const bool esc = ImGui::IsKeyPressed(ImGuiKey_Escape, false);
    text_tool_finish(C);
    if (esc && C.wm->tool_settings.tool == Tool::EditText) {
      C.wm->tool_settings.tool = Tool::TransformLayer;
    }
    return;
  }
  else if (pressed(ImGuiKey_Backspace)) {
    if (from != to) {
      replace(from, to, u"");
    }
    else if (from > 0) {
      replace(step(s, from, -1, ctrl), from, u"");
    }
  }
  else if (pressed(ImGuiKey_Delete)) {
    if (from != to) {
      replace(from, to, u"");
    }
    else if (from < n) {
      replace(from, step(s, from, 1, ctrl), u"");
    }
  }
  else if (pressed(ImGuiKey_LeftArrow)) {
    move(from != to && !shift ? from : step(s, g_edit.cursor, -1, ctrl));
  }
  else if (pressed(ImGuiKey_RightArrow)) {
    move(from != to && !shift ? to : step(s, g_edit.cursor, 1, ctrl));
  }
  else if (pressed(ImGuiKey_UpArrow)) {
    move(text_line_step(layer.text, g_edit.cursor, -1));
  }
  else if (pressed(ImGuiKey_DownArrow)) {
    move(text_line_step(layer.text, g_edit.cursor, 1));
  }
  else if (pressed(ImGuiKey_Home)) {
    move(ctrl ? 0 : text_line_start(layer.text, g_edit.cursor));
  }
  else if (pressed(ImGuiKey_End)) {
    move(ctrl ? n : text_line_end(layer.text, g_edit.cursor));
  }
  else if (ctrl && ImGui::IsKeyPressed(ImGuiKey_A, false)) {
    g_edit.anchor = 0;
    g_edit.cursor = n;
  }
  else if (ctrl && (ImGui::IsKeyPressed(ImGuiKey_C, false) || ImGui::IsKeyPressed(ImGuiKey_X, false))) {
    /* After the hidden field's own copy (of nothing), so this is what the clipboard holds. */
    if (from != to) {
      ImGui::SetClipboardText(utf16_to_utf8(s.substr(size_t(from), size_t(to - from))).c_str());
      if (ImGui::IsKeyPressed(ImGuiKey_X, false)) {
        replace(from, to, u"");
      }
    }
  }
  else if (ctrl && ImGui::IsKeyPressed(ImGuiKey_Z, true)) {
    std::vector<Editing::Step> &back = shift ? g_edit.undone : g_edit.history;
    if (!back.empty()) {
      C.undo->mark_changed();
      Editing::Step to_step = std::move(back.back());
      back.pop_back();
      (shift ? g_edit.history : g_edit.undone).push_back({layer.text, g_edit.cursor, g_edit.anchor});
      layer.text = std::move(to_step.text);
      const int length = text_length(layer.text);
      g_edit.cursor = std::clamp(to_step.cursor, 0, length);
      g_edit.anchor = std::clamp(to_step.anchor, 0, length);
      g_edit.blink_from = ImGui::GetTime();
    }
  }
  else if (ctrl && (ImGui::IsKeyPressed(ImGuiKey_B, false) || ImGui::IsKeyPressed(ImGuiKey_I, false))) {
    /* Bold or italic, on the selection (or all of it with nothing selected), as the first letter is not. */
    const bool bold = ImGui::IsKeyPressed(ImGuiKey_B, false);
    changed();
    const int a = from != to ? from : 0, b = from != to ? to : n;
    std::vector<TextRun *> runs = text_runs_between(layer.text, a, b);
    const bool on = !runs.empty() && (bold ? runs.front()->weight >= 600 : runs.front()->italic);
    for (TextRun *run : runs) {
      if (bold) {
        run->weight = on ? 400 : 700;
      }
      else {
        run->italic = !on;
      }
    }
    text_tidy(layer.text);
  }
  /* Letters it was given are its letters at once, for the caret and selection drawn below. */
  document_sync_text(doc);
  if (!has_keys && !in_panel && g_edit.focus_wait == 0 && !ImGui::IsMouseDown(ImGuiMouseButton_Left)) {
    /* The keyboard went elsewhere (a field in another editor): typing here is done. */
    text_tool_finish(C);
    return;
  }

  /* --- What it looks like: the selection, the caret, a text box's edges. --- */
  for (const TextBox &b : text_selection(layer.text, std::min(g_edit.cursor, g_edit.anchor),
                                         std::max(g_edit.cursor, g_edit.anchor)))
  {
    const ImVec2 q[4] = {view.to_screen(to_document.apply(b.min)), view.to_screen(to_document.apply({b.max.x, b.min.y})),
                         view.to_screen(to_document.apply(b.max)), view.to_screen(to_document.apply({b.min.x, b.max.y}))};
    dl->AddConvexPolyFilled(q, 4, ui_col(UiColor::AccentFill, 110));
  }
  const TextCaret now = text_caret(layer.text, g_edit.cursor);
  const ImVec2 top = view.to_screen(to_document.apply(now.top)), bottom = view.to_screen(to_document.apply(now.bottom));
  if (std::fmod(ImGui::GetTime() - g_edit.blink_from, 1.06) < 0.53) {
    dl->AddLine(top, bottom, ui_col(UiColor::CanvasTextCaretRim), 3.0f);
    dl->AddLine(top, bottom, ui_col(UiColor::CanvasTextCaret), 1.5f);
  }
  if (!doc.overlays.show) {
    return;
  }
  const TextBox b = text_bounds(layer.text);
  const ImVec2 q[4] = {view.to_screen(to_document.apply(b.min)), view.to_screen(to_document.apply({b.max.x, b.min.y})),
                       view.to_screen(to_document.apply(b.max)), view.to_screen(to_document.apply({b.min.x, b.max.y}))};
  dl->AddPolyline(q, 4, layer.text.box_width > 0.0f ? ui_col(UiColor::CanvasTextBox) : ui_col(UiColor::CanvasTextBox, 102),
                  ImDrawFlags_Closed, 1.0f);
}

}  // namespace oanim
