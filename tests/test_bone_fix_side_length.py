"""A fix's line follows its knob's sides: a side's action made shorter or longer (Bone Up from 24 frames to 12, its
box's top edge with it) stretches the fix's knob keys on that side with it, so a pose at the end of Up stays at the end of
Up, and one partway stays as far between rest and the end. Before, the fix asked for Up 24 the knob could no longer
reach and played half.

Run with:  OpenAnimate --background --python tests/test_bone_fix_side_length.py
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




def knob_line():
    b = next(b for b in fresh().bones if b["name"] == "Bone")
    return b["fix_lines"][0]["points"]


def up_last(frame, moved_from=None, to=(1.0, 1.0)):
    """Bone Up's point 1 to `to` on `frame`, its key on `moved_from` deleted: the action that long."""
    assert ops.anim.action_set(name="Bone Up") == {'FINISHED'}
    doc.frame_current = frame
    face_now().set_point(1, to)
    if moved_from is not None:
        face_now().keyframe_delete("points[1].pos", moved_from)
    doc.frame_current = frame + 1
    mainline()


# Its line from Up to Up and Right, the fix on its end.
knob(0.0, 24.0)
fresh().select_bone("Bone")
assert ops.armature.bone_fix_new() == {'FINISHED'}
doc.frame_current = 30
fresh().bone_set("Bone", knob=(24.0, 24.0))
settle()
face_now().set_point(2, (2.0, 0.5))
settle()
mainline()
knob(24.0, 24.0)
assert close(point(2), (2.0, 0.5)), point(2)
assert close(knob_line()[-1], (24.0, 24.0)), knob_line()

# --- Up made 12 frames long: the line's Up halves with it ----------------------------------------------------------------
up_last(12, moved_from=24)
b = next(b for b in fresh().bones if b["name"] == "Bone")
assert close(knob_line()[0], (0.0, 12.0)) and close(knob_line()[-1], (24.0, 12.0)), ("the line on Up's new end", knob_line())
knob(24.0, 12.0)
f = fixes()[0]
assert close(f["strength"], 1.0), ("at the box's corner, all of it", f)
assert close(point(2), (2.0, 0.5)), point(2)
knob(24.0, 6.0)
assert close(point(2), (2.0, 0.25)), ("half of Up: half", point(2))

# --- Up made 48 frames long: four times as far -------------------------------------------------------------------------
up_last(48, to=(1.0, 1.2))
assert close(knob_line()[-1], (24.0, 48.0)), knob_line()
knob(24.0, 48.0)
assert close(fixes()[0]["strength"], 1.0) and close(point(2), (2.0, 0.5)), (fixes(), point(2))

# --- Undone, the line is as it was -------------------------------------------------------------------------------------
oanim.ops.ed.undo()
mainline()
assert close(knob_line()[-1], (24.0, 12.0)), knob_line()

# --- Right untouched, its side of the line stays -----------------------------------------------------------------------
assert close(knob_line()[0][0], 0.0) and close(knob_line()[-1][0], 24.0), knob_line()

# --- A fix made in the same step as a side's new length (a script keys the side, then makes the fix) is keyed where the
#     knob is, not stretched with the side ---------------------------------------------------------------------------------
assert oanim.ops.wm.read_homefile(confirmed="1") == {"FINISHED"}
doc = oanim.data.document
doc.auto_key = True
oanim.ops.layer.select_none()
assert oanim.ops.layer.new_bone() == {"FINISHED"}
rig = oanim.data.layers.active
assert oanim.ops.armature.bone_add(name="Dial", head_x="0", head_y="0", tail_x="1", tail_y="0") == {"FINISHED"}
assert oanim.ops.armature.bone_convert(type="CONTROLLER_2D") == {"FINISHED"}
for side in ("RIGHT", "UP", "DOWN"):
    assert oanim.ops.anim.action_new(name="Look " + side) == {"FINISHED"}
    oanim.ops.anim.action_set(name="")
    assert oanim.ops.armature.controller_side(side=side, action="Look " + side) == {"FINISHED"}
doc.frame_current = 20
rig.bone_set("Dial", knob=(10.0, 8.0))
oanim.ops.anim.action_set(name="Look DOWN")
doc.frame_current = 20
rig.bone_set("Dial", knob=(0.0, -15.0))
assert oanim.ops.armature.bone_fix_new(bones="Dial") == {"FINISHED"}
doc.frame_current = 5
doc.frame_current = 1
at = next(b for b in rig.bones if b["name"] == "Dial")["knob"]
assert close(at, (10.0, 8.0)), ("the new fix's pose isn't where the knob was", at)

print("bone_fix_side_length: OK")
