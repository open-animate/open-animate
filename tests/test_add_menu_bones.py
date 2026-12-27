"""The Add menu on a bone layer (Shift A and the header's Add): Bone, 2 Axis Controller and Pin, each its own operator
at the 2D cursor, its own undo step, adjusted in the ViewportActionPanel; greyed items say why.

Run with:  OpenAnimate --background --python tests/test_add_menu_bones.py
"""

import _oanim
import oanim

ops = oanim.ops
layers = oanim.data.layers


def close(a, b, eps=1e-4):
    return abs(a[0] - b[0]) < eps and abs(a[1] - b[1]) < eps


def bone(rig, name):
    return next(b for b in rig.bones if b["name"] == name)


assert ops.layer.new_bone() == {'FINISHED'}
rig = layers.active
# The bone layer moved, so the cursor's place in its space isn't the document's.
rig.location_x = 1.0
rig.location_y = 0.5
# Set from Python the move has no undo step of its own: one first, so the panel's runs start from the moved layer.
assert ops.armature.pin_add(name="Spare", x=0, y=0) == {'FINISHED'}
oanim.wm.set_cursor((2.0, 1.0))

# Shift A on the bone layer opens its menu now; it adds nothing by itself.
before = len(rig.bones)
assert oanim.wm.event_simulate("A", shift=True, area="Viewport")
assert _oanim.menu_request() == "bone_add", _oanim.menu_request()
assert len(rig.bones) == before

# --- Bone: at the 2D cursor, pointing up, its own undo step.
assert ops.armature.bone_primitive_add() == {'FINISHED'}
b = bone(rig, "Bone")
assert close(b["head"], (1.0, 0.5)), ("at the cursor, in the bone layer's space", b["head"])
assert close(b["tail"], (1.0, 1.0)), b["tail"]
assert b["type"] == "REGULAR"
names, at = oanim.wm.undo_history()
assert names[at] == "Add Bone", names[at]
# The panel: length, angle and name.
assert oanim.wm.redo_last(length=1.0, angle=0, name="Arm") == "FINISHED"
b = bone(rig, "Arm")
assert close(b["head"], (1.0, 0.5)) and close(b["tail"], (2.0, 0.5)), (b["head"], b["tail"])
assert not any(x["name"] == "Bone" for x in rig.bones), "the panel's run replaces the first"

# --- 2 Axis Controller: centred on the cursor, a controller from the start.
oanim.wm.set_cursor((0.0, 0.0))
assert ops.armature.controller_add() == {'FINISHED'}
c = bone(rig, "Controller")
assert c["type"] == "CONTROLLER_2D", c["type"]
assert close(c["head"], (-1.0, -0.5)), c["head"]
names, at = oanim.wm.undo_history()
assert names[at] == "Add 2 Axis Controller", names[at]
assert oanim.wm.redo_last(name="Look", x=0.25) == "FINISHED"
c = bone(rig, "Look")
assert c["type"] == "CONTROLLER_2D" and close(c["head"], (0.25, -0.5)), (c["type"], c["head"])

# --- Pin: a single point at the cursor.
oanim.wm.set_cursor((1.5, 0.5))
assert ops.armature.pin_add() == {'FINISHED'}
p = bone(rig, "Pin")
assert p["type"] == "PIN" and close(p["head"], (0.5, 0.0)), (p["type"], p["head"])
names, at = oanim.wm.undo_history()
assert names[at] == "Add Pin", names[at]
assert oanim.wm.redo_last(x=-0.5, y=0.25, name="Grip") == "FINISHED"
p = bone(rig, "Grip")
assert p["type"] == "PIN" and close(p["head"], (-0.5, 0.25)), p["head"]
# Each is one step: undo takes the pin alone back.
count = len(rig.bones)
ops.ed.undo()
assert len(rig.bones) == count - 1 and not any(x["name"] == "Grip" for x in rig.bones)
ops.ed.redo()

# Given places win over the cursor, and a name taken is made unique.
assert ops.armature.pin_add(x=0.1, y=0.2, name="Grip") == {'FINISHED'}
assert close(bone(rig, "Grip.001")["head"], (0.1, 0.2))
# Places that aren't numbers fall back to the cursor's.
oanim.wm.set_cursor((1.0, 0.5))
for odd in ("1e30", "nan", "abc"):
    assert ops.armature.pin_add(x=odd, name="Odd") == {'FINISHED'}
    assert close(rig.bones[-1]["head"], (0.0, 0.0)), (odd, rig.bones[-1]["head"])
    ops.ed.undo()
count = len(rig.bones)

# --- Off the setup frame every kind is refused, and the menu says why.
oanim.data.document.frame_current = 5
for add in (ops.armature.bone_primitive_add, ops.armature.controller_add, ops.armature.pin_add):
    assert add() == {'CANCELLED'}
assert len(rig.bones) == count
why = _oanim.add_menu_why()
assert why == "Press Tab for frame 0 to add bones", why
oanim.data.document.frame_current = 0
assert _oanim.add_menu_why() == ""
assert _oanim.add_menu_kind() == "BONES"

# --- The Add menu's items (the header's and Shift A's are one list).
assert _oanim.add_menu_items() == ["Bone", "2 Axis Controller", "Pin"], _oanim.add_menu_items()

# --- A drawing: Point, Line, Square, Circle and Grid; a reference greys them out and says why.
assert ops.layer.new() == {'FINISHED'}
drawing = layers.active
assert _oanim.add_menu_kind() == "DRAWING"
assert _oanim.add_menu_items() == ["Point", "Line", "Square", "Circle", "Grid"], _oanim.add_menu_items()
assert ops.mesh.primitive_grid_add(x=0, y=0, width=0.5, height=0.5) == {'FINISHED'}
assert drawing.point_count == 16, drawing.point_count
oanim.data.document.frame_current = 3
assert _oanim.add_menu_why() == "Press Tab for frame 0, or ` to edit frame 0 from here, to add drawings"
oanim.wm.set_edit_mode("EDIT_FRAME_0")
assert oanim.wm.edit_mode() == "EDIT_FRAME_0"
assert _oanim.add_menu_why() == "", "and Edit Frame 0 adds them too"
oanim.wm.set_edit_mode("POSE")
oanim.data.document.frame_current = 0
assert ops.layer.make_reference() == {'FINISHED'}
ref = layers.active
assert ref.id != drawing.id
assert _oanim.add_menu_kind() == "DRAWING", "a reference still has the menu, greyed"
assert "reference" in _oanim.add_menu_why(), _oanim.add_menu_why()
assert ops.mesh.add_menu.poll(), "Shift A opens it on a reference, to say why"
assert not ops.mesh.primitive_point_add.poll()
# Pixel layers have no Add menu.
assert ops.layer.new_raster() == {'FINISHED'}
assert _oanim.add_menu_kind() == "NONE" and _oanim.add_menu_items() == []
assert not ops.mesh.add_menu.poll() and not ops.armature.add_menu.poll()

print("Add menu bone tests passed")
