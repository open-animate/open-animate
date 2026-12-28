"""Bones copied and deleted touch only what is theirs. A bone with an action of its own, or one a fix follows, duplicated or copied and
pasted with its keys, turns as it does: its keys in those actions say when they play, and don't turn the copy as well. And a bone
deleted lets go of the drawings on it, not those on another bone in a bone layer inside.

Run with:  OpenAnimate --background --python tests/test_bone_copies_and_ids.py
"""
import math

import oanim

ops, layers, doc = oanim.ops, oanim.data.layers, oanim.data.document
DONE = {"FINISHED"}


def named(name):
    return next(l for l in layers.all() if l.name == name)


def bone(name, head, tail, parent=""):
    assert ops.armature.bone_add(name=name, head_x=str(head[0]), head_y=str(head[1]), tail_x=str(tail[0]), tail_y=str(tail[1]),
                                 parent=parent) == DONE
    ops.armature.select_none()


def fresh(name):
    assert ops.wm.read_homefile(confirmed="1") == DONE
    doc.frame_current, doc.auto_key = 0, True
    assert ops.layer.new_bone() == DONE
    layers.active.name = name


def pick(rig, name):
    layers.active = named(rig)
    ops.armature.select_none()
    named(rig).select_bone(name)


def turned(rig, name, by):
    b = next(b for b in named(rig).bones if b["name"] == name)
    named(rig).bone_set(name, angle=b["setup_angle"] + by)


# --- A copy of a bone with a turn action, or one a fix follows ----------------------------------------------------------------------
for kind in ("turn", "fix"):
    for how in ("duplicate", "paste"):
        for actions in ("0", "1"):
            fresh("Rig")
            bone("Up", (0, 0), (1, 0))
            bone("Flap", (0, 2), (1, 2))
            bone("Side", (0, 3), (1, 3))
            if kind == "turn":
                pick("Rig", "Up")
                assert ops.armature.bone_turn_action_new(direction="CCW") == DONE
                doc.frame_current = 20
                turned("Rig", "Flap", .4)
                doc.frame_current = 0
                assert ops.anim.action_set(name="") == DONE
            doc.frame_current = 10
            turned("Rig", "Up", .5)
            doc.frame_current = 11
            if kind == "fix":
                doc.frame_current = 10
                turned("Rig", "Side", .3)
                pick("Rig", "Up")
                assert ops.armature.bone_fix_new(bones="Up,Side") == DONE
                turned("Rig", "Flap", .4)
                doc.frame_current = 11
                assert ops.anim.action_set(name="") == DONE
            doc.frame_current = 0
            pick("Rig", "Up")
            if how == "duplicate":
                assert ops.armature.duplicate_move(keyframes="1", actions=actions, move_x="0", move_y="0") == DONE
            else:
                assert ops.armature.copy() == DONE
                assert ops.armature.paste(keyframes="1", actions=actions) == DONE
            doc.frame_current = 10
            turns = {b["name"]: b["angle"] - b["setup_angle"] for b in named("Rig").bones if b["name"].startswith("Up")}
            assert len(turns) == 2 and all(abs(t - .5) < 1e-3 for t in turns.values()), (kind, how, actions, turns)

# --- A bone deleted that has the number of another in a bone layer inside -------------------------------------------------------------
for weighted in (False, True):
    fresh("Body")
    bone("Hips", (0, -1), (0, 0))
    bone("Chest", (0, 0), (0, 1), "Hips")
    assert ops.layer.new_bone() == DONE
    layers.active.name = "Arm"
    if named("Arm").parent is None:
        assert ops.layer.move_to_group(group=str(named("Body").id)) == DONE
    layers.active = named("Arm")
    bone("Upper", (0, 1), (1, 1))
    bone("Lower", (1, 1), (2, 1), "Upper")
    ids = {b["name"]: b["id"] for l in ("Body", "Arm") for b in named(l).bones}
    assert ids["Chest"] == ids["Lower"], ids
    for rig, by in (("Arm", "Lower"), ("Body", "Chest")):
        layers.active = named(rig)
        assert ops.layer.new() == DONE
        layers.active.name = "On " + by
        layers.active.add_curve([(1.2, .8), (1.8, .8), (1.8, 1.2), (1.2, 1.2)], closed=True, fill=True)
        if layers.active.parent is None or layers.active.parent.name != rig:
            assert ops.layer.move_to_group(group=str(named(rig).id)) == DONE
        layers.active = named("On " + by)
        if weighted:
            named(rig).select_bone(by)
            layers.active = named("On " + by)
            ops.mesh.select_all()
            assert ops.weight.assign(weight="1") == DONE
        else:
            assert ops.layer.parent_bone_set(bone=by) == DONE
    doc.frame_current = 10
    turned("Arm", "Lower", .8)
    doc.frame_current = 0
    doc.frame_current = 10
    shown = lambda name: [named(name).to_document(p[:2]) for p in named(name).evaluated()[0]]
    was = shown("On Lower")
    doc.frame_current = 0
    pick("Body", "Chest")
    assert ops.armature.bone_delete() == DONE
    assert [b["name"] for b in named("Body").bones] == ["Hips"]
    assert not named("On Chest").parent_bone and not any(b for p in named("On Chest").weights for b, _w in p if b)
    doc.frame_current = 10
    off = max(math.dist(p, q) for p, q in zip(was, shown("On Lower")))
    assert off < 1e-4, (weighted, off)

print("bone copies and ids: ok")
