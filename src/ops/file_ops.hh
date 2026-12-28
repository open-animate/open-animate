#pragma once

/* File operators: wm.read_homefile (New), wm.open_mainfile,
 * wm.save_mainfile, wm.save_as_mainfile, wm.save_copy, wm.save_incremental, wm.revert_mainfile,
 * wm.recover_last_session and wm.recover_auto_save. Each takes an optional `filepath`
 * argument; without one, the window shows a file dialog.
 *
 * Autosave and recovery: while there are unsaved changes the document is
 * written every few minutes to the autosave folder, a clean quit writes quit.oanim, and
 * File > Recover opens either. Autosaves of a session that crashed stay behind to recover. */

#include <cstdint>
#include <functional>
#include <string>
#include <vector>

namespace oanim {

struct Context;
struct Document;

void file_operators_register();

/* The document changed since it was last saved or opened. */
bool document_is_dirty(const Context &C);

/* Opens a .oanim file (no unsaved-changes check). Reports and returns false on failure. */
bool document_open(Context &C, const std::string &path);
/* Saves to the current file, asking for a path first if there is none, then runs `then`
 * (used by the unsaved-changes prompt: Save, then quit). */
void document_save_then(Context &C, std::function<void()> then);
/* The save the window asked about (App::draw_saved_over_prompt): over the file, or `as` another; `then` after it. */
void document_save_confirmed(Context &C, bool as, const std::function<void()> &then);

/* Writes the document to `path` as Save Copy does (its workspaces and edits not yet keyed in it), but quietly: no
 * report, not in Recent Files (a bug report's copy). */
bool document_write_quiet(Context &C, const std::string &path, std::string *r_error);

/* %LOCALAPPDATA%\OpenAnimate (Linux: ~/.local/share/OpenAnimate; the Microsoft Store's copy: its package's own
 * folder), created on first use: what every version shares. Each version's own settings are in a folder in it
 * (ops/user_settings.hh). */
std::string user_data_dir();
/* In the Microsoft Store's copy, where one installed from elsewhere keeps its; else "". */
std::string user_data_dir_outside_store();
/* Where crash reports go: <user_data_dir>/crashes (see core/crash.hh). */
std::string crash_dir();
std::string autosave_dir();
/* A new document as File > New makes it: one vector layer, Preferences' frame rate, end frame and Auto-Key. */
Document document_new();
std::string quit_file_path();

/* The autosave's name for the project at `filepath` ("": untitled): walk_12345_autosave.oanim. */
std::string autosave_name_for(const std::string &filepath);
/* Writes an autosave when the interval has passed and there are changes since the last one. */
void autosave_update(Context &C, uint64_t now_ns);
/* A clean quit: writes quit.oanim and removes this session's autosave. */
void autosave_quit(Context &C);

struct RecoverableFile {
  std::string path;
  /* "walk.oanim  -  2026-10-18 14:05" */
  std::string label;
};
/* Autosaves, newest first. */
std::vector<RecoverableFile> autosave_files();

/* Most recently opened or saved files, newest first. Not recorded in background mode. */
std::vector<std::string> recent_files();

}  // namespace oanim
