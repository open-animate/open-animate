#pragma once

/* The Preferences window (Edit > Preferences): its sections down the
 * left in groups (Interface and Animation; Themes; Input and Keymap; Save & Load, File Paths and System; Developer),
 * a search over every setting's name, tooltip and words, Changed Only, an orange dot on each setting changed from its
 * default (a colour from its theme preset's), a right-click menu and Backspace to put one back, its own undo (Ctrl Z,
 * Ctrl Shift Z), and the menu at its bottom left (Auto-Save Preferences, Save, Save As, Load, Revert, Load Factory). */

#include <string>
#include <vector>

namespace oanim {

struct Context;
struct KeyEvent;

/* Draws the window while `*open`. */
void preferences_window_draw(Context &C, bool *open);
/* Opens it at a section ("input") and, if given, outlines a panel in it ("Pressure Curve"). */
void preferences_window_open(const std::string &section, const std::string &panel = std::string());
bool preferences_window_open_requested();
/* Closes it from a script, as its x does. */
void preferences_window_close();
/* Test hook: the names of the rows a search finds (Show All Colours and Changed Only off). */
/* The rows a search finds: `where` "main" the search down the left (every section but Themes), "themes" Themes' own,
 * "all" both. */
std::vector<std::string> preferences_search_rows(Context &C, const std::string &query, const std::string &where = "all");
/* Themes > All Colours seen by name (0) or as the tree (1), and one of its pop-ups opened: "check" (Check Theme),
 * "matching" (Set Matching) or "rule:<colour>" (a colour's rule). */
void preferences_colour_tools_show(int all_view, const std::string &popup);
/* Test hook: Check Theme's Fix of a colour by name, or its Fix All (""). */
void preferences_theme_fix(Context &C, const std::string &color);
/* Test hook: the rows Find Colours Under Pointer's pick last listed (Set on This, Worked Out From) and its label. */
void preferences_pick_rows(std::vector<std::string> *r_set, std::vector<std::string> *r_from, std::string *r_label);
/* Test hooks: the last pick's other settings listed (Icon Rim, Font, the strengths), and those colours drawn by
 * `colours` ("panel.icon", "main.text") would list. */
std::vector<std::string> preferences_pick_other_rows();
/* Test hooks: the pointer on a preset in the Preset list (none, off it), and the preset picked there. */
void preferences_preset_point(Context &C, const std::string &name);
bool preferences_preset_pick(Context &C, const std::string &name);
std::vector<std::string> preferences_pick_settings(const std::vector<std::string> &colours);
/* A key pressed: true when the window takes it (a shortcut being set in its Keymap, or the window under the mouse or
 * typed into), so the document's shortcuts don't run. */
bool preferences_window_key(const KeyEvent &key);

}  // namespace oanim
