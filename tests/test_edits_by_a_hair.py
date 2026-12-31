"""Bones of pinned figures edited by hand by a hair: nothing shifts, as every edit goes on from where the bones show. Moved, turned, sized,
dragged and by the Transform Bones box: with Mirror X, on both sides (one IK Base for two legs, a hand below a pinned arm); a hand
below a pinned arm; an arm below a chest that a constraint turns; a hand in a bone layer of its own as the hips are dragged with
Alt; and with a pinned IK Base above the arm, or another arm beside it that is too short for its pin.

Run with:  OpenAnimate --background --python tests/test_edits_by_a_hair.py
"""
import math

import oanim

ops, layers, doc = oanim.ops, oanim.data.layers, oanim.data.document
A = ops.armature
DONE = {"FINISHED"}
HAIR = 1e-5
failed = []


def named(name):
    return next(l for l in layers.all() if l.name == name)


def find(name):
    return next((l, b) for l in layers.all() if l.type == "BONE" for b in l.bones if b["name"] == name)


def add(layer, name, head, tail, parent="", hung=""):
    layers.active = named(layer)
    assert A.bone_add(name=name, head_x=str(head[0]), head_y=str(head[1]), tail_x=str(tail[0]), tail_y=str(tail[1]),
                      parent=parent) == DONE
    A.select_none()
    if hung:
        over, _ = find(hung)
        assert A.bone_parent_set(bone=name, parent=hung, parent_layer=str(over.id)) == DONE


def new(hand_apart=False):
    assert ops.wm.read_homefile(confirmed="1") == DONE
    doc.auto_key = True
    doc.frame_current = 0
    doc.frame_end = 20
    assert ops.layer.new_bone() == DONE
    layers.active.name = "Body"
    if hand_apart:
        assert ops.layer.new_bone() == DONE
        layers.active.name = "Hand"
        if layers.active.parent is None:
            assert ops.layer.move_to_group(group=str(named("Body").id)) == DONE


def arm(side="", m=1, hand_apart=False, over="chest"):
    add("Body", "up" + side, (m * .2, 1.), (m * .8, .7), over)
    add("Body", "lo" + side, (m * .8, .7), (m * 1.3, 1.1), "up" + side)
    if hand_apart:
        add("Hand", "hand" + side, (m * 1.3, 1.1), (m * 1.6, 1.1), hung="lo" + side)
    else:
        add("Body", "hand" + side, (m * 1.3, 1.1), (m * 1.6, 1.1), "lo" + side)


def body():
    add("Body", "hips", (0, 0), (0, .5))
    add("Body", "chest", (0, .5), (0, 1.1), "hips")
    add("Body", "T", (1.9, 1.6), (2.2, 1.6))


def base(name, pinned=False):
    layers.active = named("Body")
    A.select_none()
    assert A.ik_base_add(bone=name) == DONE
    if pinned:
        assert A.ik_pin_set(bone=name, type="IK_BASE", to="SCENE") == DONE


def pin(name, to="SCENE", keep_angle=True):
    layers.active = named("Body")
    A.select_none()
    assert A.ik_end_add(bone=name) == DONE
    assert A.ik_pin_set(bone=name, type="IK_END", to=to) == DONE
    if not keep_angle:
        at = next(i for i, c in enumerate(named("Body").bone_constraints(name)) if c["type"] == "IK_END")
        named("Body").bone_constraint_set(name, at, keep_angle=False)


def chest_turned_by(kind):
    layers.active = named("Body")
    A.select_none()
    assert A.constraint_add(bone="chest", type=kind) == DONE
    named("Body").bone_constraint_set("chest", 0, target="T", influence=.6)


def turn(frame, **by):
    doc.frame_current = frame
    for name, v in by.items():
        layer, b = find(name)
        layer.bone_set(name, angle=b["setup_angle"] + v)


def lower(frame, by):
    doc.frame_current = frame
    x, y = find("hips")[1]["position"]
    named("Body").bone_set("hips", position=(x, y + by))


def places():
    return {b["name"]: tuple(l.to_document(b["head"][:2])) + tuple(l.to_document(b["tail"][:2]))
            for l in layers.all() if l.type == "BONE" for b in l.bones}


def drag(name, part, by, alt="0"):
    b = find(name)[1]
    x, y = b["tail" if part == "TIP" else "head"][:2]
    return A.bone_drag(bone=name, part=part, x=repr(x), y=repr(y), to_x=repr(x + by), to_y=repr(y + by), stretch=alt)


def around(name):
    x, y = find(name)[1]["head"][:2]
    return {"origin_x": repr(x), "origin_y": repr(y)}


EDITS = {
    "G": lambda b: A.translate(move_x=str(HAIR), move_y="0"),
    "R": lambda b: A.rotate(angle=".001"),
    "S": lambda b: A.resize(scale="1.00001"),
    "tip": lambda b: drag(b, "TIP", HAIR),
    "base": lambda b: drag(b, "HEAD", HAIR),
    "alt tip": lambda b: drag(b, "TIP", HAIR, "1"),
    "box move": lambda b: A.transform(move_x=str(HAIR), move_y="0"),
    "box turn": lambda b: A.transform(angle=".001", **around(b)),
    "box size": lambda b: A.transform(scale_x="1.00001", scale_y="1.00001", **around(b)),
}


def check(what, frame, picks, edits=tuple(EDITS), others=()):
    """Nothing shifts, on the frame, on coming back to it and on the `others`."""
    for name in picks:
        for edit in edits:
            was = {}
            for f in (*others, frame):
                doc.frame_current = f
                was[f] = places()
            layer, _ = find(name)
            layers.active = layer
            A.select_none()
            layer.select_bone(name)
            assert EDITS[edit](name) == DONE, (what, edit, name)
            now = [("now", frame, places())]
            for f in (*others, frame):
                doc.frame_current = f
                now.append(("then", f, places()))
            for when, f, p in now:
                off = max((max(math.dist(p[n][:2], q[:2]), math.dist(p[n][2:], q[2:])), n) for n, q in was[f].items())
                if off[0] > 2e-3:
                    failed.append("%s: %s of %s on %d, %s on %d %s is %.4f off" % (what, edit, name, frame, when, f, off[1], off[0]))
            assert ops.ed.undo() == DONE


def symmetric():
    p = places()
    return max(max(abs(p[n][0] + p[n[:-1] + "R"][0]), abs(p[n][1] - p[n[:-1] + "R"][1]), abs(p[n][2] + p[n[:-1] + "R"][2]),
                   abs(p[n][3] - p[n[:-1] + "R"][3])) for n in p if n.endswith("_L"))


# Mirror X, two legs with the one IK Base on the hips.
new()
add("Body", "hips", (0, 0), (0, .8))
for side, m in (("_L", 1), ("_R", -1)):
    add("Body", "thigh" + side, (m * .2, 0), (m * .45, -.8), "hips")
    add("Body", "shin" + side, (m * .45, -.8), (m * .2, -1.6), "thigh" + side)
base("hips")
pin("shin_L")
pin("shin_R")
lower(5, -.15)
lower(12, .1)
doc.frame_current = 0
assert ops.layer.mirror_x_set(layer=str(named("Body").id), on="1") == DONE
check("Mirror X, legs with one IK Base", 8, ("thigh_L", "shin_L"))
doc.frame_current = 8
named("Body").select_bone("thigh_L")
assert A.rotate(angle="20") == DONE
if symmetric() > 2e-3:
    failed.append("Mirror X: a thigh turned by 20, the sides are %.4f apart" % symmetric())

# Mirror X, a hand below a pinned arm, the arms not keyed.
new()
body()
for side, m in (("_L", 1), ("_R", -1)):
    arm(side, m)
    base("up" + side)
    pin("lo" + side)
lower(5, -.15)
lower(12, .1)
doc.frame_current = 0
assert ops.layer.mirror_x_set(layer=str(named("Body").id), on="1") == DONE
check("Mirror X, hands below pinned arms", 8, ("hand_L", "lo_L"))

# A hand below a pinned arm.
for keep_angle in (True, False):
    new()
    body()
    arm()
    base("up")
    pin("lo", keep_angle=keep_angle)
    turn(5, hips=.2)
    turn(12, hips=-.17)
    check("A hand below a pinned arm, Keep Angle %s" % keep_angle, 8, ("hand",))

# A connected bone below a chest that a constraint turns, with IK and without.
for kind in ("COPY_ROTATION", "TRACK_TO"):
    for pinned in (True, False):
        new()
        body()
        arm()
        layers.active = named("Body")
        assert A.bone_relations_set(bone="lo", connected="1") == DONE
        chest_turned_by(kind)
        if pinned:
            base("up")
            pin("lo")
        turn(5, hips=.2)
        turn(12, hips=-.15)
        check("Below a chest with %s, %s" % (kind, "pinned" if pinned else "no IK"), 12, ("lo", "up"))

# The hips dragged with Alt, the hand in a bone layer of its own.
for to in ("T", "SCENE"):
    new(hand_apart=True)
    body()
    arm(hand_apart=True)
    base("chest")
    pin("lo", to)
    turn(5, hips=.06, chest=.02)
    turn(12, hips=.2, chest=.06)
    check("The hips with Alt, the hand in a layer of its own, pinned to %s" % to, 12, ("hips",), ("alt tip", "tip"))

# A hand that turns with its arm (Keep Angle off), the arm dragged with Alt.
new()
body()
arm("_L", 1)
arm("_R", -1)
base("chest", pinned=True)
pin("lo_L", "T", keep_angle=False)
pin("lo_R", "T", keep_angle=False)
lower(12, -.081)
lower(16, .019)
turn(12, chest=-.154)
turn(16, chest=-.08)
check("The arm dragged with Alt, its hand turning with it", 1, ("lo_L",), ("alt tip", "tip"))

# An IK Base above the arm, pinned itself: what the arm hangs from is held too.
new()
body()
arm("_L", 1)
arm("_R", -1)
base("chest", pinned=True)
pin("lo_L")
pin("lo_R")
turn(4, hips=.12, chest=-.12)
turn(12, hips=-.1, chest=.15)
check("Below a pinned IK Base", 6, ("up_L", "lo_L"))

# Two arms from a chest they share, that a constraint turns, one too short for its pin there.
new()
body()
arm("_L", 1)
arm("_R", -1)
chest_turned_by("COPY_ROTATION")
base("hips")
pin("lo_L", keep_angle=False)
pin("lo_R", keep_angle=False)
lower(4, -.13)
check("Two arms from one chest", 2, ("hips",))

if failed:
    print("\n".join(failed))
assert not failed, "%d edits by a hair moved something" % len(failed)
print("ok")
