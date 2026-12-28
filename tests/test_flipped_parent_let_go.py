"""A bone let go of by a flipped parent on frame 0 keeps its poses: its keys are turned round, and those of what hangs from it, as
nothing flips them any more. With Clear Parent, its parent deleted, another given, and copied from under it into another bone layer.

Run with:  OpenAnimate --background --python tests/test_flipped_parent_let_go.py
"""

import math

import oanim

ops, doc, layers = oanim.ops, oanim.data.document, oanim.data.layers
DONE = {"FINISHED"}
CHAIN = ("A", "B", "C")


def go(frame):
    doc.frame_current = frame + 1
    doc.frame_current = frame


def info(name):
    return next(b for b in rig.bones if b["name"] == name)


def bone(name, head, tail, parent=""):
    ops.armature.select_none()
    assert ops.armature.bone_add(name=name, head_x=str(head[0]), head_y=str(head[1]), tail_x=str(tail[0]), tail_y=str(tail[1]),
                                 parent=parent) == DONE


def shown():
    out = []
    for frame in range(0, 31, 5):
        go(frame)
        out += [info(name)[end][:2] for name in CHAIN for end in ("head", "tail")]
    go(0)
    return out


def scene(flip, action):
    global rig
    assert ops.wm.read_homefile(confirmed="1") == DONE
    doc.auto_key, doc.auto_freeze_keys = True, False
    doc.frame_current = 0
    assert ops.layer.new_bone() == DONE
    rig = layers.active
    bone("Root", (0, -1), (0, 0))
    bone("Side", (1, -1), (1, 0))
    bone("P", (0, 0), (1, .2), "Root")
    bone("A", (1, .2), (2, .5), "P")
    bone("B", (2, .5), (2.6, 0), "A")
    bone("C", (2.6, 0), (3, .3), "B")
    go(0)
    rig.bone_set("P", scale=flip)
    go(0)
    if action:
        assert ops.anim.action_new(name="wave") == DONE
    for frame, by in ((5, .5), (15, -.4), (25, .9)):
        go(frame)
        for i, name in enumerate(CHAIN):
            rig.bone_set(name, angle=info(name)["setup_angle"] + by * (1 - .4 * i))
        x, y = info("B")["setup_position"][:2]
        rig.bone_set("B", position=(x + .1 * by, y + .2 * by))
    go(0)


def let_go(how):
    global rig
    ops.armature.select_none()
    if how == "clear":
        rig.select_bone("A")
        return ops.armature.parent_clear()
    if how == "delete":
        rig.select_bone("P")
        return ops.armature.bone_delete()
    if how == "another":
        return ops.armature.bone_parent_set(bone="A", parent="Side")
    for name in CHAIN:
        rig.select_bone(name, extend=True)
    assert ops.armature.copy() == DONE
    assert ops.layer.new_bone() == DONE
    rig = layers.active
    return ops.armature.paste(keyframes="1")


for flip in ((1, -1), (-1, 1)):
    for how in ("clear", "delete", "another", "copy"):
        for action in (False, True) if how != "copy" else (False,):
            scene(flip, action)
            was = shown()
            if action:
                assert ops.anim.action_set(name="") == DONE
            assert let_go(how) == DONE, how
            if action:
                assert ops.anim.action_set(name="wave") == DONE
            off = max(math.dist(p, q) for p, q in zip(was, shown()))
            assert off < 1e-3, (flip, how, action, off)

print("flipped parent let go of: ok")
