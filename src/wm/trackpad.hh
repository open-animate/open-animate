#pragma once

/* A trackpad's gestures, kept apart from the mouse wheel's notches: two fingers move the
 * view with them (with Ctrl, zoom it), a pinch zooms, and a double tap with two fingers is Local View.
 *
 * Fed as the events come (a Mac's by trackpad_mac.mm; a pinch by SDL on any system), handed to one frame by
 * trackpad_frame_begin, which scrolls the panel under the pointer by them; the editors take what is left. Where the
 * system can't tell a trackpad from a wheel, its scrolling still comes as the wheel's.
 *
 * Ported from Blender's `view2d_ops.cc`, `image_ops.cc`, `interface_handlers.cc` and `transform.cc`
 * (GPL-2.0-or-later). */

#include "imgui.h"

namespace oanim {

/* Two fingers moved: how far what is under them goes, in the interface's units (right and down positive), already the way
 * the system's scroll direction says. `natural`: that is the way the fingers went. */
void trackpad_scroll_add(float x, float y, bool natural);
/* A pinch: how much bigger, 0.1 a tenth. */
void trackpad_pinch_add(float bigger);
/* A double tap with two fingers. */
void trackpad_double_tap_add();

/* After ImGui::NewFrame: what came since the last frame is this one's, and scrolls the panel under the pointer. */
void trackpad_frame_begin();

/* This frame's scroll (`natural` as above), pinch and double tap; none for whoever asks after. */
struct TrackpadScroll {
  float x = 0.0f, y = 0.0f;
  bool natural = true;
  bool any() const { return x != 0.0f || y != 0.0f; }
};
TrackpadScroll trackpad_scroll_take();
float trackpad_pinch_take();
bool trackpad_double_tap_take();
/* Whether anything was done on it this frame, taken or not. */
bool trackpad_used();

/* The scroll as a wheel's notches, one each time the fingers have gone a row's height, for what goes in steps: 1, 0 or
 * -1 this frame. For a value, up is the fingers going up; for a list (`list`), up is what the list scrolls to. */
int trackpad_notch(bool list = false);

/* How many times bigger the viewport's view gets by a pinch and a Ctrl scroll. `speed`, `invert`: the Preferences'. */
float trackpad_view_zoom(float pinch, TrackpadScroll scroll, float speed, bool invert);
/* What the span shown of a timeline or graph is multiplied by, for each axis: a pinch both the same, a Ctrl scroll
 * sideways the frames and up and down the values. */
ImVec2 trackpad_span_zoom(float pinch, TrackpadScroll scroll, bool invert);
/* What proportional editing's reach is multiplied by. */
float trackpad_reach(TrackpadScroll scroll);

#ifdef __APPLE__
/* Hears the trackpad in `ns_window` (an NSWindow) from here on; its scrolls no longer come as a wheel's. */
void trackpad_watch(void *ns_window);
#endif

}  // namespace oanim
