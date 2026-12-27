#pragma once

/* Native Windows open and save dialogs (through SDL3). The dialog runs without blocking
 * the app; its callback runs later on the main thread, from file_dialog_process(). */

#include <functional>
#include <string>

namespace oanim {

using FileDialogDone = std::function<void(const std::string &path)>;

/* filter_name/pattern, e.g. "Python scripts" / "py". `done` runs only if a file was chosen.
 * `folder` is where the dialog starts (empty: wherever Windows remembers). */
void file_dialog_open(const char *filter_name, const char *pattern, FileDialogDone done,
                      const std::string &folder = {});
/* `keep`: other extensions a typed name may end in and keep (";"-separated, e.g. "sky"). */
void file_dialog_save(const char *filter_name, const char *pattern, const std::string &default_path,
                      FileDialogDone done, const char *keep = nullptr);

/* Where a dialog starts on a Mac, for a `name` with no folder: in `last`, the folder saved in before, else beside the
 * open `document`, else in Documents. (Left to the system, a bare name is taken as in the app's working folder, which
 * for an app opened from the Finder is the disk's own top folder: nothing can be saved there.) A name with a folder
 * keeps it; no name gives the folder alone, ending in a slash. */
std::string file_dialog_start(const std::string &name, const std::string &document, const std::string &last);

/* Picks a folder. */
void file_dialog_folder(FileDialogDone done);

/* Runs the callbacks of dialogs that have closed. Call once per frame, with the path of the document open ("" for a new
 * one), which a dialog may start beside. */
void file_dialog_process(const std::string &document);

/* What a save dialog's answer writes to: `path` with the filter's first extension added when it has none of the
 * pattern's (Windows asks about writing over a file only by the name as typed: "walk" over walk.oanim went unasked).
 * True when that adds the extension and the file is there, so the app asks first. */
bool file_dialog_save_target(const std::string &path, const char *pattern, std::string *r_path,
                             const char *keep = nullptr);
/* A save dialog's answer: `done` with the path to write, at once, or after Replace in the app's prompt. */
void file_dialog_save_chosen(const std::string &path, const char *pattern, FileDialogDone done,
                             const char *keep = nullptr);
/* The file waiting on the Replace prompt (empty when none), and its answer. */
std::string file_dialog_overwrite_pending();
void file_dialog_overwrite_answer(bool replace);
/* Draws the prompt while one waits. Call once per frame, in a window. */
void file_dialog_overwrite_draw();

}  // namespace oanim
