"""The smooth widths sweep's fixes: points put in on a line take the width it showed there, however many go in at
once (Subdivide's cuts, the Stroke Eraser's two ends in one segment), by distance along the line, not the curve's
parameter (the eraser), where a sub shape crosses a line (the shape tree's new places), and on every frame its widths
are keyed (a split into an animated line).

Run with:  OpenAnimate --background --python tests/test_width_sweep_fixes.py
"""

import math

import oanim

ops = oanim.ops
wm = oanim.wm
pixel = 2.0 / oanim.data.document.height


def fresh():
    ops.wm.read_homefile(confirmed="1")
    ops.layer.new()
    return oanim.data.layers.active


def set_radii(layer, radii):
    every = range(layer.point_count)
    for i, r in enumerate(radii):
        layer.select_points(every, False)
        layer.select_points([i])
        layer.mean_radius = r
    layer.select_points(every, False)


def line(points, radii):
    layer = fresh()
    layer.add_curve(points)
    set_radii(layer, radii)
    return layer


def width_near(widths, p):
    """The width at the outline's place nearest p."""
    best = (1e9, 0.0)
    for a, b in zip(widths, widths[1:]):
        dx, dy = b[0] - a[0], b[1] - a[1]
        length2 = dx * dx + dy * dy
        t = 0.0 if length2 < 1e-20 else max(0.0, min(1.0, ((p[0] - a[0]) * dx + (p[1] - a[1]) * dy) / length2))
        d = math.hypot(p[0] - (a[0] + dx * t), p[1] - (a[1] + dy * t))
        if d < best[0]:
            best = (d, a[2] + (b[2] - a[2]) * t)
    return best[1]


def new_points(layer, old):
    return [i for i in range(layer.point_count)
            if all(math.hypot(layer.points[i][0] - p[0], layer.points[i][1] - p[1]) > 1e-6 for p in old)]


# --- Subdivide's cuts each take the width shown before any of them ---------------------------------------------------
layer = line([(0.0, 0.0), (0.1, 0.0), (0.2, 0.0)], [0.2, 1.0, 0.2])
before = layer.shape_widths(0, 128)
old = list(layer.points)
layer.select_points(range(layer.point_count))
assert ops.mesh.subdivide(number_cuts="3") == {"FINISHED"}
added = new_points(layer, old)
assert len(added) == 6, added
for i in added:
    assert abs(layer.radii[i] - width_near(before, layer.points[i])) < 0.003, (layer.points[i], layer.radii[i])

# --- The eraser's two ends in one segment keep the widths shown there ------------------------------------------------
layer = line([(i * 0.1 - 0.2, 0.0) for i in range(5)], [1.0, 1.0, 0.1, 1.0, 1.0])
layer.set_shape_style(0, line_width=0.03)
before = layer.shape_widths(0, 128)
old = list(layer.points)
ops.wm.tool_draw(mode="STROKE_ERASER")
wm.set_draw(fill_size=0.02)
rows = ["%f,%f,1.0,%f" % (-0.05, -0.4 + 0.8 * i / 59.0, i / 118.0) for i in range(60)]
assert ops.draw.stroke(samples=";".join(rows), pixel=pixel) == {"FINISHED"}
added = new_points(layer, old)
assert layer.curve_count == 2 and len(added) == 2, (layer.curve_count, added)
for i in added:
    assert abs(layer.radii[i] - width_near(before, layer.points[i])) < 0.005, (layer.points[i], layer.radii[i])

# --- The eraser reads the width by distance: two lines that look alike are cut alike ---------------------------------
ends = {}
for bunched in (False, True):
    layer = line([(0.0, 0.0), (0.2, 0.0)], [0.1, 1.0])
    layer.set_shape_style(0, line_width=0.1)
    if bunched:
        # Still straight, the parameter bunched toward the far end.
        layer.move_handle(0, 0, "OUT", (0.19, 0.0))
        layer.move_handle(0, 1, "IN", (0.199, 0.0))
    ops.wm.tool_draw(mode="STROKE_ERASER")
    wm.set_draw(fill_size=0.04, use_pressure=False)
    rows = ["%f,%f,1.0,%f" % (0.169 + 0.004 * i / 9.0, 0.0575, i * 0.01) for i in range(10)]
    assert ops.draw.stroke(samples=";".join(rows), pixel=pixel) == {"FINISHED"}
    ends[bunched] = max(p[0] for p in layer.points)
assert abs(ends[False] - ends[True]) < 0.005, ends

# --- Where a sub shape cuts a line, the new place takes the width shown there ----------------------------------------
ops.wm.read_homefile(confirmed="1")
layer = oanim.data.layers.active
assert layer.add_primitive("BOX", [(0.0, 0.0), (1.0, 1.0)], fill=True)
assert layer.add_primitive("CIRCLE", [(0.65, 0.1), (1.45, 0.9)], fill=True)
if layer.shape_runs(0)[0][0][0] != 0:
    circle = layer.shape_ids[0]
    ops.mesh.shape_parent_set(shape=str(circle), parent=str(layer.shape_ids[1]))
    ops.mesh.shape_parent_set(shape=str(circle))
ops.mesh.select_none()
square = layer.shape_runs(0)[0][0][0]
for p in layer.curve_points(square):
    layer.select_points(range(layer.point_count), False)
    layer.select_points([p])
    layer.mean_radius = 1.0 if layer.points[p][1] < 0.5 else 0.1
layer.select_points(range(layer.point_count), False)
before = layer.shape_widths(0, 128)
ids = layer.shape_ids
assert ops.mesh.shape_parent_set(shape=str(ids[1]), parent=str(ids[0])) == {"FINISHED"}
assert ops.mesh.shape_op_set(shape=str(ids[1]), op="SUBTRACT") == {"FINISHED"}
placed = [n for loop in layer.shape_tree(0)["loops"] for n in loop["nodes"] if n["point"] == -1 and n["shape"] == 0]
assert placed
for n in placed:
    assert abs(n["radius"] - width_near(before, n["pos"])) < 0.01, (n["pos"], n["radius"], width_near(before, n["pos"]))

# --- A point split into a line whose widths are keyed follows them on every keyed frame ------------------------------
doc = oanim.data.document
for split_frame in (0, 10):
    layer = line([(i * 0.1, 0.0) for i in range(5)], [1.0] * 5)
    doc.auto_key = True
    doc.frame_current = 10
    set_radii(layer, [1.0, 1.0, 0.1, 1.0, 1.0])
    ops.mesh.select_none()
    shown = {}
    for f in (0, 10):
        doc.frame_current = f
        shown[f] = layer.shape_widths(0, 128)
    doc.frame_current = split_frame
    p = layer.split_segment(0, 1, 0.5)
    ops.mesh.select_none()
    for f in (0, 10):
        doc.frame_current = f
        assert abs(layer.radii[p] - width_near(shown[f], layer.points[p])) < 0.01, \
            (split_frame, f, layer.radii[p], width_near(shown[f], layer.points[p]))

print("width sweep fixes: ok")
