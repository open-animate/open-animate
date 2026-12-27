"""G with Alt on a connected bone's body moves it whole, its parent reaching for its new base, and it keeps the way
it points: under a bone flipped by a pose or on frame 0 as well, where all goes as the mirror image of the same edit
unflipped.

Run with:  OpenAnimate --background --python tests/test_alt_grab_flipped.py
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


def grabbed(side, flipped_on, stretch):
    """Where the arm and the hand are after the hand is moved on frame 12, the body flipped for `side` -1."""
    rig()
    doc.frame_current = flipped_on
    named("Rig").bone_set("Body", scale=(side, 1))
    look(12)
    pick("Hand")
    was = way("Hand")
    assert ops.armature.translate(move_x=repr(side * 0.1), move_y="0.3", stretch=stretch) == FIN
    look(12)
    return [bone(n)[end] for n in ("Arm", "Hand") for end in ("head", "tail")], was, way("Hand")


def way(name):
    b = bone(name)
    return math.atan2(b["tail"][1] - b["head"][1], b["tail"][0] - b["head"][0])


for flipped_on in (12, 0):
    for stretch in ("1", "0"):
        plain, was, now = grabbed(1, flipped_on, stretch)
        if stretch == "1":
            assert abs(math.remainder(now - was, 2 * math.pi)) < 1e-4, ("the hand keeps its way", was, now)
        flipped, was, now = grabbed(-1, flipped_on, stretch)
        if stretch == "1":
            assert abs(math.remainder(now - was, 2 * math.pi)) < 1e-4, ("under a flip too", flipped_on, was, now)
        for p, q in zip(plain, flipped):
            assert math.dist(mirrored(p), q) < 1e-3, ("the mirror image", flipped_on, stretch, mirrored(p), q)

print("OK: a connected bone moved with Alt keeps its way under a flipped bone")
