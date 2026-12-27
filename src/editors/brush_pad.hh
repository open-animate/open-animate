#pragma once

/* Brush previews drawn as a pen draws them: a stroke's samples made into a line as the Draw tool makes it
 * (traced_stroke_drawing in ops/draw_ops.cc), so the brush's stabilizer, pressure, speed and tapers all show. The
 * Brushes tab's cards, the brush buttons and their popovers draw the same made-up stroke (brush_pad_default_samples),
 * light at its ends and pressed in the middle; the Brush Settings window's preview is a scratch pad, showing the last
 * stroke drawn on it instead (kept for the session, for every brush, replayed as the settings change) until it is
 * reset. */

#include <cstdint>
#include <vector>

#include "data/ink_stroke.hh"

namespace oanim {

struct BrushSettings;
struct Style;
struct VectorDrawing;

/* The made-up stroke on a preview `aspect` times as wide as it is high: an S across it in 0.8 seconds at 200 samples a
 * second, pressed lightly at its ends and fully in the middle, the pen lifting moving at its end. Places in document
 * units of a frame 2 tall. */
std::vector<InkSample> brush_pad_default_samples(float aspect);

/* The scratch pad's stroke, as drawn (places as brush_pad_default_samples'; a sample whose x isn't a number a moment
 * the pen waited, as InkStroke::inputs keeps them). Empty: none, the made-up one shows. */
const std::vector<InkSample> &brush_pad_samples();
/* A stroke drawn on the pad takes the place of the one there; reset, the made-up one shows again. Each change counts
 * up brush_pad_revision, so a preview drawn from it knows to draw again. */
void brush_pad_set(std::vector<InkSample> samples);
void brush_pad_reset();
uint64_t brush_pad_revision();

/* The line the samples `drawn` make with brush `settings` drawn by the Draw tool on a preview `width` x `height`
 * pixels (null: the made-up stroke, going on past its end as long as this brush's stabilization lags): on
 * `r_drawing`, one shape in `style` (its line width a third of the height, at most 26 pixels). False: no line (too
 * few samples). */
bool brush_pad_drawing(const BrushSettings &settings, const Style &style, const std::vector<InkSample> *drawn,
                       int width, int height, VectorDrawing &r_drawing);

/* The preview's line width, in pixels, for a preview `height` pixels high. */
float brush_pad_line_pixels(int height);

}  // namespace oanim
