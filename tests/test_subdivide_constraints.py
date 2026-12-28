"""Subdivide on a bone whose tip reaches for something: its Stretch To or IK End goes to the last piece, whose tip that is, and says
so. An IK End at the bone's head stays on the first, whose head that is, as do the constraints that turn the bone as a whole.

Run with:  OpenAnimate --background --python tests/test_subdivide_constraints.py
"""

import math

import oanim

ops, doc, layers, wm = oanim.ops, oanim.data.document, oanim.data.layers, oanim.wm
DONE = {"FINISHED"}


def bone(name, head, tail, parent=""):
    ops.armature.select_none()
    assert ops.armature.bone_add(name=name, head_x=str(head[0]), head_y=str(head[1]), tail_x=str(tail[0]), tail_y=str(tail[1]),
                                 parent=parent) == DONE


def fresh():
    global rig
    assert ops.wm.read_homefile(confirmed="1") == DONE
    doc.auto_key, doc.auto_freeze_keys = True, False
    doc.frame_current = 0
    ops.layer.select_none()
    assert ops.layer.new_bone() == DONE
    rig = layers.active


def info(name):
    return next(b for b in rig.bones if b["name"] == name)


def kinds(name):
    return [c["type"] for c in rig.bone_constraints(name)]


def subdivide(name, cuts):
    doc.frame_current = 0
    ops.armature.select_none()
    rig.select_bone(name)
    assert ops.armature.subdivide(number_cuts=str(cuts)) == DONE


# --- An IK End pinned to the scene: the foot stays on its pin as the body moves, on every frame -------------------------------------
for cuts in (1, 3):
    fresh()
    bone("Hips", (0, 0), (0, .5))
    bone("Thigh", (0, 0), (.3, -1), "Hips")
    bone("Calf", (.3, -1), (0, -2), "Thigh")
    bone("Foot", (0, -2), (.4, -2.1), "Calf")
    assert ops.armature.ik_base_add(bone="Hips") == DONE
    assert ops.armature.constraint_add(bone="Calf", type="LIMIT_ANGLE") == DONE
    assert ops.armature.ik_end_add(bone="Calf") == DONE
    assert ops.armature.ik_pin_set(bone="Calf", type="IK_END", to="SCENE") == DONE
    for frame, by in ((10, -.12), (20, -.04)):
        doc.frame_current = frame
        rig.bone_set("Hips", position=(by, by / 2))
    pin = (0, -2)
    for frame in range(0, 21):
        doc.frame_current = frame
        assert math.dist(info("Calf")["tail"][:2], pin) < 1e-3, ("on its pin before", frame, info("Calf")["tail"])
    subdivide("Calf", cuts)
    last = "Calf.%03d" % cuts
    assert kinds("Calf") == ["LIMIT_ANGLE"] and kinds(last) == ["IK_END"], (cuts, kinds("Calf"), kinds(last))
    assert "Calf's IK End to " + last in wm.banner_report()[3], wm.banner_report()
    assert info("Foot")["parent"] == last
    for frame in range(0, 21):
        doc.frame_current = frame
        assert math.dist(info(last)["tail"][:2], pin) < 1e-3, (cuts, frame, info(last)["tail"], pin)

# --- A Stretch To: the last piece reaches the target with its tip; one at the head of the bone stays ---------------------------------
fresh()
bone("Goal", (2, 1), (2, 1.5))
bone("Pole", (0, 0), (0, 1))
assert ops.armature.constraint_add(bone="Pole", type="STRETCH_TO") == DONE
rig.bone_constraint_set("Pole", 0, target="Goal")
assert ops.armature.constraint_add(bone="Pole", type="LIMIT_ANGLE") == DONE
for index, value in ((0, "0.75"), (1, "0.25")):
    assert ops.anim.driver_add(layer=str(rig.id), path='bones["Pole"].constraints[%d].influence' % index, expression=value)
doc.frame_current = 1
doc.frame_current = 0
subdivide("Pole", 2)
assert kinds("Pole") == ["LIMIT_ANGLE"] and kinds("Pole.001") == [] and kinds("Pole.002") == ["STRETCH_TO"], kinds("Pole.002")
assert rig.bone_constraints("Pole.002")[0]["target"] == "Goal"
assert "Pole's Stretch To to Pole.002" in wm.banner_report()[3], wm.banner_report()
# The drivers of each go with it.
doc.frame_current = 1
doc.frame_current = 0
assert abs(rig.bone_constraints("Pole.002")[0]["influence"] - .75) < 1e-5, rig.bone_constraints("Pole.002")
assert abs(rig.bone_constraints("Pole")[0]["influence"] - .25) < 1e-5, rig.bone_constraints("Pole")
assert ops.anim.driver_remove(layer=str(rig.id), path='bones["Pole.002"].constraints[0].influence') == DONE
rig.bone_constraint_set("Pole.002", 0, influence=1)
doc.frame_current = 10
rig.bone_set("Goal", position=(.3, -.2))
assert math.dist(info("Pole.002")["tail"][:2], info("Goal")["head"][:2]) < 1e-3, (info("Pole.002")["tail"], info("Goal")["head"])
assert math.dist(info("Pole")["tail"][:2], (0, 1 / 3)) < 1e-3, ("the first piece stands as it did", info("Pole"))

fresh()
bone("Up", (0, 0), (0, 1))
bone("Low", (0, 1), (.3, 2), "Up")
assert ops.armature.ik_end_add(bone="Low") == DONE
rig.bone_constraint_set("Low", 0, ik_head=True)
subdivide("Low", 1)
assert kinds("Low") == ["IK_END"] and kinds("Low.001") == [], "its point is the bone's head"

# --- Mirror X: the other side's bone is cut, and hands its own on, too ------------------------------------------------------------------
fresh()
for side, z in (("_L", 1), ("_R", -1)):
    bone("Arm" + side, (z * .5, 0), (z * 1.2, .3))
    bone("Fore" + side, (z * 1.2, .3), (z * 1.8, -.2), "Arm" + side)
    assert ops.armature.ik_end_add(bone="Fore" + side) == DONE
assert ops.layer.mirror_x_set(layer=str(rig.id), on="1") in (DONE, {"CANCELLED"})
subdivide("Fore_L", 1)
assert [b["name"] for b in rig.bones if kinds(b["name"])] and not kinds("Fore_L") and not kinds("Fore_R")
assert sum(kinds(b["name"]) == ["IK_END"] for b in rig.bones) == 2, {b["name"]: kinds(b["name"]) for b in rig.bones}

print("subdivide constraints: ok")
