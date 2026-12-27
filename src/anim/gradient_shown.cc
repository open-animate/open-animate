#include "anim/gradient_shown.hh"

#include <algorithm>
#include <cmath>
#include <limits>

#include "anim/deform.hh"
#include "data/camera.hh"
#include "data/document.hh"
#include "data/layer.hh"

namespace oanim {

float gradient_handle_value(const Document &doc, const Layer &layer, int span, float2 at)
{
  const GradientShown shown = gradient_shown(doc, layer, false);
  const GradientField &f = shown.field;
  const GradientSettings &g = layer.gradient;
  if (span >= 0) {
    const float was = span + 1 < int(g.stops.size()) ? g.stops[size_t(span)].midpoint : 0.5f;
    if (!f.valid || span + 1 >= int(g.stops.size())) {
      return was;
    }
    /* A drag to a place no number reaches leaves it where it was. */
    const float v = gradient_span_fraction_nearest(f, span, shown.to_document.inverted().apply(at));
    return std::isfinite(v) ? v : was;
  }
  if (!f.valid) {
    return g.squash;
  }
  const float2 p = shown.to_document.inverted().apply(at);
  const float2 across(-f.start_dir.y, f.start_dir.x);
  const float v = dot(p - f.start, across) / f.total;
  return std::isfinite(v) ? std::clamp(v, 0.05f, 20.0f) : g.squash;
}

std::optional<float> gradient_tick_stored(const Document &doc, const Layer &layer, int span)
{
  const GradientSettings &g = layer.gradient;
  if (doc.frame_current == 0 || !g.on || !gradient_layer_valid(layer) || layer.is_reference() || span < 0 ||
      span >= int(g.stops.size()) - 1 || !layer_is_deformed(doc, layer))
  {
    return std::nullopt;
  }
  const GradientShown shown = gradient_shown(doc, layer, false, false);
  if (!shown.field.valid || size_t(span) + 1 >= shown.field.stop_arc.size()) {
    return std::nullopt;
  }
  const Transform2D to_layer = layer_world_transform(doc, layer.id).inverted() * shown.to_document;
  const float share = std::clamp(g.stops[size_t(span)].midpoint, 0.02f, 0.98f);
  const float start = shown.field.stop_arc[size_t(span)], end_arc = shown.field.stop_arc[size_t(span) + 1];
  const float2 tick = to_layer.apply(gradient_place_along(shown.field, start + (end_arc - start) * share));
  /* Points put in all along the segment, to see where they show: the one nearest the tick, then closer and closer round
   * it. Where the path folds over itself, the one about as far along it too. */
  float from = 0.0f, to = 1.0f, best = share, total = 0.0f, went = 0.0f;
  for (const int tries : {192, 32, 32}) {
    Layer tried = layer;
    std::vector<int> at;
    std::vector<float> ts;
    for (int k = 1; k < tries; k++) {
      ts.push_back(from + (to - from) * float(k) / float(tries));
    }
    /* The last first: what is before it is then the whole segment again. */
    float end = 1.0f;
    for (size_t k = ts.size(); k-- > 0;) {
      at.insert(at.begin(), drawing_split_segment(tried.drawing, {0, span}, ts[k] / end));
      end = ts[k];
    }
    const std::vector<Transform2D> skins = layer_point_skins(doc, tried);
    std::vector<float2> places;
    for (const int i : at) {
      if (i < 0 || size_t(i) >= skins.size()) {
        return std::nullopt;
      }
      places.push_back(skins[size_t(i)].apply(tried.drawing.points[size_t(i)].pos));
    }
    std::vector<float> along(places.size(), went);
    for (size_t k = 1; k < places.size(); k++) {
      along[k] = along[k - 1] + distance(places[k], places[k - 1]);
    }
    if (total == 0.0f) {
      total = along.back();
    }
    size_t nearest = 0;
    float least = std::numeric_limits<float>::infinity();
    for (size_t k = 0; k < places.size(); k++) {
      if (const float off = distance(places[k], tick) + 0.25f * std::fabs(along[k] - share * total); off < least) {
        least = off;
        nearest = k;
      }
    }
    if (!std::isfinite(least)) {
      return std::nullopt;
    }
    best = ts[nearest];
    if (nearest > 0) {
      went = along[nearest - 1];
    }
    const float step = (to - from) / float(tries);
    from = best - step;
    to = best + step;
  }
  return best;
}

GradientShown gradient_shown(const Document &doc, const Layer &layer, bool render, bool colors)
{
  GradientShown s;
  Transform2D rigid;
  const bool modified = layer_has_modifier_effect(doc, layer, render);
  const VectorDrawing evaluated = modified ? layer_evaluated_drawing(doc, layer, render, &rigid) : VectorDrawing();
  const VectorDrawing &drawing = modified ? evaluated : layer_drawing(doc, layer);
  s.to_document = layer_world_transform(doc, layer.id) * rigid;
  float2 corners[4];
  camera_frame_corners(doc, corners);
  const Transform2D to_space = s.to_document.inverted();
  for (int i = 0; i < 4; i++) {
    s.frame[i] = to_space.apply(corners[i]);
  }
  s.field = gradient_field(drawing, layer.gradient, colors);
  return s;
}

}  // namespace oanim
