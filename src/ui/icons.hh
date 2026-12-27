#pragma once

/* The interface's icons: SVG files in scripts/icons on a 16 x 16 grid, white where they draw and
 * black where they cut out what was drawn before them. Each is drawn into a texture at the size it
 * is shown (the interface's scale and a sharp display's pixels to a point taken into account), so it stays sharp and centred
 * at every size, and is tinted as it is drawn. */

#include <string>
#include <vector>

#include "imgui.h"

#include "ui/theme.hh"
#include "ui/ui_colors.hh"

namespace oanim {

/* Icon colours (icon_scene, icon_object, icon_object_data).
 * Ported from Blender's `release/datafiles/userdef/userdef_default_theme.c` (GPL-2.0-or-later). */
#define ICON_COL_DOCUMENT ImU32(ui_col(UiColor::IconDocument))
/* What every layer has (and references), the theme's Accent (Themes > Layer Types). */
#define ICON_COL_LAYER ImU32(ui_col(UiColor::LayerAccent))
/* Drawn layers' green, the theme's Vector colour (Themes > Layer Types). */
#define ICON_COL_DATA ImU32(ui_col(UiColor::LayerVector))

/* Where the icons drawn while an IconOnScope is alive sit, for the theme's icon colours and Icon Shadow: on panels
 * and buttons (Plain, Icon), on something in the Accent Color (Icon on Accent, the shadow judged against the
 * accent), or over the artwork (Canvas: as they are, no shadow). The one before is put back at its end. */
enum class IconOn { Plain, Accent, Canvas };
class IconOnScope {
 public:
  explicit IconOnScope(IconOn on);
  ~IconOnScope();
  IconOnScope(const IconOnScope &) = delete;
  IconOnScope &operator=(const IconOnScope &) = delete;

 private:
  IconOn was_;
};

/* What the icons drawn while an IconBackScope is alive sit on (0xRRGGBB), for their Icon Shadow; without one, a
 * pop-up's or menu bar's colour, else the Panel colour. The one before is put back at its end. */
class IconBackScope {
 public:
  explicit IconBackScope(unsigned int rgb);
  ~IconBackScope();
  IconBackScope(const IconBackScope &) = delete;
  IconBackScope &operator=(const IconBackScope &) = delete;

 private:
  long long was_;
};

/* A hand-drawn icon's colour (lines and shapes standing in for an SVG: the timeline's playback buttons, grips) with
 * the theme's Icon colour laid on, or Icon on Accent's when it sits on the Accent Color. */
ImU32 ui_icon_ink(ImU32 col, bool on_accent = false);

/* The eight ways a halo's copies are moved, `r` pixels each. */
inline constexpr int UI_ICON_HALO_WAYS[8][2] = {{-1, 0}, {1, 0}, {0, -1}, {0, 1}, {-1, -1}, {1, 1}, {-1, 1}, {1, -1}};

/* The theme's Icon Shadow for a hand-drawn icon of colour `col` (as ui_icon_ink gives it): true when it wants one
 * (hard to see on what it sits on, IconBackScope's, or the Accent Color with `on_accent`), with the rim's colour,
 * opaque (Icon Rim laid on that background), and its width `r`. Drawn as the icon's shapes again in `rim`, moved `r`
 * each of UI_ICON_HALO_WAYS, before the icon: being opaque, the copies make one even rim. */
bool ui_icon_halo(ImU32 col, bool on_accent, ImU32 *rim, float *r);
/* For tests, in a window: toolbar picture `name` (a file under scripts/icons) at `w` by `h`, its pixels and its
 * rim's with Rim Colour Own Colour (0xRRGGBB of those at least half covered, the rim's only where the picture isn't),
 * false without GL. */
bool ui_icon_rim_pixels(const char *name, int w, int h, std::vector<unsigned int> *icon,
                        std::vector<unsigned int> *rim);
/* Whether that picture is drawn with its rim on `back` (0xRRGGBB), false without GL. */
bool ui_icon_rim_shown(const char *name, int w, int h, unsigned int back, bool *r_shown);

/* For tests, in a window: the images drawn for icon `name` (a toolbar picture with `layered`), `size` square at `min`
 * on `back` (0xRRGGBB), on a display of `density` pixels to a unit: its rim's first when it has one, each with the
 * corners it is drawn between and its texture's size. None without GL. */
struct IconImageDrawn {
  ImVec2 min, max;
  int w, h;
};
std::vector<IconImageDrawn> ui_icon_images(const char *name, bool layered, ImVec2 min, float size, float density,
                                           unsigned int back);

/* Draws icon `name` (scripts/icons/<name>.svg) filling the square of `size` at `min`, in `col`.
 * The square is put on the screen's whole pixels. False when there is no such icon (nothing is drawn). */
bool ui_icon(ImDrawList *dl, const char *name, ImVec2 min, float size, ImU32 col);
/* The same, centred on `center`. */
bool ui_icon_centered(ImDrawList *dl, const char *name, ImVec2 center, float size, ImU32 col);
/* An icon `height` pixels tall at `min` whose width follows its SVG's (a wide key, such as key_empty2): the width
 * drawn, 0 when there is no such icon. */
float ui_icon_wide(ImDrawList *dl, const char *name, ImVec2 min, float height, ImU32 col);
/* How wide `ui_icon_wide` draws icon `name` at `height` (0 when there is none). */
float ui_icon_width(const char *name, float height);

/* Full-colour icons in layers, as exported from the toolbar's design mockup: one layer a line,
 * each a picture of its own laid over the ones before; a "mono" layer is white where it draws and black where it cuts
 * (within itself) and is tinted its data-mono colour, a "colour" layer keeps its own colours, and a layer with a
 * data-mask is multiplied by that mask's luminance. `name` is under scripts/icons; it is drawn filling `size` pixels at
 * `min` (on whole pixels), faded by `alpha`. Its rim is judged against the Accent Color with `on_accent`, else an
 * IconBackScope's colour (a tile under the pointer), else the toolbar's tile. False when there is no such icon. */
/* A layered icon's colour `rgb` (0xRRGGBB, as its SVG has it) as drawn now: a grey or white the toolbar's Icon (Picked)
 * laid on; a part's colour (`ICON_PARTS` in icons.cc: Selection's, Vector's, ... the weights') its named colour, as
 * colourful as Icon Saturation says, kept 3:1 from the toolbar's tile with Keep Parts Readable, and on the picked
 * tool's tile (`on_accent`) as Parts on Accent says; any other colour as it is. The parts' named colours are added to
 * `r_parts`. */
unsigned int icon_part_shown(unsigned int rgb, bool on_accent, std::vector<int> *r_parts = nullptr);
/* The same for a part named outright (`part`, an icon.part.* colour), for pictures drawn white and tinted per part
 * (the timeline header's). */
unsigned int icon_part_color_shown(UiColor part, bool on_accent);
/* What icon_part_shown adds to `r_parts` for a light grey or white: the picture's main part (no named colour of its
 * own, the toolbar's Icon). */
inline constexpr int ICON_PART_MAIN = -1;
bool ui_icon_layered(ImDrawList *dl, const char *name, ImVec2 min, ImVec2 size, float alpha = 1.0f,
                     bool on_accent = false);

/* The toolbar's icons (scripts/icons/toolbar/index.json): the file drawn for `key`, as export.js names them
 * ("button|vector|draw|fillpen", "strip|...", "shelf|...", "menu|..."), and the size it was drawn for at 1x; null when
 * the mockup has no icon for it. */
struct ToolbarIcon {
  const char *file;
  float w, h;
};
const ToolbarIcon *toolbar_icon(const std::string &key);

}  // namespace oanim
