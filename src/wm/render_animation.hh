#pragma once

/* Render Animation (Ctrl F12): the play range through the camera, frame by frame as Render Frame makes them, into an
 * MP4 with the Media layers' sound or a PNG per frame. It renders a copy of the document a little each pass of the main
 * loop, so the app stays usable and edits made meanwhile aren't in it. */

#include <string>

namespace oanim {

struct Context;

struct RenderAnimation {
  /* A video's file, or for PNGs a folder (the frames named after the document) or a .png whose name they take:
   * walk.png makes walk_0001.png. */
  std::string path;
  /* What the frames are named after: the document's name, or its file's while it has none of its own. */
  std::string name;
  bool png = false;
  bool sound = true;
  /* PNGs only: a video has no transparency. */
  bool transparent = false;
  int frame_first = 0, frame_last = 0;
};

/* What the document's settings ask for: its format, sound and Transparent over its play range (no path yet). */
RenderAnimation render_animation_from_document(const Context &C);
/* A PNG's file name, for `frame`. */
std::string render_animation_png_path(const std::string &path, const std::string &document_name, int frame);

/* The window that asks for the format and where to save. */
void render_animation_window_open();
bool render_animation_start(Context &C, const RenderAnimation &options, std::string *r_error);
/* Stopped: a video isn't kept, PNGs already saved are. */
void render_animation_cancel();
/* Renders for a little while, from the main loop (minimized too). True while there is more to do. */
bool render_animation_step();
void render_animation_window_draw(Context &C);
/* Another project opened or begun: the window's question about the last one's frames goes. */
void render_animation_question_drop();
/* How many frames it asks about (0: it doesn't), `folder` (if any) picked first as its folder dialog's (tests). */
int render_animation_question(Context &C, const std::string &folder);
/* Stops and frees the renderer, on its OpenGL context. */
void render_animation_free();

struct RenderAnimationStatus {
  bool running = false;
  int done = 0, total = 0;
  /* How the last one ended: both empty before any, or after a Cancel. */
  std::string saved, error;
};
RenderAnimationStatus render_animation_status();

}  // namespace oanim
