"""Edit Drawing is a frame-by-frame layer's own mode off frame 0 (anim/edit_pose.hh): on as the frame or the layer changes,
off till then where it is turned off, never on for other layers or groups. What moves the layer is keyed on the frame shown
in it, as in Pose, and nothing else's artwork changes from there.

Run with:  OpenAnimate --background --python tests/test_edit_drawing_default.py
"""

import oanim

ops, wm = oanim.ops, oanim.wm
FIN, NO = {'FINISHED'}, {'CANCELLED'}
ON, OFF = "EDIT_FRAME_0", "POSE"


def fresh():
    global doc, layers
    assert ops.wm.read_homefile(confirmed="1") == FIN
    doc, layers = oanim.data.document, oanim.data.layers
    doc.auto_key, doc.auto_freeze_keys = True, False
    doc.frame_current = 0
    ops.draw.preset_load(name="Ink")


def stroke(y=0.0):
    return ops.draw.stroke(samples=";".join("%f,%f,0.6,%f" % (-0.3 + 0.02 * i, y, i / 100) for i in range(30)), pixel=2.0 / 1080)


def pick(*names):
    chosen = [l for l in layers.all() if l.name in names]
    layers.active = [l for l in chosen if l.name == names[0]][0]
    for l in layers.all():
        l.select = l.name in names
    return layers.active


def frames(kind="vector"):
    assert getattr(ops.layer, "new_fbf_" + kind)() == FIN
    layers.active.name = "Frames"
    return layers.active


def places(layer, *at):
    ops.mesh.select_none()
    out = []
    for f in at:
        doc.frame_current = f
        out.append(round(layer.location_x, 4))
    return out


# --- On as the frame or the layer changes, off only till then ----------------------------------------------------------
for kind in ("vector", "raster"):
    fresh()
    ops.layer.new()
    layers.active.name = "Plain"
    ops.layer.new_bone()
    layers.active.name = "Rig"
    frames(kind)
    assert wm.edit_mode() == "EDIT"
    doc.frame_current = 5
    assert wm.edit_mode() == ON
    assert ops.wm.edit_pose_toggle() == FIN and wm.edit_mode() == OFF
    ops.mesh.select_none()
    assert wm.edit_mode() == OFF, "off until the frame or the layer changes"
    doc.frame_current = 6
    assert wm.edit_mode() == ON
    for other in ("Plain", "Rig"):
        pick(other)
        assert wm.edit_mode() == OFF, other
        doc.frame_current += 1
        assert wm.edit_mode() == OFF, other
    pick("Frames")
    assert wm.edit_mode() == ON
    doc.frame_current = 0
    assert wm.edit_mode() == "EDIT"

# A group of them has no drawing of its own.
fresh()
assert ops.layer.new_fbf_group() == FIN
doc.frame_current = 5
assert wm.edit_mode() == OFF

# A layer made frame-by-frame while it is active, and that undone.
fresh()
ops.layer.new()
assert stroke() == FIN
doc.frame_current = 5
assert wm.edit_mode() == OFF
assert ops.layer.convert_to_fbf() == FIN and layers.active.frame_by_frame
assert wm.edit_mode() == ON
assert ops.ed.undo() == FIN and not layers.active.frame_by_frame
assert wm.edit_mode() == OFF

# --- Drawn on without turning anything on; undone in the same mode ---------------------------------------------------------
fresh()
layer = frames()
doc.frame_current = 1
assert stroke(0.1) == FIN
doc.frame_current = 9
count = layer.point_count
assert stroke(0.2) == FIN and layer.point_count > count
doc.frame_current = 20
assert ops.ed.undo() == FIN
assert (doc.frame_current, wm.edit_mode(), layer.point_count) == (9, ON, count)
# A step made in Pose is undone in Pose.
wm.set_edit_mode(OFF)
layer.location_x = 0.5
ops.mesh.select_none()
doc.frame_current = 20
assert ops.ed.undo() == FIN
assert (doc.frame_current, wm.edit_mode()) == (9, OFF)

# --- What moves the layer is keyed on the frame shown, on or off -------------------------------------------------------------
for mode in (ON, OFF):
    fresh()
    layer = frames()
    doc.frame_current = 1
    assert stroke() == FIN
    layer.location_x = 0.25
    layer.opacity = 0.9
    ops.mesh.select_none()
    doc.frame_current = 20
    layer.location_x = 1.0
    layer.opacity = 0.5
    ops.mesh.select_none()
    doc.frame_current = 10
    wm.set_edit_mode(mode)
    points = layer.points
    layer.location_x = 0.75
    layer.opacity = 0.2
    assert places(layer, 1, 10, 20) == [0.25, 0.75, 1.0], mode
    assert [round(layer.opacity, 3) for doc.frame_current in (1, 10, 20)] == [0.9, 0.2, 0.5], mode
    doc.frame_current = 10
    assert layer.points == points and not layer.keyframes("points[0].pos")

# --- Bones and other layers are posed, and what a script changed belongs to the mode it was changed in -------------------------
fresh()
ops.layer.new_bone()
rig = layers.active
rig.name = "Rig"
assert ops.armature.bone_add(name="arm", head_x="0", head_y="0", tail_x="0.5", tail_y="0", parent="") == FIN
layer = frames()
doc.frame_current = 5
assert wm.edit_mode() == ON
rig.bone_set("arm", angle=0.5)
ops.mesh.select_none()
doc.frame_current = 0
assert abs(rig.bones[0]["angle"]) < 1e-5
doc.frame_current = 5
assert abs(rig.bones[0]["angle"] - 0.5) < 1e-4, rig.bones[0]["angle"]

fresh()
ops.layer.new()
layers.active.name = "Plain"
plain = layers.active
assert stroke() == FIN
at_rest = plain.points[0]
doc.frame_current = 5
wm.set_edit_mode(ON)
plain.set_point(0, (at_rest[0], at_rest[1] + 0.2))
doc.frame_current = 0
assert abs(plain.points[0][1] - at_rest[1] - 0.2) < 1e-4, "Edit Frame 0's, though the frame changed at once"

# --- An ordinary layer selected along with it keeps its artwork ------------------------------------------------------------------
layer = frames()
doc.frame_current = 5
assert stroke(0.3) == FIN
pick("Frames", "Plain")
own, others = layer.point_count, plain.point_count
ops.mesh.select_all()
assert wm.edit_mode() == ON
assert ops.mesh.delete() == NO
assert (layer.point_count, plain.point_count) == (own, others)
pick("Frames")
ops.mesh.select_all()
assert ops.mesh.delete() == FIN and layer.point_count == 0 and plain.point_count == others
pick("Plain")
wm.set_edit_mode(ON)
ops.mesh.select_all()
assert ops.mesh.delete() == FIN and plain.point_count == 0

print("edit drawing default: ok")
