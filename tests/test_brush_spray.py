"""Scattering's Spray mode (BrushSettings::scatter_mode, brush_sprays in data/vector.hh,
the Traced engine's spray in gpu/raster_traced.cc): particles of their own size land anywhere in the brush's circle,
its width the brush's size there; Particle Size in pixels or as a share of the brush's size as set, moved by its own
dynamics alone; Particle Density particles a place; Spray Deviation toward the middle or the rim; Direction of
Particle (None, the line, the whole spray, toward the middle) and its Random; saved with the brush.

Run with:  OpenAnimate --background --python tests/test_brush_spray.py
"""

import json
import math
import os
import tempfile

import oanim
from oanim import _oanim

wm, ops = oanim.wm, oanim.ops


def close(a, b, tolerance=1e-3):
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
    base = {"dynamics": "{}", "spacing": 0.5, "falloff": 0, "antiAliasPx": 2.5, "flow": 1.0, "jitter": 0.0,
            "roundness": 1.0, "rendering": 2, "blend": 0, "minWidthPx": 0.0, "taperOn": 0, "fadeOn": 0,
            "ribbon": 0, "givenSize": 1.0, "shapeDynamics": 1, "align": 0, "colorDynamics": 0, "tipAngle": 0.0,
            "scattering": 1, "scatterMode": 1, "particleUnit": 0, "particleSize": 4.0 * ps, "count": 6,
            "sprayBias": 0.0, "sprayFixed": 0, "particleDirection": 0, "particleAngle": 0.0,
            "particleAngleRandom": 0, "particleAngleMin": 0.0}
    base.update(settings)
    for k, v in base.items():
        tool(k, v)
    return layer, ps


def stroke(points, ps, pressure=lambda u: 1.0):
    rows = ["%r,%r,%r,%r" % (x * ps, y * ps, pressure(i / max(len(points) - 1, 1)), 0.01 * i)
            for i, (x, y) in enumerate(points)]
    assert ops.draw.stroke(samples=";".join(rows), pixel=ps) == {"FINISHED"}
    got, _seed = _oanim.raster_traced_stamps()
    return [dict(zip(("x", "y", "rx", "ry", "angle"), s[:5])) for s in got]


LINE = [(float(x), 0.5) for x in range(0, 201, 4)]  # along y = 0.5 pixels

# --- Pixels: every particle its own size, all inside the brush's circle (radius 10) ------------------------------------
layer, ps = fresh()
s = stroke(LINE, ps)
assert len(s) > 50, len(s)
assert all(close(t["rx"], 2.0) and close(t["ry"], 2.0) for t in s), "each particle 4 pixels wide"
assert all(abs(t["y"] - 0.5) <= 10.0 + 1e-3 for t in s), "inside the brush's circle"
assert max(abs(t["y"] - 0.5) for t in s) > 6.0, "spread over it"
# The Size's pressure narrows only the circle: the particles keep their size.
layer, ps = fresh(dynamics=json.dumps({"size": {"pressure": {"min": 0.5, "max": 1.0}}}))
half = stroke(LINE, ps, pressure=lambda u: 0.0)
assert all(close(t["rx"], 2.0) for t in half), "light pressure: the same particles"
assert all(abs(t["y"] - 0.5) <= 5.0 + 1e-3 for t in half), "in a circle half as wide"

# --- Percent: a share of the brush's size as set, the Size's pressure leaving them be ----------------------------------
layer, ps = fresh(particleUnit=1, particleSize=0.25, dynamics=json.dumps({"size": {"pressure": {"min": 0.5, "max": 1.0}}}))
s = stroke(LINE, ps, pressure=lambda u: 0.0)
assert all(close(t["rx"], 2.5) for t in s), "a quarter of the brush's 10 pixel radius, whatever the pressure"

# --- Particle Size's own dynamics: its random input each particle's --------------------------------------------------
layer, ps = fresh(dynamics=json.dumps({"particleSize": {"random": {"min": 0.5, "max": 1.0}}}))
s = stroke(LINE, ps)
sizes = [t["rx"] for t in s]
assert min(sizes) >= 1.0 - 1e-3 and max(sizes) <= 2.0 + 1e-3 and max(sizes) - min(sizes) > 0.5, (min(sizes), max(sizes))

# --- Particle Density: particles a place -----------------------------------------------------------------------------
layer, ps = fresh(count=3)
three = len(stroke(LINE, ps))
layer, ps = fresh(count=9)
nine = len(stroke(LINE, ps))
assert nine == 3 * three, (three, nine)
layer, ps = fresh(count=1)
one = stroke(LINE, ps)
assert all(close(t["rx"], 2.0) for t in one) and max(abs(t["y"] - 0.5) for t in one) > 3.0, "one a place still sprays"
# The places go by a particle, not the circle (radius 10): Spacing (0.5) of a particle's width apart, so 4 pixel
# particles come every 2 pixels and 8 pixel ones every 4, 40 pixel ones (twice the circle) every 20.
assert 95 <= len(one) <= 103, len(one)
layer, ps = fresh(count=1, particleSize=8.0 * ps)
assert abs(len(stroke(LINE, ps)) * 2 - len(one)) <= 2, len(one)
layer, ps = fresh(count=1, particleSize=40.0 * ps)
assert abs(len(stroke(LINE, ps)) * 10 - len(one)) <= 10, len(one)
# Never under a pixel apart: 1 pixel particles at a Spacing of 0.2 still come a pixel apart, not a fifth of one, and
# with a Roundness of 0.5 half a pixel apart.
layer, ps = fresh(count=1, particleSize=1.0 * ps, spacing=0.2)
tiny = len(stroke(LINE, ps))
assert 195 <= tiny <= 203, tiny
layer, ps = fresh(count=1, particleSize=1.0 * ps, spacing=0.2, roundness=0.5)
assert abs(len(stroke(LINE, ps)) - 2 * tiny) <= 4, tiny
# The circle narrowed by the Size's pressure leaves the places where they were.
layer, ps = fresh(count=1, dynamics=json.dumps({"size": {"pressure": {"min": 0.2, "max": 1.0}}}))
assert abs(len(stroke(LINE, ps, pressure=lambda u: 0.0)) - len(one)) <= 1
# A given size of a half brings them twice as close, the particles as wide (Pixels).
layer, ps = fresh(count=1, givenSize=0.5)
assert abs(len(stroke(LINE, ps)) - 2 * len(one)) <= 3, len(one)
# Particle Size's pressure does move them: half as wide, twice as often.
layer, ps = fresh(count=1, dynamics=json.dumps({"particleSize": {"pressure": {"min": 0.5, "max": 1.0}}}))
assert abs(len(stroke(LINE, ps, pressure=lambda u: 0.0)) - 2 * len(one)) <= 3, len(one)

# --- Particle Density's dynamics never leave a place empty ------------------------------------------------------------
layer, ps = fresh(count=1, dynamics=json.dumps({"count": {"random": {"min": 0.0, "max": 1.0}}}))
assert abs(len(stroke(LINE, ps)) - len(one)) <= 1, "one at every place"
layer, ps = fresh(count=2, dynamics=json.dumps({"count": {"pressure": {"min": 0.0, "max": 1.0}}}))
assert abs(len(stroke(LINE, ps, pressure=lambda u: 0.1)) - len(one)) <= 1, "one at every place, pressed lightly"
# Random still takes some away: 8 drawn down to about 4 a place.
layer, ps = fresh(count=8, dynamics=json.dumps({"count": {"random": {"min": 0.0, "max": 1.0}}}))
some = len(stroke(LINE, ps))
assert 3.4 * len(one) < some < 4.7 * len(one), (some, len(one))

# --- Spray Deviation: toward the middle, or out to the rim -------------------------------------------------------------
def mean_out(bias):
    layer, ps = fresh(sprayBias=bias)
    return sum(abs(t["y"] - 0.5) for t in stroke(LINE, ps)) / len(LINE)


assert mean_out(1.0) < mean_out(0.0) < mean_out(-1.0)


def dot_shares(bias):
    """One place's 1000 particles (a dot) in a circle of radius 30: each one's distance out, as a share of it."""
    layer, ps = fresh(width_px=60.0, count=1000, spacing=5.0, sprayBias=bias)
    tool("particleSize", 1.0 * ps)
    s = stroke([(100.0, 0.5), (100.5, 0.5)], ps)
    assert len(s) == 1000, len(s)
    return [math.hypot(t["x"] - 100.0, t["y"] - 0.5) / 30.0 for t in s]


# Pushed out (below 0): each particle goes that share of the way to the rim from where it lands at 0.
even = dot_shares(0.0)
assert abs(sum(even) / 1000 - 2.0 / 3.0) < 0.03, sum(even) / 1000
out = dot_shares(-0.4)
assert all(abs(b - (a + 0.4 * (1.0 - a))) < 2e-3 for a, b in zip(even, out)), "0.4 of the way out"
# Drawn in (above 0): their mean share falls from 2/3 to about 0.48 at 0.5 and a third at 1.
half_in = sum(dot_shares(0.5)) / 1000
full_in = sum(dot_shares(1.0)) / 1000
assert 0.44 < half_in < 0.51 and 0.30 < full_in < 0.37, (half_in, full_in)

# --- Direction of Particle ---------------------------------------------------------------------------------------------
DIAGONAL = [(float(i * 3), float(i * 3)) for i in range(60)]  # heading 45 degrees
layer, ps = fresh(particleAngle=0.5)
assert all(close(t["angle"], 0.5) for t in stroke(DIAGONAL, ps)), "None: the tip as made, turned by the angle"
layer, ps = fresh(particleAngle=0.5, particleDirection=1)
s = stroke(DIAGONAL, ps)
assert all(close(math.remainder(t["angle"] - 0.5 - math.pi / 4, 2 * math.pi), 0.0, 0.05) for t in s[5:-5]), \
    "along the line"
layer, ps = fresh(particleAngle=0.5, particleDirection=2, tipAngle=0.3)
assert all(close(t["angle"], 0.8) for t in stroke(DIAGONAL, ps)), "the whole spray turned by the tip's Angle"
layer, ps = fresh(particleDirection=3)
s = [t for t in stroke(LINE, ps) if abs(t["y"] - 0.5) > 1.0]
assert s and all((math.sin(t["angle"]) > 0) == (t["y"] < 0.5) for t in s), "each facing the circle's middle"
layer, ps = fresh(particleAngle=1.0, particleAngleRandom=1, particleAngleMin=0.5)
turns = [t["angle"] for t in stroke(LINE, ps)]
assert min(turns) >= 0.5 - 1e-4 and max(turns) <= 1.0 + 1e-4 and max(turns) - min(turns) > 0.2, (min(turns), max(turns))

# --- A circle the Size takes to nothing lays no particles --------------------------------------------------------------
# As the reference's spray lays none at size 0: a second brush whose Size follows the pen's lean (from nothing at none),
# drawn by a mouse, which has none, laid its particles in a solid line down the middle.
layer, ps = fresh(dynamics=json.dumps({"size": {"tilt": {"min": 0.0, "max": 1.0}}}))
rows = ";".join("%r,%r,1.0,%r" % (x * ps, y * ps, 0.01 * i) for i, (x, y) in enumerate(LINE))
assert ops.draw.stroke(samples=rows, pixel=ps) == {"CANCELLED"}, "no lean: no circle, no particles, nothing painted"
assert _oanim.raster_traced_stamps()[0] == [], "none laid"
# Through a curve too: Charcoal's second brush's, which reads back a hair over 0 at no lean.
curve = [[0.0, 0.0, 0.0, 0.0, 0.15151516, 0.0, True], [0.36363637, 0.5, -0.09090909, -0.33333334, 0.09090909,
         0.33333334, True], [1.0, 1.0, -0.33333334, 0.0, 0.0, 0.0, True]]
layer, ps = fresh(dynamics=json.dumps({"size": {"tilt": {"min": 0.0, "max": 2.5, "curve": curve}}}))
assert ops.draw.stroke(samples=rows, pixel=ps) == {"CANCELLED"}, "curved: no circle either"
assert _oanim.raster_traced_stamps()[0] == [], "none laid through the curve"
layer, ps = fresh(dynamics=json.dumps({"size": {"pressure": {"min": 0.0, "max": 1.0}}}))
s = stroke(LINE, ps, pressure=lambda u: 0.0 if u < 0.45 else 1.0)
assert s and not any(t["x"] < 80.0 for t in s), "none where the pressure leaves no circle"
assert sum(1 for t in s if t["x"] > 110.0) > 20, "but sprayed where it does"
assert max(abs(t["y"] - 0.5) for t in s if t["x"] > 110.0) > 6.0, "spread over its circle"

# --- Scattering mode is as before -------------------------------------------------------------------------------------
layer, ps = fresh(scatterMode=0, scatter=0.5, count=1, scatterBoth=0)
s = stroke(LINE, ps)
assert all(close(t["rx"], 10.0) for t in s), "stamps the brush's size"
assert all(abs(t["y"] - 0.5) <= 20.0 * 0.5 * 2 + 1e-3 for t in s)

# --- Saved with the line --------------------------------------------------------------------------------------------
ops.wm.read_homefile(confirmed="1")
assert ops.layer.new() == {"FINISHED"}
vector = oanim.data.layers.active
ps = 2.0 / oanim.data.document.height
ops.draw.preset_load(name="Ink")
for k, v in {"scattering": 1, "scatterMode": 1, "particleUnit": 1, "particleSize": 0.3, "particleDirection": 3,
             "particleAngle": 0.25, "particleAngleRandom": 1, "particleAngleMin": 0.2,
             "dynamics": json.dumps({"particleSize": {"tilt": {"min": 0.4, "max": 1.0}}})}.items():
    tool(k, v)
stroke(LINE, ps)
path = os.path.join(tempfile.mkdtemp(), "spray.oanim")
assert ops.wm.save_as_mainfile(filepath=path) == {"FINISHED"}
assert ops.wm.open_mainfile(filepath=path) == {"FINISHED"}
b = oanim.data.layers.active.shape_brush(0)
assert b["scatterMode"] == 1 and b["particleUnit"] == 1 and close(b["particleSize"], 0.3), b
assert b["particleDirection"] == 3 and close(b["particleAngle"], 0.25) and b["particleAngleRandom"], b
assert close(b["particleAngleMin"], 0.2) and list(b["dynamics"]["particleSize"]) == ["tilt"], b

print("test_brush_spray: all passed")
