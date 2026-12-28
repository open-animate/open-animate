"""Bones that hang from a bone of the bone layer around theirs, edited as those of one bone layer are: Symmetrize puts the other side
at the mirror image, hung from the other side's bone; Move Without Children leaves them where they are; and a Make Parent that is
refused leaves them hanging as they were.

Run with:  OpenAnimate --background --python tests/test_hung_bones_edited.py
"""

import math

import oanim

ops, doc, layers = oanim.ops, oanim.data.document, oanim.data.layers
DONE = {"FINISHED"}


def bone(layer, name, head, tail, parent="", outer=""):
    layers.active = layers[layer]
    ops.armature.select_none()
    assert ops.armature.bone_add(name=name, head_x=str(head[0]), head_y=str(head[1]), tail_x=str(tail[0]), tail_y=str(tail[1]),
                                 parent=parent) == DONE
    if outer:
        assert ops.armature.bone_parent_set(bone=name, parent=outer, parent_layer=str(layers["Body"].id)) == DONE


def scene(size=(1, 1)):
    """A bone layer, Body, with another, Arm, in it."""
    assert ops.wm.read_homefile(confirmed="1") == DONE
    doc.frame_current = 0
    ops.layer.select_none()
    assert ops.layer.new_bone() == DONE
    layers.active.name = "Body"
    assert ops.layer.new_bone() == DONE
    layers.active.name = "Arm"
    if layers["Arm"].parent is None:
        assert ops.layer.move_to_group(group=str(layers["Body"].id)) == DONE
    layers["Arm"].scale_x, layers["Arm"].scale_y = size


def ends(layer, name):
    b = next(b for b in layers[layer].bones if b["name"] == name)
    return [layers[layer].to_document(b[e][:2]) for e in ("head", "tail")]


def apart(a, b):
    return max(math.dist(p, q) for p, q in zip(a, b))


def pick(layer, *names):
    for other in ("Body", "Arm"):
        layers.active = layers[other]
        ops.armature.select_none()
    layers.active = layers[layer]
    for name in names:
        layers[layer].select_bone(name, extend=True)


# --- Symmetrize: the other arm at the mirror image, made or there already, hung from the same bone or its other side
for size in ((1, 1), (1.3, 1.3), (-1, 1)):
    for sided in (False, True):
        for there in ("", "there", "loose"):
            what = (size, "sided" if sided else "chest", there or "made")
            scene(size)
            bone("Body", "Chest", (0, 0), (0, .8))
            if sided:
                bone("Body", "Shoulder_L", (0, .8), (.3, .9), "Chest")
                bone("Body", "Shoulder_R", (0, .8), (-.3, .9), "Chest")
            for side in ("_L", "_R")[:2 if there else 1]:
                way = 1 if side == "_L" else -1
                hangs = "" if there == "loose" and side == "_R" else "Shoulder" + side if sided else "Chest"
                bone("Arm", "Up" + side, (.4 * way, .9), (1 * way, .7), outer=hangs)
                bone("Arm", "Lo" + side, (1 * way, .7), (1.6 * way, .9 + .3 * (way < 0)), "Up" + side)
            pick("Arm", "Up_L", "Lo_L")
            left = [ends("Arm", n) for n in ("Up_L", "Lo_L")]
            assert ops.armature.symmetrize() == DONE, what
            for name, was in zip(("Up", "Lo"), left):
                assert apart(ends("Arm", name + "_L"), was) < 1e-4, (what, name, "the side copied stays")
                assert apart(ends("Arm", name + "_R"), [(-x, y) for x, y in was]) < 1e-4, (what, name, ends("Arm", name + "_R"), was)
            # It follows that side's bone alone.
            rest = ends("Arm", "Up_R"), ends("Arm", "Up_L")
            doc.frame_current = 5
            turned = "Shoulder_R" if sided else "Chest"
            angle = next(b for b in layers["Body"].bones if b["name"] == turned)["angle"]
            layers["Body"].bone_set(turned, angle=angle + .5)
            now = ends("Arm", "Up_R"), ends("Arm", "Up_L")
            assert apart(rest[0], now[0]) > .1 and (apart(rest[1], now[1]) > .1) == (not sided), (what, rest, now)

# --- Move Without Children, and Clear Rotation with it: a forearm hung from the arm in the bone layer around it stays, and the hand below it
for op, options in (("rotate", {"angle": "40"}), ("translate", {"move_x": ".3", "move_y": ".2"}), ("resize", {"scale": "1.5"}),
                    ("clear_rotation", {})):
    for size in ((1, 1), (-1.2, 1.2)):
        scene(size)
        bone("Body", "Up", (0, 0), (1, 0))
        bone("Arm", "Lo", (1, 0), (1.8, .2), outer="Up")
        bone("Arm", "Hand", (1.8, .2), (2.1, .2), "Lo")
        doc.frame_current = 5
        layers["Body"].bone_set("Up", angle=.5)
        doc.frame_current = 0
        doc.frame_current = 10
        was = ends("Arm", "Lo") + ends("Arm", "Hand")
        pick("Body", "Up")
        up = ends("Body", "Up")
        assert getattr(ops.armature, op)(without_children="1", **options) == DONE
        assert apart(up, ends("Body", "Up")) > .1, (op, size)
        assert apart(was, ends("Arm", "Lo") + ends("Arm", "Hand")) < 1e-3, (op, size, was, ends("Arm", "Lo"))
        doc.frame_current = 0
        doc.frame_current = 10
        assert apart(was, ends("Arm", "Lo") + ends("Arm", "Hand")) < 1e-3, (op, size, "come back to", was, ends("Arm", "Lo"))
        # (Off, it goes along.)
        pick("Body", "Up")
        assert ops.armature.rotate(angle="30", without_children="0") == DONE
        assert apart(was, ends("Arm", "Lo") + ends("Arm", "Hand")) > .1, (op, size)

# --- The Transform Bones box: what hangs from the bone it moves stays, in one bone layer or in one inside; the drag of the box itself
# too, and given up all is as it was. One that is picked goes along
CAGE = {"lo_x": "-1", "lo_y": "-1", "hi_x": "1", "hi_y": "1", "cells": "1", "nodes": "-1 -1 1 -1.3 -1 1 1.3 1.4"}


def arm_scene(inner, size=(1, 1)):
    """An arm posed on frame 5 with a forearm and a hand below it, not joined, in its bone layer or in the one inside; on frame 10,
    the arm picked."""
    scene(size)
    bone("Body", "Up", (0, 0), (1, 0))
    where = "Arm" if inner else "Body"
    bone(where, "Lo", (1, 0), (1.8, .2), **({"outer": "Up"} if inner else {"parent": "Up"}))
    bone(where, "Hand", (1.8, .2), (2.1, .2), "Lo")
    doc.frame_current = 5
    layers["Body"].bone_set("Up", angle=.5)
    doc.frame_current = 0
    doc.frame_current = 10
    pick("Body", "Up")
    return where


for inner, size in ((False, (1, 1)), (True, (1, 1)), (True, (-1.2, 1.2))):
    for op, options in (("transform", {"angle": "40", "origin_x": "0", "origin_y": "0"}),
                        ("transform", {"move_x": ".3", "move_y": ".2"}),
                        ("transform", {"scale_x": "1.5", "scale_y": "1.5"}), ("cage_transform", CAGE)):
        where = arm_scene(inner, size)
        up, was = ends("Body", "Up"), ends(where, "Lo") + ends(where, "Hand")
        assert getattr(ops.armature, op)(**options) == DONE
        assert apart(up, ends("Body", "Up")) > .1, (inner, op)
        for again in range(2):
            assert apart(was, ends(where, "Lo") + ends(where, "Hand")) < 1e-3, (inner, size, op, options, again, was, ends(where, "Lo"))
            doc.frame_current = 0
            doc.frame_current = 10
        assert ops.ed.undo() == DONE
        doc.frame_current = 10
        assert apart(was, ends(where, "Lo") + ends(where, "Hand")) < 1e-5 and apart(up, ends("Body", "Up")) < 1e-5

for inner in (False, True):
    for cancel in (False, True):
        where = arm_scene(inner)
        up, was = ends("Body", "Up"), ends(where, "Lo") + ends(where, "Hand")
        assert ops.wm.tool_transform_bones() == DONE
        seen = []
        # (Off the box's middle, where its pivot is.)
        start = [400 + 100 * (up[0][0] * .7 + up[1][0] * .3), 300 - 100 * (up[0][1] * .7 + up[1][1] * .3)]
        oanim.wm.box_gizmo([{"x": start[0], "y": start[1]}, {"x": start[0], "y": start[1], "down": True}])
        for by in (20, 60, 40):
            oanim.wm.box_gizmo([{"x": start[0] + by, "y": start[1] + by, "down": True}] * 2)
            seen.append((apart(up, ends("Body", "Up")), apart(was, ends(where, "Lo") + ends(where, "Hand"))))
        oanim.wm.box_gizmo([{"x": start[0] + by, "y": start[1] + by, "down": cancel, "escape": cancel}])
        oanim.wm.box_gizmo([{"x": start[0] + by, "y": start[1] + by}])
        assert all(moved > .1 and stays < 1e-3 for moved, stays in seen), (inner, seen)
        assert (apart(up, ends("Body", "Up")) < 1e-5) == cancel, (inner, cancel)
        assert apart(was, ends(where, "Lo") + ends(where, "Hand")) < 1e-3, (inner, cancel)
ops.wm.tool_select()

# --- Alt dragging the arm's tip or base (it stretches): the forearm stays too, in one bone layer or in one inside, picked or not; so
# as the drag goes on, and let go of Alt on the way it goes along again
for inner in (False, True):
    for part in ("TIP", "HEAD"):
        where = arm_scene(inner)
        up, was = ends("Body", "Up"), ends(where, "Lo") + ends(where, "Hand")
        p = up[part == "TIP"]
        q = (p[0] + .3, p[1] - .4)
        assert ops.armature.bone_drag(bone="Up", part=part, x=repr(p[0]), y=repr(p[1]), to_x=repr(q[0]), to_y=repr(q[1]),
                                      stretch="1") == DONE
        assert math.dist(ends("Body", "Up")[part == "TIP"], q) < 1e-3, (inner, part, ends("Body", "Up"), q)
        assert apart(was, ends(where, "Lo") + ends(where, "Hand")) < 1e-3, (inner, part, was, ends(where, "Lo"))
        doc.frame_current = 0
        doc.frame_current = 10
        assert apart(was, ends(where, "Lo") + ends(where, "Hand")) < 1e-3, (inner, part, "come back to")

import _oanim
ops.wm.tool_select()
for inner in (False, True):
    where = arm_scene(inner)
    up, was = ends("Body", "Up"), ends(where, "Lo") + ends(where, "Hand")
    p = up[1]
    assert _oanim.bone_drag_begin(p[0], p[1], 100.0, True)
    seen = []
    for by, alt in ((.2, True), (.5, True), (.4, False), (.3, True)):
        assert _oanim.bone_drag_update(p[0] + by, p[1] - by, alt)
        seen.append(apart(was, ends(where, "Lo") + ends(where, "Hand")))
    assert _oanim.bone_drag_end(p[0] + by, p[1] - by, True)
    assert max(seen[0], seen[1], seen[3]) < 1e-3 and seen[2] > .1, (inner, seen)
    assert apart(up, ends("Body", "Up")) > .1 and apart(was, ends(where, "Lo") + ends(where, "Hand")) < 1e-3, inner

# --- Move Without Children with an arm and a hand picked, not the forearm between them: both move, the forearm and a finger that
# isn't picked stay, one that is goes along; in one bone layer, or from the forearm on in one inside
for inner in (False, True):
    for op, options in (("translate", {"move_x": ".3", "move_y": ".2"}), ("rotate", {"angle": "40"}), ("resize", {"scale": "1.5"})):
        for picked in (("Up", "Hand"), ("Hand",), ("Up", "Hand", "Finger"), ("Up", "Lo", "Hand"), ("Up", "Lo")):
            what = (inner, op, picked)
            where = arm_scene(inner)
            doc.frame_current = 0
            bone(where, "Finger", (2.1, .2), (2.3, .3), "Hand")
            doc.frame_current = 10
            at = {"Up": "Body", "Lo": where, "Hand": where, "Finger": where}
            pick("Body")
            for name in picked:
                layers[at[name]].select_bone(name, extend=True)
            layers.active = layers["Body" if "Up" in picked else where]
            was = {name: ends(at[name], name) for name in at}
            assert getattr(ops.armature, op)(without_children="1", **options) == DONE, what
            now = {name: ends(at[name], name) for name in at}
            for name in at:
                if name not in picked:
                    assert apart(was[name], now[name]) < 1e-3, (what, name, was[name], now[name])
            moved = {"translate": lambda p, base: (p[0] + .3, p[1] + .2),
                     "rotate": lambda p, base: (base[0] + (p[0] - base[0]) * math.cos(math.radians(40)) - (p[1] - base[1]) * math.sin(math.radians(40)),
                                                base[1] + (p[0] - base[0]) * math.sin(math.radians(40)) + (p[1] - base[1]) * math.cos(math.radians(40))),
                     "resize": lambda p, base: (base[0] + (p[0] - base[0]) * 1.5, base[1] + (p[1] - base[1]) * 1.5)}[op]
            for name in picked:
                # The first of those picked one below the other takes the rest along (a size as a bone passes it on).
                if name == picked[0] or name == "Hand" and "Lo" not in picked:
                    assert apart(now[name], [moved(p, was[name][0]) for p in was[name]]) < 1e-3, (what, name, was[name], now[name])
                else:
                    assert apart(was[name], now[name]) > .05, (what, name)
            assert ops.ed.undo() == DONE
            doc.frame_current = 10
            assert max(apart(was[name], ends(at[name], name)) for name in at) < 1e-5, what

# As R turns them too, and the same once let go
for inner in (False, True):
    where = arm_scene(inner)
    layers["Body"].select_bone("Up")
    assert ops.armature.rotate(angle="1", without_children="1") == DONE and ops.ed.undo() == DONE
    doc.frame_current = 10
    pick("Body", "Up")
    layers[where].select_bone("Hand", extend=True)
    layers.active = layers["Body"]
    lo, hand, seen = ends(where, "Lo"), ends(where, "Hand"), []
    assert oanim.wm.bone_rotate_drag((10, 35, 20), during=lambda d: seen.append((apart(lo, ends(where, "Lo")), ends(where, "Hand"))))
    assert max(moved for moved, _ in seen) < 1e-3, (inner, seen)
    assert all(math.dist(at[0], hand[0]) < 1e-3 and math.dist(at[1], hand[1]) > .04 for _, at in seen), (inner, hand, seen)
    assert apart(seen[-1][1], ends(where, "Hand")) < 1e-3 and apart(lo, ends(where, "Lo")) < 1e-3, inner

# --- Make Parent refused (a bone can't hang from one of its children): nothing changes
for kind in ("OFFSET", "CONNECTED"):
    scene()
    bone("Body", "Chest", (0, 0), (0, .8))
    bone("Arm", "Up", (.2, .8), (1, .7), outer="Chest")
    bone("Arm", "Lo", (1, .7), (1.6, .8), "Up")
    doc.frame_current = 10
    layers["Body"].bone_set("Chest", angle=math.pi / 2 + .6)
    was = ends("Arm", "Lo")
    doc.frame_current = 0
    pick("Arm", "Up", "Lo")
    assert ops.armature.parent_set(type=kind) == {"CANCELLED"}
    doc.frame_current = 10
    assert apart(was, ends("Arm", "Lo")) < 1e-5, (kind, was, ends("Arm", "Lo"))


# --- Move Without Children with Auto-Freeze Keys on: a bone kept where it is on that frame keeps its place on the poses of the bone
# layer around it too, as on its own
for op, options in (("rotate", {"angle": "-12"}), ("translate", {"move_x": ".2", "move_y": "-.1"})):
    for posed in ((5, 12, 18), (3, 12)):
        scene()
        doc.auto_key = doc.auto_freeze_keys = True
        bone("Body", "Hip", (0, -.6), (0, 0))
        bone("Body", "Chest", (0, 0), (0, .6), "Hip")
        bone("Arm", "Prop", (.1, .6), (.6, .9), outer="Chest")
        bone("Arm", "Tip", (.6, .9), (.8, .9), "Prop")

        def turn(layer, name, by, frame):
            doc.frame_current = frame
            layers[layer].bone_set(name, angle=next(b for b in layers[layer].bones if b["name"] == name)["setup_angle"] + by)

        for n, frame in enumerate(posed):
            turn("Body", "Chest", (.05, -.3, .1)[n], frame)
        turn("Arm", "Prop", .7, 8)
        turn("Arm", "Prop", .5, 24)
        was = {}
        for frame in (0, *posed, 8, 24):
            doc.frame_current = frame
            was[frame] = ends("Arm", "Prop") + ends("Arm", "Tip")
        doc.frame_current = 8
        pick("Body", "Chest")
        chest = ends("Body", "Chest")
        assert getattr(ops.armature, op)(without_children="1", **options) == DONE
        assert apart(chest, ends("Body", "Chest")) > .05
        for frame in was:
            doc.frame_current = frame
            now = ends("Arm", "Prop") + ends("Arm", "Tip")
            assert apart(was[frame], now) < 1e-3, (op, posed, frame, was[frame], now)
doc.auto_freeze_keys = False

print("hung bones edited: ok")
