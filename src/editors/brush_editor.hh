#pragma once

/* Brushes in the UI, the Brush Settings and Brushes panels:
 *
 * - The Material panel's Brush row shows a preview stroke, named with the brush's preset ("Ink") or
 *   "Custom", with a preset button (three sliders) at its left. The
 *   button opens the Brush Settings window on its settings, the preview on its presets.
 * - The Brush Settings window floats over the app (the viewport stays in view and shows every change
 *   as it's made). Its Brush Settings tab has its sections down the left, each with its
 *   switch (Brush Tip Shape, Shape Along Stroke, Scattering, Color Along Stroke, Grain; then the whole
 *   brush's Drawing and Raster Layers), the
 *   chosen one's settings on the right and a preview stroke along the bottom. Its Brushes tab lists
 *   the presets (the project's, then the library's by category) as preview strokes: hovering one shows
 *   it on the shapes until the mouse leaves, a click loads it. Its footer saves the brush as a preset,
 *   in the project or in a library category (picked in a dropdown).
 *
 * The window edits the selected shapes' brush (the one the Material panel shows, every selected
 * shape getting just the setting changed), or the Draw tool's, for new strokes. */

#include <map>
#include <string>
#include <vector>

#include "imgui.h"

#include "data/vector.hh"

namespace oanim {

struct Context;
struct Document;

enum class BrushTarget { Shapes, Tool };

/* The Shape panel's Brush row (a row of the current two-column table): the brush's name and a preview of its line in
 * `style`'s line colour (a click opens the presets), Brush Settings' button inside it, and E over it the brush
 * eyedropper. `revert_tip` adds a revert button (a reference's changed brush); returns true when it's clicked. */
bool brush_row(Context &C, const BrushSettings &brush, const Style &style, const char *revert_tip = nullptr);
/* Where the last brush_row's preview was (for tests). */
struct BrushRowPlace {
  ImVec2 min, max;
  bool drawn = false;
};
BrushRowPlace brush_row_place();
/* Opens the Brush Settings window on the selected shapes' brush or the Draw tool's (on its Brushes tab
 * when `presets`; on its Brush Settings tab at `section`, counted down its list from Drawing, when that is 0 or more). */
void brush_window_open(BrushTarget target, bool presets = false, int section = -1);
/* Opens it on a saved brush, the library's or the project's, as Edit Brush: its settings and name, kept in it by Save or
 * dropped by Cancel, the window then as it was. The Draw tool draws with it meanwhile. */
void brush_edit_open(Context &C, const std::string &name, bool library);
/* Whether a saved brush is being edited, which, and whether anything of it is changed. */
bool brush_edit_on(std::string *r_name = nullptr, bool *r_changed = nullptr);
/* An editable curve as the brush window's Custom curves (Preferences' Pressure Curve): `stored` empty shows `fallback`.
 * True while it changes; `r_done` set when an edit ends (a drag let go, a point added or taken out). */
bool ui_curve_graph(TimingCurve &stored, const TimingCurve &fallback, const char *tip, bool *r_done);
/* Layer Colors' rows (ui_row_label rows): the colour of each brush layer with Layer Color on, then Reset (back to the
 * colours of the brush preset `b` was loaded from, `b.preset`); the switch, Strength and Color Blend are Brush
 * Settings'. True when anything changed; `r_finished` set when an edit ends (an undo step's place). Properties' rows
 * for a line. `ids` keeps two lists' widgets apart. With `several` lines picked Reset (`r_reset`) is for each of them, to its
 * own brush's colours, which the caller sees to for the others; `others_changed`: one of those has something to reset. */
bool brush_layer_colors_rows(Document &doc, BrushSettings &b, bool *r_finished, const char *ids, bool several,
                             bool others_changed, bool *r_reset);
/* Whether Layer Colors has anything to show for `b`: a layer with it on. */
bool brush_layer_colors_shown(Document &doc, const BrushSettings &b);
/* The Taper panel's bar for `b`, `w` pixels long and `thick` across: each pixel column's width (0-1 of the line's)
 * and opacity, as a line that size drawn with the brush tapers. */
void taper_bar_widths(const BrushSettings &b, float w, float thick, std::vector<float> &r_width,
                      std::vector<float> &r_opacity);
/* Draws the window while it's open. Call once per frame. */
void brush_window_draw(Context &C);
/* The interface is `ratio` times the size it was: the size kept for each of its tabs with it. */
void brush_window_rescaled(float ratio);
/* Shows or takes back the hovered preset (call once per frame, after the UI is drawn). */
void brush_editor_frame_end(Context &C);
/* The hovered preset taken off what it is shown on, before anything edits or saves it (shown again at the end of the frame
 * while the mouse is still there). */
void brush_hover_take_off(Context &C);

/* How the UI names a brush: the preset it matches ("Ink"), "Custom" when it matches none (edited
 * since it was loaded, or never one), or "Solid line". */
std::string brush_shown_name(const Document &doc, const BrushSettings &brush);
/* The Draw tool's brush button: a preview stroke of `brush` in a..b, and its popover's contents, the brush panel (a
 * search over every brush; the groups, Recent, This file and the library's, down the left; the group's brushes down
 * the right, right-click for Edit, Replace with Current Brush, Duplicate and Delete; Add Brush at the bottom). The
 * Brush Settings window's Brushes tab is the same panel. */
/* `under`: the colour the preview is painted onto (the button's, as ImGui keeps it). */
void brush_button_preview(ImDrawList *dl, const Document &doc, const BrushSettings &brush, const Style &style, ImVec2 a,
                          ImVec2 b, unsigned int under);
void brush_tool_popover(Context &C);
/* A brush's preview stroke in a..b, in Brush Preview's colour on `under` (the colour behind it, as ImGui keeps it);
 * `key` is its own place's. Drawn on a later frame when this one has done its share. */
void brush_sample_draw(ImDrawList *dl, const std::string &key, const BrushSettings &settings, ImVec2 a, ImVec2 b,
                       unsigned int under, float alpha);
/* A dropdown of the licences a brush can be shared under; true when it changed. */
bool brush_licence_combo(const char *id, std::string *licence);
/* The library's groups changed while the brush panel may be open: read again, showing `group` if it's there. */
void brush_panel_groups_changed(const std::string &group);
/* The preset icon: three sliders, centred in the box a..b. */
void brush_preset_icon(ImDrawList *dl, ImVec2 a, ImVec2 b, unsigned int color);

/* The mouse is over the Custom Hardness curve (or a drag in it goes on): X and V are its, not the editor's under it. */
bool brush_falloff_graph_hovered();
/* The rows the Brush Settings window's last drawn section drew ("label", "label*" an Advanced one shown because the
 * brush changed it, "label?" one only the search found) and how many Advanced hid (tests). */
std::vector<std::string> brush_settings_rows_drawn(int *r_hidden);
/* Where the Brush Settings window's parts were drawn last, by name ("window", "tab:Brushes", "group:Pens", "brush:Ink",
 * "add"): for tests. */
const std::map<std::string, ImVec4> &brush_window_places();
/* Whether a section's row shows with Advanced off. */
bool brush_settings_row_simple(const std::string &section, const std::string &label);
/* The rows a search for `find` finds by their names or older ones, (section, row): for tests. */
std::vector<std::pair<std::string, std::string>> brush_settings_found(const std::string &find);

}  // namespace oanim
