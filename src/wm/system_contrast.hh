#pragma once

/* Windows' contrast themes (Settings > Accessibility > Contrast themes): whether one is on and its colours, for
 * Preferences' Follow Contrast Themes. */

#include "assets/asset_library.hh"

namespace oanim {

/* Reads them now; false if Windows wouldn't say. */
bool system_contrast_read(SystemContrast *r_contrast);

}  // namespace oanim
