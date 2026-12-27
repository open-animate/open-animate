#pragma once

/* Frame-by-frame layers in the timeline (anim/frame_by_frame.hh): a layer's row shows its drawings as blocks, one per
 * stretch of frames, named and marked. Dragging a block's end holds it longer or shorter, the later ones moving along (Ctrl:
 * the next one gives way); its start is its key, picked and moved as any key. A layer in a frame-by-frame group shows the
 * group's blocks, faded, which can't be changed there. Right-click has the rest. */

#include "imgui.h"

namespace oanim {

struct Context;
struct Layer;
struct TimelineMediaView;

/* The blocks of `layer`'s row, centred on `y`, keys `key_r` wide; its tooltip and cursor while `hovered`. */
void timeline_frames_draw(Context &C, ImDrawList *dl, const TimelineMediaView &v, const Layer &layer, float y, float row_h,
                          float key_r, bool hovered);
/* A left press at the mouse on the row: takes hold of the block's end under it, true when there is one. */
bool timeline_frames_press(Context &C, const TimelineMediaView &v, const Layer &layer, float key_r);
/* The start of the block at the mouse, whose key a click there picks; -1 for none, or a group's shown on its layer. */
int timeline_frames_block_at(Context &C, const TimelineMediaView &v, const Layer &layer);
/* Each frame: a hold being dragged goes on, and is set on release. True while one is. */
bool timeline_frames_drag_update(Context &C, const TimelineMediaView &v);
/* Right-click on the row: the menu, opened here and drawn by timeline_frames_menu. */
void timeline_frames_menu_open(Context &C, const TimelineMediaView &v, const Layer &layer);
void timeline_frames_menu(Context &C);
/* A mark's colour, by FrameMark. */
unsigned int frame_mark_color(int mark);
/* A drawing dragged from the Asset Shelf let go over the timeline's keys: shown on the frame under the mouse, in the block
 * there or a new one. */
void timeline_frames_drop(Context &C, const TimelineMediaView &v, ImVec2 lo, ImVec2 hi);
/* The header's New button and its menu (Duplicate, Empty, New Drawing Here, Step), while a frame-by-frame layer is active. */
void timeline_frames_header(Context &C);

}  // namespace oanim
