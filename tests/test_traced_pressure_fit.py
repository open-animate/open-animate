# The Traced engine's pressure and flow rules: the last stamp where the pen lifts, stamps under a pixel, the thinnest a
# squashed stamp is laid, Flow by Spacing, the Speed input, and a wet brush's own paint on an empty layer. Each line is
# drawn on a raster layer through the stroke operator and its stamps read back (_oanim.raster_traced_stamps).
#
# Run: OpenAnimate.exe --background --python tests/test_traced_pressure_fit.py
import json

import oanim
from oanim import _oanim

wm, ops = oanim.wm, oanim.ops

FIELDS = ("x", "y", "rx", "ry", "angle", "cap", "amount", "r", "g", "b", "depth", "image", "flips")


def close(a, b, tolerance=1e-4):
    return abs(a - b) < tolerance


def tool(setting, value):
    assert ops.brush.setting_set(setting=setting, value=str(value), target="TOOL") == {"FINISHED"}, (setting, value)


def fresh(width_px=20.0, **settings):
    ops.wm.read_homefile(confirmed="1")
    oanim.data.document.frame_current = 0
    assert ops.layer.new_raster() == {"FINISHED"}
    ops.draw.preset_load(name="Ink")
    tool("stabilizeWindow", 0)
    layer = oanim.data.layers.active
    ps = layer.raster_info["pixel_size"]
    wm.set_draw(line_width=width_px * ps, line_color=(0.0, 0.0, 0.0, 1.0))
    base = {"dynamics": "{}", "spacing": 0.1, "falloff": 0, "antiAliasPx": 1.6, "flow": 1.0, "jitter": 0.0,
            "roundness": 1.0, "rendering": 2, "blend": 0, "minWidthPx": 0.0, "taperOn": 0, "fadeOn": 0,
            "ribbon": 0, "givenSize": 1.0, "flowBySpacing": 0, "spacingThin": 0, "scattering": 1, "scatterMode": 0,
            "scatter": 0.0, "count": 1, "countJitter": 0.0, "sprayFixed": 0, "sprayBias": 0.0, "shapeDynamics": 1,
            "align": 0, "colorDynamics": 1, "opacityJitter": 0.0, "tipAngle": 0.0, "wetPaint": 0}
    base.update(settings)
    for k, v in base.items():
        tool(k, v)
    return layer, ps


def stroke(points, ps, pressure=1.0, step_s=0.01):
    """A line through `points` (pixels), a sample every `step_s` seconds, all at `pressure` (under 1: a pen's) or each
    at pressure(i)."""
    at = pressure if callable(pressure) else (lambda i: pressure)
    rows = ["%r,%r,%r,%r" % (x * ps, y * ps, at(i), step_s * i) for i, (x, y) in enumerate(points)]
    assert ops.draw.stroke(samples=";".join(rows), pixel=ps) == {"FINISHED"}
    got, _ = _oanim.raster_traced_stamps()
    return [dict(zip(FIELDS, s)) for s in got]


def straight(x0, x1, step, y=50.5):
    n = int(round((x1 - x0) / step))
    return [(x0 + step * i, y) for i in range(n + 1)]


def dynamics(**channels):
    return json.dumps({name: {inp: {"min": lo, "max": 1.0}} for name, (inp, lo) in channels.items()})


# --- The lift: half the flow, or down to nothing along the curve where the size follows the pressure ------------------
layer, ps = fresh(spacing=0.05, dynamics=dynamics(flow=("pressure", 0.0)))
s = stroke(straight(20.0, 120.0, 5.0), ps, pressure=0.7)
# The stabilizer's last place before the lift is the midpoint of the last two samples, 117.5.
assert all(close(t["amount"], 0.7, 2e-3) for t in s if t["x"] < 117.5 - 1e-3)
assert close(s[-1]["amount"], 0.35, 2e-3), s[-1]["amount"]
assert close(s[-1]["x"], 120.0, 1e-3) and all(close(t["rx"], 10.0, 1e-3) for t in s)
# A mouse (full pressure, not the hand's) keeps its pressure to the end.
layer, ps = fresh(spacing=0.05, dynamics=dynamics(flow=("pressure", 0.0)))
s = stroke(straight(20.0, 120.0, 5.0), ps, pressure=1.0)
assert all(close(t["amount"], 1.0, 1e-4) for t in s), s[-1]["amount"]

layer, ps = fresh(width_px=40.0, spacing=0.005, dynamics=dynamics(size=("pressure", 0.25)))
# Samples 40 pixels apart: the last piece runs from the last two samples' middle, 20 pixels, so the wide stamp's
# whole-pixel steps (stamp_step_least) land a twentieth of it apart.
s = stroke(straight(20.0, 180.0, 40.0), ps, pressure=0.8)
held = 20.0 * (0.25 + 0.75 * 0.8)
last = [t for t in s if t["x"] > 180.0 - 20.0 + 1e-3]
assert all(close(t["rx"], held, 1e-3) for t in s if 30.0 < t["x"] < 150.0)
# The last stamp within a step of the lift, all but at the narrowest: under a tenth of the held pressure left.
assert 180.0 - 1.0 - 1e-3 <= s[-1]["x"] <= 180.0 + 1e-3, s[-1]
assert 20.0 * 0.25 - 1e-3 <= s[-1]["rx"] < 20.0 * (0.25 + 0.75 * 0.8 * 0.1), s[-1]
assert all(b["rx"] < a["rx"] for a, b in zip(last, last[1:])), "narrowing all the way to the lift"
# Evenly along the curve, whose handles here are near a third of the piece: half the pressure about halfway down it, a
# tenth a tenth of it from the lift.
halfway = tenth = 0
for t in last:
    u = (180.0 - t["x"]) / 20.0
    p = (t["rx"] / 20.0 - 0.25) / 0.75 / 0.8
    if 0.45 < u < 0.55:
        halfway += 1
        assert abs(p - u) < 0.05, (u, p)
    if 0.08 < u < 0.12:
        tenth += 1
        assert abs(p - u) < 0.02, (u, p)
assert halfway and tenth, (halfway, tenth)

# A line touching down at no pressure rises in the same way over its first piece: from the first sample (x 20, none) to
# the stabilizer's first midpoint (x 40, half of 0.3). Samples 40 pixels apart, so the piece is 20 pixels and its stamps
# (under a pixel apart) fall all along it.
layer, ps = fresh(width_px=40.0, spacing=0.005, dynamics=dynamics(size=("pressure", 0.0)))
s = stroke(straight(20.0, 260.0, 40.0), ps, pressure=lambda i: min(0.3 * i, 0.9))
mid = [t for t in s if 0.47 < (t["x"] - 20.0) / 20.0 < 0.53]
assert mid and all(abs(t["rx"] / (20.0 * 0.15) - 0.5) < 0.07 for t in mid), [(t["x"], t["rx"]) for t in mid]

# On a vector line the pressure goes by the curve's own parameter, whatever its handles: with the one at the line's end
# four fifths of the segment long and none at the other, a stamp's pressure is its place's t, not its share of the
# length (at t 0.2 the curve is 0.34 along).
ops.wm.read_homefile(confirmed="1")
layer, ps = oanim.data.layers.active, 2.0 / oanim.data.document.height
ops.draw.preset_load(name="Ink")
for k, v in {"stabilizeWindow": 0, "dynamics": dynamics(size=("pressure", 0.0)), "spacing": 0.005, "minWidthPx": 0.0,
             "taperOn": 0, "fadeOn": 0}.items():
    tool(k, v)
wm.set_draw(line_width=40.0 * ps, line_color=(0.0, 0.0, 0.0, 1.0))
samples = ((-100.0, 0.0), (0.0, 0.5), (100.0, 0.5), (200.0, 0.5))
assert ops.draw.stroke(samples=";".join("%r,0,%r,%r" % (x * ps, p, 0.1 * i) for i, (x, p) in enumerate(samples)),
                       pixel=ps) == {"FINISHED"}
xs = [p[0] / ps for p in layer.points]
assert all(close(x, want, 1e-2) for x, want in zip(xs, (-100.0, -50.0, 50.0, 150.0, 200.0))), xs
layer.move_handle(0, 0, "OUT", (-60.0 * ps, 0.0))
layer.move_handle(0, 1, "IN", (-50.0 * ps, 0.0))
layer.move_handle(0, 3, "OUT", (150.0 * ps, 0.0))
layer.move_handle(0, 4, "IN", (160.0 * ps, 0.0))
# A frame change takes the handles into the setup line, which the stamps are laid on.
for frame in (1, 0):
    oanim.data.document.frame_current = frame
laid = [(t[0], t[2]) for t in _oanim.traced_line_stamps(layer.id, 0, ps)["stamps"]]


def at_curve(t):
    """How far from the line's end (0-50 pixels) the curve is at `t` from it."""
    u = 1.0 - t
    return 50.0 * (3.0 * u * u * t * 0.8 + 3.0 * u * t * t + t ** 3)


def t_at(d):
    lo, hi = 0.0, 1.0
    for _ in range(40):
        mid = 0.5 * (lo + hi)
        lo, hi = (mid, hi) if at_curve(mid) < d else (lo, mid)
    return 0.5 * (lo + hi)


for what, held, there in (("down", 5.0, [(x + 100.0, r) for x, r in laid if x < -50.0]),
                          ("lifted", 10.0, [(200.0 - x, r) for x, r in laid if x > 150.0])):
    seen = [(d, r, held * t_at(d)) for d, r in there if held * t_at(d) > 1.2]
    assert len(seen) > 10 and all(abs(r - want) < 0.02 * held for d, r, want in seen), (what, seen)

# --- Under a pixel: drawn a pixel round, its paint cut to its share ---------------------------------------------------
layer, ps = fresh(width_px=0.5)
s = stroke(straight(20.0, 120.0, 5.0), ps)
assert all(close(t["rx"], 1.0, 1e-4) and close(t["ry"], 1.0, 1e-4) for t in s), s[0]
assert all(close(t["cap"], 1.0, 1e-4) and close(t["amount"], 0.25, 1e-4) for t in s), s[0]
# Minimum Width's most keeps it at full strength.
layer, ps = fresh(width_px=0.5, minWidthPx=2.0)
s = stroke(straight(20.0, 120.0, 5.0), ps)
assert all(close(t["amount"], 1.0, 1e-4) for t in s), s[0]

# --- Squashed: never thinner than a pixel's radius ---------------------------------------------------------------------
layer, ps = fresh(roundness=0.03)
s = stroke(straight(20.0, 120.0, 5.0), ps)
assert all(close(t["rx"], 10.0, 1e-3) and close(t["ry"], 1.0, 1e-4) for t in s), s[0]
layer, ps = fresh(roundness=0.2)
s = stroke(straight(20.0, 120.0, 5.0), ps)
assert all(close(t["ry"], 2.0, 1e-4) for t in s), s[0]

# --- Flow by Spacing: the flow scaled by the step over a third of the diameter, never above it ------------------------
# At 0.04 the 20 pixel stamp's 0.8 pixel step is raised to the wide stamps' whole pixel (stamp_step_least), and the
# flow goes by the step laid: 3 x 1 / 20.
for spacing, want in ((0.04, 0.6 * 0.15), (0.06, 0.6 * 0.18), (0.2, 0.6 * 0.6), (0.5, 0.6)):
    layer, ps = fresh(spacing=spacing, flow=0.6, flowBySpacing=1)
    s = stroke(straight(20.0, 120.0, 5.0), ps)
    assert all(close(t["amount"], want, 1e-4) for t in s), (spacing, s[0]["amount"], want)

# --- Speed: full at 6 screen pixels a millisecond, over the 20 ms before, the pen at rest before the line ----------
# Samples 12 pixels and 10 ms apart: 1.2 px/ms, 0.2 of full. The line drawn in the last 20 ms over 20: from none where
# the pen went down, rising evenly (a quarter of it at 5 ms, the stabilizer's first midpoint, half at 10, three quarters
# at 15) to all of it from 20 ms on, as the reference's lines start at a pen at rest's size and reach their steady size
# over their first 20 to 30 ms.
layer, ps = fresh(spacing=0.1, dynamics=dynamics(opacity=("speed", 0.0)))
s = stroke(straight(20.0, 260.0, 12.0), ps)
assert close(s[0]["cap"], 0.0, 2e-3), s[0]["cap"]
for x, want in ((26.0, 0.05), (32.0, 0.1), (38.0, 0.15)):
    at = [t for t in s if close(t["x"], x, 0.6)]
    assert at and close(at[0]["cap"], want, 0.01), (x, [t["cap"] for t in at])
caps = [t["cap"] for t in s if t["x"] < 50.0]
assert all(b >= a - 1e-6 for a, b in zip(caps, caps[1:])), caps
middle = [t["cap"] for t in s if 50.0 < t["x"] < 240.0]
assert middle and all(close(c, 0.2, 2e-3) for c in middle), (min(middle), max(middle))
# The lift is measured at its own time too: lifted at once, the last stretch eases a little (the path's last place,
# where the pen left, is past the stabilizer's midpoint before it); held still 50 ms first, the pen is at rest there and
# the line ends as a pen at rest's does, as the reference's lines widen where they end after a pause.
assert 0.1 < s[-1]["cap"] < 0.2, ("lifted at once", s[-1]["cap"])
layer, ps = fresh(spacing=0.1, dynamics=dynamics(opacity=("speed", 0.0)))
held = straight(20.0, 260.0, 12.0)
held_rows = ["%r,%r,1.0,%r" % (x * ps, y * ps, 0.01 * i) for i, (x, y) in enumerate(held)]
held_rows.append("%r,%r,1.0,%r" % (held[-1][0] * ps, held[-1][1] * ps, 0.01 * (len(held) - 1) + 0.05))
assert ops.draw.stroke(samples=";".join(held_rows), pixel=ps) == {"FINISHED"}
got = [dict(zip(FIELDS, t)) for t in _oanim.raster_traced_stamps()[0]]
assert got[-1]["cap"] < 0.02, ("a pen held still before it lifts ends at rest", got[-1]["cap"])
assert all(close(t["cap"], 0.2, 2e-3) for t in got if 50.0 < t["x"] < 240.0), "the middle as before"
# Measured backwards, a place's speed is settled once laid: a line's first stamps don't change as it goes on.
layer, ps = fresh(spacing=0.1, dynamics=dynamics(opacity=("speed", 0.0)))
short = stroke(straight(20.0, 140.0, 12.0), ps)
layer, ps = fresh(spacing=0.1, dynamics=dynamics(opacity=("speed", 0.0)))
longer = stroke(straight(20.0, 260.0, 12.0), ps)
early = [t["cap"] for t in short if t["x"] < 100.0]
assert early == [t["cap"] for t in longer[:len(early)]], "the start reads the same however the line goes on"


# --- A wet brush on an empty layer: its own paint whatever Color Pickup or Paint Amount -----------------------------
def wet_alpha(strength, **extra):
    layer, ps = fresh(width_px=30.0, spacing=0.1, wetPaint=1, rasterMode=1, rasterStrength=strength,
                      rasterPull=0.15, rasterWetness=0.4, rasterPressure=0.0, **extra)
    stroke(straight(20.0, 120.0, 5.0), ps, pressure=0.3)
    return layer.raster_pixel(70.5 * ps, 50.5 * ps)[3]


plain = wet_alpha(0.0)
assert plain > 0.3, plain
assert abs(wet_alpha(0.7) - plain) < 1.0 / 255.0, (wet_alpha(0.7), plain)
assert abs(wet_alpha(0.2, dynamics=dynamics(paintAmount=("pressure", 0.1))) - plain) < 1.0 / 255.0

# --- The least step grows with the stamp: a quarter pixel for a pixel-wide stamp, a whole pixel from four wide ---------
def gaps(width_px, spacing, roundness=1.0):
    layer, ps = fresh(width_px=width_px, spacing=spacing, roundness=roundness)
    stamps = stroke(straight(10.0, 110.0, 2.0), ps)
    xs = sorted(s["x"] for s in stamps)
    inner = [b - a for a, b in zip(xs, xs[1:])][2:-2]  # away from the ends
    return min(inner), max(inner)


lo, hi = gaps(40.0, 0.005)  # 0.2 pixel steps asked: a wide stamp keeps a pixel
assert close(lo, 1.0, 0.02) and close(hi, 1.0, 0.02), (lo, hi)
lo, hi = gaps(1.0, 0.1)  # 0.1 asked of a pixel-wide stamp: a quarter pixel
assert close(lo, 0.25, 0.02) and close(hi, 0.25, 0.02), (lo, hi)
lo, hi = gaps(2.5, 0.05)  # half way between: a pixel-wide floor grown half way, 0.625
assert close(lo, 0.625, 0.02) and close(hi, 0.625, 0.02), (lo, hi)
lo, hi = gaps(40.0, 0.005, roundness=0.05)  # squashed to 2 pixels thin: its thin side sets the floor, 0.5
assert close(lo, 0.5, 0.02) and close(hi, 0.5, 0.02), (lo, hi)
lo, hi = gaps(40.0, 0.1)  # an ordinary spacing is left alone: 4 pixel steps
assert close(lo, 4.0, 0.02) and close(hi, 4.0, 0.02), (lo, hi)

print("test_traced_pressure_fit: OK")
