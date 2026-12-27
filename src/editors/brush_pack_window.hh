#pragma once

/* Sharing brushes in the UI: the Export Brushes and Import Brushes windows, and brush
 * files dragged in from Explorer. */

#include <string>
#include <vector>

struct ImVec2;

namespace oanim {

struct Context;

/* Export Brushes on a group's brushes, all ticked that may be shared; only `preset` when it names one. */
void brush_export_window_open(Context &C, bool library, const std::string &group, const std::string &preset);

/* Takes brush files in: a lone new brush that's free to share straight into the library, else the Import Brushes window
 * on them all. `group`: where they go ("": each where it says). False when nothing was imported (a window opened, or
 * nothing could be read, which is reported). */
bool brush_files_take(Context &C, const std::vector<std::string> &paths, const std::string &group);

/* A file dropped on the window: true when it's brushes' (a pack, a brush, another program's, or a project that has
 * some), taken on the next frame with the others dropped with it. */
bool brush_file_dropped(const std::string &path, float x, float y);

/* A library group's row in the brush panel, as drawn this frame: files dropped on it go into it. */
void brush_group_place(const std::string &group, ImVec2 a, ImVec2 b);

/* The windows, and what files being dragged over would do. Call once per frame, after everything else. */
void brush_pack_windows_draw(Context &C);

/* The open window for tests: "", "export", "import" or "project", and what a drag says by the pointer. */
std::string brush_pack_window_shown();
std::string brush_drag_text();
void brush_pack_windows_close();

}  // namespace oanim
