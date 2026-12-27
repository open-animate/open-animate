"""Edit and Pose on frame 0: Edit changes the artwork and rig at rest, Pose a pose the animation starts from, keyed as a
change from the rest. The mode lasts until the frame or the active layer changes, and undo goes back to a step's own.

Run with:  OpenAnimate --background --python tests/test_edit_pose.py
"""

import pathlib
import tempfile

import oanim

ops, wm = oanim.ops, oanim.wm


def fresh():
    global doc, layers
    assert ops.wm.read_homefile() == {'FINISHED'}
    doc, layers = oanim.data.document, oanim.data.layers
    doc.auto_freeze_keys = False
    doc.auto_key = True
    doc.frame_current = 0


def near(a, b, eps=1e-4):
    return abs(a[0] - b[0]) < eps and abs(a[1] - b[1]) < eps


def pose():
    assert doc.frame_current == 0
    wm.set_edit_mode("POSE")


def edit():
    assert doc.frame_current == 0
    wm.set_edit_mode("EDIT")


def go(frame):
    doc.frame_current = frame


def move(x, y=0.0):
    assert ops.mesh.translate(move_x=str(x), move_y=str(y)) == {'FINISHED'}


# --- The mode ---------------------------------------------------------------------------------------------------
fresh()
art = layers.active
art.add_curve([(0.0, 0.0), (1.0, 0.0)])
ops.mesh.select_all()
assert wm.edit_mode() == "EDIT"
ops.wm.edit_pose_toggle()
assert wm.edit_mode() == "POSE" and doc.frame_current == 0
ops.wm.edit_pose_toggle()
assert wm.edit_mode() == "EDIT"
for bad in ("EDIT_FRAME_0", "NO"):
    try:
        wm.set_edit_mode(bad)
    except ValueError:
        pass
    else:
        raise AssertionError(bad)
go(12)
assert wm.edit_mode() == "POSE"
ops.wm.edit_pose_toggle()
assert wm.edit_mode() == "EDIT_FRAME_0" and doc.frame_current == 12
go(13)
assert wm.edit_mode() == "POSE", "another frame turns Edit Frame 0 off"
go(0)
assert wm.edit_mode() == "EDIT", "going to frame 0 is Edit"
pose()
go(5)
go(0)
assert wm.edit_mode() == "EDIT"
# The active layer changing too, however it is done.
pose()
ops.layer.new()
assert wm.edit_mode() == "EDIT", "another layer active"
pose()
layers.active = art
assert wm.edit_mode() == "EDIT"
# Flipping it is no undo step.
steps = len(wm.undo_history()[0])
pose()
edit()
ops.wm.edit_pose_toggle()
assert len(wm.undo_history()[0]) == steps
# Tab goes from Pose on frame 0 to the frame before, and comes back to Edit.
go(9)
ops.screen.frame_setup_toggle()
pose()
ops.screen.frame_setup_toggle()
assert doc.frame_current == 9
ops.screen.frame_setup_toggle()
assert doc.frame_current == 0 and wm.edit_mode() == "EDIT"

# --- A pose apart from the rest ---------------------------------------------------------------------------------
fresh()
art = layers.active
art.add_curve([(0.0, 0.0), (1.0, 0.0)])
ops.mesh.select_all()
assert not art.frame0_posed
pose()
move(0.0, 1.0)
assert near(art.points[0], (0, 1)) and art.frame0_posed
edit()
assert near(art.points[0], (0, 0)), "the rest is as it was"
pose()
assert near(art.points[0], (0, 1)), "and the pose too"
# It holds to the next key.
go(5)
assert near(art.points[0], (0, 1)), art.points[0]
# A key of no change goes back to the rest, halfway between on the way.
go(20)
move(0.0, -1.0)
assert near(art.points[0], (0, 0))
go(10)
assert 0.2 < art.points[0][1] < 0.8, art.points[0]
# Drawn anew at rest, the pose and the zero key are changes from it.
go(0)
move(3.0)
assert near(art.points[0], (3, 0))
go(20)
assert near(art.points[0], (3, 0))
go(0)
pose()
assert near(art.points[0], (3, 1)), art.points[0]
keys = art.keyframes("points[0].pos")
assert keys[0]["frame"] == 0 and near(keys[0]["value"], (0, 1)) and near(keys[0]["rest"], (0, 0)), keys[0]
assert "rest" not in keys[-1]

# --- Undo goes to the mode of the step --------------------------------------------------------------------------
edit()
move(1.0)
pose()
move(0.0, 1.0)
assert wm.undo_frames()[-2:] == [0, 0] and wm.undo_edit_modes()[-2:] == ["EDIT", "POSE"]
go(15)
ops.ed.undo()
assert doc.frame_current == 0 and wm.edit_mode() == "POSE" and near(art.points[0], (4, 1)), (wm.edit_mode(), art.points[0])
ops.ed.undo()
assert doc.frame_current == 0 and wm.edit_mode() == "EDIT" and near(art.points[0], (3, 0))
go(15)
ops.ed.redo()
assert wm.edit_mode() == "EDIT" and near(art.points[0], (4, 0))
ops.ed.redo()
assert wm.edit_mode() == "POSE" and near(art.points[0], (4, 2)), (wm.edit_mode(), art.points[0])

# --- Without Auto Keying a pose is dropped, as on any frame -----------------------------------------------------
doc.auto_key = False
move(0.0, 5.0)
go(1)
go(0)
pose()
assert near(art.points[0], (4, 2)), art.points[0]
doc.auto_key = True

# --- The layer's own transform and a render ---------------------------------------------------------------------
fresh()
art = layers.active
art.add_curve([(0.0, 0.0), (1.0, 0.0)])
pose()
art.location_x = 2.0
edit()
assert art.location_x == 0.0
pose()
assert art.location_x == 2.0
go(4)
assert art.location_x == 2.0
go(0)
assert art.location_x == 0.0

# --- Saved and opened -------------------------------------------------------------------------------------------
with tempfile.TemporaryDirectory() as folder:
    path = str(pathlib.Path(folder) / "posed.oanim")
    pose()
    ops.wm.save_as_mainfile(filepath=path)
    fresh()
    ops.wm.open_mainfile(filepath=path)
    doc, layers = oanim.data.document, oanim.data.layers
    art = layers.active
    assert doc.frame_current == 0 and wm.edit_mode() == "EDIT", wm.edit_mode()
    assert art.location_x == 0.0 and art.frame0_posed
    pose()
    assert art.location_x == 2.0

# --- A cage posed on frame 0 bends its drawing there ------------------------------------------------------------
fresh()
decal = layers.active
decal.name = "Decal"
decal.add_curve([(-0.5, 0.5), (0.5, 0.5)])
ops.layer.new()
cage = layers.active
cage.name = "Cage"
assert cage.add_primitive("BOX", [(-1, -1), (1, 1)])
layers.active = decal
assert ops.object.modifier_add(type="CAGE_DEFORM") == {'FINISHED'}
decal.modifier_set(0, cage_method="MEAN_VALUE", resample_self=False)
decal.modifier_set(0, layer="Cage", shape=cage.shapes[0][0])


def bent():
    return decal.evaluated()[0][0]


rest = bent()
assert near(rest, (-0.5, 0.5))
layers.active = cage
pose()
for i, p in enumerate(cage.points):
    cage.set_point(i, (p[0], p[1] * 2.0))
ops.mesh.select_none()
posed = bent()
assert abs(posed[1] - 1.0) < 0.1, posed
edit()
assert near(bent(), rest), "at rest nothing bends"
go(3)
assert near(bent(), posed), bent()
go(30)
for i, p in enumerate(cage.points):
    cage.set_point(i, (p[0], p[1] / 2.0))
ops.mesh.select_none()
assert near(bent(), rest, 0.01), bent()

# --- Bones, and action bones measured from the rest --------------------------------------------------------------
fresh()
ops.layer.new_bone()
rig = layers.active
ops.armature.bone_add(name="dial", head_x="0", head_y="0", tail_x="1", tail_y="0", parent="")
ops.layer.new()
face = layers.active
ops.layer.move_to_group(group=str(rig.id))
layers.active = rig
rig.select_bone("dial")
assert ops.anim.action_new(name="dial", action_bone="1") == {'FINISHED'}
go(10)
rig.bone_set("dial", angle=1.0)
face.location_x = 2.0
go(0)
assert ops.anim.action_set(name="") == {'FINISHED'}
pose()
rig.bone_set("dial", angle=0.5)
ops.armature.select_none()
assert abs(face.location_x - 1.0) < 1e-3, ("posed on frame 0, it plays its action there", face.location_x)
edit()
assert abs(face.location_x) < 1e-3, "at rest it doesn't"
go(7)
assert abs(face.location_x - 1.0) < 1e-3, face.location_x
bone = next(b for b in rig.bones if b["name"] == "dial")
assert abs(bone["setup_angle"]) < 1e-6 and abs(bone["angle"] - 0.5) < 1e-5, bone
# The rig itself changes at rest only.
go(0)
pose()
assert ops.armature.bone_add(name="more", head_x="0", head_y="1", tail_x="1", tail_y="1", parent="") == {'CANCELLED'}

# --- Copy and paste follow the mode ------------------------------------------------------------------------------
fresh()
art = layers.active
art.add_curve([(0.0, 0.0), (1.0, 0.0)])
ops.mesh.select_all()
pose()
move(0.0, 1.0)
assert ops.pose.copy() == {'FINISHED'}
go(20)
move(0.0, -1.0)
go(40)
assert ops.pose.paste() == {'FINISHED'}
assert near(art.points[0], (0, 1)), art.points[0]
go(20)
assert ops.pose.copy() == {'FINISHED'}
go(0)
pose()
assert ops.pose.paste() == {'FINISHED'}
assert near(art.points[0], (0, 0))
edit()
assert near(art.points[0], (0, 0))
ops.ed.undo()
assert wm.edit_mode() == "POSE" and near(art.points[0], (0, 1)), (wm.edit_mode(), art.points[0])

# --- Clear Pose --------------------------------------------------------------------------------------------------
assert ops.anim.pose_clear() == {'FINISHED'}
assert near(art.points[0], (0, 0)) and not art.frame0_posed
ops.ed.undo()
assert near(art.points[0], (0, 1)) and art.frame0_posed
edit()
assert ops.anim.pose_clear() == {'FINISHED'}, "from Edit too"
assert not art.frame0_posed
go(40)
assert near(art.points[0], (0, 1)), "the other keys stay"
assert ops.anim.pose_clear() == {'CANCELLED'}, "nothing to clear"

# --- Playing from the pose, cancelled: back to it, not to Edit ---------------------------------------------------
go(0)
pose()
ops.screen.animation_play()
assert ops.screen.animation_cancel() == {'FINISHED'}
assert wm.edit_mode() == "POSE", wm.edit_mode()

print("edit and pose: ok")
