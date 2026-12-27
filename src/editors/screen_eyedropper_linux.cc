/* No eyedropper over the whole screen on Linux (editors/screen_eyedropper.hh): Wayland lets no app read what others
 * show, so begin says no and the eyedropper within the window is used. */

#include "editors/screen_eyedropper.hh"

namespace oanim {

bool screen_eyedropper_begin()
{
  return false;
}

bool screen_eyedropper_update(bool *, float *)
{
  return false;
}

bool screen_eyedropper_alt_at_click()
{
  return false;
}

bool screen_eyedropper_cursor(void *, float *, float *, bool *r_alt, float *)
{
  *r_alt = false;
  return false;
}

void screen_eyedropper_swatch_color(const float *) {}

bool screen_eyedropper_active()
{
  return false;
}

void screen_eyedropper_end() {}

}  // namespace oanim
