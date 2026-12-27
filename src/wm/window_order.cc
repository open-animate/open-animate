#include "wm/window_order.hh"

#include <windows.h>

namespace oanim {

void window_send_to_back(void *hwnd)
{
  SetWindowPos(static_cast<HWND>(hwnd), HWND_BOTTOM, 0, 0, 0, 0, SWP_NOSIZE | SWP_NOMOVE | SWP_NOACTIVATE);
}

}  // namespace oanim
