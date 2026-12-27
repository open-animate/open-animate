#pragma once

/* Frame-by-frame layers and switches turned into each other (anim/frame_by_frame.hh, anim/switch.hh): a switch's layers are
 * the drawings, its keys the blocks. Every frame looks the same after. */

#include <cstdint>
#include <string>

namespace oanim {

struct Document;
struct Layer;

/* The frame-by-frame layer (group) made a switch of plain layers (groups), one for each drawing, each with the layer's own
 * settings; the switch keeps its id. Why not, "" when it was done. */
std::string frames_to_switch(Document &doc, uint64_t layer);
/* The switch made one frame-by-frame layer, or a group where it holds groups: its layers have to be alike but for what is
 * drawn. Why not, "" when it was done; `r_keyed`, how many of the drawings' own channels had keys, which go. */
std::string switch_to_frames(Document &doc, uint64_t layer, int *r_keyed);

/* `layer` no longer Frame by Frame, with the artwork it holds now (what is inside it left as it is). */
void frames_forget(Layer &layer);

}  // namespace oanim
