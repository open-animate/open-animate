"""A pinned arm whose forearm has a Limit Angle under a constraint that turns it as well (Copy Angle, Independent Angle): the limit is of both
together, so an edit by a hair leaves the hand where it is.

Run with:  OpenAnimate --background --python tests/test_pinned_forearm_limit_under.py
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


LIMIT = ("LIMIT_ANGLE", dict(min_angle=-.25, max_angle=.74))
for above in ([], [("COPY_ANGLE", dict(target="Aim"))], [("INDEPENDENT_ANGLE", {})]):
    for name, edit in (("Hips", "R"), ("Hips", "G"), ("Upper", "R"), ("Upper", "S")):
        scene(above + [LIMIT])
        doc.auto_freeze_keys = True
        go(10)
        for of, by in dict(Hips=-.26, Upper=-.34, Lower=-.54, Hand=-.1, Aim=.6).items():
            turned(of, by)
        go(11)
        go(10)
        was = places()
        pick(name)
        assert EDITS[edit]() == FIN
        assert off(was) < 5e-3, ("jumped", above, name, edit, off(was))
        go(11)
        go(10)
        assert off(was) < 5e-3, ("jumped once gone back to", above, name, edit, off(was))

# Turned past its limit, with a constraint after that: its own turn there, which shows nothing, stays what it was.
scene([("LIMIT_ANGLE", dict(min_angle=-.32, max_angle=.7)), ("LOOK_AT", dict(target="Aim"))])
go(10)
for of, by in dict(Hips=.3, Upper=.75, Lower=1.15, Hand=.25, Aim=.4).items():
    turned(of, by)
go(11)
go(10)
was, wound = places(), turn("Lower")
for name in ("Hips", "Upper"):
    pick(name)
    assert EDITS["G"]() == FIN
    go(11)
    go(10)
    assert off(was) < 5e-3 and abs(turn("Lower") - wound) < 1e-3, ("turned to its limit", name, off(was), wound, turn("Lower"))
print("ok")
