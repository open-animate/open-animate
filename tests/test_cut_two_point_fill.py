"""A fill of two points (a leaf: two corners joined by two bent sides) keyed squashed, turned over or stretched keeps a bite
out of it, a hole in it and paint added to it where they are in it: its two points say how it is moved and turned, but only
its bent sides that it is flatter, or the other way up. So does one whose points lie in a row under an arch. What was put in
stayed as high as it was in a fill squashed flat, and at the other side of one turned over.

Run with:  OpenAnimate --background --python tests/test_cut_two_point_fill.py
"""

import math

import oanim

doc, layers, ops, wm = oanim.data.document, oanim.data.layers, oanim.ops, oanim.wm
FIN = {'FINISHED'}
RED = (0.9, 0.3, 0.2, 1.0)


def line(ax, ay, bx, by, count=40):
    return [(ax + (bx - ax) * i / (count - 1), ay + (by - ay) * i / (count - 1)) for i in range(count)]


def stroke(mode, points, size=0.12):
    ops.wm.tool_draw(mode=mode)
    wm.set_draw(fill_size=size, stabilize_window=0, fill_color=RED)
    rows = ";".join("%r,%r,1.0,%r" % (x, y, 0.008 * i) for i, (x, y) in enumerate(points))
    assert ops.draw.stroke(samples=rows, pixel=repr(2.0 / 1080)) == FIN
    ops.mesh.select_none()


def fresh(kind):
    assert ops.wm.read_homefile(confirmed="1") == FIN
    doc.frame_current = 0
    doc.auto_key = True
    layer = layers.active
    if kind == "leaf":
        for _ in range(2):
            layer.add_curve([(-0.4, 0.0), (0.4, 0.0)])
        sides = ((0, 0, "OUT", -0.2, 0.45), (0, 1, "IN", 0.2, 0.45), (1, 0, "OUT", -0.2, -0.45), (1, 1, "IN", 0.2, -0.45))
    else:
        layer.add_curve([(-0.4, 0.0), (0.4, 0.0), (0.1, 0.0)], closed=True, fill=True)
        sides = ((0, 0, "OUT", -0.3, 0.6), (0, 1, "IN", 0.3, 0.6), (0, 1, "OUT", 0.3, 0.0), (0, 2, "IN", 0.2, 0.0),
                 (0, 2, "OUT", 0.0, 0.0), (0, 0, "IN", -0.2, 0.0))
    for c, i, side, x, y in sides:
        layer.place_handle(c, i, side, (x, y), True)
    if kind == "leaf":
        # Two lines between the same two places, joined into one fill of two points.
        ops.mesh.select_all()
        assert ops.mesh.merge_by_distance(distance=".001") == FIN
        assert layer.point_count == 2 and layer.shape_count == 1
    layer.set_shape_style(0, fill=RED, has_fill=True)
    ops.mesh.select_none()
    return layer


def places(layer, frame):
    """Every point on `frame`, and every handle's end."""
    doc.frame_current = frame
    points, out = [p[:2] for p in layer.points], []
    for c in range(layer.curve_count):
        for p, (_, *ends) in zip(layer.curve_points(c), layer.curve_handles(c)):
            out += [points[p], *ends]
    doc.frame_current = 0
    return out


WAYS = {
    "turned": (lambda: ops.mesh.rotate(angle="90"), lambda x, y: (-y, x)),
    "squashed": (lambda: ops.mesh.resize(scale_x="1", scale_y=".2"), lambda x, y: (x, 0.2 * y)),
    "turned over": (lambda: ops.mesh.resize(scale_x="-1", scale_y="1"), lambda x, y: (-x, y)),
    "stretched": (lambda: ops.mesh.resize(scale_x=".5", scale_y="1.5"), lambda x, y: (0.5 * x, 1.5 * y)),
}
for kind in ("leaf", "arch"):
    for name, mode, points in (("a bite", "FILL_ERASER", line(0.0, 0.5, 0.0, 0.25)),
                               ("a hole", "FILL_ERASER", line(-0.02, 0.15, 0.02, 0.15, 5)),
                               ("paint added", "FILL_PEN", line(0.0, 0.3, 0.0, 0.5))):
        for way, (do, to) in WAYS.items():
            layer = fresh(kind)
            doc.frame_current = 12
            ops.mesh.select_all()
            assert do() == FIN
            ops.mesh.select_none()
            # (Turned about its own middle.)
            here, there = places(layer, 0)[0], places(layer, 12)[0]
            by = [there[k] - to(*here)[k] for k in (0, 1)]
            before = set(layer.point_ids)
            stroke(mode, points, 0.08)
            assert layer.shape_count == 1 and set(layer.point_ids) - before, (kind, name)
            for p, q in zip(places(layer, 0), places(layer, 12)):
                want = [to(*p)[k] + by[k] for k in (0, 1)]
                assert math.dist(want, q) < 4e-3, (kind, name, way, p, "is at", q, "not", want)

# --- The point between an arch's ends slid along their row, no side bending: what is in it goes along less the higher it is,
# not all of it the whole way ---------------------------------------------------------------------------------------------
for name, mode, points, most in (("a hole", "FILL_ERASER", line(-0.02, 0.15, 0.02, 0.15, 5), 0.15),
                                 ("a bite", "FILL_ERASER", line(0.0, 0.5, 0.0, 0.25), 0.1)):
    layer = fresh("arch")
    doc.frame_current = 12
    layer.set_point(2, (-0.15, 0.0))
    doc.frame_current = 0
    ids = set(layer.point_ids)
    stroke(mode, points, 0.08)
    new = [i for i, p in enumerate(layer.point_ids) if p not in ids]
    assert new, name
    here = [layer.points[i][:2] for i in new]
    doc.frame_current = 12
    there = [layer.points[i][:2] for i in new]
    off = max(math.dist(p, q) for p, q in zip(here, there))
    assert off < most, (name, "went all the way along with one point of the row", off)
    doc.frame_current = 0

print("Cut two point fill tests passed", flush=True)
