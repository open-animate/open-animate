"""What is set for new keys (a Hold, an interval) is for the next keys made: poses made already play as they did,
from an action bone, a fix and in an action opened. And a driver keeps a deform's Strength, a point's width and the like in
their range; a live copy of what can't be one is refused. New keys can't be set to Cycle, which is for the last key of a channel.

Run with:  OpenAnimate --background --python tests/test_new_key_settings_stay_new.py
"""

import math

import oanim

ops, layers, doc = oanim.ops, oanim.data.layers, oanim.data.document
FIN, NO = {"FINISHED"}, {"CANCELLED"}
SETTINGS = ({"hold": "3"}, {"interval": "4"})


def go(frame):
    doc.frame_current = frame


def rig():
    return next(layer for layer in layers.all() if layer.name == "rig")


def angle(name):
    return next(b["angle"] for b in rig().bones if b["name"] == name)


def played(frames=(0, 1, 2, 4, 6, 8, 12, 16)):
    out = []
    for frame in frames:
        go(frame)
        out.append(angle("arm"))
    go(0)
    return out


def new_keys(**settings):
    ops.anim.keys_deselect_all()
    assert ops.anim.keys_interpolation_set(**settings) == FIN


def plain():
    new_keys(interp="SMOOTH", hold="0", interval="1")


def scene(action_bone):
    plain()
    ops.wm.read_homefile(confirmed="1")
    go(0)
    doc.auto_key = True
    doc.auto_freeze_keys = False
    ops.layer.new_bone()
    layers.active.name = "rig"
    for name, x in (("arm", 0), ("dial", 3)):
        assert ops.armature.bone_add(name=name, head_x=str(x), head_y="0", tail_x=str(x + 1), tail_y="0") == FIN
        ops.armature.select_none()
    rig().select_bone("dial")
    name = "dial" if action_bone else "wave"
    assert ops.anim.action_new(name=name, action_bone="1" if action_bone else "0") == FIN
    for frame, turn in ((8, 0.5), (16, 2.0)):
        go(frame)
        if action_bone and frame == 16:
            rig().bone_set("dial", angle=1.0)
        rig().bone_set("arm", angle=turn)
    go(0)
    assert ops.anim.action_set(name="") == FIN


# --- An action bone's poses play as they did -------------------------------------------------------------------------
for settings in SETTINGS:
    scene(True)
    go(16)
    rig().bone_set("dial", angle=1.0)
    go(0)
    want = played()
    assert abs(want[-1] - 2) < 1e-3 and 0 < want[1] < want[3] < 2, want
    new_keys(**settings)
    assert played() == want, (settings, played(), want)

# --- And an action opened shows what it did ---------------------------------------------------------------------------
for settings in SETTINGS:
    scene(False)
    assert ops.anim.action_set(name="wave", layer=str(rig().id)) == FIN
    want = played()
    assert ops.anim.action_set(name="") == FIN
    new_keys(**settings)
    assert ops.anim.action_set(name="wave", layer=str(rig().id)) == FIN
    assert played() == want, (settings, played(), want)
    # The keys made now do take it.
    go(24)
    rig().bone_set("arm", angle=1.0)
    go(0)
    made = [k for k in rig().keyframes('bones["arm"].angle') if k["frame"] == 24]
    assert made, "no key"
    plain_key = {"interp": "SMOOTH", "hold": 0, "interval": 1}
    assert all(made[0][name] != plain_key[name] for name in settings), made
plain()

# --- A first key made inside an action: it shows there what it does once left and opened again -------------------------------
for settings in SETTINGS:
    for how in ("moved", "keyed", "by command"):
        scene(False)
        new_keys(**settings)
        rig().select_bone("dial")
        assert ops.anim.action_new(name="own") == FIN
        for frame, turn in ((5, .5), (12, -.6)):
            go(frame)
            if how == "moved":
                rig().bone_set("arm", angle=turn)
            else:
                doc.auto_key = False
                rig().bone_set("arm", angle=turn)
                if how == "keyed":
                    assert rig().keyframe_insert('bones["arm"].angle') in (True, None)
                else:
                    ops.armature.select_none()
                    rig().select_bone("arm")
                    assert ops.anim.keyframe_insert() == FIN
                doc.auto_key = True
        want = played()
        assert ops.anim.action_set(name="") == FIN
        assert ops.anim.action_set(name="own", layer=str(rig().id)) == FIN
        assert played() == want, (settings, how, want, played())
        assert ops.anim.action_set(name="") == FIN
plain()

# --- A pose keyed on frame 0 is the action's own: it takes what is set, as on the main timeline ----------------------------
for settings in ({"hold": "2"}, {"interval": "3"}, {"interp": "LINEAR"}):
    for pose_first in (True, False):
        came = {}
        for where in ("main", "action"):
            scene(False)
            rig().select_bone("dial")
            new_keys(**settings)
            if where == "action":
                assert ops.anim.action_new(name="own") == FIN
            for frame in ((0, 7) if pose_first else (7, 0)):
                go(frame)
                oanim.wm.set_edit_mode("POSE")
                rig().bone_set("dial", angle=-.6 if frame else .5)
            go(1)
            key = next(k for k in rig().keyframes('bones["dial"].angle') if k["frame"] == 0)
            shown = []
            for frame in range(1, 9):
                go(frame)
                shown.append(angle("dial"))
            came[where] = ([key[name] for name in ("interp", "hold", "interval")], shown)
            ops.anim.action_set(name="")
            go(0)
            oanim.wm.set_edit_mode("EDIT")
        assert came["main"] == came["action"], (settings, pose_first, came)
plain()

# --- A driven value keeps to its field's range --------------------------------------------------------------------------
ops.wm.read_homefile(confirmed="1")
go(0)
ops.layer.new()
wire = layers.active
wire.name = "wire"
wire.add_curve([(-1, 0), (0, 0), (1, 0)], closed=False)
ops.layer.new()
art = layers.active
art.add_curve([(-0.5, 0.1), (0.5, 0.1), (0.5, 0.4), (-0.5, 0.4)], closed=True, fill=True)
assert ops.object.modifier_add(type="CURVE_DEFORM") == FIN
index = [m["type"] for m in art.modifiers].index("CURVE_DEFORM")
art.modifier_set(index, layer="wire", shape=wire.shapes[0][0])
assert ops.object.modifier_add(type="BEVEL") == FIN
bevel = [m["type"] for m in art.modifiers].index("BEVEL")
ops.layer.new_bone()
bones = layers.active
assert ops.armature.bone_add(name="arm", head_x="0", head_y="0", tail_x="1", tail_y="0") == FIN
for layer, path, expression, want, read in (
        (art, "modifiers[%d].strength" % index, "2500", 1.0, lambda: art.modifiers[index]["strength"]),
        (art, "modifiers[%d].strength" % index, "-3", 0.0, lambda: art.modifiers[index]["strength"]),
        (art, "modifiers[%d].amount" % bevel, "-3", 0.0, lambda: art.modifiers[bevel]["amount"]),
        (bones, 'bones["arm"].depth', "-3", 1e-4, lambda: bones.bones[0]["depth"])):
    assert ops.anim.driver_add(layer=str(layer.id), path=path, expression=expression) == FIN, path
    go(5)
    go(0)
    assert abs(read() - want) < 1e-5, (path, expression, read())
    assert ops.anim.driver_remove(layer=str(layer.id), path=path) == FIN

# --- A live copy only of what one can show ------------------------------------------------------------------------------
ops.wm.read_homefile(confirmed="1")
go(0)
ops.layer.new()
layers.active.name = "drawn"
assert ops.layer.make_reference() == FIN
for make in (ops.layer.new_raster, ops.layer.new_gradient):
    assert make() == FIN
    count = len(list(layers.all()))
    assert ops.layer.make_reference() == NO and len(list(layers.all())) == count, make

# --- New keys can't be Cycles: one added between others would loop from its own frame ---------------------------------------
scene(False)
new_keys(interp="LINEAR")


def arm_keys():
    return {k["frame"]: k["interp"] for k in rig().keyframes('bones["arm"].angle')}


for frame, turn in ((5, .3), (10, .6)):
    go(frame)
    rig().bone_set("arm", angle=turn)
go(0)
ops.anim.keys_deselect_all()
assert ops.anim.keys_interpolation_set(interp="CYCLE") == NO
assert "Cycle" in oanim.wm.banner_report()[3], oanim.wm.banner_report()
go(7)
rig().bone_set("arm", angle=1.)
go(0)
assert arm_keys()[7] == "LINEAR", ("what was set stays", arm_keys())
# A key there already can be one; what new keys take from it is the rest of its settings.
assert ops.anim.keys_select(layers=str(rig().id), frame_start="10", frame_end="10") == FIN
assert ops.anim.keys_interpolation_set(interp="CYCLE") == FIN and arm_keys()[10] == "CYCLE"
assert ops.anim.interpolation_use_for_new_keys() == FIN
go(3)
rig().bone_set("arm", angle=.7)
go(0)
assert arm_keys()[3] == "SMOOTH", arm_keys()
plain()

print("new key settings: ok")
