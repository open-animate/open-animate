#pragma once

/* The colour picker every colour swatch opens (ui_color_edit): three buttons at the top for its pages (the colour square, the
 * HSV and RGB sliders together, the Lab sliders), the alpha under them, then the last colours picked and the colour there
 * is, with a small swatch of the one it opened with. A click outside keeps the colour, Esc puts the old one back. The page
 * and the last colours are kept in this version's settings (color-picker.json). */

#include <map>
#include <string>
#include <vector>

#include "imgui.h"

namespace oanim {

/* Opens it under the item just drawn (its swatch), as the popup `popup` of this ID scope. */
void color_picker_open(const char *popup, const float rgba[4], bool alpha);

struct ColorPickerResult {
  /* `rgba` was changed this frame. */
  bool changed = false;
  /* The edit has ended: the picker closed with the colour changed and kept. Not with Esc, which leaves nothing to undo. */
  bool finished = false;
  /* That change put back the colour it opened with (Esc, or Original). */
  bool given_back = false;
  /* Only its Alpha has changed since it opened. */
  bool alpha_only = false;
  /* The colour was changed by something else (undo, another thing picked): the edit goes on from that one, which Esc now
   * puts back. */
  bool began_again = false;
  /* Its eyedropper was clicked (the picker is closed). */
  bool eyedropper = false;
};
/* Draws it while it is open; called each frame for the swatch it was opened from. */
ColorPickerResult color_picker_draw(const char *popup, float rgba[4], bool alpha);

/* A colour picked some other way (the eyedropper, a hex typed beside a swatch) goes with the last ones. */
void color_picker_recent_add(const float rgba[4], bool alpha);
/* Whether a picker began again this frame (ColorPickerResult::began_again). */
bool color_picker_began_again();
/* Once a frame: a picker whose swatch is gone keeps its colour. */
void color_picker_frame_end();

/* Test hooks: where its parts were last drawn, by name ("page:Lab", "track:Hue", "number:Red", "recent:0", "original",
 * "hex", "square", "hue", "swatch:<id>"); its page; and the last colours. */
const std::map<std::string, ImVec4> &color_picker_places();
void color_picker_place_add(const std::string &name, ImVec2 min, ImVec2 max);
bool color_picker_is_open();
/* Whether the picker open has changed its colour since it opened (or since that was undone): an edit with no step yet. */
bool color_picker_changed();
/* Whether a picker went with its swatch since last asked, its colour changed and without an undo step yet. */
bool color_picker_step_take();
/* That edit has its step now. */
void color_picker_stepped();
/* The picker open goes on from the colour its owner gives next, the one Esc then puts back. */
void color_picker_begin_again();
std::string color_picker_page();
std::vector<std::string> color_picker_recent();

}  // namespace oanim
