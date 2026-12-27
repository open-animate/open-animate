"""With Mirror X on, paint put on a keyed fill goes on with it on both sides: its image takes its motion from the fill turned
over with its keys, as the side painted takes it from the fill as it is. The handles there turned the other way round, so the
paint on both sides was bent out of shape on every other keyed frame. A bite does too, also on a pair of sided layers
standing apart, in an action, and where it is made in Edit Frame 0.

Run with:  OpenAnimate --background --python tests/test_mirror_paint_follows.py
"""

import math

import oanim

doc, layers, ops, wm = oanim.data.document, oanim.data.layers, oanim.ops, oanim.wm
FIN = {'FINISHED'}
RED = (0.9, 0.3, 0.2, 1.0)


def line(ax, ay, bx, by, count=40):
    return [(ax + (bx - ax) * i / (count - 1), ay + (by - ay) * i / (count - 1)) for i in range(count)]


def stroke(mode, points, size, join=True):
    ops.wm.tool_draw(mode=mode)
    wm.set_draw(fill_size=size, stabilize_window=0, fill_color=RED, join_fills=join)
    rows = ";".join("%r,%r,1.0,%r" % (x, y, 0.008 * i) for i, (x, y) in enumerate(points))
    assert ops.draw.stroke(samples=rows, pixel=repr(2.0 / 1080)) == FIN
    ops.mesh.select_none()


def filled(layer, kind, box=((-0.4, -0.3), (0.4, 0.3))):
    layer.add_primitive(kind, list(box), fill=True)
    layer.set_shape_style(0, fill=RED)
    ops.mesh.select_none()


def fresh(kind):
    assert ops.wm.read_homefile(confirmed="1") == FIN
    doc.frame_current = 0
    doc.auto_key = True
    filled(layers.active, kind)
    return layers.active


def mirrored():
    """(Once posed: what is moved with it on moves its image too.)"""
    assert ops.layer.mirror_x_set(on="1") == FIN
    doc.frame_current = 0


def places(layer, frame):
    """Every point on `frame`, and every handle's end."""
    doc.frame_current = frame
    points, out = [p[:2] for p in layer.points], []
    for c in range(layer.curve_count):
        for p, (_, *ends) in zip(layer.curve_points(c), layer.curve_handles(c)):
            out += [points[p], *ends]
    doc.frame_current = 0
    return out


R = math.radians(35)
WAYS = {
    "turned a quarter": (lambda: ops.mesh.rotate(angle="90"), lambda x, y: (-y, x)),
    "turned": (lambda: ops.mesh.rotate(angle="35"),
               lambda x, y: (x * math.cos(R) - y * math.sin(R), x * math.sin(R) + y * math.cos(R))),
    "half as big": (lambda: ops.mesh.resize(scale_x=".5", scale_y=".5"), lambda x, y: (x / 2, y / 2)),
}


def pose(do, frame=12):
    doc.frame_current = frame
    ops.mesh.select_all()
    assert do() == FIN
    ops.mesh.select_none()


def check(layer, way, name, frame=12):
    rest, there = places(layer, 0), places(layer, frame)
    # (Turned about its own middle.)
    by = [there[0][k] - way(*rest[0])[k] for k in (0, 1)]
    for p, q in zip(rest, there):
        at = tuple(way(*p)[k] + by[k] for k in (0, 1))
        assert math.dist(at, q) < 2e-3, (name, p, "is at", q, "not", at)


def images(one, other, name):
    """What is painted on the two sides is each other's image on frame 0, point for point."""
    if "a bite" in name:
        return
    a, b = places(one, 0), places(other, 0)
    for x, y in a:
        assert min(math.dist((-x, y), q) for q in b) < 1e-3, (name, (x, y), "has no image")


STROKES = (("paint on a side", "FILL_PEN", line(0.2, 0.2, 0.6, 0.45), 0.08),
           ("paint over the middle", "FILL_PEN", line(-0.1, 0.25, 0.15, 0.5), 0.08),
           ("a bite", "FILL_ERASER", line(0.25, 0.5, 0.2, 0.1), 0.06))
for kind in ("BOX", "CIRCLE"):
    for name, mode, points, size in STROKES:
        for way, (do, to) in WAYS.items():
            layer = fresh(kind)
            pose(do)
            mirrored()
            before = set(layer.point_ids)
            stroke(mode, points, size)
            assert layer.shape_count == 1 and set(layer.point_ids) - before, (kind, name)
            check(layer, to, (kind, name, way))
            images(layer, layer, (kind, name, way))

# --- In an action. -------------------------------------------------------------------------------------------------------------
for name, mode, points, size in STROKES:
    assert ops.wm.read_homefile(confirmed="1") == FIN
    doc.auto_key = True
    assert ops.layer.new_bone() == FIN
    rig = layers.active
    assert ops.armature.bone_add(name="low", head_x="0", head_y="-1", tail_x="0", tail_y="-.8", parent="") == FIN
    ops.layer.new()
    layer = layers.active
    if layer.parent is None or layer.parent.id != rig.id:
        assert ops.layer.move_to_group(group=str(rig.id)) == FIN
    layers.active = layer
    filled(layer, "CIRCLE")
    assert ops.anim.action_new(name="look") == FIN and doc.action == "look"
    pose(WAYS["turned"][0])
    assert ops.anim.action_set(name="") == FIN
    mirrored()
    stroke(mode, points, size)
    assert ops.anim.action_set(name="look", layer=str(rig.id)) == FIN
    check(layer, WAYS["turned"][1], ("in an action", name))

# --- A sided pair, the other side turned and bigger than this one: each side's paint goes with its own fill. ------------------
for name, mode, points, size in STROKES:
    assert ops.wm.read_homefile(confirmed="1") == FIN
    doc.auto_key = True
    sides = []
    for side, s, do in (("Ear_L", -1, "turned"), ("Ear_R", 1, "half as big")):
        assert ops.layer.new() == FIN
        layer = layers.active
        layer.name = side
        filled(layer, "CIRCLE", ((-0.4 + 0.1 * s, -0.3), (0.4 + 0.1 * s, 0.3)))
        pose(WAYS[do][0])
        doc.frame_current = 0
        sides.append((layer, WAYS[do][1]))
    layers.active = sides[0][0]
    mirrored()
    had = [set(layer.point_ids) for layer, _ in sides]
    stroke(mode, [(x - 0.1, y) for x, y in points], size)
    for (layer, to), ids in zip(sides, had):
        assert set(layer.point_ids) - ids, (name, layer.name, "has nothing")
        check(layer, to, ("a pair", name, layer.name))
    images(sides[0][0], sides[1][0], ("a pair", name))

# --- In Edit Frame 0. ----------------------------------------------------------------------------------------------------------
for name, mode, points, size in STROKES:
    layer = fresh("CIRCLE")
    pose(WAYS["half as big"][0])
    mirrored()
    doc.frame_current = 12
    wm.set_edit_mode("EDIT_FRAME_0")
    stroke(mode, [(x / 2, y / 2) for x, y in points], size / 2)
    check(layer, WAYS["half as big"][1], ("in Edit Frame 0", name))
    images(layer, layer, ("in Edit Frame 0", name))
print("Mirror X paint follows tests passed", flush=True)
