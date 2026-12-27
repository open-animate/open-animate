"""Shapes pasted with their keys and Keep Place on a posed frame, between two drawings on one bone that follow it in different
ways (as a whole, or bent by its points), show where they were copied from and go on moving with the bone: they had the bone's
move twice, or not at all. Move to Layer does the same.

Run with:  OpenAnimate --background --python tests/test_paste_shapes_other_bones_way.py
"""

import math

import oanim

ops, doc, layers = oanim.ops, oanim.data.document, oanim.data.layers
DONE = {'FINISHED'}
SHAPE = [(0.0, -0.2), (0.6, -0.1), (1.2, -0.2), (1.2, 0.2), (0.6, 0.3)]


def named(n):
    return next(l for l in layers.all() if l.name == n)


for source, target in (("LAYER", "POINTS"), ("POINTS", "LAYER"), ("LAYER", "LAYER"), ("POINTS", "POINTS")):
    ops.wm.read_homefile(confirmed="1")
    doc.frame_current = 0
    doc.auto_key = True
    ops.layer.new_bone()
    rig = layers.active
    rig.name = "Rig"
    ops.armature.select_none()
    assert ops.armature.bone_add(name="Arm", head_x="-.5", head_y="0", tail_x="1", tail_y="0", parent="") == DONE
    for name, points, way in (("From", SHAPE, source), ("To", [(0, -.5), (.6, -.6), (1.2, -.5)], target)):
        layers.active = rig
        ops.layer.new()
        l = layers.active
        if l.parent is None:
            ops.layer.move_to_group(group=str(rig.id))
            l = layers.active
        l.name = name
        l.add_curve(points, closed=True, fill=True)
        assert ops.layer.parent_bone_set(bone="Arm", deform=way) == DONE

    def shown(name):
        return [p[:2] for p in named(name).shown()[0]][-len(SHAPE):]

    doc.frame_current = 20
    rig.bone_set("Arm", angle=.6)
    was = {}
    for f in (10, 20, 0):
        doc.frame_current = f
        was[f] = shown("From")
    doc.frame_current = 10
    layers.active = named("From")
    ops.mesh.select_none()
    ops.mesh.select_all()
    assert ops.mesh.copy() == DONE
    layers.active = named("To")
    assert ops.mesh.paste(keyframes="1", keep_look="1") == DONE
    for f in (10, 20, 0):
        doc.frame_current = f
        far = max(math.dist(p, q) for p, q in zip(was[f], shown("To")))
        assert far < 1e-3, (source, target, f, far)

# From one that follows the bone as a whole into one with weights of its own, on another bone: what is pasted goes on with its bone.
ops.wm.read_homefile(confirmed="1")
doc.frame_current = 0
doc.auto_key = True
ops.layer.new_bone()
rig = layers.active
for bone, y in (("Arm", "0"), ("Still", "1")):
    ops.armature.select_none()
    assert ops.armature.bone_add(name=bone, head_x="-.5", head_y=y, tail_x="1", tail_y=y, parent="") == DONE
for name in ("From", "To"):
    layers.active = rig
    ops.layer.new()
    if layers.active.parent is None:
        ops.layer.move_to_group(group=str(rig.id))
    layers.active.name = name
    layers.active.add_curve(SHAPE, closed=True, fill=True)
    if name == "From":
        assert ops.layer.parent_bone_set(bone="Arm") == DONE
to = named("To")
to.weight_paint((0.5, 0.0), 9.0, "Still")
doc.frame_current = 20
rig.bone_set("Arm", angle=.6)
was = [p[:2] for p in named("From").shown()[0]]
layers.active = named("From")
ops.mesh.select_none()
ops.mesh.select_all()
assert ops.mesh.copy() == DONE
layers.active = to
assert ops.mesh.paste(keyframes="1", keep_look="1") == DONE
now = [p[:2] for p in named("To").shown()[0]][-len(SHAPE):]
assert max(math.dist(p, q) for p, q in zip(was, now)) < 1e-3, (was, now)

print("test_paste_shapes_other_bones_way: all passed")
