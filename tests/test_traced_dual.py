"""The dual tip on raster layers (gpu/raster_traced.cc): a Traced brush's second tip is laid along the same path with
its own settings, size (the same share of the line's width as of the brush's), spacing and random stream (one step on
from the line's), built up on its own, and combined with the line's coverage by its mode before the blend mode, both at
the line's opacity; where the line laid nothing the line's colour shows. Painting as it is drawn comes out as painting
at once.

Run with:  OpenAnimate --background --python tests/test_traced_dual.py
"""

import json
import math

import oanim
from oanim import _oanim

wm, ops = oanim.wm, oanim.ops
Q = 1.0 / 255.0
FIELDS = ("x", "y", "rx", "ry", "angle", "cap", "amount", "r", "g", "b", "depth", "image", "flips")
MODES = ("NORMAL", "MULTIPLY", "ADD", "SUBTRACT", "DARKEN", "LIGHTEN", "SCREEN", "OVERLAY", "COLOR_DODGE", "COLOR_BURN",
         "LINEAR_BURN", "HARD_MIX", "HEIGHT")


def close(a, b, tolerance=1e-4):
    return abs(a - b) <= tolerance


def tool(setting, value):
    assert ops.brush.setting_set(setting=setting, value=str(value), target="TOOL") == {"FINISHED"}, (setting, value)


def fresh(dual=None, mode=1, width_px=20.0, color=(1.0, 0.0, 0.0, 0.8)):
    ops.wm.read_homefile(confirmed="1")
    oanim.data.document.frame_current = 0
    assert ops.layer.new_raster() == {"FINISHED"}
    ops.draw.preset_load(name="Ink")
    tool("stabilizeWindow", 0)
    layer = oanim.data.layers.active
    ps = layer.raster_info["pixel_size"]
    wm.set_draw(line_width=width_px * ps, line_color=color)
    for k, v in {"dynamics": "{}", "spacing": 0.1, "falloff": 0, "antiAliasPx": 0.0, "flow": 1.0, "jitter": 0.0,
                 "roundness": 1.0, "rendering": 2, "blend": 0, "drawStartTaper": 0.0, "drawEndTaper": 0.0,
                 "stabilizeWindow": 0}.items():
        tool(k, v)
    if dual is not None:
        # The layer's mode is its own (Brush Layers).
        tool("dual", json.dumps(dict(dual, dualMode=mode)))
    return layer, ps


def stroke(points, ps, live=False):
    rows = []
    n = len(points)
    for i, (x, y) in enumerate(points):
        rows.append("%r,%r,1.0,%r" % (x * ps, y * ps, 0.012 * i))
    return ops.draw.stroke(samples=";".join(rows), pixel=ps, live="1" if live else "0")


def stamps():
    got, seed = _oanim.raster_traced_stamps()
    return [dict(zip(FIELDS, s)) for s in got], seed


def dual_stamps():
    return [dict(zip(FIELDS, s)) for s in _oanim.raster_traced_dual_stamps()]


def pixel(layer, ps, x, y):
    return layer.raster_pixel((math.floor(x) + 0.5) * ps, (math.floor(y) + 0.5) * ps)


# --- The modes ----------------------------------------------------------------------------------------------------
# (Each mode's formula: tests/test_traced_coverage_blend.py.) Here what each promises, in 0 to 1.
def combine(mode, m, d):
    return _oanim.brush_dual_combine(MODES.index(mode), m, d)


GRID = [(m, d) for m in (0.0, 0.2, 0.5, 0.7, 1.0) for d in (0.0, 0.3, 0.6, 1.0)]
for i, mode in enumerate(MODES):
    for m, d in GRID:
        assert 0.0 <= _oanim.brush_dual_combine(i, m, d) <= 1.0, (mode, m, d)
for m, d in GRID:
    # Multiply keeps paint only where both are.
    assert close(combine("MULTIPLY", m, d), m * d, 1e-5)
    assert combine("DARKEN", m, d) <= min(m, d) + 1e-6 and combine("LIGHTEN", m, d) >= max(m, d) - 1e-6
    assert combine("ADD", m, d) >= max(m, d) - 1e-6 and combine("SCREEN", m, d) >= max(m, d) - 1e-6
    assert combine("SUBTRACT", m, d) <= m + 1e-6 and combine("LINEAR_BURN", m, d) <= min(m, d) + 1e-6
    assert combine("COLOR_DODGE", m, d) >= m - 1e-6 and combine("COLOR_BURN", m, d) <= m + 1e-6
    # Normal: this layer paints wherever it lays, as well as where the ones below do.
    assert combine("NORMAL", m, d) >= max(m, d) - 1e-6
    # Hard Mix: solid where both lay well, empty where together they lay little.
    if m >= 0.9 and d >= 0.9:
        assert combine("HARD_MIX", m, d) > 0.99
    if m + d <= 0.6:
        assert combine("HARD_MIX", m, d) < 0.01
# Every mode leaves nothing where neither lays; Height gathers faint paint below where this layer lays little (its low
# ground as the paper's high), and full paint stays full.
for i, mode in enumerate(MODES):
    assert _oanim.brush_dual_combine(i, 0.0, 0.0) == 0.0, mode
assert combine("HEIGHT", 0.3, 0.3) > combine("HEIGHT", 0.3, 1.0)
assert combine("HEIGHT", 1.0, 0.3) == 1.0 and combine("HEIGHT", 1.0, 1.0) == 1.0

# --- Its stamps: its own size, spacing and stream -----------------------------------------------------------------
layer, ps = fresh()
assert stroke([(0.0, 0.5), (200.0, 0.5)], ps) == {"FINISHED"}
alone, seed = stamps()
assert dual_stamps() == [], "no dual tip, no dual stamps"
draw_size = 20.0 * ps

DUAL = {"name": "Round (built-in)", "drawSize": draw_size * 0.5, "spacing": 0.5, "falloff": 0, "antiAliasPx": 0.0,
        "flow": 1.0, "rendering": 2, "jitter": 1.0, "dynamics": "{}"}
layer, ps = fresh(DUAL, 1)
assert stroke([(0.0, 0.5), (200.0, 0.5)], ps) == {"FINISHED"}
line, seed = stamps()
# The line's own stamps are as they were without it.
assert len(line) == len(alone) and all(close(a["x"], b["x"], 1e-5) for a, b in zip(line, alone))
dual = dual_stamps()
# Half the line's width: radius 5, every 2 x 5 x 0.5 = 5 pixels from the start.
assert all(close(t["rx"], 5.0, 1e-3) for t in dual), dual[0]
assert close(dual[0]["x"], 0.0, 1e-3) and all(close(b["x"] - a["x"], 5.0, 1e-3) for a, b in zip(dual, dual[1:]))
assert len(dual) == 41, len(dual)
# Its stream is its own: each stamp turned at random by up to half its jitter either way, the same each time the line is
# drawn.
turns = [t["angle"] for t in dual]
assert all(abs(a) <= 0.5 + 1e-4 for a in turns) and len({round(a, 4) for a in turns}) > len(turns) // 2, turns[:5]
layer, ps = fresh(DUAL, 1)
assert stroke([(0.0, 0.5), (200.0, 0.5)], ps) == {"FINISHED"}
assert [t["angle"] for t in dual_stamps()] == turns, "the same line, the same turns"

# --- Multiply: the line shows only where the dual tip lays too ---------------------------------------------------
DUAL["jitter"] = 0.0
layer, ps = fresh(DUAL, 1)
stroke([(0.0, 0.5), (200.0, 0.5)], ps)
# Where both lay fully, the line as it would be alone: its opacity (0.8) taken once, over the shape both make.
r, g, b, a = pixel(layer, ps, 100.0, 0.5)
assert close(a, 0.8, Q) and close(r, 0.8, Q), (r, g, b, a)
assert pixel(layer, ps, 100.0, 8.5)[3] == 0.0, "the line alone (past the dual tip's radius) leaves nothing"

# --- Subtract: the dual tip cuts the middle out ----------------------------------------------------------------------
layer, ps = fresh(DUAL, 3)
stroke([(0.0, 0.5), (200.0, 0.5)], ps)
assert pixel(layer, ps, 100.0, 0.5)[3] == 0.0
assert close(pixel(layer, ps, 100.0, 8.5)[3], 0.8, Q), pixel(layer, ps, 100.0, 8.5)

# --- Normal: a wider dual tip paints past the line, in the line's colour ------------------------------------------
WIDE = dict(DUAL, drawSize=draw_size * 2.0, spacing=0.1)
layer, ps = fresh(WIDE, 0)
stroke([(0.0, 0.5), (200.0, 0.5)], ps)
r, g, b, a = pixel(layer, ps, 100.0, 15.5)
assert close(a, 0.8, Q) and close(r, 0.8, Q) and g < Q, (r, g, b, a)
# Where both lay, m + d - md of the coverages and then the opacity: never past the line's opacity.
assert close(pixel(layer, ps, 100.0, 0.5)[3], 0.8, Q), pixel(layer, ps, 100.0, 0.5)

# --- Live: painting sample by sample comes out as painting at once ------------------------------------------------
path = [(10.0 + 4.0 * i, 30.0 * math.sin(i * 0.15)) for i in range(50)]
layer, ps = fresh(dict(DUAL, spacing=0.3), 0)
stroke(path, ps)
at_once = [pixel(layer, ps, x + 0.5, y + 0.5) for x in range(0, 220, 3) for y in range(-45, 45, 3)]
layer, ps = fresh(dict(DUAL, spacing=0.3), 0)
stroke(path, ps, live=True)
live = [pixel(layer, ps, x + 0.5, y + 0.5) for x in range(0, 220, 3) for y in range(-45, 45, 3)]
assert any(p[3] > 0 for p in live)
assert live == at_once, "live and at once differ"

print("test_traced_dual: all passed")
