"""A pinned arm whose forearm has a Limit Angle, moved by a hair between its keys, where the limit holds the hand off its pin: what is keyed is
the turn the forearm had, or as much more as shows, not one wound on past the limit.

Run with:  OpenAnimate --background --python tests/test_pinned_forearm_limit.py
"""
import math

import oanim

ops, doc, layers = oanim.ops, oanim.data.document, oanim.data.layers
A = ops.armature
FIN = {"FINISHED"}
BONES = ("Hips", "Upper", "Lower", "Hand")


def body():
    return next(l for l in layers.all() if l.name == "Body")


def bone(name):
    return next(b for b in body().bones if b["name"] == name)


def turn(name):
    return bone(name)["angle"] - bone(name)["setup_angle"]


def turned(name, by):
    body().bone_set(name, angle=bone(name)["setup_angle"] + by)


def pick(name):
    layers.active = body()
    A.select_none()
    body().select_bone(name)


def places():
    return [tuple(bone(n)["tail"]) for n in BONES]


def scene(constraints):
    assert ops.wm.read_homefile(confirmed="1") == FIN
    doc.frame_current = 0
    doc.frame_end = 40
    doc.auto_key, doc.auto_freeze_keys = True, False
    assert ops.layer.new_bone() == FIN
    layers.active.name = "Body"
    for name, head, tail, parent in (("Hips", (0, 0), (0, .6), ""), ("Upper", (.1, .6), (.6, .9), "Hips"),
                                     ("Lower", (.6, .9), (1.1, .6), "Upper"), ("Hand", (1.1, .6), (1.4, .6), "Lower"),
                                     ("Aim", (2, 1), (2.3, 1.2), "")):
        A.select_none()
        assert A.bone_add(name=name, head_x=repr(head[0]), head_y=repr(head[1]), tail_x=repr(tail[0]), tail_y=repr(tail[1]),
                          parent=parent) == FIN
    for i, (kind, settings) in enumerate(constraints):
        A.select_none()
        assert A.constraint_add(type=kind, bone="Lower") == FIN
        body().bone_constraint_set("Lower", i, **settings)
    A.select_none()
    assert A.ik_base_add(bone="Upper") == FIN
    A.select_none()
    assert A.ik_end_add(bone="Hand") == FIN
    assert A.ik_pin_set(bone="Hand", type="IK_END", to="SCENE") == FIN


def go(frame):
    doc.frame_current = frame


EDITS = {"R": lambda: A.rotate(angle=".01"), "S": lambda: A.resize(scale="1.0002"),
         "G": lambda: A.translate(move_x=".0002", move_y="0")}


def off(was):
    return max(math.dist(p, q) for p, q in zip(was, places()))


for (low, high), first, last in (((-.35, .4), (0, .1, -.9, -.6), (0, 1., -.5, -.6)),
                                 ((-.6, .55), (-.23, .8, .47, 0), (-.27, -.8, -.5, .37)),
                                 ((-.25, .25), (0, .8, .9, 0), (-.3, -.6, -.5, .1))):
    for edit in "RSG":
        scene([("LIMIT_ANGLE", dict(min_angle=low, max_angle=high))])
        for frame, turns in ((10, first), (20, last)):
            go(frame)
            for name, by in zip(BONES, turns):
                turned(name, by)
        go(15)
        was, had = places(), turn("Lower")
        pick("Lower")
        assert EDITS[edit]() == FIN
        now = turn("Lower")
        assert off(was) < .01, ("shows", low, edit, off(was))
        # Within the limits, or no further past them than it was.
        assert min(low, had) - .02 < now < max(high, had) + .02, ("wound on", low, edit, had, now)
        go(16)
        go(15)
        assert off(was) < .01, ("gone back to", low, edit, off(was))
print("ok")
