"""On frame 0, what hangs from an edited bone stays where it is and pointing the way it did, a bone with no length
(extruded and left there) too, under a flipped bone as well: its own angle, which its keys go by, was turned round.

Run with:  OpenAnimate --background --python tests/test_no_length_bone_held.py
"""

import math

import oanim

ops, doc, layers, wm = oanim.ops, oanim.data.document, oanim.data.layers, oanim.wm
FIN = {'FINISHED'}


def named(name):
    return next(l for l in layers.all() if l.name == name)


def bone(name, layer="Rig"):
    return next(b for b in named(layer).bones if b["name"] == name)


def look(frame):
    """Go to `frame`, everything there worked out again."""
    doc.frame_current = frame + 1
    doc.frame_current = frame


def add(name, head, tail, parent=""):
    assert ops.armature.bone_add(name=name, head_x=repr(head[0]), head_y=repr(head[1]), tail_x=repr(tail[0]),
                                 tail_y=repr(tail[1]), parent=parent) == FIN
    ops.armature.select_none()


def pick(*names, layer="Rig"):
    layers.active = named(layer)
    ops.armature.select_none()
    for name in names:
        named(layer).select_bone(name, extend=True)


def new_rig(name="Rig"):
    ops.layer.select_none()
    assert ops.layer.new_bone() == FIN
    layers.active.name = name


def rig():
    """A body, an arm on it and a hand connected to the arm."""
    assert ops.wm.read_homefile(confirmed="1") == FIN
    doc.auto_key = True
    doc.frame_current = 0
    new_rig()
    add("Body", (0, -1), (0, -0.5))
    add("Arm", (0, 0), (0.8, 0.2), "Body")
    add("Hand", (0.8, 0.2), (1.2, 0.6), "Arm")
    assert ops.armature.bone_relations_set(bone="Hand", connected="1") == FIN


def mirrored(p):
    return -p[0], p[1]


def held(scale, change):
    """The stub's place and the bone on it, before and after the body under it is changed on frame 0."""
    rig()
    add("Stub", (0.5, 0.5), (0.7, 0.5), "Body")
    named("Rig").bone_set("Stub", length=0.0)
    ops.armature.select_none()
    add("Flag", (0.5, 0.5), (0.9, 0.8), "Stub")
    named("Rig").bone_set("Body", scale=scale)
    named("Rig").bone_set("Stub", angle=0.7)
    look(0)
    was = [bone("Stub")["head"], bone("Flag")["head"], bone("Flag")["tail"]]
    angle = bone("Stub")["angle"]
    pick("Body")
    change()
    look(0)
    return was, [bone("Stub")["head"], bone("Flag")["head"], bone("Flag")["tail"]], bone("Stub")["angle"] - angle


def turn():
    assert ops.armature.rotate(angle="20") == FIN


for scale, way in (((1, 1), -1), ((-1, 1), 1), ((1, -1), 1)):
    was, now, own = held(scale, turn)
    for p, q in zip(was, now):
        assert math.dist(p, q) < 1e-4, ("what hangs from it stays", scale, p, q)
    own = math.degrees(own)
    assert abs(own - way * 20) < 0.05, ("the stub's own angle takes the turn back", scale, own)

print("OK: a bone with no length under a flipped bone keeps its way as that is edited on frame 0")
