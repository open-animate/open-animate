"""Edit, Pose and Edit Frame 0 through what comes after an edit and round it: Adjust Last Operation stays in the mode of
the step, a Python operator's artwork lands where it shows, sizes and opacities never go through 0, a place squashed flat
keeps its rest, what an action moves stays where it was put, a switch picked and a motion path moved are the frame's.

Run with:  OpenAnimate --background --python tests/test_edit_mode_steps.py
"""

import oanim

ops, wm = oanim.ops, oanim.wm
FIN, NO = {'FINISHED'}, {'CANCELLED'}


def fresh():
    global doc, layers
    assert ops.wm.read_homefile(confirmed="1") == FIN
    doc, layers = oanim.data.document, oanim.data.layers
    doc.auto_freeze_keys = False
    doc.auto_key = True
    doc.frame_current = 0


def go(frame):
    doc.frame_current = frame


def zero(frame):
    doc.frame_current = frame
    wm.set_edit_mode("EDIT_FRAME_0")


def near(a, b, eps=1e-3):
    return all(abs(x - y) < eps for x, y in zip(a, b))


def line(points=((0, 0), (1, 0))):
    art = layers.active
    art.add_curve(list(points))
    return art


def boned(points):
    """A layer on the bone "b", and its rig."""
    ops.layer.new_bone()
    rig = layers.active
    ops.armature.bone_add(name="b", head_x="-1", head_y="0", tail_x="1", tail_y="0")
    ops.layer.new()
    art = layers.active
    art.add_curve(list(points))
    ops.layer.move_to_group(group=str(rig.id))
    ops.layer.parent_bone_set(bone="b")
    return rig, art


# --- Adjust Last Operation in Pose: the pose changes, not the rest ----------------------------------------------------
fresh()
art = line()
ops.mesh.select_all()
wm.set_edit_mode("POSE")
assert ops.mesh.translate(move_x="0", move_y="0.5") == FIN
wm.redo_last(move_y="0.7")
assert wm.edit_mode() == "POSE", wm.edit_mode()
wm.set_edit_mode("EDIT")
assert near(art.points[0][:2], (0, 0)), art.points[0]
wm.set_edit_mode("POSE")
assert near(art.points[0][:2], (0, 0.7)), art.points[0]

# --- On a frame gone to since the last step: keyed there, that step's frame left as it was --------------------------------
fresh()
art = line()
ops.mesh.select_all()
go(5)
assert ops.mesh.translate(move_x="0", move_y="0.1") == FIN
go(20)
assert ops.mesh.translate(move_x="0", move_y="0.5") == FIN
wm.redo_last(move_y="0.7")
assert near(art.points[0][:2], (0, 0.8)), art.points[0]
go(5)
assert near(art.points[0][:2], (0, 0.1)), art.points[0]
go(20)
assert near(art.points[0][:2], (0, 0.8)), art.points[0]

# --- And in Edit Frame 0: the artwork on every frame --------------------------------------------------------------------
fresh()
art = line()
ops.mesh.select_all()
go(20)
ops.mesh.translate(move_x="0", move_y="0.5")
zero(20)
assert ops.mesh.translate(move_x="0.2", move_y="0") == FIN
wm.redo_last(move_x="0.4")
assert wm.edit_mode() == "EDIT_FRAME_0", wm.edit_mode()
go(0)
assert near(art.points[0][:2], (0.4, 0)), art.points[0]
zero(20)
assert ops.mesh.primitive_box_add(x="0", y="0.3", width="0.4", height="0.2") == FIN
wm.redo_last(width="0.8")
across = [p[0] for p in art.points[2:]]
assert abs(max(across) - min(across) - 0.8) < 1e-3 and wm.edit_mode() == "EDIT_FRAME_0", across

# --- Sizes and opacities keyed as they are change by as many times on every key --------------------------------------------
fresh()
art = line()
art.key_whole_drawing = False
go(10)
art.scale_x = 2.0
art.opacity = 0.8
go(30)
art.scale_x = 0.4
art.opacity = 0.2
ops.mesh.select_all()
go(10)
ops.mesh.points_mean_set(what="WIDTH", value="2")
go(30)
ops.mesh.points_mean_set(what="WIDTH", value="0.4")
zero(10)
art.scale_x = 1.0
art.opacity = 0.4
ops.mesh.points_mean_set(what="WIDTH", value="1")
go(30)
assert near((art.scale_x, art.opacity, art.radii[0]), (0.2, 0.1, 0.2)), (art.scale_x, art.opacity, art.radii)
zero(30)
art.opacity = 1.0
ops.mesh.select_none()
go(10)
assert art.opacity <= 1.0, art.opacity

# --- A place squashed flat on that frame: points keep where they rest ---------------------------------------------------------
for scale in ((0.0, 0.0), (0.0, 1.0)):
    fresh()
    art = line(((-0.6, 0), (-0.2, 0.3), (0.2, 0)))
    go(20)
    art.scale_x, art.scale_y = scale
    ops.mesh.select_none()
    zero(20)
    ops.mesh.select_none()
    art.select_points([1])
    ops.mesh.translate(move_x="0.1", move_y="0")
    count = art.point_count
    assert ops.mesh.primitive_box_add(x="0", y="0.3", width="0.4", height="0.2") == NO
    go(0)
    assert near(art.points[1][:2], (-0.2, 0.3)) and art.point_count == count, (scale, art.points)

fresh()
rig, art = boned(((-0.6, 0), (-0.2, 0.3), (0.2, 0)))
go(20)
rig.bone_set("b", scale=(0.0, 0.0))
ops.armature.select_none()
layers.active = art
zero(20)
ops.mesh.select_none()
art.select_points([1])
ops.mesh.translate(move_x="0.1", move_y="0")
go(0)
assert near(art.points[1][:2], (-0.2, 0.3)), art.points[1]


# --- A Python operator that adds a box: where the box operator puts it -----------------------------------------------------------
class AddBox(oanim.types.Operator):
    idname = "test.add_box"
    label = "Add Box"
    description = "Adds a box"

    def execute(self, context):
        oanim.ops.mesh.primitive_box_add(x="0", y="0.3", width="0.4", height="0.2")
        return {"FINISHED"}


oanim.utils.register_class(AddBox)
fresh()
rig, art = boned(((0, 0), (1, 0)))
go(20)
rig.bone_set("b", position=(-1, 0.3))
ops.armature.select_none()
layers.active = art
zero(20)
assert ops.test.add_box() == FIN
bottom = min(p[1] for p in art.evaluated()[0][2:])
assert abs(bottom - 0.2) < 1e-3, bottom

# --- A keyed place an action moves too stays where it was put ----------------------------------------------------------------------
fresh()
ops.layer.new_bone()
rig = layers.active
ops.armature.bone_add(name="b", head_x="0", head_y="0", tail_x="1", tail_y="0")
ops.layer.new()
art = line()
ops.layer.move_to_group(group=str(rig.id))
layers.active = rig
ops.anim.action_new(name="act")
go(10)
art.location_x = 0.4
ops.mesh.select_none()
go(0)
ops.anim.action_set(name="")
go(20)
layers.active = art
art.location_x = 0.1
ops.mesh.select_none()
ops.anim.action_play_set(name="act", layer=str(rig.id), frame="5")
go(21)
go(20)
was = art.location_x
zero(20)
art.location_x = was + 0.3
ops.mesh.select_none()
go(21)
go(20)
assert abs(art.location_x - was - 0.3) < 1e-3, (was, art.location_x)

# --- A switch picked in Pose on frame 0 shows from there on; in Edit its default -------------------------------------------------------
fresh()
ops.layer.new_switch()
switch = layers.active
for name in ("A", "B", "C"):
    layers.active = switch
    ops.layer.new()
    layers.active.name = name
    line()
    ops.layer.move_to_group(group=str(switch.id))
layers.active = switch
rest = switch.switch_active
wm.set_edit_mode("POSE")
assert ops.layer.switch_set(child="B") == FIN
seen = [switch.switch_active]
go(10)
seen.append(switch.switch_active)
ops.layer.switch_set(child="C")
go(5)
seen.append(switch.switch_active)
go(0)
wm.set_edit_mode("EDIT")
seen.append(switch.switch_active)
wm.set_edit_mode("POSE")
doc.auto_key = False
ops.layer.switch_set(child="C")
seen.append(switch.switch_active)
assert seen == ["B", "B", "B", rest, "C"], seen

# --- A motion path's dot moved in Edit Frame 0 keys its own frame ------------------------------------------------------------------------
fresh()
doc.motion_paths = True
ball = line(((0.0, 0.0), (0.5, 0.0)))
ball.key_whole_drawing = False
for f, x in ((10, 1.0), (20, 2.0)):
    assert ops.anim.motion_path_move(frame=str(f), x=str(x), y="0", layer=str(ball.id)) == FIN
zero(15)
assert ops.anim.motion_path_move(frame="15", x="1.5", y="1", layer=str(ball.id)) == FIN
assert wm.edit_mode() == "EDIT_FRAME_0"
keys = {k["frame"]: k["value"] for k in ball.keyframes("position")}
assert 15 in keys and all(abs(v[1]) < 1e-3 for f, v in keys.items() if f != 15), keys

# --- Keys of the camera alone moved and scaled: undo steps like any -------------------------------------------------------------------------
fresh()
for f, zoom in ((10, 0.8), (20, 1.3), (40, 0.6)):
    go(f)
    doc.camera_zoom = zoom
ops.layer.new()
for edit in (lambda: ops.anim.keys_offset(frames="5"), lambda: ops.anim.keys_scale(factor="1.5")):
    go(0)
    ops.anim.keys_select(frame_start="20", frame_end="20")
    steps = wm.undo_history()[1]
    go(20)
    zoom = doc.camera_zoom
    go(0)
    assert edit() == FIN and wm.undo_history()[1] == steps + 1
    go(20)
    assert abs(doc.camera_zoom - zoom) > 1e-3
    ops.ed.undo()
    go(20)
    assert abs(doc.camera_zoom - zoom) < 1e-4

print("test_edit_mode_steps: ok")
