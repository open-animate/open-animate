#pragma once

/* Find Colours Under Pointer (the button by Preferences' search): what colours, of those a theme sets, draw the
 * thing under the pointer. While it is on, every colour handed out by name (ui_col, the ImGui style's, the Accent
 * Color's shades) carries where it came from in its lowest bits, a step of a few levels no eye sees, so the shapes of
 * a drawn frame can be told apart by what coloured them (colour_sample_collect). The pointer then finds every shape
 * under it, not only the top pixel's (equal and see-through colours can't be told apart by pixels): the wheel steps
 * from the smallest thing under it to the window, and a click picks one. */

#include <string>
#include <vector>

#include "imgui.h"

namespace oanim {

/* Where a colour came from: a named colour (UiColor), or a main colour (UI_SOURCE_MAIN + ui_colors.hh's UI_MAIN_*). */
inline constexpr int UI_SOURCE_MAIN = 1000;
/* "list.row_alt", or a main colour's Preferences name ("Accent Color"); its colour now, 0xRRGGBB. */
std::string colour_source_name(int source);
unsigned int colour_source_rgb(int source);

bool colour_sample_on();
void colour_sample_start();
void colour_sample_cancel();
/* True once after sampling starts or stops: the ImGui style is set again (theme_apply) so its colours are marked or
 * not. */
bool colour_sample_restyle_take();
/* `col` (ImU32) marked as coloured by `source` while sampling, kept for this frame; as it is otherwise. */
unsigned int colour_sample_mark(unsigned int col, int source);
/* The ImGui style's colours marked by their sources (style_sources: one per ImGuiCol, -1 for none) while sampling. */
void colour_sample_mark_style(ImVec4 *colors, const int *style_sources, int count);
/* The source a colour marked this frame came from, or -1. */
int colour_sample_source(unsigned int col);
/* Something drawn in [min, max] on `dl` whose vertices can't say what coloured it (an icon's picture, tinted): by
 * `source`, or by the colour `fixed` (ImU32) no setting changes when `source` is -1. */
void colour_sample_note(const ImDrawList *dl, ImVec2 min, ImVec2 max, int source, unsigned int fixed = 0);
/* Each frame while on: before the interface is drawn, and once ImGui has rendered it. */
void colour_sample_frame_begin();
void colour_sample_collect(const ImDrawData *data);
/* The outline of what is under the pointer and its label; the wheel, a click and Esc. After every window is drawn. */
void colour_sample_overlay();

/* What a click picked: the sources it is drawn in, colours no setting changes (0xRRGGBB), and where it was. */
struct ColourPick {
  std::vector<int> sources;
  std::vector<unsigned int> fixed;
  std::string label;
};
/* The last pick, once. */
bool colour_sample_take(ColourPick *r_pick);
/* As a click on the `level`th thing under `p` (0 the smallest) picks it, sampling over; false with nothing there. */
bool colour_sample_pick_at(ImVec2 p, int level);

/* The things stacked under `p` in the last frame collected, smallest first, with what is drawn inside each. */
struct ColourLevel {
  ImVec2 min, max;
  std::string window;
  std::vector<int> sources;
  std::vector<unsigned int> fixed;
};
std::vector<ColourLevel> colour_sample_levels(ImVec2 p);

}  // namespace oanim
