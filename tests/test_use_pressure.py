"""The Draw tool's Use Pressure (the toggle at the header's right, left of Options), over every pen and brush: off,
every stroke presses fully (no size or opacity from pressure, no pressure ramps at the ends); on, a pen's pressure goes
through the toggle's own curve before the brush's, and a mouse's comes from its speed as Mouse Pressure says (None,
Faster = Heavier, Faster = Lighter). A finger keeps its own.

Run with:  OpenAnimate --background --python tests/test_use_pressure.py
"""

import json

import oanim
from oanim import _oanim

wm, ops = oanim.wm, oanim.ops

FULL = 4.0  # a stamp's radius at full pressure: an 8 pixel line


def close(a, b, tolerance=1e-3):
    return abs(a - b) < tolerance


def tool(setting, value):
    assert ops.brush.setting_set(setting=setting, value=str(value), target="TOOL") == {"FINISHED"}, setting


def fresh(pressure=True, curve=(1 / 3, 1 / 3, 2 / 3, 2 / 3), mouse="NONE"):
    """A raster layer and a plain round brush whose size follows pressure (none of its own curve)."""
    ops.wm.read_homefile(confirmed="1")
    oanim.data.document.frame_current = 0
    assert ops.layer.new_raster() == {"FINISHED"}
    ops.draw.preset_load(name="Ink")
    layer = oanim.data.layers.active
    ps = layer.raster_info["pixel_size"]
    wm.set_draw(line_width=2.0 * FULL * ps, line_color=(0.0, 0.0, 0.0, 1.0))
    base = {"dynamics": json.dumps({"size": {"pressure": {"min": 0.0, "max": 1.0}}}), "spacing": 0.1, "falloff": 0,
            "antiAliasPx": 2.5, "flow": 1.0, "jitter": 0.0, "roundness": 1.0, "rendering": 2, "blend": 0,
            "stabilizeWindow": 0, "stabilizeSettle": 0, "stabilizeBySpeed": 0, "sharpenCorners": 0}
    for k, v in base.items():
        tool(k, v)
    wm.set_draw(tool_pressure=pressure, tool_pressure_curve=curve, mouse_pressure=mouse)
    return layer, ps


def stroke(points, ps, touch=False):
    """(x, y, pressure, ms) in raster pixels, one screen pixel each."""
    rows = ["%r,%r,%r,%r" % (x * ps, y * ps, p, ms / 1000.0) for x, y, p, ms in points]
    return ops.draw.stroke(samples=";".join(rows), pixel=ps, touch="1" if touch else "0")


LAST_X = []  # the last radii()'s stamps' places along the line


def radii():
    got, _ = _oanim.raster_traced_stamps()
    LAST_X[:] = [s[0] for s in got]
    # A stamp under a pixel is drawn a pixel's radius round, the paint it lays (its amount) cut to its share of a 2 pixel
    # line: its radius.
    return [s[2] * s[6] if s[2] <= 1.0 else s[2] for s in got]


def middle(r):
    """The middle third of the line by place (the last radii()'s): small stamps lie closer, so by count the ends' ramps
    would take more than their share."""
    lo, hi = min(LAST_X), max(LAST_X)
    return [v for v, x in zip(r, LAST_X) if lo + (hi - lo) / 3.0 <= x <= lo + 2.0 * (hi - lo) / 3.0]


# --- The settings ---------------------------------------------------------------------------------------------------
ops.wm.read_homefile(confirmed="1")
s = wm.draw_settings()
assert s["tool_pressure"] is True and s["mouse_pressure"] == "NONE", s
assert all(close(a, b) for a, b in zip(s["tool_pressure_curve"], (1 / 3, 1 / 3, 2 / 3, 2 / 3))), "linear to begin with"
wm.set_draw(tool_pressure=False, tool_pressure_curve=(0.1, 0.5, 0.4, 2.0), mouse_pressure="FASTER_LIGHTER")
s = wm.draw_settings()
assert s["tool_pressure"] is False and s["mouse_pressure"] == "FASTER_LIGHTER", s
assert all(close(a, b) for a, b in zip(s["tool_pressure_curve"], (0.1, 0.5, 0.4, 1.0))), "handles kept in the box"
try:
    wm.set_draw(mouse_pressure="SIDEWAYS")
    raise AssertionError("an unknown mouse pressure is refused")
except ValueError:
    pass
# The pens' own pressure settings are untouched by it: the brush still says its size follows pressure.
layer, ps = fresh(pressure=False)
assert wm.draw_settings()["use_pressure"], "Use Pressure off leaves each pen's own setting as it was"

# --- A pen ----------------------------------------------------------------------------------------------------------
pen = [(100.0 + i * 4.0, 100.0, 0.5, i * 5.0) for i in range(40)]
# On, linear: half the pressure, half the size; lifted, the end ramps down.
layer, ps = fresh()
assert stroke(pen, ps) == {"FINISHED"}
r = radii()
assert all(close(x, FULL * 0.5, 0.02) for x in middle(r)), middle(r)
assert r[-1] < FULL * 0.5 * 0.6, ("a pen's end still ramps down", r[-1])
# Off: full size from end to end, the pen's end ramp gone with it.
layer, ps = fresh(pressure=False)
assert stroke(pen, ps) == {"FINISHED"}
r = radii()
assert all(close(x, FULL, 0.02) for x in r), (min(r), max(r))
# The toggle's curve goes first: bowed up, a half press reads harder.
layer, ps = fresh(curve=(0.0, 0.6, 0.4, 1.0))
assert stroke(pen, ps) == {"FINISHED"}
bowed = middle(radii())
assert all(FULL * 0.7 < x < FULL for x in bowed), bowed
# Mouse Pressure is the mouse's alone: a pen presses as it does.
layer, ps = fresh(mouse="FASTER_HEAVIER")
assert stroke(pen, ps) == {"FINISHED"}
assert all(close(x, FULL * 0.5, 0.02) for x in middle(radii())), middle(radii())

# --- A mouse --------------------------------------------------------------------------------------------------------
# A sample a frame (16 ms): slow, 2 pixels apart (125 px/s); fast, 40 apart (2500 px/s, past full speed).
slow = [(100.0 + i * 2.0, 100.0, 1.0, i * 16.0) for i in range(60)]
fast = [(100.0 + i * 40.0, 100.0, 1.0, i * 16.0) for i in range(40)]


def mouse_middle(points, **kw):
    fresh(**kw)
    assert stroke(points, ps) == {"FINISHED"}
    return middle(radii())


# None: the mouse draws hard, at any speed.
for points in (slow, fast):
    assert all(close(x, FULL, 0.02) for x in mouse_middle(points)), "None: full pressure"
# Faster = Heavier: slow is thin, fast full.
slow_heavy, fast_heavy = mouse_middle(slow, mouse="FASTER_HEAVIER"), mouse_middle(fast, mouse="FASTER_HEAVIER")
assert max(slow_heavy) < FULL * 0.3, slow_heavy
assert min(fast_heavy) > FULL * 0.95, fast_heavy
# Its pressure from speed doesn't make it a pen: no pen's end ramp, the fast line full to its last stamp.
assert radii()[-1] > FULL * 0.9, radii()[-1]
# Faster = Lighter: the other way round.
slow_light, fast_light = mouse_middle(slow, mouse="FASTER_LIGHTER"), mouse_middle(fast, mouse="FASTER_LIGHTER")
assert min(slow_light) > FULL * 0.8, slow_light
assert max(fast_light) < FULL * 0.15, fast_light
# Speeding up: thin to thick along the line with Heavier.
speeding = []
x = 100.0
for i in range(60):
    speeding.append((x, 100.0, 1.0, i * 16.0))
    x += 1.0 + i * 0.6
fresh(mouse="FASTER_HEAVIER")
assert stroke(speeding, ps) == {"FINISHED"}
r = radii()
assert r[len(r) // 5] < r[-len(r) // 5] * 0.7, (r[len(r) // 5], r[-len(r) // 5])
# Use Pressure off: no speed pressure either.
assert all(close(x, FULL, 0.02) for x in mouse_middle(slow, pressure=False, mouse="FASTER_HEAVIER"))

# --- A finger keeps its own -----------------------------------------------------------------------------------------
fresh(mouse="FASTER_HEAVIER")
assert stroke(slow, ps, touch=True) == {"FINISHED"}
assert all(close(x, FULL, 0.02) for x in middle(radii())), "a finger isn't a mouse"

print("use_pressure: OK")
