"""Add Key on a motion path's dot, and Paste Path, where only a knob's action moves the target (no keys of its own on the
main timeline): the setup key made first holds its own setup, not what the action adds on the frame shown, so nothing
moves on any frame, whichever frame is shown.

Run with:  OpenAnimate --background --python tests/test_path_key_add_under_actions.py
"""

import math

import oanim

ops, layers = oanim.ops, oanim.data.layers
FIN = {"FINISHED"}
FRAMES = range(0, 25)


def by_id(i):
    return next(l for l in layers.all() if l.id == i)


def go(frame):
    doc.frame_current = frame


def build():
    """A square and an arm in a bone layer, both moved by a knob's action alone: out by frame 6, back by frame 18."""
    global doc, rig, square
    assert ops.wm.read_homefile(confirmed="1") == FIN
    doc = oanim.data.document
    doc.auto_key = True
    doc.motion_paths = True
    doc.path_show_all = True
    ops.layer.new_bone()
    rig = layers.active.id
    ops.armature.bone_add(name="Arm", head_x="0", head_y="0", tail_x="0", tail_y="0.5", parent="")
    ops.armature.select_none()
    ops.armature.bone_add(name="Knob", head_x="3", head_y="2", tail_x="3.3", tail_y="2", parent="")
    ops.layer.new()
    layer = layers.active
    layer.add_curve([(0.0, 0.0), (0.5, 0.0), (0.5, 0.5), (0.0, 0.5)], closed=True, fill=True)
    layer.key_whole_drawing = False
    square = layer.id
    if layer.parent is None:
        assert ops.layer.move_to_group(group=str(rig)) == FIN
    layers.active = by_id(rig)
    ops.armature.select_none()
    by_id(rig).select_bone("Knob")
    assert ops.armature.bone_convert(type="CONTROLLER_2D") == FIN
    assert ops.armature.controller_action_new(side="RIGHT") == FIN
    go(24)
    by_id(square).location_x = 0.8
    by_id(square).set_point(1, (0.5, 1.0))
    by_id(rig).bone_set("Arm", angle=by_id(rig).bone_pose("Arm")[2] + 0.9)
    go(25)
    assert ops.anim.action_set(name="") == FIN
    go(0)
    for frame, knob in ((6, 24.0), (18, 0.0)):
        go(frame)
        by_id(rig).bone_set("Knob", knob=(knob, 0.0))
    go(0)
    assert ops.wm.tool_motion_path() == FIN


def shown():
    """Where everything is, on every frame."""
    found = []
    for f in FRAMES:
        go(f)
        layer = by_id(square)
        arm = by_id(rig).bone_pose("Arm")
        found.append([layer.location_x, layer.location_y, *arm[:4]] + [v for p in layer.shown()[0] for v in p[:2]])
    return found


def off(a, b):
    return max((max(abs(x - y) for x, y in zip(p, q)), f) for f, (p, q) in enumerate(zip(a, b)))


def target(kind):
    layer = by_id(rig if kind == "tip" else square)
    layers.active = layer
    at = dict(layer=str(layer.id))
    if kind == "tip":
        at["bone"] = "Arm"
    if kind == "point":
        at["point"] = str(layer.point_ids[1])
    return layer, at, {"layer": "position", "point": "points[1].pos", "tip": 'bones["Arm"].angle'}[kind]


# --- Add Key ------------------------------------------------------------------------------------------------------------
for kind in ("layer", "point", "tip"):
    for frame_shown, frame in ((12, 12), (12, 4), (0, 12), (6, 20)):
        build()
        was = shown()
        assert off(was, [was[0]] * len(was))[0] > 0.3, "the knob moves them"
        layer, at, path = target(kind)
        go(frame_shown)
        assert ops.anim.motion_path_key_add(frame=str(frame), type="KEYFRAME", **at) == FIN, (kind, frame)
        assert off(was, shown())[0] < 1e-3, (kind, "shown", frame_shown, "key on", frame, "moved", off(was, shown()))
        assert [k["frame"] for k in layer.keyframes(path)] == [0, frame], (kind, "the setup's key too")

# --- An edit not keyed yet: on the key, never in the setup's key too (frame 0 takes it into the setup: it would count twice) --
for kind, by in (("point", "script"), ("tip", "script"), ("point", "operator"), ("tip", "operator")):
    build()
    layer, at, path = target(kind)
    doc.auto_key = False
    go(12)
    if by == "operator":
        # (Its undo step has recorded the edit already.)
        was = layer.shown()[0][1][:2] if kind == "point" else layer.bone_pose("Arm")[:4]
        if kind == "point":
            layer.select_points(range(len(layer.points)), False)
            layer.select_points([1])
            assert ops.mesh.translate(move_x="0.3", move_y="0") == FIN
        else:
            ops.armature.select_none()
            layer.select_bone("Arm")
            assert ops.armature.rotate(angle="17", posing="1") == FIN
        assert math.dist(was, layer.shown()[0][1][:2] if kind == "point" else layer.bone_pose("Arm")[:4]) > 0.05
    elif kind == "point":
        x, y = layer.shown()[0][1][:2]
        layer.set_point(1, (x + 0.3, y))
    else:
        layer.bone_set("Arm", angle=layer.bone_pose("Arm")[2] + 0.3)
    edited = layer.shown()[0][1][:2] if kind == "point" else layer.bone_pose("Arm")[:4]
    assert ops.anim.motion_path_key_add(frame="12", type="KEYFRAME", **at) == FIN
    zero = layer.keyframes(path)[0]
    assert zero["frame"] == 0 and zero["value"] in (0.0, (0.0, 0.0)), (kind, "the setup's key holds no change", zero)
    go(0)
    go(12)
    now = layer.shown()[0][1][:2] if kind == "point" else layer.bone_pose("Arm")[:4]
    assert math.dist(now, edited) < 1e-3, (kind, "the edit once, as it was put", edited, now)

# --- Paste Path -------------------------------------------------------------------------------------------------------------
for how in ("WHOLE", "TIMING"):
    for frame_shown in (0, 12):
        build()
        ops.layer.new()
        other = layers.active
        other.add_curve([(0.0, 0.0), (0.1, 0.0)])
        other.key_whole_drawing = False
        if other.parent is not None:
            assert ops.layer.move_to_group(group="0") == FIN
        for f, x in ((8, 0.6), (16, 0.0)):
            go(f)
            other.location_x = x
        go(0)
        was = shown()
        assert ops.anim.motion_path_copy(layer=str(other.id)) == FIN
        layer, at, path = target("layer")
        go(frame_shown)
        assert ops.anim.motion_path_paste(how=how, **at) == FIN
        assert [k["frame"] for k in layer.keyframes(path)] == [0, 8, 16], layer.keyframes(path)
        now = shown()
        still = (0, 16, 20, 24) if how == "WHOLE" else FRAMES
        for f in still:
            assert abs(now[f][0] - was[f][0]) < 1e-3, (how, "shown", frame_shown, "frame", f, was[f][0], now[f][0])
        if how == "WHOLE":
            assert abs(now[8][0] - was[8][0] - 0.6) < 1e-3, ("the copied move, on the action's", was[8][0], now[8][0])

print("path key add under actions: ok")
