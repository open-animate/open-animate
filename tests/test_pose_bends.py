"""Copy Pose and Save Pose take a bendy bone's bend along with its place, turn and size: pasted, flipped or put back from the library,
the bone bends as it did. A bone that isn't bendy keeps none, and gets none.

Run with:  OpenAnimate --background --python tests/test_pose_bends.py
"""

import math

import _oanim
import oanim

ops, doc, layers = oanim.ops, oanim.data.document, oanim.data.layers
DONE = {"FINISHED"}
BENDS = ("curve_turn", "curve_lined", "curve_head_angle", "curve_parent_angle", "curve_head_reach", "curve_parent_reach",
         "curve_tail_turn", "curve_tail_lined", "curve_tail_angle", "curve_tail_reach")
ARM = ("Up", "Fore")


def go(frame):
    doc.frame_current = frame + 1
    doc.frame_current = frame


def info(name):
    return next(b for b in rig.bones if b["name"] == name)


def curve(name):
    """The four points of the bone's curve as it is posed, in the document."""
    return [tuple(p) for p in _oanim.bone_curve_controls(rig.id, name, False)]


def apart(a, b):
    return max(math.dist(p, q) for p, q in zip(a, b))


def pick(*names):
    layers.active = rig
    ops.armature.select_none()
    for name in names:
        rig.select_bone(name, extend=True)


def scene(bendy=True):
    global rig
    assert ops.wm.read_homefile(confirmed="1") == DONE
    doc.auto_key, doc.auto_freeze_keys = True, False
    doc.frame_current = 0
    assert ops.layer.new_bone() == DONE
    rig = layers.active
    for side, z in (("_L", 1), ("_R", -1)):
        for name, head, tail, parent in (("Up", (.3, 0), (1.2, .2), ""), ("Fore", (1.2, .2), (1.9, -.4), "Up" + side)):
            ops.armature.select_none()
            assert ops.armature.bone_add(name=name + side, head_x=str(z * head[0]), head_y=str(head[1]), tail_x=str(z * tail[0]),
                                         tail_y=str(tail[1]), parent=parent) == DONE
            if parent:
                assert ops.armature.bone_relations_set(bone=name + side, connected="1") == DONE
            if bendy:
                assert ops.armature.bendy_set(bone=name + side) == DONE


def bend(frame):
    """The left arm turned and bent on `frame`, its elbow a sharp corner and its ends pulled out. Gives its curves."""
    go(frame)
    rig.bone_set("Up_L", angle=info("Up_L")["setup_angle"] + .3)
    for name, end, by, alone in (("Up_L", "HEAD", (.1, .35), "0"), ("Fore_L", "HEAD", (.15, .2), "1"), ("Fore_L", "TAIL", (-.2, .3), "0")):
        points = curve(name)
        x, y = points[1 if end == "HEAD" else 2]
        assert ops.armature.curve_handle_set(bone=name, end=end, x=repr(x + by[0]), y=repr(y + by[1]), alone=alone) == DONE
    go(frame)
    return {name: curve(name + "_L") for name in ARM}


def shows(side, curves, what, flip=False):
    for name in ARM:
        want = [(-x, y) if flip else (x, y) for x, y in curves[name]]
        assert apart(curve(name + side), want) < 1e-3, (what, name + side, curve(name + side), want)


scene()
rest = {name: curve(name + "_L") for name in ARM}
bent = bend(10)
assert min(apart(rest[name], bent[name]) for name in ARM) > .1
numbers = {name: [info(name + "_L")[k] for k in BENDS] for name in ARM}

# --- Pasted on another frame, where the arm was straight: bent the same, and keyed so -----------------------------------------------------
pick("Up_L", "Fore_L")
assert ops.pose.copy() == DONE
go(20)
rig.bone_set("Up_L", angle=info("Up_L")["setup_angle"] - .2)
for name in ARM:
    bone = info(name + "_L")
    x, y = curve(name + "_L")[1]
    ops.armature.curve_handle_set(bone=name + "_L", end="HEAD", x=repr(x), y=repr(y - .4))
go(20)
assert max(apart(curve(name + "_L"), bent[name]) for name in ARM) > .1
pick("Up_L", "Fore_L")
assert ops.pose.paste() == DONE
shows("_L", bent, "pasted")
go(20)
shows("_L", bent, "come back to")
for name in ARM:
    assert max(abs(a - info(name + "_L")[k]) for a, k in zip(numbers[name], BENDS)) < 1e-4, name

# --- Flipped: the other arm, bent the other way -------------------------------------------------------------------------------------------
go(30)
assert ops.pose.paste_flipped() == DONE
go(30)
shows("_R", bent, "flipped", flip=True)

# --- From the library, and its flipped copy ----------------------------------------------------------------------------------------------
go(10)
pick("Up_L", "Fore_L")
assert ops.poselib.pose_new(name="Bent_L") == DONE
pose = next(p for p in _oanim.poses() if p["name"] == "Bent_L")
go(40)
ops.armature.select_none()
assert ops.poselib.apply(pose=str(pose["id"])) == DONE
go(40)
shows("_L", bent, "from the library")
assert ops.poselib.flip_copy(pose=str(pose["id"])) == DONE
other = next(p for p in _oanim.poses() if p["name"] == "Bent_R")
go(50)
ops.armature.select_none()
assert ops.poselib.apply(pose=str(other["id"])) == DONE
go(50)
shows("_R", bent, "the library's flipped copy", flip=True)

# --- Onto the same bones, not bendy any more: turned, their numbers left alone ----------------------------------------------------------------
go(0)
for name in ARM:
    assert ops.armature.bendy_set(bone=name + "_R", bendy="0") == DONE
go(60)
was = [info(name + "_R")[k] for name in ARM for k in BENDS]
assert ops.pose.paste_flipped() == DONE
assert [info(name + "_R")[k] for name in ARM for k in BENDS] == was

print("pose bends: ok")
