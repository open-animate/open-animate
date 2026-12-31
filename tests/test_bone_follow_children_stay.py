"""Bone Follows Selection with Move Children off: the bone's children stay as they show on every keyed frame, as they do when the bone is
moved without them. Fitted in size on several frames they keep their size, each frame's from how it was, not from the
key made on the frame before; and with constraints that turn them they keep their angle.

Run with:  OpenAnimate --background --python tests/test_bone_follow_children_stay.py
"""
import math

import oanim

ops, doc, layers = oanim.ops, oanim.data.document, oanim.data.layers
A = ops.armature
FIN = {"FINISHED"}


def named(name):
    return next(l for l in layers.all() if l.name == name)


def bone(layer, name):
    return next(b for b in named(layer).bones if b["name"] == name)


def add(layer, name, head, tail, parent="", hung=""):
    layers.active = named(layer)
    assert A.bone_add(name=name, head_x=repr(head[0]), head_y=repr(head[1]), tail_x=repr(tail[0]), tail_y=repr(tail[1]),
                      parent=parent) == FIN
    A.select_none()
    if hung:
        assert A.bone_parent_set(bone=name, parent=hung, parent_layer=str(named("Body").id)) == FIN


def new(inside=False):
    assert ops.wm.read_homefile(confirmed="1") == FIN
    doc.auto_key = True
    doc.frame_current = 0
    doc.frame_end = 20
    assert ops.layer.new_bone() == FIN
    layers.active.name = "Body"
    if inside:
        assert ops.layer.new_bone() == FIN
        layers.active.name = "In"
        if layers.active.parent is None:
            assert ops.layer.move_to_group(group=str(named("Body").id)) == FIN


def square(group, name, x, y, size, on, deform="LAYER"):
    layers.active = named(group)
    assert ops.layer.new() == FIN
    layers.active.name = name
    if layers.active.parent is None or layers.active.parent.id != named(group).id:
        assert ops.layer.move_to_group(group=str(named(group).id)) == FIN
    named(name).add_curve([(x, y), (x + size, y), (x + size, y + size), (x, y + size)])
    layers.active = named(name)
    assert ops.layer.parent_bone_set(bone=on, deform=deform) == FIN


def corners(name):
    return [tuple(p[:2]) for p in named(name).shown()[0]]


def apart(a, b):
    return max(math.dist(p, q) for p, q in zip(a, b))


def places():
    b = bone("Body", "pup")
    return [tuple(b[e][:2]) for e in ("head", "tail")]


def follow(what, frames, kind=None, fit="MOVE", turns=False):
    new()
    add("Body", "head", (0, -.3), (0, .7))
    add("Body", "eye", (.3, .2), (.6, .2), "head")
    add("Body", "pup", (.45, .2), (.45, .5), "eye")
    add("Body", "tgt", (1.5, 1), (1.8, 1.2))
    if kind:
        layers.active = named("Body")
        assert A.constraint_add(bone="pup", type=kind) == FIN
        if kind == "LIMIT_ANGLE":
            named("Body").bone_constraint_set("pup", 0, min_angle=-.2, max_angle=.2)
        elif kind != "INDEPENDENT_ANGLE":
            named("Body").bone_constraint_set("pup", 0, target="tgt", influence=.5)
    square("Body", "White", .2, .05, .4, "eye")
    rest = corners("White")
    for frame, (size, dx, dy, turn) in frames.items():
        doc.frame_current = frame
        if turns:
            for n in ("head", "pup"):
                named("Body").bone_set(n, angle=bone("Body", n)["setup_angle"] + turn)
        c, s = math.cos(turn / 2) * size, math.sin(turn / 2) * size
        for i, (x, y) in enumerate(rest):
            x, y = x - .4, y - .25
            named("White").place_point(i, (.4 + dx + c * x - s * y, .25 + dy + s * x + c * y))
    was = {}
    for frame in frames:
        doc.frame_current = frame
        was[frame] = (places(), corners("White"), bone("Body", "eye")["head"])
    layers.active = named("White")
    assert ops.layer.bone_follow_selection(fit=fit, move_children="0") == FIN
    for frame in frames:
        doc.frame_current = frame
        assert apart(was[frame][0], places()) < 2e-3, (what, frame, was[frame][0], places())
        assert apart(was[frame][1], corners("White")) < 2e-3, (what, frame)
    return [math.dist(was[f][2][:2], (doc.__setattr__("frame_current", f), bone("Body", "eye")["head"])[1][:2]) for f in frames]


SIZED = {5: (1.2, 0, 0, 0), 12: (1.4, .1, 0, .3), 18: (1.1, 0, .1, -.4)}
MOVED = {5: (1, .3, .1, .5), 12: (1, -.2, .25, -.4)}
for fit in ("SCALE", "TURN"):
    follow("sized, Fit " + fit, SIZED, fit=fit)
    assert bool(named("Body").keyframes('bones["pup"].scale')) == (fit == "SCALE")
for kind in (None, "COPY_ROTATION", "LOOK_AT", "INDEPENDENT_ANGLE", "LIMIT_ANGLE"):
    # (A limit counts from the parent: that turned too, it is in the way.)
    for fit in ("MOVE",) if kind == "LIMIT_ANGLE" else ("MOVE", "TURN"):
        assert max(follow("%s, Fit %s" % (kind, fit), MOVED, kind, fit, turns=True)) > .05
print("ok")
