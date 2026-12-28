"""With no IK Base at the shoulders both arms reach through the same spine: one hand's IK End dragged bends the spine, and the other
hand, pinned, stays on its pin, held by its own arm.

Run with:  OpenAnimate --background --python tests/test_ik_two_hands.py
"""

import math

import oanim

ops, doc, layers = oanim.ops, oanim.data.document, oanim.data.layers
DONE = {"FINISHED"}
rig = None


def bone(name, head, tail, parent=""):
    ops.armature.select_none()
    assert ops.armature.bone_add(name=name, head_x=str(head[0]), head_y=str(head[1]), tail_x=str(tail[0]), tail_y=str(tail[1]),
                                 parent=parent) == DONE


def scene(pins, keyed=()):
    """A spine of two bones, an arm of two on each side, its hand's IK End on the forearm. `pins`: the arms pinned to the scene."""
    global rig
    assert ops.wm.read_homefile(confirmed="1") == DONE
    doc.auto_key, doc.auto_key_mode, doc.auto_freeze_keys = True, "ADD_REPLACE", False
    doc.frame_current = 0
    ops.layer.select_none()
    assert ops.layer.new_bone() == DONE
    rig = layers.active
    bone("Spine", (0, -.6), (0, 0))
    bone("Chest", (0, 0), (0, .6), "Spine")
    for side, z in (("L", 1), ("R", -1)):
        bone("Up_" + side, (z * .3, .6), (z * .9, .9), "Chest")
        bone("Fore_" + side, (z * .9, .9), (z * 1.3, .4), "Up_" + side)
        assert ops.armature.ik_end_add(bone="Fore_" + side) == DONE
        if side in pins:
            assert ops.armature.ik_pin_set(bone="Fore_" + side, type="IK_END", to="SCENE") == DONE
    for frame, name, by in keyed:
        doc.frame_current = frame
        rig.bone_set(name, angle=find(name)["setup_angle"] + by)
    doc.frame_current = 0


def find(name):
    return next(b for b in rig.bones if b["name"] == name)


def hand(side):
    return rig.to_document(find("Fore_" + side)["tail"][:2])


def spine():
    return [rig.to_document(find(name)["tail"][:2]) for name in ("Spine", "Chest")]


KEYS = ((), ((5, "Chest", .1),), ((5, "Fore_R", .15), (12, "Up_R", -.1)), ((5, "Spine", -.1), (12, "Fore_L", .2)))
for mode in ("ON", "OFF", "REPLACE"):
    for pins in ("R", "LR"):
        for keyed in KEYS:
            for frame in (5, 8):
                scene(pins, keyed)
                doc.frame_current = frame
                doc.auto_key, doc.auto_key_mode = mode != "OFF", "REPLACE" if mode == "REPLACE" else "ADD_REPLACE"
                what = mode, pins, keyed, frame
                left, right, back = hand("L"), hand("R"), spine()
                assert ops.armature.ik_drag(bone="Fore_L", x=str(left[0] + .15), y=str(left[1] - .25)) == DONE
                assert max(map(math.dist, back, spine())) > .02, (what, "the spine bends with the hand dragged")
                assert math.dist(hand("L"), left) > .15, (what, hand("L"), left)
                assert math.dist(hand("L"), (left[0] + .15, left[1] - .25)) < 1e-3, (what, "the hand dragged is under the pointer")
                assert math.dist(hand("R"), right) < 1e-3, (what, "the other hand is held", hand("R"), right)
                if mode == "ON":
                    # Keyed, so they stay: come back to, and the pinned hand on the frames beside it too.
                    now = hand("L")
                    for at in (*range(21), frame):
                        doc.frame_current = at
                        if not keyed:
                            assert math.dist(hand("R"), right) < 1e-3, (what, at, "held on every frame", hand("R"), right)
                    assert math.dist(hand("L"), now) < 1e-3 and math.dist(hand("R"), right) < 1e-3, (what, "come back to")
                if keyed:
                    continue  # (Keys set by a script have no undo step of their own to go back to.)
                assert ops.ed.undo() == DONE
                doc.frame_current = frame
                assert max(math.dist(hand("L"), left), math.dist(hand("R"), right)) < 1e-4, (what, "undone")

# Pulled so far that the arm can't reach its pin: it points straight at it, as near as it gets.
scene("R")
doc.frame_current = 8
pin = hand("R")
assert ops.armature.ik_drag(bone="Fore_L", x="2.2", y="-.6") == DONE
shoulder, now = rig.to_document(find("Up_R")["head"][:2]), hand("R")
reach = find("Up_R")["length"] + find("Fore_R")["length"]
assert math.dist(shoulder, pin) > reach + .02, (shoulder, pin, reach)
assert abs(math.dist(now, pin) - (math.dist(shoulder, pin) - reach)) < 5e-3, (now, pin, shoulder, reach)

# An arm that isn't pinned still goes with the spine.
scene("")
doc.frame_current = 8
right, left = hand("R"), hand("L")
assert ops.armature.ik_drag(bone="Fore_L", x=str(left[0] + .15), y=str(left[1] - .25)) == DONE
assert math.dist(hand("R"), right) > .02, (hand("R"), right)

print("ik, two hands: ok")
