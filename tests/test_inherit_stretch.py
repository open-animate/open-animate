"""Inherit Scale: Squash & Stretch. A bone set to it goes along with its parent's squash and stretch, place and shape, and so does
all that hangs from it, regular bones and pins alike (a face's features on a head); a stretch stays with its bone for any other.

Run with:  OpenAnimate --background --python tests/test_inherit_stretch.py
"""

import math
import pathlib
import tempfile

import oanim

ops = oanim.ops
FIN = {'FINISHED'}
REST = {"Eyes": (0.1, 0.6), "Eye": (0.3, 0.5), "Pin": (0.3, 0.5), "Deep": (0.4, 0.45)}


def close(a, b, eps=1e-4):
    return math.dist(a, b) < eps


def scene():
    global doc, rig
    ops.wm.read_homefile(confirmed="1")
    doc = oanim.data.document
    doc.frame_current = 0
    ops.layer.new_bone()
    rig = oanim.data.layers.active
    for name, head, tail, parent in (("Head", (0, 0), (0, 1), ""), ("Eyes", REST["Eyes"], (0.2, 0.6), "Head"),
                                     ("Eye", REST["Eye"], (0.4, 0.5), "Eyes"), ("Pin", REST["Pin"], (0.4, 0.5), "Eyes"),
                                     ("Deep", REST["Deep"], (0.5, 0.45), "Pin")):
        ops.armature.select_none()
        assert ops.armature.bone_add(name=name, head_x=str(head[0]), head_y=str(head[1]), tail_x=str(tail[0]),
                                     tail_y=str(tail[1]), parent=parent) == FIN
    rig.select_bone("Pin")
    assert ops.armature.bone_convert(type="PIN") == FIN
    assert bone("Pin")["type"] == "PIN"
    doc.auto_key = True


def bone(name):
    return next(b for b in rig.bones if b["name"] == name)


def squash(factor, frame=10):
    doc.frame_current = frame
    rig.select_bone("Head")
    assert ops.armature.resize(scale=str(factor), squash="1") == FIN
    doc.frame_current = frame + 1
    doc.frame_current = frame


def follows(factor, turn=0.0, names=REST):
    """Each bone where the head's squash takes the place it rests at, the head then turned."""
    for name in names:
        x, y = REST[name][0] / factor, REST[name][1] * factor
        want = (x * math.cos(turn) - y * math.sin(turn), x * math.sin(turn) + y * math.cos(turn))
        assert close(bone(name)["head"], want), (factor, name, bone(name)["head"], want)


def stretch(name="Eyes", value="STRETCH", **more):
    return ops.armature.bone_relations_set(bone=name, inherit_scale=value, **more)


# Off, what hangs further down goes by the head's width alone, a regular bone and a pin the same.
scene()
assert bone("Eyes")["inherit_scale"] == "FULL", "a new bone keeps a stretch to itself"
squash(0.5)
assert not close(bone("Eye")["head"], (0.6, 0.25), 0.05)
assert close(bone("Eye")["head"], bone("Pin")["head"]), "a pin goes where a bone would"
# On for the eyes alone, all of it stays on the face, whichever end it is nearer.
doc.frame_current = 0
assert stretch() == FIN and bone("Eyes")["inherit_scale"] == "STRETCH"
for factor in (0.5, 1.6):
    scene()
    assert stretch() == FIN
    squash(factor)
    follows(factor)
    # And with the head turned.
    rig.bone_set("Head", angle=bone("Head")["setup_angle"] + 0.7)
    follows(factor, 0.7)
    # The eye is squashed as the face is: along its length, across the head.
    eye = bone("Eye")
    assert abs(math.dist(eye["head"], eye["tail"]) - 0.1 / factor) < 1e-4, eye
assert bone("Eyes")["keep_end_distance"], "its own setting is kept, for when it is put back"

# Without Inherit Rotation it keeps its own angle, the head turned and squashed.
assert ops.armature.bone_relations_set(bone="Eyes", inherit_rotation="0") == FIN
eyes = bone("Eyes")
assert abs(math.atan2(eyes["tail"][1] - eyes["head"][1], eyes["tail"][0] - eyes["head"][0])) < 1e-4, eyes
assert ops.armature.bone_relations_set(bone="Eyes", inherit_rotation="1") == FIN

# Moved while posed, a bone under it lands where it is put.
rig.bone_set("Head", angle=bone("Head")["setup_angle"])
rig.select_bone("Pin")
was = bone("Pin")["head"]
assert ops.armature.translate(move_x="0.1", move_y="0.05") == FIN
assert close(bone("Pin")["head"], (was[0] + 0.1, was[1] + 0.05)), (was, bone("Pin")["head"])

# Saved and opened.
scene()
stretch()
squash(0.5)
with tempfile.TemporaryDirectory() as tmp:
    path = str(pathlib.Path(tmp) / "face.oanim")
    assert ops.wm.save_as_mainfile(filepath=path) == FIN
    assert ops.wm.open_mainfile(filepath=path, confirmed="1") == FIN
    doc = oanim.data.document
    rig = next(l for l in oanim.data.layers.all() if l.bones)
    doc.frame_current = 10
    assert bone("Eyes")["inherit_scale"] == "STRETCH"
    follows(0.5)

# The features in a bone layer of their own, hung from the head in the one around it.
ops.wm.read_homefile(confirmed="1")
doc = oanim.data.document
doc.frame_current = 0
ops.layer.new_bone()
outer = rig = oanim.data.layers.active
outer.name = "Outer"
ops.armature.bone_add(name="Head", head_x="0", head_y="0", tail_x="0", tail_y="1", parent="")
ops.layer.new_bone()
inner = oanim.data.layers.active
inner.name = "Inner"
ops.armature.bone_add(name="Eyes", head_x="0.1", head_y="0.6", tail_x="0.2", tail_y="0.6", parent="")
ops.armature.select_none()
ops.armature.bone_add(name="Eye", head_x="0.3", head_y="0.5", tail_x="0.4", tail_y="0.5", parent="Eyes")
if inner.parent != outer:
    assert ops.layer.move_to_group(group=str(outer.id)) == FIN
oanim.data.layers.active = inner
assert ops.armature.bone_parent_set(bone="Eyes", parent="Head", parent_layer=str(outer.id)) == FIN
assert stretch() == FIN
oanim.data.layers.active = outer
doc.auto_key = True
squash(0.5)
rig = inner
follows(0.5, names=("Eyes", "Eye"))

print("inherit stretch: ok")
