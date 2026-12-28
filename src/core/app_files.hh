#pragma once

/* Where the app's own files are: the scripts, fonts, brushes, splash picture and Python.
 *
 * In a packaged copy they all sit next to the executable. In a build some are read from the source tree instead, so
 * edits apply without rebuilding: the build writes source_paths.txt next to the executable, its first line the source
 * tree and its second the Python installation. The executable itself names no folder of the computer it was built on. */

#include <filesystem>
#include <string>

namespace oanim {

/* The app's version ("0.1.0", or a test build's "0.2.0 Beta 1", from CMakeLists.txt), and the part of it that versions installed side by side differ by
 * ("0.1"): 0.1.1 takes 0.1.0's place, 0.2 goes beside it. */
const char *app_version();
const std::string &app_version_series();

/* The package this runs from when it is the Microsoft Store's copy (its family name), else "". */
const std::string &app_store_package();
/* For tests: as if it ran from this package. */
void app_store_package_simulate(const std::string &family);

/* The folder the executable is in. */
const std::filesystem::path &app_dir();

/* The program itself, by its full path. */
const std::filesystem::path &app_program();

/* `packaged` next to the executable when it's there, else `source` in the source tree; where the packaged one should
 * have been when neither is. Both are relative. */
std::filesystem::path app_file(const std::filesystem::path &packaged, const std::filesystem::path &source);

/* The home of the embedded Python: python\ next to the executable, else the installation the build used. Empty when
 * there is neither (on Linux, the system's Python, which knows its own). */
std::filesystem::path app_python_home();

/* Whether `text` is UTF-8 throughout, as everything saved must be (a file's name on Linux is any bytes). */
bool text_is_utf8(const std::string &text);
/* `text` with each byte that isn't UTF-8 shown as the "?" in a diamond: a name taken from a file's. */
std::string text_readable(const std::string &text);

/* `name` (a document's, a layer's) as a file's: without what a system refuses in one, "Untitled" where it is empty. */
std::string name_for_file(std::string name);

/* Writes a small file whole: beside it first, then in its place, so a disk with no room left, or a crash meanwhile,
 * leaves the one there was. False when it couldn't be written. */
bool file_replace(const std::filesystem::path &path, const std::string &text);

}  // namespace oanim
