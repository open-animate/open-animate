"""A point put into a line (Subdivide, layer.split_segment, what the Knife does) leaves the line as it was on every keyed frame
and in every action, its handles turning with it, from frame 0, in Edit Frame 0 and in Pose; and under a cage the drawing at
rest as it was too.
Run: OpenAnimate --background --python tests/test_splits_follow.py
"""
import math
import os
import tempfile

import oanim

ops, wm = oanim.ops, oanim.wm
doc, layers = oanim.data.document, oanim.data.layers
FIN = {"FINISHED"}
FRAMES = (0, 12, 20)


def outlines(layer, frames=FRAMES):
    """Each shape's outline as it shows on each frame."""
    now, out = doc.frame_current, {}
    for f in frames:
        doc.frame_current = f
        out[f] = []
        for s in range(layer.shape_count):
            line = [tuple(p) for p in layer.evaluated_outline(s, 32)[0]]
            out[f].append(line + line[:1] if s < 2 else line)
    doc.frame_current = now
    return out


def off(a, b):
    """How far the outlines are apart where they are farthest."""
    def to_line(p, q, r):
        dx, dy = r[0] - q[0], r[1] - q[1]
        long = dx * dx + dy * dy
        t = max(0, min(1, ((p[0] - q[0]) * dx + (p[1] - q[1]) * dy) / long)) if long else 0
        return math.dist(p, (q[0] + dx * t, q[1] + dy * t))
    return max(min(to_line(p, y[i], y[i + 1]) for i in range(len(y) - 1)) for x, y in ((a, b), (b, a)) for p in x[::3])


def same(before, layer, what, most=1.5e-3):
    for f, lines in outlines(layer, tuple(before)).items():
        for s, line in enumerate(lines):
            far = off(before[f][s], line)
            assert far < most, (what, "frame", f, "shape", s, "is off by", far)


def fresh():
    assert ops.wm.read_homefile(confirmed="1") == FIN
    doc.frame_current = 0
    doc.auto_key = True
    layer = layers.active
    layer.add_primitive("CIRCLE", [(-0.4, -0.4), (0.4, 0.4)], fill=True)
    layer.add_primitive("BOX", [(-0.7, -0.5), (-0.1, 0.1)], fill=True)
    layer.add_curve([(-0.8, 0.4), (-0.2, 0.6), (0.3, 0.4), (0.9, 0.6)])
    ops.mesh.select_none()
    return layer


def turned(frame, angle):
    doc.frame_current = frame
    ops.mesh.select_all()
    assert ops.mesh.rotate(angle=angle) == FIN
    ops.mesh.select_none()


def split(layer, how):
    count = layer.point_count
    if how == "subdivide":
        ops.mesh.select_all()
        assert ops.mesh.subdivide(number_cuts="2") == FIN
        ops.mesh.select_none()
    else:
        for curve, t in ((0, 0.3), (1, 0.5), (2, 0.8)):
            layer.split_segment(curve, 0, t)
        ops.mesh.select_all()
    assert layer.point_count > count


# --- Turned by its points' keys: no dent on another keyed frame. ---------------------------------------------------------------------
for how in ("subdivide", "split"):
    for frame, mode in ((0, None), (12, "EDIT_FRAME_0"), (12, "POSE")):
        layer = fresh()
        turned(12, "90")
        turned(20, "-140")
        doc.frame_current = frame
        before = outlines(layer)
        if mode:
            wm.set_edit_mode(mode)
        split(layer, how)
        same(before, layer, (how, frame, mode))

# --- Between two keys: in Pose the line stays as it is on that frame too, keyed there; in Edit Frame 0, which makes no keys, it
# --- shows where its keys have it, and the keyed frames are as they were.
for mode in ("POSE", "EDIT_FRAME_0"):
    layer = fresh()
    layer.key_whole_drawing = False
    turned(12, "90")
    turned(20, "-140")
    doc.frame_current = 5
    before = outlines(layer, (0, 5, 12, 20) if mode == "POSE" else FRAMES)
    wm.set_edit_mode(mode)
    count = layer.point_count
    split(layer, "subdivide")
    ops.wm.save_copy(filepath=os.path.join(tempfile.mkdtemp(prefix="oanim_splits_"), "a.oanim"))
    made = [layer.points[i][:2] for i in range(count, layer.point_count)]
    keyed = [k["frame"] for k in layer.keyframes("points[%d].pos" % count)]
    assert keyed == ([0, 5, 12, 20] if mode == "POSE" else [0, 12, 20]), (mode, keyed)
    same(before, layer, ("between keys", mode))
    doc.frame_current = 5
    for was, i in zip(made, range(count, layer.point_count)):
        assert math.dist(was, layer.points[i][:2]) < 1e-4, (mode, "it jumps, seen again", was, layer.points[i][:2])

# --- On the timeline of an action. -------------------------------------------------------------------------------------------------
assert ops.wm.read_homefile(confirmed="1") == FIN
doc.auto_key = True
ops.layer.new_bone()
rig = layers.active
ops.armature.bone_add(name="b", head_x="0", head_y="0", tail_x=".5", tail_y="0")
ops.layer.new()
layer = layers.active
if layer.parent is None:
    ops.layer.move_to_group(group=str(rig.id))
layers.active = layer
layer.add_primitive("CIRCLE", [(-0.4, -0.4), (0.4, 0.4)], fill=True)
ops.mesh.select_none()
layers.active = rig
rig.select_bone("b")
assert ops.anim.action_new(name="A") == FIN
layers.active = layer
turned(8, "90")
before = outlines(layer, (0, 8))
assert off(before[0][0][:20], before[8][0][:20]) > 0.1, "the action turns it"
doc.frame_current = 0
assert ops.anim.action_set(name="") == FIN
split(layer, "subdivide")
layers.active = rig
rig.select_bone("b")
assert ops.anim.action_set(name="A") == FIN
layers.active = layer
same(before, layer, "in an action")

# --- Bent by a cage, in Edit Frame 0: the line as it was where it shows, and at rest. -------------------------------------------------
assert ops.wm.read_homefile(confirmed="1") == FIN
doc.auto_key = True
cage = layers.active
cage.name = "Cage"
cage.add_primitive("BOX", [(-1, -0.7), (1, 0.8)], fill=False)
ops.layer.new()
layer = layers.active
layer.add_primitive("CIRCLE", [(-0.4, -0.4), (0.4, 0.4)], fill=True)
layer.add_primitive("BOX", [(-0.7, -0.4), (-0.1, 0.1)], fill=True)
ops.mesh.select_none()
assert ops.object.modifier_add(type="CAGE_DEFORM") == FIN
layer.modifier_set(len(layer.modifiers) - 1, layer="Cage", shape=cage.shapes[0][0], cage_method="MEAN_VALUE")
doc.frame_current = 12
for i, at in ((0, (-1.3, -0.9)), (2, (1.4, 0.5)), (3, (-0.6, 1.0))):
    cage.set_point(i, at)
doc.frame_current = 0
layers.active = layer
doc.frame_current = 12
before = outlines(layer, (0, 12))
wm.set_edit_mode("EDIT_FRAME_0")
split(layer, "subdivide")
same(before, layer, "under a cage", 2.5e-3)
print("Splits follow tests passed")
