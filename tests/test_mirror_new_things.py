"""With Mirror X on: what the Fill Bucket fills is filled on the other side too, under its lines; a copy pasted in place has an
image of its own, to move with; the Bezier Pen going on from a line in another look leaves the line there as it was on both
sides; Separate Fills and Connect Lines work on both sides; a point several lines pass through, or one line twice, bends each
of them as on this side; and F between the ends of a moving line bends the two sides alike on every frame.

Run with:  OpenAnimate --background --python tests/test_mirror_new_things.py
"""
import json
import math
import os
import tempfile
import zipfile

import oanim
from oanim import _oanim

ops, layers, wm, doc = oanim.ops, oanim.data.layers, oanim.wm, oanim.data.document
DONE = {"FINISHED"}


def fresh(*lines, **curve):
    """A drawing with Mirror X on and each of `lines` on its right side, and so on its left one too."""
    assert ops.wm.read_homefile(confirmed="1") == DONE
    doc.frame_current = 0
    assert ops.layer.mirror_x_set(on="1") == DONE
    for line in lines:
        layers.active.add_curve(line, closed=curve.get("closed", False), fill=curve.get("fill", False))
        ops.mesh.select_all()  # (A step of its own, which is when its image is made.)
        ops.mesh.select_none()
    return layers.active


def segments(layer):
    """Every segment: its ends and where its handles reach."""
    out = []
    for c in range(layer.curve_count):
        at = [layer.points[p][:2] for p in layer.curve_points(c)]
        reach = [(ends[0], ends[1]) for _, *ends in layer.curve_handles(c)]
        n = len(at)
        for i in range(n if layer.curve_closed(c) else n - 1):
            j = (i + 1) % n
            out.append((at[i], reach[i][1][:2], reach[j][0][:2], at[j]))
    return out


def mirrored(layer):
    """How far the segment least like any other's reflection is from one. (One along the axis is both sides': it bends one way.)"""
    all_, worst = segments(layer), 0.0
    for a in all_:
        if abs(a[0][0]) < 1e-4 and abs(a[3][0]) < 1e-4:
            continue
        flip = [(-x, y) for x, y in a]
        worst = max(worst, min(max(math.dist(p, q) for p, q in zip(way, b)) for b in all_ for way in (flip, flip[::-1])))
    return worst


def near(x, y):
    layer = layers.active
    return min(range(layer.point_count), key=lambda i: math.dist(layer.points[i][:2], (x, y)))


def click(x, y):
    assert _oanim.pen_press(x, y, 500.0, False, False)
    _oanim.pen_release(False)


def check(what, curves=None, shapes=None):
    layer = layers.active
    assert mirrored(layer) < 2e-3, (what, "the two sides differ by", mirrored(layer), segments(layer))
    each = [sum(1 for p in layer.points if side * p[0] > 1e-4) for side in (1, -1)]
    assert each[0] == each[1], (what, "points joined on one side only", each)
    assert curves is None or layer.curve_count == curves, (what, layer.curve_count)
    assert shapes is None or layer.shape_count == shapes, (what, layer.shape_count)


def pick(*places):
    ops.mesh.select_none()
    layers.active.select_points([near(*p) for p in places])


def right():
    ops.mesh.select_none()
    layers.active.select_points([i for i, p in enumerate(layers.active.points) if p[0] > 1e-4])


def shapes_like():
    """How many segments each shape has, those of the right side and those of the left one."""
    layer, out = layers.active, {1: [], -1: []}
    for s in range(layer.shape_count):
        runs = [e for run in layer.shape_runs(s) for e in run]
        at = [layer.points[layer.curve_points(c)[k]][0] for c, k in runs]
        out[1 if sum(at) > 0 else -1].append(len(runs))
    return out[1], out[-1]


BOX = [(0.3, -0.3), (0.9, -0.3), (0.9, 0.3), (0.3, 0.3)]

# --- A copy pasted in place, then moved: its image goes with it, the first line's stays ------------------------------------------
fresh([(0.3, 0.2), (0.5, 0.5), (0.7, 0.2)])
right()
assert ops.mesh.copy() == DONE and ops.mesh.paste() == DONE
assert layers.active.point_count == 12, ("an image of the copy's own", layers.active.point_count)
assert ops.mesh.translate(move_x="0.5", move_y="-0.4") == DONE
check("a copy pasted and moved", curves=4, shapes=4)

# --- The Fill Bucket: both sides filled, each fill under the lines -------------------------------------------------------------
layer = fresh(BOX, closed=True)
assert layer.shape_count == 2, layer.shape_count
assert ops.draw.fill_bucket(x=repr(960 + 0.6 * 540), y="540") == DONE
check("the bucket", shapes=4)
a, b = shapes_like()
assert a == b and len(a) == 2, ("both sides filled", a, b)
layer = layers.active
under = [sum(layer.points[p][0] for c in {c for run in layer.shape_runs(s) for c, _ in run} for p in layer.curve_points(c))
         for s in range(2)]
assert min(under) < 0 < max(under), ("the two fills under the lines", under)

# --- Two lines joined in a T, the pen going on in another look: the line there grows on neither side -------------------------------
fresh([(0.3, 0.4), (0.6, 0.42), (0.9, 0.4)], [(0.62, 0.3), (0.6, 0.0), (0.62, -0.2)])
pick((0.6, 0.42), (0.62, 0.3))
assert ops.mesh.merge() == DONE
ops.wm.tool_draw(mode="PEN")
wm.set_draw(line_width=0.015, line_color=(1.0, 0.0, 0.0, 1.0), fill=False)
pick((0.62, -0.2))
click(0.8, -0.6)
click(1.2, -0.6)
a, b = shapes_like()
assert sorted(a) == sorted(b), ("the line there grew on one side only", a, b)

# --- Separate Fills ------------------------------------------------------------------------------------------------------------
fresh(BOX, [(0.5, -0.1), (0.7, -0.1), (0.7, 0.1), (0.5, 0.1)], closed=True, fill=True)
right()
assert ops.mesh.join_fills() == DONE and layers.active.shape_count == 2, layers.active.shape_count
right()
assert ops.mesh.separate_fills() == DONE
assert layers.active.shape_count == 4, ("separated on both sides", layers.active.shape_count)
a, b = shapes_like()
assert sorted(a) == sorted(b), (a, b)

# --- Connect Lines, one of the lines starting on the axis ------------------------------------------------------------------------
fresh([(0.0, -0.7), (0.3, -0.32)], [(0.36, -0.2), (0.5, 0.0), (0.4, 0.3)])
layer = layers.active
layer.select_points([i for i, p in enumerate(layer.points) if p[0] > -1e-4])
assert ops.mesh.connect_lines(max_gap="0.2", trim="0", fill="0") == DONE
check("lines connected from the axis", shapes=2)

# --- A point passed twice (a figure 8), turned; and one a second line goes through, moved -----------------------------------------
fresh([(0.55, 0.15), (0.41, 0.34), (0.19, 0.26), (0.19, 0.03), (0.41, -0.04)], closed=True, fill=True)
pick((0.19, 0.03), (0.55, 0.15))
assert ops.mesh.merge() == DONE
right()
assert ops.mesh.rotate(angle="35") == DONE
check("a figure 8 turned")

fresh([(0.3, -0.3), (0.4, 0.1), (0.8, 0.2), (1.0, -0.2)])
ops.wm.tool_draw(mode="PEN")
for p in ((0.4, 0.1), (0.8, 0.2), (0.6, 0.6)):
    click(*p)
ops.mesh.select_none()
pick((0.8, 0.2))
assert ops.mesh.translate(move_x="0.1", move_y="-0.1") == DONE
check("a shared point moved")

# --- F between the ends of a line that moves -----------------------------------------------------------------------------------
for frame in (5, 10):
    layer = fresh([(0.13, -0.33), (0.26, -0.44), (0.39, -0.38), (0.53, -0.1)])
    doc.frame_current = 10
    pick((0.26, -0.44), (0.53, -0.1))
    assert ops.mesh.translate(move_x="0.2", move_y="0.3") == DONE
    doc.frame_current = frame
    layer = layers.active
    line = max(range(layer.curve_count), key=lambda c: layer.points[layer.curve_points(c)[0]][0])
    ends = layer.curve_points(line)
    ops.mesh.select_none()
    layer.select_points([ends[0], ends[-1]])
    assert ops.mesh.make_segment() == DONE
    for f in (0, 3, 5, 8, 10):
        doc.frame_current = f
        assert mirrored(layers.active) < 2e-3, ("joined on frame", frame, "shown on", f, mirrored(layers.active))

# --- E from the middle of a line: the new piece is drawn on the other side too, on one layer and on a pair of them -----------------
def pair():
    """Two layers, _L and _R, each the other's side."""
    assert ops.wm.read_homefile(confirmed="1") == DONE
    doc.frame_current = 0
    layers.active.name = "Art_L"
    ops.layer.new()
    layers.active.name = "Art_R"
    assert ops.layer.mirror_x_set(on="1") == DONE
    return layers.active


def drawn():
    """How many segments the shapes of each layer draw."""
    return [[sum(len(run) for run in layer.shape_runs(s)) for s in range(layer.shape_count)] for layer in layers.all()]


for two in (False, True):
    pair() if two else fresh()
    layers.active.add_curve([(0.2, -0.2), (0.4, 0.1), (0.7, 0.1)])
    ops.mesh.select_all()
    pick((0.4, 0.1))
    _oanim.layer_extrude_selected(layers.active.id)
    assert ops.mesh.translate(move_x="0.1", move_y="0.3") == DONE
    assert drawn() == ([[3], [3]] if two else [[3, 3]]), ("a piece drawn on from the middle", two, drawn())

# --- On a pair, a stroke begun and ended slowly up to a line's middle; and the pen along a line in another look: one on each layer ----
pair()
layers.active.add_curve([(0.2, 0.4), (0.6, 0.2), (0.9, 0.5)])
ops.mesh.select_all()
ops.mesh.select_none()
ops.wm.tool_draw(mode="FREEHAND")
wm.set_draw(line_width=0.04, fill=False, weld=True, stabilize_window=0)
path = []
for i in range(120):
    t = i / 119
    t = t * t * (3 - 2 * t)
    path.append((0.3 + 0.3 * t - 0.4 * 4 * t * (1 - t), -0.5 + 0.7 * t))
path = [path[0]] * 10 + path
assert ops.draw.stroke(samples=";".join("%r,%r,.7,%r" % (*p, .01 * i) for i, p in enumerate(path)), pixel=1 / 540) == DONE
ops.mesh.select_all()
assert [layer.curve_count for layer in layers.all()] == [2, 2], [layer.curve_count for layer in layers.all()]

pair()
layers.active.add_curve([(0.14, 0.31), (0.34, 0.35), (0.54, 0.39)])
ops.mesh.select_all()
ops.mesh.select_none()
ops.wm.tool_draw(mode="PEN")
wm.set_draw(line_width=0.01, line_color=(0, 0, 1, 1), fill=False)
click(0.14, 0.31)
click(0.34, 0.35)
ops.mesh.select_all()
assert drawn()[0] and sorted(drawn()[0]) == sorted(drawn()[1]), ("the pen over a line in another look", drawn())
assert [layer.shape_count for layer in layers.all()] == [2, 2], drawn()
# Each shape is on the same one of the lines there, on both layers.
saved = os.path.join(tempfile.mkdtemp(prefix="oanim_mirror_new_"), "pair.oanim")
assert ops.wm.save_copy(filepath=saved) == DONE
with zipfile.ZipFile(saved) as z:
    kept = json.loads(z.read("document.json"))["document"]["layers"]
on = [[shape["edges"] for shape in layer["drawing"]["shapes"]] for layer in kept if layer.get("drawing", {}).get("shapes")]
assert len(on) == 2 and on[0] == on[1] and on[0][0] != on[0][1], ("on the same lines", on)


# A circle's points are Align on both sides: a handle turned later, Mirror X off, keeps its image's line smooth too.
layer = fresh()
assert layer.add_primitive("CIRCLE", [(.2, .1), (.6, .5)], fill=True)
ops.mesh.select_all()
assert layer.curve_count == 2
assert ops.layer.mirror_x_set(on="0") == DONE
for c in (0, 1):
    p = layer.curve_points(c)[1]
    x, y = layer.points[p][:2]
    layer.place_handle(c, 1, "OUT", (x + (.05 if c == 0 else -.05), y + .2))
    (ax, ay), (bx, by) = [(q[0] - x, q[1] - y) for q in layer.curve_handles(c)[1][1:]]
    assert abs(ax * by - ay * bx) < 1e-3 * math.hypot(ax, ay) * math.hypot(bx, by), ("a corner", c, (ax, ay), (bx, by))

# A point cut into a side that moves (the Knife): neither side changes on any frame, cut on frame 0 or in Edit Frame 0.
for frame in (0, 10):
    layer = fresh([(.1, -.3), (.6, -.3), (.6, .3), (.1, .3)], closed=True, fill=True)
    doc.auto_key = True
    doc.frame_current = 10
    layer.select_points([1, 2])
    assert ops.mesh.rotate(angle="30") == DONE and ops.mesh.translate(move_x=".1", move_y=".05") == DONE
    ops.mesh.select_none()

    def outlines():
        out = {}
        for f in (0, 5, 10):
            doc.frame_current = f
            out[f] = [layer.evaluated_outline(s, 64)[0] for s in (0, 1)]
        return out

    was, count = outlines(), layer.point_count
    doc.frame_current = frame
    if frame:
        wm.set_edit_mode("EDIT_FRAME_0")
    layer.split_segment(0, 2, 0.4)
    ops.mesh.select_all()
    assert layer.point_count == count + 2, layer.point_count
    now = outlines()
    for f in now:
        for s in (0, 1):
            off = max(min(math.dist(p, q) for q in was[f][s]) for p in now[f][s])
            assert off < 0.008, ("cut on", frame, "side", s, "moved on", f, off)

# --- The Fill Bucket between keyed lines: its image goes with the lines on the other side, on every frame ---------------
def area(on=0, pair=False):
    ops.wm.read_homefile(confirmed="1")
    doc = oanim.data.document
    if pair:
        oanim.data.layers.active.name = "Art_R"
        ops.layer.select_none()
        ops.layer.new()
    oanim.data.layers.active.name = "Art_L" if pair else "Art"
    ops.layer.mirror_x_set(on="1")
    oanim.data.layers.active.add_curve([(.15, -.3), (.6, -.3), (.62, .3), (.14, .28)], closed=True, fill=False)
    ops.mesh.select_none()
    if not pair:
        doc.frame_current = 10
        oanim.data.layers.active.select_points([1, 2])
        ops.mesh.rotate(angle="25")
        ops.mesh.translate(move_x=".1", move_y=".06")
        ops.mesh.select_none()
        doc.frame_current = on
        if on:
            oanim.wm.set_edit_mode("EDIT_FRAME_0")
    k = doc.height / 2.0
    assert ops.draw.fill_bucket(x=repr(doc.width / 2 + k * .35), y=repr(k - k * .02), close_gaps="0",
                                sample="ACTIVE") == {"FINISHED"}
    return doc


def bezier(a, b, c, d, t):
    u = 1.0 - t
    return tuple(u * u * u * a[i] + 3 * u * u * t * b[i] + 3 * u * t * t * c[i] + t * t * t * d[i] for i in (0, 1))


def outline(layer, curve):
    points, curves = layer.shown()[:2]
    knots = curves[curve][0]
    return [bezier(points[a[0]][:2], a[2], b[1], points[b[0]][:2], i / 8.0)
            for a, b in zip(knots, knots[1:] + knots[:1]) for i in range(8)]


def is_fill(layer, s):
    style = layer.shape_style(s)
    return style["has_fill"] and not style["has_outline"]


for on in (0, 10):
    doc = area(on)
    for frame in (0, 5, 10):
        doc.frame_current = frame
        art = oanim.data.layers["Art"]
        loops = {is_fill(art, s): [] for s in range(art.shape_count)}
        for s in range(art.shape_count):
            loops[is_fill(art, s)].append(outline(art, art.shapes[s][1][0]))
        assert len(loops[True]) == len(loops[False]) == 2, loops
        for fill in loops[True]:
            off = min(max(min(math.dist(p, q) for q in line) for p in fill) for line in loops[False])
            assert off < 1e-3, (on, frame, off)

# --- A pair's: one fill each (the other side's was mirrored back, onto the line itself) --------------------------------
area(pair=True)
for name in ("Art_L", "Art_R"):
    layer = oanim.data.layers[name]
    assert [is_fill(layer, s) for s in range(layer.shape_count)] == [True, False], (name, layer.shape_count)

print("mirror new things: ok")
