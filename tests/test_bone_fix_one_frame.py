"""A fix with only one frame (its bones keyed on frame 1 alone, nothing past it) plays at that pose: all of it with
the knob there or past it, fading to nothing toward rest on each way it is away from rest (as a way held still along a
longer line does). Made for a head turn's Up and Left, which never played.

Run with:  OpenAnimate --background --python tests/test_bone_fix_one_frame.py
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



# Made with the knob at Up and Right, fixed on frame 1 alone.
knob(24.0, 24.0)
fresh().select_bone("Bone")
assert ops.armature.bone_fix_new() == {'FINISHED'}
assert doc.frame_current == 1
face_now().set_point(2, (2.0, 0.5))
settle()
mainline()
f = fixes()[0]
assert f["start"] == 1.0 and f["end"] == 1.0, f

knob(24.0, 24.0)
f = fixes()[0]
assert close(f["strength"], 1.0) and close(f["frame"], 1.0), ("at its pose it plays whole", f)
assert close(point(2), (2.0, 0.5)), point(2)
knob(24.0, 12.0)
assert close(fixes()[0]["strength"], 0.5) and close(point(2), (2.0, 0.25)), ("half of Up: half", fixes(), point(2))
knob(12.0, 12.0)
assert close(fixes()[0]["strength"], 0.25) and close(point(2), (2.0, 0.125)), ("half each way: a quarter", point(2))
knob(0.0, 24.0)
assert fixes()[0]["strength"] == 0.0 and close(point(2), (2.0, 0.0)), "no Right: none"
knob(0.0, 0.0)
assert fixes()[0]["strength"] == 0.0 and close(point(2), (2.0, 0.0)), "at rest: none"
knob(-12.0, 24.0)
assert fixes()[0]["strength"] == 0.0 and close(point(2), (2.0, 0.0)), "the other way: none"

# One way only (the knob made at Up alone): the other way doesn't matter.
assert ops.anim.action_delete(name=f["name"]) == {'FINISHED'}
mainline()
knob(0.0, 24.0)
fresh().select_bone("Bone")
assert ops.armature.bone_fix_new() == {'FINISHED'}
doc.frame_current = 1
face_now().set_point(2, (2.0, 0.5))
settle()
mainline()
knob(0.0, 24.0)
assert close(point(2), (2.0, 0.5)), point(2)
knob(24.0, 24.0)
assert close(fixes()[0]["strength"], 1.0) and close(point(2), (2.0, 0.5)), ("Right as well: still whole", point(2))
knob(0.0, 12.0)
assert close(point(2), (2.0, 0.25)), point(2)

# Made at rest, it is nowhere: it plays at no pose of the knob.
assert ops.anim.action_delete(name=fixes()[0]["name"]) == {'FINISHED'}
mainline()
knob(0.0, 0.0)
fresh().select_bone("Bone")
assert ops.armature.bone_fix_new() == {'FINISHED'}
doc.frame_current = 1
face_now().set_point(2, (2.0, 0.5))
settle()
mainline()
for at in ((0.0, 0.0), (24.0, 24.0), (0.0, 12.0)):
    knob(*at)
    assert fixes()[0]["strength"] == 0.0 and close(point(2)[1], 0.0), (at, fixes(), point(2))

print("bone_fix_one_frame: OK")
