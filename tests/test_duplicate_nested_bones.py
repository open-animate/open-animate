"""Shift D copies the bones picked in the bone groups inside the one worked in too, not only its own: a copy whose bone hung from one
copied with it, in its own group or the one around, hangs from that one's copy, and all of them move together.

Run with:  OpenAnimate --background --python tests/test_duplicate_nested_bones.py
"""

import math

import oanim

ops, doc, layers = oanim.ops, oanim.data.document, oanim.data.layers
DONE = {"FINISHED"}


def find(name):
    return next(l for l in layers.all() if l.name == name)


def bone(layer, name, head, tail, parent=""):
    layers.active = find(layer)
    ops.armature.select_none()
    to = find(layer).from_document if hasattr(find(layer), "from_document") else (lambda p: p)
    head, tail = to(head), to(tail)
    assert ops.armature.bone_add(name=name, head_x=str(head[0]), head_y=str(head[1]), tail_x=str(tail[0]), tail_y=str(tail[1]),
                                 parent=parent) == DONE


def info(layer, name):
    return next(b for b in find(layer).bones if b["name"] == name)


def ends(layer, name):
    return [find(layer).to_document(info(layer, name)[e][:2]) for e in ("head", "tail")]


def scene(turned):
    """Arm on Spine in Body; Finger, hung from Arm, and Nail on it in the bone group Hand inside, which may be turned and sized."""
    assert ops.wm.read_homefile(confirmed="1") == DONE
    doc.auto_key, doc.auto_freeze_keys = True, False
    doc.frame_current = 0
    ops.layer.select_none()
    assert ops.layer.new_bone() == DONE
    layers.active.name = "Body"
    bone("Body", "Spine", (0, -1), (0, 0))
    bone("Body", "Arm", (0, 0), (1, 0), "Spine")
    layers.active = find("Body")
    assert ops.layer.new_bone() == DONE
    layers.active.name = "Hand"
    if find("Hand").parent is None:
        assert ops.layer.move_to_group(group=str(find("Body").id)) == DONE
    if turned:
        find("Hand").rotation, find("Hand").scale_x, find("Hand").scale_y = 30, 1.5, 1.5
    bone("Hand", "Finger", (1, 0), (1.4, .1))
    layers.active = find("Hand")
    assert ops.armature.bone_parent_set(bone="Finger", parent="Arm", parent_layer=str(find("Body").id)) == DONE
    bone("Hand", "Nail", (1.4, .1), (1.6, .3), "Finger")


def pick(*bones):
    for name in ("Hand", "Body"):
        layers.active = find(name)
        ops.armature.select_none()
    for layer, name in bones:
        find(layer).select_bone(name, extend=True)
    layers.active = find("Body")


ARM = (("Body", "Arm"), ("Hand", "Finger"), ("Hand", "Nail"))
for turned in (False, True):
    for keyframes in ("0", "1"):
        scene(turned)
        doc.frame_current = 10
        for (layer, name), by in zip(ARM, (.3, -.4, .5)):
            find(layer).bone_set(name, angle=info(layer, name)["setup_angle"] + by)
        doc.frame_current = 0
        pick(*ARM)
        was = {b: ends(*b) for b in ARM}
        assert ops.armature.duplicate_move(keyframes=keyframes, move_x="2", move_y=".5") == DONE
        what = turned, keyframes
        assert [b["name"] for b in find("Body").bones] == ["Spine", "Arm", "Arm.001"], what
        assert [b["name"] for b in find("Hand").bones] == ["Finger", "Nail", "Finger.001", "Nail.001"], what
        assert info("Body", "Arm.001")["parent"] == "Spine" and info("Hand", "Nail.001")["parent"] == "Finger.001", what
        assert info("Hand", "Finger.001")["outer_parent"][-1] == "Arm.001", (what, info("Hand", "Finger.001")["outer_parent"])
        assert info("Hand", "Finger")["outer_parent"][-1] == "Arm", what
        for layer, name in ARM:
            for p, q, still in zip(was[layer, name], ends(layer, name + ".001"), ends(layer, name)):
                assert math.dist((p[0] + 2, p[1] + .5), q) < 1e-4, (what, name, "each copy moved once", p, q)
                assert math.dist(p, still) < 1e-5, (what, name, "the bones copied stay")
            assert info(layer, name + ".001")["selected"] and not info(layer, name)["selected"], (what, name)
        # The copies follow each other as the bones do; the keys are copied where asked for.
        doc.frame_current = 10
        moved = {b: ends(*b) for b in ARM}
        for layer, name in ARM:
            for p, q, rest in zip(moved[layer, name], ends(layer, name + ".001"), was[layer, name]):
                p = p if keyframes == "1" else rest
                assert math.dist((p[0] + 2, p[1] + .5), q) < 1e-4, (what, name, "posed", p, q)
        find("Body").bone_set("Arm.001", angle=info("Body", "Arm.001")["angle"] + .5)
        assert math.dist(ends("Hand", "Nail.001")[1], (moved["Hand", "Nail"][1][0] + 2, moved["Hand", "Nail"][1][1] + .5)) > .1, what
        assert math.dist(ends("Hand", "Nail")[1], moved["Hand", "Nail"][1]) < 1e-5, what
        ops.ed.undo()

# Picked in the group inside alone, with the one around active: those are copied, hung from the same bone.
scene(True)
pick(*ARM[1:])
assert ops.armature.duplicate_move(move_x="0", move_y="1") == DONE
assert len(find("Body").bones) == 2 and len(find("Hand").bones) == 4
assert info("Hand", "Finger.001")["outer_parent"][-1] == "Arm" and info("Hand", "Nail.001")["parent"] == "Finger.001"

# With Actions: a knob copied with a finger of the group inside, which its side turns. Each turns its own.
scene(False)
bone("Body", "Knob", (-3, 0), (-2.5, 0))
layers.active = find("Body")
assert ops.anim.action_new(name="Curl") == DONE
doc.frame_current = 24
find("Hand").bone_set("Finger", angle=info("Hand", "Finger")["setup_angle"] + .6)
doc.frame_current = 25
assert ops.anim.action_set(name="") == DONE
doc.frame_current = 0
layers.active = find("Body")
find("Body").select_bone("Knob")
assert ops.armature.bone_convert(type="CONTROLLER_2D") == DONE
assert ops.armature.controller_side(side="RIGHT", action="Curl") == DONE
pick(("Body", "Knob"), ("Hand", "Finger"))
assert ops.armature.duplicate_move(keyframes="1", actions="1", move_x="0", move_y="2") == DONE


def turned_by(name):
    return info("Hand", name)["angle"] - info("Hand", name)["setup_angle"]


for knob, first, second in (("Knob", .6, 0), ("Knob.001", .6, .6)):
    doc.frame_current = 12
    find("Body").bone_set(knob, knob=(24, 0))
    doc.frame_current = 13
    doc.frame_current = 12
    assert abs(turned_by("Finger") - first) < 1e-3 and abs(turned_by("Finger.001") - second) < 1e-3, \
        (knob, turned_by("Finger"), turned_by("Finger.001"))

print("duplicate nested bones: ok")
