/* The app's name and icon for the desktop, and what Linux's desktops have no one way of: a private copy's
 * window sent behind the others, and the system's contrast theme with its colours. */

#include <SDL3/SDL.h>

#include <string>

#include "core/app_files.hh"
#include "wm/system_contrast.hh"
#include "wm/window_order.hh"

namespace oanim {

void app_identity_set()
{
  SDL_SetAppMetadata("Open Animate", app_version(), "org.openanimate.OpenAnimate");
}

void window_icon_set(SDL_Window *window)
{
  const std::string path = app_file("icon/open_animate.png", "data/icon/open_animate.png").string();
  if (SDL_Surface *icon = SDL_LoadPNG(path.c_str())) {
    SDL_SetWindowIcon(window, icon);
    SDL_DestroySurface(icon);
  }
}

void window_send_to_back(void *)
{
  /* Wayland lets no app order its windows. */
}

bool system_contrast_read(SystemContrast *)
{
  return false;
}

}  // namespace oanim
