#pragma once

/* A Draw tool stroke's setup, as the PC sends it to the iPad's page (src/web): everything a line is made from but the
 * pen's samples and the drawing it goes on, so the page makes the line the PC makes (gpu/traced_stroke.hh). Written
 * with the file's numbers (io/oanim_json.hh), so it reads back the same to the bit. */

#include <map>
#include <string>

#include <nlohmann/json.hpp>

#include "anim/timing_curve.hh"
#include "data/ink_stroke.hh"
#include "data/vector.hh"
#include "gpu/line_art_trim.hh"
#include "gpu/traced_stroke.hh"

namespace oanim {

struct StrokeSetup {
  /* The Draw tool's style (its brush the stroke's) and pen (draw_ink). */
  Style style;
  InkSettings ink;
  /* The Draw tool's kind of pen. */
  DrawMode mode = DrawMode::Freehand;
  /* The pen's width with Size Unit Scene (draw_width), in layer units, and its matching eraser's (the pen's other end,
   * draw_mode_stroke); with View, the pen's view_size instead. */
  float width = 0.008f;
  float eraser_width = 0.008f;
  /* A document pixel in layer units (2 / the document's height). */
  float document_pixel = 1.0f;
  TracedLineOptions options;
  /* Preferences' pen pressure curve. */
  TimingCurve pressure_curve;
  /* What an eraser's stroke takes: the setup's pen's when it is one (ink.erase), else its other end's
   * (draw_erase_settings); and the Draw tool's Selected Only. */
  EraseSettings eraser_erase;
  bool erase_selected = false;
  /* Stay Inside Line Art on a raster layer, Trim at Line Art and Thin to Fit on a vector one. */
  LineArtTrim line_art;
  /* The Fill Pen's Join Same Colour. */
  bool join_fills = true;
  bool operator==(const StrokeSetup &) const = default;
};

/* What a stroke with `mode` (the setup's pen, or its other end) erases. */
inline EraseSettings stroke_setup_erase(const StrokeSetup &setup, DrawMode mode)
{
  return mode == setup.mode ? setup.ink.erase : setup.eraser_erase;
}

/* As draw_half_width: the half width a stroke with `mode` (the setup's or its eraser) draws at `pixel` layer units a
 * screen pixel. */
inline float stroke_setup_half_width(const StrokeSetup &setup, float pixel, DrawMode mode)
{
  return setup.ink.size_view ? setup.ink.view_size * 0.5f * pixel
                             : (mode == setup.mode ? setup.width : setup.eraser_width) * 0.5f;
}

nlohmann::ordered_json ink_settings_to_json(const InkSettings &ink);
InkSettings ink_settings_from_json(const nlohmann::ordered_json &j);
nlohmann::ordered_json stroke_setup_to_json(const StrokeSetup &setup);
StrokeSetup stroke_setup_from_json(const nlohmann::ordered_json &j);
/* `setup` with the Draw header's items of these ids at these values, as the header's own set them on the PC
 * (editors/draw_header_items.cc, then draw_stroke_setup): "draw_size" (pixels of the document's height, or on screen
 * with Size Unit View), "opacity", "stabilize_window" (the Stroke Pen's) and "stabilize" (percent, the other pens').
 * The iPad's changes, drawn with before the PC has them. */
StrokeSetup stroke_setup_owned(const StrokeSetup &setup, const std::map<std::string, float> &values);

}  // namespace oanim
