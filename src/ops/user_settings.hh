#pragma once

/* Each version's own settings. Versions install side by side (0.1 and 0.2), and each keeps its preferences, tool pie,
 * recent files and the user's scripts in a folder of its own, %LOCALAPPDATA%\OpenAnimate\<major.minor>, so one
 * version's scripts and settings never upset another's. 0.1.1 takes 0.1.0's place and its settings. Autosaves, crash
 * reports and the last session are every version's (user_data_dir). */

#include <string>
#include <vector>

namespace oanim {

struct Context;

/* This version's settings folder (UTF-8). */
std::string settings_dir();
/* Makes it at start-up. The first version to keep its own takes a copy of what every version shared before, and the
 * Microsoft Store's copy one of those of a copy installed from elsewhere. */
void settings_dir_prepare();

/* The newest version older than this one with settings to bring over ("0.1"), or "". */
std::string settings_previous_version();
/* True in the first run of a version with no settings of its own while an older one has some: the splash offers them.
 * Off once they are brought over. */
bool settings_offered();
/* Copies the older version's settings over this one's and puts them to use. False when there are none. `r_left` gets
 * the names of those that couldn't be brought over (damaged, or not to be written here): this version's stay. */
bool settings_import_previous(Context &C, std::vector<std::string> *r_left);

}  // namespace oanim
