"""Paste Path and Paste Timing Only onto a bone whose path is On Path, where a knob's action still moves it past its last
key: a key pasted there goes where the bone shows, and past the last key pasted the action moves it on from there.

Run with:  OpenAnimate --background --python tests/test_motion_path_paste_on_path.py
"""

import math

import oanim

ops, layers = oanim.ops, oanim.data.layers
FIN = {"FINISHED"}
FRAMES = range(25)


def go(frame):
    doc.frame_current = frame


def ears():
    """Where the ear's head is on every frame."""
    found = []
    for f in FRAMES:
        go(f)
        found.append(tuple(next(b["head"] for b in rig.bones if b["name"] == "Ear")))
    go(0)
    return found


def build(on, frames):
    """An ear a knob's action carries (there on 6, back on 18) with a key of its own on 8, and another bone keyed on
    `frames`."""
    global doc, rig, EAR, OTHER
    assert ops.wm.read_homefile(confirmed="1") == FIN
    doc = oanim.data.document
    doc.auto_key, doc.auto_freeze_keys, doc.motion_paths = True, False, True
    ops.layer.new_bone()
    rig = layers.active
    for name, x, y in (("Ear", 1.0, 0.0), ("Other", 1.0, -1.0), ("Knob", 3.0, 2.0)):
        ops.armature.select_none()
        ops.armature.bone_add(name=name, head_x=str(x), head_y=str(y), tail_x=str(x + 0.5), tail_y=str(y), parent="")
    ops.armature.select_none()
    rig.select_bone("Knob")
    assert ops.armature.bone_convert(type="CONTROLLER_2D") == FIN
    assert ops.armature.controller_action_new(side="RIGHT") == FIN
    go(24)
    rig.bone_set("Ear", position=(0.0, 1.0))
    go(25)
    assert ops.anim.action_set(name="", layer=str(rig.id)) == FIN
    for frame, knob in ((6, 24.0), (18, 0.0)):
        go(frame)
        rig.bone_set("Knob", knob=(knob, 0.0))
    go(8)
    rig.bone_set("Ear", position=(0.4, 0.0))
    for i, frame in enumerate(frames):
        go(frame)
        rig.bone_set("Other", position=(0.3 + 0.5 * i, -1.0 + 0.2 * i))
    go(0)
    assert ops.wm.tool_motion_path() == FIN
    EAR, OTHER = (dict(layer=str(rig.id), bone=b, head="1") for b in ("Ear", "Other"))
    if on:
        ops.armature.select_none()
        rig.select_bone("Ear")
        assert ops.anim.motion_path_on_path(on="1", **EAR) == FIN


def near(a, b, *what):
    assert math.dist(a, b) < 2e-3, (*what, a, b)


def goes_on(was, now, last, *what):
    """Past key `last` the action alone moves the ear, as it did."""
    for f in range(last, 25):
        near([p - q for p, q in zip(now[f], now[last])], [p - q for p, q in zip(was[f], was[last])], *what, f)


for on in (False, True):
    # Timing Only: a key in place on each copied frame, the one past the path's end too.
    build(on, (5, 14))
    was = ears()
    assert ops.anim.motion_path_copy(**OTHER) == FIN
    assert ops.anim.motion_path_paste(how="TIMING", **EAR) == FIN
    assert [k["frame"] for k in rig.keyframes('bones["Ear"].position')] == [0, 5, 8, 14]
    now = ears()
    for f in (5, 8, 14):
        near(now[f], was[f], "timing", on, f)
    goes_on(was, now, 14, "timing, past the end", on)

    # The whole path, ending past the old one.
    build(on, (5, 14))
    was = ears()
    assert ops.anim.motion_path_copy(**OTHER) == FIN
    assert ops.anim.motion_path_paste(how="WHOLE", **EAR) == FIN
    now = ears()
    goes_on(was, now, 14, "whole, past the end", on)
    if on:
        near(now[14], (was[0][0] - 0.2, was[0][1] + 0.2), "whole: where the copied line ends")

    # Two of its keys, both past the path's end: the line starts where the ear shows.
    build(on, (5, 12, 16))
    was = ears()
    assert ops.anim.keys_select(layers=str(rig.id), frame_start="12", frame_end="16") == FIN
    assert ops.anim.motion_path_copy(**OTHER) == FIN
    assert ops.anim.motion_path_paste(how="WHOLE", **EAR) == FIN
    assert [k["frame"] for k in rig.keyframes('bones["Ear"].position')] == [0, 8, 12, 16]
    now = ears()
    near(now[12], was[12], "two keys: the first is where it showed", on)
    goes_on(was, now, 16, "two keys, past the end", on)

print("motion path paste on path: ok")
