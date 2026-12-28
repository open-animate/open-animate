#include "ops/layer_transform.hh"

#include <algorithm>
#include <cmath>

#include "anim/draw_order.hh"
#include "anim/reference.hh"

namespace oanim {

std::vector<uint64_t> transform_layers(const Document &doc)
{
  std::vector<uint64_t> ids;
  for (const Layer *l : document_layers_flat(doc)) {
    if ((l->id == doc.active_layer || l->selected) && !l->locked && !reference_place_unseen(doc, *l)) {
      ids.push_back(l->id);
    }
  }
  std::vector<uint64_t> out;
  for (const uint64_t id : ids) {
    const bool inside = std::any_of(ids.begin(), ids.end(),
                                    [&](uint64_t other) { return other != id && layer_inside(doc, id, other); });
    if (!inside) {
      out.insert(id == doc.active_layer ? out.begin() : out.end(), id);
    }
  }
  return out;
}

const char *transform_layers_refused(const Document &doc)
{
  const std::vector<const Layer *> layers = document_layers_flat(doc);
  const bool placed = std::any_of(layers.begin(), layers.end(), [&](const Layer *l) {
    return (l->id == doc.active_layer || l->selected) && !l->locked && reference_place_unseen(doc, *l);
  });
  return placed ? REFERENCE_PLACE_UNSEEN : "The layer is locked: unlock it in the Layers editor";
}

LayerPlace layer_place(const Document &doc, const Layer &layer)
{
  return {layer.id,
          layer.position,
          layer.scale,
          layer.shear,
          layer.rotation,
          layer_world_transform_with(doc, layer.id, Transform2D(), doc.frame_current == 0)};
}

std::vector<LayerPlace> layer_places(const Document &doc, const std::vector<uint64_t> &ids)
{
  std::vector<LayerPlace> places;
  for (const uint64_t id : ids) {
    if (const Layer *layer = layer_find(doc, id)) {
      places.push_back(layer_place(doc, *layer));
    }
  }
  return places;
}

void layer_place_restore(Layer &layer, const LayerPlace &place)
{
  layer.position = place.position;
  layer.rotation = place.rotation;
  layer.scale = place.scale;
  layer.shear = place.shear;
}

bool layer_place_changed(const Layer &layer, const LayerPlace &place)
{
  return layer.position != place.position || layer.rotation != place.rotation || layer.scale != place.scale ||
         layer.shear != place.shear;
}

/* Sets Scale and Shear to make `t`'s axes with the layer's Rotation as it is, an axis turned past square flipped (its
 * scale negative). False, nothing changed, where the shear would be past what a layer can have. */
static bool set_scale_and_shear(Layer &layer, const Transform2D &t)
{
  const float turn = -layer.rotation * PI / 180.0f;
  const float co = std::cos(turn), si = std::sin(turn);
  float2 x(co * t.a - si * t.b, si * t.a + co * t.b), y(co * t.c - si * t.d, si * t.c + co * t.d);
  float sx = length(x), sy = length(y);
  if (sx < 1e-12f || sy < 1e-12f) {
    return false;
  }
  if (x.x < 0.0f) {
    x = -x;
    sx = -sx;
  }
  if (y.y < 0.0f) {
    y = -y;
    sy = -sy;
  }
  const float ax = std::atan2(x.y, x.x) * 180.0f / PI, ay = std::atan2(-y.x, y.y) * 180.0f / PI;
  if (std::fabs(ax) > 89.0f || std::fabs(ay) > 89.0f) {
    return false;
  }
  layer.scale = {sx, sy};
  layer.shear = {ax, ay};
  return true;
}

static void layer_place_apply(Layer &layer, const LayerPlace &place, const Transform2D &delta, float turn)
{
  layer_place_restore(layer, place);
  const Transform2D &parent = place.parent;
  if (std::fabs(parent.a * parent.d - parent.b * parent.c) < 1e-12f) {
    return;
  }
  const Transform2D moved = parent.inverted() * delta * parent;
  /* (What is off from where it was by rounding alone is as it was: set to that, it would be keyed.) */
  const auto same = [](float2 now, float2 was, float size) { return length(now - was) <= 1e-6f * std::max(1.0f, size); };
  layer.position = moved.apply(place.position);
  if (const float2 at = parent.apply(place.position);
      same(delta.apply(at), at,
           std::max({length(at), length(float2(parent.tx, parent.ty)), length(float2(delta.tx, delta.ty))})))
  {
    layer.position = place.position;
  }
  if (delta.a == 1.0f && delta.b == 0.0f && delta.c == 0.0f && delta.d == 1.0f) {
    return;
  }
  const Transform2D whole = moved * layer_local_transform(place.position, place.rotation, place.shear, place.scale);
  if (turn != 0.0f) {
    /* In a mirrored parent the same turn is the other way. */
    const bool mirrored = parent.a * parent.d - parent.b * parent.c < 0.0f;
    const auto unwrapped = [&](float degrees, float near_to) {
      return degrees + 360.0f * std::round((near_to - degrees) / 360.0f);
    };
    const float want = place.rotation + (mirrored ? -turn : turn);
    const float size = std::hypot(moved.a, moved.b);
    if (std::fabs(moved.a - moved.d) < 1e-4f * size && std::fabs(moved.b + moved.c) < 1e-4f * size) {
      layer.rotation = want;
      return;
    }
    /* Its parent is squashed: what turns there isn't only its Rotation. */
    layer.set_local_transform(whole, place.scale.x < 0.0f);
    layer.position = moved.apply(place.position);
    layer.rotation = unwrapped(layer.rotation, want);
    return;
  }
  if (!set_scale_and_shear(layer, whole)) {
    layer.set_local_transform(whole, place.scale.x < 0.0f);
    layer.position = moved.apply(place.position);
    return;
  }
  if (same(layer.scale, place.scale, length(place.scale))) {
    layer.scale = place.scale;
  }
  if (same(layer.shear, place.shear, 90.0f)) {
    layer.shear = place.shear;
  }
}

void layer_places_apply(Document &doc, const std::vector<LayerPlace> &places, const Transform2D &delta, float turn)
{
  for (const LayerPlace &place : places) {
    if (Layer *layer = layer_find(doc, place.id)) {
      layer_place_apply(*layer, place, delta, turn);
    }
  }
}

}  // namespace oanim
