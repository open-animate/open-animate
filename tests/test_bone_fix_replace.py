"""A fix action's Blend: Add puts its keys on top of the main actions all along its line, Replace goes straight from one
keyed pose to the next, what the main actions do in between left out (a head turn that flips a nose over partway). Its
keyed poses are the same either way, and what it has no keys on follows the main actions. Away from its line the main
actions come back as it fades. New fixes start on Replace; one from a file that doesn't say is Add. While it is edited it
shows what plays, and a key put between two holds what shows there.

Run with:  OpenAnimate --background --python tests/test_bone_fix_replace.py
"""

import json
import os
import tempfile
import zipfile

import oanim

ops, doc, layers = oanim.ops, oanim.data.document, oanim.data.layers
doc.auto_key = True
doc.auto_freeze_keys = False
FLIP = 2.0

ops.layer.new_bone()
rig = layers.active
rig.name = "Rig"
ops.armature.bone_add(name="Bone", head_x="3.0", head_y="3.0", tail_x="3.5", tail_y="3.0")
ops.armature.select_none()
ops.armature.bone_add(name="arm", head_x="0.4", head_y="-2.0", tail_x="0.4", tail_y="-1.0")
ops.armature.select_none()
ops.armature.bone_add(name="leg", head_x="2.0", head_y="-2.0", tail_x="3.0", tail_y="-2.0")
ops.layer.new()
face = layers.active
face.add_curve([(0.0, 0.0), (1.0, 0.0), (2.0, 0.0)])
ops.layer.move_to_group(group=str(rig.id))
layers.active = rig


def fresh():
    return next(l for l in layers.all() if l.id == rig.id)


def face_now():
    return next(l for l in layers.all() if l.id == face.id)


def bone(name):
    return next(b for b in fresh().bones if b["name"] == name)


def turn(name="arm"):
    b = bone(name)
    return b["angle"] - b["setup_angle"]


def size(name="arm"):
    return bone(name)["scale"][0]


def point(i):
    return tuple(face_now().shown()[0][i])


def close(a, b, eps=2e-3):
    if isinstance(a, (tuple, list)):
        return len(a) == len(b) and all(close(x, y, eps) for x, y in zip(a, b))
    return abs(a - b) < eps


def settle():
    f = doc.frame_current
    doc.frame_current = f + 1
    doc.frame_current = f


def mainline():
    assert ops.anim.action_set(name="") in ({'FINISHED'}, {'CANCELLED'})
    doc.frame_current = 0


def turned(name, by):
    fresh().bone_set(name, angle=bone(name)["setup_angle"] + by)


def linear():
    """Every key of the action open plays Linear."""
    settle()
    for path in ('bones["arm"].angle', 'bones["leg"].angle', 'bones["arm"].scale', 'bones["Bone"].position'):
        for k in fresh().keyframes(path):
            fresh().keyframe_set(path, k["frame"], interp="LINEAR")
    for k in face_now().keyframes("points[2].pos"):
        for i in range(3):
            face_now().keyframe_set("points[%d].pos" % i, k["frame"], interp="LINEAR")


def action(name, poses):
    """An ordinary action: (frame, arm's turn, leg's turn, point 2's height, arm's size) for each pose."""
    assert ops.anim.action_new(name=name) == {'FINISHED'} and doc.action == name
    for frame, arm, leg, high, big in poses:
        doc.frame_current = frame
        turned("arm", arm)
        turned("leg", leg)
        fresh().bone_set("arm", scale=(big, big))
        face_now().set_point(2, (2.0, high))
    linear()
    mainline()


def knob(x, y, frame=5):
    """The knob there on the mainline."""
    doc.frame_current = frame
    fresh().bone_set("Bone", knob=(x, y))
    settle()


# Right swings the arm and point 2 far round halfway and back; Up turns them a little.
action("Bone Right", [(12, FLIP, 0.3, 3.0, 2.0), (24, 0.2, 0.6, 0.4, 1.2)])
action("Bone Up", [(24, 0.5, 0.0, 1.0, 1.0)])
fresh().select_bone("Bone")
assert ops.armature.bone_convert(type="CONTROLLER_2D") == {'FINISHED'}
assert ops.armature.controller_side(side="RIGHT", action="Bone Right") == {'FINISHED'}
assert ops.armature.controller_side(side="UP", action="Bone Up") == {'FINISHED'}
knob(12.0, 0.0)
assert close(turn(), FLIP), ("the main action flips it halfway", turn())

# --- A new fix is on Replace ---------------------------------------------------------------------------------------------
knob(0.0, 24.0)
fresh().select_bone("Bone")
assert ops.armature.bone_fix_new() == {'FINISHED'}
assert fresh().bone_fixes[0]["blend"] == "REPLACE", fresh().bone_fixes
doc.frame_current = 25
fresh().bone_set("Bone", knob=(24.0, 24.0))
turned("arm", 1.5)
fresh().bone_set("arm", scale=(1.6, 1.6))
face_now().set_point(2, (2.0, 2.0))
linear()
assert close(turn(), 1.5) and close(point(2), (2.0, 2.0)) and close(size(), 1.6)


def straight(at):
    """The arm's turn, its size and point 2's height that share of the way from the fix's first pose to its last."""
    return 0.5 + (1.5 - 0.5) * at, 1.0 + 0.6 * at, 1.0 + (2.0 - 1.0) * at


def shown():
    return turn(), size(), point(2)[1]


# --- Edited, it goes straight from pose to pose, the leg (no keys in it) as the main actions have it ---------------------
for frame in (1, 7, 13, 19, 25):
    doc.frame_current = frame
    at = (frame - 1) / 24.0
    assert close(shown(), straight(at), 0.01), ("edited", frame, shown(), straight(at))
    assert close(turn("leg"), 0.6 * at, 0.01), ("the leg follows Right", frame, turn("leg"))
mainline()
fix = fresh().bone_fixes[0]["name"]

# --- Played, the same, and nothing jumps on the way ----------------------------------------------------------------------
last = None
for i in range(0, 49):
    x = i * 0.5
    knob(x, 24.0)
    now = shown()
    assert close(now, straight(x / 24.0), 0.01), ("played", x, now, straight(x / 24.0))
    assert last is None or abs(now[0] - last) < 0.05, ("no jump", x, last, now[0])
    last = now[0]
    assert close(turn("leg"), 0.6 * x / 24.0, 0.01), ("the leg", x, turn("leg"))

# --- Away from the line the main actions come back, evenly ---------------------------------------------------------------
knob(12.0, 0.0)
assert close(turn(), FLIP) and close(point(2)[1], 3.0), ("level: Right as it was", shown())
knob(12.0, 12.0)
halfway = turn()
assert close(halfway, FLIP + 0.25 + 0.5 * (straight(0.5)[0] - (FLIP + 0.5)), 0.01), ("half the way up, half of each", halfway)

# Past the start of its line there is nothing to replace: the pose is Up's own.
knob(0.0, 24.0)
assert close(shown(), (0.5, 1.0, 1.0)), shown()

# --- Add: the main actions' flip plays through it, the keyed poses the same ----------------------------------------------
knob(24.0, 24.0)
ends = shown()
assert ops.armature.bone_fix_set(name=fix, blend="ADD") == {'FINISHED'}
assert fresh().bone_fixes[0]["blend"] == "ADD"
settle()
assert close(shown(), ends), ("the pose keyed is the same either way", shown(), ends)
knob(12.0, 24.0)
assert turn() > FLIP + 0.4, ("Add: the flip shows", turn())
assert ops.armature.bone_fix_set(name=fix, blend="ADD") == {'CANCELLED'}, "as it is already"
assert ops.armature.bone_fix_set(name=fix, blend="SOMETHING", fade="SMOOTH") == {'CANCELLED'}
assert fresh().bone_fixes[0]["fade"] == "LINEAR", "a value refused changes nothing"
assert ops.armature.bone_fix_set(name=fix, blend="REPLACE") == {'FINISHED'}
settle()
assert close(shown(), straight(0.5), 0.01), ("and back", shown())
assert ops.ed.undo() == {'FINISHED'}
assert fresh().bone_fixes[0]["blend"] == "ADD", "one undo step"
assert ops.ed.redo() == {'FINISHED'}
assert fresh().bone_fixes[0]["blend"] == "REPLACE"

# --- A key put between two holds what shows, and the rest stays as it was ------------------------------------------------
assert ops.anim.action_set(name=fix) == {'FINISHED'}
doc.frame_current = 13
before = shown()
assert ops.anim.keyframe_toggle(layer=str(rig.id), paths='bones["arm"].angle') == {'FINISHED'}
settle()
assert close(shown(), before), ("keyed as it shows", shown(), before)
linear()
for frame in (7, 19):
    doc.frame_current = frame
    assert close(turn(), straight((frame - 1) / 24.0)[0], 0.01), (frame, turn())
fresh().keyframe_delete('bones["arm"].angle', 13)
settle()

# A bone turned by hand there is keyed where it was put, with no jump as the frame is left and gone back to.
doc.frame_current = 10
turned("arm", 0.8)
assert close(turn(), 0.8), turn()
settle()
assert close(turn(), 0.8), ("where it was put", turn())
for frame, want in ((1, 0.5), (25, 1.5)):
    doc.frame_current = frame
    assert close(turn(), want), ("the other poses stay", frame, turn())
mainline()
knob(9.0, 24.0)
assert close(turn(), 0.8, 0.01), ("and it plays so", turn())

# --- Past its own last key, with the fix's line going on, a bone follows the main actions again --------------------------
assert ops.anim.action_set(name=fix) == {'FINISHED'}
doc.frame_current = 13
assert close(turn("leg"), 0.3, 0.01), turn("leg")
turned("leg", 0.8)
linear()
for frame, want in ((13, 0.8), (19, 0.95), (25, 1.1)):
    doc.frame_current = frame
    assert close(turn("leg"), want, 0.01), ("the leg past its key", frame, turn("leg"), want)
fresh().keyframe_delete('bones["leg"].angle', 13)
settle()

# --- A line cut right after one of its points is moved there: the new point is on it, and stays --------------------------
doc.frame_current = 13
layers.active = face_now()
face_now().set_point(2, (2.0, 3.5))
face_now().select_points([0], select=False)
face_now().select_points([1, 2])
assert ops.mesh.subdivide() == {'FINISHED'} and face_now().point_count == 4
cut = point(3)
settle()
assert close(point(3), cut) and close(cut[1], 1.75, 0.3) and close(point(2)[1], 3.5), ("the new point", cut, point(3), point(2))
assert ops.ed.undo() == {'FINISHED'} and face_now().point_count == 3
layers.active = fresh()
mainline()

# --- Auto-Freeze Keys: another pose of the layer shows what it did -------------------------------------------------------
assert ops.anim.action_set(name=fix) == {'FINISHED'}
doc.auto_freeze_keys = True
doc.frame_current = 19
turned("leg", 0.9)
settle()
doc.frame_current = 10
kept = size()
doc.frame_current = 15
fresh().bone_set("arm", scale=(3.0, 3.0))
settle()
doc.frame_current = 10
assert close(size(), kept, 0.01), ("the pose on 10 is held", size(), kept)
doc.auto_freeze_keys = False
mainline()

# --- A main action changed: the fix's poses stay, and it still goes straight between them --------------------------------
assert ops.anim.action_set(name="Bone Right") == {'FINISHED'}
doc.frame_current = 12
face_now().set_point(2, (2.0, 5.0))
doc.frame_current = 24
face_now().set_point(2, (2.0, 0.9))
mainline()
knob(24.0, 24.0)
assert close(point(2)[1], 2.0), ("the pose keyed stays", point(2))
knob(12.0, 24.0)
assert close(point(2)[1], 1.5, 0.01), ("straight still", point(2))

# --- Saved and opened ----------------------------------------------------------------------------------------------------
folder = tempfile.mkdtemp()
path = os.path.join(folder, "fix.oanim")
was = shown()
assert ops.wm.save_as_mainfile(filepath=path) == {'FINISHED'}
assert ops.wm.open_mainfile(filepath=path, confirmed="1") == {'FINISHED'}
assert fresh().bone_fixes[0]["blend"] == "REPLACE"
settle()
assert close(shown(), was), (shown(), was)

# A file that doesn't say (made before there was a choice) adds, as it did.
old = os.path.join(folder, "old.oanim")
with zipfile.ZipFile(path) as z:
    entries = [(i.filename, z.read(i.filename)) for i in z.infolist()]


def forget(node):
    if isinstance(node, dict):
        for f in node.get("bone_fixes", []):
            f.pop("blend", None)
        for v in node.values():
            forget(v)
    elif isinstance(node, list):
        for v in node:
            forget(v)


with zipfile.ZipFile(old, "w") as z:
    for name, data in entries:
        if name.endswith(".json") and b"bone_fixes" in data:
            whole = json.loads(data)
            forget(whole)
            data = json.dumps(whole).encode()
        z.writestr(name, data)
assert ops.wm.open_mainfile(filepath=old, confirmed="1") == {'FINISHED'}
assert fresh().bone_fixes[0]["blend"] == "ADD"

print("fix actions replace: ok")
