"""An IK End's point has a motion path like every other (2026-12-05): its keys are the chain's keyed
frames, it is the path shown when the IK End's bone is picked, a pinned point runs along it (straight between corner
keys, bent once a key has Use Handles), keys are added and deleted on it as on any path, and its shape is saved.
Pinned To None (FK) has a path but no shape of its own to edit. The rig: an upper arm with an IK
Base and a connected forearm with an IK End at its tip, pinned to the scene, keyed on 0 and 40.

Run with:  OpenAnimate --background --python tests/test_ik_motion_path.py
"""

import math
import pathlib
import tempfile

import oanim

ops = oanim.ops
doc, layers = oanim.data.document, oanim.data.layers
doc.auto_freeze_keys = False
doc.frame_current = 0
assert ops.layer.new_bone() == {'FINISHED'}
rig = layers.active


def bone(name):
    return next(b for b in rig.bones if b["name"] == name)


def tip():
    return tuple(bone("Fore")["tail"])


def tip_at(f):
    doc.frame_current = f
    return tip()


def close(a, b, eps=1e-4):
    return all(abs(x - y) < eps for x, y in zip(a, b))


def off_line(p, a, b):
    dx, dy = b[0] - a[0], b[1] - a[1]
    return abs((p[0] - a[0]) * dy - (p[1] - a[1]) * dx) / max(math.hypot(dx, dy), 1e-9)


def ik_path():
    return next((p for p in oanim.wm.motion_paths() if p["layer"] == rig.id and p["ik"]), None)


assert ops.armature.bone_add(name="Arm", head_x="0", head_y="1", tail_x="0", tail_y="0.3", parent="") == {'FINISHED'}
ops.armature.select_none()
assert ops.armature.bone_add(name="Fore", head_x="0", head_y="0.3", tail_x="-0.2", tail_y="0.4", parent="Arm") == {'FINISHED'}
assert ops.armature.bone_relations_set(bone="Fore", connected="1") == {'FINISHED'}
ops.armature.select_none()
assert ops.armature.ik_base_add(bone="Arm") == {'FINISHED'}
assert ops.armature.ik_end_add(bone="Fore") == {'FINISHED'}
assert ops.armature.ik_pin_set(bone="Fore", to="SCENE") == {'FINISHED'}

doc.auto_key = True
doc.motion_paths = True
rig.select_bone("Fore")
doc.frame_current = 40
rig.bone_set("Arm", angle=bone("Arm")["angle"] - 0.3)
rig.bone_set("Fore", angle=bone("Fore")["angle"] - 1.2)
doc.frame_current = 20
# Keyed as the frame changed (no operator since): the IK End's path came along with its chain's keys.
stored = next(c for c in rig.bone_constraints("Fore") if c["type"] == "IK_END")["path_keys"]
assert 40 in stored, stored
assert ik_path() is not None and sorted(ik_path()["keys"]) == [40], ik_path() and ik_path()["keys"]

# --- The IK End's point has a path, the one shown for its bone ---------------------------------------------------------
p = ik_path()
assert p is not None, [q["label"] for q in oanim.wm.motion_paths()]
assert p["label"] == "Fore IK", p["label"]
assert sorted(p["keys"]) == [40], p["keys"]  # frame 0 is the setup, never a path key
assert [q for q in oanim.wm.motion_paths() if q["layer"] == rig.id] == [p], "only the IK path shown for its bone"
# Its dots are where the point is on each frame.
pts = p["points"]
first = p["first"]
t0, t40 = tip_at(0), tip_at(40)
for f in (0, 10, 20, 30, 40):
    assert close(pts[f - first], tip_at(f), 1e-3), (f, pts[f - first], tip_at(f))
    # Corner keys: straight between them.
    assert off_line(tip_at(f), t0, t40) < 1e-4, (f, tip_at(f))

# --- Use Handles on a key bends the point's way (the shape kept on the IK End) -----------------------------------------
doc.frame_current = 20
args = dict(layer=str(rig.id), bone="Fore", ik="1")
# A middle key first, off the line, so the handles have something to bend round.
doc.frame_current = 20
assert ops.anim.motion_path_key_add(frame="20", type="KEYFRAME", **args) == {'FINISHED'}
assert 20 in ik_path()["keys"], ik_path()["keys"]
assert 20 in [k["frame"] for k in rig.keyframes('bones["Arm"].angle')], "the chain is keyed there"
assert close(tip_at(20), pts[20 - first], 1e-3), "added where it was: the path stays"
# Move the middle pose off the line (a turn of the arm, keyed).
rig.bone_set("Arm", angle=bone("Arm")["angle"] + 0.4)
doc.frame_current = 21
mid = tip_at(20)
assert off_line(mid, t0, t40) > 0.05, mid
# A key on 30 too, where it is (an undo step holding the turn, which a script's edit has none of).
assert ops.anim.motion_path_key_add(frame="30", type="KEYFRAME", **args) == {'FINISHED'}
t30 = tip_at(30)
assert sorted(ik_path()["keys"]) == [20, 30, 40], ik_path()["keys"]
straight = {f: tip_at(f) for f in (5, 10, 25, 35)}
assert off_line(straight[10], t0, mid) < 1e-4 and off_line(straight[25], mid, t30) < 1e-4     and off_line(straight[35], t30, t40) < 1e-4, "corners: straight stretches"
doc.frame_current = 15
assert ops.anim.motion_path_select(frame="20", **args) == {'FINISHED'}
assert ops.anim.motion_path_use_handles(on="1") == {'FINISHED'}
bent = {f: tip_at(f) for f in (5, 10, 25, 35)}
assert off_line(bent[10], t0, mid) > 1e-3 or off_line(bent[25], mid, t30) > 1e-3, ("bent through the key", bent)
assert off_line(bent[35], t30, t40) < 1e-4, "past the next key: as it was"
assert close(tip_at(20), mid, 1e-3), "the key stays where it is"
ops.ed.undo()
assert all(close(tip_at(f), straight[f], 1e-4) for f in straight), "one undo step"
ops.ed.redo()
assert all(close(tip_at(f), bent[f], 1e-4) for f in bent)

# --- Saved: the bent path comes back ----------------------------------------------------------------------------------
path = pathlib.Path(tempfile.mkdtemp()) / "ik_path.oanim"
assert ops.wm.save_as_mainfile(filepath=str(path)) == {'FINISHED'}
assert ops.wm.open_mainfile(filepath=str(path)) == {'FINISHED'}
doc, layers = oanim.data.document, oanim.data.layers
rig = next(l for l in layers if l.type == "BONE")
assert all(close(tip_at(f), bent[f], 1e-4) for f in bent), "saved and reopened"
doc.motion_paths = True
rig.select_bone("Fore")
args = dict(layer=str(rig.id), bone="Fore", ik="1")

# --- Deleting the middle key: straight again, the chain's keys there gone ---------------------------------------------
assert ops.anim.motion_path_key_delete(frame="20", **args) == {'FINISHED'}
assert ops.anim.motion_path_key_delete(frame="30", **args) == {'FINISHED'}
assert sorted(ik_path()["keys"]) == [40], ik_path()["keys"]
assert 20 not in [k["frame"] for k in rig.keyframes('bones["Arm"].angle')]
assert all(off_line(tip_at(f), t0, t40) < 1e-4 for f in (5, 20, 35)), "straight between the keys left"

# --- None (FK): the bones' keys take the point, until a stretch is shaped; then it follows its path ---------------------
# (shaping starts from the arc the bones gave, fitted, so nothing jumps)
doc.frame_current = 0
assert ops.armature.ik_pin_set(bone="Fore", to="") == {'FINISHED'}
doc.auto_key = True
doc.frame_current = 60
rig.bone_set("Arm", angle=bone("Arm")["angle"] + 0.5)
doc.frame_current = 20
assert ik_path() is not None, "still a path"
assert 60 in [k["frame"] for k in rig.keyframes('bones["Arm"].angle')]
F = range(0, 61)
fk = {f: tip_at(f) for f in F}
assert off_line(fk[20], fk[0], fk[40]) > 0.02, ("the bones' arc, not a straight way", fk[20])


def most_moved(a, frames=F):
    return max(math.dist(a[f], fk[f]) for f in frames)


# A control point on the arc: the stretch it is on fitted to the arc first, the point where the dot was.
doc.frame_current = 20
assert ops.anim.motion_path_control_add(frame="20", **args) == {'FINISHED'}
shaped = {f: tip_at(f) for f in F}
assert most_moved(shaped) < 0.01, ("shaping starts from the arc", most_moved(shaped))
assert most_moved(shaped, range(40, 61)) < 1e-5, "the stretch not shaped: the bones' own"
c = oanim.wm.motion_path_controls(False)
assert len(c) == 1 and math.dist(c[0]["at"], fk[20]) < 0.01, c
# Moved, the point follows its path there.
assert ops.anim.motion_path_control_move(frame="40", index="0", x=str(fk[20][0] + 0.3), y=str(fk[20][1]), **args) \
    == {'FINISHED'}
assert math.dist(tip_at(20), fk[20]) > 0.1, ("follows the shape", tip_at(20), fk[20])
assert close(tip_at(40), fk[40]) and close(tip_at(0), fk[0]), "the keys' poses stand"
ops.ed.undo()
assert all(close(tip_at(f), shaped[f], 1e-5) for f in F), "the move undone in one step"

# Use Handles, then a handle dragged: both stretches at the key fitted, then bent.
doc.frame_current = 30
assert ops.anim.motion_path_select(frame="40", **args) == {'FINISHED'}
assert ops.anim.motion_path_use_handles(on="1") == {'FINISHED'}
assert most_moved({f: tip_at(f) for f in F}) < 0.01, "Use Handles alone: as it was"
assert ops.anim.motion_path_handle(frame="40", side="IN", x=str(fk[40][0] + 0.4), y=str(fk[40][1]), **args) \
    == {'FINISHED'}
bent = {f: tip_at(f) for f in F}
assert most_moved(bent, range(25, 40)) > 0.05, "the handle bends the way in"
assert close(bent[40], fk[40]), "the key stands"
# Saved and opened: still shaped.
assert ops.wm.save_as_mainfile(filepath=str(path)) == {'FINISHED'}
assert ops.wm.open_mainfile(filepath=str(path)) == {'FINISHED'}
doc, layers = oanim.data.document, oanim.data.layers
rig = next(l for l in layers if l.type == "BONE")
assert all(close(tip_at(f), bent[f], 1e-4) for f in F), "saved and reopened"
args = dict(layer=str(rig.id), bone="Fore", ik="1")

# --- A bone with no IK End: refused ------------------------------------------------------------------------------------
assert ops.anim.motion_path_key_add(frame="10", layer=str(rig.id), bone="Arm", ik="1") == {'CANCELLED'}

print("IK motion path: ok")
