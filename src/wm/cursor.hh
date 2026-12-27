/* The Transform boxes' cursors: white with a black border and round corners, drawn here since the system has none of
 * them, and shown as the system's own (so they keep up with the mouse). */

#pragma once

#include <cstdint>
#include <vector>

struct SDL_Surface;
struct SDL_Window;

namespace oanim {

/* Turn: a curved arrow with two heads. Shear: a straight one. Move: four arrows. Plus: a plus, as wide as Move's
 * arrows reach (the Shape tool's: adding a shape). Cross: a thin, wider cross open in the middle (B: a box is about to
 * be dragged). */
enum class CursorSign : uint8_t { None, Turn, Shear, Move, Plus, Cross };

/* The cursor for this frame: `sign` turned clockwise on screen by `angle` (radians) from pointing up. Anything ImGui
 * sets in the same frame wins. */
void cursor_want(CursorSign sign, float angle = 0.0f);

/* Shows what the last frame wanted (the main loop, after ImGui's backend has set its own). */
void cursor_apply(SDL_Window *window);
/* What the last frame shown wanted, for tests (None when ImGui's own cursor won). */
CursorSign cursor_last_shown();
/* Whether it hid the cursor (tests). */
bool cursor_last_hidden();

/* A modal holding the mouse this frame (Continuous Grab): the cursor wraps round
 * inside `lo`-`hi` (window pixels), so a move goes on past an edge, the mouse ImGui sees running on past it as if the
 * editor went on. Shown as four arrows (G), or `hidden` (R and S, which draw their own at the end of their dashed
 * line). The app wraps it from the next frame, not for a pen or a script's mouse, nor with Continuous Grab off. */
void cursor_grab_want(float lo_x, float lo_y, float hi_x, float hi_y, bool hidden);
struct CursorGrab {
  bool on = false;
  bool hidden = false;
  float lo_x = 0.0f, lo_y = 0.0f, hi_x = 0.0f, hi_y = 0.0f;
};
/* What the last frame asked for (the app, at the start of a frame; taken once). */
CursorGrab cursor_grab_take();
/* Where the cursor at `v` goes along one axis: from past one end to as far in
 * from the other, `lo` and `hi` themselves kept clear of so it never sits on an edge. */
float cursor_wrap(float v, float lo, float hi);

/* Its picture: `size` pixels each way (32 at 100%), RGBA, top row first, not premultiplied. */
std::vector<uint8_t> cursor_image(CursorSign sign, float degrees, int size);
/* It as the system takes it, for a window whose interface is drawn at `scale` with `density` pixels to each of the
 * system's own units: 32 at 100% on screen. A system that gives sizes in units of several pixels (a Mac's sharp
 * screens) is given it in those, with a picture of every pixel as its alternate. The caller's to destroy; null where
 * none could be made. */
SDL_Surface *cursor_surface(CursorSign sign, float degrees, float scale, float density);

}  // namespace oanim
