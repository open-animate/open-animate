"""Apply Pose as Rest Pose where drivers move bones: what a driver goes on setting stays out of the rest (it would come on top of it),
and the status bar says so; what it set from a turn that is in the rest now is taken in. Either way every bone shows as it did.

Run with:  OpenAnimate --background --python tests/test_rest_driven_bones.py
"""

import json
import math

import oanim

ops, doc, layers, wm = oanim.ops, oanim.data.document, oanim.data.layers, oanim.wm
DONE = {"FINISHED"}


def go(frame):
    doc.frame_current = frame + 1
    doc.frame_current = frame


def info(name):
    return next(b for b in rig.bones if b["name"] == name)


def turn(name, by):
    rig.bone_set(name, angle=info(name)["setup_angle"] + by)


def bone(name, head, tail, parent=""):
    ops.armature.select_none()
    assert ops.armature.bone_add(name=name, head_x=str(head[0]), head_y=str(head[1]), tail_x=str(tail[0]), tail_y=str(tail[1]),
                                 parent=parent) == DONE


def drive(path, expression, of="", component=-1):
    args = dict(layer=str(rig.id), path=path, expression=expression)
    if component >= 0:
        args["component"] = str(component)
    if of:
        args["vars"] = json.dumps([{"name": "t", "layer": rig.id, "path": of, "component": -1}])
    assert ops.anim.driver_add(**args) == DONE


def places():
    out = []
    for frame in (10, 20, 30):
        go(frame)
        out += [p for b in rig.bones for p in (b["head"][:2], b["tail"][:2])]
    return out


for case in ("steady", "from the arm", "both", "slides"):
    assert ops.wm.read_homefile(confirmed="1") == DONE
    doc.auto_key, doc.auto_freeze_keys = True, False
    doc.frame_current = 0
    assert ops.layer.new_bone() == DONE
    rig = layers.active
    bone("Arm", (0, 0), (1, .2))
    bone("Hand", (1, .2), (1.7, 0), "Arm")
    bone("Tip", (1.7, 0), (2.1, .2), "Hand")
    if case == "steady":
        drive('bones["Hand"].angle', "0.4")
    elif case == "from the arm":
        drive('bones["Hand"].angle', "t * 0.5", 'bones["Arm"].angle')
    elif case == "both":
        drive('bones["Hand"].angle', "0.3 + t", 'bones["Arm"].angle')
    else:
        drive('bones["Hand"].position', "0.25", component=1)
    for frame, by in ((10, .5), (20, -.3)):
        go(frame)
        turn("Arm", by)
        turn("Tip", -by)
        if case == "slides":
            turn("Hand", by / 2)
    before = places()
    go(10)
    ops.armature.select_none()
    last = wm.banner_report()
    assert ops.armature.apply_pose_as_rest() == DONE, case
    said = wm.banner_report()[3] if wm.banner_report() != last else ""
    assert ("What drivers set stays out of Hand's rest" in said) == (case != "from the arm"), (case, said)
    off = max(math.dist(a, b) for a, b in zip(before, places()))
    assert off < 1e-3, (case, off)
    go(0)
    assert abs(info("Arm")["setup_angle"] - math.atan2(.2, 1) - .5) < 1e-4, case

# Nothing posed but by a driver: nothing to apply, and why.
assert ops.wm.read_homefile(confirmed="1") == DONE
doc.frame_current = 0
assert ops.layer.new_bone() == DONE
rig = layers.active
bone("Lone", (0, 0), (1, 0))
drive('bones["Lone"].angle', "0.4")
go(10)
assert abs(info("Lone")["angle"] - .4) < 1e-5
assert ops.armature.apply_pose_as_rest() == {"CANCELLED"}
assert "Lone" in wm.banner_report()[3] and "driver" in wm.banner_report()[3], wm.banner_report()

print("rest of driven bones: ok")
