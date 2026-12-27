#include "wm/event_system.hh"

#include <algorithm>
#include <iterator>
#include <string_view>

#include "ops/operator.hh"
#include "wm/context.hh"
#include "wm/keymap.hh"

namespace oanim {

static bool try_keymap(Context &C, const std::string &keymap, const KeyEvent &event)
{
  /* Of the operators on this key, the first that can run here takes it (X deletes
   * points in a drawing and bones in a bone layer). */
  for (const KeyMapItem *item : keymaps().match_all(keymap, event)) {
    const OperatorType *ot = operators().find(item->idname);
    if (ot && operator_poll(C, *ot)) {
      return operator_call(C, item->idname) != OpStatus::PassThrough;
    }
  }
  return false;
}

/* Keys a text field handles itself: plain typing, editing shortcuts and caret movement. */
static bool key_used_by_text_editing(const KeyEvent &event)
{
  static const std::string_view keys[] = {"Z",          "Y",           "A",        "C",          "V",
                                          "X",          "LEFT_ARROW",  "RIGHT_ARROW", "UP_ARROW", "DOWN_ARROW",
                                          "BACK_SPACE", "DEL",         "HOME",     "END",        "RET",
                                          "TAB"};
  if (!event.ctrl && !event.alt) {
    return true;
  }
  return std::find(std::begin(keys), std::end(keys), event.type) != std::end(keys);
}

/* The keymaps a key is looked up in where the mouse is, first to last, before the global "Window". */
static std::vector<std::string> keymaps_here(const Context &C)
{
  std::vector<std::string> out;
  if (C.area_type == "Viewport") {
    const Tool tool = C.wm->tool_settings.tool;
    /* The Sculpt tool's keys (its brushes, F and Shift F) come before the viewport's own; so do the Motion Path tool's
     * and the Draw tool's (F and Shift F, Shift Space). */
    if (tool == Tool::Sculpt) {
      out.push_back("Sculpt");
    }
    if (tool == Tool::MotionPath) {
      out.push_back("Motion Path");
    }
    if (tool == Tool::Draw) {
      out.push_back("Draw");
    }
    const Layer *active = C.document ? document_active_layer(*C.document) : nullptr;
    /* A raster layer's select and paint tools: the raster selection's keys. */
    if (active && active->is_raster() && (tool == Tool::Select || tool == Tool::Draw)) {
      out.push_back("Raster");
    }
    /* Sculpt on a raster layer: Enter applies the warp and leaves it. */
    if (active && active->is_raster() && tool == Tool::Sculpt) {
      out.push_back("Raster Sculpt");
    }
  }
  /* Over the Path Timing graph its own (X deletes its picked point, F sizes its brush) before the timeline's. */
  if (C.area_type == "Path Timing" && C.wm->path_graph_hovered) {
    out.push_back("Path Timing Graph");
  }
  if (C.area_type != "Window") {
    out.push_back(C.area_type);
  }
  return out;
}

bool wm_key_past_typing(const Context &C, const KeyEvent &event)
{
  if (event.type.empty() || key_used_by_text_editing(event)) {
    return false;
  }
  std::vector<std::string> here = keymaps_here(C);
  here.push_back("Window");
  return std::any_of(here.begin(), here.end(), [&](const std::string &k) { return !keymaps().match_all(k, event).empty(); });
}

bool wm_handle_key_event(Context &C, const KeyEvent &event, bool area_only)
{
  /* Typing in a text field: the keys it uses are the field's, not the shortcuts of the editor
   * under the mouse (M while renaming a layer is a letter, not Move to Collection). The text
   * editor and console are text themselves: their keymaps still apply (Alt P). */
  const bool text_area = C.area_type == "Text Editor" || C.area_type == "Console";
  if (area_only && !text_area && key_used_by_text_editing(event)) {
    return false;
  }
  for (const std::string &keymap : keymaps_here(C)) {
    if (try_keymap(C, keymap, event)) {
      return true;
    }
  }
  /* Global shortcuts such as Ctrl Q still work while typing. */
  if (area_only && key_used_by_text_editing(event)) {
    return false;
  }
  return try_keymap(C, "Window", event);
}

}  // namespace oanim
