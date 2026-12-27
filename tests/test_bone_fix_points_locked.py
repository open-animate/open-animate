"""A fix's points are locked on a frame of it where it would blend nothing (it would play 0% with its bones there, or
they are all at rest): moving them is refused and says why, as an edit there could never show on the mainline. Frame 1
where it plays, its other frames, frame 0 (the setup) and the bones stay editable; on the mainline nothing is locked.

Run with:  OpenAnimate --background --python tests/test_bone_fix_points_locked.py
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


wm = oanim.wm


def move_points():
    """Every point of the face moved a little, as G does: the operator's answer."""
    layers.active = face_now()
    ops.mesh.select_all()
    return ops.mesh.translate(move_x="0.0", move_y="0.1")


def at(frame):
    doc.frame_current = frame
    settle()


# --- A fix made at rest: nowhere to blend --------------------------------------------------------------------------------
knob(0.0, 0.0)
fresh().select_bone("Bone")
assert ops.armature.bone_fix_new() == {'FINISHED'}
rest_fix = doc.action
at(1)
was = point(2)
assert move_points() == {'CANCELLED'}, "it would play nothing here"
assert close(point(2), was), (was, point(2))
assert "plays nothing" in wm.banner_report()[3], wm.banner_report()
at(0)
assert move_points() == {'FINISHED'}, "frame 0 is the setup"
oanim.ops.ed.undo()
mainline()
assert ops.anim.action_delete(name=rest_fix) == {'FINISHED'}
mainline()

# --- A line from Up to Up and Right, back to rest on frame 40 ----------------------------------------------------------
knob(0.0, 24.0)
layers.active = fresh()
fresh().select_bone("Bone")
assert ops.armature.bone_fix_new() == {'FINISHED'}
fix = doc.action
at(30)
fresh().bone_set("Bone", knob=(24.0, 24.0))
settle()
at(40)
fresh().bone_set("Bone", knob=(0.0, 0.0))
settle()
at(1)
assert move_points() == {'FINISHED'}, "frame 1 with Up held: it plays"
at(30)
assert move_points() == {'FINISHED'}, "its pose"
at(40)
assert move_points() == {'CANCELLED'}, "back at rest: nothing to blend"
fresh().bone_set("Bone", knob=(12.0, 12.0))
settle()
assert move_points() == {'FINISHED'}, "the bones still move, and where they go it plays again"

# --- On the mainline nothing is locked -----------------------------------------------------------------------------------
mainline()
knob(0.0, 0.0, frame=10)
assert move_points() == {'FINISHED'}

print("bone_fix_points_locked: OK")
