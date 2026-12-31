#pragma once

#include <array>
#include <cstdint>
#include <functional>
#include <limits>
#include <map>
#include <string>
#include <utility>
#include <vector>

/* Shared widgets for editors: panels of properties drawn from their
 * RNA descriptions. */

#include "core/math.hh"
#include "rna/rna.hh"

struct ImRect;

namespace oanim {

struct Context;
struct Document;
struct Collection;
class UndoStack;
struct Layer;
struct WindowManager;

/* Esc or a right click, in a drag: it is let go of, everything as it was. The click is the drag's: its release opens no
 * menu, wherever the mouse is. */
bool ui_drag_let_go();
/* A window's first place and size: in the middle of the app's window, no larger than that, so its title bar shows. */
void ui_window_first_place(ImVec2 size);
/* Whether a number field is being dragged (pressed, not typed in). */
bool ui_number_dragged();
/* The right click going on is used up: nothing sees its release (ui_right_click_frame_begin, called once a frame as it
 * begins, takes it away). */
void ui_right_click_spend();
void ui_right_click_frame_begin();
/* Once a frame before the editors: a number field's drag let go of while it plays takes back the keys it set. */
void ui_drags_frame_begin(struct Context &C);
/* A move going on with no button held (G, R, S), each frame from its editor: the next click is its own, wherever the mouse
 * is. It reads it here, a button's press on this frame; no editor or widget under the mouse sees it. */
void ui_modal_clicks_take();
bool ui_modal_clicked(int button);

/* After a field that shows a value worked out from others (degrees of a stored angle, a move from the setup), and after
 * they are set from it: a drag let go of puts the `n` numbers at `kept` back exactly as they were, which working them out
 * again from what the field shows would miss by a rounding (and then key). `id`: the field's. */
void ui_number_keeps(const char *id, float *kept, int n = 1);

/* After a field whose value an operator sets once it is let go of: whether its edit has ended this frame and is kept
 * (not given up with Esc or a right click, which leaves nothing to set), with `value` as text the operator reads back as
 * the very same number. */
bool ui_number_kept(float value, std::string *r_text);

/* Number fields: `soft_min`..`soft_max` is how far a drag goes (from a value already past them it
 * can come back but goes no further out), `hard_min`..`hard_max` how far a typed value may go. Left out, the hard
 * limits are unlimited, but for what can't make sense past its range: a size or count can't go below its least
 * (a soft minimum of 0 or more), and a 0-1 fraction or a 0-100% amount can't go past its top. Soft limits both 0:
 * none (a drag goes anywhere). `flags` are ImGui's slider flags; its Always Clamp is left to the hard limits. */
/* Left out: worked out (see above). Not a number, so no limit given (FLT_MAX: none) is taken for it. */
inline constexpr float UI_LIMIT_AUTO = std::numeric_limits<float>::quiet_NaN();
bool ui_drag_float(const char *id, float *v, float speed = 1.0f, float soft_min = 0.0f, float soft_max = 0.0f,
                   const char *format = "%.3f", int flags = 0, float hard_min = UI_LIMIT_AUTO,
                   float hard_max = UI_LIMIT_AUTO);
bool ui_drag_float2(const char *id, float v[2], float speed = 1.0f, float soft_min = 0.0f, float soft_max = 0.0f,
                    const char *format = "%.3f", int flags = 0, float hard_min = UI_LIMIT_AUTO,
                    float hard_max = UI_LIMIT_AUTO);
bool ui_drag_float3(const char *id, float v[3], float speed = 1.0f, float soft_min = 0.0f, float soft_max = 0.0f,
                    const char *format = "%.3f", int flags = 0, float hard_min = UI_LIMIT_AUTO,
                    float hard_max = UI_LIMIT_AUTO);
bool ui_drag_int(const char *id, int *v, float speed = 1.0f, int soft_min = 0, int soft_max = 0, const char *format = "%d",
                 int flags = 0, float hard_min = UI_LIMIT_AUTO, float hard_max = UI_LIMIT_AUTO);
/* Sliders (the whole range across the field): the same, their range the soft limits. */
bool ui_slider_float(const char *id, float *v, float soft_min, float soft_max, const char *format = "%.3f",
                     int flags = 0, float hard_min = UI_LIMIT_AUTO, float hard_max = UI_LIMIT_AUTO);
bool ui_slider_int(const char *id, int *v, int soft_min, int soft_max, const char *format = "%d", int flags = 0,
                   float hard_min = UI_LIMIT_AUTO, float hard_max = UI_LIMIT_AUTO);
/* The hard limits those work out when they are left out (see above). */
void ui_number_hard_limits(float soft_min, float soft_max, const char *format, float *r_hard_min, float *r_hard_max);

/* The number field under all of those (editors/number_field.cc): label left and value right,
 * arrows at its ends while hovered, a factor filled to its share of the soft range; dragged with the cursor
 * hidden (Shift precise, Ctrl snapping, Esc putting it back); a click to type (sums, Tab to the next field);
 * hovered: arrows and Ctrl wheel step it, minus flips it, Ctrl C and Ctrl V copy and paste, Backspace its
 * default; dragged up or down over others first, they change together; a pen pressure toggle at its end. */
struct NumberField {
  bool is_int = false;
  /* A 0-1 kind of value: a bar filled to its share of the soft range, dragged a bar's width for the range. */
  bool factor = false;
  /* Both 0: no soft limits. */
  double soft_min = 0.0, soft_max = 0.0;
  double hard_min = -1.0e300, hard_max = 1.0e300;
  /* How much a pixel of drag changes it (whole numbers with soft limits go by pixels per step). */
  double speed = 0.01;
  /* An arrow's (and Ctrl wheel's) step; 0: a tenth. */
  double step = 0.0;
  /* "Label %.3f suffix": the label drawn on the left, the rest on the right. */
  const char *format = "%.3f";
  /* Pen pressure toggle joined to its right end (null: none), and its tooltip. */
  bool *pressure = nullptr;
  const char *pressure_tip = nullptr;
  /* What Backspace puts back (NaN: nothing). */
  double default_value = std::numeric_limits<double>::quiet_NaN();
};
bool ui_number(const char *id, double *value, const NumberField &field);
/* The pen pressure icon, `size` pixels square, centred on `center`. */
void ui_pressure_icon(ImDrawList *dl, ImVec2 center, float size, ImU32 color);
/* A typed sum ("2*3", "90/4", "1.5 px"): its value, false if it isn't one. */
bool ui_number_evaluate(const char *text, double *r_value);
/* Whether the mouse is over a number field (this frame or the last): its keys (Ctrl C, Ctrl V, minus, Backspace)
 * are the field's, not shortcuts. */
bool ui_number_field_hovered();
/* A number field being scrubbed grabs the mouse: true while one wants it; `r_x`/`r_y` say where the cursor
 * goes back to when let go. The app turns the window's relative mouse mode on and off to match
 * (`ui_number_grab_set_active`) and gives it the motion (`ui_number_grab_motion`). */
bool ui_number_grab_wanted(float *r_x, float *r_y);
void ui_number_grab_set_active(bool active);
void ui_number_grab_motion(float dx, float dy);

/* A collapsible panel with a two-column (label, value) table. Call ui_panel_end() only when
 * this returns true. */
bool ui_panel_begin(const char *title, bool default_open = true);
/* The same with what the header says instead of `title` (which stays the panel's name, so it keeps its
 * fold), in `color` (0: the usual). */
bool ui_panel_begin(const char *title, const std::string &header, unsigned int color);
/* The same with a header menu: a down arrow at the header's right end opening popup `popup` (the caller
 * draws it with ImGui::BeginPopup(popup) whether the panel is open or not). */
bool ui_panel_begin_menu(const char *title, const std::string &header, const char *popup,
                         const char *tooltip = nullptr);
/* The same with a checkbox in its header, before the title: `r_toggled` says it was
 * clicked this frame (`check` already flipped). The checkbox shows whether the panel is open or folded. */
bool ui_panel_begin_check(const char *title, bool *check, bool *r_toggled, const char *tooltip = nullptr,
                          bool default_open = true);
/* Panels open or folded as the project keeps them (Document::ui_open, saved with it): the editors
 * get the project each frame (ui_bind_project). `key` is "<editor>/<panel>"; ui_fold_scope() is the
 * editor of the window being drawn ("Properties"). ui_fold_next() opens or folds the next
 * collapsing header or tree node as kept; ui_fold_record() keeps what it shows (changing it is
 * unsaved). */
void ui_bind_project(Document *doc, UndoStack *undo);
std::string ui_fold_scope();
/* The same for a window named `window` ("Properties"). */
std::string ui_fold_scope_of(const std::string &window);
/* Folds in the window named `scope`'s first part kept under all of `scope` till set back to "" (Properties' tabs: a
 * panel of one name on two tabs folds apart). A fold not yet kept there starts as the window's own was. */
void ui_fold_scope_set(const std::string &scope);
bool ui_fold_state(const std::string &key, bool default_open);
void ui_fold_record(const std::string &key, bool default_open, bool open);
void ui_fold_next(const std::string &key, bool default_open);
/* While set, folds are kept in `folds` instead of the project (a window that isn't the document's, Preferences);
 * nullptr goes back to the project. */
void ui_fold_store(std::map<std::string, bool> *folds);
/* ImGui::CollapsingHeader, open or folded as the project keeps it (keyed by this window's editor
 * and `label`). */
bool ui_collapsing_header(const char *label, bool default_open);
/* Panel boxes: between these, every panel and collapsing header is a rounded box with a
 * grip at its header's right that drags it to another place; `scope` keeps their order ("Properties/
 * Shape": Document::ui_panel_order, once one was dragged). A box runs to the next one. */
void ui_boxes_begin(const std::string &scope);
void ui_boxes_end();
/* A box as a panel's for one item of a list its caller orders (a mask card), between ui_boxes_begin and _end: its
 * header has the arrow, folding `*open`, and the grip, which drags `payload` (`data`, `size` bytes; `title` while
 * dragged); the room between them, `r_room`, is for the caller's own widgets (the cursor is left at its start).
 * `r_last` is the box as tall as it was last frame. Then ui_card_body() and, while open, the body; the box runs to
 * the next one. With no `payload` it has no grip and isn't dragged (its room runs to the header's right margin).
 * With `open` null it doesn't fold and has no arrow. False (nothing drawn) outside the boxes or left out by the
 * search. */
bool ui_card_begin(const std::string &id, const char *title, bool *open, ImRect *r_room, ImRect *r_last,
                   const char *payload, const void *data, size_t size, const char *grip_tooltip);
/* Room `width` wide before the next card's arrow, for the caller's own widget (the asset shelf's pin): the arrow and
 * the room after it move right by that much. ui_card_lead() is where it is, once ui_card_begin drew the header. */
void ui_card_lead_next(float width);
/* A scroll bar drawn over a window's right edge, so what is in it keeps its width when the bar shows (begin the window
 * with ImGuiWindowFlags_NoScrollbar): ui_overlay_scrollbar_y first in the window, ui_overlay_scrollbar_y_draw last. */
void ui_overlay_scrollbar_y(float strip_w = 0.0f); /* > 0: centred in a strip that wide at the window's right */
void ui_overlay_scrollbar_y_draw();
ImRect ui_card_lead();
/* Popovers with a small caret pointing at the button that opened them (the timeline's, the viewport's Snap): placed a
 * caret's height above `y` (`below`: under it), `pivot_x` of their width at `x`; inside, ui_popover_caret draws the
 * caret under them (`below`: over them), its tip at `x` within their width. */
float ui_popover_caret_size();
void ui_popover_place(float x, float y, float pivot_x, bool below = false, ImGuiCond cond = ImGuiCond_Appearing);
void ui_popover_caret(float x, bool below = false);
/* A popover under a header's button, `pivot_x` of its width at `x`, its top at `y`: no taller than the room down to the
 * window's end, its rows scrolled by the wheel. ui_popover_fit, first inside, moves it up where even a third of the window
 * has no room there (a viewport along the bottom); false when it did, no longer under its button. */
void ui_popover_under(float x, float y, float pivot_x);
bool ui_popover_fit();
/* Esc closes the popover being drawn (ImGui only does that with keyboard navigation on), but for one that cancels a drag
 * in it, or answers a question asked over it. */
void ui_popover_escape();
/* A header button joined to its neighbours, only `corners` rounded: `icon` (scripts/icons, or none: the caller draws
 * its own) on the button's colour, the toggle's when `on`, darker than the header when `dim` (a dropdown). `icon_size`
 * before UI scale, 16 when 0. True when clicked. */
bool ui_joined_button(const char *id, const char *icon, ImVec2 size, int corners, bool on, bool dim = false,
                      float icon_size = 0.0f);
/* A dropdown's box, as ui_joined_button draws it when `dim`: darker than the header it is on. */
ImVec4 ui_dropdown_box_color(bool hovered);
/* ui_joined_button with words, `icon` (or none) before them, as wide as they need, `height` tall. */
bool ui_joined_text(const char *id, const char *icon, const char *label, float height, int corners, bool on);
void ui_card_body();
/* A line of dim text between the box open now and the next one (ending that box here, not at the next). */
void ui_boxes_note(const char *text);
/* A ring round the open card in `color` (a hovered card's). */
void ui_card_outline(unsigned int color);
/* Panels shown from here on: only those whose title has `text` in it (any case), as a properties search
 * keeps; empty shows every one. Properties sets it from its search box around its boxes. */
void ui_panel_filter(const std::string &text);
/* A sub-panel inside a panel: a folding row (a table row, inside a panel's table) whose
 * rows, while open, sit on a darker band. `key` keeps its fold; call ui_subpanel_end() when it's open. */
bool ui_subpanel_begin(const std::string &key, const std::string &label, bool default_open);
/* A sub-panel whose header has a checkbox between its arrow and label; `r_header` is the
 * header row's rectangle (for a mark at its right). */
bool ui_subpanel_begin_check(const std::string &key, const std::string &label, bool default_open, bool *check,
                             bool *r_toggled, const char *check_tooltip = nullptr, ImRect *r_header = nullptr);
void ui_subpanel_end();
/* While on, every sub-panel shows open (not kept as its fold): a search showing what it found. */
void ui_subpanels_open(bool open);

/* Dragging items of a list to another place, as panels are dragged (src/editors/ui_reorder.cc): the item taken
 * follows the mouse over the others, which slide out of its way, eased; let go, it eases into place and the caller
 * moves it (ui_reorder_dropped). The brush panel's groups and brushes use it; Properties keeps the blue drop line.
 *
 * Between ui_reorder_begin and _end each item is drawn between ui_reorder_item, which puts the cursor where it shows,
 * and ui_reorder_item_end (its height measured to the cursor, or given); ui_reorder_grip goes right after the widget
 * that takes the drag (a grip, a header, a whole row). `order` is the items' ids in their order now; without one the
 * list keeps the order they were met in. An item moves only among items of its `kind`. Lists nest. */
void ui_reorder_begin(const std::string &scope, const std::vector<std::string> *order = nullptr);
/* Replaces the order mid-list (a list whose order grows as it's drawn). */
void ui_reorder_order(const std::vector<std::string> &order);
/* Returns the screen y the item is drawn at. `positional`: its kind's ids name places (an index), not items. */
float ui_reorder_item(const std::string &id, const std::string &kind = std::string(), bool positional = false);
void ui_reorder_item_end(float height = -1.0f);
/* True while `id` is being dragged. */
bool ui_reorder_grip(const std::string &id);
/* Whether `id` is lifted (dragged, or easing back into place after). */
bool ui_reorder_lifted(const std::string &id);
/* A drag is on, or ended this frame: a press that ends one is no click. */
bool ui_reorder_busy();
/* The list's bottom by the items drawn so far. */
float ui_reorder_bottom();
/* `place_cursor`: put the cursor under the list. */
void ui_reorder_end(bool place_cursor = true);
/* An item of `scope` let go somewhere new this frame (known from its ui_reorder_begin on): its id and its place among
 * its kind once out of the list. */
bool ui_reorder_dropped(const std::string &scope, std::string *r_id, int *r_to, std::string *r_kind = nullptr);
/* `order` with this frame's drop in `scope` made. */
std::vector<std::string> ui_reorder_dropped_order(const std::string &scope, const std::vector<std::string> &order);

/* Drag-and-drop reordering, as the Layers editor shows it: no yellow box, a line where the dragged item will go, in a
 * light shade of the Accent Color (theme_accent_shade, ui/theme.hh). */
#define UI_DROP_LINE_COLOR ui_col(UiColor::AccentLine)
/* Fix actions: violet, apart from an action's amber and the pink of what action bones move. The text
 * colour, the strong fill (the timeline while one is edited), and red for one that can't play. */
#define UI_FIX_COLOR ui_col(UiColor::TimelineFixText)
#define UI_FIX_ACTIVE_COLOR ui_col(UiColor::TimelineFixActive)
void ui_panel_end();

/* One property row inside a panel. Edits push an undo step when the widget is released.
 * `python_path` is shown in the tooltip, e.g. "oanim.data.document". */
void ui_prop(Context &C, const rna::PointerRNA &ptr, const char *identifier, const char *python_path);
/* Bool properties as one row of joined icon buttons (the Layers editor's Restriction Toggles' look), each lit while on
 * and drawn with `icon_on` or `icon_off`; each its own field (its tooltip, right-click and drivers). A key button asked
 * for with ui_key_next goes at the row's end and tints the toggle named `keyed`. */
struct UiPropToggle {
  const char *identifier;
  const char *icon_on;
  const char *icon_off;
};
void ui_prop_toggles(Context &C, const rna::PointerRNA &ptr, const std::vector<UiPropToggle> &toggles,
                     const char *python_path, const char *keyed = nullptr);
/* The keyframe button: state 0 not animated (a dot), 1 animated (a hollow diamond), 2 keyed
 * on this frame (a filled one). Called before ui_prop / ui_prop_pair, the next row's fields get
 * a tint for the state (green animated, yellow keyed here) and the button at their right;
 * `on_click` runs when it is pressed. `pin` gives it a right-click menu to pin it (-1 none, 0 not pinned,
 * 1 pinned, which also tints the row red); `on_pin` runs when that is picked. */
/* `flash_layer`, `flash_path`: the channel the row shows, so a flash asked for it finds it. */
void ui_key_next(int state, std::function<void()> on_click, int pin = -1, std::function<void()> on_pin = {},
                 uint64_t flash_layer = 0, const std::string &flash_path = std::string());

/* Showing a property in the Properties editor (WindowManager::properties_flash, asked for from the
 * timeline's Keyed Here list): a Properties editor binds it while it draws (null after), its
 * panels open for it, and the row of a keyed field that matches flashes. */
void ui_flash_bind(WindowManager *wm);
/* Where a keyed field drew its key button (the last item): flashes the row when it is the property
 * asked for, scrolling to it the first time. */
void ui_flash_row(uint64_t layer, const std::string &path);
/* Once a frame, after the editors drew: ends a flash after its second, or, with no Properties
 * editor to show it in, says so at the mouse. */
void ui_flash_update(WindowManager &wm);
/* ImGui::BeginCombo for a field that can be keyed: on its tint in a high contrast theme, what it says is in a colour that shows
 * there (the arrow's is its button's). */
bool ui_begin_keyed_combo(const char *id, const char *preview, int flags = 0);
/* For rows drawn by hand: the tint (pop with ImGui::PopStyleColor(ui_key_tint_push(...))) and
 * the button itself, after the field (returns true when pressed). */
int ui_key_tint_push(int state);
bool ui_key_button(const char *id, int state);
/* The right-click menu of the key button just drawn, Pin to Timeline or Unpin: `pin` -1 has none, 0 not pinned, 1
 * pinned. Returns true when picked. */
bool ui_pin_menu(const char *id, int pin);
/* Its item, for another menu. */
bool ui_pin_menu_item(int pin);
/* A pinned property's row, tinted red (call after drawing the row). */
void ui_pinned_row();
/* The pin, drawn into a square at `min` of size `size` (also used by the timeline). */
void ui_pin_draw(ImDrawList *dl, ImVec2 min, float size, unsigned int color);
/* Where the rows' key buttons were drawn last, by the channel each keys: x, y, its right end, the row's (tests). */
const std::map<std::string, std::array<float, 4>> &ui_key_button_places();
/* The width a key button takes after a field. */
float ui_key_button_width();
/* A row drawn by hand: its label, then `body` (given the width it has, the key button's room left
 * out), then the key button if ui_key_next asked for one. */
void ui_row(const char *label, const std::function<void(float width)> &body);
/* Panel layout. Spacing is set by these rules rather than picked at each widget, so panels keep one rhythm
 * (pixels at 100%, times the interface scale): rows of a group sit the table's cell padding apart (4),
 * groups of rows UI_GROUP_GAP apart, fields that belong together (X and Y) UI_JOIN_GAP apart, checkboxes on
 * one row UI_CHECK_GAP apart. Labels are right-aligned against their fields. */
inline constexpr float UI_GROUP_GAP = 10.0f;
inline constexpr float UI_JOIN_GAP = 1.0f;
inline constexpr float UI_CHECK_GAP = 16.0f;
/* A spacing rule at the interface scale. */
float ui_space(float pixels);
/* A new row with its label: right-aligned in the label column, level with the first line of the field. */
void ui_row_label(const char *label);
/* The same, its label quieter (label.quiet): a row that belongs to the one above it. `height`: a row taller than a
 * field (its label centred on it). */
void ui_row_label_quiet(const char *label, float height = 0.0f);
/* The space between two groups of rows. */
void ui_group_gap();
/* The same space with a thin line across the panel: two groups that are different things. */
void ui_group_rule();
/* E pressed over the last item (with nothing being typed): a field that takes its value from a shape clicked starts
 * that eyedropper. */
bool ui_eyedropper_key();
/* A new row of checkboxes (ui_checkbox) in the value column. `heading`, if any, names the group in the
 * label column, right-aligned as a label (a column heading: "Show  [x] Fill  [x] Outline"). */
void ui_checks_row(const char *heading = nullptr);
/* A checkbox 14 pixels in a 20 pixel row, centred on a row of fields' height; several go
 * on one row UI_CHECK_GAP apart (SameLine), or one under another. */
bool ui_checkbox(const char *label, bool *value);
/* The next checkbox on this line may start as far left as `left` (screen x) where its name doesn't fit after it: a
 * narrow panel's rows with nothing in the label column (ui_checks_row and ui_prop say so themselves). */
void ui_checkbox_room(float left);
/* Where the checkboxes on such rows were drawn last, by name: the box's left, the name's right end, where the room for
 * it ends, and where the box starts when the name fits (tests). */
const std::map<std::string, std::array<float, 4>> &ui_checkbox_places();
/* Fields joined as aligned rows: the next field (number, text, button, colour, eyedropper) rounds
 * only these corners (an ImDrawFlags_RoundCorners* value); call before each and put them UI_JOIN_GAP apart. */
void ui_join_next(int corners);
/* The corners the next field rounds (all, unless ui_join_next asked otherwise), used up by asking. */
int ui_join_take();
/* The corners in both (ImGui reads no corner flags as all of them: none left is RoundCornersNone). */
int ui_corners_and(int a, int b);
/* ui_join_next for a field `i` of `n` in a joined row: the first rounds its left corners, the last its right. */
void ui_join_in_row(int i, int n);
/* A text field: darker than a number field, so typing into it reads apart from dragging. */
bool ui_input_text(const char *id, std::string *text, int flags = 0);
bool ui_input_text_hint(const char *id, const char *hint, std::string *text, int flags = 0);
/* ImGui's text field with a hint, the hint in Search Hint (ImGui draws it in its greyed text colour, swapped for it
 * here); every field with a hint goes through these. */
bool ui_input_with_hint(const char *id, const char *hint, std::string *text, int flags = 0);
/* What a field's hint is drawn in (ImGui's ABGR). */
unsigned int ui_field_hint_color();
bool ui_input_with_hint(const char *id, const char *hint, char *buf, size_t size, int flags = 0);
/* Open popup `id` as a dropdown of the item just drawn (the button clicked): under it, its left edges
 * lined up, or above it when there's no room below (ImGui opens popups wherever the mouse is). Right-click menus and
 * menus called at the mouse (Shift A, Ctrl P) stay at the mouse: those use ImGui::OpenPopup. */
/* A header's settings button: three lines (scripts/icons/layers_settings.svg) with no box round them, white under the
 * mouse or while its menu is open. True while the menu is open: draw its items, then ImGui::EndPopup(). */
bool ui_settings_button(const char *id, const char *tooltip);
void ui_dropdown_open(const char *id);
void ui_dropdown_open(ImGuiID id);
/* Puts the open dropdowns against their buttons, once a frame before ImGui renders. */
void ui_dropdowns_place();
/* A search box: a dark text field `width` wide with a magnifying glass before the text. */
bool ui_search_field(const char *id, std::string *text, float width);
/* A field drawn by `draw` (ImGui's, sized by the next item width) on the dark text-field background,
 * keeping ui_join_next's corners. */
bool ui_field_dark(const char *id, const std::function<bool()> &draw);
/* A button that keeps ui_join_next's corners. */
bool ui_button(const char *label, float width = 0.0f, float height = 0.0f);
/* A ui_button showing one of the sign icons ("plus", "minus", "remove": scripts/icons) in place of a "+", "-" or "x"
 * typed as text: the icon alone in the middle, or before `text`. `id` is only the button's id (no text is shown from
 * it); a width of 0 fits what it shows. */
bool ui_icon_button(const char *id, const char *icon, float width = 0.0f, float height = 0.0f,
                    const char *text = nullptr);
/* A menu or list row (ImGui::Selectable) with a sign icon before `text`, as "+ New group" was. */
bool ui_icon_selectable(const char *id, const char *icon, const char *text, bool selected = false);
/* How big the sign icons are drawn on buttons and rows. */
float ui_sign_icon_size();
/* A Bool property as a checkbox, its name to the right of the box, in the value column;
 * `heading` in the label column names the group (empty for the rest of it): "Audio  [x] Scrubbing". */
void ui_prop_check(Context &C, const rna::PointerRNA &ptr, const char *identifier, const char *python_path,
                   const char *heading = "");
/* Two properties side by side under one label, as Location X and Y show:
 * "Location  [X 0.000] [Y 0.000]". `between` (optional) draws a square button between them (the
 * resolution's link). */
void ui_prop_pair(Context &C, const rna::PointerRNA &ptr, const char *label, const char *first,
                  const char *first_prefix, const char *second, const char *second_prefix, const char *python_path,
                  const std::function<void()> &between = {});

/* A colour row inside a panel; returns true when the colour changed. */
/* The status bar along the bottom of the window, with its reports banner: the latest
 * report, coloured by type, for a few seconds; hovering shows all of it, clicking lists the recent
 * ones. At its right the statistics, the frame and `version` (editors/statistics.hh), chosen from its
 * right-click menu. Drawn before the docking space, which then sits above it. */
void ui_status_bar_draw(Context &C, const char *version);
/* What the status bar last showed at its right, left to right (for tests). */
const std::vector<std::string> &ui_status_parts_shown();
/* One of the status bar's key hints: the keys' and buttons' icons, then
 * what they do. `keys` is a space-separated list: LMB, RMB, MMB, LMBDrag, RMBDrag, MMBDrag, LMB2 (a double click),
 * Wheel, Move, Shift, Ctrl, Alt, Esc, Enter, Tab, Space, Del, or a letter or digit. No keys: the text alone. */
struct StatusHint {
  std::string keys, text;
};
/* The status bar's left for this frame: what the mouse and keys do with the tool in hand. */
void ui_status_tool_hints_set(std::vector<StatusHint> hints);
/* Adds a key hint for this frame, after those added before it, for something going on (an eyedropper): while there
 * are any they show in place of the tool's. Set after the status bar is drawn, both show a frame late. */
void ui_status_hint_add(const std::string &keys, const std::string &text);
/* The tool in hand's hints, as the viewport puts them in the status bar (editors/viewport.cc). */
std::vector<StatusHint> viewport_tool_hints(Context &C);
/* The key hints added this frame so far, and those the status bar showed last (for tests). */
const std::vector<StatusHint> &ui_status_hints_pending();
const std::vector<StatusHint> &ui_status_hints_shown();
/* The icon each key of `keys` is drawn with (its name in scripts/icons) and the text drawn on it ("" for none), as
 * the status bar draws them; an unknown key is a blank key with its name on it. */
std::vector<std::pair<std::string, std::string>> ui_status_key_icons(const std::string &keys);
/* The colour eyedropper's cue by the cursor: what a click takes. `shape`: Alt is held over a shape whose stored colour
 * `rgb` is (`label` says which); else with Alt the pixel and `label` why it isn't a shape's ("" none there); `known`
 * when `rgb` is the pixel's colour already (the screen's). Empty when there is nothing to say. */
std::string ui_color_eyedropper_cue(bool alt, bool shape, const std::string &label, const float rgb[3], bool known);
/* Its keys in the status bar. */
std::vector<StatusHint> ui_color_eyedropper_hints(bool alt, bool shape);
/* A square revert button (a curved arrow turning back), `tooltip` on hover. True when clicked. */
bool ui_revert_button(const char *id, const char *tooltip);
/* How much room a revert button takes after a field (its width and the gap before it). */
float ui_revert_button_space();
/* `r_revert` (optional): also a revert button at the right end of the row, true when clicked. */
/* `r_pick` (optional): an eyedropper button at the row's very end (lit while `pick_active`), true when
 * clicked. `r_finished` (optional): set when an edit ends (the picker closed, the hex typed, an eyedropper's pick); the
 * caller writes the colour, then pushes its undo step, so the step holds it and the layer it is on is redrawn. */
bool ui_color(Context &C, const char *label, float rgba[4], bool *r_finished, bool *r_revert = nullptr,
              bool *r_pick = nullptr, bool pick_active = false, bool alpha = true);

/* A colour swatch that opens Open Animate's colour picker, which shows #RRGGBBAA and has an
 * eyedropper; with `hex`, a #RRGGBBAA field beside it too. Returns true while the colour
 * changes; `r_finished` (optional) is set when an edit ends, for an undo step. */
/* `right_space`: room left free at the right of the hex field (for a button after it). */
/* `swatch_width`: the swatch's width (0: the usual). `alpha`: false for a colour that has none, which its picker then
 * leaves out (editors/color_picker.hh). */
/* The Adjust Last Operation panel in the bottom-left of an editor's region (`origin`, `size`),
 * `left` in from its edge: the last operation done in the editor named `area` ("Viewport", "Timeline"),
 * its options to change and run it again with; folded or open as `fold_key` keeps it. */
void ui_action_panel_draw(Context &C, const char *area, const char *fold_key, ImVec2 origin, ImVec2 size, float left);
/* Whether one of its fields is being typed in: Tab then goes to the next, though it lies over the viewport. */
bool ui_action_panel_typing();
/* Test hook: where its fields were last drawn, (x0, y0, x1, y1) each. */
std::vector<ImVec4> ui_action_panel_fields();
/* Whether a menu or a drop-down's list is open (a popover, which stays open while the drawing is worked on, isn't one). */
bool ui_menu_open();
/* The popup being drawn is a menu though its rows aren't menu items: said each time it is drawn, for ui_menu_open. */
void ui_popup_is_menu();
bool ui_color_edit(const char *id, float rgba[4], bool hex, bool *r_finished = nullptr, float right_space = 0.0f,
                   float swatch_width = 0.0f, bool alpha = true);

/* The eyedropper picks a colour from anywhere in the window. Draw the overlay with the rest of
 * the UI; take the sample after the frame is drawn, before it is shown (it reads the pixel). */
void ui_eyedropper_overlay();
void ui_eyedropper_sample(int framebuffer_height);
/* The colour eyedropper, started from a row's own button rather than the picker's: for the ui_color_edit of `color_id`
 * drawn next in the same ID scope. A click takes the pixel under it (its RGB, the row's alpha kept); with Alt held, the
 * line or fill colour of the shape under it as stored, alpha too. */
void ui_color_eyedropper_start(const char *color_id);
/* Whether it runs for that row (its button lit). */
bool ui_color_eyedropper_running(const char *color_id);
/* Whether the last ui_color_edit's change was an eyedropper's pick (its undo step named after it). */
bool ui_color_edit_eyedropped();
/* Whether an edit of the colour began with the last ui_color_edit (its picker opened, or its code clicked into), and whether
 * its change gave back the colour that edit began with (Esc): what else the changes set is then the caller's to put back. */
bool ui_color_edit_began();
bool ui_color_edit_given_back();
/* Whether its change was the picker's Alpha row alone, all since it opened. */
bool ui_color_edit_alpha_only();
/* While a colour eyedropper runs with Alt held: where the cursor is in this window (false when it isn't over it). A
 * viewport under it says what a click there would take: a shape's colour, or why there's none. */
bool ui_color_eyedropper_alt(ImVec2 *r_pos);
void ui_color_eyedropper_shape(const Color &color, const std::string &label);
void ui_color_eyedropper_no_shape(const std::string &why);

/* The layer eyedropper, for a bone's custom shape: while it is on, clicking a layer in the viewport
 * or a row of the Layers editor gives that layer to the bone; Esc, right-click or a click anywhere
 * else stops it. */
void ui_layer_eyedropper_start(uint64_t armature, uint64_t bone);
bool ui_layer_eyedropper_active();
/* The same eyedropper for something else: `pick` gets the layer clicked and returns true when it's
 * done (false keeps it on); `cue` is what the mouse says. `several`: with Shift held it stays on for more layers. */
void ui_layer_eyedropper_start_with(std::function<bool(Context &, uint64_t)> pick, std::function<std::string()> cue,
                                    bool several = false);
/* In Front Of... / Behind... (layer.draw_order_pick): starts the eyedropper for it, and ends it once
 * the eyedropper is done. Called by the editors that take its click, each frame. */
void ui_draw_order_pick_update(Context &C);
/* While pointing at `target` during it: the moving layers drawn as they would be, until _end. */
bool ui_draw_order_preview_begin(Document &doc, std::vector<std::pair<Layer *, float>> &r_saved, uint64_t target,
                                 int mode, const std::vector<uint64_t> &layers);
void ui_draw_order_preview_end(std::vector<std::pair<Layer *, float>> &saved);
/* Inside... / Outside... (mask.pick): starts the layer eyedropper for it, and ends it once done. */
void ui_mask_pick_update(Context &C);
/* The Mask menu's items, for `layer` (0: the active and picked layers). */
void ui_mask_menu_items(Context &C, uint64_t layer);
/* The Clip to Below item, ticked while on and grey with nothing below, of layer `layer` (0: the picked ones). */
void ui_clip_menu_item(Context &C, uint64_t layer);
/* The Draw Order menu's items, for `layer` (0: the active and picked layers). */
void ui_draw_order_menu_items(Context &C, uint64_t layer);
/* The Switch menu's items for switch `sw`: its children to pick (keyed at this frame; with Alt held,
 * for the whole hold), None, Rig, and Replace Keys With. */
void ui_switch_menu_items(Context &C, uint64_t sw);
/* The Link Report window (a linked switches' names by switch): opened on a group, drawn every frame. */
void ui_switch_link_report_open(uint64_t link);
void ui_switch_link_report_draw(Context &C);
/* A click on `layer` while it is on (0: on no layer, which keeps it on), `shift` held or not. */
void ui_layer_eyedropper_pick(Context &C, uint64_t layer, bool shift);
/* Lets go of any layer, shape, bone or point eyedropper, as Esc does. */
void ui_layer_eyedropper_cancel();
/* The shape eyedropper: the same, for a shape clicked in the viewport (the brush eyedropper): `pick`
 * gets its layer and its index in the drawing as shown, and returns true when it's done. Clicks in
 * the Layers editor count only with `pick_row`, which gets the layer clicked there. */
void ui_shape_eyedropper_start(std::function<bool(Context &, uint64_t, int)> pick, std::function<std::string()> cue,
                               const char *tag = "", uint64_t skip = 0,
                               std::function<bool(Context &, uint64_t)> pick_row = {});
/* The layer it looks past (`skip`), or 0. */
uint64_t ui_shape_eyedropper_skip();
/* The shape under the mouse this frame: the cue at the mouse says "Layer | Shape". */
void ui_shape_eyedropper_hover(const std::string &layer_name, const std::string &shape_name);
/* Where the shape eyedropper's click is, in the document: set by the viewport as it hands the click over, for a pick
 * that looks closer than the shape drawn there (a Boolean's own shapes, joined into one). */
void ui_shape_eyedropper_point_set(float2 p);
float2 ui_shape_eyedropper_point();
bool ui_shape_eyedropper_active();
/* Whether it's on for `tag` (which button started it: "BRUSH", "FILL"...). */
bool ui_shape_eyedropper_active(const char *tag);
/* Takes a look setting of a shape clicked in the viewport (mesh.style_copy_from: FILL, LINE, WIDTH or
 * BRUSH) onto the selected shapes; `what_label` names it in the cue ("fill colour"). */
void ui_style_eyedropper_start(const char *what, const char *what_label);
/* An eyedropper button (a square, the pipette on it), lit while `active`. True when clicked. */
bool ui_pick_button(const char *id, const char *tooltip, bool active);
/* A click on shape `shape` of `layer` while it is on (layer 0: on no shape, which keeps it on). */
void ui_shape_eyedropper_pick(Context &C, uint64_t layer, int shape);
/* The bone eyedropper: the same, for a bone of bone layer `armature` clicked in the viewport (Parent
 * Bone's): `pick` gets it and returns true when it's done. */
void ui_bone_eyedropper_start(uint64_t armature, std::function<bool(Context &, uint64_t)> pick,
                              std::function<std::string()> cue);
/* The bone layer it picks from while it's on (0: it isn't on). */
uint64_t ui_bone_eyedropper_armature();
/* The layer whose Head or Tail amount (the Armature modifier) is being changed now, 0 for none: the viewports show on its bones
 * what each part does. The row says so every frame it is held. */
void ui_bone_ends_changing(uint64_t layer);
uint64_t ui_bone_ends_layer();
/* A click on `bone` while it is on (0: on no bone, which keeps it on). */
void ui_bone_eyedropper_pick(Context &C, uint64_t bone);
/* The bone under the mouse this frame, named at the mouse (the viewport says, each frame). */
void ui_bone_eyedropper_hover(const std::string &bone_name);
/* The point eyedropper: the same, for a point of shape `shape` on `layer` clicked in the viewport, which shows them
 * (a Follow Deform's). `pick` gets its id and returns true when it's done. */
void ui_point_eyedropper_start(uint64_t layer, uint64_t shape, std::function<bool(Context &, uint64_t)> pick,
                               std::function<std::string()> cue, const char *tag);
/* The layer it picks from while it's on (0: it isn't on), and its shape. */
uint64_t ui_point_eyedropper_layer(uint64_t *r_shape = nullptr);
/* Whether `tag` started it. */
bool ui_point_eyedropper_active(const char *tag);
/* A click on point `point` while it is on (0: on no point, which keeps it on). */
void ui_point_eyedropper_pick(Context &C, uint64_t point);
/* Its cue at the mouse, and stopping it; once a frame, after the editors drew. */
void ui_layer_eyedropper_overlay();
/* A pipette icon, as on eyedropper buttons. */
void ui_eyedropper_icon(ImDrawList *dl, ImVec2 center, float size, ImU32 color);
/* The link (chain) icon, the one everywhere something is linked or keyed as one: `s` from its middle to its ends;
 * `joined` false, its two links apart. */
void ui_link_icon(ImDrawList *dl, ImVec2 center, float s, ImU32 color, bool joined = true);

/* M (and Shift M): a menu of every collection, ticked where all the selection is in it, each putting the
 * selection in it or taking it out; opened by the editor under the mouse when asked. `in_layers`: the Layers
 * editor's, for the picked layers (the viewport's is for the selected bones). */
void ui_bone_collection_menus(Context &C, bool hovered, bool in_layers);
/* Inside an open popup: a search field, the collections `listed` lets through (ticked where `ticked` says),
 * and New "<typed>" (`new_label` before anything is typed). True when one was picked: its name, and whether
 * it is a new one (its name typed, or empty for the default). */
bool ui_collection_list(const Document &doc, const char *id, const std::function<bool(const Collection &)> &listed,
                        const std::function<bool(const Collection &)> &ticked, const char *new_label,
                        std::string &r_name, bool &r_new);

/* Menus that open at the mouse (right-click menus, X, Ctrl P...): each remembers the
 * item last chosen and opens with it under the mouse (the first item, before any choice). In place
 * of ImGui::BeginPopup / MenuItem / BeginMenu / EndMenu / EndPopup. A menu is remembered by its id,
 * so the same menu opened from different rows shares one memory. */
bool ui_menu_begin(const char *id);
bool ui_menu_item(const char *label, const char *shortcut = nullptr, bool selected = false, bool enabled = true);
bool ui_submenu_begin(const char *label, bool enabled = true);
void ui_submenu_end();
void ui_menu_end();

/* Drivers (src/editors/driver_ui.cc). A keyable field or colour is wrapped in ui_driver_field_begin /
 * _end: purple while driven, red while its driver doesn't work, and right-clicking it offers Add,
 * Edit, Copy, Paste and Delete Driver. `component` -1 is the whole field (every part of a colour or a
 * position), 0 / 1 one of a pair's X / Y. Begin returns what End pops. */
int ui_driver_field_begin(Context &C, uint64_t layer, const std::string &path, int component);
void ui_driver_field_end(Context &C, uint64_t layer, const std::string &path, int component, int pushed);
/* After a number field (before ui_driver_field_end): "#expression" typed into it drives it. */
void ui_driver_typed(Context &C, uint64_t layer, const std::string &path, int component);
/* The colour ui_color draws next ("shapes[<id>].fill"), so it can be driven. */
void ui_driver_next(uint64_t layer, const std::string &path);
bool ui_driver_next_take(uint64_t *r_layer, std::string *r_path);
/* True when a field's driver menu opened this frame (a row's own right-click menu then stays shut). */
bool ui_driver_menu_opened_this_frame();
/* The Driver window, drawn once a frame with the other floating windows. */
void ui_driver_window_draw(Context &C);

/* The "Affected By" submenu (src/editors/driver_ui.cc; its rows ui_affected_rows in editors.hh), inside an open menu, when anything moves the field: true when drawn. */
bool ui_affected_menu(Context &C, uint64_t layer, const std::string &path, int component);
/* Developer Extras (Preferences): after a field, noting its data path while hovered and, right-clicked with no menu of
 * its own, opening one with Copy Data Path and Copy Full Data Path. */
void ui_dev_field(const std::string &data_path, const std::string &full_path);
/* Those items in a field's own right-click menu, for the field it was opened on (nothing with Developer Extras off). */
void ui_dev_menu_items();

}  // namespace oanim
