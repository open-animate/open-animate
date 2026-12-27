"""A point's width can't go below 0 in the setup. Unkeyed, an edit off frame 0 goes into the setup an action adds to:
thinned past what the action makes it there, its setup is held at 0 (not under it, which frame 0 would show and a file
can't keep), and the status bar says to key it.

Run with:  OpenAnimate --background --python tests/test_width_setup_floor.py
"""
import os, tempfile
import oanim, _oanim
ops, L = oanim.ops, oanim.data.layers
ops.wm.read_homefile(confirmed="1")
doc = oanim.data.document; doc.auto_key = True; doc.auto_freeze_keys = False; doc.frame_current = 0
ops.layer.new_bone(); rig = L.active
ops.armature.bone_add(name="dial", head_x="5.0", head_y="3.0", tail_x="6.0", tail_y="3.0")
rig.bone_set("dial", strength=0.0)
ops.layer.new(); face = L.active; face.add_curve([(0.0, 0.0), (1.0, 0.0), (1.0, 1.0)])
assert ops.layer.move_to_group(group=str(rig.id)) == {'FINISHED'}
fid = face.id
def face_now(): return next(l for l in L.all() if l.id == fid)
def width(): return _oanim.layer_radii(fid)[0]
L.active = rig; rig.select_bone("dial")
assert ops.anim.action_new(name="dial", action_bone="1") == {'FINISHED'} and doc.action == "dial"
doc.frame_current = 10
rig.bone_set("dial", angle=1.0)
L.active = face_now(); ops.mesh.select_none(); face_now().select_points([0])
assert ops.mesh.radius_scale(factor="3.0") == {'FINISHED'}
doc.frame_current = 11; doc.frame_current = 0
doc.action = ""
# On the mainline the dial turned all the way plays its action: the point three times as wide.
doc.frame_current = 5
rig.bone_set("dial", angle=1.0)
doc.frame_current = 6; doc.frame_current = 5
assert abs(width() - 3.0) < 1e-3, width()
# Unkeyed, thinned to nothing: its setup would have to be under 0. It is held at 0, frame 0 shows 0 and a file keeps it.
doc.auto_key = False
L.active = face_now(); ops.mesh.select_none(); face_now().select_points([0])
r = ops.mesh.radius_scale(factor="0.0")
shown = width()
doc.frame_current = 0
setup = width()
doc.frame_current = 5
assert r == {'FINISHED'}, r
assert setup >= 0.0 and abs(setup) < 1e-4, ("setup width under 0", setup)
assert shown >= 0.0 and abs(width() - shown) < 1e-4, (shown, width())
p = os.path.join(tempfile.mkdtemp(), "w.oanim")
ops.wm.save_as_mainfile(filepath=p)
ops.wm.open_mainfile(filepath=p)
doc = oanim.data.document; doc.frame_current = 5
assert abs(width() - shown) < 1e-4, ("save and open changed the width", shown, width())
print("width setup floor: ok")
