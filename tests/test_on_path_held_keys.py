"""A path put On Path (switched on, or by the first drag of a key along it), and back to Follow Action, stays where it was
where the bone's own keys hold still while an action goes on moving it: Step keys, a hold, keys on 2s and 3s. No key is
added; a held key nothing moves under stays one.

Run with:  OpenAnimate --background --python tests/test_on_path_held_keys.py
"""

import math

import oanim

ops, layers, wm = oanim.ops, oanim.data.layers, oanim.wm
FIN = {"FINISHED"}
EAR = 'bones["Ear"].position'
FRAMES = range(0, 31)


def build(own, how, action=(1.0, 1.0), knob=((6, 24.0), (18, 0.0)), freeze=True):
    """An ear with position keys `own`, played as `how` says, and a knob whose action carries it out and back."""
    global doc, rig, at
    assert ops.wm.read_homefile(confirmed="1") == FIN
    doc = oanim.data.document
    doc.auto_key, doc.motion_paths, doc.path_show_all = True, True, True
    doc.auto_freeze_keys = freeze
    ops.layer.new_bone()
    rig = layers.active
    ops.armature.bone_add(name="Knob", head_x="3", head_y="2", tail_x="3.3", tail_y="2", parent="")
    ops.armature.select_none()
    ops.armature.bone_add(name="Ear", head_x="1", head_y="0", tail_x="1.5", tail_y="0", parent="")
    ops.armature.select_none()
    rig.select_bone("Knob")
    assert ops.armature.bone_convert(type="CONTROLLER_2D") == FIN
    assert ops.armature.controller_action_new(side="RIGHT") == FIN
    go(24)
    rig.bone_set("Ear", position=action)
    go(25)
    assert ops.anim.action_set(name="") == FIN
    go(0)
    for frame, turn in knob:
        go(frame)
        rig.bone_set("Knob", knob=(turn, 0.0))
    for frame, place in own:
        go(frame)
        rig.bone_set("Ear", position=place)
    go(0)
    for frame, _ in own:
        rig.keyframe_set(EAR, frame, **how)
    ops.armature.select_none()
    rig.select_bone("Ear")
    assert ops.wm.tool_motion_path() == FIN
    at = dict(layer=str(rig.id), bone="Ear", head="1")


def go(frame):
    doc.frame_current = frame


def shown():
    found = []
    for f in FRAMES:
        go(f)
        found.append(tuple(rig.bone_pose("Ear")[:2]))
    go(0)
    return found


def off(a, b):
    return max((math.dist(p, q), f) for f, (p, q) in enumerate(zip(a, b)))


def frames():
    return [k["frame"] for k in rig.keyframes(EAR)]


OWN = ((8, (1.4, 0.0)), (16, (0.5, 0.0)))
TWICE = ((6, 24.0), (12, 2.0), (18, 20.0), (26, 0.0))
HELD = (
    dict(interp="STEP"),
    dict(interp="SMOOTH", hold=3),
    dict(interp="LINEAR", interval=2),
    dict(interp="SMOOTH", interval=3),
    dict(interp="LINEAR", hold=2, interval=3),
)

# --- Held keys under an action that goes on --------------------------------------------------------------------------------
for knob in (((6, 24.0), (18, 0.0)), TWICE):
    for how in HELD:
        build(OWN, how, knob=knob)
        was, keyed = shown(), frames()
        assert ops.anim.motion_path_on_path(on="1", **at) == FIN
        on = shown()
        assert off(was, on)[0] < 0.02, (how, "On Path moved it on frame", off(was, on))
        assert frames() == keyed, (how, "no key added", frames())
        go(16)
        assert ops.anim.motion_path_on_path(on="0", **at) == FIN
        assert off(on, shown())[0] < 0.02, (how, "Follow Action moved it on frame", off(on, shown()))
        assert frames() == keyed, (how, "no key added", frames())

# --- By the first drag of a key: the other key's side stays ------------------------------------------------------------------
for how in HELD:
    build(OWN, how)
    was = shown()
    go(16)
    x, y = was[16]
    assert ops.anim.motion_path_move(frame="16", x=repr(x + 0.001), y=repr(y), **at) == FIN
    assert wm.motion_paths()[0]["on_path"]
    now = shown()
    assert off(was[:17], now[:17])[0] < 0.02, (how, "dragged a hair, it moved on frame", off(was[:17], now[:17]))

# --- A small sway under a long step: kept, not lost in the jump -----------------------------------------------------------------
build(((8, (5.0, 0.0)), (16, (-4.0, 0.0))), dict(interp="STEP"), action=(0.05, 0.03))
was = shown()
assert ops.anim.motion_path_on_path(on="1", **at) == FIN
assert off(was, shown())[0] < 2e-3, ("the sway", off(was, shown()))
# (Going up and down several times under one step.)
build(((12, (-8.0, 0.0)), (24, (1.5, 0.0))), dict(interp="STEP"), action=(1.0, 0.06),
      knob=((2, 24.0), (4, 0.0), (6, 24.0), (8, 0.0), (10, 24.0), (14, 0.0)), freeze=False)
was = shown()
assert ops.anim.motion_path_on_path(on="1", **at) == FIN
assert off(was, shown())[0] < 0.01, ("the sways", off(was, shown()))

# --- Held where nothing moves it: the keys stay as they are ------------------------------------------------------------------------
STILL = ((20, (1.4, 0.0)), (30, (0.5, 0.0)))
build(STILL, dict(interp="STEP"))
assert ops.anim.motion_path_on_path(on="1", **at) == FIN
assert rig.keyframes(EAR)[-1]["interp"] == "STEP", "a Step nothing moves under stays one"
build(STILL, dict(interp="SMOOTH", hold=3, interval=2))
assert ops.anim.motion_path_on_path(on="1", **at) == FIN
key = next(k for k in rig.keyframes(EAR) if k["frame"] == 20)
assert (key["hold"], key["interval"]) == (3, 2), ("its hold and 2s stay", key["hold"], key["interval"])

print("on path held keys: ok")
