"""Straighten Stretches.

The stretches picked and those between two selected keys made straight lines from key to key: their control points go
and Use Handles turns off (the keys' handles kept for when it's on again), their timing kept; with even=1 also an even
speed (Linear), stepped ones staying stepped. One selected key alone does nothing; nothing bent there changes nothing.
all=1 (the timeline's menu) reaches every path, shown or not.

Run with:  OpenAnimate --background --python tests/test_motion_path_straighten.py
"""

import math

import oanim

doc = oanim.data.document
ops = oanim.ops
doc.auto_freeze_keys = False


def key(layer, frame):
    return next(k for k in layer.keyframes("position") if k["frame"] == frame)


def where(layer, frame):
    doc.frame_current = frame
    return (layer.location_x, layer.location_y)


def on_line(p, a, b, eps=1e-4):
    dx, dy = b[0] - a[0], b[1] - a[1]
    return abs((p[0] - a[0]) * dy - (p[1] - a[1]) * dx) / max(math.hypot(dx, dy), 1e-9) < eps


def flags(layer):
    return [key(layer, f)["stretch_handles"] for f in (10, 20, 30)]


def scene():
    """Keys on 0, 10, 20, 30; every stretch with handles; a control point in 10-20, which eases."""
    ops.wm.read_homefile()
    d = oanim.data.document
    d.auto_freeze_keys = False
    d.auto_key = True
    ops.layer.new()
    lay = oanim.data.layers.active
    lay.key_whole_drawing = False
    lay.add_curve([(0.0, 0.0), (0.5, 0.0)])
    for frame, (x, y) in ((0, (0.0, 0.0)), (10, (3.0, 0.0)), (20, (6.0, 3.0)), (30, (9.0, 3.0))):
        d.frame_current = frame
        lay.location_x, lay.location_y = x, y
    for f in (10, 20, 30):
        lay.keyframe_set("position", f, stretch_handles=True)
    lay.keyframe_set("position", 20, interp="EASE_IN_OUT")
    d.motion_paths = True
    assert ops.wm.tool_motion_path() == {'FINISHED'}
    assert ops.anim.motion_path_control_add(frame="15", layer=str(lay.id)) == {'FINISHED'}
    assert key(lay, 20).get("path_controls"), key(lay, 20)
    ops.anim.motion_path_select(none="1")
    ops.anim.keys_deselect_all()
    return d, lay


def pick_keys(lay, *frames):
    ops.anim.motion_path_select(none="1")
    ops.anim.keys_deselect_all()
    for i, f in enumerate(frames):
        assert ops.anim.motion_path_select(frame=str(f), layer=str(lay.id), extend="1" if i else "0") == {'FINISHED'}


# --- The stretch between two selected keys: straight, its control points gone, its timing and handles kept ----------
doc, lay = scene()
pl = {f: where(lay, f) for f in (0, 10, 20, 30)}
assert any(not on_line(where(lay, f), pl[10], pl[20], 1e-3) for f in (12, 15, 18)), "10-20 bends first"
before = key(lay, 20)
pick_keys(lay, 10, 20)
assert ops.anim.motion_path_straighten() == {'FINISHED'}
k = key(lay, 20)
assert flags(lay) == [True, False, True], ("only the stretch between them", flags(lay))
assert not k.get("path_controls"), ("its control points go", k)
assert k["interp"] == "EASE_IN_OUT", ("its timing kept", k)
assert all(on_line(where(lay, f), pl[10], pl[20]) for f in range(10, 21)), "10-20 straight"
# Again: nothing bent there, nothing done
assert ops.anim.motion_path_straighten() == {'CANCELLED'}
# The key's handles kept, for Use Handles on again
lay.keyframe_set("position", 20, stretch_handles=True)
assert key(lay, 20)["path_in"] == before["path_in"], ("the key's handles kept", key(lay, 20), before)
lay.keyframe_set("position", 20, stretch_handles=False)
# Undone: as it was
ops.ed.undo()
assert flags(lay) == [True, True, True] and key(lay, 20).get("path_controls"), key(lay, 20)

# --- One key alone does nothing ------------------------------------------------------------------------------------
pick_keys(lay, 20)
assert ops.anim.motion_path_straighten() == {'CANCELLED'}
assert flags(lay) == [True, True, True]

# --- Even speed: Linear, a stepped stretch stays stepped -------------------------------------------------------------
lay.keyframe_set("position", 30, interp="STEP")
pick_keys(lay, 10, 20, 30)
assert ops.anim.motion_path_straighten(even="1") == {'FINISHED'}
assert flags(lay) == [True, False, False], flags(lay)
assert key(lay, 20)["interp"] == "LINEAR" and key(lay, 30)["interp"] == "STEP", (key(lay, 20), key(lay, 30))
steps = [math.dist(where(lay, f), where(lay, f + 1)) for f in range(10, 20)]
assert max(steps) - min(steps) < 1e-4, ("an even speed", steps)
# Even again: straight and even already
assert ops.anim.motion_path_straighten(even="1") == {'CANCELLED'}
# Even on a straight stretch that eases: only the timing changes
lay.keyframe_set("position", 20, interp="EASE_IN")
assert ops.anim.motion_path_straighten() == {'CANCELLED'}, "straight already"
assert ops.anim.motion_path_straighten(even="1") == {'FINISHED'}
assert key(lay, 20)["interp"] == "LINEAR"

# --- A picked stretch, the keys around it not selected -------------------------------------------------------------
doc, lay = scene()
for l in oanim.data.layers:
    l.selected = l.id == lay.id
oanim.data.layers.active = lay
for fold in ("layer:", "props:"):
    oanim.wm.set_ui_open("Timeline/" + fold + str(lay.id), True)
rows = oanim.wm.timeline_row_details(as_shown=True)
row = [i for i, r in enumerate(rows) if r["stretch_pickable"]][0]
assert oanim.wm.timeline_row_alt_click(row, 25)
assert ops.anim.motion_path_straighten() == {'FINISHED'}
assert flags(lay) == [True, True, False], ("only the picked stretch", flags(lay))
assert key(lay, 20).get("path_controls"), "the other stretch keeps its control points"

# --- all=1: a path not shown (the timeline's), the paths shown left alone without it -----------------------------
doc, lay = scene()
pick_keys(lay, 20, 30)
ops.layer.new()
other = oanim.data.layers.active
for l in oanim.data.layers:
    l.selected = l.id == other.id
assert ops.anim.motion_path_straighten() == {'CANCELLED'}, "its path no longer shown"
assert flags(lay) == [True, True, True]
assert ops.anim.motion_path_straighten(all="1") == {'FINISHED'}
assert flags(lay) == [True, True, False], flags(lay)

print("test_motion_path_straighten: OK")
