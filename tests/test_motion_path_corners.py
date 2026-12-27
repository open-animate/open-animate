"""Corner keys, Use Handles and free paths (2026-12-05).

A new position key is a corner: its path handles have no length, so the path runs straight into and out of it and two
keys holding the same place never move between them; a Smooth stretch keeps its timing. Use Handles gives a key
handles smooth through it (Aligned), path handles as before from then on; turned off it is a corner again, its handles
kept for when it is turned back on. Keys from older files have it on. Only free places have paths: a bone's tip and a
connected bone's head have none.

Run with:  OpenAnimate --background --python tests/test_motion_path_corners.py
"""

import math
import pathlib
import tempfile

import oanim
from oanim import _oanim

doc = oanim.data.document
layers = oanim.data.layers
ops = oanim.ops
doc.auto_freeze_keys = False


def close(a, b, eps=1e-4):
    if isinstance(a, (tuple, list)):
        return all(abs(x - y) < eps for x, y in zip(a, b))
    return abs(a - b) < eps


def key(layer, frame, channel="position"):
    return next(k for k in layer.keyframes(channel) if k["frame"] == frame)


def where(layer, frame):
    doc.frame_current = frame
    return (layer.location_x, layer.location_y)


def on_line(p, a, b, eps=1e-4):
    """How far `p` is off the straight line through a and b."""
    dx, dy = b[0] - a[0], b[1] - a[1]
    return abs((p[0] - a[0]) * dy - (p[1] - a[1]) * dx) / max(math.hypot(dx, dy), 1e-9) < eps


# --- New keys are corners: straight from key to key, Smooth's timing kept -------------------------------------------
doc.auto_key = True
ops.layer.new()
box = layers.active
box.key_whole_drawing = False
box.add_curve([(0.0, 0.0), (0.5, 0.0)])
places = {0: (0.0, 0.0), 10: (3.0, 0.0), 20: (6.0, 3.0), 30: (9.0, 3.0)}  # no key a turning point on x or y
for frame, (x, y) in places.items():
    doc.frame_current = frame
    box.location_x, box.location_y = x, y
doc.frame_current = 0
for f in places:
    k = key(box, f)
    assert k["use_handles"] is False, ("a new position key is a corner", k)
    assert close(k["path_in"], (0.0, 0.0)) and close(k["path_out"], (0.0, 0.0)), k
# Every frame on the straight line between its two keys.
for f in range(0, 31):
    a = max(k for k in places if k <= f)
    b = min((k for k in places if k > f), default=a)
    if a != b:
        assert on_line(where(box, f), places[a], places[b]), (f, where(box, f))
# Smooth's timing: the corner is passed at speed, as the curve with handles passes it (not stopped at).
step_in = math.dist(where(box, 9), where(box, 10))
step_out = math.dist(where(box, 10), where(box, 11))
assert step_in > 0.1 and step_out > 0.1, (step_in, step_out)
# The keys' own interpolation (other channels' too) is untouched: the scale keys have no say.
assert all(k["use_handles"] for k in box.keyframes("scale")) if box.keyframes("scale") else True

# --- Two keys in the same place: still between them, whatever the interpolation ------------------------------------
ops.layer.new()
still = layers.active
still.key_whole_drawing = False
still.add_curve([(0.0, 0.0), (0.5, 0.0)])
for frame, (x, y) in ((0, (1.0, 1.0)), (10, (2.0, 1.0)), (20, (1.0, 1.0)), (30, (1.0, 1.0))):
    doc.frame_current = frame
    still.location_x, still.location_y = x, y
assert all(close(where(still, f), (1.0, 1.0)) for f in range(20, 31)), [where(still, f) for f in range(20, 31)]

# --- Use Handles: smooth through the key, Aligned; off again keeps them; back on brings them back --------------------
layers.active = box
before = {f: where(box, f) for f in range(0, 31)}
box.keyframe_set("position", 10, use_handles=True)
k = key(box, 10)
assert k["use_handles"] and k["path_handles"] == "ALIGNED", k
i, o = k["path_in"], k["path_out"]
assert math.hypot(*i) > 0.1 and math.hypot(*o) > 0.1, k
assert abs(i[0] * o[1] - i[1] * o[0]) < 1e-5 and i[0] * o[0] + i[1] * o[1] < 0, ("in line across the key", i, o)
# (both stretches either side now use handles, so a halfway frame can land on the straight line by symmetry)
assert any(not on_line(where(box, f), places[0], places[10], 1e-3) for f in (3, 5, 7)) or \
    any(not on_line(where(box, f), places[10], places[20], 1e-3) for f in (13, 15, 17)), "the path bends through the key now"
assert close(where(box, 10), places[10]), "the key stays where it is"
handles = (k["path_in"], k["path_out"])
box.keyframe_set("position", 10, use_handles=False)
assert key(box, 10)["use_handles"] is False
assert all(close(where(box, f), before[f]) for f in range(0, 31)), "a corner again: as it was"
box.keyframe_set("position", 10, use_handles=True)
assert close(key(box, 10)["path_in"], handles[0]) and close(key(box, 10)["path_out"], handles[1]), "the handles kept"

# The last key, held after: Use Handles bends nothing past it, and the stretch into it stays on its line.
layers.active = still
still.keyframe_set("position", 20, use_handles=True)
assert all(close(where(still, f), (1.0, 1.0)) for f in range(20, 31))
assert all(on_line(where(still, f), (2.0, 1.0), (1.0, 1.0)) for f in range(10, 21))

# --- The operator: the keys selected on the paths ----------------------------------------------------------------
layers.active = box
for l in layers:
    l.selected = l.name == box.name
doc.motion_paths = True
doc.frame_current = 15
args = dict(layer=str(box.id))
assert ops.anim.motion_path_select(frame="20", **args) == {'FINISHED'}
assert ops.anim.motion_path_use_handles(on="1") == {'FINISHED'}
assert key(box, 20)["use_handles"] and key(box, 20)["path_handles"] == "ALIGNED"
ops.ed.undo()
assert key(box, 20)["use_handles"] is False, "one undo step"
ops.ed.redo()
assert ops.anim.motion_path_use_handles(on="1") == {'CANCELLED'}, "already on: nothing changes"
assert ops.anim.motion_path_use_handles() == {'FINISHED'} and key(box, 20)["use_handles"] is False, \
    "without on=, with all on, it turns them off"

# --- Saved: a corner stays a corner, keys with it on stay on --------------------------------------------------------
path = pathlib.Path(tempfile.mkdtemp()) / "corners.oanim"
assert ops.wm.save_as_mainfile(filepath=str(path)) == {'FINISHED'}
assert ops.wm.open_mainfile(filepath=str(path)) == {'FINISHED'}
box = next(l for l in oanim.data.layers if l.name == box.name)
# Use Handles is each stretch's (stored on the key it arrives at): 0-10 on, 10-20 and 20-30 off
assert [key(box, f)["stretch_handles"] for f in (10, 20, 30)] == [True, False, False], \
    [key(box, f)["stretch_handles"] for f in (10, 20, 30)]
assert key(box, 0)["use_handles"] is True and key(box, 10)["use_handles"] is False, "a key's: both its stretches"

# --- An older file: Use Handles was a key's, both ways; a stretch is on where both its keys had it -------------------
import json
import zipfile
with zipfile.ZipFile(path) as z:
    files = {n: z.read(n) for n in z.namelist()}
root = json.loads(files["document.json"])
root["version"] = 16


def old_flags(node):
    """The box's position keys given the old per-key flags: on, on, off, on."""
    if isinstance(node, dict):
        keys = node.get("position_keys")
        if node.get("name") == box.name and isinstance(keys, list) and len(keys) == 4:
            for k, on in zip(keys, (True, True, False, True)):
                k.pop("use_handles", None)
                if not on:
                    k["use_handles"] = False
            return 1
        return sum(old_flags(v) for v in node.values())
    if isinstance(node, list):
        return sum(old_flags(v) for v in node)
    return 0


assert old_flags(root) >= 1
old = path.with_name("old_corners.oanim")
with zipfile.ZipFile(old, "w") as z:
    for n, data in files.items():
        z.writestr(n, json.dumps(root) if n == "document.json" else data)
assert ops.wm.open_mainfile(filepath=str(old)) == {'FINISHED'}
box = next(l for l in oanim.data.layers if l.name == box.name)
assert [key(box, f)["stretch_handles"] for f in (10, 20, 30)] == [True, False, False], \
    [key(box, f)["stretch_handles"] for f in (10, 20, 30)]

# --- One stretch: a handle going in and none going out ---------------------------------------------------------------
ops.wm.read_homefile()
doc = oanim.data.document
doc.auto_key = True
ops.layer.new()
one = oanim.data.layers.active
one.key_whole_drawing = False
one.add_curve([(0.0, 0.0), (0.5, 0.0)])
for frame, (x, y) in ((0, (0.0, 0.0)), (10, (3.0, 0.0)), (20, (6.0, 3.0)), (30, (9.0, 3.0))):
    doc.frame_current = frame
    one.location_x, one.location_y = x, y
pl = {f: where(one, f) for f in (0, 10, 20, 30)}
one.keyframe_set("position", 20, stretch_handles=True)
k = key(one, 20)
assert k["stretch_handles"] and not key(one, 30)["stretch_handles"], (k, key(one, 30))
assert math.hypot(*k["path_in"]) > 0.1 and math.hypot(*k["path_out"]) < 1e-7, ("in, no out", k)
assert any(not on_line(where(one, f), pl[10], pl[20], 1e-3) for f in (12, 15, 18)), "10-20 bends"
assert all(on_line(where(one, f), pl[20], pl[30], 1e-4) for f in range(20, 31)), "20-30 runs straight"
assert all(on_line(where(one, f), pl[0], pl[10], 1e-4) for f in range(0, 11)), "0-10 runs straight"

# --- Control points tick their stretch's Use Handles -----------------------------------------------------------------
doc.motion_paths = True
assert ops.wm.tool_motion_path() == {'FINISHED'}
assert key(one, 10)["stretch_handles"] is False
assert ops.anim.motion_path_control_add(frame="5", layer=str(one.id)) == {'FINISHED'}
assert key(one, 10)["stretch_handles"] is True, key(one, 10)
assert key(one, 30)["stretch_handles"] is False, "the others keep theirs"
# ... and keep it on: off is refused there, by script, by the operator (the key either side of it selected: its other
# stretches still go off), and by the stretch picked alone
one.keyframe_set("position", 10, stretch_handles=False)
assert key(one, 10)["stretch_handles"] is True, "a stretch with control points keeps Use Handles on"
ops.anim.motion_path_select(none="1")
assert ops.anim.motion_path_select(frame="10", layer=str(one.id)) == {'FINISHED'}
one.keyframe_set("position", 20, stretch_handles=True)
assert ops.anim.motion_path_use_handles(on="0") == {'FINISHED'}
assert [key(one, f)["stretch_handles"] for f in (10, 20)] == [True, False], \
    [key(one, f)["stretch_handles"] for f in (10, 20)]
assert ops.anim.motion_path_select(frame="0", layer=str(one.id)) == {'FINISHED'}
assert ops.anim.motion_path_use_handles(on="0") == {'CANCELLED'}, "only the stretch with control points: nothing"
assert key(one, 10)["stretch_handles"] is True
ops.anim.motion_path_select(none="1")
ops.anim.keys_deselect_all()
one.keyframe_set("position", 20, stretch_handles=True)

# --- The operator on a picked stretch: only that stretch ----------------------------------------------------------
ops.anim.motion_path_select(none="1")
ops.anim.keys_deselect_all()
for l in oanim.data.layers:
    l.selected = l.id == one.id
oanim.data.layers.active = one
for fold in ("layer:", "props:"):
    oanim.wm.set_ui_open("Timeline/" + fold + str(one.id), True)
rows = oanim.wm.timeline_row_details(as_shown=True)
row = [i for i, r in enumerate(rows) if r["stretch_pickable"]][0]
assert oanim.wm.timeline_row_alt_click(row, 25)
assert ops.anim.motion_path_use_handles(on="1") == {'FINISHED'}
assert [key(one, f)["stretch_handles"] for f in (10, 20, 30)] == [True, True, True], \
    [key(one, f)["stretch_handles"] for f in (10, 20, 30)]
assert ops.anim.motion_path_use_handles(on="0") == {'FINISHED'}
assert [key(one, f)["stretch_handles"] for f in (10, 20, 30)] == [True, True, False], "only the picked stretch"

# --- A handle dragged turns on its own side's stretch only ----------------------------------------------------------
ops.anim.motion_path_select(none="1")
w20 = where(one, 20)
assert ops.anim.motion_path_handle(frame="20", side="OUT", x=str(w20[0] + 0.5), y=str(w20[1] + 0.8),
                                   layer=str(one.id)) == {'FINISHED'}
assert [key(one, f)["stretch_handles"] for f in (10, 20, 30)] == [True, True, True], \
    [key(one, f)["stretch_handles"] for f in (10, 20, 30)]

# --- Free paths: a bone's tip and a connected bone's head have none ---------------------------------------------------
doc = oanim.data.document
doc.auto_key = True
doc.motion_paths = True
doc.path_show_all = True
doc.frame_current = 0
ops.layer.new_bone()
rig = oanim.data.layers.active
assert ops.armature.bone_add(name="arm", head_x="0", head_y="0", tail_x="2", tail_y="0", parent="") == {'FINISHED'}
assert ops.armature.bone_add(name="hand", head_x="2", head_y="0", tail_x="3", tail_y="0", parent="arm") == {'FINISHED'}
assert ops.armature.bone_relations_set(bone="hand", connected="1") == {'FINISHED'}
doc.frame_current = 10
rig.bone_set("arm", angle=0.5)
doc.frame_current = 5
rig.select_bone("arm")
labels = [p["label"] for p in oanim.wm.motion_paths() if p["layer"] == rig.id]
assert labels == ["arm head"], ("a free bone: its head only, no tip", labels)
rig.select_bone("hand")
assert [p["label"] for p in oanim.wm.motion_paths() if p["layer"] == rig.id] == [], "a connected bone: no path at all"
print("test_motion_path_corners: OK")
