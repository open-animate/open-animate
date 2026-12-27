"""Add Key on a motion path's dot leaves every dot where it is: on a dot a control point sits on (the control point becomes
the key), on a path that passes over itself (the dot's own pass is cut, not the nearest one), near the end of an ease
on a closed path, and on an end of the path itself, where the dot rests or where it leaves again and comes back.

Run with:  OpenAnimate --background --python tests/test_motion_path_key_in_place.py
"""

import math

import oanim

ops, layers = oanim.ops, oanim.data.layers
FIN = {"FINISHED"}
LAST = 24


def ball(end, controls, interp, after):
    """A drawing moved from the middle to `end` over the frames, along `controls`, played by `interp` (`after`: set once
    the control points are there, which time a Smooth stretch by its speeds, Custom)."""
    global doc
    assert ops.wm.read_homefile(confirmed="1") == FIN
    doc = oanim.data.document
    doc.auto_key, doc.motion_paths = True, True
    assert ops.wm.tool_motion_path() == FIN
    layer = layers.active
    layer.add_curve([(0.0, 0.0), (0.1, 0.0)])
    layer.key_whole_drawing = False
    doc.frame_current = LAST
    layer.location_x = 1.0
    doc.frame_current = LAST + 1
    doc.frame_current = 0
    at = dict(layer=str(layer.id))
    if not after:
        layer.keyframe_set("position", LAST, interp=interp)
    for i, _ in enumerate(controls):
        assert ops.anim.motion_path_control_add(frame=str(LAST * (i + 1) // (len(controls) + 1)), **at) == FIN
    for i, (x, y) in enumerate(controls):
        assert ops.anim.motion_path_control_move(frame=str(LAST), index=str(i), x=repr(x), y=repr(y), **at) == FIN
    if end != (1.0, 0.0):
        assert ops.anim.motion_path_move(frame=str(LAST), x=repr(end[0]), y=repr(end[1]), **at) == FIN
    if after:
        layer.keyframe_set("position", LAST, interp=interp)
    return layer, at


def dots(layer):
    found = []
    for f in range(LAST + 1):
        doc.frame_current = f
        found.append((layer.location_x, layer.location_y))
    doc.frame_current = 0
    return found


def check(name, end, controls, interp, frame, control=False, after=False, eps=5e-3):
    layer, at = ball(end, controls, interp, after)
    if control:
        assert ops.anim.motion_path_control_add(frame=str(frame), **at) == FIN
    points = len(layer.keyframes("position")[-1]["path_controls"])
    was = dots(layer)
    assert ops.anim.motion_path_key_add(frame=str(frame), type="KEYFRAME", **at) == FIN, (name, interp, frame)
    keys = layer.keyframes("position")
    assert [k["frame"] for k in keys] == [0, frame, LAST], keys
    kept = sum(len(k["path_controls"]) for k in keys)
    assert kept == points - (1 if control else 0), (name, interp, frame, "control points", points, kept)
    off, f = max((math.dist(p, q), f) for f, (p, q) in enumerate(zip(was, dots(layer))))
    assert off < eps, (name, interp, frame, "the dot of frame", f, "moved", off)


# --- On a control point ------------------------------------------------------------------------------------------------------
BENT = [(0.35, 0.3), (0.7, -0.3)]
for interp in ("SMOOTH", "LINEAR", "EASE_IN_OUT", "EASE_OUT"):
    for frame in (6, 12, 17):
        check("bent", (1.0, 0.0), BENT, interp, frame, control=True)

# --- On a path that passes over itself ------------------------------------------------------------------------------------
for name, controls in (("back over itself", [(0.8, 0.0), (0.2, 0.0)]), ("crosses itself", [(0.8, 0.3), (0.5, -0.4)])):
    for interp in ("SMOOTH", "LINEAR", "EASE_IN_OUT"):
        for frame in (4, 7, 10, 14, 18):
            check(name, (1.0, 0.0), controls, interp, frame)
            check(name, (1.0, 0.0), controls, interp, frame, after=True)

# --- On a closed path, up to the last frames of an ease -------------------------------------------------------------------
for interp in ("SMOOTH", "EASE_IN_OUT", "EASE_OUT", "EASE_IN"):
    for frame in (1, 2, 12, 22, 23):
        check("closed", (0.0, 0.0), [(0.5, 0.4), (0.5, -0.4)], interp, frame)

# --- A dot a hair from the end of a long ease ---------------------------------------------------------------------------------
LAST = 60
for interp, frames in (("EASE_IN_OUT", (1, 59)), ("EASE_OUT", (59,)), ("EASE_IN", (1,))):
    for frame in frames:
        check("closed, long", (0.0, 0.0), [(0.5, 0.4), (0.5, -0.4)], interp, frame, eps=2e-3)

# --- A dot on the path's very end ---------------------------------------------------------------------------------------------
# An Elastic passes its key and comes back over it: on 9 it stands right on it, on 20 and 23 next to it. The dots before keep
# their timing, and the ones after still go past the key and back.
LAST = 24
for frame in (9, 20, 23):
    check("elastic", (1.0, 0.2), [], "ELASTIC", frame, eps=1e-3)
check("elastic, bent", (1.0, 0.2), BENT, "ELASTIC", 9, eps=0.02)


def timed(name, points, frame):
    """A straight path timed through `points`, then a stretch after it: a key on `frame` leaves both as they are."""
    layer, at = ball((1.0, 0.2), [], "LINEAR", False)
    doc.frame_current = LAST + 8
    layer.location_x, layer.location_y = 1.4, 0.9
    doc.frame_current = 0
    for x, y in points:
        assert ops.anim.timing_point_add(frame="1", x=str(x), y=str(y), layer=at["layer"]) == FIN
    was = dots(layer)
    doc.frame_current = LAST + 4
    beyond = (layer.location_x, layer.location_y)
    assert ops.anim.motion_path_key_add(frame=str(frame), type="KEYFRAME", **at) == FIN
    off, f = max((math.dist(p, q), f) for f, (p, q) in enumerate(zip(was, dots(layer))))
    assert off < 2e-3, (name, frame, "the dot of frame", f, "moved", off)
    doc.frame_current = LAST + 4
    assert math.dist(beyond, (layer.location_x, layer.location_y)) < 1e-5, (name, frame, "the stretch after it")


timed("back over the start", [(0.25, -0.2), (0.5, 0.0), (0.75, 0.5)], 12)
timed("out and back to the start", [(0.25, 0.3), (0.5, 0.0), (0.75, 0.5)], 12)
timed("back off the end", [(0.25, 0.5), (0.5, 1.0), (0.75, 0.7)], 12)
timed("past the end and back", [(0.25, 0.5), (0.5, 1.0), (0.75, 1.2)], 12)

# --- A dot that has arrived and rests there --------------------------------------------------------------------------------
# A knob's action carries the bone, the knob there by frame 5; On Path with a key on 13, the bone stands still from 5 to 13.
for frame, how in ((8, "add"), (12, "add"), (8, "I")):
    assert ops.wm.read_homefile(confirmed="1") == FIN
    doc = oanim.data.document
    doc.auto_key, doc.motion_paths = True, True
    doc.auto_freeze_keys = False  # else a key on 5 ends the move there, and nothing rests inside a stretch
    assert ops.wm.tool_motion_path() == FIN
    ops.layer.new_bone()
    rig = layers.active
    ops.armature.bone_add(name="Ear", head_x="1", head_y="0", tail_x="1.5", tail_y="0", parent="")
    ops.armature.select_none()
    ops.armature.bone_add(name="Knob", head_x="3", head_y="2", tail_x="3.3", tail_y="2", parent="")
    ops.armature.select_none()
    rig.select_bone("Knob")
    assert ops.armature.bone_convert(type="CONTROLLER_2D") == FIN
    assert ops.armature.controller_action_new(side="RIGHT") == FIN
    doc.frame_current = 24
    rig.bone_set("Ear", position=(1.0, 1.0))
    doc.frame_current = 25
    assert ops.anim.action_set(name="", layer=str(rig.id)) == FIN
    doc.frame_current = 5
    rig.bone_set("Knob", knob=(24.0, 0.0))
    doc.frame_current = 20
    rig.bone_set("Ear", position=(0.3, 0.0))
    doc.frame_current = 0
    rig.keyframe_set('bones["Ear"].position', 20, interp="STEP")
    ops.armature.select_none()
    rig.select_bone("Ear")
    at = dict(layer=str(rig.id), bone="Ear", head="1")
    assert ops.anim.motion_path_on_path(on="1", **at) == FIN
    assert ops.anim.motion_path_key_add(frame="13", type="KEYFRAME", **at) == FIN

    def heads():
        found = []
        for f in range(21):
            doc.frame_current = f
            found.append(tuple(next(b["head"] for b in rig.bones if b["name"] == "Ear")))
        return found

    was = heads()
    assert math.dist(was[5], was[13]) < 1e-3 < math.dist(was[0], was[5]), was
    doc.frame_current = frame
    if how == "add":
        assert ops.anim.motion_path_key_add(frame=str(frame), type="KEYFRAME", **at) == FIN
    else:
        assert ops.anim.keyframe_insert() == FIN
    assert frame in [k["frame"] for k in rig.keyframes('bones["Ear"].position')]
    off, f = max((math.dist(p, q), f) for f, (p, q) in enumerate(zip(was, heads())))
    assert off < 2e-3, ("resting", how, frame, "the dot of frame", f, "moved", off)

print("key in place: ok")
