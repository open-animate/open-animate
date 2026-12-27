#pragma once

/* Draw tool presets: the kinds of pen the shelf along the bottom of the viewport offers while Draw is the
 * tool (its asset shelf), each with how it makes a line.
 *
 * - The Stroke Pen's pens are brushes (assets/brush_presets.hh): every brush preset of the library is one, its
 *   Drawing settings (BrushSettings' draw_*) how it makes a line. The Pens group's (Ink, Pencil, Marker, Tapered,
 *   Mouse, which come with the app) show under Pens, the rest under Brushes.
 * - Built-in presets come with the app: the Fill Pen, the Bezier Pen, the Fill Eraser, the Stroke Eraser and the
 *   Vector Trimmer.
 * - The shelf shows one tile for each kind of pen (draw_shelf_tools): the Stroke Pen draws with the brush picked on
 *   the header's brush button.
 * - Saved presets live in the asset library, <library>/Draw Presets/<Name>.oadraw (JSON), for every
 *   project (a Stroke Pen's with its brush), picked with draw.preset_load: the shelf doesn't list them.
 *
 * Picking one copies its settings into the tool: nothing stays linked. Colours are
 * no part of a preset: changing pen doesn't change what colour is being drawn with. */

#include <string>
#include <vector>

#include "data/ink_stroke.hh"
#include "data/vector.hh"

namespace oanim {

struct DrawPreset {
  std::string name;
  DrawMode mode = DrawMode::Freehand;
  InkSettings ink;
  /* Document units, as Style::line_width (0: a brush's pen leaves the width as it is). */
  float line_width = 0.008f;
  /* "Pens", "Brushes", "Erasers", "Trim" (built-in) or "Mine" (saved with draw.preset_save). */
  std::string category;
  bool builtin = false;
  /* A Stroke Pen's brush: its look and how it draws (`ink`'s Drawing settings are this brush's). From a brush preset
   * of the library (`from_brush`), or saved with the pen. */
  BrushSettings brush;
  bool from_brush = false;
};

inline constexpr const char *DRAW_CATEGORY_PENS = "Pens";
inline constexpr const char *DRAW_CATEGORY_BRUSHES = "Brushes";
/* The brush group whose brushes show under Pens, and the order of those that come with the app. */
inline constexpr const char *DRAW_PENS_GROUP = "Pens";
inline constexpr const char *DRAW_CATEGORY_ERASERS = "Erasers";
inline constexpr const char *DRAW_CATEGORY_TRIM = "Trim";
inline constexpr const char *DRAW_CATEGORY_MINE = "Mine";

/* What an eraser of the kind `mode` does when nothing says otherwise: the Fill Eraser takes fills, the Vector Trimmer
 * lines out to their crossings, the Stroke Eraser the parts of lines it passes over. */
EraseSettings erase_defaults(DrawMode mode);

/* A Fill Eraser's older Stabilization, an amount of its own, as its stabilizer's window (EraseSettings). */
inline void fill_eraser_stabilizer(InkSettings &ink)
{
  if (ink.stabilization > 0.0f) {
    ink.erase.stabilize_window = std::clamp(int(std::lround(400.0f * ink.stabilization * ink.stabilization)), 0, 100);
    ink.stabilization = 0.0f;
  }
}

/* The brush that paints as the Fill Pen did with these settings of its own, before it had a brush: a round nib (or the
 * flat one they held), its size by pressure, speed and tilt, its tapers and its smoothing. */
BrushSettings fill_brush_from_ink(const InkSettings &ink);

/* Every preset: the built-in ones, then the library's sorted by name. */
const std::vector<DrawPreset> &draw_presets();
const DrawPreset *draw_preset_find(const std::string &name);
/* Rereads <library>/Draw Presets. */
void draw_presets_reload();
/* Saves `preset` to the library under its name (made unique: "Ink.001"). Returns the name it was saved
 * under, or "" with `r_error` (no library, or it can't be written). */
std::string draw_preset_save(const DrawPreset &preset, std::string *r_error);
/* Deletes a saved preset (built-in ones can't be). */
bool draw_preset_remove(const std::string &name, std::string *r_error);

}  // namespace oanim
