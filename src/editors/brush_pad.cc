#include "editors/brush_pad.hh"

#include <algorithm>
#include <cmath>
#include <utility>

#include "assets/brushes.hh"
#include "data/vector.hh"
#include "ops/edit_ops.hh"

namespace oanim {

std::vector<InkSample> brush_pad_default_samples(float aspect)
{
  /* An S as the old preview curve was: low at its start, up a third of the way, down two thirds, up at its end, where
   * the pen lifts moving: a stabilized line runs on to there (InkStroke::finish), tapered as a pen lifted moving
   * tapers it. */
  constexpr int COUNT = 161;
  constexpr double RATE = 200.0;
  const float half_w = std::max(aspect, 0.1f) * 0.86f;
  std::vector<InkSample> samples(static_cast<size_t>(COUNT));
  for (int i = 0; i < COUNT; i++) {
    const float u = float(i) / float(COUNT - 1);
    InkSample &s = samples[size_t(i)];
    s.pos = {-half_w + 2.0f * half_w * u, -0.4f * std::cos(3.0f * PI * u)};
    s.pressure = 0.15f + 0.85f * std::sin(PI * u);
    s.time = double(i) / RATE;
  }
  return samples;
}

namespace {

struct Pad {
  std::vector<InkSample> samples;
  uint64_t revision = 1;
};

Pad &pad()
{
  static Pad p;
  return p;
}

}  // namespace

const std::vector<InkSample> &brush_pad_samples()
{
  return pad().samples;
}

void brush_pad_set(std::vector<InkSample> samples)
{
  pad().samples = std::move(samples);
  pad().revision++;
}

void brush_pad_reset()
{
  if (!pad().samples.empty()) {
    pad().samples.clear();
    pad().revision++;
  }
}

uint64_t brush_pad_revision()
{
  return pad().revision;
}

float brush_pad_line_pixels(int height)
{
  return std::min(float(height) * 0.34f, 26.0f);
}

bool brush_pad_drawing(const BrushSettings &settings, const Style &style, const std::vector<InkSample> *drawn,
                       int width, int height, VectorDrawing &r_drawing)
{
  if (width < 2 || height < 2) {
    return false;
  }
  /* Document units: a frame 2 tall, so a pixel is 2 / height of them. */
  const float pixel = 2.0f / float(height);
  const float line_width = brush_pad_line_pixels(height) * pixel;
  InkSettings ink_settings = ink_settings_from_brush(settings, InkSettings());
  ink_settings.size_view = false;
  const std::vector<InkSample> made_up = drawn ? std::vector<InkSample>() :
                                                 brush_pad_default_samples(float(width) / float(height));
  const std::vector<InkSample> &samples = drawn ? *drawn : made_up;
  if (samples.empty()) {
    return false;
  }
  InkStroke ink;
  ink.begin(ink_settings, {pixel, line_width * 0.5f, pixel});
  for (const InkSample &s : samples) {
    if (std::isnan(s.pos.x)) {
      ink.hold(s.time);
    }
    else {
      ink.add(s);
    }
  }
  ink.finish();
  /* As the Draw tool makes it, the pen lifted where the samples end. */
  Style line_style = style;
  line_style.brush = settings;
  /* The pad's line is a vector one: shown with its water edge even where only raster layers get it. */
  line_style.brush.water_edge_vector = true;
  if (!traced_stroke_drawing(line_style, ink, true, 0, r_drawing)) {
    return false;
  }
  Shape &shape = r_drawing.shapes.back();
  shape.style.line.a = 1.0f;
  /* The line is drawn a set width here, whatever the brush's own: its grain (a share of the frame's height) scaled
   * with it, so the grain is as big next to the line as in a drawing. Kept at the preview's frame, a fine line's
   * grain showed many times too fine. Following the line's size, it goes with the line already. */
  const float own_width = settings.draw_size > 0.0f ? settings.draw_size : style.line_width;
  if (!settings.grain_follow_size && own_width > 0.0f && std::isfinite(own_width)) {
    shape.style.brush.grain_scale *= line_width / own_width;
  }
  return true;
}

}  // namespace oanim
