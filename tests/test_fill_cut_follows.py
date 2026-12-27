"""What goes into an animated fill's outline goes on with the fill: the new points of a bite out of its edge, of both halves
where it is cut across, of a hole made wider and of paint added to it, and the corners a sub shape applied to it leaves.
On another keyed frame the fill is the one of frame 0 turned, made smaller or moved as it is there, and between two bones
each has the weights of where it lies. They were put between the points left on either side of them, so the cut fell in on
itself on every other frame, and each half of a fill cut across went with one bone alone. Paint outside the fill goes along
with the part by it, and no further.

Run with:  OpenAnimate --background --python tests/test_fill_cut_follows.py
"""

import math

import oanim

doc, layers, ops, wm = oanim.data.document, oanim.data.layers, oanim.ops, oanim.wm
FIN = {'FINISHED'}
RED = (0.9, 0.3, 0.2, 1.0)


def line(ax, ay, bx, by, count=40):
    return [(ax + (bx - ax) * i / (count - 1), ay + (by - ay) * i / (count - 1)) for i in range(count)]


def stroke(mode, points, size=0.06):
    ops.wm.tool_draw(mode=mode)
    wm.set_draw(fill_size=size, stabilize_window=0, fill_color=RED)
    rows = ";".join("%r,%r,1.0,%r" % (x, y, 0.008 * i) for i, (x, y) in enumerate(points))
    assert ops.draw.stroke(samples=rows, pixel=repr(2.0 / 1080)) == FIN
    ops.mesh.select_none()


def fresh(kind="BOX", whole=True):
    assert ops.wm.read_homefile(confirmed="1") == FIN
    doc.frame_current = 0
    doc.auto_key = True
    layer = layers.active
    layer.key_whole_drawing = whole
    layer.add_primitive(kind, [(-0.4, -0.3), (0.4, 0.3)], fill=True)
    layer.set_shape_style(0, fill=RED)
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


def turned():
    assert ops.mesh.rotate(angle="90") == FIN


def halved():
    assert ops.mesh.resize(scale_x=".5", scale_y=".5") == FIN


WAYS = ((turned, lambda x, y: (-y, x)), (halved, lambda x, y: (x / 2, y / 2)))


def pose(do, frame=12):
    doc.frame_current = frame
    ops.mesh.select_all()
    do()
    ops.mesh.select_none()
    doc.frame_current = 0


def check(layer, way, name, frame=12):
    for i, (p, q) in enumerate(zip(places(layer, 0), places(layer, frame))):
        assert math.dist(way(*p), q) < 2e-3, (name, i, p, "is at", q, "not", way(*p))


DOT = line(0.0, 0.0, 0.04, 0.0, 5)
for kind in ("BOX", "CIRCLE"):
    for whole in (True, False):
        for do, way in WAYS:
            for name, mode, strokes in (
                    ("a hole made wider", "FILL_ERASER", (DOT, line(0.05, 0.03, 0.09, 0.05, 5))),
                    ("a bite", "FILL_ERASER", (line(0.0, 0.4, 0.0, 0.06),)),
                    ("cut across", "FILL_ERASER", (line(0.0, -0.5, 0.0, 0.5),)),
                    ("cut twice", "FILL_ERASER", (line(0.05, -0.5, 0.05, 0.5), line(-0.5, 0.05, 0.5, 0.05))),
                    ("paint added", "FILL_PEN", (line(0.2, 0.2, 0.6, 0.45),)),
                    ("paint in a hole", "FILL_PEN", (line(0.0, 0.03, 0.05, 0.03, 5),))):
                layer = fresh(kind, whole)
                pose(do)
                if name == "paint in a hole":
                    stroke("FILL_ERASER", line(-0.05, 0.0, 0.05, 0.0), 0.12)
                    check(layer, way, (kind, whole, do.__name__, "the hole"))
                before = set(layer.point_ids)
                for points in strokes:
                    stroke(mode, points, 0.08 if mode == "FILL_PEN" else 0.06)
                assert layer.shape_count == 1 and set(layer.point_ids) - before, (kind, name)
                check(layer, way, (kind, whole, do.__name__, name))

# --- Bent out of shape: a corner on the outline stays on the outline as it is there. ---------------------------------------
layer = fresh("CIRCLE")
doc.frame_current = 12
layer.set_point(1, (0.6, 0.1))
layer.place_handle(0, 2, "OUT", (-0.3, 0.7), True)
doc.frame_current = 0


def outline(frame):
    doc.frame_current = frame
    points, out = layer.points, []
    for c in range(layer.curve_count):
        on, sides = layer.curve_points(c), layer.curve_handles(c)
        for i in range(len(on)):
            j = (i + 1) % len(on)
            a, b, c1, d = points[on[i]][:2], sides[i][2], sides[j][1], points[on[j]][:2]
            out += [tuple(a[k] * (1 - t) ** 3 + 3 * b[k] * t * (1 - t) ** 2 + 3 * c1[k] * t * t * (1 - t) + d[k] * t ** 3
                          for k in (0, 1)) for t in (n / 200 for n in range(200))]
    doc.frame_current = 0
    return out


was = {frame: outline(frame) for frame in (0, 12)}
ids = set(layer.point_ids)
stroke("FILL_ERASER", line(0.05, -0.5, 0.05, 0.5))
corners = [i for i, (x, y, *_) in enumerate(layer.points)
           if layer.point_ids[i] not in ids and min(math.dist((x, y), q) for q in was[0]) < 3e-3]
assert len(corners) == 4, corners
doc.frame_current = 12
for i in corners:
    off = min(math.dist(layer.points[i][:2], q) for q in was[12])
    assert off < 5e-3, ("a corner is off the outline by", off)
doc.frame_current = 0

# --- One corner of the fill raised: paint by it goes up about as far, paint at the other end hardly at all. ---------------------
for x, least, most in ((0.35, 0.2, 0.45), (-0.35, -0.15, 0.1)):
    layer = fresh()
    corner = max(range(4), key=lambda i: layer.points[i][0] + layer.points[i][1])
    doc.frame_current = 12
    layer.set_point(corner, (0.4, 0.6))
    doc.frame_current = 0
    ids = set(layer.point_ids)
    stroke("FILL_PEN", line(x, 0.25, x, 0.6), 0.08)
    assert layer.shape_count == 1
    top = [i for i, p in enumerate(layer.points) if layer.point_ids[i] not in ids and p[1] > 0.5]
    assert top, layer.points
    rest = {i: layer.points[i][:2] for i in top}
    doc.frame_current = 12
    for i in top:
        side, by = (layer.points[i][k] - rest[i][k] for k in (0, 1))
        assert least < by < most and abs(side) < 5e-3, ("paint at", rest[i], "goes up", by, "and aside", side)
    doc.frame_current = 0

# --- A fill with hardly any breadth, one corner a little up: paint going off from it isn't sent far off. -------------------------
layer = fresh()
for i, (x, y, *_) in enumerate(layer.points):
    layer.set_point(i, (x, math.copysign(0.004, y)))
corner = max(range(4), key=lambda i: layer.points[i][0] + layer.points[i][1])
doc.frame_current = 12
layer.set_point(corner, (0.4, 0.054))
doc.frame_current = 0
ids = set(layer.point_ids)
stroke("FILL_PEN", line(0.2, 0.0, 0.2, 0.5), 0.04)
assert layer.shape_count == 1
rest = {i: layer.points[i][:2] for i in range(layer.point_count) if layer.point_ids[i] not in ids}
assert max(y for x, y in rest.values()) > 0.4, rest
doc.frame_current = 12
for i, p in rest.items():
    assert math.dist(p, layer.points[i][:2]) < 0.25, ("paint at", p, "is sent to", layer.points[i][:2])
doc.frame_current = 0

# --- Widths keyed: the outline as thin all the way round the bite. ----------------------------------------------------------------
layer = fresh()
wide = layer.radii[0]
doc.frame_current = 12
ops.mesh.select_all()
assert ops.mesh.points_mean_set(what="WIDTH", value="0.4") == FIN
ops.mesh.select_none()
doc.frame_current = 0
stroke("FILL_ERASER", line(0.0, 0.4, 0.0, 0.06))
for frame, width in ((0, wide), (12, 0.4)):
    doc.frame_current = frame
    assert all(abs(r - width) < 1e-4 for r in layer.radii), (frame, list(layer.radii))
doc.frame_current = 0

# --- Between two bones: each new point has the weights of where it lies. ------------------------------------------------------------
for name, mode, points in (("cut across", "FILL_ERASER", line(0.25, -0.4, 0.25, 0.4)),
                           ("a bite", "FILL_ERASER", line(0.25, 0.4, 0.25, 0.0))):
    assert ops.wm.read_homefile(confirmed="1") == FIN
    ops.layer.select_none()
    assert ops.layer.new_bone() == FIN
    rig = layers.active
    for bone, head, tail, parent in (("low", -0.6, 0.0, ""), ("top", 0.0, 0.6, "low")):
        assert ops.armature.bone_add(name=bone, head_x=repr(head), head_y="0", tail_x=repr(tail), tail_y="0", parent=parent) == FIN
    ops.layer.new()
    art = layers.active
    if art.parent is None or art.parent.id != rig.id:
        assert ops.layer.move_to_group(group=str(rig.id)) == FIN
    layers.active = art
    art.add_primitive("BOX", [(-0.5, -0.15), (0.5, 0.15)], fill=True)
    ops.mesh.select_all()
    rig.select_bone("low")
    rig.select_bone("top", extend=True)
    assert ops.weight.automatic() == FIN
    ops.mesh.select_none()
    ops.armature.select_none()
    layers.active = art
    ids, top = art.point_ids, art.bone_weights("top")
    left, right = (max(top[i] for i in range(4) if s * art.points[i][0] > 0) for s in (-1, 1))
    assert right - left > 0.7, (left, right)
    stroke(mode, points, 0.04)
    top = art.bone_weights("top")
    for i, (x, y, *_) in enumerate(art.points):
        if art.point_ids[i] not in ids:
            assert abs(top[i] - (left + (right - left) * (x + 0.5))) < 0.06, (name, "at", (x, y), "has", top[i])

# --- A sub shape applied: the corners the two leave go along with them. -----------------------------------------------------------------
for op, smoothing in (("UNION", 0.0), ("SUBTRACT", 0.0), ("INTERSECT", 0.0), ("UNION", 0.08), ("SUBTRACT", 0.08)):
    for do, way in WAYS:
        layer = fresh()
        parent = layer.shape_ids[0]
        layer.add_primitive("CIRCLE", [(0.1, -0.25), (0.7, 0.45)], fill=True)
        (child,) = [s for s in layer.shape_ids if s != parent]
        assert ops.mesh.shape_parent_set(shape=str(child), parent=str(parent)) == FIN
        ops.mesh.shape_op_set(shape=str(child), op=op)
        if smoothing:
            assert ops.mesh.shape_smoothing_set(shape=str(child), value=repr(smoothing)) == FIN
        pose(do)
        # (Turned about the middle of the two, not the canvas's.)
        rest, there = places(layer, 0)[0], places(layer, 12)[0]
        by = [there[k] - way(*rest)[k] for k in (0, 1)]
        assert ops.mesh.shape_apply(shape=str(child)) == FIN
        assert layer.shape_count == 1
        check(layer, lambda x, y: tuple(way(x, y)[k] + by[k] for k in (0, 1)), ("applied", op, smoothing, do.__name__))
print("Fill cut follows tests passed")
