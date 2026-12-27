"""The Fill Pen draws as the Stroke Pen does: with a brush of its own pick, its shape alone (size and what moves it,
tapers, the nib's thickness and angle, the stabilizer), filled in (gpu/traced_stroke's fill_pen_brush and
traced_fill_area). While it is drawn the viewport shows the document with the paint already joined to what it will join
(draw_fill_shown), and lifting the pen changes nothing.

Run with:  OpenAnimate --background --python tests/test_fill_pen.py
"""

import json
import math
import os
import tempfile

import oanim
from oanim import _oanim

wm = oanim.wm
ops = oanim.ops
layers = oanim.data.layers

assert ops.wm.read_homefile(confirmed="1") == {"FINISHED"}
doc = oanim.data.document
doc.frame_current = 0
PIXEL = 2.0 / doc.height


def rows(points, pressure=lambda u: 1.0, tilt=(0.0, 0.0)):
    n = len(points)
    return ";".join("%r,%r,%r,%r,%r,%r" % (x, y, pressure(i / (n - 1)), 0.008 * i, *tilt)
                    for i, (x, y) in enumerate(points))


def line(ax, ay, bx, by, n=80):
    return [(ax + (bx - ax) * i / (n - 1), ay + (by - ay) * i / (n - 1)) for i in range(n)]


def stroke(points, **kw):
    return ops.draw.stroke(samples=rows(points, **kw), pixel=PIXEL)


def fresh():
    ops.layer.new()
    return layers.active


def half_at(layer, x, shape=0):
    """How far up from y = 0 the fill goes at `x`."""
    lo, hi = 0.0, 1.0
    if not layer.shape_contains(shape, (x, 1e-5)):
        return 0.0
    for _ in range(24):
        mid = (lo + hi) / 2
        lo, hi = (mid, hi) if layer.shape_contains(shape, (x, mid)) else (lo, mid)
    return lo


def set_brush(key, value):
    assert ops.brush.setting_set(setting=key, value=str(value), target="TOOL") == {"FINISHED"}, key


# --- A pen of its own ----------------------------------------------------------------------------------------------------
ops.wm.tool_draw(mode="FREEHAND")
ops.draw.preset_load(name="Marker")
ops.wm.tool_draw(mode="FILL_PEN")
assert _oanim.ipad_brush_key() and json.loads(_oanim.ipad_brush_key())["preset"] == "Ink", "it starts with Ink"
assert ops.brush.preset_load(preset="Tapered", library="1", target="TOOL") == {"FINISHED"}
assert json.loads(_oanim.ipad_brush_key())["preset"] == "Tapered"
wm.set_draw(stabilize_window=17, fill_size=0.1)
ops.wm.tool_draw(mode="FREEHAND")
assert wm.draw_settings()["preset"] == "Marker" and json.loads(_oanim.ipad_brush_key())["preset"] == "Marker"
assert wm.draw_settings()["stabilize_window"] != 17, "the Stroke Pen's as it was"
ops.wm.tool_draw(mode="FILL_PEN")
assert json.loads(_oanim.ipad_brush_key())["preset"] == "Tapered", "and the Fill Pen's comes back"
assert wm.draw_settings()["stabilize_window"] == 17
ops.draw.preset_reset(name="Fill Pen")
assert json.loads(_oanim.ipad_brush_key())["preset"] == "Ink"

# --- Only the brush's shape counts ---------------------------------------------------------------------------------------
ops.brush.setting_set(setting="stabilize_window", value="0", target="TOOL")
wm.set_draw(stabilization=0.0, fill_size=0.1)
layer = fresh()
stroke(line(-0.5, 0.0, 0.5, 0.0), pressure=lambda u: 0.2 + 0.8 * u)
light, heavy = half_at(layer, -0.35), half_at(layer, 0.35)
assert 0.0 < light < heavy * 0.7 and heavy < 0.051, ("pressure sets the width", light, heavy)
wm.set_draw(tool_pressure=False)
layer = fresh()
stroke(line(-0.5, 0.0, 0.5, 0.0), pressure=lambda u: 0.2)
assert abs(half_at(layer, 0.0) - 0.05) < PIXEL, "Use Pressure off: full"

# Scattering, a picture, spacing and texture are left out: the same paint.
plain = [tuple(p[:2]) for p in layer.points]
for key, value in (("scatter", 2.0), ("spacing", 1.0), ("count", 4), ("jitter", 3.0), ("grain", 1), ("flow", 0.2)):
    set_brush(key, value)
layer = fresh()
stroke(line(-0.5, 0.0, 0.5, 0.0), pressure=lambda u: 0.2)
assert layer.shape_count == 1 and [tuple(p[:2]) for p in layer.points] == plain, "flat colour, solid"

# A flat nib: thin along its edge, wide across it.
ops.draw.preset_reset(name="Fill Pen")
wm.set_draw(stabilize_window=0, fill_size=0.1)
set_brush("roundness", 0.2)
layer = fresh()
stroke(line(-0.5, 0.0, 0.5, 0.0))
assert abs(half_at(layer, 0.0) - 0.01) < PIXEL, half_at(layer, 0.0)
layer = fresh()
stroke(line(0.0, -0.5, 0.0, 0.5))
assert layer.shape_contains(0, (0.047, 0.0)) and not layer.shape_contains(0, (0.053, 0.0)), "0.1 across"
set_brush("tip_angle", math.pi / 2)
layer = fresh()
stroke(line(-0.5, 0.0, 0.5, 0.0))
assert abs(half_at(layer, 0.0) - 0.05) < PIXEL, "turned, its broad side"

# A sharp turn's tip is as far out as the pen went, whatever the stamps' spacing.
ops.draw.preset_reset(name="Fill Pen")
wm.set_draw(tool_pressure=False, stabilize_window=0, fill_size=0.4)
layer = fresh()
stroke(line(0.0, 0.0, 0.4, 0.0, 40) + line(0.39, 0.0, 0.0, 0.0, 40))
fill = layer
layer = fresh()
ops.wm.tool_draw(mode="FREEHAND")
wm.set_draw(stabilize_window=0)
stroke(line(0.0, 0.0, 0.4, 0.0, 40) + line(0.39, 0.0, 0.0, 0.0, 40))
turn = max(p[0] for p in layer.points)
ops.wm.tool_draw(mode="FILL_PEN")
assert 0.394 < turn < 0.401 and fill.shape_contains(0, (turn + 0.2 - 1.5 * PIXEL, 0.0001)) and \
    not fill.shape_contains(0, (turn + 0.2 + 1.5 * PIXEL, 0.0001)), "as far as the Stroke Pen's line goes"

# --- As it is drawn: joined already, and the lift changes nothing ----------------------------------------------------------
wave = [(-0.6 + 0.02 * i, 0.15 * math.sin(i * 0.25)) for i in range(61)]
for mirror in ("0", "1"):
    for tapered in (False, True):
        layer = fresh()
        ops.draw.preset_reset(name="Fill Pen")
        wm.set_draw(tool_pressure=True, fill_size=0.08)
        if tapered:
            ops.brush.preset_load(preset="Tapered", library="1", target="TOOL")
        wm.set_draw(stabilize_window=12)
        stroke(line(-0.4, 0.3, -0.4, -0.3))
        ops.layer.mirror_x_set(on=mirror)
        before = [tuple(p[:2]) for p in layer.points]
        samples = rows(wave, pressure=lambda u: 0.4 + 0.5 * math.sin(math.pi * u))
        shown = _oanim.draw_cut_shown(samples, PIXEL, False)
        assert shown is not None and [tuple(p[:2]) for p in layer.points] == before, "the document waits for the lift"
        assert ops.draw.stroke(samples=samples, pixel=PIXEL) == {"FINISHED"}
        assert layer.shape_count == 1, layer.shape_count
        assert [(round(p[0], 6), round(p[1], 6)) for p in layer.points] == \
            [(round(x, 6), round(y, 6)) for x, y in shown[layer.id]], (mirror, tapered, "what was shown is what it is")
        assert min(math.dist(p[:2], wave[-1]) for p in layer.points) < 0.03, "to where the pen lifted, whatever it lags"
        ops.layer.mirror_x_set(on="0")

# A stroke shown and never finished (Esc) leaves the next edit to be mirrored as ever.
layer = fresh()
ops.layer.mirror_x_set(on="1")
assert _oanim.draw_cut_shown(rows(line(0.3, 0.0, 0.5, 0.0)), PIXEL, False) is not None
ops.wm.tool_draw(mode="FREEHAND")
stroke(line(0.3, 0.2, 0.5, 0.3))
assert layer.shape_count == 2, layer.shape_count
ops.wm.tool_draw(mode="FILL_PEN")

# --- Hold to Shape: painted along the line or the ellipse ------------------------------------------------------------------
layer = fresh()
wm.set_draw(fill_size=0.1)
assert ops.draw.quick_shape(shape="LINE", a="-0.4,0", b="0.4,0", line_width=0.1, radius=1.0, pixel=PIXEL) == {"FINISHED"}
assert layer.shape_count == 1 and not layer.shape_style(0)["has_outline"]
assert abs(half_at(layer, 0.0) - 0.05) < PIXEL
assert ops.draw.quick_shape(shape="ELLIPSE", center="0,0", radii="0.3,0.3", line_width=0.1, pixel=PIXEL) == {"FINISHED"}
assert layer.shape_count == 1, "joined to the line"
assert layer.shape_contains(0, (0.0, 0.3)) and not layer.shape_contains(0, (0.0, 0.2)), "a ring"

# A line held with the Stroke Pen stays a line when Adjust Last Operation draws it again with the Fill Pen picked since.
layer = fresh()
ops.wm.tool_draw(mode="FREEHAND")
assert ops.draw.quick_shape(shape="ELLIPSE", center="0,0", radii="0.3,0.2", line_width=0.01, pixel=PIXEL) == {"FINISHED"}
ops.wm.tool_draw(mode="FILL_PEN")
wm.redo_last(circle="1")
assert layer.shape_count == 1 and layer.shape_style(0)["has_outline"] and not layer.shape_style(0)["has_fill"]
ops.wm.tool_draw(mode="FILL_PEN")

# --- What the Fill Pen had of its own before it had a brush ----------------------------------------------------------------
# By name in set_draw, and in a pen saved then: they go into its brush.
wm.set_draw(tool_pressure=True)
layer = fresh()
wm.set_draw(stabilization=0.0, min_size=0.5, use_pressure=True)
stroke(line(-0.5, 0.0, 0.5, 0.0), pressure=lambda u: 0.0001)
assert abs(half_at(layer, 0.0) - 0.025) < PIXEL, ("half its width at the lightest", half_at(layer, 0.0))
layer = fresh()
wm.set_draw(use_pressure=False)
stroke(line(-0.5, 0.0, 0.5, 0.0), pressure=lambda u: 0.0001)
assert abs(half_at(layer, 0.0) - 0.05) < PIXEL
wm.set_draw(stabilization=0.5)
assert wm.draw_settings()["stabilize_window"] == 100

library = tempfile.mkdtemp(prefix="oanim_fill_")
os.makedirs(os.path.join(library, "Draw Presets"))
with open(os.path.join(library, "Draw Presets", "Old Fill.oadraw"), "w") as f:
    json.dump({"version": 2, "name": "Old Fill", "mode": "FILL_PEN", "lineWidth": 0.1, "usePressure": False,
               "nibAngle": 0.0, "nibDirection": 0.8}, f)
ops.preferences.asset_library_set(directory=library)
assert ops.draw.preset_load(name="Old Fill") == {"FINISHED"}
wm.set_draw(stabilize_window=0)
layer = fresh()
stroke(line(-0.5, 0.0, 0.5, 0.0), pressure=lambda u: 0.3)
along = half_at(layer, 0.0)
layer = fresh()
stroke(line(0.0, -0.5, 0.0, 0.5), pressure=lambda u: 0.3)
assert along < 0.02 and layer.shape_contains(0, (0.045, 0.0)), ("its flat nib", along)
# Saved again, it keeps its brush.
set_brush("roundness", 0.5)
ops.draw.preset_save(name="New Fill")
ops.draw.preset_load(name="Fill Pen")
ops.preferences.asset_library_set(directory=library)
ops.draw.preset_load(name="New Fill")
assert abs(json.loads(_oanim.ipad_brush_key())["roundness"] - 0.5) < 1e-6

# --- The Fill Eraser: the same smoothing to choose, off until it is -----------------------------------------------------------
def eraser_cut(**settings):
    layer = fresh()
    layer.add_curve([(-0.8, -0.4), (0.8, -0.4), (0.8, 0.4), (-0.8, 0.4)], closed=True, fill=True)
    ops.wm.tool_draw(mode="FILL_ERASER")
    ops.draw.preset_reset(name="Fill Eraser")
    wm.set_draw(fill_size=0.06, use_pressure=False, **settings)
    shaky = [(-1.0 + 0.02 * i, 0.03 * (-1) ** i) for i in range(101)]
    samples = rows(shaky)
    shown = _oanim.draw_cut_shown(samples, PIXEL, False)
    assert ops.draw.stroke(samples=samples, pixel=PIXEL) == {"FINISHED"}
    assert [(round(p[0], 6), round(p[1], 6)) for p in layer.points] == \
        [(round(x, 6), round(y, 6)) for x, y in shown[layer.id]], "what was shown is what is cut"
    return sum(0.0025 for k in range(400) if not any(layer.shape_contains(s, (0.013, -0.4 + 0.002 * k))
                                                    for s in range(layer.shape_count)))


ops.wm.tool_draw(mode="FILL_ERASER")
ops.draw.preset_reset(name="Fill Eraser")
settings = wm.draw_settings()
assert settings["stabilize_window"] == 0 and settings["wobble_filter"] == 0
rough, steadied, filtered = eraser_cut(), eraser_cut(stabilize_window=30), eraser_cut(wobble_filter=100)
assert steadied < rough * 0.8 and filtered < rough * 0.8, (rough, steadied, filtered)
# An amount of the older stabilizer is that stabilizer's window; the Fill Pen's own is another.
wm.set_draw(stabilization=0.5)
assert wm.draw_settings()["stabilize_window"] == 100 and wm.draw_settings()["stabilization"] == 0.0
ops.draw.preset_save(name="Steady Eraser")
ops.draw.preset_load(name="Fill Eraser")
ops.preferences.asset_library_set(directory=library)
ops.draw.preset_load(name="Steady Eraser")
ops.draw.preset_reset(name="Steady Eraser")
assert wm.draw_settings()["stabilize_window"] == 100, "saved with it"

print("fill pen: ok")
