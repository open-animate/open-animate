#include "gpu/brush_dabs.hh"

#include <algorithm>
#include <memory>

#include "data/document.hh"

namespace oanim {

static uint32_t hash(uint32_t x)
{
  x ^= x >> 16;
  x *= 0x7feb352dU;
  x ^= x >> 15;
  x *= 0x846ca68bU;
  x ^= x >> 16;
  return x;
}

uint32_t brush_seed(uint64_t layer_id, int shape_index)
{
  return hash(uint32_t(layer_id) ^ hash(uint32_t(layer_id >> 32)) ^ hash(uint32_t(shape_index) * 2654435761U));
}

void layer_line_seeds_keep(Layer &layer)
{
  if (layer.is_reference() || layer.type != LayerType::Vector || layer.is_gradient()) {
    return;
  }
  /* (A plain line has nothing random; should it get such a brush, then.) */
  const auto wants = [](const Shape &s) { return s.seed == 0 && s.has_outline && !brush_round_plain(s.style.brush); };
  const auto keep = [&](VectorDrawing &drawing) {
    for (size_t i = 0; i < drawing.shapes.size(); i++) {
      if (Shape &s = drawing.shapes[i]; wants(s)) {
        s.seed = brush_seed(layer.id, int(i));
      }
    }
  };
  keep(layer.drawing);
  /* (The drawings waiting are shared with undo's copies.) */
  for (FrameDrawing &d : layer.frame_drawings) {
    if (d.vector && std::any_of(d.vector->shapes.begin(), d.vector->shapes.end(), wants)) {
      VectorDrawing drawing = *d.vector;
      keep(drawing);
      d.vector = std::make_shared<const VectorDrawing>(std::move(drawing));
    }
  }
}

static void seeds_keep_in(std::vector<Layer> &layers)
{
  for (Layer &layer : layers) {
    layer_line_seeds_keep(layer);
    seeds_keep_in(layer.children);
  }
}

void document_line_seeds_keep(Document &doc)
{
  seeds_keep_in(doc.layers);
}

}  // namespace oanim
