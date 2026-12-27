"""Fix actions keep their poses: a fix's keys are what it adds over the main actions playing
under it, so when one of those changes (Bone Up edited) each fix keyframe past its start takes the difference out of its
own keys, and the pose made there stays where it was put. Between keyframes and at part strength the fix follows the main actions. A fix key that adds nothing (its value the setup's, on any frame: a fix's start,
a point left as the actions had it) is left alone, so the edit shows there; a one-frame fix's pose on frame 1 is kept.

Run with:  OpenAnimate --background --python tests/test_bone_fix_keep_poses.py
"""

import oanim


ops, doc, layers = oanim.ops, oanim.data.document, oanim.data.layers
doc.auto_key = True

ops.layer.new_bone()
rig = layers.active
rig.name = "Rig"
ops.armature.bone_add(name="Bone", head_x="3.0", head_y="3.0", tail_x="3.5", tail_y="3.0")
ops.armature.select_none()
ops.armature.bone_add(name="arm", head_x="0.0", head_y="-2.0", tail_x="1.0", tail_y="-2.0")
ops.layer.new()
face = layers.active
face.add_curve([(0.0, 0.0), (1.0, 0.0), (2.0, 0.0)])
ops.layer.move_to_group(group=str(rig.id))
layers.active = rig


def fresh():
    return next(l for l in layers.all() if l.id == rig.id)


def face_now():
    return next(l for l in layers.all() if l.id == face.id)


def point(i):
    return tuple(face_now().shown()[0][i])


def close(a, b, eps=1e-3):
    if isinstance(a, (tuple, list)):
        return len(a) == len(b) and all(close(x, y, eps) for x, y in zip(a, b))
    return abs(a - b) < eps


def mainline():
    assert ops.anim.action_set(name="") in ({'FINISHED'}, {'CANCELLED'})
    doc.frame_current = 0


def settle():
    doc.frame_current = doc.frame_current + 1
    doc.frame_current = doc.frame_current - 1


def ordinary(name, i, moved):
    """An action taking the face's point `i` to `moved` by frame 24."""
    assert ops.anim.action_new(name=name) == {'FINISHED'} and doc.action == name
    doc.frame_current = 24
    face_now().set_point(i, moved)
    doc.frame_current = 25
    mainline()


def fixes():
    return fresh().bone_fixes


def knob(x, y, frame=5):
    """The knob there on the mainline, on `frame`."""
    doc.frame_current = frame
    fresh().select_bone("Bone")
    fresh().bone_set("Bone", knob=(x, y))
    settle()


ordinary("Bone Right", 0, (2.0, 0.0))
ordinary("Bone Up", 1, (1.0, 1.0))
fresh().select_bone("Bone")
assert ops.armature.bone_convert(type="CONTROLLER_2D") == {'FINISHED'}
assert ops.armature.controller_side(side="RIGHT", action="Bone Right") == {'FINISHED'}
assert ops.armature.controller_side(side="UP", action="Bone Up") == {'FINISHED'}



def arm_angle():
    return next(b for b in fresh().bones if b["name"] == "arm")["angle"]


def keys(name, path):
    """Action `name`'s keys on the face's channel `path`, as (frame, value)."""
    assert ops.anim.action_set(name=name) == {'FINISHED'}, name
    out = [(k["frame"], tuple(k["value"]) if isinstance(k["value"], (tuple, list)) else k["value"])
           for k in face_now().keyframes(path)]
    mainline()
    return out


# A fix where Up and Right both play: point 1 moved past Up, point 2 fixed, the arm turned.
knob(0.0, 24.0)
fresh().select_bone("Bone")
assert ops.armature.bone_fix_new() == {'FINISHED'}
doc.frame_current = 30
fresh().bone_set("Bone", knob=(24.0, 24.0))
settle()
face_now().set_point(1, (1.3, 1.4))
face_now().set_point(2, (2.0, 0.5))
arm_rest = arm_angle()
fresh().bone_set("arm", angle=arm_rest + 0.3)
settle()
mainline()
fix = fixes()[0]["name"]

knob(24.0, 24.0)
posed = (point(0), point(1), point(2), arm_angle())
assert close(posed[1], (1.3, 1.4)) and close(posed[2], (2.0, 0.5)) and close(posed[3], arm_rest + 0.3), posed
knob(12.0, 24.0)
midway = point(1)
mainline()

# --- Bone Up edited: point 1 goes higher, point 2 down, point 0 up, the arm turns ----------------------------------------------------
assert ops.anim.action_set(name="Bone Up") == {'FINISHED'}
doc.frame_current = 24
face_now().set_point(1, (1.0, 2.0))
face_now().set_point(2, (2.0, -0.5))
face_now().set_point(0, (0.0, 0.2))
fresh().bone_set("arm", angle=arm_rest + 0.8)
doc.frame_current = 25
mainline()

knob(24.0, 24.0)
now = (point(0), point(1), point(2), arm_angle())
assert close(now[1], posed[1]) and close(now[2], posed[2]), ("the fixed pose stays where it was put", posed, now)
assert close(now[3], posed[3]), ("the arm too", posed[3], now[3])
assert close(now[0], (posed[0][0], posed[0][1] + 0.2)), ("the fix adds nothing to point 0: Up's edit shows", posed[0], now[0])
assert close(dict(keys(fix, "points[0].pos"))[30], (0.0, 0.0)), "a key adding nothing is left alone"

# Its start is Up's own pose: the edit shows there whole.
knob(0.0, 24.0)
assert close(point(1), (1.0, 2.0)) and close(point(2), (2.0, -0.5)), (point(1), point(2))
assert close(arm_angle(), arm_rest + 0.8), arm_angle()

# Partway along its line (Up all there, Right half): between its keys the fix eases from 0, so Up's edit shows in part.
knob(12.0, 24.0)
assert midway[1] + 0.1 < point(1)[1] < midway[1] + 0.9, ("between keyframes it follows Up", midway, point(1))

# The keys: frame 1 as it was, frame 30 less what Up added there.
k1 = keys(fix, "points[1].pos")
assert close(dict(k1)[1], (0.0, 0.0)), k1
assert close(dict(k1)[30], (0.3, -0.6)), ("0.4 less Up's extra 1", k1)
k2 = keys(fix, "points[2].pos")
assert close(dict(k2)[30], (0.0, 1.0)), ("0.5 and Up's 0.5 down", k2)

# Opened, the fix shows the same pose on frame 30.
assert ops.anim.action_set(name=fix) == {'FINISHED'}
doc.frame_current = 30
settle()
assert close(point(1), posed[1]) and close(point(2), posed[2]) and close(arm_angle(), posed[3]), (point(1), point(2))
mainline()

# --- One undo puts both back --------------------------------------------------------------------------------------------
assert ops.anim.action_set(name="Bone Up") == {'FINISHED'}
doc.frame_current = 24
face_now().set_point(1, (1.0, 3.0))
doc.frame_current = 25
mainline()
assert close(dict(keys(fix, "points[1].pos"))[30], (0.3, -1.6))
oanim.ops.ed.undo()
oanim.ops.ed.undo()
mainline()
knob(24.0, 24.0)
assert close(point(1), posed[1]), point(1)

# --- The fix's own edits are left as made ------------------------------------------------------------------------------
assert ops.anim.action_set(name=fix) == {'FINISHED'}
doc.frame_current = 30
face_now().set_point(2, (2.0, 0.7))
settle()
mainline()
knob(24.0, 24.0)
assert close(point(2), (2.0, 0.7)), point(2)

# --- A one-frame fix: its pose on frame 1 is kept ----------------------------------------------------------------------
assert ops.anim.action_delete(name=fix) == {'FINISHED'}
mainline()
knob(24.0, 24.0)
fresh().select_bone("Bone")
assert ops.armature.bone_fix_new() == {'FINISHED'}
one = doc.action
doc.frame_current = 1
face_now().set_point(2, (2.0, 0.0))
settle()
mainline()
knob(24.0, 24.0)
assert close(point(2), (2.0, 0.0)), ("a one-frame fix plays at its pose", point(2))
assert ops.anim.action_set(name="Bone Up") == {'FINISHED'}
doc.frame_current = 24
face_now().set_point(2, (2.0, -1.0))
doc.frame_current = 25
mainline()
knob(24.0, 24.0)
assert close(point(2), (2.0, 0.0)), ("its pose kept", point(2))
assert close(dict(keys(one, "points[2].pos"))[1], (0.0, 1.0)), keys(one, "points[2].pos")

print("bone_fix_keep_poses: OK")
