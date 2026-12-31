"""A hand pinned by its IK End stays on its pin when the body it hangs from is moved, turned or sized, however that is done.

Run with:  OpenAnimate --background --python tests/test_pinned_hand_body_moved.py
"""

import math

import _oanim
import oanim

ops, doc, layers = oanim.ops, oanim.data.document, oanim.data.layers
DONE = {"FINISHED"}
PIN = (2.1, 1)


def bone(layer, name, head, tail, parent=""):
    layers.active = layers[layer]
    ops.armature.select_none()
    assert ops.armature.bone_add(name=name, head_x=str(head[0]), head_y=str(head[1]), tail_x=str(tail[0]), tail_y=str(tail[1]),
                                 parent=parent) == DONE


def scene(inner=False, connected=False):
    """Hips, chest, arm, forearm and hand, the hand pinned to the scene: in one bone layer, or the arm in one inside, hung from
    the chest. Gives the arm's bone layer's name."""
    assert ops.wm.read_homefile(confirmed="1") == DONE
    doc.frame_current = 0
    ops.layer.select_none()
    assert ops.layer.new_bone() == DONE
    layers.active.name = "Body"
    bone("Body", "Hips", (0, -.6), (0, 0))
    bone("Body", "Chest", (0, 0), (.2, .8), "Hips")
    arm = "Body"
    if inner:
        arm = "Arm"
        layers.active = layers["Body"]
        assert ops.layer.new_bone() == DONE
        layers.active.name = arm
        if layers[arm].parent is None:
            assert ops.layer.move_to_group(group=str(layers["Body"].id)) == DONE
    bone(arm, "Up", (.2, .8), (1, 1), "" if inner else "Chest")
    if inner:
        assert ops.armature.bone_parent_set(bone="Up", parent="Chest", parent_layer=str(layers["Body"].id)) == DONE
    elif connected:
        assert ops.armature.bone_relations_set(bone="Up", connected="1") == DONE
    bone(arm, "Fore", (1, 1), (1.6, .8), "Up")
    bone(arm, "Hand", (1.6, .8), PIN, "Fore")
    assert ops.armature.ik_end_add(bone="Hand") == DONE
    if not inner:
        assert ops.armature.ik_base_add(bone="Chest") == DONE
    assert ops.armature.ik_pin_set(bone="Hand", type="IK_END", to="SCENE") == DONE
    return arm


def ends(layer, name):
    b = next(b for b in layers[layer].bones if b["name"] == name)
    return [layers[layer].to_document(b[e][:2]) for e in ("head", "tail")]


def apart(a, b):
    return max(math.dist(p, q) for p, q in zip(a, b))


def off_pin(arm):
    return math.dist(ends(arm, "Hand")[1], PIN)


def turn(layer, name, by, frame):
    """Keyed turned `by` radians from its setup on `frame`."""
    doc.frame_current = frame
    b = next(b for b in layers[layer].bones if b["name"] == name)
    layers[layer].bone_set(name, angle=b["setup_angle"] + by)


def pick(layer, *names):
    for other in layers:
        if other.type == "BONE":
            layers.active = other
            ops.armature.select_none()
    layers.active = layers[layer]
    for name in names:
        layers[layer].select_bone(name, extend=True)


# --- Move Without Children: chest and arm stay as they show, and the hand on its pin; one step of undo
MOVES = (("rotate", {"angle": "-28"}), ("resize", {"scale": "1.4"}), ("translate", {"move_x": ".2", "move_y": ".1"}),
         ("clear_rotation", {}))
for connected in (False, True):
    for op, options in MOVES:
        arm = scene(connected=connected)
        turn("Body", "Chest", -.3, 5)
        turn("Body", "Hips", -.2, 5)
        doc.frame_current = 10
        was = [ends(arm, n) for n in ("Chest", "Up", "Fore", "Hand")]
        assert off_pin(arm) < 1e-3
        pick("Body", "Hips")
        hips = ends("Body", "Hips")
        assert getattr(ops.armature, op)(without_children="1", **options) == DONE
        assert apart(hips, ends("Body", "Hips")) > .05, op
        for again in range(2):
            now = [ends(arm, n) for n in ("Chest", "Up", "Fore", "Hand")]
            assert max(map(apart, was, now)) < 2e-3, (op, connected, again, was, now)
            doc.frame_current = 0
            doc.frame_current = 10
        assert ops.ed.undo() == DONE
        doc.frame_current = 10
        assert apart(hips, ends("Body", "Hips")) < 1e-5, op

# --- The arm's own shoulder put back: joined to the chest's tip it goes along with that, the arm bending for the hand to stay
arm = scene(connected=True)
turn("Body", "Chest", -.3, 5)
doc.frame_current = 10
pick("Body", "Chest")
up = ends(arm, "Up")
assert ops.armature.rotate(angle="15", without_children="1") == DONE
assert apart(up, ends(arm, "Up")) > .05 and off_pin(arm) < 1e-3, off_pin(arm)
doc.frame_current = 0
doc.frame_current = 10
assert off_pin(arm) < 1e-3, off_pin(arm)

# --- The same as the drag goes on, not only once it is let go of
arm = scene()
turn("Body", "Chest", -.3, 5)
doc.frame_current = 10
pick("Body", "Hips")
assert ops.armature.rotate(angle="1", without_children="1") == DONE
was, seen = [ends(arm, n) for n in ("Chest", "Up", "Fore", "Hand")], []


def during(degrees):
    seen.append(max(map(apart, was, [ends(arm, n) for n in ("Chest", "Up", "Fore", "Hand")])))


assert oanim.wm.bone_rotate_drag((-10, -25, -40), during=during)
assert len(seen) == 3 and max(seen) < 2e-3, seen
assert off_pin(arm) < 1e-3

# --- The arm in a bone layer inside, hung from the chest: on the Pose frame and on a frame the arm is keyed, moved by the operator
# and as the drag goes on; nothing keyed where the pin holds the hand by itself
def go(frame):
    """`frame`, "Pose" being the pose on frame 0."""
    doc.frame_current = 3
    doc.frame_current = 0 if frame == "Pose" else frame
    if frame == "Pose":
        oanim.wm.set_edit_mode("POSE")


for frame, arm_keyed in (("Pose", False), ("Pose", True), (10, True), (6, True), (6, False)):
    for op, options in (("rotate", {"angle": "-6"}), ("translate", {"move_x": ".15", "move_y": "-.05"}), ("resize", {"scale": ".98"})):
        what = (frame, arm_keyed, op)
        arm = scene(inner=True)
        if arm_keyed:
            turn(arm, "Fore", -.5, 10)
        pick("Body", "Hips")
        go(frame)
        assert oanim.wm.edit_mode() == "POSE" or frame != "Pose", what
        was = ends(arm, "Hand")[1]
        keys = set(layers[arm].key_frames)
        hips = ends("Body", "Hips")
        assert getattr(ops.armature, op)(**options) == DONE, what
        assert apart(hips, ends("Body", "Hips")) > .01, what
        assert math.dist(ends(arm, "Hand")[1], was) < 1e-3, (what, was, ends(arm, "Hand")[1])
        go(frame)
        assert math.dist(ends(arm, "Hand")[1], was) < 1e-3, (what, "come back to", was, ends(arm, "Hand")[1])
        assert arm_keyed or frame == "Pose" or set(layers[arm].key_frames) == keys, (what, layers[arm].key_frames)
        assert ops.ed.undo() == DONE
        go(frame)
        assert apart(hips, ends("Body", "Hips")) < 1e-5 and math.dist(ends(arm, "Hand")[1], was) < 1e-5, what

arm = scene(inner=True)
turn(arm, "Up", -.2, 10)
go(10)
pick("Body", "Hips")
was, seen, fore = ends(arm, "Hand")[1], [], ends(arm, "Fore")
assert oanim.wm.bone_rotate_drag((-3, -9, -6), during=lambda degrees: seen.append(math.dist(ends(arm, "Hand")[1], was)))
assert len(seen) == 3 and max(seen) < 1e-3, seen
assert math.dist(ends(arm, "Hand")[1], was) < 1e-3
# (Given up, all as it was.)
now = [ends(arm, n) for n in ("Up", "Fore", "Hand")]
assert oanim.wm.bone_rotate_drag((5, -9), confirm=False)
assert max(map(apart, now, [ends(arm, n) for n in ("Up", "Fore", "Hand")])) < 1e-6

# --- With the arm keyed before the edit, not after: a key made on the body moves it on the arm's key too, and the hand still stays
for frame in (8, 13):
    arm = scene(inner=True)
    turn(arm, "Fore", .06, 5)
    go(frame)
    was = ends(arm, "Hand")[1]
    pick("Body", "Hips", "Chest")
    assert ops.armature.translate(move_x=".05", move_y=".04") == DONE
    for again in range(2):
        assert math.dist(ends(arm, "Hand")[1], was) < 1e-3, (frame, again, was, ends(arm, "Hand")[1])
        go(frame)

# --- Where the body is too far away for the hand to reach its pin, an edit doesn't take it off the pin on the other frames, and it
# goes back on where it can reach
for inner in (False, True):
    for op, there, back in (("rotate", {"angle": "-10"}, {"angle": "10"}), ("translate", {"move_x": ".4"}, {"move_x": "-.4"})):
        arm = scene(inner=inner)
        for frame, hips, chest in ((5, 0, -.1), (10, .2, .2), (16, -.05, -.1)):
            turn("Body", "Hips", hips, frame)
            turn("Body", "Chest", chest, frame)
        off = {}
        for frame in (8, 16, 20):
            doc.frame_current = frame
            off[frame] = off_pin(arm)
        assert off[8] > .1 and off[16] < 1e-3 and off[20] < 1e-3, off
        for options, reaches in ((there, True), (back, False), (there, True)):
            doc.frame_current = 8
            pick("Body", "Hips")
            assert getattr(ops.armature, op)(**options) == DONE
            doc.frame_current = 0
            for frame in (8, 16, 20):
                doc.frame_current = frame
                on = off_pin(arm) < 5e-3
                assert on == (frame != 8 or reaches), (inner, op, options, frame, off_pin(arm))

# --- Taken out of reach by the edit itself, the same
arm = scene()
for frame, by in ((6, .1), (16, -.05)):
    turn("Body", "Hips", by, frame)
doc.frame_current = 9
pick("Body", "Hips")
assert ops.armature.rotate(angle="25") == DONE
assert off_pin(arm) > .1
doc.frame_current = 16
assert off_pin(arm) < 1e-3, off_pin(arm)

# --- A hand keyed off its pin on purpose stays where it was put
arm = scene()
turn(arm, "Up", .5, 8)
doc.frame_current = 8
was = ends(arm, "Hand")[1]
assert math.dist(was, PIN) > .3
pick("Body", "Hips")
assert ops.armature.rotate(angle="-4") == DONE
assert math.dist(ends(arm, "Hand")[1], was) < 1e-3
doc.frame_current = 16
assert math.dist(ends(arm, "Hand")[1], was) < 1e-3

# --- The Transform Bones box on the body: the hand stays on its pin too, and what isn't picked where it is; so while it is dragged,
# the same let go, and one step of undo. Around the hand, or an arm with it, the box takes the hand along
CAGE = {"lo_x": "-1", "lo_y": "-1", "hi_x": "1", "hi_y": "1", "cells": "1", "nodes": "-1 -1 1 -1.1 -1 1 1.1 1.2"}
BOXES = (("transform", {"angle": "8", "origin_x": "0", "origin_y": "0"}), ("transform", {"move_x": ".06", "move_y": ".04"}),
         ("transform", {"scale_x": "1.1", "scale_y": "1.1"}), ("cage_transform", CAGE))
for inner in (False, True):
    # (In a bone layer inside, an arm keyed off its pin leans a hair with the body's curve, as with G: not looked at here.)
    for bends in ((),) if inner else ((), (("Fore", .1, 5),), (("Fore", .1, 5), ("Hand", -.1, 16))):
        for picked in (("Hips",), ("Chest",), ("Hips", "Chest")):
            for frame in (8, 16, 20):
                for op, options in BOXES:
                    what = (inner, bends, picked, frame, op, options)
                    arm = scene(inner)
                    turn("Body", "Hips", -.1, 12)
                    for name, by, at in bends:
                        turn(arm, name, by, at)
                    doc.frame_current = 0
                    doc.frame_current = frame
                    was, body = [ends(arm, n) for n in ("Up", "Fore", "Hand")], [ends("Body", n) for n in ("Hips", "Chest")]
                    pick("Body", *picked)
                    assert getattr(ops.armature, op)(**options) == DONE
                    assert max(apart(a, ends("Body", n)) for a, n in zip(body, ("Hips", "Chest"))) > .02, what
                    for again in range(2):
                        for a, n in zip(was, ("Up", "Fore", "Hand")):
                            assert apart(a, ends(arm, n)) < 1e-3, (what, again, n, a, ends(arm, n))
                        doc.frame_current = 0
                        doc.frame_current = frame
                    assert ops.ed.undo() == DONE
                    doc.frame_current = frame
                    assert max(apart(a, ends(arm, n)) for a, n in zip(was, ("Up", "Fore", "Hand"))) < 1e-5, what

# With Auto Keying off no key is made and its path holds the hand already: nothing is turned on top of that
for frame in (8, 16):
    for op, options in BOXES:
        arm = scene()
        turn("Body", "Hips", -.1, 12)
        doc.frame_current = 0
        doc.frame_current = frame
        doc.auto_key = False
        was = [ends(arm, n) for n in ("Up", "Fore", "Hand")]
        pick("Body", "Chest")
        assert getattr(ops.armature, op)(**options) == DONE
        now = [ends(arm, n) for n in ("Up", "Fore", "Hand")]
        assert max(apart(a, b) for a, b in zip(was, now)) < 1e-3, (frame, op, options, was, now)
doc.auto_key = True

for picked in (("Hand",), ("Up", "Fore", "Hand"), ("Hips", "Hand")):
    arm = scene()
    turn("Body", "Hips", -.1, 12)
    doc.frame_current = 8
    pick("Body", *picked)
    hand = ends(arm, "Hand")
    assert ops.armature.transform(move_x=".1", move_y="-.2") == DONE
    for again in range(2):
        assert apart([(x + .1, y - .2) for x, y in hand], ends(arm, "Hand")) < 1e-3, (picked, hand, ends(arm, "Hand"))
        doc.frame_current = 0
        doc.frame_current = 8

for cancel in (False, True):
    arm = scene()
    turn("Body", "Hips", -.1, 12)
    turn(arm, "Fore", .1, 5)
    doc.frame_current = 0
    doc.frame_current = 8
    chest, hand, seen = ends("Body", "Chest"), ends(arm, "Hand"), []
    pick("Body", "Chest")
    assert ops.wm.tool_transform_bones() == DONE
    # (Off the box's middle, where its pivot is.)
    start = [400 + 100 * (chest[0][0] * .7 + chest[1][0] * .3), 300 - 100 * (chest[0][1] * .7 + chest[1][1] * .3)]
    oanim.wm.box_gizmo([{"x": start[0], "y": start[1]}, {"x": start[0], "y": start[1], "down": True}])
    for by in (5, 30, 12):
        oanim.wm.box_gizmo([{"x": start[0] + by, "y": start[1] - by, "down": True}] * 2)
        seen.append((apart(chest, ends("Body", "Chest")), apart(hand, ends(arm, "Hand"))))
    oanim.wm.box_gizmo([{"x": start[0] + by, "y": start[1] - by, "down": cancel, "escape": cancel}])
    oanim.wm.box_gizmo([{"x": start[0] + by, "y": start[1] - by}])
    assert all(stays < 1e-3 for _, stays in seen) and max(moved for moved, _ in seen) > .1, seen
    assert (apart(chest, ends("Body", "Chest")) < 1e-5) == cancel and apart(hand, ends(arm, "Hand")) < 1e-3, cancel
    ops.wm.tool_select()

# --- Alt dragging the chest by its tip or its base stretches it alone: the arm stays where it shows and the hand on its pin, with Move
# Without Children or not, the arm keyed or not, as the drag is let go of and come back to
ARM_KEYS = ((), (("Hand", -.11, 5), ("Hand", -.245, 10), ("Up", .154, 16), ("Hand", -.074, 16)))
for connected in (False, True):
    for alone in ("0", "1"):
        for part in ("TIP", "HEAD"):
            for bends in ARM_KEYS:
                for frame in (8, 13, 16):
                    what = (connected, alone, part, bends, frame)
                    arm = scene(connected=connected)
                    turn("Body", "Hips", -.1, 12)
                    for name, by, at in bends:
                        turn(arm, name, by, at)
                    doc.frame_current = 0
                    doc.frame_current = frame
                    was, chest = [ends(arm, n) for n in ("Up", "Fore", "Hand")], ends("Body", "Chest")
                    x, y = chest[part == "TIP"]
                    pick("Body", "Chest")
                    assert ops.armature.bone_drag(bone="Chest", part=part, stretch="1", without_children=alone, x=str(x), y=str(y),
                                                  to_x=str(x - .05), to_y=str(y + .05)) == DONE
                    assert apart(chest, ends("Body", "Chest")) > .05, what
                    for again in range(2):
                        now = [ends(arm, n) for n in ("Up", "Fore", "Hand")]
                        assert math.dist(was[2][1], now[2][1]) < 1e-3, (what, again, was, now)
                        # (Joined to the chest's tip the shoulder goes along with it.)
                        assert connected or max(map(apart, was, now)) < 1e-3, (what, again, was, now)
                        doc.frame_current = 0
                        doc.frame_current = frame
                    assert ops.ed.undo() == DONE
                    doc.frame_current = frame
                    assert apart(chest, ends("Body", "Chest")) < 1e-5, what
                    assert max(map(apart, was, [ends(arm, n) for n in ("Up", "Fore", "Hand")])) < 1e-5, what

# The arm in a bone layer inside: the hand stays at every place the hips or the chest are dragged to and let go of at, also where what
# is between them and the arm comes back to the very place it was; the body moves on the arm's own keys too
for bone_name in ("Hips", "Chest"):
    for part in ("TIP", "HEAD"):
        arm = scene(inner=True)
        turn("Body", "Hips", -.15, 5)
        turn("Body", "Hips", -.05, 16)
        turn(arm, "Fore", -.06, 10)
        go(13)
        layers.active = layers["Body"]
        hand, (x, y) = ends(arm, "Hand")[1], ends("Body", bone_name)[part == "TIP"]
        pick("Body", bone_name)
        places, seen = [(x + i / 150, y + j / 150) for i in range(-8, 9) for j in (-8, -4, 4, 8)], []
        assert _oanim.bone_drag_begin(x, y, 150., True)
        for to_x, to_y in places:
            _oanim.bone_drag_update(to_x, to_y, True)
            seen.append(math.dist(hand, ends(arm, "Hand")[1]))
        _oanim.bone_drag_end(to_x, to_y, True)
        assert max(seen) < 1e-3 and math.dist(hand, ends(arm, "Hand")[1]) < 1e-3, (bone_name, part, seen)
        assert ops.ed.undo() == DONE
        for to_x, to_y in places[::3]:
            go(13)
            pick("Body", bone_name)
            assert ops.armature.bone_drag(bone=bone_name, part=part, stretch="1", x=repr(x), y=repr(y), to_x=repr(to_x), to_y=repr(to_y)) == DONE
            go(13)
            assert math.dist(hand, ends(arm, "Hand")[1]) < 1e-3, (bone_name, part, to_x, to_y, hand, ends(arm, "Hand")[1])
            assert ops.ed.undo() == DONE

# The hips' tip dragged, the chest staying where it was on this frame, and with it the arm, which has nothing to be put back from: the
# hand stays while it is dragged, let go of and come back to, the arm keyed on another frame or never, and what is held between or not
for inner in (False, True):
    for bends in ((), (("Fore", -.06, 5),), (("Up", .05, 5), ("Fore", -.06, 12))):
        for freezing in (True, False):
            arm = scene(inner)
            doc.auto_freeze_keys = freezing
            turn("Body", "Chest", -.08, 10)
            for name, by, frame in bends:
                turn(arm, name, by, frame)
            layers.active = layers["Body"]
            for frame in (3, 8, 14):
                for to_x, to_y in ((.05, .02), (-.04, .03), (.02, -.05), (-.03, -.03)):
                    what = (inner, bends, freezing, frame, to_x, to_y)
                    go(frame)
                    pick("Body", "Hips")
                    hand, (x, y), seen = ends(arm, "Hand")[1], ends("Body", "Hips")[1], []
                    assert _oanim.bone_drag_begin(x, y, 150., True)
                    for part in (.3, .7, 1):
                        _oanim.bone_drag_update(x + to_x * part, y + to_y * part, True)
                        seen.append(math.dist(hand, ends(arm, "Hand")[1]))
                    _oanim.bone_drag_end(x + to_x, y + to_y, True)
                    assert max(seen) < 1e-3, (what, "dragged", seen)
                    go(frame)
                    assert math.dist((x, y), ends("Body", "Hips")[1]) > .03, what
                    assert math.dist(hand, ends(arm, "Hand")[1]) < 1e-3, (what, "let go", hand, ends(arm, "Hand")[1])
                    assert ops.ed.undo() == DONE
                    go(frame)
                    assert math.dist(hand, ends(arm, "Hand")[1]) < 1e-5 and math.dist((x, y), ends("Body", "Hips")[1]) < 1e-5, what

# What a stretch carries is put where it goes by its own values: an arm moved at its shoulder on a frame before, which its path holds
# here, would look to be there already with the hand turned to its pin, and the hand came off that once let go
for mode in ("ON", "REPLACE", "OFF"):
    for part, to_x, to_y in (("TIP", -.087, .024), ("HEAD", -.026, .037), ("TIP", .06, -.05), ("HEAD", .03, -.04)):
        assert ops.wm.read_homefile(confirmed="1") == DONE
        doc.frame_current = 0
        ops.layer.select_none()
        assert ops.layer.new_bone() == DONE
        layers.active.name = arm = "Body"
        for name, head, tail, parent in (("Hips", (0, -.6), (0, 0), ""), ("Chest", (0, 0), (0, .6), "Hips"),
                                         ("Collar", (.1, .6), (.4, .7), "Chest"), ("Up", (.4, .7), (1, 1), "Collar"),
                                         ("Fore", (1, 1), (1.45, .55), "Up"), ("Hand", (1.45, .55), (1.7, .45), "Fore")):
            bone(arm, name, head, tail, parent)
        assert ops.armature.ik_base_add(bone="Collar") == DONE
        assert ops.armature.ik_end_add(bone="Hand") == DONE
        at = next(i for i, c in enumerate(layers[arm].bone_constraints("Hand")) if c["type"] == "IK_END")
        layers[arm].bone_constraint_set("Hand", at, ik_head=True, keep_angle=False)
        assert ops.armature.ik_pin_set(bone="Hand", type="IK_END", to="SCENE") == DONE
        turn(arm, "Chest", -.046, 5)
        turn(arm, "Fore", .12, 5)
        doc.frame_current = 10
        x, y = next(b for b in layers[arm].bones if b["name"] == "Up")["position"]
        layers[arm].bone_set("Up", position=(x - .033, y + .06))
        go(13)
        doc.auto_key = mode != "OFF"
        doc.auto_key_mode = "REPLACE" if mode == "REPLACE" else "ADD_REPLACE"
        pick(arm, "Chest")
        wrist, chest = ends(arm, "Hand")[0], ends(arm, "Chest")
        x, y = chest[part == "TIP"]
        assert ops.armature.bone_drag(bone="Chest", part=part, stretch="1", x=repr(x), y=repr(y), to_x=repr(x + to_x),
                                      to_y=repr(y + to_y)) == DONE
        assert math.dist(chest[part == "TIP"], ends(arm, "Chest")[part == "TIP"]) > .03, (mode, part)
        assert math.dist(wrist, ends(arm, "Hand")[0]) < 1e-3, (mode, part, to_x, to_y, wrist, ends(arm, "Hand")[0])
        doc.auto_key, doc.auto_key_mode = True, "ADD_REPLACE"

# The upper arm dragged by its base with Alt alone: the forearm and the hand stay, the hand in the arm's bone layer or in one of its own.
# What IK had turned the arm by goes into its own values, or the hand kept at its angle turns back by it with nothing to turn back from
for own in (False, True):
    for frame in (5, 8, 12, 15):
        for by in ((.06, .11), (-.05, .04)):
            assert ops.wm.read_homefile(confirmed="1") == DONE
            doc.frame_current = 0
            ops.layer.select_none()
            assert ops.layer.new_bone() == DONE
            layers.active.name = "Body"
            for name, head, tail, parent in (("Hips", (0, -.6), (0, 0), ""), ("Chest", (0, 0), (0, .6), "Hips"),
                                             ("Up", (.1, .6), (.6, .8), "Chest"), ("Fore", (.6, .8), (1.1, .6), "Up")):
                bone("Body", name, head, tail, parent)
            home = "Body"
            if own:
                home = "Hand"
                assert ops.layer.new_bone() == DONE
                layers.active.name = home
                if layers[home].parent is None:
                    assert ops.layer.move_to_group(group=str(layers["Body"].id)) == DONE
            bone(home, "Hand", (1.1, .6), (1.4, .6), "" if own else "Fore")
            if own:
                assert ops.armature.bone_parent_set(bone="Hand", parent="Fore", parent_layer=str(layers["Body"].id)) == DONE
            layers.active = layers["Body"]
            ops.armature.select_none()
            assert ops.armature.ik_base_add(bone="Up") == DONE
            ops.armature.select_none()
            assert ops.armature.ik_end_add(bone="Fore") == DONE
            assert ops.armature.ik_pin_set(bone="Fore", type="IK_END", to="SCENE") == DONE
            for at, hips, chest in ((5, .237, -.091), (12, -.24, -.197)):
                turn("Body", "Hips", hips, at)
                turn("Body", "Chest", chest, at)
            go(frame)
            pick("Body", "Up")
            was = [ends("Body", "Fore"), ends(home, "Hand")]
            x, y = ends("Body", "Up")[0]
            assert ops.armature.bone_drag(bone="Up", part="HEAD", stretch="1", x=repr(x), y=repr(y), to_x=repr(x + by[0]),
                                          to_y=repr(y + by[1])) == DONE
            assert math.dist((x, y), ends("Body", "Up")[0]) > .03, (own, frame, by)
            for a, b in zip(was, [ends("Body", "Fore"), ends(home, "Hand")]):
                assert apart(a, b) < 1e-3, (own, frame, by, a, b)

# (With Auto-Freeze Keys off the chest's new key moves the body on the arm's later one too, and so the way there: the drag leaves
# the arm a key of its own to stand on.)
arm = scene()
freeze, doc.auto_freeze_keys = doc.auto_freeze_keys, False
turn("Body", "Hips", -.188, 10)
for name, by, frame in ARM_KEYS[1]:
    turn(arm, name, by, frame)
go(8)
pick("Body", "Hips")
assert ops.armature.transform(angle="-5", move_x="-.12", origin_x="0", origin_y="0") == DONE
for frame, x, y in (("Pose", .276, .909), (13, .013, .995)):
    go(frame)
    was = ends(arm, "Hand")
    pick("Body", "Chest")
    assert ops.armature.bone_drag(bone="Chest", part="HEAD", stretch="1", x=".2", y=".8", to_x=str(x), to_y=str(y)) == DONE
    assert apart(was, ends(arm, "Hand")) < 1e-3, (frame, was, ends(arm, "Hand"))
doc.auto_freeze_keys = freeze

# --- With Auto Keying off (or on for keys already there alone) no key is made, and the hand stays where it shows all the same: the
# arm never keyed, keyed in part, or all of it on one frame, in one bone layer or one inside, the children kept where they are or not
UNKEYED = ((), (("Fore", .1, 5),), (("Up", -.05, 8), ("Fore", .1, 8), ("Hand", -.1, 8)))
STEPS = (("translate", {"move_x": ".06", "move_y": ".04"}), ("rotate", {"angle": "5"}), ("resize", {"scale": ".97"}),
         ("clear_rotation", {}), ("clear_location", {}), ("clear_scale", {}), ("bone_drag", {"part": "BODY"}),
         ("bone_drag", {"part": "TIP"}), ("bone_drag", {"part": "HEAD", "stretch": "1"}),
         ("transform", {"angle": "5", "move_x": ".03", "origin_x": "0", "origin_y": "0"}))


def unkeyed_scene(inner, bends, frame, mode="OFF"):
    arm = scene(inner)
    turn("Body", "Hips", -.1, 12)
    turn("Body", "Chest", .08, 6)
    layers["Body"].bone_set("Chest", scale=(1, 1.03))
    layers["Body"].bone_set("Hips", position=(.02, -.58))
    for name, by, at in bends:
        turn(arm, name, by, at)
    doc.frame_current = 0
    doc.frame_current = frame
    doc.auto_key = mode != "OFF"
    doc.auto_key_mode = "REPLACE" if mode == "REPLACE" else "ADD_REPLACE"
    return arm


for mode in ("OFF", "REPLACE"):
    for inner in (False, True):
        for bends in UNKEYED:
            for op, options in STEPS:
                for alone in ("0", "1"):
                    for picked, frame in (("Hips", 16), ("Chest", 16), ("Chest", 10)):
                        what = (mode, inner, bends, op, options, alone, picked, frame)
                        arm = unkeyed_scene(inner, bends, frame, mode)
                        was, body = [ends(arm, n) for n in ("Up", "Fore", "Hand")], ends("Body", picked)
                        pinned, more = off_pin(arm) < 1e-3, dict(options)
                        if op != "transform":
                            more["without_children"] = alone
                        if op == "bone_drag":
                            x, y = {"HEAD": body[0], "TIP": body[1]}.get(options["part"], [sum(c) / 2 for c in zip(*body)])
                            more.update(bone=picked, x=str(x), y=str(y), to_x=str(x + .06), to_y=str(y + .04))
                        pick("Body", picked)
                        if getattr(ops.armature, op)(**more) != DONE or not pinned:
                            continue
                        assert math.dist(was[2][1], ends(arm, "Hand")[1]) < 1e-3, (what, was[2][1], ends(arm, "Hand")[1])
                        assert ops.ed.undo() == DONE
                        assert max(map(apart, was, [ends(arm, n) for n in ("Up", "Fore", "Hand")])) < 1e-4, what

# (A never keyed chest turned, the arm bends for it on every frame: the hand is on its pin on them all. And where the body alone is
# moved, that is gone with the frame, the arm as it was.)
for picked, bends in (("Chest", ()), ("Hips", UNKEYED[1])):
    arm = scene()
    turn("Body", "Hips", -.1, 12)
    for name, by, at in bends:
        turn(arm, name, by, at)
    was = {}
    for frame in (0, 5, 8, 12, 20):
        doc.frame_current = frame
        was[frame] = ends(arm, "Hand")[1]
    doc.frame_current = 16
    doc.auto_key = False
    pick("Body", picked)
    assert ops.armature.rotate(angle="5") == DONE
    for frame in was:
        doc.frame_current = frame
        assert math.dist(was[frame], ends(arm, "Hand")[1]) < 1e-3, (picked, frame, was[frame], ends(arm, "Hand")[1])

# (And while it is dragged, let go of where it was.)
for bends in UNKEYED:
    arm = unkeyed_scene(False, bends, 16)
    pick("Body", "Chest")
    assert ops.armature.rotate(angle=".01") == DONE
    hand, seen = ends(arm, "Hand")[1], []
    assert oanim.wm.bone_rotate_drag((3, 9, 6), during=lambda degrees: seen.append(math.dist(hand, ends(arm, "Hand")[1])))
    seen.append(math.dist(hand, ends(arm, "Hand")[1]))
    assert len(seen) == 4 and max(seen) < 1e-3, (bends, seen)

# --- What shows as a bone of the body is dragged is what is there once it is let go of, whether that makes keys or not: the hand on
# its pin where the arm reaches it, and the arm folded the same way
REACH = sum(math.dist(p, q) for p, q in (((.2, .8), (1, 1)), ((1, 1), (1.6, .8)), ((1.6, .8), PIN)))


def shown(arm):
    return [ends("Body", "Hips"), ends("Body", "Chest")] + [ends(arm, n) for n in ("Up", "Fore", "Hand")]


def dragged(arm, picked, drag, what):
    """`drag` (R's degrees, or the head or tip Alt dragged by a distance) on a bone of the body, what shows at each step looked at."""
    was, seen = shown(arm), []
    pick("Body", picked)
    if drag[0] == "R":
        assert oanim.wm.bone_rotate_drag((drag[1] / 3, drag[1]), during=lambda degrees: seen.append(shown(arm))), what
    else:
        x, y = ends("Body", picked)[drag[0] == "TIP"]
        if not _oanim.bone_drag_begin(x, y, 150., True):
            return False
        for t in (.3, .7, 1):
            _oanim.bone_drag_update(x + drag[1] * t, y + drag[2] * t, True)
            seen.append(shown(arm))
        _oanim.bone_drag_end(x + drag[1], y + drag[2], True)
    now = shown(arm)
    assert max(map(apart, was, now)) > .01, (what, "nothing moved")
    assert max(map(apart, seen[-1], now)) < 2e-3, (what, "let go of", seen[-1], now)
    for at in seen + [now]:
        if math.dist(was[4][1], PIN) < 1e-3 and math.dist(at[2][0], PIN) < REACH - .05:
            assert math.dist(at[4][1], PIN) < 2e-3, (what, "off its pin", at[4][1])
    length, short = sum(math.dist(*b) for b in now[2:]), math.dist(now[2][0], PIN)
    if math.dist(was[4][1], PIN) < 1e-3 and short > length:
        assert math.dist(now[4][1], PIN) < short - length + .02, (what, "bent, its pin out of reach", now[4][1], short - length)
    assert ops.ed.undo() == DONE
    assert max(map(apart, was, shown(arm))) < 1e-4, (what, "undone")
    return True


DRAGS = (("R", 6), ("R", -9), ("R", 25), ("TIP", .06, .05), ("HEAD", -.05, .06), ("TIP", -.25, .1))
drags = 0
for mode in ("OFF", "REPLACE", "ON"):
    for inner in (False, True):
        for bends in UNKEYED:
            for picked, frame in (("Hips", 16), ("Chest", 16), ("Chest", 10), ("Chest", 5)):
                for drag in DRAGS:
                    arm = unkeyed_scene(inner, bends, frame, mode)
                    drags += dragged(arm, picked, drag, (mode, inner, bends, picked, frame, drag))
assert drags > 300, drags

# (And under a body never keyed, or in part, an arm that bends from its shoulder or from its elbow alone: a drag that makes no key
# shows what is left with none, a value never keyed counting on the arm's own keys too.)
drags = 0
for mode in ("OFF", "REPLACE"):
    for inner in (False, True):
        for elbow in (False, True):
            for keyed in ((), (("Body", "Hips", .08, 5),), (("Fore", "Fore", -.1, 5),), (("Body", "Shoulder", .1, 5),),
                          (("Fore", "Fore", -.1, 5), ("Body", "Hips", -.08, 10))):
                assert ops.wm.read_homefile(confirmed="1") == DONE
                doc.frame_current = 0
                doc.auto_key, doc.auto_key_mode, doc.auto_freeze_keys = True, "ADD_REPLACE", False
                ops.layer.select_none()
                assert ops.layer.new_bone() == DONE
                layers.active.name = arm = "Body"
                bone("Body", "Hips", (0, -.6), (0, 0))
                bone("Body", "Chest", (0, 0), (0, .6), "Hips")
                bone("Body", "Shoulder", (-.1, .6), (-.4, .7), "Chest")
                if inner:
                    assert ops.layer.new_bone() == DONE
                    layers.active.name = arm = "Arm"
                    if layers[arm].parent is None:
                        assert ops.layer.move_to_group(group=str(layers["Body"].id)) == DONE
                bone(arm, "Up", (-.4, .7), (-1, 1), "" if inner else "Shoulder")
                if inner:
                    assert ops.armature.bone_parent_set(bone="Up", parent="Shoulder", parent_layer=str(layers["Body"].id)) == DONE
                bone(arm, "Fore", (-1, 1), (-1.45, .55), "Up")
                bone(arm, "Hand", (-1.45, .55), (-1.7, .45), "Fore")
                if elbow or not inner:
                    assert ops.armature.ik_base_add(bone="Up" if elbow else "Shoulder") == DONE
                assert ops.armature.ik_end_add(bone="Hand") == DONE
                assert ops.armature.ik_pin_set(bone="Hand", type="IK_END", to="SCENE") == DONE
                for layer, name, by, at in keyed:
                    turn("Body" if layer == "Body" else arm, name, by, at)
                doc.frame_current = 0
                doc.frame_current = 8
                doc.auto_key, doc.auto_key_mode = mode != "OFF", "REPLACE" if mode == "REPLACE" else "ADD_REPLACE"
                for picked in ("Hips", "Chest", "Shoulder"):
                    for drag in (("R", 5), ("TIP", .05, .04), ("HEAD", -.04, .04)):
                        parts = ("Up", "Fore", "Hand")
                        was, seen = [ends(arm, name) for name in parts], []
                        pick("Body", picked)
                        if drag[0] == "R":
                            assert oanim.wm.bone_rotate_drag((drag[1],), during=lambda _: seen.append([ends(arm, n) for n in parts]))
                        else:
                            x, y = ends("Body", picked)[drag[0] == "TIP"]
                            assert _oanim.bone_drag_begin(x, y, 150., True)
                            _oanim.bone_drag_update(x + drag[1], y + drag[2], True)
                            seen.append([ends(arm, name) for name in parts])
                            _oanim.bone_drag_end(x + drag[1], y + drag[2], True)
                        now = [ends(arm, name) for name in parts]
                        what = (mode, inner, elbow, keyed, picked, drag)
                        assert max(map(apart, seen[-1], now)) < 2e-3, (what, "let go of", seen[-1], now)
                        assert ops.ed.undo() == DONE
                        assert max(map(apart, was, [ends(arm, name) for name in parts])) < 1e-4, (what, "undone")
                        drags += 1
assert drags == 360, drags
doc.auto_key, doc.auto_key_mode, doc.auto_freeze_keys = True, "ADD_REPLACE", freeze

# (And a body never keyed, or in part: the edit going on isn't on the arm's own keys yet, and won't be once it is keyed.)
drags = 0
for mode in ("ON", "OFF"):
    for inner in (False, True):
        for bends in UNKEYED + ((("Fore", .1, 5), ("Hand", -.1, 16)),):
            for body in ((), ("Chest", .08, 6)):
                for picked, frame in (("Hips", 16), ("Chest", 8), ("Chest", 5)):
                    for drag in (("R", 6), ("TIP", .06, .05), ("HEAD", -.05, .06)):
                        arm = scene(inner)
                        for name, by, at in ((body,) if body else ()) + bends:
                            turn("Body" if name == "Chest" else arm, name, by, at)
                        doc.frame_current = 0
                        doc.frame_current = frame
                        doc.auto_key = mode != "OFF"
                        drags += dragged(arm, picked, drag, (mode, inner, bends, body, picked, frame, drag))
assert drags > 200, drags
doc.auto_key, doc.auto_key_mode = True, "ADD_REPLACE"

# --- An arm with a Location of its own (its chest moved without it before): Clear Location on the chest leaves its hand on the pin
for inner in (False, True):
    for auto in (True, False):
        for dx, dy in ((.024, -.031), (.036, .062), (.045, -.062), (-.06, .02), (.07, .036)):
            arm = scene(inner)
            doc.frame_current = 5
            pick("Body", "Chest")
            assert ops.armature.translate(move_x=str(dx), move_y=str(dy), without_children="1") == DONE
            assert off_pin(arm) < 1e-3, (inner, dx, dy)
            doc.frame_current = 8
            doc.auto_key = auto
            chest, up = ends("Body", "Chest")[0], next(b for b in layers[arm].bones if b["name"] == "Up")["position"]
            assert ops.armature.clear_location(without_children="0") == DONE
            assert math.dist(chest, ends("Body", "Chest")[0]) > .01
            assert off_pin(arm) < 1e-3, (inner, auto, dx, dy, off_pin(arm))
            assert next(b for b in layers[arm].bones if b["name"] == "Up")["position"] == up, (inner, auto, dx, dy)
            assert ops.ed.undo() == DONE
            assert math.dist(chest, ends("Body", "Chest")[0]) < 1e-5 and off_pin(arm) < 1e-3
            doc.auto_key = True

# --- An IK Base dragged with Auto Keying off (or on for keys there already alone): the hand at the end of the arm on it stays too
for mode in ("OFF", "REPLACE"):
    for bends in UNKEYED:
        for picked, frame in (("Chest", 16), ("Chest", 10), ("Chest", 5)):
            arm = unkeyed_scene(False, bends, frame, mode)
            hand, base = ends(arm, "Hand")[1], ends("Body", picked)[1]
            if off_pin(arm) > 1e-3:
                continue
            assert ops.armature.ik_drag(bone=picked, type="IK_BASE", x=str(base[0] + .03), y=str(base[1] - .05)) == DONE
            assert math.dist(base, ends("Body", picked)[1]) > .01, (mode, bends, frame, "the base moves")
            assert math.dist(hand, ends(arm, "Hand")[1]) < 1e-3, (mode, bends, frame, hand, ends(arm, "Hand")[1])
doc.auto_key, doc.auto_key_mode = True, "ADD_REPLACE"

print("pinned hand, body moved: ok")
