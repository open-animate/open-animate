#pragma once

/* Moving, turning and scaling several layers of any kind as one thing: the Transform Layer tool's box, and its G, R, S
 * and Snap. Each layer's Location, Rotation, Scale and Shear are set in its own parent's space, so layers in different
 * groups, or on bones, move together. */

#include <cstdint>
#include <vector>

#include "data/document.hh"

namespace oanim {

/* The layers a transform of whole layers is on: the active one and those picked with it, the active one first, leaving
 * out locked ones and any inside another of them (it goes with its group). */
std::vector<uint64_t> transform_layers(const Document &doc);
/* Why there are none, with one picked: locked, or in a live copy that places it. */
const char *transform_layers_refused(const Document &doc);

/* A layer's transform as it was, and the space it is in (its parent's, to the document). */
struct LayerPlace {
  uint64_t id = 0;
  float2 position, scale = {1.0f, 1.0f}, shear;
  float rotation = 0.0f;
  Transform2D parent;
};
LayerPlace layer_place(const Document &doc, const Layer &layer);
std::vector<LayerPlace> layer_places(const Document &doc, const std::vector<uint64_t> &ids);
/* Put back; whether it isn't there any more. */
void layer_place_restore(Layer &layer, const LayerPlace &place);
bool layer_place_changed(const Layer &layer, const LayerPlace &place);
/* Every layer where `delta` (in document space) takes it from its place. `turn` is how far `delta` turns, in degrees
 * and whole turns too, when it is a turn: a layer's Rotation then takes it. Otherwise its Rotation stays, and its Scale
 * and Shear take what `delta` does (scaled across the document, a turned layer leans). */
void layer_places_apply(Document &doc, const std::vector<LayerPlace> &places, const Transform2D &delta, float turn);

}  // namespace oanim
