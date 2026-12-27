#pragma once

/* The Draw tool's header as a description: what it holds for the pen in use, in order, each item with its label,
 * tooltip, range and the setting it changes. The viewport draws it (`draw_header` and `draw_shared_buttons` in
 * viewport.cc) and the iPad's page draws the same description sent as JSON (`draw_header_json`, scripts/ipad), so the
 * two can't drift apart. On the PC an item changes the tool's settings through its `set`, `choose` or `press`; the iPad
 * sends the item's `key` with the new value to oanim.wm.set_draw (`_set` in scripts/modules/oanim/ipad.py). */

#include <functional>
#include <string>
#include <vector>

#include "core/math.hh"

namespace oanim {

struct Context;

enum class HeaderKind {
  /* The brush button (a preview of the line brush) and its panel. */
  Brush,
  /* The pen's Size in pixels as shown (`value`), with a pressure toggle joined when `pressure` is. */
  Size,
  /* A number from `min` to `max` as shown, `label` its format; `slider`: its fill shows where it is. */
  Number,
  /* A full-width bar in a dropdown. */
  Bar,
  /* Joined buttons, one on (`current`): `options` with their labels or icons. */
  Choice,
  /* A button lit while `on`, pressed: `press` (`send` its value on the iPad). */
  Toggle,
  /* A checkbox. */
  Check,
  /* Text before what follows it on the row. */
  Label,
  /* Dim text, `width` its wrap in frame heights (0 none). */
  Note,
  /* A dropdown's heading line. */
  Section,
  /* A gap between a dropdown's rows. */
  Space,
  /* A folding part of a dropdown, `children` inside. */
  Folder,
  /* A button opening a dropdown of `children`. */
  Dropdown,
  /* A pressure curve's box from (0, 0) to (1, 1) through handles `a` and `b`; `linear`: a button putting it straight. */
  Curve,
  /* A colour. */
  Swatch,
  /* Use Pressure: the toggle (`on`), joined to an arrow opening `children`. */
  Pressure,
};

struct HeaderOption {
  std::string label;
  /* An icon's name (scripts/icons), shown in place of the label. */
  std::string icon;
  std::string tip;
  /* What set_draw takes for it, as JSON ("\"LINES\"", "true"). */
  std::string value;
};

struct HeaderItem {
  HeaderKind kind = HeaderKind::Label;
  /* Unique in the header: ImGui's id and the page's. */
  std::string id;
  /* The setting it changes, as the iPad sends it ("" none): oanim.wm.set_draw's names, and `size_px` and `opacity`. */
  std::string key;
  /* The text, or a number's format. */
  std::string label;
  std::string tip;
  /* Width in frame heights (0: its own). */
  float width = 0.0f;
  /* Space before it on its row: in the header's strips every item but the first is on the row before, in a dropdown
   * only those with `same_line`. Below 0, ImGui's own. */
  float gap = -1.0f;
  /* The gap grows with the interface's scale (ui_space), as text does. */
  bool gap_dpi = false;
  bool same_line = false;
  bool enabled = true;
  /* A number's value as shown, its range and drag speed; what set_draw takes is `value / scale` (rounded with
   * `integer`). */
  float value = 0.0f, min = 0.0f, max = 1.0f, speed = 0.1f, scale = 1.0f;
  bool integer = false, slider = true;
  std::function<void(float)> set;
  /* A toggle's or check's state, what pressing it does and what the iPad sends for it then (JSON). */
  bool on = false;
  std::function<void()> press;
  std::string send;
  /* A number with `children`: an arrow joined to it opens them, `lit` while one of them is in use. */
  bool lit = false;
  /* A choice's options, the one on, and what picking one does. */
  std::vector<HeaderOption> options;
  int current = -1;
  std::function<void(int)> choose;
  /* A Size's joined pressure toggle: whether it has one, its state, setting and tooltip. */
  bool pressure = false, pressure_on = false;
  std::string pressure_key, pressure_tip;
  std::function<void()> pressure_press;
  Color color;
  std::function<void(const Color &)> set_color;
  float2 a, b;
  bool linear = false;
  std::function<void(float2, float2)> set_curve;
  /* A dropdown's small colour squares on its button, after its label (Brush Options' Layer Colors that are on). */
  std::vector<Color> swatches;
  /* The brush preset's setting an edit of it keeps (brush.preset_update's argument, "" none). */
  std::string keep;
  std::vector<HeaderItem> children;
};

struct DrawHeader {
  /* The pen's own settings, from the left. */
  std::vector<HeaderItem> left;
  /* The strip at the right end, shared by every pen. */
  std::vector<HeaderItem> right;
};

DrawHeader draw_header_items(Context &C);
/* As the iPad's page takes it: {"left": [...], "right": [...]}, each item's kind, id, key, label, tip and value. */
std::string draw_header_json(const DrawHeader &header);
/* What the iPad's page changed in the header, made as a click on the PC's would make it (the item's own `set`, `press`,
 * `choose`): the item `id` (`<id>.pressure` a Size's pressure toggle) and its new value as JSON: a number as shown, a
 * toggle's or check's state, a choice's place, a curve's or colour's four numbers. An error, or "" when done. */
std::string draw_header_apply(Context &C, const std::string &id, const std::string &value);

}  // namespace oanim
