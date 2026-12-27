#include "wm/system_contrast.hh"

#ifndef WIN32_LEAN_AND_MEAN
#  define WIN32_LEAN_AND_MEAN
#endif
#ifndef NOMINMAX
#  define NOMINMAX
#endif
#include <windows.h>

namespace oanim {

bool system_contrast_read(SystemContrast *r_contrast)
{
  HIGHCONTRASTW hc{};
  hc.cbSize = sizeof(hc);
  if (!SystemParametersInfoW(SPI_GETHIGHCONTRAST, sizeof(hc), &hc, 0)) {
    return false;
  }
  const auto colour = [](int index) {
    const COLORREF c = GetSysColor(index);
    return uint32_t(GetRValue(c)) << 16 | uint32_t(GetGValue(c)) << 8 | uint32_t(GetBValue(c));
  };
  r_contrast->on = (hc.dwFlags & HCF_HIGHCONTRASTON) != 0;
  r_contrast->window = colour(COLOR_WINDOW);
  r_contrast->window_text = colour(COLOR_WINDOWTEXT);
  r_contrast->highlight = colour(COLOR_HIGHLIGHT);
  r_contrast->highlight_text = colour(COLOR_HIGHLIGHTTEXT);
  r_contrast->gray_text = colour(COLOR_GRAYTEXT);
  r_contrast->button_face = colour(COLOR_BTNFACE);
  r_contrast->button_text = colour(COLOR_BTNTEXT);
  r_contrast->hot_light = colour(COLOR_HOTLIGHT);
  return true;
}

}  // namespace oanim
