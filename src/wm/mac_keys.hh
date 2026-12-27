#pragma once

/* Cmd on a Mac: every Ctrl shortcut works with it too, Ctrl still working, but for the ones macOS has uses of its own
 * for. Kept apart from the main loop so that it is tested on every system (tests/test_mac_keys.py). */

#include <SDL3/SDL_events.h>

namespace oanim {

/* Whether Cmd with this key is macOS's (hide, minimize, search, close, switch windows or apps, stop): then the app does
 * nothing for it, and only Ctrl itself runs the app's shortcut. */
inline bool mac_key_is_system(SDL_Keycode key, SDL_Keymod mod)
{
  if (mod & SDL_KMOD_SHIFT) {
    return false;
  }
  if (mod & SDL_KMOD_ALT) {
    return key == SDLK_Q;
  }
  return key == SDLK_H || key == SDLK_M || key == SDLK_SPACE || key == SDLK_W || key == SDLK_GRAVE ||
         key == SDLK_PERIOD || key == SDLK_TAB;
}

/* A key's event with Cmd made Ctrl, in the event itself: the keymap, the tools and ImGui then all agree. False when the
 * press is macOS's and is to be left out. */
inline bool mac_key_event(SDL_KeyboardEvent &key)
{
  if (key.key == SDLK_LGUI || key.key == SDLK_RGUI) {
    const bool left = key.key == SDLK_LGUI;
    key.key = left ? SDLK_LCTRL : SDLK_RCTRL;
    key.scancode = left ? SDL_SCANCODE_LCTRL : SDL_SCANCODE_RCTRL;
  }
  else if (key.down && (key.mod & SDL_KMOD_GUI) && !(key.mod & SDL_KMOD_CTRL) && mac_key_is_system(key.key, key.mod)) {
    return false;
  }
  if (key.mod & SDL_KMOD_GUI) {
    key.mod = SDL_Keymod((key.mod & ~SDL_KMOD_GUI) | SDL_KMOD_LCTRL);
  }
  return true;
}

}  // namespace oanim
