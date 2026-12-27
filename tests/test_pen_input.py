"""Pen tablets (Windows Ink, every sample): the Draw tool's prediction, its settings, the pen's state.

Every sample of a pen's touch reaching the Draw tool, and the eraser end erasing, need the window: they are
checked live with oanim.wm.mouse_simulate(pen=[...]) on a private copy. So is a touch heard after its press (WinTab):
press with no pen, then mouse_simulate(pen=[...], pen_down=True) on the next frame; the stroke's first samples
(wm.draw_last) must be the pen's, its light first pressure kept, on a vector and a raster layer alike.

Run with:  OpenAnimate --background --python tests/test_pen_input.py
"""

import json
import math
import os

import oanim

wm = oanim.wm

# --- Prediction: the line drawn a moment ahead of the pen, the way it is going ---------------------------------
# Going right at 1000 px/s (a sample every 5 ms): 8 ms on is 8 px further.
line = [(100.0 + 5.0 * i, 50.0, 0.005 * i) for i in range(10)]
x, y = wm.pen_predict(line, 0.008)
assert abs(x - (145.0 + 8.0)) < 1e-3 and abs(y - 50.0) < 1e-3, (x, y)
# Never further than the limit.
x, y = wm.pen_predict(line, 0.5, max_pixels=40.0)
assert abs(x - (145.0 + 40.0)) < 1e-3, x
# Slow (100 px/s): no guess, the last sample itself, since a guess there wobbles.
slow = [(100.0 + 0.5 * i, 50.0, 0.005 * i) for i in range(10)]
assert wm.pen_predict(slow, 0.008) == (104.5, 50.0)
# Too few samples, or none ahead: the last sample.
assert wm.pen_predict(line[:2], 0.008) == line[1][:2]
assert wm.pen_predict(line, 0.0) == line[-1][:2]
# Its way is the last 25 ms's: a turn shows at once rather than averaged away.
turn = [(100.0 + 5.0 * i, 50.0, 0.005 * i) for i in range(20)]
turn += [(195.0, 50.0 + 5.0 * i, 0.1 + 0.005 * i) for i in range(1, 9)]
x, y = wm.pen_predict(turn, 0.008)
assert abs(x - 195.0) < 1e-3 and y > turn[-1][1] + 7.0, (x, y)
# Two loopy lines drawn with a tablet (tests/data/pen_lines.json: screen pixels, seconds, the samples each frame
# had): at each frame the guess keeps to the way the pen went next, round the loops (a straight guess stuck out of
# them by 3 to 6 px most frames, 15 at worst, wider than a thin line), and still nearer where the pen got to.
def _seg_dist(p, a, b):
    dx, dy = b[0] - a[0], b[1] - a[1]
    n = dx * dx + dy * dy
    t = 0.0 if n == 0 else max(0.0, min(1.0, ((p[0] - a[0]) * dx + (p[1] - a[1]) * dy) / n))
    return math.hypot(p[0] - a[0] - t * dx, p[1] - a[1] - t * dy)


def _at(samples, t):
    for k in range(1, len(samples)):
        if samples[k][2] >= t:
            a, b = samples[k - 1], samples[k]
            u = 0.0 if b[2] == a[2] else (t - a[2]) / (b[2] - a[2])
            return (a[0] + u * (b[0] - a[0]), a[1] + u * (b[1] - a[1]))
    return None


with open(os.path.join(os.path.dirname(os.path.abspath(__file__)), "data", "pen_lines.json")) as f:
    pen_lines = json.load(f)
for number, recorded in enumerate(pen_lines):
    samples = [tuple(s) for s in recorded["samples"]]
    offs, misses, waits = [], [], []
    for c in recorded["frames"]:
        if c < 3 or c >= len(samples) - 1:
            continue
        t = samples[c - 1][2]
        truth = _at(samples, t + 0.008)
        if truth is None:
            continue
        x, y = wm.pen_predict(samples[:c], 0.008)
        path = [p for p in samples[c - 1:] if p[2] <= t + 0.06]
        offs.append(min(_seg_dist((x, y), path[k], path[k + 1]) for k in range(len(path) - 1)))
        misses.append(math.hypot(x - truth[0], y - truth[1]))
        waits.append(math.hypot(samples[c - 1][0] - truth[0], samples[c - 1][1] - truth[1]))
    offs.sort()
    misses.sort()
    waits.sort()
    middle = len(offs) // 2
    most = offs[int(len(offs) * 0.95)]
    assert offs[middle] < 1.0 and most < 2.8 and offs[-1] < 5.0, (number, offs[middle], most, offs[-1])
    assert misses[middle] < waits[middle] * 0.4, (number, misses[middle], waits[middle])
# Samples at the same moment (a pen that reported no clock): no guess.
assert wm.pen_predict([(0.0, 0.0, 0.0), (5.0, 0.0, 0.0), (10.0, 0.0, 0.0)], 0.008) == (10.0, 0.0)

# --- The Draw tool's settings -----------------------------------------------------------------------------------
settings = wm.draw_settings()
assert settings["prediction"] == 8.0 and settings["use_pressure"] and settings["mode"] == "FREEHAND", settings
wm.set_draw(prediction=12, fill=True)
assert wm.draw_settings()["prediction"] == 12.0 and wm.draw_settings()["fill"]
wm.set_draw(prediction=500)
assert wm.draw_settings()["prediction"] == 30.0, "kept to 30 ms at most"
wm.set_draw(prediction=0, fill=False)
assert wm.draw_settings()["prediction"] == 0.0
try:
    wm.set_draw(nonsense=1)
except ValueError:
    pass
else:
    raise AssertionError("an unknown setting is an error")
wm.set_draw(prediction=8)

# --- The pen's state ------------------------------------------------------------------------------------------
pen = wm.pen(samples=True)
for key in ("windows_ink", "near", "touching", "eraser", "pressure", "tilt", "touch", "sample_count", "samples"):
    assert key in pen, (key, pen)
assert not pen["windows_ink"] and not pen["touching"] and pen["touch"] == 0 and pen["samples"] == []
# A pen's samples queue with a simulated mouse event (used on the next frame, which a background run has none of).
wm.mouse_simulate(10, 10, 0, True, pen=[(10, 10, 0.5, 20, -10, 0.0), (12, 11)], eraser=True)
wm.mouse_simulate(12, 11, 0, False, pen=[])
# A touch heard after the press that made it (WinTab): the pen's samples start a touch without a press.
wm.mouse_simulate(10, 10, 0, False, pen=[(10, 10, 0.05, 0, 0, 0.0)], pen_down=True)
wm.mouse_simulate(12, 11, 0, False, pen=[])

# --- The Tablet API ----------------------------------------------------------------------------------------------
assert wm.pen()["api"] == "AUTOMATIC"
assert oanim.ops.preferences.tablet_api_set(api="WINTAB") == {"FINISHED"}
assert wm.pen()["api"] == "WINTAB"
assert not wm.pen()["wintab_open"], "no window to open it on"
oanim.ops.preferences.tablet_api_set(api="WINDOWS_INK")
assert wm.pen()["api"] == "WINDOWS_INK"
assert oanim.ops.preferences.tablet_api_set(api="SMOKE_SIGNALS") == {"CANCELLED"}
assert wm.pen()["api"] == "WINDOWS_INK"
oanim.ops.preferences.tablet_api_set(api="AUTOMATIC")

# Packets' times on the pen's clock. A driver keeps its own clock (here 1000 s off Windows'): a packet heard as it
# happens is now, whatever its clock says (it once made every touch look long over, so the Draw tool followed the
# mouse instead, a frame's place at a time).
assert abs(wm.wintab_clock([(1000000, 5.0)])[0] - 5.0) < 1e-9
# Heard late (a batch waiting) keeps the earlier, smaller gap; a gap grown past a quarter second starts again.
times = wm.wintab_clock([(1000000, 5.0), (1000010, 5.030), (1000020, 5.021), (1002000, 7.5)])
assert [round(t, 3) for t in times] == [5.0, 5.01, 5.020, 7.5], times
# The driver's clock wrapping round starts again too.
assert abs(wm.wintab_clock([(4294967000, 5.0), (100, 5.4)])[-1] - 5.4) < 1e-9
assert "began_ago" in wm.pen()

# The tip: a lifting pen reports a little pressure after its tip button lets go, a packet on past where the line ends;
# that packet is the lift. A driver that never sets the tip button goes by pressure alone.
assert wm.wintab_touching([(0, 0), (300, 1), (2000, 1), (150, 0), (0, 0)]) == [False, True, True, False, False]
assert wm.wintab_touching([(0, 0), (300, 0), (2000, 0), (150, 0), (0, 0)]) == [False, True, True, True, False]
# Pressure with the button not yet down on the way in (the switch reported as on a packet later) is not yet the line.
assert wm.wintab_touching([(400, 1), (0, 0), (90, 0), (500, 1)]) == [True, False, False, True]

# A quick light scribble can send a packet at no pressure: the tablet's touch ends there and a new one begins, while
# the mouse button it pressed never lets go. The press follows the new touch on (the line once stopped there, the pen
# still down), taking the end of the touch it lost first, so no corner is cut. Let go, it never takes the next touch.
scribble = [(100.0 + i, 50.0, 600, 1, 1.0 + 0.005 * i) for i in range(10)]
wm.wintab_packets(scribble[:4])
touch = wm.pen()["touch"]
first, taken, got = wm.pen_touch_take(touch, 0, True)
assert first == touch and taken == 4 and [round(s[0]) for s in got] == [100, 101, 102, 103], got
wm.wintab_packets(scribble[4:6] + [(106.0, 50.0, 0, 0, 1.03)] + scribble[7:])
assert wm.pen()["touch"] == touch + 1, "a touch lost and found again"
now, taken2, got = wm.pen_touch_take(first, taken, True)
assert now == touch + 1 and taken2 == 3, (now, taken2)
assert [round(s[0]) for s in got] == [104, 105, 107, 108, 109], got
assert wm.pen_touch_take(first, taken, False)[2] == [], "let go: not the next touch"
assert wm.pen_touch_take(now, taken2, True) == (now, taken2, []), "nothing new"
wm.wintab_packets([(120.0, 50.0, 0, 0, 1.1)])

# A driver's mapping against the cursor. Packets come in batches, so a fast stroke's newest packet can be well behind
# the cursor: that is no mapping gone wrong, and the packets keep their places (they once became the cursor's, a
# whole pixel repeated and then a jump, a quick line bubbly).
fast = [(100.0 + 30.0 * i, 100.0, 160.0 + 30.0 * i, 100.0) for i in range(8)]
assert wm.wintab_drift([(100.0, 100.0, 100.5, 100.0)] + fast) == [(0.0, 0.0)] * 9
# Even a packet that stayed, the cursor gone on ahead: only both still compare.
assert wm.wintab_drift([(100.0, 100.0, 100.5, 100.0), (100.5, 100.0, 170.0, 100.0)])[-1] == (0.0, 0.0)
# A mapping off by 300 pixels (another display), seen while the pen is still, moves every packet by that, moving too.
off = wm.wintab_drift([(500.0, 400.0, 800.0, 400.0), (500.5, 400.0, 800.5, 400.0), (530.0, 400.0, 830.0, 400.0)])
assert off == [(300.0, 0.0), (300.0, 0.0), (300.0, 0.0)], off
# Still again where the two agree: the mapping is right after all.
assert wm.wintab_drift([(500.0, 400.0, 800.0, 400.0), (500.0, 400.0, 800.0, 400.0), (500.0, 400.0, 501.0, 400.0),
                        (500.0, 400.0, 501.0, 400.0)])[-1] == (0.0, 0.0)

# A WinTab packet: a 40000 x 30000 tablet on a 1920 x 1080 screen, its y counting up from the bottom.
tablet = dict(in_width=40000, in_height=30000, screen_width=1920, screen_height=1080, pressure_max=8192, azimuth_max=3600,
              altitude_max=900)
x, y, pressure, tilt_x, tilt_y = wm.wintab_convert(20000, 7500, 4096, 0, 900, **tablet)
assert abs(x - 960.0) < 1e-6 and abs(y - 810.0) < 1e-6, (x, y)
assert abs(pressure - 0.5) < 1e-6
assert abs(tilt_x) < 1e-3 and abs(tilt_y) < 1e-3, "standing straight"
# Finer than a pixel: what the tablet's units are for.
assert 0.03 < wm.wintab_convert(20001, 7500, 0, 0, 900, **tablet)[0] - 960.0 < 0.06
# Where the screen starts counts, and the tablet's.
moved = dict(tablet, screen_x=-1920, screen_y=100, in_x=1000, in_y=2000)
x, y = wm.wintab_convert(1000, 2000, 0, 0, 900, **moved)[:2]
assert abs(x + 1920.0) < 1e-6 and abs(y - 1180.0) < 1e-6, (x, y)
# Leaning right, azimuth a quarter turn clockwise, 45 degrees over: tilt across, none up.
_, _, _, tilt_x, tilt_y = wm.wintab_convert(0, 0, 0, 900, 450, **tablet)
assert abs(tilt_x - 45.0) < 0.01 and abs(tilt_y) < 0.01, (tilt_x, tilt_y)
# Leaning toward the user (azimuth half a turn): down the screen, so down the page as a stroke takes it (the page's y
# runs up), as the iPad's page sends it (its tiltY turned over), and a Follow Pen tip turns the same way from either.
_, _, _, tilt_x, tilt_y = wm.wintab_convert(0, 0, 0, 1800, 450, **tablet)
assert abs(tilt_x) < 0.01 and abs(tilt_y - 45.0) < 0.01, (tilt_x, tilt_y)
page_x, page_y = oanim._oanim.pen_tilt_on_page(tilt_x, tilt_y)
assert abs(page_x - tilt_x) < 1e-6 and abs(page_y + 45.0) < 0.01, (page_x, page_y)
# Windows Ink's tilt counts the same way (tiltY toward the user positive): right stays right.
assert oanim._oanim.pen_tilt_on_page(10.0, 30.0) == (10.0, -30.0)
# Leaning toward the user, azimuth a half turn: toward them counts up, as Windows Ink's.
_, _, _, tilt_x, tilt_y = wm.wintab_convert(0, 0, 0, 1800, 450, **tablet)
assert abs(tilt_x) < 0.01 and abs(tilt_y - 45.0) < 0.01, (tilt_x, tilt_y)
# Upside down (some drivers' way to say so): the same lean.
assert abs(wm.wintab_convert(0, 0, 0, 900, -450, **tablet)[3] - 45.0) < 0.01
# A tablet without tilt, and pressure past the most it should reach.
assert wm.wintab_convert(0, 0, 9000, 900, 450, **dict(tablet, azimuth_max=0, altitude_max=0))[2:] == (1.0, 0.0, 0.0)

print("pen input: ok")
