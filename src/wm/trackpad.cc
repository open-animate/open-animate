#include "wm/trackpad.hh"

#include <algorithm>
#include <cmath>

#include "imgui_internal.h"

namespace oanim {

namespace {

struct Gestures {
  TrackpadScroll scroll;
  float pinch = 0.0f;
  bool double_tap = false;
};

/* Heard since the last frame, and this frame's. */
Gestures g_heard, g_frame;
bool g_used = false;
int g_notch = 0;
bool g_notch_natural = true;

/* How far the fingers go for a notch: a row's height. */
constexpr float NOTCH = 20.0f;
/* A pinch to twice the size counts as this many pixels scrolled. */
constexpr float PINCH_PIXELS = 125.0f;
/* The zooms below are by the display's own pixels, two to a unit on a sharp display, where trackpads are most used. */
constexpr float PIXELS = 2.0f;

/* Steps from the fingers' way: turning back starts over. */
int notch_from(float y)
{
  static float gone = 0.0f;
  if (y == 0.0f) {
    return 0;
  }
  if ((y > 0.0f) != (gone > 0.0f)) {
    gone = 0.0f;
  }
  gone += y;
  if (std::fabs(gone) <= NOTCH) {
    return 0;
  }
  gone = 0.0f;
  return y > 0.0f ? 1 : -1;
}

/* The panel the pointer is over that can scroll along `axis`, itself or one it is in. */
ImGuiWindow *panel_scrolling(ImGuiWindow *window, ImGuiAxis axis)
{
  for (; window; window = window->ParentWindow) {
    if (window->ScrollMax[axis] > 0.0f &&
        !(window->Flags & (ImGuiWindowFlags_NoScrollWithMouse | ImGuiWindowFlags_NoMouseInputs)))
    {
      return window;
    }
    if (!(window->Flags & ImGuiWindowFlags_ChildWindow)) {
      break;
    }
  }
  return nullptr;
}

/* Scrolls the panel under the pointer as far as the fingers went; that way's scroll is then gone. */
void panels_scroll(TrackpadScroll &scroll)
{
  const ImGuiContext &g = *GImGui;
  /* (Something in the panel that has the wheel for itself, a graph, has this too.) */
  if (!scroll.any() || g.IO.KeyCtrl || !g.HoveredWindow || g.HoveredWindow->Collapsed ||
      !ImGui::TestKeyOwner(ImGuiKey_MouseWheelY, g.HoveredWindow->ID))
  {
    return;
  }
  /* A panel scrolls by whole units: what is short of one waits for the next. */
  static ImVec2 rest;
  static ImGuiID rest_of = 0;
  if (rest_of != g.HoveredWindow->ID) {
    rest = {};
    rest_of = g.HoveredWindow->ID;
  }
  const auto whole = [](float &rest, float by) {
    rest += by;
    const float now = std::trunc(rest);
    rest -= now;
    return now;
  };
  if (ImGuiWindow *window = scroll.x != 0.0f ? panel_scrolling(g.HoveredWindow, ImGuiAxis_X) : nullptr) {
    ImGui::SetScrollX(window, window->Scroll.x - whole(rest.x, scroll.x));
    scroll.x = 0.0f;
  }
  if (ImGuiWindow *window = scroll.y != 0.0f ? panel_scrolling(g.HoveredWindow, ImGuiAxis_Y) : nullptr) {
    ImGui::SetScrollY(window, window->Scroll.y - whole(rest.y, scroll.y));
    scroll.y = 0.0f;
  }
}

/* A scroll's way as the fingers went, right and up positive, whatever the system's scroll direction. */
ImVec2 by_hand(const TrackpadScroll &scroll)
{
  const float way = scroll.natural ? 1.0f : -1.0f;
  return ImVec2(scroll.x * way, -scroll.y * way);
}

}  // namespace

void trackpad_scroll_add(float x, float y, bool natural)
{
  g_heard.scroll.x += x;
  g_heard.scroll.y += y;
  g_heard.scroll.natural = natural;
}

void trackpad_pinch_add(float bigger)
{
  g_heard.pinch += bigger;
}

void trackpad_double_tap_add()
{
  g_heard.double_tap = true;
}

void trackpad_frame_begin()
{
  g_frame = g_heard;
  g_heard = {};
  g_used = g_frame.scroll.any() || g_frame.pinch != 0.0f || g_frame.double_tap;
  g_notch_natural = g_frame.scroll.natural;
  g_notch = notch_from(by_hand(g_frame.scroll).y);
  panels_scroll(g_frame.scroll);
}

TrackpadScroll trackpad_scroll_take()
{
  const TrackpadScroll scroll = g_frame.scroll;
  g_frame.scroll = {};
  return scroll;
}

float trackpad_pinch_take()
{
  const float pinch = g_frame.pinch;
  g_frame.pinch = 0.0f;
  return pinch;
}

bool trackpad_double_tap_take()
{
  const bool tapped = g_frame.double_tap;
  g_frame.double_tap = false;
  return tapped;
}

bool trackpad_used()
{
  return g_used;
}

int trackpad_notch(bool list)
{
  return list && g_notch_natural ? -g_notch : g_notch;
}

float trackpad_view_zoom(float pinch, TrackpadScroll scroll, float speed, bool invert)
{
  /* image_view_zoom_invoke's (the 3D view's is about the same with the pointer some 300 units from the top). */
  const float by = pinch * PINCH_PIXELS + (scroll.y - scroll.x) * PIXELS * (invert ? -1.0f : 1.0f);
  return std::clamp(1.0f + by * speed / 300.0f, 0.1f, 10.0f);
}

ImVec2 trackpad_span_zoom(float pinch, TrackpadScroll scroll, bool invert)
{
  /* view_zoomdrag_invoke's: a hundredth off each side a pixel, the interface's scale taken out. */
  const ImVec2 hand = by_hand(scroll);
  const float way = invert ? -1.0f : 1.0f, pinched = pinch * PINCH_PIXELS / PIXELS;
  const auto span = [](float by) { return std::clamp(1.0f - 0.02f * by, 0.1f, 10.0f); };
  return ImVec2(span(pinched + hand.x * way), span(pinched + hand.y * way));
}

float trackpad_reach(TrackpadScroll scroll)
{
  /* transformEvent's, TFM_MODAL_PROPSIZE. */
  return std::clamp(1.0f - 0.005f * scroll.y * PIXELS, 0.1f, 10.0f);
}

}  // namespace oanim
