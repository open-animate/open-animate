"""The Traced engine's path and pen feel (gpu/raster_traced.cc, gpu/traced_stroke.cc): the path through the pen's
places (a centripetal Catmull-Rom spline, from exactly the first place to exactly the last, split at corners) and its
stamps spaced evenly along it; the Speed input, in screen pixels; Sharpen Corners; a pressure line's ends; Post-Smoothing; tapers fitted to a short line; and Preferences' pen pressure curve, applied to each pen
sample before the stabilizer smooths it.

Run with:  OpenAnimate --background --python tests/test_traced_path_feel.py
"""

import json
import math

import oanim
from oanim import _oanim

wm, ops = oanim.wm, oanim.ops
FIELDS = ("x", "y", "rx", "ry", "angle", "cap", "amount")


def tool(setting, value):
    assert ops.brush.setting_set(setting=setting, value=str(value), target="TOOL") == {"FINISHED"}, (setting, value)


def fresh(raster=True, width_px=20.0, **settings):
    """A new document with a raster layer (pixels the document's) or a vector layer, and a plain round Traced brush."""
    ops.wm.read_homefile(confirmed="1")
    doc = oanim.data.document
    doc.frame_current = 0
    if raster:
        assert ops.layer.new_raster() == {"FINISHED"}
        ops.raster.match_camera()
    else:
        assert ops.layer.new() == {"FINISHED"}
    ops.draw.preset_load(name="Ink")
    ps = 2.0 / doc.height
    wm.set_draw(line_width=width_px * ps, line_color=(0.0, 0.0, 0.0, 1.0), weld=False, fill=False, trim=False)
    base = {"dynamics": "{}", "spacing": 0.1, "falloff": 0, "antiAliasPx": 1.0, "flow": 1.0, "jitter": 0.0,
            "roundness": 1.0, "rendering": 2, "blend": 0, "drawStartTaper": 0.0, "drawEndTaper": 0.0, "taperKind": 0,
            "taperBySpeed": 0, "fadeOn": 0, "scattering": 0, "ribbon": 0, "stabilizeWindow": 0, "stabilizeSettle": 0,
            "stabilizeBySpeed": 0, "sharpenCorners": 0, "postCorrection": 0, "postCorrectionByView": 1,
            "postCorrectionBySpeed": 0, "animMiddle": 0}
    base.update(settings)
    for k, v in base.items():
        tool(k, v)
    return oanim.data.layers.active, ps


def stroke(points, ps, zoom=1.0, touch=False):
    """Points (x, y in the document's pixels, pressure, milliseconds), drawn with the view zoomed in `zoom` times."""
    rows = ";".join("%r,%r,%r,%r" % (x * ps, y * ps, p, ms / 1000.0) for x, y, p, ms in points)
    return ops.draw.stroke(samples=rows, pixel=ps / zoom, touch="1" if touch else "0")


def stamps():
    got, _seed = _oanim.raster_traced_stamps()
    return [dict(zip(FIELDS, s)) for s in got]


def radius(t):
    """A stamp's radius: one under a pixel is drawn a pixel's radius round, the paint it lays (its amount, at full flow)
    cut to its share of a 2 pixel line (its radius)."""
    return t["rx"] if t["rx"] > 1.0 else t["rx"] * t["amount"]


def knots(layer):
    return [(layer.points[p][0], layer.points[p][1]) for p in layer.curve_points(0)]


def timed(path, speed, pressure=0.8):
    """`path`'s places (document pixels) as samples, the pen going `speed` screen pixels a millisecond between them."""
    out, ms = [], 0.0
    for i, (x, y) in enumerate(path):
        if i:
            ms += math.dist(path[i - 1], (x, y)) / speed
        out.append((x, y, pressure(i / max(len(path) - 1, 1)) if callable(pressure) else pressure, ms))
    return out


def jitter(i, seed=1):
    """A steady pseudo-random number in -1 to 1 for place `i` (a hand's jitter, the same every run)."""
    x = (i * 2654435761 + seed * 40503) & 0xFFFFFFFF
    x ^= x >> 13
    x = (x * 0x5BD1E995) & 0xFFFFFFFF
    x ^= x >> 15
    return (x & 0xFFFF) / 32767.5 - 1.0


def circle(radius, step, turns=1.0):
    n = max(8, int(round(2.0 * math.pi * radius * turns / step)))
    return [(radius * math.cos(2.0 * math.pi * turns * i / n), radius * math.sin(2.0 * math.pi * turns * i / n))
            for i in range(n + 1)]


SIZE_BY = lambda name: json.dumps({"size": {name: {"min": 0.0, "max": 1.0}}})

# --- The path starts and ends on the first and last places, and runs through every place -------------------------
# (The stabilizer's places, unsmoothed too: the first sample, the middle of each step, the last sample.)
zig = [(0.0, 0.0), (30.0, 20.0), (55.0, -10.0), (90.0, 25.0), (120.0, 0.0), (125.0, 40.0)]
zig_places = [zig[0]] + [((a[0] + b[0]) / 2, (a[1] + b[1]) / 2) for a, b in zip(zig, zig[1:])] + [zig[-1]]
layer, ps = fresh(raster=False)
assert stroke(timed(zig, 0.5, 1.0), ps) == {"FINISHED"}
got = knots(layer)
assert len(got) == len(zig_places), (len(got), len(zig_places))
for (x, y), (kx, ky) in zip(zig_places, got):
    assert math.hypot(kx / ps - x, ky / ps - y) < 1e-3, ((x, y), (kx / ps, ky / ps))
# Smooth through each place (no corners asked for): every inner point's handles in one line, the way the line goes.
handles = layer.curve_handles(0)
assert all(h[0] == "ALIGNED" for h in handles[1:-1]), [h[0] for h in handles]
# On a raster layer the first stamp is laid on the first place and the last within a step of the last.
layer, ps = fresh()
assert stroke(timed(zig, 0.5, 1.0), ps) == {"FINISHED"}
s = stamps()
assert math.hypot(s[0]["x"], s[0]["y"]) < 1e-3, s[0]
assert math.hypot(s[-1]["x"] - 125.0, s[-1]["y"] - 40.0) <= 2.0 + 1e-3, s[-1]

# --- Stamps evenly spaced on a tight circle -------------------------------------------------------------------------
for round_r, step in ((10.0, 5.0), (10.0, 3.0), (30.0, 8.0)):
    layer, ps = fresh()
    assert stroke(timed(circle(round_r, step), 0.5, 1.0), ps) == {"FINISHED"}
    s = stamps()[2:-2]
    gaps = [math.hypot(b["x"] - a["x"], b["y"] - a["y"]) for a, b in zip(s, s[1:])]
    spread = (max(gaps) - min(gaps)) / max(gaps)
    assert spread < 0.01, (round_r, step, spread, min(gaps), max(gaps))
    # On the circle through its places (the middles of the pen's steps, cos(pi / n) of its radius in).
    places_r = round_r * math.cos(math.pi / (len(circle(round_r, step)) - 1))
    off = max(abs(math.hypot(t["x"], t["y"]) - places_r) for t in s)
    assert off < 0.25, (round_r, step, off)

# --- Speed: rises with the pen's speed, the same at any zoom -------------------------------------------------------
STRAIGHT = [(4.0 * i, 0.0) for i in range(101)]


def speed_radii(speed, zoom=1.0, path=STRAIGHT):
    """The radii (10 at full speed) of the stamps in `path`'s third quarter, past the 20 ms its speed comes up over, drawn
    at `speed` screen pixels a millisecond."""
    layer, ps = fresh(dynamics=SIZE_BY("speed"))
    # The same move on the screen: zoomed in, the pen goes over fewer of the document's pixels.
    path = [(x / zoom, y / zoom) for x, y in path]
    assert stroke(timed(path, speed / zoom, 1.0), ps, zoom=zoom) == {"FINISHED"}
    s = stamps()
    r = [radius(t) for t in s[len(s) // 2:3 * len(s) // 4]]
    return sum(r) / len(r)


slow, ordinary, quick = speed_radii(0.1), speed_radii(0.8), speed_radii(3.0)
assert slow < ordinary < quick, (slow, ordinary, quick)
# All of it at 6 screen pixels a millisecond, as the reference's steady lines read, so a quick 3 reads half and 4
# two thirds (at 4 it once read all of it).
assert slow < 1.0 and abs(quick - 5.0) < 0.3, ("a quick stroke reads half", slow, quick)
assert abs(speed_radii(4.0) - 6.67) < 0.3, "two thirds at 4 pixels a millisecond"
assert speed_radii(6.0) > 9.7, "full at 6 pixels a millisecond"
for zoom in (2.0, 0.5):
    assert abs(speed_radii(0.8, zoom) - ordinary) < 0.02 * 10.0, (zoom, speed_radii(0.8, zoom), ordinary)

# --- Sharpen Corners: a square's corners, not a circle's nor a wiggle's -------------------------------------------
def square(side=120.0, step=4.0):
    """A square drawn by hand from the middle of its top round to it again: jittered, its corners a little round."""
    corners = [(0.0, 0.0), (side, 0.0), (side, -side), (0.0, -side), (0.0, 0.0)]
    path = []
    start = side * 0.5
    for (ax, ay), (bx, by) in zip(corners, corners[1:]):
        n = int(side / step)
        for i in range(n):
            path.append((ax + (bx - ax) * i / n, ay + (by - ay) * i / n))
    path = path[int(start / step):] + path[:int(start / step) + 1]
    return [(x + 0.4 * jitter(i), y + 0.4 * jitter(i, 2)) for i, (x, y) in enumerate(path)]


def corner_points(path, zoom=1.0, touch=False, **settings):
    layer, ps = fresh(raster=False, **{"sharpenCorners": 1, **settings})
    path = [(x / zoom, y / zoom) for x, y in path]
    assert stroke(timed(path, 0.6 / zoom, 1.0), ps, zoom=zoom, touch=touch) == {"FINISHED"}
    kinds = [h[0] for h in layer.curve_handles(0)]
    places = knots(layer)
    return [(places[i][0] / ps * zoom, places[i][1] / ps * zoom) for i, k in enumerate(kinds) if k == "FREE"]


SQUARE_CORNERS = [(120.0, 0.0), (120.0, -120.0), (0.0, -120.0), (0.0, 0.0)]


def at_corners(found, reach):
    return len(found) == 4 and all(min(math.dist(c, f) for f in found) < reach for c in SQUARE_CORNERS)


found = corner_points(square())
assert at_corners(found, 2.0), found
# The same square at another zoom, by a mouse or a finger, or rounded off by the stabilizer: its corners again, each
# put back where the straight sides meet.
assert at_corners(corner_points(square(), zoom=3.0), 2.0), corner_points(square(), zoom=3.0)
assert at_corners(corner_points(square(), touch=True), 2.5), corner_points(square(), touch=True)
# (Stabilization 8 rounds a corner a few pixels in; from 10 on the stabilizer's plain average rounds it into an arc of
# its own.)
rounded = corner_points(square(), stabilizeWindow=8)
assert at_corners(rounded, 2.0), rounded
assert corner_points(circle(60.0, 4.0)) == [], "a circle has no corners"
assert corner_points(circle(20.0, 3.0)) == [], "nor a tight one"
assert corner_points(circle(200.0, 6.0, 0.6)) == [], "nor a wide arc"
wiggle = [(3.0 * i, 3.0 * math.sin(2.0 * math.pi * 3.0 * i / 30.0) + 0.4 * jitter(i)) for i in range(120)]
assert corner_points(wiggle) == [], "a slight wiggle has none"
assert corner_points(square(), sharpenCorners=0) == [], "only with Sharpen Corners"

# --- Post-Smoothing: less wobble the higher it is; corners and ends kept, a pressure swell up to a point --
WOBBLY = [(3.0 * i, 3.0 * math.sin(2.0 * math.pi * 3.0 * i / 24.0)) for i in range(161)]


def wobble(amount, speed=1.0, path=WOBBLY, start=90.0, **settings):
    """How far the line's stamps from `start` to 390 stray from the straight line it wobbles about."""
    layer, ps = fresh(postCorrection=amount, **settings)
    assert stroke(timed(path, speed, 1.0), ps) == {"FINISHED"}
    s = stamps()
    return max(abs(t["y"]) for t in s if start < t["x"] < 390.0)


# (A place left out is at most 0.0875 pixels times the amount squared from the line: 0.35 at 2, 1.4 at 4, 8.75 at 10. The wobble is 3.)
left = [wobble(a) for a in (0, 2, 10, 40)]
assert left[0] > 2.6, left  # (through the middles of its steps: about cos(pi / 8) of its 3 pixels)
assert all(b <= a + 1e-3 for a, b in zip(left, left[1:])) and left[1] > 0.9 * left[0] and left[2] < 0.4 * left[0], left
# Match Screen Zoom: zoomed in four times, the same wobble on the screen is a quarter as many of the line's pixels,
# smoothed the same; off, it is measured in the line's own pixels and the same wobble on the screen is smoothed more.
ZOOM = 4.0
layer, ps = fresh(postCorrection=4)
path = [(x / ZOOM, y / ZOOM) for x, y in WOBBLY]
assert stroke(timed(path, 1.0 / ZOOM, 1.0), ps, zoom=ZOOM) == {"FINISHED"}
zoomed = max(abs(t["y"]) for t in stamps() if 90.0 / ZOOM < t["x"] < 390.0 / ZOOM) * ZOOM
assert abs(zoomed - wobble(4)) < 0.1 * left[0], (zoomed, wobble(4))
layer, ps = fresh(postCorrection=4, postCorrectionByView=0)
assert stroke(timed(path, 1.0 / ZOOM, 1.0), ps, zoom=ZOOM) == {"FINISHED"}
assert max(abs(t["y"]) for t in stamps() if 90.0 / ZOOM < t["x"] < 390.0 / ZOOM) * ZOOM < 0.5 * zoomed, "by its own pixels"
# Less When Slow: a slow line is corrected less than with it off, one as fast as the speed goes (6 screen pixels a
# millisecond) as much once it is up to speed.
slow_off, slow_on = wobble(10, speed=0.05), wobble(10, speed=0.05, postCorrectionBySpeed=1)
assert slow_on > slow_off + 0.5, (slow_off, slow_on)
fast_off, fast_on = wobble(10, speed=8.0, start=300.0), wobble(10, speed=8.0, start=300.0, postCorrectionBySpeed=1)
assert abs(fast_on - fast_off) < 0.1 and slow_on > fast_on + 0.5, (slow_on, fast_off, fast_on)
# Fewer points on a vector line, its ends where the pen went down and lifted.
layer, ps = fresh(raster=False, postCorrection=100)
assert stroke(timed(WOBBLY, 1.0, 1.0), ps) == {"FINISHED"}
got = knots(layer)
assert len(got) == 3, len(got)  # (as few as are ever kept)
assert math.dist((got[0][0] / ps, got[0][1] / ps), WOBBLY[0]) < 1e-3
assert math.dist((got[-1][0] / ps, got[-1][1] / ps), WOBBLY[-1]) < 1e-3
# A wobbly square with Sharpen Corners keeps its corners where they were.
wobbly_square = [(x + 1.5 * math.sin(i * 0.9), y + 1.5 * math.cos(i * 1.3)) for i, (x, y) in enumerate(square())]
found, unsmoothed = corner_points(wobbly_square, postCorrection=100), corner_points(wobbly_square)
assert at_corners(found, 4.5) and len(unsmoothed) == 4, (found, unsmoothed)
assert all(math.dist(a, b) < 1e-3 for a, b in zip(found, unsmoothed)), (found, unsmoothed)
# The places kept are places of the line, untouched: here most at halves, quarters and eighths of it. (With Continuous
# Spraying a line keeps every point of its path.)
layer, ps = fresh(raster=False, continuousSpray=1)
arch = [(4.0 * i, 160.0 * math.sin(math.pi * i / 128.0)) for i in range(129)]
assert stroke(timed(arch, 1.0, 1.0), ps) == {"FINISHED"}
every = knots(layer)
layer, ps = fresh(raster=False, postCorrection=4, continuousSpray=1)
assert stroke(timed(arch, 1.0, 1.0), ps) == {"FINISHED"}
kept = [min(range(len(every)), key=lambda i: math.dist(every[i], k)) for k in knots(layer)]
assert all(math.dist(every[i], k) < 1e-6 for i, k in zip(kept, knots(layer))), kept
assert kept[0] == 0 and kept[-1] == len(every) - 1 and 3 <= len(kept) < 12, kept
assert sum(i % 16 == 0 for i in kept[:-1]) >= len(kept) - 3, kept
# A swell of pressure along a wobbly line keeps the places it needs, but from about 20 up is let go with the wobble.
swell = lambda u: 0.3 + 0.7 * math.exp(-((u - 0.5) / 0.12) ** 2)


def swell_radii(amount):
    layer, ps = fresh(postCorrection=amount, dynamics=SIZE_BY("pressure"))
    assert stroke(timed(WOBBLY, 1.0, swell), ps) == {"FINISHED"}
    return [(t["x"], radius(t)) for t in stamps()]


near = lambda rs, x: min(rs, key=lambda t: abs(t[0] - x))[1]
plain, some, all_ = swell_radii(0), swell_radii(3), swell_radii(100)
for x in range(60, 400, 10):
    assert abs(near(some, x) - near(plain, x)) < 0.15 * 10.0, (x, near(plain, x), near(some, x))
assert near(plain, 240.0) > 9.5 and near(all_, 240.0) < 0.5 * near(plain, 240.0), (near(plain, 240.0), near(all_, 240.0))

# --- The ends: a lifted pen line ends at no pressure (the stabilizer's last point), a finger's ramped; a tap kept ------
def pressed_radii(points, touch=False, dynamics=SIZE_BY("pressure"), **settings):
    layer, ps = fresh(dynamics=dynamics, **settings)
    assert stroke(points, ps, touch=touch) == {"FINISHED"}
    return [(t["x"], radius(t)) for t in stamps()]


line = timed([(2.0 * i, 0.0) for i in range(101)], 0.5, 0.8)
r = pressed_radii(line)
ends = [rx for x, rx in r if x > 192.0]
assert all(b <= a + 1e-4 for a, b in zip(ends, ends[1:])), ends
# Its last point is where the pen lifted, at no pressure, the one before at the pen's (the middle of its last step).
layer, ps = fresh(raster=False, dynamics=SIZE_BY("pressure"))
assert stroke(line, ps) == {"FINISHED"}
last = [(layer.points[p][0] / ps, _oanim.layer_point_pen_data(layer.id, p)["pressure"]) for p in layer.curve_points(0)]
assert abs(last[-1][0] - 200.0) < 1e-3 and last[-1][1] < 1e-6, ("a pen's line ends at no pressure", last[-1])
assert abs(last[-2][0] - 199.0) < 1e-3 and abs(last[-2][1] - 0.8) < 1e-5, last[-2]
assert all(abs(rx - 8.0) < 0.02 for x, rx in r if 40.0 < x < 185.0), "the rest at its pressure"
# It starts at the pressure the pen landed with (no ramp in: the recorded lines the stabilizer was fitted to have none).
starts = [rx for x, rx in r if x < 8.0]
assert all(abs(rx - 8.0) < 0.02 for rx in starts), starts
# A finger has no pressure: its ends taper over longer stretches.
finger = pressed_radii(timed([(2.0 * i, 0.0) for i in range(101)], 0.5, 1.0), touch=True)
assert finger[-1][1] < 0.05 * 10.0 and finger[0][1] < 0.05 * 10.0, (finger[0], finger[-1])
thin_pen = sum(1 for x, rx in r if x > 150.0 and rx < 0.9 * 8.0)
thin_finger = sum(1 for x, rx in finger if x > 150.0 and rx < 0.9 * 10.0)
assert thin_finger > thin_pen, (thin_pen, thin_finger)
# A tap (one sample) is a single point where it landed, at the pressure it was pressed with.
tap = pressed_radii([(0.0, 0.0, 0.8, 0.0)])
assert tap and all(abs(rx - 8.0) < 1e-3 and abs(x) < 1e-3 for x, rx in tap), tap
# Not without pressure: a brush that doesn't follow it keeps its width to the end.
plainly = pressed_radii(line, dynamics="{}")
assert all(abs(rx - 10.0) < 1e-3 for _x, rx in plainly), plainly[-3:]

# --- Tapers fit a short line, keeping their proportion ------------------------------------------------------------
def tapered(length_px, start, end):
    layer, ps = fresh(taperKind=1, dynamics=json.dumps({"size": {"taper": {"min": 0.0, "max": 1.0}}}),
                      drawStartTaperShape=6, drawEndTaperShape=6)
    tool("taperStartLength", start * ps)
    tool("taperEndLength", end * ps)
    assert stroke(timed([(0.0, 0.0), (length_px, 0.0)], 0.5, 1.0), ps) == {"FINISHED"}
    return [(t["x"], radius(t)) for t in stamps()]


# 60 and 20 pixels of taper on a 40 pixel line: 30 and 10, so the line is at its full width 30 pixels in.
r = tapered(40.0, 60.0, 20.0)
widest = max(r, key=lambda t: t[1])
assert widest[1] > 9.5 and abs(widest[0] - 30.0) < 2.5, widest
for x, rx in r:
    want = 10.0 * min(1.0, x / 30.0, (40.0 - x) / 10.0)
    assert abs(rx - want) < 0.6, (x, rx, want)
# On a long line they keep their own lengths.
r = tapered(200.0, 60.0, 20.0)
assert all(abs(rx - 10.0 * min(1.0, x / 60.0, (200.0 - x) / 20.0)) < 0.6 for x, rx in r)

# --- Taper By Speed: a slow line tapers less than a quick one ----------------------------------------------------
def speed_taper(speed):
    layer, ps = fresh(taperKind=1, taperBySpeed=1, dynamics=json.dumps({"size": {"taper": {"min": 0.0, "max": 1.0}}}),
                      drawStartTaperShape=6, drawEndTaperShape=6)
    tool("taperStartLength", 60.0 * ps)
    tool("taperEndLength", 60.0 * ps)
    # Samples every 7.5 ms, as a tablet reports.
    step = speed * 7.5
    assert stroke([(step * i, 0.0, 1.0, 7.5 * i) for i in range(int(300.0 / step) + 1)], ps) == {"FINISHED"}
    s = stamps()
    return sum(1 for t in s if t["rx"] < 9.9) / max(len(s), 1)


assert speed_taper(0.1) < speed_taper(0.5) < speed_taper(2.5), (speed_taper(0.1), speed_taper(0.5), speed_taper(2.5))


# Each taper reaches as far as the pen went in 11.5 samples at the start and 10.5 at the end, however long it took.
def speed_reaches(step, ms):
    layer, ps = fresh(taperKind=1, taperBySpeed=1, dynamics=json.dumps({"size": {"taper": {"min": 0.0, "max": 1.0}}}),
                      drawStartTaperShape=6, drawEndTaperShape=6)
    tool("taperStartLength", 200.0 * ps)
    tool("taperEndLength", 200.0 * ps)
    count = int(300.0 / step)
    assert stroke([(step * i, 0.0, 1.0, ms * i) for i in range(count + 1)], ps) == {"FINISHED"}
    s = stamps()
    # (A line's width in a linear taper is its place in it: 10 pixels at its end.)
    start = [10.0 * t["x"] / t["rx"] for t in s if 4.0 < t["rx"] < 9.0 and t["x"] < 150.0]
    end = [10.0 * (step * count - t["x"]) / t["rx"] for t in s if 4.0 < t["rx"] < 9.0 and t["x"] > 150.0]
    return sum(start) / len(start) / step, sum(end) / len(end) / step


for step, ms in ((3.0, 5.0), (3.0, 10.0), (6.0, 7.5)):
    reaches = speed_reaches(step, ms)
    assert abs(reaches[0] - 11.5) < 0.1 and abs(reaches[1] - 10.5) < 0.1, (step, ms, reaches)

# --- Preferences' pen pressure curve: each pen sample through it, before the stabilizer smooths them -------------
_oanim.pen_pressure_curve_set([[0.0, 0.0, 0.0, 0.0, 0.0, 0.0, 0], [0.5, 0.1, 0.0, 0.0, 0.0, 0.0, 0],
                               [1.0, 1.0, 0.0, 0.0, 0.0, 0.0, 0]])
try:
    def middle_radius(pressures, window):
        layer, ps = fresh(dynamics=SIZE_BY("pressure"), stabilizeWindow=window)
        points = [(3.0 * i, 0.0, pressures[i % len(pressures)], 7.5 * i) for i in range(160)]
        assert stroke(points, ps) == {"FINISHED"}
        s = stamps()
        r = [radius(t) for t in s[len(s) // 3:2 * len(s) // 3]]
        return sum(r) / len(r)

    light, heavy, half = middle_radius([0.2], 0), middle_radius([0.8], 0), middle_radius([0.5], 0)
    assert light < half < heavy and half < 0.5 * (light + heavy) - 1.0, ("the curve applies", light, half, heavy)
    # Pressures alternating 0.2 and 0.8, averaged by the stabilizer: the curve's values averaged (each sample through
    # it), not the curve at the average.
    mixed = middle_radius([0.2, 0.8], 60)
    assert abs(mixed - 0.5 * (light + heavy)) < 0.6 and mixed > half + 1.0, (mixed, light, heavy, half)
finally:
    _oanim.pen_pressure_curve_set([])

print("traced_path_feel: OK")
