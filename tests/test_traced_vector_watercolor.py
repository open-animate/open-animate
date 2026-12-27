"""Watercolour on vector lines (gpu/traced_line.hh): a Traced line that has a water edge or a dual tip is painted on the
CPU as a raster layer's stroke is, its stamps laid on its setup line and carried onto the line shown, into a picture of
its own that the drawing lays in its place among its shapes. Vector lines don't mix: one set to Smudge or Blend is plain
stamps, and a painted one takes nothing up from the lines under it. A redraw keeps the pictures of lines that haven't
changed, and a line under one changing paints only that one again.

Run with:  OpenAnimate --background --python tests/test_traced_vector_watercolor.py
"""

import atexit
import json
import os
import re
import shutil
import tempfile
import zipfile

import oanim
from oanim import _oanim

wm, ops = oanim.wm, oanim.ops
Q = 1.0 / 255.0


def tool(setting, value):
    assert ops.brush.setting_set(setting=setting, value=str(value), target="TOOL") == {"FINISHED"}, (setting, value)


def brush(ps, color, width_px=20.0, **extra):
    ops.draw.preset_load(name="Ink")
    tool("stabilizeWindow", 0)
    wm.set_draw(line_width=width_px * ps, line_color=color)
    base = {"dynamics": "{}", "spacing": 0.1, "falloff": 0, "antiAliasPx": 1.5, "flow": 1.0, "jitter": 0.0,
            "roundness": 1.0, "rendering": 2, "blend": 0, "drawStartTaper": 0.0, "drawEndTaper": 0.0,
            "stabilizeWindow": 0, "stabilizeSettle": 0, "stabilizeBySpeed": 0, "sharpenCorners": 0,
            "rasterMode": 0, "rasterStrength": 0.5, "rasterWetness": 0.5, "rasterPull": 0.5, "rasterBlur": 0.5,
            "rasterBlurFollows": 0, "rasterBlurSmooth": 0, "waterEdge": 0, "waterEdgeSize": 0.4,
            "waterEdgeOpacity": 0.1, "waterEdgeDarkness": 0.0, "waterEdgeBlur": 0.0, "waterEdgeOnLift": 0,
            "waterEdgeVector": 1,
            "waterEdgeSmooth": 0, "waterEdgeStrength": 1.0, "waterEdgeVividness": 0.0, "dual": "null"}
    base.update(extra)
    for k, v in base.items():
        tool(k, v)


def fresh(raster):
    ops.wm.read_homefile(confirmed="1")
    doc = oanim.data.document
    doc.frame_current = 0
    assert (ops.layer.new_raster() if raster else ops.layer.new()) == {"FINISHED"}
    return oanim.data.layers.active, 2.0 / doc.height


def stroke(points, ps):
    rows = ["%r,%r,1.0,%r" % (x * ps, y * ps, 0.012 * i) for i, (x, y) in enumerate(points)]
    assert ops.draw.stroke(samples=";".join(rows), pixel=ps) == {"FINISHED"}


def raster_pixel(layer, ps, x, y):
    return layer.raster_pixel((x + 0.5) * ps, (y + 0.5) * ps)


COUNTS = []
GRID = [(x, y) for x in range(-10, 230, 3) for y in range(-50, 50, 3)]


def both(lines):
    """Each (brush settings, colour, points) drawn on a raster layer and on a vector layer: the raster layer's pixels,
    and the vector layer's pictures, each its own and all laid over each other, at GRID."""
    layer, ps = fresh(True)
    for extra, color, points in lines:
        brush(ps, color, **extra)
        stroke(points, ps)
    raster = [raster_pixel(layer, ps, x, y) for x, y in GRID]
    layer, ps = fresh(False)
    COUNTS.clear()
    for extra, color, points in lines:
        # (Continuous Spraying only keeps every point of the path here: the stamps are the raster stroke's exactly.)
        brush(ps, color, continuousSpray=1, **extra)
        stroke(points, ps)
        COUNTS.append(len(layer.points))
    pictures = _oanim.traced_line_pictures(layer.id)
    own = [[_oanim.traced_line_picture_pixel(i, x, y) for x, y in GRID] for i in range(len(pictures))]
    over = [_oanim.traced_line_picture_pixel(-1, x, y) for x, y in GRID]
    return raster, pictures, own, over, layer


def same(a, b, what, tolerance=4 * Q):
    worst = max(max(abs(p - q) for p, q in zip(u, v)) for u, v in zip(a, b))
    assert worst <= tolerance, (what, worst)
    assert any(u[3] > 0.05 for u in a), (what, "nothing painted")


WAVE = [(10.0 + 4.0 * i, 30.0 * (((i % 20) - 10) / 10.0) ** 2 - 15.0) for i in range(50)]
ACROSS = [(100.0 + 0.5 * i, -45.0 + 2.0 * i) for i in range(46)]

# --- A plain Traced line stays stamps: nothing painted ---------------------------------------------------------------
_r, pictures, _o, _v, _l = both([({}, (1.0, 0.0, 0.0, 0.8), WAVE)])
assert pictures == [], pictures

# --- A water edge, a dual tip: painted as on a raster layer --------------------------------------------------------
DUAL = json.dumps({"name": "Round (built-in)", "drawSize": 0.5, "spacing": 0.3, "falloff": 0, "antiAliasPx": 0.0,
                   "flow": 1.0, "rendering": 2, "jitter": 0.0, "dynamics": "{}"})
for what, extra in (("water edge", {"waterEdge": 1, "waterEdgeDarkness": 0.5, "waterEdgeBlur": 0.2}),
                    ("smooth water edge", {"waterEdge": 1, "waterEdgeSmooth": 1, "waterEdgeSize": 0.3,
                                           "waterEdgeStrength": 0.8, "waterEdgeVividness": 0.5}),
                    ("dual tip", {"dualMode": 0})):
    if what == "dual tip":
        extra = dict(extra, dual=DUAL.replace('"drawSize": 0.5', '"drawSize": %r' % (40.0 * 2.0 / 1080)))
    raster, pictures, own, over, _l = both([(extra, (0.2, 0.4, 1.0, 0.8), WAVE)])
    assert len(pictures) == 1, (what, pictures)
    same(own[0], raster, what)

# --- Edge on Vector Lines off: only a raster layer gets the edge --------------------------------------------------
EDGE = {"waterEdge": 1, "waterEdgeDarkness": 0.5, "waterEdgeOpacity": 0.6}
BLUE = (0.2, 0.4, 1.0, 0.8)
edged, pictures, _o, _v, _l = both([(EDGE, BLUE, WAVE)])
assert len(pictures) == 1, "on unless switched off, as older brushes are"
raster, pictures, _o, _v, _l = both([(dict(EDGE, waterEdgeVector=0), BLUE, WAVE)])
assert pictures == [], ("the vector line is plain stamps", pictures)
assert raster == edged, "a raster layer keeps its edge"
# Painted for its second tip, the vector line has that and no edge.
TWO = {"dualMode": 0, "dual": DUAL.replace('"drawSize": 0.5', '"drawSize": %r' % (40.0 * 2.0 / 1080))}
plain = both([(TWO, BLUE, WAVE)])[2][0]
off = both([(dict(EDGE, waterEdgeVector=0, **TWO), BLUE, WAVE)])[2][0]
on = both([(dict(EDGE, **TWO), BLUE, WAVE)])[2][0]
assert off == plain and on != plain, "the second tip without the edge"
# Saved with the line, and on in a line saved before the switch.
both([(dict(EDGE, waterEdgeVector=0), BLUE, WAVE), (EDGE, BLUE, ACROSS)])
folder = tempfile.mkdtemp(prefix="edge_vector_")
atexit.register(shutil.rmtree, folder, True)
path = os.path.join(folder, "edges.oanim")
assert ops.wm.save_as_mainfile(filepath=path) == {"FINISHED"}
ops.wm.open_mainfile(filepath=path, confirmed="1")
assert len(_oanim.traced_line_pictures(oanim.data.layers.active.id)) == 1, "one edge kept to raster layers, one not"
older = os.path.join(folder, "older.oanim")
with zipfile.ZipFile(path) as a, zipfile.ZipFile(older, "w") as z:
    for name in a.namelist():
        data = a.read(name)
        z.writestr(name, re.sub(rb'"waterEdgeVector": ?(true|false),?', b"", data) if name.endswith(".json") else data)
ops.wm.open_mainfile(filepath=older, confirmed="1")
assert len(_oanim.traced_line_pictures(oanim.data.layers.active.id)) == 2, "older lines keep their edges"
tool("waterEdgeVector", 1)

# --- Smudge and Blend don't mix on a vector line: plain stamps, nothing painted -------------------------------------
for extra in ({"rasterMode": 1}, {"rasterMode": 2, "rasterStrength": 0.3}):
    _r, pictures, _o, _v, _l = both([(extra, (0.2, 0.4, 1.0, 0.8), WAVE)])
    assert pictures == [], (extra, pictures)
# A painted one set to Smudge, across a red line, takes none of it up: the same picture as alone.
LINES = [({"waterEdge": 1}, (1.0, 0.0, 0.0, 1.0), WAVE),
         ({"waterEdge": 1, "rasterMode": 1, "rasterStrength": 0.4, "rasterWetness": 0.3, "rasterPull": 0.7},
          (0.0, 0.2, 1.0, 1.0), ACROSS)]
own = both(LINES)[2]
alone = both([LINES[1]])[2][0]
assert any(p[3] > 0.05 for p in alone), "painted where it crosses"
assert own[1] == alone, "took up the red"
# Painted lines keep theirs when one under them moves.
layer, ps = fresh(False)
for extra, color, points in [({"waterEdge": 1}, (1.0, 0.0, 0.0, 1.0), WAVE),
                             ({"waterEdge": 1}, (0.0, 0.2, 1.0, 1.0), ACROSS)]:
    brush(ps, color, **extra)
    stroke(points, ps)
    if color[0] == 1.0:
        n0 = len(layer.points)
pictures = _oanim.traced_line_pictures(layer.id)
assert len(pictures) == 2
ops.mesh.select_none()
layer.select_points(range(n0))
assert layer.move_points((0.0, 4.0 * 2.0 / 1080))
moved = _oanim.traced_line_pictures(layer.id)
assert moved[0] != pictures[0] and moved[1] == pictures[1], "a line over the moved one is kept"

# --- A water edge leaves the line's paper as printed ---------------------------------------------------------------
# Printed once through the line, the paper goes on after the edge: the edge pools and rims the line's shape, never the
# paper's pale flecks (the reference's watercolor brushes keep their paper as crisp as with no edge; pooling the flecks
# lifted a line's ink from 0.49 to 0.56 and flattened its paper). Well inside the line, where no edge reaches, a line
# with its edge is the same as without, on a raster layer and as a vector line's picture.
PAPER = {"grain": 1, "grainName": "Charcoal", "grainScale": 0.1, "grainDepth": 0.6, "grainMode": 1,
         "grainEachStamp": 0, "grainRolling": 0, "grainOffset": 0}
STRAIGHT = [(10.0 + 4.0 * i, 0.0) for i in range(50)]
GRID[:] = [(x, y) for x in range(40, 180) for y in range(-6, 7)]
plain = both([(dict(PAPER, width_px=30.0), (0.2, 0.4, 1.0, 0.8), STRAIGHT)])[0]
assert len({round(p[3], 2) for p in plain}) > 10, "the paper shows"
for what, extra in (("water edge", {"waterEdge": 1, "waterEdgeDarkness": 0.5}),
                    ("smooth water edge", {"waterEdge": 1, "waterEdgeSmooth": 1, "waterEdgeSize": 0.3,
                                           "waterEdgeStrength": 0.8, "waterEdgeVividness": 0.5})):
    raster, pictures, own, _v, _l = both([(dict(PAPER, width_px=30.0, **extra), (0.2, 0.4, 1.0, 0.8), STRAIGHT)])
    assert len(pictures) == 1, (what, pictures)
    same(raster, plain, what, 2 * Q)
    same(own[0], plain, what + " (vector)", 4 * Q)

print("test_traced_vector_watercolor: all passed")
