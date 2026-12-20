#pragma once

/* Where the app's own files are: the scripts, fonts, brushes, splash picture and Python.
 *
 * In a packaged copy they all sit next to the executable. In a build some are read from the source tree instead, so
 * edits apply without rebuilding: the build writes source_paths.txt next to the executable, its first line the source
 * tree and its second the Python installation. The executable itself names no folder of the computer it was built on. */

#include <filesystem>
#include <string>

namespace oanim {

/* The app's version ("0.1.0", from CMakeLists.txt), and the part of it that versions installed side by side differ by
 * ("0.1"): 0.1.1 takes 0.1.0's place, 0.2 goes beside it. */
const char *app_version();
const std::string &app_version_series();

/* The folder the executable is in. */
const std::filesystem::path &app_dir();

/* `packaged` next to the executable when it's there, else `source` in the source tree; where the packaged one should
 * have been when neither is. Both are relative. */
std::filesystem::path app_file(const std::filesystem::path &packaged, const std::filesystem::path &source);

/* The home of the embedded Python: python\ next to the executable, else the installation the build used. Empty when
 * there is neither (on Linux, the system's Python, which knows its own). */
std::filesystem::path app_python_home();

}  // namespace oanim
