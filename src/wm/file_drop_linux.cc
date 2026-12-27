/* Files dragged over the window, on Linux (wm/file_drop.hh): SDL names them only once they are dropped, so there is no
 * preview while they are dragged, and its SDL_EVENT_DROP_FILE events are left as they come. */

#include "wm/file_drop.hh"

namespace oanim {

static FileDrag g_drag;

const FileDrag &file_drag()
{
  return g_drag;
}

void file_drag_set(const FileDrag &drag)
{
  g_drag = drag;
}

void file_drop_install(SDL_Window *) {}

}  // namespace oanim
