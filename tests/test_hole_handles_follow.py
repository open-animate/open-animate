"""A hole erased in a fill keyed turned or made smaller is round on those frames too: its handles turn and shorten with the
fill, by the timeline's keys and an action's. They stayed as they were cut, only its points moving on, and it was ragged. In a
fill that only moves they have no keys.

Run with:  OpenAnimate --background --python tests/test_hole_handles_follow.py
"""

import math

import oanim

doc, layers, ops, wm = oanim.data.document, oanim.data.layers, oanim.ops, oanim.wm
FIN = {'FINISHED'}


def moved():
    assert ops.mesh.translate(move_x=".3", move_y=".2") == FIN


def turned():
    assert ops.mesh.rotate(angle="90") == FIN


def halved():
    assert ops.mesh.resize(scale_x=".5", scale_y=".5") == FIN


def both():
    turned()
    halved()


WAYS = ((moved, lambda x, y: (x, y)), (turned, lambda x, y: (-y, x)), (halved, lambda x, y: (x / 2, y / 2)),
        (both, lambda x, y: (-y / 2, x / 2)))


def erase():
    ops.wm.tool_draw(mode="FILL_ERASER")
    wm.set_draw(fill_size=0.1, stabilize_window=0)
    rows = ";".join("%r,0.0,1.0,%r" % (0.005 * i, 0.008 * i) for i in range(5))
    assert ops.draw.stroke(samples=rows, pixel=repr(2.0 / 1080)) == FIN
    ops.mesh.select_none()


def hole(layer):
    doc.frame_current = 0
    (curve,) = [c for c in range(layer.curve_count)
                if max(math.hypot(*layer.points[p][:2]) for p in layer.curve_points(c)) < 0.3]
    return curve


def handles(layer, frame):
    """The hole's handles on `frame`, as offsets from their points."""
    curve = hole(layer)
    doc.frame_current = frame
    points, out = layer.points, []
    for p, (_, *sides) in zip(layer.curve_points(curve), layer.curve_handles(curve)):
        out += [(h[0] - points[p][0], h[1] - points[p][1]) for h in sides]
    doc.frame_current = 0
    return out


def check(layer, way, name, frame=12):
    rest, there = handles(layer, 0), handles(layer, frame)
    assert len(rest) >= 8 and len(rest) == len(there) and max(math.hypot(*h) for h in rest) > 0.02, (name, len(rest))
    for a, b in zip(rest, there):
        assert math.dist(way(*a), b) < 1e-4, (name, "a handle", a, "is", b, "not", way(*a))


for whole in (True, False):
    for do, way in WAYS:
        assert ops.wm.read_homefile(confirmed="1") == FIN
        doc.auto_key = True
        layer = layers.active
        layer.key_whole_drawing = whole
        layer.add_primitive("BOX", [(-0.4, -0.3), (0.4, 0.3)], fill=True)
        doc.frame_current = 12
        ops.mesh.select_all()
        do()
        ops.mesh.select_none()
        doc.frame_current = 0
        erase()
        if do is moved:
            curve = hole(layer)
            keyed = [layer.keyframes("curves[%d].points[%d].handle_%s" % (curve, i, side))
                     for i in range(len(layer.curve_points(curve))) for side in ("in", "out")]
            assert whole or not any(keyed), "no keys"
            continue
        check(layer, way, (do.__name__, whole))

# --- In an action alone. ---------------------------------------------------------------------------------------------------
assert ops.wm.read_homefile(confirmed="1") == FIN
doc.auto_key = True
ops.layer.new_bone()
rig = layers.active
ops.layer.new()
layer = layers.active
if layer.parent is None:
    assert ops.layer.move_to_group(group=str(rig.id)) == FIN
layers.active = layer
layer.add_primitive("BOX", [(-0.4, -0.3), (0.4, 0.3)], fill=True)
ops.mesh.select_none()
layers.active = rig
assert ops.anim.action_new(name="Turn") == FIN
layers.active = layer
doc.frame_current = 8
ops.mesh.select_all()
turned()
ops.mesh.select_none()
doc.frame_current = 0
layers.active = rig
assert ops.anim.action_set(name="") == FIN
layers.active = layer
erase()
layers.active = rig
assert ops.anim.action_set(name="Turn", layer=str(rig.id)) == FIN
layers.active = layer
check(layer, WAYS[1][1], "in the action", 8)
print("Hole handles tests passed")
