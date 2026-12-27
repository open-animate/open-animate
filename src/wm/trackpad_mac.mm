/* A Mac's trackpad (and a Magic Mouse's surface), heard before SDL makes a wheel of it: SDL passes on neither that a
 * scroll came from fingers nor the double tap. Its pinch comes through SDL.
 *
 * Which scrolls are fingers', and when what is still rolling is let go of, ported from Blender's
 * `GHOST_SystemCocoa.mm` (GPL-2.0-or-later). */

#include "wm/trackpad.hh"

#import <Cocoa/Cocoa.h>

namespace oanim {

/* Fingers are on it, scrolling. */
static bool g_fingers = false;
/* A key was pressed while the scroll rolled on after the fingers lifted: the rest of it is left out, or a Ctrl would turn
 * it from moving the view into zooming it. */
static bool g_rolling_over = false;

/* Whether the scroll was the trackpad's, and dealt with here. */
static bool scroll_heard(NSEvent *event)
{
  const NSEventPhase phase = event.phase, rolling = event.momentumPhase;
  if (rolling != NSEventPhaseNone) {
    if (g_rolling_over) {
      return true;
    }
  }
  else {
    g_rolling_over = false;
  }
  if (phase == NSEventPhaseBegan) {
    g_fingers = true;
  }
  else if (phase == NSEventPhaseEnded || phase == NSEventPhaseCancelled) {
    g_fingers = false;
  }
  if (!g_fingers && rolling == NSEventPhaseNone) {
    return false;
  }
  trackpad_scroll_add(float(event.scrollingDeltaX), float(event.scrollingDeltaY), event.directionInvertedFromDevice);
  return true;
}

void trackpad_watch(void *ns_window)
{
  __weak NSWindow *window = (__bridge NSWindow *)ns_window;
  const NSEventMask mask = NSEventMaskScrollWheel | NSEventMaskSmartMagnify | NSEventMaskKeyDown |
                           NSEventMaskFlagsChanged;
  static id watch = nil;
  if (watch) {
    [NSEvent removeMonitor:watch];
  }
  watch = [NSEvent addLocalMonitorForEventsMatchingMask:mask
                                                handler:^NSEvent *(NSEvent *event) {
                                                  if (event.type == NSEventTypeKeyDown ||
                                                      event.type == NSEventTypeFlagsChanged)
                                                  {
                                                    g_rolling_over = true;
                                                    return event;
                                                  }
                                                  /* (A file dialog's scrolling is its own.) */
                                                  if (event.window != window) {
                                                    return event;
                                                  }
                                                  if (event.type == NSEventTypeSmartMagnify) {
                                                    trackpad_double_tap_add();
                                                    return nil;
                                                  }
                                                  return scroll_heard(event) ? nil : event;
                                                }];
}

}  // namespace oanim
