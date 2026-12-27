"""A bone flipped along its own length (its scale along under 0) runs against its angle. Edits that work its angle
out from where its ends go keep it flipped, and turn it no more than they mean to: G on a tip, the box's turn and
size, R without its children, frame 0's edits, Mirror X.

Run with:  OpenAnimate --background --python tests/test_edits_keep_own_flip.py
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


def ends(name):
    b = bone(name)
    return b["head"], b["tail"]


def way(name):
    head, tail = ends(name)
    return math.atan2(tail[1] - head[1], tail[0] - head[0])


def start(flipped_on, frame):
    rig()
    doc.frame_current = flipped_on
    named("Rig").bone_set("Hand", scale=(1, -1))
    look(frame)


def kept(what):
    assert bone("Hand")["scale"][1] < 0, ("still flipped", what, bone("Hand")["scale"])


def near(p, q, what, tol=1e-3):
    assert math.dist(p, q) < tol, (what, p, q)


for flipped_on, frame in ((12, 12), (0, 12), (0, 0)):
    at = ("flipped on", flipped_on, "edited on", frame)

    # G on the tip: it goes toward the mouse.
    start(flipped_on, frame)
    head, tail = ends("Hand")
    goal = (tail[0] + 0.13, tail[1] + 0.21)
    pick("Hand")
    if frame:
        assert ops.armature.translate(move_x="0.13", move_y="0.21") == FIN
        look(frame)
        want = math.atan2(goal[1] - head[1], goal[0] - head[0])
        assert abs(math.remainder(way("Hand") - want, 2 * math.pi)) < 1e-3, (at, "G on the tip", way("Hand"), want)
        kept((at, "G"))

    # The box's turn, and its size.
    for angle, scale in ((20, 1.0), (0, 1.3)):
        start(flipped_on, frame)
        head, tail = ends("Hand")
        was = way("Hand")
        pick("Hand")
        assert ops.armature.transform(angle=repr(angle), scale_x=repr(scale), scale_y=repr(scale),
                                      origin_x=repr(head[0]), origin_y=repr(head[1])) == FIN
        look(frame)
        turned = math.degrees(math.remainder(way("Hand") - was, 2 * math.pi))
        assert abs(turned - angle) < 0.05, (at, "the box turns it by", angle, turned)
        size = math.dist(*ends("Hand")) / math.dist(head, tail)
        assert abs(size - scale) < 2e-3, (at, "and sizes it by", scale, size)
        kept((at, "the box"))

    # The arm turned: without its children while posing (on frame 0 they never come along), the hand keeps its way;
    # on frame 0 its tip stays put.
    start(flipped_on, frame)
    was, tip = way("Hand"), ends("Hand")[1]
    pick("Arm")
    assert ops.armature.rotate(angle="20", without_children="1") == FIN
    look(frame)
    if frame:
        assert abs(math.remainder(way("Hand") - was, 2 * math.pi)) < 1e-3, (at, "R without children", way("Hand"), was)
    else:
        near(ends("Hand")[1], tip, (at, "the tip stays"))
    near(ends("Hand")[0], ends("Arm")[1], (at, "on the arm's tip"))
    kept((at, "R without children"))

# Mirror X: the other side is the mirror image, flipped too.
for frame in (12, 0):
    rig()
    add("Fin_L", (0.3, 0), (0.7, 0.3))
    add("Fin_R", (-0.3, 0), (-0.7, 0.3))
    named("Rig").bone_set("Fin_L", scale=(1, -1))  # the other side takes its size with its place
    assert ops.layer.mirror_x_set(on="1") == FIN
    look(frame)
    pick("Fin_L")
    assert ops.armature.rotate(angle="25") == FIN
    look(frame)
    for one, other in zip(ends("Fin_L"), ends("Fin_R")):
        near(mirrored(one), other, ("Mirror X on frame", frame))
    assert bone("Fin_R")["scale"][1] < 0

print("OK: a bone flipped along its length stays so, and turns as the edit has it")
