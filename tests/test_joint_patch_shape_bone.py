"""A new patch shape hangs from the bone the two layers bend at, a forearm's in a bone layer of its own too: it stays at the
elbow as the arm moves.

Run with:  OpenAnimate --background --python tests/test_joint_patch_shape_bone.py
"""

import math

import oanim

mask, layer, armature = oanim.ops.mask, oanim.ops.layer, oanim.ops.armature
layers, doc = oanim.data.layers, oanim.data.document
DONE = {'FINISHED'}


def fresh():
    global layers, doc
    assert oanim.ops.wm.read_homefile(confirmed="1") == DONE
    layers, doc = oanim.data.layers, oanim.data.document
    doc.frame_current = 0


def find(name):
    return next(l for l in layers.all() if l.name == name)


def into(name, group):
    layers.active = find(name)
    if find(name).parent is None or find(name).parent.name != group:
        assert layer.move_to_group(group=str(find(group).id)) == DONE


def rig(name, group=""):
    assert layer.new_bone() == DONE
    layers.active.name = name
    if group:
        into(name, group)


def bone(rig_name, name, head, tail, parent="", hung=""):
    """`hung`: the bone of Body it hangs from, in a bone layer of its own."""
    layers.active = find(rig_name)
    armature.select_none()
    assert armature.bone_add(name=name, head_x=str(head[0]), head_y=str(head[1]), tail_x=str(tail[0]), tail_y=str(tail[1]),
                             parent=parent) == DONE
    if hung:
        armature.select_none()
        assert armature.bone_parent_set(bone=name, parent=hung, parent_layer=str(find("Body").id)) == DONE


def bar(name, x0, x1, group, on, y=0.0):
    """A limb from x0 to x1 with round ends, on a bone."""
    layer.new()
    l = layers.active
    l.name = name
    ring = [math.pi * (k / 6 - 0.5) for k in range(7)]
    lo, hi = min(x0, x1), max(x0, x1)
    l.add_curve([(hi + 0.15 * math.cos(a), y + 0.15 * math.sin(a)) for a in ring] +
                [(lo - 0.15 * math.cos(a), y - 0.15 * math.sin(a)) for a in ring], closed=True, fill=True)
    into(name, group)
    layers.active = find(name)
    assert layer.parent_bone_set(bone=on) == DONE


def bone_of(rig_name, name):
    return next(b for b in find(rig_name).bones if b["name"] == name)


def turn(rig_name, name, by):
    find(rig_name).bone_set(name, angle=bone_of(rig_name, name)["setup_angle"] + by)


def elbow_off(home):
    """How far the shape's middle is from the elbow, over some frames."""
    shape = find(oanim.data.joint_patches[0]["shape"])
    assert shape.parent_bone == "Lower" and shape.parent.name == home, (shape.parent_bone, shape.parent.name)
    most = 0.0
    for frame in (0, 5, 10):
        doc.frame_current = frame
        points = [shape.to_document(p[:2]) for p in shape.shown()[0]]
        middle = [sum(p[k] for p in points) / len(points) for k in (0, 1)]
        most = max(most, math.dist(middle, find(home).to_document(bone_of(home, "Lower")["head"])))
    doc.frame_current = 0
    return most


for home in ("Body", "Fore"):
    for lower_first in (False, True):
        fresh()
        rig("Body")
        bone("Body", "Upper", (0.0, 0.0), (0.8, 0.0))
        if home == "Fore":
            rig("Fore", "Body")
            bone("Fore", "Lower", (0.8, 0.0), (1.6, 0.0), hung="Upper")
        else:
            bone("Body", "Lower", (0.8, 0.0), (1.6, 0.0), parent="Upper")
        limbs = [("up", 0.0, 0.8, "Body", "Upper"), ("low", 0.8, 1.6, home, "Lower")]
        for limb in reversed(limbs) if lower_first else limbs:
            bar(*limb)
        assert mask.joint_add(layers="up|low", crease="SHAPE") == DONE
        doc.frame_current = 10
        turn("Body", "Upper", 1.0)
        turn(home, "Lower", 0.5)
        off = elbow_off(home)
        print("joint patch shape bone:", home, oanim.data.joint_patches[0]["front"], "in front, off by", round(off, 4))
        assert off < 0.02, (home, lower_first, off)

print("joint patch shape bone ok")
