#pragma once

/* WinTab, the tablet makers' pen API, beside Windows Ink (wm/pen_input.hh). It isn't part of Windows: a tablet's
 * driver installs wintab32.dll, so it is loaded when wanted and there is nothing to link. Many artists use it with
 * "Use Windows Ink" off in their tablet's driver, where Windows Ink sends no pen at all.
 *
 * A context opened on the window posts WT_PACKET as samples queue up, and each message drains the queue, which
 * holds every sample since the last. The context gives raw tablet coordinates: the mapping to the screen is done
 * here, because drivers get high-DPI and several displays wrong when asked to. */

#include <cstdint>

#include "wm/pen_input.hh"

namespace oanim {

/* What a tablet's values are out of, from its context and device. */
struct WintabRange {
  /* The tablet's area, and the screen's it maps to (the y axes run opposite ways). */
  long in_x = 0, in_y = 0, in_width = 1, in_height = 1;
  int screen_x = 0, screen_y = 0, screen_width = 1, screen_height = 1;
  /* The most these reach. Azimuth and altitude 0: the pen has no tilt. */
  int pressure_max = 1, azimuth_max = 0, altitude_max = 0;
};

/* One packet's values. Azimuth runs clockwise from up, altitude from the tablet's plane up to the pen standing
 * straight, negative for some drivers when the pen is turned over. */
struct WintabPacket {
  long x = 0, y = 0;
  unsigned pressure = 0;
  int azimuth = 0, altitude = 0;
};

/* A packet's place on the screen (sub-pixel), and its pressure and tilt in `r_sample`. */
void wintab_convert(const WintabRange &range, const WintabPacket &packet, double *r_screen_x, double *r_screen_y,
                    PenSample *r_sample);

/* Packets' times on the pen's clock (pen_now). A packet carries a time in milliseconds by a clock the driver keeps its
 * own way (not always Windows' tick count), so it is anchored where packets are heard: none is heard before it
 * happens, so the least gap seen between hearing a batch's newest packet and its time is the clocks' difference. A gap
 * grown by more than WINTAB_CLOCK_JUMP (the driver's clock jumped, or the queue stalled) starts again from there. */
struct WintabClock {
  double offset = 0.0;
  bool set = false;
};
constexpr double WINTAB_CLOCK_JUMP = 0.25;
/* With the batch's newest packet's time (`newest`, ms) heard `now` (seconds): its time on the pen's clock. */
double wintab_clock_update(WintabClock &clock, unsigned long newest, double now);

/* How far a driver's mapping of the tablet is off the cursor, which is always right (several displays, a part of the
 * tablet mapped to a display). Packets come in batches, the older ones behind a moving pen's cursor, so the two are
 * compared only while the pen is nearly still; a mapping off by more than WINTAB_MISMATCH_PIXELS moves every packet
 * by the difference, one closer is taken as right. */
struct WintabDrift {
  double dx = 0.0, dy = 0.0;
  double last_x = 0.0, last_y = 0.0, last_cursor_x = 0.0, last_cursor_y = 0.0;
  bool seen = false;
};
constexpr double WINTAB_MISMATCH_PIXELS = 40.0;
/* The packet and the cursor each moving less than this (pixels) since the last, the pen is still enough to compare them. */
constexpr double WINTAB_STILL_PIXELS = 2.0;
/* The newest packet's place (`x`, `y`, as mapped) with the cursor where it is now. */
void wintab_drift_update(WintabDrift &drift, double x, double y, double cursor_x, double cursor_y);
/* The pen left: the next packet is compared afresh. */
void wintab_drift_left(WintabDrift &drift);

/* Whether a packet's tip is down. A driver reports a little pressure as the pen comes off, after its tip switch has
 * let go (the pen is lifting, a packet or so on past where the line ends); the tip button (logical button 0 in the
 * packet's buttons) is what says the pen is down. A driver that never sets that button with pressure on goes by
 * pressure alone. */
struct WintabTip {
  bool reported = false;
};
bool wintab_touching(WintabTip &tip, unsigned pressure, unsigned long buttons);

/* Whether a tablet's driver has installed WinTab. */
bool wintab_installed();
/* Opens a context on the window (`hwnd`). False: none to open. */
bool wintab_start(void *hwnd);
void wintab_stop();
bool wintab_started();
/* A message the window got: packets go to pen_input_wintab_sample. */
void wintab_message(unsigned message, uintptr_t wparam, intptr_t lparam);

/* A sample from WinTab (pen_input.cc). `touching`: the tip is down; `in_range`: the pen is near. */
void pen_input_wintab_sample(double screen_x, double screen_y, const PenSample &sample, bool touching, bool in_range);
/* The pen left the tablet. */
void pen_input_wintab_left();

}  // namespace oanim
