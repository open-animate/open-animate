"""Ctrl's stops while bones turn, under a flipped bone and in a bone layer turned over: a 45 degree stop has the
bone at a multiple of 45 degrees on the canvas, and the setup stop has it back at its setup angle, for R and for the
box's turn.

Run with:  OpenAnimate --background --python tests/test_turn_snap_flipped.py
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


def way(name):
    l, b = named("Rig"), bone(name)
    head, tail = (l.to_document(b[end]) for end in ("head", "tail"))
    return math.degrees(math.atan2(tail[1] - head[1], tail[0] - head[0]))


def off(a, b, of=360.0):
    return abs(math.remainder(a - b, of))


def start(over, flipped_on, posed):
    rig()
    if over:
        named("Rig").scale_x = -1
    if flipped_on is not None:
        doc.frame_current = flipped_on
        named("Rig").bone_set("Body", scale=(-1, 1))
    look(12)
    if posed:
        named("Rig").bone_set("Arm", angle=bone("Arm")["setup_angle"] + math.radians(posed))
        look(12)
    pick("Arm")


for over in (False, True):
    for flipped_on in (None, 12, 0):
        for key in (True, False):
            what = ("layer turned over" if over else "", "body flipped on", flipped_on, "R" if key else "the box")
            # Where it rests, from 70 degrees off.
            start(over, flipped_on, 0)
            rest = way("Arm")
            start(over, flipped_on, 70)
            back = math.remainder(rest - way("Arm"), 360.0)
            # The box turns the bone layer's own space.
            asked = back if key or not over else -back
            got, name = wm.bone_turn_snap(asked + 2.0, key)
            assert name == "setup" and abs(got - asked) < 0.05, (what, "back to its setup", asked, got, name)
            if not key:
                continue
            assert ops.armature.rotate(angle=repr(got)) == FIN
            look(12)
            assert off(way("Arm"), rest) < 0.05 and off(math.degrees(bone("Arm")["angle"] - bone("Arm")["setup_angle"]),
                                                       0) < 0.05, (what, "R there puts it back", way("Arm"), rest)
            # 45 degrees on the canvas.
            for degrees in (33.0, -100.0, 140.0):
                start(over, flipped_on, 20)
                got, name = wm.bone_turn_snap(degrees, True)
                assert abs(got - degrees) <= 22.6, (what, degrees, got, name)
                if name == "45°":
                    assert ops.armature.rotate(angle=repr(got)) == FIN
                    look(12)
                    assert off(way("Arm"), 0, 45.0) < 0.05, (what, degrees, "lands on", way("Arm"))

print("OK: Ctrl's stops while turning bones, under a flip")
