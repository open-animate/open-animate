#include "gpu/brush_dabs.hh"

#include <algorithm>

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

}  // namespace oanim
