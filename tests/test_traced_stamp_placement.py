"""Where the Traced engine's stamps go, their size and flow, and its random numbers (gpu/raster_traced.cc's make_stamp,
scattered_place, stamp_step and amount_spread; the stream TracedStream in gpu/raster_paint.hh; Spray's Bias,
brush_spray_share in gpu/brush_dynamics.hh): stamps evenly spaced by their size, never closer than a least step; Flow
by Spacing keeping a line as strong at any spacing; lines under a pixel faint, visible and smooth, Minimum Width
holding them up; the same line drawn the same twice; a jitter switched on leaving the others' numbers as they were;
stamps turned by any angle; Spray's Bias even over the circle's area at 0, toward the middle above it and the rim
below; a spray continuous on a thin line.

Run with:  OpenAnimate --background --python tests/test_traced_stamp_placement.py
"""

import json
import math

import oanim
from oanim import _oanim

wm, ops = oanim.wm, oanim.ops

FIELDS = ("x", "y", "rx", "ry", "angle", "cap", "amount", "r", "g", "b", "depth", "image", "flips")


def close(a, b, tolerance=1e-4):
    return abs(a - b) < tolerance


def tool(setting, value):
    assert ops.brush.setting_set(setting=setting, value=str(value), target="TOOL") == {"FINISHED"}, (setting, value)


def fresh(width_px=20.0, color=(0.0, 0.0, 0.0, 1.0), **settings):
    ops.wm.read_homefile(confirmed="1")
    oanim.data.document.frame_current = 0
    assert ops.layer.new_raster() == {"FINISHED"}
    ops.draw.preset_load(name="Ink")
    tool("stabilizeWindow", 0)
    layer = oanim.data.layers.active
    ps = layer.raster_info["pixel_size"]
    wm.set_draw(line_width=width_px * ps, line_color=color)
    base = {"dynamics": "{}", "spacing": 0.1, "falloff": 0, "antiAliasPx": 1.6, "flow": 1.0, "jitter": 0.0,
            "roundness": 1.0, "rendering": 2, "blend": 0, "minWidthPx": 0.0, "taperOn": 0, "fadeOn": 0,
            "ribbon": 0, "givenSize": 1.0, "flowBySpacing": 0, "spacingThin": 0, "scattering": 1, "scatterMode": 0,
            "scatter": 0.0, "count": 1, "countJitter": 0.0, "sprayFixed": 0, "sprayBias": 0.0, "shapeDynamics": 1,
            "align": 0, "colorDynamics": 1, "opacityJitter": 0.0, "tipAngle": 0.0}
    base.update(settings)
    for k, v in base.items():
        tool(k, v)
    return layer, ps


def stroke(points, ps, pressure=lambda u: 1.0, seconds=0.5):
    rows = ["%r,%r,%r,%r" % (x * ps, y * ps, pressure(i / max(len(points) - 1, 1)), seconds * i / max(len(points) - 1, 1))
            for i, (x, y) in enumerate(points)]
    assert ops.draw.stroke(samples=";".join(rows), pixel=ps) == {"FINISHED"}
    got, seed = _oanim.raster_traced_stamps()
    return [dict(zip(FIELDS, s)) for s in got], seed


def alpha(layer, ps, x, y):
    return layer.raster_pixel((math.floor(x) + 0.5) * ps, (math.floor(y) + 0.5) * ps)[3]


def ink(layer, ps, x, y0, reach=8):
    """The line's ink across column x: its alpha summed over the rows about y0."""
    return sum(alpha(layer, ps, x, y0 + dy) for dy in range(-reach, reach + 1))


LINE = [(0.0, 0.5), (200.0, 0.5)]

# --- Even spacing: a share of each stamp's diameter -----------------------------------------------------------------
for spacing in (0.05, 0.25, 1.0, 2.0):
    layer, ps = fresh(spacing=spacing)
    s, _ = stroke(LINE, ps)
    steps = [b["x"] - a["x"] for a, b in zip(s, s[1:])]
    assert all(close(d, 20.0 * spacing, 1e-3) for d in steps), (spacing, steps[:5])
# Each step from the stamp just laid: a line widening by pressure spaces its stamps further apart as it goes.
layer, ps = fresh(spacing=0.25, dynamics=json.dumps({"size": {"pressure": {"min": 0.25, "max": 1.0}}}))
s, _ = stroke([(4.0 * i, 0.5) for i in range(51)], ps, pressure=lambda u: u)
for a, b in zip(s, s[1:]):
    if a["rx"] >= 1.0:
        assert close(b["x"] - a["x"], 2.0 * a["rx"] * 0.25, 2e-3), (a["x"], b["x"], a["rx"])
steps = [b["x"] - a["x"] for a, b in zip(s[5:], s[6:]) if b["x"] < 190.0]
assert all(b >= a - 1e-4 for a, b in zip(steps, steps[1:])), "further apart as it widens"
# Never closer than a least step: a tiny stamp at 1% doesn't lay a stamp every hundredth of a pixel.
layer, ps = fresh(width_px=0.4, spacing=0.01)
s, _ = stroke(LINE, ps)
steps = [b["x"] - a["x"] for a, b in zip(s, s[1:])]
assert 200 <= len(s) <= 1000 and min(steps) > 0.2 - 1e-4, (len(s), min(steps))
# A big stamp at 1% keeps a whole pixel between stamps (four pixels wide or more), and one between keeps a least step
# grown part way: 2.5 pixels wide, 0.625.
layer, ps = fresh(width_px=40.0, spacing=0.01)
s, _ = stroke([(0.0, 0.5), (40.0, 0.5)], ps)
assert all(close(b["x"] - a["x"], 1.0, 1e-3) for a, b in zip(s, s[1:])), [b["x"] - a["x"] for a, b in zip(s, s[1:4])]
layer, ps = fresh(width_px=2.5, spacing=0.01)
s, _ = stroke([(0.0, 0.5), (40.0, 0.5)], ps)
assert all(close(b["x"] - a["x"], 0.625, 1e-3) for a, b in zip(s, s[1:])), [b["x"] - a["x"] for a, b in zip(s, s[1:4])]
# Squashed thin, it spaces closer with spacingThin: a quarter thick, a quarter the step.
layer, ps = fresh(spacing=0.5, roundness=0.25, spacingThin=1)
s, _ = stroke(LINE, ps)
assert all(close(b["x"] - a["x"], 2.5, 1e-3) for a, b in zip(s, s[1:])), [b["x"] - a["x"] for a, b in zip(s, s[1:4])]
layer, ps = fresh(spacing=0.5, roundness=0.25, spacingThin=0)
s, _ = stroke(LINE, ps)
assert all(close(b["x"] - a["x"], 10.0, 1e-3) for a, b in zip(s, s[1:]))
# The brush's given size: spacing goes by it, not by the size it is drawn at.
layer, ps = fresh(spacing=0.5, givenSize=0.5)
s, _ = stroke(LINE, ps)
assert all(close(t["rx"], 10.0, 1e-3) for t in s) and all(close(b["x"] - a["x"], 5.0, 1e-3) for a, b in zip(s, s[1:]))


# --- Flow by Spacing: about as strong a line whatever the spacing ---------------------------------------------------
# Each stamp lays the flow times its step over a third of its diameter, so the paint over a pixel comes to about three
# times the flow whatever the spacing, and the line builds to about 1 - e^(-3 flow).
def middle(spacing, by_spacing, flow=0.4):
    layer, ps = fresh(spacing=spacing, flow=flow, flowBySpacing=int(by_spacing))
    stroke(LINE, ps)
    return sum(alpha(layer, ps, x, 0.5) for x in range(60, 140)) / 80.0


held = [middle(sp, True) for sp in (0.02, 0.05, 0.1, 0.25)]
assert max(held) - min(held) < 0.07 and all(abs(a - (1.0 - math.exp(-3.0 * 0.4))) < 0.07 for a in held), held
free = [middle(sp, False, flow=0.15) for sp in (0.05, 0.25)]
assert free[0] > free[1] + 0.2, ("without it, closer stamps build up darker", free)
# Spaced apart, nothing is spread: a stamp keeps its flow where stamps don't overlap.
layer, ps = fresh(spacing=1.5, flow=0.4, flowBySpacing=1)
s, _ = stroke(LINE, ps)
assert all(close(t["amount"], 0.4, 1e-4) for t in s), s[0]
# A squashed one lays more, by its thickness, no more than all of it: the reference's lone stamps at a flow of a quarter,
# 0.6 to 4 diameters apart, are 0.25, 0.33 and 0.5 at a thickness of 1, 0.75 and 0.5.
for spacing in (0.6, 1.5, 4.0):
    for roundness, flow, amount in ((1.0, 0.25, 0.25), (0.75, 0.25, 1.0 / 3.0), (0.5, 0.25, 0.5), (0.5, 0.8, 1.0)):
        layer, ps = fresh(spacing=spacing, flow=flow, flowBySpacing=1, roundness=roundness)
        s, _ = stroke(LINE, ps)
        assert s and all(close(t["amount"], amount, 1e-3) for t in s), (spacing, roundness, flow, s[0]["amount"])
# Only for the spacing asked for: on a 2 pixel line, squashed stamps set close but kept apart by the least step lay the
# flow at the most, not more.
layer, ps = fresh(width_px=2.0, spacing=0.04, flow=0.85, flowBySpacing=1, roundness=0.45, edgeInside=1)
s, _ = stroke(LINE, ps)
assert s and all(close(t["amount"], 0.85, 1e-3) for t in s), s[0]["amount"]
tool("edgeInside", 0)
# Without it, its own flow.
layer, ps = fresh(spacing=1.5, flow=0.25, flowBySpacing=0, roundness=0.5)
s, _ = stroke(LINE, ps)
assert all(close(t["amount"], 0.25, 1e-3) for t in s), s[0]["amount"]


# --- Lines under a pixel: faint, visible, smooth ----------------------------------------------------------------------
def thin_line(width, **extra):
    """A line `width` pixels wide, rising a pixel over its length (so it crosses the rows), and its ink by column. Its
    flow is low, so even a 2 pixel line's stamps don't build up to solid where they overlap and its ink stays in
    proportion to its width."""
    layer, ps = fresh(width_px=width, flow=0.05, **extra)
    stroke([(0.0, 0.3), (200.0, 1.3)], ps)
    return [ink(layer, ps, x + 0.5, 0.5) for x in range(20, 180)]


wide = thin_line(2.0)
for width in (0.25, 0.5, 1.0):
    got = thin_line(width)
    mean = sum(got) / len(got)
    assert min(got) > 0.0, ("visible all along", width)
    assert (max(got) - min(got)) / mean < 0.15, ("smooth as it crosses the rows", width, min(got), max(got))
    # Each stamp fainter by its width. The 2 pixel line's stamps keep its least step, half a pixel (stamp_step_least),
    # where these keep a quarter: it lays half as many, so the share is the width over 2, times 2.
    share = mean / (sum(wide) / len(wide))
    want = width / 2.0 * (0.5 / 0.25)
    assert abs(share - want) < 0.12 * want + 0.02, ("fainter by its width", width, share, want)
# Minimum Width: no fainter than a line that wide, and 2 px keeps it at the full strength of a 2 pixel line.
ones = thin_line(1.0)
held = thin_line(0.3, minWidthPx=1.0)
assert abs(sum(held) / sum(ones) - 1.0) < 0.05, sum(held) / sum(ones)
full = thin_line(0.3, minWidthPx=2.0)
assert abs(sum(full) / sum(wide) - 1.0) < 0.05, sum(full) / sum(wide)
# Hard edges: a stamp under a pixel as it is, no narrower than Minimum Width.
layer, ps = fresh(width_px=0.6, antiAliasPx=0.0)
s, _ = stroke(LINE, ps)
assert all(close(t["rx"], 0.3, 1e-3) and close(t["amount"], 1.0) for t in s)
layer, ps = fresh(width_px=0.6, antiAliasPx=0.0, minWidthPx=1.4)
s, _ = stroke(LINE, ps)
assert all(close(t["rx"], 0.7, 1e-3) for t in s)
# Squashed thinner than a pixel, a stamp is kept about a pixel thick.
layer, ps = fresh(roundness=0.02)
s, _ = stroke(LINE, ps)
assert all(close(t["rx"], 10.0, 1e-3) and 0.5 - 1e-4 <= t["ry"] <= 1.0 for t in s), s[0]
assert all(alpha(layer, ps, x, 0.5) > 0.5 for x in range(20, 180)), "a solid hairline"

# --- The random numbers: the same line draws the same twice --------------------------------------------------------
JITTERY = dict(jitter=1.5, opacityJitter=0.5, hueDrift=0.3, scatter=1.0, scatterBoth=1, count=3, countJitter=0.5,
               dynamics=json.dumps({"size": {"random": {"min": 0.3, "max": 1.0}},
                                    "hue": {"random": {"min": 0.0, "max": 1.0}}}))
first, seed_a = stroke(LINE, fresh(**JITTERY)[1])
again, seed_b = stroke(LINE, fresh(**JITTERY)[1])
assert seed_a == seed_b and first == again and len(first) > 100, "the same line, the same stamps"
assert len({round(t["rx"], 4) for t in first}) > 20 and len({round(t["angle"], 4) for t in first}) > 20
# A second line on the layer is a stream of its own.
layer, ps = fresh(**JITTERY)
stroke(LINE, ps)
other, seed_c = stroke(LINE, ps)
assert seed_c != seed_a and [t["rx"] for t in other] != [t["rx"] for t in first]


# --- A jitter at 0 leaves the others' numbers as they were ---------------------------------------------------------
def numbers(**settings):
    s, _ = stroke(LINE, fresh(**settings)[1])
    return s


size_only = numbers(dynamics=json.dumps({"size": {"random": {"min": 0.3, "max": 1.0}}}))
with_more = numbers(dynamics=json.dumps({"size": {"random": {"min": 0.3, "max": 1.0}},
                                         "flow": {"random": {"min": 0.2, "max": 1.0}}}),
                    jitter=2.0, opacityJitter=0.6, flipXMode=2, colorPerLine=1, hueDrift=0.4)
assert [t["rx"] for t in size_only] == [t["rx"] for t in with_more], "the sizes as they were"
assert len({round(t["angle"], 4) for t in with_more}) > 20 and len({round(t["cap"], 4) for t in with_more}) > 20
turned = numbers(jitter=2.0)
turned_more = numbers(jitter=2.0, opacityJitter=0.6, dynamics=json.dumps({"thickness": {"random": {"min": 0.2,
                                                                                                    "max": 1.0}}}))
assert [t["angle"] for t in turned] == [t["angle"] for t in turned_more], "the turns as they were"
# Scattered: Count Jitter on leaves the stamps that are laid where they were.
every = numbers(scatter=2.0, scatterBoth=1, count=6)
fewer = numbers(scatter=2.0, scatterBoth=1, count=6, countJitter=0.8)
places = {(round(t["x"], 4), round(t["y"], 4)) for t in every}
assert len(fewer) < len(every) and all((round(t["x"], 4), round(t["y"], 4)) in places for t in fewer)

# --- Stamps turn by any angle, not by whole degrees ------------------------------------------------------------------
angles = [math.degrees(t["angle"]) for t in turned]
assert all(-57.3 - 1e-3 <= a <= 57.3 + 1e-3 for a in angles), "evenly either way, up to half the jitter"
assert sum(1 for a in angles if abs(a - round(a)) > 0.05) > len(angles) // 2, "not rounded to degrees"


# --- Spray's Bias: even over the circle's area at 0, toward the middle above it, the rim below -------------------------
def shares(bias):
    """One place's 1000 particles (a dot) in a circle of radius 40: each one's distance out, as a share of it."""
    layer, ps = fresh(width_px=80.0, spacing=5.0, scatterMode=1, particleUnit=0, count=1000, sprayBias=bias)
    tool("particleSize", 1.0 * ps)
    s, _ = stroke([(100.0, 0.5), (100.5, 0.5)], ps)
    assert len(s) == 1000, len(s)
    return [math.hypot(t["x"] - 100.0, t["y"] - 0.5) / 40.0 for t in s]


even = shares(0.0)
assert max(even) <= 1.0 + 1e-4
for x in (0.25, 0.5, 0.75):
    inside = sum(1 for d in even if d < x) / len(even)
    assert abs(inside - x * x) < 0.045, ("even over the area", x, inside)
middle_heavy, rim_heavy = shares(1.0), shares(-1.0)
assert sum(middle_heavy) / 1000 < 0.4 and sum(1 for d in middle_heavy if d < 0.5) > 600, sum(middle_heavy) / 1000
assert all(d > 0.99 for d in rim_heavy), "as far out as they go"
half_in, half_out = shares(0.5), shares(-0.5)
assert sum(middle_heavy) < sum(half_in) < sum(even) < sum(half_out) < sum(rim_heavy)

# --- Spray stays continuous on a thin line ----------------------------------------------------------------------------
# Pressed lightly the circle shrinks to a fifth of a pixel, under its 3 pixel particles: the places are spaced by the
# particles, so they still touch all along.
layer, ps = fresh(width_px=20.0, spacing=0.5, scatterMode=1, particleUnit=0, particleSize=3.0 * ps, count=2,
                  dynamics=json.dumps({"size": {"pressure": {"min": 0.01, "max": 1.0}}}))
s, _ = stroke([(2.0 * i, 0.5) for i in range(101)], ps, pressure=lambda u: 0.0, seconds=0.1)
xs = sorted(t["x"] for t in s)
assert len(s) > 100 and max(b - a for a, b in zip(xs, xs[1:])) < 3.0, max(b - a for a, b in zip(xs, xs[1:]))
assert all(alpha(layer, ps, x, 0.5) > 0.3 for x in range(10, 190)), "no gaps along it"
# Pressed fully the circle (20 px) is wider than a particle, and the places still go by the particles: a Spacing of
# their width, so particles twice as wide come half as often (the reference's spray ladders).
layer, ps = fresh(width_px=20.0, spacing=0.5, scatterMode=1, particleUnit=0, particleSize=3.0 * ps, count=1)
a, _ = stroke(LINE, ps)
layer, ps = fresh(width_px=20.0, spacing=0.5, scatterMode=1, particleUnit=0, particleSize=6.0 * ps, count=1)
b, _ = stroke(LINE, ps)
assert 130 <= len(a) <= 137 and 64 <= len(b) <= 69, (len(a), len(b))

print("test_traced_stamp_placement: all passed")
