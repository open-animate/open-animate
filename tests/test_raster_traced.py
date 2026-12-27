"""The Traced engine on raster layers (gpu/raster_traced.cc): a Traced brush paints the line through the pen's own
samples, a smooth curve from exactly the first to exactly the last through each of them, stamped by length with each
step worked out from that stamp's radius; every setting's dynamics read at each stamp, the random numbers from one stream per stroke;
the Round tip's edges; each stroke built up toward its stamps' caps, the line's opacity applied once, and put down by
its Blend Mode in 8-bit values; tapers by length; Scattering; Shape Dynamics' and Color Dynamics' switches; and
painting as it is drawn coming out as painting at once.

Run with:  OpenAnimate --background --python tests/test_raster_traced.py
"""

import colorsys
import json
import math
import pathlib
import struct
import tempfile
import zlib

import oanim
from oanim import _oanim

wm, ops = oanim.wm, oanim.ops
Q = 1.0 / 255.0


def close(a, b, tolerance=1e-4):
    return abs(a - b) < tolerance


def tool(setting, value):
    assert ops.brush.setting_set(setting=setting, value=str(value), target="TOOL") == {"FINISHED"}, (setting, value)


def fresh(width_px=20.0, color=(1.0, 0.0, 0.0, 1.0), **settings):
    ops.wm.read_homefile(confirmed="1")
    doc = oanim.data.document
    doc.frame_current = 0
    assert ops.layer.new_raster() == {"FINISHED"}
    ops.draw.preset_load(name="Ink")
    tool("stabilizeWindow", 0)
    layer = oanim.data.layers.active
    ps = layer.raster_info["pixel_size"]
    wm.set_draw(line_width=width_px * ps, line_color=color)
    base = {"dynamics": "{}", "spacing": 0.1, "falloff": 0, "antiAliasPx": 2.5, "flow": 1.0, "jitter": 0.0,
            "roundness": 1.0, "rendering": 2, "blend": 0, "minWidthPx": 0.0, "taperKind": 0, "taperOn": 1,
            "fadeOn": 0, "fadeLength": 0.0,
            "taperBySpeed": 0, "ribbon": 0, "scattering": 1, "scatter": 0, "count": 1, "countJitter": 0,
            "sprayFixed": 0, "shapeDynamics": 1, "align": 0, "colorDynamics": 1, "opacityJitter": 0}
    base.update(settings)
    for k, v in base.items():
        tool(k, v)
    return layer, ps


def stroke(points, ps, pressure=lambda u: 1.0, seconds=0.5, live=False, **extra):
    """Points in raster pixels: one sample each."""
    rows = []
    n = len(points)
    for i, (x, y) in enumerate(points):
        u = i / max(n - 1, 1)
        rows.append("%r,%r,%r,%r" % (x * ps, y * ps, pressure(u), u * seconds))
    return ops.draw.stroke(samples=";".join(rows), pixel=ps, live="1" if live else "0", **extra)


def stamps():
    got, seed = _oanim.raster_traced_stamps()
    return [dict(zip(("x", "y", "rx", "ry", "angle", "cap", "amount", "r", "g", "b", "depth", "image", "flips"), s))
            for s in got], seed


def pixel(layer, ps, x, y):
    """The layer's pixel whose middle is at (x, y) raster pixels."""
    return layer.raster_pixel((math.floor(x) + 0.5) * ps, (math.floor(y) + 0.5) * ps)


# --- A straight line: stamps at the steps their radius makes -------------------------------------------------------
layer, ps = fresh()
assert stroke([(0.0, 0.5), (216.0, 0.5)], ps) == {"FINISHED"}
s, seed = stamps()
# Radius 10, spacing 0.1 of the diameter: a stamp every 2 pixels, the first at the line's start.
assert len(s) == 109, len(s)
assert close(s[0]["x"], 0.0, 1e-3) and all(close(t["y"], 0.5, 1e-3) for t in s)
assert all(close(t["rx"], 10.0, 1e-3) and close(t["ry"], 10.0, 1e-3) for t in s), s[0]
assert all(close(b["x"] - a["x"], 2.0, 1e-3) for a, b in zip(s, s[1:]))
r, g, b, a = pixel(layer, ps, 100.0, 0.5)
assert close(a, 1.0, Q) and close(r, 1.0, Q) and g < Q, (r, g, b, a)
assert pixel(layer, ps, 100.0, 12.5)[3] == 0.0, "nothing past the edge"
# In 8-bit values: every pixel's alpha a whole 255th (as near as a half float holds it).
for y in range(-12, 13):
    v = pixel(layer, ps, 50.0, y + 0.5)[3]
    assert close(v * 255.0, round(v * 255.0), 0.07), v

# One stamp's edge: Anti-aliasing's ramp centred on the stamp's edge, half covered at its radius (10), whatever the
# ramp's pixels: 2.5, 1, 0.4 and the most, 5.
for px in (2.5, 1.0, 0.4, 5.0):
    layer, ps = fresh(spacing=5.0, antiAliasPx=px)
    stroke([(50.0, 0.0), (50.5, 0.0)], ps)
    for y in range(4, 14):
        rho = math.hypot(0.5, y + 0.5)
        want = round(min(1.0, max(0.0, (10.0 + 0.5 * px - rho) / px)) * 255) / 255
        assert close(pixel(layer, ps, 50.0, y)[3], want, 1.01 * Q), (px, y, pixel(layer, ps, 50.0, y)[3], want)

# --- The path: from exactly the first sample to the last, through the middle of each step on the way (the stabilizer's
# points, even unsmoothed), turning smoothly (tests/test_traced_path_feel.py has the rest.) --------------------------
layer, ps = fresh()
pts = [(0.0, 0.0), (100.0, 100.0), (200.0, 0.0), (300.0, 100.0)]
stroke(pts, ps)
s, _ = stamps()
assert math.hypot(s[0]["x"], s[0]["y"]) < 1e-3, "the line starts at the first sample"
assert math.hypot(s[-1]["x"] - 300.0, s[-1]["y"] - 100.0) < 2.5, "the line ends at the last sample"
for a, b in zip(pts, pts[1:]):
    p = (0.5 * (a[0] + b[0]), 0.5 * (a[1] + b[1]))
    assert min(math.hypot(t["x"] - p[0], t["y"] - p[1]) for t in s) < 1.0, ("through every step's middle", p)
heads = [math.atan2(b["y"] - a["y"], b["x"] - a["x"]) for a, b in zip(s, s[1:])]
assert max(abs((b - a + math.pi) % (2.0 * math.pi) - math.pi) for a, b in zip(heads, heads[1:])) < math.radians(10.0)
assert max(t["y"] for t in s if t["x"] < 150.0) < 106.0, "no wide overshoot past a sample"

# --- Size by pressure, and the step from each stamp's own radius -------------------------------------------------------
layer, ps = fresh(dynamics=json.dumps({"size": {"pressure": {"min": 0.2, "max": 1.0}}}))
# A sample every 10 pixels: up to the lifted end (its last half step, down to the stabilizer's last point at no
# pressure), the pressure runs evenly with the samples'.
stroke([(10.0 * i, 0.0) for i in range(41)], ps, pressure=lambda u: u)
s, _ = stamps()
assert sum(1 for t in s if 25.0 <= t["x"] <= 385.0) > 100
for t in s:
    if 25.0 <= t["x"] <= 385.0:
        p = t["x"] / 400.0
        assert close(t["rx"], 10.0 * (0.2 + 0.8 * p), 0.02), (t["x"], t["rx"])
assert close(s[0]["rx"], 2.0, 1e-3), "the first sample's pressure, 0"
# Down to the lift (no pressure where the pen left), evenly along the last piece: the last stamp,
# under a pixel before it, keeps under a quarter of the pressure.
tail = [t["rx"] for t in s if t["x"] > 396.0]
assert all(b < a for a, b in zip(tail, tail[1:])) and tail[-1] < 0.4 * 10.0, ("down to the lift", tail)
# Spaced at a tenth of the stamp, never under the least step, which grows from a quarter pixel for a stamp a pixel
# wide to a whole pixel from four wide. A stamp drawn a pixel round (rx 1) is under a pixel wide itself: its least step
# is between a quarter and a third of a pixel.
def least_step(width):
    return 0.25 + 0.75 * min(max((width - 1.0) / 3.0, 0.0), 1.0)


for a, b in zip(s, s[1:]):
    if a["rx"] > 1.0 + 1e-3:
        assert close(b["x"] - a["x"], max(least_step(2.0 * a["rx"]), 2.0 * a["rx"] * 0.1), 0.02), (a["x"], b["x"], a["rx"])
    else:
        assert 0.25 - 0.02 <= b["x"] - a["x"] <= 0.5 + 0.02, (a["x"], b["x"], a["rx"])

# A second sample where the first was adds nothing: the line is the one without it, from the first's pressure.
layer, ps = fresh(dynamics=json.dumps({"size": {"pressure": {"min": 0.0, "max": 1.0}}}))
rows = [(0.0, 0.0, 0.2, 0.0), (0.0, 0.0, 0.8, 0.008)] + [(10.0 * i, 0.0, 0.8, 0.008 * (i + 1)) for i in range(1, 11)]
ops.draw.stroke(samples=";".join("%r,%r,%r,%r" % (x * ps, y * ps, p, t) for x, y, p, t in rows), pixel=ps)
with_second, _ = stamps()
layer, ps = fresh(dynamics=json.dumps({"size": {"pressure": {"min": 0.0, "max": 1.0}}}))
rows = rows[:1] + rows[2:]
ops.draw.stroke(samples=";".join("%r,%r,%r,%r" % (x * ps, y * ps, p, t) for x, y, p, t in rows), pixel=ps)
without, _ = stamps()
assert len(with_second) == len(without) and all(close(a["rx"], b["rx"], 1e-6) and close(a["x"], b["x"], 1e-6)
                                                for a, b in zip(with_second, without)), "the second sample adds nothing"

# --- The random stream: one per stroke, the same each time it is drawn -----------------------------------------------
layer, ps = fresh(roundness=0.5, jitter=1.0)
stroke([(0.0, 0.0), (100.0, 0.0)], ps)
s, seed = stamps()
# Angle Jitter turns each stamp evenly either way about its own angle, by up to half the jitter.
assert all(-0.5 - 1e-4 <= t["angle"] <= 0.5 + 1e-4 for t in s), [t["angle"] for t in s[:5]]
assert len({round(t["angle"], 4) for t in s}) > len(s) // 2, "each stamp its own turn"
assert sum(1 for t in s if t["angle"] < 0.0) > len(s) // 4 and sum(1 for t in s if t["angle"] > 0.0) > len(s) // 4
assert all(close(t["ry"], 5.0, 1e-3) for t in s), "squashed to half"
layer, ps = fresh(roundness=0.5, jitter=1.0)
stroke([(0.0, 0.0), (100.0, 0.0)], ps)
again, seed_again = stamps()
assert seed_again == seed and [t["angle"] for t in again] == [t["angle"] for t in s], "the same line, the same turns"

# --- Built up toward the cap, the opacity applied once ----------------------------------------------------------------
layer, ps = fresh(color=(0.0, 0.0, 1.0, 0.5), flow=0.3, spacing=0.05)
stroke([(0.0, 0.0), (100.0, 0.0)], ps)
a = pixel(layer, ps, 50.0, 0.0)[3]
assert close(a, 0.5, 1.01 * Q) and a <= 128 * Q, "many stamps over a pixel reach the line's opacity, no further: %r" % a
# A pixel under few stamps' edges builds up less.
assert pixel(layer, ps, 50.0, 9.0)[3] < a
# The cap by pressure: half pressure on a 0.5 minimum caps at 0.75.
layer, ps = fresh(flow=0.3, spacing=0.05, dynamics=json.dumps({"opacity": {"pressure": {"min": 0.5, "max": 1.0}}}))
stroke([(10.0 * i, 0.0) for i in range(11)], ps, pressure=lambda u: 0.5)
s, _ = stamps()
# (Its first sample eased in, its last stretch ramped down to the lift.)
assert all(close(t["cap"], 0.75) for t in s if 10.0 <= t["x"] <= 89.0)
assert close(pixel(layer, ps, 25.0, 0.0)[3], 0.75, 1.01 * Q), pixel(layer, ps, 25.0, 0.0)
# Light Glaze: the strongest stamp's amount, never built up.
layer, ps = fresh(flow=0.3, spacing=0.05, rendering=1)
stroke([(0.0, 0.0), (100.0, 0.0)], ps)
assert close(pixel(layer, ps, 50.0, 0.0)[3], 0.3, Q), pixel(layer, ps, 50.0, 0.0)

# --- Hard edges: each pixel in or out by its middle ------------------------------------------------------------------
layer, ps = fresh(antiAliasPx=0.0, color=(0.0, 0.0, 0.0, 0.6))
stroke([(0.0, 0.0), (100.0, 0.0)], ps)
seen = {round(pixel(layer, ps, 50.0, y + 0.5)[3] * 255) for y in range(-14, 14)}
assert seen == {0, 153}, seen
# A row is in only where r^2 - dy^2 > 0, h = sqrt(r^2 - dy^2) - 0.4 either side of the middle: at 9.5 above, h = 2.72.
layer, ps = fresh(antiAliasPx=0.0, spacing=5.0)
stroke([(50.0, 0.0), (50.5, 0.0)], ps)
row = [x for x in range(30, 70) if pixel(layer, ps, x + 0.5, 9.5)[3] > 0]
assert row == list(range(int(50 - math.sqrt(100 - 90.25) + 0.4), int(50 + math.sqrt(100 - 90.25) - 0.4) + 1)), row

# --- Blend modes, in 8-bit values ------------------------------------------------------------------------------------
layer, ps = fresh(color=(1.0, 0.5, 0.5, 1.0))
stroke([(0.0, 0.0), (100.0, 0.0)], ps)
wm.set_draw(line_color=(0.5, 0.5, 1.0, 1.0))
tool("blend", 2)
stroke([(50.0, -50.0), (50.0, 50.0)], ps)
r, g, b, a = pixel(layer, ps, 50.0, 0.0)
q = lambda v: round(v * 255) / 255
assert close(r, q(1.0 * q(0.5)), 2 * Q) and close(g, q(q(0.5) * q(0.5)), 2 * Q) and close(b, q(q(0.5) * 1.0), 2 * Q), (r, g, b)
assert close(a, 1.0, Q)
# Where nothing was, Multiply paints over white: the brush's own colour.
r, g, b, a = pixel(layer, ps, 50.0, 40.0)
assert close(r, q(0.5), Q) and close(b, 1.0, Q) and close(a, 1.0, Q), (r, g, b, a)
# Behind: under what is there, so the first line shows through unchanged; Erase takes it away.
tool("blend", 29)
wm.set_draw(line_color=(0.0, 1.0, 0.0, 1.0))
stroke([(20.0, -50.0), (20.0, 50.0)], ps)
r, g, b, a = pixel(layer, ps, 20.0, 0.0)
assert close(r, 1.0, Q) and close(g, q(0.5), Q), (r, g, b, a)
assert close(pixel(layer, ps, 20.0, 30.0)[1], 1.0, Q), "on the empty canvas Behind paints"
tool("blend", 28)
stroke([(80.0, -50.0), (80.0, 50.0)], ps)
assert pixel(layer, ps, 80.0, 0.0)[3] == 0.0 and pixel(layer, ps, 80.0, 30.0)[3] == 0.0
assert close(pixel(layer, ps, 60.0, 0.0)[3], 1.0, Q), "only where it went"

# --- Tapers by length (a quarter sine) ----------------------------------------------------------------------------
SINE, SHARP, SPHERE, LINEAR = 9, 5, 2, 6
layer, ps = fresh(taperKind=1, dynamics=json.dumps({"size": {"taper": {"min": 0.0, "max": 1.0}}}),
                  drawStartTaperShape=SINE, drawEndTaperShape=SINE)
tool("taperStartLength", 40.0 * ps)
tool("taperEndLength", 40.0 * ps)
stroke([(0.0, 0.0), (200.0, 0.0)], ps)
s, _ = stamps()
# Under a pixel (soft edges) a stamp is drawn a pixel's radius round, the paint it lays (its amount) cut to its width's
# share of a 2 pixel line's.
assert s[0]["rx"] == 1.0 and s[0]["amount"] < 0.01, s[0]
for t in s:
    d = t["x"]
    want = 10.0 * math.sin(math.pi / 2 * min(1.0, d / 40.0)) * math.sin(math.pi / 2 * min(1.0, (200.0 - d) / 40.0))
    if want < 1.0:
        assert t["rx"] == 1.0 and close(t["amount"], want, 0.01), (d, t, want)
    else:
        assert close(t["rx"], want, 0.05), (d, t["rx"], want)
# Painted as it is drawn (the end tapered back from the pen as it goes), the line comes out the same as painted at once.
whole = [pixel(layer, ps, x, y) for x in range(0, 200, 7) for y in (-6, 0, 6)]
layer, ps = fresh(taperKind=1, dynamics=json.dumps({"size": {"taper": {"min": 0.0, "max": 1.0}}}),
                  drawStartTaperShape=SINE, drawEndTaperShape=SINE)
tool("taperStartLength", 40.0 * ps)
tool("taperEndLength", 40.0 * ps)
stroke([(x * 10.0, 0.0) for x in range(21)], ps, live=True)
assert [pixel(layer, ps, x, y) for x in range(0, 200, 7) for y in (-6, 0, 6)] == whole, "live painting matches"

# --- By Speed: a taper no longer than its first (or last) few samples cover -------------------------------------------
TAPER = json.dumps({"size": {"taper": {"min": 0.0, "max": 1.0}}})


def tapered(points, by_speed):
    layer, ps = fresh(taperKind=1, taperBySpeed=int(by_speed), dynamics=TAPER, drawStartTaperShape=SINE,
                      drawEndTaperShape=SINE)
    tool("taperStartLength", 50.0 * ps)
    tool("taperEndLength", 50.0 * ps)
    stroke(points, ps)
    return stamps()[0]


def radius_at(s, x):
    return min(s, key=lambda t: abs(t["x"] - x))["rx"]


QUICK = [(0.0, 0.0), (100.0, 0.0), (200.0, 0.0)]
SLOW = [(2.0 * i, 0.0) for i in range(101)]
# Off, the samples don't count: 25 pixels into a 50 pixel taper, sin 45 degrees of the width.
for points in (QUICK, SLOW):
    assert close(radius_at(tapered(points, False), 25.0), 10.0 * math.sin(math.pi / 4), 0.3)
# On: quick, its samples far apart, the whole 50; slow, 2 pixels apart, only a few samples' worth.
assert close(radius_at(tapered(QUICK, True), 25.0), 10.0 * math.sin(math.pi / 4), 0.3)
slow = tapered(SLOW, True)
assert radius_at(slow, 25.0) > 9.9 and radius_at(slow, 175.0) > 9.9, "slow: short tapers"
assert radius_at(slow, 50.0) > 9.9 and radius_at(slow, 1.0) < 9.0, "still tapered at the very ends"

# --- Fade Out: the line fades out from its start over its length, nothing past it (its Shape Linear: evenly) --------
layer, ps = fresh(taperOn=0, fadeOn=1, fadeShape=LINEAR, dynamics=TAPER)
tool("fadeLength", 100.0 * ps)
stroke([(0.0, 0.0), (200.0, 0.0)], ps)
s, _ = stamps()
for t in s:
    want = 10.0 * max(0.0, 1.0 - t["x"] / 100.0)
    if want < 1.0:
        assert t["rx"] == 1.0 and close(t["amount"], want, 0.01), (t["x"], t, want)
    else:
        assert close(t["rx"], want, 0.05), (t["x"], t["rx"], want)
assert pixel(layer, ps, 20.0, 0.0)[3] > 0.9 and pixel(layer, ps, 150.0, 0.0)[3] == 0.0


# --- Every way of giving the tapers takes the ends' shapes ---------------------------------------------------------
def shaped_radii(**settings):
    """Each stamp's place along a 200 pixel line and its radius (a stamp under a pixel by its amount, its share of a
    2 pixel line)."""
    fresh(dynamics=TAPER, **settings)
    for k in ("taperStartLength", "taperEndLength"):
        tool(k, settings.get(k, 0.0))
    stroke([(0.0, 0.0), (200.0, 0.0)], ps)
    return [(t["x"], t["amount"] if t["rx"] == 1.0 else t["rx"]) for t in stamps()[0]]


def radii_match(got, want, name):
    for d, r in got:
        w = want(d)
        assert close(r, w, 0.01 if w < 1.0 else 0.05), (name, d, r, w)


squared = lambda f: f * f
sphere = lambda f: math.sqrt(max(0.0, 2 * f - f * f))
ends = lambda start, end, a, b: (lambda d: 10.0 * start(min(1.0, d / a)) * end(min(1.0, (200.0 - d) / b)))
# Length: a needle start (Sharp) and a round end (Sphere), each its own.
radii_match(shaped_radii(taperKind=1, taperStartLength=40.0 * ps, taperEndLength=50.0 * ps, drawStartTaperShape=SHARP,
                         drawEndTaperShape=SPHERE), ends(squared, sphere, 40.0, 50.0), "length")
# Same Start and End is Sizes' alone: by length the end keeps its own shape.
radii_match(shaped_radii(taperKind=1, taperStartLength=40.0 * ps, taperEndLength=50.0 * ps, drawStartTaperShape=SHARP,
                         drawEndTaperShape=SPHERE, drawTaperSame=1), ends(squared, sphere, 40.0, 50.0), "length, same")
# Percentage: a fifth of the line at each end, both straight.
radii_match(shaped_radii(taperKind=2, taperStartShare=0.2, taperEndShare=0.2, drawStartTaperShape=LINEAR,
                         drawEndTaperShape=LINEAR, drawTaperSame=0), ends(lambda f: f, lambda f: f, 40.0, 40.0), "percentage")
# Fade Out: its own Shape (not the End Shape) from the line's width at the start to nothing where the fade is done
# (Sharp: thin early).
radii_match(shaped_radii(fadeOn=1, fadeLength=100.0 * ps, fadeShape=SHARP, drawStartTaperShape=SPHERE,
                         drawEndTaperShape=SPHERE, drawTaperSame=0),
            lambda d: 10.0 * squared(max(0.0, 1.0 - d / 100.0)), "fade")
# Fade Out with the tapers: each its own, multiplied (here a straight fade over 100 and a straight end over 50).
radii_match(shaped_radii(taperKind=1, taperEndLength=50.0 * ps, taperStartOn=0, drawEndTaperShape=LINEAR, fadeOn=1,
                         fadeLength=100.0 * ps, fadeShape=LINEAR, drawTaperSame=0),
            lambda d: 10.0 * max(0.0, 1.0 - d / 100.0) * min(1.0, (200.0 - d) / 50.0), "fade and taper")
# Taper switched off: no tapers, whatever the ends' own switches and lengths say.
radii_match(shaped_radii(taperKind=1, taperStartLength=40.0 * ps, taperEndLength=50.0 * ps, taperOn=0),
            lambda d: 10.0, "taper off")
tool("taperOn", 1)
tool("fadeOn", 0)

# --- Stamps under a pixel, Minimum Width; a squashed stamp at least a pixel thin ----------------------------------
def tiny(**extra):
    layer, ps = fresh(width_px=0.6, **extra)
    stroke([(0.0, 0.0), (40.0, 0.0)], ps)
    return stamps()[0][5]


t = tiny()
assert t["rx"] == 1.0 and close(t["cap"], 1.0, 1e-3) and close(t["amount"], 0.3, 1e-3), t
# Soft: drawn a pixel's radius round, the paint it lays (its amount) its share of a 2 pixel line: its own width but no
# less than Minimum Width; under it, its own. The opacity it builds up to as it is.
for width, amount in ((1.0, 0.5), (0.4, 0.3), (2.0, 1.0), (5.0, 1.0)):
    t = tiny(minWidthPx=width)
    assert t["rx"] == 1.0 and close(t["cap"], 1.0, 1e-3) and close(t["amount"], amount, 1e-3), (width, t)
t = tiny(antiAliasPx=0.0)
assert close(t["rx"], 0.3, 1e-3) and close(t["amount"], 1.0, 1e-3), ("a hard one as it is", t)
# Hard: no narrower than Minimum Width.
for width, rx in ((1.0, 0.5), (0.4, 0.3), (1.6, 0.8)):
    t = tiny(antiAliasPx=0.0, minWidthPx=width)
    assert close(t["rx"], rx, 1e-3) and close(t["amount"], 1.0, 1e-3), (width, t)
layer, ps = fresh(roundness=0.05)
stroke([(0.0, 0.0), (40.0, 0.0)], ps)
t = stamps()[0][5]
assert close(t["rx"], 10.0, 1e-3) and close(t["ry"], 1.0, 1e-3), ("kept a pixel thick", t)

# --- Wide spacing: stamps by the spacing only, not at every sample --------------------------------------------------
layer, ps = fresh(spacing=5.0)
stroke([(10.0 * i, 0.0) for i in range(21)], ps)
sparse = stamps()[0]
assert len(sparse) == 3, [t["x"] for t in sparse]

# --- Scattering: Count stamps a place, each pushed off by up to Scatter of its width ----------------------------------
# 4 pixel stamps (radius 2) pushed up to 250% of their width: anywhere in a disc of 10 pixels with Both Axes.
layer, ps = fresh(width_px=4.0, scatter=2.5, scatterBoth=1, count=5, sprayBias=0.0)
stroke([(0.0, 0.0), (100.0, 0.0)], ps)
s, _ = stamps()
assert len(s) % 5 == 0 and len(s) >= 5 * 40, len(s)
assert all(abs(t["y"]) <= 10.0 + 1e-3 for t in s)
assert all(close(t["rx"], 2.0, 1e-3) for t in s)
assert max(abs(t["y"]) for t in s) > 5.0, "spread out over the disc"
xs = [t["x"] for t in s]
assert any(abs(a - b) > 1.0 for a, b in zip(xs[0::5], xs[1::5])), "pushed along the line too"
# Without Both Axes, only across the line: each place's stamps share its x.
layer, ps = fresh(width_px=4.0, scatter=2.5, scatterBoth=0, count=5, sprayBias=0.0)
stroke([(0.0, 0.0), (100.0, 0.0)], ps)
s, _ = stamps()
assert len(s) % 5 == 0 and len(s) >= 5 * 40, len(s)
for k in range(0, len(s), 5):
    group = s[k:k + 5]
    assert all(close(t["x"], group[0]["x"], 1e-3) for t in group), group
assert all(abs(t["y"]) <= 10.0 + 1e-3 for t in s) and max(abs(t["y"]) for t in s) > 5.0
# Scatter's own dynamics move the push alone: pressed lightly (20%, its pressure from 0), the stamps stay their size
# and keep within 2 pixels of the line.
layer, ps = fresh(width_px=4.0, scatter=2.5, scatterBoth=1, count=5,
                  dynamics=json.dumps({"scatter": {"pressure": {"min": 0, "max": 1}}}))
stroke([(0.0, 0.0), (100.0, 0.0)], ps, pressure=lambda u: 0.2)
s, _ = stamps()
assert all(close(t["rx"], 2.0, 1e-3) for t in s), "the stamps keep their size"
assert all(abs(t["y"]) <= 2.0 + 1e-3 for t in s) and max(abs(t["y"]) for t in s) > 0.5, max(abs(t["y"]) for t in s)
# Count Jitter: fewer at some places than the same line without it.
layer, ps = fresh(width_px=4.0, scatter=2.5, scatterBoth=1, count=8, countJitter=0.0)
stroke([(0.0, 0.0), (100.0, 0.0)], ps)
every = len(stamps()[0])
assert every % 8 == 0, every
layer, ps = fresh(width_px=4.0, scatter=2.5, scatterBoth=1, count=8, countJitter=1.0)
stroke([(0.0, 0.0), (100.0, 0.0)], ps)
s, _ = stamps()
assert len(s) < every * 3 // 4, (len(s), every)
# Switched off, Scattering lays one stamp a place on the line.
layer, ps = fresh(width_px=4.0, scatter=2.5, scatterBoth=1, count=5, scattering=0)
stroke([(0.0, 0.0), (100.0, 0.0)], ps)
s, _ = stamps()
assert all(close(t["y"], 0.0, 1e-3) for t in s)
# Fixed Places: each place's stamps where the list puts them, in the push's reach (10 pixels), Count left aside.
layer, ps = fresh(width_px=4.0, scatter=2.5, scatterBoth=1, count=5, sprayFixed=1,
                  sprayPlaces="0.5,0;-0.5,0;0,0.5")
stroke([(0.0, 0.0), (100.0, 0.0)], ps)
s, _ = stamps()
assert len(s) % 3 == 0 and len(s) >= 3 * 40, len(s)
for a, b, c in zip(s[0::3], s[1::3], s[2::3]):
    assert close(a["x"] - b["x"], 10.0, 1e-3) and close(a["y"], 0.0, 1e-3) and close(c["y"], 5.0, 1e-3), (a, b, c)
    assert close(c["x"], (a["x"] + b["x"]) / 2.0, 1e-3), (a, b, c)

# --- Shape Dynamics' switch: Angle Jitter and Follow the Line's Direction only while it is on ------------------------
layer, ps = fresh(jitter=2.0, falloff=0, roundness=0.5)
stroke([(0.0, 0.0), (60.0, 30.0)], ps)
turned = [t["angle"] for t in stamps()[0]]
assert len(set(round(a, 3) for a in turned)) > 3, "turned at random"
layer, ps = fresh(jitter=2.0, falloff=0, roundness=0.5, align=1, shapeDynamics=0)
stroke([(0.0, 0.0), (60.0, 30.0)], ps)
s = stamps()[0]
assert s and all(close(t["angle"], 0.0, 1e-4) for t in s), [t["angle"] for t in s[:4]]

# --- Color Dynamics' Opacity Jitter: each stamp more see-through at random, by up to it --------------------------------
layer, ps = fresh(opacityJitter=0.5)
stroke([(0.0, 0.0), (100.0, 0.0)], ps)
caps = [t["cap"] for t in stamps()[0]]
assert all(0.5 - 1e-4 <= c <= 1.0 + 1e-4 for c in caps) and min(caps) < 0.8 and max(caps) > 0.9, (min(caps), max(caps))
layer, ps = fresh(opacityJitter=0.5, colorDynamics=0)
stroke([(0.0, 0.0), (100.0, 0.0)], ps)
assert all(close(t["cap"], 1.0) for t in stamps()[0]), "off with Color Dynamics"

# --- Ribbon: a picture tip laid along the line as one band, a slice every 4 pixels -----------------------------------
SLICED = ("x", "y", "rx", "ry", "angle", "cap", "amount", "r", "g", "b", "depth", "image", "flips", "slice0", "slice1",
          "axis")


def slices():
    got, _ = _oanim.raster_traced_stamps()
    return [dict(zip(SLICED, t)) for t in got]


layer, ps = fresh(name="Graphite Pencil", ribbon=1, scatter=0)
stroke([(0.0, 0.0), (100.0, 0.0)], ps)
s = slices()
assert s and all(t["axis"] == 1 for t in s), ("the picture's height along the line", s[:2])
# The picture is the stamp's size (20 pixels) along: five slices of 4 pixels each, end to end, then the next picture.
for a, b in zip(s, s[1:]):
    assert close(b["slice0"], 0.0 if a["slice1"] >= 1.0 - 1e-5 else a["slice1"], 1e-5), (a, b)
    assert close(b["x"] - a["x"], 4.0, 1e-3) and close(a["ry"], 2.0, 1e-3) and close(a["rx"], 10.0, 1e-3), (a, b)
assert close(s[0]["slice0"], 0.0) and close(s[0]["slice1"], 0.2, 1e-4), s[0]
assert 23 <= len(s) <= 26, len(s)
# Painted unbroken along the middle of the line, where stamps 4 pixels apart would leave it as the picture is.
filled = [pixel(layer, ps, x, 0.0)[3] for x in range(5, 95)]
assert min(filled) >= 0.0 and sum(1 for a in filled if a > 0.0) > 60, filled
# The tip turned a right angle: the picture's width runs along it instead.
layer, ps = fresh(name="Graphite Pencil", ribbon=1, scatter=0, tipAngle=math.pi / 2)
stroke([(0.0, 0.0), (100.0, 0.0)], ps)
assert all(t["axis"] == 0 for t in slices())
# The Round tip, or Ribbon off: stamps as ever.
layer, ps = fresh(name="Round (built-in)", ribbon=1, scatter=0)
stroke([(0.0, 0.0), (100.0, 0.0)], ps)
assert all(t["axis"] == -1 for t in slices())


def pictures(s):
    """The slices grouped by the picture they are from: each picture's slices run from 0 to 1."""
    out = []
    for t in s:
        if close(t["slice0"], 0.0, 1e-5):
            out.append([])
        out[-1].append(t)
    return out


# A picture twice as wide as it is tall keeps its shape: the stamp's size (20 pixels) across, 10 along.
wide_lib = pathlib.Path(tempfile.mkdtemp(prefix="oanim_ribbon_"))
(wide_lib / "Brush Shapes").mkdir()
wide_rows = b"".join(b"\0" + bytes(0 for x in range(64)) for y in range(32))
wide_chunk = lambda kind, data: struct.pack(">I", len(data)) + kind + data + struct.pack(">I", zlib.crc32(kind + data))
(wide_lib / "Brush Shapes" / "Wide.png").write_bytes(
    b"\x89PNG\r\n\x1a\n" + wide_chunk(b"IHDR", struct.pack(">IIBBBBB", 64, 32, 8, 0, 0, 0, 0)) +
    wide_chunk(b"IDAT", zlib.compress(wide_rows)) + wide_chunk(b"IEND", b""))
# A long strip, as a ribbon's picture often is: black down its middle, empty either side.
strip_rows = b"".join(b"\0" + bytes(0 if 4 <= x < 12 else 255 for x in range(16)) for y in range(1024))
(wide_lib / "Brush Shapes" / "Strip.png").write_bytes(
    b"\x89PNG\r\n\x1a\n" + wide_chunk(b"IHDR", struct.pack(">IIBBBBB", 16, 1024, 8, 0, 0, 0, 0)) +
    wide_chunk(b"IDAT", zlib.compress(strip_rows)) + wide_chunk(b"IEND", b""))
# Inked along its first half only (64 tall, 16 across): a ribbon of it is ink then paper, a picture's length each.
half_rows = b"".join(b"\0" + bytes((0 if y < 32 else 255) for x in range(16)) for y in range(64))
(wide_lib / "Brush Shapes" / "Half.png").write_bytes(
    b"\x89PNG\r\n\x1a\n" + wide_chunk(b"IHDR", struct.pack(">IIBBBBB", 16, 64, 8, 0, 0, 0, 0)) +
    wide_chunk(b"IDAT", zlib.compress(half_rows)) + wide_chunk(b"IEND", b""))
assert ops.preferences.asset_library_set(directory=str(wide_lib)) == {"FINISHED"}
# Loaded by its pixels, not its longest side: a 16 by 1024 strip keeps all 16 across (not squeezed to 4 by 256).
sw, sh, _ = _oanim.brush_tip_coverage("Strip", 0)
assert (sw, sh) == (16, 1024), (sw, sh)
# Laid as a ribbon 2 pixels across, the line is the strip's middle half of that, steady all along: no row stands out.
layer, ps = fresh(width_px=8.0, name="Strip", ribbon=1, scatter=0, tipAngle=0.0, antiAliasPx=1.5)
stroke([(0.3, 0.0), (0.3 + 0.02 * 40, -160.0)], ps)
across = [sum(pixel(layer, ps, x, -y)[3] for x in range(-6, 7)) for y in range(30, 130)]
assert all(abs(a - 4.0) < 0.35 for a in across), across
# Thinner, 8 of the picture's pixels to each layer pixel, drifting a pixel sideways: four taps a pixel, each the picture
# pixel it falls in (its coverage comes in quarters), so the line keeps its weight as it drifts.
layer, ps = fresh(width_px=2.0, name="Strip", ribbon=1, scatter=0, tipAngle=0.0, antiAliasPx=1.5)
stroke([(0.3, 0.0), (1.3, -160.0)], ps)
seen = [[pixel(layer, ps, x, -y)[3] for x in range(-3, 5)] for y in range(30, 130)]
# (A row with a side of it right on a tap comes a quarter wider.)
sums = [sum(row) for row in seen]
assert all(-0.01 < s - 1.0 < 0.26 for s in sums) and sum(sums) / len(sums) < 1.03, [round(s, 3) for s in sums]
assert all(min(abs(a - k / 4.0) for k in range(5)) < 0.01 for row in seen for a in row), seen
assert sum(1 for row in seen for a in row if 0.1 < a < 0.9) > 50
layer, ps = fresh(name="Wide", ribbon=1, scatter=0, tipAngle=0.0)
stroke([(0.0, 0.0), (100.0, 0.0)], ps)
s = slices()
assert s and all(t["axis"] == 1 for t in s), s[:2]
assert close(s[0]["slice1"], 0.4, 1e-4) and close(s[1]["slice1"], 0.8, 1e-4), (s[0], s[1])
assert 9 <= len(pictures(s)) <= 11, len(pictures(s))
# Each slice as long along the line as its share of the picture (10 pixels): the last of each picture shortened to 2.
assert all(close(2.0 * t["ry"], (t["slice1"] - t["slice0"]) * 10.0, 1e-3) for t in s), [(t["ry"], t["slice1"]) for t in s[:4]]
assert all(close(b["x"] - a["x"], a["ry"] + b["ry"], 1e-3) for a, b in zip(s, s[1:])), [t["x"] for t in s[:5]]
# Roundness above 100% widens the band, and each picture along with it: twice as wide, its slices the same share.
layer, ps = fresh(name="Wide", ribbon=1, scatter=0, tipAngle=0.0, roundness=2.0)
stroke([(0.0, 0.0), (100.0, 0.0)], ps)
s = slices()
assert close(s[0]["slice1"], 0.4, 1e-4) and close(s[0]["rx"], 20.0, 1e-3), s[0]
assert 9 <= len(pictures(s)) <= 11, len(pictures(s))
# A random size drawn anew every 4 pixels along, the band's sides running straight from one to the next.
layer, ps = fresh(name="Wide", ribbon=1, scatter=0, tipAngle=0.0,
                  dynamics=json.dumps({"size": {"random": {"min": 0.2, "max": 1}}}))
stroke([(0.0, 0.0), (200.0, 0.0)], ps)
groups = pictures(slices())
assert len({round(t["rx"], 3) for g in groups for t in g}) > 20, [[t["rx"] for t in g] for g in groups]
assert all(2.0 - 1e-3 <= t["rx"] <= 10.0 + 1e-3 for g in groups for t in g), [[t["rx"] for t in g] for g in groups]
# Each slice paints its own stretch of the picture: a picture inked along its first half lays ink, then paper, each
# half a picture long (4 times the line's width along, 80 pixels), not a little of both in every slice.
layer, ps = fresh(name="Half", ribbon=1, scatter=0, tipAngle=0.0)
stroke([(0.0, 0.0), (240.0, 0.0)], ps)
inked = [pixel(layer, ps, x, 0.0)[3] > 0.5 for x in range(4, 236)]
runs = [1]
for a, b in zip(inked, inked[1:]):
    runs[-1:] = [runs[-1] + 1] if a == b else [runs[-1], 1]
assert any(inked) and not all(inked) and len(runs) <= 8 and max(runs) >= 30, runs

# --- Colour: the sub colour mixed in, colour changes per stamp or once per line ------------------------------------
layer, ps = fresh(subColor=0.5)
stroke([(0.0, 0.0), (50.0, 0.0)], ps)
s, _ = stamps()
assert all(close(t["r"], 1.0) and close(t["g"], 0.5) and close(t["b"], 0.5) for t in s), s[0]
layer, ps = fresh(color=(1.0, 0.2, 0.2, 1.0), hueDrift=0.2, colorDynamics=1,
                  dynamics=json.dumps({"hue": {"random": {"min": 0, "max": 1}}}))
stroke([(0.0, 0.0), (50.0, 0.0)], ps)
s, _ = stamps()
assert len({(round(t["r"], 3), round(t["g"], 3), round(t["b"], 3)) for t in s}) > 5, "each stamp its own"
tool("colorPerLine", 1)
stroke([(0.0, 20.0), (50.0, 20.0)], ps)
s, _ = stamps()
assert len({(round(t["r"], 4), round(t["g"], 4), round(t["b"], 4)) for t in s}) == 1, "once for the line"
# Layer Color's strength at random is one number for the line too, its pressure still each stamp's.
half = dict(color=(1.0, 0.2, 0.2, 1.0), colorDynamics=1, layerColorOn=1, layerColorR=0.0, layerColorG=0.0,
            layerColorB=1.0, layerColorStrength=1.0,
            dynamics=json.dumps({"subColor": {"random": {"min": 0.0, "max": 1.0}}}))
lines = []
for per_line in (0, 1):
    layer, ps = fresh(colorPerLine=per_line, **half)
    lines.append([])
    for y in (0.0, 20.0, 40.0):
        stroke([(0.0, y), (50.0, y)], ps)
        s, _ = stamps()
        lines[-1].append({round(t["r"], 4) for t in s})
assert all(len(c) > 5 for c in lines[0]), "each stamp its own share"
assert all(len(c) == 1 for c in lines[1]) and len(set.union(*lines[1])) == 3, ("once for the line", lines[1])
tool("layerColorOn", 0)
# A value change reaching both ways from black (its share drawn from -1 to 0.5 of 0.2): some stamps lighten, none by
# more than the Shift, and every one stays a grey, in range.
layer, ps = fresh(color=(0.0, 0.0, 0.0, 1.0), valDrift=0.2, colorDynamics=1, subColor=0.0,
                  colorPerLine=0,
                  dynamics=json.dumps({"value": {"random": {"min": -1.0, "max": 0.5}}}))
stroke([(0.0, 0.0), (400.0, 0.0)], ps)
s, _ = stamps()
assert len(s) > 100 and any(t["r"] > 0.0 for t in s), len(s)
assert all(0.0 <= t["r"] <= 0.2 + 1e-4 and t["r"] == t["g"] == t["b"] for t in s), max(t["r"] for t in s)
# A hue change either way (Random -100% to 100% of a 20% Shift: up to a tenth of a turn) moves only the hue, within
# its range, and a stroke painted again (live, sample by sample) has the same colours.
def hsv(t):
    return colorsys.rgb_to_hsv(t["r"], t["g"], t["b"])


hue_settings = dict(color=(1.0, 0.2, 0.2, 1.0), hueDrift=0.2, colorDynamics=1, subColor=0.0, colorPerLine=0,
                    dynamics=json.dumps({"hue": {"random": {"min": -1.0, "max": 1.0}}}))
layer, ps = fresh(**hue_settings)
stroke([(0.0, 0.0), (200.0, 0.0)], ps)
s, _ = stamps()
turns = [((hsv(t)[0] + 0.5) % 1.0) - 0.5 for t in s]
assert min(turns) < -0.02 and max(turns) > 0.02, (min(turns), max(turns))
assert all(abs(h) <= 0.1 + 1e-3 for h in turns), max(abs(h) for h in turns)
assert all(close(hsv(t)[1], 0.8, 1e-3) and close(hsv(t)[2], 1.0, 1e-3) for t in s), s[0]
at_once = [(t["r"], t["g"], t["b"]) for t in s]
layer, ps = fresh(**hue_settings)
stroke([(0.0, 0.0), (200.0, 0.0)], ps, live=True)
s, _ = stamps()
assert [(t["r"], t["g"], t["b"]) for t in s] == at_once, "a redraw changes the colours alike"
# Off with Color's switch, and never while erasing.
layer, ps = fresh(**dict(hue_settings, colorDynamics=0))
stroke([(0.0, 0.0), (200.0, 0.0)], ps)
s, _ = stamps()
assert all(close(t["r"], 1.0) and close(t["g"], 0.2) and close(t["b"], 0.2) for t in s), s[0]
# A saturation change on a grey keeps its brightness.
layer, ps = fresh(color=(0.5, 0.5, 0.5, 1.0), satDrift=0.5, valDrift=0.0, colorDynamics=1, subColor=0.0,
                  colorPerLine=0,
                  dynamics=json.dumps({"saturation": {"random": {"min": 0.5, "max": 1.0}}}))
stroke([(0.0, 0.0), (50.0, 0.0)], ps)
s, _ = stamps()
assert all(close(max(t["r"], t["g"], t["b"]), 0.5) for t in s), s[0]

# --- One undo step a stroke -------------------------------------------------------------------------------------------
layer, ps = fresh()
stroke([(0.0, 0.0), (100.0, 0.0)], ps)
assert layer.raster_tiles
ops.ed.undo()
assert layer.raster_tiles == []

print("test_raster_traced: OK")
