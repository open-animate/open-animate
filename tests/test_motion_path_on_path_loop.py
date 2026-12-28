"""A bone head's path whose last key is a Cycle can't be put On Path where an action moves the bone too: On Path, the
On Path button and every edit that would put it there first are refused, nothing changing. A Cycle before the last key
plays only as far as the next one: On Path keeps it as it shows. On Path already, the last key can't be made a Cycle.
With no action moving the bone a looping path is edited as any. Where the last key of a path On Path is deleted or moved away, so
that a Cycle is last, that key is made Smooth, and the status bar says so.

Run with:  OpenAnimate --background --python tests/test_motion_path_on_path_loop.py
"""

import math

import oanim

ops, layers = oanim.ops, oanim.data.layers
FIN, NO = {"FINISHED"}, {"CANCELLED"}
FRAMES = range(25)
POSITION = 'bones["Ear"].position'


def go(frame):
    doc.frame_current = frame


def head():
    return tuple(next(b["head"] for b in rig.bones if b["name"] == "Ear"))


def ears():
    """Where the ear's head is on every frame."""
    found = []
    for f in FRAMES:
        go(f)
        found.append(head())
    go(0)
    return found


def off(a, b):
    return max(math.dist(p, q) for p, q in zip(a, b))


def keys():
    return [(k["frame"], k["interp"], *(round(v, 5) for v in k["value"])) for k in rig.keyframes(POSITION)]


def interp(frame, mode):
    ops.anim.keys_select_all(action="DESELECT")
    assert ops.anim.keys_select(layers=str(rig.id), frame_start=str(frame), frame_end=str(frame)) == FIN
    return ops.anim.keys_interpolation_set(interp=mode)


def on_path():
    ops.armature.select_none()
    rig.select_bone("Ear")
    return next(p["on_path"] for p in oanim.wm.motion_paths() if p["layer"] == rig.id and p["head"])


def build(cycle, frames=((4, 0.2, 0.1), (8, 0.4, 0.0)), knob=((6, 24.0), (18, 0.0)), action=True):
    """An ear with keys of its own on `frames`, the one on `cycle` a Cycle, that a knob's action moves."""
    global doc, rig, EAR
    assert ops.wm.read_homefile(confirmed="1") == FIN
    doc = oanim.data.document
    doc.auto_key, doc.auto_freeze_keys, doc.motion_paths = True, False, True
    ops.layer.new_bone()
    rig = layers.active
    for name, x, y in (("Ear", 1.0, 0.0), ("Knob", 3.0, 2.0)):
        ops.armature.select_none()
        ops.armature.bone_add(name=name, head_x=str(x), head_y=str(y), tail_x=str(x + 0.5), tail_y=str(y), parent="")
    ops.armature.select_none()
    if action:
        rig.select_bone("Knob")
        assert ops.armature.bone_convert(type="CONTROLLER_2D") == FIN
        assert ops.armature.controller_action_new(side="RIGHT") == FIN
        go(24)
        rig.bone_set("Ear", position=(0.0, 1.0))
        go(25)
        assert ops.anim.action_set(name="", layer=str(rig.id)) == FIN
        for frame, at in knob:
            go(frame)
            rig.bone_set("Knob", knob=(at, 0.0))
    for frame, x, y in frames:
        go(frame)
        rig.bone_set("Ear", position=(x, y))
    go(0)
    if cycle is not None:
        assert interp(cycle, "CYCLE") == FIN
    assert ops.wm.tool_motion_path() == FIN
    EAR = dict(layer=str(rig.id), bone="Ear", head="1")
    ops.armature.select_none()
    rig.select_bone("Ear")


def edits():
    x, y = head()
    near = f"{x},{y};{x + 0.05},{y}"
    return {
        "on path": lambda: ops.anim.motion_path_on_path(on="1", **EAR),
        "its button": lambda: ops.anim.motion_path_on_path(**EAR),
        "a key moved": lambda: ops.anim.motion_path_move(frame="4", x=str(x), y=str(y + 0.3), **EAR),
        "add key": lambda: ops.anim.motion_path_key_add(frame="6", **EAR),
        "breakdown": lambda: ops.anim.motion_path_breakdown(frame="6", factor="0.3", **EAR),
        "control point": lambda: ops.anim.motion_path_control_add(frame="6", **EAR),
        "handle": lambda: ops.anim.motion_path_handle(frame="4", side="OUT", x=str(x), y=str(y), **EAR),
        "slide": lambda: ops.anim.motion_path_slide(frame="6", x=str(x), y=str(y), **EAR),
        "smooth arc": lambda: ops.anim.motion_path_smooth_arc(**EAR),
        "brush": lambda: ops.anim.motion_path_stroke(brush="GRAB", points=near, radius="1", **EAR),
        "keys moved": lambda: ops.anim.motion_path_keys_transform(kind="G", x="0.2", y="0.1"),
    }


# The last key loops: all refused, the loop playing on as it did.
build(8)
was, had = ears(), keys()
assert had[-1][:2] == (8, "CYCLE") and math.dist(was[9], was[13]) > 0.1
ops.anim.keys_select(layers=str(rig.id), frame_start="4", frame_end="4")
for label, act in edits().items():
    steps = oanim.wm.undo_frames()
    assert act() == NO, label
    assert oanim.wm.undo_frames() == steps, (label, "an undo step")
    assert keys() == had, (label, keys())
    assert on_path() is False, label
assert off(ears(), was) < 1e-5

# Turned off by hand, a refusal leaves it so: an edit then goes to its own keys, the loop with it.
assert ops.anim.motion_path_on_path(on="0", **EAR) == FIN
assert ops.anim.motion_path_on_path(on="1", **EAR) == NO
assert ops.anim.motion_path_move(frame="4", x="0.5", y="0.5", **EAR) == FIN
assert on_path() is False and keys()[-1][:2] == (8, "CYCLE"), keys()

# So does On Path with nothing yet to put on it (no key on the knob): it stays off once there is.
build(None, frames=(), knob=())
assert ops.anim.motion_path_on_path(on="0", **EAR) == FIN
assert ops.anim.motion_path_on_path(on="1", **EAR) == NO
for frame, at in ((6, 24.0), (18, 0.0)):
    go(frame)
    rig.bone_set("Knob", knob=(at, 0.0))
go(0)
assert ops.anim.motion_path_move(frame="10", x="0.5", y="0.5", **EAR) == FIN
assert on_path() is False, "Follow Action kept"

# A Cycle before the last key plays up to the next: On Path shows the same.
build(8, frames=((4, 0.2, 0.1), (8, 0.4, 0.0), (20, 0.6, 0.2)))
was = ears()
assert ops.anim.motion_path_on_path(on="1", **EAR) == FIN and on_path() is True
assert off(ears(), was) < 0.03, off(ears(), was)

# On Path, the last key stays as it is; one before it can loop the path as it shows.
build(None, frames=((4, 0.2, 0.1), (8, 0.4, 0.0), (20, 0.6, 0.2)))
assert ops.anim.motion_path_on_path(on="1", **EAR) == FIN
was, had = ears(), keys()
assert interp(20, "CYCLE") == NO and keys() == had and off(ears(), was) < 1e-6
assert interp(8, "CYCLE") == FIN
now = ears()
assert max(math.dist(now[f], now[f - 8]) for f in range(9, 16)) < 1e-4
assert max(math.dist(now[f], was[f]) for f in range(20, 25)) < 1e-4

# Its last key deleted, that Cycle is last: Smooth now, the path's places as they were, going on without a jump, and told so. One undo step.
had = keys()
ops.anim.keys_select_all(action="DESELECT")
assert ops.anim.keys_select(layers=str(rig.id), frame_start="20", frame_end="20") == FIN
assert ops.anim.keys_delete() == FIN
assert [k[:2] for k in keys()][-1] == (8, "SMOOTH") and on_path() is True, keys()
said = oanim.wm.banner_report()[3]
assert "Ear" in said and "Smooth now" in said, said
last = ears()
assert max(math.dist(last[i], now[i]) for i in (0, 4)) < 1e-4 and math.dist(last[8], (.4, 0)) < 1e-4, last
assert max(math.dist(p, q) for p, q in zip(last[8:], last[9:])) < 0.3, last
assert oanim.wm.undo_history()[0][-2:] == ["Delete Keys", "Deselect All Bones"], "(the second by on_path)"
assert ops.ed.undo() == FIN and ops.ed.undo() == FIN
assert keys() == had and off(ears(), now) < 1e-4

# With no action a looping path is edited as before.
build(8, action=False)
assert ops.anim.motion_path_move(frame="4", x="0.5", y="0.5", **EAR) == FIN
assert keys()[-1][:2] == (8, "CYCLE")

print("motion path on path loop: ok")
