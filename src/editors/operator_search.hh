#pragma once

/* Operator Search (F3, Edit > Operator Search): a list at the mouse of what can be done here, narrowed by typing. The
 * one picked runs as its key would over the editor the search was opened in. Ported from Blender's Search Operator. */

#include <string>
#include <vector>

#include "wm/context.hh"

namespace oanim {

struct OperatorSearchRow {
  std::string idname;
  /* The operator's group as shown before its name ("Mesh"). */
  std::string group;
  std::string name;
  std::string shortcut;
};

/* What can run now with the mouse over `area` and matches `text`: every word typed starts a word of the group or the
 * name, or the name holds the whole text. Names starting with the text come first. */
std::vector<OperatorSearchRow> operator_search_rows(Context &C, const std::string &text, const std::string &area);

/* Opens it at the mouse on the next redraw. */
void operator_search_open(Context &C);
bool operator_search_is_open();

/* Before the editors are drawn: runs the one picked. After them: the list. */
void operator_search_run_picked(Context &C);
void operator_search_draw(Context &C);

/* The operators left out because they need something given to them, for a test that each is there. */
std::vector<std::string> operator_search_left_out();

}  // namespace oanim
