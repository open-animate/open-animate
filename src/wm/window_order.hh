#pragma once

struct SDL_Window;

namespace oanim {

/* Puts a window (its Win32 handle) behind every other window without activating it: a private copy for tests opens
 * under the user's windows rather than over them. */
void window_send_to_back(void *hwnd);

#ifndef _WIN32
/* The app's name and id, by which a desktop finds its menu entry (before SDL starts), and a window's icon (Linux): Windows
 * and the Mac take it from the app itself. */
void app_identity_set();
void window_icon_set(SDL_Window *window);
#endif

}  // namespace oanim
